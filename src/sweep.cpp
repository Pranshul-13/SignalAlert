#include "signalforge/sweep.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <utility>

#include "signalforge/factor_table.hpp"
#include "signalforge/parallel.hpp"
#include "signalforge/random.hpp"

namespace signalforge {
namespace {

constexpr double kMeanBlockDays = 10;
constexpr std::size_t kMinDays = 20;

void require(bool condition, const char* message) {
  if (!condition) throw std::invalid_argument(message);
}

struct Task {
  BacktestConfig config;
  std::size_t benchmark = 0;  // Index into SweepConfig::rebalance_days.
};

}  // namespace

RealityCheck reality_check(const std::vector<std::vector<double>>& excess_returns, int resamples,
                           std::uint64_t seed, int threads) {
  require(!excess_returns.empty(), "there are no strategies to check");
  require(resamples > 0, "resamples must be positive");
  const std::size_t days = excess_returns.front().size();
  require(days >= kMinDays, "there are too few days to check");
  const auto n = static_cast<double>(days);

  // Returns less their mean, in standard errors. A resample's t-statistic is then a plain sum.
  // Stored by day, then strategy, so that all strategies can be summed at once.
  const std::size_t strategies = excess_returns.size();
  std::vector<double> shifted(days * strategies, 0.0);
  RealityCheck result;
  for (std::size_t s = 0; s < strategies; ++s) {
    const std::vector<double>& returns = excess_returns[s];
    require(returns.size() == days, "the strategies cover different days");
    const double mean = std::accumulate(returns.begin(), returns.end(), 0.0) / n;
    double squares = 0;
    for (const double r : returns) squares += (r - mean) * (r - mean);
    const double error = std::sqrt(squares / (n - 1) / n);
    const double t = error > 0 ? mean / error : 0;
    if (s == 0 || t > result.t_statistic) {
      result.best = s;
      result.t_statistic = t;
    }
    if (!(error > 0)) continue;
    for (std::size_t d = 0; d < days; ++d) {
      shifted[d * strategies + s] = (returns[d] - mean) / error / n;
    }
  }

  std::vector<double> best(static_cast<std::size_t>(resamples));
  parallel_for(best.size(), threads, [&](std::size_t i) {
    Random random{seed, i};
    std::vector<double> times_drawn(days, 0.0);
    std::size_t day = 0;
    for (std::size_t d = 0; d < days; ++d) {
      const bool new_block = d == 0 || random.chance(1.0 / kMeanBlockDays);
      day = new_block
                ? static_cast<std::size_t>(random.integer(0, static_cast<std::int64_t>(days) - 1))
                : (day + 1) % days;
      ++times_drawn[day];
    }
    std::vector<double> t_statistics(strategies, 0.0);
    for (std::size_t d = 0; d < days; ++d) {
      if (times_drawn[d] == 0) continue;
      const double* returns = &shifted[d * strategies];
      for (std::size_t s = 0; s < strategies; ++s) {
        t_statistics[s] += returns[s] * times_drawn[d];
      }
    }
    best[i] = std::ranges::max(t_statistics);
  });

  const auto as_good =
      std::ranges::count_if(best, [&](double t) { return t >= result.t_statistic; });
  result.p_value = static_cast<double>(as_good + 1) / static_cast<double>(resamples + 1);
  result.single_p_value = 0.5 * std::erfc(result.t_statistic / std::numbers::sqrt2);
  std::ranges::sort(best);
  result.luck_t_statistic = best[static_cast<std::size_t>(0.95 * (resamples - 1))];
  return result;
}

Sweep run_sweep(const PointInTimeStore& store, const SweepConfig& config) {
  require(!config.weights.empty() && !config.positions.empty() && !config.rebalance_days.empty(),
          "every list of the sweep needs a value");
  const auto calendar = store.calendar();
  std::vector<Date> dates;
  std::vector<Task> tasks;
  std::vector<BacktestConfig> benchmarks;
  for (const int rebalance_days : config.rebalance_days) {
    BacktestConfig backtest = config.backtest;
    backtest.rebalance_days = rebalance_days;
    require(rebalance_days > 0 && backtest.warmup_days >= 0,
            "rebalance_days must be positive and warmup_days not negative");
    require(
        std::ssize(calendar) > static_cast<std::ptrdiff_t>(backtest.warmup_days) + rebalance_days,
        "the market is too short for two decisions after the warm-up");
    for (int day = 0; day < std::ssize(calendar); ++day) {
      if (decides_on(day, backtest)) dates.push_back(calendar[static_cast<std::size_t>(day)]);
    }
    backtest.hold_all = false;
    for (const int positions : config.positions) {
      require(positions > 0, "positions must be positive");
      backtest.positions = positions;
      tasks.push_back({backtest, benchmarks.size()});
    }
    backtest.hold_all = true;
    benchmarks.push_back(backtest);
  }

  const FactorTable table{store, dates, config.backtest, config.threads};

  std::vector<BacktestResult> benchmark_results(benchmarks.size());
  parallel_for(benchmarks.size(), config.threads, [&](std::size_t i) {
    benchmark_results[i] = run_backtest(store, table_equal_ranking(table), benchmarks[i]);
  });

  // Only the summary and the daily excess returns of each backtest are kept.
  Sweep sweep;
  sweep.scored_dates = table.size();
  sweep.rows.resize(tasks.size() * config.weights.size());
  std::vector<std::vector<double>> excess(sweep.rows.size());
  parallel_for(sweep.rows.size(), config.threads, [&](std::size_t i) {
    const Task& task = tasks[i / config.weights.size()];
    const WeightChoice& weights = config.weights[i % config.weights.size()];
    const BacktestResult result =
        run_backtest(store, table_ranking(table, weights.weights), task.config);
    const BacktestResult& benchmark = benchmark_results[task.benchmark];
    sweep.rows[i] = {weights, task.config.positions, task.config.rebalance_days,
                     summarize(result, task.config.initial_cash, task.config.warmup_days),
                     compare(result, benchmark, task.config)};
    excess[i] = daily_excess(result, benchmark, task.config);
  });
  sweep.check = reality_check(excess, config.resamples, config.seed, config.threads);
  return sweep;
}

}  // namespace signalforge
