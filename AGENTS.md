# Codex operating contract

This file applies to the entire repository.

## Start of every task

1. Read `README.md`, `docs/IMPLEMENTATION_LOG.md`, and the relevant section of
   `docs/LIVE_READINESS.md`.
2. Run `git status --short --branch`. Never overwrite unrelated user changes.
3. Work on a `codex/<task>` branch unless the user explicitly requests another
   branch.
4. Record the task in `docs/IMPLEMENTATION_LOG.md`.

## Non-negotiable invariants

- Live order entry stays locked until every P0 item in `docs/LIVE_READINESS.md`
  is verified with evidence. Never weaken the `--live` refusal as a shortcut.
- A strategy cannot submit a raw order to an executor. Every order must pass
  through `RiskGateway::authorize`, and executors accept only its authorization.
- A gap, corrupt book mutation, stale market, capacity exhaustion, daily-loss
  breach, or unmatched execution leg fails closed.
- No dynamic allocation, mutex, string parsing, file I/O, network I/O, logging,
  or exceptions in the event-processing hot path.
- Prices remain exchange/DBN scaled integers. Convert to display decimals only
  outside the engine.
- Databento DBN and direct CME SBE are different adapters. Do not insert an SBE
  decoder behind a DBN client.
- Licensed market captures and credentials must never be committed.

## Required verification

For any code change, run at least:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DUSFQ_WARNINGS_AS_ERRORS=ON
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
```

For memory, parser, book, risk, or OMS changes, also run:

```bash
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug \
  -DUSFQ_WARNINGS_AS_ERRORS=ON -DUSFQ_ENABLE_SANITIZERS=ON
cmake --build build-asan --parallel 2
ctest --test-dir build-asan --output-on-failure
```

SPSC/atomic changes also require a separate ThreadSanitizer build with
`-DUSFQ_ENABLE_TSAN=ON`.

Update the implementation log with exact commands and results. “Done” means
compiled, tests green, docs current, and no unrecorded safety limitation.
