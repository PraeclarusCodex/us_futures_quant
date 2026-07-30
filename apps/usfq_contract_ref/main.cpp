// SPDX-License-Identifier: MIT
// Offline CME equity-index contract reference lookup. Emits one JSON object.
// This is reference data, not a trading recommendation; it never constructs an order
// and does not unlock live trading.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

#include "usfq/ref/instrument_ref.hpp"

namespace {

namespace ref = usfq::ref;
using usfq::Price;

// sysexits.h: 64 = usage error, 65 = data (unrecognized symbol) error.
constexpr int kExitUsage = 64;
constexpr int kExitData = 65;

[[nodiscard]] bool parse_i64(std::string_view text, std::int64_t& out) noexcept {
  if (text.empty()) return false;
  std::int64_t value = 0;
  std::size_t i = 0;
  bool negative = false;
  if (text[0] == '-') {
    negative = true;
    i = 1;
    if (text.size() == 1) return false;
  }
  for (; i < text.size(); ++i) {
    if (text[i] < '0' || text[i] > '9') return false;
    value = value * 10 + (text[i] - '0');
  }
  out = negative ? -value : value;
  return true;
}

// Parse a decimal index-point price ("7500.25") into the 1e-9 raw scale. Rejects
// more than nine fractional digits so the conversion is exact.
[[nodiscard]] bool parse_decimal_raw(std::string_view text, Price& out) noexcept {
  if (text.empty()) return false;
  const std::size_t dot = text.find('.');
  const std::string_view whole = text.substr(0, dot);
  const std::string_view frac =
      dot == std::string_view::npos ? std::string_view{} : text.substr(dot + 1);
  if (whole.empty() || frac.size() > 9) return false;
  std::int64_t whole_value = 0;
  if (!parse_i64(whole, whole_value) || whole_value < 0) return false;
  std::int64_t frac_value = 0;
  for (char c : frac) {
    if (c < '0' || c > '9') return false;
    frac_value = frac_value * 10 + (c - '0');
  }
  std::int64_t scale = usfq::ref::kDbnPriceScale;
  for (std::size_t i = 0; i < frac.size(); ++i) scale /= 10;
  out = whole_value * usfq::ref::kDbnPriceScale + frac_value * scale;
  return true;
}

void print_decimal(const char* key, Price raw) noexcept {
  const std::int64_t whole = raw / usfq::ref::kDbnPriceScale;
  std::int64_t frac = raw % usfq::ref::kDbnPriceScale;
  if (frac < 0) frac = -frac;
  std::printf("\"%s\":%lld,\"%s_pts\":\"%lld.%09lld\"", key,
              static_cast<long long>(raw), key, static_cast<long long>(whole),
              static_cast<long long>(frac));
}

}  // namespace

int main(int argc, char** argv) {
  std::string_view symbol;
  std::int64_t pivot_year = 2026;  // the licensed ESU6/ESZ6 capture reference
  bool have_settlement = false;
  Price settlement = 0;

  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    const bool has_next = i + 1 < argc;
    if (arg == "--symbol" && has_next) {
      symbol = argv[++i];
    } else if (arg == "--pivot-year" && has_next) {
      if (!parse_i64(argv[++i], pivot_year)) {
        std::fprintf(stderr, "invalid --pivot-year\n");
        return kExitUsage;
      }
    } else if (arg == "--settlement" && has_next) {
      if (!parse_decimal_raw(argv[++i], settlement)) {
        std::fprintf(stderr, "invalid --settlement (decimal points, <=9 dp)\n");
        return kExitUsage;
      }
      have_settlement = true;
    } else {
      std::fprintf(stderr,
                   "usage: usfq_contract_ref --symbol <SYM> "
                   "[--pivot-year <Y>] [--settlement <pts>]\n");
      return kExitUsage;
    }
  }

  if (symbol.empty()) {
    std::fprintf(stderr, "missing --symbol\n");
    return kExitUsage;
  }

  const ref::ParsedContract parsed = ref::parse_contract_symbol(
      symbol, static_cast<std::int32_t>(pivot_year));
  if (!parsed.valid) {
    std::printf("{\"symbol\":\"%.*s\",\"valid\":false,\"error\":\"unparseable\"}\n",
                static_cast<int>(symbol.size()), symbol.data());
    return kExitData;
  }
  const ref::ContractSpec* spec = ref::find_product(parsed.root);
  if (spec == nullptr) {
    std::printf(
        "{\"symbol\":\"%.*s\",\"valid\":false,\"root\":\"%.*s\","
        "\"error\":\"unknown_product\"}\n",
        static_cast<int>(symbol.size()), symbol.data(),
        static_cast<int>(parsed.root.size()), parsed.root.data());
    return kExitData;
  }

  const usfq::core::CivilDate expiry = ref::expiry_date(parsed.year, parsed.month);
  const usfq::core::CivilDate roll = ref::roll_date(parsed.year, parsed.month);

  std::printf("{\"symbol\":\"%.*s\",\"valid\":true,\"pivot_year\":%lld,",
              static_cast<int>(symbol.size()), symbol.data(),
              static_cast<long long>(pivot_year));
  std::printf(
      "\"root\":\"%.*s\",\"description\":\"%.*s\",\"micro\":%s,",
      static_cast<int>(spec->root.size()), spec->root.data(),
      static_cast<int>(spec->description.size()), spec->description.data(),
      spec->micro ? "true" : "false");
  std::printf("\"month\":%u,\"month_code\":\"%c\",\"year\":%d,",
              parsed.month, ref::code_from_month(parsed.month), parsed.year);
  std::printf("\"expiry\":\"%04d-%02u-%02u\",\"roll\":\"%04d-%02u-%02u\",",
              expiry.year, expiry.month, expiry.day, roll.year, roll.month,
              roll.day);
  std::printf("\"tick_raw\":%lld,\"point_value_cents\":%lld,\"tick_value_cents\":%lld",
              static_cast<long long>(spec->tick_raw),
              static_cast<long long>(spec->point_value_cents),
              static_cast<long long>(spec->tick_value_cents()));

  if (have_settlement) {
    const ref::LimitBands bands = ref::compute_limit_bands(*spec, settlement);
    std::printf(",\"settlement\":{");
    print_decimal("raw", settlement);
    std::printf("},\"limit_bands\":{");
    print_decimal("level1_down", bands.level1_down);
    std::printf(",");
    print_decimal("level2_down", bands.level2_down);
    std::printf(",");
    print_decimal("level3_down", bands.level3_down);
    std::printf(",");
    print_decimal("overnight_up", bands.overnight_up);
    std::printf(",");
    print_decimal("overnight_down", bands.overnight_down);
    std::printf("}");
  }
  std::printf("}\n");
  return 0;
}
