#include "signalforge/sweep.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "signalforge/backtest_export.hpp"
#include "signalforge/factor_table.hpp"
#include "signalforge/random.hpp"
#include "signalforge/synthetic_market.hpp"

namespace signalforge {
namespace {

SyntheticMarketConfig small_market() {
  SyntheticMarketConfig market;
  market.securities = 60;
  market.trading_days = 700;
  market.annual_split_probability = 0.5;
  market.annual_delisting_probability = 0.2;
  return market;
}

SweepConfig small_sweep(int threads) {
  SweepConfig config;
  config.backtest.warmup_days = 315;
  const auto choices = weight_choices(kDefaultWeights);
  config.weights = {choices.begin(), choices.end()};
  config.positions = {5, 15};
  config.rebalance_days = {5, 21};
  config.threads = threads;
  config.resamples = 200;
  return config;
}

std::string exported(const Sweep& sweep, const std::string& name) {
  const auto directory = std::filesystem::path{testing::TempDir()} / name;
  export_sweep(sweep, directory);
  std::string text;
  for (const char* file : {"sweep.csv", "reality_check.json"}) {
    std::ifstream stream{directory / file};
    text.append(std::istreambuf_iterator<char>{stream}, {});
  }
  std::filesystem::remove_all(directory);
  return text;
}

TEST(Sweep, IsByteIdenticalAtEveryThreadCount) {
  const PointInTimeStore store{generate_synthetic_market(small_market())};
  const std::string one = exported(run_sweep(store, small_sweep(1)), "one");
  EXPECT_GT(one.size(), 1000U);
  for (const int threads : {2, 3, 8}) {
    EXPECT_EQ(exported(run_sweep(store, small_sweep(threads)), "many"), one) << threads;
  }
}

// The Python reference checks single backtests, so this extends its check to every row.
TEST(Sweep, EveryRowEqualsABacktestOfItsOwn) {
  const PointInTimeStore store{generate_synthetic_market(small_market())};
  const SweepConfig config = small_sweep(2);
  const Sweep sweep = run_sweep(store, config);
  ASSERT_EQ(sweep.rows.size(), 24U);
  std::size_t row = 0;
  for (const int rebalance_days : config.rebalance_days) {
    BacktestConfig backtest = config.backtest;
    backtest.rebalance_days = rebalance_days;
    backtest.hold_all = true;
    const auto benchmark =
        run_backtest(store, make_ranker({.kind = StrategyKind::kEqual}), backtest);
    backtest.hold_all = false;
    for (const int positions : config.positions) {
      backtest.positions = positions;
      for (const WeightChoice& w : config.weights) {
        const auto alone = run_backtest(
            store, make_ranker({.kind = StrategyKind::kRanking, .weights = w.weights}), backtest);
        const SweepRow& r = sweep.rows[row++];
        EXPECT_EQ(r.weights.name, w.name);
        EXPECT_EQ(r.positions, positions);
        EXPECT_EQ(r.rebalance_days, rebalance_days);
        EXPECT_EQ(r.summary.total_return,
                  summarize(alone, backtest.initial_cash, 315).total_return);
        EXPECT_EQ(r.comparison.t_statistic, compare(alone, benchmark, backtest).t_statistic);
        EXPECT_EQ(r.comparison.win_rate, compare(alone, benchmark, backtest).win_rate);
      }
    }
  }
}

TEST(Sweep, RejectsBadConfigs) {
  const PointInTimeStore store{generate_synthetic_market(small_market())};
  const auto rejects = [&](auto change) {
    SweepConfig config = small_sweep(1);
    change(config);
    EXPECT_THROW(run_sweep(store, config), std::invalid_argument);
  };
  rejects([](auto& c) { c.weights.clear(); });
  rejects([](auto& c) { c.positions.clear(); });
  rejects([](auto& c) { c.positions = {0}; });
  rejects([](auto& c) { c.rebalance_days = {0}; });
  rejects([](auto& c) { c.rebalance_days = {400}; });
  rejects([](auto& c) { c.backtest.warmup_days = -1; });
  rejects([](auto& c) { c.threads = 0; });
  rejects([](auto& c) { c.resamples = 0; });
}

TEST(FactorTable, RefusesOtherEligibilityLimits) {
  const PointInTimeStore store{generate_synthetic_market(small_market())};
  BacktestConfig config;
  config.warmup_days = 400;
  config.rebalance_days = 400;
  const FactorTable table{store, {store.calendar()[400]}, config, 1};
  EXPECT_NO_THROW(run_backtest(store, table_ranking(table, kDefaultWeights), config));
  config.min_price = 50;
  EXPECT_THROW(run_backtest(store, table_ranking(table, kDefaultWeights), config),
               std::logic_error);
  config.warmup_days = 401;
  EXPECT_THROW(run_backtest(store, table_ranking(table, kDefaultWeights), config),
               std::out_of_range);
}

std::vector<std::vector<double>> noise(int strategies, int days, std::uint64_t seed) {
  std::vector<std::vector<double>> returns;
  Random random{seed};
  for (int s = 0; s < strategies; ++s) {
    auto& r = returns.emplace_back();
    for (int d = 0; d < days; ++d) r.push_back(0.01 * random.normal());
  }
  return returns;
}

// The point of the check: without skill, a p-value below 5% must be rare however many are tried.
TEST(RealityCheck, IsRarelyFooledByManyTries) {
  int fooled = 0;
  int fooled_by_the_best = 0;
  constexpr int kMarkets = 400;
  for (int m = 0; m < kMarkets; ++m) {
    const auto check = reality_check(noise(30, 250, static_cast<std::uint64_t>(m)), 300, 1, 2);
    if (check.p_value < 0.05) ++fooled;
    if (check.single_p_value < 0.05) ++fooled_by_the_best;
  }
  EXPECT_NEAR(fooled, 0.05 * kMarkets, 0.03 * kMarkets);
  EXPECT_GT(fooled_by_the_best, 0.6 * kMarkets) << "this is why the check exists";
}

TEST(RealityCheck, FindsRealSkill) {
  auto returns = noise(30, 1000, 1);
  for (double& r : returns[17]) r += 0.002;
  const auto check = reality_check(returns, 1000, 1, 2);
  EXPECT_EQ(check.best, 17U);
  EXPECT_LT(check.p_value, 0.01);
  EXPECT_GT(check.p_value, 0) << "a resample can never prove that something is impossible";
}

// Copies of one strategy are one try, so they must not be punished as many.
TEST(RealityCheck, DoesNotPunishCopies) {
  auto returns = noise(1, 1000, 3);
  for (double& r : returns[0]) r += 0.0006;
  const auto alone = reality_check(returns, 2000, 1, 2);
  const auto copies = reality_check(std::vector(50, returns[0]), 2000, 1, 2);
  EXPECT_NEAR(alone.p_value, copies.p_value, 1e-3);
  EXPECT_NEAR(alone.p_value, alone.single_p_value, 0.02);
}

TEST(RealityCheck, HandlesStrategiesThatNeverDiffer) {
  const auto check = reality_check({std::vector<double>(100, 0.0)}, 100, 1, 1);
  EXPECT_EQ(check.t_statistic, 0);
  EXPECT_EQ(check.p_value, 1);
  EXPECT_THROW(reality_check({}, 100, 1, 1), std::invalid_argument);
  EXPECT_THROW(reality_check({std::vector<double>(19, 0.0)}, 100, 1, 1), std::invalid_argument);
  EXPECT_THROW(reality_check({std::vector<double>(30, 0.0), std::vector<double>(31, 0.0)}, 9, 1, 1),
               std::invalid_argument);
}

}  // namespace
}  // namespace signalforge
