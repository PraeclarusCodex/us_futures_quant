// SPDX-License-Identifier: MIT
#include <array>
#include <cstdio>

#include "test_support.hpp"
#include "usfq/book/mbo_book.hpp"
#include "usfq/strategy/ofi.hpp"

namespace {

usfq::md::MboEvent event(usfq::md::Action action, usfq::Side side,
                         usfq::Price price, usfq::Qty qty, usfq::OrderId id,
                         std::uint64_t sequence, bool last = true,
                         std::uint8_t extra_flags = usfq::md::kNone) {
  return {static_cast<usfq::Nanos>(sequence), static_cast<usfq::Nanos>(sequence),
          price, id, qty, sequence, 0, action, side,
          static_cast<std::uint8_t>((last ? usfq::md::kLast : usfq::md::kNone) |
                                    extra_flags), 0};
}

}  // namespace

int main() {
  using usfq::book::ApplyResult;
  using usfq::test::check;
  std::printf("MBO book tests\n");

  usfq::book::MboBook<16, 16> book;
  check(book.apply(event(usfq::md::Action::Clear, usfq::Side::Bid, 0, 0, 0, 1,
                         false)) == ApplyResult::Cleared,
        "clear starts reconstruction");
  check(book.apply(event(usfq::md::Action::Add, usfq::Side::Bid, 100, 7, 1, 2)) ==
            ApplyResult::Applied,
        "add bid");
  check(book.apply(event(usfq::md::Action::Add, usfq::Side::Ask, 102, 5, 2, 3)) ==
            ApplyResult::Applied,
        "add ask");
  check(book.ready(), "two-sided last event makes book ready");
  check(book.bbo().bid.price == 100 && book.bbo().bid.qty == 7, "best bid correct");
  check(book.bbo().ask.price == 102 && book.bbo().ask.qty == 5, "best ask correct");

  check(book.apply(event(usfq::md::Action::Add, usfq::Side::Bid, 101, 4, 3, 4)) ==
            ApplyResult::Applied,
        "better bid added");
  check(book.bbo().bid.price == 101, "best bid advances");
  check(book.stats().peak_orders == 3 && book.stats().peak_levels == 3,
        "book records fixed-capacity high-water marks");
  check(book.apply(event(usfq::md::Action::Cancel, usfq::Side::Bid, 101, 2, 3, 5)) ==
            ApplyResult::Applied,
        "partial cancel");
  check(book.bbo().bid.qty == 2 && book.contains(3), "partial cancel preserves order");
  check(book.apply(event(usfq::md::Action::Cancel, usfq::Side::Bid, 101, 2, 3, 6)) ==
            ApplyResult::Applied,
        "full cancel");
  check(book.bbo().bid.price == 100 && !book.contains(3), "best bid falls back");

  check(book.apply(event(usfq::md::Action::Modify, usfq::Side::Ask, 99, 6, 2, 7)) ==
            ApplyResult::Applied,
        "modify price and size");
  check(book.bbo().ask.price == 99 && book.bbo().ask.qty == 6, "modify updates level");
  check(book.bbo().crossed(), "crossed state is observable");

  check(book.apply(event(usfq::md::Action::Cancel, usfq::Side::Bid, 100, 99, 1, 8)) ==
            ApplyResult::InvalidQuantity,
        "over-cancel is rejected");
  check(book.state() == usfq::book::BookState::Corrupt, "invalid mutation poisons book");

  usfq::book::MboBook<16, 16> gap_book;
  check(gap_book.apply(event(usfq::md::Action::Add, usfq::Side::Bid, 100, 1, 1, 10)) ==
            ApplyResult::Applied,
        "first sequence accepted");
  check(gap_book.apply(event(usfq::md::Action::Add, usfq::Side::Ask, 101, 1, 2, 12,
                             true, usfq::md::kMaybeBadBook)) ==
            ApplyResult::SequenceGap,
        "explicit bad-book flag detects gap");
  check(!gap_book.ready(), "gapped book cannot be traded");
  check(gap_book.apply(event(usfq::md::Action::Clear, usfq::Side::Bid, 0, 0, 0, 13,
                             false)) == ApplyResult::Cleared,
        "clear permits recovery");

  usfq::book::MboBook<16, 16> filtered_book;
  check(filtered_book.apply(
      event(usfq::md::Action::Add, usfq::Side::Bid, 100, 1, 10, 100)) ==
            ApplyResult::Applied,
        "filtered channel first sequence accepted");
  check(filtered_book.apply(
      event(usfq::md::Action::Add, usfq::Side::Ask, 101, 1, 11, 900)) ==
            ApplyResult::Applied,
        "filtered channel sequence jumps are valid");

  usfq::book::MboBook<16, 16> wrapping_book;
  check(wrapping_book.apply(event(usfq::md::Action::Add, usfq::Side::Bid, 100, 1,
                                  12, 0xffff'ffffULL)) ==
            ApplyResult::Applied,
        "32-bit sequence maximum accepted");
  check(wrapping_book.apply(event(usfq::md::Action::Add, usfq::Side::Ask, 101, 1,
                                  13, 1)) == ApplyResult::Applied,
        "32-bit sequence forward wrap accepted");

  usfq::book::MboBook<16, 16> snapshot_book;
  check(snapshot_book.apply(event(usfq::md::Action::Clear, usfq::Side::Bid, 0, 0, 0,
                                  0, false, usfq::md::kSnapshot)) ==
            ApplyResult::Cleared,
        "snapshot clear accepted");
  check(snapshot_book.apply(event(usfq::md::Action::Add, usfq::Side::Bid, 100, 1, 20,
                                  900, false, usfq::md::kSnapshot)) ==
            ApplyResult::Applied,
        "snapshot non-consecutive sequence accepted");
  check(snapshot_book.apply(event(usfq::md::Action::Add, usfq::Side::Ask, 101, 1, 21,
                                  100, true, usfq::md::kSnapshot)) ==
            ApplyResult::Applied,
        "snapshot can finish with an older source sequence");
  check(snapshot_book.ready(), "completed snapshot is tradable");

  usfq::book::MboBook<16, 16> unsafe_recovery_book;
  check(unsafe_recovery_book.apply(
      event(usfq::md::Action::Add, usfq::Side::Bid, 100, 1, 30, 10,
            true, usfq::md::kMaybeBadBook)) == ApplyResult::SequenceGap,
        "bad-book event poisons reconstruction");
  check(unsafe_recovery_book.apply(
      event(usfq::md::Action::Add, usfq::Side::Ask, 101, 1, 31, 11,
            true, usfq::md::kSnapshot)) == ApplyResult::SequenceGap,
        "snapshot add cannot recover without a clear");

  usfq::book::MboBook<4, 4> churn_book;
  for (std::uint64_t id = 1; id <= 4; ++id) {
    check(churn_book.apply(
        event(usfq::md::Action::Add, usfq::Side::Bid, 100, 1, id, id)) ==
              ApplyResult::Applied,
          "full-table order inserted");
  }
  check(churn_book.apply(
      event(usfq::md::Action::Cancel, usfq::Side::Bid, 100, 1, 2, 10)) ==
            ApplyResult::Applied,
        "full-table middle order erased");
  check(churn_book.contains(1) && churn_book.contains(3) && churn_book.contains(4),
        "cluster repair preserves neighboring orders");
  check(churn_book.apply(
      event(usfq::md::Action::Add, usfq::Side::Bid, 100, 1, 99, 11)) ==
            ApplyResult::Applied,
        "freed full-table slot is immediately reusable");

  // Depth API: levels come back best-first regardless of insertion order.
  usfq::book::MboBook<32, 32> depth_book;
  static_cast<void>(depth_book.apply(
      event(usfq::md::Action::Add, usfq::Side::Bid, 100, 5, 1, 1)));
  static_cast<void>(depth_book.apply(
      event(usfq::md::Action::Add, usfq::Side::Bid, 99, 3, 2, 2)));
  static_cast<void>(depth_book.apply(
      event(usfq::md::Action::Add, usfq::Side::Bid, 101, 2, 3, 3)));
  static_cast<void>(depth_book.apply(
      event(usfq::md::Action::Add, usfq::Side::Ask, 103, 4, 4, 4)));
  static_cast<void>(depth_book.apply(
      event(usfq::md::Action::Add, usfq::Side::Ask, 105, 1, 5, 5)));
  static_cast<void>(depth_book.apply(
      event(usfq::md::Action::Add, usfq::Side::Ask, 104, 6, 6, 6)));
  std::array<usfq::book::Level, 4> levels{};
  const std::size_t bids = depth_book.depth(usfq::Side::Bid, levels);
  check(bids == 3 && levels[0].price == 101 && levels[0].qty == 2 &&
            levels[1].price == 100 && levels[2].price == 99,
        "bid depth is sorted best-first (descending)");
  const std::size_t asks = depth_book.depth(usfq::Side::Ask, levels);
  check(asks == 3 && levels[0].price == 103 && levels[1].price == 104 &&
            levels[2].price == 105,
        "ask depth is sorted best-first (ascending)");
  std::array<usfq::book::Level, 2> capped{};
  check(depth_book.depth(usfq::Side::Bid, capped) == 2 &&
            capped[0].price == 101 && capped[1].price == 100,
        "depth respects the output capacity");
  levels.fill({});
  check(depth_book.depth(usfq::Side::Ask, levels, 5) == 2 &&
            levels[0].price == 103 && levels[1].price == 104,
        "depth stops after the requested aggregate quantity is available");
  check(depth_book.depth(usfq::Side::None, levels, 1) == 0 &&
            depth_book.depth(usfq::Side::Bid, levels, 0) == 0,
        "depth rejects an invalid side or target quantity");

  // level_orders: enumerate the resting orders at a price level (an unordered FIFO
  // seed for the passive queue model). Order is unspecified, so assert by membership.
  usfq::book::MboBook<32, 32> level_book;
  static_cast<void>(
      level_book.apply(event(usfq::md::Action::Add, usfq::Side::Bid, 100, 5, 1, 1)));
  static_cast<void>(
      level_book.apply(event(usfq::md::Action::Add, usfq::Side::Bid, 100, 3, 2, 2)));
  static_cast<void>(
      level_book.apply(event(usfq::md::Action::Add, usfq::Side::Bid, 100, 7, 3, 3)));
  static_cast<void>(
      level_book.apply(event(usfq::md::Action::Add, usfq::Side::Ask, 102, 4, 4, 4)));
  std::array<usfq::book::LevelOrder, 8> orders{};
  const std::size_t at_100 = level_book.level_orders(usfq::Side::Bid, 100, orders);
  usfq::Qty total = 0;
  bool have1 = false, have2 = false, have3 = false;
  for (std::size_t i = 0; i < at_100; ++i) {
    total += orders[i].qty;
    have1 |= orders[i].id == 1;
    have2 |= orders[i].id == 2;
    have3 |= orders[i].id == 3;
  }
  check(at_100 == 3 && total == 15 && have1 && have2 && have3,
        "level_orders enumerates every resting order at the price with total qty");
  const std::size_t at_ask = level_book.level_orders(usfq::Side::Ask, 102, orders);
  check(at_ask == 1 && orders[0].id == 4 && orders[0].qty == 4,
        "a single-order level is enumerated");
  check(level_book.level_orders(usfq::Side::Bid, 99, orders) == 0,
        "an empty price level returns none");
  check(level_book.level_orders(usfq::Side::None, 100, orders) == 0 &&
            level_book.level_orders(usfq::Side::Bid, usfq::kNullPrice, orders) == 0,
        "an invalid side or null price returns none");
  std::array<usfq::book::LevelOrder, 2> capped_orders{};
  check(level_book.level_orders(usfq::Side::Bid, 100, capped_orders) == 3,
        "level_orders returns the total match count so truncation is detectable");

  usfq::strategy::OrderFlowImbalance ofi;
  const usfq::book::Bbo first{{100, 10, 1}, {102, 8, 1}};
  const usfq::book::Bbo second{{101, 12, 1}, {102, 5, 1}};
  check(ofi.update(first) == 0, "first BBO primes OFI");
  check(ofi.update(second) == 15, "OFI known-answer contribution");
  check(ofi.cumulative() == 15, "OFI cumulative value");

  return usfq::test::finish();
}
