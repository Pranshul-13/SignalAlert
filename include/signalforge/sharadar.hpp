#pragma once

#include <filesystem>
#include <string>

#include "signalforge/models.hpp"

namespace signalforge {

// CSV text of four Sharadar tables, as its API returns them.
struct SharadarTables {
  std::string tickers;
  std::string stocks;
  std::string actions;
  std::string fundamentals;  // Dimension ARQ: quarterly, as first reported.
};

// Converts Sharadar's data to what was known at the time:
//   - Sharadar restates prices, volumes, dividends and share counts for every later split. These
//     are converted back to as-traded values, and the result is checked against its unadjusted
//     close.
//   - Filings have a date but no time, so they count as known from the following day.
//   - Announcement dates of splits and dividends are not provided, so these count as known from
//     the start of the day they take effect.
//   - A spinoff becomes a cash dividend of the value Sharadar gives for the new shares, as if they
//     were sold at once.
//
// Prices are rounded after split adjustment, so as-traded opens, highs and lows from before a
// split are off by up to half a cent times the split ratio. Closes are exact.
//
// Throws std::runtime_error if the data is malformed or inconsistent, or contains something that is
// not handled yet: delisted securities, mergers and changes to a depositary receipt's ratio.
MarketData convert_sharadar(const SharadarTables& tables);

// Reads tickers.csv, stocks.csv, actions.csv and fundamentals.csv from a directory.
MarketData load_sharadar(const std::filesystem::path& directory);

}  // namespace signalforge
