# Implementation log

Append-only engineering evidence. Newest entry first.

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
