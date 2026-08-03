// SPDX-License-Identifier: MIT
#include <cstdio>
#include <vector>

#include "test_support.hpp"
#include "usfq/research/maker_probe.hpp"

namespace {

using usfq::InstrumentId;
using usfq::OrderId;
using usfq::Price;
using usfq::Qty;
using usfq::Side;
using usfq::md::Action;
using usfq::md::MboEvent;
using usfq::research::MakerQuoter;
using usfq::research::mark_out;
using usfq::research::MarkOut;
using usfq::research::PendingFill;

MboEvent ev(Action action, Side side, Price price, Qty qty, OrderId id,
            std::uint64_t seq, InstrumentId instrument = 0) {
  return MboEvent{static_cast<usfq::Nanos>(seq),
                  static_cast<usfq::Nanos>(seq),
                  price,
                  id,
                  qty,
                  seq,
                  instrument,
                  action,
                  side,
                  usfq::md::kLast,
                  0};
}

}  // namespace

int main() {
  using usfq::test::check;
  std::printf("maker_probe tests\n");

  // ---- mark_out(): direction, fee, dropping fills without an H-ahead mid ----
  {
    const std::vector<Price> mids{100, 100, 103, 100, 98};  // size 5
    const std::vector<PendingFill> fills{
        {100, +1, 0},  // long : exit mids[2]=103, move +3, pnl (+1)(3)-1 = +2  win
        {100, -1, 0},  // short: exit mids[2]=103, move +3, pnl (-1)(3)-1 = -4  loss
        {100, +1, 1},  // long : exit mids[3]=100, move 0,  pnl 0-1     = -1   loss
        {99, +1, 1},   // long : exit mids[3]=100, move +1, pnl 1-1     = 0   neither
        {100, +1, 3},  // exit index 5 >= size → dropped
    };
    const MarkOut mo = mark_out(fills, mids, /*horizon=*/2, /*fee_raw=*/1);
    const std::vector<std::int64_t> expected{+2, -4, -1, 0};
    check(mo.realized == expected, "mark_out values each fill signed, net of fee");
    check(mo.wins == 1 && mo.losses == 2,
          "mark_out counts wins/losses and excludes a zero P&L");
    check(mo.realized.size() == 4, "a fill without an H-ahead mid is dropped");
  }

  // ---- mark_out() empty input is well-defined ----
  {
    const MarkOut mo = mark_out({}, {}, 10, 5);
    check(mo.realized.empty() && mo.wins == 0 && mo.losses == 0,
          "mark_out of no fills is empty");
  }

  // ---- MakerQuoter: quote the touch, then take a passive long fill ----
  {
    MakerQuoter<8> quoter{0};
    // Bid 100 (id1), then Ask 102 (id2) → book two-sided; on that ready update the
    // quoter samples mid=101 and posts bid@100 and ask@102.
    static_cast<void>(quoter.on_event(ev(Action::Add, Side::Bid, 100, 5, 1, 1)));
    check(quoter.mids().empty() && quoter.quotes_posted() == 0,
          "a one-sided book yields no mid and no quote");
    static_cast<void>(quoter.on_event(ev(Action::Add, Side::Ask, 102, 5, 2, 2)));
    check(quoter.mids().size() == 1 && quoter.mids()[0] == 101,
          "the first two-sided update samples the mid");
    check(quoter.quotes_posted() == 2 && quoter.quotes_skipped() == 0,
          "both sides quote the touch");

    // Cancel the lone resting bid → our bid quote's queue clears; then an opposing
    // SELL print at 100 fills it (a long). The book goes one-sided, so no new mid.
    static_cast<void>(quoter.on_event(ev(Action::Cancel, Side::Bid, 100, 5, 1, 3)));
    check(quoter.fills().empty(), "clearing the queue-ahead does not itself fill us");
    static_cast<void>(quoter.on_event(ev(Action::Trade, Side::Ask, 100, 1, 0, 4)));
    check(quoter.fills().size() == 1, "an opposing trade at our price fills the quote");
    check(quoter.fills()[0].fill_price == 100 && quoter.fills()[0].direction == +1 &&
              quoter.fills()[0].mid_index == 0,
          "the fill records entry price, long direction, and the entry mid index");
    check(quoter.mids().size() == 1,
          "the one-sided book after the fill adds no further mid sample");
  }

  // ---- MakerQuoter: a level deeper than MaxAhead is refused, not mis-filled ----
  {
    MakerQuoter<1> quoter{0};  // room for only ONE order ahead
    static_cast<void>(quoter.on_event(ev(Action::Add, Side::Bid, 100, 5, 1, 1)));
    static_cast<void>(quoter.on_event(ev(Action::Add, Side::Bid, 100, 3, 2, 2)));
    static_cast<void>(quoter.on_event(ev(Action::Add, Side::Ask, 102, 5, 3, 3)));
    // Bid touch has TWO resting orders (> MaxAhead) → refused; ask touch has one → posted.
    check(quoter.quotes_skipped() == 1 && quoter.quotes_posted() == 1,
          "a too-deep level is skipped while the shallow side still quotes");
  }

  std::printf("maker_probe: all checks passed\n");
  return 0;
}
