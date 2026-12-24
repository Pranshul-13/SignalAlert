#include "signalforge/time.hpp"

#include <charconv>
#include <format>

namespace signalforge {

bool is_weekday(Date date) {
  const std::chrono::weekday day{date};
  return day != std::chrono::Saturday && day != std::chrono::Sunday;
}

Date weekday_on_or_after(Date date) {
  while (!is_weekday(date)) date += std::chrono::days{1};
  return date;
}

std::string format_date(Date date) {
  const std::chrono::year_month_day ymd{date};
  return std::format("{:04}-{:02}-{:02}", static_cast<int>(ymd.year()),
                     static_cast<unsigned>(ymd.month()), static_cast<unsigned>(ymd.day()));
}

std::string format_timestamp(Timestamp time) {
  const Date date = std::chrono::floor<std::chrono::days>(time);
  const std::chrono::hh_mm_ss clock{time - date};
  return std::format("{}T{:02}:{:02}:{:02}Z", format_date(date), clock.hours().count(),
                     clock.minutes().count(), clock.seconds().count());
}

std::optional<Date> parse_date(std::string_view text) {
  if (text.size() != 10 || text[4] != '-' || text[7] != '-') return std::nullopt;
  const auto parse_field = [&](std::size_t begin, std::size_t length) -> std::optional<unsigned> {
    unsigned value = 0;
    const char* first = text.data() + begin;
    const auto [end, error] = std::from_chars(first, first + length, value);
    if (error != std::errc{} || end != first + length) return std::nullopt;
    return value;
  };
  const auto year = parse_field(0, 4);
  const auto month = parse_field(5, 2);
  const auto day = parse_field(8, 2);
  if (!year || !month || !day) return std::nullopt;
  const std::chrono::year_month_day ymd{std::chrono::year{static_cast<int>(*year)},
                                        std::chrono::month{*month}, std::chrono::day{*day}};
  if (!ymd.ok()) return std::nullopt;
  return Date{ymd};
}

}  // namespace signalforge
