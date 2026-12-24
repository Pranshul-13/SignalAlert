#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>

#include "signalforge/models.hpp"
#include "signalforge/synthetic_market.hpp"

namespace signalforge {

// Every event is common, so a small market contains all of them.
inline SyntheticMarketConfig eventful_config() {
  SyntheticMarketConfig config;
  config.securities = 60;
  config.trading_days = 1000;
  config.late_listing_share = 0.5;
  config.annual_split_probability = 0.5;
  config.annual_delisting_probability = 0.2;
  config.annual_rename_probability = 0.2;
  config.restatement_probability = 0.2;
  return config;
}

// Small markets for working out the expected result by hand. Prices stay flat unless a test
// changes them.
class HandMarket {
 public:
  explicit HandMarket(int trading_days) {
    const Date monday{std::chrono::year{2024} / 1 / 8};
    for (int i = 0; i < trading_days; ++i) {
      data_.calendar.push_back(monday + std::chrono::days{i / 5 * 7 + i % 5});
    }
  }

  // Lists a security on the first day. Add them in id order.
  void list(std::uint32_t id, double price, std::int64_t volume) {
    data_.securities.push_back({{id}, "Energy", day(0), {}});
    data_.tickers.push_back({{id}, "T" + std::to_string(id), day(0), {}});
    for (const Date date : data_.calendar) {
      data_.bars.push_back({{id}, date, price, price, price, price, volume, date + kMarketClose});
    }
  }

  Date day(int index) const { return data_.calendar[static_cast<std::size_t>(index)]; }

  PriceBar& bar(std::uint32_t id, int index) {
    return *std::ranges::find_if(data_.bars, [&](const PriceBar& b) {
      return b.security.value == id && b.date == day(index);
    });
  }

  // Sets every price from the given day on.
  void reprice(std::uint32_t id, int from, double price) {
    for (int i = from; i < static_cast<int>(data_.calendar.size()); ++i) {
      PriceBar& b = bar(id, i);
      b.open = b.high = b.low = b.close = price;
    }
  }

  void remove_bar(std::uint32_t id, int index) {
    std::erase_if(data_.bars, [&](const PriceBar& b) {
      return b.security.value == id && b.date == day(index);
    });
  }

  // Announced the evening before it takes effect. Add actions in (id, date, type) order.
  void act(std::uint32_t id, CorporateActionType type, int index, double value) {
    data_.actions.push_back({{id}, type, day(index), value, day(index - 1) + kEveningRelease});
    if (type != CorporateActionType::kCashMerger && type != CorporateActionType::kBankruptcy) {
      return;
    }
    const Date last = day(index);
    std::ranges::find(data_.securities, SecurityId{id}, &Security::id)->delisted = last;
    for (TickerPeriod& t : data_.tickers) {
      if (t.security.value == id && !t.to) t.to = last;
    }
    std::erase_if(data_.bars,
                  [&](const PriceBar& b) { return b.security.value == id && b.date >= last; });
  }

  MarketData& data() { return data_; }

 private:
  MarketData data_;
};

}  // namespace signalforge
