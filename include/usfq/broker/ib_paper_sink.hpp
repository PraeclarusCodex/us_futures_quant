// SPDX-License-Identifier: MIT
// Live paper order sink: routes an engine `exec::OrderRequest` to a real IB PAPER account
// and returns the fill as an engine `exec::ExecutionReport`.
//
// WHAT / NE: This is the seam that lets an order the engine authorized reach a real broker
// instead of the in-repo PaperOms simulator. It translates via the pure, tested bridge
// (ib_order_bridge.hpp), sends over the tested socket client (ib_paper_client.hpp), waits
// for the fill, and rebuilds the engine's own ExecutionReport from the broker's report.
//
// FAIL-CLOSED, by construction — this can move real (paper) size, so every guard defaults
// to refusing:
//   * the connected account must be a paper (DU*) account (checked here AND in the client);
//   * a hard per-session ORDER BUDGET caps how many live orders can be sent (a runaway
//     strategy cannot spam the broker);
//   * a per-order QUANTITY cap bounds each order's size;
//   * Side::None / non-positive qty are rejected.
// It never unlocks live and never touches a non-paper account. The engine still has no
// edge (verdict NO-TRADE); this validates the order transport, not any profitability.
//
// @why  The socket I/O here is a thin shell over already-tested pure code, matching the
//       repo's ethos (ib_paper_client.hpp is the same shape). The translation and price
//       math are unit-tested; the only untested surface is the syscalls in the client.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "usfq/broker/ib_order_bridge.hpp"
#include "usfq/broker/ib_paper_client.hpp"
#include "usfq/core/types.hpp"
#include "usfq/exec/order.hpp"
#include "usfq/ref/instrument_ref.hpp"

namespace usfq::broker::ib {

//! Fail-closed budget for a live paper session. Defaults are intentionally small.
struct SinkConfig {
  std::size_t max_orders{8};   // hard cap on live orders sent this session
  Qty max_qty{5};              // hard cap on contracts per order
  int fill_timeout_ms{20000};  // how long to wait for a Filled status per order
};

//! Adapts a connected IbPaperClient to the engine's order type, one order at a time.
//! Not thread-safe; drive it from one thread (the client is single-threaded too).
class IbPaperOrderSink {
 public:
  enum class Status : std::uint8_t {
    Filled = 0,       // order filled; report.state == Filled, fill_price/filled_qty set
    NotFilled,        // sent but no Filled status before the timeout
    NotPaperAccount,  // fail-closed: the connected account is not a DU* paper account
    BudgetExceeded,   // fail-closed: the per-session order budget is exhausted
    QtyExceeded,      // fail-closed: order qty above the per-order cap
    InvalidOrder,     // qty <= 0 or Side::None
    SendFailed,       // the socket send failed (or the client refused as non-paper)
  };

  struct Result {
    Status status{Status::NotFilled};
    exec::ExecutionReport report{};  // engine-native report, always populated
    long long ib_order_id{};         // the IB orderId used (0 if none was allocated)
  };

  IbPaperOrderSink(IbPaperClient& client, ref::ContractSpec spec, ContractRoute route,
                   long long first_order_id, SinkConfig config = {}) noexcept
      : client_(client), spec_(spec), route_(std::move(route)),
        next_id_(first_order_id), config_(config) {}

  // Route one engine order to the live paper broker. Returns a Result whose report is the
  // engine's ExecutionReport: Filled (with the real avg price parsed back to 1e-9 raw) on
  // success, Cancelled/Rejected otherwise. Guards are checked before anything is sent.
  [[nodiscard]] Result submit(const exec::OrderRequest& order) {
    Result out;
    out.report = make_report(order, exec::OrderState::Rejected, kNullPrice, 0);
    if (!client_.all_accounts_paper()) {
      out.status = Status::NotPaperAccount;
      return out;
    }
    if (order.side == Side::None || order.qty <= 0) {
      out.status = Status::InvalidOrder;
      return out;
    }
    if (order.qty > config_.max_qty) {
      out.status = Status::QtyExceeded;
      return out;
    }
    if (orders_sent_ >= config_.max_orders) {
      out.status = Status::BudgetExceeded;
      return out;
    }

    const long long id = next_id_++;
    out.ib_order_id = id;
    ++orders_sent_;  // an attempt consumes budget (conservative / fail-closed)
    const OrderRequest ib_order = to_ib_order(order, spec_, route_, id);
    if (!client_.place_order(ib_order)) {
      out.status = Status::SendFailed;
      return out;
    }

    const bool filled =
        client_.wait_order_status(id, "Filled", config_.fill_timeout_ms);
    const OrderState* state = client_.order_state(id);
    if (!filled || state == nullptr) {
      out.status = Status::NotFilled;
      out.report = make_report(order, exec::OrderState::Cancelled, kNullPrice, 0);
      return out;
    }
    const Qty filled_qty = parse_qty(state->filled);
    const Price fill_price = ib_price_raw_from_string(state->avg_price, spec_.tick_raw);
    out.report = make_report(order, exec::OrderState::Filled, fill_price, filled_qty);
    out.status = Status::Filled;
    return out;
  }

  [[nodiscard]] std::size_t orders_sent() const noexcept { return orders_sent_; }
  [[nodiscard]] long long next_order_id() const noexcept { return next_id_; }
  //! Keep the IB orderId sequence monotonic when several sinks share one connection
  //! (e.g. the two legs of a calendar spread on different contract months).
  void set_next_order_id(long long id) noexcept { next_id_ = id; }

 private:
  [[nodiscard]] exec::ExecutionReport make_report(const exec::OrderRequest& order,
                                                  exec::OrderState state,
                                                  Price fill_price,
                                                  Qty filled_qty) const noexcept {
    exec::ExecutionReport report;
    report.client_order_id = order.client_order_id;
    report.ts = order.created_ts;
    report.fill_price = fill_price;
    report.requested_qty = order.qty;
    report.filled_qty = filled_qty;
    report.instrument_id = order.instrument_id;
    report.side = order.side;
    report.state = state;
    return report;
  }

  [[nodiscard]] static Qty parse_qty(std::string_view text) noexcept {
    Qty value = 0;
    for (char c : text) {
      if (c < '0' || c > '9') break;  // stop at a '.' or end (IB futures fill is integer)
      value = value * 10 + (c - '0');
    }
    return value;
  }

  IbPaperClient& client_;
  ref::ContractSpec spec_;
  ContractRoute route_;
  long long next_id_;
  SinkConfig config_;
  std::size_t orders_sent_{};
};

[[nodiscard]] constexpr const char* sink_status_name(
    IbPaperOrderSink::Status status) noexcept {
  switch (status) {
    case IbPaperOrderSink::Status::Filled: return "filled";
    case IbPaperOrderSink::Status::NotFilled: return "not_filled";
    case IbPaperOrderSink::Status::NotPaperAccount: return "not_paper_account";
    case IbPaperOrderSink::Status::BudgetExceeded: return "budget_exceeded";
    case IbPaperOrderSink::Status::QtyExceeded: return "qty_exceeded";
    case IbPaperOrderSink::Status::InvalidOrder: return "invalid_order";
    case IbPaperOrderSink::Status::SendFailed: return "send_failed";
  }
  return "unknown";
}

}  // namespace usfq::broker::ib
