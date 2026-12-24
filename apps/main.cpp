#include <charconv>
#include <exception>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "signalforge/csv_export.hpp"
#include "signalforge/synthetic_market.hpp"
#include "signalforge/validation.hpp"

namespace {

constexpr std::string_view kUsage = R"(Usage: signalforge generate --out DIR [options]

Writes a synthetic market to DIR as CSV files with a manifest.

Options:
  --seed N           Random seed (default 1)
  --securities N     Number of securities (default 100)
  --days N           Number of trading days (default 1260)
  --start DATE       First calendar date, YYYY-MM-DD (default 2015-01-01)
  --signal X         Hidden signal strength per day; 0 for pure noise (default 0.0005)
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

int generate(int argc, char** argv) {
  signalforge::SyntheticMarketConfig config;
  std::string directory;
  for (int i = 2; i < argc; i += 2) {
    const std::string_view option = argv[i];
    if (i + 1 >= argc) throw UsageError(std::format("missing value for {}", option));
    const std::string_view value = argv[i + 1];
    if (option == "--out") {
      directory = value;
    } else if (option == "--seed") {
      config.seed = parse_number<std::uint64_t>(option, value);
    } else if (option == "--securities") {
      config.securities = parse_number<int>(option, value);
    } else if (option == "--days") {
      config.trading_days = parse_number<int>(option, value);
    } else if (option == "--start") {
      const auto date = signalforge::parse_date(value);
      if (!date) throw UsageError(std::format("invalid value for --start: {}", value));
      config.start = *date;
    } else if (option == "--signal") {
      config.signal_strength = parse_number<double>(option, value);
    } else {
      throw UsageError(std::format("unknown option: {}", option));
    }
  }
  if (directory.empty()) throw UsageError("--out is required");

  const auto data = signalforge::generate_synthetic_market(config);
  if (const auto problems = signalforge::validate(data); !problems.empty()) {
    throw std::logic_error("generated data is inconsistent: " + problems.front());
  }
  const std::string hash = signalforge::export_csv(data, config, directory);
  std::cout << std::format("Wrote {} securities and {} bars to {}\nContent hash: {}\n",
                           data.securities.size(), data.bars.size(), directory, hash);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const std::string_view command = argc > 1 ? argv[1] : "";
    if (command == "--help" || command == "-h") {
      std::cout << kUsage;
      return 0;
    }
    if (command != "generate") {
      throw UsageError(command.empty() ? "no command given"
                                       : std::format("unknown command: {}", command));
    }
    return generate(argc, argv);
  } catch (const UsageError& error) {
    std::cerr << "error: " << error.what() << "\n\n" << kUsage;
    return 2;
  } catch (const std::exception& error) {
    std::cerr << "error: " << error.what() << '\n';
    return 1;
  }
}
