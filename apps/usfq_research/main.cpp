// SPDX-License-Identifier: MIT
// Offline edge search over licensed OHLCV bars. Loads Databento ohlcv DBN files into a
// chronological bar series, then runs a small, PRE-REGISTERED family of simple timing
// rules through the shared research toolkit — each rule x horizon is a single-setup
// backtest whose per-trade returns are DRIFT-ADJUSTED (the unconditional bar drift is
// subtracted) so the sign test measures timing edge, not the market's beta. A
// Bonferroni family-wise gate over every (rule x horizon) candidate controls
// data-snooping: a rule is only reported significant if it clears alpha / num_trials.
//
// This never asserts an edge; it measures whether any candidate survives the gate and
// reports the honest verdict. Prices are raw integers (pt x 1e9). No new market-data
// spend — it reads captures already under data/private.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <databento/dbn_store.hpp>
#include <databento/record.hpp>

#include "usfq/research/bar.hpp"
#include "usfq/research/multiple_testing.hpp"
#include "usfq/research/performance_metrics.hpp"
#include "usfq/research/strategy_backtest.hpp"

namespace {

using usfq::Price;
using usfq::research::Bar;

struct BarRec {
  Bar bar{};
  std::uint32_t instrument_id{};
};

// One raw price-point per pt, scaled by 1e9 in the DBN feed.
constexpr Price kRawPerPoint = 1'000'000'000;

std::vector<BarRec> load_ohlcv(const std::vector<std::string>& paths) {
  std::vector<BarRec> bars;
  for (const std::string& path : paths) {
    databento::DbnStore store{std::filesystem::path{path}};
    while (const databento::Record* record = store.NextRecord()) {
      const databento::OhlcvMsg* ohlcv = record->GetIf<databento::OhlcvMsg>();
      if (ohlcv == nullptr) continue;
      const std::int64_t ts = ohlcv->hd.ts_event.time_since_epoch().count();
      if (ts < 0) continue;
      Bar bar{};
      bar.start_ts = ts;
      bar.end_ts = ts + 1;
      bar.open = ohlcv->open;
      bar.high = ohlcv->high;
      bar.low = ohlcv->low;
      bar.close = ohlcv->close;
      bar.volume = static_cast<usfq::Qty>(
          ohlcv->volume > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())
              ? std::numeric_limits<std::int64_t>::max()
              : ohlcv->volume);
      if (!usfq::research::valid_bar(bar)) continue;
      bars.push_back(BarRec{bar, ohlcv->hd.instrument_id});
    }
  }
  std::sort(bars.begin(), bars.end(), [](const BarRec& a, const BarRec& b) {
    return a.bar.start_ts < b.bar.start_ts;
  });
  return bars;
}

enum class Signal : std::size_t {
  Momentum10 = 0,
  Momentum20,
  MeanRevDown2,
  MeanRevDown3,
  Breakout20,
  MaCross5x20,
  Count,
};

constexpr const char* signal_name(Signal s) {
  switch (s) {
    case Signal::Momentum10: return "momentum_10d";
    case Signal::Momentum20: return "momentum_20d";
    case Signal::MeanRevDown2: return "mean_reversion_down2";
    case Signal::MeanRevDown3: return "mean_reversion_down3";
    case Signal::Breakout20: return "breakout_20d_high";
    case Signal::MaCross5x20: return "ma_cross_5_20";
    case Signal::Count: return "";
  }
  return "";
}

Price sma(const std::vector<BarRec>& bars, std::size_t i, std::size_t window) {
  __int128 sum = 0;
  for (std::size_t k = 0; k < window; ++k) sum += bars[i - k].bar.close;
  return static_cast<Price>(sum / static_cast<__int128>(window));
}

// A long entry rule evaluated at bar `i` using only history up to and including `i`.
bool entry_signal(Signal s, const std::vector<BarRec>& bars, std::size_t i) {
  const auto c = [&](std::size_t j) { return bars[j].bar.close; };
  switch (s) {
    case Signal::Momentum10: return i >= 10 && c(i) > c(i - 10);
    case Signal::Momentum20: return i >= 20 && c(i) > c(i - 20);
    case Signal::MeanRevDown2:
      return i >= 2 && c(i) < c(i - 1) && c(i - 1) < c(i - 2);
    case Signal::MeanRevDown3:
      return i >= 3 && c(i) < c(i - 1) && c(i - 1) < c(i - 2) && c(i - 2) < c(i - 3);
    case Signal::Breakout20: {
      if (i < 20) return false;
      Price prior_high = std::numeric_limits<Price>::min();
      for (std::size_t k = 1; k <= 20; ++k) prior_high = std::max(prior_high, bars[i - k].bar.high);
      return c(i) >= prior_high;
    }
    case Signal::MaCross5x20:
      return i >= 20 && sma(bars, i, 5) > sma(bars, i, 20);
    case Signal::Count: return false;
  }
  return false;
}

// Mean close-to-close move per bar, excluding roll days (instrument change), as the
// unconditional drift baseline a long trade earns just by being in the market.
Price drift_per_bar(const std::vector<BarRec>& bars) {
  __int128 sum = 0;
  std::int64_t count = 0;
  for (std::size_t i = 1; i < bars.size(); ++i) {
    if (bars[i].instrument_id != bars[i - 1].instrument_id) continue;
    sum += static_cast<__int128>(bars[i].bar.close) - bars[i - 1].bar.close;
    ++count;
  }
  return count == 0 ? 0 : static_cast<Price>(sum / count);
}

struct Eval {
  std::size_t trades{};
  std::int64_t ci_lo{};
  std::int64_t ci_hi{};
  std::int64_t sharpe_milli{};
  std::int64_t win_rate_bps{};
  std::int64_t profit_factor_milli{};
  std::uint64_t wins{};
  std::uint64_t losses{};
  bool healthy{true};
};

// Evaluate one (signal, horizon) candidate over the bar range [lo, hi): drift-adjusted
// per-trade returns, with the drift computed on the same range. Signals may read history
// before `lo` (real past, never the future); only entries in [lo, hi) are taken, so an
// in-sample and an out-of-sample slice never share a trade.
Eval evaluate(Signal s, std::uint32_t horizon, const std::vector<BarRec>& bars,
              std::size_t lo, std::size_t hi, Price cost) {
  Eval e{};
  if (hi <= lo || hi - lo <= horizon) return e;
  __int128 dsum = 0;
  std::int64_t dcnt = 0;
  for (std::size_t i = lo + 1; i < hi; ++i) {
    if (bars[i].instrument_id != bars[i - 1].instrument_id) continue;
    dsum += static_cast<__int128>(bars[i].bar.close) - bars[i - 1].bar.close;
    ++dcnt;
  }
  const std::int64_t drift = dcnt == 0 ? 0 : static_cast<std::int64_t>(dsum / dcnt);
  auto bt = std::make_unique<usfq::research::SingleSetupBacktest<524288>>();
  static_cast<void>(bt->configure(horizon, cost));
  for (std::size_t i = lo; i < hi; ++i) {
    bt->on_bar(bars[i].bar, entry_signal(s, bars, i), bars[i].instrument_id);
  }
  bt->finish();
  const std::span<const std::int64_t> raw = bt->returns();
  e.healthy = bt->healthy();
  std::vector<std::int64_t> adj;
  adj.reserve(raw.size());
  const std::int64_t baseline = drift * static_cast<std::int64_t>(horizon);
  for (std::int64_t r : raw) {
    const std::int64_t a = r - baseline;
    adj.push_back(a);
    if (a > 0) ++e.wins;
    else if (a < 0) ++e.losses;
  }
  e.trades = adj.size();
  e.sharpe_milli = usfq::research::sharpe_milli(adj).milli;
  e.win_rate_bps = usfq::research::win_rate_bps(adj);
  e.profit_factor_milli = usfq::research::profit_factor_milli(adj);
  const auto ci = usfq::research::bootstrap_mean_ci(adj, 2000, 0x9e3779b9ULL, 250, 9750);
  e.ci_lo = ci.lo;
  e.ci_hi = ci.hi;
  return e;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <ohlcv.dbn[.zst]> [...]\n", argv[0]);
    return 64;
  }
  std::vector<std::string> paths;
  for (int i = 1; i < argc; ++i) paths.emplace_back(argv[i]);

  std::vector<BarRec> bars;
  try {
    bars = load_ohlcv(paths);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "load error: %s\n", error.what());
    return 65;
  }
  if (bars.size() < 40) {
    std::fprintf(stderr, "too few bars (%zu) for a search\n", bars.size());
    return 65;
  }

  // Buy-and-hold benchmark: the unconditional daily close-to-close series.
  std::vector<std::int64_t> daily;
  daily.reserve(bars.size());
  for (std::size_t i = 1; i < bars.size(); ++i) {
    if (bars[i].instrument_id != bars[i - 1].instrument_id) continue;
    daily.push_back(bars[i].bar.close - bars[i - 1].bar.close);
  }
  const Price drift = drift_per_bar(bars);
  const auto bh_sharpe = usfq::research::sharpe_milli(daily);
  const std::int64_t bh_total = usfq::research::total_return(daily);

  constexpr std::array<std::uint32_t, 3> kHorizons{1, 5, 10};
  constexpr Price kRoundTripCost = kRawPerPoint / 2;  // 0.5 pt (~2 ticks / ~$25) per trade
  const std::uint32_t num_trials =
      static_cast<std::uint32_t>(Signal::Count) * kHorizons.size();

  // Out-of-sample split: design on the early bars, validate on the late bars. The
  // embargo (>= the longest horizon) guarantees an in-sample and an out-of-sample slice
  // never share a trade, so a lucky in-sample fit cannot leak into the held-out test.
  const std::size_t split = bars.size() * 65 / 100;
  const std::size_t embargo = 10;
  const std::size_t oos_begin =
      split + embargo < bars.size() ? split + embargo : bars.size();

  std::printf(
      "{\"bars\":%zu,\"first_ts\":%lld,\"last_ts\":%lld,"
      "\"drift_per_bar_raw\":%lld,\"buy_hold_total_raw\":%lld,"
      "\"buy_hold_sharpe_milli\":%lld,\"round_trip_cost_raw\":%lld,"
      "\"family_trials\":%u,\"family_alpha_ppm\":%u,"
      "\"in_sample_bars\":%zu,\"oos_bars\":%zu,\"candidates\":[",
      bars.size(), static_cast<long long>(bars.front().bar.start_ts),
      static_cast<long long>(bars.back().bar.start_ts),
      static_cast<long long>(drift), static_cast<long long>(bh_total),
      static_cast<long long>(bh_sharpe.valid ? bh_sharpe.milli : 0),
      static_cast<long long>(kRoundTripCost), num_trials,
      usfq::research::kDefaultFamilyAlphaPpm, split, bars.size() - oos_begin);

  std::uint32_t significant_count = 0;
  std::uint32_t holds_oos_count = 0;
  bool first = true;
  for (std::size_t s = 0; s < static_cast<std::size_t>(Signal::Count); ++s) {
    for (std::uint32_t horizon : kHorizons) {
      const Signal sig_id = static_cast<Signal>(s);
      const Eval full = evaluate(sig_id, horizon, bars, 0, bars.size(), kRoundTripCost);
      const Eval is = evaluate(sig_id, horizon, bars, 0, split, kRoundTripCost);
      const Eval oos =
          evaluate(sig_id, horizon, bars, oos_begin, bars.size(), kRoundTripCost);
      const bool full_sig = usfq::research::sign_test_family_wise_significant(
          full.wins, full.losses, num_trials, usfq::research::kDefaultFamilyAlphaPpm);
      const bool is_sig = usfq::research::sign_test_family_wise_significant(
          is.wins, is.losses, num_trials, usfq::research::kDefaultFamilyAlphaPpm);
      // The anti-self-deception bar: clears the gate IN-SAMPLE and its out-of-sample
      // mean stays positive (lower CI bound above zero).
      const bool holds = is_sig && oos.ci_lo > 0;
      if (full_sig) ++significant_count;
      if (holds) ++holds_oos_count;

      std::printf(
          "%s{\"signal\":\"%s\",\"horizon\":%u,\"trades\":%zu,"
          "\"win_rate_bps\":%lld,\"drift_adj_sharpe_milli\":%lld,"
          "\"drift_adj_profit_factor_milli\":%lld,\"drift_adj_mean_ci_raw\":[%lld,%lld],"
          "\"family_wise_significant\":%s,\"backtest_healthy\":%s,"
          "\"in_sample_trades\":%zu,\"in_sample_mean_ci_raw\":[%lld,%lld],"
          "\"in_sample_significant\":%s,\"oos_trades\":%zu,"
          "\"oos_mean_ci_raw\":[%lld,%lld],\"oos_sharpe_milli\":%lld,"
          "\"holds_out_of_sample\":%s}",
          first ? "" : ",", signal_name(sig_id), horizon, full.trades,
          static_cast<long long>(full.win_rate_bps),
          static_cast<long long>(full.sharpe_milli),
          static_cast<long long>(full.profit_factor_milli),
          static_cast<long long>(full.ci_lo), static_cast<long long>(full.ci_hi),
          full_sig ? "true" : "false", full.healthy ? "true" : "false", is.trades,
          static_cast<long long>(is.ci_lo), static_cast<long long>(is.ci_hi),
          is_sig ? "true" : "false", oos.trades, static_cast<long long>(oos.ci_lo),
          static_cast<long long>(oos.ci_hi), static_cast<long long>(oos.sharpe_milli),
          holds ? "true" : "false");
      first = false;
    }
  }

  std::printf("],\"significant_after_correction\":%u,\"holds_out_of_sample\":%u,"
              "\"verdict\":\"%s\"}\n",
              significant_count, holds_oos_count,
              holds_oos_count == 0
                  ? "NO-TRADE (nothing survives in-sample AND holds out-of-sample)"
                  : "candidate(s) held out-of-sample — investigate carefully");
  return 0;
}
