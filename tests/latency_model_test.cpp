// SPDX-License-Identifier: MIT
#include <cstdio>
#include <limits>

#include "test_support.hpp"
#include "usfq/exec/latency_model.hpp"

namespace {

using usfq::Nanos;
using usfq::exec::DelayLine;
using usfq::exec::LatencyModel;
using usfq::exec::saturating_add_ns;

}  // namespace

int main() {
  using usfq::test::check;
  std::printf("LatencyModel tests\n");

  // ------------------------------------------------------------------
  // Saturating clock arithmetic and arrival computation.
  {
    check(saturating_add_ns(1000, 250) == 1250, "saturating add is plain add in range");
    check(saturating_add_ns(1000, -5) == 1000, "negative delay is treated as zero");
    check(saturating_add_ns(std::numeric_limits<Nanos>::max(), 10) ==
              std::numeric_limits<Nanos>::max(),
          "add saturates at INT64_MAX instead of wrapping");

    LatencyModel model{/*order_ns=*/50'000, /*cancel_ns=*/80'000};
    check(model.order_arrival(1'000'000) == 1'050'000, "order arrival adds order leg");
    check(model.cancel_arrival(1'000'000) == 1'080'000, "cancel arrival adds cancel leg");
    check(!model.zero(), "a non-zero model reports non-zero");
    check(LatencyModel{}.zero(), "the default model is zero-latency");
  }

  // ------------------------------------------------------------------
  // DelayLine releases due payloads in arrival-time order, ties by insertion (FIFO).
  {
    DelayLine<int, 8> line;
    check(line.empty(), "new delay line is empty");
    check(line.push(200, 20), "push arrival 200");
    check(line.push(100, 10), "push arrival 100");
    check(line.push(200, 21), "push arrival 200 again (later insertion)");
    check(line.push(300, 30), "push arrival 300");
    check(line.size() == 4, "four scheduled payloads");

    int out = -1;
    check(!line.try_release(99, out), "nothing due before the earliest arrival");
    check(line.try_release(150, out) && out == 10, "earliest arrival releases first");
    check(!line.try_release(150, out), "no further payload is due at 150");

    check(line.try_release(250, out) && out == 20, "tie broken by insertion order (20)");
    check(line.try_release(250, out) && out == 21, "then the later same-arrival (21)");
    check(!line.try_release(250, out), "arrival 300 is not due yet at 250");
    check(line.try_release(1'000, out) && out == 30, "final payload released once due");
    check(line.empty(), "delay line drained");
  }

  // ------------------------------------------------------------------
  // Capacity is fixed and fails closed; slots are reused after release.
  {
    DelayLine<int, 2> line;
    check(line.push(10, 1), "push 1 of 2");
    check(line.push(20, 2), "push 2 of 2");
    check(line.full(), "line is full at capacity");
    check(!line.push(30, 3), "a push beyond capacity fails closed");

    int out = -1;
    check(line.try_release(10, out) && out == 1, "release frees a slot");
    check(line.push(30, 3), "the freed slot accepts a new payload");
    check(line.try_release(100, out) && out == 2, "remaining older payload first");
    check(line.try_release(100, out) && out == 3, "then the newly added payload");
    check(line.empty(), "drained again");
  }

  return usfq::test::finish();
}
