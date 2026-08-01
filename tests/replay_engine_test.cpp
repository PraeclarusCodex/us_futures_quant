// SPDX-License-Identifier: MIT
#include <array>
#include <cstdio>
#include <filesystem>

#include "test_support.hpp"
#include "usfq/engine/replay_engine.hpp"
#include "usfq/md/array_replay_feed.hpp"
#include "usfq/md/csv_replay_feed.hpp"

namespace {

usfq::exec::RiskConfig risk_config() {
  usfq::exec::RiskConfig result;
  result.instruments[0] = {25'000'000, 10, 20, 2};
  result.instruments[1] = {25'000'000, 10, 20, 2};
  result.max_market_age_ns = 1'000'000'000;
  result.max_open_orders = 4;
  result.max_orders_per_second = 100;
  result.max_daily_loss = 10'000'000'000;
  return result;
}

usfq::md::MboEvent ev(usfq::md::Action action, usfq::Side side, usfq::Price price,
                      usfq::OrderId order_id, usfq::Qty qty, std::uint64_t seq,
                      usfq::InstrumentId instrument, std::uint8_t flags) {
  usfq::md::MboEvent event{};
  event.ts_event = static_cast<usfq::Nanos>(seq);
  event.ts_recv = static_cast<usfq::Nanos>(seq);
  event.price = price;
  event.order_id = order_id;
  event.qty = qty;
  event.sequence = seq;
  event.instrument_id = instrument;
  event.action = action;
  event.side = side;
  event.flags = flags;
  return event;
}

using Engine = usfq::engine::ReplayEngine<64, 32, 16>;
const usfq::strategy::CalendarSpreadConfig kStrategy{
    0, 1, 10'000'000'000LL, 20'000'000LL, 5'000'000LL, 1};

void test_engine_faults_and_recovery() {
  using usfq::test::check;
  using usfq::md::Action;
  using usfq::Side;
  constexpr std::uint8_t kLast = usfq::md::kLast;
  constexpr std::uint8_t kSnap = usfq::md::kSnapshot;
  constexpr std::uint8_t kBad = usfq::md::kMaybeBadBook;

  // A F_MAYBE_BAD_BOOK gap on a live book must fault and latch the kill switch;
  // the engine never trades through a poisoned book.
  const std::array<usfq::md::MboEvent, 3> gap_events{{
      ev(Action::Add, Side::Bid, 100, 1, 5, 1, 0, kLast),
      ev(Action::Add, Side::Ask, 102, 2, 5, 2, 0, kLast),
      ev(Action::Add, Side::Bid, 101, 3, 1, 5, 0,
         static_cast<std::uint8_t>(kBad | kLast)),
  }};
  Engine gap_engine(kStrategy, risk_config());
  usfq::md::ArrayReplayFeed gap_feed(gap_events);
  const auto gap_result = gap_feed.run(gap_engine);
  check(gap_result.status == usfq::md::FeedStatus::StoppedBySink &&
            gap_result.records == 2,
        "bad-book gap stops replay after the two clean events");
  check(gap_engine.fault() == usfq::engine::EngineFault::BookRejected &&
            !gap_engine.healthy() && gap_engine.risk().killed(),
        "bad-book gap faults BookRejected and latches the kill");

  // An out-of-range instrument id faults InvalidInstrument before any book touch.
  const std::array<usfq::md::MboEvent, 1> bad_instrument{{
      ev(Action::Add, Side::Bid, 100, 1, 5, 1, 2, kLast),
  }};
  Engine instrument_engine(kStrategy, risk_config());
  usfq::md::ArrayReplayFeed instrument_feed(bad_instrument);
  const auto instrument_result = instrument_feed.run(instrument_engine);
  check(instrument_result.status == usfq::md::FeedStatus::StoppedBySink &&
            instrument_engine.fault() ==
                usfq::engine::EngineFault::InvalidInstrument &&
            !instrument_engine.healthy(),
        "an out-of-range instrument id faults InvalidInstrument");

  // Recovery per the runbook: a fresh engine rebuilds from a snapshot (Clear +
  // snapshot adds ending with F_LAST) and becomes healthy with a ready book.
  const std::array<usfq::md::MboEvent, 3> snapshot{{
      ev(Action::Clear, Side::None, usfq::kNullPrice, 0, 0, 0, 0, kSnap),
      ev(Action::Add, Side::Bid, 100, 1, 5, 10, 0, kSnap),
      ev(Action::Add, Side::Ask, 102, 2, 5, 11, 0,
         static_cast<std::uint8_t>(kSnap | kLast)),
  }};
  Engine recovered(kStrategy, risk_config());
  usfq::md::ArrayReplayFeed snapshot_feed(snapshot);
  const auto recovery_result = snapshot_feed.run(recovered);
  check(recovery_result.status == usfq::md::FeedStatus::Completed &&
            recovered.healthy() &&
            recovered.fault() == usfq::engine::EngineFault::None,
        "a fresh engine recovers healthily from a snapshot rebuild");
  check(recovered.book_at(0).ready() && !recovered.book_at(1).ready(),
        "the rebuilt near book is ready; the untouched far book is not");
}

}  // namespace

int main(int argc, char** argv) {
  using usfq::test::check;
  std::printf("end-to-end replay engine test\n");
  if (argc < 2) {
    check(false, "sample CSV path supplied by CTest");
    return usfq::test::finish();
  }

  const usfq::strategy::CalendarSpreadConfig strategy{
      0, 1, 10'000'000'000LL, 20'000'000LL, 5'000'000LL, 1};
  usfq::engine::ReplayEngine<64, 32, 16> engine(strategy, risk_config());
  usfq::md::CsvReplayFeed feed(std::filesystem::path{argv[1]});
  const auto result = feed.run(engine);

  check(result.status == usfq::md::FeedStatus::Completed, "replay completes");
  check(result.records == 12, "all normalized MBO records processed");
  check(engine.healthy(), "engine remains healthy");
  check(engine.stats().signals == 2, "one entry and one exit signal");
  check(engine.stats().completed_pairs == 2, "both paired IOC actions complete");
  check(engine.stats().completed_round_trips == 1,
        "entry plus exit form one completed round trip");
  check(engine.oms().report_count() == 4, "four execution reports emitted");
  check(engine.risk().position(0) == 0 && engine.risk().position(1) == 0,
        "spread closes delta-neutral");
  check(engine.marked_pnl() == -400'000'000LL, "end-to-end PnL known answer");
  check(engine.event_latency().total_count() == 12, "every event has latency telemetry");
  check(engine.last_apply_result() == usfq::book::ApplyResult::Ignored,
        "last successful non-book event remains observable");

  // Cost model: $2.50/contract commission (50,000,000 raw) and one tick of slippage
  // (25,000,000 raw) over the sample's four one-contract fills each subtract 4x their
  // rate from marked P&L and leave the gross unchanged.
  // Net = gross(-400,000,000) - commission(200,000,000) - slippage(100,000,000).
  usfq::exec::RiskConfig costed = risk_config();
  costed.commission_per_contract = 50'000'000;
  costed.slippage_per_contract = 25'000'000;
  Engine cost_engine(kStrategy, costed);
  usfq::md::CsvReplayFeed cost_feed(std::filesystem::path{argv[1]});
  const auto cost_result = cost_feed.run(cost_engine);
  check(cost_result.status == usfq::md::FeedStatus::Completed &&
            cost_engine.oms().report_count() == 4,
        "costed replay completes with four fills");
  check(cost_engine.commission_raw() == 4 * 50'000'000LL &&
            cost_engine.slippage_raw() == 4 * 25'000'000LL,
        "commission and slippage each = fills x per-contract rate");
  check(cost_engine.marked_pnl() == -700'000'000LL &&
            cost_engine.marked_pnl() + cost_engine.commission_raw() +
                    cost_engine.slippage_raw() ==
                -400'000'000LL,
        "net marked P&L = gross - commission - slippage; gross unchanged");
  check(cost_engine.equity_curve().size() ==
            cost_engine.stats().completed_round_trips &&
            cost_engine.equity_curve().size() == 1,
        "equity curve records one marked point per completed round trip");

  // Feed->order latency: a decided order arrives at decision_ts + latency and fills
  // against the book as of that arrival. A latency larger than the whole replay window
  // means every decided order arrives after the final event, so signals still fire but
  // nothing ever executes — the book stays flat, with no fills and no fault. This
  // proves the deferred-submit path is wired and that latency can only remove fills a
  // synchronous run would have taken, never add them.
  usfq::exec::RiskConfig delayed = risk_config();
  delayed.feed_to_order_latency_ns = 1'000'000'000'000'000'000LL;  // 1e18 ns >> window
  Engine delayed_engine(kStrategy, delayed);
  usfq::md::CsvReplayFeed delayed_feed(std::filesystem::path{argv[1]});
  const auto delayed_result = delayed_feed.run(delayed_engine);
  check(delayed_result.status == usfq::md::FeedStatus::Completed &&
            delayed_engine.healthy() &&
            delayed_engine.fault() == usfq::engine::EngineFault::None,
        "a huge-latency replay completes healthy");
  check(delayed_engine.stats().signals >= 1 &&
            delayed_engine.stats().completed_pairs == 0 &&
            delayed_engine.oms().report_count() == 0,
        "signals fire but no order arrives within the window, so none execute");
  check(delayed_engine.risk().position(0) == 0 &&
            delayed_engine.risk().position(1) == 0 &&
            delayed_engine.marked_pnl() == 0,
        "no fills leaves the book flat with zero marked P&L");

  test_engine_faults_and_recovery();

  return usfq::test::finish();
}
