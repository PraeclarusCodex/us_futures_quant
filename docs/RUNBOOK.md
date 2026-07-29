# Replay and paper runbook

## 1. Verify the toolchain

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DUSFQ_WARNINGS_AS_ERRORS=ON
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
```

All tests must pass before a replay result is accepted.

## 2. Run the checked-in known-answer scenario

```bash
./build/usfq_replay \
  --input tests/fixtures/sample_mbo.csv \
  --config config/paper.conf \
  --paper
```

The executable writes one JSON object. Automation should require:

- `status == "completed"`
- `engine_fault == "none"`
- `healthy == true`
- final positions match the scenario's expected inventory.

A nonzero exit, malformed feed, invalid config, book fault, risk kill, or leg
failure invalidates the run.

## 3. Use a research dataset

1. Request GLBX.MDP3 with schema MBO and include the reconstruction snapshot.
2. Keep raw Databento instrument IDs in immutable metadata, but map the selected
   near/far contracts to compact engine IDs `0` and `1`.
3. Prefer the optional official C++ DBN adapter. Build with
   `USFQ_WITH_DATABENTO=ON`, set `source_near_instrument` and
   `source_far_instrument`, then pass `.dbn` or `.dbn.zst` directly. CSV remains
   a dependency-free diagnostic path.
4. Set `fair_spread_raw`, thresholds, tick size, and risk limits from a versioned
   research result. Do not copy the sample ES-like values into production.
5. Run replay and retain the config hash, input hash, executable commit, output,
   and sanitizer result.

The sample config exists only to prove code paths. It is not a recommendation or
profitable parameter set.

## 4. Failure recovery

- `book_rejected`: discard book state and obtain a new snapshot; never continue
  trading on the old state.
- `leg_execution_failure_recovered`: the bounded reduce-only unwind reached
  zero positions, but the hard kill remains latched. Reconcile orders,
  positions, cash, session, market freshness, and execution reports before an
  operator considers a new process.
- `leg_execution_failure`: the unwind could not reach zero. Do not restart the
  strategy; cancel working orders, reconcile broker truth, and flatten under the
  incident procedure.
- risk kill: keep order entry blocked until positions, working orders, P&L, and
  source freshness are reconciled.
- config/feed parse failure: fix the source artifact; never skip the bad line.

Detailed OMS state, restart, duplicate, disconnect, and ID procedures are in
[`OMS_RECOVERY.md`](OMS_RECOVERY.md).

## 5. Verify the OMS failure matrix

```bash
./build/client_id_store_test
./build/simulated_oms_test
./build/leg_unwind_test
```

The three programs must report `ALL PASSED`. A simulated pass is necessary
software evidence; it does not replace a broker certification environment or a
real account snapshot.

## 6. Live-mode rule

`--live` is a negative test today and must return exit code 64. See
`docs/LIVE_READINESS.md`; no code-only change is sufficient to unlock it.
