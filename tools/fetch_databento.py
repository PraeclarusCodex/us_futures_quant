#!/usr/bin/env python3
"""Fetch real CME MBO data from Databento → a .dbn.zst capture for the usfq engine.

This is the DATA-ACQUISITION half of M1. It pulls the licensed CME Globex MDP 3.0
(GLBX.MDP3) Market-By-Order feed using YOUR Databento account and writes a DBN file
that the engine's `DbnReplayFeed` replays. Parsing/normalisation is the engine's job
(the C++ `databento_mapper`); this tool only fetches — so it never collides with the
C++ adapter and never duplicates its mapping logic.

Security & cost:
  * the API key is read from the DATABENTO_API_KEY environment variable — never a CLI
    flag, so it stays out of shell history and this file;
  * before downloading, the byte/credit cost is previewed and confirmed, so you never
    trigger a surprise charge.

Setup:  pip install databento   (see docs/DATABENTO_SETUP.md)

Example:
  export DATABENTO_API_KEY=db-...
  python3 tools/fetch_databento.py \
      --symbols ES.c.0 ES.c.1 \
      --start 2024-06-03T13:30 --end 2024-06-03T14:00 \
      --out data/es_30min.dbn.zst
"""
from __future__ import annotations

import argparse
import os
import sys


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Fetch CME MBO (GLBX.MDP3) from Databento into a .dbn.zst capture")
    ap.add_argument("--symbols", nargs="+", required=True,
                    help="e.g. 'ES.c.0 ES.c.1' (front/next continuous) or explicit contracts")
    ap.add_argument("--start", required=True, help="ISO time, e.g. 2024-06-03T13:30")
    ap.add_argument("--end", required=True, help="ISO time (exclusive)")
    ap.add_argument("--schema", default="mbo", help="mbo = full L3 order-by-order (default)")
    ap.add_argument("--dataset", default="GLBX.MDP3")
    ap.add_argument("--stype-in", default="continuous",
                    help="continuous | parent | raw_symbol | instrument_id")
    ap.add_argument("--out", required=True,
                    help="output .dbn.zst path (keep it under data/, which is gitignored)")
    ap.add_argument("--yes", action="store_true", help="skip the interactive cost confirmation")
    args = ap.parse_args()

    key = os.environ.get("DATABENTO_API_KEY")
    if not key:
        print("error: DATABENTO_API_KEY is not set in the environment.", file=sys.stderr)
        print("       export DATABENTO_API_KEY=db-... and retry.", file=sys.stderr)
        return 2

    try:
        import databento as db
    except ImportError:
        print("error: the databento client is not installed → pip install databento",
              file=sys.stderr)
        return 3

    query = dict(dataset=args.dataset, schema=args.schema, symbols=args.symbols,
                 stype_in=args.stype_in, start=args.start, end=args.end)
    client = db.Historical(key)

    # Cost preview — never download blind; this is real money / credits.
    try:
        cost = client.metadata.get_cost(**query)
        size = client.metadata.get_billable_size(**query)
        print(f"estimate: ${float(cost):.4f}  ·  {int(size):,} billable bytes  "
              f"·  {args.schema} {args.symbols}  {args.start}->{args.end}")
    except Exception as exc:  # pragma: no cover - network/plan dependent
        print(f"warning: cost preview unavailable ({exc}); continuing", file=sys.stderr)

    if not args.yes:
        if input("download this range? [y/N] ").strip().lower() != "y":
            print("aborted - nothing downloaded, no charge.")
            return 0

    out_dir = os.path.dirname(os.path.abspath(args.out))
    os.makedirs(out_dir or ".", exist_ok=True)

    store = client.timeseries.get_range(**query)  # returns a DBNStore
    store.to_file(args.out)

    print(f"saved {args.out}")
    print("next:")
    print(f"  1. inspect instrument IDs:  ./build/usfq_dbn_inspect {args.out}")
    print("  2. set source_near_instrument / source_far_instrument in your run config")
    print(f"  3. replay:  ./build-dbn/usfq_replay --input {args.out} --config run.conf --paper")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
