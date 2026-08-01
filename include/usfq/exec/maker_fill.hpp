// SPDX-License-Identifier: MIT
// A resting passive (maker) order whose fill is simulated from the MBO stream.
//
// WHAT / NE: Ties the FIFO queue-position model (`exec/passive_queue.hpp`) to a live
// book. Posting a maker order enumerates the orders already resting at its price
// (`MboBook::level_orders`) to seed the queue ahead of it; forwarding each subsequent
// MBO event then advances that queue until the order fills. This is the building block
// a future maker strategy needs: unlike the taker paper OMS, a maker does not fill on
// contact — it waits its turn, and this measures that wait honestly.
//
// @why  Integer-only, allocation-free, deterministic. The current example strategy is
//       a taker, so this has no production consumer yet; it exists so a maker strategy
//       can be evaluated with a truthful fill model rather than an optimistic one.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "usfq/book/mbo_book.hpp"
#include "usfq/core/types.hpp"
#include "usfq/exec/passive_queue.hpp"
#include "usfq/md/market_event.hpp"

namespace usfq::exec {

// `MaxAhead` bounds the distinct orders that can rest ahead of us at our price when we
// post. Keep it modest: `post` builds two stack buffers of this size.
template <std::size_t MaxAhead>
class MakerOrder {
 public:
  enum class PostResult : std::uint8_t {
    Posted = 0,
    InvalidOrder,          // non-positive size, or a None side / null price.
    LevelCapacityExceeded, // more orders rest ahead than MaxAhead.
  };

  // Post a resting order of `qty` at (`side`, `price`), seeding the queue ahead of us
  // from `book`. `Book` is templated so any `MboBook<...>` instantiation works. Resets
  // any prior order.
  template <typename Book>
  PostResult post(std::uint64_t client_order_id, InstrumentId instrument, Side side,
                  Price price, Qty qty, const Book& book) noexcept {
    client_order_id_ = client_order_id;
    instrument_ = instrument;
    std::array<book::LevelOrder, MaxAhead> ahead{};
    const std::size_t count = book.level_orders(side, price, ahead);
    if (count > MaxAhead) return PostResult::LevelCapacityExceeded;
    std::array<RestingOrder, MaxAhead> seed{};
    for (std::size_t i = 0; i < count; ++i) {
      seed[i] = RestingOrder{ahead[i].id, ahead[i].qty};
    }
    switch (queue_.place(side, price, qty,
                         std::span<const RestingOrder>{seed.data(), count})) {
      case PassiveQueue<MaxAhead>::Placement::Placed:
        return PostResult::Posted;
      case PassiveQueue<MaxAhead>::Placement::InvalidOrder:
        return PostResult::InvalidOrder;
      case PassiveQueue<MaxAhead>::Placement::CapacityExceeded:
        return PostResult::LevelCapacityExceeded;
    }
    return PostResult::InvalidOrder;
  }

  // Forward one normalized MBO event. Events for other instruments are ignored, so a
  // merged multi-instrument replay can be fed directly. Returns the qty newly filled.
  [[nodiscard]] Qty observe(const md::MboEvent& event) noexcept {
    if (event.instrument_id != instrument_) return 0;
    return queue_.observe(event);
  }

  //! Pull the order (e.g., a timeout or a risk cancel). Any unfilled size is forfeited.
  void cancel() noexcept { queue_.reset(); }

  [[nodiscard]] bool resting() const noexcept { return queue_.resting(); }
  [[nodiscard]] Qty filled() const noexcept { return queue_.filled(); }
  [[nodiscard]] Qty remaining() const noexcept { return queue_.remaining(); }
  [[nodiscard]] Qty queue_ahead() const noexcept { return queue_.queue_ahead(); }
  [[nodiscard]] Side side() const noexcept { return queue_.side(); }
  [[nodiscard]] Price price() const noexcept { return queue_.price(); }
  [[nodiscard]] std::uint64_t client_order_id() const noexcept {
    return client_order_id_;
  }
  [[nodiscard]] InstrumentId instrument() const noexcept { return instrument_; }

 private:
  PassiveQueue<MaxAhead> queue_{};
  std::uint64_t client_order_id_{};
  InstrumentId instrument_{};
};

}  // namespace usfq::exec
