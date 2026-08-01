// SPDX-License-Identifier: MIT
// End-to-end replay/paper engine: feed -> MBO books -> OFI/strategy -> risk -> OMS.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "usfq/book/mbo_book.hpp"
#include "usfq/core/latency.hpp"
#include "usfq/exec/latency_model.hpp"
#include "usfq/exec/paper_oms.hpp"
#include "usfq/md/ifeed.hpp"
#include "usfq/strategy/calendar_spread.hpp"
#include "usfq/strategy/ofi.hpp"

namespace usfq::engine {

enum class EngineFault : std::uint8_t {
  None = 0,
  InvalidInstrument,
  BookRejected,
  LegExecutionFailure,
  LegExecutionFailureRecovered,
  PendingCapacityExceeded,
};

template <std::size_t MaxOrdersPerBook = 8192,
          std::size_t MaxLevelsPerBook = 2048,
          std::size_t MaxReports = 4096>
class ReplayEngine final : public md::IEventSink {
 public:
  struct Stats {
    std::uint64_t events{};
    std::uint64_t completed_events{};
    std::uint64_t signals{};
    std::uint64_t completed_pairs{};
    std::uint64_t completed_round_trips{};
    std::uint64_t risk_rejections{};
    std::uint64_t leg_failures{};
    std::uint64_t unwind_attempts{};
    std::uint64_t unwind_fills{};
    std::uint64_t unwind_failures{};
  };

  ReplayEngine(strategy::CalendarSpreadConfig strategy_config,
               exec::RiskConfig risk_config) noexcept
      : strategy_(strategy_config), risk_(risk_config),
        latency_{risk_config.feed_to_order_latency_ns,
                 risk_config.feed_to_cancel_latency_ns},
        near_(strategy_config.near_instrument),
        far_(strategy_config.far_instrument) {
    oms_.set_commission_per_contract(risk_config.commission_per_contract);
    oms_.set_slippage_per_contract(risk_config.slippage_per_contract);
  }

  [[nodiscard]] bool on_event(const md::MboEvent& event) noexcept override {
    ScopedLatency<4096> measured(event_latency_);
    ++stats_.events;
    if (event.instrument_id >= books_.size()) {
      return fail(EngineFault::InvalidInstrument);
    }

    const book::ApplyResult applied = books_[event.instrument_id].apply(event);
    last_apply_result_ = applied;
    if (applied != book::ApplyResult::Applied &&
        applied != book::ApplyResult::Ignored &&
        applied != book::ApplyResult::Cleared) {
      return fail(EngineFault::BookRejected);
    }
    if (!event.is_last()) return true;
    ++stats_.completed_events;

    book::MboBook<MaxOrdersPerBook, MaxLevelsPerBook>& changed =
        books_[event.instrument_id];
    if (changed.ready()) {
      const book::Bbo current = changed.bbo();
      static_cast<void>(ofi_[event.instrument_id].update(current));
      oms_.mark(event.instrument_id, current.mid(), risk_);
    }
    if (!books_[near_].ready() || !books_[far_].ready() || risk_.killed()) {
      return !risk_.killed();
    }

    const auto intent = strategy_.evaluate(
        books_[near_].bbo(), books_[far_].bbo(), risk_.position(near_),
        risk_.position(far_), event.ts_recv);
    if (intent.has_value()) {
      ++stats_.signals;
      if (!pending_.push(latency_.order_arrival(event.ts_recv), *intent)) {
        return fail(EngineFault::PendingCapacityExceeded);
      }
    }
    // Execute every order whose feed->order latency has elapsed by now, against the
    // book as of this arrival time. With zero latency the just-pushed intent is due
    // immediately, reproducing the synchronous fill exactly.
    strategy::SpreadIntent due{};
    while (pending_.try_release(event.ts_recv, due)) {
      if (!execute_pair(due, event.ts_recv)) return false;
    }
    return true;
  }

  [[nodiscard]] const Stats& stats() const noexcept { return stats_; }
  [[nodiscard]] EngineFault fault() const noexcept { return fault_; }
  [[nodiscard]] book::ApplyResult last_apply_result() const noexcept {
    return last_apply_result_;
  }
  [[nodiscard]] bool healthy() const noexcept {
    return fault_ == EngineFault::None && !risk_.killed();
  }
  [[nodiscard]] const exec::RiskGateway& risk() const noexcept { return risk_; }
  [[nodiscard]] const exec::PaperOms<MaxReports>& oms() const noexcept { return oms_; }
  [[nodiscard]] const book::MboBook<MaxOrdersPerBook, MaxLevelsPerBook>& book_at(
      InstrumentId instrument) const noexcept {
    return books_[instrument];
  }
  [[nodiscard]] std::int64_t ofi(InstrumentId instrument) const noexcept {
    return ofi_[instrument].cumulative();
  }
  [[nodiscard]] std::int64_t marked_pnl() const noexcept {
    return oms_.marked_pnl(risk_);
  }
  [[nodiscard]] std::int64_t commission_raw() const noexcept {
    return oms_.commission_raw();
  }
  [[nodiscard]] std::int64_t slippage_raw() const noexcept {
    return oms_.slippage_raw();
  }
  //! Marked equity after each completed exit pair; successive diffs are closed-trade
  //! returns. Open exposure at end-of-replay is intentionally excluded.
  [[nodiscard]] std::span<const std::int64_t> equity_curve() const noexcept {
    return {equity_curve_.data(), equity_count_};
  }
  [[nodiscard]] const LatencyRecorder<4096>& event_latency() const noexcept {
    return event_latency_;
  }

 private:
  [[nodiscard]] bool execute_pair(const strategy::SpreadIntent& intent,
                                  Nanos now) noexcept {
    const book::Bbo& first_market = books_[intent.first.instrument_id].bbo();
    const book::Bbo& second_market = books_[intent.second.instrument_id].bbo();
    auto first_auth = risk_.authorize(
        intent.first, first_market,
        books_[intent.first.instrument_id].last_recv_ts(), now);
    if (!first_auth.allowed()) {
      ++stats_.risk_rejections;
      return true;
    }
    auto second_auth = risk_.authorize(
        intent.second, second_market,
        books_[intent.second.instrument_id].last_recv_ts(), now);
    if (!second_auth.allowed()) {
      risk_.release(first_auth);
      ++stats_.risk_rejections;
      return true;
    }

    const std::size_t first_report_index = oms_.report_count();
    const auto first_result = submit_with_depth(std::move(first_auth), now);
    if (first_result != exec::PaperOms<MaxReports>::SubmitResult::Filled) {
      risk_.release(second_auth);
      ++stats_.leg_failures;
      const exec::ExecutionReport* first_report =
          oms_.report_count() > first_report_index
              ? &oms_.report(first_report_index)
              : nullptr;
      return recover_and_fail(first_report, nullptr, now);
    }
    const exec::ExecutionReport& first_report = oms_.report(first_report_index);
    const std::size_t second_report_index = oms_.report_count();
    const auto second_result = submit_with_depth(std::move(second_auth), now);
    if (second_result != exec::PaperOms<MaxReports>::SubmitResult::Filled) {
      ++stats_.leg_failures;
      const exec::ExecutionReport* second_report =
          oms_.report_count() > second_report_index
              ? &oms_.report(second_report_index)
              : nullptr;
      return recover_and_fail(&first_report, second_report, now);
    }
    ++stats_.completed_pairs;
    if (intent.is_exit) {
      ++stats_.completed_round_trips;
      // An entry pair is a paired execution, not a completed trade. Sampling only
      // successful exits keeps the return series aligned to closed round trips.
      if (equity_count_ < equity_curve_.size()) {
        equity_curve_[equity_count_++] = marked_pnl();
      }
    }
    return true;
  }

  [[nodiscard]] bool unwind_fill(const exec::ExecutionReport& report,
                                 Nanos now) noexcept {
    if (report.filled_qty <= 0) return true;
    ++stats_.unwind_attempts;
    const book::MboBook<MaxOrdersPerBook, MaxLevelsPerBook>& source_book =
        books_[report.instrument_id];
    const book::Bbo& market = source_book.bbo();
    const Side side = opposite(report.side);
    const Price limit =
        side == Side::Bid ? market.ask.price : market.bid.price;
    const exec::OrderRequest unwind{
        next_unwind_client_order_id_++, now, limit, report.filled_qty,
        report.instrument_id, side,
        exec::TimeInForce::ImmediateOrCancel};
    auto authorization = risk_.authorize_reduce_only(
        unwind, market, source_book.last_recv_ts(), now);
    if (!authorization.allowed()) {
      ++stats_.unwind_failures;
      return false;
    }
    const auto result = submit_with_depth(std::move(authorization), now);
    if (result == exec::PaperOms<MaxReports>::SubmitResult::Filled) {
      ++stats_.unwind_fills;
      return true;
    }
    ++stats_.unwind_failures;
    return false;
  }

  [[nodiscard]] bool recover_and_fail(
      const exec::ExecutionReport* first,
      const exec::ExecutionReport* second, Nanos now) noexcept {
    bool had_exposure = false;
    bool recovered = true;
    if (first != nullptr && first->filled_qty > 0) {
      had_exposure = true;
      recovered = unwind_fill(*first, now) && recovered;
    }
    if (second != nullptr && second->filled_qty > 0) {
      had_exposure = true;
      recovered = unwind_fill(*second, now) && recovered;
    }
    recovered = recovered && risk_.position(near_) == 0 &&
                risk_.position(far_) == 0;
    return fail(had_exposure && recovered
                    ? EngineFault::LegExecutionFailureRecovered
                    : EngineFault::LegExecutionFailure);
  }

  [[nodiscard]] typename exec::PaperOms<MaxReports>::SubmitResult
  submit_with_depth(exec::RiskGateway::Authorization authorization,
                    Nanos now) noexcept {
    constexpr std::size_t kMaxSweepLevels = 64;
    const exec::OrderRequest& order = authorization.order();
    const book::MboBook<MaxOrdersPerBook, MaxLevelsPerBook>& source_book =
        books_[order.instrument_id];
    std::array<book::Level, kMaxSweepLevels> levels{};
    const Side crossing_side =
        order.side == Side::Bid ? Side::Ask : Side::Bid;
    const std::size_t count =
        source_book.depth(crossing_side, levels, order.qty);
    return oms_.submit(
        std::move(authorization), source_book.bbo(), now, risk_,
        std::span<const book::Level>{levels.data(), count});
  }

  [[nodiscard]] bool fail(EngineFault fault) noexcept {
    fault_ = fault;
    risk_.kill();
    return false;
  }

  std::array<book::MboBook<MaxOrdersPerBook, MaxLevelsPerBook>, 2> books_{};
  std::array<strategy::OrderFlowImbalance, 2> ofi_{};
  strategy::CalendarSpreadStrategy strategy_;
  exec::RiskGateway risk_;
  // Feed->order latency and the in-flight order queue. An intent is scheduled at its
  // decision time and executed against the book as of decision + latency, so a
  // marketable order pays the adverse-selection cost of the delay. Zero latency
  // releases the intent within the same event — byte-identical to synchronous fills.
  static constexpr std::size_t kMaxPending = 256;
  exec::LatencyModel latency_{};
  exec::DelayLine<strategy::SpreadIntent, kMaxPending> pending_{};
  exec::PaperOms<MaxReports> oms_{};
  LatencyRecorder<4096> event_latency_{};
  Stats stats_{};
  EngineFault fault_{EngineFault::None};
  book::ApplyResult last_apply_result_{book::ApplyResult::Applied};
  std::array<std::int64_t, MaxReports> equity_curve_{};
  std::size_t equity_count_{};
  InstrumentId near_{};
  InstrumentId far_{1};
  std::uint64_t next_unwind_client_order_id_{1ULL << 63U};
};

[[nodiscard]] constexpr const char* engine_fault_name(EngineFault fault) noexcept {
  switch (fault) {
    case EngineFault::None: return "none";
    case EngineFault::InvalidInstrument: return "invalid_instrument";
    case EngineFault::BookRejected: return "book_rejected";
    case EngineFault::LegExecutionFailure: return "leg_execution_failure";
    case EngineFault::LegExecutionFailureRecovered:
      return "leg_execution_failure_recovered";
    case EngineFault::PendingCapacityExceeded:
      return "pending_capacity_exceeded";
  }
  return "unknown";
}

}  // namespace usfq::engine
