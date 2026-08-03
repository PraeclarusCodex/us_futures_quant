// SPDX-License-Identifier: MIT
// Single PAPER order round trip via the in-repo C++ IB adapter — no Python. Connects to a
// LOCAL, operator-run TWS/IB Gateway (paper), confirms a DU* account, buys 1 MES at
// market, waits for the fill, then sells 1 to flatten (net-zero), printing the executions.
// This is the pure-C++ counterpart to tools/ib_paper_test_order.py: it exercises our own
// PLACE_ORDER encoder (ib_orders.hpp, byte-for-byte the official client at server v157).
//
// It is a plumbing milestone, not a strategy — the engine has no edge (verdict NO-TRADE);
// a market round trip pays the spread. It never trades a non-paper account and never
// unlocks live (`--live` stays exit 64). The operator holds the credentials.
//
// Usage: usfq_ib_order [--host 127.0.0.1] [--port 4002] [--client-id 12]
//                      [--month 202609] [--qty 1] [--no-flatten]
// Requires Read-Only API UNCHECKED in Gateway.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#include "usfq/broker/ib_paper_client.hpp"

namespace {

usfq::broker::ib::OrderRequest mes_market(long long order_id, const std::string& month,
                                          const char* action, long long qty) {
  usfq::broker::ib::OrderRequest r;
  r.order_id = order_id;
  r.symbol = "MES";
  r.sec_type = "FUT";
  r.last_trade = month;
  r.exchange = "CME";
  r.currency = "USD";
  r.action = action;
  r.quantity = qty;
  r.order_type = "MKT";
  r.lmt_price = "";
  return r;
}

}  // namespace

int main(int argc, char** argv) {
  std::string host = "127.0.0.1";
  std::uint16_t port = 4002;
  int client_id = 12;
  std::string month = "202609";  // MES front month (Sep 2026)
  long long qty = 1;
  bool flatten = true;

  for (int i = 1; i < argc; ++i) {
    const std::string_view a = argv[i];
    auto next = [&](const char* n) -> const char* {
      if (i + 1 >= argc) { std::fprintf(stderr, "missing value for %s\n", n); std::exit(64); }
      return argv[++i];
    };
    if (a == "--host") host = next("--host");
    else if (a == "--port") port = static_cast<std::uint16_t>(std::strtoul(next("--port"), nullptr, 10));
    else if (a == "--client-id") client_id = static_cast<int>(std::strtol(next("--client-id"), nullptr, 10));
    else if (a == "--month") month = next("--month");
    else if (a == "--qty") qty = std::strtoll(next("--qty"), nullptr, 10);
    else if (a == "--no-flatten") flatten = false;
    else { std::fprintf(stderr, "usage: %s [--host H] [--port P] [--client-id N] [--month YYYYMM] [--qty Q] [--no-flatten]\n", argv[0]); return 64; }
  }

  usfq::broker::ib::IbPaperClient client;
  const auto status = client.connect(host.c_str(), port, client_id);
  if (status != usfq::broker::ib::IbPaperClient::Status::Ok) {
    std::fprintf(stderr, "connect failed. Is TWS/Gateway running with the API enabled?\n");
    return 65;
  }
  if (!client.all_accounts_paper()) {
    std::fprintf(stderr, "REFUSING: not a paper (DU*) account: %s\n",
                 client.accounts().empty() ? "(none)" : client.accounts()[0].c_str());
    return 66;
  }
  const long long start_id = client.next_valid_id().value_or(0);
  if (start_id <= 0) {
    std::fprintf(stderr, "no next valid order id from the server\n");
    return 65;
  }
  std::printf("connected: server_version=%d account=%s next_id=%lld\n",
              client.server_version(), client.accounts()[0].c_str(), start_id);

  const long long buy_id = start_id;
  std::printf(">>> BUY %lld MES %s MKT (orderId=%lld)\n", qty, month.c_str(), buy_id);
  if (!client.place_order(mes_market(buy_id, month, "BUY", qty))) {
    std::fprintf(stderr, "failed to send BUY (non-paper or socket error)\n");
    return 66;
  }
  bool ok = client.wait_order_status(buy_id, "Filled", 20000);
  const auto* bs = client.order_state(buy_id);
  std::printf("BUY %s (avg=%s)\n", ok ? "filled" : "NOT filled",
              bs != nullptr ? bs->avg_price.c_str() : "?");

  bool flat = true;
  if (ok && flatten) {
    const long long sell_id = buy_id + 1;
    std::printf(">>> SELL %lld MES %s MKT to flatten (orderId=%lld)\n", qty, month.c_str(), sell_id);
    if (client.place_order(mes_market(sell_id, month, "SELL", qty))) {
      const bool sok = client.wait_order_status(sell_id, "Filled", 20000);
      const auto* ss = client.order_state(sell_id);
      std::printf("SELL %s (avg=%s)%s\n", sok ? "filled" : "NOT filled",
                  ss != nullptr ? ss->avg_price.c_str() : "?",
                  sok ? " — position flat" : "");
      flat = sok;
    } else {
      flat = false;
    }
  }

  client.drain(800);  // collect any straggler execution reports before printing
  std::printf("\n--- executions ---\n");
  for (const auto& e : client.executions()) {
    std::printf("  %s %s %s @ %s (exec %s)\n", e.local_symbol.c_str(), e.side.c_str(),
                e.shares.c_str(), e.price.c_str(), e.exec_id.c_str());
  }
  std::printf("done. No real money — paper account only.\n");

  if (!ok) return 67;                 // buy never filled (market closed?)
  if (flatten && !flat) {
    std::fprintf(stderr, "WARNING: position may not be flat — check TWS.\n");
    return 67;
  }
  return 0;
}
