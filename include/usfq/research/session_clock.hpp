// SPDX-License-Identifier: MIT
// Allocation-free CME equity-index session clock for timestamps from 2007 on.
#pragma once

#include <cstdint>

#include "usfq/core/civil_time.hpp"
#include "usfq/core/types.hpp"

namespace usfq::research {

enum class SessionBucket : std::uint8_t {
  Rth,
  Eth,
  Closed,
};

struct SessionStamp {
  SessionBucket bucket{SessionBucket::Closed};
  std::int64_t session_id{};
  std::int32_t local_minutes{};
  std::uint8_t weekday{};
  bool daylight_time{};
};

namespace session_detail {

constexpr std::int64_t kSecondsPerDay = 86'400;
constexpr std::int64_t kNanosPerSecond = 1'000'000'000;

// Calendar math lives in usfq/core/civil_time.hpp so the session clock and the
// instrument reference share one exact, well-tested implementation.
using usfq::core::civil_from_days;
using usfq::core::CivilDate;
using usfq::core::days_from_civil;
using usfq::core::floor_div;

[[nodiscard]] constexpr std::uint8_t weekday_from_days(
    std::int64_t days) noexcept {
  return static_cast<std::uint8_t>(usfq::core::weekday_from_days(days));
}

[[nodiscard]] constexpr std::uint32_t nth_sunday(
    std::int32_t year, std::uint32_t month, std::uint32_t occurrence) noexcept {
  return usfq::core::nth_weekday_of_month(year, month,
                                          usfq::core::Weekday::Sunday, occurrence);
}

[[nodiscard]] constexpr bool central_daylight_time(
    std::int64_t utc_seconds, std::int32_t year) noexcept {
  const std::uint32_t march_sunday = nth_sunday(year, 3, 2);
  const std::uint32_t november_sunday = nth_sunday(year, 11, 1);
  const std::int64_t start_utc =
      days_from_civil(year, 3, march_sunday) * kSecondsPerDay +
      8 * 3'600;
  const std::int64_t end_utc =
      days_from_civil(year, 11, november_sunday) * kSecondsPerDay +
      7 * 3'600;
  return utc_seconds >= start_utc && utc_seconds < end_utc;
}

}  // namespace session_detail

// CME equity-index Globex is open 17:00-16:00 Central Time with a
// 16:00-17:00 maintenance period. This research split defines RTH as
// 08:30-15:00 CT and ETH as the remaining open minutes.
[[nodiscard]] constexpr SessionStamp classify_cme_equity_session(
    Nanos timestamp) noexcept {
  using namespace session_detail;
  if (timestamp < 0) return {};
  const std::int64_t utc_seconds = timestamp / kNanosPerSecond;
  const std::int64_t utc_days = floor_div(utc_seconds, kSecondsPerDay);
  const CivilDate utc_date = civil_from_days(utc_days);
  if (utc_date.year < 2007) return {};
  const bool daylight =
      central_daylight_time(utc_seconds, utc_date.year);
  const std::int64_t local_seconds =
      utc_seconds - (daylight ? 5 : 6) * 3'600;
  const std::int64_t local_days =
      floor_div(local_seconds, kSecondsPerDay);
  const std::int64_t seconds_of_day =
      local_seconds - local_days * kSecondsPerDay;
  const std::int32_t local_minutes =
      static_cast<std::int32_t>(seconds_of_day / 60);
  const std::uint8_t weekday = weekday_from_days(local_days);

  SessionBucket bucket = SessionBucket::Eth;
  const bool weekend_closed =
      weekday == 6 || (weekday == 0 && local_minutes < 17 * 60) ||
      (weekday == 5 && local_minutes >= 16 * 60);
  if (weekend_closed ||
      (local_minutes >= 16 * 60 && local_minutes < 17 * 60)) {
    bucket = SessionBucket::Closed;
  } else if (weekday >= 1 && weekday <= 5 &&
             local_minutes >= 8 * 60 + 30 &&
             local_minutes < 15 * 60) {
    bucket = SessionBucket::Rth;
  }
  const std::int64_t session_id =
      local_minutes >= 17 * 60 ? local_days + 1 : local_days;
  return {
      .bucket = bucket,
      .session_id = session_id,
      .local_minutes = local_minutes,
      .weekday = weekday,
      .daylight_time = daylight,
  };
}

}  // namespace usfq::research
