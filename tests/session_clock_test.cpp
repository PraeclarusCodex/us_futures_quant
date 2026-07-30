// SPDX-License-Identifier: MIT
#include <chrono>
#include <cstdio>

#include "test_support.hpp"
#include "usfq/research/session_clock.hpp"

namespace {

usfq::Nanos utc(std::chrono::year_month_day day, int hour, int minute) {
  using namespace std::chrono;
  return duration_cast<nanoseconds>(
             sys_days{day}.time_since_epoch() + hours{hour} +
             minutes{minute})
      .count();
}

}  // namespace

int main() {
  using enum usfq::research::SessionBucket;
  using usfq::research::classify_cme_equity_session;
  using usfq::test::check;
  using namespace std::chrono;

  std::printf("CME session clock tests\n");

  const auto summer_rth = classify_cme_equity_session(
      utc(2026y / July / 29, 13, 30));
  check(summer_rth.bucket == Rth &&
            summer_rth.local_minutes == 8 * 60 + 30 &&
            summer_rth.daylight_time,
        "summer RTH open converts from UTC to CDT");

  const auto winter_rth = classify_cme_equity_session(
      utc(2026y / January / 15, 14, 30));
  check(winter_rth.bucket == Rth &&
            winter_rth.local_minutes == 8 * 60 + 30 &&
            !winter_rth.daylight_time,
        "winter RTH open converts from UTC to CST");

  const auto before_spring = classify_cme_equity_session(
      utc(2026y / March / 8, 7, 59));
  const auto after_spring = classify_cme_equity_session(
      utc(2026y / March / 8, 8, 0));
  check(!before_spring.daylight_time &&
            before_spring.local_minutes == 1 * 60 + 59 &&
            after_spring.daylight_time &&
            after_spring.local_minutes == 3 * 60,
        "second-Sunday March DST transition is exact");

  const auto before_fall = classify_cme_equity_session(
      utc(2026y / November / 1, 6, 59));
  const auto after_fall = classify_cme_equity_session(
      utc(2026y / November / 1, 7, 0));
  check(before_fall.daylight_time &&
            before_fall.local_minutes == 1 * 60 + 59 &&
            !after_fall.daylight_time &&
            after_fall.local_minutes == 1 * 60,
        "first-Sunday November DST transition is exact");

  const auto maintenance = classify_cme_equity_session(
      utc(2026y / July / 29, 21, 0));
  const auto reopen = classify_cme_equity_session(
      utc(2026y / July / 29, 22, 0));
  check(maintenance.bucket == Closed && reopen.bucket == Eth &&
            reopen.session_id == maintenance.session_id + 1,
        "16:00-17:00 CT maintenance closes before next trade date");

  const auto saturday = classify_cme_equity_session(
      utc(2026y / August / 1, 15, 0));
  const auto sunday_reopen = classify_cme_equity_session(
      utc(2026y / August / 2, 22, 0));
  check(saturday.bucket == Closed && sunday_reopen.bucket == Eth,
        "weekend remains closed until Sunday 17:00 CT");

  return usfq::test::finish();
}
