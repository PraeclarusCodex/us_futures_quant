#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# One manual PAPER test order against a LOCAL, operator-run IB Gateway/TWS, using the
# OFFICIAL Interactive Brokers Python API (ibapi). This is the "place a single order on a
# real broker, no real money" milestone — it validates the execution path end to end, not
# any edge (the engine's research verdict is firm NO-TRADE).
#
# SAFETY:
#   * Refuses to trade unless the connected account is an IB PAPER account (id begins
#     "DU") — the same fail-closed gate as the C++ adapter (broker::is_paper_account).
#   * Trades ONE micro contract (MES, $5/pt) and, by default, immediately flattens, so the
#     paper position nets to zero (a full round trip).
#   * Never handles a password; the operator logs Gateway in and holds the credentials.
#
# Usage:
#   python3 tools/ib_paper_test_order.py [--port 4002] [--client-id 9]
#                                        [--month 202609] [--qty 1] [--no-flatten]
# Default port 4002 = paper IB Gateway (paper TWS is 7497). Requires Read-Only API to be
# UNCHECKED in Gateway (Configure -> Settings -> API -> Settings).
import argparse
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


def is_paper(account: str) -> bool:
    return account.startswith("DU")


class App(EWrapper, EClient):
    def __init__(self):
        EClient.__init__(self, self)
        self.next_id = None
        self.accounts = []
        self.fills = {}          # orderId -> filled qty
        self.avg_price = {}      # orderId -> avg fill price
        self.status = {}         # orderId -> last status
        self.exec_lines = []
        self._id_ready = threading.Event()
        self._accts_ready = threading.Event()

    # --- wrapper callbacks ---
    def nextValidId(self, orderId: int):
        self.next_id = orderId
        self._id_ready.set()

    def managedAccounts(self, accountsList: str):
        self.accounts = [a for a in accountsList.split(",") if a]
        self._accts_ready.set()

    def error(self, reqId, errorCode, errorString, advancedOrderRejectJson=""):
        # 2104/2106/2158 etc. are informational connection-OK notices.
        tag = "info" if errorCode in (2104, 2106, 2107, 2158, 2119) else "ERROR"
        print(f"[{tag}] reqId={reqId} code={errorCode} {errorString}")

    def openOrder(self, orderId, contract, order, orderState):
        print(f"[openOrder] id={orderId} {order.action} {order.totalQuantity} "
              f"{contract.localSymbol or contract.symbol} status={orderState.status}")

    def orderStatus(self, orderId, status, filled, remaining, avgFillPrice, permId,
                    parentId, lastFillPrice, clientId, whyHeld, mktCapPrice):
        self.status[orderId] = status
        self.fills[orderId] = filled
        self.avg_price[orderId] = avgFillPrice
        print(f"[orderStatus] id={orderId} status={status} filled={filled} "
              f"remaining={remaining} avg={avgFillPrice}")

    def execDetails(self, reqId, contract, execution):
        line = (f"{contract.localSymbol or contract.symbol} {execution.side} "
                f"{execution.shares} @ {execution.price} (exec {execution.execId})")
        self.exec_lines.append(line)
        print(f"[exec] {line}")

    # --- helpers ---
    def wait_filled(self, order_id, timeout=20.0) -> bool:
        deadline = time.time() + timeout
        while time.time() < deadline:
            if self.status.get(order_id) == "Filled":
                return True
            time.sleep(0.1)
        return False


def mes(month: str) -> Contract:
    c = Contract()
    c.symbol = "MES"          # Micro E-mini S&P 500 ($5 / index point)
    c.secType = "FUT"
    c.exchange = "CME"
    c.currency = "USD"
    c.lastTradeDateOrContractMonth = month
    return c


def market_order(action: str, qty) -> Order:
    o = Order()
    o.action = action         # BUY / SELL
    o.orderType = "MKT"
    o.totalQuantity = qty
    o.transmit = True
    # Older ibapi (9.81) sends these legacy attributes, which a modern server (v176)
    # rejects with error 10268/10269 unless they are cleared to False.
    if hasattr(o, "eTradeOnly"):
        o.eTradeOnly = False
    if hasattr(o, "firmQuoteOnly"):
        o.firmQuoteOnly = False
    return o


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=4002)
    ap.add_argument("--client-id", type=int, default=9)
    ap.add_argument("--month", default="202609")  # MES front month (Sep 2026 = U6)
    ap.add_argument("--qty", type=int, default=1)
    ap.add_argument("--no-flatten", action="store_true",
                    help="leave the position open instead of buying then selling")
    args = ap.parse_args()

    app = App()
    app.connect(args.host, args.port, args.client_id)
    threading.Thread(target=app.run, daemon=True).start()

    if not app._accts_ready.wait(5) or not app._id_ready.wait(5):
        app.disconnect()
        sys.exit("did not receive account list / next order id — is Gateway logged in?")

    print(f"connected: server_version={app.serverVersion()} accounts={app.accounts}")
    if not app.accounts or not all(is_paper(a) for a in app.accounts):
        app.disconnect()
        sys.exit(f"REFUSING: not a paper (DU*) account: {app.accounts}")
    print(f"OK paper account {app.accounts[0]} — placing test order.\n")

    contract = mes(args.month)

    buy_id = app.next_id
    print(f">>> BUY {args.qty} MES {args.month} MKT (orderId={buy_id})")
    app.placeOrder(buy_id, contract, market_order("BUY", args.qty))
    if not app.wait_filled(buy_id):
        print(f"!! BUY not filled (status={app.status.get(buy_id)}). "
              f"Check market hours / market-data.")
    else:
        print(f"BUY filled @ {app.avg_price.get(buy_id)}")

    if not args.no_flatten and app.status.get(buy_id) == "Filled":
        time.sleep(1.0)
        sell_id = buy_id + 1
        print(f"\n>>> SELL {args.qty} MES {args.month} MKT to flatten (orderId={sell_id})")
        app.placeOrder(sell_id, contract, market_order("SELL", args.qty))
        if app.wait_filled(sell_id):
            print(f"SELL filled @ {app.avg_price.get(sell_id)} — position flat.")
        else:
            print(f"!! SELL not filled (status={app.status.get(sell_id)}).")

    time.sleep(1.0)
    print("\n--- executions ---")
    for line in app.exec_lines:
        print("  " + line)
    app.disconnect()
    print("\ndone. No real money — paper account only.")


if __name__ == "__main__":
    main()
