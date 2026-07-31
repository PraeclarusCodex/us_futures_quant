# Documentation index

Start with the top-level [README](../README.md) for build/run, then use this map.
The whole system is **replay/paper only — live trading is deliberately locked** and
makes **no claim of a validated edge** (see Live Readiness).

## Understand the system

| Doc | What it covers |
|-----|----------------|
| [ARCHITECTURE.md](ARCHITECTURE.md) | Data paths, book/event semantics, execution safety boundary, and the research & strategy layer + decisions. |
| [ROADMAP.md](ROADMAP.md) | Milestone status board (edge-first order) — what is DONE / PARTIAL / TODO. |
| [CONTRACT_REFERENCE.md](CONTRACT_REFERENCE.md) | CME equity-index contract specs, cost keys, and the runtime-config product binding. |

## Operate

| Doc | What it covers |
|-----|----------------|
| [RUNBOOK.md](RUNBOOK.md) | Build/verify, run the known-answer scenario, use a licensed dataset, download/validate a Databento batch, failure recovery, the live-mode rule. |
| [DATABENTO_SETUP.md](DATABENTO_SETUP.md) | API-key handling and the optional DBN toolchain. |
| [OMS_RECOVERY.md](OMS_RECOVERY.md) | OMS state machine, restart/duplicate/disconnect/ID procedures. |
| [BENCHMARK.md](BENCHMARK.md) | The in-process microbenchmark, its numbers, and its explicit non-claims. |

## Research

| Doc | What it covers |
|-----|----------------|
| [RESEARCH_METHODOLOGY.md](RESEARCH_METHODOLOGY.md) | The fail-closed edge-validation process: data prep, signals→returns, costs, the gate table, and what a validated edge still requires. |
| [LONG_STRATEGY.md](LONG_STRATEGY.md) | The long-only context/microstructure signal families and their provisional status. |

## Gates and evidence

| Doc | What it covers |
|-----|----------------|
| [LIVE_READINESS.md](LIVE_READINESS.md) | The P0/P1 gates that must all pass before live, with current status. **The authority on why live is locked.** |
| [IMPLEMENTATION_LOG.md](IMPLEMENTATION_LOG.md) | Append-only engineering evidence, newest first — every change with its verification. |
| [reports/](reports/) | Operator-facing research reports (Turkish) and screenshots. |

## Tools referenced above

- `./tools/codex_check.sh` — one-command build + tests + replay + benchmark + live-lock check.
- `./tools/paper_demo.sh` — commissioned paper simulation with a gross/commission/slippage/net + metrics readout.
- `./tools/setup_databento.sh` — clone databento-cpp v0.62.1 (if absent) and build/test the DBN tools.
- `usfq_replay [--trades]`, `usfq_contract_ref`, `usfq_dbn_inspect`, `usfq_context_report`, `usfq_databento_batch`, `usfq_bench`.
- `python3 tools/usfq_control.py` — local operator control panel at `http://127.0.0.1:8787` (paper only; never unlocks live).
