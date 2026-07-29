# Implementation log

Append-only engineering evidence. Newest entry first.

## 2026-07-29 — Codex — OMS lifecycle, reconciliation, and leg recovery

Scope:

- added `ClientIdStore`: exclusive process lock, checksummed/versioned state,
  file and parent-directory `fsync`, durable block reservation, restart gaps,
  and a syscall-free `next_id()` hot path;
- added fixed-capacity asynchronous `OrderManager` and deterministic
  `BrokerSimulator` with pending-new, working, partial, pending-cancel, filled,
  cancelled, and rejected states;
- added strict per-order sequences, client/broker identity checks, exact latest
  report deduplication, idempotent resend, GTC/IOC separation, and reservation
  accounting;
- added startup adoption and continuous reconciliation for active orders,
  cumulative/leaves quantities, positions, cash, connection, and session;
- added reject, partial/IOC-cancel, GTC timeout/cancel, duplicate, disconnect,
  reconnect, restart, sequence-gap, ID-collision, and mismatch tests;
- added emergency `authorize_reduce_only`, paired-leg IOC unwind, recovered and
  unrecovered fault distinction, residual-position visibility, and CLI unwind
  counters;
- saved the state/recovery procedure in `docs/OMS_RECOVERY.md` and kept live
  order entry locked.

Verification:

```text
Release + warnings-as-errors: 11/11 tests passed
ASan + UBSan + warnings-as-errors: 11/11 tests passed
ThreadSanitizer + warnings-as-errors: 11/11 tests passed
Optional Databento v0.62.1 Release build: 12/12 tests passed
codex_check.sh: PASS (tests, replay invariants, benchmark, live lock)
Sample replay: 12 records, 2 pairs, 4 reports, positions 0/0,
               pnl_raw -400000000, unwind counts 0/0/0, healthy true
Negative live gate: --live exits 64
Local Release microbenchmark (Apple M1, Darwin arm64, 200k iterations):
  book add+cancel p50/p99/p99.9 = 42/84/125 ns
  risk authorize+release p50/p99/p99.9 = 41/83/84 ns
```

Exact commands:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DUSFQ_WARNINGS_AS_ERRORS=ON
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure

cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug \
  -DUSFQ_WARNINGS_AS_ERRORS=ON -DUSFQ_ENABLE_SANITIZERS=ON
cmake --build build-asan --parallel 2
ctest --test-dir build-asan --output-on-failure

cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug \
  -DUSFQ_WARNINGS_AS_ERRORS=ON -DUSFQ_ENABLE_TSAN=ON
cmake --build build-tsan --parallel 2
ctest --test-dir build-tsan --output-on-failure

cmake -S . -B build-dbn -DCMAKE_BUILD_TYPE=Release \
  -DUSFQ_WITH_DATABENTO=ON \
  -DUSFQ_DATABENTO_SOURCE_DIR=/tmp/usfq-databento.FGmwRt \
  -DUSFQ_WARNINGS_AS_ERRORS=ON
cmake --build build-dbn --parallel 2
ctest --test-dir build-dbn --output-on-failure

./tools/codex_check.sh
```

The microbenchmark remains an in-process local sample, not a wire-latency
claim. The OMS evidence is deterministic simulation, not broker certification.
Real FCM mapping, durable execution/audit journaling, broker resend semantics,
and an asynchronous paired coordinator remain live P0 work.

## 2026-07-29 — Codex — replay-to-paper vertical slice

Scope:

- added normalized `IFeed`/`IEventSink`, array replay, strict CSV replay;
- added fixed-capacity MBO order/level tables, BBO, snapshot and bad-book rules;
- added OFI, calendar-spread example, mandatory pre-trade authorization;
- added working-order-aware limits, stale-market check, collars, rate limit,
  daily-loss hard kill, and deterministic IOC paper OMS;
- added strict runtime config, fixed object pool, latency recorder, CLI JSON
  output, live refusal, CI sanitizer matrix, one-command `codex_check.sh`, and
  Codex operating contract.
- added an optional official Databento `DbnStore` replay adapter with strict raw
  instrument mapping; real licensed capture validation remains external.

Research-driven correction:

- Databento supplies normalized DBN, so direct CME SBE is a separate adapter.
- Filtered DBN sequences may jump because they are channel-level. Gap handling
  therefore uses `F_MAYBE_BAD_BOOK`; backward live sequences are stale and
  snapshot records have reconstruction semantics.

Verification:

```text
Release + warnings-as-errors: 8/8 tests passed
ASan + UBSan + warnings-as-errors: 8/8 tests passed
ThreadSanitizer + warnings-as-errors: 8/8 tests passed
Optional Databento v0.62.1 build: 9/9 tests passed
Sample replay: 12 records, 2 pairs, 4 reports, positions 0/0,
               pnl_raw -400000000, healthy true
Negative live gate: --live exits 64
Local Release microbenchmark (Apple M1, Darwin arm64, 200k iterations):
  book add+cancel p50/p99/p99.9 = 83/84/167 ns
  risk authorize+release p50/p99/p99.9 = 42/42/125 ns
```

These are in-process steady-clock samples, not wire latency and not a service
level guarantee. Remaining external/P0 work is tracked in
`docs/LIVE_READINESS.md`.

## 2026-07-28 — Claude — C0 bootstrap

Created the dependency-light CMake project, integer core types, cache-separated
SPSC ring, smoke test, CI scaffold, and initial roadmap. The two-thread ring
test transferred 2,000,000 ordered records without loss or duplication.
