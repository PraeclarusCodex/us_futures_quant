// SPDX-License-Identifier: MIT
// FIFO (price-time) queue-position model for a single resting passive order.
//
// WHAT / NE: The paper OMS (`paper_oms.hpp`) fills a marketable order instantly
// against the touch or a supplied depth sweep. That is correct for a taker but
// dishonestly optimistic for a *maker*: a resting limit order does not fill until
// every order ahead of it in the price-time queue has left (by trade or cancel) and
// the aggressor reaches its position. This model tracks that queue position exactly
// from the normalized MBO event stream, so a backtest can charge a passive strategy
// the real cost of standing in line instead of assuming an immediate fill.
//
// @why  Integer-only, allocation-free, deterministic — same discipline as the rest
//       of the engine. The consumption rules are grounded in the real GLBX MDP 3.0
//       stream (validated against licensed ESU6 MBO, see docs/IMPLEMENTATION_LOG):
//       an execution against a resting order arrives as a Trade/Fill/Cancel triple
//       (`T` then `F` then `C`), one triple per resting order consumed, where the
//       `C` is the actual book removal and the `T` price/size name the consumed
//       order. Therefore:
//         * orders ahead of us leave via `C`/`M` on their order id (a trade-driven
//           cancel and a voluntary cancel are indistinguishable and both advance us
//           — which is exactly right for our queue position);
//         * OUR order fills only once nothing rests ahead, on the next `T` print at
//           our price. Because trade prints are per-resting-order, a trade never
//           spills onto us while another order still rests ahead, so gating the fill
//           on `queue_ahead() == 0` is exact — no double counting against the cancels.
//       This assumes per-resting-order trade prints (GLBX MDP 3.0 semantics); an
//       aggregate-trade feed would need a spill rule instead.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "usfq/core/types.hpp"
#include "usfq/md/market_event.hpp"

namespace usfq::exec {

//! One order resting ahead of us at our price when we join the queue.
struct RestingOrder {
  OrderId id{};
  Qty qty{};
};

// Models the price-time queue position of ONE resting passive order. `MaxAhead` is
// the fixed capacity for distinct order ids resting ahead of us at placement time.
// The ahead-set only shrinks after `place()` (new adds join behind us), so slots are
// never re-inserted and deletion never needs cluster repair.
template <std::size_t MaxAhead>
class PassiveQueue {
  static_assert(MaxAhead >= 1);

 public:
  enum class Placement : std::uint8_t {
    Placed = 0,
    InvalidOrder,       // non-positive size, or a None side/null price.
    CapacityExceeded,   // more distinct ahead orders than MaxAhead.
  };

  // Place a resting order of `qty` contracts at (`side`, `price`), joining behind the
  // orders in `ahead` (those resting at our price when we arrive). Resets any prior
  // state. `ahead` order ids should be distinct; duplicates are summed defensively.
  Placement place(Side side, Price price, Qty qty,
                  std::span<const RestingOrder> ahead) noexcept {
    reset();
    if (qty <= 0 || side == Side::None || price == kNullPrice) {
      return Placement::InvalidOrder;
    }
    side_ = side;
    price_ = price;
    remaining_ = qty;
    for (const RestingOrder& order : ahead) {
      if (order.qty <= 0 || order.id == kNullOrder) continue;
      if (!insert(order.id, order.qty)) {
        reset();
        return Placement::CapacityExceeded;
      }
      ahead_qty_ += order.qty;
    }
    return Placement::Placed;
  }

  // Feed each subsequent normalized MBO event, in stream order, for OUR instrument.
  // Returns the quantity of our order newly filled by this event (0 for most events).
  // Once the order is fully filled, further events are ignored. Deterministic.
  [[nodiscard]] Qty observe(const md::MboEvent& event) noexcept {
    if (remaining_ <= 0) return 0;
    switch (event.action) {
      case md::Action::Cancel:
        reduce_ahead(event.order_id, event.qty);
        return 0;
      case md::Action::Modify:
        apply_modify(event);
        return 0;
      case md::Action::Trade:
        return apply_trade(event);
      case md::Action::Add:    // A new order joins BEHIND us; it never advances us.
      case md::Action::Fill:   // Informational duplicate of the removing Cancel.
      case md::Action::Clear:  // Book reset: caller must re-place; we do not fabricate.
      case md::Action::None:
        return 0;
    }
    return 0;
  }

  [[nodiscard]] bool resting() const noexcept { return remaining_ > 0; }
  [[nodiscard]] Qty remaining() const noexcept { return remaining_; }
  [[nodiscard]] Qty filled() const noexcept { return filled_; }
  [[nodiscard]] Qty queue_ahead() const noexcept { return ahead_qty_; }
  [[nodiscard]] std::size_t ahead_orders() const noexcept { return ahead_count_; }
  [[nodiscard]] Side side() const noexcept { return side_; }
  [[nodiscard]] Price price() const noexcept { return price_; }

  void reset() noexcept {
    slots_.fill({});
    side_ = Side::None;
    price_ = kNullPrice;
    remaining_ = 0;
    filled_ = 0;
    ahead_qty_ = 0;
    ahead_count_ = 0;
  }

 private:
  struct Slot {
    OrderId id{};
    Qty qty{};
    bool occupied{};
  };

  [[nodiscard]] static constexpr std::uint64_t mix(std::uint64_t value) noexcept {
    value ^= value >> 30U;
    value *= 0xbf58476d1ce4e5b9ULL;
    value ^= value >> 27U;
    value *= 0x94d049bb133111ebULL;
    return value ^ (value >> 31U);
  }

  [[nodiscard]] Slot* find(OrderId id) noexcept {
    std::size_t index = mix(id) % MaxAhead;
    for (std::size_t probe = 0; probe < MaxAhead; ++probe) {
      Slot& slot = slots_[index];
      if (!slot.occupied) return nullptr;
      if (slot.id == id) return &slot;
      index = (index + 1) % MaxAhead;
    }
    return nullptr;
  }

  // Insert at placement time only. Sums qty if the id is already present.
  [[nodiscard]] bool insert(OrderId id, Qty qty) noexcept {
    std::size_t index = mix(id) % MaxAhead;
    for (std::size_t probe = 0; probe < MaxAhead; ++probe) {
      Slot& slot = slots_[index];
      if (!slot.occupied) {
        slot = Slot{id, qty, true};
        ++ahead_count_;
        return true;
      }
      if (slot.id == id) {
        slot.qty += qty;
        return true;
      }
      index = (index + 1) % MaxAhead;
    }
    return false;
  }

  // An ahead order left the queue (cancel or the cancel half of a fill). Both advance
  // our position identically. `qty` is the removed size (partial or full).
  void reduce_ahead(OrderId id, Qty qty) noexcept {
    if (qty <= 0) return;
    Slot* slot = find(id);
    if (slot == nullptr || slot->qty <= 0) return;
    const Qty removed = qty < slot->qty ? qty : slot->qty;
    slot->qty -= removed;
    ahead_qty_ -= removed;
    if (slot->qty == 0) --ahead_count_;
  }

  void apply_modify(const md::MboEvent& event) noexcept {
    Slot* slot = find(event.order_id);
    if (slot == nullptr || slot->qty <= 0) return;
    const bool left_level =
        event.side != side_ || event.price != price_ || event.qty <= 0;
    if (left_level || event.qty > slot->qty) {
      // Moved off our level, or a size increase — which forfeits time priority and
      // re-queues the order behind us. Either way it no longer rests ahead.
      ahead_qty_ -= slot->qty;
      slot->qty = 0;
      --ahead_count_;
      return;
    }
    if (event.qty < slot->qty) {  // In-place size reduction keeps priority.
      ahead_qty_ -= slot->qty - event.qty;
      slot->qty = event.qty;
    }
  }

  // A trade print at our price with the opposing aggressor fills us only once nothing
  // rests ahead; while orders rest ahead the print names one of them and its removing
  // cancel handles our position, so we stay out of it (no double counting).
  [[nodiscard]] Qty apply_trade(const md::MboEvent& event) noexcept {
    if (ahead_qty_ > 0) return 0;
    if (event.price != price_ || event.side != opposite(side_)) return 0;
    if (event.qty <= 0) return 0;
    const Qty take = event.qty < remaining_ ? event.qty : remaining_;
    remaining_ -= take;
    filled_ += take;
    return take;
  }

  std::array<Slot, MaxAhead> slots_{};
  Side side_{Side::None};
  Price price_{kNullPrice};
  Qty remaining_{};
  Qty filled_{};
  Qty ahead_qty_{};
  std::size_t ahead_count_{};
};

}  // namespace usfq::exec
