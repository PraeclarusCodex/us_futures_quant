# usfq — Roadmap & Agent Handoff (US Futures Quant Engine)

Mission control for building an **HFT-quality C++20 US-futures engine**. Read before
starting, update before stopping. Two agents (Claude ↔ Codex) collaborate; one task,
one owner, clean handoff.

---

## 1. Vision & honest reality
- **Goal:** institutional-grade C++ engineering (Jump/Optiver/Tower patterns) that an
  **individual** can actually build and run.
- **Reality:** true µs-HFT needs exchange colocation + kernel-bypass NICs — not available
  to an individual. So: build to **HFT-quality standards**, operate at **MFT / stat-arb /
  cross-market** frequency (ms–s). This is genuinely tradeable AND is the exact portfolio
  that gets you hired by the firms that *do* have colo. The #1 quant-dev interview task is
  "implement an order book from scratch" — this repo is that, done right.

## 2. Architecture (the professional pipeline)
```
Databento GLBX.MDP3 (CME MDP 3.0) ─► SBE decode (zero-copy) ─► lock-free SPSC ring
   ─► MBO/L3 order book + OFI ─► strategy (hot path, zero-alloc)
   ─► pre-trade RiskGateway (sub-µs) ─► OMS / FIX (iLink3 or retail API) ─► exchange
```
Hot-path rules: integer math, zero allocation (pools + `std::array`), lock-free SPSC,
`alignas(64)` (no false sharing), **backtest == live** (one code path).

## 3. Data unlock (the individual's key)
- **Databento GLBX.MDP3** — CME MDP 3.0 historical **+** live, **C++ client**, retail
  ($125 free credits), and *market replay uses the same interfaces as live* → maps onto
  our single `IFeed`. This is how an individual gets real CME data without colo.
- **SBE decode:** generate the C++ decoder from CME's SBE schema with **Real Logic
  `simple-binary-encoding`** (never hand-write; zero-copy). Reference: `parthokunda/
  MDP-Order-Book-Generator`.

## 4. Task backlog (phased)
> Priority 🥇 highest → 🥉 later. Each task has a clear "done" + is independently testable.

### Phase 0 — Core foundation
| ID | Task | Done | Prio | Status | Owner |
|---|---|---|---|---|---|
| C0 | Types + lock-free SpscRing | verified via smoke test | 🥇 | **DONE ✓** | Claude |
| C1 | Memory pool + object pool (zero-alloc hot path) | pool test + no-alloc assert | 🥇 | todo | — |
| C2 | Clock + per-stage latency recorder (ns) | latency test | 🥇 | todo | — |

### Phase 1 — Market data
| ID | Task | Done | Prio | Status | Owner |
|---|---|---|---|---|---|
| M0 | `IFeed` abstraction (replay == live) + normalized event types | interface + mock feed test | 🥇 | todo | — |
| M1 | Databento client integration (historical DBN + live) | pull 1 day of ES, iterate | 🥇 | todo | — |
| M2 | SBE decoder (Real Logic gen from CME schema) | decode known-answer msg | 🥇 | todo | — |
| M3 | PCAP/DBN replay harness (byte-exact) | deterministic replay hash | 🥈 | todo | — |

### Phase 2 — Order book & signals
| ID | Task | Done | Prio | Status | Owner |
|---|---|---|---|---|---|
| B0 | **MBO/L3 order book** (per-order, fixed arrays) | rebuild book from feed, known-answer | 🥇 | todo | — |
| B1 | Order Flow Imbalance (OFI) signal | OFI matches reference calc | 🥇 | todo | — |
| B2 | Top-of-book + BBO + spread analytics | test | 🥈 | todo | — |

### Phase 3 — Strategy, risk, execution
| ID | Task | Done | Prio | Status | Owner |
|---|---|---|---|---|---|
| S0 | Strategy interface + a stat-arb / calendar-spread example | backtest P&L | 🥇 | todo | — |
| R0 | Pre-trade RiskGateway (size/position/price-collar/drawdown/kill) | sub-µs, known-answer | 🥇 | todo | — |
| X0 | OMS + FIX order entry (QuickFIX → custom); testnet first | order lifecycle test | 🥈 | todo | — |

### Phase 4 — Cross-market & vol (leverages options background)
| ID | Task | Done | Prio | Status | Owner |
|---|---|---|---|---|---|
| V0 | Implied-vol surface + option greeks | known-answer greeks | 🥉 | todo | — |
| V1 | Cross-market / vol-arb engine (leg-risk aware, delta-neutral) | backtest | 🥉 | todo | — |

## 5. Current state — YOU ARE HERE
- **Phase 0.** C0 (core) **DONE & verified**: `types.hpp`, `spsc_ring.hpp` — smoke test
  passes (single-thread FIFO + 2M-item two-thread lock-free correctness).
- **Next:** C1 (memory pool) or jump to **M0 (`IFeed`)** to unblock the Databento path.
- Build is dependency-free; verify any core file with a single `clang++` compile
  (see README) — **no FetchContent storm** (deliberate, machine-friendly).

## 6. Golden rules (from the sister project's hard lessons)
1. **Commit before handoff.** No uncommitted WIP left for the other agent to clobber.
2. **One build/test at a time.** Never run two `ctest`/builds concurrently.
3. **Branch per task** (`feat/<id>-...`); no merge without green CI.
4. **Nothing is "done" until built + tested.** Prefer the standalone `clang++` verify for
   core files (light) over the full build on a constrained machine.
5. **Never commit market data** (Databento is licensed; large) — `.gitignore` covers it.

## 7. Handoff log (append-only, newest first)
- **2026-07-28 · Claude · [C0]** Project bootstrapped: structure, CMake (dependency-free
  tests), CI, README, this roadmap. **C0 core done & verified** — `types.hpp` +
  `spsc_ring.hpp`, smoke test green (2M-item two-thread lock-free).
  → **Next (Codex):** M0 `IFeed` + mock feed, then M1 Databento client. · **Build:** core
  verified via direct clang++ compile (machine too constrained for full CMake+FetchContent).

## Sources
Databento GLBX.MDP3 (databento.com/datasets/GLBX.MDP3) · Databento backtest==live
(databento.com/blog/backtesting-market-replay) · CME MDP 3.0 SBE (CME confluence wiki) ·
Real Logic simple-binary-encoding · parthokunda/MDP-Order-Book-Generator ·
*Developing High-Frequency Trading Systems* (Donadio/Ghosh/Rossier).
