#include "signalforge/ranking.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>
#include <numeric>
#include <utility>

namespace signalforge {
namespace {

using std::chrono::days;

constexpr std::size_t kReturns = 63;
constexpr std::size_t kTrendDays = 50;
constexpr std::size_t kRsiDays = 14;
constexpr std::size_t kMinSectorSize = 10;
constexpr days kMaxStatementAge{200};
constexpr days kMinQuarter{75};
constexpr days kMaxQuarter{105};

// What one share bought earlier has turned into.
struct Holding {
  double shares = 1;
  double cash = 0;

  void apply(const CorporateAction& action) {
    switch (action.type) {
      case CorporateActionType::kSplit:
        shares *= action.value;
        break;
      case CorporateActionType::kCashDividend:
        cash += shares * action.value;
        break;
      case CorporateActionType::kCashMerger:
        cash += shares * action.value;
        shares = 0;
        break;
      case CorporateActionType::kBankruptcy:
        shares = 0;
        break;
    }
  }
};

// The newest consecutive quarters, newest first, at most five. Each is the latest known revision.
std::vector<const FinancialStatement*> recent_quarters(const MarketView& view, SecurityId id) {
  std::map<Date, const FinancialStatement*, std::greater<>> by_period;
  for (const FinancialStatement& f : view.statements(id)) {
    const FinancialStatement*& known = by_period[f.period_end];
    if (!known || f.revision > known->revision) known = &f;
  }
  std::vector<const FinancialStatement*> quarters;
  for (const auto& [period_end, statement] : by_period) {
    if (!quarters.empty()) {
      const days gap = quarters.back()->period_end - period_end;
      if (gap < kMinQuarter || gap > kMaxQuarter) break;
    }
    quarters.push_back(statement);
    if (quarters.size() == 5) break;
  }
  return quarters;
}

struct History {
  std::vector<Date> dates;
  std::vector<double> returns;  // Total daily returns, oldest first.
};

History daily_returns(std::span<const PriceBar> bars, std::span<const CorporateAction> actions) {
  History history;
  history.dates.reserve(bars.size());
  history.returns.reserve(bars.size());
  for (std::size_t i = 1; i < bars.size(); ++i) {
    Holding holding;
    for (const CorporateAction& a : actions) {
      if (a.effective > bars[i - 1].date && a.effective <= bars[i].date) holding.apply(a);
    }
    history.dates.push_back(bars[i].date);
    history.returns.push_back((holding.shares * bars[i].close + holding.cash) / bars[i - 1].close -
                              1.0);
  }
  return history;
}

struct Candidate {
  RankedSecurity result;
  History history;
  std::string_view sector;

  void set(std::string_view name, double value) {
    const auto found = std::ranges::find(kFactors, name, &Factor::name);
    if (std::isfinite(value)) {
      result.values.at(static_cast<std::size_t>(found - kFactors.begin())) = value;
    }
  }
};

void set_price_factors(Candidate& candidate, std::span<const PriceBar> bars) {
  const std::vector<double>& returns = candidate.history.returns;
  std::vector<double> index{1.0};
  for (const double r : returns) index.push_back(index.back() * (1.0 + r));
  const auto return_over = [&](std::size_t n) {
    return index.back() / index[index.size() - 1 - n] - 1.0;
  };
  candidate.set("return_5d", return_over(5));
  candidate.set("return_21d", return_over(21));
  candidate.set("return_63d", return_over(63));

  const auto trend = std::span{index}.last(kTrendDays);
  const double mean_index =
      std::accumulate(trend.begin(), trend.end(), 0.0) / static_cast<double>(kTrendDays);
  candidate.set("trend_50d", index.back() / mean_index - 1.0);

  double gains = 0;
  double movement = 0;
  for (const double r : std::span{returns}.last(kRsiDays)) {
    gains += std::max(r, 0.0);
    movement += std::abs(r);
  }
  candidate.set("rsi_14d", movement > 0 ? 100.0 * gains / movement : 50.0);

  const auto n = static_cast<double>(returns.size());
  const double mean = std::accumulate(returns.begin(), returns.end(), 0.0) / n;
  double squares = 0;
  for (const double r : returns) squares += (r - mean) * (r - mean);
  candidate.set("low_volatility", -std::sqrt(squares / n));

  double peak = 0;
  double drawdown = 0;
  for (const double value : index) {
    peak = std::max(peak, value);
    drawdown = std::max(drawdown, 1.0 - value / peak);
  }
  candidate.set("low_drawdown", -drawdown);

  double traded = 0;
  for (const PriceBar& b : bars.last(kReturns)) traded += b.close * static_cast<double>(b.volume);
  candidate.set("liquidity", traded / static_cast<double>(kReturns));
}

void set_statement_factors(Candidate& candidate,
                           const std::vector<const FinancialStatement*>& quarters,
                           std::span<const CorporateAction> actions, const PriceBar& today) {
  const FinancialStatement& newest = *quarters[0];
  double revenue = 0;
  double net_income = 0;
  double cash_flow = 0;
  for (std::size_t i = 0; i < 4; ++i) {
    revenue += quarters[i]->revenue;
    net_income += quarters[i]->net_income;
    cash_flow += quarters[i]->free_cash_flow;
  }
  if (revenue > 0) {
    candidate.set("net_margin", net_income / revenue);
    candidate.set("cash_flow_margin", cash_flow / revenue);
  }
  if (quarters.size() == 5 && quarters[4]->revenue > 0) {
    const FinancialStatement& year_ago = *quarters[4];
    candidate.set("revenue_growth", newest.revenue / year_ago.revenue - 1.0);
    candidate.set("earnings_growth", (newest.net_income - year_ago.net_income) / year_ago.revenue);
  }
  if (newest.shareholders_equity > 0) {
    candidate.set("return_on_equity", net_income / newest.shareholders_equity);
    candidate.set("low_debt", -newest.total_debt / newest.shareholders_equity);
  }

  double shares = static_cast<double>(newest.shares_outstanding);
  for (const CorporateAction& a : actions) {
    const bool since = a.effective + kMarketOpen > newest.known_at && a.effective <= today.date;
    if (a.type == CorporateActionType::kSplit && since) shares *= a.value;
  }
  const double market_value = shares * today.close;
  if (market_value > 0) {
    candidate.set("earnings_yield", net_income / market_value);
    candidate.set("sales_yield", revenue / market_value);
    candidate.set("cash_flow_yield", cash_flow / market_value);
  }
}

void set_betas(std::vector<Candidate>& candidates) {
  std::vector<Date> dates;
  for (const Candidate& c : candidates) {
    // Nearly all securities share the same dates, so there is little to add after the first.
    if (std::ranges::includes(dates, c.history.dates)) continue;
    std::vector<Date> merged;
    std::ranges::set_union(dates, c.history.dates, std::back_inserter(merged));
    dates = std::move(merged);
  }
  // Both lists of dates are sorted, so the position of each date is found by moving forward.
  const auto for_each_date = [&](const Candidate& c, auto use) {
    std::size_t position = 0;
    for (std::size_t i = 0; i < c.history.dates.size(); ++i) {
      while (dates[position] != c.history.dates[i]) ++position;
      use(i, position);
    }
  };
  std::vector<double> sums(dates.size(), 0.0);
  std::vector<int> counts(dates.size(), 0);
  for (const Candidate& c : candidates) {
    for_each_date(c, [&](std::size_t i, std::size_t position) {
      sums[position] += c.history.returns[i];
      ++counts[position];
    });
  }
  for (Candidate& c : candidates) {
    std::vector<double> market;
    market.reserve(c.history.dates.size());
    for_each_date(c, [&](std::size_t, std::size_t position) {
      market.push_back(sums[position] / counts[position]);
    });
    const auto n = static_cast<double>(market.size());
    const double market_mean = std::accumulate(market.begin(), market.end(), 0.0) / n;
    const double own_mean =
        std::accumulate(c.history.returns.begin(), c.history.returns.end(), 0.0) / n;
    double covariance = 0;
    double variance = 0;
    for (std::size_t i = 0; i < market.size(); ++i) {
      covariance += (c.history.returns[i] - own_mean) * (market[i] - market_mean);
      variance += (market[i] - market_mean) * (market[i] - market_mean);
    }
    if (variance > 0) c.set("low_beta", -covariance / variance);
  }
}

}  // namespace

std::vector<double> percentiles(std::span<const std::optional<double>> values) {
  std::vector<double> sorted;
  for (const auto& v : values) {
    if (v) sorted.push_back(*v);
  }
  std::ranges::sort(sorted);
  std::vector<double> result;
  for (const auto& v : values) {
    if (!v || sorted.size() < 2) {
      result.push_back(50.0);
      continue;
    }
    const auto equal = std::ranges::equal_range(sorted, *v);
    const auto lower = static_cast<double>(equal.begin() - sorted.begin());
    const auto others = static_cast<double>(equal.size() - 1);
    result.push_back(100.0 * (lower + 0.5 * others) / static_cast<double>(sorted.size() - 1));
  }
  return result;
}

double rank_correlation(std::span<const double> a, std::span<const double> b) {
  if (a.size() != b.size() || a.size() < 3) return 0;
  const auto ranks = [](std::span<const double> values) {
    return percentiles(std::vector<std::optional<double>>(values.begin(), values.end()));
  };
  const std::vector<double> x = ranks(a);
  const std::vector<double> y = ranks(b);
  double covariance = 0;
  double x_variance = 0;
  double y_variance = 0;
  // Percentiles always average 50.
  for (std::size_t i = 0; i < x.size(); ++i) {
    covariance += (x[i] - 50.0) * (y[i] - 50.0);
    x_variance += (x[i] - 50.0) * (x[i] - 50.0);
    y_variance += (y[i] - 50.0) * (y[i] - 50.0);
  }
  if (!(x_variance > 0 && y_variance > 0)) return 0;
  return covariance / std::sqrt(x_variance * y_variance);
}

double composite_score(const GroupValues& groups, const GroupValues& weights) {
  double sum = 0;
  double total = 0;
  for (std::size_t g = 0; g < kGroupCount; ++g) {
    sum += weights[g] * groups[g];
    total += weights[g];
  }
  return std::round(sum / total * 1e9) / 1e9;
}

std::vector<RankedSecurity> score_factors(const MarketView& view,
                                          std::span<const SecurityId> securities) {
  const Date today = std::chrono::floor<days>(view.cutoff());
  std::vector<Candidate> candidates;
  for (const SecurityId id : securities) {
    const auto bars = view.bars(id);
    if (bars.size() < kReturns + 1) continue;
    const auto quarters = recent_quarters(view, id);
    if (quarters.size() < 4 || today - quarters[0]->period_end > kMaxStatementAge) continue;

    const auto window = bars.last(kReturns + 1);
    const std::vector<CorporateAction> actions = view.actions(id);
    Candidate candidate;
    candidate.result.security = id;
    candidate.sector = view.sector(id);
    candidate.history = daily_returns(window, actions);
    set_price_factors(candidate, window);
    set_statement_factors(candidate, quarters, actions, window.back());
    candidates.push_back(std::move(candidate));
  }
  set_betas(candidates);

  std::vector<std::size_t> everyone(candidates.size());
  std::iota(everyone.begin(), everyone.end(), std::size_t{0});
  std::map<std::string_view, std::vector<std::size_t>> sectors;
  for (const std::size_t i : everyone) sectors[candidates[i].sector].push_back(i);

  for (std::size_t f = 0; f < kFactorCount; ++f) {
    const auto compare = [&](const std::vector<std::size_t>& peers, auto wanted) {
      std::vector<std::optional<double>> values;
      for (const std::size_t i : peers) values.push_back(candidates[i].result.values[f]);
      const std::vector<double> scores = percentiles(values);
      for (std::size_t k = 0; k < peers.size(); ++k) {
        if (wanted(peers[k])) candidates[peers[k]].result.percentiles[f] = scores[k];
      }
    };
    const FactorGroup group = kFactors[f].group;
    const bool by_sector = group == FactorGroup::kFundamentals || group == FactorGroup::kValuation;
    const auto has_peers = [&](std::size_t i) {
      return by_sector && sectors.at(candidates[i].sector).size() >= kMinSectorSize;
    };
    compare(everyone, [&](std::size_t i) { return !has_peers(i); });
    for (const auto& [name, members] : sectors) compare(members, has_peers);
  }

  std::vector<RankedSecurity> result;
  for (Candidate& c : candidates) {
    GroupValues counts{};
    for (std::size_t f = 0; f < kFactorCount; ++f) {
      const auto group = static_cast<std::size_t>(kFactors[f].group);
      c.result.groups[group] += c.result.percentiles[f];
      ++counts[group];
    }
    for (std::size_t g = 0; g < kGroupCount; ++g) c.result.groups[g] /= counts[g];
    result.push_back(std::move(c.result));
  }
  return result;
}

double return_since(const MarketView& view, SecurityId id, Date decided) {
  const auto bars = view.bars(id);
  const Date today = std::chrono::floor<days>(view.cutoff());
  const auto first = std::ranges::upper_bound(bars, decided, {}, &PriceBar::date);
  if (bars.empty()) return 0;
  const bool traded = first != bars.end();
  const double paid = traded ? first->open : bars.back().close;
  // The open already reflects actions that took effect that morning.
  const Date bought = traded ? first->date : decided;
  Holding holding;
  for (const CorporateAction& a : view.actions(id)) {
    if (a.effective > bought && a.effective <= today) holding.apply(a);
  }
  return (holding.shares * bars.back().close + holding.cash) / paid - 1.0;
}

}  // namespace signalforge
