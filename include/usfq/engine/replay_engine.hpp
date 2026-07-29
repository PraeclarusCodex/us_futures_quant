// SPDX-License-Identifier: MIT
// End-to-end replay/paper engine: feed -> MBO books -> OFI/strategy -> risk -> OMS.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "usfq/book/mbo_book.hpp"
#include "usfq/core/latency.hpp"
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
    std::uint64_t risk_rejections{};
    std::uint64_t leg_failures{};
  };

  ReplayEngine(strategy::CalendarSpreadConfig strategy_config,
               exec::RiskConfig risk_config) noexcept
      : strategy_(strategy_config), risk_(risk_config),
        near_(strategy_config.near_instrument),
        far_(strategy_config.far_instrument) {}

  [[nodiscard]] bool on_event(const md::MboEvent& event) noexcept override {
    ScopedLatency<4096> measured(event_latency_);
    ++stats_.events;
    if (event.instrument_id >= books_.size()) {
      return fail(EngineFault::InvalidInstrument);
    }

    const book::ApplyResult applied = books_[event.instrument_id].apply(event);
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
    if (!intent.has_value()) return true;
    ++stats_.signals;
    return execute_pair(*intent, event.ts_recv);
  }

  [[nodiscard]] const Stats& stats() const noexcept { return stats_; }
  [[nodiscard]] EngineFault fault() const noexcept { return fault_; }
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

    const auto first_result =
        oms_.submit(std::move(first_auth), first_market, now, risk_);
    if (first_result != exec::PaperOms<MaxReports>::SubmitResult::Filled) {
      risk_.release(second_auth);
      ++stats_.leg_failures;
      return fail(EngineFault::LegExecutionFailure);
    }
    const auto second_result =
        oms_.submit(std::move(second_auth), second_market, now, risk_);
    if (second_result != exec::PaperOms<MaxReports>::SubmitResult::Filled) {
      ++stats_.leg_failures;
      return fail(EngineFault::LegExecutionFailure);
    }
    ++stats_.completed_pairs;
    return true;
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
  exec::PaperOms<MaxReports> oms_{};
  LatencyRecorder<4096> event_latency_{};
  Stats stats_{};
  EngineFault fault_{EngineFault::None};
  InstrumentId near_{};
  InstrumentId far_{1};
};

[[nodiscard]] constexpr const char* engine_fault_name(EngineFault fault) noexcept {
  switch (fault) {
    case EngineFault::None: return "none";
    case EngineFault::InvalidInstrument: return "invalid_instrument";
    case EngineFault::BookRejected: return "book_rejected";
    case EngineFault::LegExecutionFailure: return "leg_execution_failure";
  }
  return "unknown";
}

}  // namespace usfq::engine
