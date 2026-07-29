#!/usr/bin/env bash
set -euo pipefail

repo_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${repo_dir}/build-codex"

cmake -S "${repo_dir}" -B "${build_dir}" \
  -DCMAKE_BUILD_TYPE=Release \
  -DUSFQ_WARNINGS_AS_ERRORS=ON
cmake --build "${build_dir}" --parallel 2
ctest --test-dir "${build_dir}" --output-on-failure

"${build_dir}/usfq_replay" \
  --input "${repo_dir}/tests/fixtures/sample_mbo.csv" \
  --config "${repo_dir}/config/paper.conf" \
  --paper
"${build_dir}/usfq_bench"

set +e
"${build_dir}/usfq_replay" \
  --input "${repo_dir}/tests/fixtures/sample_mbo.csv" \
  --config "${repo_dir}/config/paper.conf" \
  --live >/dev/null 2>&1
live_exit=$?
set -e

if [[ ${live_exit} -ne 64 ]]; then
  echo "FAIL: live gate returned ${live_exit}, expected 64" >&2
  exit 1
fi
echo "PASS: release tests, replay invariants, benchmark, and live lock"
