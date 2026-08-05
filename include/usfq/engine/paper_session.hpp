// SPDX-License-Identifier: MIT
// The self-managing state of a continuous paper-trading session: positions, cash/P&L, the
// kill switches an UNATTENDED run needs (daily-loss, max-intents, max-position), and the
// reduce-only flatten order that returns to zero. Pure and integer-only (no I/O, no floating
// point), so the risk/accounting logic is known-answer tested; the daemon (apps/usfq_ib_daemon)
// wraps it with the socket, reconnect, signals, and logging.
//
// @why  A system that trades continuously and unattended must be able to STOP itself — a
//       loss cap, a position cap, an intent cap — and always flatten. That safety logic is
//       the part that most needs tests, so it lives here, apart from the transport.
#pragma once

#include <cstdint>
#include <limits>
#include <optional>

#include "usfq/book/mbo_book.hpp"
#include "usfq/core/types.hpp"
#include "usfq/exec/order.hpp"

namespace usfq::engine {

enum class HaltReason : std::uint8_t {
  None = 0,
  DailyLoss,     // net marked P&L fell to/through the loss cap
  MaxIntents,    // the session-long intent budget is exhausted
  MaxPosition,   // an absolute position breached its cap
  Manual,        // an operator/signal stop
};

[[nodiscard]] constexpr const char* halt_reason_name(HaltReason r) noexcept {
  switch (r) {
    case HaltReason::None: return "none";
    case HaltReason::DailyLoss: return "daily_loss";
    case HaltReason::MaxIntents: return "max_intents";
    case HaltReason::MaxPosition: return "max_position";
    case HaltReason::Manual: return "manual";
  }
  return "unknown";
}

//! Fail-closed limits for an unattended session. Defaults never trip (caller must set them).
struct SessionLimits {
  std::int64_t max_daily_loss_raw{std::numeric_limits<std::int64_t>::max()};
  std::int64_t max_intents{0};  // 0 = unlimited
  Qty max_abs_position{std::numeric_limits<Qty>::max()};
};

//! Position + cash accounting and the kill switches for one two-instrument session.
class PaperSession {
 public:
  PaperSession(InstrumentId near_instrument, InstrumentId far_instrument,
               Price commission_per_contract_raw, SessionLimits limits) noexcept
      : near_(near_instrument), far_(far_instrument),
        commission_per_contract_raw_(commission_per_contract_raw < 0
                                          ? 0
                                          : commission_per_contract_raw),
        limits_(limits) {}

  //! Count one intent the strategy produced (before routing). Trips MaxIntents at the cap.
  void register_intent() noexcept {
    ++intents_;
    if (limits_.max_intents > 0 && intents_ >= limits_.max_intents) {
      halt(HaltReason::MaxIntents);
    }
  }

  //! Apply a fill (real or, in dry-run, assumed): update position, cash, and commission.
  void record_fill(InstrumentId instrument, Side side, Qty qty, Price price_raw) noexcept {
    if (qty <= 0 || price_raw == kNullPrice) return;
    Qty& position = instrument == near_ ? pos_near_ : pos_far_;
    const __int128 notional = static_cast<__int128>(price_raw) * qty;
    if (side == Side::Bid) {
      position += qty;
      cash_raw_ -= notional;
    } else if (side == Side::Ask) {
      position -= qty;
      cash_raw_ += notional;
    } else {
      return;
    }
    commission_raw_ += static_cast<__int128>(commission_per_contract_raw_) * qty;
    ++fills_;
    check_position();
  }

  //! The before/after of a broker reconciliation.
  struct Reconciliation {
    Qty prev_near{};
    Qty prev_far{};
    Qty broker_near{};
    Qty broker_far{};
    [[nodiscard]] bool corrected() const noexcept {
      return prev_near != broker_near || prev_far != broker_far;
    }
  };

  // Adopt the broker's authoritative positions (from reqPositions). If they differ from what we
  // tracked, replace our positions and RE-BASE the cost to the current market (so marked P&L is
  // 0 unrealized at adoption — the broker account is the source of truth for realized P&L). A
  // clean match changes nothing (P&L preserved). Adopting an over-cap position trips MaxPosition.
  Reconciliation reconcile(Qty broker_near, Qty broker_far, Price mark_near,
                           Price mark_far) noexcept {
    const Reconciliation result{pos_near_, pos_far_, broker_near, broker_far};
    if (!result.corrected()) return result;
    pos_near_ = broker_near;
    pos_far_ = broker_far;
    __int128 basis = 0;
    if (mark_near != kNullPrice) basis += static_cast<__int128>(broker_near) * mark_near;
    if (mark_far != kNullPrice) basis += static_cast<__int128>(broker_far) * mark_far;
    cash_raw_ = -basis;      // marked at the current market => 0 unrealized at adoption
    commission_raw_ = 0;     // realized cost basis is re-based to the broker truth
    check_position();
    return result;
  }

  //! Net marked P&L in raw units for the given marks (a kNullPrice mark skips that leg).
  [[nodiscard]] std::int64_t marked_pnl(Price mark_near, Price mark_far) const noexcept {
    __int128 total = cash_raw_ - commission_raw_;
    if (mark_near != kNullPrice) total += static_cast<__int128>(pos_near_) * mark_near;
    if (mark_far != kNullPrice) total += static_cast<__int128>(pos_far_) * mark_far;
    return clamp_i64(total);
  }

  //! Update marks and trip the daily-loss kill switch if the net P&L is at/below the cap.
  void mark(Price mark_near, Price mark_far) noexcept {
    last_marked_ = marked_pnl(mark_near, mark_far);
    if (last_marked_ <= -limits_.max_daily_loss_raw) halt(HaltReason::DailyLoss);
  }

  void halt(HaltReason reason) noexcept {
    if (halt_ == HaltReason::None) halt_ = reason;
  }

  [[nodiscard]] Qty position(InstrumentId instrument) const noexcept {
    return instrument == near_ ? pos_near_ : (instrument == far_ ? pos_far_ : 0);
  }
  [[nodiscard]] bool flat() const noexcept { return pos_near_ == 0 && pos_far_ == 0; }
  [[nodiscard]] bool halted() const noexcept { return halt_ != HaltReason::None; }
  [[nodiscard]] HaltReason halt_reason() const noexcept { return halt_; }
  [[nodiscard]] std::int64_t intents() const noexcept { return intents_; }
  [[nodiscard]] std::int64_t fills() const noexcept { return fills_; }
  [[nodiscard]] std::int64_t last_marked_pnl() const noexcept { return last_marked_; }
  [[nodiscard]] std::int64_t commission_raw() const noexcept {
    return clamp_i64(commission_raw_);
  }

 private:
  void check_position() noexcept {
    if (pos_near_ > limits_.max_abs_position || pos_near_ < -limits_.max_abs_position ||
        pos_far_ > limits_.max_abs_position || pos_far_ < -limits_.max_abs_position) {
      halt(HaltReason::MaxPosition);
    }
  }

  [[nodiscard]] static std::int64_t clamp_i64(__int128 value) noexcept {
    constexpr __int128 kMax = std::numeric_limits<std::int64_t>::max();
    constexpr __int128 kMin = std::numeric_limits<std::int64_t>::min();
    if (value > kMax) return std::numeric_limits<std::int64_t>::max();
    if (value < kMin) return std::numeric_limits<std::int64_t>::min();
    return static_cast<std::int64_t>(value);
  }

  InstrumentId near_;
  InstrumentId far_;
  Price commission_per_contract_raw_;
  SessionLimits limits_;
  Qty pos_near_{0};
  Qty pos_far_{0};
  __int128 cash_raw_{0};
  __int128 commission_raw_{0};
  std::int64_t intents_{0};
  std::int64_t fills_{0};
  std::int64_t last_marked_{0};
  HaltReason halt_{HaltReason::None};
};

//! A reduce-only IOC order that returns one instrument's open position to zero: sell the long
//! at the bid, buy back the short at the ask. nullopt if already flat or the needed side is
//! absent. Marketable, so it is expected to fill and flatten.
[[nodiscard]] inline std::optional<exec::OrderRequest> flatten_order(
    InstrumentId instrument, Qty position, const book::Bbo& market,
    std::uint64_t client_order_id, Nanos now) noexcept {
  if (position == 0) return std::nullopt;
  const bool long_position = position > 0;
  const book::Level& touch = long_position ? market.bid : market.ask;
  if (!touch.present()) return std::nullopt;
  exec::OrderRequest order;
  order.client_order_id = client_order_id;
  order.created_ts = now;
  order.limit_price = touch.price;
  order.qty = long_position ? position : -position;
  order.instrument_id = instrument;
  order.side = long_position ? Side::Ask : Side::Bid;
  order.tif = exec::TimeInForce::ImmediateOrCancel;
  return order;
}

}  // namespace usfq::engine
