// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <type_traits>

#include "usfq/core/types.hpp"

namespace usfq::exec {

enum class TimeInForce : std::uint8_t {
  ImmediateOrCancel = 0,
  GoodTillCancelled,
};

struct OrderRequest {
  std::uint64_t client_order_id{};
  Nanos created_ts{};
  Price limit_price{};
  Qty qty{};
  InstrumentId instrument_id{};
  Side side{Side::Bid};  // Bid = buy, Ask = sell.
  TimeInForce tif{TimeInForce::ImmediateOrCancel};
};

enum class OrderState : std::uint8_t {
  Rejected = 0,
  Cancelled,
  Filled,
  PartiallyFilledCancelled,
};

struct ExecutionReport {
  std::uint64_t client_order_id{};
  Nanos ts{};
  Price fill_price{kNullPrice};
  Qty requested_qty{};
  Qty filled_qty{};
  InstrumentId instrument_id{};
  Side side{Side::Bid};
  OrderState state{OrderState::Rejected};
};

static_assert(std::is_trivially_copyable_v<OrderRequest>);
static_assert(std::is_trivially_copyable_v<ExecutionReport>);

}  // namespace usfq::exec
