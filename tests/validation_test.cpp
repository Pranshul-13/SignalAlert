#include "signalforge/validation.hpp"

#include <gtest/gtest.h>

#include <functional>
#include <limits>

namespace signalforge {
namespace {

using namespace std::chrono_literals;
using std::chrono::days;

// Two securities over one week. The first splits on Wednesday; the second merges on Friday.
MarketData small_market() {
  const Date monday{2024y / 1 / 8};
  MarketData data;
  for (int i = 0; i < 5; ++i) data.calendar.push_back(monday + days{i});
  const Date wednesday = data.calendar[2];
  const Date friday = data.calendar[4];
  data.securities = {{{1}, "Energy", monday, {}}, {{2}, "Energy", monday, friday}};
  data.tickers = {
      {{1}, "OLD", monday, wednesday}, {{1}, "NEW", wednesday, {}}, {{2}, "TWO", monday, friday}};
  data.bars = {{{1}, monday, 10, 12, 9, 11, 100, monday + kMarketClose},
               {{1}, wednesday, 5, 6, 5, 5, 100, wednesday + kMarketClose},
               {{2}, monday, 20, 20, 20, 20, 100, monday + kMarketClose}};
  data.actions = {
      {{1}, CorporateActionType::kSplit, wednesday, 2, monday + kEveningRelease},
      {{2}, CorporateActionType::kCashMerger, friday, 20, data.calendar[3] + kEveningRelease}};
  FinancialStatement statement;
  statement.security = {1};
  statement.period_end = Date{2023y / 12 / 31};
  statement.known_at = monday + kEveningRelease;
  data.statements.push_back(statement);
  statement.revision = 1;
  statement.known_at = wednesday + kEveningRelease;
  data.statements.push_back(statement);
  return data;
}

TEST(Validation, AcceptsConsistentData) {
  EXPECT_EQ(validate(small_market()), std::vector<std::string>{});
}

struct Corruption {
  const char* name;
  std::function<void(MarketData&)> apply;
};

class ValidationRejects : public testing::TestWithParam<Corruption> {};

TEST_P(ValidationRejects, Corruption) {
  MarketData data = small_market();
  GetParam().apply(data);
  EXPECT_FALSE(validate(data).empty());
}

INSTANTIATE_TEST_SUITE_P(
    All, ValidationRejects,
    testing::Values(
        Corruption{"DuplicateBar", [](auto& d) { d.bars.insert(d.bars.begin(), d.bars[0]); }},
        Corruption{"HighBelowClose", [](auto& d) { d.bars[0].high = 10.5; }},
        Corruption{"NanPrice",
                   [](auto& d) { d.bars[0].open = std::numeric_limits<double>::quiet_NaN(); }},
        Corruption{"BarKnownBeforeClose",
                   [](auto& d) { d.bars[0].known_at = d.bars[0].date + kMarketOpen; }},
        Corruption{"BarAfterDelisting",
                   [](auto& d) {
                     auto bar = d.bars[2];
                     bar.date = d.calendar[4];
                     bar.known_at = bar.date + kMarketClose;
                     d.bars.push_back(bar);
                   }},
        Corruption{"BarOnWeekend",
                   [](auto& d) {
                     auto bar = d.bars[1];
                     bar.date = d.calendar[4] + days{1};
                     bar.known_at = bar.date + kMarketClose;
                     d.bars.insert(d.bars.begin() + 2, bar);
                   }},
        Corruption{"UnknownSecurity", [](auto& d) { d.bars[2].security = {9}; }},
        Corruption{"SharedTicker", [](auto& d) { d.tickers[2].ticker = "NEW"; }},
        Corruption{"TickerGap", [](auto& d) { d.tickers[1].from += days{1}; }},
        Corruption{"SplitKnownTooLate",
                   [](auto& d) { d.actions[0].known_at = d.actions[0].effective + kMarketClose; }},
        Corruption{"ZeroSplit", [](auto& d) { d.actions[0].value = 0; }},
        Corruption{"MergerOnWrongDate", [](auto& d) { d.actions[1].effective = d.calendar[3]; }},
        Corruption{"StatementKnownTooEarly",
                   [](auto& d) { d.statements[0].known_at = d.statements[0].period_end; }},
        Corruption{"RevisionOutOfSequence", [](auto& d) { d.statements[1].revision = 2; }}),
    [](const auto& test) { return std::string{test.param.name}; });

}  // namespace
}  // namespace signalforge
