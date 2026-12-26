#include "signalforge/ranking.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

#include "market_fixtures.hpp"
#include "signalforge/strategy.hpp"

// Factors worked out by hand on small markets. The rules are in docs/ranking.md.

namespace signalforge {
namespace {

using enum CorporateActionType;

constexpr int kDays = 70;
constexpr int kLast = kDays - 1;

// Each quarter: revenue 100, net income 10, free cash flow 8, debt 50, equity 200, 1000 shares.
// The newest quarter ended on 2023-12-31, and everything was published on the first day.
void publish_year(HandMarket& market, std::uint32_t id, int quarters = 5) {
  using namespace std::chrono;
  const std::vector<Date> ends = {year{2022} / 12 / 31, year{2023} / 3 / 31, year{2023} / 6 / 30,
                                  year{2023} / 9 / 30, year{2023} / 12 / 31};
  for (auto i = ends.size() - static_cast<std::size_t>(quarters); i < ends.size(); ++i) {
    market.data().statements.push_back(
        {{id}, ends[i], 0, market.day(0) + kEveningRelease, 100, 10, 8, 50, 200, 1000});
  }
}

FinancialStatement& newest(HandMarket& market) { return market.data().statements.back(); }

std::vector<RankedSecurity> score(HandMarket& market, int day = kLast) {
  const PointInTimeStore store{market.data()};
  const MarketView view = store.as_of(market.day(day) + kDecisionCutoff);
  return score_factors(view, view.securities());
}

std::optional<double> value(const RankedSecurity& r, std::string_view name) {
  const auto found = std::ranges::find(kFactors, name, &Factor::name);
  EXPECT_NE(found, kFactors.end()) << name;
  return r.values.at(static_cast<std::size_t>(found - kFactors.begin()));
}

HandMarket one_stock() {
  HandMarket market{kDays};
  market.list(1, 10, 1000);
  publish_year(market, 1);
  return market;
}

void expect_value(HandMarket& market, std::string_view name, double expected) {
  const auto ranked = score(market);
  ASSERT_EQ(ranked.size(), 1U);
  const auto actual = value(ranked[0], name);
  ASSERT_TRUE(actual.has_value()) << name;
  EXPECT_NEAR(*actual, expected, 1e-12) << name;
}

TEST(Factors, Fundamentals) {
  HandMarket market = one_stock();
  newest(market).revenue = 150;
  newest(market).net_income = 24;
  // The year's revenue is 450, net income 54 and free cash flow 32.
  expect_value(market, "net_margin", 54.0 / 450);
  expect_value(market, "revenue_growth", 0.5);
  expect_value(market, "earnings_growth", 0.14);
  expect_value(market, "return_on_equity", 54.0 / 200);
  expect_value(market, "cash_flow_margin", 32.0 / 450);
  expect_value(market, "low_debt", -0.25);
}

TEST(Factors, Valuation) {
  HandMarket market = one_stock();
  // Market value is 10 * 1000.
  expect_value(market, "earnings_yield", 0.004);
  expect_value(market, "sales_yield", 0.04);
  expect_value(market, "cash_flow_yield", 0.0032);
}

TEST(Factors, SplitDoesNotChangeAnything) {
  HandMarket market = one_stock();
  market.reprice(1, 40, 5);
  for (int day = 40; day < kDays; ++day) market.bar(1, day).volume = 2000;
  market.act(1, kSplit, 40, 2);
  expect_value(market, "earnings_yield", 0.004);
  expect_value(market, "return_63d", 0);
  expect_value(market, "low_volatility", 0);
  expect_value(market, "low_drawdown", 0);
  expect_value(market, "liquidity", 10'000);
}

TEST(Factors, SplitAlreadyInTheShareCountIsNotAppliedAgain) {
  HandMarket market = one_stock();
  market.reprice(1, 40, 5);
  market.act(1, kSplit, 40, 2);
  // Republished on the evening of the split with the new share count.
  FinancialStatement restated = newest(market);
  restated.revision = 1;
  restated.known_at = market.day(40) + kEveningRelease;
  restated.shares_outstanding = 2000;
  market.data().statements.push_back(restated);
  expect_value(market, "earnings_yield", 0.004);

  // A statement known at midnight, before the split at that day's open, has the old count.
  newest(market).known_at = market.day(40);
  newest(market).shares_outstanding = 1000;
  expect_value(market, "earnings_yield", 0.004);
}

TEST(Factors, AnnouncedSplitHasNoEffectYet) {
  HandMarket market = one_stock();
  market.reprice(1, kLast, 5);
  market.act(1, kSplit, kLast, 2);
  const auto ranked = score(market, kLast - 1);
  ASSERT_EQ(ranked.size(), 1U);
  EXPECT_NEAR(value(ranked[0], "earnings_yield").value(), 0.004, 1e-12);
}

TEST(Factors, Momentum) {
  HandMarket market = one_stock();
  market.reprice(1, kLast - 30, 20);
  market.reprice(1, kLast - 10, 15);
  market.reprice(1, kLast - 2, 18);
  expect_value(market, "return_5d", 0.2);
  expect_value(market, "return_21d", -0.1);
  expect_value(market, "return_63d", 0.8);
  // The last 50 closes are 19 at 10, 20 at 20, 8 at 15 and 3 at 18.
  expect_value(market, "trend_50d", 18 / ((19 * 10 + 20 * 20 + 8 * 15 + 3 * 18) / 50.0) - 1);
  // The last 14 days hold a fall of 25% and a rise of 20%.
  expect_value(market, "rsi_14d", 100 * 0.2 / 0.45);
  expect_value(market, "low_drawdown", -0.25);
}

// A return over n days includes the change n - 1 days ago, but not the one before it.
TEST(Factors, WindowsHaveTheirExactLength) {
  const auto with_change = [](int days_ago, std::string_view name) {
    HandMarket market = one_stock();
    market.reprice(1, kLast - days_ago, 20);
    return value(score(market)[0], name).value();
  };
  for (const auto& [name, days] :
       {std::pair{"return_5d", 5}, {"return_21d", 21}, {"return_63d", 63}}) {
    EXPECT_NEAR(with_change(days - 1, name), 1, 1e-12) << name;
    EXPECT_NEAR(with_change(days, name), 0, 1e-12) << name;
  }
  EXPECT_EQ(with_change(13, "rsi_14d"), 100);
  EXPECT_EQ(with_change(14, "rsi_14d"), 50);
}

TEST(Factors, DividendsCountAsReturn) {
  HandMarket market = one_stock();
  market.reprice(1, kLast - 3, 9);
  market.act(1, kCashDividend, kLast - 3, 1);
  expect_value(market, "return_5d", 0);
  expect_value(market, "low_drawdown", 0);
}

TEST(Factors, BetaMeasuresMovementWithTheMarket) {
  HandMarket market{kDays};
  for (std::uint32_t id = 1; id <= 3; ++id) {
    market.list(id, 100, 1000);
    publish_year(market, id);
  }
  // On two days, returns are 0%, 10% and 20%, then 0%, -10% and -20%. The market is their mean.
  market.reprice(2, 60, 110);
  market.reprice(2, 65, 99);
  market.reprice(3, 60, 120);
  market.reprice(3, 65, 96);
  const auto ranked = score(market);
  ASSERT_EQ(ranked.size(), 3U);
  EXPECT_NEAR(value(ranked[0], "low_beta").value(), 0, 1e-12);
  EXPECT_NEAR(value(ranked[1], "low_beta").value(), -1, 1e-12);
  EXPECT_NEAR(value(ranked[2], "low_beta").value(), -2, 1e-12);
}

TEST(Factors, AreMissingWhenTheyMakeNoSense) {
  HandMarket market = one_stock();
  EXPECT_FALSE(value(score(market)[0], "low_beta")) << "the market never moved";
  newest(market).shareholders_equity = -10;
  EXPECT_FALSE(value(score(market)[0], "return_on_equity"));
  EXPECT_FALSE(value(score(market)[0], "low_debt"));
  newest(market).shares_outstanding = 0;
  EXPECT_FALSE(value(score(market)[0], "earnings_yield"));

  HandMarket short_history{kDays};
  short_history.list(1, 10, 1000);
  publish_year(short_history, 1, 4);
  const auto ranked = score(short_history);
  ASSERT_EQ(ranked.size(), 1U);
  EXPECT_FALSE(value(ranked[0], "revenue_growth"));
  EXPECT_FALSE(value(ranked[0], "earnings_growth"));
  EXPECT_TRUE(value(ranked[0], "net_margin"));
}

TEST(Factors, UseTheLatestRevisionKnownAtTheTime) {
  HandMarket market = one_stock();
  FinancialStatement restated = newest(market);
  restated.revision = 1;
  restated.known_at = market.day(67) + kEveningRelease;
  restated.net_income = 50;
  market.data().statements.push_back(restated);
  EXPECT_NEAR(value(score(market, 66)[0], "net_margin").value(), 0.1, 1e-12);
  EXPECT_NEAR(value(score(market, 67)[0], "net_margin").value(), 0.2, 1e-12);
}

TEST(ScoreFactors, LeavesOutStocksWithoutEnoughData) {
  HandMarket market = one_stock();
  EXPECT_EQ(score(market, 63).size(), 1U);
  EXPECT_EQ(score(market, 62).size(), 0U) << "only 63 bars";

  auto& statements = market.data().statements;
  const auto complete = statements;
  statements.erase(statements.begin() + 2);
  EXPECT_EQ(score(market).size(), 0U) << "a quarter is missing";

  statements = {complete.begin() + 1, complete.end()};
  EXPECT_EQ(score(market).size(), 1U);
  statements = {complete.begin() + 2, complete.end()};
  EXPECT_EQ(score(market).size(), 0U) << "only three quarters";
}

TEST(ScoreFactors, LeavesOutStaleStatements) {
  // The newest quarter ended on 2023-12-31. 200 days later is 2024-07-18, a Thursday.
  HandMarket market{140};
  market.list(1, 10, 1000);
  publish_year(market, 1);
  const Date limit{std::chrono::year{2024} / 7 / 18};
  const auto& calendar = market.data().calendar;
  const auto day = static_cast<int>(std::ranges::find(calendar, limit) - calendar.begin());
  ASSERT_EQ(market.day(day), limit);
  EXPECT_EQ(score(market, day).size(), 1U);
  EXPECT_EQ(score(market, day + 1).size(), 0U);
}

TEST(ScoreFactors, ComparesWithinLargeSectorsOnly) {
  // 10 stocks in one sector and 2 in another. Net margin rises with the id.
  HandMarket market{kDays};
  for (std::uint32_t id = 1; id <= 12; ++id) {
    market.list(id, 10, 1000);
    if (id > 10) market.data().securities.back().sector = "Healthcare";
    publish_year(market, id);
    newest(market).net_income = id;
  }
  const auto ranked = score(market);
  ASSERT_EQ(ranked.size(), 12U);
  EXPECT_NEAR(ranked[0].percentiles[0], 0, 1e-12);
  EXPECT_NEAR(ranked[9].percentiles[0], 100, 1e-12) << "best of its sector";
  EXPECT_NEAR(ranked[10].percentiles[0], 100.0 * 10 / 11, 1e-12) << "sector too small";
  EXPECT_NEAR(ranked[11].percentiles[0], 100, 1e-12);
  EXPECT_EQ(ranked[0].percentiles[6], 50) << "equal returns";
}

TEST(Percentiles, HandleTiesAndGaps) {
  const std::vector<std::optional<double>> values = {3, 1, std::nullopt, 3, 9};
  EXPECT_EQ(percentiles(values), (std::vector<double>{50, 0, 50, 50, 100}));
  EXPECT_EQ(percentiles(std::vector<std::optional<double>>{7}), std::vector<double>{50});
}

TEST(RankCorrelation, ComparesOrderOnly) {
  const std::vector<double> a = {1, 2, 3, 4};
  EXPECT_NEAR(rank_correlation(a, std::vector<double>{1, 10, 100, 1000}), 1, 1e-12);
  EXPECT_NEAR(rank_correlation(a, std::vector<double>{4, 3, 2, 1}), -1, 1e-12);
  EXPECT_NEAR(rank_correlation(a, std::vector<double>{2, 1, 4, 3}), 0.6, 1e-12);
  EXPECT_EQ(rank_correlation(a, std::vector<double>{5, 5, 5, 5}), 0);
}

TEST(CompositeScore, WeighsTheGroups) {
  // The specification's own example, without news.
  EXPECT_NEAR(composite_score({85, 72, 91, 80}, {30, 25, 20, 10}), (25.5 + 18 + 18.2 + 8) / 0.85,
              1e-9);
  EXPECT_EQ(composite_score({10, 20, 30, 40}, {0, 0, 1, 0}), 30);
}

double followed(HandMarket& market, int decided, int now) {
  const PointInTimeStore store{market.data()};
  return return_since(store.as_of(market.day(now) + kDecisionCutoff), {1}, market.day(decided));
}

TEST(ReturnSince, StartsAtTheNextOpen) {
  HandMarket market{10};
  market.list(1, 10, 1000);
  market.reprice(1, 3, 20);
  market.reprice(1, 5, 30);
  EXPECT_NEAR(followed(market, 2, 4), 0, 1e-12);
  EXPECT_NEAR(followed(market, 2, 6), 0.5, 1e-12);
  EXPECT_NEAR(followed(market, 1, 6), 2, 1e-12);
}

TEST(ReturnSince, IncludesCorporateActions) {
  const auto with = [](CorporateActionType type, int day, double amount) {
    HandMarket market{10};
    market.list(1, 10, 1000);
    market.act(1, type, day, amount);
    return followed(market, 2, 8);
  };
  EXPECT_NEAR(with(kCashDividend, 5, 1), 0.1, 1e-12);
  EXPECT_NEAR(with(kCashDividend, 3, 1), 0, 1e-12) << "bought after it was paid";
  EXPECT_NEAR(with(kSplit, 5, 2), 1, 1e-12);
  EXPECT_NEAR(with(kCashMerger, 5, 12), 0.2, 1e-12);
  EXPECT_NEAR(with(kBankruptcy, 5, 0), -1, 1e-12);
  EXPECT_NEAR(with(kCashMerger, 3, 12), 0.2, 1e-12) << "never traded again";
}

TEST(MakeRanker, RejectsBadConfigs) {
  const auto rejects = [](auto change) {
    StrategyConfig config;
    change(config);
    EXPECT_THROW(make_ranker(config), std::invalid_argument);
  };
  rejects([](auto& c) { c.weights = {0, 0, 0, 0}; });
  rejects([](auto& c) { c.weights = {1, -1, 1, 1}; });
  rejects([](auto& c) { c.weights = {1, std::nan(""), 1, 1}; });
  rejects([](auto& c) { c.min_training_periods = 0; });
}

}  // namespace
}  // namespace signalforge
