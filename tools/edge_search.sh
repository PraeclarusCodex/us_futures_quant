#!/usr/bin/env bash
# Offline edge search over the licensed daily OHLCV bars, one instrument at a time.
# For each instrument it runs a small, pre-registered family of simple timing rules
# (x horizons) through the shared research toolkit, drift-adjusts each trade's return
# (removing the market's beta), applies a Bonferroni family-wise gate (no p-hacking),
# AND validates every candidate out-of-sample (design on the early bars, test on the
# held-out late bars). Reads captures already under data/private — NO new spend.
set -euo pipefail

repo_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
bin="${repo_dir}/build-dbn/usfq_research"
inspect="${repo_dir}/build-dbn/usfq_dbn_inspect"

if [[ ! -x "${bin}" ]]; then
  echo "usfq_research not built. Building the DBN tools (see docs/DATABENTO_SETUP.md)..."
  "${repo_dir}/tools/setup_databento.sh"
fi

: "${DATA_DIR:=${repo_dir}/data/private}"
: "${GLOB_NAME:=*ohlcv-1d*.dbn.zst}"

# One instrument's continuous roll-series = the ohlcv-1d files sharing a directory.
# (macOS bash 3.2 compatible: no globstar, no mapfile, no associative arrays.)
dirs=()
while IFS= read -r d; do dirs+=("$d"); done \
  < <(find "${DATA_DIR}" -name "${GLOB_NAME}" -exec dirname {} \; | sort -u)
if [[ ${#dirs[@]} -eq 0 ]]; then
  echo "No daily OHLCV files found under ${DATA_DIR}. Nothing to search." >&2
  exit 65
fi

work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT

for d in "${dirs[@]}"; do
  files=()
  while IFS= read -r f; do files+=("$f"); done \
    < <(find "${d}" -maxdepth 1 -name "${GLOB_NAME}" | sort)
  [[ ${#files[@]} -eq 0 ]] && continue
  sym="$("${inspect}" "${files[0]}" 2>/dev/null \
        | sed -n 's/^mapping requested=\([^ ]*\).*/\1/p' | head -1)"
  [[ -z "${sym}" ]] && sym="$(basename "${d}")"
  echo "──────────────────────────────────────────────────────────────"
  echo "▶ ${sym}   (${#files[@]} file(s))"
  "${bin}" "${files[@]}" > "${work}/r.json"
  python3 - "${work}/r.json" "${sym}" <<'PY'
import json, sys
d = json.load(open(sys.argv[1])); R = 1e9
print(f"  bars={d['bars']}  in-sample={d['in_sample_bars']}  out-of-sample={d['oos_bars']}"
      f"  buy&hold={d['buy_hold_total_raw']/R:+.0f}pt")
print(f"  full-sample survivors={d['significant_after_correction']}"
      f"   HOLD out-of-sample={d['holds_out_of_sample']}   (of {d['family_trials']} candidates)")
print(f"  VERDICT: {d['verdict']}")
print(f"  {'signal':<22}{'H':>3}{'trades':>7}{'full 95% CI (pt)':>20}{'IS?':>5}"
      f"{'OOS 95% CI (pt)':>20}{'holds':>7}")
for c in d["candidates"]:
    fl = c["drift_adj_mean_ci_raw"]; oo = c["oos_mean_ci_raw"]
    iss = "sig" if c["in_sample_significant"] else "."
    hold = "YES" if c["holds_out_of_sample"] else "."
    print(f"  {c['signal']:<22}{c['horizon']:>3}{c['trades']:>7}"
          f"   [{fl[0]/R:>+7.1f},{fl[1]/R:>+7.1f}]{iss:>5}"
          f"   [{oo[0]/R:>+7.1f},{oo[1]/R:>+7.1f}]{hold:>7}")
PY
done

echo "──────────────────────────────────────────────────────────────"
echo "A candidate 'holds' only if it clears the Bonferroni gate IN-SAMPLE and its"
echo "out-of-sample mean stays above zero. Zero holders = no trustworthy edge."
