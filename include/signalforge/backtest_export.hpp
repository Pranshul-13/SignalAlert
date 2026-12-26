#pragma once

#include <filesystem>
#include <span>
#include <string>

#include "signalforge/backtester.hpp"
#include "signalforge/evaluation.hpp"
#include "signalforge/ranking.hpp"
#include "signalforge/strategy.hpp"
#include "signalforge/sweep.hpp"

namespace signalforge {

// CSV text for each table of a result. Numbers are written so that they read back exactly.
struct BacktestTables {
  std::string orders;
  std::string fills;
  std::string actions;
  std::string days;
};

BacktestTables to_csv(const BacktestResult& result);

// The functions below create the directory if needed and replace files of the same name. They throw
// std::runtime_error if a file can't be written.

// Writes orders.csv, fills.csv, action_effects.csv, equity.csv and backtest.json, which holds the
// configs.
void export_backtest(const BacktestResult& result, const BacktestConfig& config,
                     const StrategyConfig& strategy, const std::filesystem::path& directory);

// Writes periods.csv: for each walk-forward decision, the chosen weights and the rank correlations
// that followed.
void export_periods(const PeriodLog& periods, const std::filesystem::path& directory);

// Writes evaluation.json and a directory for each strategy, as export_backtest does.
void export_evaluation(const Evaluation& evaluation, const std::filesystem::path& directory);

// Writes sweep.csv, with a row for each backtest, and reality_check.json.
void export_sweep(const Sweep& sweep, const std::filesystem::path& directory);

// Writes ranking.csv: every factor, its percentile, the group scores and the score, by security.
void export_ranking(std::span<const RankedSecurity> ranked, const GroupValues& weights,
                    const std::filesystem::path& directory);

}  // namespace signalforge
