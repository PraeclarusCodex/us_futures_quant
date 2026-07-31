# Databento — real CME data workflow (M1)

How to feed the usfq engine with **real CME MDP 3.0** data as an individual. This is
the data-acquisition side of M1; the C++ parsing side is `DbnReplayFeed` +
`databento_mapper`.

## Why Databento
It resells the licensed CME Globex MDP 3.0 feed (all CME/CBOT/NYMEX/COMEX) as
historical **and** live, with a C++ client, at retail pricing — and its **market
replay uses the same interfaces as live**, which is exactly the engine's
replay==live design. New accounts get free credits, so a small ES capture costs
nothing to start.

## 1. Account + token (kept out of the code)
1. Create a Databento account and copy your API key (`db-...`).
2. Put it in your **shell environment**, never in a file or a flag:
   ```bash
   export DATABENTO_API_KEY=db-xxxxxxxx      # add to ~/.zshrc to persist
   ```
   The fetch tool and the control panel only ever read this variable; the key is
   never written to config, committed, or shown in full.

## 2. Fetch a capture
```bash
pip install databento
python3 tools/fetch_databento.py \
  --symbols ES.c.0 ES.c.1 \
  --start 2024-06-03T14:30 --end 2024-06-03T15:00 \
  --out data/es_30min.dbn.zst
```
- `ES.c.0` / `ES.c.1` = the front and next E-mini S&P continuous contracts (a natural
  calendar-spread pair for the example strategy).
- The tool **previews the cost and asks before downloading** — no surprise charges.
- Captures land under `data/` (gitignored — licensed data is never committed).

## 3. Find the instrument IDs
The engine maps two raw Databento instrument IDs to compact IDs 0/1. Read them from
the capture:
```bash
./build/usfq_dbn_inspect data/es_30min.dbn.zst
```
Set `source_near_instrument` / `source_far_instrument` in your run config (or in the
control panel) to those IDs.

## 4. Build the DBN adapter and replay
The DBN path needs the engine built with the Databento C++ client once. The
one-command path clones databento-cpp v0.62.1 (the validated version, if absent) and
builds/tests `build-dbn`:
```bash
./tools/setup_databento.sh
```
Or configure it explicitly:
```bash
cmake -S . -B build-dbn -DUSFQ_WITH_DATABENTO=ON \
  -DUSFQ_DATABENTO_SOURCE_DIR=/path/to/databento-cpp \
  -DUSFQ_WARNINGS_AS_ERRORS=ON
cmake --build build-dbn -j
```
Then replay (add `--trades` for the per-fill blotter + metrics line):
```bash
./build-dbn/usfq_replay \
  --input data/es_30min.dbn.zst \
  --config run.conf --paper --trades
```
Then observe the run JSON in the monitor, or drive the whole loop from the control
panel (`python3 tools/usfq_control.py`).

## Boundaries
- This is **paper/replay only** — live order entry stays locked in the engine.
- Direct CME UDP multicast (bypassing Databento) needs exchange connectivity,
  redundant-feed arbitration and recovery — out of scope for an individual; the
  Databento client removes that need.
