#!/usr/bin/env bash
# Offline edge search over the licensed daily ES OHLCV bars. Runs a small, pre-
# registered family of simple timing rules (x horizons) through the shared research
# toolkit, drift-adjusts each trade's return (removing the market's beta), and applies
# a Bonferroni family-wise significance gate so nothing is p-hacked. Prints a table and
# an honest verdict. Reads captures already under data/private — NO new spend.
set -euo pipefail

repo_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
bin="${repo_dir}/build-dbn/usfq_research"

if [[ ! -x "${bin}" ]]; then
  echo "usfq_research not built. Building the DBN tools (see docs/DATABENTO_SETUP.md)..."
  "${repo_dir}/tools/setup_databento.sh"
fi

# Daily ES continuous OHLCV, sorted chronologically. Override DATA_DIR / GLOB_NAME for
# another set. Uses find (portable to macOS bash 3.2 — no globstar).
: "${DATA_DIR:=${repo_dir}/data/private}"
: "${GLOB_NAME:=*ohlcv-1d*.dbn.zst}"
files=()
while IFS= read -r f; do files+=("$f"); done < <(find "${DATA_DIR}" -name "${GLOB_NAME}" | sort)
if [[ ${#files[@]} -eq 0 ]]; then
  echo "No daily OHLCV files found under ${DATA_DIR}. Nothing to search." >&2
  exit 65
fi

echo "Searching ${#files[@]} OHLCV file(s)..."
work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT
"${bin}" "${files[@]}" > "${work}/result.json"
python3 - "${work}/result.json" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
R = 1e9
print(f"\nbars={d['bars']}  buy&hold total={d['buy_hold_total_raw']/R:+.1f} pt"
      f"  daily Sharpe(milli)={d['buy_hold_sharpe_milli']}")
print(f"family trials={d['family_trials']}  alpha={d['family_alpha_ppm']/1e6:.0%}"
      f"  ->  significant after correction: {d['significant_after_correction']}")
print(f"VERDICT: {d['verdict']}\n")
print(f"{'signal':<22}{'H':>3}{'trades':>7}{'winbps':>8}{'adjSh':>7}{'PF':>7}"
      f"   drift-adj mean 95% CI (pt)   sig")
for c in d["candidates"]:
    lo, hi = c["drift_adj_mean_ci_raw"][0]/R, c["drift_adj_mean_ci_raw"][1]/R
    sig = "YES" if c["family_wise_significant"] else "."
    print(f"{c['signal']:<22}{c['horizon']:>3}{c['trades']:>7}{c['win_rate_bps']:>8}"
          f"{c['drift_adj_sharpe_milli']:>7}{c['drift_adj_profit_factor_milli']:>7}"
          f"   [{lo:>+9.1f}, {hi:>+9.1f}]   {sig}")
PY
echo
echo "A candidate is 'sig' only if its drift-adjusted timing edge clears alpha/trials"
echo "(Bonferroni). Zero survivors = no edge beyond market beta on this data."
