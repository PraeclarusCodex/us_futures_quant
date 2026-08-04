// SPDX-License-Identifier: MIT
// The decision core of the live spread feed: one strategy tick against a top-of-book, plus
// the pre-trade risk gate on each intent leg. Pure (no I/O), so the logic that runs live in
// usfq_ib_feed is unit-tested with synthetic quotes rather than only manually against a
// broker. The caller owns the market data (builds the BBOs), the positions, and the fills;
// this owns the strategy + risk gateway and returns what to do.
//
// @why  The live feed driver's decision path had no automated coverage — it was verified
//       only by hand against IB Gateway. Extracting it here gives it known-answer tests and
//       makes the same logic reusable (a replay harness, a different transport, etc.).
#pragma once

#include <optional>

#include "usfq/book/mbo_book.hpp"
#include "usfq/exec/order.hpp"
#include "usfq/exec/risk_gateway.hpp"
#include "usfq/strategy/calendar_spread.hpp"

namespace usfq::engine {

//! The outcome of evaluating one tick: the strategy's intent (if any) and whether each leg
//! cleared the real pre-trade risk gateway. `both_allowed()` is the go/no-go for routing.
struct SpreadDecision {
  bool has_intent{false};
  strategy::SpreadIntent intent{};
  bool leg1_allowed{false};
  bool leg2_allowed{false};
  exec::RiskReject leg1_reason{exec::RiskReject::None};
  exec::RiskReject leg2_reason{exec::RiskReject::None};

  [[nodiscard]] bool both_allowed() const noexcept {
    return has_intent && leg1_allowed && leg2_allowed;
  }
};

//! Position change from an assumed or real fill of one leg: a buy adds, a sell subtracts.
[[nodiscard]] constexpr Qty position_delta(const exec::OrderRequest& leg) noexcept {
  return leg.side == Side::Bid ? leg.qty : (leg.side == Side::Ask ? -leg.qty : 0);
}

//! Runs the engine's real CalendarSpreadStrategy + RiskGateway on caller-supplied live BBOs.
//! Risk runs as a pre-trade CHECK here (authorize then release), because the caller tracks
//! positions and applies fills; the gateway's per-order limits (instrument, qty, freshness,
//! collar, market-ready, rate) are enforced for real on every leg.
class LiveSpreadEvaluator {
 public:
  LiveSpreadEvaluator(strategy::CalendarSpreadConfig strategy_config,
                      exec::RiskConfig risk_config) noexcept
      : strategy_(strategy_config), risk_(risk_config),
        near_(strategy_config.near_instrument) {}

  // Evaluate one tick. `now` is used as both the decision time and the market timestamp, so
  // it must be > 0 and monotonic (freshness passes when the quote was just observed).
  [[nodiscard]] SpreadDecision evaluate(const book::Bbo& near_bbo, const book::Bbo& far_bbo,
                                        Qty position_near, Qty position_far,
                                        Nanos now) noexcept {
    SpreadDecision decision;
    const std::optional<strategy::SpreadIntent> intent =
        strategy_.evaluate(near_bbo, far_bbo, position_near, position_far, now);
    if (!intent.has_value()) return decision;
    decision.has_intent = true;
    decision.intent = *intent;

    const book::Bbo& market1 =
        intent->first.instrument_id == near_ ? near_bbo : far_bbo;
    const book::Bbo& market2 =
        intent->second.instrument_id == near_ ? near_bbo : far_bbo;
    gate(intent->first, market1, now, decision.leg1_allowed, decision.leg1_reason);
    gate(intent->second, market2, now, decision.leg2_allowed, decision.leg2_reason);
    return decision;
  }

  [[nodiscard]] const exec::RiskGateway& risk() const noexcept { return risk_; }

 private:
  void gate(const exec::OrderRequest& order, const book::Bbo& market, Nanos now,
            bool& allowed, exec::RiskReject& reason) noexcept {
    exec::RiskGateway::Authorization authorization =
        risk_.authorize(order, market, now, now);
    allowed = authorization.allowed();
    reason = authorization.reason();
    if (allowed) risk_.release(authorization);
  }

  strategy::CalendarSpreadStrategy strategy_;
  exec::RiskGateway risk_;
  InstrumentId near_;  // leg market = near_bbo when the leg's instrument is the near leg
};

}  // namespace usfq::engine
