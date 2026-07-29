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
| M1 | Official Databento DBN historical adapter | mapper test done; real licensed file needed | PARTIAL |
| M2 | Official Databento live adapter | snapshot/replay/reconnect soak | P0 TODO |
| M3 | Direct CME UDP/SBE adapter | A/B arbitration + recovery + schema test | LATER |
| B0 | Fixed-capacity MBO order book + BBO | add/cancel/modify/clear/capacity semantics | DONE |
| B1 | Snapshot, `F_LAST`, bad-book, stale handling | filtered/snapshot/gap tests | DONE |
| B2 | Order-flow imbalance | known-answer contribution | DONE |
| B3 | FIFO priority/queue position | real CME/DBN queue test | TODO |

### Phase 2 — strategy, risk, execution

| ID | Deliverable | Evidence | Status |
|---|---|---|---|
| S0 | Calendar-spread example | entry/exit end-to-end scenario | DONE (mechanical only) |
| S1 | Research/calibration SDK | features/signals tested; real walk-forward + costs pending | PARTIAL |
| R0 | Mandatory pre-trade gateway | size/position/working/collar/stale/rate/kill tests | DONE |
| R1 | Instrument/margin/session risk | definitions + daily limits + exchange states | P0 TODO |
| X0 | Deterministic IOC paper OMS | partial/full/cancel reports + P&L | DONE |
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
| O-UI2 | Local control panel (`tools/usfq_control.py` + `ui/control.html`) — real RUN loop | verified: POST /run executes `usfq_replay` locally and returns the run JSON; /status shows masked token env + binary. Persistent live-session control (start/stop/flatten of a running engine) pending the live engine | PARTIAL |
| P0 | Release microbenchmarks | local M1 process-level baseline recorded; isolated-core benchmark pending | PARTIAL |
| P1 | CPU pinning/NUMA/PTP | measured improvement and hardware timestamps | LATER |

## Next implementation order

1. Finish M1 with a licensed local MBO known-answer fixture (never committed);
   the optional official `DbnStore` adapter and mapper test are implemented.
2. M2: live client adapter reusing the exact DBN-to-`MboEvent` mapper.
3. B3: preserve queue priority for passive fill/queue research.
4. S1: load contract-specific daily/intraday bars into the implemented
   context/microstructure/long-signal layer, then run walk-forward research
   with fees, slippage, roll, and impact.
5. Integrate X2 with a certified broker snapshot/resend contract and durable
   audit journal; simulation components are complete.

Live work must follow every P0 gate in `LIVE_READINESS.md`.
