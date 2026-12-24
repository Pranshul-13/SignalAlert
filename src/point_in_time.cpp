#include "signalforge/point_in_time.hpp"

#include <algorithm>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "signalforge/validation.hpp"

namespace signalforge {

std::vector<SecurityId> MarketView::securities() const {
  std::vector<SecurityId> result;
  for (const Security& s : store_->data_.securities) {
    if (s.listed + kMarketOpen <= cutoff_) result.push_back(s.id);
  }
  return result;
}

std::size_t MarketView::index_of(SecurityId id) const {
  const std::size_t index = store_->index_of(id);
  if (store_->data_.securities[index].listed + kMarketOpen > cutoff_) {
    throw std::out_of_range("security is not listed yet");
  }
  return index;
}

std::string_view MarketView::sector(SecurityId id) const {
  return store_->data_.securities[index_of(id)].sector;
}

std::span<const PriceBar> MarketView::bars(SecurityId id) const {
  const auto all = store_->all_bars(index_of(id));
  const auto end = std::ranges::upper_bound(all, cutoff_, {}, &PriceBar::known_at);
  return {all.begin(), end};
}

std::span<const FinancialStatement> MarketView::statements(SecurityId id) const {
  const auto range = store_->rows_[index_of(id)].statements;
  const auto all = std::span{store_->data_.statements}.subspan(range.begin, range.count);
  const auto end = std::ranges::upper_bound(all, cutoff_, {}, &FinancialStatement::known_at);
  return {all.begin(), end};
}

std::vector<CorporateAction> MarketView::actions(SecurityId id) const {
  const auto range = store_->rows_[index_of(id)].actions;
  std::vector<CorporateAction> result;
  for (const auto& action : std::span{store_->data_.actions}.subspan(range.begin, range.count)) {
    if (action.known_at <= cutoff_) result.push_back(action);
  }
  return result;
}

PointInTimeStore::PointInTimeStore(MarketData data) : data_{std::move(data)} {
  if (const auto problems = validate(data_); !problems.empty()) {
    throw std::invalid_argument("inconsistent market data: " + problems.front());
  }
  const auto range_of = [](const auto& rows, SecurityId id) {
    const auto found =
        std::ranges::equal_range(rows, id, {}, [](const auto& r) { return r.security; });
    return Range{static_cast<std::size_t>(found.begin() - rows.begin()), found.size()};
  };
  for (const Security& s : data_.securities) {
    rows_.push_back({range_of(data_.bars, s.id), range_of(data_.actions, s.id),
                     range_of(data_.statements, s.id)});
    if (!std::ranges::is_sorted(all_bars(rows_.size() - 1), {}, &PriceBar::known_at)) {
      throw std::invalid_argument("bars became known out of date order");
    }
  }
  actions_by_date_ = data_.actions;
  std::ranges::sort(actions_by_date_, [](const CorporateAction& a, const CorporateAction& b) {
    return std::tie(a.effective, a.security, a.type) < std::tie(b.effective, b.security, b.type);
  });
}

std::size_t PointInTimeStore::index_of(SecurityId id) const {
  const auto found = std::ranges::lower_bound(data_.securities, id, {}, &Security::id);
  if (found == data_.securities.end() || found->id != id) {
    throw std::out_of_range("unknown security");
  }
  return static_cast<std::size_t>(found - data_.securities.begin());
}

std::span<const PriceBar> PointInTimeStore::all_bars(std::size_t index) const {
  const Range range = rows_[index].bars;
  return std::span{data_.bars}.subspan(range.begin, range.count);
}

const PriceBar* PointInTimeStore::bar_on(SecurityId id, Date date) const {
  const auto bars = all_bars(index_of(id));
  const auto found = std::ranges::lower_bound(bars, date, {}, &PriceBar::date);
  return found != bars.end() && found->date == date ? &*found : nullptr;
}

std::span<const CorporateAction> PointInTimeStore::actions_on(Date date) const {
  const auto found =
      std::ranges::equal_range(actions_by_date_, date, {}, &CorporateAction::effective);
  return {found.begin(), found.end()};
}

}  // namespace signalforge
