# usfq — US Futures Quant Engine

An HFT-quality C++20 trading engine for **US futures (CME/CBOT/NYMEX/COMEX)**, built to
institutional engineering standards but realistic for an individual: **HFT-grade
architecture operated at MFT / stat-arb / cross-market frequency.**

> Design intent, data plan and the full task roadmap: **[docs/ROADMAP.md](docs/ROADMAP.md)**.

## Principles (the non-negotiables)
- **Integer math only on the hot path** — prices/sizes as `int64`, never float. Exact,
  reproducible backtest == live.
- **Zero allocation on the hot path** — memory pools, fixed `std::array`, no `malloc`/`new`.
- **Lock-free** inter-thread comms — SPSC ring buffers, no mutex on the hot path.
- **Cache-aware** — `alignas(64)`, no false sharing.
- **Backtest == live** — one code path for historical replay and live (the Databento model).
- **Nothing is "working" until it is built and tested.**

## Build & test
The build is **dependency-free** (no Boost/OpenSSL, no FetchContent) — just a C++20 toolchain:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Any single core test also compiles standalone (useful on constrained machines):
```bash
clang++ -std=c++20 -O2 -Wall -Wextra -pthread tests/smoke_core.cpp -Iinclude -o /tmp/smoke && /tmp/smoke
```

## Layout
```
include/usfq/
  core/    types (int64 price/qty), lock-free SpscRing, (pool, clock, latency — WIP)
  md/      IFeed abstraction, Databento/SBE feed adapter (WIP)
  book/    MBO/L3 order book + Order Flow Imbalance (WIP)
src/       compiled units (as the engine grows)
tests/     self-contained test binaries (no framework dependency)
docs/      ROADMAP + architecture
```

## Status
- ✅ **T0 core** — `types.hpp`, `spsc_ring.hpp` implemented and **verified** (single-thread
  FIFO + a 2M-item two-thread lock-free correctness test pass).
- ▶️ Next: `md/IFeed` + Databento/SBE feed adapter, then the MBO order book.

See [docs/ROADMAP.md](docs/ROADMAP.md) for the phased plan and how Claude ↔ Codex hand off.
