# usfq — US Futures Quant Engine

`usfq` is a C++20 US-futures research and paper-execution engine. It uses
HFT-style engineering—fixed-point prices, bounded memory, lock-free queues,
MBO/L3 state, fail-closed risk checks—but is intended to run at realistic
individual-trader latencies (milliseconds to seconds), not to pretend an
internet connection is exchange colocation.

The currently verified vertical slice is:

```text
normalized MBO replay
  -> fixed-capacity L3 books
  -> BBO + order-flow imbalance
  -> calendar-spread intent
  -> mandatory hard risk gateway
  -> deterministic IOC paper OMS
  -> positions, P&L, and latency summary
```

The repository also contains a fixed-capacity asynchronous OMS safety harness:
persistent monotonic client-ID block reservation, deterministic broker
ack/fill/reject/cancel behavior, duplicate-report handling, restart adoption,
continuous order/position/cash reconciliation, and emergency reduce-only
unwinds. It is verified in simulation and is not a live broker connection.

The research layer now also contains deterministic SMA/EMA, Wilder RSI/ATR,
MACD, scale-normalized Hoffman EMA20 slope, rolling levels, exact
trade-at-price Volume Profile, rolling aggressor flow, normalized OFI, and
three explainable long-only setup families. These modules have known-answer
software tests but are not yet calibrated alpha and are not wired to live
execution. See [Long Strategy](docs/LONG_STRATEGY.md).
The latest licensed-data result, charts, gates, and next steps are summarized
in the
[Turkish operator report](docs/reports/USFQ_RESEARCH_REPORT_TR_2026-07-29.md).

Live order entry is deliberately locked. `--live` exits with code 64 until a
broker adapter, reconciliation, certification environment, and the live
readiness checklist are completed.

## Build, test, run

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DUSFQ_WARNINGS_AS_ERRORS=ON
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure

./build/usfq_replay \
  --input tests/fixtures/sample_mbo.csv \
  --config config/paper.conf \
  --paper
```

Expected sample invariants:

- 12 MBO records processed;
- 2 paired decisions and 4 IOC execution reports;
- both final positions equal zero;
- raw marked P&L equals `-400000000`;
- unwind attempt/fill/failure counts all equal zero;
- engine health is `true`.

For a commissioned paper simulation with a gross / commission / slippage / net
breakdown, run `./tools/paper_demo.sh` (see [Contract Reference](docs/CONTRACT_REFERENCE.md)).
The paper OMS consumes validated aggregate book depth, best-first, up to the IOC
limit; a quantity larger than the touch can therefore receive a partial or
multi-level fill. The current calendar-spread example places its limits at the touch
(and pays the spread). Optional per-contract `commission_per_contract_raw` and
`slippage_per_contract_raw` make marked P&L net of costs. It never places a real
order and never unlocks live.
The optional Databento DBN tools build via `./tools/setup_databento.sh`.

Run the local process-level microbenchmark with `./build/usfq_bench`. Its numbers
measure in-process book/risk code on the current host; they are not network,
broker, exchange, or wire-to-wire latency.

For a one-command Codex handoff check, run `./tools/codex_check.sh`. It builds
with warnings-as-errors, runs every test, executes the known-answer replay and
benchmark, and verifies that live mode is still locked.

Sanitizer verification:

```bash
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug \
  -DUSFQ_WARNINGS_AS_ERRORS=ON \
  -DUSFQ_ENABLE_SANITIZERS=ON
cmake --build build-asan --parallel 2
ctest --test-dir build-asan --output-on-failure
```

The SPSC race check can be run separately with
`-DUSFQ_ENABLE_TSAN=ON` in a clean `build-tsan` directory.

Optional official Databento DBN adapter:

```bash
cmake -S . -B build-dbn -DUSFQ_WITH_DATABENTO=ON \
  -DUSFQ_DATABENTO_SOURCE_DIR=/absolute/path/to/databento-cpp \
  -DUSFQ_WARNINGS_AS_ERRORS=ON
cmake --build build-dbn --parallel 2
ctest --test-dir build-dbn --output-on-failure
./build-dbn/usfq_replay --input /licensed/path/capture.dbn.zst \
  --config /path/to/contract-specific.conf --paper

# Context-only research report; pass files in chronological order.
./build-dbn/usfq_context_report \
  /licensed/path/*.ohlcv-1d.dbn.zst
```

When no source checkout is provided, CMake uses an installed
`databento::databento` package. Raw Databento instrument IDs in the config map
to compact engine IDs 0 and 1. `usfq_context_report` preserves DBN fixed-point
prices, rejects invalid/out-of-order bars, excludes forward observations that
cross a continuous-contract roll, suppresses overlapping outcomes for the same
setup/horizon, and reports technical candidates separately from executable
signals. It also supports a session-aware blocked walk-forward diagnostic with
fold-boundary/session-gap purge and a 20-bar embargo. Its sample/cost-gated
outputs are not a final strategy backtest and cannot authorize a trade.

## Data contract

The checked-in fixture is a normalized, compact-instrument CSV:

```text
ts_event,ts_recv,instrument,action,side,price,qty,order_id,sequence,flags
```

Prices use Databento's `1e-9` fixed scale. Actions follow normalized MBO
semantics: `A` add, `C` partial/full cancel, `M` replace, `R` clear, `T` trade,
`F` fill, `N` no-op. The engine mutates the book only for `A/C/M/R`. It exposes a
book to strategy only after `F_LAST`. `F_MAYBE_BAD_BOOK`, invalid mutation,
capacity exhaustion, stale sequence, or an execution-leg failure triggers a
fail-closed stop.

Do not commit licensed captures. `data/`, `*.dbn`, `*.dbn.zst`, and `*.pcap`
remain ignored.

## Project map

```text
apps/usfq_replay/       replay/paper executable
apps/usfq_contract_ref/ offline CME equity-index contract reference lookup
config/                 strict fail-closed runtime configuration
include/usfq/core/      fixed types, civil-time calendar, SPSC, object pool, latency
include/usfq/md/        normalized event and replay/live feed boundary
include/usfq/book/      fixed-capacity MBO book and BBO
include/usfq/ref/       validated CME equity-index contract reference data
include/usfq/strategy/  OFI, example calendar-spread policy, long setups
include/usfq/research/  deterministic technical/microstructure/walk-forward research
include/usfq/exec/      mandatory risk authorization and paper OMS
include/usfq/engine/    end-to-end event orchestration
tests/                  dependency-free known-answer and integration tests
docs/                   architecture, runbook, evidence, and live gates
```

Read [Architecture](docs/ARCHITECTURE.md), [Runbook](docs/RUNBOOK.md),
[Research Methodology](docs/RESEARCH_METHODOLOGY.md),
[OMS Recovery](docs/OMS_RECOVERY.md), [Long Strategy](docs/LONG_STRATEGY.md),
[Contract Reference](docs/CONTRACT_REFERENCE.md), [Benchmark](docs/BENCHMARK.md),
and [Live Readiness](docs/LIVE_READINESS.md) before extending the system. Agent
work must also follow [AGENTS.md](AGENTS.md) and update
[Implementation Log](docs/IMPLEMENTATION_LOG.md).

## What this does not claim

The sample strategy proves the machinery, not alpha. It has not been calibrated
for any contract, fees, queue position, impact, margin, roll rules, or live
broker behavior. No software can promise a profitable or error-free trading
system. This repo instead makes failures explicit, tests deterministic
invariants, and keeps real-money execution locked until external dependencies
are independently verified.
