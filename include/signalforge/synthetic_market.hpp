#pragma once

#include <cstdint>

#include "signalforge/models.hpp"

namespace signalforge {

struct SyntheticMarketConfig {
  std::uint64_t seed = 1;
  int securities = 100;
  int trading_days = 1260;  // Weekdays; holidays are not modelled.
  Date start = std::chrono::year{2015} / 1 / 1;

  // Expected extra intraday log return per day for each standard deviation of the hidden signal.
  // Zero produces a market in which nothing is predictable.
  double signal_strength = 0.0005;

  double market_volatility = 0.01;  // Daily.
  double stock_volatility = 0.018;  // Daily, on top of the market.

  double late_listing_share = 0.2;
  double annual_split_probability = 0.1;
  double dividend_payer_share = 0.5;
  double annual_dividend_yield = 0.02;
  double annual_delisting_probability = 0.05;
  double annual_rename_probability = 0.02;
  double restatement_probability = 0.05;  // Per statement.
};

// Net margin on first-reported figures is kBaseNetMargin + kMarginPerSignal * signal. The signal is
// drawn afresh each quarter and drives returns from the first open after publication until the next
// statement takes over.
inline constexpr double kBaseNetMargin = 0.10;
inline constexpr double kMarginPerSignal = 0.02;

// Generates a market with known answers. The same config always gives the same data for a given
// build. Apart from the hidden signal, expected returns are zero for every security while it
// trades.
//
// Throws std::invalid_argument if the config is out of range.
MarketData generate_synthetic_market(const SyntheticMarketConfig& config);

}  // namespace signalforge
