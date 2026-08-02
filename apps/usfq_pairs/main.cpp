// SPDX-License-Identifier: MIT
// Offline cross-instrument relative-value (stat-arb) edge test. Loads two instruments'
// daily OHLCV, aligns them by date, and tests whether the dollar-neutral spread between
// them mean-reverts — a genuinely different hypothesis class from single-instrument
// timing. Integer-only: returns are per-bar simple returns in basis points (a dollar-
// neutral long-A / short-B position, so there is no market beta to drift-adjust), the
// spread's z-score is compared in integer (|dev|*scale vs k*std, std via isqrt), and a
// Bonferroni family-wise gate plus an out-of-sample split control data-snooping.
//
// It asserts no edge; it measures whether any (lookback x threshold x horizon) candidate
// clears the gate in-sample AND holds out-of-sample. Reads captures already licensed.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include <databento/dbn_store.hpp>
#include <databento/record.hpp>

#include "usfq/core/types.hpp"
#include "usfq/research/multiple_testing.hpp"
#include "usfq/research/performance_metrics.hpp"

namespace {

using usfq::Price;

// One point per day; the spread return is in basis points (1e-4). 10000 bps = 100%.
constexpr std::int64_t kBps = 10'000;
constexpr std::int64_t kZScale = 100;   // z-score fixed-point: z*100 compared to k*100
constexpr std::int64_t kCostBps = 4;    // ~2 ticks round trip across both legs

struct Daily {
  std::int64_t day{};    // ts_event / 86400e9 — one bar per trading day
  Price close{};
};

std::vector<Daily> load_closes(const std::vector<std::string>& paths) {
  std::vector<Daily> out;
  for (const std::string& path : paths) {
    databento::DbnStore store{std::filesystem::path{path}};
    while (const databento::Record* rec = store.NextRecord()) {
      const databento::OhlcvMsg* o = rec->GetIf<databento::OhlcvMsg>();
      if (o == nullptr) continue;
      const std::int64_t ts = o->hd.ts_event.time_since_epoch().count();
      if (ts < 0 || o->close == databento::kUndefPrice || o->close <= 0) continue;
      out.push_back(Daily{ts / (86'400LL * 1'000'000'000LL), o->close});
    }
  }
  std::sort(out.begin(), out.end(),
            [](const Daily& a, const Daily& b) { return a.day < b.day; });
  // De-duplicate by day (roll days can carry two contracts): keep the last close.
  std::vector<Daily> dedup;
  for (const Daily& d : out) {
    if (!dedup.empty() && dedup.back().day == d.day) dedup.back() = d;
    else dedup.push_back(d);
  }
  return dedup;
}

// Basis-point simple return, integer: (p1 - p0) * 10000 / p0.
std::int64_t ret_bps(Price p0, Price p1) {
  if (p0 <= 0) return 0;
  return static_cast<std::int64_t>(
      (static_cast<__int128>(p1) - p0) * kBps / p0);
}

struct Eval {
  std::size_t trades{};
  std::int64_t ci_lo{};
  std::int64_t ci_hi{};
  std::int64_t sharpe_milli{};
  std::int64_t win_rate_bps{};
  std::uint64_t wins{};
  std::uint64_t losses{};
};

// Mean-reversion on the cumulative dollar-neutral spread S over the bar range [lo, hi):
// when S deviates from its `window`-bar mean by more than `k` standard deviations, take
// the reverting position, hold `horizon` bars, and realize the spread move less cost.
Eval evaluate(const std::vector<std::int64_t>& spread_ret,
              const std::vector<std::int64_t>& cum, std::size_t window,
              std::int64_t k_x100, std::uint32_t horizon, std::size_t lo,
              std::size_t hi) {
  Eval e{};
  std::vector<std::int64_t> rets;
  std::size_t next_free = lo;
  for (std::size_t i = lo; i + horizon < hi; ++i) {
    if (i < window || i < next_free) continue;
    // mean and std of the cumulative spread over the trailing window.
    __int128 sum = 0;
    for (std::size_t j = i - window + 1; j <= i; ++j) sum += cum[j];
    const std::int64_t mean = static_cast<std::int64_t>(sum / window);
    __int128 var = 0;
    for (std::size_t j = i - window + 1; j <= i; ++j) {
      const __int128 d = static_cast<__int128>(cum[j]) - mean;
      var += d * d;
    }
    const std::uint64_t std_dev =
        usfq::research::isqrt128(static_cast<unsigned __int128>(var / window));
    if (std_dev == 0) continue;
    const std::int64_t dev = cum[i] - mean;
    const __int128 dev_abs = dev < 0 ? -static_cast<__int128>(dev) : dev;
    // |dev| / std > k   <=>   |dev| * 100 > k_x100 * std
    if (dev_abs * kZScale <= static_cast<__int128>(k_x100) * std_dev) continue;
    const std::int64_t position = dev > 0 ? -1 : 1;  // revert toward the mean
    std::int64_t move = 0;
    for (std::uint32_t h = 1; h <= horizon; ++h) move += spread_ret[i + h];
    const std::int64_t pnl = position * move - kCostBps;
    rets.push_back(pnl);
    if (pnl > 0) ++e.wins; else if (pnl < 0) ++e.losses;
    next_free = i + horizon;  // non-overlapping
  }
  e.trades = rets.size();
  const std::span<const std::int64_t> s{rets.data(), rets.size()};
  e.sharpe_milli = usfq::research::sharpe_milli(s).milli;
  e.win_rate_bps = usfq::research::win_rate_bps(s);
  const auto ci = usfq::research::bootstrap_mean_ci(s, 2000, 0x9e3779b9ULL, 250, 9750);
  e.ci_lo = ci.lo;
  e.ci_hi = ci.hi;
  return e;
}

}  // namespace

int main(int argc, char** argv) {
  // usfq_pairs <A files...> -- <B files...>
  std::vector<std::string> a, b;
  bool after = false;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--") { after = true; continue; }
    (after ? b : a).push_back(arg);
  }
  if (a.empty() || b.empty()) {
    std::fprintf(stderr, "usage: %s <A.dbn...> -- <B.dbn...>\n", argv[0]);
    return 64;
  }

  std::vector<Daily> ca, cb;
  try {
    ca = load_closes(a);
    cb = load_closes(b);
  } catch (const std::exception& err) {
    std::fprintf(stderr, "load error: %s\n", err.what());
    return 65;
  }

  // Align on common trading days.
  std::vector<Price> pa, pb;
  std::size_t ia = 0, ib = 0;
  while (ia < ca.size() && ib < cb.size()) {
    if (ca[ia].day == cb[ib].day) {
      pa.push_back(ca[ia].close);
      pb.push_back(cb[ib].close);
      ++ia; ++ib;
    } else if (ca[ia].day < cb[ib].day) {
      ++ia;
    } else {
      ++ib;
    }
  }
  if (pa.size() < 120) {
    std::fprintf(stderr, "too few common days (%zu)\n", pa.size());
    return 65;
  }

  // Dollar-neutral spread return (long $1 A, short $1 B) and its cumulative level.
  std::vector<std::int64_t> spread_ret(pa.size(), 0), cum(pa.size(), 0);
  for (std::size_t i = 1; i < pa.size(); ++i) {
    spread_ret[i] = ret_bps(pa[i - 1], pa[i]) - ret_bps(pb[i - 1], pb[i]);
    cum[i] = cum[i - 1] + spread_ret[i];
  }

  constexpr std::array<std::size_t, 2> kWindows{20, 60};
  constexpr std::array<std::int64_t, 2> kThresh{100, 200};  // z = 1.0, 2.0 (x100)
  constexpr std::array<std::uint32_t, 3> kHorizons{1, 5, 10};
  const std::uint32_t num_trials = kWindows.size() * kThresh.size() * kHorizons.size();
  const std::size_t n = pa.size();
  const std::size_t split = n * 65 / 100;
  const std::size_t embargo = 10;
  const std::size_t oos_begin = split + embargo < n ? split + embargo : n;

  std::printf(
      "{\"common_days\":%zu,\"in_sample\":%zu,\"oos\":%zu,\"cost_bps\":%lld,"
      "\"family_trials\":%u,\"family_alpha_ppm\":%u,\"candidates\":[",
      n, split, n - oos_begin, static_cast<long long>(kCostBps), num_trials,
      usfq::research::kDefaultFamilyAlphaPpm);

  std::uint32_t significant = 0, holds_count = 0;
  bool first = true;
  for (std::size_t w : kWindows) {
    for (std::int64_t k : kThresh) {
      for (std::uint32_t h : kHorizons) {
        const Eval full = evaluate(spread_ret, cum, w, k, h, 0, n);
        const Eval is = evaluate(spread_ret, cum, w, k, h, 0, split);
        const Eval oos = evaluate(spread_ret, cum, w, k, h, oos_begin, n);
        const bool full_sig = usfq::research::sign_test_family_wise_significant(
            full.wins, full.losses, num_trials, usfq::research::kDefaultFamilyAlphaPpm);
        const bool is_sig = usfq::research::sign_test_family_wise_significant(
            is.wins, is.losses, num_trials, usfq::research::kDefaultFamilyAlphaPpm);
        const bool holds = is_sig && oos.ci_lo > 0;
        if (full_sig) ++significant;
        if (holds) ++holds_count;
        std::printf(
            "%s{\"window\":%zu,\"z_x100\":%lld,\"horizon\":%u,\"trades\":%zu,"
            "\"win_rate_bps\":%lld,\"sharpe_milli\":%lld,\"mean_ci_bps\":[%lld,%lld],"
            "\"full_significant\":%s,\"in_sample_significant\":%s,"
            "\"oos_trades\":%zu,\"oos_mean_ci_bps\":[%lld,%lld],"
            "\"holds_out_of_sample\":%s}",
            first ? "" : ",", w, static_cast<long long>(k), h, full.trades,
            static_cast<long long>(full.win_rate_bps),
            static_cast<long long>(full.sharpe_milli),
            static_cast<long long>(full.ci_lo), static_cast<long long>(full.ci_hi),
            full_sig ? "true" : "false", is_sig ? "true" : "false", oos.trades,
            static_cast<long long>(oos.ci_lo), static_cast<long long>(oos.ci_hi),
            holds ? "true" : "false");
        first = false;
      }
    }
  }
  std::printf("],\"significant_after_correction\":%u,\"holds_out_of_sample\":%u,"
              "\"verdict\":\"%s\"}\n",
              significant, holds_count,
              holds_count == 0
                  ? "NO-TRADE (spread does not mean-revert profitably out-of-sample)"
                  : "candidate(s) held out-of-sample — investigate carefully");
  return 0;
}
