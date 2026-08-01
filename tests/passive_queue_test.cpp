// SPDX-License-Identifier: MIT
#include <array>
#include <cstdio>

#include "test_support.hpp"
#include "usfq/exec/passive_queue.hpp"

namespace {

using usfq::OrderId;
using usfq::Price;
using usfq::Qty;
using usfq::Side;
using usfq::exec::PassiveQueue;
using usfq::exec::RestingOrder;
using usfq::md::Action;
using usfq::md::MboEvent;

MboEvent ev(Action action, Side side, Price price, Qty qty, OrderId id = 0) {
  return MboEvent{0, 0, price, id, qty, 0, 0, action, side, usfq::md::kNone, 0};
}

}  // namespace

int main() {
  using usfq::test::check;
  std::printf("PassiveQueue tests\n");

  // ------------------------------------------------------------------
  // Scenario A: the real GLBX MDP 3.0 execution shape — a Trade/Fill/Cancel triple
  // per resting order consumed. Trades while orders rest ahead must NOT fill us;
  // the removing Cancel advances us; only once nothing rests ahead does a Trade fill.
  {
    PassiveQueue<16> q;
    const std::array<RestingOrder, 2> ahead{{{1, 3}, {2, 1}}};
    check(q.place(Side::Ask, 100, 2, ahead) == PassiveQueue<16>::Placement::Placed,
          "A: place ask@100 qty2 behind 4 contracts");
    check(q.queue_ahead() == 4 && q.remaining() == 2, "A: seeds queue-ahead=4");

    check(q.observe(ev(Action::Trade, Side::Bid, 100, 3, 999)) == 0,
          "A: trade while ahead>0 does not fill us");
    check(q.queue_ahead() == 4, "A: trade alone does not advance the queue");
    check(q.observe(ev(Action::Fill, Side::Ask, 100, 3, 1)) == 0,
          "A: fill notification is ignored");
    check(q.observe(ev(Action::Cancel, Side::Ask, 100, 3, 1)) == 0,
          "A: removing cancel of order 1 fills nothing");
    check(q.queue_ahead() == 1, "A: cancel advances queue-ahead to 1");

    check(q.observe(ev(Action::Trade, Side::Bid, 100, 1, 998)) == 0,
          "A: trade consuming last ahead order does not fill us");
    check(q.observe(ev(Action::Cancel, Side::Ask, 100, 1, 2)) == 0,
          "A: cancel of order 2 empties the queue ahead");
    check(q.queue_ahead() == 0 && q.ahead_orders() == 0, "A: nothing rests ahead");

    check(q.observe(ev(Action::Trade, Side::Bid, 100, 5, 997)) == 2,
          "A: next trade fills our full 2 lots");
    check(!q.resting() && q.filled() == 2 && q.remaining() == 0, "A: fully filled");
    check(q.observe(ev(Action::Trade, Side::Bid, 100, 5, 996)) == 0,
          "A: filled order ignores further trades");
  }

  // ------------------------------------------------------------------
  // Scenario B: voluntary cancels advance the queue; a large order fills across
  // several partial trade prints; over-cancel clamps instead of underflowing.
  {
    PassiveQueue<16> q;
    const std::array<RestingOrder, 2> ahead{{{10, 4}, {11, 6}}};
    q.place(Side::Ask, 200, 5, ahead);
    check(q.queue_ahead() == 10, "B: queue-ahead seeds to 10");
    check(q.observe(ev(Action::Cancel, Side::Ask, 200, 4, 10)) == 0, "B: cancel id10");
    check(q.queue_ahead() == 6, "B: advances to 6");
    check(q.observe(ev(Action::Cancel, Side::Ask, 200, 2, 11)) == 0, "B: partial id11");
    check(q.queue_ahead() == 4, "B: partial cancel advances to 4");
    check(q.observe(ev(Action::Cancel, Side::Ask, 200, 99, 11)) == 0,
          "B: over-cancel of id11 clamps");
    check(q.queue_ahead() == 0, "B: queue-ahead clamps to 0, not negative");

    check(q.observe(ev(Action::Trade, Side::Bid, 200, 3, 1)) == 3, "B: partial fill 3");
    check(q.remaining() == 2 && q.filled() == 3, "B: 2 lots remain");
    check(q.observe(ev(Action::Trade, Side::Bid, 200, 1, 2)) == 1, "B: partial fill 1");
    check(q.observe(ev(Action::Trade, Side::Bid, 200, 10, 3)) == 1,
          "B: final trade fills only our residual 1 lot");
    check(!q.resting() && q.filled() == 5, "B: fully filled at 5");
  }

  // ------------------------------------------------------------------
  // Scenario C: wrong price, wrong aggressor side, adds-behind, and unknown-order
  // cancels never fill or advance us.
  {
    PassiveQueue<16> q;
    const std::array<RestingOrder, 1> ahead{{{20, 2}}};
    q.place(Side::Ask, 300, 1, ahead);
    check(q.observe(ev(Action::Add, Side::Ask, 300, 5, 99)) == 0,
          "C: an add at our level joins behind us");
    check(q.queue_ahead() == 2, "C: add does not change queue-ahead");
    check(q.observe(ev(Action::Cancel, Side::Ask, 300, 1, 555)) == 0,
          "C: cancel of an unknown order is ignored");
    check(q.queue_ahead() == 2, "C: unknown cancel does not advance us");
    check(q.observe(ev(Action::Cancel, Side::Ask, 300, 2, 20)) == 0,
          "C: cancel empties the queue ahead");
    check(q.queue_ahead() == 0, "C: queue ahead now empty");
    check(q.observe(ev(Action::Trade, Side::Bid, 301, 5, 1)) == 0,
          "C: a trade at the wrong price does not fill us");
    check(q.observe(ev(Action::Trade, Side::Ask, 300, 5, 2)) == 0,
          "C: a same-side (non-aggressing) trade does not fill us");
    check(q.observe(ev(Action::Trade, Side::Bid, 300, 1, 3)) == 1,
          "C: the correct opposing trade at our price fills us");
    check(!q.resting(), "C: filled");
  }

  // ------------------------------------------------------------------
  // Scenario D: modify semantics — in-place shrink keeps priority (advances us by the
  // delta); a size increase forfeits priority (re-queues behind us); a price move
  // leaves our level. All three drop the order out of "ahead" appropriately.
  {
    PassiveQueue<16> q;
    const std::array<RestingOrder, 3> ahead{{{30, 5}, {31, 5}, {32, 5}}};
    q.place(Side::Ask, 400, 1, ahead);
    check(q.queue_ahead() == 15 && q.ahead_orders() == 3, "D: seeds 15 across 3 orders");
    check(q.observe(ev(Action::Modify, Side::Ask, 400, 2, 30)) == 0,
          "D: shrink id30 5->2");
    check(q.queue_ahead() == 12 && q.ahead_orders() == 3,
          "D: in-place shrink advances by the delta, keeps the order");
    check(q.observe(ev(Action::Modify, Side::Ask, 400, 9, 31)) == 0,
          "D: grow id31 5->9");
    check(q.queue_ahead() == 7 && q.ahead_orders() == 2,
          "D: size increase forfeits priority and leaves the queue ahead");
    check(q.observe(ev(Action::Modify, Side::Ask, 401, 5, 32)) == 0,
          "D: reprice id32 off our level");
    check(q.queue_ahead() == 2 && q.ahead_orders() == 1,
          "D: a price move leaves our level");
    check(q.observe(ev(Action::Cancel, Side::Ask, 400, 2, 30)) == 0,
          "D: cancel the last ahead order");
    check(q.queue_ahead() == 0, "D: last ahead order cancelled");
    check(q.observe(ev(Action::Trade, Side::Bid, 400, 1, 1)) == 1, "D: we fill");
  }

  // ------------------------------------------------------------------
  // Scenario E: placement validation and fixed-capacity behavior.
  {
    PassiveQueue<16> q;
    const std::array<RestingOrder, 1> none{{{1, 1}}};
    check(q.place(Side::Ask, 100, 0, none) == PassiveQueue<16>::Placement::InvalidOrder,
          "E: non-positive size is rejected");
    check(q.place(Side::None, 100, 1, none) ==
              PassiveQueue<16>::Placement::InvalidOrder,
          "E: a None side is rejected");
    check(q.place(Side::Ask, usfq::kNullPrice, 1, none) ==
              PassiveQueue<16>::Placement::InvalidOrder,
          "E: a null price is rejected");

    PassiveQueue<2> small;
    const std::array<RestingOrder, 3> three{{{1, 1}, {2, 1}, {3, 1}}};
    check(small.place(Side::Bid, 50, 1, three) ==
              PassiveQueue<2>::Placement::CapacityExceeded,
          "E: more ahead orders than capacity fails closed");
    check(small.remaining() == 0, "E: a failed placement leaves no resting order");
  }

  // ------------------------------------------------------------------
  // Scenario F: a resting BID fills on an opposing (seller) aggressor. Mirrors A on
  // the other side to confirm the aggressor-side logic is symmetric.
  {
    PassiveQueue<16> q;
    const std::array<RestingOrder, 1> ahead{{{40, 2}}};
    q.place(Side::Bid, 500, 3, ahead);
    check(q.observe(ev(Action::Trade, Side::Ask, 500, 2, 1)) == 0,
          "F: trade while ahead>0 does not fill the bid");
    check(q.observe(ev(Action::Cancel, Side::Bid, 500, 2, 40)) == 0,
          "F: cancel clears the queue ahead");
    check(q.queue_ahead() == 0, "F: queue ahead cleared");
    check(q.observe(ev(Action::Trade, Side::Ask, 500, 4, 2)) == 3,
          "F: a seller aggressor fills our full bid");
    check(!q.resting() && q.filled() == 3, "F: bid fully filled");
  }

  return usfq::test::finish();
}
