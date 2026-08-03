#!/usr/bin/env bash
# Maker edge probe. Runs the symmetric two-sided passive quoter (apps/usfq_maker) over
# the licensed ESU6 MBO and prints, per mark-out horizon, whether resting spread capture
# survives adverse selection net of fees. It places NO real order and does not unlock
# live trading (see docs/LIVE_READINESS.md); it reads only data already licensed — no
# new Databento spend.
#
# Usage: tools/maker_probe.sh
#   Requires the DBN build (tools/setup_databento.sh) and the ESU6 MBO capture under
#   data/private. Prints the probe JSON and a one-line-per-horizon summary.
set -euo pipefail

repo_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
bin="${repo_dir}/build-dbn/usfq_maker"
# ESU6 GLBX MDP 3.0 instrument_id (stype_out=instrument_id), same capture the OFI probe
# used; see docs/reports/EDGE_SEARCH_FINDINGS_2026-08-02.md.
esu6_id=42140870
mbo="${repo_dir}/data/private/GLBX-20260729-WRLNVMU5F8/glbx-mdp3-20260728.mbo.ESU6.dbn.zst"
point_value_cents=5000  # ES $50/pt, for the USD readout

if [[ ! -x "${bin}" ]]; then
  echo "usfq_maker not built. Run tools/setup_databento.sh first." >&2
  exit 1
fi
if [[ ! -f "${mbo}" ]]; then
  echo "Licensed ESU6 MBO not found at ${mbo}" >&2
  exit 1
fi

echo "== Maker probe: symmetric two-sided passive quoter on licensed ESU6 MBO =="
out="$("${bin}" "${esu6_id}" "${mbo}")"
echo "${out}"
echo
python3 - "${point_value_cents}" <<PY
import json, sys
pv = int(sys.argv[1])
d = json.loads('''${out}''')
def usd(raw): return raw * pv / 1_000_000_000 / 100
print(f"records={d['records']:,}  mid_samples={d['mid_samples']:,}  "
      f"quotes={d['quotes_posted']:,}  skipped={d['quotes_skipped']:,}  "
      f"fills={d['fills']:,}  fee/round-trip={usd(d['round_trip_fee_raw']):+.2f} USD")
for c in d["candidates"]:
    lo, hi = c["mean_ci_raw"]
    print(f"  H={c['horizon_updates']:>4} updates  win_rate={c['win_rate_bps']/100:5.1f}%"
          f"  sharpe={c['sharpe_milli']/1000:+.3f}  PF={c['profit_factor_milli']/1000:.3f}"
          f"  mean_95CI=[{usd(lo):+.2f},{usd(hi):+.2f}] USD"
          f"  sig={c['family_wise_significant']}")
print(f"\nverdict: {d['verdict']}  ({d['significant_after_correction']}/"
      f"{d['family_trials']} horizons survive the Bonferroni gate)")
PY
