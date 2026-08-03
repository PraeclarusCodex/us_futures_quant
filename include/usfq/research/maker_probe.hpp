// SPDX-License-Identifier: MIT
// A symmetric two-sided passive quoter and its mark-out accounting — the testable core
// of the maker edge probe (apps/usfq_maker). Kept in a header so the requote/chase/fill
// logic is known-answer tested (tests/maker_probe_test.cpp) rather than living only in a
// thin app driver, matching the rest of the engine.
//
// WHAT / NE: On every MBO event the quoter advances the fixed-capacity book, forwards
// the event to each resting quote's queue-position model (exec::MakerOrder →
// exec::PassiveQueue, validated against the GLBX MDP 3.0 stream), records any fill, and
// — on each ready book update — samples the mid and (re)quotes the touch on both sides,
// chasing when the touch has moved. A bid fill opens a long, an ask fill a short; both
// are market-neutral by symmetry. `mark_out` then values each fill against the mid H
// samples later, net of a round-trip fee, so a Bonferroni sign-test gate can ask whether
// passive spread capture survives adverse selection. See apps/usfq_maker/main.cpp.
//
// @why  Integer-only, allocation-free on the hot path (the fill/mid vectors grow only
//       on ready samples and fills). Asserts no edge; measures adverse selection.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "usfq/book/mbo_book.hpp"
#include "usfq/core/types.hpp"
#include "usfq/exec/maker_fill.hpp"
#include "usfq/md/ifeed.hpp"
#include "usfq/md/market_event.hpp"

namespace usfq::research {

//! One realized passive fill awaiting mark-out: entry price, signed direction (+1 long
//! for a bid fill, −1 short for an ask fill), and the mid-sample index at which it filled.
struct PendingFill {
  Price fill_price{};
  std::int64_t direction{};
  std::size_t mid_index{};
};

// Symmetric two-sided passive quoter over ONE instrument's normalized MBO stream.
// `MaxAhead` bounds the resting orders MakerOrder can seed from the touch (a post is
// refused, and counted, if the level is deeper than this — never silently mis-filled).
template <std::size_t MaxAhead = 8192>
class MakerQuoter final : public md::IEventSink {
 public:
  explicit MakerQuoter(InstrumentId instrument) noexcept : instrument_{instrument} {}

  [[nodiscard]] bool on_event(const md::MboEvent& event) noexcept override {
    static_cast<void>(book_.apply(event));

    // Advance each resting quote's queue position and harvest fills first, so a fill and
    // the same-event book update are both attributed to the mid sampled just before.
    harvest(bid_quote_, +1, event);
    harvest(ask_quote_, -1, event);

    if (!event.is_last() || !book_.ready()) return true;
    const book::Bbo bbo = book_.bbo();
    const Price mid = bbo.mid();
    if (mid == kNullPrice || bbo.crossed()) return true;
    mids_.push_back(mid);

    requote(bid_quote_, Side::Bid, bbo.bid.price);
    requote(ask_quote_, Side::Ask, bbo.ask.price);
    return true;
  }

  [[nodiscard]] const std::vector<PendingFill>& fills() const noexcept {
    return fills_;
  }
  [[nodiscard]] const std::vector<Price>& mids() const noexcept { return mids_; }
  [[nodiscard]] std::uint64_t quotes_posted() const noexcept { return quotes_posted_; }
  [[nodiscard]] std::uint64_t quotes_skipped() const noexcept {
    return quotes_skipped_;
  }

 private:
  void harvest(exec::MakerOrder<MaxAhead>& quote, std::int64_t direction,
               const md::MboEvent& event) noexcept {
    if (!quote.resting()) return;
    const Qty filled = quote.observe(event);
    if (filled <= 0) return;
    const std::size_t index = mids_.empty() ? 0 : mids_.size() - 1;
    fills_.push_back(PendingFill{quote.price(), direction, index});
    quote.cancel();  // flat again; requote on the next ready update.
  }

  void requote(exec::MakerOrder<MaxAhead>& quote, Side side, Price touch) noexcept {
    if (touch == kNullPrice) return;
    if (quote.resting() && quote.price() == touch) return;  // already at the touch
    if (quote.resting()) quote.cancel();                    // chase: touch has moved
    const auto result =
        quote.post(next_client_order_id_++, instrument_, side, touch, 1, book_);
    if (result == exec::MakerOrder<MaxAhead>::PostResult::Posted) {
      ++quotes_posted_;
    } else {
      ++quotes_skipped_;
    }
  }

  book::MboBook<8192, 2048> book_{};
  exec::MakerOrder<MaxAhead> bid_quote_{};
  exec::MakerOrder<MaxAhead> ask_quote_{};
  std::vector<Price> mids_{};
  std::vector<PendingFill> fills_{};
  InstrumentId instrument_{};
  std::uint64_t next_client_order_id_{1};
  std::uint64_t quotes_posted_{};
  std::uint64_t quotes_skipped_{};
};

//! The realized return series for one mark-out horizon, with sign-test tallies.
struct MarkOut {
  std::vector<std::int64_t> realized{};
  std::uint64_t wins{};
  std::uint64_t losses{};
};

// Value each fill against the mid `horizon` samples after it filled, net of `fee_raw`:
// signed (mid[t+H] − entry) − fee. Fills without H further samples are dropped.
[[nodiscard]] inline MarkOut mark_out(const std::vector<PendingFill>& fills,
                                      const std::vector<Price>& mids,
                                      std::uint32_t horizon,
                                      std::int64_t fee_raw) noexcept {
  MarkOut out;
  out.realized.reserve(fills.size());
  for (const PendingFill& fill : fills) {
    const std::size_t exit_index = fill.mid_index + horizon;
    if (exit_index >= mids.size()) continue;
    const std::int64_t move =
        static_cast<std::int64_t>(mids[exit_index]) - fill.fill_price;
    const std::int64_t pnl = fill.direction * move - fee_raw;
    out.realized.push_back(pnl);
    if (pnl > 0) ++out.wins; else if (pnl < 0) ++out.losses;
  }
  return out;
}

}  // namespace usfq::research
