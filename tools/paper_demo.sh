#!/usr/bin/env bash
# Commissioned paper-simulation demo. Runs the engine in paper mode and prints a
# human-readable gross / commission / net P&L breakdown. It NEVER places a real order
# and does not unlock live trading (see docs/LIVE_READINESS.md). The parameters are
# illustrative sample values, not a calibrated or profitable strategy.
set -euo pipefail

repo_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${repo_dir}/build"

# ES point value ($50/pt) for the USD readout; both demo configs use the ES tick.
point_value_cents=5000

work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT

summarize() {
  # $1 = label, $2 = path to a replay JSON file
  python3 - "$1" "${point_value_cents}" "$2" <<'PY'
import json, sys
label, pv, path = sys.argv[1], int(sys.argv[2]), sys.argv[3]
with open(path) as handle:
    d = json.load(handle)
usd = lambda raw: raw * pv / 1_000_000_000 / 100
print(f"--- {label} ---")
print(f"  status={d['status']} healthy={d['healthy']} fault={d['engine_fault']} records={d['records']:,}")
print(f"  trades: {d['completed_pairs']} paired actions, {d['completed_round_trips']} round trips, {d['reports']} fills, leg_failures={d['leg_failures']}")
print(f"  gross      {d['gross_pnl_raw']:>16,}  ({usd(d['gross_pnl_raw']):+,.2f} USD)")
print(f"  commission {d['commission_raw']:>16,}  ({usd(d['commission_raw']):+,.2f} USD)")
print(f"  slippage   {d.get('slippage_raw', 0):>16,}  ({usd(d.get('slippage_raw', 0)):+,.2f} USD)")
print(f"  NET        {d['pnl_raw']:>16,}  ({usd(d['pnl_raw']):+,.2f} USD)")
PY
}

echo "Building Release (if needed)..."
cmake -S "${repo_dir}" -B "${build_dir}" -DCMAKE_BUILD_TYPE=Release \
  -DUSFQ_WARNINGS_AS_ERRORS=ON >/dev/null
cmake --build "${build_dir}" --target usfq_replay --parallel 4 >/dev/null

echo
echo "== Sample fixture (deterministic, 12 records) =="
"${build_dir}/usfq_replay" \
  --input "${repo_dir}/tests/fixtures/sample_mbo.csv" \
  --config "${repo_dir}/config/paper_commission.conf" \
  --paper > "${work}/sample.json"
summarize "checked-in sample" "${work}/sample.json"

# Optional: the licensed ESU6/ESZ6 MBO capture, if the DBN build and data are present.
dbn_replay="${repo_dir}/build-dbn/usfq_replay"
real_conf="${repo_dir}/data/private/paper-commission-esu6-esz6.conf"
mbo_dir="${repo_dir}/data/private/GLBX-20260729-WRLNVMU5F8"
if [[ -x "${dbn_replay}" && -f "${real_conf}" && -d "${mbo_dir}" ]]; then
  echo
  echo "== Real licensed ES MBO capture (15,962,987 records) =="
  # Portable to macOS bash 3.2 (no mapfile). Glob expands in sorted order.
  mbo_files=()
  for f in "${mbo_dir}"/*.mbo.*.dbn.zst; do mbo_files+=("$f"); done
  if [[ ${#mbo_files[@]} -ne 2 ]]; then
    echo "  (expected 2 MBO files, found ${#mbo_files[@]}; skipping)"
  else
    "${dbn_replay}" \
      --input "${mbo_files[0]}" \
      --input "${mbo_files[1]}" \
      --config "${real_conf}" \
      --paper > "${work}/real.json"
    summarize "licensed ESU6/ESZ6" "${work}/real.json"
  fi
else
  echo
  echo "(skipping real-data run: build-dbn tools or licensed capture not present)"
fi

echo
echo "Reminder: illustrative parameters, not an edge. Live remains LOCKED."
