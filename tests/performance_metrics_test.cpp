// SPDX-License-Identifier: MIT
// Known-answer coverage for the integer performance metrics.
#include <array>
#include <cstdio>

#include "test_support.hpp"
#include "usfq/research/performance_metrics.hpp"

namespace {

using usfq::test::check;
namespace r = usfq::research;

void test_isqrt() {
  check(r::isqrt128(0) == 0 && r::isqrt128(1) == 1 && r::isqrt128(4) == 2,
        "isqrt exact squares");
  check(r::isqrt128(6) == 2 && r::isqrt128(8) == 2 && r::isqrt128(9) == 3,
        "isqrt floors non-squares");
  check(r::isqrt128(6'000'000) == 2449,
        "isqrt of 6e6 = 2449 (the Sharpe scaling case)");
  const unsigned __int128 big =
      static_cast<unsigned __int128>(1'000'000'000'000ULL) * 1'000'000'000'000ULL;
  check(r::isqrt128(big) == 1'000'000'000'000ULL, "isqrt of a 1e24 square");
}

void test_drawdown() {
  const std::array<std::int64_t, 3> a{1, -3, 2};  // cum 1,-2,0; peak 1; dd 3
  check(r::max_drawdown(a) == 3, "max drawdown is the worst peak-to-trough");
  const std::array<std::int64_t, 4> up{1, 2, 3, 4};  // monotone up
  check(r::max_drawdown(up) == 0, "monotone-up series has no drawdown");
  const std::array<std::int64_t, 5> mix{5, -2, -3, 4, -6};
  // cum 5,3,0,4,-2; peak 5,5,5,5,5; dd 0,2,5,1,7 -> 7
  check(r::max_drawdown(mix) == 7, "drawdown tracks the running peak");
  check(r::total_return(mix) == -2, "total return sums the series");
}

void test_sharpe() {
  const std::array<std::int64_t, 3> a{1, 2, 3};
  const auto s = r::sharpe_milli(a);
  // sum=6, sumsq=14, N=3*14-36=6; sharpe=6/sqrt(6)=2.449 -> 2449 milli
  check(s.valid && s.milli == 2449, "Sharpe of {1,2,3} = 2.449");
  const std::array<std::int64_t, 3> neg{-1, -2, -3};
  const auto sn = r::sharpe_milli(neg);
  check(sn.valid && sn.milli == -2449, "Sharpe is signed (negative mean)");
  const std::array<std::int64_t, 4> flat{2, 2, 2, 2};
  check(!r::sharpe_milli(flat).valid, "zero variance -> undefined Sharpe");
  const std::array<std::int64_t, 1> one{5};
  check(!r::sharpe_milli(one).valid, "fewer than two points -> undefined");
}

void test_sortino() {
  const std::array<std::int64_t, 3> a{2, -1, 3};
  // sum=4, downside_sq=1, n=3; sortino=4/sqrt(3)=2.309 -> 2309
  const auto s = r::sortino_milli(a);
  check(s.valid && s.milli == 2309, "Sortino of {2,-1,3} = 2.309");
  const std::array<std::int64_t, 3> no_down{1, 2, 3};
  check(!r::sortino_milli(no_down).valid,
        "no downside -> undefined Sortino");
}

void test_rates() {
  const std::array<std::int64_t, 5> a{3, -1, 0, 2, -4};  // 2 wins, 2 losses, 1 flat
  check(r::win_rate_bps(a) == 5000, "win rate excludes flats: 2/4 = 50%");
  // gross profit 5, gross loss 5 -> pf 1.000
  check(r::profit_factor_milli(a) == 1000, "profit factor 5/5 = 1.000");
  const std::array<std::int64_t, 2> allwin{3, 2};
  check(r::profit_factor_milli(allwin) == std::numeric_limits<std::int64_t>::max(),
        "profit with no loss -> max profit factor");
  const std::array<std::int64_t, 2> allloss{-3, -2};
  check(r::profit_factor_milli(allloss) == 0, "no profit -> zero profit factor");
}

void test_turnover() {
  const std::array<std::int64_t, 4> pos{1, 1, -1, 0};
  // deltas from 0: +1,0,-2,+1 -> |.| = 1+0+2+1 = 4
  check(r::turnover(pos) == 4, "turnover sums absolute position changes");
}

void test_bootstrap_ci() {
  const std::array<std::int64_t, 4> constant{5, 5, 5, 5};
  const auto ci = r::bootstrap_mean_ci(constant, 1000, 12345, 250, 9750);
  check(ci.lo == 5 && ci.hi == 5,
        "bootstrap CI of a constant series is degenerate [c, c]");

  const std::array<std::int64_t, 6> pos{8, 10, 12, 9, 11, 10};  // mean 10, all >0
  const auto ci_pos = r::bootstrap_mean_ci(pos, 2000, 999, 250, 9750);
  check(ci_pos.lo > 0 && ci_pos.lo <= 10 && ci_pos.hi >= 10,
        "all-positive series: 95% CI excludes 0 and brackets the mean");

  const auto a = r::bootstrap_mean_ci(pos, 2000, 42, 250, 9750);
  const auto b = r::bootstrap_mean_ci(pos, 2000, 42, 250, 9750);
  check(a.lo == b.lo && a.hi == b.hi, "same seed reproduces the interval");

  const std::array<std::int64_t, 4> mixed{-10, -8, 9, 11};  // mean ~0.5
  const auto ci_mixed = r::bootstrap_mean_ci(mixed, 2000, 7, 250, 9750);
  check(ci_mixed.lo < 0 && ci_mixed.hi > 0,
        "a noisy mean-near-zero series straddles 0 (not significant)");

  std::array<std::int64_t, 0> empty{};
  const auto ci_empty = r::bootstrap_mean_ci(empty, 100, 1, 250, 9750);
  check(ci_empty.lo == 0 && ci_empty.hi == 0, "empty series -> [0,0]");
}

void test_cvar() {
  std::array<std::int64_t, 10> a{5, -8, 2, -3, 7, -1, 4, -6, 0, 9};
  // worst 20% = 2 values: -8, -6 -> average -7
  check(r::tail_loss_cvar(a, 2000) == -7, "CVaR 20% = mean of the two worst");
  std::array<std::int64_t, 5> b{1, 2, 3, 4, 5};
  check(r::tail_loss_cvar(b, 100) == 1,
        "a tiny tail still takes at least the single worst");
  std::array<std::int64_t, 0> empty{};
  check(r::tail_loss_cvar(empty, 5000) == 0, "empty series -> 0");
}

}  // namespace

int main() {
  std::printf("Performance metrics tests\n");
  test_isqrt();
  test_drawdown();
  test_sharpe();
  test_sortino();
  test_rates();
  test_turnover();
  test_bootstrap_ci();
  test_cvar();
  return usfq::test::finish();
}
