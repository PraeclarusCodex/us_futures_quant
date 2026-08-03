// SPDX-License-Identifier: MIT
// Bridge: the engine's native order type <-> the IB TWS order message.
//
// WHAT / NE: The engine speaks `exec::OrderRequest` — an integer 1e-9 price, a `Side`, a
// `Qty`, an `InstrumentId`. The IB adapter speaks `broker::ib::OrderRequest` — string
// contract fields and a pre-formatted decimal price. This header is the pure, I/O-free
// translation between them, plus the inverse (parse a broker fill price string back into
// the engine's 1e-9 raw scale so a live fill becomes an `exec::ExecutionReport`).
//
// @why  Until now the two halves were disconnected: the engine's OrderRequest never
//       reached the real broker, and the broker round-trip (usfq_ib_order) hand-built IB
//       strings. This makes the engine's own order/report types drive the live paper
//       broker. Kept pure and integer-only (no floating point) so it is known-answer
//       tested offline (tests/ib_order_bridge_test.cpp); the socket sink is a thin shell
//       over it. It maps ONLY outright MKT/LMT orders on one contract — the engine's shape.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "usfq/broker/ib_orders.hpp"
#include "usfq/broker/ib_wire.hpp"
#include "usfq/core/types.hpp"
#include "usfq/exec/order.hpp"
#include "usfq/ref/instrument_ref.hpp"

namespace usfq::broker::ib {

//! The contract-routing fields the engine's OrderRequest does not carry (it only knows an
//! integer InstrumentId). The operator supplies the concrete listed contract to trade.
struct ContractRoute {
  std::string month{};             // lastTradeDateOrContractMonth, e.g. "202609"
  std::string exchange{"CME"};     // CME equity-index futures route here
  std::string currency{"USD"};
  std::string sec_type{"FUT"};
};

//! Map the engine's IOC action side to the IB action verb. Side::None is not tradeable and
//! yields an empty action (the caller must reject it before sending).
[[nodiscard]] inline std::string ib_action(Side side) {
  if (side == Side::Bid) return "BUY";
  if (side == Side::Ask) return "SELL";
  return "";
}

// Translate one engine order into the IB PLACE_ORDER inputs. A sentinel limit price
// (kNullPrice) becomes a market order (empty lmtPrice); any other price becomes a LMT at
// that price, rounded to the instrument tick and formatted with no floating point. The
// engine's orders are marketable IOC limits, so they map to price-protected LMT orders.
[[nodiscard]] inline OrderRequest to_ib_order(const exec::OrderRequest& order,
                                              const ref::ContractSpec& spec,
                                              const ContractRoute& route,
                                              long long ib_order_id) {
  OrderRequest out;
  out.order_id = ib_order_id;
  out.symbol = std::string(spec.root);
  out.sec_type = route.sec_type;
  out.last_trade = route.month;
  out.exchange = route.exchange;
  out.currency = route.currency;
  out.action = ib_action(order.side);
  out.quantity = static_cast<long long>(order.qty);
  if (order.limit_price == kNullPrice) {
    out.order_type = "MKT";
    out.lmt_price = "";
  } else {
    out.order_type = "LMT";
    out.lmt_price = format_price_raw(order.limit_price, spec.tick_raw);
  }
  return out;
}

// Parse a broker decimal price string (e.g. "7559.5", "-12.25", "5000") into the engine's
// 1e-9 raw fixed-point scale, integer-only (no floating point), then round to the tick so a
// reported average never lands sub-tick. Returns kNullPrice if the string is not a number
// (empty, or a non-digit where a digit is required) so a bad fill parses fail-closed.
[[nodiscard]] inline Price ib_price_raw_from_string(std::string_view text,
                                                    Price tick_raw) {
  std::size_t i = 0;
  bool negative = false;
  if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
    negative = text[i] == '-';
    ++i;
  }
  bool saw_digit = false;
  std::int64_t whole = 0;
  for (; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) {
    whole = whole * 10 + (text[i] - '0');
    saw_digit = true;
  }
  std::int64_t frac = 0;              // fractional part scaled to 9 digits (1e-9)
  std::int64_t frac_scale = ref::kDbnPriceScale;  // 1e9
  if (i < text.size() && text[i] == '.') {
    ++i;
    for (; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) {
      saw_digit = true;
      if (frac_scale > 1) {           // keep at most 9 fractional digits; ignore the rest
        frac_scale /= 10;
        frac += (text[i] - '0') * frac_scale;
      }
    }
  }
  if (!saw_digit) return kNullPrice;  // no numeric content
  const std::int64_t raw = whole * ref::kDbnPriceScale + frac;
  const Price signed_raw = negative ? -raw : raw;
  return ref::round_to_tick(signed_raw, tick_raw);
}

}  // namespace usfq::broker::ib
