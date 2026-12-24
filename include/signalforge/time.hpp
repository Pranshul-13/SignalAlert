#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

namespace signalforge {

using Date = std::chrono::sys_days;
using Timestamp = std::chrono::sys_seconds;

// Session times are fixed in UTC. Daylight saving time is ignored.
inline constexpr std::chrono::seconds kMarketOpen =
    std::chrono::hours{14} + std::chrono::minutes{30};
inline constexpr std::chrono::seconds kMarketClose = std::chrono::hours{21};
// When after-close announcements, such as filings, become public.
inline constexpr std::chrono::seconds kEveningRelease = kMarketClose + std::chrono::minutes{30};
// When the evening's trading decisions are made.
inline constexpr std::chrono::seconds kDecisionCutoff = kMarketClose + std::chrono::hours{2};

bool is_weekday(Date date);

// The date itself if it is a weekday, otherwise the following Monday.
Date weekday_on_or_after(Date date);

std::string format_date(Date date);
std::string format_timestamp(Timestamp time);

// Parses YYYY-MM-DD. Returns nullopt for malformed or impossible dates.
std::optional<Date> parse_date(std::string_view text);

}  // namespace signalforge
