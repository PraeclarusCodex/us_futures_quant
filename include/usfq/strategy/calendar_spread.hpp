// SPDX-License-Identifier: MIT
// Deterministic two-contract spread example. Parameters must be researched offline.
#pragma once

#include <optional>

#include "usfq/book/mbo_book.hpp"
#include "usfq/exec/order.hpp"

namespace usfq::strategy {

struct CalendarSpreadConfig {
  InstrumentId near_instrument{};
  InstrumentId far_instrument{1};
  Price fair_spread{};
  Price entry_threshold{};
  Price exit_threshold{};
  Qty order_qty{1};
};

struct SpreadIntent {
  exec::OrderRequest first{};
  exec::OrderRequest second{};
  bool is_exit{};
};

class CalendarSpreadStrategy {
 public:
  explicit CalendarSpreadStrategy(CalendarSpreadConfig config) noexcept
      : config_(config) {}

  [[nodiscard]] std::optional<SpreadIntent> evaluate(
      const book::Bbo& near_market, const book::Bbo& far_market,
      Qty near_position, Qty far_position, Nanos now) noexcept {
    if (!near_market.two_sided() || near_market.crossed() ||
        !far_market.two_sided() || far_market.crossed()) {
      return std::nullopt;
    }
    const __int128 spread =
        static_cast<__int128>(far_market.mid()) - near_market.mid();
    const __int128 deviation = spread - config_.fair_spread;

    if (near_position == 0 && far_position == 0) {
      if (deviation >= config_.entry_threshold) {
        // Rich far contract: buy near, sell far.
        return pair(now, Side::Bid, near_market.ask.price, config_.near_instrument,
                    Side::Ask, far_market.bid.price, config_.far_instrument, false);
      }
      if (deviation <= -config_.entry_threshold) {
        // Cheap far contract: buy far, sell near.
        return pair(now, Side::Bid, far_market.ask.price, config_.far_instrument,
                    Side::Ask, near_market.bid.price, config_.near_instrument, false);
      }
      return std::nullopt;
    }

    const __int128 absolute_deviation = deviation < 0 ? -deviation : deviation;
    if (absolute_deviation > config_.exit_threshold) return std::nullopt;
    if (static_cast<__int128>(near_position) == -static_cast<__int128>(far_position) &&
        near_position != 0) {
      if (near_position > 0) {
        return pair(now, Side::Ask, near_market.bid.price, config_.near_instrument,
                    Side::Bid, far_market.ask.price, config_.far_instrument, true);
      }
      return pair(now, Side::Ask, far_market.bid.price, config_.far_instrument,
                  Side::Bid, near_market.ask.price, config_.near_instrument, true);
    }
    return std::nullopt;
  }

 private:
  [[nodiscard]] std::optional<SpreadIntent> pair(
      Nanos now, Side first_side, Price first_price, InstrumentId first_instrument,
      Side second_side, Price second_price, InstrumentId second_instrument,
      bool is_exit) noexcept {
    const std::uint64_t first_id = next_client_order_id_++;
    const std::uint64_t second_id = next_client_order_id_++;
    return SpreadIntent{
        exec::OrderRequest{first_id, now, first_price, config_.order_qty,
                           first_instrument, first_side,
                           exec::TimeInForce::ImmediateOrCancel},
        exec::OrderRequest{second_id, now, second_price, config_.order_qty,
                           second_instrument, second_side,
                           exec::TimeInForce::ImmediateOrCancel},
        is_exit};
  }

  CalendarSpreadConfig config_;
  std::uint64_t next_client_order_id_{1};
};

}  // namespace usfq::strategy
