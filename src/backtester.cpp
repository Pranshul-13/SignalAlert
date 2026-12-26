#include "signalforge/backtester.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <span>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace signalforge {
namespace {

constexpr double kTradingDaysPerYear = 252.0;

void require(bool condition, const char* message) {
  if (!condition) throw std::invalid_argument(message);
}

void check_config(const BacktestConfig& c) {
  // Written so that NaN fails.
  require(c.initial_cash > 0 && std::isfinite(c.initial_cash), "initial_cash must be positive");
  require(c.positions > 0, "positions must be positive");
  require(c.warmup_days >= 0, "warmup_days must not be negative");
  require(c.rebalance_days > 0, "rebalance_days must be positive");
  require(c.cash_buffer >= 0 && c.cash_buffer < 1, "cash_buffer must be at least 0 and below 1");
  require(c.half_spread >= 0 && c.impact >= 0 && c.half_spread + c.impact < 1,
          "half_spread and impact must not be negative and must sum to less than 1");
  require(c.max_participation > 0 && c.max_participation <= 1,
          "max_participation must be above 0 and at most 1");
  require(c.delisting_loss >= 0 && c.delisting_loss <= 1, "delisting_loss must be between 0 and 1");
  require(c.volume_window > 0, "volume_window must be positive");
  require(c.min_price >= 0 && c.min_dollar_volume >= 0,
          "min_price and min_dollar_volume must not be negative");
}

// Whole shares in a scaled share count, rounding towards zero. The margin stops a product such as
// 30 * 0.1 from losing a share to floating-point error.
std::int64_t whole_shares(double shares) {
  constexpr double kMargin = 1e-9;
  return static_cast<std::int64_t>(shares + std::copysign(kMargin, shares));
}

// What a decision needs to know about a security that traded on the day.
struct Candidate {
  SecurityId security;
  double price = 0;
  double average_daily_shares = 0;
  bool eligible = false;
  double score = 0;
  std::int64_t target = 0;
};

bool is_leaving(const MarketView& view, SecurityId id) {
  return std::ranges::any_of(view.actions(id), [](const CorporateAction& a) {
    return a.type == CorporateActionType::kCashMerger || a.type == CorporateActionType::kBankruptcy;
  });
}

std::vector<Candidate> find_candidates(const MarketView& view, const BacktestConfig& config) {
  const Date today = std::chrono::floor<std::chrono::days>(view.cutoff());
  std::vector<Candidate> candidates;
  for (const SecurityId id : view.securities()) {
    const auto bars = view.bars(id);
    if (bars.empty() || bars.back().date != today) continue;
    const auto recent =
        bars.last(std::min(bars.size(), static_cast<std::size_t>(config.volume_window)));
    double dollar_volume = 0;
    for (const PriceBar& b : recent) dollar_volume += b.close * static_cast<double>(b.volume);
    dollar_volume /= static_cast<double>(recent.size());

    Candidate candidate;
    candidate.security = id;
    candidate.price = bars.back().close;
    // Dollar volume is unaffected by splits inside the window, so convert at today's price.
    candidate.average_daily_shares = dollar_volume / candidate.price;
    candidate.eligible = std::ssize(recent) == config.volume_window &&
                         candidate.price >= config.min_price &&
                         dollar_volume >= config.min_dollar_volume && !is_leaving(view, id);
    candidates.push_back(candidate);
  }
  return candidates;
}

std::vector<SecurityId> eligible_ids(const std::vector<Candidate>& candidates) {
  std::vector<SecurityId> ids;
  for (const Candidate& c : candidates) {
    if (c.eligible) ids.push_back(c.security);
  }
  return ids;
}

struct Position {
  std::int64_t shares = 0;
  double price = 0;  // Last known value per share.
};

class Simulation {
 public:
  Simulation(const PointInTimeStore& store, const Ranker& ranker, const BacktestConfig& config)
      : store_{store}, ranker_{ranker}, config_{config}, cash_{config.initial_cash} {}

  BacktestResult run() {
    int day = 0;
    for (const Date today : store_.calendar()) {
      for (const CorporateAction& action : store_.actions_on(today)) apply(action);
      fill_orders(today);
      const double equity = value_at_close(today);
      if (decides_on(day++, config_)) decide(today, equity);
    }
    return std::move(result_);
  }

 private:
  void apply(const CorporateAction& action) {
    const bool ends_trading = action.type == CorporateActionType::kCashMerger ||
                              action.type == CorporateActionType::kBankruptcy;
    if (ends_trading) {
      std::erase_if(queue_, [&](const Order& o) { return o.security == action.security; });
    } else if (action.type == CorporateActionType::kSplit) {
      for (Order& order : queue_) {
        if (order.security != action.security) continue;
        order.shares = whole_shares(static_cast<double>(order.shares) * action.value);
        order.average_daily_shares *= action.value;
      }
    }

    const auto held = positions_.find(action.security);
    if (held == positions_.end()) return;
    Position& position = held->second;
    const std::int64_t before = position.shares;
    const auto shares = static_cast<double>(before);
    double paid = 0;
    switch (action.type) {
      case CorporateActionType::kSplit: {
        const double exact = shares * action.value;
        position.shares = whole_shares(exact);
        position.price /= action.value;
        const double fraction = exact - static_cast<double>(position.shares);
        paid = std::max(fraction, 0.0) * position.price;
        break;
      }
      case CorporateActionType::kCashDividend:
        paid = shares * action.value;
        position.price = std::max(position.price - action.value, 0.0);
        break;
      case CorporateActionType::kCashMerger:
        paid = shares * action.value;
        position.shares = 0;
        break;
      case CorporateActionType::kBankruptcy:
        paid = shares * position.price * (1.0 - config_.delisting_loss);
        position.shares = 0;
        break;
    }
    cash_ += paid;
    result_.actions.push_back(
        {action.effective, action.security, action.type, before, position.shares, paid});
    if (position.shares == 0) positions_.erase(held);
  }

  double cost_rate(std::int64_t shares, const Order& order) const {
    return config_.half_spread +
           config_.impact * std::sqrt(static_cast<double>(shares) / order.average_daily_shares);
  }

  void fill_orders(Date today) {
    for (const Order& order : queue_) {
      const PriceBar* bar = store_.bar_on(order.security, today);
      if (!bar || order.shares == 0) continue;
      if (order.shares > 0) {
        buy(order, *bar);
      } else {
        sell(order, *bar);
      }
    }
    queue_.clear();
  }

  void buy(const Order& order, const PriceBar& bar) {
    std::int64_t shares = order.shares;
    double price = bar.open * (1.0 + cost_rate(shares, order));
    if (static_cast<double>(shares) * price > cash_) {
      // A smaller order has less impact, so what is affordable at this price stays affordable.
      shares = static_cast<std::int64_t>(cash_ / price);
      if (shares == 0) return;
      price = bar.open * (1.0 + cost_rate(shares, order));
    }
    // The division above can round up when there is no impact.
    cash_ = std::max(cash_ - static_cast<double>(shares) * price, 0.0);
    Position& position = positions_[order.security];
    position.shares += shares;
    position.price = bar.open;
    result_.fills.push_back({bar.date, order.security, shares, bar.open, price});
  }

  void sell(const Order& order, const PriceBar& bar) {
    const auto held = positions_.find(order.security);
    if (held == positions_.end()) return;
    const std::int64_t shares = std::min(-order.shares, held->second.shares);
    const double price = bar.open * (1.0 - cost_rate(shares, order));
    cash_ += static_cast<double>(shares) * price;
    held->second.shares -= shares;
    if (held->second.shares == 0) positions_.erase(held);
    result_.fills.push_back({bar.date, order.security, -shares, bar.open, price});
  }

  double value_at_close(Date today) {
    double holdings = 0;
    for (auto& [id, position] : positions_) {
      if (const PriceBar* bar = store_.bar_on(id, today)) position.price = bar->close;
      holdings += static_cast<double>(position.shares) * position.price;
    }
    result_.days.push_back({today, cash_, holdings, cash_ + holdings});
    return cash_ + holdings;
  }

  void decide(Date today, double equity) {
    const MarketView view = store_.as_of(today + kDecisionCutoff);
    // Without a price today there is nothing to base an order on, so any other holding stays.
    const std::vector<Candidate> candidates = find_candidates(view, config_);
    const std::vector<SecurityId> eligible = eligible_ids(candidates);
    const auto scores = ranker_(view, eligible);
    if (scores.size() != eligible.size()) {
      throw std::logic_error("the ranker did not return one score per security");
    }

    std::vector<Candidate> ranked;
    std::vector<Candidate> unwanted;  // Held, but not to be kept.
    auto next_score = scores.begin();
    for (Candidate candidate : candidates) {
      const auto score = candidate.eligible ? *next_score++ : std::nullopt;
      if (score && std::isfinite(*score)) {
        candidate.score = *score;
        ranked.push_back(candidate);
      } else if (positions_.contains(candidate.security)) {
        unwanted.push_back(candidate);
      }
    }
    std::ranges::sort(ranked, [](const Candidate& a, const Candidate& b) {
      return std::tie(b.score, a.security) < std::tie(a.score, b.security);
    });

    const std::size_t slots =
        config_.hold_all ? ranked.size() : static_cast<std::size_t>(config_.positions);
    const double budget = equity * (1.0 - config_.cash_buffer) / static_cast<double>(slots);
    for (std::size_t i = 0; i < ranked.size(); ++i) {
      if (i < slots) {
        ranked[i].target = static_cast<std::int64_t>(budget / ranked[i].price);
      } else if (positions_.contains(ranked[i].security)) {
        unwanted.push_back(ranked[i]);
      }
    }
    ranked.resize(std::min(ranked.size(), slots));

    std::vector<Order> sells;
    std::vector<Order> buys;  // Best first, so that a cash shortage drops the worst.
    for (const auto* group : {&unwanted, &ranked}) {
      for (const Candidate& c : *group) {
        const auto held = positions_.find(c.security);
        const std::int64_t change = c.target - (held == positions_.end() ? 0 : held->second.shares);
        const auto limit =
            static_cast<std::int64_t>(config_.max_participation * c.average_daily_shares);
        const std::int64_t shares = std::clamp(change, -limit, limit);
        if (shares == 0) continue;
        (shares < 0 ? sells : buys).push_back({today, c.security, shares, c.average_daily_shares});
      }
    }
    std::ranges::sort(sells, {}, &Order::security);
    queue_ = std::move(sells);
    queue_.insert(queue_.end(), buys.begin(), buys.end());
    result_.orders.insert(result_.orders.end(), queue_.begin(), queue_.end());
  }

  const PointInTimeStore& store_;
  const Ranker& ranker_;
  const BacktestConfig& config_;
  double cash_;
  std::map<SecurityId, Position> positions_;  // Ordered, so that sums are reproducible.
  std::vector<Order> queue_;
  BacktestResult result_;
};

}  // namespace

std::optional<double> net_margin_score(const MarketView& view, SecurityId id) {
  const auto statements = view.statements(id);
  if (statements.empty()) return std::nullopt;
  // An old quarter can be restated after a newer one is published, so the last row won't do.
  const auto latest = std::ranges::max_element(
      statements, [](const FinancialStatement& a, const FinancialStatement& b) {
        return std::tie(a.period_end, a.revision) < std::tie(b.period_end, b.revision);
      });
  if (!(latest->revenue > 0)) return std::nullopt;
  return latest->net_income / latest->revenue;
}

bool decides_on(int day, const BacktestConfig& config) {
  return day >= config.warmup_days && (day - config.warmup_days) % config.rebalance_days == 0;
}

Ranker score_each(Scorer scorer) {
  return [scorer = std::move(scorer)](const MarketView& view, std::span<const SecurityId> ids) {
    std::vector<std::optional<double>> scores;
    for (const SecurityId id : ids) scores.push_back(scorer(view, id));
    return scores;
  };
}

BacktestResult run_backtest(const PointInTimeStore& store, const Ranker& ranker,
                            const BacktestConfig& config) {
  check_config(config);
  return Simulation{store, ranker, config}.run();
}

BacktestResult run_backtest(const PointInTimeStore& store, const Scorer& scorer,
                            const BacktestConfig& config) {
  return run_backtest(store, score_each(scorer), config);
}

std::vector<SecurityId> eligible_securities(const MarketView& view, const BacktestConfig& config) {
  check_config(config);
  return eligible_ids(find_candidates(view, config));
}

BacktestSummary summarize(const BacktestResult& result, double initial_cash, int skipped_days) {
  BacktestSummary summary;
  for (const Fill& fill : result.fills) {
    const auto shares = static_cast<double>(std::abs(fill.shares));
    summary.traded_value += shares * fill.open;
    summary.costs += shares * std::abs(fill.price - fill.open);
  }
  const std::span<const DailyValue> all{result.days};
  const auto days = all.subspan(std::min(all.size(), static_cast<std::size_t>(skipped_days)));
  if (days.empty()) return summary;

  double previous = initial_cash;
  double peak = initial_cash;
  double sum = 0;
  double squares = 0;
  double equity = 0;
  for (const DailyValue& day : days) {
    const double change = previous > 0 ? day.equity / previous - 1.0 : 0.0;
    sum += change;
    squares += change * change;
    equity += day.equity;
    previous = day.equity;
    peak = std::max(peak, day.equity);
    summary.max_drawdown = std::max(summary.max_drawdown, 1.0 - day.equity / peak);
  }
  const auto n = static_cast<double>(days.size());
  const double mean = sum / n;
  const double deviation = std::sqrt(std::max(squares / n - mean * mean, 0.0));
  summary.total_return = previous / initial_cash - 1.0;
  summary.annual_return = std::pow(previous / initial_cash, kTradingDaysPerYear / n) - 1.0;
  if (equity > 0) {
    summary.turnover = 0.5 * summary.traded_value / (equity / n) * kTradingDaysPerYear / n;
  }
  summary.annual_volatility = deviation * std::sqrt(kTradingDaysPerYear);
  if (deviation > 0) summary.sharpe = mean / deviation * std::sqrt(kTradingDaysPerYear);
  return summary;
}

}  // namespace signalforge
