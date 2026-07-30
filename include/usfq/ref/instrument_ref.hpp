// SPDX-License-Identifier: MIT
// usfq — US Futures Quant · CME equity-index contract reference
//
// WHAT / NE: Validated, allocation-free reference data for the CME equity-index
// futures family (ES/MES, NQ/MNQ, YM/MYM, RTY/M2K): tick size in the engine's raw
// 1e-9 price scale, USD point value (in integer cents), quarterly month codes,
// third-Friday expiry, the liquidity roll convention, nominal price-limit bands, and
// contract-symbol parse/format.
//
// @why  The live-readiness P0 gate "real contract definitions: tick, multiplier,
//       expiry, trading hours, price limits, roll rule" requires a single source of
//       truth instead of ES-like sample values copied by hand into a config. Prices
//       stay integer end-to-end (see core/types.hpp), so every quantity here is exact
//       integer math and identical between backtest and live.
//
// SOURCES / NON-CLAIMS: values follow published CME contract specifications and are
// consistent with the tick observed in the licensed ES DBN definition schema
// (tick_raw 250,000,000 for ES). Price-limit percentages are the CME/NYSE
// market-wide circuit-breaker tiers; expiry is the un-holiday-adjusted third Friday;
// the roll is a liquidity convention, not an exchange rule. Verify against the
// current CME rulebook and measure the real roll from volume/open interest before
// any capital decision. This file is reference data, not a trading recommendation.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "usfq/core/civil_time.hpp"
#include "usfq/core/types.hpp"

namespace usfq::ref {

//! DBN delivers prices as fixed-point integers scaled by 1e9 (nanos of a unit).
//! The whole engine compares/arithmetics prices in this scale; tick_raw is here too.
inline constexpr std::int64_t kDbnPriceScale = 1'000'000'000;

// ---------------------------------------------------------------------------
// CME futures month codes. F=Jan .. Z=Dec, skipping the letters CME does not use.
// ---------------------------------------------------------------------------
[[nodiscard]] constexpr std::uint32_t month_from_code(char code) noexcept {
  switch (code) {
    case 'F': return 1;   case 'G': return 2;   case 'H': return 3;
    case 'J': return 4;   case 'K': return 5;   case 'M': return 6;
    case 'N': return 7;   case 'Q': return 8;   case 'U': return 9;
    case 'V': return 10;  case 'X': return 11;  case 'Z': return 12;
    default:  return 0;   // 0 = not a valid month code
  }
}

[[nodiscard]] constexpr char code_from_month(std::uint32_t month) noexcept {
  constexpr char kCodes[12] = {'F', 'G', 'H', 'J', 'K', 'M',
                               'N', 'Q', 'U', 'V', 'X', 'Z'};
  return (month >= 1 && month <= 12) ? kCodes[month - 1] : '\0';
}

//! CME equity-index futures list only March-quarterly contracts (H, M, U, Z).
[[nodiscard]] constexpr bool is_quarterly_month(std::uint32_t month) noexcept {
  return month == 3 || month == 6 || month == 9 || month == 12;
}

// ---------------------------------------------------------------------------
// Price limits. CME/NYSE market-wide circuit breakers halt the US primary session
// at 7% / 13% / 20% declines from the reference (prior-day settlement); outside the
// primary session a fixed +/- band applies. These are the published rule tiers.
// ---------------------------------------------------------------------------
struct PriceLimits {
  std::uint32_t level1_pct{7};      // Level 1 halt (decline)
  std::uint32_t level2_pct{13};     // Level 2 halt (decline)
  std::uint32_t level3_pct{20};     // Level 3 halt for the day (decline)
  std::uint32_t overnight_pct{7};   // limit up/down outside the primary session
};

// ---------------------------------------------------------------------------
// Contract specification.
// ---------------------------------------------------------------------------
struct ContractSpec {
  std::string_view root{};         // e.g. "ES"
  std::string_view description{};  // e.g. "E-mini S&P 500"
  Price tick_raw{};                // minimum tick in the 1e-9 price scale
  std::int64_t point_value_cents{};// USD cents per 1.0 index point
  bool micro{};                    // true for the Micro E-mini variants
  PriceLimits limits{};

  //! USD cents realized by a one-tick move of one contract (tick_raw is exact
  //! against point_value_cents for every listed product, so this never truncates).
  [[nodiscard]] constexpr std::int64_t tick_value_cents() const noexcept {
    return static_cast<std::int64_t>(static_cast<__int128>(tick_raw) *
                                     point_value_cents / kDbnPriceScale);
  }
};

// Published CME contract specifications. Ordered specific-root-first so a linear
// find is trivially correct; the set is small and const.
inline constexpr std::array<ContractSpec, 8> kEquityIndexProducts = {{
    {"ES",  "E-mini S&P 500",           250'000'000, 5000, false, {}},
    {"MES", "Micro E-mini S&P 500",     250'000'000,  500, true,  {}},
    {"NQ",  "E-mini Nasdaq-100",        250'000'000, 2000, false, {}},
    {"MNQ", "Micro E-mini Nasdaq-100",  250'000'000,  200, true,  {}},
    {"YM",  "E-mini Dow ($5)",        1'000'000'000,  500, false, {}},
    {"MYM", "Micro E-mini Dow ($0.50)",1'000'000'000,  50, true,  {}},
    {"RTY", "E-mini Russell 2000",      100'000'000, 5000, false, {}},
    {"M2K", "Micro E-mini Russell 2000",100'000'000,  500, true,  {}},
}};

//! Exact tick-value cross-checks against published specs, verified at compile time.
static_assert(kEquityIndexProducts[0].tick_value_cents() == 1250);  // ES  $12.50
static_assert(kEquityIndexProducts[1].tick_value_cents() == 125);   // MES $1.25
static_assert(kEquityIndexProducts[2].tick_value_cents() == 500);   // NQ  $5.00
static_assert(kEquityIndexProducts[3].tick_value_cents() == 50);    // MNQ $0.50
static_assert(kEquityIndexProducts[4].tick_value_cents() == 500);   // YM  $5.00
static_assert(kEquityIndexProducts[5].tick_value_cents() == 50);    // MYM $0.50
static_assert(kEquityIndexProducts[6].tick_value_cents() == 500);   // RTY $5.00
static_assert(kEquityIndexProducts[7].tick_value_cents() == 50);    // M2K $0.50

[[nodiscard]] constexpr const ContractSpec* find_product(
    std::string_view root) noexcept {
  for (const ContractSpec& spec : kEquityIndexProducts) {
    if (spec.root == root) return &spec;
  }
  return nullptr;
}

//! Convert engine-native raw P&L (Σ price·qty in the 1e-9 scale) to USD cents.
[[nodiscard]] constexpr std::int64_t pnl_raw_to_cents(
    std::int64_t pnl_raw, std::int64_t point_value_cents) noexcept {
  return static_cast<std::int64_t>(static_cast<__int128>(pnl_raw) *
                                   point_value_cents / kDbnPriceScale);
}

//! Inverse of pnl_raw_to_cents: a USD-cent amount in raw P&L units for a point
//! value. Returns 0 for a non-positive point value so a bad spec fails safe.
[[nodiscard]] constexpr std::int64_t raw_from_cents(
    std::int64_t cents, std::int64_t point_value_cents) noexcept {
  if (point_value_cents <= 0) return 0;
  return static_cast<std::int64_t>(static_cast<__int128>(cents) * kDbnPriceScale /
                                   point_value_cents);
}

//! An all-in per-contract commission (USD cents) expressed in raw P&L units, so the
//! paper OMS can charge it per fill and keep marked P&L net of fees.
[[nodiscard]] constexpr std::int64_t commission_raw_from_cents(
    const ContractSpec& spec, std::int64_t commission_cents) noexcept {
  return raw_from_cents(commission_cents, spec.point_value_cents);
}

// ---------------------------------------------------------------------------
// Expiry and roll. Equity-index quarterlies settle on the third Friday of the
// contract month (Special Opening Quotation). Holiday adjustment (e.g. Good Friday)
// is deliberately NOT modeled — an explicit non-claim.
// ---------------------------------------------------------------------------
[[nodiscard]] constexpr std::int64_t expiry_days(std::int32_t year,
                                                 std::uint32_t month) noexcept {
  const std::uint32_t day =
      core::nth_weekday_of_month(year, month, core::Weekday::Friday, 3);
  return core::days_from_civil(year, month, day);
}

[[nodiscard]] constexpr core::CivilDate expiry_date(std::int32_t year,
                                                    std::uint32_t month) noexcept {
  return core::civil_from_days(expiry_days(year, month));
}

//! Liquidity roll convention: front-month volume/open interest typically migrates
//! to the deferred contract on the Thursday eight days before the third Friday.
//! This is a convention, NOT an exchange rule; measure the real roll from data.
inline constexpr std::int64_t kEquityIndexRollDaysBeforeExpiry = 8;

[[nodiscard]] constexpr std::int64_t roll_days(
    std::int32_t year, std::uint32_t month,
    std::int64_t days_before_expiry = kEquityIndexRollDaysBeforeExpiry) noexcept {
  return expiry_days(year, month) - days_before_expiry;
}

[[nodiscard]] constexpr core::CivilDate roll_date(
    std::int32_t year, std::uint32_t month,
    std::int64_t days_before_expiry = kEquityIndexRollDaysBeforeExpiry) noexcept {
  return core::civil_from_days(roll_days(year, month, days_before_expiry));
}

// ---------------------------------------------------------------------------
// Nominal price-limit bands from a reference (prior-settlement) price, rounded to
// the nearest tick. Informational; verify exact rounding against the rulebook.
// ---------------------------------------------------------------------------
struct LimitBands {
  Price level1_down{};
  Price level2_down{};
  Price level3_down{};
  Price overnight_up{};
  Price overnight_down{};
};

[[nodiscard]] constexpr Price round_to_tick(Price price, Price tick) noexcept {
  if (tick <= 0) return price;
  const Price half = tick / 2;
  if (price >= 0) return ((price + half) / tick) * tick;
  return -(((-price + half) / tick) * tick);
}

[[nodiscard]] constexpr Price apply_pct(Price reference, std::int64_t pct_delta,
                                        Price tick) noexcept {
  const __int128 scaled =
      static_cast<__int128>(reference) * (100 + pct_delta) / 100;
  return round_to_tick(static_cast<Price>(scaled), tick);
}

[[nodiscard]] constexpr LimitBands compute_limit_bands(const ContractSpec& spec,
                                                       Price reference) noexcept {
  const std::int64_t l1 = spec.limits.level1_pct;
  const std::int64_t l2 = spec.limits.level2_pct;
  const std::int64_t l3 = spec.limits.level3_pct;
  const std::int64_t on = spec.limits.overnight_pct;
  return LimitBands{
      .level1_down = apply_pct(reference, -l1, spec.tick_raw),
      .level2_down = apply_pct(reference, -l2, spec.tick_raw),
      .level3_down = apply_pct(reference, -l3, spec.tick_raw),
      .overnight_up = apply_pct(reference, on, spec.tick_raw),
      .overnight_down = apply_pct(reference, -on, spec.tick_raw),
  };
}

// ---------------------------------------------------------------------------
// Contract-symbol parse / format. Databento/CME raw symbols look like "ESU6",
// "ESZ25", "MESH5": <root letters><month code><1-or-2 year digits>.
// ---------------------------------------------------------------------------
struct ParsedContract {
  bool valid{false};
  std::string_view root{};
  std::uint32_t month{};  // 1..12
  std::int32_t year{};    // full four-digit year
};

//! Parse a raw contract symbol. A single-digit year is resolved to the year in
//! [pivot_year-4, pivot_year+5] ending in that digit; a two-digit year is 2000+YY.
//! `pivot_year` disambiguates the CME single-digit convention — pass the capture's
//! reference year (e.g. 2026 for the ESU6/ESZ6 licensed set).
[[nodiscard]] constexpr ParsedContract parse_contract_symbol(
    std::string_view symbol, std::int32_t pivot_year) noexcept {
  const std::size_t size = symbol.size();
  std::size_t digit_start = size;
  while (digit_start > 0 && symbol[digit_start - 1] >= '0' &&
         symbol[digit_start - 1] <= '9') {
    --digit_start;
  }
  const std::size_t digit_count = size - digit_start;
  if (digit_count < 1 || digit_count > 2) return {};
  if (digit_start < 2) return {};  // need >=1 root char and a month-code char
  const std::uint32_t month = month_from_code(symbol[digit_start - 1]);
  if (month == 0) return {};
  const std::string_view root = symbol.substr(0, digit_start - 1);
  if (root.empty()) return {};

  std::int32_t year_digits = 0;
  for (std::size_t i = digit_start; i < size; ++i) {
    year_digits = year_digits * 10 + (symbol[i] - '0');
  }
  std::int32_t year = 0;
  if (digit_count == 2) {
    year = 2000 + year_digits;
  } else {
    const std::int32_t base = pivot_year - 4;
    const std::int32_t base_last = ((base % 10) + 10) % 10;
    const std::int32_t delta = (year_digits - base_last + 10) % 10;
    year = base + delta;
  }
  return {.valid = true, .root = root, .month = month, .year = year};
}

//! Fixed-capacity formatted symbol (root<=3 + month + year<=2 fits in 8 bytes).
struct SymbolText {
  std::array<char, 8> data{};
  std::uint8_t size{};

  [[nodiscard]] constexpr std::string_view view() const noexcept {
    return std::string_view{data.data(), size};
  }
};

//! Format root+month+year as a raw symbol. `two_digit_year` selects "ESZ25" vs
//! "ESZ5". Returns an empty result on invalid month or oversized root.
[[nodiscard]] constexpr SymbolText format_contract_symbol(
    std::string_view root, std::uint32_t month, std::int32_t year,
    bool two_digit_year) noexcept {
  SymbolText out{};
  const char code = code_from_month(month);
  if (code == '\0' || root.size() > 3 || root.empty() || year < 0) return out;
  std::size_t n = 0;
  for (char c : root) out.data[n++] = c;
  out.data[n++] = code;
  const std::int32_t yy = ((year % 100) + 100) % 100;
  if (two_digit_year) {
    out.data[n++] = static_cast<char>('0' + (yy / 10));
    out.data[n++] = static_cast<char>('0' + (yy % 10));
  } else {
    out.data[n++] = static_cast<char>('0' + (yy % 10));
  }
  out.size = static_cast<std::uint8_t>(n);
  return out;
}

}  // namespace usfq::ref
