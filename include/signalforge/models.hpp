#pragma once

#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "signalforge/time.hpp"

namespace signalforge {

// Permanent identity of a security. Tickers are renamed and reused, so they are never used as keys.
struct SecurityId {
  std::uint32_t value = 0;
  auto operator<=>(const SecurityId&) const = default;
};

struct Security {
  SecurityId id;
  std::string sector;
  Date listed;
  std::optional<Date> delisted;  // First date on which it no longer trades.
};

// A ticker held by a security over [from, to). No `to` means it is still in use.
struct TickerPeriod {
  SecurityId security;
  std::string ticker;
  Date from;
  std::optional<Date> to;
};

// One daily bar. Prices are as traded, not adjusted for splits or dividends.
struct PriceBar {
  SecurityId security;
  Date date;
  double open = 0;
  double high = 0;
  double low = 0;
  double close = 0;
  std::int64_t volume = 0;
  Timestamp known_at;
};

// A cash merger is any end of trading that pays holders a known amount. A bankruptcy is any other.
enum class CorporateActionType { kSplit, kCashDividend, kCashMerger, kBankruptcy };

// Takes effect before the open on `effective`.
struct CorporateAction {
  SecurityId security;
  CorporateActionType type = CorporateActionType::kSplit;
  Date effective;
  // Split: new shares per old share. Dividend and merger: cash per share. Bankruptcy: unused.
  double value = 0;
  Timestamp known_at;
};

// Figures for one quarter as published at `known_at`. A restatement is a separate row with a
// higher revision, so the figures first reported are never overwritten.
struct FinancialStatement {
  SecurityId security;
  Date period_end;
  int revision = 0;
  Timestamp known_at;
  double revenue = 0;
  double net_income = 0;
  double free_cash_flow = 0;
  double total_debt = 0;
  double shareholders_equity = 0;
  std::int64_t shares_outstanding = 0;  // As of known_at, so it reflects splits up to then.
};

struct MarketData {
  std::vector<Date> calendar;                  // Trading days, ascending.
  std::vector<Security> securities;            // By id.
  std::vector<TickerPeriod> tickers;           // By security, from.
  std::vector<PriceBar> bars;                  // By security, date.
  std::vector<CorporateAction> actions;        // By security, effective.
  std::vector<FinancialStatement> statements;  // By security, known_at.
};

}  // namespace signalforge
