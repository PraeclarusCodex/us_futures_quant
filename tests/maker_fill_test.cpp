// SPDX-License-Identifier: MIT
#include <cstdio>

#include "test_support.hpp"
#include "usfq/book/mbo_book.hpp"
#include "usfq/exec/maker_fill.hpp"

namespace {

using usfq::InstrumentId;
using usfq::OrderId;
using usfq::Price;
using usfq::Qty;
using usfq::Side;
using usfq::book::MboBook;
using usfq::exec::MakerOrder;
using usfq::md::Action;
using usfq::md::MboEvent;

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
  std::printf("MakerOrder tests\n");

  // Build a book with three asks resting at 102 (ids 1,2,3) and a bid so it is valid.
  MboBook<32, 32> book;
  static_cast<void>(book.apply(ev(Action::Add, Side::Bid, 100, 5, 9, 1)));
  static_cast<void>(book.apply(ev(Action::Add, Side::Ask, 102, 2, 1, 2)));
  static_cast<void>(book.apply(ev(Action::Add, Side::Ask, 102, 2, 2, 3)));
  static_cast<void>(book.apply(ev(Action::Add, Side::Ask, 102, 2, 3, 4)));

  // Post a resting SELL (ask) of 1 lot at 102; the three asks (6 lots) rest ahead.
  MakerOrder<64> order;
  check(order.post(/*coid=*/7, /*instrument=*/0, Side::Ask, 102, 1, book) ==
            MakerOrder<64>::PostResult::Posted,
        "posting a maker sell seeds from the book");
  check(order.queue_ahead() == 6 && order.remaining() == 1 && order.resting(),
        "queue-ahead seeds to the 6 lots resting at the price");
  check(order.side() == Side::Ask && order.price() == 102 &&
            order.client_order_id() == 7,
        "the maker order remembers its side/price/id");

  // An event for another instrument is ignored (merged multi-instrument replay).
  check(order.observe(ev(Action::Cancel, Side::Ask, 102, 2, 1, 10, /*instr=*/1)) == 0 &&
            order.queue_ahead() == 6,
        "events for other instruments do not advance the queue");

  // Cancels of the resting asks advance us; then an opposing trade fills our order.
  check(order.observe(ev(Action::Cancel, Side::Ask, 102, 2, 1, 11)) == 0 &&
            order.queue_ahead() == 4,
        "cancel of the first ahead order advances the queue");
  check(order.observe(ev(Action::Cancel, Side::Ask, 102, 2, 2, 12)) == 0 &&
            order.observe(ev(Action::Cancel, Side::Ask, 102, 2, 3, 13)) == 0,
        "cancels clear the remaining ahead orders");
  check(order.queue_ahead() == 0, "nothing rests ahead now");
  check(order.observe(ev(Action::Trade, Side::Bid, 102, 3, 999, 14)) == 1,
        "the next buyer aggressor fills our resting sell");
  check(!order.resting() && order.filled() == 1 && order.remaining() == 0,
        "the maker order is filled");

  // Validation and fixed capacity.
  MakerOrder<64> invalid;
  check(invalid.post(1, 0, Side::Ask, 102, 0, book) ==
            MakerOrder<64>::PostResult::InvalidOrder,
        "a non-positive size is rejected");
  MakerOrder<2> small;
  check(small.post(1, 0, Side::Ask, 102, 1, book) ==
            MakerOrder<2>::PostResult::LevelCapacityExceeded,
        "more ahead orders than capacity fails closed");

  // cancel() forfeits the unfilled remainder and stops filling.
  MakerOrder<64> pulled;
  static_cast<void>(pulled.post(2, 0, Side::Bid, 100, 1, book));
  pulled.cancel();
  check(!pulled.resting() && pulled.remaining() == 0,
        "a cancelled maker order no longer rests");
  check(pulled.observe(ev(Action::Trade, Side::Ask, 100, 5, 999, 20)) == 0,
        "a cancelled order ignores further trades");

  return usfq::test::finish();
}
