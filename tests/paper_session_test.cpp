// SPDX-License-Identifier: MIT
// Known-answer test for the continuous-session core (engine/paper_session.hpp): position &
// cash accounting, the unattended kill switches (daily-loss, max-intents, max-position), and
// the reduce-only flatten order. All integer-only, no broker needed.
#include <cstdio>

#include "test_support.hpp"
#include "usfq/book/mbo_book.hpp"
#include "usfq/core/types.hpp"
#include "usfq/engine/paper_session.hpp"

namespace {

using usfq::Price;
using usfq::Qty;
using usfq::Side;

constexpr Price P(long long units_milli) {  // price in 1e-9 raw from thousandths of a point
  return static_cast<Price>(units_milli) * 1'000'000;
}

usfq::book::Bbo bbo(Price bid, Price ask) {
  usfq::book::Bbo b;
  b.bid = usfq::book::Level{bid, 5, 1};
  b.ask = usfq::book::Level{ask, 5, 1};
  return b;
}

usfq::engine::SessionLimits loose() {
  usfq::engine::SessionLimits l;  // defaults never trip
  return l;
}

}  // namespace

int main() {
  using usfq::test::check;
  using usfq::engine::HaltReason;
  using usfq::engine::PaperSession;
  using usfq::engine::SessionLimits;
  std::printf("paper_session tests\n");

  const Price p5000 = P(5'000'000), p5001 = P(5'001'000), p4999 = P(4'999'000);

  // 1) Accounting: buy 1 near @5000, mark @5001 -> +1.00 marked; then sell @5001 -> flat +1.00.
  {
    PaperSession s(0, 1, /*commission*/ 0, loose());
    s.record_fill(0, Side::Bid, 1, p5000);
    check(s.position(0) == 1 && !s.flat(), "buy 1 -> long 1 near");
    check(s.marked_pnl(p5001, usfq::kNullPrice) == P(1'000),
          "marked P&L = (mark - entry) * 1 = +1.00 point");
    s.record_fill(0, Side::Ask, 1, p5001);
    check(s.flat() && s.fills() == 2, "sell 1 -> flat after two fills");
    check(s.marked_pnl(usfq::kNullPrice, usfq::kNullPrice) == P(1'000),
          "realized P&L locked at +1.00 point when flat");
  }

  // 2) Commission reduces marked P&L.
  {
    PaperSession s(0, 1, /*commission raw*/ P(2'000), loose());  // $2.00-equivalent/contract
    s.record_fill(0, Side::Bid, 1, p5000);
    check(s.marked_pnl(p5000, usfq::kNullPrice) == -P(2'000),
          "flat-price mark nets to -commission");
  }

  // 3) Max-intents kill switch.
  {
    SessionLimits l = loose();
    l.max_intents = 2;
    PaperSession s(0, 1, 0, l);
    s.register_intent();
    check(!s.halted(), "one intent under the cap does not halt");
    s.register_intent();
    check(s.halted() && s.halt_reason() == HaltReason::MaxIntents,
          "reaching the intent cap halts (MaxIntents)");
  }

  // 4) Max-position kill switch.
  {
    SessionLimits l = loose();
    l.max_abs_position = 1;
    PaperSession s(0, 1, 0, l);
    s.record_fill(0, Side::Bid, 1, p5000);
    check(!s.halted(), "position at the cap does not halt");
    s.record_fill(0, Side::Bid, 1, p5000);
    check(s.halted() && s.halt_reason() == HaltReason::MaxPosition,
          "exceeding the position cap halts (MaxPosition)");
  }

  // 5) Daily-loss kill switch.
  {
    SessionLimits l = loose();
    l.max_daily_loss_raw = P(500);  // halt if net marked P&L <= -0.50 point
    PaperSession s(0, 1, 0, l);
    s.record_fill(0, Side::Bid, 1, p5000);
    s.mark(p4999, usfq::kNullPrice);  // -1.00 point marked
    check(s.halted() && s.halt_reason() == HaltReason::DailyLoss,
          "a marked loss past the cap halts (DailyLoss)");
  }

  // 6) flatten_order: reduce-only, correct side/price/qty.
  {
    const auto market = bbo(p5000, p5001);
    const auto long_flat = usfq::engine::flatten_order(0, 2, market, 99, 1000);
    check(long_flat.has_value() && long_flat->side == Side::Ask &&
              long_flat->qty == 2 && long_flat->limit_price == p5000 &&
              long_flat->instrument_id == 0,
          "flatten a long -> sell qty at the bid");
    const auto short_flat = usfq::engine::flatten_order(1, -3, market, 100, 1000);
    check(short_flat.has_value() && short_flat->side == Side::Bid &&
              short_flat->qty == 3 && short_flat->limit_price == p5001,
          "flatten a short -> buy qty at the ask");
    check(!usfq::engine::flatten_order(0, 0, market, 101, 1000).has_value(),
          "flat position -> no flatten order");
    usfq::book::Bbo no_bid;
    no_bid.ask = usfq::book::Level{p5001, 5, 1};  // bid absent
    check(!usfq::engine::flatten_order(0, 2, no_bid, 102, 1000).has_value(),
          "no bid to sell into -> no flatten order (fail-closed)");
  }

  // 7) reconcile: adopt broker truth, re-based to the current mark; a match preserves P&L.
  {
    // Fresh session adopts a broker long 2 near @ mark 5000 -> position 2, 0 unrealized.
    PaperSession s(0, 1, 0, loose());
    const auto r = s.reconcile(2, 0, p5000, usfq::kNullPrice);
    check(r.corrected() && s.position(0) == 2 && s.position(1) == 0,
          "reconcile adopts the broker position");
    check(s.marked_pnl(p5000, usfq::kNullPrice) == 0,
          "adopted position is marked at the current market (0 unrealized)");
    check(s.marked_pnl(p5001, usfq::kNullPrice) == P(2'000),
          "P&L then tracks moves from the adoption mark (+1.00 * 2)");
  }
  {
    // A clean match changes nothing and preserves realized P&L.
    PaperSession s(0, 1, 0, loose());
    s.record_fill(0, Side::Bid, 1, p5000);
    s.record_fill(0, Side::Ask, 1, p5001);  // flat, +1.00 realized
    const auto r = s.reconcile(0, 0, p5000, p5000);
    check(!r.corrected() && s.marked_pnl(p5000, p5000) == P(1'000),
          "a matching reconcile preserves realized P&L");
  }
  {
    // Adopting an over-cap position trips the position kill switch.
    SessionLimits l = loose();
    l.max_abs_position = 1;
    PaperSession s(0, 1, 0, l);
    static_cast<void>(s.reconcile(3, 0, p5000, usfq::kNullPrice));
    check(s.halted() && s.halt_reason() == HaltReason::MaxPosition,
          "adopting an over-cap broker position halts (MaxPosition)");
  }

  return usfq::test::finish();
}
