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

// How the holders of delisted securities were paid.
struct DelistingCounts {
  int cash = 0;
  int last_close = 0;
  int failures = 0;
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
//   - A delisting takes effect on the first trading day after the last price, and counts as known
//     from the evening before. What a holder receives depends on the reason:
//       - Bankrupt, liquidated or removed by an exchange or regulator, or no reason given: a
//         bankruptcy, so the backtest's delisting_loss applies.
//       - Bought for cash: the cash per share.
//       - Anything else, such as a purchase with shares: the last close. It already reflects the
//         deal, while the terms would need the price of a company that may not be in the data. This
//         is also used if the cash is more than 20% away from it, because then the terms are
//         incomplete.
//
// Prices are rounded after split adjustment, so as-traded opens, highs and lows from before a
// split are off by up to half a cent times the split ratio. Closes are exact.
//
// Throws std::runtime_error if the data is malformed or inconsistent, or contains something that is
// not handled yet: changes to a depositary receipt's ratio and mergers of blank-check companies.
MarketData convert_sharadar(const SharadarTables& tables, DelistingCounts* delistings = nullptr);

// Reads tickers.csv, stocks.csv, actions.csv and fundamentals.csv from a directory.
MarketData load_sharadar(const std::filesystem::path& directory,
                         DelistingCounts* delistings = nullptr);

}  // namespace signalforge
