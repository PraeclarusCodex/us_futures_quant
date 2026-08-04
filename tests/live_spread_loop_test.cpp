// SPDX-License-Identifier: MIT
// Known-answer test for the live-feed decision core (engine/live_spread_loop.hpp): the same
// strategy + risk-gate logic usfq_ib_feed runs against a broker, driven here by synthetic
// top-of-book quotes so it is deterministic and offline.
#include <cstdio>

#include "test_support.hpp"
#include "usfq/book/mbo_book.hpp"
#include "usfq/core/types.hpp"
#include "usfq/engine/live_spread_loop.hpp"
#include "usfq/exec/risk_gateway.hpp"
#include "usfq/strategy/calendar_spread.hpp"

namespace {

using usfq::Nanos;
using usfq::Price;
using usfq::Qty;
using usfq::Side;

constexpr Price kTick = 250'000'000;         // ES 0.25 in 1e-9 raw
constexpr Nanos kNow = 1'000'000'000;        // positive, so freshness passes

usfq::book::Bbo make_bbo(Price bid_px, Qty bid_qty, Price ask_px, Qty ask_qty) {
  usfq::book::Bbo bbo;
  bbo.bid = usfq::book::Level{bid_px, bid_qty, 1};
  bbo.ask = usfq::book::Level{ask_px, ask_qty, 1};
  return bbo;
}

usfq::exec::RiskConfig risk_cfg(Qty max_order_qty) {
  usfq::exec::RiskConfig cfg;
  for (std::size_t i : {std::size_t{0}, std::size_t{1}}) {
    cfg.instruments[i] = usfq::exec::InstrumentRiskLimits{kTick, max_order_qty, 5, 1000};
  }
  return cfg;
}

usfq::strategy::CalendarSpreadConfig strat_cfg(Qty qty) {
  usfq::strategy::CalendarSpreadConfig cfg;
  cfg.near_instrument = 0;
  cfg.far_instrument = 1;
  cfg.fair_spread = 0;
  cfg.entry_threshold = 0;
  cfg.exit_threshold = 0;
  cfg.order_qty = qty;
  return cfg;
}

}  // namespace

int main() {
  using usfq::test::check;
  std::printf("live_spread_loop tests\n");

  // 1) ENTER: far mid richer than near mid by 10.0 -> buy near, sell far; both risk-approved.
  {
    usfq::engine::LiveSpreadEvaluator eval(strat_cfg(1), risk_cfg(1));
    const auto near_bbo = make_bbo(5'000'000'000'000, 3, 5'000'250'000'000, 4);  // mid 5000.125
    const auto far_bbo = make_bbo(5'010'000'000'000, 2, 5'010'250'000'000, 5);   // mid 5010.125
    const auto d = eval.evaluate(near_bbo, far_bbo, 0, 0, kNow);
    check(d.has_intent && !d.intent.is_exit, "rich far, flat -> an ENTER intent");
    check(d.intent.first.side == Side::Bid && d.intent.first.instrument_id == 0,
          "leg1 buys the near contract");
    check(d.intent.first.limit_price == 5'000'250'000'000,
          "leg1 buys at the near ask (marketable)");
    check(d.intent.second.side == Side::Ask && d.intent.second.instrument_id == 1,
          "leg2 sells the far contract");
    check(d.intent.second.limit_price == 5'010'000'000'000,
          "leg2 sells at the far bid (marketable)");
    check(d.both_allowed(), "both legs clear the risk gate");
  }

  // 2) No intent when a book is one-sided (missing ask).
  {
    usfq::engine::LiveSpreadEvaluator eval(strat_cfg(1), risk_cfg(1));
    usfq::book::Bbo one_sided;
    one_sided.bid = usfq::book::Level{5'000'000'000'000, 3, 1};  // no ask
    const auto far_bbo = make_bbo(5'010'000'000'000, 2, 5'010'250'000'000, 5);
    const auto d = eval.evaluate(one_sided, far_bbo, 0, 0, kNow);
    check(!d.has_intent && !d.both_allowed(), "a one-sided book produces no intent");
  }

  // 3) EXIT: holding the entered spread (long near, short far) with the spread back at fair.
  {
    usfq::engine::LiveSpreadEvaluator eval(strat_cfg(1), risk_cfg(1));
    const auto near_bbo = make_bbo(5'000'000'000'000, 3, 5'000'500'000'000, 4);  // mid 5000.25
    const auto far_bbo = make_bbo(5'000'000'000'000, 2, 5'000'500'000'000, 5);   // mid 5000.25
    const auto d = eval.evaluate(near_bbo, far_bbo, /*near*/ 1, /*far*/ -1, kNow);
    check(d.has_intent && d.intent.is_exit, "flat spread while holding -> an EXIT intent");
    check(d.intent.first.side == Side::Ask && d.intent.first.instrument_id == 0,
          "exit sells the long near leg");
    check(d.both_allowed(), "both exit legs clear the risk gate");
  }

  // 4) Risk gate rejects: strategy order_qty 2 above the instrument max_order_qty 1.
  {
    usfq::engine::LiveSpreadEvaluator eval(strat_cfg(2), risk_cfg(1));
    const auto near_bbo = make_bbo(5'000'000'000'000, 3, 5'000'250'000'000, 4);
    const auto far_bbo = make_bbo(5'010'000'000'000, 2, 5'010'250'000'000, 5);
    const auto d = eval.evaluate(near_bbo, far_bbo, 0, 0, kNow);
    check(d.has_intent, "an intent is still produced");
    check(!d.leg1_allowed && d.leg1_reason == usfq::exec::RiskReject::MaxOrderQty,
          "leg1 is rejected for exceeding max order qty");
    check(!d.both_allowed(), "both_allowed is false when a leg is rejected");
  }

  // 5) position_delta: a buy adds, a sell subtracts.
  {
    usfq::exec::OrderRequest buy;
    buy.side = Side::Bid; buy.qty = 3;
    usfq::exec::OrderRequest sell;
    sell.side = Side::Ask; sell.qty = 2;
    check(usfq::engine::position_delta(buy) == 3, "buy leg -> +qty");
    check(usfq::engine::position_delta(sell) == -2, "sell leg -> -qty");
  }

  return usfq::test::finish();
}
