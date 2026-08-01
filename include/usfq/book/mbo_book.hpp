// SPDX-License-Identifier: MIT
// Fixed-capacity, allocation-free MBO/L3 order book.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

#include "usfq/md/market_event.hpp"

namespace usfq::book {

enum class BookState : std::uint8_t {
  Empty = 0,
  Building,
  Live,
  Gap,
  Corrupt,
};

enum class ApplyResult : std::uint8_t {
  Applied = 0,
  Ignored,
  Cleared,
  Stale,
  SequenceGap,
  DuplicateOrder,
  UnknownOrder,
  InvalidQuantity,
  CapacityExceeded,
  UnsupportedTopOfBook,
};

struct Level {
  Price price{kNullPrice};
  Qty qty{};
  std::uint32_t order_count{};

  [[nodiscard]] constexpr bool present() const noexcept {
    return price != kNullPrice && qty > 0 && order_count > 0;
  }
};

//! One resting order's identity and size, for seeding a FIFO queue-position model
//! (`exec::PassiveQueue`) from a live book snapshot.
struct LevelOrder {
  OrderId id{};
  Qty qty{};
};

struct Bbo {
  Level bid{};
  Level ask{};

  [[nodiscard]] constexpr bool two_sided() const noexcept {
    return bid.present() && ask.present();
  }
  [[nodiscard]] constexpr bool crossed() const noexcept {
    return two_sided() && bid.price >= ask.price;
  }
  [[nodiscard]] constexpr Price mid() const noexcept {
    return two_sided()
        ? static_cast<Price>((static_cast<__int128>(bid.price) + ask.price) / 2)
        : kNullPrice;
  }
};

namespace detail {

[[nodiscard]] constexpr std::uint64_t mix64(std::uint64_t value) noexcept {
  value ^= value >> 30U;
  value *= 0xbf58476d1ce4e5b9ULL;
  value ^= value >> 27U;
  value *= 0x94d049bb133111ebULL;
  return value ^ (value >> 31U);
}

enum class SlotState : std::uint8_t { Empty = 0, Occupied };

}  // namespace detail

template <std::size_t MaxOrders, std::size_t MaxLevels>
class MboBook {
  static_assert(MaxOrders >= 4);
  static_assert(MaxLevels >= 4);
  static_assert(MaxOrders <= std::numeric_limits<std::uint32_t>::max());

 public:
  struct Stats {
    std::uint64_t applied{};
    std::uint64_t ignored{};
    std::uint64_t rejected{};
    std::uint64_t gaps{};
    std::size_t peak_orders{};
    std::size_t peak_levels{};
  };

  [[nodiscard]] ApplyResult apply(const md::MboEvent& event) noexcept {
    if (event.instrument_id != instrument_id_ && configured_) {
      return reject(ApplyResult::UnknownOrder, BookState::Corrupt);
    }
    if (!configured_) {
      instrument_id_ = event.instrument_id;
      configured_ = true;
    }

    if (event.action != md::Action::Clear) {
      const ApplyResult sequence_result = check_sequence(event);
      if (sequence_result != ApplyResult::Applied) return sequence_result;
      if (state_ == BookState::Gap || state_ == BookState::Corrupt) {
        return reject(ApplyResult::SequenceGap, state_);
      }
    }

    ApplyResult result = ApplyResult::Ignored;
    switch (event.action) {
      case md::Action::Add: result = add(event); break;
      case md::Action::Cancel: result = cancel(event); break;
      case md::Action::Modify: result = modify(event); break;
      case md::Action::Clear:
        clear_storage();
        state_ = BookState::Building;
        result = ApplyResult::Cleared;
        break;
      case md::Action::Trade:
      case md::Action::Fill:
      case md::Action::None:
        ++stats_.ignored;
        result = ApplyResult::Ignored;
        break;
    }

    if (result == ApplyResult::Applied || result == ApplyResult::Ignored ||
        result == ApplyResult::Cleared) {
      if (event.sequence != 0 && (!event.is_snapshot() || event.is_last())) {
        last_sequence_ = event.sequence;
      }
      last_event_ts_ = event.ts_event;
      last_recv_ts_ = event.ts_recv;
      if (event.is_last()) state_ = BookState::Live;
    }
    return result;
  }

  void reset() noexcept {
    clear_storage();
    configured_ = false;
    instrument_id_ = 0;
    state_ = BookState::Empty;
    last_sequence_ = 0;
    last_event_ts_ = 0;
    last_recv_ts_ = 0;
    stats_ = {};
  }

  [[nodiscard]] BookState state() const noexcept { return state_; }
  [[nodiscard]] bool ready() const noexcept {
    const Bbo current = bbo();
    return state_ == BookState::Live && current.two_sided() && !current.crossed();
  }
  [[nodiscard]] std::uint64_t sequence() const noexcept { return last_sequence_; }
  [[nodiscard]] Nanos last_event_ts() const noexcept { return last_event_ts_; }
  [[nodiscard]] Nanos last_recv_ts() const noexcept { return last_recv_ts_; }
  [[nodiscard]] std::size_t order_count() const noexcept { return order_count_; }
  [[nodiscard]] std::size_t level_count() const noexcept { return level_count_; }
  [[nodiscard]] const Stats& stats() const noexcept { return stats_; }

  [[nodiscard]] Bbo bbo() const noexcept {
    return Bbo{level_at(Side::Bid, best_bid_), level_at(Side::Ask, best_ask_)};
  }

  [[nodiscard]] bool contains(OrderId id) const noexcept {
    return find_order(id) != nullptr;
  }

  // Fills `out` with up to out.size() price levels on `side`, best first (bids
  // descending, asks ascending). Stops once the returned aggregate quantity can
  // satisfy `target_quantity`. Selection-based so it needs no scratch buffer;
  // O(levels_written * MaxLevels), used only when a paper order is submitted.
  [[nodiscard]] std::size_t depth(Side side,
                                  std::span<Level> out,
                                  Qty target_quantity =
                                      std::numeric_limits<Qty>::max()) const noexcept {
    if ((side != Side::Bid && side != Side::Ask) ||
        target_quantity <= 0) {
      return 0;
    }
    std::size_t count = 0;
    Price last = kNullPrice;
    Qty remaining = target_quantity;
    for (std::size_t i = 0; i < out.size(); ++i) {
      const LevelSlot* best = nullptr;
      for (const LevelSlot& slot : levels_) {
        if (slot.state != detail::SlotState::Occupied || slot.side != side) continue;
        if (count > 0 &&
            (side == Side::Bid ? slot.price >= last : slot.price <= last)) {
          continue;
        }
        if (best == nullptr ||
            (side == Side::Bid ? slot.price > best->price
                               : slot.price < best->price)) {
          best = &slot;
        }
      }
      if (best == nullptr) break;
      out[i] = Level{best->price, best->qty, best->order_count};
      last = best->price;
      ++count;
      if (best->qty >= remaining) break;
      remaining -= best->qty;
    }
    return count;
  }

  // Enumerates the resting orders at (`side`, `price`), writing up to out.size() of
  // them into `out` and returning the TOTAL number that match — which may exceed
  // out.size(), so the caller can detect truncation (`returned > out.size()`). The
  // order is unspecified: the caller uses them as an unordered ahead-set to seed a
  // FIFO queue-position model, where only membership and total quantity matter.
  // O(MaxOrders); used only when a passive order is posted.
  [[nodiscard]] std::size_t level_orders(Side side, Price price,
                                         std::span<LevelOrder> out) const noexcept {
    if (price == kNullPrice || (side != Side::Bid && side != Side::Ask)) return 0;
    std::size_t total = 0;
    for (const OrderSlot& slot : orders_) {
      if (slot.state != detail::SlotState::Occupied) continue;
      if (slot.side != side || slot.price != price) continue;
      if (total < out.size()) out[total] = LevelOrder{slot.id, slot.qty};
      ++total;
    }
    return total;
  }

 private:
  struct OrderSlot {
    OrderId id{};
    Price price{};
    Qty qty{};
    Side side{Side::Bid};
    detail::SlotState state{detail::SlotState::Empty};
  };

  struct LevelSlot {
    Price price{};
    Qty qty{};
    std::uint32_t order_count{};
    Side side{Side::Bid};
    detail::SlotState state{detail::SlotState::Empty};
  };

  [[nodiscard]] ApplyResult check_sequence(const md::MboEvent& event) noexcept {
    if ((event.flags & md::kMaybeBadBook) != 0) {
      state_ = BookState::Gap;
      ++stats_.gaps;
      ++stats_.rejected;
      return ApplyResult::SequenceGap;
    }
    if (event.is_snapshot()) return ApplyResult::Applied;
    if (event.sequence != 0 && last_sequence_ != 0 &&
        event.sequence < last_sequence_) {
      constexpr std::uint64_t kSequenceModulus = 1ULL << 32U;
      const bool forward_wrap =
          event.sequence < kSequenceModulus &&
          last_sequence_ < kSequenceModulus &&
          last_sequence_ - event.sequence > kSequenceModulus / 2;
      if (!forward_wrap) {
        ++stats_.rejected;
        return ApplyResult::Stale;
      }
    }
    return ApplyResult::Applied;
  }

  [[nodiscard]] ApplyResult add(const md::MboEvent& event) noexcept {
    if ((event.flags & md::kTopOfBook) != 0) {
      return reject(ApplyResult::UnsupportedTopOfBook, BookState::Corrupt);
    }
    if (event.side == Side::None || event.order_id == kNullOrder ||
        event.price == kNullPrice || event.qty <= 0) {
      return reject(ApplyResult::InvalidQuantity, BookState::Corrupt);
    }
    if (find_order(event.order_id) != nullptr) {
      return reject(ApplyResult::DuplicateOrder, BookState::Corrupt);
    }

    OrderSlot* slot = find_order_insertion(event.order_id);
    if (slot == nullptr) return reject(ApplyResult::CapacityExceeded, BookState::Corrupt);
    if (!adjust_level(event.side, event.price, event.qty, 1)) {
      return reject(ApplyResult::CapacityExceeded, BookState::Corrupt);
    }

    *slot = OrderSlot{event.order_id, event.price, event.qty, event.side,
                      detail::SlotState::Occupied};
    ++order_count_;
    if (order_count_ > stats_.peak_orders) {
      stats_.peak_orders = order_count_;
    }
    ++stats_.applied;
    if (state_ == BookState::Empty) state_ = BookState::Building;
    return ApplyResult::Applied;
  }

  [[nodiscard]] ApplyResult cancel(const md::MboEvent& event) noexcept {
    if (event.side == Side::None) {
      return reject(ApplyResult::InvalidQuantity, BookState::Corrupt);
    }
    OrderSlot* slot = find_order(event.order_id);
    if (slot == nullptr) return reject(ApplyResult::UnknownOrder, BookState::Corrupt);
    if (event.qty <= 0 || event.qty > slot->qty) {
      return reject(ApplyResult::InvalidQuantity, BookState::Corrupt);
    }

    const bool removes_order = event.qty == slot->qty;
    if (!adjust_level(slot->side, slot->price, -event.qty, removes_order ? -1 : 0)) {
      return reject(ApplyResult::InvalidQuantity, BookState::Corrupt);
    }
    slot->qty -= event.qty;
    if (removes_order) {
      erase_order(slot);
      --order_count_;
    }
    ++stats_.applied;
    return ApplyResult::Applied;
  }

  [[nodiscard]] ApplyResult modify(const md::MboEvent& event) noexcept {
    if (event.side == Side::None) {
      return reject(ApplyResult::InvalidQuantity, BookState::Corrupt);
    }
    OrderSlot* slot = find_order(event.order_id);
    if (slot == nullptr) return reject(ApplyResult::UnknownOrder, BookState::Corrupt);
    if (event.price == kNullPrice || event.qty <= 0) {
      return reject(ApplyResult::InvalidQuantity, BookState::Corrupt);
    }

    const OrderSlot old = *slot;
    if (!adjust_level(old.side, old.price, -old.qty, -1)) {
      return reject(ApplyResult::InvalidQuantity, BookState::Corrupt);
    }
    if (!adjust_level(event.side, event.price, event.qty, 1)) {
      const bool restored = adjust_level(old.side, old.price, old.qty, 1);
      if (!restored) state_ = BookState::Corrupt;
      return reject(ApplyResult::CapacityExceeded, BookState::Corrupt);
    }

    slot->side = event.side;
    slot->price = event.price;
    slot->qty = event.qty;
    ++stats_.applied;
    return ApplyResult::Applied;
  }

  [[nodiscard]] bool adjust_level(Side side, Price price, Qty qty_delta,
                                  std::int32_t orders_delta) noexcept {
    LevelSlot* slot = find_level(side, price);
    if (slot == nullptr) {
      if (qty_delta <= 0 || orders_delta <= 0) return false;
      slot = find_level_insertion(side, price);
      if (slot == nullptr) return false;
      *slot = LevelSlot{price, qty_delta, static_cast<std::uint32_t>(orders_delta),
                        side, detail::SlotState::Occupied};
      ++level_count_;
      if (level_count_ > stats_.peak_levels) {
        stats_.peak_levels = level_count_;
      }
      update_best_on_add(side, price);
      return true;
    }

    if ((qty_delta < 0 && slot->qty < -qty_delta) ||
        (orders_delta < 0 &&
         slot->order_count < static_cast<std::uint32_t>(-orders_delta))) {
      return false;
    }
    slot->qty += qty_delta;
    if (orders_delta >= 0) {
      slot->order_count += static_cast<std::uint32_t>(orders_delta);
    } else {
      slot->order_count -= static_cast<std::uint32_t>(-orders_delta);
    }

    if (slot->qty == 0 && slot->order_count == 0) {
      const bool was_best = (side == Side::Bid && price == best_bid_) ||
                            (side == Side::Ask && price == best_ask_);
      erase_level(slot);
      --level_count_;
      if (was_best) recompute_best(side);
    } else if (slot->qty <= 0 || slot->order_count == 0) {
      return false;
    }
    return true;
  }

  [[nodiscard]] OrderSlot* find_order(OrderId id) noexcept {
    return const_cast<OrderSlot*>(
        static_cast<const MboBook*>(this)->find_order(id));
  }

  [[nodiscard]] const OrderSlot* find_order(OrderId id) const noexcept {
    std::size_t index = detail::mix64(id) % MaxOrders;
    for (std::size_t probe = 0; probe < MaxOrders; ++probe) {
      const OrderSlot& slot = orders_[index];
      if (slot.state == detail::SlotState::Empty) return nullptr;
      if (slot.state == detail::SlotState::Occupied && slot.id == id) return &slot;
      index = (index + 1) % MaxOrders;
    }
    return nullptr;
  }

  [[nodiscard]] OrderSlot* find_order_insertion(OrderId id) noexcept {
    std::size_t index = detail::mix64(id) % MaxOrders;
    for (std::size_t probe = 0; probe < MaxOrders; ++probe) {
      OrderSlot& slot = orders_[index];
      if (slot.state == detail::SlotState::Empty) return &slot;
      index = (index + 1) % MaxOrders;
    }
    return nullptr;
  }

  [[nodiscard]] LevelSlot* find_level(Side side, Price price) noexcept {
    return const_cast<LevelSlot*>(
        static_cast<const MboBook*>(this)->find_level(side, price));
  }

  [[nodiscard]] const LevelSlot* find_level(Side side, Price price) const noexcept {
    const std::uint64_t key = static_cast<std::uint64_t>(price) ^
                              (side == Side::Ask ? 0x9e3779b97f4a7c15ULL : 0ULL);
    std::size_t index = detail::mix64(key) % MaxLevels;
    for (std::size_t probe = 0; probe < MaxLevels; ++probe) {
      const LevelSlot& slot = levels_[index];
      if (slot.state == detail::SlotState::Empty) return nullptr;
      if (slot.state == detail::SlotState::Occupied && slot.side == side &&
          slot.price == price) {
        return &slot;
      }
      index = (index + 1) % MaxLevels;
    }
    return nullptr;
  }

  [[nodiscard]] LevelSlot* find_level_insertion(Side side, Price price) noexcept {
    const std::uint64_t key = static_cast<std::uint64_t>(price) ^
                              (side == Side::Ask ? 0x9e3779b97f4a7c15ULL : 0ULL);
    std::size_t index = detail::mix64(key) % MaxLevels;
    for (std::size_t probe = 0; probe < MaxLevels; ++probe) {
      LevelSlot& slot = levels_[index];
      if (slot.state == detail::SlotState::Empty) return &slot;
      index = (index + 1) % MaxLevels;
    }
    return nullptr;
  }

  // Linear-probing deletion must repair the following cluster. Leaving
  // tombstones makes long-running add/cancel churn degrade toward O(capacity).
  void erase_order(OrderSlot* slot) noexcept {
    std::size_t scan = static_cast<std::size_t>(slot - orders_.data());
    orders_[scan] = {};
    scan = (scan + 1) % MaxOrders;
    for (std::size_t probe = 0;
         probe + 1 < MaxOrders &&
         orders_[scan].state == detail::SlotState::Occupied;
         ++probe) {
      const OrderSlot moving = orders_[scan];
      orders_[scan] = {};
      OrderSlot* destination = find_order_insertion(moving.id);
      if (destination != nullptr) *destination = moving;
      scan = (scan + 1) % MaxOrders;
    }
  }

  void erase_level(LevelSlot* slot) noexcept {
    std::size_t scan = static_cast<std::size_t>(slot - levels_.data());
    levels_[scan] = {};
    scan = (scan + 1) % MaxLevels;
    for (std::size_t probe = 0;
         probe + 1 < MaxLevels &&
         levels_[scan].state == detail::SlotState::Occupied;
         ++probe) {
      const LevelSlot moving = levels_[scan];
      levels_[scan] = {};
      LevelSlot* destination = find_level_insertion(moving.side, moving.price);
      if (destination != nullptr) *destination = moving;
      scan = (scan + 1) % MaxLevels;
    }
  }

  [[nodiscard]] Level level_at(Side side, Price price) const noexcept {
    if (price == kNullPrice) return {};
    const LevelSlot* slot = find_level(side, price);
    if (slot == nullptr) return {};
    return Level{slot->price, slot->qty, slot->order_count};
  }

  void update_best_on_add(Side side, Price price) noexcept {
    if (side == Side::Bid) {
      if (best_bid_ == kNullPrice || price > best_bid_) best_bid_ = price;
    } else if (best_ask_ == kNullPrice || price < best_ask_) {
      best_ask_ = price;
    }
  }

  void recompute_best(Side side) noexcept {
    Price best = kNullPrice;
    for (const LevelSlot& slot : levels_) {
      if (slot.state != detail::SlotState::Occupied || slot.side != side) continue;
      if (best == kNullPrice || (side == Side::Bid && slot.price > best) ||
          (side == Side::Ask && slot.price < best)) {
        best = slot.price;
      }
    }
    if (side == Side::Bid) best_bid_ = best;
    else best_ask_ = best;
  }

  void clear_storage() noexcept {
    orders_.fill({});
    levels_.fill({});
    order_count_ = 0;
    level_count_ = 0;
    best_bid_ = kNullPrice;
    best_ask_ = kNullPrice;
  }

  [[nodiscard]] ApplyResult reject(ApplyResult result, BookState state) noexcept {
    state_ = state;
    ++stats_.rejected;
    return result;
  }

  std::array<OrderSlot, MaxOrders> orders_{};
  std::array<LevelSlot, MaxLevels> levels_{};
  InstrumentId instrument_id_{};
  BookState state_{BookState::Empty};
  std::uint64_t last_sequence_{};
  Nanos last_event_ts_{};
  Nanos last_recv_ts_{};
  std::size_t order_count_{};
  std::size_t level_count_{};
  Price best_bid_{kNullPrice};
  Price best_ask_{kNullPrice};
  Stats stats_{};
  bool configured_{};
};

[[nodiscard]] constexpr const char* apply_result_name(ApplyResult result) noexcept {
  switch (result) {
    case ApplyResult::Applied: return "applied";
    case ApplyResult::Ignored: return "ignored";
    case ApplyResult::Cleared: return "cleared";
    case ApplyResult::Stale: return "stale";
    case ApplyResult::SequenceGap: return "sequence_gap";
    case ApplyResult::DuplicateOrder: return "duplicate_order";
    case ApplyResult::UnknownOrder: return "unknown_order";
    case ApplyResult::InvalidQuantity: return "invalid_quantity";
    case ApplyResult::CapacityExceeded: return "capacity_exceeded";
    case ApplyResult::UnsupportedTopOfBook: return "unsupported_top_of_book";
  }
  return "unknown";
}

}  // namespace usfq::book
