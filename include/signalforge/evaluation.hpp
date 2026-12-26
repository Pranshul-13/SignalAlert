#pragma once

#include <array>
#include <vector>

#include "signalforge/backtester.hpp"
#include "signalforge/point_in_time.hpp"
#include "signalforge/ranking.hpp"
#include "signalforge/strategy.hpp"

namespace signalforge {

// How a strategy did against the benchmark, over the same days.
struct Comparison {
  double excess_return = 0;  // Mean daily difference, per year.
  double tracking_error = 0;
  double information_ratio = 0;  // Zero if the two never differ.
  double t_statistic = 0;
  double win_rate = 0;  // Share of periods between decisions that beat the benchmark.
};

// Mean of a rank correlation over all periods, and how far it is from zero in standard errors.
struct SignalStrength {
  double mean = 0;
  double t_statistic = 0;
};

struct EvaluatedStrategy {
  StrategyConfig strategy;
  BacktestConfig backtest;
  BacktestResult result;
  BacktestSummary summary;
};

struct Evaluation {
  EvaluatedStrategy ranking;
  EvaluatedStrategy walk_forward;
  EvaluatedStrategy benchmark;  // Equal holdings of every ranked security.
  Comparison ranking_comparison;
  Comparison walk_forward_comparison;

  PeriodLog periods;
  int ended_periods = 0;
  std::array<SignalStrength, kGroupCount> group_strength;
  SignalStrength ranking_strength;
};

// Daily return less the benchmark's, for each day after the first decision. Throws
// std::invalid_argument if the two cover a different number of days.
std::vector<double> daily_excess(const BacktestResult& strategy, const BacktestResult& benchmark,
                                 const BacktestConfig& config);
Comparison compare(const BacktestResult& strategy, const BacktestResult& benchmark,
                   const BacktestConfig& config);
SignalStrength signal_strength(const std::vector<double>& correlations);

// Runs all three strategies with the same days and costs. `config.hold_all` must be false.
//
// Throws std::invalid_argument if a config is out of range or the market is too short for two
// decisions after the warm-up.
Evaluation evaluate(const PointInTimeStore& store, const BacktestConfig& config,
                    const GroupValues& weights = kDefaultWeights, int min_training_periods = 12);

}  // namespace signalforge
