// SPDX-License-Identifier: MIT
// Fixed-capacity, non-overlapping forward-return diagnostic for research only.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "usfq/research/bar.hpp"

namespace usfq::research {

struct CandidateFlags {
  bool trend_pullback{};
  bool breakout{};
  bool support_reversal{};
};

enum class CandidateKind : std::uint8_t {
  TrendPullback = 0,
  Breakout = 1,
  SupportReversal = 2,
};

struct ForwardStats {
  std::uint64_t observations{};
  std::uint64_t positive{};
  std::uint64_t negative{};
  std::uint64_t flat{};
  std::uint64_t excluded_roll{};
  std::uint64_t excluded_fold_boundary{};
  std::uint64_t excluded_session_gap{};
  std::uint64_t suppressed_overlap{};
  std::int64_t sum_return_raw{};
  std::int64_t sum_return_bps{};
};

enum class ForwardPurgeReason : std::uint8_t {
  FoldBoundary,
  SessionGap,
};

template <std::size_t Capacity = 32>
class PurgedForwardAnalyzer {
  static_assert(Capacity >= 9,
                "three setups times three horizons require nine slots");

 public:
  void on_bar(std::uint32_t instrument_id, const Bar& bar) noexcept {
    for (PendingCandidate& pending : pending_) {
      if (!pending.active) continue;
      ForwardStats& stats = stats_[pending.kind][pending.horizon];
      if (pending.instrument_id != instrument_id) {
        ++stats.excluded_roll;
        pending.active = false;
        continue;
      }
      if (pending.entry == kNullPrice) pending.entry = bar.open;
      if (pending.remaining == 1) {
        record_outcome(pending, bar.close, stats);
        pending.active = false;
      } else {
        --pending.remaining;
      }
    }
  }

  [[nodiscard]] bool add(CandidateFlags flags,
                         std::uint32_t instrument_id) noexcept {
    bool result = true;
    result = add_kind(flags.trend_pullback,
                      CandidateKind::TrendPullback,
                      instrument_id) &&
             result;
    result = add_kind(flags.breakout, CandidateKind::Breakout,
                      instrument_id) &&
             result;
    result = add_kind(flags.support_reversal,
                      CandidateKind::SupportReversal,
                      instrument_id) &&
             result;
    return result;
  }

  [[nodiscard]] bool add(CandidateKind kind, std::size_t horizon_index,
                         std::uint32_t instrument_id) noexcept {
    if (horizon_index >= kHorizons.size()) {
      healthy_ = false;
      return false;
    }
    return add_one(kind, horizon_index, instrument_id);
  }

  void purge_pending(ForwardPurgeReason reason) noexcept {
    for (PendingCandidate& pending : pending_) {
      if (!pending.active) continue;
      ForwardStats& stats = stats_[pending.kind][pending.horizon];
      if (reason == ForwardPurgeReason::FoldBoundary) {
        ++stats.excluded_fold_boundary;
      } else {
        ++stats.excluded_session_gap;
      }
      pending.active = false;
    }
  }

  [[nodiscard]] constexpr const ForwardStats& stats(
      CandidateKind kind, std::size_t horizon_index) const noexcept {
    return stats_[static_cast<std::size_t>(kind)][horizon_index];
  }

  [[nodiscard]] std::uint64_t incomplete_tail(
      CandidateKind kind, std::size_t horizon_index) const noexcept {
    std::uint64_t result = 0;
    for (const PendingCandidate& pending : pending_) {
      if (pending.active &&
          pending.kind == static_cast<std::uint8_t>(kind) &&
          pending.horizon == horizon_index) {
        ++result;
      }
    }
    return result;
  }

  [[nodiscard]] constexpr bool healthy() const noexcept { return healthy_; }

 private:
  struct PendingCandidate {
    Price entry{kNullPrice};
    std::uint32_t instrument_id{};
    std::uint8_t kind{};
    std::uint8_t horizon{};
    std::uint8_t remaining{};
    bool active{};
  };

  [[nodiscard]] static constexpr bool add_checked(
      std::int64_t& target, std::int64_t value) noexcept {
    const __int128 result =
        static_cast<__int128>(target) + value;
    if (result < std::numeric_limits<std::int64_t>::min() ||
        result > std::numeric_limits<std::int64_t>::max()) {
      return false;
    }
    target = static_cast<std::int64_t>(result);
    return true;
  }

  void record_outcome(const PendingCandidate& pending, Price close,
                      ForwardStats& stats) noexcept {
    const __int128 difference =
        static_cast<__int128>(close) - pending.entry;
    if (difference < std::numeric_limits<std::int64_t>::min() ||
        difference > std::numeric_limits<std::int64_t>::max() ||
        pending.entry <= 0) {
      healthy_ = false;
      return;
    }
    const __int128 return_bps =
        difference * 10'000 / pending.entry;
    std::int64_t next_return_raw = stats.sum_return_raw;
    std::int64_t next_return_bps = stats.sum_return_bps;
    if (return_bps < std::numeric_limits<std::int64_t>::min() ||
        return_bps > std::numeric_limits<std::int64_t>::max() ||
        !add_checked(next_return_raw,
                     static_cast<std::int64_t>(difference)) ||
        !add_checked(next_return_bps,
                     static_cast<std::int64_t>(return_bps))) {
      healthy_ = false;
      return;
    }
    stats.sum_return_raw = next_return_raw;
    stats.sum_return_bps = next_return_bps;
    ++stats.observations;
    stats.positive += difference > 0 ? 1U : 0U;
    stats.negative += difference < 0 ? 1U : 0U;
    stats.flat += difference == 0 ? 1U : 0U;
  }

  [[nodiscard]] bool add_kind(bool enabled, CandidateKind kind,
                              std::uint32_t instrument_id) noexcept {
    if (!enabled) return true;
    for (std::size_t horizon_index = 0;
         horizon_index < kHorizons.size(); ++horizon_index) {
      if (!add_one(kind, horizon_index, instrument_id)) return false;
    }
    return true;
  }

  [[nodiscard]] bool add_one(CandidateKind kind, std::size_t horizon_index,
                             std::uint32_t instrument_id) noexcept {
    if (has_active(kind, horizon_index)) {
      ++stats_[static_cast<std::size_t>(kind)][horizon_index]
            .suppressed_overlap;
      return true;
    }
    PendingCandidate* slot = first_free();
    if (slot == nullptr) {
      healthy_ = false;
      return false;
    }
    *slot = PendingCandidate{
        .entry = kNullPrice,
        .instrument_id = instrument_id,
        .kind = static_cast<std::uint8_t>(kind),
        .horizon = static_cast<std::uint8_t>(horizon_index),
        .remaining = kHorizons[horizon_index],
        .active = true,
    };
    return true;
  }

  [[nodiscard]] bool has_active(CandidateKind kind,
                                std::size_t horizon_index) const noexcept {
    for (const PendingCandidate& pending : pending_) {
      if (pending.active &&
          pending.kind == static_cast<std::uint8_t>(kind) &&
          pending.horizon == horizon_index) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] PendingCandidate* first_free() noexcept {
    for (PendingCandidate& pending : pending_) {
      if (!pending.active) return &pending;
    }
    return nullptr;
  }

  static constexpr std::array<std::uint8_t, 3> kHorizons{1, 5, 20};
  std::array<PendingCandidate, Capacity> pending_{};
  std::array<std::array<ForwardStats, 3>, 3> stats_{};
  bool healthy_{true};
};

}  // namespace usfq::research
