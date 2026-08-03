// SPDX-License-Identifier: MIT
// Route an ENGINE order to the live IB PAPER broker — the wiring milestone.
//
// This drives a real paper round trip using the engine's OWN order type
// (usfq::exec::OrderRequest) through the reusable, DU*-gated live sink
// (broker::ib::IbPaperOrderSink): the engine's order is translated by the tested bridge,
// sent over the in-repo C++ IB adapter, and the broker's fill comes back as the engine's
// own usfq::exec::ExecutionReport. That is the difference from usfq_ib_order (which
// hand-builds IB strings): here the engine's order/report types speak to the real broker.
//
// SCOPE / KAPSAM: this wires the ORDER PATH. The signal/strategy layer and live market
// data are deliberately NOT here — feeding the strategy live data is a separate, larger
// milestone, and the engine has no edge anyway (verdict NO-TRADE). This proves an engine
// order reaches a real (paper) broker and the fill returns in engine types, end to end.
//
// FAIL-CLOSED: the sink refuses anything but a paper (DU*) account, caps the per-session
// order count and per-order size, and this app self-flattens (BUY then SELL to net zero).
// It never unlocks live: `--live` exits 64 (the repo-wide lock). The operator holds the
// broker credentials; this software never sees a password.
//
// Usage: usfq_ib_route [--host 127.0.0.1] [--port 4002] [--client-id 13]
//                      [--symbol MES] [--month 202609] [--qty 1]
//                      [--limit <price>] [--no-flatten]
// Requires Read-Only API UNCHECKED in Gateway. --limit sends a LMT (default: MKT).
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#include "usfq/broker/ib_order_bridge.hpp"
#include "usfq/broker/ib_paper_client.hpp"
#include "usfq/broker/ib_paper_sink.hpp"
#include "usfq/broker/ib_wire.hpp"
#include "usfq/core/types.hpp"
#include "usfq/exec/order.hpp"
#include "usfq/ref/instrument_ref.hpp"

namespace {

usfq::exec::OrderRequest engine_order(std::uint64_t coid, usfq::Side side,
                                      usfq::Qty qty, usfq::Price limit) {
  usfq::exec::OrderRequest order;
  order.client_order_id = coid;
  order.created_ts = 0;
  order.limit_price = limit;  // kNullPrice => market
  order.qty = qty;
  order.instrument_id = 0;    // single-instrument demo
  order.side = side;
  order.tif = usfq::exec::TimeInForce::ImmediateOrCancel;
  return order;
}

const char* order_state_name(usfq::exec::OrderState state) {
  switch (state) {
    case usfq::exec::OrderState::Rejected: return "rejected";
    case usfq::exec::OrderState::Cancelled: return "cancelled";
    case usfq::exec::OrderState::Filled: return "filled";
    case usfq::exec::OrderState::PartiallyFilledCancelled: return "partial_cancelled";
  }
  return "unknown";
}

void print_report(const char* label, const usfq::broker::ib::IbPaperOrderSink::Result& r,
                  usfq::Price tick) {
  const usfq::exec::ExecutionReport& e = r.report;
  const std::string price = e.fill_price == usfq::kNullPrice
                                ? std::string("?")
                                : usfq::broker::ib::format_price_raw(e.fill_price, tick);
  std::printf("%s: status=%s state=%s filled=%lld avg=%s (coid=%llu, ib_id=%lld)\n",
              label, usfq::broker::ib::sink_status_name(r.status),
              order_state_name(e.state), static_cast<long long>(e.filled_qty),
              price.c_str(), static_cast<unsigned long long>(e.client_order_id),
              r.ib_order_id);
}

}  // namespace

int main(int argc, char** argv) {
  std::string host = "127.0.0.1";
  std::uint16_t port = 4002;
  int client_id = 13;
  std::string symbol = "MES";
  std::string month = "202609";
  usfq::Qty qty = 1;
  std::string limit_str;  // empty => market order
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
    else if (a == "--symbol") symbol = next("--symbol");
    else if (a == "--month") month = next("--month");
    else if (a == "--qty") qty = std::strtoll(next("--qty"), nullptr, 10);
    else if (a == "--limit") limit_str = next("--limit");
    else if (a == "--no-flatten") flatten = false;
    else if (a == "--live") {
      std::fprintf(stderr, "live trading is locked in this build\n");
      return 64;
    } else {
      std::fprintf(stderr,
                   "usage: %s [--host H] [--port P] [--client-id N] [--symbol S] "
                   "[--month YYYYMM] [--qty Q] [--limit PRICE] [--no-flatten]\n",
                   argv[0]);
      return 64;
    }
  }

  const usfq::ref::ContractSpec* spec = usfq::ref::find_product(symbol);
  if (spec == nullptr) {
    std::fprintf(stderr, "unknown symbol %s (not in the equity-index reference)\n",
                 symbol.c_str());
    return 64;
  }
  const usfq::Price limit_raw =
      limit_str.empty() ? usfq::kNullPrice
                        : usfq::broker::ib::ib_price_raw_from_string(limit_str, spec->tick_raw);
  if (!limit_str.empty() && limit_raw == usfq::kNullPrice) {
    std::fprintf(stderr, "could not parse --limit %s\n", limit_str.c_str());
    return 64;
  }

  usfq::broker::ib::IbPaperClient client;
  if (client.connect(host.c_str(), port, client_id) !=
      usfq::broker::ib::IbPaperClient::Status::Ok) {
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
  std::printf("connected: server_version=%d account=%s next_id=%lld symbol=%s %s\n",
              client.server_version(), client.accounts()[0].c_str(), start_id,
              symbol.c_str(), limit_str.empty() ? "MKT" : ("LMT " + limit_str).c_str());

  usfq::broker::ib::ContractRoute route{month, "CME", "USD", "FUT"};
  usfq::broker::ib::IbPaperOrderSink sink(client, *spec, route, start_id);

  // BUY through the engine's order type -> live paper fill -> engine ExecutionReport.
  const auto buy = sink.submit(engine_order(1, usfq::Side::Bid, qty, limit_raw));
  print_report(">>> BUY ", buy, spec->tick_raw);
  const bool bought = buy.status == usfq::broker::ib::IbPaperOrderSink::Status::Filled;

  bool flat = true;
  if (bought && flatten) {
    // Flatten with the OPPOSITE engine order (market, to guarantee the offset).
    const auto sell = sink.submit(engine_order(2, usfq::Side::Ask, qty, usfq::kNullPrice));
    print_report(">>> SELL", sell, spec->tick_raw);
    flat = sell.status == usfq::broker::ib::IbPaperOrderSink::Status::Filled;
  }

  client.drain(800);  // collect straggler execution reports
  std::printf("\n--- broker executions ---\n");
  for (const auto& e : client.executions()) {
    std::printf("  %s %s %s @ %s (exec %s)\n", e.local_symbol.c_str(), e.side.c_str(),
                e.shares.c_str(), e.price.c_str(), e.exec_id.c_str());
  }
  std::printf("orders_sent=%zu. No real money — paper account only.\n", sink.orders_sent());

  if (!bought) return 67;
  if (flatten && !flat) {
    std::fprintf(stderr, "WARNING: position may not be flat — check TWS.\n");
    return 67;
  }
  return 0;
}
