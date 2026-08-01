// SPDX-License-Identifier: MIT
// Offline microstructure edge test on licensed MBO. Replays a single instrument's MBO
// stream through the fixed-capacity book, accumulates best-level order-flow imbalance
// (OFI) into event-bars of S events, and tests the pre-registered hypothesis that the
// SIGN of a bar's OFI predicts the direction of the next K bars' mid move — a symmetric
// long/short (market-neutral) taker trade, charged a round-trip cost. A Bonferroni
// family-wise gate over every (S x K) candidate controls data-snooping.
//
// This is the microstructure counterpart to the bar-timing search in usfq_research: a
// genuinely different, theory-motivated hypothesis class on data already licensed (no
// new spend). It asserts no edge; it reports whether any candidate survives the gate.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include "usfq/book/mbo_book.hpp"
#include "usfq/md/dbn_replay_feed.hpp"
#include "usfq/research/multiple_testing.hpp"
#include "usfq/research/performance_metrics.hpp"
#include "usfq/strategy/ofi.hpp"

namespace {

using usfq::Price;

constexpr std::array<std::size_t, 3> kBarEvents{200, 1000, 5000};  // events per OFI bar
constexpr std::array<std::uint32_t, 2> kHorizons{1, 3};            // forward bars held
constexpr Price kRoundTripCost = 500'000'000;  // 0.5 pt (~2 ES ticks / ~$25) per trade

// Accumulates OFI event-bars for several bar sizes in a single replay pass. For each
// bar size it records, at every S-th ready event, the bar's mid price and the OFI that
// accrued over that bar.
class OfiBars final : public usfq::md::IEventSink {
 public:
  [[nodiscard]] bool on_event(const usfq::md::MboEvent& event) noexcept override {
    static_cast<void>(book_.apply(event));
    if (!event.is_last() || !book_.ready()) return true;
    const usfq::book::Bbo bbo = book_.bbo();
    static_cast<void>(ofi_.update(bbo));
    const std::int64_t cumulative = ofi_.cumulative();
    const Price mid = bbo.mid();
    if (mid == usfq::kNullPrice) return true;
    ++ready_events_;
    for (std::size_t s = 0; s < kBarEvents.size(); ++s) {
      if (++counter_[s] < kBarEvents[s]) continue;
      mids_[s].push_back(mid);
      ofi_bars_[s].push_back(cumulative - last_cumulative_[s]);
      last_cumulative_[s] = cumulative;
      counter_[s] = 0;
    }
    return true;
  }

  [[nodiscard]] std::uint64_t ready_events() const noexcept { return ready_events_; }
  [[nodiscard]] const std::vector<Price>& mids(std::size_t s) const noexcept {
    return mids_[s];
  }
  [[nodiscard]] const std::vector<std::int64_t>& ofi_bars(std::size_t s) const noexcept {
    return ofi_bars_[s];
  }

 private:
  usfq::book::MboBook<8192, 2048> book_{};
  usfq::strategy::OrderFlowImbalance ofi_{};
  std::array<std::vector<Price>, kBarEvents.size()> mids_{};
  std::array<std::vector<std::int64_t>, kBarEvents.size()> ofi_bars_{};
  std::array<std::int64_t, kBarEvents.size()> last_cumulative_{};
  std::array<std::size_t, kBarEvents.size()> counter_{};
  std::uint64_t ready_events_{};
};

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

  OfiBars sink;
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

  const std::uint32_t num_trials =
      static_cast<std::uint32_t>(kBarEvents.size() * kHorizons.size());
  std::printf(
      "{\"records\":%llu,\"ready_events\":%llu,\"round_trip_cost_raw\":%lld,"
      "\"family_trials\":%u,\"family_alpha_ppm\":%u,\"candidates\":[",
      static_cast<unsigned long long>(result.records),
      static_cast<unsigned long long>(sink.ready_events()),
      static_cast<long long>(kRoundTripCost), num_trials,
      usfq::research::kDefaultFamilyAlphaPpm);

  std::uint32_t significant_count = 0;
  bool first = true;
  for (std::size_t s = 0; s < kBarEvents.size(); ++s) {
    const std::vector<Price>& mid = sink.mids(s);
    const std::vector<std::int64_t>& ofi = sink.ofi_bars(s);
    for (std::uint32_t horizon : kHorizons) {
      // Symmetric long/short: trade in the direction of this bar's OFI, hold `horizon`
      // bars, realize the signed mid move less the round-trip cost.
      std::vector<std::int64_t> realized;
      std::uint64_t wins = 0, losses = 0;
      if (mid.size() > horizon) {
        realized.reserve(mid.size() - horizon);
        for (std::size_t i = 0; i + horizon < mid.size(); ++i) {
          const std::int64_t direction = ofi[i] > 0 ? 1 : (ofi[i] < 0 ? -1 : 0);
          if (direction == 0) continue;
          const std::int64_t move = mid[i + horizon] - mid[i];
          const std::int64_t pnl = direction * move - kRoundTripCost;
          realized.push_back(pnl);
          if (pnl > 0) ++wins; else if (pnl < 0) ++losses;
        }
      }
      const std::span<const std::int64_t> series{realized.data(), realized.size()};
      const auto sharpe = usfq::research::sharpe_milli(series);
      const std::int64_t wr = usfq::research::win_rate_bps(series);
      const std::int64_t pf = usfq::research::profit_factor_milli(series);
      const auto ci = usfq::research::bootstrap_mean_ci(series, 2000, 0x9e3779b9ULL,
                                                        250, 9750);
      const bool sig = usfq::research::sign_test_family_wise_significant(
          wins, losses, num_trials, usfq::research::kDefaultFamilyAlphaPpm);
      if (sig) ++significant_count;
      std::printf(
          "%s{\"bar_events\":%zu,\"horizon_bars\":%u,\"trades\":%zu,"
          "\"win_rate_bps\":%lld,\"sharpe_milli\":%lld,\"profit_factor_milli\":%lld,"
          "\"mean_ci_raw\":[%lld,%lld],\"family_wise_significant\":%s}",
          first ? "" : ",", kBarEvents[s], horizon, realized.size(),
          static_cast<long long>(wr),
          static_cast<long long>(sharpe.valid ? sharpe.milli : 0),
          static_cast<long long>(pf), static_cast<long long>(ci.lo),
          static_cast<long long>(ci.hi), sig ? "true" : "false");
      first = false;
    }
  }
  std::printf("],\"significant_after_correction\":%u,\"verdict\":\"%s\"}\n",
              significant_count,
              significant_count == 0 ? "NO-TRADE (no candidate survives the gate)"
                                     : "candidate(s) survived — investigate, do not trust yet");
  return 0;
}
