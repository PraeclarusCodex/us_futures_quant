// SPDX-License-Identifier: MIT
// usfq — US Futures Quant · validated risk-limit derivation
//
// WHAT / NE: Compose per-instrument risk limits from validated contract reference
// data instead of hand-copied tick sizes, and convert a dollar loss budget into the
// engine's raw P&L units. Kept out of instrument_ref.hpp so that header stays a pure
// dependency-light leaf; the coupling to the risk gateway lives here.
//
// @why  A tick size copied by hand into a config is a silent-error risk; deriving it
//       from the reference removes that class of mistake. Exposure caps and the price
//       collar are risk-appetite choices the operator supplies — they are not
//       reference facts, so they stay explicit parameters.
#pragma once

#include <cstdint>

#include "usfq/exec/risk_gateway.hpp"
#include "usfq/ref/instrument_ref.hpp"

namespace usfq::ref {

//! Build per-instrument risk limits with the tick size taken from validated
//! reference data. The operator supplies the exposure caps and collar width.
[[nodiscard]] inline exec::InstrumentRiskLimits make_risk_limits(
    const ContractSpec& spec, Qty max_order_qty, Qty max_abs_position,
    std::uint32_t price_collar_ticks) noexcept {
  return exec::InstrumentRiskLimits{
      .tick_size = spec.tick_raw,
      .max_order_qty = max_order_qty,
      .max_abs_position = max_abs_position,
      .price_collar_ticks = price_collar_ticks,
  };
}

//! Convert a dollar loss budget (in USD cents) into the raw marked-P&L units the risk
//! gateway compares against `max_daily_loss`. Inverse of `pnl_raw_to_cents`:
//! raw = cents · price_scale / point_value_cents. Returns 0 for a non-positive point
//! value so a misconfigured spec fails safe rather than producing a huge limit.
[[nodiscard]] inline std::int64_t daily_loss_raw_from_cents(
    const ContractSpec& spec, std::int64_t loss_budget_cents) noexcept {
  if (spec.point_value_cents <= 0 || loss_budget_cents < 0) return 0;
  return static_cast<std::int64_t>(static_cast<__int128>(loss_budget_cents) *
                                   kDbnPriceScale / spec.point_value_cents);
}

}  // namespace usfq::ref
