#include "signalforge/evaluation.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <vector>

#include "signalforge/synthetic_market.hpp"

namespace signalforge {
namespace {

BacktestConfig evaluation_config() {
  BacktestConfig config;
  config.warmup_days = 315;
  config.rebalance_days = 21;
  return config;
}

SyntheticMarketConfig market_with_signal(double signal, std::uint64_t seed) {
  SyntheticMarketConfig market;
  market.seed = seed;
  market.securities = 200;
  market.signal_strength = signal;
  return market;
}

Evaluation evaluate_market(const SyntheticMarketConfig& market) {
  return evaluate(PointInTimeStore{generate_synthetic_market(market)}, evaluation_config());
}

BacktestResult with_equity(const std::vector<double>& values) {
  BacktestResult result;
  for (const double v : values) result.days.push_back({{}, v, 0, v});
  return result;
}

TEST(Compare, MeasuresAgainstTheBenchmark) {
  BacktestConfig config;
  config.warmup_days = 1;
  config.rebalance_days = 2;
  // Skips the first day. Daily differences are then 10%, 0%, 0% and -10%.
  const auto strategy = with_equity({500, 100, 110, 110, 110, 99});
  const auto benchmark = with_equity({100, 100, 100, 100, 100, 100});
  const Comparison c = compare(strategy, benchmark, config);
  EXPECT_NEAR(c.excess_return, 0, 1e-12);
  EXPECT_NEAR(c.tracking_error, std::sqrt(0.02 / 3 * 252), 1e-12);
  EXPECT_NEAR(c.win_rate, 0.5, 1e-12);
}

TEST(SignalStrength, MeasuresDistanceFromZero) {
  const SignalStrength s = signal_strength({0.1, 0.2, 0.3});
  EXPECT_NEAR(s.mean, 0.2, 1e-12);
  EXPECT_NEAR(s.t_statistic, 0.2 / 0.1 * std::sqrt(3), 1e-9);
  EXPECT_EQ(signal_strength({}).t_statistic, 0);
}

// The hidden signal is in net margins. The evaluation must find it there and nowhere else.
TEST(Evaluate, FindsAPlantedSignalInFundamentals) {
  for (std::uint64_t seed = 1; seed <= 2; ++seed) {
    const Evaluation e = evaluate_market(market_with_signal(0.002, seed));
    EXPECT_GT(e.group_strength[0].t_statistic, 5) << "seed " << seed;
    EXPECT_GT(e.ranking_strength.t_statistic, 2) << "seed " << seed;
    EXPECT_GT(e.walk_forward_comparison.t_statistic, 2) << "seed " << seed;
    ASSERT_FALSE(e.periods.empty());
    EXPECT_EQ(weight_choices(kDefaultWeights).at(e.periods.back().choice).name, "fundamentals");
  }
}

TEST(Evaluate, FindsNothingInPureNoise) {
  for (std::uint64_t seed = 1; seed <= 3; ++seed) {
    const Evaluation e = evaluate_market(market_with_signal(0, seed));
    EXPECT_LT(std::abs(e.group_strength[0].t_statistic), 3) << "seed " << seed;
    EXPECT_LT(std::abs(e.ranking_strength.t_statistic), 3) << "seed " << seed;
    EXPECT_LT(std::abs(e.ranking_comparison.t_statistic), 3) << "seed " << seed;
    EXPECT_LT(std::abs(e.walk_forward_comparison.t_statistic), 3) << "seed " << seed;
  }
}

TEST(Evaluate, ChoosesTheBestWeightsSoFar) {
  const Evaluation e = evaluate_market(market_with_signal(0.002, 2));
  ASSERT_GT(e.periods.size(), 13U);
  EXPECT_NE(e.periods[12].choice, 0U) << "this seed no longer tests when choosing starts";
  std::array<double, kChoiceCount> sums{};
  for (std::size_t i = 0; i < e.periods.size(); ++i) {
    const auto best = static_cast<std::size_t>(std::ranges::max_element(sums) - sums.begin());
    EXPECT_EQ(e.periods[i].choice, i < 12 ? 0 : best) << "period " << i;
    if (!e.periods[i].correlations) break;
    for (std::size_t c = 0; c < kChoiceCount; ++c) sums[c] += e.periods[i].correlations->choices[c];
  }
}

// Without price movement no choice of weights is better, and the first one must win the tie.
TEST(Evaluate, KeepsTheDefaultWeightsOnATie) {
  SyntheticMarketConfig market = market_with_signal(0, 1);
  market.market_volatility = 0;
  market.stock_volatility = 0;
  market.dividend_payer_share = 0;
  market.annual_delisting_probability = 0;
  market.annual_split_probability = 0;
  const Evaluation e = evaluate_market(market);
  ASSERT_GT(e.ended_periods, 12);
  for (const Period& p : e.periods) EXPECT_EQ(p.choice, 0U);
}

TEST(Evaluate, StartsEveryStrategyAfterTheWarmUp) {
  const Evaluation e = evaluate_market(market_with_signal(0.0005, 1));
  const Date first = e.periods.front().decided;
  for (const auto* s : {&e.ranking, &e.walk_forward, &e.benchmark}) {
    ASSERT_FALSE(s->result.orders.empty());
    EXPECT_EQ(s->result.orders.front().decided, first);
    EXPECT_EQ(s->result.days[315].date, first);
  }
  // Until enough periods have ended, the weights must be the default ones.
  for (std::size_t i = 0; i < 12; ++i) EXPECT_EQ(e.periods.at(i).choice, 0U);
  EXPECT_FALSE(e.periods.back().correlations) << "its outcome is not known yet";
}

TEST(Evaluate, RejectsAMarketThatIsTooShort) {
  SyntheticMarketConfig market;
  market.trading_days = 336;
  const PointInTimeStore store{generate_synthetic_market(market)};
  EXPECT_THROW(evaluate(store, evaluation_config()), std::invalid_argument);
}

}  // namespace
}  // namespace signalforge
