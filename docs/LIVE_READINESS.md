# Live readiness gates

Status: **REPLAY/PAPER ONLY — LIVE LOCKED**

## P0 gates (all required)

- [x] Official Databento C++ DBN historical adapter against a licensed real MBO
      known-answer file. (15,962,987-record ESU6/ESZ6 merged replay completed
      healthy; package size/SHA-256 and DBN metadata were verified.)
- [ ] Official Databento live adapter using the same normalization function.
- [ ] Snapshot/recovery test, `F_LAST`, `F_MAYBE_BAD_BOOK`, heartbeat, reconnect,
      weekly-session replay, and symbol-remap handling. (Book-level `F_LAST`,
      `F_MAYBE_BAD_BOOK`, snapshot, sequence-wrap, stale, and clear-recovery have
      known-answer tests; the replay engine now has end-to-end tests that a bad-book
      gap faults `BookRejected` and latches the kill, an out-of-range instrument
      faults `InvalidInstrument`, and a fresh engine rebuilds healthily from a
      snapshot. Heartbeat, reconnect, weekly-session replay, and symbol-remap require
      the live adapter and remain.)
- [ ] Real contract definitions: tick, multiplier, expiry, trading hours, price
      limits, roll rule, and compact-ID mapping. (A validated header-only reference
      `include/usfq/ref/instrument_ref.hpp` now encodes the CME equity-index family
      — ES/MES, NQ/MNQ, YM/MYM, RTY/M2K — with tick in the 1e-9 price scale, USD
      point value in cents, quarterly month codes, third-Friday expiry, the 8-day
      liquidity roll convention, circuit-breaker price-limit bands, and raw
      contract-symbol parse/format, cross-checked against the ES DBN definition tick
      and covered by known-answer tests. The runtime config now optionally binds its
      compact instruments to a reference product (`contract_product`) and fails
      closed if `tick_size_raw` disagrees with the reference tick. Holiday-adjusted
      expiry, per-leg distinct products, and non-equity-index products remain. Trading
      hours live in the session clock.)
- [ ] Strategy trained/calibrated out of sample with fees, spread, slippage,
      impact, queue assumptions, roll, and data-snooping controls.
      (Deterministic technical/microstructure features and three long-only
      signal families have known-answer tests. Licensed five-year daily,
      one-year minute, and statistics context now has an overlap-purged,
      next-bar-open diagnostic plus a session-aware blocked walk-forward with
      20-bar embargo. Minute data classified as 99,029 RTH and 255,107 ETH
      bars; none of the three Daily or five-per-session folds selected a model
      after observation and provisional 1-point cost gates. The fixed-spec OOS
      matrix was cost-negative for every RTH/ETH setup and horizon.
      An integer additive back-adjuster `include/usfq/research/roll_adjust.hpp` now
      removes front-month roll jumps from a continuous series while preserving
      intra-contract returns (wiring it into the feature pipeline remains). Cost-stress
      monotonicity is tested: raising the round-trip cost never selects more folds, so
      a cost-fragile edge un-selects (2x stress holds; the real gate is already 0 at
      1x). Parameter-neighborhood stability, real cost/fill modeling of the strategy
      itself, and MBO confirmation remain. A data-snooping control
      `include/usfq/research/multiple_testing.hpp` adds an integer-only,
      Bonferroni-corrected binomial sign test. It is now MANDATORY in the research
      pipeline: `PurgedWalkForwardEvaluator` requires a fold to clear both the
      cost-stressed expectancy and the 5% family-wise significance bar before it is
      selected, and `usfq_context_report` enables it. On the real minute data both
      RTH and ETH still select zero folds, so the NO-TRADE decision holds under the
      stricter gate. The paper OMS now consumes validated aggregate depth best-first
      up to the IOC limit, accounts exact per-level cash, and models fees/slippage.
      The calendar example still submits touch-priced orders, so it pays the spread.
      Configurable per-contract commission (`commission_per_contract_raw`) and adverse
      slippage (`slippage_per_contract_raw`) make marked P&L net of costs, and replay
      JSON reports gross, commission, slippage, and net. On the real ESU6/ESZ6 capture the
      illustrative calendar spread is gross −$1,762.50, and −$2,422.50 net of a
      $2.50/contract commission and one-tick slippage — no edge. Market impact,
      passive FIFO queue position, latency, and a calibrated out-of-sample strategy
      remain.)
- [x] Deterministic broker/FCM simulator with fixed-capacity full order state
      machine and failure-matrix tests.
- [ ] Startup and continuous reconciliation for orders, fills, positions, cash,
      and sequence/session state. (Implemented against the simulator; real
      broker snapshot mapping and certification remain.)
- [ ] Paired-leg hedge/unwind policy tested under reject, partial fill, timeout,
      disconnect, duplicate report, and restart. (Reduce-only partial-fill
      unwind and the individual OMS failure cases are tested; an asynchronous
      paired coordinator and real broker certification remain.)
- [ ] Persistent, monotonic client IDs and idempotent resend behavior.
      (Durable locked block allocator and simulated idempotent resend are
      implemented; production strategy/broker integration remains.)
- [ ] Independent emergency kill path plus broker/exchange risk controls.
- [ ] Paper soak run across contract rolls and exchange maintenance windows.
- [ ] Production secrets, least privilege, audit log, monitoring, alerting, and
      incident runbook.
- [ ] Legal, market-data licensing, broker permissions, and account risk limits
      confirmed by the operator.

## P1 latency/operations gates

- [ ] Release benchmark with isolated cores and documented p50/p99/p99.9. (An
      in-process microbenchmark and its methodology/non-claims are documented in
      `docs/BENCHMARK.md`: on Apple M1 Release the book add+cancel and risk
      authorize+release round trips are ~42 ns p50. Isolated-core measurement with
      hardware timestamps remains.)
- [ ] Hardware timestamps/PTP if any wire-latency claim is made.
- [ ] Capacity sizing from real peak MBO captures with at least 2x headroom.
      (One ESU6/ESZ6 day measured 11,121/127 peak orders and 1,426/109 peak
      levels against 65,536/8,192 fixed capacities; more peak days remain.)
- [ ] Packet/drop/queue-depth telemetry and overload behavior.
- [ ] Crash/restart, disk-full, clock-step, and network-partition drills.

## Explicit non-claims

The current code has no live market-data session, real broker connection, CME
iLink session, raw CME UDP arbitration, raw SBE decoder, passive queue
simulator, margin engine, or validated alpha. The broker simulator and recovery
tests demonstrate software invariants only; they do not demonstrate
profitability or production safety.
