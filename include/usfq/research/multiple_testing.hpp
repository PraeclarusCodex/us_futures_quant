// SPDX-License-Identifier: MIT
// usfq — US Futures Quant · multiple-testing / data-snooping controls
//
// WHAT / NE: A family-wise-error-corrected binomial sign test, computed entirely in
// integer arithmetic to match the research code's no-floating-point determinism.
// Selecting the best of N setup/horizon candidates inflates any apparent edge; this
// gate asks whether a candidate's win rate beats a fair coin by more than chance
// AFTER paying the multiple-comparisons penalty for having looked at N candidates.
//
// @why  LIVE_READINESS names "data-snooping controls" as part of the strategy P0
//       gate. The walk-forward selector already requires a positive cost-stressed
//       expectancy; this adds a complementary, non-parametric significance gate on
//       the directional hit rate. It can only ever make the fail-closed NO-TRADE
//       decision stricter — it never manufactures a passing result.
//
// METHOD / NON-CLAIMS: the one-sided sign test uses the continuity-corrected normal
// approximation z = (2k - n - 1) / sqrt(n), valid here because the selector's
// minimum-observation gate guarantees a large n. The family-wise correction is
// Bonferroni (per-comparison alpha = family alpha / trials), which is conservative
// (stricter than Šidák) — appropriate for a fail-closed gate. z critical values are
// the standard-normal one-sided quantiles, tabulated to 3 decimals. This tests the
// hit rate only; it does not model return magnitude, autocorrelation, or costs (the
// expectancy gate handles cost). It is not a proof of edge.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace usfq::research {

//! One-sided standard-normal critical values z_{1-alpha}, alpha in parts-per-million,
//! z scaled by 1000. Sorted by decreasing alpha (increasing stringency).
struct ZCriticalRow {
  std::uint32_t alpha_ppm{};
  std::uint32_t z_milli{};
};

inline constexpr std::array<ZCriticalRow, 10> kOneSidedZCritical = {{
    {100'000, 1282},  // alpha 0.10    -> 1.2816
    {50'000, 1645},   // alpha 0.05    -> 1.6449
    {25'000, 1960},   // alpha 0.025   -> 1.9600
    {10'000, 2326},   // alpha 0.01    -> 2.3263
    {5'000, 2576},    // alpha 0.005   -> 2.5758
    {1'000, 3090},    // alpha 0.001   -> 3.0902
    {500, 3291},      // alpha 0.0005  -> 3.2905
    {100, 3719},      // alpha 0.0001  -> 3.7190
    {10, 4265},       // alpha 0.00001 -> 4.2649
    {1, 4753},        // alpha 1e-6    -> 4.7534
}};

//! z (scaled x1000) for the largest tabulated alpha not exceeding `alpha_ppm`.
//! Choosing a table alpha <= the request rounds toward a larger z, i.e. a stricter
//! test — the conservative, fail-closed direction. Below the table's smallest alpha
//! it returns the most stringent z.
[[nodiscard]] constexpr std::uint32_t z_milli_for_alpha_ppm(
    std::uint32_t alpha_ppm) noexcept {
  std::uint32_t chosen = kOneSidedZCritical.front().z_milli;  // least stringent
  bool found = false;
  for (const ZCriticalRow& row : kOneSidedZCritical) {
    if (row.alpha_ppm <= alpha_ppm) {
      chosen = row.z_milli;
      found = true;
      break;  // rows descend in alpha, so the first match is the largest such alpha
    }
  }
  if (!found) chosen = kOneSidedZCritical.back().z_milli;  // stricter than table min
  return chosen;
}

//! Bonferroni-corrected one-sided binomial sign test at family alpha `family_alpha_ppm`
//! over `num_trials` looked-at candidates. Returns true only if the win rate over the
//! decisive (non-flat) outcomes is above 0.5 by a family-wise-significant margin.
//! Integer-exact: no floating point, deterministic across toolchains.
[[nodiscard]] constexpr bool sign_test_family_wise_significant(
    std::uint64_t wins, std::uint64_t losses, std::uint32_t num_trials,
    std::uint32_t family_alpha_ppm) noexcept {
  if (num_trials == 0) num_trials = 1;
  const std::uint64_t decisive = wins + losses;
  if (decisive == 0 || family_alpha_ppm == 0) return false;
  const std::uint32_t per_comparison_ppm = family_alpha_ppm / num_trials;
  const std::uint32_t z_milli = z_milli_for_alpha_ppm(per_comparison_ppm);

  // Continuity-corrected numerator in the (2k - n) space: 2*wins - n - 1.
  const __int128 numerator =
      static_cast<__int128>(2) * wins - static_cast<__int128>(decisive) - 1;
  if (numerator <= 0) return false;  // win rate not meaningfully above 50%
  // z >= z_crit  <=>  numerator^2 * 1e6 >= z_milli^2 * n   (both sides positive)
  const __int128 lhs = numerator * numerator * 1'000'000;
  const __int128 rhs = static_cast<__int128>(z_milli) * z_milli *
                       static_cast<__int128>(decisive);
  return lhs >= rhs;
}

//! Default family: 5% family-wise error over the nine setup x horizon candidates the
//! walk-forward selector compares.
inline constexpr std::uint32_t kDefaultFamilyAlphaPpm = 50'000;  // 0.05
inline constexpr std::uint32_t kSetupHorizonTrials = 9;          // 3 setups x 3 horizons

[[nodiscard]] constexpr bool sign_test_significant(std::uint64_t wins,
                                                   std::uint64_t losses) noexcept {
  return sign_test_family_wise_significant(wins, losses, kSetupHorizonTrials,
                                           kDefaultFamilyAlphaPpm);
}

}  // namespace usfq::research
