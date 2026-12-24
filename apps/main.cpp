#include <charconv>
#include <exception>
#include <filesystem>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "signalforge/backtest_export.hpp"
#include "signalforge/backtester.hpp"
#include "signalforge/csv_export.hpp"
#include "signalforge/point_in_time.hpp"
#include "signalforge/sharadar.hpp"
#include "signalforge/synthetic_market.hpp"
#include "signalforge/validation.hpp"

namespace {

constexpr std::string_view kUsage = R"(Usage: signalforge COMMAND --out DIR [options]

Commands:
  generate   Write a synthetic market to DIR as CSV files with a manifest.
  import     Convert Sharadar's tables, read from the --from directory, to the same CSV files.
  backtest   Generate or import a market, write it to DIR/market, trade it by net margin and write
             the orders, fills and daily values to DIR.

Source, for import and backtest:
  --from DIR           Directory with tickers.csv, stocks.csv, actions.csv and fundamentals.csv.
                       A backtest without it generates a market.

Options for generated markets:
  --seed N             Random seed (default 1)
  --securities N       Number of securities (default 100)
  --days N             Number of trading days (default 1260)
  --start DATE         First calendar date, YYYY-MM-DD (default 2015-01-01)
  --signal X           Hidden signal strength per day; 0 for pure noise (default 0.0005)
  --split-rate X       Chance of a split per security and year (default 0.1)
  --delisting-rate X   Chance of a delisting per security and year (default 0.05)
  --restatement-rate X Chance that a statement is restated (default 0.05)

Backtest options:
  --cash X             Initial cash (default 1000000)
  --positions N        Number of holdings to aim for (default 20)
  --rebalance N        Trading days between decisions (default 5)
  --half-spread X      Cost per trade as a fraction of the price (default 0.0005)
  --impact X           Price impact of trading a full day's volume (default 0.02)
  --delisting-loss X   Share of the last price lost in a bankruptcy, 0 to 1 (default 1)
)";

struct UsageError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

template <typename T>
T parse_number(std::string_view option, std::string_view text) {
  T value{};
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size()) {
    throw UsageError(std::format("invalid value for {}: {}", option, text));
  }
  return value;
}

struct Options {
  std::filesystem::path directory;
  std::filesystem::path source;  // Empty for a generated market.
  signalforge::SyntheticMarketConfig market;
  signalforge::BacktestConfig backtest;
};

template <typename T>
void read_number(std::string_view option, std::string_view text, T& target) {
  target = parse_number<T>(option, text);
}

bool read_market_option(std::string_view option, std::string_view value,
                        signalforge::SyntheticMarketConfig& config) {
  if (option == "--seed") {
    read_number(option, value, config.seed);
  } else if (option == "--securities") {
    read_number(option, value, config.securities);
  } else if (option == "--days") {
    read_number(option, value, config.trading_days);
  } else if (option == "--start") {
    const auto date = signalforge::parse_date(value);
    if (!date) throw UsageError(std::format("invalid value for --start: {}", value));
    config.start = *date;
  } else if (option == "--signal") {
    read_number(option, value, config.signal_strength);
  } else if (option == "--split-rate") {
    read_number(option, value, config.annual_split_probability);
  } else if (option == "--delisting-rate") {
    read_number(option, value, config.annual_delisting_probability);
  } else if (option == "--restatement-rate") {
    read_number(option, value, config.restatement_probability);
  } else {
    return false;
  }
  return true;
}

bool read_backtest_option(std::string_view option, std::string_view value,
                          signalforge::BacktestConfig& config) {
  if (option == "--cash") {
    read_number(option, value, config.initial_cash);
  } else if (option == "--positions") {
    read_number(option, value, config.positions);
  } else if (option == "--rebalance") {
    read_number(option, value, config.rebalance_days);
  } else if (option == "--half-spread") {
    read_number(option, value, config.half_spread);
  } else if (option == "--impact") {
    read_number(option, value, config.impact);
  } else if (option == "--delisting-loss") {
    read_number(option, value, config.delisting_loss);
  } else {
    return false;
  }
  return true;
}

enum class Command { kGenerate, kImport, kBacktest };

Options read_options(int argc, char** argv, Command command) {
  Options options;
  bool generator_options = false;
  for (int i = 2; i < argc; i += 2) {
    const std::string_view option = argv[i];
    if (i + 1 >= argc) throw UsageError(std::format("missing value for {}", option));
    const std::string_view value = argv[i + 1];
    if (option == "--out") {
      options.directory = value;
    } else if (option == "--from" && command != Command::kGenerate) {
      options.source = value;
    } else if (command != Command::kImport && read_market_option(option, value, options.market)) {
      generator_options = true;
    } else if (command != Command::kBacktest ||
               !read_backtest_option(option, value, options.backtest)) {
      throw UsageError(std::format("unknown option: {}", option));
    }
  }
  if (options.directory.empty()) throw UsageError("--out is required");
  if (command == Command::kImport && options.source.empty()) throw UsageError("--from is required");
  if (generator_options && !options.source.empty()) {
    throw UsageError("options for generated markets can't be combined with --from");
  }
  return options;
}

signalforge::MarketData write_market(const Options& options,
                                     const std::filesystem::path& directory) {
  const bool generated = options.source.empty();
  auto data = generated ? signalforge::generate_synthetic_market(options.market)
                        : signalforge::load_sharadar(options.source);
  if (const auto problems = signalforge::validate(data); !problems.empty()) {
    throw std::logic_error("market data is inconsistent: " + problems.front());
  }
  const std::string hash = generated ? signalforge::export_csv(data, options.market, directory)
                                     : signalforge::export_csv(data, "Sharadar", directory);
  std::cout << std::format("Wrote {} securities and {} bars to {}\nContent hash: {}\n",
                           data.securities.size(), data.bars.size(), directory.string(), hash);
  return data;
}

void backtest(const Options& options) {
  const signalforge::PointInTimeStore store{write_market(options, options.directory / "market")};
  const auto result =
      signalforge::run_backtest(store, signalforge::net_margin_score, options.backtest);
  signalforge::export_backtest(result, options.backtest, options.directory);
  const auto summary = signalforge::summarize(result, options.backtest.initial_cash);
  std::cout << std::format(
      "\nBacktest on {} data, {} days\n"
      "  Total return      {:.2f}%\n"
      "  Annual volatility {:.2f}%\n"
      "  Sharpe ratio      {:.2f}\n"
      "  Maximum drawdown  {:.2f}%\n"
      "  Trades            {}\n"
      "  Traded value      {:.0f}\n"
      "  Costs             {:.0f}\n",
      options.source.empty() ? "synthetic" : "Sharadar", result.days.size(),
      100 * summary.total_return, 100 * summary.annual_volatility, summary.sharpe,
      100 * summary.max_drawdown, result.fills.size(), summary.traded_value, summary.costs);
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const std::string_view command = argc > 1 ? argv[1] : "";
    if (command == "--help" || command == "-h") {
      std::cout << kUsage;
      return 0;
    }
    if (command == "generate") {
      const Options options = read_options(argc, argv, Command::kGenerate);
      write_market(options, options.directory);
    } else if (command == "import") {
      const Options options = read_options(argc, argv, Command::kImport);
      write_market(options, options.directory);
    } else if (command == "backtest") {
      backtest(read_options(argc, argv, Command::kBacktest));
    } else {
      throw UsageError(command.empty() ? "no command given"
                                       : std::format("unknown command: {}", command));
    }
    return 0;
  } catch (const UsageError& error) {
    std::cerr << "error: " << error.what() << "\n\n" << kUsage;
    return 2;
  } catch (const std::exception& error) {
    std::cerr << "error: " << error.what() << '\n';
    return 1;
  }
}
