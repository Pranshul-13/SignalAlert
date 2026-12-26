#include "signalforge/backtest_export.hpp"

#include <format>
#include <iterator>
#include <string_view>

#include "file_util.hpp"

namespace signalforge {

BacktestTables to_csv(const BacktestResult& result) {
  BacktestTables tables;
  tables.orders = "decided,security_id,shares,average_daily_shares\n";
  for (const Order& o : result.orders) {
    std::format_to(std::back_inserter(tables.orders), "{},{},{},{}\n", format_date(o.decided),
                   o.security.value, o.shares, o.average_daily_shares);
  }
  tables.fills = "date,security_id,shares,open,price\n";
  for (const Fill& f : result.fills) {
    std::format_to(std::back_inserter(tables.fills), "{},{},{},{},{}\n", format_date(f.date),
                   f.security.value, f.shares, f.open, f.price);
  }
  tables.actions = "date,security_id,type,shares_before,shares_after,cash\n";
  for (const ActionEffect& a : result.actions) {
    std::format_to(std::back_inserter(tables.actions), "{},{},{},{},{},{}\n", format_date(a.date),
                   a.security.value, action_name(a.type), a.shares_before, a.shares_after, a.cash);
  }
  tables.days = "date,cash,holdings,equity\n";
  for (const DailyValue& d : result.days) {
    std::format_to(std::back_inserter(tables.days), "{},{},{},{}\n", format_date(d.date), d.cash,
                   d.holdings, d.equity);
  }
  return tables;
}

void export_backtest(const BacktestResult& result, const BacktestConfig& config,
                     const StrategyConfig& strategy, const std::filesystem::path& directory) {
  std::filesystem::create_directories(directory);
  const BacktestTables tables = to_csv(result);
  write_file(directory / "orders.csv", tables.orders);
  write_file(directory / "fills.csv", tables.fills);
  write_file(directory / "action_effects.csv", tables.actions);
  write_file(directory / "equity.csv", tables.days);
  const GroupValues& w = strategy.weights;
  write_file(directory / "backtest.json",
             std::format(R"({{
  "strategy": "{}",
  "weights": [{}, {}, {}, {}],
  "min_training_periods": {},
  "initial_cash": {},
  "positions": {},
  "hold_all": {},
  "warmup_days": {},
  "rebalance_days": {},
  "cash_buffer": {},
  "half_spread": {},
  "impact": {},
  "max_participation": {},
  "delisting_loss": {},
  "volume_window": {},
  "min_price": {},
  "min_dollar_volume": {}
}}
)",
                         kStrategyNames.at(static_cast<std::size_t>(strategy.kind)), w[0], w[1],
                         w[2], w[3], strategy.min_training_periods, config.initial_cash,
                         config.positions, config.hold_all, config.warmup_days,
                         config.rebalance_days, config.cash_buffer, config.half_spread,
                         config.impact, config.max_participation, config.delisting_loss,
                         config.volume_window, config.min_price, config.min_dollar_volume));
}

void export_periods(const PeriodLog& periods, const std::filesystem::path& directory) {
  std::string text = "decided,ranked,weights";
  const auto choices = weight_choices(kDefaultWeights);
  for (const auto name : kGroupNames) std::format_to(std::back_inserter(text), ",group_{}", name);
  for (const auto& c : choices) std::format_to(std::back_inserter(text), ",choice_{}", c.name);
  text += '\n';
  for (const Period& p : periods) {
    std::format_to(std::back_inserter(text), "{},{},{}", format_date(p.decided), p.ranked.size(),
                   choices.at(p.choice).name);
    const auto add = [&](double value) {
      text += ',';
      if (p.correlations) std::format_to(std::back_inserter(text), "{}", value);
    };
    const Period::Correlations values = p.correlations.value_or(Period::Correlations{});
    for (const double v : values.groups) add(v);
    for (const double v : values.choices) add(v);
    text += '\n';
  }
  std::filesystem::create_directories(directory);
  write_file(directory / "periods.csv", text);
}

void export_evaluation(const Evaluation& e, const std::filesystem::path& directory) {
  for (const EvaluatedStrategy* s : {&e.ranking, &e.walk_forward, &e.benchmark}) {
    const bool benchmark = s == &e.benchmark;
    const auto name = kStrategyNames.at(static_cast<std::size_t>(s->strategy.kind));
    export_backtest(s->result, s->backtest, s->strategy,
                    directory / (benchmark ? "benchmark" : name));
  }
  export_periods(e.periods, directory / "walk_forward");

  const auto summary = [](const BacktestSummary& s) {
    return std::format(
        R"("total_return": {}, "annual_return": {}, "annual_volatility": {}, "sharpe": {}, )"
        R"("max_drawdown": {}, "turnover": {}, "costs": {})",
        s.total_return, s.annual_return, s.annual_volatility, s.sharpe, s.max_drawdown, s.turnover,
        s.costs);
  };
  const auto comparison = [](const Comparison& c) {
    return std::format(R"("excess_return": {}, "tracking_error": {}, "information_ratio": {}, )"
                       R"("t_statistic": {}, "win_rate": {})",
                       c.excess_return, c.tracking_error, c.information_ratio, c.t_statistic,
                       c.win_rate);
  };
  const auto strength = [](std::string_view name, const SignalStrength& s) {
    return std::format(R"("{}": {{"mean": {}, "t_statistic": {}}})", name, s.mean, s.t_statistic);
  };
  std::string correlations = strength("ranking", e.ranking_strength);
  for (std::size_t g = 0; g < kGroupCount; ++g) {
    correlations += ",\n    " + strength(kGroupNames[g], e.group_strength[g]);
  }
  write_file(
      directory / "evaluation.json",
      std::format(R"({{
  "ended_periods": {},
  "strategies": {{
    "ranking": {{{}, {}}},
    "walk_forward": {{{}, {}}},
    "benchmark": {{{}}}
  }},
  "rank_correlations": {{
    {}
  }}
}}
)",
                  e.ended_periods, summary(e.ranking.summary), comparison(e.ranking_comparison),
                  summary(e.walk_forward.summary), comparison(e.walk_forward_comparison),
                  summary(e.benchmark.summary), correlations));
}

void export_sweep(const Sweep& sweep, const std::filesystem::path& directory) {
  std::string text =
      "rebalance_days,positions,weights,annual_return,annual_volatility,sharpe,max_drawdown,"
      "turnover,excess_return,tracking_error,information_ratio,t_statistic,win_rate\n";
  for (const SweepRow& r : sweep.rows) {
    std::format_to(std::back_inserter(text), "{},{},{},{},{},{},{},{},{},{},{},{},{}\n",
                   r.rebalance_days, r.positions, r.weights.name, r.summary.annual_return,
                   r.summary.annual_volatility, r.summary.sharpe, r.summary.max_drawdown,
                   r.summary.turnover, r.comparison.excess_return, r.comparison.tracking_error,
                   r.comparison.information_ratio, r.comparison.t_statistic, r.comparison.win_rate);
  }
  std::filesystem::create_directories(directory);
  write_file(directory / "sweep.csv", text);
  const RealityCheck& c = sweep.check;
  write_file(directory / "reality_check.json",
             std::format(R"({{
  "strategies": {},
  "best_row": {},
  "t_statistic": {},
  "single_p_value": {},
  "p_value": {},
  "luck_t_statistic": {}
}}
)",
                         sweep.rows.size(), c.best, c.t_statistic, c.single_p_value, c.p_value,
                         c.luck_t_statistic));
}

void export_ranking(std::span<const RankedSecurity> ranked, const GroupValues& weights,
                    const std::filesystem::path& directory) {
  std::string text = "security_id,score";
  auto out = std::back_inserter(text);
  for (const auto name : kGroupNames) std::format_to(out, ",{}", name);
  for (const Factor& f : kFactors) std::format_to(out, ",{0},{0}_percentile", f.name);
  text += '\n';
  for (const RankedSecurity& r : ranked) {
    std::format_to(out, "{},{}", r.security.value, composite_score(r.groups, weights));
    for (const double g : r.groups) std::format_to(out, ",{}", g);
    for (std::size_t f = 0; f < kFactorCount; ++f) {
      text += ',';
      if (r.values[f]) std::format_to(out, "{}", *r.values[f]);
      std::format_to(out, ",{}", r.percentiles[f]);
    }
    text += '\n';
  }
  std::filesystem::create_directories(directory);
  write_file(directory / "ranking.csv", text);
}

}  // namespace signalforge
