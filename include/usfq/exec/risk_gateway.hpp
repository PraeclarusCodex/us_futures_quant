// SPDX-License-Identifier: MIT
// Mandatory pre-trade choke point. Strategy code cannot construct an authorization.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "usfq/book/mbo_book.hpp"
#include "usfq/exec/order.hpp"

namespace usfq::exec {

inline constexpr std::size_t kMaxRiskInstruments = 64;
inline constexpr std::size_t kRateHistoryCapacity = 4096;

template <std::size_t MaxReports>
class PaperOms;

template <std::size_t MaxOrders>
class OrderManager;

enum class RiskReject : std::uint8_t {
  None = 0,
  KillSwitch,
  InvalidInstrument,
  InvalidOrder,
  MarketNotReady,
  StaleMarket,
  PriceCollar,
  MaxOrderQty,
  MaxPosition,
  MaxOpenOrders,
  OrderRate,
  DailyLoss,
  NotReduceOnly,
};

struct InstrumentRiskLimits {
  Price tick_size{};
  Qty max_order_qty{};
  Qty max_abs_position{};
  std::uint32_t price_collar_ticks{};
};

struct RiskConfig {
  std::array<InstrumentRiskLimits, kMaxRiskInstruments> instruments{};
  Nanos max_market_age_ns{1'000'000'000};
  std::uint32_t max_open_orders{32};
  std::uint32_t max_orders_per_second{1000};
  std::int64_t max_daily_loss{std::numeric_limits<std::int64_t>::max()};
  // Per-contract, per-fill execution cost in raw P&L units (price-scale · point
  // value). 0 = frictionless. Derive it from a real all-in commission with
  // usfq::ref::commission_raw_from_cents so marked P&L is net of fees.
  Price commission_per_contract{};
  // Per-contract adverse slippage/impact in raw P&L units, charged on every fill on
  // top of the observed depth-consumption price. 0 = no extra synthetic slippage.
  Price slippage_per_contract{};
  // Feed->action latency in nanoseconds: the delay between a strategy decision and
  // the order (resp. cancel) reaching the matching engine. 0 = instantaneous, which
  // is byte-identical to the zero-latency baseline. Non-zero makes a marketable order
  // fill against the book as of decision + latency, so adverse selection can only
  // worsen fills, never improve them.
  Nanos feed_to_order_latency_ns{};
  Nanos feed_to_cancel_latency_ns{};
};

class RiskGateway {
 public:
  class Authorization {
   public:
    Authorization(const Authorization&) = delete;
    Authorization& operator=(const Authorization&) = delete;
    Authorization(Authorization&& other) noexcept
        : reason_(other.reason_), order_(other.order_), active_(other.active_) {
      other.active_ = false;
    }
    Authorization& operator=(Authorization&&) = delete;

    [[nodiscard]] bool allowed() const noexcept {
      return active_ && reason_ == RiskReject::None;
    }
    [[nodiscard]] RiskReject reason() const noexcept { return reason_; }
    [[nodiscard]] const OrderRequest& order() const noexcept { return order_; }

   private:
    friend class RiskGateway;
    template <std::size_t>
    friend class PaperOms;
    template <std::size_t>
    friend class OrderManager;

    Authorization(RiskReject reason, const OrderRequest& order) noexcept
        : reason_(reason), order_(order), active_(reason == RiskReject::None) {}
    void invalidate() noexcept { active_ = false; }

    RiskReject reason_;
    OrderRequest order_;
    bool active_;
  };

  explicit RiskGateway(RiskConfig config) noexcept : config_(config) {}

  [[nodiscard]] Authorization authorize(const OrderRequest& order,
                                        const book::Bbo& market,
                                        Nanos market_ts,
                                        Nanos now) noexcept {
    const RiskReject reason = check(order, market, market_ts, now);
    if (reason != RiskReject::None) {
      ++rejections_[static_cast<std::size_t>(reason)];
      return Authorization{reason, order};
    }

    const std::size_t instrument = order.instrument_id;
    if (order.side == Side::Bid) working_buy_[instrument] += order.qty;
    else working_sell_[instrument] += order.qty;
    ++open_orders_;
    record_rate(now);
    return Authorization{RiskReject::None, order};
  }

  // Emergency flattening path. It may operate after a kill/daily-loss breach,
  // but it can only reduce an existing absolute position and still enforces
  // instrument, quantity, freshness, market, and collar validity.
  [[nodiscard]] Authorization authorize_reduce_only(
      const OrderRequest& order, const book::Bbo& market, Nanos market_ts,
      Nanos now) noexcept {
    const RiskReject reason =
        check_reduce_only(order, market, market_ts, now);
    if (reason != RiskReject::None) {
      ++rejections_[static_cast<std::size_t>(reason)];
      return Authorization{reason, order};
    }
    const std::size_t instrument = order.instrument_id;
    if (order.side == Side::Bid) working_buy_[instrument] += order.qty;
    else working_sell_[instrument] += order.qty;
    ++open_orders_;
    return Authorization{RiskReject::None, order};
  }

  // Releases an approved request that did not reach the OMS.
  void release(Authorization& authorization) noexcept {
    if (!authorization.allowed()) return;
    release_working(authorization.order(), authorization.order().qty);
    authorization.invalidate();
  }

  void kill() noexcept { killed_ = true; }
  [[nodiscard]] bool killed() const noexcept { return killed_; }
  [[nodiscard]] Qty position(InstrumentId instrument) const noexcept {
    return instrument < kMaxRiskInstruments ? positions_[instrument] : 0;
  }
  [[nodiscard]] std::uint32_t open_orders() const noexcept { return open_orders_; }
  [[nodiscard]] std::int64_t marked_pnl() const noexcept { return marked_pnl_; }
  [[nodiscard]] std::uint64_t rejection_count(RiskReject reason) const noexcept {
    return rejections_[static_cast<std::size_t>(reason)];
  }

 private:
  template <std::size_t>
  friend class PaperOms;
  template <std::size_t>
  friend class OrderManager;

  // A fill turns reserved working quantity into position.
  void on_fill(const OrderRequest& order, Qty fill_qty) noexcept {
    if (fill_qty <= 0) return;
    const std::size_t instrument = order.instrument_id;
    if (order.side == Side::Bid) {
      working_buy_[instrument] -= fill_qty;
      positions_[instrument] += fill_qty;
    } else {
      working_sell_[instrument] -= fill_qty;
      positions_[instrument] -= fill_qty;
    }
  }

  // The OMS calls this once for any unfilled IOC remainder, or with zero after a
  // complete fill so the open-order count still closes.
  void close(const OrderRequest& order, Qty unfilled_qty) noexcept {
    if (unfilled_qty > 0) {
      const std::size_t instrument = order.instrument_id;
      if (order.side == Side::Bid) working_buy_[instrument] -= unfilled_qty;
      else working_sell_[instrument] -= unfilled_qty;
    }
    if (open_orders_ > 0) --open_orders_;
  }

  void update_marked_pnl(std::int64_t pnl) noexcept {
    marked_pnl_ = pnl;
    if (pnl <= -config_.max_daily_loss) kill();
  }

  // Startup-only broker truth replacement. Kept private so strategy code cannot
  // manufacture positions or working exposure.
  [[nodiscard]] bool reconcile_state(
      const std::array<Qty, kMaxRiskInstruments>& positions,
      const std::array<Qty, kMaxRiskInstruments>& working_buy,
      const std::array<Qty, kMaxRiskInstruments>& working_sell,
      std::uint32_t open_orders) noexcept {
    if (open_orders > config_.max_open_orders) return false;
    for (std::size_t i = 0; i < kMaxRiskInstruments; ++i) {
      if (working_buy[i] < 0 || working_sell[i] < 0) return false;
      const InstrumentRiskLimits& limits = config_.instruments[i];
      const bool has_exposure =
          positions[i] != 0 || working_buy[i] != 0 || working_sell[i] != 0;
      if (has_exposure &&
          (limits.tick_size <= 0 || limits.max_order_qty <= 0 ||
           limits.max_abs_position <= 0)) {
        return false;
      }
      const __int128 long_case =
          static_cast<__int128>(positions[i]) + working_buy[i];
      const __int128 short_case =
          static_cast<__int128>(positions[i]) - working_sell[i];
      if (long_case > limits.max_abs_position ||
          short_case < -static_cast<__int128>(limits.max_abs_position)) {
        return false;
      }
    }
    positions_ = positions;
    working_buy_ = working_buy;
    working_sell_ = working_sell;
    open_orders_ = open_orders;
    return true;
  }

  [[nodiscard]] RiskReject check(const OrderRequest& order, const book::Bbo& market,
                                 Nanos market_ts, Nanos now) noexcept {
    if (killed_) return RiskReject::KillSwitch;
    if (marked_pnl_ <= -config_.max_daily_loss) {
      killed_ = true;
      return RiskReject::DailyLoss;
    }
    if (order.instrument_id >= kMaxRiskInstruments) {
      return RiskReject::InvalidInstrument;
    }
    if (order.client_order_id == 0 || order.qty <= 0 ||
        order.side == Side::None ||
        order.limit_price == kNullPrice ||
        (order.tif != TimeInForce::ImmediateOrCancel &&
         order.tif != TimeInForce::GoodTillCancelled)) {
      return RiskReject::InvalidOrder;
    }
    const InstrumentRiskLimits& limits = config_.instruments[order.instrument_id];
    if (limits.tick_size <= 0 || limits.max_order_qty <= 0 ||
        limits.max_abs_position <= 0) {
      return RiskReject::InvalidInstrument;
    }
    if (!market.two_sided() || market.crossed()) return RiskReject::MarketNotReady;
    if (now < order.created_ts || market_ts <= 0 || now < market_ts ||
        now - market_ts > config_.max_market_age_ns) {
      return RiskReject::StaleMarket;
    }
    if (order.qty > limits.max_order_qty) return RiskReject::MaxOrderQty;

    const __int128 collar = static_cast<__int128>(limits.tick_size) *
                            limits.price_collar_ticks;
    const __int128 price = order.limit_price;
    if ((order.side == Side::Bid &&
         price > static_cast<__int128>(market.ask.price) + collar) ||
        (order.side == Side::Ask &&
         price < static_cast<__int128>(market.bid.price) - collar)) {
      return RiskReject::PriceCollar;
    }

    const std::size_t instrument = order.instrument_id;
    const __int128 long_case =
        static_cast<__int128>(positions_[instrument]) + working_buy_[instrument] +
        (order.side == Side::Bid ? order.qty : 0);
    const __int128 short_case =
        static_cast<__int128>(positions_[instrument]) - working_sell_[instrument] -
        (order.side == Side::Ask ? order.qty : 0);
    if (long_case > limits.max_abs_position ||
        short_case < -limits.max_abs_position) {
      return RiskReject::MaxPosition;
    }
    if (open_orders_ >= config_.max_open_orders) return RiskReject::MaxOpenOrders;
    if (rate_limited(now)) return RiskReject::OrderRate;
    return RiskReject::None;
  }

  [[nodiscard]] RiskReject check_reduce_only(
      const OrderRequest& order, const book::Bbo& market, Nanos market_ts,
      Nanos now) const noexcept {
    if (order.instrument_id >= kMaxRiskInstruments) {
      return RiskReject::InvalidInstrument;
    }
    if (order.client_order_id == 0 || order.qty <= 0 ||
        order.side == Side::None ||
        order.limit_price == kNullPrice ||
        (order.tif != TimeInForce::ImmediateOrCancel &&
         order.tif != TimeInForce::GoodTillCancelled)) {
      return RiskReject::InvalidOrder;
    }
    const InstrumentRiskLimits& limits = config_.instruments[order.instrument_id];
    if (limits.tick_size <= 0 || limits.max_order_qty <= 0 ||
        limits.max_abs_position <= 0) {
      return RiskReject::InvalidInstrument;
    }
    if (!market.two_sided() || market.crossed()) return RiskReject::MarketNotReady;
    if (now < order.created_ts || market_ts <= 0 || now < market_ts ||
        now - market_ts > config_.max_market_age_ns) {
      return RiskReject::StaleMarket;
    }
    if (order.qty > limits.max_order_qty) return RiskReject::MaxOrderQty;

    const __int128 collar = static_cast<__int128>(limits.tick_size) *
                            limits.price_collar_ticks;
    const __int128 price = order.limit_price;
    if ((order.side == Side::Bid &&
         price > static_cast<__int128>(market.ask.price) + collar) ||
        (order.side == Side::Ask &&
         price < static_cast<__int128>(market.bid.price) - collar)) {
      return RiskReject::PriceCollar;
    }

    const __int128 position = positions_[order.instrument_id];
    const __int128 quantity = order.qty;
    const bool reduces_long =
        position > 0 && order.side == Side::Ask && quantity <= position;
    const bool reduces_short =
        position < 0 && order.side == Side::Bid && quantity <= -position;
    return reduces_long || reduces_short ? RiskReject::None
                                         : RiskReject::NotReduceOnly;
  }

  [[nodiscard]] bool rate_limited(Nanos now) noexcept {
    if (config_.max_orders_per_second == 0 ||
        config_.max_orders_per_second > kRateHistoryCapacity) {
      return true;
    }
    const Nanos cutoff = now - 1'000'000'000;
    while (rate_count_ > 0 && rate_history_[rate_head_] <= cutoff) {
      rate_head_ = (rate_head_ + 1) % kRateHistoryCapacity;
      --rate_count_;
    }
    return rate_count_ >= config_.max_orders_per_second;
  }

  void record_rate(Nanos now) noexcept {
    const std::size_t index = (rate_head_ + rate_count_) % kRateHistoryCapacity;
    rate_history_[index] = now;
    ++rate_count_;
  }

  void release_working(const OrderRequest& order, Qty qty) noexcept {
    const std::size_t instrument = order.instrument_id;
    if (order.side == Side::Bid) working_buy_[instrument] -= qty;
    else working_sell_[instrument] -= qty;
    if (open_orders_ > 0) --open_orders_;
  }

  RiskConfig config_;
  std::array<Qty, kMaxRiskInstruments> positions_{};
  std::array<Qty, kMaxRiskInstruments> working_buy_{};
  std::array<Qty, kMaxRiskInstruments> working_sell_{};
  std::array<Nanos, kRateHistoryCapacity> rate_history_{};
  std::array<std::uint64_t,
             static_cast<std::size_t>(RiskReject::NotReduceOnly) + 1>
      rejections_{};
  std::size_t rate_head_{};
  std::size_t rate_count_{};
  std::uint32_t open_orders_{};
  std::int64_t marked_pnl_{};
  bool killed_{};
};

[[nodiscard]] constexpr const char* risk_reject_name(RiskReject reason) noexcept {
  switch (reason) {
    case RiskReject::None: return "none";
    case RiskReject::KillSwitch: return "kill_switch";
    case RiskReject::InvalidInstrument: return "invalid_instrument";
    case RiskReject::InvalidOrder: return "invalid_order";
    case RiskReject::MarketNotReady: return "market_not_ready";
    case RiskReject::StaleMarket: return "stale_market";
    case RiskReject::PriceCollar: return "price_collar";
    case RiskReject::MaxOrderQty: return "max_order_qty";
    case RiskReject::MaxPosition: return "max_position";
    case RiskReject::MaxOpenOrders: return "max_open_orders";
    case RiskReject::OrderRate: return "order_rate";
    case RiskReject::DailyLoss: return "daily_loss";
    case RiskReject::NotReduceOnly: return "not_reduce_only";
  }
  return "unknown";
}

}  // namespace usfq::exec
