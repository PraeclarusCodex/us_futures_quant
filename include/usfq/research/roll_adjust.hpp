// SPDX-License-Identifier: MIT
// usfq — US Futures Quant · continuous-contract back-adjustment
//
// WHAT / NE: Difference (additive) back-adjustment of a stitched continuous futures
// price series. At each contract roll the front-month price jumps by the roll gap;
// left unremoved, that jump corrupts any indicator computed across the roll (SMA,
// EMA, ATR, drawdown). Back-adjustment shifts the historical segments so the series
// is continuous, with the most-recent contract left unadjusted, while preserving
// every intra-contract price difference (return) exactly.
//
// @why  LIVE_READINESS and the roadmap name roll-adjusted continuous data as the first
//       prerequisite for honest strategy research; the licensed capture is stitched
//       but "unadjusted_continuous". Integer-only and allocation-free, matching the
//       rest of the research code.
//
// NON-CLAIMS: the roll gap here is the stitched front-month jump at the instrument
// transition, which folds the roll spread together with any concurrent price move.
// The exact roll spread needs both contracts' concurrent settlements; that is a
// separate data step. Additive (not ratio) adjustment is used, appropriate for
// point-based analysis of equity-index futures.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "usfq/core/types.hpp"

namespace usfq::research {

//! A research series rarely rolls more than a few times a year; refuse rather than
//! silently truncate if a pathological input exceeds this.
inline constexpr std::size_t kMaxRolls = 512;

//! Back-adjust `prices` in place using the parallel `instrument_ids` (same length).
//! A roll is an instrument-id change; its additive gap (new front − old front) is
//! removed from every earlier bar so the series is continuous. Returns the number of
//! rolls applied, or 0 (leaving `prices` untouched) when there is nothing to adjust
//! (single contract, length mismatch, empty) or the input is rejected (too many
//! rolls). Intra-contract differences are preserved exactly; the last contract's
//! prices are unchanged.
[[nodiscard]] inline std::size_t back_adjust(
    std::span<const InstrumentId> instrument_ids,
    std::span<Price> prices) noexcept {
  const std::size_t n = prices.size();
  if (n == 0 || instrument_ids.size() != n) return 0;

  std::array<std::size_t, kMaxRolls> roll_index{};
  std::array<Price, kMaxRolls> roll_gap{};
  std::size_t rolls = 0;
  for (std::size_t i = 1; i < n; ++i) {
    if (instrument_ids[i] == instrument_ids[i - 1]) continue;
    if (rolls >= kMaxRolls) return 0;  // pathological; refuse rather than truncate
    roll_index[rolls] = i;
    roll_gap[rolls] = prices[i] - prices[i - 1];  // new front − old front
    ++rolls;
  }
  if (rolls == 0) return 0;

  // seg_offset[k] = Σ_{j>=k} roll_gap[j]; the segment before roll k carries it, the
  // segment after the last roll carries 0 (most-recent contract unadjusted).
  std::array<Price, kMaxRolls + 1> seg_offset{};
  seg_offset[rolls] = 0;
  for (std::size_t k = rolls; k-- > 0;) {
    seg_offset[k] = seg_offset[k + 1] + roll_gap[k];
  }

  std::size_t segment = 0;
  for (std::size_t i = 0; i < n; ++i) {
    while (segment < rolls && i >= roll_index[segment]) ++segment;
    prices[i] += seg_offset[segment];
  }
  return rolls;
}

}  // namespace usfq::research
