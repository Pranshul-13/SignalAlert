#pragma once

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "signalforge/backtester.hpp"
#include "signalforge/ranking.hpp"

namespace signalforge {

enum class StrategyKind {
  kNetMargin,    // One factor. Exists to test the engine.
  kRanking,      // All factors with fixed weights.
  kWalkForward,  // All factors, with weights chosen from periods that have ended.
  kEqual,        // The same score for every ranked security. Use with hold_all as a benchmark.
};
inline constexpr std::array<std::string_view, 4> kStrategyNames{"net_margin", "ranking",
                                                                "walk_forward", "equal"};

struct StrategyConfig {
  StrategyKind kind = StrategyKind::kNetMargin;
  GroupValues weights = kDefaultWeights;
  int min_training_periods = 12;  // Walk-forward uses `weights` until this many have ended.
};

// One set of weights that walk-forward can choose.
struct WeightChoice {
  std::string_view name;
  GroupValues weights;
};
inline constexpr std::size_t kChoiceCount = 2 + kGroupCount;
std::array<WeightChoice, kChoiceCount> weight_choices(const GroupValues& default_weights);

// From one decision to the next. The correlations are between scores at the start and the returns
// that followed, and are only present once the period has ended.
struct Period {
  Date decided;
  std::vector<RankedSecurity> ranked;
  std::size_t choice = 0;
  struct Correlations {
    GroupValues groups{};
    std::array<double, kChoiceCount> choices{};
  };
  std::optional<Correlations> correlations;
};
using PeriodLog = std::vector<Period>;

// The result remembers earlier decisions if the kind is kWalkForward, so make a new one for each
// backtest. That kind also records its periods in `log`, if given.
//
// Throws std::invalid_argument if the config is out of range.
Ranker make_ranker(const StrategyConfig& config, std::shared_ptr<PeriodLog> log = nullptr);

// One score for each requested security, or nothing if it isn't in `ranked`. Both must be in the
// same order.
template <typename Score>
std::vector<std::optional<double>> align_scores(std::span<const SecurityId> securities,
                                                const std::vector<RankedSecurity>& ranked,
                                                Score score) {
  std::vector<std::optional<double>> scores;
  auto next = ranked.begin();
  for (const SecurityId id : securities) {
    const bool found = next != ranked.end() && next->security == id;
    scores.push_back(found ? std::optional<double>{score(*next)} : std::nullopt);
    if (found) ++next;
  }
  return scores;
}

}  // namespace signalforge
