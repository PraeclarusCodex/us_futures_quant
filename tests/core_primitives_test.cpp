// SPDX-License-Identifier: MIT
#include <cstdio>

#include "test_support.hpp"
#include "usfq/core/latency.hpp"
#include "usfq/core/object_pool.hpp"

namespace {

struct Message {
  std::uint64_t sequence{};
  std::int64_t value{};
};

}  // namespace

int main() {
  using usfq::test::check;
  std::printf("core primitive tests\n");

  usfq::ObjectPool<Message, 4> pool;
  Message* slots[4]{};
  for (auto& slot : slots) slot = pool.acquire();
  check(pool.in_use() == 4, "pool accounts for all acquired slots");
  check(pool.acquire() == nullptr, "pool reports capacity without allocating");
  slots[2]->sequence = 42;
  check(pool.release(slots[2]), "pool releases owned slot");
  Message* reused = pool.acquire();
  check(reused == slots[2] && reused->sequence == 0, "pool reuses and resets slot");
  check(!pool.release(reinterpret_cast<Message*>(0x1)), "pool rejects foreign pointer");

  usfq::LatencyRecorder<8> latency;
  latency.record(10);
  latency.record(30);
  latency.record(20);
  check(latency.total_count() == 3, "latency recorder counts samples");
  check(latency.min_nanos() == 10 && latency.max_nanos() == 30,
        "latency recorder tracks extrema");
  check(latency.mean_nanos() == 20, "latency recorder mean known answer");
  check(latency.percentile(0.5) == 20, "latency recorder median known answer");

  return usfq::test::finish();
}
