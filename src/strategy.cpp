#include "signalforge/strategy.hpp"

#include <cmath>
#include <map>
#include <stdexcept>
#include <utility>

namespace signalforge {
namespace {

using Scores = std::vector<std::optional<double>>;

// Aligns scores of the ranked securities with the securities that were asked for.
template <typename Score>
Scores align(std::span<const SecurityId> securities, const std::vector<RankedSecurity>& ranked,
             Score score) {
  Scores scores;
  auto next = ranked.begin();
  for (const SecurityId id : securities) {
    const bool found = next != ranked.end() && next->security == id;
    scores.push_back(found ? std::optional<double>{score(*next)} : std::nullopt);
    if (found) ++next;
  }
  return scores;
}

Period::Correlations correlate(const MarketView& view, const Period& period,
                               const std::array<WeightChoice, kChoiceCount>& choices) {
  std::vector<double> returns;
  for (const RankedSecurity& r : period.ranked) {
    returns.push_back(return_since(view, r.security, period.decided));
  }
  const auto correlation = [&](auto score) {
    std::vector<double> scores;
    for (const RankedSecurity& r : period.ranked) scores.push_back(score(r));
    return rank_correlation(scores, returns);
  };
  Period::Correlations result;
  for (std::size_t g = 0; g < kGroupCount; ++g) {
    result.groups[g] = correlation([&](const RankedSecurity& r) { return r.groups[g]; });
  }
  for (std::size_t c = 0; c < kChoiceCount; ++c) {
    result.choices[c] = correlation(
        [&](const RankedSecurity& r) { return composite_score(r.groups, choices[c].weights); });
  }
  return result;
}

std::size_t best_choice(const PeriodLog& log, int min_periods) {
  std::array<double, kChoiceCount> sums{};
  int ended = 0;
  for (const Period& p : log) {
    if (!p.correlations) continue;
    ++ended;
    for (std::size_t c = 0; c < kChoiceCount; ++c) sums[c] += p.correlations->choices[c];
  }
  if (ended == 0 || ended < min_periods) return 0;
  std::size_t best = 0;
  const auto mean = [&](std::size_t c) { return std::round(sums[c] / ended * 1e9) / 1e9; };
  for (std::size_t c = 1; c < kChoiceCount; ++c) {
    if (mean(c) > mean(best)) best = c;
  }
  return best;
}

}  // namespace

std::array<WeightChoice, kChoiceCount> weight_choices(const GroupValues& default_weights) {
  return {{{"default", default_weights},
           {"equal", {25, 25, 25, 25}},
           {"fundamentals", {70, 10, 10, 10}},
           {"momentum", {10, 70, 10, 10}},
           {"valuation", {10, 10, 70, 10}},
           {"risk", {10, 10, 10, 70}}}};
}

Ranker make_ranker(const StrategyConfig& config, std::shared_ptr<PeriodLog> log) {
  double total = 0;
  for (const double w : config.weights) {
    // Written so that NaN fails.
    if (!(w >= 0 && std::isfinite(w))) throw std::invalid_argument("weights must not be negative");
    total += w;
  }
  if (!(total > 0)) throw std::invalid_argument("at least one weight must be positive");
  if (config.min_training_periods < 1) {
    throw std::invalid_argument("min_training_periods must be positive");
  }

  switch (config.kind) {
    case StrategyKind::kNetMargin:
      return score_each(net_margin_score);
    case StrategyKind::kRanking:
      return [weights = config.weights](const MarketView& view, std::span<const SecurityId> ids) {
        return align(ids, score_factors(view, ids),
                     [&](const RankedSecurity& r) { return composite_score(r.groups, weights); });
      };
    case StrategyKind::kEqual:
      return [](const MarketView& view, std::span<const SecurityId> ids) {
        return align(ids, score_factors(view, ids), [](const RankedSecurity&) { return 0.0; });
      };
    case StrategyKind::kWalkForward:
      break;
  }
  if (!log) log = std::make_shared<PeriodLog>();
  return [log, choices = weight_choices(config.weights), min_periods = config.min_training_periods](
             const MarketView& view, std::span<const SecurityId> ids) {
    if (!log->empty()) {
      Period& previous = log->back();
      previous.correlations = correlate(view, previous, choices);
    }
    Period period;
    period.decided = std::chrono::floor<std::chrono::days>(view.cutoff());
    period.ranked = score_factors(view, ids);
    period.choice = best_choice(*log, min_periods);
    const GroupValues& weights = choices[period.choice].weights;
    Scores scores = align(ids, period.ranked, [&](const RankedSecurity& r) {
      return composite_score(r.groups, weights);
    });
    log->push_back(std::move(period));
    return scores;
  };
}

}  // namespace signalforge
