#include <benchmark/benchmark.h>

#include <algorithm>
#include <cstdint>
#include <vector>

#include "signalforge/backtester.hpp"
#include "signalforge/evaluation.hpp"
#include "signalforge/parallel.hpp"
#include "signalforge/point_in_time.hpp"
#include "signalforge/ranking.hpp"
#include "signalforge/strategy.hpp"
#include "signalforge/sweep.hpp"
#include "signalforge/synthetic_market.hpp"

// Everything runs on generated markets, so anyone can repeat it. docs/performance.md explains how.

namespace signalforge {
namespace {

constexpr int kSecurities = 500;
constexpr int kDays = 2520;  // Ten years.

SyntheticMarketConfig market_config() {
  SyntheticMarketConfig config;
  config.securities = kSecurities;
  config.trading_days = kDays;
  return config;
}

const PointInTimeStore& store() {
  static const PointInTimeStore instance{generate_synthetic_market(market_config())};
  return instance;
}

// The defaults of `signalforge sweep`: 54 backtests.
SweepConfig sweep_config(int threads) {
  SweepConfig config;
  config.backtest.warmup_days = 315;
  const auto choices = weight_choices(kDefaultWeights);
  config.weights = {choices.begin(), choices.end()};
  config.positions = {10, 20, 40};
  config.rebalance_days = {5, 21, 63};
  config.threads = threads;
  return config;
}

void BM_GenerateMarket(benchmark::State& state) {
  std::int64_t bars = 0;
  for (auto _ : state) {
    bars += std::ssize(generate_synthetic_market(market_config()).bars);
  }
  state.counters["bars"] =
      benchmark::Counter(static_cast<double>(bars), benchmark::Counter::kIsRate);
}
BENCHMARK(BM_GenerateMarket)->Unit(benchmark::kMillisecond);

void BM_ScoreOneDate(benchmark::State& state) {
  const MarketView view = store().as_of(store().calendar()[kDays / 2] + kDecisionCutoff);
  const auto eligible = eligible_securities(view, {});
  for (auto _ : state) benchmark::DoNotOptimize(score_factors(view, eligible));
  state.counters["stocks"] = static_cast<double>(eligible.size());
}
BENCHMARK(BM_ScoreOneDate)->Unit(benchmark::kMillisecond);

void BM_OneBacktest(benchmark::State& state) {
  BacktestConfig config;
  config.warmup_days = 315;
  for (auto _ : state) {
    benchmark::DoNotOptimize(
        run_backtest(store(), make_ranker({.kind = StrategyKind::kRanking}), config));
  }
}
BENCHMARK(BM_OneBacktest)->Unit(benchmark::kMillisecond);

// What the sweep would cost if every backtest scored its own stocks, on one thread.
void BM_SweepWithoutSharing(benchmark::State& state) {
  const SweepConfig sweep = sweep_config(1);
  for (auto _ : state) {
    std::vector<std::vector<double>> excess;
    for (const int rebalance_days : sweep.rebalance_days) {
      BacktestConfig config = sweep.backtest;
      config.rebalance_days = rebalance_days;
      config.hold_all = true;
      const auto benchmark =
          run_backtest(store(), make_ranker({.kind = StrategyKind::kEqual}), config);
      config.hold_all = false;
      for (const int positions : sweep.positions) {
        config.positions = positions;
        for (const WeightChoice& w : sweep.weights) {
          const auto ranker = make_ranker({.kind = StrategyKind::kRanking, .weights = w.weights});
          excess.push_back(daily_excess(run_backtest(store(), ranker, config), benchmark, config));
        }
      }
    }
    benchmark::DoNotOptimize(reality_check(excess, sweep.resamples, sweep.seed, 1));
  }
}
BENCHMARK(BM_SweepWithoutSharing)->Unit(benchmark::kMillisecond)->UseRealTime();

void BM_Sweep(benchmark::State& state) {
  const SweepConfig config = sweep_config(static_cast<int>(state.range(0)));
  for (auto _ : state) benchmark::DoNotOptimize(run_sweep(store(), config));
}
BENCHMARK(BM_Sweep)->ArgName("threads")->Apply([](auto* b) {
  const int most = hardware_threads();
  for (int threads = 1; threads < most; threads *= 2) b->Arg(threads);
  b->Arg(most);
}) -> Unit(benchmark::kMillisecond) -> UseRealTime();

}  // namespace
}  // namespace signalforge
