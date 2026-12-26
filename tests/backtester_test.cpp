#include "signalforge/backtester.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

#include "market_fixtures.hpp"

// Cases small enough to work out by hand. Unless a test says otherwise, the engine decides once,
// on the first evening, to put all 1000 of its cash into security 1 at 10 a share.

namespace signalforge {
namespace {

using enum CorporateActionType;

BacktestConfig simple_config() {
  BacktestConfig config;
  config.initial_cash = 1000;
  config.positions = 1;
  config.rebalance_days = 1000;
  config.cash_buffer = 0;
  config.half_spread = 0;
  config.impact = 0;
  config.max_participation = 1;
  config.volume_window = 1;
  config.min_dollar_volume = 0;
  return config;
}

// Prefers low ids.
std::optional<double> first_listed(const MarketView&, SecurityId id) {
  return -static_cast<double>(id.value);
}

HandMarket flat_market() {
  HandMarket market{6};
  market.list(1, 10, 1000);
  return market;
}

BacktestResult run(HandMarket& market, const BacktestConfig& config = simple_config(),
                   const Scorer& scorer = first_listed) {
  return run_backtest(PointInTimeStore{market.data()}, scorer, config);
}

TEST(Backtester, TradesAtTheNextOpen) {
  HandMarket market = flat_market();
  market.bar(1, 1) = {{1}, market.day(1), 8, 13, 7, 12, 1000, market.day(1) + kMarketClose};
  const auto result = run(market);
  ASSERT_EQ(result.orders.size(), 1U);
  EXPECT_EQ(result.orders[0].decided, market.day(0));
  EXPECT_EQ(result.orders[0].shares, 100);
  ASSERT_EQ(result.fills.size(), 1U);
  EXPECT_EQ(result.fills[0].date, market.day(1));
  EXPECT_EQ(result.fills[0].price, 8);
  EXPECT_EQ(result.days[0].equity, 1000);
  EXPECT_EQ(result.days[1].cash, 200);
  EXPECT_EQ(result.days[1].equity, 1400);
}

TEST(Backtester, ChargesSpreadAndImpact) {
  HandMarket market = flat_market();
  market.reprice(1, 3, 20);
  BacktestConfig config = simple_config();
  config.half_spread = 0.01;
  config.impact = 0.1;
  config.max_participation = 0.04;
  config.rebalance_days = 2;
  // Buys 4% of 1000 shares, so impact is 0.1 * sqrt(0.04) = 0.02 on top of the 0.01 spread. The
  // security then loses its score, and everything is sold.
  const auto result = run(market, config, [&](const MarketView& view, SecurityId) {
    return view.cutoff() < market.day(2) + kMarketOpen ? std::optional{1.0} : std::nullopt;
  });
  ASSERT_EQ(result.fills.size(), 2U);
  EXPECT_EQ(result.fills[0].shares, 40);
  EXPECT_DOUBLE_EQ(result.fills[0].price, 10 * 1.03);
  EXPECT_EQ(result.fills[1].shares, -40);
  EXPECT_DOUBLE_EQ(result.fills[1].price, 20 * 0.97);
  const auto summary = summarize(result, config.initial_cash);
  EXPECT_NEAR(summary.costs, 40 * 0.3 + 40 * 0.6, 1e-9);
  EXPECT_NEAR(summary.traded_value, 40 * 10 + 40 * 20, 1e-9);
}

TEST(Backtester, ShrinksBuysToTheCashAvailable) {
  HandMarket market = flat_market();
  market.reprice(1, 1, 15);
  const auto result = run(market);
  ASSERT_EQ(result.fills.size(), 1U);
  EXPECT_EQ(result.fills[0].shares, 66);
  EXPECT_EQ(result.days[1].cash, 10);
}

TEST(Backtester, SplitCreatesNoProfit) {
  HandMarket market = flat_market();
  market.reprice(1, 3, 2.5);
  market.act(1, kSplit, 3, 4);
  const auto result = run(market);
  ASSERT_EQ(result.actions.size(), 1U);
  EXPECT_EQ(result.actions[0].shares_after, 400);
  for (const auto& day : result.days) EXPECT_EQ(day.equity, 1000);
}

TEST(Backtester, SplitRescalesQueuedOrders) {
  HandMarket market = flat_market();
  market.reprice(1, 1, 5);
  market.act(1, kSplit, 1, 2);
  const auto result = run(market);
  ASSERT_EQ(result.fills.size(), 1U);
  EXPECT_EQ(result.fills[0].shares, 200);
  EXPECT_EQ(result.days.back().equity, 1000);
}

TEST(Backtester, ReverseSplitPaysForTheFraction) {
  HandMarket market = flat_market();
  market.reprice(1, 3, 80);
  market.act(1, kSplit, 3, 0.125);  // 100 shares become 12.5.
  const auto result = run(market);
  ASSERT_EQ(result.actions.size(), 1U);
  EXPECT_EQ(result.actions[0].shares_after, 12);
  EXPECT_EQ(result.actions[0].cash, 40);
  EXPECT_EQ(result.days.back().equity, 1000);
}

TEST(Backtester, DividendCreatesNoProfit) {
  HandMarket market = flat_market();
  market.reprice(1, 3, 9);
  market.act(1, kCashDividend, 3, 1);
  const auto result = run(market);
  EXPECT_EQ(result.days.back().cash, 100);
  EXPECT_EQ(result.days.back().equity, 1000);
}

TEST(Backtester, BuyingOnTheExDateEarnsNoDividend) {
  HandMarket market = flat_market();
  market.act(1, kCashDividend, 1, 1);
  const auto result = run(market);
  EXPECT_TRUE(result.actions.empty());
  EXPECT_EQ(result.days.back().equity, 1000);
}

TEST(Backtester, MergerPaysCash) {
  HandMarket market = flat_market();
  market.act(1, kCashMerger, 3, 12);
  const auto result = run(market);
  EXPECT_EQ(result.days.back().cash, 1200);
  EXPECT_EQ(result.days.back().holdings, 0);
}

TEST(Backtester, BankruptcyLosesTheConfiguredShare) {
  for (const auto& [loss, left] : {std::pair{0.0, 1000.0}, {0.25, 750.0}, {1.0, 0.0}}) {
    HandMarket market = flat_market();
    market.act(1, kBankruptcy, 3, 0);
    BacktestConfig config = simple_config();
    config.delisting_loss = loss;
    EXPECT_EQ(run(market, config).days.back().equity, left) << "loss " << loss;
  }
}

TEST(Backtester, DropsOrdersForADelistedSecurity) {
  HandMarket market = flat_market();
  market.act(1, kBankruptcy, 1, 0);
  // Announced after that evening's decision, so the order is already queued.
  market.data().actions[0].known_at = market.day(1) + std::chrono::hours{8};
  const auto result = run(market);
  EXPECT_EQ(result.orders.size(), 1U);
  EXPECT_TRUE(result.fills.empty());
  EXPECT_EQ(result.days.back().cash, 1000);
}

TEST(Backtester, AvoidsSecuritiesWithAnAnnouncedDelisting) {
  HandMarket market = flat_market();
  market.list(2, 10, 1000);
  market.act(1, kCashMerger, 4, 10);
  market.data().actions[0].known_at = market.day(0) + kEveningRelease;
  const auto result = run(market);
  ASSERT_EQ(result.orders.size(), 1U);
  EXPECT_EQ(result.orders[0].security, SecurityId{2});
}

TEST(Backtester, TickerChangeHasNoEffect) {
  HandMarket market = flat_market();
  const auto before = run(market);
  market.data().tickers = {{{1}, "OLD", market.day(0), market.day(2)},
                           {{1}, "NEW", market.day(2), {}}};
  const auto after = run(market);
  ASSERT_EQ(after.fills.size(), 1U);
  EXPECT_EQ(after.fills[0].shares, before.fills[0].shares);
  EXPECT_EQ(after.days.back().equity, before.days.back().equity);
}

TEST(Backtester, HandlesDaysWithoutTrading) {
  HandMarket market = flat_market();
  market.remove_bar(1, 1);
  EXPECT_TRUE(run(market).fills.empty()) << "filled without an open";

  market = flat_market();
  market.remove_bar(1, 3);
  BacktestConfig config = simple_config();
  config.rebalance_days = 1;
  const auto result = run(market, config);
  EXPECT_EQ(result.days[3].holdings, 1000) << "not valued at the last close";
  EXPECT_EQ(result.fills.size(), 1U) << "sold a holding because it did not trade";
}

TEST(Backtester, AppliesEligibilityLimits) {
  HandMarket market = flat_market();
  const auto orders = [&](auto change) {
    BacktestConfig config = simple_config();
    change(config);
    return run(market, config).orders.size();
  };
  EXPECT_EQ(orders([](auto&) {}), 1U);
  EXPECT_EQ(orders([](auto& c) { c.min_price = 10.5; }), 0U);
  EXPECT_EQ(orders([](auto& c) { c.min_dollar_volume = 10'001; }), 0U);
  EXPECT_EQ(orders([](auto& c) { c.volume_window = 2; }), 0U);
}

TEST(Backtester, WaitsForTheWarmUp) {
  HandMarket market = flat_market();
  BacktestConfig config = simple_config();
  config.warmup_days = 2;
  config.rebalance_days = 3;
  const auto result = run(market, config);
  ASSERT_EQ(result.orders.size(), 1U);
  EXPECT_EQ(result.orders[0].decided, market.day(2));
}

TEST(Backtester, HoldsEverythingWhenAsked) {
  HandMarket market = flat_market();
  market.list(2, 10, 1000);
  market.list(3, 10, 1000);
  BacktestConfig config = simple_config();
  config.hold_all = true;
  const auto result = run(market, config);
  ASSERT_EQ(result.fills.size(), 3U);
  for (const Fill& fill : result.fills) EXPECT_EQ(fill.shares, 33);
}

TEST(Backtester, RejectsARankerThatLosesSecurities) {
  HandMarket market = flat_market();
  const Ranker broken = [](const MarketView&, std::span<const SecurityId>) {
    return std::vector<std::optional<double>>{};
  };
  EXPECT_THROW(run_backtest(PointInTimeStore{market.data()}, broken, simple_config()),
               std::logic_error);
}

TEST(Backtester, IgnoresUnusableScores) {
  HandMarket market = flat_market();
  const auto result = run(market, simple_config(), [](const MarketView&, SecurityId) {
    return std::optional{std::numeric_limits<double>::quiet_NaN()};
  });
  EXPECT_TRUE(result.orders.empty());
}

TEST(Backtester, RejectsBadConfigs) {
  HandMarket market = flat_market();
  const auto rejects = [&](auto change) {
    BacktestConfig config = simple_config();
    change(config);
    EXPECT_THROW(run(market, config), std::invalid_argument);
  };
  rejects([](auto& c) { c.initial_cash = 0; });
  rejects([](auto& c) { c.initial_cash = std::nan(""); });
  rejects([](auto& c) { c.positions = 0; });
  rejects([](auto& c) { c.rebalance_days = 0; });
  rejects([](auto& c) { c.warmup_days = -1; });
  rejects([](auto& c) { c.cash_buffer = 1; });
  rejects([](auto& c) { c.impact = 1; });
  rejects([](auto& c) { c.max_participation = 0; });
  rejects([](auto& c) { c.delisting_loss = 1.1; });
  rejects([](auto& c) { c.volume_window = 0; });
  rejects([](auto& c) { c.min_price = -1; });
}

TEST(NetMarginScore, UsesTheFiguresKnownAtTheTime) {
  HandMarket market = flat_market();
  FinancialStatement f;
  f.security = {1};
  f.revenue = 100;
  const Date older{std::chrono::year{2023} / 9 / 30};
  const Date newer{std::chrono::year{2023} / 12 / 31};
  const auto publish = [&](Date period_end, int revision, int day, double net_income) {
    f.period_end = period_end;
    f.revision = revision;
    f.known_at = market.day(day) + kEveningRelease;
    f.net_income = net_income;
    market.data().statements.push_back(f);
  };
  publish(older, 0, 0, 5);
  publish(newer, 0, 1, 10);
  publish(older, 1, 2, 7);  // Restates the older quarter, so the score must not change.
  publish(newer, 1, 3, 12);
  const PointInTimeStore store{market.data()};
  const auto score = [&](int day) {
    return net_margin_score(store.as_of(market.day(day) + kDecisionCutoff), {1});
  };
  EXPECT_EQ(net_margin_score(store.as_of(market.day(0) + kMarketClose), {1}), std::nullopt);
  EXPECT_EQ(score(0), 0.05);
  EXPECT_EQ(score(1), 0.10);
  EXPECT_EQ(score(2), 0.10);
  EXPECT_EQ(score(3), 0.12);
}

TEST(Summary, MeasuresReturnAndDrawdown) {
  BacktestResult result;
  for (const double equity : {100.0, 120.0, 90.0, 110.0}) {
    result.days.push_back({{}, equity, 0, equity});
  }
  const auto summary = summarize(result, 100);
  EXPECT_NEAR(summary.total_return, 0.1, 1e-12);
  EXPECT_NEAR(summary.max_drawdown, 0.25, 1e-12);
  EXPECT_GT(summary.annual_volatility, 0);
  EXPECT_NEAR(summary.annual_return, std::pow(1.1, 252.0 / 4) - 1, 1e-9);

  result.fills.push_back({{}, {1}, 10, 21, 21});
  // Skips the first day. Trades 210 against a mean equity of 320 / 3 over 3 days.
  const auto later = summarize(result, 100, 1);
  EXPECT_NEAR(later.turnover, 0.5 * 210 / (320.0 / 3) * 252 / 3, 1e-9);
}

}  // namespace
}  // namespace signalforge
