// SPDX-License-Identifier: MIT
// usfq — US Futures Quant · core lock-free SPSC ring buffer
//
// WHAT / NE: Bounded, wait-free, single-producer / single-consumer queue. The ONLY
// sanctioned way to move data between hot-path threads (feed handler → strategy →
// OMS). No mutex, no malloc, no OS context switch.
//
// @why  On the hot path a mutex is forbidden: even uncontended it costs ~20 ns and,
//       worse, makes tail latency (p99.9) unpredictable. This ring uses one acquire
//       load and one release store per operation — no locks. head_ (consumer) and
//       tail_ (producer) live on SEPARATE cache lines so the two threads never
//       invalidate each other's cache line (false sharing), which is the classic
//       silent latency killer in a naive ring.
//
// @why  Capacity is a compile-time power of two so `& (Capacity-1)` replaces a
//       modulo (division) on every push/pop. The buffer is a fixed std::array —
//       allocated once, never resized, zero heap traffic while trading.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <new>
#include <type_traits>

#include "usfq/core/types.hpp"

namespace usfq {

template <class T, std::size_t Capacity>
class SpscRing {
  static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be a power of two");
  static_assert(Capacity >= 2, "Capacity must be >= 2");
  static_assert(std::is_trivially_copyable_v<T>,
                "SpscRing element must be trivially copyable (POD on the hot path)");

 public:
  //! Producer side. Returns false if the ring is full (caller decides: drop + count,
  //! or spin). One slot is always left empty to distinguish full from empty.
  [[nodiscard]] bool push(const T& value) noexcept {
    const std::size_t tail = tail_.load(std::memory_order_relaxed);
    const std::size_t next = (tail + 1) & kMask;
    // acquire: we must see the consumer's latest head before deciding "full".
    if (next == head_.load(std::memory_order_acquire)) return false;  // full
    buffer_[tail] = value;
    // release: publish the write so the consumer's acquire-load of tail sees it.
    tail_.store(next, std::memory_order_release);
    return true;
  }

  //! Consumer side. Returns false if the ring is empty.
  [[nodiscard]] bool pop(T& out) noexcept {
    const std::size_t head = head_.load(std::memory_order_relaxed);
    if (head == tail_.load(std::memory_order_acquire)) return false;  // empty
    out = buffer_[head];
    head_.store((head + 1) & kMask, std::memory_order_release);
    return true;
  }

  //! Approximate count — safe to read from either thread, exact from neither.
  [[nodiscard]] std::size_t size_approx() const noexcept {
    const std::size_t t = tail_.load(std::memory_order_acquire);
    const std::size_t h = head_.load(std::memory_order_acquire);
    return (t - h) & kMask;
  }

  [[nodiscard]] static constexpr std::size_t capacity() noexcept { return Capacity - 1; }

 private:
  static constexpr std::size_t kMask = Capacity - 1;

  // head_ and tail_ on separate cache lines → no false sharing between threads.
  alignas(kCacheLine) std::atomic<std::size_t> head_{0};  // consumer owns
  alignas(kCacheLine) std::atomic<std::size_t> tail_{0};  // producer owns
  alignas(kCacheLine) std::array<T, Capacity> buffer_{};
};

}  // namespace usfq
