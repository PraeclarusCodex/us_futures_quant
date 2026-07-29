# Live readiness gates

Status: **REPLAY/PAPER ONLY — LIVE LOCKED**

## P0 gates (all required)

- [ ] Official Databento C++ DBN historical adapter against a licensed real MBO
      known-answer file. (Adapter and synthetic mapper test are implemented.)
- [ ] Official Databento live adapter using the same normalization function.
- [ ] Snapshot/recovery test, `F_LAST`, `F_MAYBE_BAD_BOOK`, heartbeat, reconnect,
      weekly-session replay, and symbol-remap handling.
- [ ] Real contract definitions: tick, multiplier, expiry, trading hours, price
      limits, roll rule, and compact-ID mapping.
- [ ] Strategy trained/calibrated out of sample with fees, spread, slippage,
      impact, queue assumptions, roll, and data-snooping controls.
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

- [ ] Release benchmark with isolated cores and documented p50/p99/p99.9.
- [ ] Hardware timestamps/PTP if any wire-latency claim is made.
- [ ] Capacity sizing from real peak MBO captures with at least 2x headroom.
- [ ] Packet/drop/queue-depth telemetry and overload behavior.
- [ ] Crash/restart, disk-full, clock-step, and network-partition drills.

## Explicit non-claims

The current code has no live market-data session, real broker connection, CME
iLink session, raw CME UDP arbitration, raw SBE decoder, passive queue
simulator, margin engine, or validated alpha. The broker simulator and recovery
tests demonstrate software invariants only; they do not demonstrate
profitability or production safety.
