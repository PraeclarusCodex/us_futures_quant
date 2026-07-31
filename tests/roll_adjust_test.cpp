// SPDX-License-Identifier: MIT
// Known-answer coverage for continuous-contract back-adjustment.
#include <array>
#include <cstdio>

#include "test_support.hpp"
#include "usfq/research/roll_adjust.hpp"

namespace {

using usfq::InstrumentId;
using usfq::Price;
using usfq::test::check;

void test_two_rolls() {
  // Three contracts: [100,101,102] | [110,111] | [108,109].
  // roll1 gap = 110-102 = +8; roll2 gap = 108-111 = -3.
  // seg offsets: seg0 = +5, seg1 = -3, seg2 = 0.
  std::array<InstrumentId, 7> ids{0, 0, 0, 1, 1, 2, 2};
  std::array<Price, 7> px{100, 101, 102, 110, 111, 108, 109};
  const std::size_t rolls = usfq::research::back_adjust(ids, px);
  const std::array<Price, 7> expected{105, 106, 107, 107, 108, 108, 109};
  bool match = rolls == 2;
  for (std::size_t i = 0; i < px.size(); ++i) match = match && px[i] == expected[i];
  check(match, "two-roll series back-adjusts to a continuous curve");
}

void test_preserves_returns_and_continuity() {
  std::array<InstrumentId, 6> ids{7, 7, 7, 9, 9, 9};
  std::array<Price, 6> raw{500, 503, 501, 540, 542, 539};
  std::array<Price, 6> px = raw;
  const std::size_t rolls = usfq::research::back_adjust(ids, px);
  // intra-contract differences unchanged
  bool returns_ok = rolls == 1;
  for (std::size_t i = 1; i < px.size(); ++i) {
    if (ids[i] == ids[i - 1]) {
      returns_ok = returns_ok && (px[i] - px[i - 1]) == (raw[i] - raw[i - 1]);
    }
  }
  check(returns_ok, "intra-contract returns are preserved exactly");
  // The roll jump (idx 2->3) is removed: after adjustment the two contracts meet with
  // no artificial gap, so the difference across the transition is 0.
  check((px[3] - px[2]) == 0, "the roll jump is removed at the transition");
  // The most-recent contract is left unadjusted.
  check(px[5] == raw[5] && px[4] == raw[4] && px[3] == raw[3],
        "the most-recent contract is unchanged");
}

void test_edges() {
  std::array<InstrumentId, 4> ids{3, 3, 3, 3};
  std::array<Price, 4> px{10, 11, 12, 13};
  const std::array<Price, 4> before = px;
  check(usfq::research::back_adjust(ids, px) == 0 && px == before,
        "single contract: no rolls, series untouched");

  std::array<InstrumentId, 3> ids_mismatch{1, 2, 3};
  std::array<Price, 2> short_px{1, 2};
  check(usfq::research::back_adjust(ids_mismatch, short_px) == 0,
        "length mismatch fails closed (no adjustment)");

  std::span<const InstrumentId> empty_ids{};
  std::span<Price> empty_px{};
  check(usfq::research::back_adjust(empty_ids, empty_px) == 0,
        "empty series is a no-op");
}

}  // namespace

int main() {
  std::printf("Roll-adjustment tests\n");
  test_two_rolls();
  test_preserves_returns_and_continuity();
  test_edges();
  return usfq::test::finish();
}
