#include "signalforge/random.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace signalforge {
namespace {

TEST(Random, RepeatsForTheSameSeedAndStream) {
  Random a{7, 3};
  Random b{7, 3};
  for (int i = 0; i < 100; ++i) EXPECT_EQ(a.next(), b.next());
}

TEST(Random, DiffersBetweenSeedsAndStreams) {
  const auto first = Random{7, 3}.next();
  EXPECT_NE(first, (Random{8, 3}.next()));
  EXPECT_NE(first, (Random{7, 4}.next()));
}

TEST(Random, NormalHasUnitVariance) {
  Random random{1};
  constexpr int kCount = 100'000;
  double sum = 0;
  double squares = 0;
  for (int i = 0; i < kCount; ++i) {
    const double x = random.normal();
    sum += x;
    squares += x * x;
  }
  EXPECT_NEAR(sum / kCount, 0.0, 0.02);
  EXPECT_NEAR(squares / kCount, 1.0, 0.03);
}

TEST(Random, IntegerCoversItsRange) {
  Random random{1};
  std::int64_t low = 100;
  std::int64_t high = -100;
  for (int i = 0; i < 1000; ++i) {
    const auto x = random.integer(-2, 3);
    low = std::min(low, x);
    high = std::max(high, x);
  }
  EXPECT_EQ(low, -2);
  EXPECT_EQ(high, 3);
}

}  // namespace
}  // namespace signalforge
