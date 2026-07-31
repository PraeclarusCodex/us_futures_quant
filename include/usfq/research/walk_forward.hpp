// SPDX-License-Identifier: MIT
// Fixed-capacity blocked walk-forward evaluation for offline research.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "usfq/research/forward_diagnostic.hpp"
#include "usfq/research/multiple_testing.hpp"

namespace usfq::research {

enum class WalkForwardPhase : std::uint8_t {
  Warmup,
  Train,
  Embargo,
  Test,
  Done,
};

struct WalkForwardRange {
  std::uint64_t train_begin{};
  std::uint64_t train_end{};
  std::uint64_t embargo_end{};
  std::uint64_t test_end{};
};

struct WalkForwardLocation {
  WalkForwardPhase phase{WalkForwardPhase::Done};
  std::uint8_t fold{};
};

template <std::size_t MaxFolds = 8>
class BlockedWalkForwardPlan {
  static_assert(MaxFolds > 0);

 public:
  [[nodiscard]] bool configure(std::uint64_t total_bars,
                               std::uint64_t warmup_bars,
                               std::uint8_t fold_count,
                               std::uint16_t train_fraction_bps,
                               std::uint64_t embargo_bars) noexcept {
    *this = {};
    if (fold_count == 0 || fold_count > MaxFolds ||
        warmup_bars >= total_bars || train_fraction_bps == 0 ||
        train_fraction_bps >= 10'000) {
      return false;
    }
    const std::uint64_t remaining = total_bars - warmup_bars;
    const std::uint64_t base = remaining / fold_count;
    const std::uint64_t remainder = remaining % fold_count;
    std::uint64_t begin = warmup_bars;
    for (std::uint8_t fold = 0; fold < fold_count; ++fold) {
      const std::uint64_t block =
          base + (fold < remainder ? 1U : 0U);
      if (block <= embargo_bars + 1) return false;
      const std::uint64_t usable = block - embargo_bars;
      const std::uint64_t train =
          static_cast<std::uint64_t>(
              static_cast<__int128>(usable) * train_fraction_bps /
              10'000);
      const std::uint64_t test = usable - train;
      if (train == 0 || test == 0) return false;
      ranges_[fold] = {
          .train_begin = begin,
          .train_end = begin + train,
          .embargo_end = begin + train + embargo_bars,
          .test_end = begin + block,
      };
      begin += block;
    }
    total_bars_ = total_bars;
    warmup_bars_ = warmup_bars;
    fold_count_ = fold_count;
    configured_ = begin == total_bars;
    return configured_;
  }

  [[nodiscard]] WalkForwardLocation locate(
      std::uint64_t bar_index) const noexcept {
    if (!configured_ || bar_index >= total_bars_) {
      return {.phase = WalkForwardPhase::Done, .fold = fold_count_};
    }
    if (bar_index < warmup_bars_) {
      return {.phase = WalkForwardPhase::Warmup, .fold = 0};
    }
    for (std::uint8_t fold = 0; fold < fold_count_; ++fold) {
      const WalkForwardRange& range = ranges_[fold];
      if (bar_index < range.train_end) {
        return {.phase = WalkForwardPhase::Train, .fold = fold};
      }
      if (bar_index < range.embargo_end) {
        return {.phase = WalkForwardPhase::Embargo, .fold = fold};
      }
      if (bar_index < range.test_end) {
        return {.phase = WalkForwardPhase::Test, .fold = fold};
      }
    }
    return {.phase = WalkForwardPhase::Done, .fold = fold_count_};
  }

  [[nodiscard]] constexpr const WalkForwardRange& range(
      std::size_t fold) const noexcept {
    return ranges_[fold];
  }
  [[nodiscard]] constexpr std::uint8_t fold_count() const noexcept {
    return fold_count_;
  }
  [[nodiscard]] constexpr std::uint64_t total_bars() const noexcept {
    return total_bars_;
  }
  [[nodiscard]] constexpr std::uint64_t warmup_bars() const noexcept {
    return warmup_bars_;
  }
  [[nodiscard]] constexpr bool configured() const noexcept {
    return configured_;
  }

 private:
  std::array<WalkForwardRange, MaxFolds> ranges_{};
  std::uint64_t total_bars_{};
  std::uint64_t warmup_bars_{};
  std::uint8_t fold_count_{};
  bool configured_{};
};

struct WalkForwardFoldResult {
  WalkForwardRange range{};
  CandidateKind selected_kind{CandidateKind::TrendPullback};
  std::uint8_t selected_horizon{};
  ForwardStats training{};
  ForwardStats test{};
  bool selected{};
};

namespace walk_forward_detail {

[[nodiscard]] constexpr bool candidate_enabled(
    CandidateFlags flags, CandidateKind kind) noexcept {
  switch (kind) {
    case CandidateKind::TrendPullback: return flags.trend_pullback;
    case CandidateKind::Breakout: return flags.breakout;
    case CandidateKind::SupportReversal: return flags.support_reversal;
  }
  return false;
}

[[nodiscard]] constexpr bool add_u64(std::uint64_t& target,
                                     std::uint64_t value) noexcept {
  if (value > std::numeric_limits<std::uint64_t>::max() - target) {
    return false;
  }
  target += value;
  return true;
}

[[nodiscard]] constexpr bool add_i64(std::int64_t& target,
                                     std::int64_t value) noexcept {
  const __int128 result = static_cast<__int128>(target) + value;
  if (result < std::numeric_limits<std::int64_t>::min() ||
      result > std::numeric_limits<std::int64_t>::max()) {
    return false;
  }
  target = static_cast<std::int64_t>(result);
  return true;
}

[[nodiscard]] constexpr bool merge_stats(ForwardStats& target,
                                         const ForwardStats& source) noexcept {
  return add_u64(target.observations, source.observations) &&
         add_u64(target.positive, source.positive) &&
         add_u64(target.negative, source.negative) &&
         add_u64(target.flat, source.flat) &&
         add_u64(target.excluded_roll, source.excluded_roll) &&
         add_u64(target.excluded_fold_boundary,
                 source.excluded_fold_boundary) &&
         add_u64(target.excluded_session_gap,
                 source.excluded_session_gap) &&
         add_u64(target.suppressed_overlap,
                 source.suppressed_overlap) &&
         add_i64(target.sum_return_raw, source.sum_return_raw) &&
         add_i64(target.sum_return_bps, source.sum_return_bps);
}

}  // namespace walk_forward_detail

template <std::size_t MaxFolds = 8, std::size_t PendingCapacity = 32>
class PurgedWalkForwardEvaluator {
 public:
  [[nodiscard]] bool configure(std::uint64_t total_bars,
                               std::uint64_t warmup_bars,
                               std::uint8_t fold_count,
                               std::uint16_t train_fraction_bps,
                               std::uint64_t embargo_bars,
                               std::uint64_t minimum_train_observations,
                               Price round_trip_cost_raw,
                               bool purge_time_gaps = true,
                               bool require_significance = false,
                               std::uint32_t family_alpha_ppm =
                                   kDefaultFamilyAlphaPpm) noexcept {
    *this = {};
    if (minimum_train_observations == 0 || round_trip_cost_raw < 0 ||
        !plan_.configure(total_bars, warmup_bars, fold_count,
                         train_fraction_bps, embargo_bars)) {
      return false;
    }
    minimum_train_observations_ = minimum_train_observations;
    round_trip_cost_raw_ = round_trip_cost_raw;
    purge_time_gaps_ = purge_time_gaps;
    require_significance_ = require_significance;
    family_alpha_ppm_ = family_alpha_ppm;
    for (std::uint8_t fold = 0; fold < fold_count; ++fold) {
      fold_results_[fold].range = plan_.range(fold);
    }
    configured_ = true;
    return true;
  }

  void on_bar(std::uint64_t bar_index, std::uint32_t instrument_id,
              const Bar& bar) noexcept {
    if (!configured_ || finalized_ || bar_index != next_index_ ||
        !valid_bar(bar)) {
      healthy_ = false;
      return;
    }
    const WalkForwardLocation location = plan_.locate(bar_index);
    if (!has_location_ || location.phase != current_.phase ||
        location.fold != current_.fold) {
      if (has_location_) finalize_phase();
      current_ = location;
      has_location_ = true;
      if (current_.phase == WalkForwardPhase::Train) {
        train_ = {};
        test_diagnostic_ = {};
        selected_test_ = {};
      }
    }
    const bool contiguous =
        !has_previous_bar_ || bar.start_ts == previous_end_;
    if (purge_time_gaps_ && !contiguous) {
      purge_active(ForwardPurgeReason::SessionGap);
    }
    if (current_.phase == WalkForwardPhase::Train) {
      train_.on_bar(instrument_id, bar);
    } else if (current_.phase == WalkForwardPhase::Test) {
      test_diagnostic_.on_bar(instrument_id, bar);
      if (fold_results_[current_.fold].selected) {
        selected_test_.on_bar(instrument_id, bar);
      }
    }
    previous_end_ = bar.end_ts;
    has_previous_bar_ = true;
    last_on_bar_index_ = bar_index;
    add_pending_ = true;
    ++next_index_;
  }

  void add(std::uint64_t bar_index, CandidateFlags flags,
           std::uint32_t instrument_id) noexcept {
    if (!healthy_ || !add_pending_ || bar_index != last_on_bar_index_) {
      healthy_ = false;
      return;
    }
    add_pending_ = false;
    if (current_.phase == WalkForwardPhase::Train) {
      if (!train_.add(flags, instrument_id)) healthy_ = false;
      return;
    }
    if (current_.phase != WalkForwardPhase::Test) return;
    if (!test_diagnostic_.add(flags, instrument_id)) {
      healthy_ = false;
      return;
    }
    const WalkForwardFoldResult& result =
        fold_results_[current_.fold];
    if (result.selected &&
        walk_forward_detail::candidate_enabled(
            flags, result.selected_kind) &&
        !selected_test_.add(result.selected_kind,
                            result.selected_horizon,
                            instrument_id)) {
      healthy_ = false;
    }
  }

  void finish() noexcept {
    if (!configured_ || finalized_) return;
    if (next_index_ != plan_.total_bars() || add_pending_) {
      healthy_ = false;
    }
    if (has_location_) finalize_phase();
    finalized_ = true;
    healthy_ = healthy_ && train_.healthy() &&
               test_diagnostic_.healthy() && selected_test_.healthy();
  }

  [[nodiscard]] constexpr bool healthy() const noexcept {
    return healthy_ && configured_ && finalized_;
  }
  [[nodiscard]] constexpr const BlockedWalkForwardPlan<MaxFolds>& plan()
      const noexcept {
    return plan_;
  }
  [[nodiscard]] constexpr const WalkForwardFoldResult& fold_result(
      std::size_t fold) const noexcept {
    return fold_results_[fold];
  }
  [[nodiscard]] constexpr std::uint64_t selected_folds() const noexcept {
    return selected_folds_;
  }
  [[nodiscard]] constexpr const ForwardStats& selected_oos_stats()
      const noexcept {
    return selected_oos_;
  }
  [[nodiscard]] constexpr const ForwardStats& diagnostic_oos_stats(
      CandidateKind kind, std::size_t horizon_index) const noexcept {
    return diagnostic_oos_[static_cast<std::size_t>(kind)][horizon_index];
  }

 private:
  void purge_active(ForwardPurgeReason reason) noexcept {
    if (current_.phase == WalkForwardPhase::Train) {
      train_.purge_pending(reason);
    } else if (current_.phase == WalkForwardPhase::Test) {
      test_diagnostic_.purge_pending(reason);
      if (fold_results_[current_.fold].selected) {
        selected_test_.purge_pending(reason);
      }
    }
  }

  void finalize_phase() noexcept {
    if (current_.phase == WalkForwardPhase::Train) {
      train_.purge_pending(ForwardPurgeReason::FoldBoundary);
      choose_training_candidate();
    } else if (current_.phase == WalkForwardPhase::Test) {
      test_diagnostic_.purge_pending(
          ForwardPurgeReason::FoldBoundary);
      selected_test_.purge_pending(
          ForwardPurgeReason::FoldBoundary);
      merge_test_results();
    }
    healthy_ = healthy_ && train_.healthy() &&
               test_diagnostic_.healthy() && selected_test_.healthy();
  }

  void choose_training_candidate() noexcept {
    WalkForwardFoldResult& result = fold_results_[current_.fold];
    __int128 best_net_sum = 0;
    std::uint64_t best_observations = 1;
    for (std::size_t kind_index = 0; kind_index < 3; ++kind_index) {
      for (std::size_t horizon = 0; horizon < 3; ++horizon) {
        const ForwardStats& stats = train_.stats(
            static_cast<CandidateKind>(kind_index), horizon);
        if (stats.observations < minimum_train_observations_) continue;
        const __int128 net_sum =
            static_cast<__int128>(stats.sum_return_raw) -
            static_cast<__int128>(round_trip_cost_raw_) *
                stats.observations;
        if (net_sum <= 0) continue;
        if (!result.selected ||
            net_sum * best_observations >
                best_net_sum * stats.observations) {
          result.selected = true;
          result.selected_kind =
              static_cast<CandidateKind>(kind_index);
          result.selected_horizon =
              static_cast<std::uint8_t>(horizon);
          result.training = stats;
          best_net_sum = net_sum;
          best_observations = stats.observations;
        }
      }
    }
    // Mandatory data-snooping gate: the best cost-positive candidate must also beat a
    // fair coin by a family-wise-significant margin over the nine candidates compared.
    // This can only un-select a fold, never select one — it strictly tightens.
    if (result.selected && require_significance_ &&
        !sign_test_family_wise_significant(
            result.training.positive, result.training.negative,
            kSetupHorizonTrials, family_alpha_ppm_)) {
      result.selected = false;
    }
    selected_folds_ += result.selected ? 1U : 0U;
  }

  void merge_test_results() noexcept {
    for (std::size_t kind_index = 0; kind_index < 3; ++kind_index) {
      for (std::size_t horizon = 0; horizon < 3; ++horizon) {
        if (!walk_forward_detail::merge_stats(
                diagnostic_oos_[kind_index][horizon],
                test_diagnostic_.stats(
                    static_cast<CandidateKind>(kind_index), horizon))) {
          healthy_ = false;
        }
      }
    }
    WalkForwardFoldResult& result = fold_results_[current_.fold];
    if (!result.selected) return;
    result.test = selected_test_.stats(
        result.selected_kind, result.selected_horizon);
    if (!walk_forward_detail::merge_stats(selected_oos_, result.test)) {
      healthy_ = false;
    }
  }

  BlockedWalkForwardPlan<MaxFolds> plan_{};
  std::array<WalkForwardFoldResult, MaxFolds> fold_results_{};
  std::array<std::array<ForwardStats, 3>, 3> diagnostic_oos_{};
  PurgedForwardAnalyzer<PendingCapacity> train_{};
  PurgedForwardAnalyzer<PendingCapacity> test_diagnostic_{};
  PurgedForwardAnalyzer<PendingCapacity> selected_test_{};
  ForwardStats selected_oos_{};
  WalkForwardLocation current_{};
  std::uint64_t minimum_train_observations_{};
  std::uint64_t next_index_{};
  std::uint64_t last_on_bar_index_{};
  std::uint64_t selected_folds_{};
  Nanos previous_end_{};
  Price round_trip_cost_raw_{};
  std::uint32_t family_alpha_ppm_{kDefaultFamilyAlphaPpm};
  bool require_significance_{};
  bool configured_{};
  bool finalized_{};
  bool healthy_{true};
  bool has_location_{};
  bool has_previous_bar_{};
  bool add_pending_{};
  bool purge_time_gaps_{true};
};

// Optional secondary data-snooping gate. Given a selected fold, does its training
// hit rate survive the family-wise-corrected sign test over the nine setup x horizon
// candidates the selector compared? This is a NON-MUTATING check: it never alters the
// selection or `selected_folds()`. It lets a report or operator require directional
// significance ON TOP OF the selector's positive cost-stressed expectancy, and can
// only tighten a decision. A non-selected fold is trivially not significant.
[[nodiscard]] inline bool fold_training_family_wise_significant(
    const WalkForwardFoldResult& result,
    std::uint32_t family_alpha_ppm = kDefaultFamilyAlphaPpm) noexcept {
  if (!result.selected) return false;
  return sign_test_family_wise_significant(result.training.positive,
                                           result.training.negative,
                                           kSetupHorizonTrials, family_alpha_ppm);
}

}  // namespace usfq::research
