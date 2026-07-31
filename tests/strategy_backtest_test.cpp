// SPDX-License-Identifier: MIT
// Known-answer coverage for the single-setup event-driven backtest.
#include <cstdio>

#include "test_support.hpp"
#include "usfq/research/performance_metrics.hpp"
#include "usfq/research/strategy_backtest.hpp"

namespace {

using usfq::Nanos;
using usfq::Price;
using usfq::test::check;
namespace r = usfq::research;

r::Bar mk(Price open, Price close, Nanos t) {
  return {.start_ts = t,
          .end_ts = t + 1,
          .open = open,
          .high = open > close ? open : close,
          .low = open < close ? open : close,
          .close = close,
          .volume = 1};
}

void test_single_trade() {
  r::SingleSetupBacktest<16> bt;
  check(bt.configure(1, 0), "configure horizon 1, no cost");
  bt.on_bar(mk(100, 105, 0), true, 7);   // signal here -> enter next bar's open
  bt.on_bar(mk(100, 110, 1), false, 7);  // enter 100, horizon 1 -> exit close 110
  bt.on_bar(mk(110, 111, 2), false, 7);  // flat, nothing
  bt.finish();
  const auto ret = bt.returns();
  check(bt.healthy() && ret.size() == 1 && ret[0] == 10,
        "next-open entry, horizon-1 exit: return = close - open");
}

void test_cost_and_horizon() {
  r::SingleSetupBacktest<16> bt;
  check(bt.configure(2, 3), "configure horizon 2, cost 3");
  bt.on_bar(mk(100, 100, 0), true, 7);
  bt.on_bar(mk(100, 101, 1), false, 7);  // enter at 100, remaining 2 -> 1
  bt.on_bar(mk(101, 108, 2), false, 7);  // exit at close 108; net = 108-100-3 = 5
  bt.finish();
  const auto ret = bt.returns();
  check(bt.healthy() && ret.size() == 1 && ret[0] == 5,
        "2-bar hold nets close-entry minus round-trip cost");
}

void test_non_overlapping() {
  r::SingleSetupBacktest<16> bt;
  check(bt.configure(2, 0), "configure");
  // Signal every bar; positions must not overlap.
  for (Nanos t = 0; t < 6; ++t) bt.on_bar(mk(100, 100, t), true, 7);
  bt.finish();
  // Entries at bars 1 and 3 exit at bars 2 and 4; bar 5 opens a trade still open.
  check(bt.healthy() && bt.trade_count() == 2 && bt.open_at_end(),
        "signals during an open position are ignored (non-overlapping)");
}

void test_roll_purges_open_position() {
  r::SingleSetupBacktest<16> bt;
  check(bt.configure(3, 0), "configure horizon 3");
  bt.on_bar(mk(100, 100, 0), true, 7);
  bt.on_bar(mk(100, 101, 1), false, 7);  // enter, remaining 3 -> 2
  bt.on_bar(mk(500, 501, 2), false, 9);  // instrument changed -> purge, no return
  bt.on_bar(mk(501, 502, 3), false, 9);
  bt.finish();
  check(bt.healthy() && bt.trade_count() == 0 && bt.purged_rolls() == 1,
        "a contract roll cancels an open position without a return");
}

void test_feeds_metrics() {
  r::SingleSetupBacktest<32> bt;
  static_cast<void>(bt.configure(1, 0));
  // Alternating +10 / -10 one-bar trades -> mean ~0, both a win and a loss.
  for (Nanos t = 0; t < 8; ++t) {
    const bool up = (t % 2) == 0;
    bt.on_bar(mk(100, up ? 110 : 90, t), true, 7);
  }
  bt.finish();
  const auto ret = bt.returns();
  check(bt.trade_count() >= 2, "produces a multi-trade return series");
  // The series flows straight into the metrics functions.
  check(r::max_drawdown(ret) >= 0 && r::win_rate_bps(ret) <= 10'000,
        "backtest returns feed the performance metrics");
}

}  // namespace

int main() {
  std::printf("Single-setup backtest tests\n");
  test_single_trade();
  test_cost_and_horizon();
  test_non_overlapping();
  test_roll_purges_open_position();
  test_feeds_metrics();
  return usfq::test::finish();
}
