// SPDX-License-Identifier: MIT
// Fixed-capacity asynchronous OMS and deterministic broker/FCM simulator.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

#include "usfq/exec/risk_gateway.hpp"

namespace usfq::exec {

enum class ManagedOrderState : std::uint8_t {
  PendingNew = 0,
  Working,
  PartiallyFilled,
  PendingCancel,
  Filled,
  Cancelled,
  Rejected,
};

[[nodiscard]] constexpr bool is_terminal(ManagedOrderState state) noexcept {
  return state == ManagedOrderState::Filled ||
         state == ManagedOrderState::Cancelled ||
         state == ManagedOrderState::Rejected;
}

enum class BrokerEventType : std::uint8_t {
  NewAck = 0,
  Fill,
  CancelAck,
  Reject,
};

struct BrokerEvent {
  std::uint64_t client_order_id{};
  std::uint64_t broker_order_id{};
  std::uint64_t execution_id{};
  std::uint64_t session_id{};
  std::uint64_t sequence{};
  Nanos ts{};
  Price fill_price{kNullPrice};
  Qty last_fill_qty{};
  Qty cumulative_qty{};
  Qty leaves_qty{};
  BrokerEventType type{BrokerEventType::NewAck};
  std::uint16_t reject_code{};
};

[[nodiscard]] constexpr bool operator==(const BrokerEvent& lhs,
                                        const BrokerEvent& rhs) noexcept {
  return lhs.client_order_id == rhs.client_order_id &&
         lhs.broker_order_id == rhs.broker_order_id &&
         lhs.execution_id == rhs.execution_id &&
         lhs.session_id == rhs.session_id &&
         lhs.sequence == rhs.sequence && lhs.ts == rhs.ts &&
         lhs.fill_price == rhs.fill_price &&
         lhs.last_fill_qty == rhs.last_fill_qty &&
         lhs.cumulative_qty == rhs.cumulative_qty &&
         lhs.leaves_qty == rhs.leaves_qty && lhs.type == rhs.type &&
         lhs.reject_code == rhs.reject_code;
}

enum class SimNewOutcome : std::uint8_t {
  Fill = 0,
  PartialThenCancel,
  PartialThenWorking,
  Reject,
  AckWorking,
};

struct BrokerPlan {
  SimNewOutcome outcome{SimNewOutcome::Fill};
  Qty partial_fill_qty{};
  Price fill_price{kNullPrice};
  std::uint16_t reject_code{1};
  bool duplicate_fill{};
};

enum class BrokerTransportResult : std::uint8_t {
  Accepted = 0,
  Duplicate,
  Disconnected,
  CapacityExceeded,
  EventCapacityExceeded,
  UnknownOrder,
  IdCollision,
};

struct BrokerOpenOrder {
  OrderRequest order{};
  BrokerEvent last_event{};
  std::uint64_t broker_order_id{};
  Qty cumulative_qty{};
  Qty leaves_qty{};
  bool has_last_event{};
};

template <std::size_t MaxOpenOrders>
struct BrokerSnapshot {
  std::array<BrokerOpenOrder, MaxOpenOrders> open_orders{};
  std::array<Qty, kMaxRiskInstruments> positions{};
  std::array<__int128, kMaxRiskInstruments> cash{};
  std::size_t open_order_count{};
  std::uint64_t session_id{};
  bool connected{};
};

template <std::size_t MaxOrders>
class OrderManager;

template <std::size_t MaxOrders = 4096, std::size_t MaxEvents = 16384>
class BrokerSimulator {
 public:
  BrokerSimulator() noexcept = default;

  [[nodiscard]] bool enqueue_plan(const BrokerPlan& plan) noexcept {
    if (plan_count_ >= MaxOrders) return false;
    plans_[(plan_head_ + plan_count_) % MaxOrders] = plan;
    ++plan_count_;
    return true;
  }

  [[nodiscard]] bool poll(BrokerEvent& event) noexcept {
    if (event_count_ == 0) return false;
    event = events_[event_head_];
    event_head_ = (event_head_ + 1) % MaxEvents;
    --event_count_;
    apply_event(event);
    return true;
  }

  void disconnect() noexcept { connected_ = false; }
  void reconnect() noexcept {
    if (connected_) return;
    connected_ = true;
    ++session_id_;
    if (session_id_ == 0) ++session_id_;
  }

  [[nodiscard]] bool connected() const noexcept { return connected_; }
  [[nodiscard]] std::size_t queued_events() const noexcept { return event_count_; }

  [[nodiscard]] BrokerSnapshot<MaxOrders> snapshot() const noexcept {
    BrokerSnapshot<MaxOrders> result;
    result.positions = positions_;
    result.cash = cash_;
    result.session_id = session_id_;
    result.connected = connected_;
    for (const SimOrder& order : orders_) {
      if (!order.occupied || !order.active) continue;
      BrokerOpenOrder& destination =
          result.open_orders[result.open_order_count++];
      destination.order = order.order;
      destination.last_event = order.last_event;
      destination.broker_order_id = order.broker_order_id;
      destination.cumulative_qty = order.cumulative_qty;
      destination.leaves_qty = order.leaves_qty;
      destination.has_last_event = order.has_last_event;
    }
    return result;
  }

 private:
  template <std::size_t>
  friend class OrderManager;

  struct SimOrder {
    OrderRequest order{};
    BrokerEvent last_event{};
    std::uint64_t broker_order_id{};
    std::uint64_t next_sequence{1};
    Qty cumulative_qty{};
    Qty leaves_qty{};
    bool occupied{};
    bool active{};
    bool has_last_event{};
  };

  [[nodiscard]] static bool same_order(const OrderRequest& lhs,
                                       const OrderRequest& rhs) noexcept {
    return lhs.client_order_id == rhs.client_order_id &&
           lhs.created_ts == rhs.created_ts &&
           lhs.limit_price == rhs.limit_price && lhs.qty == rhs.qty &&
           lhs.instrument_id == rhs.instrument_id && lhs.side == rhs.side &&
           lhs.tif == rhs.tif;
  }

  [[nodiscard]] SimOrder* find(std::uint64_t client_order_id) noexcept {
    for (SimOrder& order : orders_) {
      if (order.occupied &&
          order.order.client_order_id == client_order_id) {
        return &order;
      }
    }
    return nullptr;
  }

  [[nodiscard]] const SimOrder* find(
      std::uint64_t client_order_id) const noexcept {
    for (const SimOrder& order : orders_) {
      if (order.occupied &&
          order.order.client_order_id == client_order_id) {
        return &order;
      }
    }
    return nullptr;
  }

  [[nodiscard]] SimOrder* free_slot() noexcept {
    for (SimOrder& order : orders_) {
      if (!order.occupied) return &order;
    }
    return nullptr;
  }

  [[nodiscard]] BrokerPlan next_plan() noexcept {
    if (plan_count_ == 0) return {};
    const BrokerPlan plan = plans_[plan_head_];
    plan_head_ = (plan_head_ + 1) % MaxOrders;
    --plan_count_;
    return plan;
  }

  [[nodiscard]] bool event_capacity(std::size_t required) const noexcept {
    return required <= MaxEvents - event_count_;
  }

  void queue(const BrokerEvent& event) noexcept {
    events_[(event_head_ + event_count_) % MaxEvents] = event;
    ++event_count_;
  }

  [[nodiscard]] BrokerEvent base_event(const SimOrder& order,
                                       BrokerEventType type, Nanos ts,
                                       std::uint64_t sequence) const noexcept {
    BrokerEvent event;
    event.client_order_id = order.order.client_order_id;
    event.broker_order_id = order.broker_order_id;
    event.session_id = session_id_;
    event.sequence = sequence;
    event.ts = ts;
    event.cumulative_qty = order.cumulative_qty;
    event.leaves_qty = order.leaves_qty;
    event.type = type;
    return event;
  }

  [[nodiscard]] BrokerTransportResult send_new(const OrderRequest& request,
                                               Nanos now) noexcept {
    if (!connected_) return BrokerTransportResult::Disconnected;
    if (SimOrder* existing = find(request.client_order_id); existing != nullptr) {
      return same_order(existing->order, request)
                 ? BrokerTransportResult::Duplicate
                 : BrokerTransportResult::IdCollision;
    }
    SimOrder* slot = free_slot();
    if (slot == nullptr) return BrokerTransportResult::CapacityExceeded;

    const BrokerPlan plan = next_plan();
    std::size_t required = 1;
    if (plan.outcome == SimNewOutcome::Fill ||
        plan.outcome == SimNewOutcome::PartialThenWorking) {
      ++required;
    } else if (plan.outcome == SimNewOutcome::PartialThenCancel) {
      required += 2;
    }
    if (plan.duplicate_fill &&
        (plan.outcome == SimNewOutcome::Fill ||
         plan.outcome == SimNewOutcome::PartialThenWorking ||
         plan.outcome == SimNewOutcome::PartialThenCancel)) {
      ++required;
    }
    if (!event_capacity(required)) {
      return BrokerTransportResult::EventCapacityExceeded;
    }

    *slot = {};
    slot->order = request;
    slot->broker_order_id = next_broker_order_id_++;
    slot->leaves_qty = request.qty;
    slot->occupied = true;
    slot->active = true;

    if (plan.outcome == SimNewOutcome::Reject) {
      BrokerEvent rejected =
          base_event(*slot, BrokerEventType::Reject, now, slot->next_sequence++);
      rejected.reject_code = plan.reject_code;
      queue(rejected);
      return BrokerTransportResult::Accepted;
    }

    queue(base_event(*slot, BrokerEventType::NewAck, now,
                     slot->next_sequence++));
    if (plan.outcome == SimNewOutcome::AckWorking) {
      return BrokerTransportResult::Accepted;
    }

    Qty fill_qty = request.qty;
    if (plan.outcome == SimNewOutcome::PartialThenCancel ||
        plan.outcome == SimNewOutcome::PartialThenWorking) {
      fill_qty = plan.partial_fill_qty;
    }
    if (fill_qty <= 0 || fill_qty > request.qty) {
      fill_qty = request.qty;
    }
    BrokerEvent fill =
        base_event(*slot, BrokerEventType::Fill, now + 1,
                   slot->next_sequence++);
    fill.execution_id = next_execution_id_++;
    fill.fill_price =
        plan.fill_price == kNullPrice ? request.limit_price : plan.fill_price;
    fill.last_fill_qty = fill_qty;
    fill.cumulative_qty = fill_qty;
    fill.leaves_qty = request.qty - fill_qty;
    queue(fill);
    if (plan.duplicate_fill) queue(fill);

    if (plan.outcome == SimNewOutcome::PartialThenCancel) {
      BrokerEvent cancelled =
          base_event(*slot, BrokerEventType::CancelAck, now + 2,
                     slot->next_sequence++);
      cancelled.cumulative_qty = fill_qty;
      cancelled.leaves_qty = request.qty - fill_qty;
      queue(cancelled);
    }
    return BrokerTransportResult::Accepted;
  }

  [[nodiscard]] BrokerTransportResult send_cancel(
      std::uint64_t client_order_id, Nanos now) noexcept {
    if (!connected_) return BrokerTransportResult::Disconnected;
    SimOrder* order = find(client_order_id);
    if (order == nullptr) return BrokerTransportResult::UnknownOrder;
    if (!order->active) return BrokerTransportResult::Duplicate;
    if (!event_capacity(1)) {
      return BrokerTransportResult::EventCapacityExceeded;
    }
    BrokerEvent cancelled =
        base_event(*order, BrokerEventType::CancelAck, now,
                   order->next_sequence++);
    queue(cancelled);
    return BrokerTransportResult::Accepted;
  }

  void apply_event(const BrokerEvent& event) noexcept {
    SimOrder* order = find(event.client_order_id);
    if (order == nullptr) return;
    if (order->has_last_event &&
        event.sequence <= order->last_event.sequence) {
      return;
    }
    order->last_event = event;
    order->has_last_event = true;
    if (event.type == BrokerEventType::Fill) {
      const std::size_t instrument = order->order.instrument_id;
      const __int128 cash_delta =
          static_cast<__int128>(event.fill_price) * event.last_fill_qty;
      if (order->order.side == Side::Bid) {
        positions_[instrument] += event.last_fill_qty;
        cash_[instrument] -= cash_delta;
      } else {
        positions_[instrument] -= event.last_fill_qty;
        cash_[instrument] += cash_delta;
      }
      order->cumulative_qty = event.cumulative_qty;
      order->leaves_qty = event.leaves_qty;
      if (event.leaves_qty == 0) order->active = false;
    } else if (event.type == BrokerEventType::CancelAck ||
               event.type == BrokerEventType::Reject) {
      order->active = false;
    }
  }

  std::array<SimOrder, MaxOrders> orders_{};
  std::array<BrokerEvent, MaxEvents> events_{};
  std::array<BrokerPlan, MaxOrders> plans_{};
  std::array<Qty, kMaxRiskInstruments> positions_{};
  std::array<__int128, kMaxRiskInstruments> cash_{};
  std::size_t event_head_{};
  std::size_t event_count_{};
  std::size_t plan_head_{};
  std::size_t plan_count_{};
  std::uint64_t next_broker_order_id_{1000};
  std::uint64_t next_execution_id_{1};
  std::uint64_t session_id_{1};
  bool connected_{true};
};

enum class OmsFault : std::uint8_t {
  None = 0,
  NotReconciled,
  CapacityExceeded,
  IdCollision,
  UnknownOrder,
  InvalidTransition,
  InvalidReport,
  SequenceGap,
  SessionMismatch,
  ReconciliationMismatch,
  TransportDown,
};

enum class ManagedSubmitResult : std::uint8_t {
  Accepted = 0,
  IdempotentReplay,
  RiskRejected,
  NotReconciled,
  CapacityExceeded,
  TransportUnavailable,
  IdCollision,
};

enum class CancelResult : std::uint8_t {
  Accepted = 0,
  AlreadyTerminal,
  UnknownOrder,
  TransportUnavailable,
  InvalidState,
};

enum class EventApplyResult : std::uint8_t {
  Applied = 0,
  Duplicate,
  Fault,
};

enum class ReconcileResult : std::uint8_t {
  Clean = 0,
  Adopted,
  Disconnected,
  CapacityExceeded,
  InvalidSnapshot,
  Mismatch,
};

template <std::size_t MaxOrders = 4096>
class OrderManager {
 public:
  struct Record {
    OrderRequest order{};
    BrokerEvent last_event{};
    std::uint64_t broker_order_id{};
    Qty cumulative_qty{};
    Qty leaves_qty{};
    ManagedOrderState state{ManagedOrderState::PendingNew};
    bool occupied{};
    bool has_last_event{};
  };

  template <std::size_t BrokerOrders, std::size_t BrokerEvents>
  [[nodiscard]] ManagedSubmitResult submit(
      RiskGateway::Authorization authorization,
      BrokerSimulator<BrokerOrders, BrokerEvents>& broker, Nanos now,
      RiskGateway& risk) noexcept {
    if (!authorization.allowed()) {
      ++risk_rejections_;
      return ManagedSubmitResult::RiskRejected;
    }
    if (!reconciled_) {
      risk.release(authorization);
      fault(risk, OmsFault::NotReconciled);
      return ManagedSubmitResult::NotReconciled;
    }

    const OrderRequest order = authorization.order();
    if (Record* existing = find(order.client_order_id); existing != nullptr) {
      risk.release(authorization);
      if (same_order(existing->order, order)) {
        ++idempotent_resends_;
        return ManagedSubmitResult::IdempotentReplay;
      }
      fault(risk, OmsFault::IdCollision);
      return ManagedSubmitResult::IdCollision;
    }
    if (record_count_ >= MaxOrders) {
      risk.release(authorization);
      fault(risk, OmsFault::CapacityExceeded);
      return ManagedSubmitResult::CapacityExceeded;
    }

    const BrokerTransportResult sent = broker.send_new(order, now);
    if (sent != BrokerTransportResult::Accepted) {
      risk.release(authorization);
      if (sent == BrokerTransportResult::IdCollision ||
          sent == BrokerTransportResult::Duplicate) {
        fault(risk, OmsFault::IdCollision);
        return ManagedSubmitResult::IdCollision;
      }
      if (sent == BrokerTransportResult::Disconnected) {
        fault(risk, OmsFault::TransportDown);
        return ManagedSubmitResult::TransportUnavailable;
      }
      fault(risk, OmsFault::CapacityExceeded);
      return ManagedSubmitResult::CapacityExceeded;
    }

    Record& record = records_[record_count_++];
    record = {};
    record.order = order;
    record.leaves_qty = order.qty;
    record.state = ManagedOrderState::PendingNew;
    record.occupied = true;
    authorization.invalidate();
    ++submitted_;
    return ManagedSubmitResult::Accepted;
  }

  template <std::size_t BrokerOrders, std::size_t BrokerEvents>
  [[nodiscard]] CancelResult cancel(
      std::uint64_t client_order_id,
      BrokerSimulator<BrokerOrders, BrokerEvents>& broker, Nanos now,
      RiskGateway& risk) noexcept {
    Record* record = find(client_order_id);
    if (record == nullptr) return CancelResult::UnknownOrder;
    if (is_terminal(record->state)) return CancelResult::AlreadyTerminal;
    if (record->state == ManagedOrderState::PendingNew ||
        record->state == ManagedOrderState::PendingCancel) {
      return CancelResult::InvalidState;
    }
    const BrokerTransportResult result =
        broker.send_cancel(client_order_id, now);
    if (result == BrokerTransportResult::Disconnected) {
      fault(risk, OmsFault::TransportDown);
      return CancelResult::TransportUnavailable;
    }
    if (result != BrokerTransportResult::Accepted) {
      fault(risk, OmsFault::InvalidTransition);
      return CancelResult::InvalidState;
    }
    record->state = ManagedOrderState::PendingCancel;
    return CancelResult::Accepted;
  }

  [[nodiscard]] EventApplyResult on_broker_event(
      const BrokerEvent& event, RiskGateway& risk) noexcept {
    if (!reconciled_) {
      fault(risk, OmsFault::NotReconciled);
      return EventApplyResult::Fault;
    }
    if (event.session_id != session_id_) {
      fault(risk, OmsFault::SessionMismatch);
      return EventApplyResult::Fault;
    }
    Record* record = find(event.client_order_id);
    if (record == nullptr) {
      fault(risk, OmsFault::UnknownOrder);
      return EventApplyResult::Fault;
    }
    if (record->has_last_event && event.sequence == record->last_event.sequence) {
      if (event == record->last_event) {
        ++duplicate_reports_;
        return EventApplyResult::Duplicate;
      }
      fault(risk, OmsFault::InvalidReport);
      return EventApplyResult::Fault;
    }
    const std::uint64_t expected =
        record->has_last_event ? record->last_event.sequence + 1 : 1;
    if (event.sequence != expected) {
      fault(risk, OmsFault::SequenceGap);
      return EventApplyResult::Fault;
    }
    if (event.broker_order_id == 0 ||
        (record->broker_order_id != 0 &&
         event.broker_order_id != record->broker_order_id)) {
      fault(risk, OmsFault::InvalidReport);
      return EventApplyResult::Fault;
    }

    if (!apply_transition(*record, event, risk)) {
      fault(risk, OmsFault::InvalidTransition);
      return EventApplyResult::Fault;
    }
    record->broker_order_id = event.broker_order_id;
    record->last_event = event;
    record->has_last_event = true;
    ++reports_applied_;
    return EventApplyResult::Applied;
  }

  template <std::size_t SnapshotOrders>
  [[nodiscard]] ReconcileResult startup_reconcile(
      const BrokerSnapshot<SnapshotOrders>& snapshot,
      RiskGateway& risk) noexcept {
    if (record_count_ != 0 || reconciled_) {
      return ReconcileResult::InvalidSnapshot;
    }
    if (!snapshot.connected) return ReconcileResult::Disconnected;
    if (snapshot.open_order_count > MaxOrders ||
        snapshot.open_order_count > SnapshotOrders) {
      return ReconcileResult::CapacityExceeded;
    }

    if (snapshot.session_id == 0 ||
        snapshot.open_order_count >
            std::numeric_limits<std::uint32_t>::max()) {
      return ReconcileResult::InvalidSnapshot;
    }
    std::array<__int128, kMaxRiskInstruments> working_buy_wide{};
    std::array<__int128, kMaxRiskInstruments> working_sell_wide{};
    for (std::size_t i = 0; i < snapshot.open_order_count; ++i) {
      const BrokerOpenOrder& source = snapshot.open_orders[i];
      if (!valid_open_order(source)) return ReconcileResult::InvalidSnapshot;
      for (std::size_t j = 0; j < i; ++j) {
        if (snapshot.open_orders[j].order.client_order_id ==
            source.order.client_order_id) {
          return ReconcileResult::InvalidSnapshot;
        }
      }
      const std::size_t instrument = source.order.instrument_id;
      if (source.order.side == Side::Bid) {
        working_buy_wide[instrument] += source.leaves_qty;
      } else {
        working_sell_wide[instrument] += source.leaves_qty;
      }
    }

    std::array<Qty, kMaxRiskInstruments> working_buy{};
    std::array<Qty, kMaxRiskInstruments> working_sell{};
    for (std::size_t i = 0; i < kMaxRiskInstruments; ++i) {
      if (working_buy_wide[i] > std::numeric_limits<Qty>::max() ||
          working_sell_wide[i] > std::numeric_limits<Qty>::max()) {
        return ReconcileResult::InvalidSnapshot;
      }
      working_buy[i] = static_cast<Qty>(working_buy_wide[i]);
      working_sell[i] = static_cast<Qty>(working_sell_wide[i]);
    }
    if (!risk.reconcile_state(
            snapshot.positions, working_buy, working_sell,
            static_cast<std::uint32_t>(snapshot.open_order_count))) {
      return ReconcileResult::InvalidSnapshot;
    }
    positions_ = snapshot.positions;
    cash_ = snapshot.cash;
    session_id_ = snapshot.session_id;
    for (std::size_t i = 0; i < snapshot.open_order_count; ++i) {
      const BrokerOpenOrder& source = snapshot.open_orders[i];
      Record& destination = records_[record_count_++];
      destination = {};
      destination.order = source.order;
      destination.last_event = source.last_event;
      destination.broker_order_id = source.broker_order_id;
      destination.cumulative_qty = source.cumulative_qty;
      destination.leaves_qty = source.leaves_qty;
      destination.state = source.cumulative_qty > 0
                              ? ManagedOrderState::PartiallyFilled
                              : ManagedOrderState::Working;
      destination.occupied = true;
      destination.has_last_event = source.has_last_event;
    }
    reconciled_ = true;
    return snapshot.open_order_count == 0 ? ReconcileResult::Clean
                                           : ReconcileResult::Adopted;
  }

  template <std::size_t SnapshotOrders>
  [[nodiscard]] ReconcileResult continuous_reconcile(
      const BrokerSnapshot<SnapshotOrders>& snapshot,
      RiskGateway& risk) noexcept {
    if (!snapshot.connected) {
      reconciled_ = false;
      fault(risk, OmsFault::TransportDown);
      return ReconcileResult::Disconnected;
    }
    if (!reconciled_ || snapshot.session_id != session_id_ ||
        snapshot.open_order_count > SnapshotOrders) {
      reconciled_ = false;
      fault(risk, OmsFault::ReconciliationMismatch);
      return ReconcileResult::Mismatch;
    }

    std::size_t local_active = 0;
    for (const Record& record : records_) {
      if (!record.occupied || is_terminal(record.state)) continue;
      ++local_active;
      bool matched = false;
      for (std::size_t i = 0; i < snapshot.open_order_count; ++i) {
        const BrokerOpenOrder& remote = snapshot.open_orders[i];
        if (remote.order.client_order_id != record.order.client_order_id) {
          continue;
        }
        matched = same_order(remote.order, record.order) &&
                  remote.broker_order_id == record.broker_order_id &&
                  remote.cumulative_qty == record.cumulative_qty &&
                  remote.leaves_qty == record.leaves_qty;
        break;
      }
      if (!matched) {
        reconciled_ = false;
        fault(risk, OmsFault::ReconciliationMismatch);
        return ReconcileResult::Mismatch;
      }
    }
    if (local_active != snapshot.open_order_count ||
        snapshot.positions != positions_ || snapshot.cash != cash_) {
      reconciled_ = false;
      fault(risk, OmsFault::ReconciliationMismatch);
      return ReconcileResult::Mismatch;
    }
    return ReconcileResult::Clean;
  }

  [[nodiscard]] const Record* record(
      std::uint64_t client_order_id) const noexcept {
    return find(client_order_id);
  }
  [[nodiscard]] bool reconciled() const noexcept { return reconciled_; }
  [[nodiscard]] OmsFault fault_code() const noexcept { return fault_; }
  [[nodiscard]] std::size_t record_count() const noexcept { return record_count_; }
  [[nodiscard]] std::uint64_t submitted() const noexcept { return submitted_; }
  [[nodiscard]] std::uint64_t reports_applied() const noexcept {
    return reports_applied_;
  }
  [[nodiscard]] std::uint64_t duplicate_reports() const noexcept {
    return duplicate_reports_;
  }
  [[nodiscard]] std::uint64_t idempotent_resends() const noexcept {
    return idempotent_resends_;
  }
  [[nodiscard]] std::uint64_t risk_rejections() const noexcept {
    return risk_rejections_;
  }
  [[nodiscard]] Qty position(InstrumentId instrument) const noexcept {
    return instrument < kMaxRiskInstruments ? positions_[instrument] : 0;
  }

 private:
  [[nodiscard]] static bool same_order(const OrderRequest& lhs,
                                       const OrderRequest& rhs) noexcept {
    return lhs.client_order_id == rhs.client_order_id &&
           lhs.created_ts == rhs.created_ts &&
           lhs.limit_price == rhs.limit_price && lhs.qty == rhs.qty &&
           lhs.instrument_id == rhs.instrument_id && lhs.side == rhs.side &&
           lhs.tif == rhs.tif;
  }

  [[nodiscard]] static bool valid_open_order(
      const BrokerOpenOrder& order) noexcept {
    return order.order.client_order_id != 0 &&
           order.order.instrument_id < kMaxRiskInstruments &&
           order.order.qty > 0 && order.leaves_qty > 0 &&
           (order.order.tif == TimeInForce::ImmediateOrCancel ||
            order.order.tif == TimeInForce::GoodTillCancelled) &&
           order.cumulative_qty >= 0 &&
           order.cumulative_qty <= order.order.qty &&
           order.leaves_qty == order.order.qty - order.cumulative_qty &&
           order.broker_order_id != 0 &&
           ((!order.has_last_event && order.cumulative_qty == 0) ||
            (order.has_last_event && order.last_event.sequence != 0 &&
             (order.last_event.type == BrokerEventType::NewAck ||
              order.last_event.type == BrokerEventType::Fill) &&
             order.last_event.client_order_id ==
                 order.order.client_order_id &&
             order.last_event.broker_order_id == order.broker_order_id &&
             order.last_event.cumulative_qty == order.cumulative_qty &&
             order.last_event.leaves_qty == order.leaves_qty));
  }

  [[nodiscard]] Record* find(std::uint64_t client_order_id) noexcept {
    for (Record& record : records_) {
      if (record.occupied &&
          record.order.client_order_id == client_order_id) {
        return &record;
      }
    }
    return nullptr;
  }

  [[nodiscard]] const Record* find(
      std::uint64_t client_order_id) const noexcept {
    for (const Record& record : records_) {
      if (record.occupied &&
          record.order.client_order_id == client_order_id) {
        return &record;
      }
    }
    return nullptr;
  }

  [[nodiscard]] bool apply_transition(Record& record,
                                      const BrokerEvent& event,
                                      RiskGateway& risk) noexcept {
    if (event.type == BrokerEventType::NewAck) {
      if (record.state != ManagedOrderState::PendingNew ||
          event.cumulative_qty != 0 ||
          event.leaves_qty != record.order.qty) {
        return false;
      }
      record.state = ManagedOrderState::Working;
      return true;
    }
    if (event.type == BrokerEventType::Reject) {
      if (record.state != ManagedOrderState::PendingNew ||
          event.cumulative_qty != 0 ||
          event.leaves_qty != record.order.qty) {
        return false;
      }
      risk.close(record.order, record.leaves_qty);
      record.state = ManagedOrderState::Rejected;
      return true;
    }
    if (event.type == BrokerEventType::Fill) {
      if (is_terminal(record.state) || event.execution_id == 0 ||
          event.fill_price == kNullPrice || event.last_fill_qty <= 0 ||
          event.cumulative_qty !=
              record.cumulative_qty + event.last_fill_qty ||
          event.cumulative_qty > record.order.qty ||
          event.leaves_qty != record.order.qty - event.cumulative_qty) {
        return false;
      }
      risk.on_fill(record.order, event.last_fill_qty);
      const std::size_t instrument = record.order.instrument_id;
      const __int128 cash_delta =
          static_cast<__int128>(event.fill_price) * event.last_fill_qty;
      if (record.order.side == Side::Bid) {
        positions_[instrument] += event.last_fill_qty;
        cash_[instrument] -= cash_delta;
      } else {
        positions_[instrument] -= event.last_fill_qty;
        cash_[instrument] += cash_delta;
      }
      record.cumulative_qty = event.cumulative_qty;
      record.leaves_qty = event.leaves_qty;
      if (event.leaves_qty == 0) {
        risk.close(record.order, 0);
        record.state = ManagedOrderState::Filled;
      } else if (record.state != ManagedOrderState::PendingCancel) {
        record.state = ManagedOrderState::PartiallyFilled;
      }
      return true;
    }
    if (event.type == BrokerEventType::CancelAck) {
      if ((record.state != ManagedOrderState::PendingCancel &&
           record.state != ManagedOrderState::PartiallyFilled) ||
          event.cumulative_qty != record.cumulative_qty ||
          event.leaves_qty != record.leaves_qty) {
        return false;
      }
      risk.close(record.order, record.leaves_qty);
      record.state = ManagedOrderState::Cancelled;
      return true;
    }
    return false;
  }

  void fault(RiskGateway& risk, OmsFault value) noexcept {
    if (fault_ == OmsFault::None) fault_ = value;
    risk.kill();
  }

  std::array<Record, MaxOrders> records_{};
  std::array<Qty, kMaxRiskInstruments> positions_{};
  std::array<__int128, kMaxRiskInstruments> cash_{};
  std::size_t record_count_{};
  std::uint64_t session_id_{};
  std::uint64_t submitted_{};
  std::uint64_t reports_applied_{};
  std::uint64_t duplicate_reports_{};
  std::uint64_t idempotent_resends_{};
  std::uint64_t risk_rejections_{};
  OmsFault fault_{OmsFault::None};
  bool reconciled_{};
};

[[nodiscard]] constexpr const char* managed_order_state_name(
    ManagedOrderState state) noexcept {
  switch (state) {
    case ManagedOrderState::PendingNew: return "pending_new";
    case ManagedOrderState::Working: return "working";
    case ManagedOrderState::PartiallyFilled: return "partially_filled";
    case ManagedOrderState::PendingCancel: return "pending_cancel";
    case ManagedOrderState::Filled: return "filled";
    case ManagedOrderState::Cancelled: return "cancelled";
    case ManagedOrderState::Rejected: return "rejected";
  }
  return "unknown";
}

[[nodiscard]] constexpr const char* oms_fault_name(OmsFault fault) noexcept {
  switch (fault) {
    case OmsFault::None: return "none";
    case OmsFault::NotReconciled: return "not_reconciled";
    case OmsFault::CapacityExceeded: return "capacity_exceeded";
    case OmsFault::IdCollision: return "id_collision";
    case OmsFault::UnknownOrder: return "unknown_order";
    case OmsFault::InvalidTransition: return "invalid_transition";
    case OmsFault::InvalidReport: return "invalid_report";
    case OmsFault::SequenceGap: return "sequence_gap";
    case OmsFault::SessionMismatch: return "session_mismatch";
    case OmsFault::ReconciliationMismatch: return "reconciliation_mismatch";
    case OmsFault::TransportDown: return "transport_down";
  }
  return "unknown";
}

}  // namespace usfq::exec
