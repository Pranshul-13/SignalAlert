#pragma once

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

#include "signalforge/models.hpp"

namespace signalforge {

class PointInTimeStore;

// Everything that was public at the cutoff, and nothing else. Valid while its store exists.
//
// Delisting dates are deliberately not available: a delisting shows up as a corporate action once
// it has been announced.
class MarketView {
 public:
  Timestamp cutoff() const { return cutoff_; }

  // Securities whose first trading session had opened by the cutoff, by id. Includes delisted ones.
  std::vector<SecurityId> securities() const;
  std::string_view sector(SecurityId id) const;

  // Rows known by the cutoff, in the order MarketData stores them. Each function throws
  // std::out_of_range for a security that isn't in securities().
  std::span<const PriceBar> bars(SecurityId id) const;
  std::span<const FinancialStatement> statements(SecurityId id) const;
  std::vector<CorporateAction> actions(SecurityId id) const;  // May take effect after the cutoff.

 private:
  friend class PointInTimeStore;
  MarketView(const PointInTimeStore& store, Timestamp cutoff) : store_{&store}, cutoff_{cutoff} {}
  std::size_t index_of(SecurityId id) const;

  const PointInTimeStore* store_;
  Timestamp cutoff_;
};

class PointInTimeStore {
 public:
  // Throws std::invalid_argument if validate() finds a problem, or if a security's bars did not
  // become known in date order.
  explicit PointInTimeStore(MarketData data);
  // Views and spans point into the store.
  PointInTimeStore(const PointInTimeStore&) = delete;
  PointInTimeStore& operator=(const PointInTimeStore&) = delete;

  // The only way for a strategy to read data.
  MarketView as_of(Timestamp cutoff) const { return MarketView{*this, cutoff}; }

  // For the simulator, which plays the part of the market and so needs the current day's events.
  // Never pass these to a strategy.
  std::span<const Date> calendar() const { return data_.calendar; }
  const PriceBar* bar_on(SecurityId id, Date date) const;        // Null if it did not trade.
  std::span<const CorporateAction> actions_on(Date date) const;  // By security, type.

 private:
  friend class MarketView;
  struct Range {
    std::size_t begin = 0;
    std::size_t count = 0;
  };
  struct Rows {
    Range bars;
    Range actions;
    Range statements;
  };

  // Position in data_.securities. Throws std::out_of_range if there is none.
  std::size_t index_of(SecurityId id) const;
  std::span<const PriceBar> all_bars(std::size_t index) const;

  MarketData data_;
  std::vector<Rows> rows_;                        // Parallel to data_.securities.
  std::vector<CorporateAction> actions_by_date_;  // By effective, security, type.
};

}  // namespace signalforge
