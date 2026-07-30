// SPDX-License-Identifier: MIT
// usfq — US Futures Quant · civil (proleptic Gregorian) calendar primitives
//
// WHAT / NE: Allocation-free, constexpr date math shared by the session clock and
// the instrument reference. All functions are pure integer arithmetic — no <ctime>,
// no locale, no time zone database — so results are deterministic and identical
// between backtest and live.
//
// @why  The engine already keeps prices and timestamps as integers; calendar math
//       (contract expiry = "third Friday", DST second-Sunday rules, session ids) must
//       be equally exact and reproducible. These are Howard Hinnant's well-known
//       days_from_civil / civil_from_days algorithms (public domain), valid for the
//       full proleptic Gregorian range, with a weekday helper and a generalized
//       "nth weekday of month" used for both DST Sundays and quarterly expiries.
#pragma once

#include <cstdint>

namespace usfq::core {

//! Weekday numbering matches days_from_civil's epoch: 0 = Sunday .. 6 = Saturday.
enum class Weekday : std::uint8_t {
  Sunday = 0,
  Monday = 1,
  Tuesday = 2,
  Wednesday = 3,
  Thursday = 4,
  Friday = 5,
  Saturday = 6,
};

struct CivilDate {
  std::int32_t year{};
  std::uint32_t month{};  // 1..12
  std::uint32_t day{};    // 1..31

  [[nodiscard]] constexpr bool operator==(const CivilDate&) const noexcept = default;
};

//! Floor division (rounds toward negative infinity), unlike C++ truncating division.
[[nodiscard]] constexpr std::int64_t floor_div(std::int64_t numerator,
                                               std::int64_t denominator) noexcept {
  const std::int64_t quotient = numerator / denominator;
  const std::int64_t remainder = numerator % denominator;
  return remainder != 0 && (remainder < 0) != (denominator < 0) ? quotient - 1
                                                                 : quotient;
}

//! Days since 1970-01-01 (which is day 0). Hinnant's algorithm; exact for all years.
[[nodiscard]] constexpr std::int64_t days_from_civil(
    std::int32_t year, std::uint32_t month, std::uint32_t day) noexcept {
  year -= month <= 2 ? 1 : 0;
  const std::int32_t era = (year >= 0 ? year : year - 399) / 400;
  const std::uint32_t year_of_era = static_cast<std::uint32_t>(year - era * 400);
  const std::uint32_t day_of_year =
      (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
  const std::uint32_t day_of_era =
      year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
  return static_cast<std::int64_t>(era) * 146'097 +
         static_cast<std::int64_t>(day_of_era) - 719'468;
}

//! Inverse of days_from_civil.
[[nodiscard]] constexpr CivilDate civil_from_days(std::int64_t days) noexcept {
  days += 719'468;
  const std::int64_t era = (days >= 0 ? days : days - 146'096) / 146'097;
  const std::uint32_t day_of_era = static_cast<std::uint32_t>(days - era * 146'097);
  const std::uint32_t year_of_era =
      (day_of_era - day_of_era / 1'460 + day_of_era / 36'524 -
       day_of_era / 146'096) /
      365;
  std::int32_t year = static_cast<std::int32_t>(year_of_era) +
                      static_cast<std::int32_t>(era * 400);
  const std::uint32_t day_of_year =
      day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
  const std::uint32_t month_prime = (5 * day_of_year + 2) / 153;
  const std::uint32_t day = day_of_year - (153 * month_prime + 2) / 5 + 1;
  const std::uint32_t month = month_prime < 10 ? month_prime + 3 : month_prime - 9;
  year += month <= 2 ? 1 : 0;
  return {.year = year, .month = month, .day = day};
}

//! Weekday of a day index (0 = Sunday). 1970-01-01 was a Thursday.
[[nodiscard]] constexpr Weekday weekday_from_days(std::int64_t days) noexcept {
  std::int64_t weekday = (days + 4) % 7;
  if (weekday < 0) weekday += 7;
  return static_cast<Weekday>(weekday);
}

//! Day-of-month (1-based) of the `occurrence`-th `target` weekday in a month.
//! e.g. nth_weekday_of_month(2026, 9, Weekday::Friday, 3) == 18 (third Friday).
//! `occurrence` is 1-based; the caller guarantees the occurrence exists (1..4 always
//! do; the 5th may not).
[[nodiscard]] constexpr std::uint32_t nth_weekday_of_month(
    std::int32_t year, std::uint32_t month, Weekday target,
    std::uint32_t occurrence) noexcept {
  const std::uint32_t first_weekday =
      static_cast<std::uint32_t>(weekday_from_days(days_from_civil(year, month, 1)));
  const std::uint32_t target_weekday = static_cast<std::uint32_t>(target);
  const std::uint32_t first_occurrence =
      1 + (7 + target_weekday - first_weekday) % 7;
  return first_occurrence + 7 * (occurrence - 1);
}

}  // namespace usfq::core
