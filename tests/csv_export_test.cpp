#include "signalforge/csv_export.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <iterator>

namespace signalforge {
namespace {

std::string read(const std::filesystem::path& path) {
  std::ifstream file{path, std::ios::binary};
  return {std::istreambuf_iterator<char>{file}, {}};
}

class CsvExport : public testing::Test {
 protected:
  void SetUp() override {
    directory_ = std::filesystem::path{testing::TempDir()} /
                 testing::UnitTest::GetInstance()->current_test_info()->name();
    std::filesystem::remove_all(directory_);
  }
  void TearDown() override { std::filesystem::remove_all(directory_); }

  std::filesystem::path directory_;
};

TEST_F(CsvExport, WritesEveryTableAndTheManifest) {
  SyntheticMarketConfig config;
  config.securities = 3;
  config.trading_days = 40;
  const MarketData data = generate_synthetic_market(config);
  const std::string hash = export_csv(data, config, directory_);

  const std::string bars = read(directory_ / "bars.csv");
  EXPECT_TRUE(bars.starts_with("security_id,date,open,high,low,close,volume,known_at\n1,"));
  EXPECT_EQ(std::ranges::count(bars, '\n'), std::ssize(data.bars) + 1);
  for (const auto* name : {"calendar", "securities", "tickers", "actions", "statements"}) {
    EXPECT_FALSE(read(directory_ / (std::string{name} + ".csv")).empty()) << name;
  }
  EXPECT_NE(read(directory_ / "manifest.json").find(hash), std::string::npos);
}

TEST_F(CsvExport, HashFollowsTheContent) {
  SyntheticMarketConfig config;
  config.securities = 3;
  config.trading_days = 40;
  MarketData data = generate_synthetic_market(config);
  const auto first = export_csv(data, config, directory_);
  EXPECT_EQ(export_csv(data, config, directory_), first);
  data.bars[5].volume += 1;
  EXPECT_NE(export_csv(data, config, directory_), first);
}

TEST_F(CsvExport, ReportsAnUnusableDirectory) {
  std::ofstream{directory_} << "a file, not a directory";
  EXPECT_THROW(export_csv({}, SyntheticMarketConfig{}, directory_), std::runtime_error);
}

}  // namespace
}  // namespace signalforge
