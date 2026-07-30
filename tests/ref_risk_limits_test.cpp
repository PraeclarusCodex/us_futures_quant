// SPDX-License-Identifier: MIT
// Known-answer coverage for reference-derived risk limits.
#include <cstdio>

#include "test_support.hpp"
#include "usfq/ref/risk_limits.hpp"

namespace {

using usfq::test::check;
namespace ref = usfq::ref;

void test_make_limits() {
  const ref::ContractSpec* es = ref::find_product("ES");
  const usfq::exec::InstrumentRiskLimits limits =
      ref::make_risk_limits(*es, /*max_order_qty=*/5, /*max_abs_position=*/10,
                            /*price_collar_ticks=*/8);
  check(limits.tick_size == 250'000'000, "tick_size comes from the reference");
  check(limits.max_order_qty == 5 && limits.max_abs_position == 10 &&
            limits.price_collar_ticks == 8,
        "operator-supplied caps and collar are preserved");
}

void test_daily_loss_conversion() {
  const ref::ContractSpec* es = ref::find_product("ES");
  // The sample replay's pnl_raw -400,000,000 is -$20.00 at ES's $50/pt; the inverse
  // maps a $20.00 (2000 cent) budget back to 400,000,000 raw.
  const std::int64_t raw = ref::daily_loss_raw_from_cents(*es, 2000);
  check(raw == 400'000'000, "$20 loss budget -> 400,000,000 raw for ES");
  check(ref::pnl_raw_to_cents(raw, es->point_value_cents) == 2000,
        "raw daily-loss round-trips back to the cent budget");

  const ref::ContractSpec* mnq = ref::find_product("MNQ");
  // MNQ is $2/pt: $20 budget -> 20000000 cents? no, 2000 cents -> 2000*1e9/200 = 1e10.
  check(ref::daily_loss_raw_from_cents(*mnq, 2000) == 10'000'000'000LL,
        "$20 loss budget on MNQ ($2/pt) -> 10,000,000,000 raw");

  check(ref::daily_loss_raw_from_cents(*es, -5) == 0,
        "negative budget fails safe to 0");
}

void test_commission_conversion() {
  const ref::ContractSpec* es = ref::find_product("ES");
  const ref::ContractSpec* mnq = ref::find_product("MNQ");
  // $2.50/contract on ES ($50/pt) = 50,000,000 raw; round-trips back to 250 cents.
  check(ref::commission_raw_from_cents(*es, 250) == 50'000'000,
        "$2.50 ES commission -> 50,000,000 raw");
  check(ref::pnl_raw_to_cents(ref::commission_raw_from_cents(*es, 250),
                              es->point_value_cents) == 250,
        "commission raw round-trips back to cents");
  // Same $2.50 on MNQ ($2/pt) is a larger raw number (smaller point value).
  check(ref::commission_raw_from_cents(*mnq, 250) == 1'250'000'000LL,
        "$2.50 MNQ commission -> 1,250,000,000 raw");
  check(ref::raw_from_cents(100, 0) == 0,
        "zero point value fails safe to 0");
}

}  // namespace

int main() {
  std::printf("Reference-derived risk-limit tests\n");
  test_make_limits();
  test_daily_loss_conversion();
  test_commission_conversion();
  return usfq::test::finish();
}
