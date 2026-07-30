// SPDX-License-Identifier: MIT
// Explainable long-only research signals. This layer never creates raw orders.
#pragma once

#include <cstdint>
#include <limits>

#include "usfq/research/microstructure.hpp"
#include "usfq/research/technical_context.hpp"

namespace usfq::strategy {

enum class LongAction : std::uint8_t { NoTrade = 0, Enter, Exit };

enum class LongSetupKind : std::uint8_t {
  None = 0,
  TrendPullback,
  BreakoutAcceptance,
  SupportReversal,
};

enum LongEvidence : std::uint64_t {
  kAboveSma200 = 1ULL << 0U,
  kFastMaStack = 1ULL << 1U,
  kFullMaStack = 1ULL << 2U,
  kAboveHoffmanEma = 1ULL << 3U,
  kHoffmanSlopePositive = 1ULL << 4U,
  kRsiAccepted = 1ULL << 5U,
  kMacdAccepted = 1ULL << 6U,
  kNearHoffmanEma = 1ULL << 7U,
  kNearVolumeSupport = 1ULL << 8U,
  kNearRollingSupport = 1ULL << 9U,
  kBreakoutConfirmed = 1ULL << 10U,
  kVolumeExpansion = 1ULL << 11U,
  kOfiPositive = 1ULL << 12U,
  kBidDepthDominant = 1ULL << 13U,
  kAggressiveBuyingDominant = 1ULL << 14U,
  kStrongExecution = 1ULL << 15U,
  kStructuralExit = 1ULL << 16U,
  kMomentumExit = 1ULL << 17U,
  kMicrostructureExit = 1ULL << 18U,
};

enum LongBlocker : std::uint32_t {
  kInvalidConfiguration = 1U << 0U,
  kTechnicalNotReady = 1U << 1U,
  kMicrostructureNotReady = 1U << 2U,
  kPositionAlreadyOpen = 1U << 3U,
  kNoLongPosition = 1U << 4U,
  kSpreadTooWide = 1U << 5U,
  kContextFailed = 1U << 6U,
  kExecutionFailed = 1U << 7U,
  kLocationFailed = 1U << 8U,
  kMomentumFailed = 1U << 9U,
  kNoSetupMatched = 1U << 10U,
};

struct LongSetupConfig {
  Price tick_size{};
  std::uint32_t max_spread_ticks{1};
  std::uint32_t support_distance_ticks{8};
  std::uint32_t breakout_buffer_ticks{1};
  std::uint32_t stop_buffer_ticks{2};
  std::int32_t min_hoffman_slope_atr_bps{500};
  std::int32_t min_ofi_depth_bps{500};
  std::int32_t strong_ofi_depth_bps{1'500};
  std::int32_t min_book_imbalance_bps{5'200};
  std::int32_t strong_book_imbalance_bps{6'000};
  std::int32_t min_aggressive_buy_ratio_bps{5'200};
  std::int32_t strong_aggressive_buy_ratio_bps{6'000};
  std::int32_t adverse_book_imbalance_bps{4'500};
  std::int32_t adverse_aggressive_buy_ratio_bps{4'500};
  std::int32_t trend_rsi_min_bps{4'800};
  std::int32_t trend_rsi_max_bps{6'800};
  std::int32_t breakout_rsi_min_bps{5'200};
  std::int32_t breakout_rsi_max_bps{7'500};
  std::int32_t reversal_rsi_min_bps{3'500};
  std::int32_t reversal_rsi_max_bps{5'500};
  std::int32_t min_breakout_volume_ratio_bps{12'000};
  std::int32_t max_ema_distance_atr_bps{7'500};
  std::int32_t pullback_below_ema_atr_bps{2'500};
  std::int32_t protective_stop_atr_bps{15'000};
  std::int32_t exit_below_ema_atr_bps{5'000};
  std::uint8_t min_context_confirmations{4};
  std::uint8_t min_execution_confirmations{2};
};

struct LongSignal {
  LongAction action{LongAction::NoTrade};
  LongSetupKind setup{LongSetupKind::None};
  Price protective_stop{kNullPrice};
  Price reference_support{kNullPrice};
  Price reference_resistance{kNullPrice};
  std::uint64_t evidence{};
  std::uint32_t blockers{};
  std::uint8_t context_confirmations{};
  std::uint8_t execution_confirmations{};
};

class LongSetupStrategy {
 public:
  explicit LongSetupStrategy(LongSetupConfig config) noexcept
      : config_(config), valid_(validate(config)) {}

  [[nodiscard]] LongSignal evaluate_entry(
      const research::TechnicalSnapshot& technical,
      const research::MicrostructureSnapshot& microstructure,
      Qty current_position) const noexcept {
    LongSignal signal;
    if (!valid_) signal.blockers |= kInvalidConfiguration;
    if (!technical.ready) signal.blockers |= kTechnicalNotReady;
    if (!microstructure.ready || !microstructure.healthy) {
      signal.blockers |= kMicrostructureNotReady;
    }
    if (current_position != 0) signal.blockers |= kPositionAlreadyOpen;
    if (microstructure.spread_ticks > config_.max_spread_ticks) {
      signal.blockers |= kSpreadTooWide;
    }
    if (signal.blockers != 0) return signal;

    signal.context_confirmations =
        context_evidence(technical, signal.evidence);
    signal.execution_confirmations =
        execution_evidence(microstructure, signal.evidence);
    if (signal.context_confirmations < config_.min_context_confirmations) {
      signal.blockers |= kContextFailed;
    }
    if (signal.execution_confirmations <
        config_.min_execution_confirmations) {
      signal.blockers |= kExecutionFailed;
    }
    if (signal.blockers != 0) return signal;

    signal.reference_support =
        nearest_support(technical, microstructure, technical.close);
    signal.reference_resistance =
        nearest_resistance(technical, microstructure, technical.close);

    if (breakout_setup(technical, microstructure, signal)) {
      signal.action = LongAction::Enter;
      signal.setup = LongSetupKind::BreakoutAcceptance;
    } else if (trend_pullback_setup(technical, signal)) {
      signal.action = LongAction::Enter;
      signal.setup = LongSetupKind::TrendPullback;
    } else if (support_reversal_setup(technical, signal)) {
      signal.action = LongAction::Enter;
      signal.setup = LongSetupKind::SupportReversal;
    } else {
      signal.blockers |= kNoSetupMatched;
      return signal;
    }

    signal.protective_stop =
        protective_stop(technical, signal.reference_support);
    if (signal.protective_stop == kNullPrice ||
        signal.protective_stop >= technical.close) {
      signal.action = LongAction::NoTrade;
      signal.setup = LongSetupKind::None;
      signal.blockers |= kLocationFailed;
    }
    return signal;
  }

  [[nodiscard]] LongSignal evaluate_exit(
      const research::TechnicalSnapshot& technical,
      const research::MicrostructureSnapshot& microstructure,
      Qty current_position) const noexcept {
    LongSignal signal;
    if (!valid_) signal.blockers |= kInvalidConfiguration;
    if (!technical.ready) signal.blockers |= kTechnicalNotReady;
    if (!microstructure.ready || !microstructure.healthy) {
      signal.blockers |= kMicrostructureNotReady;
    }
    if (current_position <= 0) signal.blockers |= kNoLongPosition;
    if (signal.blockers != 0) return signal;

    signal.reference_support =
        nearest_support(technical, microstructure, technical.close);
    signal.reference_resistance =
        nearest_resistance(technical, microstructure, technical.close);
    const bool structural =
        structural_exit(technical, signal.reference_support) ||
        broken_support(technical.close, technical.prior_support) ||
        broken_support(technical.close,
                       microstructure.profile.point_of_control);
    const bool momentum = technical.macd_histogram < 0 &&
                          technical.rsi14_bps < config_.trend_rsi_min_bps;
    const bool micro_adverse =
        microstructure.ofi_depth_bps <= -config_.min_ofi_depth_bps &&
        microstructure.book_imbalance_bps <=
            config_.adverse_book_imbalance_bps &&
        microstructure.aggressive_buy_ratio_bps <=
            config_.adverse_aggressive_buy_ratio_bps;
    if (structural) signal.evidence |= kStructuralExit;
    if (momentum) signal.evidence |= kMomentumExit;
    if (micro_adverse) signal.evidence |= kMicrostructureExit;
    if (structural || (momentum && micro_adverse)) {
      signal.action = LongAction::Exit;
    } else {
      signal.blockers |= kNoSetupMatched;
    }
    return signal;
  }

  [[nodiscard]] constexpr bool valid() const noexcept { return valid_; }

 private:
  [[nodiscard]] static constexpr bool validate(
      const LongSetupConfig& config) noexcept {
    return config.tick_size > 0 && config.max_spread_ticks > 0 &&
           config.support_distance_ticks > 0 &&
           config.breakout_buffer_ticks > 0 &&
           config.stop_buffer_ticks > 0 &&
           config.min_hoffman_slope_atr_bps >= 0 &&
           config.min_ofi_depth_bps >= 0 &&
           config.strong_ofi_depth_bps >= config.min_ofi_depth_bps &&
           config.min_book_imbalance_bps >= 5'000 &&
           config.strong_book_imbalance_bps >=
               config.min_book_imbalance_bps &&
           config.min_aggressive_buy_ratio_bps >= 5'000 &&
           config.strong_aggressive_buy_ratio_bps >=
               config.min_aggressive_buy_ratio_bps &&
           config.trend_rsi_min_bps >= 0 &&
           config.trend_rsi_min_bps < config.trend_rsi_max_bps &&
           config.breakout_rsi_min_bps <
               config.breakout_rsi_max_bps &&
           config.reversal_rsi_min_bps <
               config.reversal_rsi_max_bps &&
           config.max_ema_distance_atr_bps > 0 &&
           config.pullback_below_ema_atr_bps >= 0 &&
           config.protective_stop_atr_bps > 0 &&
           config.exit_below_ema_atr_bps >= 0 &&
           config.min_context_confirmations > 0 &&
           config.min_context_confirmations <= 5 &&
           config.min_execution_confirmations > 0 &&
           config.min_execution_confirmations <= 3;
  }

  [[nodiscard]] std::uint8_t context_evidence(
      const research::TechnicalSnapshot& technical,
      std::uint64_t& evidence) const noexcept {
    std::uint8_t count = 0;
    if (technical.close > technical.sma200) {
      evidence |= kAboveSma200;
      ++count;
    }
    if (technical.sma21 > technical.sma50) {
      evidence |= kFastMaStack;
      ++count;
    }
    if (technical.sma21 > technical.sma50 &&
        technical.sma50 > technical.sma100 &&
        technical.sma100 > technical.sma200) {
      evidence |= kFullMaStack;
      ++count;
    }
    if (technical.close >= technical.ema20_hoffman) {
      evidence |= kAboveHoffmanEma;
      ++count;
    }
    if (technical.hoffman_slope_atr_bps >=
        config_.min_hoffman_slope_atr_bps) {
      evidence |= kHoffmanSlopePositive;
      ++count;
    }
    return count;
  }

  [[nodiscard]] std::uint8_t execution_evidence(
      const research::MicrostructureSnapshot& microstructure,
      std::uint64_t& evidence) const noexcept {
    std::uint8_t count = 0;
    if (microstructure.ofi_depth_bps >= config_.min_ofi_depth_bps) {
      evidence |= kOfiPositive;
      ++count;
    }
    if (microstructure.book_imbalance_bps >=
        config_.min_book_imbalance_bps) {
      evidence |= kBidDepthDominant;
      ++count;
    }
    if (microstructure.aggressive_buy_ratio_bps >=
        config_.min_aggressive_buy_ratio_bps) {
      evidence |= kAggressiveBuyingDominant;
      ++count;
    }
    if (microstructure.ofi_depth_bps >= config_.strong_ofi_depth_bps ||
        microstructure.book_imbalance_bps >=
            config_.strong_book_imbalance_bps ||
        microstructure.aggressive_buy_ratio_bps >=
            config_.strong_aggressive_buy_ratio_bps) {
      evidence |= kStrongExecution;
    }
    return count;
  }

  [[nodiscard]] bool trend_pullback_setup(
      const research::TechnicalSnapshot& technical,
      LongSignal& signal) const noexcept {
    const bool rsi = technical.rsi14_bps >= config_.trend_rsi_min_bps &&
                     technical.rsi14_bps <= config_.trend_rsi_max_bps;
    const bool macd = technical.macd_histogram >= 0 ||
                      technical.macd_histogram_change > 0;
    const bool near_ema = within_ema_pullback(technical);
    const bool near_volume =
        support_near(technical.close, signal.reference_support);
    if (rsi) signal.evidence |= kRsiAccepted;
    if (macd) signal.evidence |= kMacdAccepted;
    if (near_ema) signal.evidence |= kNearHoffmanEma;
    if (near_volume) signal.evidence |= kNearVolumeSupport;
    return rsi && macd && (near_ema || near_volume);
  }

  [[nodiscard]] bool breakout_setup(
      const research::TechnicalSnapshot& technical,
      const research::MicrostructureSnapshot& microstructure,
      LongSignal& signal) const noexcept {
    if (technical.prior_resistance == kNullPrice) return false;
    const __int128 breakout_level =
        static_cast<__int128>(technical.prior_resistance) +
        static_cast<__int128>(config_.breakout_buffer_ticks) *
            config_.tick_size;
    const bool breakout =
        static_cast<__int128>(technical.close) >= breakout_level;
    const bool volume =
        technical.volume_ratio_bps >=
        config_.min_breakout_volume_ratio_bps;
    const bool rsi =
        technical.rsi14_bps >= config_.breakout_rsi_min_bps &&
        technical.rsi14_bps <= config_.breakout_rsi_max_bps;
    const bool macd = technical.macd_histogram > 0;
    const bool strong_execution =
        (signal.evidence & kStrongExecution) != 0;
    const bool resistance_clear =
        microstructure.profile.nearest_resistance == kNullPrice ||
        microstructure.profile.nearest_resistance >= technical.close;
    if (breakout) signal.evidence |= kBreakoutConfirmed;
    if (volume) signal.evidence |= kVolumeExpansion;
    if (rsi) signal.evidence |= kRsiAccepted;
    if (macd) signal.evidence |= kMacdAccepted;
    return breakout && volume && rsi && macd && strong_execution &&
           resistance_clear;
  }

  [[nodiscard]] bool support_reversal_setup(
      const research::TechnicalSnapshot& technical,
      LongSignal& signal) const noexcept {
    const bool higher_regime =
        technical.close > technical.sma200 &&
        technical.ema20_hoffman > technical.sma50;
    const bool near_support =
        support_near(technical.close, signal.reference_support);
    const bool rsi =
        technical.rsi14_bps >= config_.reversal_rsi_min_bps &&
        technical.rsi14_bps <= config_.reversal_rsi_max_bps;
    const bool momentum_turn = technical.macd_histogram_change > 0;
    if (near_support) {
      signal.evidence |= kNearVolumeSupport;
      signal.evidence |= kNearRollingSupport;
    }
    if (rsi) signal.evidence |= kRsiAccepted;
    if (momentum_turn) signal.evidence |= kMacdAccepted;
    return higher_regime && near_support && rsi && momentum_turn;
  }

  [[nodiscard]] bool within_ema_pullback(
      const research::TechnicalSnapshot& technical) const noexcept {
    if (technical.atr14 <= 0 ||
        technical.ema20_hoffman == kNullPrice) {
      return false;
    }
    const __int128 upper =
        static_cast<__int128>(technical.ema20_hoffman) +
        static_cast<__int128>(technical.atr14) *
            config_.max_ema_distance_atr_bps / 10'000;
    const __int128 lower =
        static_cast<__int128>(technical.ema20_hoffman) -
        static_cast<__int128>(technical.atr14) *
            config_.pullback_below_ema_atr_bps / 10'000;
    return technical.close >= lower && technical.close <= upper;
  }

  [[nodiscard]] bool support_near(Price close,
                                  Price support) const noexcept {
    if (support == kNullPrice || close < support) return false;
    const __int128 distance =
        static_cast<__int128>(close) - support;
    return distance <= static_cast<__int128>(
                           config_.support_distance_ticks) *
                           config_.tick_size;
  }

  [[nodiscard]] static Price nearest_support(
      const research::TechnicalSnapshot& technical,
      const research::MicrostructureSnapshot& microstructure,
      Price reference) noexcept {
    Price result = kNullPrice;
    for (Price candidate :
         {technical.prior_support,
          microstructure.profile.nearest_support,
          microstructure.profile.point_of_control}) {
      if (candidate <= reference &&
          candidate != kNullPrice &&
          (result == kNullPrice || candidate > result)) {
        result = candidate;
      }
    }
    return result;
  }

  [[nodiscard]] static Price nearest_resistance(
      const research::TechnicalSnapshot& technical,
      const research::MicrostructureSnapshot& microstructure,
      Price reference) noexcept {
    Price result = kNullPrice;
    for (Price candidate :
         {technical.prior_resistance,
          microstructure.profile.nearest_resistance}) {
      if (candidate > reference &&
          (result == kNullPrice || candidate < result)) {
        result = candidate;
      }
    }
    return result;
  }

  [[nodiscard]] Price protective_stop(
      const research::TechnicalSnapshot& technical,
      Price support) const noexcept {
    if (technical.atr14 <= 0) return kNullPrice;
    const __int128 atr_stop =
        static_cast<__int128>(technical.close) -
        static_cast<__int128>(technical.atr14) *
            config_.protective_stop_atr_bps / 10'000;
    __int128 result = atr_stop;
    if (support != kNullPrice) {
      const __int128 support_stop =
          static_cast<__int128>(support) -
          static_cast<__int128>(config_.stop_buffer_ticks) *
              config_.tick_size;
      if (support_stop > result) result = support_stop;
    }
    if (result < std::numeric_limits<Price>::min() ||
        result > std::numeric_limits<Price>::max()) {
      return kNullPrice;
    }
    return static_cast<Price>(result);
  }

  [[nodiscard]] bool structural_exit(
      const research::TechnicalSnapshot& technical,
      Price support) const noexcept {
    if (technical.atr14 <= 0) return true;
    const __int128 ema_floor =
        static_cast<__int128>(technical.ema20_hoffman) -
        static_cast<__int128>(technical.atr14) *
            config_.exit_below_ema_atr_bps / 10'000;
    if (technical.close < ema_floor) return true;
    if (support != kNullPrice) {
      const __int128 support_floor =
          static_cast<__int128>(support) -
          static_cast<__int128>(config_.stop_buffer_ticks) *
              config_.tick_size;
      if (technical.close < support_floor) return true;
    }
    return false;
  }

  [[nodiscard]] bool broken_support(Price close,
                                    Price support) const noexcept {
    if (support == kNullPrice) return false;
    const __int128 floor =
        static_cast<__int128>(support) -
        static_cast<__int128>(config_.stop_buffer_ticks) *
            config_.tick_size;
    return close < floor;
  }

  LongSetupConfig config_{};
  bool valid_{};
};

[[nodiscard]] constexpr const char* long_setup_name(
    LongSetupKind setup) noexcept {
  switch (setup) {
    case LongSetupKind::None: return "none";
    case LongSetupKind::TrendPullback: return "trend_pullback";
    case LongSetupKind::BreakoutAcceptance: return "breakout_acceptance";
    case LongSetupKind::SupportReversal: return "support_reversal";
  }
  return "unknown";
}

}  // namespace usfq::strategy
