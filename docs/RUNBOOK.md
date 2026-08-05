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

Add `--trades` to also print a per-fill blotter and a `metrics` line (Sharpe, drawdown,
win rate, profit factor, CVaR, the mean-return 95% bootstrap CI, and a sign-test
hit-rate verdict) over the closed round-trip returns. For contract reference data,
`usfq_contract_ref --symbol ESZ6 [--settlement 7500.00]` prints tick/point value,
expiry, roll, and price-limit bands as JSON.

For a commissioned paper simulation with a human-readable gross/commission/net
breakdown, run `./tools/paper_demo.sh`. It replays the checked-in sample with
`config/paper_commission.conf`, and — when the optional DBN tools and the licensed
capture are present — the real ESU6/ESZ6 MBO. It never places a real order and never
unlocks live. The DBN tools are built against databento-cpp v0.62.1
(`USFQ_WITH_DATABENTO=ON`, see section 4).

### Test execution realism (feed→order latency)

A marketable order does not reach the matching engine instantly. Set
`feed_to_order_latency_ns` in the config (nanoseconds; `0` = the byte-identical
zero-latency baseline) and the engine fills the order against the book as of
`decision + latency`, so adverse selection can only worsen fills.

- **One command:** `./tools/latency_sweep.sh` sweeps the sample fixture and, if the
  DBN build and licensed data are present, the real ESU6/ESZ6 MBO, printing completed
  pairs / fills / leg failures / net P&L per latency. On the real capture, `0` latency
  reproduces net -$2,422.50, while a realistic 100µs delay legs the spread out
  (one leg fills, the other is no longer marketable → `leg_execution_failure`).
- **Interactively:** in the control panel (`python3 tools/usfq_control.py` →
  `http://127.0.0.1:8787`), set the **Order latency (µs)** field and press RUN.

### Test the maker side (passive fills, adverse selection)

The paper OMS fills a marketable order on contact — honest for a taker, optimistic for a
maker. `usfq_maker` drives the real price-time queue model (`exec::MakerOrder`) instead:
it rests one lot at the touch on both sides and only fills once nothing rests ahead and an
aggressor reaches it, then marks each fill out against the mid 10 / 100 / 1000 book-updates
later, net of commission.

- **One command:** `./tools/maker_probe.sh` runs it over the licensed ESU6 MBO and prints,
  per horizon, win rate / Sharpe / mean P&L-per-fill with a 95% CI and the Bonferroni gate.
  The result is firm NO-TRADE: passive spread capture does not survive adverse selection net
  of fees (short-horizon fills are heavily adversely selected; at long horizon the mean loss
  converges to the commission). See `docs/reports/EDGE_SEARCH_FINDINGS_2026-08-02.md`.

## 3. Use a research dataset

1. Request GLBX.MDP3 with schema MBO and include the reconstruction snapshot.
2. Keep raw Databento instrument IDs in immutable metadata, but map the selected
   near/far contracts to compact engine IDs `0` and `1`.
3. Prefer the optional official C++ DBN adapter. Build with
   `USFQ_WITH_DATABENTO=ON`, set `source_near_instrument` and
   `source_far_instrument`, then pass `.dbn` or `.dbn.zst` directly. CSV remains
   a dependency-free diagnostic path.
   If a batch job was created with `split_symbols=true`, pass the two files as
   two repeated `--input` arguments. The replay feed merges them
   deterministically by receive timestamp, exchange timestamp, sequence, then
   instrument ID.
4. Set `fair_spread_raw`, thresholds, tick size, and risk limits from a versioned
   research result. Do not copy the sample ES-like values into production.
5. Run replay and retain the config hash, input hash, executable commit, output,
   and sanitizer result.

The sample config exists only to prove code paths. It is not a recommendation or
profitable parameter set.

## 4. Download and validate a completed Databento batch

Keep the API key outside the repository. The local convention is a mode-`600`
file at `~/.config/usfq/databento.env` containing only:

```bash
export DATABENTO_API_KEY='...'
```

Build the optional tools, then download a completed job into the ignored
`data/private` tree. The one-command path clones databento-cpp v0.62.1 (if absent)
and builds/tests `build-dbn`:

```bash
./tools/setup_databento.sh
```

Or configure it explicitly:

```bash
cmake -S . -B build-dbn -DCMAKE_BUILD_TYPE=Release \
  -DUSFQ_WITH_DATABENTO=ON \
  -DUSFQ_DATABENTO_SOURCE_DIR=/path/to/databento-cpp \
  -DUSFQ_WARNINGS_AS_ERRORS=ON
cmake --build build-dbn --parallel 2

source ~/.config/usfq/databento.env
./build-dbn/usfq_databento_batch \
  --job <completed-job-id> \
  --output "$PWD/data/private"
unset DATABENTO_API_KEY
```

The downloader refuses non-completed jobs and insufficient disk space. The
official Databento client checks every downloaded file's declared size and
SHA-256. Inspect all definition and MBO files before replay:

```bash
./build-dbn/usfq_dbn_inspect \
  data/private/<job-id>/*.dbn.zst
```

Reject a capture if the requested symbol is missing or partial, metadata does
not identify `GLBX.MDP3` and the requested schema, timestamps are invalid, the
book reports a gap/corruption/capacity fault, or the batch support files report
missing/pending dataset conditions. Keep `manifest.json`, `metadata.json`,
`condition.json`, config hash, executable commit, and replay JSON with the
research evidence; never commit the licensed DBN files.

For minute context, `usfq_context_report` classifies CME equity-index minutes
as RTH (`08:30-15:00 CT`), ETH (the remaining open Globex minutes), or closed.
It emits five blocked `Train -> Embargo -> untouched Test` folds per open
session bucket. A fold with no training setup/horizon that meets both the
minimum observation and provisional cost gate must report `selected=false`;
never reinterpret its separately labelled fixed-specification OOS diagnostic
as an executed strategy.

For two split MBO files:

```bash
./build-dbn/usfq_replay \
  --input data/private/<job-id>/<near-file>.mbo.dbn.zst \
  --input data/private/<job-id>/<far-file>.mbo.dbn.zst \
  --config data/private/<validation.conf> \
  --paper
```

Timestamp ties across independently split files cannot recover an ordering that
is absent from the artifacts. The deterministic tie-break makes replay
repeatable, but tie incidence must be measured before the result is used for
microstructure research.

The replay JSON also reports `last_book_apply`, current order/level counts, and
per-book peak order/level counts. A real capture is accepted for capacity only
when the replay completes and each peak remains below 50% of its fixed limit.
`capacity_exceeded` is not a tuning warning; it poisons the book and invalidates
the entire run.

## 5. Failure recovery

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

## 6. Verify the OMS failure matrix

```bash
./build/client_id_store_test
./build/simulated_oms_test
./build/leg_unwind_test
```

The three programs must report `ALL PASSED`. A simulated pass is necessary
software evidence; it does not replace a broker certification environment or a
real account snapshot.

## 7. Live-mode rule

`--live` is a negative test today and must return exit code 64. See
`docs/LIVE_READINESS.md`; no code-only change is sufficient to unlock it.

## 8. Connect the IB paper account (real broker, no money)

A legitimate "real connection, no real money" milestone: connect the engine to
Interactive Brokers' **paper** (demo) account. It validates the execution path against
a real broker; it does not create an edge (the search verdict is NO-TRADE).

**The operator holds the credentials — this software never sees a password.** You log
into TWS / IB Gateway yourself; the adapter only speaks to the local API socket.

1. Launch **IB Gateway** (or TWS) and log into the **paper** account (username starts
   with a lowercase; the account id begins **`DU`**). Gateway is lighter than TWS.
2. Enable the API: **Configure → Settings → API → Settings**:
   - check **Enable ActiveX and Socket Clients**;
   - note the **Socket port** — paper TWS defaults to **7497**, paper Gateway to **4002**;
   - add **127.0.0.1** under **Trusted IPs**;
   - leave **Read-Only API** checked for the connection probe (uncheck it only when you
     are ready to place the single test order).
3. Confirm the connection (no order placed):

   ```bash
   ./build/usfq_ib_probe --port 7497   # or --port 4002 for IB Gateway
   ```

   It prints the server version, the managed accounts, and `all_accounts_paper`. Exit 0
   means a paper (`DU*`) account is connected; exit 66 means a **non-paper** account was
   seen and the adapter refuses to treat it as tradeable. The `DU*` check — not the port
   number — is the authoritative paper gate (`broker::is_paper_account`).

The single manual test order is the next step and is placed only against a `DU*`
account, with an explicit confirmation, once the probe reports exit 0.

### The single paper test order (real broker, no money)

Once the probe is green, place ONE micro-contract round trip through the official IB
Python API (reliable encoding of the large `PLACE_ORDER` message). First, in Gateway,
**uncheck Read-Only API** (Configure → Settings → API → Settings → Apply/OK). Then:

```bash
python3 -m venv ~/.ibenv && ~/.ibenv/bin/pip install -q ibapi
~/.ibenv/bin/python tools/ib_paper_test_order.py --port 4002
```

`tools/ib_paper_test_order.py` re-checks the `DU*` paper gate, buys 1 MES at market, waits
for the fill, then sells 1 to flatten (net-zero round trip), printing the executions. It
is a **plumbing** milestone — it proves the order path end to end, not any edge (the
research verdict is NO-TRADE; the round trip pays the spread, e.g. −$2.50 on MES). It
places NO order on a non-paper account and never touches `--live`.

### Execution-path soak (bounded reliability test)

To exercise the order path over time — repeated lifecycles, submit→fill latency, real
commissions, connection stability, and flat-position discipline — run the soak:

```bash
~/.ibenv/bin/python tools/ib_paper_soak.py --port 4002 --cycles 5 --interval 20
```

Each cycle is a self-flattening MES round trip; a `try/finally` FLATTEN reads the real
position and offsets it to zero on every exit (guard trip, error, Ctrl-C), and the soak
stops early if net loss exceeds `--max-loss-usd`. It prints a report: cycles, fills,
latency min/median/max, gross/commission/net P&L, disconnects, and the final (flat)
position. This is **not a strategy** — it is expected to bleed the spread + fees (no edge);
it proves the execution path is reliable and stays flat. A sample 4-cycle run: 8 fills,
median submit→fill ≈ 325 ms, net −$12.38, 0 disconnects, final position FLAT.

### Route an ENGINE order to the live paper broker (the wiring milestone)

The steps above send hand-built or Python orders. `usfq_ib_route` instead drives a paper
round trip using the engine's OWN order type (`usfq::exec::OrderRequest`) through the
reusable, `DU*`-gated live sink (`broker::ib::IbPaperOrderSink`): the engine's order is
translated by the tested bridge (`broker::ib::to_ib_order`), sent over the in-repo C++
adapter, and the broker's fill returns as the engine's own `usfq::exec::ExecutionReport`
(average price parsed back into the 1e-9 raw scale). With Read-Only API **unchecked**:

```bash
./build/usfq_ib_route --port 4002 --symbol MES --month 202609 --qty 1
```

It buys 1 contract, waits for the fill, then sells 1 to flatten (net zero), printing each
leg as an engine execution report and the raw broker executions. The sink is fail-closed:
it refuses any non-paper (`DU*`) account, caps the per-session order count and per-order
size, and rejects `Side::None`/non-positive qty. This wires the **order path** only — the
signal/strategy layer and live market data are a separate, larger milestone, and the engine
has no edge (verdict NO-TRADE), so the round trip simply pays the spread (e.g. −$1.25 on
MES). Exit codes: 0 ok; 64 usage / `--live` / unknown symbol / unparseable `--limit`; 65
connect failure; 66 non-paper account; 67 a leg did not fill or the position may be non-flat.
`--limit <price>` sends a price-protected LMT instead of the default MKT. A live run on the
paper account `DUR597098` filled BUY 1 MESU6 @ 7614.75 → SELL 1 @ 7614.50 → flat, exit 0.

### Run the continuous paper trading daemon (the always-on system)

`usfq_ib_daemon` is the always-on paper system: it connects, subscribes to two contract
months, and runs the strategy + risk gate + session accounting in a loop indefinitely,
reconnecting if the socket drops, enforcing kill switches, heartbeating status, and always
flattening on exit.

```bash
./build/usfq_ib_daemon --port 4002 --symbol ES --near 202609 --far 202612 \
  --seconds 0 --heartbeat 10 --max-loss-usd 100 --max-intents 0 --max-pos 5 \
  --commission-usd 2.50 --log ~/usfq_daemon.log
```

`--seconds 0` runs until Ctrl-C (SIGINT) or a tripped kill switch. Kill switches
(`--max-loss-usd` net marked loss, `--max-intents`, `--max-pos`) halt the loop and flatten.
On ANY exit — signal, duration, or a kill switch — it flattens every open position
(fail-closed) and prints a final `=== STOP … flat=yes … net=… ===` line. Structured events go
to stdout and, with `--log PATH`, an append file. Exit 0 if flat at the end, else 67.

**This is INFRASTRUCTURE, not a profit engine.** The research verdict is firm NO-TRADE — with
no edge, running this continuously loses the spread + fees every cycle (the daemon prints a
NO-EDGE banner and reports the honest cost). It is **dry-run by default**; `--arm` places real
paper orders only when the server confirms a **REAL-TIME** feed. A paper account without a paid
CME data subscription is served 15-min **DELAYED** data, so it runs dry-run until you add
real-time data (IBKR portal → Market Data Subscriptions). A verified live run (ES U6/Z6,
delayed, 22 s): ENTER intent → heartbeats (pos +1/−1) → duration stop → flatten → flat, exit 0,
net −$72.50 (−$10.00 commission) — the honest cost of trading with no edge.

**Machine-readable status:** `--status-json PATH` overwrites a small JSON status file each
heartbeat (`connected`, `data_type`, `mode`, positions, `intents`, `fills`, `pnl_usd`, `halted`,
`halt_reason`, `reconnects`) for a monitor/panel to poll (`cat` it any time). The control panel
(`python3 tools/usfq_control.py` → http://127.0.0.1:8787) shows this live: its **Paper daemon**
card polls `GET /daemon`, which reads `$USFQ_RUN_DIR/status.json` (default `~/.usfq`) + the
supervisor pid — read-only monitoring, the panel never trades. Point the daemon (or the
supervisor, which does this by default) at `~/.usfq/status.json` and the card updates every 3 s.

**Exit codes** tell a supervisor whether to restart: `0` = clean operator/duration stop (flat);
`70` = a kill switch halted it while flat (do NOT auto-restart — the limit was hit); `67` =
could-not-flatten (needs attention); `65` = connect failure; `64` = usage / `--live`.

#### Keep it always-on (auto-restart)

Portable supervisor — runs the daemon and restarts it on a crash, but honors a kill switch
(exit 70) or unflat (exit 67) by staying stopped, and forwards Ctrl-C so the daemon flattens:

```bash
tools/usfq_daemon_supervise.sh start -- --port 4002 --symbol ES --near 202609 --far 202612
tools/usfq_daemon_supervise.sh status   # show pid + last status.json
tools/usfq_daemon_supervise.sh stop      # SIGTERM -> daemon flattens -> exit
```

It writes `~/.usfq/daemon.log` + `~/.usfq/status.json` and adds `--seconds 0` (run until
stopped). For login/boot persistence on macOS, `tools/launchd/com.usfq.paper-daemon.plist` is a
LaunchAgent template (`KeepAlive/Crashed` = restart only on a crash). Edit its absolute paths,
then **you** install it (a persistent change, so it is not done for you):
`cp … ~/Library/LaunchAgents/ && launchctl load ~/Library/LaunchAgents/com.usfq.paper-daemon.plist`
(`launchctl unload …` stops it; the SIGTERM flattens first). Still paper, still dry-run until
you add a real-time CME subscription.

### Feed the strategy a LIVE market-data feed (the signal-path milestone)

`usfq_ib_feed` subscribes to the broker's top-of-book for two contract months (a calendar
spread's near/far legs) and drives the engine's real `CalendarSpreadStrategy` + `RiskGateway`
on the live quotes. It is the counterpart to `usfq_ib_route`: there the engine's order reached
the broker; here the broker's book reaches the engine's strategy.

```bash
./build/usfq_ib_feed --port 4002 --symbol ES --near 202609 --far 202612 --seconds 20
```

Each poll it builds two `book::Bbo` from the live ticks, calls `evaluate`, and checks any
resulting intent against the real pre-trade risk gateway, printing the intent legs. It is
**dry-run by default** (no orders). `--arm` (route intents to the paper sink) is **refused
unless the server confirms a REAL-TIME feed** — see the data caveat below.

**Market-data reality (important):** an IB paper account *without a paid CME subscription* is
served **15-minute DELAYED** data (real-time `reqMktData` returns error 354). The tool prints
the server-confirmed type (`DELAYED (15-min)` or `REAL-TIME`). A strategy on delayed data is
**plumbing, not a trading loop** — it proves the feed→strategy→risk path end to end; the engine
has no edge regardless (verdict NO-TRADE). To get real-time data, add a CME market-data
subscription to the account (IBKR portal → Market Data Subscriptions); then `--realtime` is
honored and `--arm` becomes available. Contract months roll: `--near`/`--far` take `YYYYMM`
(e.g. `202609`/`202612` for U6/Z6). Demo thresholds default to `--fair 0 --entry 0 --exit 0`,
which enter on the first ready book — these are NOT a researched signal. A live run (ES U6/Z6,
delayed) produced ENTER: BUY 1 near @ 7635, SELL 1 far @ 7702.25, both legs risk-approved.
