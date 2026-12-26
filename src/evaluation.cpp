#include "signalforge/evaluation.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <utility>

namespace signalforge {
namespace {

constexpr double kTradingDaysPerYear = 252.0;

struct Moments {
  double mean = 0;
  double deviation = 0;  // Of a sample.
};

Moments moments(const std::vector<double>& values) {
  Moments m;
  if (values.size() < 2) return m;
  const auto n = static_cast<double>(values.size());
  for (const double v : values) m.mean += v / n;
  double squares = 0;
  for (const double v : values) squares += (v - m.mean) * (v - m.mean);
  m.deviation = std::sqrt(squares / (n - 1));
  return m;
}

double t_statistic(const Moments& m, std::size_t count) {
  return m.deviation > 0 ? m.mean / m.deviation * std::sqrt(static_cast<double>(count)) : 0;
}

double change(const BacktestResult& r, std::size_t from, std::size_t to) {
  return r.days[from].equity > 0 ? r.days[to].equity / r.days[from].equity - 1.0 : 0.0;
}

}  // namespace

std::vector<double> daily_excess(const BacktestResult& strategy, const BacktestResult& benchmark,
                                 const BacktestConfig& config) {
  if (strategy.days.size() != benchmark.days.size()) {
    throw std::invalid_argument("the strategies cover different days");
  }
  std::vector<double> excess;
  for (auto i = static_cast<std::size_t>(config.warmup_days) + 1; i < strategy.days.size(); ++i) {
    excess.push_back(change(strategy, i - 1, i) - change(benchmark, i - 1, i));
  }
  return excess;
}

Comparison compare(const BacktestResult& strategy, const BacktestResult& benchmark,
                   const BacktestConfig& config) {
  const std::vector<double> excess = daily_excess(strategy, benchmark, config);
  const auto first = static_cast<std::size_t>(config.warmup_days);
  const auto step = static_cast<std::size_t>(config.rebalance_days);
  int periods = 0;
  int wins = 0;
  for (std::size_t i = first; i + step < strategy.days.size(); i += step) {
    ++periods;
    if (change(strategy, i, i + step) > change(benchmark, i, i + step)) ++wins;
  }

  Comparison result;
  const Moments m = moments(excess);
  result.excess_return = m.mean * kTradingDaysPerYear;
  result.tracking_error = m.deviation * std::sqrt(kTradingDaysPerYear);
  if (result.tracking_error > 0) {
    result.information_ratio = result.excess_return / result.tracking_error;
  }
  result.t_statistic = t_statistic(m, excess.size());
  if (periods > 0) result.win_rate = static_cast<double>(wins) / periods;
  return result;
}

SignalStrength signal_strength(const std::vector<double>& correlations) {
  const Moments m = moments(correlations);
  return {m.mean, t_statistic(m, correlations.size())};
}

Evaluation evaluate(const PointInTimeStore& store, const BacktestConfig& config,
                    const GroupValues& weights, int min_training_periods) {
  if (config.hold_all) throw std::invalid_argument("hold_all is for the benchmark");
  if (std::ssize(store.calendar()) <=
      static_cast<std::ptrdiff_t>(config.warmup_days) + config.rebalance_days) {
    throw std::invalid_argument("the market is too short for two decisions after the warm-up");
  }
  const auto log = std::make_shared<PeriodLog>();
  const auto run = [&](StrategyKind kind) {
    EvaluatedStrategy s;
    s.strategy = {kind, weights, min_training_periods};
    s.backtest = config;
    s.backtest.hold_all = kind == StrategyKind::kEqual;
    s.result = run_backtest(store, make_ranker(s.strategy, log), s.backtest);
    s.summary = summarize(s.result, config.initial_cash, config.warmup_days);
    return s;
  };

  Evaluation e;
  e.ranking = run(StrategyKind::kRanking);
  e.walk_forward = run(StrategyKind::kWalkForward);
  e.benchmark = run(StrategyKind::kEqual);
  e.ranking_comparison = compare(e.ranking.result, e.benchmark.result, config);
  e.walk_forward_comparison = compare(e.walk_forward.result, e.benchmark.result, config);

  e.periods = std::move(*log);
  const auto strength = [&](auto read) {
    std::vector<double> values;
    for (const Period& p : e.periods) {
      if (p.correlations) values.push_back(read(*p.correlations));
    }
    e.ended_periods = static_cast<int>(values.size());
    return signal_strength(values);
  };
  for (std::size_t g = 0; g < kGroupCount; ++g) {
    e.group_strength[g] = strength([&](const Period::Correlations& c) { return c.groups[g]; });
  }
  e.ranking_strength = strength([](const Period::Correlations& c) { return c.choices[0]; });
  return e;
}

}  // namespace signalforge
