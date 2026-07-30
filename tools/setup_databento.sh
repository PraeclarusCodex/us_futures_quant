#!/usr/bin/env bash
# Reproducible setup for the optional Databento DBN tools. Clones the validated
# databento-cpp version (if absent) and builds the `build-dbn` tree with
# USFQ_WITH_DATABENTO=ON. This only builds tooling; it downloads no market data and
# does not unlock live trading. Downloading databento-cpp is an ordinary open-source
# checkout; running it requires network access.
set -euo pipefail

repo_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# The version this project validates against (see docs/IMPLEMENTATION_LOG.md).
dbn_version="v0.62.1"
dbn_src="${DATABENTO_SRC_DIR:-${HOME}/databento-cpp}"
build_dir="${repo_dir}/build-dbn"

if [[ -f "${dbn_src}/CMakeLists.txt" ]]; then
  echo "databento-cpp already present at ${dbn_src}"
else
  echo "Cloning databento-cpp ${dbn_version} into ${dbn_src}..."
  git clone --depth 1 --branch "${dbn_version}" \
    https://github.com/databento/databento-cpp.git "${dbn_src}"
fi

echo "Configuring build-dbn (USFQ_WITH_DATABENTO=ON)..."
cmake -S "${repo_dir}" -B "${build_dir}" -DCMAKE_BUILD_TYPE=Release \
  -DUSFQ_WITH_DATABENTO=ON \
  -DUSFQ_DATABENTO_SOURCE_DIR="${dbn_src}" \
  -DUSFQ_WARNINGS_AS_ERRORS=ON

echo "Building..."
cmake --build "${build_dir}" --parallel "$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"

echo "Running the DBN test suite..."
ctest --test-dir "${build_dir}" --output-on-failure

echo
echo "Done. DBN tools are in ${build_dir}:"
echo "  usfq_replay usfq_dbn_inspect usfq_context_report usfq_databento_batch"
echo "Downloading a licensed capture and the paper demo are covered in docs/RUNBOOK.md."
