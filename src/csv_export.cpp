#include "signalforge/csv_export.hpp"

#include <cstdint>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace signalforge {
namespace {

// 64-bit FNV-1a. It detects accidental differences between runs, not tampering.
class ContentHash {
 public:
  void add(std::string_view text) {
    for (const char c : text) {
      value_ ^= static_cast<unsigned char>(c);
      value_ *= 0x100000001b3ULL;
    }
  }
  std::string hex() const { return std::format("{:016x}", value_); }

 private:
  std::uint64_t value_ = 0xcbf29ce484222325ULL;
};

void write_file(const std::filesystem::path& path, std::string_view text) {
  std::ofstream file{path, std::ios::binary};
  file.write(text.data(), static_cast<std::streamsize>(text.size()));
  file.close();
  if (!file) throw std::runtime_error("cannot write " + path.string());
}

std::string optional_date(const std::optional<Date>& date) {
  return date ? format_date(*date) : std::string{};
}

std::string_view action_name(CorporateActionType type) {
  switch (type) {
    case CorporateActionType::kSplit:
      return "split";
    case CorporateActionType::kCashDividend:
      return "cash_dividend";
    case CorporateActionType::kCashMerger:
      return "cash_merger";
    case CorporateActionType::kBankruptcy:
      return "bankruptcy";
  }
  throw std::logic_error("unknown corporate action type");
}

}  // namespace

std::string export_csv(const MarketData& data, const SyntheticMarketConfig& config,
                       const std::filesystem::path& directory) {
  std::filesystem::create_directories(directory);
  ContentHash hash;
  const auto write_table = [&](const char* name, const std::string& text) {
    hash.add(name);
    hash.add(text);
    write_file(directory / name, text);
  };

  std::string text = "date\n";
  auto out = std::back_inserter(text);
  for (const Date date : data.calendar) std::format_to(out, "{}\n", format_date(date));
  write_table("calendar.csv", text);

  text = "security_id,sector,listed,delisted\n";
  for (const auto& s : data.securities) {
    std::format_to(out, "{},{},{},{}\n", s.id.value, s.sector, format_date(s.listed),
                   optional_date(s.delisted));
  }
  write_table("securities.csv", text);

  text = "security_id,ticker,from,to\n";
  for (const auto& t : data.tickers) {
    std::format_to(out, "{},{},{},{}\n", t.security.value, t.ticker, format_date(t.from),
                   optional_date(t.to));
  }
  write_table("tickers.csv", text);

  text = "security_id,date,open,high,low,close,volume,known_at\n";
  for (const auto& b : data.bars) {
    std::format_to(out, "{},{},{},{},{},{},{},{}\n", b.security.value, format_date(b.date), b.open,
                   b.high, b.low, b.close, b.volume, format_timestamp(b.known_at));
  }
  write_table("bars.csv", text);

  text = "security_id,type,effective,value,known_at\n";
  for (const auto& a : data.actions) {
    std::format_to(out, "{},{},{},{},{}\n", a.security.value, action_name(a.type),
                   format_date(a.effective), a.value, format_timestamp(a.known_at));
  }
  write_table("actions.csv", text);

  text =
      "security_id,period_end,revision,known_at,revenue,net_income,free_cash_flow,total_debt,"
      "shareholders_equity,shares_outstanding\n";
  for (const auto& f : data.statements) {
    std::format_to(out, "{},{},{},{},{:.0f},{:.0f},{:.0f},{:.0f},{:.0f},{}\n", f.security.value,
                   format_date(f.period_end), f.revision, format_timestamp(f.known_at), f.revenue,
                   f.net_income, f.free_cash_flow, f.total_debt, f.shareholders_equity,
                   f.shares_outstanding);
  }
  write_table("statements.csv", text);

  text = std::format(
      R"({{
  "signalforge_version": "{}",
  "content_hash": "{}",
  "config": {{
    "seed": {},
    "securities": {},
    "trading_days": {},
    "start": "{}",
    "signal_strength": {},
    "market_volatility": {},
    "stock_volatility": {},
    "late_listing_share": {},
    "annual_split_probability": {},
    "dividend_payer_share": {},
    "annual_dividend_yield": {},
    "annual_delisting_probability": {},
    "annual_rename_probability": {},
    "restatement_probability": {}
  }},
  "rows": {{
    "calendar": {},
    "securities": {},
    "tickers": {},
    "bars": {},
    "actions": {},
    "statements": {}
  }}
}}
)",
      SIGNALFORGE_VERSION, hash.hex(), config.seed, config.securities, config.trading_days,
      format_date(config.start), config.signal_strength, config.market_volatility,
      config.stock_volatility, config.late_listing_share, config.annual_split_probability,
      config.dividend_payer_share, config.annual_dividend_yield,
      config.annual_delisting_probability, config.annual_rename_probability,
      config.restatement_probability, data.calendar.size(), data.securities.size(),
      data.tickers.size(), data.bars.size(), data.actions.size(), data.statements.size());
  write_file(directory / "manifest.json", text);
  return hash.hex();
}

}  // namespace signalforge
