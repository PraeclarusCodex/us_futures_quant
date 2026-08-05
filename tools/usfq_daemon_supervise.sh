#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Keep the paper trading daemon ALWAYS RUNNING: run it, and if it exits for any reason other
# than an operator stop, restart it (capped backoff). A SIGTERM/SIGINT to this supervisor is
# forwarded to the daemon so it FLATTENS and exits cleanly (fail-closed), and we do NOT restart.
#
# This is infrastructure for an always-on system; it does not create an edge (verdict NO-TRADE)
# and stays on paper. It never touches --live. All daemon flags pass through after `--`.
#
# Usage:
#   tools/usfq_daemon_supervise.sh start [-- <daemon flags...>]
#   tools/usfq_daemon_supervise.sh stop
#   tools/usfq_daemon_supervise.sh status
#
# Env: USFQ_DAEMON_BIN (default build-codex/usfq_ib_daemon), USFQ_RUN_DIR (default ~/.usfq),
#      USFQ_BACKOFF_MAX (default 60 seconds).
set -euo pipefail

repo_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
bin="${USFQ_DAEMON_BIN:-${repo_dir}/build-codex/usfq_ib_daemon}"
run_dir="${USFQ_RUN_DIR:-${HOME}/.usfq}"
backoff_max="${USFQ_BACKOFF_MAX:-60}"
pidfile="${run_dir}/supervise.pid"
logfile="${run_dir}/daemon.log"
status_json="${run_dir}/status.json"

mkdir -p "${run_dir}"

cmd="${1:-}"
shift || true
# Drop a leading `--` so callers can write:  start -- --symbol ES ...
[[ "${1:-}" == "--" ]] && shift || true

case "${cmd}" in
  stop)
    if [[ -f "${pidfile}" ]] && kill -0 "$(cat "${pidfile}")" 2>/dev/null; then
      echo "stopping supervisor pid $(cat "${pidfile}") (daemon will flatten)…"
      kill -TERM "$(cat "${pidfile}")"
    else
      echo "no running supervisor (no live pidfile at ${pidfile})"
    fi
    exit 0
    ;;
  status)
    if [[ -f "${pidfile}" ]] && kill -0 "$(cat "${pidfile}")" 2>/dev/null; then
      echo "supervisor RUNNING (pid $(cat "${pidfile}"))"
    else
      echo "supervisor NOT running"
    fi
    [[ -f "${status_json}" ]] && { echo "last status:"; cat "${status_json}"; }
    exit 0
    ;;
  start) : ;;
  *)
    echo "usage: $0 {start|stop|status} [-- <daemon flags...>]" >&2
    exit 64
    ;;
esac

if [[ ! -x "${bin}" ]]; then
  echo "daemon binary not found/executable: ${bin}" >&2
  echo "build it first (cmake --build build-codex --target usfq_ib_daemon) or set USFQ_DAEMON_BIN" >&2
  exit 65
fi
if [[ -f "${pidfile}" ]] && kill -0 "$(cat "${pidfile}")" 2>/dev/null; then
  echo "supervisor already running (pid $(cat "${pidfile}")). Use 'stop' first." >&2
  exit 66
fi

echo $$ > "${pidfile}"
stop_requested=0
child=0
on_term() { stop_requested=1; [[ ${child} -ne 0 ]] && kill -TERM "${child}" 2>/dev/null || true; }
trap on_term TERM INT
cleanup() { rm -f "${pidfile}"; }
trap cleanup EXIT

# The daemon flattens on its own exit; --seconds 0 runs until it is signalled.
daemon_args=(--seconds 0 --log "${logfile}" --status-json "${status_json}" "$@")

backoff=1
echo "$(date '+%F %T') | supervisor start: ${bin} ${daemon_args[*]}" | tee -a "${logfile}"
while [[ ${stop_requested} -eq 0 ]]; do
  "${bin}" "${daemon_args[@]}" &
  child=$!
  wait "${child}" && rc=0 || rc=$?
  child=0
  if [[ ${stop_requested} -ne 0 ]]; then
    echo "$(date '+%F %T') | supervisor: operator stop (daemon rc=${rc}); not restarting" | tee -a "${logfile}"
    break
  fi
  # 70 = a kill switch (daily-loss / limits) stopped it: honor the stop, do NOT restart.
  # 67 = could not flatten: needs attention, do NOT blindly restart into an unknown position.
  if [[ ${rc} -eq 70 ]]; then
    echo "$(date '+%F %T') | supervisor: daemon halted by a kill switch (rc=70); not restarting" | tee -a "${logfile}"
    break
  fi
  if [[ ${rc} -eq 67 ]]; then
    echo "$(date '+%F %T') | supervisor: daemon could not flatten (rc=67); NOT restarting — check the position in TWS" | tee -a "${logfile}"
    break
  fi
  echo "$(date '+%F %T') | supervisor: daemon exited rc=${rc}; restarting in ${backoff}s" | tee -a "${logfile}"
  sleep "${backoff}"
  backoff=$(( backoff * 2 )); (( backoff > backoff_max )) && backoff=${backoff_max}
done
echo "$(date '+%F %T') | supervisor stopped" | tee -a "${logfile}"
