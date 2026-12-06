// SPDX-License-Identifier: MIT
// Continuous PAPER trading daemon — the "always on, self-managing" system (Stage 1).
//
// It connects to a LOCAL operator-run IB Gateway, subscribes to two contract months, and runs
// the engine's real strategy + risk gate on the live book in a loop, indefinitely. It manages
// its own position, marks P&L, enforces UNATTENDED kill switches (daily-loss / max-intents /
// max-position), reconnects if the socket drops, logs every event, and ALWAYS flattens on exit
// (signal, duration, or a tripped kill switch). Decision + accounting + safety are the tested
// cores (engine/live_spread_loop.hpp, engine/paper_session.hpp); this is the transport.
//
// HONEST: this is INFRASTRUCTURE, not a money-maker. The research verdict is firm NO-TRADE —
// with no edge a continuously-trading system loses the spread + fees every cycle. The value is
// a production-shaped execution platform, ready the day an edge exists; it also measures the
// honest cost of trading. Paper-only (DU*); `--live` exits 64. Orders are placed only with
// `--arm` AND a server-confirmed REAL-TIME feed (a paper account on delayed data runs dry-run).
//
// Usage: usfq_ib_daemon [--port 4002] [--symbol ES] [--near 202609] [--far 202612]
//   [--seconds 0] [--poll-ms 250] [--heartbeat 10] [--realtime] [--arm]
//   [--fair PTS] [--entry PTS] [--exit PTS] [--qty 1]
//   [--max-loss-usd 100] [--max-intents 0] [--max-pos 5] [--commission-usd 0] [--log PATH]
#include <sys/time.h>

#include <atomic>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "usfq/book/mbo_book.hpp"
#include "usfq/broker/ib_market_data.hpp"
#include "usfq/broker/ib_order_bridge.hpp"
#include "usfq/broker/ib_paper_client.hpp"
#include "usfq/broker/ib_paper_sink.hpp"
#include "usfq/core/types.hpp"
#include "usfq/engine/live_spread_loop.hpp"
#include "usfq/engine/paper_session.hpp"
#include "usfq/engine/paper_trading_loop.hpp"
#include "usfq/ref/instrument_ref.hpp"
#include "usfq/strategy/calendar_spread.hpp"

namespace {

using usfq::Price;
using usfq::Qty;

std::atomic<bool> g_stop{false};
void on_signal(int /*sig*/) { g_stop.store(true); }

long long now_ns() {
  timeval tv{};
  ::gettimeofday(&tv, nullptr);
  return static_cast<long long>(tv.tv_sec) * 1'000'000'000LL + tv.tv_usec * 1000LL;
}

// Structured logger: timestamped line to stdout and (if opened) an append log file.
struct Logger {
  std::FILE* file{nullptr};
  void line(const char* fmt, ...) {
    char stamp[32];
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    ::localtime_r(&t, &tm);
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm);
    char body[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);
    std::printf("%s | %s\n", stamp, body);
    std::fflush(stdout);
    if (file != nullptr) {
      std::fprintf(file, "%s | %s\n", stamp, body);
      std::fflush(file);
    }
  }
};

// Integer USD formatting from raw P&L (Σ price·qty in 1e-9) for a point value in cents.
std::string usd(std::int64_t raw, std::int64_t point_value_cents) {
  const std::int64_t cents = usfq::ref::pnl_raw_to_cents(raw, point_value_cents);
  const bool neg = cents < 0;
  const std::int64_t mag = neg ? -cents : cents;
  char buf[32];
  // %lld needs long long; std::int64_t is long on LP64 Linux (-Wformat error there).
  std::snprintf(buf, sizeof(buf), "%s$%lld.%02lld", neg ? "-" : "",
                static_cast<long long>(mag / 100), static_cast<long long>(mag % 100));
  return buf;
}

usfq::book::Bbo to_bbo(const usfq::broker::ib::LiveQuote& q) {
  usfq::book::Bbo bbo;
  if (q.has_bid && q.bid_px != usfq::kNullPrice && q.bid_sz > 0)
    bbo.bid = usfq::book::Level{q.bid_px, q.bid_sz, 1};
  if (q.has_ask && q.ask_px != usfq::kNullPrice && q.ask_sz > 0)
    bbo.ask = usfq::book::Level{q.ask_px, q.ask_sz, 1};
  return bbo;
}

// Overwrite a small machine-readable status file (for a monitor/panel to poll). Best-effort.
void write_status_json(const std::string& path, long long pos_near, long long pos_far,
                       long long intents, long long fills, const std::string& pnl,
                       const char* mode, int data_type, bool halted, const char* halt,
                       int reconnects, bool connected) {
  if (path.empty()) return;
  std::FILE* f = std::fopen(path.c_str(), "w");
  if (f == nullptr) return;
  std::fprintf(f,
      "{\"ts\":%lld,\"connected\":%s,\"data_type\":%d,\"mode\":\"%s\",\"pos_near\":%lld,"
      "\"pos_far\":%lld,\"intents\":%lld,\"fills\":%lld,\"pnl_usd\":\"%s\",\"halted\":%s,"
      "\"halt_reason\":\"%s\",\"reconnects\":%d}\n",
      static_cast<long long>(std::time(nullptr)), connected ? "true" : "false", data_type, mode,
      pos_near, pos_far, intents, fills, pnl.c_str(), halted ? "true" : "false", halt, reconnects);
  std::fclose(f);
}

// Connect (DU*-gated) and subscribe both legs. Returns true on success.
bool connect_and_subscribe(usfq::broker::ib::IbPaperClient& client, const char* host,
                           std::uint16_t port, int client_id, bool realtime,
                           const std::string& symbol, const std::string& near_month,
                           const std::string& far_month, Logger& log) {
  if (client.connect(host, port, client_id) !=
      usfq::broker::ib::IbPaperClient::Status::Ok) {
    log.line("connect FAILED (is Gateway up with the API enabled?)");
    return false;
  }
  if (!client.all_accounts_paper()) {
    log.line("REFUSING: not a paper (DU*) account: %s",
             client.accounts().empty() ? "(none)" : client.accounts()[0].c_str());
    return false;
  }
  const auto mdt = realtime ? usfq::broker::ib::MarketDataType::RealTime
                             : usfq::broker::ib::MarketDataType::Delayed;
  static_cast<void>(client.set_market_data_type(mdt));
  const usfq::broker::ib::MktDataRequest near_req{1, symbol, "FUT", near_month, "CME", "USD"};
  const usfq::broker::ib::MktDataRequest far_req{2, symbol, "FUT", far_month, "CME", "USD"};
  if (!client.req_mkt_data(near_req) || !client.req_mkt_data(far_req)) {
    log.line("subscribe FAILED");
    return false;
  }
  log.line("connected + subscribed: account=%s server=%d %s %s/%s (%s requested)",
           client.accounts()[0].c_str(), client.server_version(), symbol.c_str(),
           near_month.c_str(), far_month.c_str(), realtime ? "REAL-TIME" : "DELAYED");
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  std::string host = "127.0.0.1";
  std::uint16_t port = 4002;
  int client_id = 20;
  std::string symbol = "ES", near_month = "202609", far_month = "202612";
  int seconds = 0;        // 0 = run until a signal or a kill switch
  int poll_ms = 250;
  int heartbeat_s = 10;
  bool want_realtime = false, arm = false;
  std::string fair_s = "0", entry_s = "0", exit_s = "0";
  Qty qty = 1;
  double max_loss_usd = 100.0;
  long long max_intents = 0;
  Qty max_pos = 5;
  double commission_usd = 0.0;
  std::string log_path;
  std::string status_json_path;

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
    else if (a == "--poll-ms") poll_ms = static_cast<int>(std::strtol(next("--poll-ms"), nullptr, 10));
    else if (a == "--heartbeat") heartbeat_s = static_cast<int>(std::strtol(next("--heartbeat"), nullptr, 10));
    else if (a == "--realtime") want_realtime = true;
    else if (a == "--arm") arm = true;
    else if (a == "--fair") fair_s = next("--fair");
    else if (a == "--entry") entry_s = next("--entry");
    else if (a == "--exit") exit_s = next("--exit");
    else if (a == "--qty") qty = std::strtoll(next("--qty"), nullptr, 10);
    else if (a == "--max-loss-usd") max_loss_usd = std::strtod(next("--max-loss-usd"), nullptr);
    else if (a == "--max-intents") max_intents = std::strtoll(next("--max-intents"), nullptr, 10);
    else if (a == "--max-pos") max_pos = std::strtoll(next("--max-pos"), nullptr, 10);
    else if (a == "--commission-usd") commission_usd = std::strtod(next("--commission-usd"), nullptr);
    else if (a == "--log") log_path = next("--log");
    else if (a == "--status-json") status_json_path = next("--status-json");
    else if (a == "--live") { std::fprintf(stderr, "live trading is locked in this build\n"); return 64; }
    else { std::fprintf(stderr, "usage: %s [--port P] [--symbol S] [--near YYYYMM] [--far YYYYMM] "
                        "[--seconds T] [--poll-ms M] [--heartbeat S] [--realtime] [--arm] "
                        "[--fair PTS] [--entry PTS] [--exit PTS] [--qty Q] [--max-loss-usd USD] "
                        "[--max-intents N] [--max-pos Q] [--commission-usd USD] [--log PATH] "
                        "[--status-json PATH]\n", argv[0]);
      return 64; }
  }

  const usfq::ref::ContractSpec* spec = usfq::ref::find_product(symbol);
  if (spec == nullptr) { std::fprintf(stderr, "unknown symbol %s\n", symbol.c_str()); return 64; }
  const Price tick = spec->tick_raw;
  const std::int64_t pv = spec->point_value_cents;
  const Price fair = usfq::broker::ib::ib_price_raw_from_string(fair_s, 0);
  const Price entry = usfq::broker::ib::ib_price_raw_from_string(entry_s, 0);
  const Price exit_thr = usfq::broker::ib::ib_price_raw_from_string(exit_s, 0);
  if (fair == usfq::kNullPrice || entry == usfq::kNullPrice || exit_thr == usfq::kNullPrice) {
    std::fprintf(stderr, "could not parse --fair/--entry/--exit\n"); return 64;
  }

  Logger log;
  if (!log_path.empty()) {
    log.file = std::fopen(log_path.c_str(), "a");
    if (log.file == nullptr) std::fprintf(stderr, "warning: could not open log %s\n", log_path.c_str());
  }
  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);

  // Engine strategy + risk (tested decision core).
  usfq::strategy::CalendarSpreadConfig scfg;
  scfg.near_instrument = 0; scfg.far_instrument = 1;
  scfg.fair_spread = fair; scfg.entry_threshold = entry; scfg.exit_threshold = exit_thr;
  scfg.order_qty = qty;
  usfq::exec::RiskConfig rcfg;
  for (std::size_t inst : {std::size_t{0}, std::size_t{1}})
    rcfg.instruments[inst] = usfq::exec::InstrumentRiskLimits{tick, qty, max_pos, 50};
  usfq::engine::LiveSpreadEvaluator evaluator(scfg, rcfg);

  // Self-managing session core (tested): accounting + kill switches.
  usfq::engine::SessionLimits limits;
  limits.max_daily_loss_raw = usfq::ref::raw_from_cents(
      static_cast<std::int64_t>(max_loss_usd * 100.0 + 0.5), pv);
  limits.max_intents = max_intents;
  limits.max_abs_position = max_pos;
  const Price commission_raw = usfq::ref::commission_raw_from_cents(
      *spec, static_cast<std::int64_t>(commission_usd * 100.0 + 0.5));
  usfq::engine::PaperSession session(0, 1, commission_raw, limits);

  log.line("=== usfq_ib_daemon START (PAPER, %s) ===", arm ? "ARM requested" : "DRY-RUN");
  log.line("NO EDGE (research verdict NO-TRADE): this trades continuously but does not profit; "
           "it is execution infrastructure. max_loss=%s max_intents=%lld max_pos=%lld",
           usd(limits.max_daily_loss_raw, pv).c_str(), static_cast<long long>(max_intents),
           static_cast<long long>(max_pos));

  usfq::broker::ib::IbPaperClient client;
  if (!connect_and_subscribe(client, host.c_str(), port, client_id, want_realtime,
                             symbol, near_month, far_month, log)) {
    return 65;
  }

  // Two sinks (near/far months) sharing one monotonic IB orderId space (armed path only).
  usfq::broker::ib::IbPaperOrderSink sink_near(
      client, *spec, {near_month, "CME", "USD", "FUT"}, 0);
  usfq::broker::ib::IbPaperOrderSink sink_far(
      client, *spec, {far_month, "CME", "USD", "FUT"}, 0);

  bool armed_effective = false;
  bool announced = false;
  long long last_heartbeat = now_ns();
  int reconnects = 0;
  const long long start = now_ns();
  const long long deadline = seconds > 0 ? start + static_cast<long long>(seconds) * 1'000'000'000LL : 0;

  auto next_id = [&]() -> long long {
    const long long id = std::max(sink_near.next_order_id(), sink_far.next_order_id());
    return id == 0 ? client.next_valid_id().value_or(1) : id;
  };
  auto route = [&](const usfq::exec::OrderRequest& o) -> usfq::broker::ib::IbPaperOrderSink::Result {
    usfq::broker::ib::IbPaperOrderSink& s = o.instrument_id == 0 ? sink_near : sink_far;
    s.set_next_order_id(next_id());
    return s.submit(o);
  };
  // Execution: real fill when armed, assumed (limit-priced) in dry-run. nullopt = not filled.
  auto fill_fn =
      [&](const usfq::exec::OrderRequest& o) -> std::optional<std::pair<usfq::Qty, usfq::Price>> {
    if (armed_effective) {
      const auto r = route(o);
      log.line("  routed leg instr=%u %s -> %s filled=%lld", o.instrument_id,
               o.side == usfq::Side::Bid ? "BUY" : "SELL",
               usfq::broker::ib::sink_status_name(r.status),
               static_cast<long long>(r.report.filled_qty));
      if (r.status == usfq::broker::ib::IbPaperOrderSink::Status::Filled)
        return std::make_pair(r.report.filled_qty, r.report.fill_price);
      return std::nullopt;
    }
    return usfq::engine::assumed_fill(o);
  };

  // The tested continuous-loop orchestration; the daemon supplies transport + logging.
  usfq::engine::PaperTradingLoop loop(evaluator, session, 0, 1);
  usfq::book::Bbo last_near{}, last_far{};

  // Make our tracked position equal the BROKER's truth (on startup and after every reconnect),
  // so risk checks and flatten-on-exit act on the real position, never a phantom one.
  auto reconcile_positions = [&]() {
    if (!client.req_positions()) { log.line("reconcile: reqPositions send failed"); return; }
    if (!client.wait_positions(4000)) {
      log.line("reconcile: no POSITION_END within 4s (broker connectivity?) — keeping tracked state");
      return;
    }
    const long long bn = client.broker_position(symbol, near_month);
    const long long bf = client.broker_position(symbol, far_month);
    const Price mn = last_near.two_sided() ? last_near.mid() : usfq::kNullPrice;
    const Price mf = last_far.two_sided() ? last_far.mid() : usfq::kNullPrice;
    const auto r = loop.session().reconcile(bn, bf, mn, mf);
    if (r.corrected())
      log.line("reconcile: CORRECTED to broker truth — near %lld->%lld far %lld->%lld",
               static_cast<long long>(r.prev_near), static_cast<long long>(r.broker_near),
               static_cast<long long>(r.prev_far), static_cast<long long>(r.broker_far));
    else
      log.line("reconcile: tracked positions match broker (near %lld far %lld)", bn, bf);
    static_cast<void>(client.cancel_positions());
  };
  reconcile_positions();  // startup reconciliation (fresh restart adopts any leftover inventory)

  while (!g_stop.load() && !loop.session().halted() && (deadline == 0 || now_ns() < deadline)) {
    if (client.stream_closed() || !client.connected()) {
      ++reconnects;
      log.line("connection lost — reconnecting (#%d)", reconnects);
      client.disconnect();
      ::usleep(500 * 1000);
      if (!connect_and_subscribe(client, host.c_str(), port, client_id, want_realtime,
                                 symbol, near_month, far_month, log)) {
        ::usleep(1000 * 1000);
        continue;  // keep trying until stop/deadline
      }
      reconcile_positions();  // re-sync to broker truth after a reconnect (fills may have moved)
    }
    client.drain(poll_ms);

    const usfq::broker::ib::LiveQuote* nq = client.quote(1);
    const usfq::broker::ib::LiveQuote* fq = client.quote(2);
    if (!announced && nq != nullptr && (nq->data_type != 0 || (fq && fq->data_type != 0))) {
      const int dt = nq->data_type != 0 ? nq->data_type : fq->data_type;
      armed_effective = arm && dt == 1;
      log.line("market-data type = %d (%s)%s", dt,
               dt == 1 ? "REAL-TIME" : (dt == 3 ? "DELAYED (15-min)" : "other"),
               (arm && !armed_effective) ? " — ARM REFUSED on non-real-time; running dry-run" : "");
      announced = true;
    }

    const bool ready = nq != nullptr && fq != nullptr && nq->two_sided() && fq->two_sided();
    if (ready) {
      last_near = to_bbo(*nq);
      last_far = to_bbo(*fq);
      const auto outcome = loop.on_quotes(last_near, last_far, now_ns(), fill_fn);
      const auto& d = outcome.decision;
      if (d.has_intent) {
        log.line("intent %s spread=%s -> leg1 %s %lld instr=%u @ %s | leg2 %s %lld instr=%u @ %s "
                 "[risk %s/%s]%s",
                 d.intent.is_exit ? "EXIT" : "ENTER",
                 usfq::broker::ib::format_price_raw(
                     static_cast<Price>(static_cast<__int128>(last_far.mid()) - last_near.mid()), tick).c_str(),
                 d.intent.first.side == usfq::Side::Bid ? "BUY" : "SELL",
                 static_cast<long long>(d.intent.first.qty), d.intent.first.instrument_id,
                 usfq::broker::ib::format_price_raw(d.intent.first.limit_price, tick).c_str(),
                 d.intent.second.side == usfq::Side::Bid ? "BUY" : "SELL",
                 static_cast<long long>(d.intent.second.qty), d.intent.second.instrument_id,
                 usfq::broker::ib::format_price_raw(d.intent.second.limit_price, tick).c_str(),
                 d.leg1_allowed ? "ok" : usfq::exec::risk_reject_name(d.leg1_reason),
                 d.leg2_allowed ? "ok" : usfq::exec::risk_reject_name(d.leg2_reason),
                 outcome.executed ? " -> executed" : "");
      }
    }

    if (now_ns() - last_heartbeat >= static_cast<long long>(heartbeat_s) * 1'000'000'000LL) {
      last_heartbeat = now_ns();
      const Price mn = ready ? last_near.mid() : usfq::kNullPrice;
      const Price mf = ready ? last_far.mid() : usfq::kNullPrice;
      const std::string pnl = usd(loop.session().marked_pnl(mn, mf), pv);
      log.line("heartbeat: pos near=%lld far=%lld | intents=%lld fills=%lld | pnl=%s | %s",
               static_cast<long long>(loop.session().position(0)),
               static_cast<long long>(loop.session().position(1)),
               static_cast<long long>(loop.session().intents()),
               static_cast<long long>(loop.session().fills()), pnl.c_str(),
               armed_effective ? "ARMED" : "dry-run");
      write_status_json(status_json_path, loop.session().position(0), loop.session().position(1),
                        loop.session().intents(), loop.session().fills(), pnl,
                        armed_effective ? "armed" : "dry-run", announced ? (nq ? nq->data_type : 0) : 0,
                        loop.session().halted(),
                        usfq::engine::halt_reason_name(loop.session().halt_reason()), reconnects,
                        client.connected() && !client.stream_closed());
    }
  }

  // --- Shutdown: always flatten (fail-closed), whatever ended the loop. ---
  usfq::engine::PaperSession& sess = loop.session();
  const char* why = sess.halted() ? usfq::engine::halt_reason_name(sess.halt_reason())
                                   : (g_stop.load() ? "signal" : "duration");
  log.line("stopping (%s) — flattening any open position", why);
  if (!sess.flat()) {
    for (usfq::InstrumentId inst : {usfq::InstrumentId{0}, usfq::InstrumentId{1}}) {
      const usfq::book::Bbo& mkt = inst == 0 ? last_near : last_far;
      const auto flat = usfq::engine::flatten_order(inst, sess.position(inst), mkt,
                                                    1'000'000ULL + inst, now_ns());
      if (!flat.has_value()) { log.line("  cannot flatten instr=%u (no market)", inst); continue; }
      const auto filled = fill_fn(*flat);
      if (filled.has_value()) sess.record_fill(flat->instrument_id, flat->side, filled->first, filled->second);
    }
  }
  const Price mn = last_near.two_sided() ? last_near.mid() : usfq::kNullPrice;
  const Price mf = last_far.two_sided() ? last_far.mid() : usfq::kNullPrice;
  log.line("=== STOP: flat=%s pos near=%lld far=%lld intents=%lld fills=%lld reconnects=%d net=%s (commission %s) ===",
           sess.flat() ? "yes" : "NO", static_cast<long long>(sess.position(0)),
           static_cast<long long>(sess.position(1)), static_cast<long long>(sess.intents()),
           static_cast<long long>(sess.fills()), reconnects,
           usd(sess.marked_pnl(mn, mf), pv).c_str(), usd(-sess.commission_raw(), pv).c_str());
  if (log.file != nullptr) std::fclose(log.file);
  // Exit codes let a supervisor decide whether to restart: 67 = could not flatten (attention);
  // 70 = a kill switch stopped us while flat (do NOT auto-restart — the limit was hit); 0 =
  // a normal operator/duration stop, flat (safe to restart).
  if (!sess.flat()) return 67;
  if (sess.halted()) return 70;
  return 0;
}
