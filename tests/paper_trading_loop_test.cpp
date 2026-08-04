// SPDX-License-Identifier: MIT
// Known-answer test for the continuous-loop orchestration (engine/paper_trading_loop.hpp):
// a full ENTER->EXIT round trip through the loop, and each kill switch tripping mid-run, all
// driven by synthetic quotes with a dry-run fill function — the daemon's lifecycle, offline.
#include <cstdio>

#include "test_support.hpp"
#include "usfq/book/mbo_book.hpp"
#include "usfq/core/types.hpp"
#include "usfq/engine/live_spread_loop.hpp"
#include "usfq/engine/paper_session.hpp"
#include "usfq/engine/paper_trading_loop.hpp"

namespace {

using usfq::Price;
using usfq::Qty;

constexpr Price kTick = 250'000'000;
constexpr usfq::Nanos kNow = 1'000'000'000;

usfq::book::Bbo mk(Price bid, Price ask) {
  usfq::book::Bbo b;
  b.bid = usfq::book::Level{bid, 5, 1};
  b.ask = usfq::book::Level{ask, 5, 1};
  return b;
}

usfq::engine::LiveSpreadEvaluator make_eval(Qty qty, Qty max_order_qty) {
  usfq::strategy::CalendarSpreadConfig s;
  s.near_instrument = 0; s.far_instrument = 1;
  s.fair_spread = 0; s.entry_threshold = 5'000'000'000; s.exit_threshold = 1'000'000'000;
  s.order_qty = qty;
  usfq::exec::RiskConfig r;
  for (std::size_t i : {std::size_t{0}, std::size_t{1}})
    r.instruments[i] = usfq::exec::InstrumentRiskLimits{kTick, max_order_qty, 5, 50};
  return usfq::engine::LiveSpreadEvaluator(s, r);
}

}  // namespace

int main() {
  using usfq::test::check;
  using usfq::engine::HaltReason;
  using usfq::engine::PaperSession;
  using usfq::engine::PaperTradingLoop;
  using usfq::engine::SessionLimits;
  using usfq::engine::assumed_fill;
  auto fill = [](const usfq::exec::OrderRequest& leg) { return assumed_fill(leg); };
  std::printf("paper_trading_loop tests\n");

  // Books: rich far (enter), then spread back near fair (exit).
  const auto near1 = mk(5'000'000'000'000, 5'000'250'000'000);  // mid 5000.125
  const auto far_rich = mk(5'010'000'000'000, 5'010'250'000'000);  // mid 5010.125 (dev 10)
  const auto far_fair = mk(5'000'000'000'000, 5'000'250'000'000);  // mid 5000.125 (dev 0)

  // 1) Full ENTER -> EXIT round trip through the loop.
  {
    PaperTradingLoop loop(make_eval(1, 1), PaperSession(0, 1, 0, SessionLimits{}));
    const auto enter = loop.on_quotes(near1, far_rich, kNow, fill);
    check(enter.decision.has_intent && !enter.decision.intent.is_exit && enter.executed,
          "tick 1: ENTER executes");
    check(loop.session().position(0) == 1 && loop.session().position(1) == -1,
          "after ENTER: long near, short far");
    const auto exit = loop.on_quotes(near1, far_fair, kNow, fill);
    check(exit.decision.has_intent && exit.decision.intent.is_exit && exit.executed,
          "tick 2: EXIT executes");
    check(loop.session().flat() && loop.session().intents() == 2 && loop.session().fills() == 4,
          "after EXIT: flat, 2 intents, 4 fills");
    // near: -5000.25 + 5000.00 = -0.25 ; far: +5010.00 - 5000.25 = +9.75 ; net +9.50 points.
    check(loop.session().marked_pnl(usfq::kNullPrice, usfq::kNullPrice) == 9'500'000'000,
          "round-trip realized P&L = +9.50 points (accounting through the loop)");
  }

  // 2) Max-intents: enter fills, but the exit intent trips the cap and does NOT execute.
  {
    SessionLimits l; l.max_intents = 2;
    PaperTradingLoop loop(make_eval(1, 1), PaperSession(0, 1, 0, l));
    static_cast<void>(loop.on_quotes(near1, far_rich, kNow, fill));   // ENTER (intent 1)
    const auto blocked = loop.on_quotes(near1, far_fair, kNow, fill); // intent 2 -> halt
    check(blocked.halted && loop.session().halt_reason() == HaltReason::MaxIntents,
          "the 2nd intent trips MaxIntents");
    check(!blocked.executed && loop.session().position(0) == 1,
          "the capped intent does not execute; the position is left for flatten-on-exit");
  }

  // 3) Daily-loss: a mark past the cap halts before the next decision.
  {
    SessionLimits l; l.max_daily_loss_raw = 500'000'000;  // 0.50 point
    PaperTradingLoop loop(make_eval(1, 1), PaperSession(0, 1, 0, l));
    static_cast<void>(loop.on_quotes(near1, far_rich, kNow, fill));  // ENTER long near/short far
    const auto adverse = mk(5'010'750'000'000, 5'011'250'000'000);   // far mid 5011 (spread widens)
    const auto out = loop.on_quotes(near1, adverse, kNow, fill);
    check(out.halted && loop.session().halt_reason() == HaltReason::DailyLoss,
          "a marked loss past the cap halts (DailyLoss)");
    check(!out.decision.has_intent, "no decision is taken once halted");
  }

  // 4) A risk-rejected leg (qty above the cap) blocks execution.
  {
    PaperTradingLoop loop(make_eval(2, 1), PaperSession(0, 1, 0, SessionLimits{}));
    const auto out = loop.on_quotes(near1, far_rich, kNow, fill);
    check(out.decision.has_intent && !out.decision.both_allowed() && !out.executed,
          "an over-cap intent is produced but not executed");
    check(loop.session().flat() && loop.session().fills() == 0,
          "no fills when a leg is rejected");
  }

  // 5) assumed_fill helper.
  {
    usfq::exec::OrderRequest o;
    o.qty = 3; o.limit_price = 5'000'250'000'000;
    const auto f = assumed_fill(o);
    check(f.has_value() && f->first == 3 && f->second == 5'000'250'000'000,
          "assumed_fill returns {qty, limit_price}");
  }

  return usfq::test::finish();
}
