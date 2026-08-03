#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Bounded PAPER execution-path soak against a LOCAL, operator-run IB Gateway/TWS via the
# official IB Python API. It repeatedly runs a self-flattening round trip (BUY 1 MES at
# market, hold briefly, SELL 1 to flat) and records the health of the ORDER PATH over
# time: submit->fill latency, fills, real commissions, disconnects, and running net P&L.
#
# THIS IS NOT A STRATEGY. The engine has no edge (research verdict: firm NO-TRADE); a
# market round trip pays the spread every cycle and is EXPECTED to bleed. The soak exists
# to prove the execution path is reliable and stays flat, not to make money.
#
# SAFETY (fail-closed):
#   * Trades ONLY an IB paper account (id begins "DU"); refuses anything else.
#   * Every cycle is buy-then-sell, so the target position is always flat.
#   * A try/finally FLATTEN runs on any exit (guard trip, error, Ctrl-C): it reads the
#     real position and sends offsetting market orders until MES is flat.
#   * Stops early if cumulative net loss exceeds --max-loss-usd.
#   * Never handles a password; the operator holds the credentials.
#
# Usage:
#   ~/.ibenv/bin/python tools/ib_paper_soak.py --port 4002 \
#       [--cycles 5] [--interval 20] [--hold 2] [--qty 1] \
#       [--max-loss-usd 100] [--month 202609]
import argparse
import statistics
import sys
import threading
import time

try:
    from ibapi.client import EClient
    from ibapi.wrapper import EWrapper
    from ibapi.contract import Contract
    from ibapi.order import Order
except ImportError:
    sys.exit("ibapi not installed. Run:  pip install ibapi")

MES_POINT_VALUE = 5.0  # USD per index point for the Micro E-mini S&P 500


def is_paper(account: str) -> bool:
    return account.startswith("DU")


def mes(month: str) -> Contract:
    c = Contract()
    c.symbol = "MES"
    c.secType = "FUT"
    c.exchange = "CME"
    c.currency = "USD"
    c.lastTradeDateOrContractMonth = month
    return c


def market_order(action: str, qty) -> Order:
    o = Order()
    o.action = action
    o.orderType = "MKT"
    o.totalQuantity = qty
    o.transmit = True
    if hasattr(o, "eTradeOnly"):
        o.eTradeOnly = False           # legacy attrs a v176 server rejects (10268/10269)
    if hasattr(o, "firmQuoteOnly"):
        o.firmQuoteOnly = False
    return o


class SoakApp(EWrapper, EClient):
    def __init__(self):
        EClient.__init__(self, self)
        self.next_id = None
        self.accounts = []
        self.status = {}          # orderId -> status
        self.filled = {}          # orderId -> filled qty
        self.avg_price = {}       # orderId -> avg fill price
        self.submit_ts = {}       # orderId -> submit wall time
        self.fill_ts = {}         # orderId -> fill wall time
        self.commission_total = 0.0
        self.positions = {}       # symbol -> net position
        self.disconnects = 0
        self.errors = []
        self._id_ready = threading.Event()
        self._accts_ready = threading.Event()
        self._pos_done = threading.Event()

    # --- lifecycle ---
    def nextValidId(self, orderId: int):
        self.next_id = orderId
        self._id_ready.set()

    def managedAccounts(self, accountsList: str):
        self.accounts = [a for a in accountsList.split(",") if a]
        self._accts_ready.set()

    def connectionClosed(self):
        self.disconnects += 1
        print("[conn] connection closed")

    def error(self, reqId, errorCode, errorString, advancedOrderRejectJson=""):
        if errorCode in (2104, 2106, 2107, 2158, 2119, 10349):
            return  # informational farm/preset notices
        self.errors.append((errorCode, errorString))
        print(f"[ERROR] reqId={reqId} code={errorCode} {errorString}")

    # --- order/exec ---
    def orderStatus(self, orderId, status, filled, remaining, avgFillPrice, permId,
                    parentId, lastFillPrice, clientId, whyHeld, mktCapPrice):
        self.status[orderId] = status
        self.filled[orderId] = float(filled)
        self.avg_price[orderId] = float(avgFillPrice)
        if status == "Filled" and orderId not in self.fill_ts:
            self.fill_ts[orderId] = time.time()

    def commissionReport(self, commissionReport):
        try:
            self.commission_total += float(commissionReport.commission)
        except (TypeError, ValueError):
            pass

    def position(self, account, contract, position, avgCost):
        self.positions[contract.localSymbol or contract.symbol] = float(position)

    def positionEnd(self):
        self._pos_done.set()

    # --- helpers ---
    def wait_filled(self, order_id, timeout=20.0) -> bool:
        deadline = time.time() + timeout
        while time.time() < deadline:
            if self.status.get(order_id) == "Filled":
                return True
            time.sleep(0.05)
        return False

    def place(self, contract, action, qty):
        oid = self.next_id
        self.next_id += 1
        self.submit_ts[oid] = time.time()
        self.placeOrder(oid, contract, market_order(action, qty))
        return oid

    def snapshot_positions(self, timeout=5.0):
        self._pos_done.clear()
        self.positions.clear()
        self.reqPositions()
        self._pos_done.wait(timeout)
        self.cancelPositions()
        return dict(self.positions)


def flatten(app, contract, symbol, qty):
    """Read the real position and offset it to zero. Runs on every exit path."""
    pos = app.snapshot_positions().get(symbol, 0.0)
    if abs(pos) < 1e-9:
        print(f"[flat] position already flat ({symbol}=0)")
        return
    action = "SELL" if pos > 0 else "BUY"
    n = int(round(abs(pos)))
    print(f"[flat] {symbol} position={pos} -> {action} {n} to flatten")
    oid = app.place(contract, action, n)
    app.wait_filled(oid, timeout=20.0)
    final = app.snapshot_positions().get(symbol, 0.0)
    print(f"[flat] final {symbol} position={final}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4002)
    ap.add_argument("--client-id", type=int, default=11)
    ap.add_argument("--cycles", type=int, default=5)
    ap.add_argument("--interval", type=float, default=20.0, help="seconds between cycles")
    ap.add_argument("--hold", type=float, default=2.0, help="seconds long before flatten")
    ap.add_argument("--qty", type=int, default=1)
    ap.add_argument("--max-loss-usd", type=float, default=100.0)
    ap.add_argument("--month", default="202609")
    args = ap.parse_args()

    app = SoakApp()
    app.connect(args.host, args.port, args.client_id)
    threading.Thread(target=app.run, daemon=True).start()

    if not app._accts_ready.wait(5) or not app._id_ready.wait(5):
        app.disconnect()
        sys.exit("no account list / next id — is Gateway logged in with the API enabled?")

    print(f"connected: server_version={app.serverVersion()} accounts={app.accounts}")
    if not app.accounts or not all(is_paper(a) for a in app.accounts):
        app.disconnect()
        sys.exit(f"REFUSING: not a paper (DU*) account: {app.accounts}")

    contract = mes(args.month)
    symbol = "MESU6" if args.month == "202609" else f"MES{args.month}"
    print(f"OK paper {app.accounts[0]} — soak: {args.cycles} cycles x {args.qty} MES, "
          f"interval {args.interval}s, max loss ${args.max_loss_usd:.0f}\n")

    latencies_ms = []
    round_trips = []            # (buy_avg, sell_avg)
    gross_pnl = 0.0
    completed = 0
    try:
        for cycle in range(1, args.cycles + 1):
            t0 = time.time()
            buy = app.place(contract, "BUY", args.qty)
            if not app.wait_filled(buy):
                print(f"[cycle {cycle}] BUY not filled (status={app.status.get(buy)}) "
                      f"— market closed? skipping")
                app.cancelOrder(buy)
                time.sleep(max(0.0, args.interval - (time.time() - t0)))
                continue
            lat = (app.fill_ts[buy] - app.submit_ts[buy]) * 1000.0
            latencies_ms.append(lat)

            time.sleep(args.hold)

            sell = app.place(contract, "SELL", args.qty)
            if not app.wait_filled(sell):
                print(f"[cycle {cycle}] SELL not filled — will flatten in cleanup")
                break
            lat2 = (app.fill_ts[sell] - app.submit_ts[sell]) * 1000.0
            latencies_ms.append(lat2)

            b, s = app.avg_price[buy], app.avg_price[sell]
            rt = (s - b) * MES_POINT_VALUE * args.qty
            gross_pnl += rt
            round_trips.append((b, s))
            completed += 1
            net = gross_pnl - app.commission_total
            print(f"[cycle {cycle}] BUY {b} / SELL {s}  rt_gross={rt:+.2f}  "
                  f"buy_lat={lat:.0f}ms sell_lat={lat2:.0f}ms  net_so_far={net:+.2f}")

            if -(net) > args.max_loss_usd:
                print(f"[guard] net loss {net:+.2f} exceeds -${args.max_loss_usd:.0f} "
                      f"— stopping early")
                break
            time.sleep(max(0.0, args.interval - (time.time() - t0)))
    except KeyboardInterrupt:
        print("\n[interrupt] stopping soak")
    finally:
        time.sleep(1.0)
        flatten(app, contract, symbol, args.qty)
        net = gross_pnl - app.commission_total
        print("\n==================== SOAK REPORT ====================")
        print(f"cycles completed : {completed}/{args.cycles}")
        print(f"orders filled    : {sum(1 for v in app.status.values() if v=='Filled')}")
        if latencies_ms:
            print(f"submit->fill ms  : min={min(latencies_ms):.0f} "
                  f"median={statistics.median(latencies_ms):.0f} "
                  f"max={max(latencies_ms):.0f}  (n={len(latencies_ms)})")
        print(f"gross P&L (USD)  : {gross_pnl:+.2f}")
        print(f"commissions (USD): {app.commission_total:.2f}")
        print(f"NET P&L (USD)    : {net:+.2f}   <- expected negative; no edge")
        print(f"disconnects      : {app.disconnects}")
        print(f"errors           : {len(app.errors)}")
        final_pos = app.snapshot_positions().get(symbol, 0.0)
        print(f"final {symbol} pos  : {final_pos}  ({'FLAT' if abs(final_pos)<1e-9 else 'NOT FLAT!'})")
        print("====================================================")
        app.disconnect()


if __name__ == "__main__":
    main()
