// SPDX-License-Identifier: MIT
// Deterministic model-based churn test for the fixed hash tables.
#include <cstdio>
#include <functional>
#include <iterator>
#include <map>
#include <unordered_map>

#include "test_support.hpp"
#include "usfq/book/mbo_book.hpp"

namespace {

struct RefOrder {
  usfq::Price price{};
  usfq::Qty qty{};
  usfq::Side side{usfq::Side::Bid};
};

std::uint64_t next_random(std::uint64_t& state) {
  state ^= state << 13U;
  state ^= state >> 7U;
  state ^= state << 17U;
  return state;
}

usfq::md::MboEvent make_event(usfq::md::Action action, const RefOrder& order,
                              usfq::OrderId id, std::uint64_t sequence) {
  return {static_cast<usfq::Nanos>(sequence), static_cast<usfq::Nanos>(sequence),
          order.price, id, order.qty, sequence, 0, action, order.side,
          usfq::md::kLast, 0};
}

template <class Map>
auto nth(Map& orders, std::size_t index) {
  auto it = orders.begin();
  std::advance(it, static_cast<std::ptrdiff_t>(index));
  return it;
}

usfq::book::Bbo reference_bbo(
    const std::unordered_map<usfq::OrderId, RefOrder>& orders) {
  using Aggregate = std::pair<usfq::Qty, std::uint32_t>;
  std::map<usfq::Price, Aggregate, std::greater<usfq::Price>> bids;
  std::map<usfq::Price, Aggregate> asks;
  for (const auto& [id, order] : orders) {
    static_cast<void>(id);
    auto& level = order.side == usfq::Side::Bid ? bids[order.price] : asks[order.price];
    level.first += order.qty;
    ++level.second;
  }
  usfq::book::Bbo result;
  if (!bids.empty()) {
    result.bid = {bids.begin()->first, bids.begin()->second.first,
                  bids.begin()->second.second};
  }
  if (!asks.empty()) {
    result.ask = {asks.begin()->first, asks.begin()->second.first,
                  asks.begin()->second.second};
  }
  return result;
}

bool same_level(const usfq::book::Level& lhs, const usfq::book::Level& rhs) {
  if (!lhs.present() && !rhs.present()) return true;
  return lhs.price == rhs.price && lhs.qty == rhs.qty &&
         lhs.order_count == rhs.order_count;
}

}  // namespace

int main() {
  using usfq::book::ApplyResult;
  using usfq::test::check;
  std::printf("MBO model-based churn test\n");

  usfq::book::MboBook<128, 64> book;
  std::unordered_map<usfq::OrderId, RefOrder> reference;
  std::uint64_t rng = 0x5eed1234abcdefULL;
  std::uint64_t next_id = 1;
  std::uint64_t sequence = 1;
  bool all_applied = true;
  bool all_bbo = true;

  for (std::size_t iteration = 0; iteration < 100'000; ++iteration) {
    const std::uint64_t random = next_random(rng);
    const bool should_add = reference.empty() ||
        (reference.size() < 48 && random % 100 < 45);
    if (should_add) {
      const RefOrder order{
          90 + static_cast<usfq::Price>((random >> 8U) % 21),
          1 + static_cast<usfq::Qty>((random >> 16U) % 10),
          ((random >> 24U) & 1U) == 0 ? usfq::Side::Bid : usfq::Side::Ask};
      const usfq::OrderId id = next_id++;
      all_applied &= book.apply(
          make_event(usfq::md::Action::Add, order, id, sequence++)) ==
          ApplyResult::Applied;
      reference.emplace(id, order);
    } else {
      auto selected = nth(reference, random % reference.size());
      const usfq::OrderId id = selected->first;
      const RefOrder old = selected->second;
      if ((random >> 32U) % 100 < 55) {
        const usfq::Qty cancelled =
            1 + static_cast<usfq::Qty>((random >> 40U) %
                                       static_cast<std::uint64_t>(old.qty));
        RefOrder cancellation = old;
        cancellation.qty = cancelled;
        all_applied &= book.apply(
            make_event(usfq::md::Action::Cancel, cancellation, id, sequence++)) ==
            ApplyResult::Applied;
        selected->second.qty -= cancelled;
        if (selected->second.qty == 0) reference.erase(selected);
      } else {
        const RefOrder replacement{
            90 + static_cast<usfq::Price>((random >> 8U) % 21),
            1 + static_cast<usfq::Qty>((random >> 16U) % 10),
            ((random >> 25U) & 1U) == 0 ? usfq::Side::Bid : usfq::Side::Ask};
        all_applied &= book.apply(
            make_event(usfq::md::Action::Modify, replacement, id, sequence++)) ==
            ApplyResult::Applied;
        selected->second = replacement;
      }
    }

    const usfq::book::Bbo expected = reference_bbo(reference);
    const usfq::book::Bbo actual = book.bbo();
    all_bbo &= same_level(actual.bid, expected.bid) &&
               same_level(actual.ask, expected.ask);
    all_bbo &= book.order_count() == reference.size();
    if (!all_applied || !all_bbo) break;
  }

  check(all_applied, "100k deterministic mutations accepted");
  check(all_bbo, "fixed book matches independent map model after every mutation");
  return usfq::test::finish();
}
