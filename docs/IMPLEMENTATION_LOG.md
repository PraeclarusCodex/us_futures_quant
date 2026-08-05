# Implementation log

Append-only engineering evidence. Newest entry first.

## 2026-08-05 — Claude — wire the always-on daemon into the control panel (live monitor)

The daemon writes a heartbeat `status.json`; the control panel now reads it so an operator sees
the always-on loop live. Read-only monitoring (the panel never trades).

- `tools/usfq_control.py` — new `GET /daemon` endpoint: reads `$USFQ_RUN_DIR/status.json`
  (default `~/.usfq`) + the supervisor `supervise.pid` (checks it is alive with `os.kill(pid,0)`)
  and returns `{run_dir, supervisor_running, supervisor_pid, status, status_age_seconds}`.
- `ui/control.html` — a "Paper daemon" card polls `/daemon` every 3 s and renders connected /
  feed (real-time·delayed) / mode (dry-run·armed) / positions / marked P&L / intents / fills /
  reconnects, with a state chip (running · halted:reason · stale Ns), colour coding, and a
  "supervisor running (pid …)" footer. A status older than 30 s reads as stale/stopped; no
  status file prompts the supervise-start command.

Verified end to end in the in-app browser: with a representative `status.json` + a live
supervisor pid, the card showed CONNECTED **yes**, feed **delayed**, mode **dry-run**, pos near
**+1** / far **−1**, marked P&L **−$72.50**, intents 3, fills 6, reconnects **1** (alarmed),
"updated Ns ago · supervisor running (pid …)". `/daemon` JSON confirmed. No C++ changed — the
engine test suite (36/36) is unaffected; `--live` still exits 64.

## 2026-08-05 — Claude — broker position reconciliation (always-on robustness)

An always-on process must, on startup and after a disconnect, make its tracked position equal
the BROKER's truth — otherwise its risk checks and its flatten-on-exit act on a phantom
position (e.g. a crash leaves inventory the restarted daemon doesn't know about).

- `include/usfq/broker/ib_positions.hpp` — pure encoders `encode_req_positions` (msg 61) /
  `encode_cancel_positions` (msg 64), captured byte-for-byte from ibapi at v157; `BrokerPosition`
  row; `month_matches` (a config month like "202609" identifies a broker expiry "20260919" as a
  prefix); and `parse_position_fields`, which reads `position`/`avgCost` as the LAST two fields
  (version-robust) and the stable early symbol/secType/lastTrade fields.
- `ib_paper_client.hpp` — `req_positions` / `cancel_positions` / `wait_positions(timeout)`,
  parses inbound POSITION (61) / POSITION_END (62) into `broker_positions_`, and
  `broker_position(symbol, month)` returns the net signed contracts.
- `include/usfq/engine/paper_session.hpp` — `reconcile(near, far, mark_near, mark_far)` adopts
  the broker positions, re-basing cost to the current market (0 unrealized at adoption; a clean
  match changes nothing and preserves P&L; an over-cap adoption trips the position kill switch).
- `apps/usfq_ib_daemon` — reconciles on startup AND after every reconnect; if POSITION_END does
  not arrive within 4 s it logs and keeps its tracked state (fail-safe, no hang).
- Tests: `tests/ib_positions_test.cpp` (encoders, `month_matches`, `parse_position_fields` on a
  representative v3 layout incl. a short/negative position) and reconcile cases in
  `paper_session_test.cpp` (adopt, matching no-op, over-cap halt).

Release **36/36** + ASan/UBSan clean. **Verified live: the fail-safe path** — the Gateway's
upstream link to IBKR was down at run time (2110/2103 "connectivity broken"), so POSITION_END
did not arrive; the daemon logged the timeout, kept its state, kept running, and flattened on
exit. The success path (adopting a real position) is unit-tested and awaits the Gateway's
auto-restore of its server connection (an IBKR-side transient, not a code fault). `--live` = 64.

## 2026-08-05 — Claude — operationalize the daemon (always-on: supervisor, launchd, status)

Turned the daemon into a genuinely always-on service, and fixed a real exit-code bug.

- `apps/usfq_ib_daemon`: added `--status-json PATH` — each heartbeat overwrites a small JSON
  status file (connected, data_type, mode, positions, intents, fills, pnl_usd, halted,
  halt_reason, reconnects) for a monitor/panel to poll. **Bugfix:** the final exit code read the
  STALE pre-loop `session` copy (all fills go into `loop.session()`), so it always returned 0
  even if not flat. Now reads the live session and maps: `67` = could-not-flatten, `70` = a kill
  switch halted while flat (so a supervisor does NOT restart into a hit limit), `0` = clean stop.
- `tools/usfq_daemon_supervise.sh` — portable supervisor: runs the daemon, restarts on a crash
  with capped backoff, but honors exit 70 (kill switch) / 67 (unflat) by staying stopped;
  forwards SIGTERM/SIGINT to the child so it flattens; PID file + `start`/`stop`/`status`.
- `tools/launchd/com.usfq.paper-daemon.plist` — macOS LaunchAgent template (`KeepAlive/Crashed`
  = restart only on a crash; a clean/kill-switch exit stays stopped). The operator installs it
  (a persistent change, not done automatically); unload sends SIGTERM → the daemon flattens.

Verified live: the daemon writes a correct `status.json`, heartbeats, and exits 0 on a clean
duration stop having flattened. Release **35/35** + build clean; `--live` exits 64; paper only.
(Note: the delayed feed was intermittently quiet at run time — the daemon stays alive, does not
crash, and flattens on exit regardless; a broker-side data blip, not a code fault.)

## 2026-08-04 — Claude — test the daemon's continuous lifecycle (orchestration coverage)

The daemon's per-tick orchestration — the sequencing that wires the decision core + session
into a continuously-cycling, self-stopping loop (enter → hold → exit → flatten, kill switches
tripping mid-run) — was verified only by a manual live run. Made it known-answer tested.

- `include/usfq/engine/paper_trading_loop.hpp` — `PaperTradingLoop::on_quotes(near, far, now,
  fill)` marks P&L, evaluates, gates, and executes each leg via a caller-supplied fill function
  (dry-run `assumed_fill` = {qty, limit}; armed = the broker fill), recording into the session.
  Returns a `TickOutcome{decision, executed, halted}`. Execution is abstracted so the loop is
  testable and serves both dry-run and armed transports.
- `tests/paper_trading_loop_test.cpp` — a full ENTER→EXIT round trip through the loop (2
  intents, 4 fills, flat, +9.50-pt round-trip accounting), plus each kill switch tripping
  mid-run (MaxIntents leaves the position for flatten-on-exit; DailyLoss halts before the next
  decision) and a risk-rejected leg blocking execution.
- `apps/usfq_ib_daemon` refactored onto `PaperTradingLoop`: the live loop IS the tested loop.
  Re-verified live (ES U6/Z6, delayed): ENTER executed, and the **DailyLoss kill switch fired
  live** on the marked loss → flatten → flat, exit 0 (the wide/stale far leg tripped the $50
  cap — the safety machinery working end to end).

Release **35/35** + ASan/UBSan clean (daemon under ASan too); `--live` exits 64.

## 2026-08-04 — Claude — continuous paper trading daemon (always-on infrastructure)

The user wants a system that trades continuously and runs actively. Built it — on PAPER, as
honest infrastructure (there is no edge; a continuously-trading system with none loses the
spread + fees, verdict NO-TRADE). Value: a production-shaped, always-on execution platform,
ready the day an edge exists, that also measures the true cost of trading.

- `include/usfq/engine/paper_session.hpp` — the self-managing session core (pure, integer-only,
  tested): position + cash/commission accounting, net marked P&L, and the UNATTENDED kill
  switches every always-on system needs — daily-loss, max-intents, max-position — plus
  `flatten_order` (reduce-only IOC back to zero). `tests/paper_session_test.cpp` covers
  accounting, each kill switch, and flatten (incl. fail-closed when a side is absent).
- `apps/usfq_ib_daemon/main.cpp` — the always-on loop: connect (DU*-gated) + auto-RECONNECT on
  a dropped socket, subscribe near/far, run the tested decision core (LiveSpreadEvaluator) +
  session core each poll, manage position, mark P&L, enforce the kill switches, HEARTBEAT
  status to stdout + an append log, handle SIGINT/SIGTERM, and ALWAYS FLATTEN on exit
  (signal / duration / tripped kill switch — fail-closed). Dry-run by default; `--arm` routes
  real paper orders only when the server confirms a REAL-TIME feed.

**Verified LIVE** (Gateway v157, ES U6/Z6, delayed → dry-run, 22 s, 5 s heartbeat): START
banner (with the explicit NO-EDGE note) → connected DUR597098 → confirmed DELAYED → one ENTER
intent (risk ok/ok) → continuous heartbeats (pos near +1 / far −1, intents 1, fills 2) →
duration stop → flatten → flat=yes, exit 0, net −$72.50 (commission −$10.00). The loss is the
honest crossing cost (a wide/stale Dec leg) + fees — exactly what a no-edge system pays. Kill
switches (`--max-loss-usd`, `--max-intents`, `--max-pos`) and reconnect are wired and tested.

Release **34/34** + ASan/UBSan clean (incl. the daemon under ASan); `--live` exits 64; paper
only, no real money. NOTE (Stage 2): arming needs a real-time CME data subscription on the IBKR
account (the paper account is served 15-min delayed); full fill reconciliation across a
reconnect gap is a Stage-2 refinement (today it re-subscribes and continues, flattening on exit).

## 2026-08-04 — Claude — test coverage for the live feed's decision core

The live feed driver's decision path (build BBOs → strategy → per-leg risk gate) was verified
only by hand against IB Gateway — the newest code with zero automated coverage. Extracted it
into a pure, testable component and pointed the app at it.

- `include/usfq/engine/live_spread_loop.hpp` — `LiveSpreadEvaluator` owns the real
  `CalendarSpreadStrategy` + `RiskGateway` and, given two live BBOs + positions + now, returns
  a `SpreadDecision{ intent, leg1/leg2 allowed + reason }`; risk runs as a pre-trade
  authorize→release check (caller tracks positions). `position_delta(leg)` is the fill sign.
- `tests/live_spread_loop_test.cpp` — known-answer: rich-far/flat → ENTER (buy near at ask,
  sell far at bid), both risk-approved; one-sided book → no intent; holding + spread back at
  fair → EXIT; order_qty above the instrument cap → leg rejected with `MaxOrderQty`;
  `position_delta` signs.
- `apps/usfq_ib_feed/main.cpp` refactored to drive `LiveSpreadEvaluator`, so the logic that
  runs live IS the tested logic (removed the inline strategy/risk/gate duplication). Re-verified
  live (ES U6/Z6, delayed): identical behavior — ENTER intent, 2 legs risk-approved, dry-run.

Release **33/33** + ASan/UBSan clean; `--live` still exits 64. No behavior change to the live
path — pure hardening.

## 2026-08-04 — Claude — feed the strategy a LIVE broker market-data feed (signal path)

Counterpart to the order path: the engine's real strategy + risk layer now run on a live
top-of-book feed from the broker. Also fixes a real frame-parsing bug found along the way.

- `include/usfq/broker/ib_market_data.hpp` — pure encoders for REQ_MKT_DATA (msg 1),
  REQ_MARKET_DATA_TYPE (msg 59), CANCEL_MKT_DATA (msg 2), captured byte-for-byte from ibapi
  at server v157, plus `classify_tick` mapping an inbound tickType (real-time 1/2/0/3 AND the
  delayed 66/67/69/70 variants) to a book side. Known-answer `tests/ib_market_data_test.cpp`.
- `ib_paper_client.hpp` extended: `set_market_data_type` / `req_mkt_data` / `cancel_mkt_data`,
  parses inbound tickPrice(1)/tickSize(2)/marketDataType(58) into a per-subscription
  `LiveQuote` (prices in 1e-9 raw, sizes, and the server-confirmed data_type). One connection
  now does BOTH market data and orders.
- `apps/usfq_ib_feed/main.cpp` — subscribes near+far months, builds two `book::Bbo` from the
  live ticks each poll, runs the real `CalendarSpreadStrategy::evaluate`, and checks each
  intent leg against the real `exec::RiskGateway`. Dry-run by DEFAULT (intents logged, no
  orders); `--arm` is refused unless the server confirms a REAL-TIME feed (fail-closed).
  Paper-only (DU*); `--live` exits 64.

**FRAME-ALIASING BUG FIXED (`ib_paper_client.hpp` read_one_frame).** `parse_frame` returns a
Frame whose field `string_view`s alias the buffer they were parsed from; the reader erased the
consumed bytes from its receive buffer BEFORE the caller read those views, so once more than
one message was buffered at once (high-frequency ticks) the erase shifted bytes out from under
the views and corrupted/dropped frames — the delayed BID (tickType 66) ticks vanished while
ASK survived. Fix: copy the consumed bytes into a stable member store and reparse there, so
views stay valid until the next read. This also hardened the order path (batched
OrderStatus+Execution reports). Regression test added in `tests/ib_wire_test.cpp` (which now
enforces its checks via `finish()`).

**HONEST DATA REALITY:** the paper account `DUR597098` has NO real-time CME subscription —
`reqMktData` real-time returns error 354; only 15-minute DELAYED data is served (server
confirms marketDataType=3). A strategy on delayed data is plumbing, not a trading loop; the
engine has no edge anyway (NO-TRADE). Arming orders on a delayed feed is therefore refused.

**Verified LIVE** (Gateway v157, ES U6/Z6, delayed): the feed reached two-sided books and the
real strategy produced a risk-approved intent — e.g. near.mid 7635 / far.mid 7703 (spread 68)
→ ENTER: BUY 1 near @ 7635, SELL 1 far @ 7702.25; both legs passed RiskGateway (2 ok, 0
rejected), dry-run (no orders). Order round trip re-verified post-fix (BUY 1 MESU6 @7636.25 →
SELL @7636.00 → flat). Release **32/32** + ASan/UBSan clean (incl. the live feed under ASan);
`--live` still exits 64; no real money.

## 2026-08-03 — Claude — wire the IB paper adapter into the engine (live order sink)

Connected the two previously-disconnected halves — the engine's native order types and the
real IB paper broker — so an order the engine authorizes can reach a real (paper) account
and its fill returns in the engine's own report type. Until now the engine's
`exec::OrderRequest` never left the in-repo simulator, and the C++ broker round trip
(`usfq_ib_order`) hand-built IB strings.

- `include/usfq/broker/ib_order_bridge.hpp` — pure, I/O-free translation:
  `to_ib_order(exec::OrderRequest, ref::ContractSpec, ContractRoute, ib_order_id)` maps the
  engine's integer-priced order onto the IB PLACE_ORDER inputs (Side→BUY/SELL, kNullPrice→
  MKT else LMT at `format_price_raw`), and `ib_price_raw_from_string` parses a broker fill
  price back into the engine's 1e-9 raw scale, integer-only (no floating point), rounded to
  tick, fail-closed to kNullPrice on a non-number.
- `include/usfq/broker/ib_paper_sink.hpp` — `IbPaperOrderSink`, the live order sink: a thin
  shell over the tested bridge + tested socket client. Fail-closed by construction —
  refuses unless every account is paper (`DU*`, re-checked in the client too), a per-session
  ORDER BUDGET caps how many live orders can be sent, a per-order QTY cap bounds size, and
  Side::None / non-positive qty are rejected. `submit(exec::OrderRequest)` returns the
  broker fill as an `exec::ExecutionReport` (Filled with the real avg parsed to raw, else
  Cancelled/Rejected).
- `apps/usfq_ib_route/main.cpp` — drives a single self-flattening MES round trip using the
  ENGINE's order type through the sink (BUY then SELL to net zero). `--live` exits 64;
  unknown symbol / unparseable `--limit` / connect failure exit 64/64/65; non-paper exits 66.
- `tests/ib_order_bridge_test.cpp` — known-answer: an engine BUY 1 MES market order,
  translated and encoded, is byte-for-byte the pinned v157 golden; LMT price formatting;
  action mapping (incl. untradeable None); and `format_price_raw`↔`ib_price_raw_from_string`
  round-trips plus fail-closed parsing.

**Scope / non-claim:** this wires the ORDER PATH only. The signal/strategy layer and live
market data are deliberately not connected (a larger, separate milestone), and the engine
has no edge — verdict NO-TRADE. This validates that an engine order reaches a real broker
and the fill returns in engine types; it is not a profitable system.

**Verified LIVE** on the paper account `DUR597098` (IB Gateway, port 4002, server v157):
`usfq_ib_route --port 4002 --symbol MES --month 202609 --qty 1` → BUY 1 MESU6 @ 7614.75 →
SELL 1 @ 7614.50 → flat, both as engine `exec::ExecutionReport`s (avg price parsed back to
raw and reprinted), exit 0. Paid the half-tick spread (−$1.25) — plumbing works, still no
edge. Release **31/31** + ASan/UBSan clean, `--live` still exits 64, no real money.

## 2026-08-03 — Claude — maker strategy + replay probe (execution-realism track A, done)

Closed the last open step of the execution-realism track: the FIFO queue-position model
(`exec::PassiveQueue`) and its book-seeded wrapper (`exec::MakerOrder`) existed and were
known-answer tested, but had no production consumer — the example strategy is a taker.
Built one.

- `include/usfq/research/maker_probe.hpp` — `MakerQuoter<MaxAhead>`, a symmetric two-sided
  passive quoter: on each ready book update it samples the mid and (re)quotes one lot at
  the touch on both sides, chasing when the touch moves (chasing forfeits queue priority
  honestly). It forwards every MBO event to each resting quote's `MakerOrder`, so a fill is
  charged the real cost of standing in line. A bid fill opens a long, an ask fill a short.
  `mark_out()` values each fill against the mid H book-updates later, net of a round-trip
  commission, and tallies wins/losses for the sign test.
- `apps/usfq_maker/main.cpp` — thin driver: replays one instrument's MBO, runs the quoter,
  and reports per-horizon win rate / Sharpe / profit factor / bootstrap mean-CI with a
  Bonferroni family-wise gate over the horizons {10, 100, 1000}. `tools/maker_probe.sh`
  runs it on the licensed ESU6 MBO with a USD summary.
- `tests/maker_probe_test.cpp` — known-answer: `mark_out` direction/fee/drop/tally, and a
  hand-built MBO sequence that posts both quotes, takes a passive long fill (recording
  entry price / direction / mid index), and refuses a level deeper than `MaxAhead`.

**Real-data finding (licensed ESU6 MBO, 14.3M events, 20,348 fills):** firm NO-TRADE.
Win rate rises 28.2% → 44.8% → 49.1% as the mark-out horizon grows (short-horizon fills are
heavily adversely selected; adverse selection decays toward a coin flip at long horizon),
but the mean P&L/fill converges to almost exactly the −$5 round-trip commission
(−$6.10 / −$5.34 / −$5.10). Every 95% CI is entirely below zero; 0 of 3 horizons survive the
gate. Passive spread capture does not beat the fee here — consistent with every other class.
Release 28/28 + Databento 30/30 + ASan clean, `--live` still exits 64.

## 2026-08-01 — Claude — out-of-sample validation + multi-instrument (ES + NQ)

Hardened the edge search against self-deception and broadened it to a second instrument.
`usfq_research` now splits every candidate into an in-sample design slice (early 65%)
and a held-out out-of-sample slice (late ~35%) with an embargo ≥ the longest horizon, so
the two never share a trade. A candidate only "holds" if it clears the Bonferroni gate
IN-SAMPLE and stays positive out-of-sample. `tools/edge_search.sh` now searches each
instrument separately (grouped by directory, labeled by its Databento symbol).

With the user present, spent **$0.04** to download NQ.c.0 daily (2015-2026) and NQ.c.0
hourly, organized under `data/private/nq/`. Results — every dataset firm NO-TRADE:

```text
ES.v.0 daily  (1,557 bars):  0 full survivors, 0 hold out-of-sample.
NQ.c.0 daily  (3,578 bars, +24,043 pt buy&hold): 0 survivors, 0 hold.
NQ.c.0 hourly (67,742 bars): 3 candidates cleared the IN-SAMPLE sign-test gate (win rate
              > 50%), but all 3 had mean CIs straddling 0 even in-sample and vanished
              out-of-sample -> 0 hold. A textbook win-rate mirage the OOS test caught.
```

The out-of-sample split earned its keep immediately: it rejected three NQ-hourly rules
that the in-sample gate alone flagged as significant. Across two instruments and four
frequencies (daily, hourly, minute, MBO microstructure), 78 pre-registered candidates,
zero hold. A shareable dashboard visualizes it. Live remains LOCKED; Release 27/27;
build-dbn 29/29. Genuine edge now needs a different hypothesis class or new markets.

## 2026-08-01 — Claude — offline edge search on licensed OHLCV (firm NO-TRADE)

Returned to edge research (the real prerequisite for any live work) on data already
licensed — no new spend. New `usfq_research` app + `tools/edge_search.sh` load the
Databento `ohlcv` ES continuous bars into a chronological series and run a small,
**pre-registered** family of simple timing rules (momentum 10/20, mean-reversion
down-2/3, 20-day breakout, 5/20 MA cross) across horizons {1,5,10}. Each trade's
return is **drift-adjusted** (the unconditional per-bar drift × horizon is subtracted)
so the sign test measures timing edge, not the market's beta, and a **Bonferroni
family-wise gate** over all 18 (rule × horizon) candidates controls data-snooping.

Two frequencies, both firmly NO-TRADE:

```text
5-year daily  (1,557 bars, 2021-2026): buy&hold +2,578 pt, but 0/18 survive the
              gate; every drift-adjusted mean 95% CI straddles 0 -> no edge beyond beta.
1-year minute (354,136 bars, all healthy): 0/18 survive; every drift-adjusted mean
              95% CI is entirely BELOW 0 (~[-0.52,-0.50] pt) -> simple intraday rules
              reliably lose to the 0.5 pt round-trip cost.
```

Then a second, genuinely different hypothesis class — **microstructure** — via a new
`usfq_micro` app: it replays the real ESU6 MBO (14,336,639 records, 3.24M ready
events) through the book, accumulates best-level order-flow imbalance (OFI) into
event-bars of {200,1000,5000} events, and tests whether a bar's OFI sign predicts the
next {1,3} bars' mid move as a symmetric long/short taker trade, Bonferroni-corrected
over the 6 candidates. Result: **0/6 survive**; every mean 95% CI is below zero. OFI
does carry a faint directional signal (win rate rises with aggregation, 2.7% → 42.6%)
but nowhere near enough to clear the 0.5 pt round-trip cost.

Both hypothesis classes on all available data — bar-timing (daily + minute) and
microstructure (OFI on MBO) — are firm NO-TRADE. The search asserts no edge; it
measures whether any candidate survives, and none does. This is a rigorous,
reproducible, data-snooping-controlled confirmation — not a fabricated result. Genuine
edge work now needs NEW licensed data (approved spend) and new hypotheses. Live remains
LOCKED. Release 27/27; build-dbn 29/29.

## 2026-08-01 — Claude — execution-realism primitives (FIFO queue + latency)

Started Phase 2 execution realism (edge-first item 2). Two integer-only,
allocation-free, known-answer-tested primitives, plus a finding that reframes the
wiring.

First, resolved the real GLBX MDP 3.0 execution shape from the licensed ESU6 MBO
capture (no new spend) via a new `usfq_dbn_inspect --dump N` raw-record mode
(`dba91db`). An execution against a resting order arrives as a **Trade → Fill →
Cancel triple, one per resting order consumed**: the `T` price/size name the
consumed order, and the `C` is the actual book removal. This confirms `MboBook` is
correct to ignore `F` (independently implied by the add/cancel balance: non-snapshot
adds 5,619,831 ≈ cancels 5,619,680) and pins the queue-consumption rules.

- `exec/passive_queue.hpp` (`65c5e62`): FIFO price-time queue-position model for one
  resting passive order. Orders ahead leave via `C`/`M` on their id (trade-driven and
  voluntary cancels both advance us); new adds join behind; a size-increase modify
  forfeits time priority; our order fills only once `queue_ahead()==0`, on the next
  opposing `T` print at our price. Per-resting-order trade prints make that gate exact
  (no double counting). 55-check test.
- `exec/latency_model.hpp` (`39`-commit HEAD): integer-nanosecond feed→order/cancel
  latency with saturating arrival timestamps, plus `DelayLine<Payload,Capacity>` that
  releases scheduled submissions only once the replay clock reaches their arrival time
  (arrival-time order, FIFO ties). Lets the paper path submit against the book as of
  `decision_ts + latency`.

**Finding that reframes X-fill wiring:** the existing calendar-spread strategy is a
**taker** — `ReplayEngine::submit_with_depth` crosses the spread and expects an
immediate `Filled`, else leg-failure/unwind; the research `SingleSetupBacktest` is
bar-level and fills at the bar open. So the FIFO queue model applies to a **future
maker** strategy (none exists yet), while **latency** is the realism that affects the
current taker run.

Wired latency into `ReplayEngine` via a deferred-submit path (config keys
`feed_to_order_latency_ns` / `feed_to_cancel_latency_ns`): an intent is scheduled at
its decision time in a fixed-capacity `DelayLine` and executed against the book as of
`decision + latency`. Authorization and fill happen together at arrival (nothing held
across events), so the atomic leg-pairing/unwind logic is reused unchanged. Zero
latency releases within the same event and is byte-identical to the synchronous
baseline: all 26 tests and the sample replay (`pnl_raw -400,000,000`) are unchanged,
and the real ESU6/ESZ6 run still reproduces net **-$2,422.50** exactly.

Real-data effect on the licensed ESU6/ESZ6 MBO (15,962,987 records), feed→order
latency swept:

```text
latency   completed pairs   result
0         22                net -$2,422.50   (baseline, healthy)
100 us     7                legs out -> leg_execution_failure (halts)
1 ms       3                legs out -> leg_execution_failure (halts)
10 ms      0                legs out -> leg_execution_failure_recovered (halts)
```

The two spread legs are decided from the same book but arrive after the latency, by
which point the book has moved — one leg fills, the other is no longer marketable, so
the engine legs out and fails closed. The mechanical calendar spread **cannot execute
atomically under realistic latency**, which reinforces the firm NO-TRADE verdict:
the strategy is not merely unprofitable, it is not cleanly executable.

Verification: Release 26/26 + ASan/UBSan clean; live still LOCKED (`--live` exit 64).

## 2026-08-01 — Claude — edge-research toolkit + statistical verdict on real data

Continued the edge-research phase after the collaborator completed the aggregate-depth
paper fills (`dc808d8`). Built the remaining research primitives named by the gate,
all integer-only and known-answer tested, and wired the statistics onto the real run:

- `research/roll_adjust.hpp` (`3b2dcde`): additive back-adjustment removing front-month
  roll jumps while preserving intra-contract returns (roll-adjusted continuous data);
- cost-stress monotonicity test (`9180324`): raising the round-trip cost never selects
  more folds, so a cost-fragile edge un-selects (2x stress);
- `research/performance_metrics.hpp` bootstrap CI (`3071ec3`): deterministic
  splitmix64 IID bootstrap confidence interval for the mean return;
- `research/parameter_stability.hpp` (`2f04ecf`): rejects an isolated overfit spike vs.
  a stable plateau in a parameter sweep;
- `usfq_replay --trades` and the control panel now also emit the 95% bootstrap CI on
  the mean round-trip return and a 5% sign-test hit-rate verdict.

Statistical verdict on the real ESU6/ESZ6 paper run (11 closed round trips):

```text
Sharpe -1.789   win rate 0.0%   profit factor 0.00
mean round-trip return 95% CI = [-$297.50, -$152.05]   (entirely below 0)
hit-rate significant (5%) = no
```

The confidence interval lies entirely below zero: the per-trade loss is statistically
real, not noise. Combined with the mandatory significance gate selecting zero folds,
the evidence for the calendar-spread example is a firm NO-TRADE. The toolkit is ready
for real strategy research; live remains LOCKED.

Verification: Release + ASan/UBSan 23/23; Databento v0.62.1 25/25; TSan 21/21.

## 2026-07-31 — Codex — Claude takeover: depth-sweep paper fills and metric correction

Claude's uncommitted aggregate-depth work was completed and hardened without
unlocking live or making any paid/external request:

- `MboBook::depth` emits bounded, best-first aggregate levels and can stop after a
  target quantity; it remains allocation-free;
- `ReplayEngine` copies at most 64 crossing-side levels into a fixed stack buffer for
  every paper IOC leg, including reduce-only unwind;
- `PaperOms` validates the supplied depth against the BBO touch and strict price
  ordering, fails closed on malformed depth, consumes only limit-eligible quantity,
  and books exact per-level cash while reporting integer VWAP;
- buy/sell multi-level fills, limit partial fill, malformed-depth rejection, depth
  ordering/capacity/target behavior, and exact P&L have known-answer coverage.

A correctness error in the preceding metrics batch was also fixed. A completed
two-leg entry or exit is a **paired action**, not a full trade. The earlier report
therefore treated 22 paired actions as 22 round trips and sampled marked equity while
positions were still open. The engine now increments `completed_round_trips` and
samples the metric equity curve only after a successful exit pair. `pairs` remains a
compatibility alias inside the optional metrics object, but now equals closed round
trips. Open end-of-replay exposure is excluded from that closed-trade series.

Corrected commissioned ESU6/ESZ6 result (15,962,987 records, ES $50/point):

```text
paired actions       22          closed round trips  11
fills                44          final positions     0 / 0
gross P&L        -$1,762.50      net P&L          -$2,422.50
Sharpe (per trade)  -1.789       Sortino (per trade)  -0.873
win rate              0.0%       profit factor         0.00
max drawdown     -$2,422.50      worst-decile CVaR    -$422.50
```

Sharpe and Sortino above are per-round-trip, non-annualized ratios. This supersedes
the immediately older entry's 22-round-trip/per-pair metrics. The illustrative
strategy has no validated edge; live remains LOCKED.

Verification: Release warnings-as-errors 21/21; Databento Release 23/23;
ASan/UBSan 21/21; Databento ASan/UBSan 23/23; TSan 21/21; `codex_check.sh` PASS;
real commissioned replay healthy with zero leg failures and flat final inventory.

## 2026-07-31 — Claude — Phase 1: backtest performance metrics on real data

Built the metrics the strategy gate/roadmap require and ran them on real trades:

- `include/usfq/research/performance_metrics.hpp`: integer-only (128-bit isqrt, no
  floating point) Sharpe, Sortino, max drawdown, total return, win rate, profit
  factor, turnover, and tail loss (CVaR). Known-answer tests verify each
  (Sharpe{1,2,3}=2.449, Sortino{2,-1,3}=2.309, CVaR of the worst decile, etc.);
- the replay engine now records a bounded marked-equity curve (one point per
  completed pair); `usfq_replay --trades` emits a third `metrics` JSON line from the
  per-pair return series.

Metrics on the real ESU6/ESZ6 commissioned paper run (22 pairs, ES $50/pt):

```text
Sharpe (per-pair)  -0.329       profit factor    0.48   (<1 = losing)
Sortino            -0.353       win rate         50.0%
max drawdown       $2,642.50    CVaR worst 10%   -$495.62
```

Negative Sharpe and a sub-1 profit factor quantitatively confirm the illustrative
strategy has no edge — the full backtest metrics Codex flagged as missing, now
computed on real data. This describes the realized paper series; it is not a claim of
edge, and live remains LOCKED.

Verification: Release + ASan/UBSan 21/21; Databento v0.62.1 23/23.

## 2026-07-31 — Claude — roadmap execution: significance gate, panel blotter, stabilization

Began executing the agreed edge-first plan in order (see the plan artifact and
`ROADMAP.md`). This batch, all offline and with live still LOCKED:

- **Mandatory significance gate** (`0c91d25`): `PurgedWalkForwardEvaluator::configure`
  gained `require_significance`; when on, a fold must clear both the cost-stressed
  expectancy and the 5% family-wise sign test. `usfq_context_report` enables it; the
  real minute capture still selects zero folds (RTH and ETH) → NO-TRADE holds under
  the stricter gate. Closes Codex's "helper not bound into the selection gate".
- **Persistent panel blotter** (`084af49`, `f60e4bd`): the control panel now selects
  the DBN build for `.dbn` input, accepts two inputs and the cost keys, sends
  `--trades`, and renders a per-fill buy/sell blotter plus a gross/commission/slippage
  /net row on every RUN. Server sends `Cache-Control: no-store` and ignores query
  strings. Closes Codex's four control-panel findings.
- **Repo stabilization (Phase 0)** (`6ee0a7c`): ROADMAP refreshed to reality (M1 DONE,
  S1/O-UI2 evidence updated, edge-first next-order); added the top-level MIT LICENSE.
- **TSan re-verified on today's checkout**: 20/20, no data races (Codex noted the old
  pass was stale).

Verification:

```text
Release + warnings-as-errors: 20/20
ASan + UBSan + warnings-as-errors: 20/20
ThreadSanitizer + warnings-as-errors: 20/20
Optional Databento v0.62.1: 22/22
context_report on real minute data: selected_folds=0 (RTH/ETH), decision no_trade
Negative live gate: --live exits 64
```

## 2026-07-30 — Claude — DBN mapper undefined-price hardening

Reviewed the real-data ingestion path (`src/md/dbn_replay_feed.cpp`) and found it
otherwise correct — deterministic ts_recv/ts_event/sequence/instrument tie-break,
overflow-guarded timestamp casts, proper `ExternalAdapterError` on exceptions, and a
correct one-or-two-file merge including empty-file edges. One defense-in-depth gap:

- a book-placing `Add`/`Modify` carrying DBN's undefined price sentinel
  (`databento::kUndefPrice` = INT64_MAX) would have been passed to the book, which
  only special-cases INT64_MIN, so it could poison the BBO. `map_databento_mbo` now
  rejects an undefined price on price-required actions (fail closed), and the mapper
  test covers undef-price Add/Modify rejection plus continued acceptance of a defined
  price. Cancel is unaffected (it uses the resting order's price, not the event's).

The real ESU6/ESZ6 capture replays unchanged (no valid record carries undef price on
an Add/Modify). Databento v0.62.1: 22/22 tests pass. Live remains LOCKED.

## 2026-07-30 — Claude — slippage cost + reproducible DBN setup

Rounded out the paper cost model (the strategy P0 gate names "fees, spread,
slippage") and made the DBN tooling one-command reproducible:

- added a per-contract adverse `slippage_per_contract` to the paper OMS, mirroring
  commission: accumulated on every fill, subtracted from marked P&L, reported
  separately (`slippage_raw` in the replay JSON), with the optional
  `slippage_per_contract_raw` config key (fail-closed on negative/duplicate). The
  paper OMS already pays the spread by filling at the touch; slippage models the
  adverse fill/impact beyond it;
- extended the engine and config tests: net P&L = gross − commission − slippage, and
  the two costs parse/store together;
- added `tools/setup_databento.sh`, which clones databento-cpp v0.62.1 (if absent)
  and builds/tests `build-dbn` in one command;
- `tools/paper_demo.sh` and the configs now show the slippage line.

Real-data result (ES $50/pt, $2.50/contract commission, one-tick $12.50 slippage,
15,962,987 records): 22 round-trip pairs, gross −$1,762.50, commission −$110.00,
slippage −$550.00, **net −$2,422.50**. Adding realistic costs makes the illustrative
strategy lose more — the plumbing is correct; there is still no edge. Live LOCKED.

Verification:

```text
Release + warnings-as-errors: 20/20 tests passed
ASan + UBSan + warnings-as-errors: 20/20 tests passed
Optional Databento v0.62.1: 22/22 tests passed
paper_demo.sh: sample and real-data net-of-cost breakdowns
Negative live gate: --live exits 64
```

## 2026-07-30 — Claude — commissioned paper simulation on real ES MBO

Rebuilt the DBN tools with the commission model and ran a commissioned paper
simulation end-to-end on the licensed ESU6/ESZ6 MBO capture (already downloaded — no
new market-data spend, no live order):

- checked out databento-cpp v0.62.1 (the version this project validates against) and
  rebuilt `build-dbn` with `USFQ_WITH_DATABENTO=ON`; all 22 DBN tests pass and the
  binary now reports `commission_raw`/`gross_pnl_raw`;
- added `config/paper_commission.conf` (sample values + a $2.50/contract commission)
  and `tools/paper_demo.sh`, a one-command demo that prints a gross/commission/net
  breakdown for the sample and, when the licensed capture is present, for real data;
- the real-data config `data/private/paper-commission-esu6-esz6.conf` (git-ignored;
  holds licensed instrument ids) centers `fair_spread` on the definition-implied
  Sep→Dec spread (~66.75 pts, from the ±7% limit-band centers) — a level, not a
  fitted edge.

Real-data result (ES $50/pt, $2.50/contract, 15,962,987 records):

```text
status=completed healthy=true fault=none
22 round-trip pairs, 44 fills, leg_failures=0, flat at close
gross      -35,250,000,000  (-$1,762.50)
commission   2,200,000,000  (+$110.00)  = 44 fills x $2.50
net        -37,450,000,000  (-$1,872.50)
```

This is the honest finding: the illustrative calendar-spread parameters LOSE money on
real ES data (gross -$1,762.50), and commissions make it worse. It demonstrates the
commissioned execution path working on real market data — not an edge. It is
consistent with the project's walk-forward NO-TRADE conclusion. Live remains LOCKED;
no real order was placed.

## 2026-07-30 — Claude — real-data reference cross-check and health replay

Validated the new contract reference against the licensed ES DBN definition and
re-confirmed the engine on real market data, using already-downloaded captures (no
new market-data spend, no live order):

- the ESU6/ESZ6 definition reports `tick_raw=250000000` — exactly the reference ES
  tick; `expiration_ns` decodes to 2026-09-18 08:30 CT (ESU6) and 2026-12-18 (ESZ6),
  exactly the reference third-Friday expiries. The real definition also carries the
  day's actual `high_limit_raw`/`low_limit_raw` (ESU6 7966.25 / 6928.75), a real-data
  source that could later replace the nominal circuit-breaker band model;
- the full merged ESU6/ESZ6 MBO replay processed all 15,962,987 records with
  `status=completed`, `engine_fault=none`, `healthy=true`, near-book peak
  11,121 orders / 1,426 levels, far 127 / 109, and 247,463 cross-file receive-time
  ties (a known research caveat). The validation config uses an intentionally
  unreachable entry threshold, so it deliberately produces zero trades.

Note: this replay used the pre-existing `build-dbn` binary, which predates the
commission model (rebuilding the DBN tools needs the databento-cpp source, which is
not checked out). Real-data runs report gross P&L; the commission model is exercised
end-to-end on the CSV sample. No profitable real strategy exists to simulate — the
project's own walk-forward on this data selected zero folds (NO-TRADE).

## 2026-07-30 — Claude — commission model and net-of-fees paper P&L

Added a deterministic execution-cost model so paper simulations report P&L net of
fees — part of the strategy P0 gate's "fees, spread, slippage" requirement, done
offline with no new market-data spend:

- the paper OMS charges a per-contract, per-fill commission (raw P&L units) on every
  fill; `marked_pnl` subtracts the accumulated commission, so the daily-loss kill and
  all P&L reporting are net of fees; frictionless (0) by default;
- `RiskConfig.commission_per_contract` carries it; the engine sets it on the OMS;
  `usfq_replay` JSON now reports `commission_raw` and `gross_pnl_raw` alongside the
  net `pnl_raw`;
- the runtime config gained an optional `commission_per_contract_raw` key (negative
  and duplicate values fail closed; default 0, backward compatible);
- `ref::commission_raw_from_cents` / `raw_from_cents` convert a real dollar fee to raw
  units (e.g. $2.50 on ES = 50,000,000 raw); `risk_limits` reuses `raw_from_cents`;
- tests: engine-level net = gross − commission on the four-fill sample, config-parser
  cases, and the reference conversions.

Illustrative run (checked-in sample, ES $50/pt, $2.50/contract):

```text
4 fills; gross -400,000,000 (-$20.00); commission 200,000,000 ($10.00);
net -600,000,000 (-$30.00); healthy=true.
```

This is the honest result: the sample machinery loses money, and commissions make it
worse — reinforcing NO-TRADE. It demonstrates the cost plumbing, not an edge. Live
remains LOCKED; no real order was placed and no market-data budget was spent.

Verification:

```text
Release + warnings-as-errors: 20/20 tests passed
ASan + UBSan + warnings-as-errors: 20/20 tests passed
Negative live gate: --live exits 64
```

## 2026-07-30 — Claude — engine-level fault and snapshot-recovery tests

Advanced the offline-testable portion of the snapshot/recovery P0 gate at the engine
level (the book-level flag handling already had known-answer tests):

- added `test_engine_faults_and_recovery` to `tests/replay_engine_test.cpp` using the
  deterministic array feed;
- a live book that receives an `F_MAYBE_BAD_BOOK` gap faults `BookRejected`, latches
  the risk kill, and stops replay after the two clean events — the engine never
  trades through a poisoned book;
- an out-of-range instrument id faults `InvalidInstrument` before any book mutation;
- per the runbook recovery procedure, a fresh engine rebuilds from a snapshot
  (`Clear` + snapshot adds ending with `F_LAST`) and becomes healthy with the near
  book ready and the untouched far book not ready.

Heartbeat, reconnect, weekly-session replay, and symbol-remap handling require the
live adapter and remain out of scope for offline work.

Verification:

```text
Release + warnings-as-errors: 20/20 tests passed
ASan + UBSan + warnings-as-errors: 20/20 tests passed
Negative live gate: --live exits 64
```

## 2026-07-30 — Claude — runtime config ↔ contract reference binding

Continued the "real contract definitions → compact-ID mapping into the runtime risk
config" P0 sub-item, offline and backward-compatible:

- added an optional integer `contract_product` runtime-config key (index into
  `usfq::ref::kEquityIndexProducts`: `0=ES … 7=M2K`) that binds a config's compact
  instruments to a validated product; a calendar spread's two legs share one product;
- the loader now cross-checks that `tick_size_raw` equals that product's reference
  tick and fails closed (`invalid_value`) on any disagreement, removing the
  hand-copied-tick error class;
- the key is optional and unbound by default (`contract_product_code == -1`), so all
  existing configs load unchanged; duplicate, out-of-range, and negative values fail
  closed with their own checks (no required-field bookkeeping);
- extended `tests/runtime_config_test.cpp` with matching-tick load, mismatched-tick
  rejection, out-of-range, negative, duplicate, backward-compatibility, and
  value-stored cases; documented the key in `docs/CONTRACT_REFERENCE.md` and the
  sample `config/paper.conf` (left commented — the sample uses non-ES sample values).

Verification:

```text
Release + warnings-as-errors: 20/20 tests passed
ASan + UBSan + warnings-as-errors: 20/20 tests passed
Sample paper replay: status=completed, healthy=true, engine_fault=none
Negative live gate: --live exits 64
```

Live remains LOCKED. This binds and validates reference data; it is not calibration
and asserts no edge.

## 2026-07-30 — Claude — contract reference and data-snooping gate

Advanced two open P0 gates offline without touching the live lock, fabricating
alpha, or spending licensed-data budget:

- extracted the civil-calendar primitives (`days_from_civil`, `civil_from_days`,
  `weekday_from_days`, a generalized `nth_weekday_of_month`, `floor_div`) into a
  shared `include/usfq/core/civil_time.hpp` and refactored the session clock to
  use it, removing the duplicated implementation with no behavior change;
- added `include/usfq/ref/instrument_ref.hpp`: validated, header-only, allocation-
  free reference data for the CME equity-index family (ES/MES, NQ/MNQ, YM/MYM,
  RTY/M2K) — tick in the DBN 1e-9 price scale, USD point value in integer cents
  (with a compile-time tick-value cross-check), quarterly month codes, third-Friday
  expiry, the eight-day liquidity roll convention, circuit-breaker price-limit
  bands, `pnl_raw`→cents conversion, and raw contract-symbol parse/format with the
  CME single-digit-year pivot rule;
- added `include/usfq/research/multiple_testing.hpp`: an integer-only,
  Bonferroni-corrected one-sided binomial sign test (continuity-corrected normal
  approximation, standard-normal z table, no floating point) as a data-snooping
  control, plus a non-mutating `fold_training_family_wise_significant` adapter in
  the walk-forward that never alters the validated selection or `selected_folds()`;
- added `include/usfq/ref/risk_limits.hpp`: a validated derivation of
  `exec::InstrumentRiskLimits` (tick size from the reference, exposure caps and
  collar supplied by the operator) and a dollar→raw daily-loss converter, removing a
  hand-copied-tick class of error while keeping instrument_ref.hpp a pure leaf;
- added the always-built `usfq_contract_ref` operator CLI, which resolves a raw
  contract symbol to product, expiry, roll, tick/point value, and (given a
  settlement) circuit-breaker limit bands as one JSON object (exit 64 usage / 65
  unrecognized symbol); documented in `docs/CONTRACT_REFERENCE.md`;
- added known-answer tests `tests/instrument_ref_test.cpp` (products, month codes,
  expiry/roll ground truth 2020–2035, symbol parse/format round trips, tick-aligned
  limit bands), `tests/multiple_testing_test.cpp` (z lookup monotonicity, the
  60/100-passes-single-fails-family-wise data-snooping case, fail-closed edges), and
  `tests/ref_risk_limits_test.cpp` (reference-derived limits and dollar↔raw round
  trip);
- reviewed the two untrusted-input parsers (CSV replay feed and runtime config) and
  found both correct and fail-closed; added regression tests locking the contracts:
  `tests/market_data_test.cpp` now covers wrong field count, empty field, trailing
  junk, invalid action/side codes, over-a-byte flags, integer overflow, and
  header-only-on-line-1 (plus accepted negative timestamps/prices and side `None`);
  `tests/runtime_config_test.cpp` now covers unknown key, no-`=`, duplicate key,
  missing field, non-integer, negative order quantity, above-uint32 range, colliding
  source instruments, semantic validation failures (exit≥entry, order_qty>limit),
  the accepted negative fair spread, and CRLF trimming.

Scope and non-claims: the reference values follow published CME contract
specifications and are consistent with the tick observed in the licensed ES DBN
definition; expiry is the un-holiday-adjusted third Friday; the roll is a liquidity
convention, not an exchange rule; the sign test covers hit rate only and is not a
proof of edge. Compact-ID mapping into the runtime risk config and integration
remain. Live stays LOCKED; the walk-forward decision path is unchanged.

Verification:

```text
Release + warnings-as-errors: 20/20 tests passed
ASan + UBSan + warnings-as-errors: 20/20 tests passed
New instrument_ref_test: 35 assertions PASS
New multiple_testing_test: 20 assertions PASS
New ref_risk_limits_test: 6 assertions PASS
Hardened market_data_test: CSV fail-closed contract, 12 new assertions PASS
Hardened runtime_config_test: config fail-closed contract, 13 new assertions PASS
Refactored session_clock_test: unchanged, PASS
usfq_contract_ref ESZ6 @7500.00: expiry 2026-12-18, roll 2026-12-10,
  bands 6975.00/6525.00/6000.00 down, 8025.00 up
usfq_contract_ref unknown symbol: exit 65; missing --symbol: exit 64
Sample paper replay: healthy=true, pnl_raw=-400000000 (=-$20.00 at ES $50/pt)
Negative live gate: --live exits 64
```

Exact commands:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DUSFQ_WARNINGS_AS_ERRORS=ON
cmake --build build --parallel 8
ctest --test-dir build --output-on-failure

cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug \
  -DUSFQ_WARNINGS_AS_ERRORS=ON -DUSFQ_ENABLE_SANITIZERS=ON
cmake --build build-asan --parallel 8
ctest --test-dir build-asan --output-on-failure
```

These tests prove deterministic reference data and a stricter fail-closed research
gate, not profitability. The reference module is data, not a recommendation.

## 2026-07-29 — Codex — session-aware blocked walk-forward

Strengthened the offline research gate without changing strategy thresholds or
the live lock:

- added an allocation-free CME equity-index session clock using Central Time;
- classified RTH as `08:30-15:00 CT`, ETH as the remaining open Globex
  minutes, and `16:00-17:00 CT` plus the weekend as closed;
- implemented the post-2007 US DST rule with exact second-Sunday March and
  first-Sunday November transition tests;
- added a fixed-capacity blocked walk-forward state machine:
  `Train -> 20-bar Embargo -> untouched Test`;
- open outcomes are purged at fold boundaries, contract rolls, and intraday
  session gaps;
- each fold may select only the setup/horizon with the best positive
  training average after a provisional 1.0-point round-trip cost and the
  existing minimum observation gate; if no candidate qualifies, the untouched
  Test fold deliberately remains empty;
- retained a separately labelled fixed-specification OOS diagnostic so a
  rejected training selection cannot be silently presented as an executed
  strategy.

Official schedule basis:

- CME Group: equity-index futures trade Sunday-Friday `17:00-16:00 CT` with
  daily maintenance `16:00-17:00 CT`;
- CME Group US trading-hours reference: `08:30-15:00 CT`;
- NIST: US DST begins on the second Sunday in March and ends on the first
  Sunday in November.

Licensed-data result:

```text
Daily: 1,557 bars, 3 folds, selected_folds=0.
Minute classification:
  RTH=99,029 bars, ETH=255,107 bars, closed=0.
RTH: 5 folds, selected_folds=0.
ETH: 5 folds, selected_folds=0.
Selected untouched OOS observations=0 by fail-closed design.

Fixed-specification RTH OOS after provisional 1-point cost:
  pullback -0.985/-1.007/-0.722 points at 1/5/20 bars;
  breakout -0.945/-1.091/-0.854;
  reversal -1.005/-1.127/-1.674.
Fixed-specification ETH OOS after provisional 1-point cost:
  pullback -1.020/-1.068/-1.236 points;
  breakout -1.094/-1.196/-1.068;
  reversal -0.982/-0.979/-1.355.

Decision: NO-TRADE; actionable=false; --live remains LOCKED.
```

Verification:

```text
Release + warnings-as-errors: 17/17 tests passed
ASan + UBSan + warnings-as-errors: 17/17 tests passed
Optional Databento v0.62.1 Release: 19/19 tests passed
Optional Databento v0.62.1 ASan + UBSan: 19/19 tests passed
Real Daily blocked walk-forward under ASan/UBSan: PASS
Real RTH/ETH blocked walk-forward under ASan/UBSan: PASS
No-argument context report: exit 64
Mixed-timeframe context report: fail closed, exit 65
Negative live gate: exit 64
```

Refreshed operator evidence:

- `docs/reports/USFQ_RESEARCH_REPORT_TR_2026-07-29.md`;
- five-page `output/pdf/USFQ_Research_Report_TR_2026-07-29.pdf`;
- `output/reports/screenshots/03_walk_forward.png`.

This is a fixed-threshold blocked walk-forward diagnostic, not final
calibration. Roll-adjusted prices, parameter-neighborhood selection, real
commission/spread/slippage/queue costs, MBO confirmation, and an IBKR Paper
soak remain open gates.

## 2026-07-29 — Codex — overlap-purged diagnostic and operator report

Strengthened the context diagnostic without changing the live lock:

- added reusable, fixed-capacity `PurgedForwardAnalyzer`;
- entry remains next-bar open; outcomes crossing an instrument roll are
  purged;
- overlapping candidates for the same setup/horizon are suppressed instead
  of being counted as independent observations;
- incomplete tail outcomes are reported explicitly;
- `research_gate_passed` now requires both minimum observations (Daily 100,
  Minute 1,000) and positive average after a provisional 1.0-point round-trip
  cost;
- added exact known-answer coverage for next-open entry, 1/5-bar horizons,
  overlap suppression, roll purge, and incomplete tail handling.

Real licensed context result:

```text
Daily:
  Trend Pullback N=47/27/17 at 1/5/20 bars; gates all FAIL.
  Breakout N=17/14/9; positive provisional cost-stressed averages but
  every sample gate FAILS (minimum N=100).
Minute:
  all nine setup/horizon combinations meet the sample gate;
  every provisional 1.0-point cost-stressed average is negative;
  every research gate FAILS.
Latest closed bar:
  no Trend Pullback, Breakout, or Support Reversal candidate.
Decision:
  NO-TRADE; actionable=false; --live remains LOCKED.
```

Engineering verification:

```text
Release + warnings-as-errors: 15/15 tests passed
ASan + UBSan + warnings-as-errors: 15/15 tests passed
Optional Databento v0.62.1 Release: 17/17 tests passed
Optional Databento v0.62.1 ASan + UBSan: 17/17 tests passed
Real daily/minute context under ASan/UBSan: PASS
Real definition/MBO/statistics inspection under ASan/UBSan: PASS
Real merged MBO replay: 15,962,987 events, healthy=true, engine_fault=none
No-argument context report: exit 64
Mixed-timeframe context report: fail closed, exit 65
Negative live gate: exit 64
```

Operator-facing evidence was saved as:

- `docs/reports/USFQ_RESEARCH_REPORT_TR_2026-07-29.md`;
- `output/pdf/USFQ_Research_Report_TR_2026-07-29.pdf`;
- `output/reports/screenshots/01_market_context.png`;
- `output/reports/screenshots/02_research_gates.png`.

## 2026-07-29 — Codex — licensed ES context package and first diagnostic

Authorized scope:

- the operator explicitly approved the previously costed `$1.36` context
  package;
- immediately before submission, `metadata.get_cost` reproduced the exact
  query total `$1.35308422148228`;
- account job history was checked before each submission; no matching job was
  present and each query was submitted exactly once:
  - `GLBX-20260729-HGPE6JWQVF`: `ES.v.0`, `ohlcv-1d`,
    `2021-07-29/2026-07-29`;
  - `GLBX-20260729-99T3LRFP5B`: `ES.v.0`, `ohlcv-1m`,
    `2025-07-29/2026-07-29`;
  - `GLBX-20260729-LKSWLSNN8J`: `ES.v.0`, `statistics`,
    `2021-07-29/2026-07-29`;
- all jobs used continuous input symbology, instrument-ID output, DBN/zstd,
  yearly file splitting, and Batch download rather than repeat-billed
  streaming.

Actual cost and size:

```text
ohlcv-1d:  $0.01542873680592,     1,557 records,     87,192 billed bytes,
                                             303,512-byte package
ohlcv-1m:  $1.29287421703339,   354,136 records, 19,831,616 billed bytes,
                                           5,679,812-byte package
statistics: $0.04478126764297,  751,305 records, 48,083,520 billed bytes,
                                          16,366,072-byte package
total:      $1.35308422148228, 1,106,998 records, 68,002,328 billed bytes,
                                          22,349,396 package bytes
```

Validation:

- official C++ Batch download verified declared size and SHA-256 for all data,
  manifest, metadata, and condition files;
- all six daily, two minute, and six statistics DBN files are DBN v3 with
  `partial=0`, `not_found=0`;
- OHLCV inspection found zero invalid bars and zero per-instrument timestamp
  regressions across 1,557 daily and 354,136 minute records;
- statistics inspection found the expected opening, indicative opening,
  settlement, session high/low, cleared volume, highest bid/lowest offer, open
  interest, and fixing-price records with zero per-type timestamp regressions;
- daily/statistics conditions contain 1,567 available, 9 degraded, and 13
  missing dates; minute conditions contain 317 available, 7 degraded, and 13
  missing dates. The missing dates in these query ranges are Saturdays;
  degraded dates remain explicit exclusions/caveats for calibration;
- continuous mapping crossed 20 instruments in the five-year daily range and
  four transitions in the one-year minute range.

Added offline evidence tools:

- extended `usfq_dbn_inspect` with OHLCV validity/range/volume and
  statistics-type integrity summaries;
- added `usfq_context_report`, which feeds completed DBN bars through the
  deterministic technical context, keeps prices fixed-point, rejects mixed
  timeframes/out-of-order records, and excludes forward observations crossing
  a contract transition;
- the report emits context candidates only, is explicitly non-actionable, and
  never constructs an order or bypasses `RiskGateway`.

Latest closed historical context (`2026-07-28`, not live):

```text
daily close 7494.75; SMA21/50/100/200
7536.75/7508.015/7369.685/7107.745; EMA20 7511.568;
ATR14 78.359; RSI14 48.34; MACD histogram -10.966 but change +2.953;
prior Support/Resistance 7411.75/7632.00; Hoffman slope/ATR -33.47%;
daily context confirmations 3/5; no Long candidate.

last 1-minute close 7494.75; positive short MA stack and 4/5 context
confirmations, but RSI14 74.39 and no pullback/breakout/reversal candidate.
```

Initial no-lookahead forward candidate diagnostic:

```text
Daily breakout default: only 17/17/13 usable observations at 1/5/20 bars;
gross averages +8.529/+36.471/+66.231 points. This sample is too small and
not walk-forward evidence.

One-minute defaults after provisional 1.0-point round-trip cost:
trend pullback average -1.009/-1.012/-1.053 points at 1/5/20 bars;
breakout average -1.014/-1.107/-0.931 points;
support reversal average -0.981/-0.927/-1.038 points.
```

These diagnostics enter at the next bar open, never use current-bar future
prices, and exclude roll-crossing outcomes. They do not model MBO confirmation,
queue position, exits, overlapping-position constraints, actual commissions,
or walk-forward parameter selection. The one-minute defaults therefore have
no demonstrated standalone edge; the daily breakout observation is a research
hypothesis only. Live remains locked.

Verification:

```text
Release + warnings-as-errors: 14/14 tests passed
ASan + UBSan + warnings-as-errors: 14/14 tests passed
Optional Databento v0.62.1 Release: 16/16 tests passed
Optional Databento v0.62.1 ASan + UBSan: 16/16 tests passed
Real daily context report under ASan/UBSan: PASS
Real minute context report under ASan/UBSan: PASS
Real statistics inspection under ASan/UBSan: PASS
No-argument context report: exit 64
Mixed-timeframe context report: fail closed, exit 65
Negative live gate: exit 64
```

## 2026-07-29 — Codex — licensed Databento MBO validation

Scope and evidence:

- completed the existing, single-submit Databento jobs without creating a
  duplicate streaming request:
  - definition `GLBX-20260729-BWPKNFM73M`;
  - MBO `GLBX-20260729-WRLNVMU5F8`;
- downloaded both packages through the official C++ Batch API; declared size
  and SHA-256 validation passed for every data/support file;
- `condition.json` reported `available` for `2026-07-28`; metadata confirmed
  `GLBX.MDP3`, raw symbols `ESU6,ESZ6`, `stype_out=instrument_id`, DBN/zstd,
  and the exact one-day UTC interval;
- definition mapping produced ESU6 ID `42140870`, ESZ6 ID `10252`, and ES tick
  `250000000` in DBN's 1e-9 scale;
- DBN inspection found 15,962,987 MBO records, zero `MAYBE_BAD_BOOK`, zero
  receive-time regressions, zero backward non-snapshot sequences, zero invalid
  actions/sides, and no partial/not-found symbol;
- made side-unspecified records explicit as `Side::None`; they are not
  misclassified as aggressive buys and cannot be used in an order request;
- the first real replay deliberately stopped at 8,192 near-book orders with
  `capacity_exceeded`; added exact reject diagnostics and high-water marks,
  then sized the fixed validation book to 65,536 orders / 8,192 levels;
- the complete non-trading merged replay processed all 15,962,987 records,
  stayed healthy, emitted no signals/orders/reports, and ended flat with:
  - ESU6 peak 11,121 orders / 1,426 levels;
  - ESZ6 peak 127 orders / 109 levels;
  - order/level headroom approximately 5.8x/5.7x for the larger book;
  - 247,463 cross-file receive-timestamp ties, retained as a research caveat.

Cost and size:

```text
definition: $0.00000113993883, 2 records, 3,477-byte package
MBO:        $1.49856236726046, 15,962,987 records,
            893,927,272 billed bytes, 262,416,846-byte package
```

Final replay evidence:

```text
status=completed records=15962987 events=15962987
signals=0 reports=0 positions=0/0 pnl_raw=0
last_book_apply=applied engine_fault=none healthy=true
near_peak_orders=11121 near_peak_levels=1426
far_peak_orders=127 far_peak_levels=109
```

Verification:

```text
Release + warnings-as-errors: 14/14 tests passed
ASan + UBSan + warnings-as-errors: 14/14 tests passed
Optional Databento v0.62.1 Release build: 16/16 tests passed
Official Batch size/SHA-256 checks: PASS
Definition/MBO DBN inspection: PASS
Full licensed merged replay: PASS
Negative live gate remains locked
```

This validates the historical DBN adapter and capacity for this capture only.
The receive-timestamp tie count, contract multiplier/session reference data,
additional peak/regime days, live recovery, and out-of-sample alpha remain
open gates.

## 2026-07-29 — Codex — long-only context/microstructure research

Scope:

- replace indicator-voting with separate trend/regime, location/volume, and
  MBO execution-confirmation gates;
- add deterministic SMA/EMA, Wilder RSI/ATR, MACD, Hoffman EMA20 slope,
  rolling levels, exact trade-at-price volume profile, rolling trade flow, and
  normalized OFI research features;
- add distinct trend-pullback, breakout-acceptance, and support-reversal long
  setups that emit research signals only and cannot bypass `RiskGateway`;
- verify known-answer formulas, no-lookahead state transitions, capacity
  failure, contradictory signals, spread/liquidity filters, and live lock;
- kept calibration parameters explicitly unvalidated until licensed Databento
  data supports walk-forward and out-of-sample testing with costs;
- preserved side-unspecified DBN/CSV trades as `Side::None` instead of
  misclassifying them as buys, while book mutations and order requests with no
  side fail closed.

Verification:

```text
Release + warnings-as-errors: 14/14 tests passed
ASan + UBSan + warnings-as-errors: 14/14 tests passed
Optional Databento v0.62.1 Release build: 16/16 tests passed
git diff --check: clean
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

cmake --build build-dbn --parallel 2
ctest --test-dir build-dbn --output-on-failure
```

These tests prove deterministic formulas, gating, and failure behavior, not
profitability. The long setup defaults remain provisional; integration with
licensed daily/intraday/MBO data, costed walk-forward selection, and paper soak
remain P0.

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
