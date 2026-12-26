#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "market_fixtures.hpp"
#include "signalforge/backtest_export.hpp"
#include "signalforge/backtester.hpp"
#include "signalforge/random.hpp"
#include "signalforge/strategy.hpp"
#include "signalforge/validation.hpp"

// Properties that must hold on whole synthetic markets.

namespace signalforge {
namespace {

using enum CorporateActionType;

BacktestConfig free_trading() {
  BacktestConfig config;
  config.half_spread = 0;
  config.impact = 0;
  config.delisting_loss = 0;
  return config;
}

// Rebuilds cash and share counts from the ledger alone, then values them from the raw bars.
TEST(BacktestAccounting, LedgerExplainsEveryDay) {
  for (std::uint64_t seed = 1; seed <= 3; ++seed) {
    SyntheticMarketConfig market = eventful_config();
    market.seed = seed;
    const MarketData data = generate_synthetic_market(market);
    const BacktestConfig config;
    const auto result = run_backtest(PointInTimeStore{data}, net_margin_score, config);
    ASSERT_GT(result.fills.size(), 500U);
    for (const auto type : {kSplit, kCashDividend, kCashMerger, kBankruptcy}) {
      EXPECT_GT(std::ranges::count(result.actions, type, &ActionEffect::type), 0);
    }

    std::map<std::pair<Date, SecurityId>, double> closes;
    for (const auto& b : data.bars) closes[{b.date, b.security}] = b.close;
    double cash = config.initial_cash;
    std::map<SecurityId, std::int64_t> shares;
    auto action = result.actions.begin();
    auto fill = result.fills.begin();
    for (const DailyValue& day : result.days) {
      for (; action != result.actions.end() && action->date == day.date; ++action) {
        ASSERT_EQ(shares[action->security], action->shares_before);
        shares[action->security] = action->shares_after;
        cash += action->cash;
      }
      for (; fill != result.fills.end() && fill->date == day.date; ++fill) {
        shares[fill->security] += fill->shares;
        ASSERT_GE(shares[fill->security], 0);
        cash -= static_cast<double>(fill->shares) * fill->price;
      }
      double holdings = 0;
      for (const auto& [id, count] : shares) {
        if (count != 0) holdings += static_cast<double>(count) * closes.at({day.date, id});
      }
      ASSERT_GE(day.cash, 0);
      ASSERT_NEAR(day.cash, cash, 1e-4) << format_date(day.date);
      ASSERT_NEAR(day.holdings, holdings, 1e-4) << format_date(day.date);
      ASSERT_EQ(day.equity, day.cash + day.holdings);
    }
    EXPECT_EQ(action, result.actions.end());
    EXPECT_EQ(fill, result.fills.end());
  }
}

// With no price movement, no costs and no delisting loss there is nothing to gain or lose.
TEST(BacktestAccounting, CorporateActionsCreateNoProfit) {
  SyntheticMarketConfig market = eventful_config();
  market.market_volatility = 0;
  market.stock_volatility = 0;
  market.signal_strength = 0;
  const auto config = free_trading();
  const auto result =
      run_backtest(PointInTimeStore{generate_synthetic_market(market)}, net_margin_score, config);
  ASSERT_GT(result.actions.size(), 100U);
  for (const DailyValue& day : result.days) {
    // Prices are rounded to 0.0001 a share, and holdings cost at least 1 a share.
    ASSERT_NEAR(day.equity, config.initial_cash, 2e-4 * config.initial_cash)
        << format_date(day.date);
  }
}

// Replaces everything that was not yet known on the evening of `last` with something else.
MarketData scramble_after(const MarketData& original, Date last, std::uint64_t seed) {
  const Timestamp cutoff = last + kDecisionCutoff;
  Random random{seed};
  MarketData data = original;

  // Some securities that would have carried on now go bankrupt, after all announced actions.
  const auto next = std::ranges::upper_bound(data.calendar, last);
  if (data.calendar.end() - next > 20) {
    for (Security& s : data.securities) {
      if (s.delisted || s.listed > last || !random.chance(0.3)) continue;
      const Date end = next[random.integer(15, data.calendar.end() - next - 1)];
      auto ticker = std::ranges::find_if(
          data.tickers, [&](const TickerPeriod& t) { return t.security == s.id && !t.to; });
      if (ticker->from >= end) continue;
      ticker->to = s.delisted = end;
      std::erase_if(data.bars,
                    [&](const PriceBar& b) { return b.security == s.id && b.date >= end; });
      std::erase_if(data.actions, [&](const CorporateAction& a) {
        return a.security == s.id && a.effective >= end;
      });
      data.actions.push_back(
          {s.id, kBankruptcy, end, 0, end - std::chrono::days{1} + kEveningRelease});
    }
    std::ranges::sort(data.actions, [](const CorporateAction& a, const CorporateAction& b) {
      return std::tie(a.security, a.effective, a.type) < std::tie(b.security, b.effective, b.type);
    });
  }

  std::erase_if(data.bars,
                [&](const PriceBar& b) { return b.known_at > cutoff && random.chance(0.1); });
  for (PriceBar& b : data.bars) {
    if (b.known_at <= cutoff) continue;
    b.open = random.uniform(1, 500);
    b.close = random.uniform(1, 500);
    b.high = std::max(b.open, b.close) * 1.1;
    b.low = std::min(b.open, b.close) * 0.9;
    b.volume = random.integer(1, 10'000'000);
  }
  const auto ends_trading = [](const CorporateAction& a) {
    return a.type == kCashMerger || a.type == kBankruptcy;
  };
  std::erase_if(data.actions, [&](const CorporateAction& a) {
    return a.known_at > cutoff && !ends_trading(a) && random.chance(0.5);
  });
  for (CorporateAction& a : data.actions) {
    if (a.known_at <= cutoff) continue;
    if (ends_trading(a)) a.type = random.chance(0.5) ? kCashMerger : kBankruptcy;
    a.value = random.uniform(0.1, 5);
  }
  for (FinancialStatement& f : data.statements) {
    if (f.known_at <= cutoff) continue;
    f.revenue = random.uniform(1, 1e9);
    f.net_income = random.uniform(-1e9, 1e9);
    f.free_cash_flow = random.uniform(-1e9, 1e9);
    f.total_debt = random.uniform(0, 1e9);
    f.shareholders_equity = random.uniform(-1e8, 1e9);
    f.shares_outstanding = random.integer(1, 1'000'000'000);
  }
  return data;
}

struct SplitTables {
  std::string until;  // Everything the run produced up to and including a date.
  std::string after;
};

SplitTables split_at(BacktestResult result, Date last) {
  BacktestResult after = result;
  const auto cut = [&](auto member, auto date) {
    std::erase_if(result.*member, [&](const auto& row) { return row.*date > last; });
    std::erase_if(after.*member, [&](const auto& row) { return row.*date <= last; });
  };
  cut(&BacktestResult::orders, &Order::decided);
  cut(&BacktestResult::fills, &Fill::date);
  cut(&BacktestResult::actions, &ActionEffect::date);
  cut(&BacktestResult::days, &DailyValue::date);
  const auto join = [](const BacktestResult& r) {
    const BacktestTables t = to_csv(r);
    return t.orders + t.fills + t.actions + t.days;
  };
  return {join(result), join(after)};
}

TEST(FutureScramble, LeavesThePastByteIdentical) {
  const MarketData data = generate_synthetic_market(eventful_config());
  BacktestConfig config;
  config.rebalance_days = 3;
  const auto original = run_backtest(PointInTimeStore{data}, net_margin_score, config);
  // Fifteen consecutive days pair every weekday with every position relative to a rebalance. A leak
  // of one day would not show on a Friday, because nothing happens on Saturday.
  std::vector<int> days_to_try = {0, 1, 200, 998};
  for (int day = 500; day < 515; ++day) days_to_try.push_back(day);
  for (const int day : days_to_try) {
    const Date last = data.calendar[static_cast<std::size_t>(day)];
    const MarketData scrambled = scramble_after(data, last, static_cast<std::uint64_t>(day));
    ASSERT_EQ(validate(scrambled), std::vector<std::string>{}) << "day " << day;
    const auto rerun = run_backtest(PointInTimeStore{scrambled}, net_margin_score, config);
    const SplitTables before = split_at(original, last);
    const SplitTables now = split_at(rerun, last);
    EXPECT_TRUE(before.until == now.until) << "the future changed the past at day " << day;
    EXPECT_FALSE(before.after == now.after) << "the scramble changed nothing at day " << day;
  }
}

TEST(FutureScramble, LeavesPastRankingsByteIdentical) {
  const MarketData data = generate_synthetic_market(eventful_config());
  BacktestConfig config;
  config.rebalance_days = 3;
  for (const auto kind : {StrategyKind::kRanking, StrategyKind::kWalkForward}) {
    StrategyConfig strategy;
    strategy.kind = kind;
    const auto run = [&](const MarketData& market) {
      return run_backtest(PointInTimeStore{market}, make_ranker(strategy), config);
    };
    const auto original = run(data);
    for (int day = 700; day < 715; ++day) {
      const Date last = data.calendar[static_cast<std::size_t>(day)];
      const auto rerun = run(scramble_after(data, last, static_cast<std::uint64_t>(day)));
      const SplitTables before = split_at(original, last);
      const SplitTables now = split_at(rerun, last);
      EXPECT_TRUE(before.until == now.until) << "the future changed the past at day " << day;
      EXPECT_FALSE(before.after == now.after) << "the scramble changed nothing at day " << day;
    }
  }
}

// The tests above are only worth something if they catch a strategy that cheats.
TEST(FutureScramble, CatchesAStrategyThatPeeks) {
  const MarketData data = generate_synthetic_market(eventful_config());
  const Date last = data.calendar[500];
  const auto run_peeking = [&](const MarketData& market) {
    const PointInTimeStore store{market};
    // Scores by tomorrow's open.
    const Scorer peek = [&](const MarketView& view, SecurityId id) -> std::optional<double> {
      const Date today = std::chrono::floor<std::chrono::days>(view.cutoff());
      const auto next = std::ranges::upper_bound(market.calendar, today);
      if (next == market.calendar.end()) return std::nullopt;
      const PriceBar* bar = store.bar_on(id, *next);
      return bar ? std::optional{bar->open} : std::nullopt;
    };
    return split_at(run_backtest(store, peek, {}), last).until;
  };
  EXPECT_FALSE(run_peeking(data) == run_peeking(scramble_after(data, last, 1)));
}

// Mean daily return of the best-scored stocks over the whole eligible market, before costs, in
// standard errors.
double excess_return_t_statistic(double signal, std::uint64_t seed) {
  SyntheticMarketConfig market;
  market.seed = seed;
  market.securities = 200;
  market.trading_days = 1000;
  market.signal_strength = signal;
  const PointInTimeStore store{generate_synthetic_market(market)};

  BacktestConfig config = free_trading();
  const auto picks = run_backtest(store, net_margin_score, config);
  config.positions = market.securities;
  config.initial_cash = 1e7;  // Enough that whole shares don't distort small holdings.
  config.max_participation = 1;
  const auto everything = run_backtest(store, net_margin_score, config);

  std::vector<double> excess;
  for (std::size_t i = 1; i < picks.days.size(); ++i) {
    const auto invested_return = [&](const BacktestResult& r) {
      // Cash is excluded, because the two portfolios hold different amounts of it.
      const double change = r.days[i].equity - r.days[i - 1].equity;
      return r.days[i - 1].holdings > 0 ? change / r.days[i - 1].holdings : 0.0;
    };
    // The first statements arrive during the first quarter.
    if (i > 100) excess.push_back(invested_return(picks) - invested_return(everything));
  }
  const auto n = static_cast<double>(excess.size());
  double mean = 0, variance = 0;
  for (const double x : excess) mean += x / n;
  for (const double x : excess) variance += (x - mean) * (x - mean) / (n - 1);
  return mean / std::sqrt(variance / n);
}

TEST(PlantedSignal, IsFoundByTheEngine) {
  for (std::uint64_t seed = 1; seed <= 3; ++seed) {
    EXPECT_GT(excess_return_t_statistic(0.0005, seed), 3.0) << "seed " << seed;
  }
}

TEST(PlantedSignal, IsNotFoundInPureNoise) {
  for (std::uint64_t seed = 1; seed <= 3; ++seed) {
    EXPECT_LT(std::abs(excess_return_t_statistic(0, seed)), 3.0) << "seed " << seed;
  }
}

}  // namespace
}  // namespace signalforge
