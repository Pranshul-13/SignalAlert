#include "signalforge/point_in_time.hpp"

#include <gtest/gtest.h>

#include <stdexcept>

#include "market_fixtures.hpp"

namespace signalforge {
namespace {

using std::chrono::seconds;

FinancialStatement statement(Date period_end, int revision, Timestamp known_at) {
  FinancialStatement f;
  f.security = {1};
  f.period_end = period_end;
  f.revision = revision;
  f.known_at = known_at;
  return f;
}

TEST(PointInTime, ShowsEachRowFromTheMomentItIsKnown) {
  HandMarket market{5};
  market.list(1, 10, 100);
  market.act(1, CorporateActionType::kSplit, 3, 2);
  const Timestamp published = market.day(1) + kEveningRelease;
  market.data().statements.push_back(statement(market.day(0) - std::chrono::days{8}, 0, published));
  const Timestamp closed = market.day(1) + kMarketClose;
  const Timestamp announced = market.day(2) + kEveningRelease;
  const PointInTimeStore store{market.data()};

  EXPECT_EQ(store.as_of(closed - seconds{1}).bars({1}).size(), 1U);
  EXPECT_EQ(store.as_of(closed).bars({1}).size(), 2U);
  EXPECT_EQ(store.as_of(published - seconds{1}).statements({1}).size(), 0U);
  EXPECT_EQ(store.as_of(published).statements({1}).size(), 1U);
  EXPECT_EQ(store.as_of(announced - seconds{1}).actions({1}).size(), 0U);
  EXPECT_EQ(store.as_of(announced).actions({1}).size(), 1U);
}

TEST(PointInTime, HidesSecuritiesUntilTheyList) {
  HandMarket market{5};
  market.list(1, 10, 100);
  market.list(2, 10, 100);
  market.data().securities[1].listed = market.day(2);
  market.data().tickers[1].from = market.day(2);
  market.remove_bar(2, 0);
  market.remove_bar(2, 1);
  const PointInTimeStore store{market.data()};

  const auto before = store.as_of(market.day(1) + kDecisionCutoff);
  EXPECT_EQ(before.securities(), std::vector<SecurityId>{{1}});
  EXPECT_THROW(before.bars({2}), std::out_of_range);
  EXPECT_THROW(before.sector({2}), std::out_of_range);
  EXPECT_EQ(store.as_of(market.day(2) + kDecisionCutoff).securities().size(), 2U);
}

TEST(PointInTime, KeepsDelistedSecurities) {
  HandMarket market{5};
  market.list(1, 10, 100);
  market.act(1, CorporateActionType::kBankruptcy, 2, 0);
  const PointInTimeStore store{market.data()};
  const auto view = store.as_of(market.day(4) + kDecisionCutoff);
  EXPECT_EQ(view.securities().size(), 1U);
  EXPECT_EQ(view.bars({1}).size(), 2U);
}

TEST(PointInTime, RejectsUnusableData) {
  HandMarket market{3};
  market.list(1, 10, 100);
  MarketData late = market.data();
  late.bars[0].known_at = market.day(2) + kMarketClose + seconds{1};
  EXPECT_THROW(PointInTimeStore{late}, std::invalid_argument);
  MarketData broken = market.data();
  broken.bars[0].low = -1;
  EXPECT_THROW(PointInTimeStore{broken}, std::invalid_argument);
}

}  // namespace
}  // namespace signalforge
