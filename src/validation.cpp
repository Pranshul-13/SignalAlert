#include "signalforge/validation.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <ranges>
#include <tuple>

namespace signalforge {
namespace {

class Validator {
 public:
  explicit Validator(const MarketData& data) : data_{data} {}

  std::vector<std::string> run() {
    check_calendar();
    check_securities();
    check_tickers();
    check_bars();
    check_actions();
    check_statements();
    return std::move(problems_);
  }

 private:
  void report(std::string problem) { problems_.push_back(std::move(problem)); }

  // Reports rows that are out of order or share a key.
  template <typename Rows, typename Key>
  void check_order(const Rows& rows, Key key, const char* name) {
    for (std::size_t i = 1; i < rows.size(); ++i) {
      if (!(key(rows[i - 1]) < key(rows[i]))) {
        report(std::format("{} row {} is out of order or duplicated", name, i));
      }
    }
  }

  const Security* find(SecurityId id, const char* name) {
    const auto found = securities_.find(id);
    if (found != securities_.end()) return found->second;
    report(std::format("{} refers to unknown security {}", name, id.value));
    return nullptr;
  }

  bool is_trading_day(Date date) const { return std::ranges::binary_search(data_.calendar, date); }

  void check_calendar() {
    check_order(data_.calendar, [](Date date) { return date; }, "calendar");
  }

  void check_securities() {
    check_order(data_.securities, [](const Security& s) { return s.id; }, "securities");
    for (const Security& s : data_.securities) {
      securities_[s.id] = &s;
      if (s.delisted && *s.delisted <= s.listed) {
        report(std::format("security {} delists on or before its listing date", s.id.value));
      }
    }
  }

  void check_tickers() {
    check_order(
        data_.tickers, [](const TickerPeriod& t) { return std::tie(t.security, t.from); },
        "tickers");
    std::map<SecurityId, std::vector<const TickerPeriod*>> by_security;
    std::map<std::string, std::vector<const TickerPeriod*>> by_ticker;
    for (const TickerPeriod& t : data_.tickers) {
      find(t.security, "ticker");
      if (t.to && *t.to <= t.from) report(std::format("ticker {} has an empty period", t.ticker));
      by_security[t.security].push_back(&t);
      by_ticker[t.ticker].push_back(&t);
    }
    // A security's tickers must cover its whole listed life without a gap or overlap.
    for (const Security& s : data_.securities) {
      const auto& periods = by_security[s.id];
      bool covered =
          !periods.empty() && periods.front()->from == s.listed && periods.back()->to == s.delisted;
      for (std::size_t i = 1; i < periods.size(); ++i) {
        covered = covered && periods[i - 1]->to == periods[i]->from;
      }
      if (!covered) {
        report(
            std::format("security {} does not have exactly one ticker at all times", s.id.value));
      }
    }
    for (auto& [ticker, periods] : by_ticker) {
      std::ranges::sort(periods, {}, &TickerPeriod::from);
      for (std::size_t i = 1; i < periods.size(); ++i) {
        if (!periods[i - 1]->to || *periods[i - 1]->to > periods[i]->from) {
          report(std::format("ticker {} belongs to two securities at once", ticker));
        }
      }
    }
  }

  void check_bars() {
    check_order(data_.bars, [](const PriceBar& b) { return std::tie(b.security, b.date); }, "bars");
    for (const PriceBar& b : data_.bars) {
      const auto where = [&] {
        return std::format("bar for security {} on {}", b.security.value, format_date(b.date));
      };
      // Written so that NaN fails.
      const bool sane = b.low > 0 && b.low <= std::min(b.open, b.close) &&
                        b.high >= std::max(b.open, b.close) && std::isfinite(b.high) &&
                        b.volume >= 0;
      if (!sane) report(where() + " has inconsistent prices or volume");
      if (!is_trading_day(b.date)) report(where() + " is not on a trading day");
      if (b.known_at < b.date + kMarketClose) report(where() + " is known before the close");
      const Security* s = find(b.security, "bar");
      if (s && (b.date < s->listed || (s->delisted && b.date >= *s->delisted))) {
        report(where() + " is outside its listed life");
      }
    }
  }

  void check_actions() {
    check_order(
        data_.actions,
        [](const CorporateAction& a) { return std::tie(a.security, a.effective, a.type); },
        "actions");
    for (const CorporateAction& a : data_.actions) {
      const auto where = [&] {
        return std::format("action for security {} on {}", a.security.value,
                           format_date(a.effective));
      };
      const bool bankruptcy = a.type == CorporateActionType::kBankruptcy;
      if (!bankruptcy && !(a.value > 0 && std::isfinite(a.value))) {
        report(where() + " has an invalid value");
      }
      if (!is_trading_day(a.effective)) report(where() + " is not on a trading day");
      if (a.known_at >= a.effective + kMarketOpen) report(where() + " is known after it applies");
      const Security* s = find(a.security, "action");
      if (!s) continue;
      const bool final_action = bankruptcy || a.type == CorporateActionType::kCashMerger;
      if (final_action ? s->delisted != a.effective
                       : a.effective < s->listed || (s->delisted && a.effective >= *s->delisted)) {
        report(where() + " does not fit its listed life");
      }
    }
  }

  void check_statements() {
    check_order(
        data_.statements,
        [](const FinancialStatement& f) {
          return std::tie(f.security, f.known_at, f.period_end, f.revision);
        },
        "statements");
    std::map<std::pair<SecurityId, Date>, int> next_revision;
    for (const FinancialStatement& f : data_.statements) {
      find(f.security, "statement");
      const auto where = [&] {
        return std::format("statement for security {} for {}", f.security.value,
                           format_date(f.period_end));
      };
      if (f.known_at < f.period_end + std::chrono::days{1}) {
        report(where() + " is known before its period ends");
      }
      if (f.revision != next_revision[{f.security, f.period_end}]++) {
        report(where() + " has revisions out of sequence");
      }
    }
  }

  const MarketData& data_;
  std::map<SecurityId, const Security*> securities_;
  std::vector<std::string> problems_;
};

}  // namespace

std::vector<std::string> validate(const MarketData& data) { return Validator{data}.run(); }

}  // namespace signalforge
