// SPDX-License-Identifier: MIT
// Feed the strategy a LIVE broker market-data feed — the signal-path milestone.
//
// This subscribes to top-of-book for two contract months (a calendar spread's near/far legs)
// on a LOCAL, operator-run IB Gateway, and drives the engine's OWN strategy + risk layer on
// the live quotes: each poll it builds two `book::Bbo` from the broker ticks, runs
// `strategy::CalendarSpreadStrategy::evaluate`, and checks any resulting intent against the
// engine's real `exec::RiskGateway` pre-trade limits. This is the counterpart to the order
// path (usfq_ib_route): there the engine's order reached the broker; here the broker's book
// reaches the engine's strategy.
//
// HONEST DATA REALITY: an IB PAPER account without a paid CME subscription is served
// **15-minute DELAYED** data (probed: real-time reqMktData returns error 354). The server
// confirms the mode via marketDataType(58), printed here. A strategy on delayed data is NOT
// a real trading loop — it proves the feed->strategy->risk path end to end. The engine has
// no edge anyway (verdict NO-TRADE).
//
// FAIL-CLOSED: dry-run by DEFAULT (intents are logged, NO orders sent). `--arm` (route to
// the paper sink) is REFUSED unless the server confirms a REAL-TIME feed — placing orders on
// stale signals is unsound. Paper-only (DU*) throughout; `--live` exits 64.
//
// Usage: usfq_ib_feed [--port 4002] [--client-id 14] [--symbol ES]
//                     [--near 202609] [--far 202612] [--seconds 20] [--realtime]
//                     [--fair PTS] [--entry PTS] [--exit PTS] [--qty 1] [--arm]
#include <sys/time.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#include "usfq/book/mbo_book.hpp"
#include "usfq/broker/ib_market_data.hpp"
#include "usfq/broker/ib_order_bridge.hpp"
#include "usfq/broker/ib_paper_client.hpp"
#include "usfq/broker/ib_paper_sink.hpp"
#include "usfq/core/types.hpp"
#include "usfq/exec/order.hpp"
#include "usfq/exec/risk_gateway.hpp"
#include "usfq/ref/instrument_ref.hpp"
#include "usfq/strategy/calendar_spread.hpp"

namespace {

using usfq::Price;
using usfq::Qty;

long long now_ns() {
  timeval tv{};
  ::gettimeofday(&tv, nullptr);
  return static_cast<long long>(tv.tv_sec) * 1'000'000'000LL + tv.tv_usec * 1000LL;
}

// Build a one-deep book::Bbo from a live top-of-book quote (order_count=1 so present()).
usfq::book::Bbo to_bbo(const usfq::broker::ib::LiveQuote& q) {
  usfq::book::Bbo bbo;
  if (q.has_bid && q.bid_px != usfq::kNullPrice && q.bid_sz > 0) {
    bbo.bid = usfq::book::Level{q.bid_px, q.bid_sz, 1};
  }
  if (q.has_ask && q.ask_px != usfq::kNullPrice && q.ask_sz > 0) {
    bbo.ask = usfq::book::Level{q.ask_px, q.ask_sz, 1};
  }
  return bbo;
}

const char* side_name(usfq::Side s) {
  return s == usfq::Side::Bid ? "BUY" : (s == usfq::Side::Ask ? "SELL" : "?");
}

void print_leg(const char* tag, const usfq::exec::OrderRequest& o, Price tick) {
  std::printf("    %s %s %lld @ %s (instr=%u, coid=%llu)\n", tag, side_name(o.side),
              static_cast<long long>(o.qty),
              usfq::broker::ib::format_price_raw(o.limit_price, tick).c_str(),
              o.instrument_id, static_cast<unsigned long long>(o.client_order_id));
}

}  // namespace

int main(int argc, char** argv) {
  std::string host = "127.0.0.1";
  std::uint16_t port = 4002;
  int client_id = 14;
  std::string symbol = "ES";
  std::string near_month = "202609";
  std::string far_month = "202612";
  int seconds = 20;
  bool want_realtime = false;
  bool arm = false;
  std::string fair_s = "0", entry_s = "0", exit_s = "0";
  Qty qty = 1;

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
    else if (a == "--near") near_month = next("--near");
    else if (a == "--far") far_month = next("--far");
    else if (a == "--seconds") seconds = static_cast<int>(std::strtol(next("--seconds"), nullptr, 10));
    else if (a == "--realtime") want_realtime = true;
    else if (a == "--fair") fair_s = next("--fair");
    else if (a == "--entry") entry_s = next("--entry");
    else if (a == "--exit") exit_s = next("--exit");
    else if (a == "--qty") qty = std::strtoll(next("--qty"), nullptr, 10);
    else if (a == "--arm") arm = true;
    else if (a == "--live") { std::fprintf(stderr, "live trading is locked in this build\n"); return 64; }
    else {
      std::fprintf(stderr, "usage: %s [--port P] [--client-id N] [--symbol S] [--near YYYYMM] "
                   "[--far YYYYMM] [--seconds T] [--realtime] [--fair PTS] [--entry PTS] "
                   "[--exit PTS] [--qty Q] [--arm]\n", argv[0]);
      return 64;
    }
  }

  const usfq::ref::ContractSpec* spec = usfq::ref::find_product(symbol);
  if (spec == nullptr) {
    std::fprintf(stderr, "unknown symbol %s (not in the equity-index reference)\n", symbol.c_str());
    return 64;
  }
  const Price tick = spec->tick_raw;
  const Price fair = usfq::broker::ib::ib_price_raw_from_string(fair_s, 0);
  const Price entry = usfq::broker::ib::ib_price_raw_from_string(entry_s, 0);
  const Price exit_thr = usfq::broker::ib::ib_price_raw_from_string(exit_s, 0);
  if (fair == usfq::kNullPrice || entry == usfq::kNullPrice || exit_thr == usfq::kNullPrice) {
    std::fprintf(stderr, "could not parse --fair/--entry/--exit\n");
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
  std::printf("connected: server_version=%d account=%s\n", client.server_version(),
              client.accounts()[0].c_str());

  // Subscribe near (tickerId 1) and far (tickerId 2).
  const auto mdt = want_realtime ? usfq::broker::ib::MarketDataType::RealTime
                                  : usfq::broker::ib::MarketDataType::Delayed;
  static_cast<void>(client.set_market_data_type(mdt));
  usfq::broker::ib::MktDataRequest near_req{1, symbol, "FUT", near_month, "CME", "USD"};
  usfq::broker::ib::MktDataRequest far_req{2, symbol, "FUT", far_month, "CME", "USD"};
  if (!client.req_mkt_data(near_req) || !client.req_mkt_data(far_req)) {
    std::fprintf(stderr, "failed to send market-data subscriptions\n");
    return 66;
  }
  std::printf("subscribed: %s %s (near, id 1) + %s %s (far, id 2), requested %s data\n",
              symbol.c_str(), near_month.c_str(), symbol.c_str(), far_month.c_str(),
              want_realtime ? "REAL-TIME" : "DELAYED");

  // The engine's real strategy + risk layer, driven by the live book.
  usfq::strategy::CalendarSpreadConfig scfg;
  scfg.near_instrument = 0;
  scfg.far_instrument = 1;
  scfg.fair_spread = fair;
  scfg.entry_threshold = entry;
  scfg.exit_threshold = exit_thr;
  scfg.order_qty = qty;
  usfq::strategy::CalendarSpreadStrategy strategy(scfg);

  usfq::exec::RiskConfig rcfg;
  for (std::size_t inst : {std::size_t{0}, std::size_t{1}}) {
    rcfg.instruments[inst] = usfq::exec::InstrumentRiskLimits{tick, qty, qty, 50};
  }
  usfq::exec::RiskGateway risk(rcfg);

  // Two sinks (same product, different months) sharing one monotonic IB orderId space.
  usfq::broker::ib::IbPaperOrderSink near_sink(
      client, *spec, usfq::broker::ib::ContractRoute{near_month, "CME", "USD", "FUT"}, 0);
  usfq::broker::ib::IbPaperOrderSink far_sink(
      client, *spec, usfq::broker::ib::ContractRoute{far_month, "CME", "USD", "FUT"}, 0);

  // Shadow positions advance the strategy state machine (dry-run assumes fills at the leg
  // limit price; armed uses the real sink fill). RiskGateway runs as a pre-trade gate.
  Qty pos_near = 0, pos_far = 0;
  long long ticks_seen = 0;
  int intents = 0;
  int risk_ok = 0, risk_rejected = 0;
  bool armed_effective = false;  // decided after we learn the real data type

  const long long deadline = now_ns() + static_cast<long long>(seconds) * 1'000'000'000LL;
  bool announced_type = false;
  while (now_ns() < deadline) {
    client.drain(250);
    const usfq::broker::ib::LiveQuote* nq = client.quote(1);
    const usfq::broker::ib::LiveQuote* fq = client.quote(2);
    if (nq == nullptr || fq == nullptr) continue;
    ticks_seen = 1;  // at least one entry exists; detailed counts printed at the end

    if (!announced_type && (nq->data_type != 0 || fq->data_type != 0)) {
      const int dt = nq->data_type != 0 ? nq->data_type : fq->data_type;
      const char* label = dt == 1 ? "REAL-TIME" : (dt == 3 ? "DELAYED (15-min)" : "other");
      std::printf("server confirms market-data type = %d (%s)\n", dt, label);
      armed_effective = arm && dt == 1;  // refuse to arm on delayed/unknown data
      if (arm && !armed_effective) {
        std::printf("REFUSING to arm: orders require a REAL-TIME feed; got type %d. "
                    "Running dry-run.\n", dt);
      }
      announced_type = true;
    }
    if (!nq->two_sided() || !fq->two_sided()) continue;

    const usfq::book::Bbo near_bbo = to_bbo(*nq);
    const usfq::book::Bbo far_bbo = to_bbo(*fq);
    const long long t = now_ns();
    const auto intent = strategy.evaluate(near_bbo, far_bbo, pos_near, pos_far, t);
    if (!intent.has_value()) continue;

    ++intents;
    const __int128 spread = static_cast<__int128>(far_bbo.mid()) - near_bbo.mid();
    std::printf("\n[intent #%d] %s  near.mid=%s far.mid=%s spread=%s\n", intents,
                intent->is_exit ? "EXIT" : "ENTER",
                usfq::broker::ib::format_price_raw(near_bbo.mid(), tick).c_str(),
                usfq::broker::ib::format_price_raw(far_bbo.mid(), tick).c_str(),
                usfq::broker::ib::format_price_raw(static_cast<Price>(spread), tick).c_str());
    print_leg("leg1", intent->first, tick);
    print_leg("leg2", intent->second, tick);

    // Real pre-trade risk gate on each leg (check + release; positions tracked in shadow).
    auto gate = [&](const usfq::exec::OrderRequest& o, const usfq::book::Bbo& mkt) -> bool {
      auto auth = risk.authorize(o, mkt, t, t);
      const bool ok = auth.allowed();
      if (ok) { ++risk_ok; risk.release(auth); }
      else { ++risk_rejected;
             std::printf("    RISK REJECT (%s)\n", usfq::exec::risk_reject_name(auth.reason())); }
      return ok;
    };
    const usfq::book::Bbo& m1 =
        intent->first.instrument_id == 0 ? near_bbo : far_bbo;
    const usfq::book::Bbo& m2 =
        intent->second.instrument_id == 0 ? near_bbo : far_bbo;
    const bool ok1 = gate(intent->first, m1);
    const bool ok2 = gate(intent->second, m2);
    if (!ok1 || !ok2) continue;

    if (armed_effective) {
      // Route both legs to the paper broker, keeping the IB orderId monotonic across sinks.
      auto route = [&](const usfq::exec::OrderRequest& o) {
        usfq::broker::ib::IbPaperOrderSink& s = o.instrument_id == 0 ? near_sink : far_sink;
        const long long id = std::max(near_sink.next_order_id(), far_sink.next_order_id());
        s.set_next_order_id(id == 0 ? client.next_valid_id().value_or(1) : id);
        const auto r = s.submit(o);
        std::printf("    ROUTED leg (instr=%u): %s\n", o.instrument_id,
                    usfq::broker::ib::sink_status_name(r.status));
        return r;
      };
      const auto r1 = route(intent->first);
      const auto r2 = route(intent->second);
      if (r1.status == usfq::broker::ib::IbPaperOrderSink::Status::Filled)
        (intent->first.instrument_id == 0 ? pos_near : pos_far) +=
            (intent->first.side == usfq::Side::Bid ? r1.report.filled_qty : -r1.report.filled_qty);
      if (r2.status == usfq::broker::ib::IbPaperOrderSink::Status::Filled)
        (intent->second.instrument_id == 0 ? pos_near : pos_far) +=
            (intent->second.side == usfq::Side::Bid ? r2.report.filled_qty : -r2.report.filled_qty);
    } else {
      // Dry-run: assume each leg fills at its limit so the state machine advances once.
      (intent->first.instrument_id == 0 ? pos_near : pos_far) +=
          (intent->first.side == usfq::Side::Bid ? qty : -qty);
      (intent->second.instrument_id == 0 ? pos_near : pos_far) +=
          (intent->second.side == usfq::Side::Bid ? qty : -qty);
      std::printf("    (dry-run: no order sent; shadow positions updated)\n");
    }
  }

  static_cast<void>(client.cancel_mkt_data(1));
  static_cast<void>(client.cancel_mkt_data(2));

  const usfq::broker::ib::LiveQuote* nq = client.quote(1);
  const usfq::broker::ib::LiveQuote* fq = client.quote(2);
  std::printf("\n--- summary ---\n");
  auto show = [&](const char* tag, const usfq::broker::ib::LiveQuote* q) {
    if (q == nullptr || !q->two_sided()) { std::printf("  %s: no two-sided quote\n", tag); return; }
    std::printf("  %s: bid %s x%lld  ask %s x%lld  (data_type=%d)\n", tag,
                usfq::broker::ib::format_price_raw(q->bid_px, tick).c_str(),
                static_cast<long long>(q->bid_sz),
                usfq::broker::ib::format_price_raw(q->ask_px, tick).c_str(),
                static_cast<long long>(q->ask_sz), q->data_type);
  };
  show("near", nq);
  show("far ", fq);
  std::printf("  intents=%d  risk_ok=%d  risk_rejected=%d  shadow_pos near=%lld far=%lld\n",
              intents, risk_ok, risk_rejected, static_cast<long long>(pos_near),
              static_cast<long long>(pos_far));
  std::printf("  armed=%s  orders_sent near=%zu far=%zu\n", armed_effective ? "yes" : "no (dry-run)",
              near_sink.orders_sent(), far_sink.orders_sent());
  static_cast<void>(ticks_seen);

  if ((nq == nullptr || nq->data_type == 0) && (fq == nullptr || fq->data_type == 0)) {
    std::fprintf(stderr, "no market data received (market closed, or no data permission)\n");
    return 67;
  }
  std::printf("done. Feed -> strategy -> risk gate ran on the live book. No edge (NO-TRADE).\n");
  return 0;
}
