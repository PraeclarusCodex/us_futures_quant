// SPDX-License-Identifier: MIT
// usfq — self-contained core smoke test.
//
// No test framework on purpose: compiles and runs with a single
//   clang++ -std=c++20 -O2 -Wall -Wextra -pthread tests/smoke_core.cpp -Iinclude
// so the core primitives can be verified without the full CMake/FetchContent build.
// The real suite (GoogleTest via CMake) mirrors these cases.

#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

#include "usfq/core/spsc_ring.hpp"
#include "usfq/core/types.hpp"

namespace {

int g_failures = 0;

void check(bool cond, const char* what) {
  if (cond) {
    std::printf("  ok  : %s\n", what);
  } else {
    std::printf("  FAIL: %s\n", what);
    ++g_failures;
  }
}

// A trivially-copyable POD, like a normalized market event on the hot path.
struct Tick {
  usfq::Nanos ts;
  usfq::Price px;
  usfq::Qty qty;
  std::uint64_t seq;
};

void test_types() {
  std::printf("[types]\n");
  check(usfq::opposite(usfq::Side::Bid) == usfq::Side::Ask, "opposite(Bid)==Ask");
  check(usfq::opposite(usfq::Side::Ask) == usfq::Side::Bid, "opposite(Ask)==Bid");
  check(usfq::opposite(usfq::Side::None) == usfq::Side::None,
        "opposite(None)==None");
  check(sizeof(Tick) == 32, "Tick is 32 bytes (fits in half a cache line)");
}

void test_ring_single_thread() {
  std::printf("[spsc single-thread]\n");
  usfq::SpscRing<int, 8> ring;  // usable capacity = 7
  check(ring.capacity() == 7, "capacity()==Capacity-1");

  int out = -1;
  check(!ring.pop(out), "pop on empty returns false");

  bool all_pushed = true;
  for (int i = 0; i < 7; ++i) all_pushed &= ring.push(i);
  check(all_pushed, "push 7 items into capacity-7 ring");
  check(!ring.push(999), "push on full returns false");

  bool order_ok = true;
  for (int i = 0; i < 7; ++i) {
    order_ok &= ring.pop(out);
    order_ok &= (out == i);
  }
  check(order_ok, "FIFO order preserved");
  check(!ring.pop(out), "empty again after draining");
}

// The real correctness test: a producer and a consumer on two threads. If the
// acquire/release memory ordering is wrong, this either loses/reorders items or
// (under a sanitizer) reports a data race.
void test_ring_two_threads() {
  std::printf("[spsc two-thread]\n");
  constexpr std::uint64_t N = 2'000'000;
  usfq::SpscRing<Tick, 1024> ring;

  std::atomic<bool> start{false};
  std::uint64_t consumed = 0;
  std::uint64_t checksum = 0;

  std::thread consumer([&] {
    while (!start.load(std::memory_order_acquire)) {}
    Tick t{};
    while (consumed < N) {
      if (ring.pop(t)) {
        // seq must arrive strictly in order 0,1,2,...
        if (t.seq != consumed) { ++g_failures; }
        checksum += t.px;
        ++consumed;
      }
    }
  });

  std::thread producer([&] {
    start.store(true, std::memory_order_release);
    for (std::uint64_t i = 0; i < N; ++i) {
      Tick t{static_cast<usfq::Nanos>(i), static_cast<usfq::Price>(i), 1, i};
      while (!ring.push(t)) { /* full → spin (backtest); live would drop+count */ }
    }
  });

  producer.join();
  consumer.join();

  check(consumed == N, "consumed exactly N items");
  // sum of px (== i) for i in [0,N) = N*(N-1)/2
  const std::uint64_t expected = N * (N - 1) / 2;
  check(checksum == expected, "checksum matches (no loss/duplication/reorder)");
}

}  // namespace

int main() {
  std::printf("usfq core smoke test\n");
  test_types();
  test_ring_single_thread();
  test_ring_two_threads();
  if (g_failures == 0) {
    std::printf("\nALL PASSED\n");
    return 0;
  }
  std::printf("\n%d FAILURE(S)\n", g_failures);
  return 1;
}
