// SPDX-License-Identifier: MIT
// Offline MAKER edge test on licensed MBO. Runs a symmetric two-sided passive quoter
// over a single instrument's real MBO stream and measures whether resting spread
// capture survives adverse selection net of fees — the maker counterpart to the taker
// searches in usfq_research (bar timing) and usfq_micro (order-flow imbalance).
//
// WHY A SEPARATE PROBE / NE: the paper OMS fills a marketable order on contact, which
// is honest for a taker but optimistic for a maker — a resting limit order does not
// fill until every order ahead of it in the price-time queue has left and an aggressor
// reaches its position. This probe drives the real queue-position model
// (exec::MakerOrder → exec::PassiveQueue, validated against the GLBX MDP 3.0 stream)
// so a passive fill is charged the true cost of standing in line. It is the "actual
// maker strategy + replay probe over real data" that the execution-realism track (A)
// was missing; the FIFO/latency infrastructure existed but had no production consumer.
//
// THE HYPOTHESIS (pre-registered, symmetric, market-neutral): continuously quote one
// lot at the touch on BOTH sides, chasing the touch when it moves. When a quote fills
// we hold a position (long if the bid filled, short if the ask filled) and mark it out
// against the mid H book-updates later. Adverse selection is the tendency of passive
// fills to occur precisely when the mid is about to move against us; the maker earns
// the half-spread on entry but only nets it if the mark-out does not give it all back.
//
// NON-CLAIMS: the exit is assumed to occur at the mid H updates later (a standard
// mark-out; it does NOT model a second passive exit or its own adverse selection).
// Chasing forfeits queue priority honestly. A Bonferroni family-wise sign-test gate
// over every horizon controls data-snooping. This asserts NO edge; it reports whether
// any horizon survives the gate. Uses data already licensed — no new spend.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include "usfq/md/dbn_replay_feed.hpp"
#include "usfq/ref/instrument_ref.hpp"
#include "usfq/research/maker_probe.hpp"
#include "usfq/research/multiple_testing.hpp"
#include "usfq/research/performance_metrics.hpp"

namespace {

// Mark-out horizons in book-updates (ready mid samples) after a fill. Pre-registered.
constexpr std::array<std::uint32_t, 3> kHorizons{10, 100, 1000};

// All-in round-trip commission charged once per completed mark-out, in USD cents. A
// maker earns the spread rather than paying it, so — unlike the taker probes, which
// charge a full spread crossing — the only structural cost here is fees. $2.50/side.
constexpr std::int64_t kRoundTripCommissionCents = 500;

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: %s <source_instrument_id> <mbo.dbn[.zst]>\n", argv[0]);
    return 64;
  }
  const auto source_id =
      static_cast<std::uint32_t>(std::strtoul(argv[1], nullptr, 10));
  const std::array<usfq::md::InstrumentMapping, 2> mappings{
      usfq::md::InstrumentMapping{source_id, 0},
      usfq::md::InstrumentMapping{0, 1}};

  usfq::research::MakerQuoter<> sink{0};
  usfq::md::DbnReplayFeed feed{std::filesystem::path{argv[2]}, mappings};
  usfq::md::FeedRunResult result;
  try {
    result = feed.run(sink);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "replay error: %s\n", error.what());
    return 65;
  }
  if (!result.ok()) {
    std::fprintf(stderr, "replay failed: %s\n",
                 std::string{usfq::md::feed_status_name(result.status)}.c_str());
    return 65;
  }

  // Commission in raw price units (ES point value); charged once per round-trip fill.
  const usfq::ref::ContractSpec* es = usfq::ref::find_product("ES");
  const std::int64_t fee_raw =
      es != nullptr
          ? usfq::ref::commission_raw_from_cents(*es, kRoundTripCommissionCents)
          : 0;

  const auto num_trials = static_cast<std::uint32_t>(kHorizons.size());
  std::printf(
      "{\"records\":%llu,\"mid_samples\":%zu,\"quotes_posted\":%llu,"
      "\"quotes_skipped\":%llu,\"fills\":%zu,\"round_trip_fee_raw\":%lld,"
      "\"family_trials\":%u,\"family_alpha_ppm\":%u,\"candidates\":[",
      static_cast<unsigned long long>(result.records), sink.mids().size(),
      static_cast<unsigned long long>(sink.quotes_posted()),
      static_cast<unsigned long long>(sink.quotes_skipped()), sink.fills().size(),
      static_cast<long long>(fee_raw), num_trials,
      usfq::research::kDefaultFamilyAlphaPpm);

  std::uint32_t significant_count = 0;
  bool first = true;
  for (std::uint32_t horizon : kHorizons) {
    const usfq::research::MarkOut mo =
        usfq::research::mark_out(sink.fills(), sink.mids(), horizon, fee_raw);
    const std::span<const std::int64_t> series{mo.realized.data(), mo.realized.size()};
    const auto sharpe = usfq::research::sharpe_milli(series);
    const std::int64_t wr = usfq::research::win_rate_bps(series);
    const std::int64_t pf = usfq::research::profit_factor_milli(series);
    const auto ci = usfq::research::bootstrap_mean_ci(series, 2000, 0x9e3779b9ULL, 250,
                                                      9750);
    const bool sig = usfq::research::sign_test_family_wise_significant(
        mo.wins, mo.losses, num_trials, usfq::research::kDefaultFamilyAlphaPpm);
    if (sig) ++significant_count;
    std::printf(
        "%s{\"horizon_updates\":%u,\"marked_fills\":%zu,\"win_rate_bps\":%lld,"
        "\"sharpe_milli\":%lld,\"profit_factor_milli\":%lld,\"mean_ci_raw\":[%lld,%lld],"
        "\"family_wise_significant\":%s}",
        first ? "" : ",", horizon, mo.realized.size(), static_cast<long long>(wr),
        static_cast<long long>(sharpe.valid ? sharpe.milli : 0),
        static_cast<long long>(pf), static_cast<long long>(ci.lo),
        static_cast<long long>(ci.hi), sig ? "true" : "false");
    first = false;
  }
  std::printf(
      "],\"significant_after_correction\":%u,\"verdict\":\"%s\"}\n", significant_count,
      significant_count == 0
          ? "NO-TRADE (passive spread capture does not survive adverse selection)"
          : "candidate(s) survived — investigate, do not trust yet");
  return 0;
}
