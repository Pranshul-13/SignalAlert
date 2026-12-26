#include "signalforge/synthetic_market.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "signalforge/random.hpp"

namespace signalforge {
namespace {

using std::chrono::days;

constexpr double kTradingDaysPerYear = 252.0;
constexpr double kOvernightVarianceShare = 0.2;
constexpr int kAnnouncementLead = 10;  // Trading days between an announcement and its effect.
constexpr int kMinTradingLife = 60;    // Trading days before a security may delist.
constexpr days kTickerReuseGap{30};
constexpr std::array<std::string_view, 6> kSectors = {"Technology", "Healthcare",  "Financials",
                                                      "Energy",     "Industrials", "Consumer"};

// Each kind of event draws from its own stream, so changing one setting leaves the others' random
// numbers alone.
enum class Stream : std::uint64_t {
  kMarket,
  kProfile,
  kLifecycle,
  kSplits,
  kStatements,
  kRestatements,
  kPrices
};

Random stream_for(const SyntheticMarketConfig& config, Stream stream, std::uint32_t security = 0) {
  return Random{config.seed,
                (static_cast<std::uint64_t>(security) << 8) | static_cast<std::uint64_t>(stream)};
}

void require(bool condition, const char* message) {
  if (!condition) throw std::invalid_argument(message);
}

void check_config(const SyntheticMarketConfig& c) {
  const auto is_share = [](double value) { return value >= 0.0 && value <= 1.0; };
  require(c.securities > 0, "securities must be positive");
  require(c.trading_days > 0, "trading_days must be positive");
  require(std::isfinite(c.signal_strength) && std::abs(c.signal_strength) <= 0.01,
          "signal_strength must be between -0.01 and 0.01");
  require(c.market_volatility >= 0.0 && c.market_volatility <= 0.1,
          "market_volatility must be between 0 and 0.1");
  require(c.stock_volatility >= 0.0 && c.stock_volatility <= 0.1,
          "stock_volatility must be between 0 and 0.1");
  require(is_share(c.annual_dividend_yield), "annual_dividend_yield must be between 0 and 1");
  for (const double value :
       {c.late_listing_share, c.annual_split_probability, c.dividend_payer_share,
        c.annual_delisting_probability, c.annual_rename_probability, c.restatement_probability}) {
    require(is_share(value), "shares and probabilities must be between 0 and 1");
  }
}

std::vector<Date> make_calendar(Date start, int trading_days) {
  std::vector<Date> calendar;
  calendar.reserve(static_cast<std::size_t>(trading_days));
  for (Date date = start; std::ssize(calendar) < trading_days; date += days{1}) {
    if (is_weekday(date)) calendar.push_back(date);
  }
  return calendar;
}

double round_to(double value, double scale) { return std::round(value * scale) / scale; }
double round_price(double price) { return std::max(round_to(price, 1e4), 1e-4); }

// Market-wide shocks, shared by every security.
struct MarketShocks {
  std::vector<double> overnight;
  std::vector<double> intraday;
};

MarketShocks make_market_shocks(const SyntheticMarketConfig& config) {
  Random random = stream_for(config, Stream::kMarket);
  MarketShocks shocks;
  for (int day = 0; day < config.trading_days; ++day) {
    shocks.overnight.push_back(random.normal());
    shocks.intraday.push_back(random.normal());
  }
  return shocks;
}

// Calendar positions of the events in one security's life.
struct Lifecycle {
  int first_bar = 0;
  int last_bar = 0;
  bool delists = false;
  bool merger = false;
  std::optional<int> rename;
};

Lifecycle make_lifecycle(const SyntheticMarketConfig& config, std::uint32_t id) {
  Random random = stream_for(config, Stream::kLifecycle, id);
  Lifecycle life;
  const int final_day = config.trading_days - 1;
  const bool lists_late = random.chance(config.late_listing_share);
  const double listing_position = random.uniform();
  if (lists_late) life.first_bar = static_cast<int>(listing_position * config.trading_days);

  life.last_bar = final_day;
  // The delisting takes effect on the following trading day, which must be in the calendar.
  for (int day = life.first_bar + kMinTradingLife; day < final_day; ++day) {
    if (random.chance(config.annual_delisting_probability / kTradingDaysPerYear)) {
      life.last_bar = day;
      life.delists = true;
      break;
    }
  }
  life.merger = random.chance(0.5);
  for (int day = life.first_bar + 1; day <= life.last_bar; ++day) {
    if (random.chance(config.annual_rename_probability / kTradingDaysPerYear)) {
      life.rename = day;
      break;
    }
  }
  return life;
}

// Split ratio for each trading day, or 1 where there is none.
std::vector<double> make_splits(const SyntheticMarketConfig& config, std::uint32_t id,
                                const Lifecycle& life) {
  Random random = stream_for(config, Stream::kSplits, id);
  std::vector<double> ratios(static_cast<std::size_t>(config.trading_days), 1.0);
  for (int day = life.first_bar + kAnnouncementLead; day <= life.last_bar; ++day) {
    if (random.chance(config.annual_split_probability / kTradingDaysPerYear)) {
      ratios[static_cast<std::size_t>(day)] = static_cast<double>(random.integer(2, 4));
    }
  }
  return ratios;
}

struct PublishedStatement {
  FinancialStatement figures;  // Share count is filled in once splits have been applied.
  double signal = 0;
};

std::vector<PublishedStatement> make_statements(const SyntheticMarketConfig& config, SecurityId id,
                                                Date first, Date last) {
  using namespace std::chrono;
  Random random = stream_for(config, Stream::kStatements, id.value);
  double revenue = 1e8 * std::exp(random.normal());
  double equity = revenue * random.uniform(0.5, 2.0);
  const double debt_ratio = random.uniform(0.0, 1.5);

  std::vector<PublishedStatement> result;
  const year_month_day start{first - days{100}};
  // Last month of the calendar quarter containing `start`.
  year_month quarter{start.year(), month{(static_cast<unsigned>(start.month()) + 2) / 3 * 3}};
  for (;; quarter += months{3}) {
    const Date period_end{quarter / std::chrono::last};
    if (period_end > last) break;
    revenue *= std::exp(0.01 + 0.04 * random.normal());
    const double signal = random.normal();
    const Date published = weekday_on_or_after(period_end + days{random.integer(20, 45)});
    const double net_income = revenue * (kBaseNetMargin + kMarginPerSignal * signal);
    equity += 0.5 * net_income;
    const double cash_conversion = random.uniform(0.6, 1.1);
    if (published < first || published > last) continue;

    FinancialStatement figures;
    figures.security = id;
    figures.period_end = period_end;
    figures.known_at = published + kEveningRelease;
    figures.revenue = std::round(revenue);
    figures.net_income = std::round(net_income);
    figures.free_cash_flow = std::round(net_income * cash_conversion);
    figures.shareholders_equity = std::round(equity);
    figures.total_debt = std::round(equity * debt_ratio);
    result.push_back({figures, signal});
  }
  return result;
}

void add_statements(const SyntheticMarketConfig& config,
                    const std::vector<PublishedStatement>& published,
                    const std::vector<double>& splits, std::int64_t shares, Date last,
                    MarketData& data) {
  if (published.empty()) return;
  const auto first_row = std::ssize(data.statements);
  Random random =
      stream_for(config, Stream::kRestatements, published.front().figures.security.value);
  const auto shares_at = [&](Timestamp time) {
    double count = static_cast<double>(shares);
    for (std::size_t d = 0; d < splits.size() && data.calendar[d] + kMarketOpen <= time; ++d) {
      count *= splits[d];
    }
    return static_cast<std::int64_t>(count);
  };
  for (const auto& statement : published) {
    FinancialStatement row = statement.figures;
    row.shares_outstanding = shares_at(row.known_at);
    data.statements.push_back(row);

    const bool restated = random.chance(config.restatement_probability);
    const auto delay = days{random.integer(30, 80)};
    const double change = 1.0 + 0.1 * random.normal();
    const Date original = std::chrono::floor<days>(row.known_at);
    const Date restated_on = weekday_on_or_after(original + delay);
    if (!restated || restated_on > last) continue;
    row.revision = 1;
    row.known_at = restated_on + kEveningRelease;
    row.shares_outstanding = shares_at(row.known_at);
    row.net_income = std::round(row.net_income * change);
    row.free_cash_flow = std::round(row.free_cash_flow * change);
    data.statements.push_back(row);
  }
  std::sort(data.statements.begin() + first_row, data.statements.end(),
            [](const auto& a, const auto& b) {
              return std::tie(a.known_at, a.period_end, a.revision) <
                     std::tie(b.known_at, b.period_end, b.revision);
            });
}

void add_security(const SyntheticMarketConfig& config, const MarketShocks& market, SecurityId id,
                  const Lifecycle& life, MarketData& data) {
  const auto date_at = [&](int day) { return data.calendar[static_cast<std::size_t>(day)]; };
  const Date first = date_at(life.first_bar);
  const Date last = date_at(life.last_bar);

  Random profile = stream_for(config, Stream::kProfile, id.value);
  Security security{id, std::string{kSectors[id.value % kSectors.size()]}, first, std::nullopt};
  if (life.delists) security.delisted = date_at(life.last_bar + 1);
  data.securities.push_back(security);

  const double beta = profile.uniform(0.5, 1.5);
  const std::int64_t shares = profile.integer(10, 500) * 1'000'000;
  const bool pays_dividends = profile.chance(config.dividend_payer_share);
  const int dividend_offset = static_cast<int>(profile.integer(0, 62));
  double close = profile.uniform(20.0, 200.0);  // Unrounded, as traded.

  const auto splits = make_splits(config, id.value, life);
  const auto statements = make_statements(config, id, first, last);
  add_statements(config, statements, splits, shares, last, data);

  const double market_sd = beta * config.market_volatility;
  const double total_variance =
      market_sd * market_sd + config.stock_volatility * config.stock_volatility;
  const double overnight_scale = std::sqrt(kOvernightVarianceShare);
  const double intraday_scale = std::sqrt(1.0 - kOvernightVarianceShare);

  Random random = stream_for(config, Stream::kPrices, id.value);
  double base_volume = static_cast<double>(shares) / 200.0;
  double signal = 0.0;
  std::size_t next_statement = 0;
  std::optional<CorporateAction> pending_dividend;

  for (int day = life.first_bar; day <= life.last_bar; ++day) {
    const auto index = static_cast<std::size_t>(day);
    const Date today = data.calendar[index];

    if (splits[index] != 1.0) {
      close /= splits[index];
      base_volume *= splits[index];
      data.actions.push_back({id, CorporateActionType::kSplit, today, splits[index],
                              date_at(day - kAnnouncementLead) + kEveningRelease});
    }
    if (pending_dividend && pending_dividend->effective == today) {
      // A price that has collapsed since the announcement can't fall below zero.
      pending_dividend->value = std::min(pending_dividend->value, round_to(close / 2, 1e4));
      close -= pending_dividend->value;
      data.actions.push_back(*pending_dividend);
      pending_dividend.reset();
    }

    // Subtracting half the variance keeps the expected price unchanged. The signal acts only
    // between open and close, so a trade at the open after publication captures all of it.
    const double overnight = overnight_scale * (market_sd * market.overnight[index] +
                                                config.stock_volatility * random.normal());
    const double intraday = intraday_scale * (market_sd * market.intraday[index] +
                                              config.stock_volatility * random.normal());
    while (next_statement < statements.size() &&
           statements[next_statement].figures.known_at < today + kMarketOpen) {
      signal = statements[next_statement++].signal;
    }
    const double open =
        close * std::exp(overnight - 0.5 * kOvernightVarianceShare * total_variance);
    close = open * std::exp(intraday - 0.5 * (1.0 - kOvernightVarianceShare) * total_variance +
                            config.signal_strength * signal);
    const double range = 0.3 * std::sqrt(total_variance);
    const double high = std::max(open, close) * (1.0 + range * std::abs(random.normal()));
    const double low = std::min(open, close) / (1.0 + range * std::abs(random.normal()));
    const double volume = base_volume * std::exp(0.4 * random.normal());
    data.bars.push_back({id, today, round_price(open), round_price(high), round_price(low),
                         round_price(close), std::max<std::int64_t>(std::llround(volume), 1),
                         today + kMarketClose});

    const int ex_day = day + kAnnouncementLead;
    if (pays_dividends && (day - life.first_bar) % 63 == dividend_offset &&
        ex_day <= life.last_bar) {
      // A split before the payment date reduces the amount per share.
      double split_factor = 1.0;
      for (int d = day + 1; d <= ex_day; ++d) split_factor *= splits[static_cast<std::size_t>(d)];
      const double amount =
          round_to(close * config.annual_dividend_yield / 4.0 / split_factor, 1e4);
      if (amount > 0.0) {
        pending_dividend = CorporateAction{id, CorporateActionType::kCashDividend, date_at(ex_day),
                                           amount, today + kEveningRelease};
      }
    }
  }

  if (life.delists) {
    // Paying the final close keeps a merger from adding or removing value.
    data.actions.push_back(
        {id, life.merger ? CorporateActionType::kCashMerger : CorporateActionType::kBankruptcy,
         *security.delisted, life.merger ? round_price(close) : 0.0, last + kEveningRelease});
  }
}

// Gives late listings the ticker of a security that has stopped using it, where one is free.
void add_tickers(const std::vector<Lifecycle>& lives, MarketData& data) {
  struct Need {
    Date from;
    SecurityId security;
    std::optional<Date> to;
    bool listing;
  };
  struct FreeTicker {
    Date since;
    std::string ticker;
  };
  std::vector<Need> needs;
  for (std::size_t i = 0; i < lives.size(); ++i) {
    const Security& security = data.securities[i];
    if (const auto rename = lives[i].rename) {
      const Date renamed = data.calendar[static_cast<std::size_t>(*rename)];
      needs.push_back({security.listed, security.id, renamed, true});
      needs.push_back({renamed, security.id, security.delisted, false});
    } else {
      needs.push_back({security.listed, security.id, security.delisted, true});
    }
  }
  std::ranges::sort(needs, [](const Need& a, const Need& b) {
    return std::tie(a.from, a.security) < std::tie(b.from, b.security);
  });

  std::vector<FreeTicker> free;
  int issued = 0;
  for (const Need& need : needs) {
    std::string ticker;
    const auto reusable = std::ranges::find_if(
        free, [&](const FreeTicker& f) { return f.since + kTickerReuseGap <= need.from; });
    if (need.listing && reusable != free.end()) {
      ticker = reusable->ticker;
      free.erase(reusable);
    } else {
      ticker = std::format("SYN{:04}", issued++);
    }
    if (need.to) free.push_back({*need.to, ticker});
    data.tickers.push_back({need.security, ticker, need.from, need.to});
  }
  std::ranges::sort(data.tickers, [](const TickerPeriod& a, const TickerPeriod& b) {
    return std::tie(a.security, a.from) < std::tie(b.security, b.from);
  });
}

}  // namespace

MarketData generate_synthetic_market(const SyntheticMarketConfig& config) {
  check_config(config);
  MarketData data;
  data.calendar = make_calendar(config.start, config.trading_days);
  const MarketShocks market = make_market_shocks(config);
  std::vector<Lifecycle> lives;
  for (int i = 0; i < config.securities; ++i) {
    const SecurityId id{static_cast<std::uint32_t>(i) + 1};
    lives.push_back(make_lifecycle(config, id.value));
    add_security(config, market, id, lives.back(), data);
  }
  add_tickers(lives, data);
  return data;
}

}  // namespace signalforge
