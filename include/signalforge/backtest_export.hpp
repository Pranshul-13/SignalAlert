#pragma once

#include <filesystem>
#include <string>

#include "signalforge/backtester.hpp"

namespace signalforge {

// CSV text for each table of a result. Numbers are written so that they read back exactly.
struct BacktestTables {
  std::string orders;
  std::string fills;
  std::string actions;
  std::string days;
};

BacktestTables to_csv(const BacktestResult& result);

// Writes orders.csv, fills.csv, action_effects.csv, equity.csv and backtest.json, which holds the
// config. Creates the directory if needed and replaces files of the same name.
//
// Throws std::runtime_error if a file can't be written.
void export_backtest(const BacktestResult& result, const BacktestConfig& config,
                     const std::filesystem::path& directory);

}  // namespace signalforge
