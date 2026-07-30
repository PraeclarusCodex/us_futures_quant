// SPDX-License-Identifier: MIT
#include <cstdio>

#include "test_support.hpp"
#include "usfq/strategy/long_setup.hpp"

namespace {

usfq::research::TechnicalSnapshot bullish() {
  usfq::research::TechnicalSnapshot result;
  result.bars = 300;
  result.close = 110;
  result.sma21 = 108;
  result.sma50 = 105;
  result.sma100 = 100;
  result.sma200 = 95;
  result.ema20_hoffman = 109;
  result.ema21 = 108;
  result.atr14 = 10;
  result.macd = 3;
  result.macd_signal = 1;
  result.macd_histogram = 2;
  result.macd_histogram_change = 1;
  result.prior_support = 104;
  result.prior_resistance = 120;
  result.rsi14_bps = 5'500;
  result.hoffman_slope_atr_bps = 1'000;
  result.volume_ratio_bps = 10'000;
  result.ready = true;
  return result;
}

usfq::research::MicrostructureSnapshot positive_micro() {
  usfq::research::MicrostructureSnapshot result;
  result.profile.ready = true;
  result.profile.healthy = true;
  result.profile.point_of_control = 108;
  result.profile.nearest_support = 108;
  result.profile.nearest_resistance = 115;
  result.mid = 110;
  result.spread = 1;
  result.spread_ticks = 1;
  result.book_imbalance_bps = 5'500;
  result.ofi_depth_bps = 1'000;
  result.aggressive_buy_ratio_bps = 5'600;
  result.ready = true;
  result.healthy = true;
  return result;
}

}  // namespace

int main() {
  using usfq::test::check;
  std::printf("long setup strategy tests\n");

  const usfq::strategy::LongSetupConfig config{.tick_size = 1};
  const usfq::strategy::LongSetupStrategy strategy(config);
  check(strategy.valid(), "default long strategy configuration is valid");

  auto technical = bullish();
  auto micro = positive_micro();
  const auto pullback = strategy.evaluate_entry(technical, micro, 0);
  check(pullback.action == usfq::strategy::LongAction::Enter &&
            pullback.setup ==
                usfq::strategy::LongSetupKind::TrendPullback,
        "bullish context plus location and order flow enters trend pullback");
  check(pullback.protective_stop == 106 &&
            pullback.reference_support == 108,
        "protective stop is below the nearest structural support");
  check(pullback.context_confirmations >= 4 &&
            pullback.execution_confirmations == 3,
        "context and execution evidence remain separately visible");

  micro.ofi_depth_bps = -1'000;
  micro.book_imbalance_bps = 4'000;
  micro.aggressive_buy_ratio_bps = 4'000;
  const auto no_execution = strategy.evaluate_entry(technical, micro, 0);
  check(no_execution.action == usfq::strategy::LongAction::NoTrade &&
            (no_execution.blockers &
             usfq::strategy::kExecutionFailed) != 0,
        "technical indicators cannot override adverse execution flow");

  micro = positive_micro();
  micro.spread_ticks = 2;
  const auto wide = strategy.evaluate_entry(technical, micro, 0);
  check(wide.action == usfq::strategy::LongAction::NoTrade &&
            (wide.blockers & usfq::strategy::kSpreadTooWide) != 0,
        "wide spread blocks a long entry");

  micro = positive_micro();
  micro.ofi_depth_bps = 2'000;
  micro.profile.nearest_resistance = 130;
  technical = bullish();
  technical.close = 122;
  technical.ema20_hoffman = 118;
  technical.sma21 = 116;
  technical.prior_resistance = 120;
  technical.volume_ratio_bps = 15'000;
  technical.rsi14_bps = 6'000;
  const auto breakout = strategy.evaluate_entry(technical, micro, 0);
  check(breakout.action == usfq::strategy::LongAction::Enter &&
            breakout.setup ==
                usfq::strategy::LongSetupKind::BreakoutAcceptance,
        "volume-backed resistance break enters breakout acceptance");

  technical = bullish();
  technical.close = 107;
  technical.ema20_hoffman = 108;
  technical.macd_histogram = -1;
  technical.macd_histogram_change = 2;
  technical.rsi14_bps = 4'500;
  micro = positive_micro();
  micro.profile.nearest_support = 106;
  micro.profile.point_of_control = 106;
  const auto reversal = strategy.evaluate_entry(technical, micro, 0);
  check(reversal.action == usfq::strategy::LongAction::Enter &&
            reversal.setup ==
                usfq::strategy::LongSetupKind::SupportReversal,
        "bullish regime plus support and momentum turn enters reversal");

  const auto existing_position =
      strategy.evaluate_entry(bullish(), positive_micro(), 1);
  check(existing_position.action == usfq::strategy::LongAction::NoTrade &&
            (existing_position.blockers &
             usfq::strategy::kPositionAlreadyOpen) != 0,
        "entry layer cannot pyramid implicitly");

  technical = bullish();
  technical.close = 90;
  technical.ema20_hoffman = 105;
  const auto exit =
      strategy.evaluate_exit(technical, positive_micro(), 1);
  check(exit.action == usfq::strategy::LongAction::Exit &&
            (exit.evidence & usfq::strategy::kStructuralExit) != 0,
        "broken EMA/support structure exits an existing long");

  usfq::strategy::LongSetupConfig invalid_config;
  invalid_config.tick_size = 0;
  const usfq::strategy::LongSetupStrategy invalid(invalid_config);
  check(!invalid.valid() &&
            (invalid.evaluate_entry(bullish(), positive_micro(), 0).blockers &
             usfq::strategy::kInvalidConfiguration) != 0,
        "invalid calibration fails closed");

  return usfq::test::finish();
}
