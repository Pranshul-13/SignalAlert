#include "signalforge/synthetic_market.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>

#include "market_fixtures.hpp"
#include "signalforge/validation.hpp"

namespace signalforge {
namespace {

// No random price movement, so any jump comes from a corporate action.
SyntheticMarketConfig motionless() {
  SyntheticMarketConfig config = eventful_config();
  config.market_volatility = 0;
  config.stock_volatility = 0;
  config.signal_strength = 0;
  return config;
}

int count(const MarketData& data, CorporateActionType type) {
  return static_cast<int>(std::ranges::count(data.actions, type, &CorporateAction::type));
}

TEST(SyntheticMarket, IsValidForManySeeds) {
  for (std::uint64_t seed = 1; seed <= 20; ++seed) {
    SyntheticMarketConfig config = eventful_config();
    config.seed = seed;
    EXPECT_EQ(validate(generate_synthetic_market(config)), std::vector<std::string>{})
        << "seed " << seed;
  }
}

TEST(SyntheticMarket, HandlesASingleDay) {
  SyntheticMarketConfig config = eventful_config();
  config.trading_days = 1;
  const MarketData data = generate_synthetic_market(config);
  EXPECT_TRUE(validate(data).empty());
  EXPECT_EQ(std::ssize(data.bars), config.securities);
}

TEST(SyntheticMarket, ContainsEveryKindOfEvent) {
  const MarketData data = generate_synthetic_market(eventful_config());
  EXPECT_GT(count(data, CorporateActionType::kSplit), 0);
  EXPECT_GT(count(data, CorporateActionType::kCashDividend), 0);
  EXPECT_GT(count(data, CorporateActionType::kCashMerger), 0);
  EXPECT_GT(count(data, CorporateActionType::kBankruptcy), 0);
  EXPECT_GT(std::ranges::count(data.statements, 1, &FinancialStatement::revision), 0);
  EXPECT_GT(data.tickers.size(), data.securities.size()) << "no renames";

  std::map<std::string, std::set<SecurityId>> owners;
  for (const auto& t : data.tickers) owners[t.ticker].insert(t.security);
  EXPECT_TRUE(std::ranges::any_of(owners, [](const auto& entry) {
    return entry.second.size() > 1;
  })) << "no ticker is reused";
}

TEST(SyntheticMarket, SeedDeterminesPrices) {
  SyntheticMarketConfig config;
  config.securities = 5;
  config.trading_days = 50;
  config.late_listing_share = 0;
  const auto closes = [&] {
    std::vector<double> result;
    for (const auto& bar : generate_synthetic_market(config).bars) result.push_back(bar.close);
    return result;
  };
  const auto first = closes();
  EXPECT_EQ(closes(), first);
  config.seed = 2;
  EXPECT_NE(closes(), first);
}

TEST(SyntheticMarket, CorporateActionsNeitherCreateNorDestroyValue) {
  const MarketData data = generate_synthetic_market(motionless());
  std::map<std::pair<SecurityId, Date>, std::vector<CorporateAction>> actions;
  for (const auto& a : data.actions) actions[{a.security, a.effective}].push_back(a);

  int checked = 0;
  for (std::size_t i = 1; i < data.bars.size(); ++i) {
    const PriceBar& before = data.bars[i - 1];
    const PriceBar& after = data.bars[i];
    if (before.security != after.security) continue;
    double shares = 1.0;
    double cash = 0.0;
    if (const auto found = actions.find({after.security, after.date}); found != actions.end()) {
      for (const auto& a : found->second) {  // Splits sort before dividends.
        if (a.type == CorporateActionType::kSplit) shares *= a.value;
        if (a.type == CorporateActionType::kCashDividend) cash += shares * a.value;
        ++checked;
      }
    }
    // Prices are rounded to 0.0001 per share.
    ASSERT_NEAR(shares * after.open + cash, before.close, 1e-4 * (shares + 1));
  }
  EXPECT_GT(checked, 100);
}

TEST(SyntheticMarket, MergerPaysTheFinalClose) {
  const MarketData data = generate_synthetic_market(eventful_config());
  std::map<SecurityId, double> final_close;
  for (const auto& bar : data.bars) final_close[bar.security] = bar.close;
  for (const auto& a : data.actions) {
    if (a.type == CorporateActionType::kCashMerger) {
      EXPECT_EQ(a.value, final_close[a.security]);
    }
  }
}

// Checked against prices: a company's value must not jump when a split falls near a publication.
TEST(SyntheticMarket, ShareCountsReflectSplitsUpToPublication) {
  const MarketData data = generate_synthetic_market(eventful_config());
  std::map<SecurityId, double> original;  // Shares before any split.
  int between = 0;                        // Splits after the quarter ended but before publication.
  for (const FinancialStatement& f : data.statements) {
    double ratio = 1;
    for (const CorporateAction& a : data.actions) {
      if (a.security != f.security || a.type != CorporateActionType::kSplit) continue;
      if (a.effective + kMarketOpen > f.known_at) continue;
      ratio *= a.value;
      if (a.effective > f.period_end) ++between;
    }
    const double shares = static_cast<double>(f.shares_outstanding) / ratio;
    const auto [known, inserted] = original.emplace(f.security, shares);
    ASSERT_NEAR(shares, known->second, 1e-6 * shares) << "security " << f.security.value;
  }
  EXPECT_GT(between, 5) << "nothing to tell the two dates apart";
}

TEST(SyntheticMarket, RestatementKeepsTheOriginalRow) {
  const MarketData data = generate_synthetic_market(eventful_config());
  std::map<std::pair<SecurityId, Date>, FinancialStatement> originals;
  for (const auto& f : data.statements) {
    if (f.revision == 0) {
      originals[{f.security, f.period_end}] = f;
      continue;
    }
    const auto original = originals.find({f.security, f.period_end});
    ASSERT_NE(original, originals.end());
    EXPECT_GT(f.known_at, original->second.known_at);
    EXPECT_NE(f.net_income, original->second.net_income);
  }
}

// t-statistic of the regression of 40-day returns on the signal read from published margins.
// Positions open at the first open after publication, as a real strategy could.
double signal_t_statistic(double strength, std::uint64_t seed) {
  SyntheticMarketConfig config;
  config.seed = seed;
  config.securities = 200;
  config.trading_days = 1000;
  config.signal_strength = strength;
  config.annual_split_probability = 0;
  config.dividend_payer_share = 0;
  config.annual_delisting_probability = 0;
  const MarketData data = generate_synthetic_market(config);

  std::vector<std::pair<double, double>> points;
  for (const auto& f : data.statements) {
    if (f.revision != 0) continue;
    const Date published = std::chrono::floor<std::chrono::days>(f.known_at);
    const auto entry =
        std::ranges::upper_bound(data.bars, std::pair{f.security, published}, {},
                                 [](const PriceBar& b) { return std::pair{b.security, b.date}; });
    if (data.bars.end() - entry < 40 || (entry + 39)->security != f.security) continue;
    const double signal = (f.net_income / f.revenue - kBaseNetMargin) / kMarginPerSignal;
    points.emplace_back(signal, std::log((entry + 39)->close / entry->open));
  }

  const auto n = static_cast<double>(points.size());
  double mean_x = 0, mean_y = 0, xx = 0, xy = 0, yy = 0;
  for (const auto& [x, y] : points) mean_x += x / n, mean_y += y / n;
  for (const auto& [x, y] : points) {
    xx += (x - mean_x) * (x - mean_x);
    xy += (x - mean_x) * (y - mean_y);
    yy += (y - mean_y) * (y - mean_y);
  }
  const double r = xy / std::sqrt(xx * yy);
  return r * std::sqrt((n - 2) / (1 - r * r));
}

TEST(SyntheticMarket, PlantedSignalPredictsReturns) {
  for (std::uint64_t seed = 1; seed <= 3; ++seed) {
    EXPECT_GT(signal_t_statistic(0.0005, seed), 5.0) << "seed " << seed;
  }
}

TEST(SyntheticMarket, PureNoiseIsUnpredictable) {
  for (std::uint64_t seed = 1; seed <= 3; ++seed) {
    EXPECT_LT(std::abs(signal_t_statistic(0.0, seed)), 3.5) << "seed " << seed;
  }
}

TEST(SyntheticMarket, RejectsBadConfigs) {
  const auto rejects = [](auto change) {
    SyntheticMarketConfig config;
    change(config);
    EXPECT_THROW(generate_synthetic_market(config), std::invalid_argument);
  };
  rejects([](auto& c) { c.securities = 0; });
  rejects([](auto& c) { c.trading_days = -1; });
  rejects([](auto& c) { c.signal_strength = std::nan(""); });
  rejects([](auto& c) { c.stock_volatility = -0.1; });
  rejects([](auto& c) { c.annual_split_probability = 1.5; });
}

}  // namespace
}  // namespace signalforge
