// SPDX-License-Identifier: MIT
// Deterministic feed->action latency and a fixed-capacity delay line.
//
// WHAT / NE: There is a real, non-zero delay between the moment a strategy *decides*
// (observing a market event) and the moment its order or cancel actually reaches the
// matching engine. During that window the book and the queue move, so a fill computed
// at decision time is dishonestly optimistic. This models the delay as integer
// nanoseconds and provides a `DelayLine` that releases scheduled actions only once the
// replay clock reaches their arrival time — so a backtest submits against the book as
// of (decision_ts + latency), not as of the decision.
//
// @why  Integer-only, allocation-free, deterministic — same discipline as the rest of
//       the engine. Retail order latency (feed -> exchange) is tens to hundreds of
//       microseconds; a cancel that arrives late can leave a resting order exposed to
//       an adverse fill it tried to pull. Both effects only ever make a paper strategy
//       look worse, never better, which is the honest direction for this project.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "usfq/core/types.hpp"

namespace usfq::exec {

// Saturating add on the nanosecond clock: a decision timestamp near INT64_MAX plus a
// latency must not wrap to a negative "arrival in the past".
[[nodiscard]] constexpr Nanos saturating_add_ns(Nanos base, Nanos delay) noexcept {
  const Nanos d = delay < 0 ? 0 : delay;
  if (base > std::numeric_limits<Nanos>::max() - d) {
    return std::numeric_limits<Nanos>::max();
  }
  return base + d;
}

// Feed->action latency. Separate order and cancel legs because a venue's new-order and
// cancel paths differ, and the cancel leg is what governs adverse-selection exposure.
struct LatencyModel {
  Nanos order_ns{0};   // feed observation -> new order reaches the matching engine
  Nanos cancel_ns{0};  // feed observation -> cancel reaches the matching engine

  [[nodiscard]] constexpr Nanos order_arrival(Nanos decision_ts) const noexcept {
    return saturating_add_ns(decision_ts, order_ns);
  }
  [[nodiscard]] constexpr Nanos cancel_arrival(Nanos decision_ts) const noexcept {
    return saturating_add_ns(decision_ts, cancel_ns);
  }
  [[nodiscard]] constexpr bool zero() const noexcept {
    return order_ns <= 0 && cancel_ns <= 0;
  }
};

// A fixed-capacity queue of payloads, each stamped with an arrival timestamp. As the
// replay clock advances, `try_release(now)` hands back due payloads in arrival-time
// order, ties broken by insertion order (FIFO) — fully deterministic. Used to defer an
// order/cancel submission until the clock reaches its arrival time.
template <typename Payload, std::size_t Capacity>
class DelayLine {
  static_assert(Capacity >= 1);

 public:
  [[nodiscard]] bool push(Nanos arrival_ts, const Payload& payload) noexcept {
    if (size_ >= Capacity) return false;
    std::size_t slot = 0;
    while (slot < Capacity && entries_[slot].occupied) ++slot;
    if (slot == Capacity) return false;  // unreachable while size_ is honest.
    entries_[slot] = Entry{arrival_ts, next_seq_++, payload, true};
    ++size_;
    return true;
  }

  // If any payload has arrival_ts <= now, remove and return the earliest one (by
  // arrival_ts, then insertion order) via `out` and return true. Otherwise false.
  [[nodiscard]] bool try_release(Nanos now, Payload& out) noexcept {
    std::size_t best = Capacity;
    for (std::size_t i = 0; i < Capacity; ++i) {
      const Entry& e = entries_[i];
      if (!e.occupied || e.arrival_ts > now) continue;
      if (best == Capacity || e.arrival_ts < entries_[best].arrival_ts ||
          (e.arrival_ts == entries_[best].arrival_ts &&
           e.seq < entries_[best].seq)) {
        best = i;
      }
    }
    if (best == Capacity) return false;
    out = entries_[best].payload;
    entries_[best] = Entry{};
    --size_;
    return true;
  }

  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  [[nodiscard]] bool full() const noexcept { return size_ >= Capacity; }

  void clear() noexcept {
    entries_.fill({});
    size_ = 0;
    next_seq_ = 0;
  }

 private:
  struct Entry {
    Nanos arrival_ts{};
    std::uint64_t seq{};
    Payload payload{};
    bool occupied{};
  };

  std::array<Entry, Capacity> entries_{};
  std::size_t size_{};
  std::uint64_t next_seq_{};
};

}  // namespace usfq::exec
