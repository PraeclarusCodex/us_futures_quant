// SPDX-License-Identifier: MIT
// Known-answer coverage for the CME equity-index contract reference.
#include <cstdio>

#include "test_support.hpp"
#include "usfq/ref/instrument_ref.hpp"

namespace {

using usfq::Price;
using usfq::test::check;
namespace ref = usfq::ref;

void test_products() {
  const ref::ContractSpec* es = ref::find_product("ES");
  check(es != nullptr && es->tick_raw == 250'000'000 &&
            es->point_value_cents == 5000 && !es->micro,
        "ES: tick 0.25 (raw 250,000,000), $50/pt, full-size");
  check(es != nullptr && es->tick_value_cents() == 1250,
        "ES: one tick = $12.50");

  const ref::ContractSpec* mes = ref::find_product("MES");
  check(mes != nullptr && mes->point_value_cents == 500 && mes->micro &&
            mes->tick_value_cents() == 125,
        "MES: $5/pt micro, one tick = $1.25");

  const ref::ContractSpec* ym = ref::find_product("YM");
  check(ym != nullptr && ym->tick_raw == 1'000'000'000 &&
            ym->point_value_cents == 500 && ym->tick_value_cents() == 500,
        "YM: tick 1.0, $5/pt, one tick = $5.00");

  const ref::ContractSpec* rty = ref::find_product("RTY");
  check(rty != nullptr && rty->tick_raw == 100'000'000 &&
            rty->point_value_cents == 5000 && rty->tick_value_cents() == 500,
        "RTY: tick 0.10, $50/pt, one tick = $5.00");

  check(ref::find_product("ZZ") == nullptr, "unknown root returns nullptr");
}

void test_month_codes() {
  check(ref::month_from_code('H') == 3 && ref::month_from_code('M') == 6 &&
            ref::month_from_code('U') == 9 && ref::month_from_code('Z') == 12,
        "quarterly month codes H/M/U/Z map to 3/6/9/12");
  check(ref::month_from_code('F') == 1 && ref::month_from_code('A') == 0 &&
            ref::month_from_code('I') == 0 && ref::month_from_code('S') == 0,
        "non-month letters map to 0 (invalid)");
  check(ref::code_from_month(3) == 'H' && ref::code_from_month(12) == 'Z' &&
            ref::code_from_month(0) == '\0' && ref::code_from_month(13) == '\0',
        "month->code round trip and bounds");
  check(ref::is_quarterly_month(3) && ref::is_quarterly_month(12) &&
            !ref::is_quarterly_month(1) && !ref::is_quarterly_month(7),
        "quarterly month detection");
}

void test_pnl_conversion() {
  // The checked-in sample replay reports pnl_raw = -400,000,000; at ES's $50/pt
  // that is -$20.00. One full point on one ES contract is +$50.00.
  check(ref::pnl_raw_to_cents(-400'000'000, 5000) == -2000,
        "pnl_raw -400,000,000 at $50/pt = -$20.00");
  check(ref::pnl_raw_to_cents(usfq::ref::kDbnPriceScale, 5000) == 5000,
        "one full ES point on one contract = +$50.00");
}

void test_expiry_and_roll() {
  // Ground truth (Gregorian): third Fridays and the 8-day-prior roll Thursday.
  check(ref::expiry_days(2026, 9) == 20714 &&
            ref::expiry_date(2026, 9) ==
                usfq::core::CivilDate{2026, 9, 18},
        "ESU6 expiry = 2026-09-18 (third Friday)");
  check(ref::expiry_date(2026, 12) == usfq::core::CivilDate{2026, 12, 18},
        "ESZ6 expiry = 2026-12-18");
  check(ref::expiry_date(2025, 3) == usfq::core::CivilDate{2025, 3, 21} &&
            ref::expiry_date(2025, 12) == usfq::core::CivilDate{2025, 12, 19} &&
            ref::expiry_date(2024, 6) == usfq::core::CivilDate{2024, 6, 21},
        "H5/Z25/M4 third Fridays match the calendar");

  // Every expiry lands on a Friday; every roll lands on the Thursday 8 days prior.
  bool all_friday = true;
  bool all_roll_thursday = true;
  for (std::int32_t year = 2020; year <= 2035; ++year) {
    for (std::uint32_t month : {3u, 6u, 9u, 12u}) {
      if (usfq::core::weekday_from_days(ref::expiry_days(year, month)) !=
          usfq::core::Weekday::Friday) {
        all_friday = false;
      }
      if (ref::roll_days(year, month) != ref::expiry_days(year, month) - 8 ||
          usfq::core::weekday_from_days(ref::roll_days(year, month)) !=
              usfq::core::Weekday::Thursday) {
        all_roll_thursday = false;
      }
    }
  }
  check(all_friday, "all 2020-2035 quarterly expiries are Fridays");
  check(all_roll_thursday, "all rolls are 8 days prior and land on Thursday");
}

void test_symbol_parse() {
  const auto esu6 = ref::parse_contract_symbol("ESU6", 2026);
  check(esu6.valid && esu6.root == "ES" && esu6.month == 9 && esu6.year == 2026,
        "parse ESU6 (pivot 2026) -> ES Sep 2026");
  const auto esz6 = ref::parse_contract_symbol("ESZ6", 2026);
  check(esz6.valid && esz6.root == "ES" && esz6.month == 12 && esz6.year == 2026,
        "parse ESZ6 (pivot 2026) -> ES Dec 2026");
  const auto mesh5 = ref::parse_contract_symbol("MESH5", 2026);
  check(mesh5.valid && mesh5.root == "MES" && mesh5.month == 3 &&
            mesh5.year == 2025,
        "parse MESH5 (pivot 2026) -> MES Mar 2025 (3-letter root)");
  const auto nqz25 = ref::parse_contract_symbol("NQZ25", 2026);
  check(nqz25.valid && nqz25.root == "NQ" && nqz25.month == 12 &&
            nqz25.year == 2025,
        "parse NQZ25 (two-digit year) -> NQ Dec 2025");

  check(!ref::parse_contract_symbol("ES", 2026).valid,
        "reject symbol with no year digits");
  check(!ref::parse_contract_symbol("ESS6", 2026).valid,
        "reject invalid month code 'S'");
  check(!ref::parse_contract_symbol("U6", 2026).valid,
        "reject symbol with empty root");
  check(!ref::parse_contract_symbol("ESU123", 2026).valid,
        "reject 3-digit year");
}

void test_symbol_format() {
  const auto s1 = ref::format_contract_symbol("ES", 9, 2026, false);
  check(s1.view() == "ESU6", "format ES Sep 2026 single-digit -> ESU6");
  const auto s2 = ref::format_contract_symbol("NQ", 12, 2025, true);
  check(s2.view() == "NQZ25", "format NQ Dec 2025 two-digit -> NQZ25");
  const auto s3 = ref::format_contract_symbol("MES", 3, 2025, false);
  check(s3.view() == "MESH5", "format MES Mar 2025 -> MESH5");
  const auto bad = ref::format_contract_symbol("ES", 13, 2026, false);
  check(bad.size == 0, "reject invalid month in format");

  // Round trip parse->format for the licensed capture symbols.
  const auto p = ref::parse_contract_symbol("ESZ6", 2026);
  const auto r = ref::format_contract_symbol(p.root, p.month, p.year, false);
  check(r.view() == "ESZ6", "ESZ6 survives parse->format round trip");
}

void test_limit_bands() {
  const ref::ContractSpec* es = ref::find_product("ES");
  const Price reference = 7500 * usfq::ref::kDbnPriceScale;  // 7500.00 index points
  const ref::LimitBands bands = ref::compute_limit_bands(*es, reference);
  check(bands.level1_down == 6975 * usfq::ref::kDbnPriceScale &&
            bands.overnight_down == 6975 * usfq::ref::kDbnPriceScale,
        "ES 7% down band from 7500.00 = 6975.00");
  check(bands.level2_down == 6525 * usfq::ref::kDbnPriceScale &&
            bands.level3_down == 6000 * usfq::ref::kDbnPriceScale,
        "ES 13%/20% down bands = 6525.00 / 6000.00");
  check(bands.overnight_up == 8025 * usfq::ref::kDbnPriceScale,
        "ES 7% up band = 8025.00");
  check(bands.level3_down < bands.level2_down &&
            bands.level2_down < bands.level1_down &&
            bands.level1_down < reference && reference < bands.overnight_up,
        "limit bands are strictly ordered around the reference");

  // Bands are tick-aligned even off a non-round reference.
  const Price odd = 7501 * usfq::ref::kDbnPriceScale + 130'000'000;  // 7501.13
  const ref::LimitBands ob = ref::compute_limit_bands(*es, odd);
  check(ob.level1_down % es->tick_raw == 0 &&
            ob.overnight_up % es->tick_raw == 0 &&
            ob.level3_down % es->tick_raw == 0,
        "limit bands round to the tick for a non-round reference");
}

void test_symbol_roundtrip_property() {
  // Two-digit years are unambiguous, so format->parse->format is identity across the
  // whole product x month x year space the codec will map.
  bool roundtrip = true;
  for (const ref::ContractSpec& spec : ref::kEquityIndexProducts) {
    for (std::uint32_t month = 1; month <= 12; ++month) {
      for (std::int32_t year = 2000; year <= 2099; ++year) {
        const auto text = ref::format_contract_symbol(spec.root, month, year, true);
        if (text.size == 0) {
          roundtrip = false;
          continue;
        }
        const auto parsed = ref::parse_contract_symbol(text.view(), 2050);
        if (!parsed.valid || parsed.root != spec.root || parsed.month != month ||
            parsed.year != year) {
          roundtrip = false;
        }
      }
    }
  }
  check(roundtrip,
        "two-digit format->parse is identity over all products/months/years");
}

void test_expiry_invariants() {
  // The third Friday of any month is always between the 15th and the 21st, and the
  // quarterly expiry sequence is strictly increasing.
  bool in_window = true;
  bool increasing = true;
  std::int64_t previous = -1;
  for (std::int32_t year = 2000; year <= 2100; ++year) {
    for (std::uint32_t month : {3u, 6u, 9u, 12u}) {
      const usfq::core::CivilDate date = ref::expiry_date(year, month);
      if (date.day < 15 || date.day > 21) in_window = false;
      const std::int64_t days = ref::expiry_days(year, month);
      if (days <= previous) increasing = false;
      previous = days;
    }
  }
  check(in_window, "third Friday is always day-of-month 15..21");
  check(increasing, "quarterly expiries strictly increase across 2000-2100");
}

}  // namespace

int main() {
  std::printf("Instrument reference tests\n");
  test_products();
  test_month_codes();
  test_pnl_conversion();
  test_expiry_and_roll();
  test_symbol_parse();
  test_symbol_format();
  test_symbol_roundtrip_property();
  test_expiry_invariants();
  test_limit_bands();
  return usfq::test::finish();
}
