# Microbenchmark

`usfq_bench` measures the two hottest in-process operations — an MBO book
add+cancel round trip and a risk-gateway authorize+release round trip — and reports
p50/p99/p99.9 latency. It exists to catch performance regressions, **not** to make a
wire-latency claim.

## Method

- 200,000 iterations per operation after a two-order warm-up book.
- Book path: `apply(Add)` then `apply(Cancel)` of a fresh order at a non-touch level,
  timed together with `std::chrono::steady_clock`.
- Risk path: `authorize()` then `release()` of one IOC order against a fixed two-sided
  BBO, with synthetic monotonic timestamps that exercise the rate-limit ring.
- Percentiles come from the fixed-capacity `LatencyRecorder`; each sample includes the
  two `steady_clock::now()` calls, so a few ns of clock overhead is inside every number.

Run it:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DUSFQ_WARNINGS_AS_ERRORS=ON
cmake --build build --target usfq_bench
./build/usfq_bench
```

## Measured (Apple M1, Darwin 24.6.0 arm64, Release, 3 runs)

| Operation                | p50 (ns) | p99 (ns) | p99.9 (ns) |
|--------------------------|---------:|---------:|-----------:|
| book add + cancel        | 42       | 42–84    | 84–125     |
| risk authorize + release | 41–42    | 42       | 83–125     |

The p50s are stable at ~42 ns; the p99/p99.9 vary by one or two clock quanta between
runs on a non-isolated laptop.

## Non-claims

These are **in-process, single-threaded, warm-cache steady-clock samples on a shared
laptop with no core isolation and no CPU pinning.** They are not:

- wire-to-wire or tick-to-trade latency;
- a service-level guarantee;
- measured under realistic book depth, contention, or memory pressure.

The P1 live-readiness gate still requires a Release benchmark on **isolated cores**
with documented tail behavior, plus hardware/PTP timestamps before any external
latency claim, and capacity sizing from **real peak MBO captures** with ≥2×
headroom. See [`LIVE_READINESS.md`](LIVE_READINESS.md).
