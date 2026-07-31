// SPDX-License-Identifier: MIT
// Deterministic IOC paper OMS. Only accepts RiskGateway::Authorization.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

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
    InvalidDepth,
  };

  // `sweep` is the crossing side's depth, best-first (asks for a buy, bids for a
  // sell). When empty the fill uses only the top-of-book touch — byte-identical to the
  // prior behavior. When provided, a marketable order walks the levels up to its limit
  // price, so an order larger than the touch consumes depth at progressively worse
  // prices and fills at the volume-weighted average.
  [[nodiscard]] SubmitResult submit(RiskGateway::Authorization authorization,
                                    const book::Bbo& market, Nanos now,
                                    RiskGateway& risk,
                                    std::span<const book::Level> sweep = {}) noexcept {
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

    // Levels to consume, best-first. Fall back to the single top-of-book touch when
    // the caller supplies no depth.
    std::array<book::Level, 1> touch_only{};
    std::span<const book::Level> levels = sweep;
    if (levels.empty()) {
      const book::Level& touch = order.side == Side::Bid ? market.ask : market.bid;
      touch_only[0] = touch;
      levels = touch.present() ? std::span<const book::Level>{touch_only}
                               : std::span<const book::Level>{};
    } else if (!valid_sweep(order, market, levels)) {
      risk.release(authorization);
      return SubmitResult::InvalidDepth;
    }

    Qty remaining = order.qty;
    Qty fill_qty = 0;
    __int128 fill_cash = 0;  // Σ level.price · consumed, on the fill side
    for (const book::Level& level : levels) {
      if (remaining <= 0 || !level.present()) break;
      const bool acceptable =
          order.side == Side::Bid ? order.limit_price >= level.price
                                  : order.limit_price <= level.price;
      if (!acceptable) break;  // best-first: once a level is unacceptable, so are the rest
      const Qty take = remaining < level.qty ? remaining : level.qty;
      fill_qty += take;
      fill_cash += static_cast<__int128>(level.price) * take;
      remaining -= take;
    }
    const Qty unfilled = order.qty - fill_qty;

    if (fill_qty > 0) {
      risk.on_fill(order, fill_qty);
      cash_[order.instrument_id] +=
          order.side == Side::Bid ? -fill_cash : fill_cash;
      commission_raw_ +=
          static_cast<__int128>(commission_per_contract_) * fill_qty;
      slippage_raw_ += static_cast<__int128>(slippage_per_contract_) * fill_qty;
    }
    risk.close(order, unfilled);
    authorization.invalidate();

    ExecutionReport report;
    report.client_order_id = order.client_order_id;
    report.ts = now;
    report.fill_price =
        fill_qty > 0 ? static_cast<Price>(fill_cash / fill_qty) : kNullPrice;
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
  [[nodiscard]] static bool valid_sweep(
      const OrderRequest& order, const book::Bbo& market,
      std::span<const book::Level> levels) noexcept {
    if (levels.empty()) return false;
    const book::Level& touch =
        order.side == Side::Bid ? market.ask : market.bid;
    if (!touch.present() || !levels.front().present() ||
        levels.front().price != touch.price ||
        levels.front().qty != touch.qty) {
      return false;
    }
    Price previous = levels.front().price;
    for (std::size_t index = 1; index < levels.size(); ++index) {
      const book::Level& level = levels[index];
      if (!level.present()) return false;
      const bool strictly_worse =
          order.side == Side::Bid ? level.price > previous
                                  : level.price < previous;
      if (!strictly_worse) return false;
      previous = level.price;
    }
    return true;
  }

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
