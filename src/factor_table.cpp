#include "signalforge/factor_table.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <utility>

#include "signalforge/parallel.hpp"
#include "signalforge/strategy.hpp"

namespace signalforge {
namespace {

const std::vector<RankedSecurity>& look_up(const FactorTable& table, const MarketView& view,
                                           std::span<const SecurityId> ids) {
  const auto& scores = table.at(std::chrono::floor<std::chrono::days>(view.cutoff()));
  if (!std::ranges::equal(scores.eligible, ids)) {
    throw std::logic_error("the factor table was made for other eligibility limits");
  }
  return scores.ranked;
}

}  // namespace

FactorTable::FactorTable(const PointInTimeStore& store, const std::vector<Date>& dates,
                         const BacktestConfig& config, int threads) {
  for (const Date date : dates) scores_[date];
  std::vector<std::pair<const Date, Scores>*> entries;
  for (auto& entry : scores_) entries.push_back(&entry);
  parallel_for(entries.size(), threads, [&](std::size_t i) {
    auto& [date, scores] = *entries[i];
    const MarketView view = store.as_of(date + kDecisionCutoff);
    scores.eligible = eligible_securities(view, config);
    scores.ranked = score_factors(view, scores.eligible);
  });
}

Ranker table_ranking(const FactorTable& table, const GroupValues& weights) {
  return [&table, weights](const MarketView& view, std::span<const SecurityId> ids) {
    return align_scores(ids, look_up(table, view, ids), [&](const RankedSecurity& r) {
      return composite_score(r.groups, weights);
    });
  };
}

Ranker table_equal_ranking(const FactorTable& table) {
  return [&table](const MarketView& view, std::span<const SecurityId> ids) {
    return align_scores(ids, look_up(table, view, ids), [](const RankedSecurity&) { return 0.0; });
  };
}

}  // namespace signalforge
