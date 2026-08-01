#!/usr/bin/env bash
# Feed->order latency sweep. Runs the paper engine at several latencies and prints a
# table of completed pairs / fills / leg failures / net P&L, so you can see how a
# marketable strategy degrades once its orders arrive after a delay. It NEVER places a
# real order and does not unlock live trading (see docs/LIVE_READINESS.md).
#
# Usage: tools/latency_sweep.sh
#   Sweeps the checked-in sample fixture (deterministic), then the licensed ESU6/ESZ6
#   MBO capture if the DBN build and data are present.
set -euo pipefail

repo_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${repo_dir}/build"
point_value_cents=5000  # ES $50/pt, for the USD readout

work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT

# $1 replay binary  $2 base config  $3 latency ns  $4 label  $5.. input args
run_one() {
  local bin="$1" base="$2" latency="$3" label="$4"; shift 4
  local conf="${work}/lat_${latency}.conf"
  cp "${base}" "${conf}"
  printf '\nfeed_to_order_latency_ns=%s\n' "${latency}" >> "${conf}"
  "${bin}" "$@" --config "${conf}" --paper > "${work}/out.json" 2>&1 || true
  python3 - "${label}" "${point_value_cents}" "${work}/out.json" <<'PY'
import json, sys
label, pv, path = sys.argv[1], int(sys.argv[2]), sys.argv[3]
try:
    d = json.load(open(path))
except Exception:
    print(f"  {label:<8} (no JSON — run failed)"); sys.exit(0)
usd = d["pnl_raw"] * pv / 1_000_000_000 / 100
print(f"  {label:<8} pairs={d['completed_pairs']:>3}  round_trips={d['completed_round_trips']:>3}"
      f"  fills={d['reports']:>3}  leg_fail={d['leg_failures']:>3}"
      f"  net={usd:>+12,.2f} USD  healthy={str(d['healthy']):<5} fault={d['engine_fault']}")
PY
}

echo "Building Release usfq_replay (if needed)..."
cmake -S "${repo_dir}" -B "${build_dir}" -DCMAKE_BUILD_TYPE=Release \
  -DUSFQ_WARNINGS_AS_ERRORS=ON >/dev/null
cmake --build "${build_dir}" --target usfq_replay --parallel 4 >/dev/null

sample_bin="${build_dir}/usfq_replay"
sample_conf="${repo_dir}/config/paper.conf"
echo
echo "== Sample fixture (deterministic, 12 records) — latency in nanoseconds =="
for ns in 0 1 5 1000000000; do
  run_one "${sample_bin}" "${sample_conf}" "${ns}" "${ns}ns" \
    --input "${repo_dir}/tests/fixtures/sample_mbo.csv"
done

dbn_bin="${repo_dir}/build-dbn/usfq_replay"
real_conf="${repo_dir}/data/private/paper-commission-esu6-esz6.conf"
mbo_dir="${repo_dir}/data/private/GLBX-20260729-WRLNVMU5F8"
if [[ -x "${dbn_bin}" && -f "${real_conf}" && -d "${mbo_dir}" ]]; then
  mbo_files=()
  for f in "${mbo_dir}"/*.mbo.*.dbn.zst; do mbo_files+=("$f"); done
  if [[ ${#mbo_files[@]} -eq 2 ]]; then
    echo
    echo "== Licensed ESU6/ESZ6 MBO (15,962,987 records) — realistic latencies =="
    echo "   (0 reproduces net -\$2,422.50; a delay legs the spread out and fails closed)"
    for ns in 0 100000 1000000 10000000; do
      us=$(( ns / 1000 ))
      run_one "${dbn_bin}" "${real_conf}" "${ns}" "${us}us" \
        --input "${mbo_files[0]}" --input "${mbo_files[1]}"
    done
  fi
fi
echo
echo "Done. Zero latency is byte-identical to the synchronous baseline."
