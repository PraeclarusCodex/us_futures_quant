// SPDX-License-Identifier: MIT
#include <cstdio>
#include <filesystem>

#include "test_support.hpp"
#include "usfq/engine/replay_engine.hpp"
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
  check(engine.oms().report_count() == 4, "four execution reports emitted");
  check(engine.risk().position(0) == 0 && engine.risk().position(1) == 0,
        "spread closes delta-neutral");
  check(engine.marked_pnl() == -400'000'000LL, "end-to-end PnL known answer");
  check(engine.event_latency().total_count() == 12, "every event has latency telemetry");
  check(engine.last_apply_result() == usfq::book::ApplyResult::Ignored,
        "last successful non-book event remains observable");

  return usfq::test::finish();
}
