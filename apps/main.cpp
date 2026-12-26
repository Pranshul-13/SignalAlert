#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <format>
#include <functional>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "signalforge/backtest_export.hpp"
#include "signalforge/backtester.hpp"
#include "signalforge/csv_export.hpp"
#include "signalforge/evaluation.hpp"
#include "signalforge/parallel.hpp"
#include "signalforge/point_in_time.hpp"
#include "signalforge/ranking.hpp"
#include "signalforge/sharadar.hpp"
#include "signalforge/strategy.hpp"
#include "signalforge/sweep.hpp"
#include "signalforge/synthetic_market.hpp"
#include "signalforge/validation.hpp"

namespace {

constexpr std::string_view kUsage = R"(Usage: signalforge COMMAND --out DIR [options]

Commands:
  generate   Write a synthetic market to DIR as CSV files with a manifest.
  import     Convert Sharadar's tables, read from the --from directory, to the same CSV files.
  rank       Rank a market's stocks on its last day, list the best and worst, and write every
             factor to DIR/ranking.csv.
  backtest   Trade a market with one strategy and write the orders, fills and daily values to DIR.
  evaluate   Compare the ranking and a walk-forward version of it with an equal-weight benchmark.
  sweep      Evaluate every combination of six weightings, numbers of holdings and trading intervals
             in parallel, and check whether the best one is better than luck.

The last four generate or import a market first, and write it to DIR/market.

Source, for all but generate:
  --from DIR           Directory with tickers.csv, stocks.csv, actions.csv and fundamentals.csv.
                       Without it, all but import generate a market.

Options for generated markets:
  --seed N             Random seed (default 1)
  --securities N       Number of securities (default 100)
  --days N             Number of trading days (default 1260)
  --start DATE         First calendar date, YYYY-MM-DD (default 2015-01-01)
  --signal X           Hidden signal strength per day; 0 for pure noise (default 0.0005)
  --split-rate X       Chance of a split per security and year (default 0.1)
  --delisting-rate X   Chance of a delisting per security and year (default 0.05)
  --restatement-rate X Chance that a statement is restated (default 0.05)

Ranking options, for rank, backtest, evaluate and sweep:
  --weights F,M,V,R    Weights of fundamentals, momentum, valuation and risk (default 35,29,24,12)
  --list N             Number of best and worst stocks to list, for rank (default 10)

Backtest options, for backtest, evaluate and sweep:
  --strategy NAME      net_margin, ranking, walk_forward or equal, for backtest (default net_margin)
  --cash X             Initial cash (default 1000000)
  --positions N        Number of holdings to aim for (default 20)
  --rebalance N        Trading days between decisions (default 5, or 21 for evaluate)
  --warmup N           Trading days before the first decision (default 0, or 315 for evaluate
                       and sweep)
  --half-spread X      Cost per trade as a fraction of the price (default 0.0005)
  --impact X           Price impact of trading a full day's volume (default 0.02)
  --delisting-loss X   Share of the last price lost in a bankruptcy, 0 to 1 (default 1)

Sweep options:
  --positions N,N,...  Numbers of holdings to try (default 10,20,40)
  --rebalance N,N,...  Trading intervals to try (default 5,21,63)
  --resamples N        Resamples for the check against luck (default 2000)
  --threads N          Worker threads (default: all). The results don't depend on it.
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
  signalforge::StrategyConfig strategy;
  signalforge::SweepConfig sweep;
  int list = 10;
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
  } else if (option == "--warmup") {
    read_number(option, value, config.warmup_days);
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

enum class Command { kGenerate, kImport, kRank, kBacktest, kEvaluate, kSweep };

std::vector<int> parse_list(std::string_view option, std::string_view text) {
  std::vector<int> values;
  for (std::string_view rest = text;;) {
    const std::size_t comma = rest.find(',');
    const int value = parse_number<int>(option, rest.substr(0, comma));
    if (value < 1) throw UsageError(std::format("{} needs positive numbers: {}", option, text));
    if (std::ranges::find(values, value) != values.end()) {
      throw UsageError(std::format("{} lists {} twice", option, value));
    }
    values.push_back(value);
    if (comma == std::string_view::npos) return values;
    rest.remove_prefix(comma + 1);
  }
}

bool read_sweep_option(std::string_view option, std::string_view value,
                       signalforge::SweepConfig& config) {
  if (option == "--positions") {
    config.positions = parse_list(option, value);
  } else if (option == "--rebalance") {
    config.rebalance_days = parse_list(option, value);
  } else if (option == "--resamples") {
    read_number(option, value, config.resamples);
    if (config.resamples < 1) throw UsageError("--resamples must be positive");
  } else if (option == "--threads") {
    read_number(option, value, config.threads);
    if (config.threads < 1) throw UsageError("--threads must be positive");
  } else {
    return false;
  }
  return true;
}

signalforge::GroupValues parse_weights(std::string_view text) {
  signalforge::GroupValues weights{};
  std::string_view rest = text;
  for (std::size_t i = 0; i < weights.size(); ++i) {
    const std::size_t comma = rest.find(',');
    const bool last = i + 1 == weights.size();
    if (last != (comma == std::string_view::npos)) {
      throw UsageError(std::format("--weights needs {} numbers: {}", weights.size(), text));
    }
    weights[i] = parse_number<double>("--weights", rest.substr(0, comma));
    if (!last) rest.remove_prefix(comma + 1);
  }
  return weights;
}

bool read_strategy_option(std::string_view option, std::string_view value, Command command,
                          Options& options) {
  if (option == "--weights") {
    options.strategy.weights = parse_weights(value);
  } else if (option == "--list" && command == Command::kRank) {
    read_number(option, value, options.list);
    if (options.list < 1) throw UsageError("--list must be positive");
  } else if (option == "--strategy" && command == Command::kBacktest) {
    const auto found = std::ranges::find(signalforge::kStrategyNames, value);
    if (found == signalforge::kStrategyNames.end()) {
      throw UsageError(std::format("unknown strategy: {}", value));
    }
    options.strategy.kind =
        static_cast<signalforge::StrategyKind>(found - signalforge::kStrategyNames.begin());
    options.backtest.hold_all = options.strategy.kind == signalforge::StrategyKind::kEqual;
  } else {
    return false;
  }
  return true;
}

Options read_options(int argc, char** argv, Command command) {
  Options options;
  if (command == Command::kEvaluate) {
    options.backtest.rebalance_days = 21;
    options.backtest.warmup_days = 315;
  }
  const bool sweeps = command == Command::kSweep;
  if (sweeps) {
    options.backtest.warmup_days = 315;
    options.sweep.positions = {10, 20, 40};
    options.sweep.rebalance_days = {5, 21, 63};
    options.sweep.threads = signalforge::hardware_threads();
  }
  const bool trades = command == Command::kBacktest || command == Command::kEvaluate || sweeps;
  const bool ranks = trades || command == Command::kRank;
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
    } else if (!(sweeps && read_sweep_option(option, value, options.sweep)) &&
               !(ranks && read_strategy_option(option, value, command, options)) &&
               !(trades && read_backtest_option(option, value, options.backtest))) {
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
  signalforge::DelistingCounts delistings;
  auto data = generated ? signalforge::generate_synthetic_market(options.market)
                        : signalforge::load_sharadar(options.source, &delistings);
  if (const auto problems = signalforge::validate(data); !problems.empty()) {
    throw std::logic_error("market data is inconsistent: " + problems.front());
  }
  const std::string hash = generated ? signalforge::export_csv(data, options.market, directory)
                                     : signalforge::export_csv(data, "Sharadar", directory);
  std::cout << std::format("Wrote {} securities and {} bars to {}\nContent hash: {}\n",
                           data.securities.size(), data.bars.size(), directory.string(), hash);
  if (!generated) {
    std::cout << std::format(
        "Delisted: {} paid in cash, {} paid at the last close, {} counted as failures\n",
        delistings.cash, delistings.last_close, delistings.failures);
  }
  return data;
}

std::string_view source_name(const Options& options) {
  return options.source.empty() ? "synthetic" : "Sharadar";
}

void rank(const Options& options) {
  const signalforge::MarketData data = write_market(options, options.directory / "market");
  const signalforge::PointInTimeStore store{data};
  const signalforge::Date today = data.calendar.back();
  const auto view = store.as_of(today + signalforge::kDecisionCutoff);
  auto ranked =
      signalforge::score_factors(view, signalforge::eligible_securities(view, options.backtest));
  signalforge::export_ranking(ranked, options.strategy.weights, options.directory);

  const auto score = [&](const signalforge::RankedSecurity& r) {
    return signalforge::composite_score(r.groups, options.strategy.weights);
  };
  std::ranges::stable_sort(ranked, std::ranges::greater{}, score);
  const auto print = [&](std::string_view title, auto rows) {
    std::cout << std::format("\n{}\n  {:8} {:>6} {:>13} {:>9} {:>10} {:>6}\n", title, "Ticker",
                             "Score", "Fundamentals", "Momentum", "Valuation", "Risk");
    for (const signalforge::RankedSecurity& r : rows) {
      std::string_view ticker = "?";
      for (const signalforge::TickerPeriod& t : data.tickers) {
        if (t.security == r.security && t.from <= today) ticker = t.ticker;
      }
      std::cout << std::format("  {:8} {:6.1f} {:13.1f} {:9.1f} {:10.1f} {:6.1f}\n", ticker,
                               score(r), r.groups[0], r.groups[1], r.groups[2], r.groups[3]);
    }
  };
  // The two lists never share a stock.
  const auto length = std::min(static_cast<std::size_t>(options.list), ranked.size() / 2);
  const std::span<const signalforge::RankedSecurity> all{ranked};
  std::cout << std::format("\nRanked {} of {} stocks on {}, {} data\n", ranked.size(),
                           data.securities.size(), signalforge::format_date(today),
                           source_name(options));
  print("Highest scores", all.first(length));
  std::ranges::reverse(ranked);
  print("Lowest scores, lowest first", all.first(length));
}

void backtest(const Options& options) {
  const signalforge::PointInTimeStore store{write_market(options, options.directory / "market")};
  const auto log = std::make_shared<signalforge::PeriodLog>();
  const auto result = signalforge::run_backtest(
      store, signalforge::make_ranker(options.strategy, log), options.backtest);
  signalforge::export_backtest(result, options.backtest, options.strategy, options.directory);
  if (!log->empty()) signalforge::export_periods(*log, options.directory);
  const auto summary =
      signalforge::summarize(result, options.backtest.initial_cash, options.backtest.warmup_days);
  std::cout << std::format(
      "\nBacktest on {} data, {} days\n"
      "  Total return      {:.2f}%\n"
      "  Annual return     {:.2f}%\n"
      "  Annual volatility {:.2f}%\n"
      "  Sharpe ratio      {:.2f}\n"
      "  Maximum drawdown  {:.2f}%\n"
      "  Turnover a year   {:.2f}\n"
      "  Trades            {}\n"
      "  Traded value      {:.0f}\n"
      "  Costs             {:.0f}\n",
      source_name(options), result.days.size(), 100 * summary.total_return,
      100 * summary.annual_return, 100 * summary.annual_volatility, summary.sharpe,
      100 * summary.max_drawdown, summary.turnover, result.fills.size(), summary.traded_value,
      summary.costs);
}

void evaluate(const Options& options) {
  const signalforge::PointInTimeStore store{write_market(options, options.directory / "market")};
  const signalforge::Evaluation e =
      signalforge::evaluate(store, options.backtest, options.strategy.weights);
  signalforge::export_evaluation(e, options.directory);

  std::cout << std::format("\nEvaluation on {} data, {} periods of {} trading days\n\n",
                           source_name(options), e.ended_periods, options.backtest.rebalance_days);
  std::cout << std::format("  {:22}{:>10}{:>14}{:>11}\n", "", "Ranking", "Walk-forward",
                           "Benchmark");
  const auto row = [&](std::string_view name, double scale, std::string_view unit, auto read) {
    std::cout << std::format("  {:22}", name);
    int width = 10;
    for (const auto* s : {&e.ranking, &e.walk_forward, &e.benchmark}) {
      std::cout << std::format("{:>{}}", std::format("{:.2f}{}", scale * read(s->summary), unit),
                               width);
      width = width == 10 ? 14 : 11;
    }
    std::cout << '\n';
  };
  using signalforge::BacktestSummary;
  row("Annual return", 100, "%", [](const BacktestSummary& s) { return s.annual_return; });
  row("Annual volatility", 100, "%", [](const BacktestSummary& s) { return s.annual_volatility; });
  row("Sharpe ratio", 1, "", [](const BacktestSummary& s) { return s.sharpe; });
  row("Maximum drawdown", 100, "%", [](const BacktestSummary& s) { return s.max_drawdown; });
  row("Turnover a year", 1, "", [](const BacktestSummary& s) { return s.turnover; });

  const auto versus = [&](std::string_view name, double scale, std::string_view unit, auto read) {
    std::cout << std::format(
        "  {:22}{:>10}{:>14}\n", name,
        std::format("{:.2f}{}", scale * read(e.ranking_comparison), unit),
        std::format("{:.2f}{}", scale * read(e.walk_forward_comparison), unit));
  };
  using signalforge::Comparison;
  std::cout << "\n  Against the benchmark\n";
  versus("Excess return a year", 100, "%", [](const Comparison& c) { return c.excess_return; });
  versus("Information ratio", 1, "", [](const Comparison& c) { return c.information_ratio; });
  versus("t-statistic", 1, "", [](const Comparison& c) { return c.t_statistic; });
  versus("Periods won", 100, "%", [](const Comparison& c) { return c.win_rate; });

  std::cout << std::format("\n  {:22}{:>10}{:>14}\n", "Rank correlation", "Mean", "t-statistic");
  const auto strength = [](std::string_view name, const signalforge::SignalStrength& s) {
    std::cout << std::format("  {:22}{:>10.3f}{:>14.2f}\n", name, s.mean, s.t_statistic);
  };
  strength("ranking", e.ranking_strength);
  for (std::size_t g = 0; g < signalforge::kGroupCount; ++g) {
    strength(signalforge::kGroupNames[g], e.group_strength[g]);
  }
}

void sweep(const Options& options) {
  const signalforge::PointInTimeStore store{write_market(options, options.directory / "market")};
  signalforge::SweepConfig config = options.sweep;
  config.backtest = options.backtest;
  const auto choices = signalforge::weight_choices(options.strategy.weights);
  config.weights = {choices.begin(), choices.end()};

  const auto start = std::chrono::steady_clock::now();
  const signalforge::Sweep result = signalforge::run_sweep(store, config);
  const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
  signalforge::export_sweep(result, options.directory);

  std::cout << std::format("\nSweep of {} backtests on {} data: {:.2f} s with {} threads\n",
                           result.rows.size(), source_name(options), elapsed.count(),
                           config.threads);
  std::vector<const signalforge::SweepRow*> rows;
  for (const auto& row : result.rows) rows.push_back(&row);
  std::ranges::stable_sort(rows, std::ranges::greater{},
                           [](const auto* row) { return row->comparison.t_statistic; });
  std::cout << std::format("\n  {:14}{:>9}{:>12}{:>14}{:>13}\n", "Weights", "Holdings",
                           "Every days", "Excess a year", "t-statistic");
  for (std::size_t i = 0; i < std::min<std::size_t>(5, rows.size()); ++i) {
    std::cout << std::format("  {:14}{:>9}{:>12}{:>13.2f}%{:>13.2f}\n", rows[i]->weights.name,
                             rows[i]->positions, rows[i]->rebalance_days,
                             100 * rows[i]->comparison.excess_return,
                             rows[i]->comparison.t_statistic);
  }
  const signalforge::RealityCheck& c = result.check;
  std::cout << std::format(
      "\nIs the best better than luck?\n"
      "  Chance of its t-statistic without skill, if it were the only one tried  {:.1f}%\n"
      "  Chance after trying all {:<3}                                             {:.1f}%\n"
      "  The best of {} without skill exceeds {:.2f} in 5% of cases\n",
      100 * c.single_p_value, result.rows.size(), 100 * c.p_value, result.rows.size(),
      c.luck_t_statistic);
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
    } else if (command == "rank") {
      rank(read_options(argc, argv, Command::kRank));
    } else if (command == "backtest") {
      backtest(read_options(argc, argv, Command::kBacktest));
    } else if (command == "evaluate") {
      evaluate(read_options(argc, argv, Command::kEvaluate));
    } else if (command == "sweep") {
      sweep(read_options(argc, argv, Command::kSweep));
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
