#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "signalforge/models.hpp"
#include "signalforge/point_in_time.hpp"

namespace signalforge {

struct BacktestConfig {
  double initial_cash = 1'000'000;
  int positions = 20;         // Each selected security targets an equal share of equity.
  int rebalance_days = 5;     // Trading days between decisions. The first is on the first day.
  double cash_buffer = 0.02;  // Share of equity left uninvested, to absorb price gaps and costs.

  // Buys pay the open plus this fraction of it, and sells receive the open less it:
  // half_spread + impact * sqrt(shares traded / average daily shares).
  double half_spread = 0.0005;
  double impact = 0.02;
  double max_participation = 0.01;  // Largest order, as a share of average daily volume.

  // Share of the last price lost when a holding goes bankrupt.
  double delisting_loss = 1.0;

  // A security is eligible if it traded today, has a full volume window, has no announced merger
  // or bankruptcy, and passes these limits.
  int volume_window = 20;  // Trading days.
  double min_price = 1.0;
  double min_dollar_volume = 1'000'000;  // Average per day.
};

// Higher is better. Securities without a score are not held.
using Scorer = std::function<std::optional<double>(const MarketView&, SecurityId)>;

// Net margin in the most recent quarter, using the latest figures published for it.
std::optional<double> net_margin_score(const MarketView& view, SecurityId id);

// Share counts are positive for buys and negative for sells.
struct Order {
  Date decided;  // Queued that evening for the next open, and dropped if not filled there.
  SecurityId security;
  std::int64_t shares = 0;
  double average_daily_shares = 0;
};

struct Fill {
  Date date;
  SecurityId security;
  std::int64_t shares = 0;
  double open = 0;
  double price = 0;  // Open plus or minus costs.
};

// Effect of a corporate action on a holding.
struct ActionEffect {
  Date date;
  SecurityId security;
  CorporateActionType type = CorporateActionType::kSplit;
  std::int64_t shares_before = 0;
  std::int64_t shares_after = 0;
  double cash = 0;  // Includes payment for a fraction of a share left by a split.
};

struct DailyValue {
  Date date;
  double cash = 0;
  double holdings = 0;  // At the close.
  double equity = 0;
};

struct BacktestResult {
  std::vector<Order> orders;  // As decided, sells before buys on each date.
  std::vector<Fill> fills;
  std::vector<ActionEffect> actions;
  std::vector<DailyValue> days;  // One per trading day.
};

// Replays the calendar. Each day runs in a fixed order, so that no decision can use the price it
// trades at:
//   1. Corporate actions effective that day, on holdings and on queued orders.
//   2. Queued orders fill at the open. Sells go first, and buys shrink to the cash available.
//   3. Holdings are valued at the close.
//   4. On decision days, securities are scored with what is known at kDecisionCutoff, and orders
//      are queued towards equal holdings of the best ones.
//
// Dividends and merger payments arrive on the effective date. Idle cash earns nothing.
//
// Throws std::invalid_argument if the config is out of range.
BacktestResult run_backtest(const PointInTimeStore& store, const Scorer& scorer,
                            const BacktestConfig& config);

struct BacktestSummary {
  double total_return = 0;
  double annual_volatility = 0;
  double sharpe = 0;  // Annualized, with no risk-free rate. Zero if equity never moves.
  double max_drawdown = 0;
  double traded_value = 0;
  double costs = 0;
};

BacktestSummary summarize(const BacktestResult& result, double initial_cash);

}  // namespace signalforge
