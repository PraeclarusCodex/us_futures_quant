// SPDX-License-Identifier: MIT
// usfq — US Futures Quant · parameter-neighborhood stability
//
// WHAT / NE: Given a performance metric evaluated across a parameter sweep (higher is
// better), decide whether the best parameter sits on a stable plateau or is an
// isolated overfit spike. A real edge degrades gently as parameters move; a spike
// whose neighbors are poor is a data-snooping artifact.
//
// @why  LIVE_READINESS names parameter-neighborhood stability as a strategy-gate
//       prerequisite. Selecting the single argmax of an in-sample sweep is a classic
//       overfit; this rejects a best cell whose neighbors do not also clear a floor,
//       and reports the neighborhood-averaged metric that a robust selection should
//       use instead. Integer-only and constexpr, matching the research code.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace usfq::research {

struct StabilityResult {
  std::size_t best_index{};       // argmax of the sweep
  std::int64_t best_value{};      // metric at the argmax
  std::int64_t neighborhood_mean{};  // mean over [best±radius], clamped to the ends
  bool stable{};                  // plateau, not a spike (see assess_stability)
};

//! Assess whether the best parameter is a stable plateau. `metric` is the metric per
//! parameter (higher better); `radius` is neighbors each side. `stable` iff the best
//! value clears `floor`, the neighborhood mean clears `floor`, AND every neighbor
//! within `radius` clears `min_neighbor` (so an isolated spike surrounded by poor
//! cells is rejected). An empty sweep is not stable.
[[nodiscard]] constexpr StabilityResult assess_stability(
    std::span<const std::int64_t> metric, std::size_t radius,
    std::int64_t floor, std::int64_t min_neighbor) noexcept {
  StabilityResult result{};
  if (metric.empty()) return result;

  std::size_t best = 0;
  for (std::size_t i = 1; i < metric.size(); ++i) {
    if (metric[i] > metric[best]) best = i;
  }
  result.best_index = best;
  result.best_value = metric[best];

  const std::size_t lo = best > radius ? best - radius : 0;
  const std::size_t hi =
      best + radius < metric.size() ? best + radius : metric.size() - 1;
  __int128 sum = 0;
  std::size_t count = 0;
  bool neighbors_ok = true;
  for (std::size_t i = lo; i <= hi; ++i) {
    sum += metric[i];
    ++count;
    if (i != best && metric[i] < min_neighbor) neighbors_ok = false;
  }
  result.neighborhood_mean = static_cast<std::int64_t>(sum / static_cast<__int128>(count));
  result.stable = neighbors_ok && result.best_value >= floor &&
                  result.neighborhood_mean >= floor;
  return result;
}

}  // namespace usfq::research
