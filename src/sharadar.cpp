#include "signalforge/sharadar.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <map>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>

#include "csv_reader.hpp"
#include "file_util.hpp"
#include "signalforge/validation.hpp"

namespace signalforge {
namespace {

// These describe a company or its counterpart in a deal, and change no holding of the security.
constexpr std::array<std::string_view, 14> kInformational{
    "acquisitionof", "exchangefrom", "exchangeto",     "initiated",     "listed",
    "mergerfrom",    "namechangeto", "namechangefrom", "relation",      "sicchangefrom",
    "sicchangeto",   "spinoff",      "spunofffrom",    "tickerchangeto"};

Date read_date(const CsvTable& table, std::size_t row, std::size_t column) {
  const auto date = parse_date(table.at(row, column));
  if (!date) throw std::runtime_error(table.where(row) + " has an invalid date");
  return *date;
}

double read_number(const CsvTable& table, std::size_t row, std::size_t column) {
  const std::string& text = table.at(row, column);
  double value = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size() || !std::isfinite(value)) {
    throw std::runtime_error(table.where(row) + " has a missing or invalid number");
  }
  return value;
}

struct Split {
  Date effective;
  double ratio = 1;
};

class Converter {
 public:
  explicit Converter(const SharadarTables& tables)
      : tickers_{"tickers.csv", tables.tickers},
        stocks_{"stocks.csv", tables.stocks},
        actions_{"actions.csv", tables.actions},
        fundamentals_{"fundamentals.csv", tables.fundamentals} {}

  MarketData run() {
    read_securities();
    read_calendar();
    read_actions();
    read_bars();
    read_statements();
    if (const auto problems = validate(data_); !problems.empty()) {
      throw std::runtime_error("inconsistent Sharadar data: " + problems.front());
    }
    return std::move(data_);
  }

 private:
  // The table covers every security Sharadar knows, so keep those that have prices here.
  void read_securities() {
    const auto priced = stocks_.column("ticker");
    for (std::size_t row = 0; row < stocks_.rows(); ++row) ids_[stocks_.at(row, priced)] = {};

    const auto table = tickers_.column("table");
    const auto ticker = tickers_.column("ticker");
    const auto id = tickers_.column("permaticker");
    const auto sector = tickers_.column("sector");
    const auto delisted = tickers_.column("isdelisted");
    const auto listed = tickers_.column("firstpricedate");
    for (std::size_t row = 0; row < tickers_.rows(); ++row) {
      const std::string& kind = tickers_.at(row, table);
      const auto wanted = ids_.find(tickers_.at(row, ticker));
      if ((kind != "stocks" && kind != "SEP") || wanted == ids_.end()) continue;
      if (tickers_.at(row, delisted) != "N") {
        throw std::runtime_error(tickers_.where(row) +
                                 " is a delisted security, which is not supported yet");
      }
      const std::string& text = tickers_.at(row, id);
      const auto [end, error] =
          std::from_chars(text.data(), text.data() + text.size(), wanted->second.value);
      if (error != std::errc{} || end != text.data() + text.size() || wanted->second.value == 0) {
        throw std::runtime_error(tickers_.where(row) + " has an invalid permaticker");
      }
      data_.securities.push_back(
          {wanted->second, tickers_.at(row, sector), read_date(tickers_, row, listed), {}});
    }
    for (const auto& [name, security] : ids_) {
      if (security.value == 0) throw std::runtime_error("tickers.csv has no stock " + name);
    }
    std::ranges::sort(data_.securities, {}, &Security::id);
  }

  // There is no table of trading days, so a day counts if anything traded.
  void read_calendar() {
    const auto date = stocks_.column("date");
    for (std::size_t row = 0; row < stocks_.rows(); ++row) {
      data_.calendar.push_back(read_date(stocks_, row, date));
    }
    std::ranges::sort(data_.calendar);
    const auto repeated = std::ranges::unique(data_.calendar);
    data_.calendar.erase(repeated.begin(), repeated.end());
    if (data_.calendar.empty()) throw std::runtime_error("stocks.csv has no rows");
  }

  void read_actions() {
    const auto date = actions_.column("date");
    const auto action = actions_.column("action");
    const auto ticker = actions_.column("ticker");
    const auto value = actions_.column("value");
    const auto other = actions_.column("contraticker");

    struct Payment {
      double cash = 0;
      bool spinoff = false;        // New shares were handed out,
      bool spinoff_value = false;  // and this is what they were worth.
    };
    std::map<std::pair<SecurityId, Date>, Payment> payments;
    std::map<SecurityId, std::map<Date, std::string>> old_tickers;  // By last day plus one.
    for (std::size_t row = 0; row < actions_.rows(); ++row) {
      const auto found = ids_.find(actions_.at(row, ticker));
      if (found == ids_.end()) continue;
      const SecurityId id = found->second;
      const Date day = read_date(actions_, row, date);
      if (day < data_.calendar.front() || day > data_.calendar.back()) continue;
      const std::string& kind = actions_.at(row, action);
      if (kind == "split") {
        const double ratio = read_number(actions_, row, value);
        if (!(ratio > 0)) throw std::runtime_error(actions_.where(row) + " has an invalid ratio");
        splits_[id].push_back({day, ratio});
        data_.actions.push_back({id, CorporateActionType::kSplit, day, ratio, day});
      } else if (kind == "dividend") {
        payments[{id, day}].cash += read_number(actions_, row, value);
      } else if (kind == "spinoffdividend") {
        payments[{id, day}].cash += read_number(actions_, row, value);
        payments[{id, day}].spinoff_value = true;
      } else if (kind == "tickerchangefrom") {
        old_tickers[id][day] = actions_.at(row, other);
      } else if (std::ranges::find(kInformational, kind) == kInformational.end()) {
        throw std::runtime_error(std::format("{} has the action {}, which is not supported yet",
                                             actions_.where(row), kind));
      }
      if (kind == "spinoff") payments[{id, day}].spinoff = true;
    }

    // Dividends are restated for later splits, so this needs every split to be known.
    for (const auto& [key, payment] : payments) {
      const auto [id, day] = key;
      if (payment.spinoff && !payment.spinoff_value) {
        throw std::runtime_error(std::format("the spinoff by security {} on {} has no value",
                                             id.value, format_date(day)));
      }
      data_.actions.push_back(
          {id, CorporateActionType::kCashDividend, day, payment.cash * later_splits(id, day), day});
    }
    std::ranges::sort(data_.actions, [](const CorporateAction& a, const CorporateAction& b) {
      return std::tie(a.security, a.effective, a.type) < std::tie(b.security, b.effective, b.type);
    });

    std::map<SecurityId, std::string> current;
    for (const auto& [name, id] : ids_) current[id] = name;
    for (const Security& s : data_.securities) {
      Date from = s.listed;
      for (const auto& [to, name] : old_tickers[s.id]) {
        data_.tickers.push_back({s.id, name, from, to});
        from = to;
      }
      data_.tickers.push_back({s.id, current[s.id], from, {}});
    }
  }

  // Shares held today per share held at the end of `day`.
  double later_splits(SecurityId id, Date day) const {
    double ratio = 1;
    if (const auto found = splits_.find(id); found != splits_.end()) {
      for (const Split& split : found->second) {
        if (split.effective > day) ratio *= split.ratio;
      }
    }
    return ratio;
  }

  void read_bars() {
    const auto ticker = stocks_.column("ticker");
    const auto date = stocks_.column("date");
    const auto open = stocks_.column("open");
    const auto high = stocks_.column("high");
    const auto low = stocks_.column("low");
    const auto close = stocks_.column("close");
    const auto volume = stocks_.column("volume");
    const auto unadjusted = stocks_.column("closeunadj");
    for (std::size_t row = 0; row < stocks_.rows(); ++row) {
      const SecurityId id = ids_.at(stocks_.at(row, ticker));
      const Date day = read_date(stocks_, row, date);
      const double ratio = later_splits(id, day);
      const auto as_traded = [&](std::size_t column) {
        return read_number(stocks_, row, column) * ratio;
      };
      // Both closes are rounded to a cent, the adjusted one before it is scaled back up.
      const double tolerance = 0.006 * (ratio + 1);
      PriceBar bar{id,
                   day,
                   as_traded(open),
                   as_traded(high),
                   as_traded(low),
                   read_number(stocks_, row, unadjusted),
                   std::llround(read_number(stocks_, row, volume) / ratio),
                   day + kMarketClose};
      if (std::abs(as_traded(close) - bar.close) > tolerance) {
        throw std::runtime_error(stocks_.where(row) +
                                 " has an unadjusted close that the splits do not explain");
      }
      // Rounding can leave the exact close just outside the scaled range. Anything more is left
      // for validate() to reject.
      if (bar.close > bar.high && bar.close - bar.high <= tolerance) bar.high = bar.close;
      if (bar.close < bar.low && bar.low - bar.close <= tolerance) bar.low = bar.close;
      data_.bars.push_back(bar);
    }
    std::ranges::sort(data_.bars, [](const PriceBar& a, const PriceBar& b) {
      return std::tie(a.security, a.date) < std::tie(b.security, b.date);
    });
  }

  void read_statements() {
    const auto ticker = fundamentals_.column("ticker");
    const auto dimension = fundamentals_.column("dimension");
    const auto filed = fundamentals_.column("date");
    const auto period = fundamentals_.column("reportperiod");
    const auto revenue = fundamentals_.column("revenueusd");
    const auto net_income = fundamentals_.column("netinc");
    const auto cash_flow = fundamentals_.column("fcf");
    const auto debt = fundamentals_.column("debtusd");
    const auto equity = fundamentals_.column("equityusd");
    const auto shares = fundamentals_.column("sharesbas");
    for (std::size_t row = 0; row < fundamentals_.rows(); ++row) {
      const auto found = ids_.find(fundamentals_.at(row, ticker));
      if (found == ids_.end()) continue;
      // The other dimensions contain restated figures without saying when they were published.
      if (fundamentals_.at(row, dimension) != "ARQ") {
        throw std::runtime_error(fundamentals_.where(row) + " is not in dimension ARQ");
      }
      const Date day = read_date(fundamentals_, row, filed);
      data_.statements.push_back(
          {found->second, read_date(fundamentals_, row, period), 0, day + std::chrono::days{1},
           read_number(fundamentals_, row, revenue), read_number(fundamentals_, row, net_income),
           read_number(fundamentals_, row, cash_flow), read_number(fundamentals_, row, debt),
           read_number(fundamentals_, row, equity),
           std::llround(read_number(fundamentals_, row, shares) /
                        later_splits(found->second, day))});
    }
    std::ranges::sort(data_.statements,
                      [](const FinancialStatement& a, const FinancialStatement& b) {
                        return std::tie(a.security, a.known_at, a.period_end) <
                               std::tie(b.security, b.known_at, b.period_end);
                      });
    std::map<std::pair<SecurityId, Date>, int> revisions;
    for (FinancialStatement& f : data_.statements) {
      f.revision = revisions[{f.security, f.period_end}]++;
    }
  }

  CsvTable tickers_;
  CsvTable stocks_;
  CsvTable actions_;
  CsvTable fundamentals_;
  std::map<std::string, SecurityId, std::less<>> ids_;  // By current ticker.
  std::map<SecurityId, std::vector<Split>> splits_;
  MarketData data_;
};

}  // namespace

MarketData convert_sharadar(const SharadarTables& tables) { return Converter{tables}.run(); }

MarketData load_sharadar(const std::filesystem::path& directory) {
  return convert_sharadar(
      {read_file(directory / "tickers.csv"), read_file(directory / "stocks.csv"),
       read_file(directory / "actions.csv"), read_file(directory / "fundamentals.csv")});
}

}  // namespace signalforge
