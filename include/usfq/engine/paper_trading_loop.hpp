// SPDX-License-Identifier: MIT
// One tick of the continuous paper loop: mark P&L, evaluate the strategy against the live
// book, gate each leg, and (if both clear) execute the legs through a caller-supplied fill
// function and record them in the session. Pure orchestration (no I/O) so the daemon's full
// enter→hold→exit→flatten lifecycle and its kill switches are deterministically testable —
// the daemon (apps/usfq_ib_daemon) just supplies the transport-backed fill function.
//
// @why  The decision core and the session accounting were each unit-tested, but the sequencing
//       that wires them into a continuously-cycling, self-stopping loop was verified only by a
//       manual live run. This makes that sequencing known-answer tested too.
#pragma once

#include <optional>
#include <utility>

#include "usfq/book/mbo_book.hpp"
#include "usfq/core/types.hpp"
#include "usfq/engine/live_spread_loop.hpp"
#include "usfq/engine/paper_session.hpp"
#include "usfq/exec/order.hpp"

namespace usfq::engine {

//! What happened on one tick, for the caller to log/act on.
struct TickOutcome {
  SpreadDecision decision{};   // has_intent, the intent, and per-leg risk reasons
  bool executed{false};        // both legs cleared risk AND both got a fill applied
  bool halted{false};          // the session is halted as of this tick
};

//! Drives LiveSpreadEvaluator + PaperSession over a stream of live BBOs. The fill function
//! abstracts execution: dry-run returns {qty, limit_price}; armed routes to the broker and
//! returns the real fill (or nullopt if a leg did not fill).
class PaperTradingLoop {
 public:
  PaperTradingLoop(LiveSpreadEvaluator evaluator, PaperSession session,
                   InstrumentId near_instrument = 0,
                   InstrumentId far_instrument = 1) noexcept
      : evaluator_(evaluator), session_(session),
        near_(near_instrument), far_(far_instrument) {}

  // One tick with a ready, two-sided book on both legs. `fill(leg) -> optional<{qty, price}>`
  // (nullopt = the leg did not fill). Marking always runs (so the daily-loss switch keeps
  // working even while halted); decisions stop once halted.
  template <typename FillFn>
  TickOutcome on_quotes(const book::Bbo& near_bbo, const book::Bbo& far_bbo, Nanos now,
                        FillFn&& fill) {
    TickOutcome outcome;
    session_.mark(near_bbo.mid(), far_bbo.mid());
    if (session_.halted()) {
      outcome.halted = true;
      return outcome;
    }
    outcome.decision = evaluator_.evaluate(near_bbo, far_bbo, session_.position(near_),
                                           session_.position(far_), now);
    if (!outcome.decision.has_intent) return outcome;
    session_.register_intent();
    if (outcome.decision.both_allowed() && !session_.halted()) {
      const bool first = apply_leg(outcome.decision.intent.first, fill);
      const bool second = apply_leg(outcome.decision.intent.second, fill);
      outcome.executed = first && second;
    }
    outcome.halted = session_.halted();
    return outcome;
  }

  [[nodiscard]] PaperSession& session() noexcept { return session_; }
  [[nodiscard]] const PaperSession& session() const noexcept { return session_; }

 private:
  template <typename FillFn>
  bool apply_leg(const exec::OrderRequest& leg, FillFn&& fill) {
    const std::optional<std::pair<Qty, Price>> filled = fill(leg);
    if (!filled.has_value()) return false;
    session_.record_fill(leg.instrument_id, leg.side, filled->first, filled->second);
    return true;
  }

  LiveSpreadEvaluator evaluator_;
  PaperSession session_;
  InstrumentId near_;
  InstrumentId far_;
};

//! The dry-run fill: assume each leg fills in full at its (marketable) limit price.
[[nodiscard]] inline std::optional<std::pair<Qty, Price>> assumed_fill(
    const exec::OrderRequest& leg) noexcept {
  return std::make_pair(leg.qty, leg.limit_price);
}

}  // namespace usfq::engine
