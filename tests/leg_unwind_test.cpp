// SPDX-License-Identifier: MIT
#include <array>
#include <cstdio>

#include "test_support.hpp"
#include "usfq/engine/replay_engine.hpp"

namespace {

usfq::exec::RiskConfig risk_config() {
  usfq::exec::RiskConfig result;
  result.instruments[0] = {1, 10, 20, 5};
  result.instruments[1] = {1, 10, 20, 5};
  result.max_market_age_ns = 100;
  result.max_open_orders = 4;
  result.max_orders_per_second = 100;
  result.max_daily_loss = 1'000'000;
  return result;
}

usfq::md::MboEvent event(usfq::Nanos ts, usfq::InstrumentId instrument,
                         usfq::md::Action action, usfq::Side side,
                         usfq::Price price, usfq::Qty qty,
                         usfq::OrderId order_id, std::uint64_t sequence,
                         bool last) {
  return {ts, ts, price, order_id, qty, sequence, instrument, action, side,
          static_cast<std::uint8_t>(last ? usfq::md::kLast : usfq::md::kNone),
          0};
}

template <typename Engine>
bool load_books(Engine& engine, usfq::Qty near_bid_qty,
                usfq::Qty near_ask_qty, usfq::Qty far_bid_qty,
                usfq::Qty far_ask_qty) {
  const std::array<usfq::md::MboEvent, 6> events{{
      event(1, 0, usfq::md::Action::Clear, usfq::Side::Bid, 0, 0, 0, 1,
            false),
      event(2, 0, usfq::md::Action::Add, usfq::Side::Bid, 100, near_bid_qty,
            101, 2, false),
      event(3, 0, usfq::md::Action::Add, usfq::Side::Ask, 102, near_ask_qty,
            102, 3, true),
      event(4, 1, usfq::md::Action::Clear, usfq::Side::Bid, 0, 0, 0, 1,
            false),
      event(5, 1, usfq::md::Action::Add, usfq::Side::Bid, 120, far_bid_qty,
            201, 2, false),
      event(6, 1, usfq::md::Action::Add, usfq::Side::Ask, 122, far_ask_qty,
            202, 3, true),
  }};
  for (std::size_t i = 0; i + 1 < events.size(); ++i) {
    if (!engine.on_event(events[i])) return false;
  }
  return engine.on_event(events.back());
}

}  // namespace

int main() {
  using Engine = usfq::engine::ReplayEngine<32, 16, 16>;
  using usfq::engine::EngineFault;
  using usfq::test::check;
  std::printf("paired-leg emergency unwind tests\n");

  const usfq::strategy::CalendarSpreadConfig strategy{
      0, 1, 0, 10, 2, 2};

  Engine first_leg_partial(strategy, risk_config());
  check(!load_books(first_leg_partial, 10, 1, 10, 10),
        "first-leg partial fill stops replay");
  check(first_leg_partial.fault() ==
            EngineFault::LegExecutionFailureRecovered,
        "first-leg exposure is flattened before recovered hard fault");
  check(first_leg_partial.risk().position(0) == 0 &&
            first_leg_partial.risk().position(1) == 0,
        "first-leg recovery leaves no position");
  check(first_leg_partial.stats().leg_failures == 1 &&
            first_leg_partial.stats().unwind_attempts == 1 &&
            first_leg_partial.stats().unwind_fills == 1 &&
            first_leg_partial.stats().unwind_failures == 0,
        "first-leg recovery telemetry is exact");
  check(first_leg_partial.risk().killed() && !first_leg_partial.healthy(),
        "successful emergency flatten never resumes strategy");

  Engine second_leg_partial(strategy, risk_config());
  check(!load_books(second_leg_partial, 10, 10, 1, 10),
        "second-leg partial fill stops replay");
  check(second_leg_partial.fault() ==
            EngineFault::LegExecutionFailureRecovered,
        "both filled exposures are unwound after second-leg partial");
  check(second_leg_partial.risk().position(0) == 0 &&
            second_leg_partial.risk().position(1) == 0,
        "two-instrument emergency unwind is flat");
  check(second_leg_partial.stats().unwind_attempts == 2 &&
            second_leg_partial.stats().unwind_fills == 2 &&
            second_leg_partial.stats().unwind_failures == 0,
        "both second-leg failure exposures are accounted for");
  check(second_leg_partial.oms().report_count() == 4,
        "original fills and both unwind reports are retained");

  Engine insufficient_unwind_liquidity(strategy, risk_config());
  check(!load_books(insufficient_unwind_liquidity, 1, 10, 1, 10),
        "insufficient unwind liquidity stops replay");
  check(insufficient_unwind_liquidity.fault() ==
            EngineFault::LegExecutionFailure,
        "incomplete flatten remains an unrecovered leg fault");
  check(insufficient_unwind_liquidity.risk().position(0) == 1 &&
            insufficient_unwind_liquidity.risk().position(1) == 0,
        "residual position is explicit and never hidden");
  check(insufficient_unwind_liquidity.stats().unwind_attempts == 2 &&
            insufficient_unwind_liquidity.stats().unwind_fills == 1 &&
            insufficient_unwind_liquidity.stats().unwind_failures == 1,
        "failed unwind is separately observable");
  check(insufficient_unwind_liquidity.risk().killed(),
        "residual exposure keeps hard kill latched");

  return usfq::test::finish();
}
