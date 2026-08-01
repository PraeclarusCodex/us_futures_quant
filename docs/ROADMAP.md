# usfq roadmap

Mission: build an HFT-quality C++ US-futures platform that an individual can
operate honestly at MFT/stat-arb frequency. This is a build plan, not a promise
of profitable or error-free trading.

## Architecture

```text
Databento DBN historical/live ─┐
                               ├─> normalized MboEvent -> fixed MBO book -> signals
Direct CME UDP + generated SBE ┘                         -> mandatory risk
                                                           -> paper/broker OMS
```

Databento DBN and direct CME SBE are alternative adapters. The direct CME path
also requires redundant feed arbitration and recovery; it is not needed behind
the Databento client.

## Status board

### Phase 0 — deterministic core

| ID | Deliverable | Evidence | Status |
|---|---|---|---|
| C0 | Integer types + lock-free SPSC | 2M two-thread ordered transfer | DONE |
| C1 | Fixed object pool | capacity/reuse/foreign-pointer tests | DONE |
| C2 | Fixed latency telemetry | known-answer stats + engine coverage | DONE |
| C3 | Strict validated config | load/fail-closed tests | DONE |

### Phase 1 — data and book

| ID | Deliverable | Evidence | Status |
|---|---|---|---|
| M0 | Replay/live feed boundary + normalized POD | array/CSV parity tests | DONE |
| M1 | Official Databento DBN historical adapter | DONE: 15,962,987-record ESU6/ESZ6 merged replay validated (healthy, size/SHA-256 + DBN metadata checked); mapper hardened against undefined price | DONE |
| M2 | Official Databento live adapter | snapshot/replay/reconnect soak | P0 TODO |
| M3 | Direct CME UDP/SBE adapter | A/B arbitration + recovery + schema test | LATER |
| B0 | Fixed-capacity MBO order book + BBO | add/cancel/modify/clear/capacity semantics | DONE |
| B1 | Snapshot, `F_LAST`, bad-book, stale handling | filtered/snapshot/gap tests | DONE |
| B2 | Order-flow imbalance | known-answer contribution | DONE |
| B3 | FIFO priority/queue position | integer-only price-time queue model (`exec/passive_queue.hpp`) done, grounded in the real GLBX Trade→Fill→Cancel triple + 55-check test; seating it in a live paper run awaits a maker strategy (the current example is a taker) | MODEL DONE |

### Phase 2 — strategy, risk, execution

| ID | Deliverable | Evidence | Status |
|---|---|---|---|
| S0 | Calendar-spread example | entry/exit end-to-end scenario | DONE (mechanical only) |
| S1 | Research/calibration SDK | features/signals tested; validated contract reference + commission/slippage cost model + MANDATORY family-wise significance gate now bound (real data still NO-TRADE); closed-round-trip Sharpe/Sortino/drawdown/win-rate/profit-factor/CVaR present; roll-adjusted continuous data, confidence intervals, and unified backtest pipeline pending | PARTIAL |
| R0 | Mandatory pre-trade gateway | size/position/working/collar/stale/rate/kill tests | DONE |
| R1 | Instrument/margin/session risk | definitions + daily limits + exchange states | P0 TODO |
| X0 | Deterministic IOC paper OMS | partial/full/cancel, validated aggregate depth sweep, exact per-level cash/VWAP, P&L | DONE |
| X1 | Broker/FCM simulator adapter | full lifecycle/reject/reconnect tests | DONE (SIM) |
| X2 | Reconciliation + persistent IDs | simulator restart/duplicate/locked-ID tests done; real broker mapping pending | PARTIAL |
| X3 | Live broker adapter | certification evidence; live gate review | LOCKED |

### Phase 3 — operations and performance

| ID | Deliverable | Evidence | Status |
|---|---|---|---|
| O0 | JSON run summary + fail-closed exits | sample CLI known answer | DONE |
| O1 | Structured audit/metrics/alerts | soak dashboard + incident test | TODO |
| O2 | Capture hashing and reproducibility manifest | one-command evidence bundle | TODO |
| O-UI | Operator UI (offline) — config console + run monitor (`ui/`) | console defaults reproduce `paper.conf` 16/16; monitor renders the run JSON; both theme-aware | DONE |
| O-UI2 | Local control panel (`tools/usfq_control.py` + `ui/control.html`) — real RUN loop | POST /run executes `usfq_replay` locally; now selects the DBN build for `.dbn` input, accepts two inputs + cost keys, and renders a persistent per-fill trade blotter with gross/commission/slippage/net. Persistent live-session control pending the live engine | PARTIAL |
| P0 | Release microbenchmarks | local M1 process-level baseline recorded + documented in `docs/BENCHMARK.md`; isolated-core benchmark pending | PARTIAL |
| P1 | CPU pinning/NUMA/PTP | measured improvement and hardware timestamps | LATER |

## Next implementation order (edge-first)

M1 (historical DBN) is done. The sequence is deliberately edge-first: do not build
the live/broker plumbing before a validated edge exists.

1. **Research/backtest apparatus (S1).** Roll-adjusted continuous data, a unified
   event-driven research engine over the context/microstructure/long-setup layers,
   nested walk-forward, full metrics (Sharpe, drawdown, tail loss, turnover,
   confidence intervals), 2× cost stress. Gate: is there an edge? The significance
   gate is already mandatory. **Run:** `tools/edge_search.sh` searches a pre-registered
   rule family (drift-adjusted, Bonferroni-corrected) over the licensed daily and
   minute ES bars — **0 candidates survive at either frequency → firm NO-TRADE** on all
   available data. Finding an edge now needs NEW licensed data + new hypotheses.
2. **Execution realism (B3/X-fill).** Primitives built and tested: FIFO queue
   position (`exec/passive_queue.hpp`) and feed→order/cancel latency +
   deferred-submit delay line (`exec/latency_model.hpp`). **Latency is now wired into
   the taker run** (`feed_to_order_latency_ns`): the real ESU6/ESZ6 spread legs out
   under a realistic 100us delay (leg-execution failure), reinforcing NO-TRADE. Still
   open: (b) a *maker* OMS/strategy path that consumes the queue model; then market
   impact and calendar-spread combo atomicity — so backtest P&L is trustworthy.
3. **M2 live adapter** (only if an edge is promising): snapshot/heartbeat/reconnect/
   intraday-replay/symbol-remap/status, reusing the exact DBN→`MboEvent` mapper.
4. **X2/X3 IBKR Paper adapter**: TWS callbacks, order-ID reconciliation, pacing
   (≤50 msg/s → MFT), durable execution journal, paper/live isolation.
5. **Paper soak** across rolls/maintenance/reconnect + fault injection.
6. **R1 production risk + O1 ops**: margin/notional/halt/session/expiry, independent
   kill, audit journal, metrics, alerts, watchdog.

Live work must follow every P0 gate in `LIVE_READINESS.md`; no live authorization
until all P0 evidence is complete.
