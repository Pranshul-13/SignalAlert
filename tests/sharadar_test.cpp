#include "signalforge/sharadar.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <stdexcept>
#include <string>

namespace signalforge {
namespace {

using namespace std::chrono_literals;

// Every value here is made up. AAA splits 4 for 1 on March 6, so everything before that is given
// in quarters: it really closed at 400 on March 4.
SharadarTables tables() {
  return {
      .tickers =
          "table,permaticker,ticker,name,isdelisted,sector,firstpricedate\n"
          "fundamentals,101,AAA,\"Aaa, Inc.\",N,Technology,2010-01-04\n"
          "stocks,101,AAA,\"Aaa, Inc.\",N,Technology,2010-01-04\n"
          "stocks,55,BBB,\"The \"\"B\"\" Company\",N,Energy,2012-05-01\n"
          "stocks,77,CCC,Not Priced Here,Y,Energy,2001-01-02\n",
      .stocks =
          "ticker,date,open,high,low,close,volume,closeunadj\n"
          "AAA,2024-03-04,99,101,98,100,4000,400\n"
          "AAA,2024-03-05,100,102,99,101,8000,404\n"
          "AAA,2024-03-06,101,103,100,102,5000,102\n"
          "BBB,2024-03-04,50,51,49,50,1000,50\n"
          "BBB,2024-03-05,50,51,49,50,1000,50\n"
          "BBB,2024-03-06,40,41,39,40,1000,40\n",
      .actions =
          "date,action,ticker,value,contraticker\n"
          "2024-03-06,split,AAA,4,\n"
          "2024-03-05,dividend,AAA,0.25,\n"
          "2024-03-05,relation,AAA,,AAB\n"
          "2023-01-03,dividend,AAA,0.2,\n"
          "2024-03-06,mergerto,CCC,10,AAA\n",
      .fundamentals =
          "ticker,dimension,date,reportperiod,revenueusd,netinc,fcf,debtusd,equityusd,"
          "sharesbas\n"
          "AAA,ARQ,2024-03-05,2023-12-31,1000,120,90,300,700,4000000\n"
          "AAA,ARQ,2024-03-06,2023-12-31,1000,110,90,300,690,4000000\n"
          "BBB,ARQ,2024-02-01,2023-12-30,500,-20,-5,0,80,3000000\n",
  };
}

std::string message(const SharadarTables& input) {
  try {
    convert_sharadar(input);
  } catch (const std::runtime_error& error) {
    return error.what();
  }
  return "";
}

Date march(int day) { return Date{2024y / 3 / day}; }

TEST(Sharadar, KeepsPricedSecuritiesByPermanentId) {
  const MarketData data = convert_sharadar(tables());
  ASSERT_EQ(data.securities.size(), 2U);
  EXPECT_EQ(data.securities[0].id.value, 55U);
  EXPECT_EQ(data.securities[1].id.value, 101U);
  EXPECT_EQ(data.securities[1].sector, "Technology");
  EXPECT_EQ(data.securities[1].listed, Date{2010y / 1 / 4});
  EXPECT_EQ(data.calendar, (std::vector{march(4), march(5), march(6)}));
}

TEST(Sharadar, RestoresPricesAndVolumesFromBeforeASplit) {
  const MarketData data = convert_sharadar(tables());
  const PriceBar& before = data.bars[3];
  EXPECT_EQ(before.security.value, 101U);
  EXPECT_EQ(before.date, march(4));
  EXPECT_DOUBLE_EQ(before.open, 396);
  EXPECT_DOUBLE_EQ(before.high, 404);
  EXPECT_DOUBLE_EQ(before.low, 392);
  EXPECT_DOUBLE_EQ(before.close, 400);
  EXPECT_EQ(before.volume, 1000);
  EXPECT_EQ(before.known_at, march(4) + kMarketClose);
  const PriceBar& after = data.bars[5];
  EXPECT_DOUBLE_EQ(after.open, 101);
  EXPECT_EQ(after.volume, 5000);
}

TEST(Sharadar, RestoresDividendsFromBeforeASplit) {
  const MarketData data = convert_sharadar(tables());
  ASSERT_EQ(data.actions.size(), 2U);  // The one from 2023 is before the first price.
  EXPECT_EQ(data.actions[0].type, CorporateActionType::kCashDividend);
  EXPECT_DOUBLE_EQ(data.actions[0].value, 1.0);
  EXPECT_EQ(data.actions[1].type, CorporateActionType::kSplit);
  EXPECT_DOUBLE_EQ(data.actions[1].value, 4);
}

TEST(Sharadar, ActionsAreNotKnownTheEveningBefore) {
  for (const CorporateAction& action : convert_sharadar(tables()).actions) {
    EXPECT_GT(action.known_at, action.effective - std::chrono::days{1} + kDecisionCutoff);
    EXPECT_LT(action.known_at, action.effective + kMarketOpen);
  }
}

TEST(Sharadar, FilingsAreUsableFromTheNextDay) {
  const MarketData data = convert_sharadar(tables());
  ASSERT_EQ(data.statements.size(), 3U);
  const FinancialStatement& first = data.statements[1];
  EXPECT_EQ(first.period_end, Date{2023y / 12 / 31});
  EXPECT_GT(first.known_at, march(5) + kDecisionCutoff);
  EXPECT_LT(first.known_at, march(6) + kDecisionCutoff);
  EXPECT_DOUBLE_EQ(first.net_income, 120);
}

TEST(Sharadar, ASecondFilingForAPeriodIsARevision) {
  const MarketData data = convert_sharadar(tables());
  EXPECT_EQ(data.statements[1].revision, 0);
  EXPECT_EQ(data.statements[2].revision, 1);
  EXPECT_DOUBLE_EQ(data.statements[2].net_income, 110);
}

TEST(Sharadar, RestoresShareCountsAsFiled) {
  const MarketData data = convert_sharadar(tables());
  EXPECT_EQ(data.statements[1].shares_outstanding, 1'000'000);  // Filed the day before the split.
  EXPECT_EQ(data.statements[2].shares_outstanding, 4'000'000);  // Filed on the day.
}

TEST(Sharadar, ASpinoffPaysItsValueWithAnyDividend) {
  SharadarTables input = tables();
  input.actions +=
      "2024-03-06,spinoff,BBB,0.5,DDD\n"
      "2024-03-06,spinoffdividend,BBB,9.5,DDD\n"
      "2024-03-06,dividend,BBB,0.5,\n";
  const MarketData data = convert_sharadar(input);
  ASSERT_EQ(data.actions.size(), 3U);
  EXPECT_EQ(data.actions[0].security.value, 55U);
  EXPECT_EQ(data.actions[0].type, CorporateActionType::kCashDividend);
  EXPECT_DOUBLE_EQ(data.actions[0].value, 10);
}

TEST(Sharadar, RejectsASpinoffWithoutAValue) {
  SharadarTables input = tables();
  input.actions += "2024-03-06,spinoff,BBB,0.5,DDD\n";
  EXPECT_NE(message(input).find("spinoff"), std::string::npos);
}

TEST(Sharadar, RecordsFormerTickers) {
  SharadarTables input = tables();
  input.actions += "2024-03-05,tickerchangefrom,BBB,,OLD\n";
  const MarketData data = convert_sharadar(input);
  ASSERT_EQ(data.tickers.size(), 3U);
  EXPECT_EQ(data.tickers[0].ticker, "OLD");
  EXPECT_EQ(data.tickers[0].to, march(5));
  EXPECT_EQ(data.tickers[1].ticker, "BBB");
  EXPECT_EQ(data.tickers[1].from, march(5));
}

TEST(Sharadar, RejectsPricesThatTheSplitsDoNotExplain) {
  SharadarTables input = tables();
  input.actions = "date,action,ticker,value,contraticker\n";
  EXPECT_NE(message(input).find("splits do not explain"), std::string::npos);
}

TEST(Sharadar, RejectsUnsupportedEventsInsteadOfSkippingThem) {
  SharadarTables input = tables();
  input.actions += "2024-03-06,adrratiosplit,BBB,5,\n";
  EXPECT_NE(message(input).find("adrratiosplit"), std::string::npos);
}

// BBB last trades on March 5, at 50, and AAA goes on trading.
SharadarTables with_delisting(const std::string& actions) {
  SharadarTables input = tables();
  input.tickers.replace(input.tickers.find("Company\",N"), 10, "Company\",Y");
  input.stocks.erase(input.stocks.find("BBB,2024-03-06"));
  input.actions += actions;
  return input;
}

CorporateAction ending(const std::string& actions, DelistingCounts* counts = nullptr) {
  return convert_sharadar(with_delisting(actions), counts).actions.at(0);
}

TEST(SharadarDelisting, TakesEffectOnTheNextTradingDay) {
  const MarketData data = convert_sharadar(with_delisting("2024-03-05,delisted,BBB,150,\n"));
  EXPECT_EQ(data.securities[0].id.value, 55U);
  EXPECT_EQ(data.securities[0].delisted, march(6));
  EXPECT_FALSE(data.securities[1].delisted);
  EXPECT_EQ(data.tickers[0].to, march(6));
  EXPECT_EQ(data.actions[0].security.value, 55U);
  EXPECT_EQ(data.actions[0].effective, march(6));
  // Not known while it could still be sold.
  EXPECT_GT(data.actions[0].known_at, march(5) + kMarketClose);
  EXPECT_LE(data.actions[0].known_at, march(5) + kDecisionCutoff);
}

TEST(SharadarDelisting, CashPurchasePaysTheTerms) {
  DelistingCounts counts;
  const auto action = ending(
      "2024-03-05,delisted,BBB,150,\n"
      "2024-03-05,acquisitionby,BBB,150,AAA\n"
      "2024-03-05,acquisitioncash,BBB,50.25,AAA\n",
      &counts);
  EXPECT_EQ(action.type, CorporateActionType::kCashMerger);
  EXPECT_DOUBLE_EQ(action.value, 50.25);
  EXPECT_EQ(counts.cash, 1);
}

TEST(SharadarDelisting, OtherDealsPayTheLastClose) {
  for (const std::string terms : {
           "2024-03-05,acquisitionstock,BBB,0.125,AAA\n",
           "2024-03-05,acquisitioncash,BBB,48,AAA\n2024-03-05,acquisitionstock,BBB,0.01,AAA\n",
           "2024-03-05,acquisitionelectcash,BBB,50,AAA\n"
           "2024-03-05,acquisitionelectstock,BBB,0.12,AAA\n",
           "2024-03-05,acquisitioncash,BBB,5,AAA\n",  // Must have paid something else as well.
           "2024-03-05,mergerto,BBB,150,AAA\n",
           "2024-03-05,voluntarydelisting,BBB,150,\n",
       }) {
    DelistingCounts counts;
    const auto action = ending("2024-03-05,delisted,BBB,150,\n" + terms, &counts);
    EXPECT_EQ(action.type, CorporateActionType::kCashMerger) << terms;
    EXPECT_DOUBLE_EQ(action.value, 50) << terms;
    EXPECT_EQ(counts.last_close, 1) << terms;
  }
}

TEST(SharadarDelisting, FailuresPayNothingByThemselves) {
  for (const std::string reason : {
           "2024-03-05,bankruptcyliquidation,BBB,150,\n",
           "2024-03-05,regulatorydelisting,BBB,150,\n",
           "2024-03-05,bankruptcyliquidation,BBB,150,\n2024-03-05,acquisitionby,BBB,150,AAA\n",
           "",  // No reason given.
       }) {
    DelistingCounts counts;
    const auto action = ending("2024-03-05,delisted,BBB,150,\n" + reason, &counts);
    EXPECT_EQ(action.type, CorporateActionType::kBankruptcy) << reason;
    EXPECT_EQ(counts.failures, 1) << reason;
  }
}

TEST(SharadarDelisting, AfterTheLastDayOfTheDataIsIgnored) {
  SharadarTables input = with_delisting("2024-03-06,delisted,BBB,150,\n");
  input.stocks += "BBB,2024-03-06,40,41,39,40,1000,40\n";
  const MarketData data = convert_sharadar(input);
  EXPECT_FALSE(data.securities[0].delisted);
  EXPECT_EQ(data.actions[0].security.value, 101U);
}

TEST(SharadarDelisting, IgnoresARenamingAfterwards) {
  const MarketData data = convert_sharadar(
      with_delisting("2024-03-05,delisted,BBB,150,\n2024-03-06,tickerchangefrom,BBB,,OLD\n"));
  ASSERT_EQ(data.tickers.size(), 2U);
  EXPECT_EQ(data.tickers[0].ticker, "OLD");
  EXPECT_EQ(data.tickers[0].to, march(6));
}

TEST(SharadarDelisting, RejectsContradictions) {
  EXPECT_NE(message(with_delisting("")).find("does not record the delisting"), std::string::npos);

  SharadarTables input = tables();
  input.actions += "2024-03-06,acquisitioncash,BBB,45,AAA\n";
  EXPECT_NE(message(input).find("lists it as active"), std::string::npos);

  // The last price is from March 5.
  input = with_delisting("2024-03-13,delisted,BBB,150,\n");
  input.stocks += "AAA,2024-03-13,101,103,100,102,5000,102\n";
  EXPECT_NE(message(input).find("its last price is from 2024-03-05"), std::string::npos);

  input = tables();
  input.tickers.replace(input.tickers.find("Company\",N"), 10, "Company\",?");
  EXPECT_NE(message(input).find("whether it is delisted"), std::string::npos);
}

TEST(Sharadar, RejectsRestatedDimensions) {
  SharadarTables input = tables();
  input.fundamentals.replace(input.fundamentals.find("ARQ"), 3, "MRQ");
  EXPECT_NE(message(input).find("ARQ"), std::string::npos);
}

TEST(Sharadar, RejectsMissingFigures) {
  SharadarTables input = tables();
  input.fundamentals.replace(input.fundamentals.find(",120,"), 5, ",,");
  EXPECT_NE(message(input).find("fundamentals.csv line 2"), std::string::npos);
}

TEST(Sharadar, RejectsAStockWithoutDetails) {
  SharadarTables input = tables();
  input.stocks += "DDD,2024-03-06,1,1,1,1,10,1\n";
  EXPECT_NE(message(input).find("DDD"), std::string::npos);
}

TEST(Sharadar, RejectsAnErrorPageInPlaceOfATable) {
  SharadarTables input = tables();
  input.stocks = "Exceeds free tier\n";
  EXPECT_NE(message(input).find("stocks.csv has no column"), std::string::npos);
}

}  // namespace
}  // namespace signalforge
