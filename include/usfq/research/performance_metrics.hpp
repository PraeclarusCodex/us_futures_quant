// SPDX-License-Identifier: MIT
// usfq — US Futures Quant · backtest performance metrics
//
// WHAT / NE: Integer-only performance statistics over a return series — Sharpe,
// Sortino, maximum drawdown, tail loss (CVaR), win rate, profit factor, and turnover.
// No floating point: like the rest of the research code these are exact and
// deterministic across toolchains, using a 128-bit integer square root.
//
// @why  LIVE_READINESS's strategy gate and the roadmap call for a full backtest with
//       drawdown, Sharpe, tail loss, and turnover before any calibration claim. This
//       is the reusable computation core; wiring a strategy's realized return series
//       into it is downstream. Ratios are returned scaled by 1000 ("milli"): a Sharpe
//       of 2.449 is 2449. These describe a return series; they do not assert an edge.
//
// DOMAIN / NON-CLAIMS: Sharpe/Sortino here are per-observation; annualize by
// multiplying by sqrt(observations per year). The formulas are exact for return
// magnitudes and counts whose intermediate sums fit in 128 bits (true for point/bps
// returns and realistic trade counts; for very large raw-scale returns feed bps).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace usfq::research {

//! Floor of the integer square root of a 128-bit value (Newton's method).
[[nodiscard]] constexpr std::uint64_t isqrt128(unsigned __int128 value) noexcept {
  if (value == 0) return 0;
  unsigned __int128 x = value;
  unsigned __int128 y = (x + 1) / 2;
  while (y < x) {
    x = y;
    y = (x + value / x) / 2;
  }
  return static_cast<std::uint64_t>(x);
}

//! Maximum peak-to-trough drop of the cumulative return series, as a positive
//! magnitude in the return's own units. 0 for a series that never retraces.
[[nodiscard]] constexpr std::int64_t max_drawdown(
    std::span<const std::int64_t> returns) noexcept {
  __int128 cumulative = 0;
  __int128 peak = 0;
  __int128 worst = 0;
  for (std::int64_t r : returns) {
    cumulative += r;
    if (cumulative > peak) peak = cumulative;
    const __int128 drop = peak - cumulative;
    if (drop > worst) worst = drop;
  }
  return static_cast<std::int64_t>(worst);
}

[[nodiscard]] constexpr std::int64_t total_return(
    std::span<const std::int64_t> returns) noexcept {
  __int128 sum = 0;
  for (std::int64_t r : returns) sum += r;
  return static_cast<std::int64_t>(sum);
}

struct RatioResult {
  std::int64_t milli{};  // ratio x 1000
  bool valid{};          // false when undefined (too few points or zero dispersion)
};

//! Per-observation Sharpe x 1000. Sharpe = mean/stdev simplifies to sum/sqrt(N),
//! N = n·Σr² − (Σr)², so the population n cancels. Undefined for n<2 or zero variance.
[[nodiscard]] constexpr RatioResult sharpe_milli(
    std::span<const std::int64_t> returns) noexcept {
  const std::uint64_t n = returns.size();
  if (n < 2) return {0, false};
  __int128 sum = 0;
  unsigned __int128 sum_sq = 0;
  for (std::int64_t r : returns) {
    sum += r;
    sum_sq += static_cast<unsigned __int128>(static_cast<__int128>(r) * r);
  }
  const unsigned __int128 sum_squared =
      static_cast<unsigned __int128>(sum * sum);
  const unsigned __int128 n_sum_sq = static_cast<unsigned __int128>(n) * sum_sq;
  if (n_sum_sq <= sum_squared) return {0, false};  // zero (or degenerate) variance
  const unsigned __int128 dispersion = n_sum_sq - sum_squared;
  const std::uint64_t denom = isqrt128(dispersion * 1'000'000U);
  if (denom == 0) return {0, false};
  const __int128 milli = (static_cast<__int128>(1'000'000) * sum) /
                         static_cast<__int128>(denom);
  return {static_cast<std::int64_t>(milli), true};
}

//! Per-observation Sortino x 1000: mean over downside deviation (only negative
//! returns enter the dispersion). Sortino = sum/sqrt(n·Σmin(r,0)²).
[[nodiscard]] constexpr RatioResult sortino_milli(
    std::span<const std::int64_t> returns) noexcept {
  const std::uint64_t n = returns.size();
  if (n < 2) return {0, false};
  __int128 sum = 0;
  unsigned __int128 downside_sq = 0;
  for (std::int64_t r : returns) {
    sum += r;
    if (r < 0) {
      downside_sq += static_cast<unsigned __int128>(static_cast<__int128>(r) * r);
    }
  }
  if (downside_sq == 0) return {0, false};  // no downside → undefined
  const unsigned __int128 n_downside =
      static_cast<unsigned __int128>(n) * downside_sq;
  const std::uint64_t denom = isqrt128(n_downside * 1'000'000U);
  if (denom == 0) return {0, false};
  const __int128 milli = (static_cast<__int128>(1'000'000) * sum) /
                         static_cast<__int128>(denom);
  return {static_cast<std::int64_t>(milli), true};
}

//! Win rate in basis points: wins / (wins + losses), flats excluded. 5000 = 50%.
[[nodiscard]] constexpr std::int64_t win_rate_bps(
    std::span<const std::int64_t> returns) noexcept {
  std::uint64_t wins = 0;
  std::uint64_t decisive = 0;
  for (std::int64_t r : returns) {
    if (r > 0) {
      ++wins;
      ++decisive;
    } else if (r < 0) {
      ++decisive;
    }
  }
  if (decisive == 0) return 0;
  return static_cast<std::int64_t>((static_cast<unsigned __int128>(wins) * 10'000) /
                                   decisive);
}

//! Profit factor x 1000: gross profit / gross loss. Returns INT64_MAX when there is
//! profit and no loss; 0 when there is no profit.
[[nodiscard]] constexpr std::int64_t profit_factor_milli(
    std::span<const std::int64_t> returns) noexcept {
  unsigned __int128 gross_profit = 0;
  unsigned __int128 gross_loss = 0;
  for (std::int64_t r : returns) {
    if (r > 0) gross_profit += static_cast<unsigned __int128>(r);
    else if (r < 0) gross_loss += static_cast<unsigned __int128>(-static_cast<__int128>(r));
  }
  if (gross_loss == 0) {
    return gross_profit == 0 ? 0 : std::numeric_limits<std::int64_t>::max();
  }
  return static_cast<std::int64_t>((gross_profit * 1000) / gross_loss);
}

//! Turnover: Σ|position change| across a position series (from a flat start unless
//! the first element already carries inventory). Units are contracts.
[[nodiscard]] constexpr std::int64_t turnover(
    std::span<const std::int64_t> positions) noexcept {
  __int128 total = 0;
  __int128 previous = 0;
  for (std::int64_t p : positions) {
    __int128 delta = static_cast<__int128>(p) - previous;
    total += delta < 0 ? -delta : delta;
    previous = p;
  }
  return static_cast<std::int64_t>(total);
}

struct Interval {
  std::int64_t lo{};
  std::int64_t hi{};
};

//! Deterministic IID-bootstrap confidence interval for the MEAN return. Resamples the
//! series with replacement `iterations` times (splitmix64 from `seed`), then returns
//! the [lower_bps, upper_bps] percentile interval of the resampled means. Same seed →
//! same interval, across toolchains. `iterations` is clamped to [1, 4096]. A CI whose
//! lower bound is > 0 (or upper < 0) is evidence the mean is not merely noise; a CI
//! straddling 0 is not — a quantitative companion to the sign test.
[[nodiscard]] inline Interval bootstrap_mean_ci(
    std::span<const std::int64_t> returns, std::uint32_t iterations,
    std::uint64_t seed, std::uint32_t lower_bps, std::uint32_t upper_bps) noexcept {
  const std::size_t n = returns.size();
  if (n == 0) return {0, 0};
  constexpr std::size_t kMaxIterations = 4096;
  if (iterations == 0) iterations = 1;
  if (iterations > kMaxIterations) iterations = kMaxIterations;
  std::array<std::int64_t, kMaxIterations> means{};
  std::uint64_t state = seed;
  const auto next = [&state]() noexcept {
    state += 0x9e3779b97f4a7c15ULL;
    std::uint64_t z = state;
    z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31U);
  };
  for (std::uint32_t it = 0; it < iterations; ++it) {
    __int128 sum = 0;
    for (std::size_t k = 0; k < n; ++k) sum += returns[next() % n];
    means[it] = static_cast<std::int64_t>(sum / static_cast<__int128>(n));
  }
  std::sort(means.begin(), means.begin() + iterations);
  const auto percentile = [&](std::uint32_t bps) noexcept {
    const std::size_t idx =
        static_cast<std::size_t>((static_cast<std::uint64_t>(iterations - 1) * bps) /
                                 10'000U);
    return means[idx];
  };
  return {percentile(lower_bps), percentile(upper_bps)};
}

//! Expected shortfall (CVaR): the average of the worst `tail_bps` fraction of returns
//! (at least one). More negative = worse tail. SORTS the span in place, so pass a
//! mutable copy. Empty input → 0.
[[nodiscard]] inline std::int64_t tail_loss_cvar(std::span<std::int64_t> returns,
                                                 std::uint32_t tail_bps) noexcept {
  const std::size_t n = returns.size();
  if (n == 0) return 0;
  std::sort(returns.begin(), returns.end());  // ascending: worst first
  std::size_t k = static_cast<std::size_t>(
      (static_cast<unsigned __int128>(n) * tail_bps) / 10'000);
  if (k == 0) k = 1;
  if (k > n) k = n;
  __int128 sum = 0;
  for (std::size_t i = 0; i < k; ++i) sum += returns[i];
  return static_cast<std::int64_t>(sum / static_cast<__int128>(k));
}

}  // namespace usfq::research
