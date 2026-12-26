#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "signalforge/backtester.hpp"
#include "signalforge/evaluation.hpp"
#include "signalforge/point_in_time.hpp"
#include "signalforge/strategy.hpp"

namespace signalforge {

// Every combination of the lists is one backtest.
struct SweepConfig {
  BacktestConfig backtest;  // `positions`, `rebalance_days` and `hold_all` are ignored.
  std::vector<WeightChoice> weights;
  std::vector<int> positions;
  std::vector<int> rebalance_days;

  int threads = 1;  // Does not change the results.
  int resamples = 2000;
  std::uint64_t seed = 1;  // For resampling.
};

struct SweepRow {
  WeightChoice weights;
  int positions = 0;
  int rebalance_days = 0;
  BacktestSummary summary;
  Comparison comparison;  // With an equal-weight benchmark that decides on the same days.
};

// Is the best of many strategies better than luck? Trying more strategies raises the best
// t-statistic even if none of them has any skill.
//
// White's reality check with studentized returns. The daily excess returns are resampled in blocks
// (the stationary bootstrap), using the same days for every strategy so that their correlation is
// kept, and shifted so that each strategy's true mean is zero. The p-value is the share of
// resamples whose best t-statistic is at least the observed one.
struct RealityCheck {
  std::size_t best = 0;  // The first with the highest t-statistic.
  double t_statistic = 0;
  double single_p_value = 1;  // If the best had been the only one tried. Too optimistic.
  double p_value = 1;
  double luck_t_statistic = 0;  // Without skill, the best exceeds this 5% of the time.
};

// Each strategy has one return a day, for the same days. Strategies that never differ from the
// benchmark count as a t-statistic of zero. Throws std::invalid_argument if there are none, if
// their lengths differ, or if there are fewer than 20 days or 1 resample.
RealityCheck reality_check(const std::vector<std::vector<double>>& excess_returns, int resamples,
                           std::uint64_t seed, int threads);

struct Sweep {
  std::vector<SweepRow> rows;  // By rebalance_days, positions, then weights, as listed.
  RealityCheck check;          // `best` is an index into rows.
  std::size_t scored_dates = 0;
};

// Throws std::invalid_argument if a config is out of range, a list is empty, or the market is too
// short for two decisions after the warm-up.
Sweep run_sweep(const PointInTimeStore& store, const SweepConfig& config);

}  // namespace signalforge
