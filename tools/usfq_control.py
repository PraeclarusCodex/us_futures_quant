#!/usr/bin/env python3
"""Local operator control panel for the usfq engine.

Unlike a hosted/sandboxed web page, this is a REAL control loop: it runs the
engine ON YOUR MACHINE. You set parameters in the browser, click RUN, and a
`usfq_replay --paper` process actually executes and returns its JSON summary.

Security:
  * binds 127.0.0.1 only (never exposed to the network);
  * only the engine's known config keys are accepted (allowlist);
  * API tokens are read from the environment for STATUS only and shown masked —
    never written to the config or returned in full;
  * live order entry stays locked in the engine regardless of this panel.

Run:
  python3 tools/usfq_control.py            # then open http://127.0.0.1:8787
"""
from __future__ import annotations

import http.server
import json
import os
import pathlib
import subprocess
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[1]
UI_FILE = ROOT / "ui" / "control.html"
HOST, PORT = "127.0.0.1", 8787
# Where the always-on daemon writes its heartbeat status + the supervisor its pid file
# (see tools/usfq_daemon_supervise.sh). Read-only monitoring — the panel never trades.
RUN_DIR = pathlib.Path(os.environ.get("USFQ_RUN_DIR", pathlib.Path.home() / ".usfq"))

# The exact keys the engine's fail-closed parser accepts (see config/paper.conf).
# The last three are optional: contract-product tick cross-check and the paper cost
# model (commission + slippage), so the panel can drive a cost-aware run.
ALLOWED_KEYS = {
    "near_instrument", "far_instrument", "source_near_instrument",
    "source_far_instrument", "fair_spread_raw", "entry_threshold_raw",
    "exit_threshold_raw", "order_qty", "tick_size_raw", "max_order_qty",
    "max_abs_position", "price_collar_ticks", "max_market_age_ns",
    "max_open_orders", "max_orders_per_second", "max_daily_loss_raw",
    "contract_product", "commission_per_contract_raw", "slippage_per_contract_raw",
    "feed_to_order_latency_ns", "feed_to_cancel_latency_ns",
}
# Keys that are optional in the parser; the panel does not require them.
OPTIONAL_KEYS = {
    "contract_product", "commission_per_contract_raw", "slippage_per_contract_raw",
    "feed_to_order_latency_ns", "feed_to_cancel_latency_ns",
}
TOKEN_ENV = "DATABENTO_API_KEY"


def _is_dbn(path: str) -> bool:
    return path.endswith(".dbn") or path.endswith(".dbn.zst")


def find_binary(needs_dbn: bool = False) -> pathlib.Path | None:
    # A Databento input requires a DBN-enabled binary (build-dbn). A plain build does
    # not link databento and exits 69 on a .dbn input, so never fall back to it.
    dirs = ("build-dbn",) if needs_dbn else (
        "build-qa", "build", "build-codex", "build-dbn", "build-asan")
    for d in dirs:
        p = ROOT / d / "usfq_replay"
        if p.exists() and os.access(p, os.X_OK):
            return p
    return None


def token_status() -> dict:
    raw = os.environ.get(TOKEN_ENV, "")
    if not raw:
        return {"env": TOKEN_ENV, "active": False, "masked": "(not set)"}
    masked = (raw[:3] + "•" * 6 + raw[-2:]) if len(raw) > 6 else "•" * len(raw)
    return {"env": TOKEN_ENV, "active": True, "masked": masked}


def status_payload() -> dict:
    binp = find_binary()
    return {
        "binary": str(binp.relative_to(ROOT)) if binp else None,
        "binary_found": binp is not None,
        "token": token_status(),
        "live_locked": True,
    }


def _pid_alive(pid: int) -> bool:
    try:
        os.kill(pid, 0)
        return True
    except (OSError, ProcessLookupError):
        return False


def daemon_status() -> dict:
    """Read the always-on daemon's heartbeat status file + the supervisor pid (read-only)."""
    status_file = RUN_DIR / "status.json"
    pid_file = RUN_DIR / "supervise.pid"
    supervisor_pid, supervisor_running = None, False
    if pid_file.exists():
        try:
            supervisor_pid = int(pid_file.read_text().strip())
            supervisor_running = _pid_alive(supervisor_pid)
        except (ValueError, OSError):
            pass
    status, age = None, None
    if status_file.exists():
        try:
            status = json.loads(status_file.read_text() or "{}")
            age = max(0, int(time.time() - status_file.stat().st_mtime))
        except (OSError, json.JSONDecodeError):
            status = None
    return {
        "run_dir": str(RUN_DIR),
        "supervisor_running": supervisor_running,
        "supervisor_pid": supervisor_pid,
        "status": status,
        "status_age_seconds": age,
    }


def run_engine(body: dict) -> dict:
    cfg = body.get("config", {})
    bad = [k for k in cfg if k not in ALLOWED_KEYS]
    if bad:
        return {"ok": False, "error": f"rejected unknown config keys: {bad}"}

    # Accept a single "input" or an "inputs" list (a DBN calendar spread needs two).
    raw_inputs = body.get("inputs")
    if not raw_inputs:
        raw_inputs = [body.get("input", "tests/fixtures/sample_mbo.csv")]
    raw_inputs = [str(p) for p in raw_inputs if str(p).strip()]
    if not raw_inputs or len(raw_inputs) > 2:
        return {"ok": False, "error": "provide one or two input files"}

    needs_dbn = any(_is_dbn(p) for p in raw_inputs)
    binp = find_binary(needs_dbn)
    if binp is None:
        if needs_dbn:
            return {"ok": False, "error": "a Databento (.dbn) input needs the DBN build — "
                    "run ./tools/setup_databento.sh first"}
        return {"ok": False, "error": "no built usfq_replay found — build first "
                "(cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build)"}

    input_args = []
    for input_path in raw_inputs:
        ip = (ROOT / input_path) if not os.path.isabs(input_path) else pathlib.Path(input_path)
        if not ip.exists():
            return {"ok": False, "error": f"input file not found: {input_path}"}
        input_args += ["--input", str(ip)]

    with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False, dir=str(ROOT)) as f:
        f.write("# generated by usfq_control.py\n")
        for k in ALLOWED_KEYS:
            if k in cfg:
                f.write(f"{k}={int(cfg[k])}\n")
        conf_path = f.name
    try:
        proc = subprocess.run(
            [str(binp), *input_args, "--config", conf_path, "--paper", "--trades"],
            capture_output=True, text=True, timeout=120, cwd=str(ROOT))
    except subprocess.TimeoutExpired:
        return {"ok": False, "error": "engine run timed out (120s)"}
    finally:
        try:
            os.unlink(conf_path)
        except OSError:
            pass

    # The engine prints the summary, then (with --trades) a blotter line and a metrics
    # line. Parse each defensively.
    summary, trades, metrics = None, [], None
    for line in proc.stdout.strip().splitlines():
        try:
            obj = json.loads(line)
        except json.JSONDecodeError:
            continue
        if "trades" in obj:
            trades = obj["trades"]
        elif "metrics" in obj:
            metrics = obj["metrics"]
        elif "status" in obj:
            summary = obj
    return {"ok": proc.returncode == 0 and summary is not None,
            "exit_code": proc.returncode, "summary": summary, "trades": trades,
            "metrics": metrics, "engine": str(binp.relative_to(ROOT)),
            "stderr": proc.stderr.strip()[:2000]}


class Handler(http.server.BaseHTTPRequestHandler):
    def _send(self, code: int, body: bytes, ctype: str) -> None:
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        # Local operator tool: never cache, so an edited UI is always served fresh.
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def _json(self, code: int, obj: dict) -> None:
        self._send(code, json.dumps(obj).encode(), "application/json")

    def do_GET(self):  # noqa: N802
        path = self.path.split("?", 1)[0]  # ignore any query string
        if path in ("/", "/index.html"):
            if UI_FILE.exists():
                self._send(200, UI_FILE.read_bytes(), "text/html; charset=utf-8")
            else:
                self._send(404, b"ui/control.html missing", "text/plain")
        elif path == "/status":
            self._json(200, status_payload())
        elif path == "/daemon":
            self._json(200, daemon_status())
        else:
            self._json(404, {"error": "not found"})

    def do_POST(self):  # noqa: N802
        if self.path != "/run":
            self._json(404, {"error": "not found"})
            return
        length = int(self.headers.get("Content-Length", 0))
        try:
            body = json.loads(self.rfile.read(length) or b"{}")
        except json.JSONDecodeError:
            self._json(400, {"ok": False, "error": "invalid JSON body"})
            return
        self._json(200, run_engine(body))

    def log_message(self, *args):  # quiet
        pass


def main() -> None:
    binp = find_binary()
    print(f"usfq control panel  ->  http://{HOST}:{PORT}")
    print(f"  engine: {binp.relative_to(ROOT) if binp else 'NOT BUILT — build first'}")
    print(f"  token : {TOKEN_ENV} {'active' if os.environ.get(TOKEN_ENV) else 'not set'}")
    print("  live trading: locked.  Ctrl-C to stop.")
    http.server.ThreadingHTTPServer((HOST, PORT), Handler).serve_forever()


if __name__ == "__main__":
    main()
