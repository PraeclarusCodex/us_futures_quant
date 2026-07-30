// SPDX-License-Identifier: MIT
// Deterministic IOC paper OMS. Only accepts RiskGateway::Authorization.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "usfq/exec/risk_gateway.hpp"

namespace usfq::exec {

template <std::size_t MaxReports = 4096>
class PaperOms {
 public:
  enum class SubmitResult : std::uint8_t {
    Filled = 0,
    PartiallyFilledCancelled,
    Cancelled,
    RiskRejected,
    UnsupportedTimeInForce,
    ReportCapacityExceeded,
  };

  [[nodiscard]] SubmitResult submit(RiskGateway::Authorization authorization,
                                    const book::Bbo& market, Nanos now,
                                    RiskGateway& risk) noexcept {
    if (!authorization.allowed()) {
      ++risk_rejected_;
      return SubmitResult::RiskRejected;
    }
    const OrderRequest& order = authorization.order();
    if (order.tif != TimeInForce::ImmediateOrCancel) {
      risk.release(authorization);
      return SubmitResult::UnsupportedTimeInForce;
    }
    if (report_count_ >= MaxReports) {
      risk.release(authorization);
      return SubmitResult::ReportCapacityExceeded;
    }

    const book::Level& touch = order.side == Side::Bid ? market.ask : market.bid;
    const bool marketable = touch.present() &&
        ((order.side == Side::Bid && order.limit_price >= touch.price) ||
         (order.side == Side::Ask && order.limit_price <= touch.price));
    const Qty fill_qty = marketable ? (order.qty < touch.qty ? order.qty : touch.qty) : 0;
    const Qty unfilled = order.qty - fill_qty;

    if (fill_qty > 0) {
      risk.on_fill(order, fill_qty);
      const __int128 cash_delta = static_cast<__int128>(touch.price) * fill_qty;
      cash_[order.instrument_id] +=
          order.side == Side::Bid ? -cash_delta : cash_delta;
      commission_raw_ +=
          static_cast<__int128>(commission_per_contract_) * fill_qty;
      slippage_raw_ += static_cast<__int128>(slippage_per_contract_) * fill_qty;
    }
    risk.close(order, unfilled);
    authorization.invalidate();

    ExecutionReport report;
    report.client_order_id = order.client_order_id;
    report.ts = now;
    report.fill_price = fill_qty > 0 ? touch.price : kNullPrice;
    report.requested_qty = order.qty;
    report.filled_qty = fill_qty;
    report.instrument_id = order.instrument_id;
    report.side = order.side;
    if (fill_qty == order.qty) {
      report.state = OrderState::Filled;
    } else if (fill_qty > 0) {
      report.state = OrderState::PartiallyFilledCancelled;
    } else {
      report.state = OrderState::Cancelled;
    }
    reports_[report_count_++] = report;
    update_marked_pnl(risk);

    if (report.state == OrderState::Filled) return SubmitResult::Filled;
    if (report.state == OrderState::PartiallyFilledCancelled) {
      return SubmitResult::PartiallyFilledCancelled;
    }
    return SubmitResult::Cancelled;
  }

  // Per-contract, per-fill commission in raw P&L units. Set once at construction
  // time (frictionless by default). Applies to every subsequent fill.
  void set_commission_per_contract(Price commission) noexcept {
    commission_per_contract_ = commission < 0 ? 0 : commission;
  }
  [[nodiscard]] std::int64_t commission_raw() const noexcept {
    if (commission_raw_ > std::numeric_limits<std::int64_t>::max()) {
      return std::numeric_limits<std::int64_t>::max();
    }
    return static_cast<std::int64_t>(commission_raw_);
  }

  // Per-contract adverse slippage in raw P&L units, charged on every fill.
  void set_slippage_per_contract(Price slippage) noexcept {
    slippage_per_contract_ = slippage < 0 ? 0 : slippage;
  }
  [[nodiscard]] std::int64_t slippage_raw() const noexcept {
    if (slippage_raw_ > std::numeric_limits<std::int64_t>::max()) {
      return std::numeric_limits<std::int64_t>::max();
    }
    return static_cast<std::int64_t>(slippage_raw_);
  }

  void mark(InstrumentId instrument, Price mid, RiskGateway& risk) noexcept {
    if (instrument < kMaxRiskInstruments) marks_[instrument] = mid;
    update_marked_pnl(risk);
  }

  [[nodiscard]] std::size_t report_count() const noexcept { return report_count_; }
  [[nodiscard]] const ExecutionReport& report(std::size_t index) const noexcept {
    return reports_[index];
  }
  [[nodiscard]] std::uint64_t risk_rejected() const noexcept { return risk_rejected_; }
  [[nodiscard]] std::int64_t marked_pnl(const RiskGateway& risk) const noexcept {
    __int128 total = -commission_raw_ - slippage_raw_;
    for (std::size_t i = 0; i < kMaxRiskInstruments; ++i) {
      total += cash_[i];
      if (marks_[i] != kNullPrice) {
        total += static_cast<__int128>(risk.position(static_cast<InstrumentId>(i))) *
                 marks_[i];
      }
    }
    if (total > std::numeric_limits<std::int64_t>::max()) {
      return std::numeric_limits<std::int64_t>::max();
    }
    if (total < std::numeric_limits<std::int64_t>::min()) {
      return std::numeric_limits<std::int64_t>::min();
    }
    return static_cast<std::int64_t>(total);
  }

 private:
  void update_marked_pnl(RiskGateway& risk) noexcept {
    risk.update_marked_pnl(marked_pnl(risk));
  }

  std::array<ExecutionReport, MaxReports> reports_{};
  std::array<__int128, kMaxRiskInstruments> cash_{};
  __int128 commission_raw_{};
  __int128 slippage_raw_{};
  Price commission_per_contract_{};
  Price slippage_per_contract_{};
  std::array<Price, kMaxRiskInstruments> marks_ = [] {
    std::array<Price, kMaxRiskInstruments> result{};
    result.fill(kNullPrice);
    return result;
  }();
  std::size_t report_count_{};
  std::uint64_t risk_rejected_{};
};

}  // namespace usfq::exec
