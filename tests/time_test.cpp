#include "signalforge/time.hpp"

#include <gtest/gtest.h>

namespace signalforge {
namespace {

using namespace std::chrono_literals;

TEST(Time, ParsesAndFormatsDates) {
  const auto date = parse_date("2024-02-29");
  ASSERT_TRUE(date);
  EXPECT_EQ(*date, Date{2024y / 2 / 29});
  EXPECT_EQ(format_date(*date), "2024-02-29");
}

TEST(Time, RejectsBadDates) {
  for (const auto* text : {"", "2023-02-29", "2024-13-01", "2024/01/01", "24-01-01", "2024-01-1x",
                           "2024-01-011", "-024-01-01"}) {
    EXPECT_FALSE(parse_date(text)) << text;
  }
}

TEST(Time, FormatsTimestamps) {
  EXPECT_EQ(format_timestamp(Date{2024y / 3 / 5} + kEveningRelease), "2024-03-05T21:30:00Z");
}

TEST(Time, MovesWeekendsToMonday) {
  EXPECT_EQ(weekday_on_or_after(Date{2024y / 3 / 8}), Date{2024y / 3 / 8});   // Friday
  EXPECT_EQ(weekday_on_or_after(Date{2024y / 3 / 9}), Date{2024y / 3 / 11});  // Saturday
}

}  // namespace
}  // namespace signalforge
