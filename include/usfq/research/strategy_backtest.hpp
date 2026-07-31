// SPDX-License-Identifier: MIT
// usfq — US Futures Quant · single-setup event-driven backtest
//
// WHAT / NE: A streaming, fixed-capacity backtest that turns a stream of (bar, entry
// signal) into a per-trade net-return series: next-bar-open entry, exit at the close
// after a fixed horizon, a round-trip cost, non-overlapping positions, and a contract
// roll cancels any open position. The output series feeds the performance-metrics and
// bootstrap-CI functions so a specific strategy gets Sharpe, drawdown, CI, and a
// significance verdict.
//
// @why  The research layer has an aggregate forward-return diagnostic for the
//       walk-forward gate; what was missing was the "signals → realized return series
//       → full backtest metrics" link this provides. Integer-only and allocation-free
//       like the rest of the research code. It does not assert an edge; it measures a
//       series the caller's signals produced.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "usfq/research/bar.hpp"

namespace usfq::research {

template <std::size_t Capacity = 4096>
class SingleSetupBacktest {
  static_assert(Capacity >= 1);

 public:
  //! `horizon_bars` = bars held from entry to exit (>=1); `round_trip_cost` in the
  //! price's own units, subtracted once per trade. Returns false on invalid input.
  [[nodiscard]] bool configure(std::uint32_t horizon_bars,
                               Price round_trip_cost) noexcept {
    *this = {};
    if (horizon_bars == 0 || round_trip_cost < 0) return false;
    horizon_ = horizon_bars;
    round_trip_cost_ = round_trip_cost;
    configured_ = true;
    return true;
  }

  //! Feed bars in order. A pending entry (from the previous bar's signal) fills at
  //! this bar's open; an open position exits at this bar's close once the horizon is
  //! reached; a new signal while flat arms an entry for the next bar. An
  //! instrument-id change cancels any open position (roll purge, no return recorded).
  void on_bar(const Bar& bar, bool entry_signal,
              std::uint32_t instrument_id) noexcept {
    if (!configured_ || finalized_ || !valid_bar(bar)) {
      healthy_ = false;
      return;
    }
    if (in_position_ && instrument_id != position_instrument_) {
      in_position_ = false;
      pending_entry_ = false;
      ++purged_rolls_;
    }
    if (pending_entry_ && !in_position_) {
      entry_price_ = bar.open;
      position_instrument_ = instrument_id;
      in_position_ = true;
      remaining_ = horizon_;
    }
    pending_entry_ = false;

    if (in_position_) {
      if (remaining_ == 1) {
        const __int128 gross = static_cast<__int128>(bar.close) - entry_price_;
        const __int128 net = gross - round_trip_cost_;
        if (count_ < Capacity) {
          returns_[count_++] = static_cast<std::int64_t>(net);
        } else {
          healthy_ = false;
        }
        in_position_ = false;
      } else {
        --remaining_;
      }
    }

    if (entry_signal && !in_position_) pending_entry_ = true;
    ++bars_;
  }

  void finish() noexcept { finalized_ = true; }

  [[nodiscard]] std::span<const std::int64_t> returns() const noexcept {
    return {returns_.data(), count_};
  }
  [[nodiscard]] std::size_t trade_count() const noexcept { return count_; }
  [[nodiscard]] std::uint64_t purged_rolls() const noexcept { return purged_rolls_; }
  [[nodiscard]] std::uint64_t bars() const noexcept { return bars_; }
  [[nodiscard]] bool open_at_end() const noexcept { return in_position_; }
  [[nodiscard]] bool healthy() const noexcept {
    return healthy_ && configured_ && finalized_;
  }

 private:
  std::array<std::int64_t, Capacity> returns_{};
  std::size_t count_{};
  std::uint64_t bars_{};
  std::uint64_t purged_rolls_{};
  Price entry_price_{};
  Price round_trip_cost_{};
  std::uint32_t horizon_{};
  std::uint32_t remaining_{};
  std::uint32_t position_instrument_{};
  bool configured_{};
  bool finalized_{};
  bool healthy_{true};
  bool in_position_{};
  bool pending_entry_{};
};

}  // namespace usfq::research
