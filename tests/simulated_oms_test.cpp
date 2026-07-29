// SPDX-License-Identifier: MIT
#include <cstdio>
#include <utility>

#include "test_support.hpp"
#include "usfq/exec/simulated_oms.hpp"

namespace {

usfq::exec::RiskConfig risk_config() {
  usfq::exec::RiskConfig result;
  result.instruments[0] = {1, 10, 20, 5};
  result.max_market_age_ns = 10'000;
  result.max_open_orders = 8;
  result.max_orders_per_second = 100;
  result.max_daily_loss = 1'000'000;
  return result;
}

template <std::size_t Orders, std::size_t Events>
bool drain(usfq::exec::BrokerSimulator<Orders, Events>& broker,
           usfq::exec::OrderManager<Orders>& oms,
           usfq::exec::RiskGateway& risk) {
  usfq::exec::BrokerEvent event;
  bool clean = true;
  while (broker.poll(event)) {
    if (oms.on_broker_event(event, risk) ==
        usfq::exec::EventApplyResult::Fault) {
      clean = false;
    }
  }
  return clean;
}

}  // namespace

int main() {
  using usfq::exec::BrokerPlan;
  using usfq::exec::CancelResult;
  using usfq::exec::EventApplyResult;
  using usfq::exec::ManagedOrderState;
  using usfq::exec::ManagedSubmitResult;
  using usfq::exec::OmsFault;
  using usfq::exec::ReconcileResult;
  using usfq::exec::SimNewOutcome;
  using usfq::test::check;
  std::printf("simulated broker + asynchronous OMS tests\n");

  constexpr usfq::book::Bbo market{{100, 10, 1}, {102, 10, 1}};
  usfq::exec::BrokerSimulator<16, 64> broker;
  usfq::exec::OrderManager<16> oms;
  usfq::exec::RiskGateway risk(risk_config());
  check(oms.startup_reconcile(broker.snapshot(), risk) ==
            ReconcileResult::Clean,
        "empty connected broker snapshot unlocks paper OMS");

  check(broker.enqueue_plan(
            BrokerPlan{SimNewOutcome::PartialThenCancel, 2, 102, 1, true}),
        "partial-fill plan queues");
  const usfq::exec::OrderRequest partial{
      1, 100, 102, 4, 0, usfq::Side::Bid,
      usfq::exec::TimeInForce::ImmediateOrCancel};
  auto partial_auth = risk.authorize(partial, market, 100, 100);
  check(oms.submit(std::move(partial_auth), broker, 100, risk) ==
            ManagedSubmitResult::Accepted,
        "authorized request enters pending-new state");
  check(drain(broker, oms, risk), "ack, partial, duplicate, cancel all apply");
  const auto* partial_record = oms.record(1);
  check(partial_record != nullptr &&
            partial_record->state == ManagedOrderState::Cancelled &&
            partial_record->cumulative_qty == 2 &&
            partial_record->leaves_qty == 2,
        "partial IOC closes with exact cumulative and leaves quantities");
  check(oms.duplicate_reports() == 1,
        "exact duplicate execution report is idempotent");
  check(risk.position(0) == 2 && risk.open_orders() == 0,
        "risk converts only executed quantity into position");
  check(oms.continuous_reconcile(broker.snapshot(), risk) ==
            ReconcileResult::Clean,
        "orders, positions, and cash reconcile after partial IOC");

  check(broker.enqueue_plan(BrokerPlan{SimNewOutcome::Fill, 0, 100, 1, false}),
        "offsetting fill plan queues");
  const usfq::exec::OrderRequest offset{
      2, 200, 100, 2, 0, usfq::Side::Ask,
      usfq::exec::TimeInForce::ImmediateOrCancel};
  auto offset_auth = risk.authorize(offset, market, 200, 200);
  check(oms.submit(std::move(offset_auth), broker, 200, risk) ==
            ManagedSubmitResult::Accepted &&
            drain(broker, oms, risk),
        "full fill lifecycle completes");
  check(oms.record(2)->state == ManagedOrderState::Filled &&
            risk.position(0) == 0 && risk.open_orders() == 0,
        "filled offset returns position and working exposure to zero");

  check(broker.enqueue_plan(BrokerPlan{SimNewOutcome::Reject, 0,
                                       usfq::kNullPrice, 77, false}),
        "reject plan queues");
  const usfq::exec::OrderRequest rejected{
      3, 300, 102, 1, 0, usfq::Side::Bid,
      usfq::exec::TimeInForce::ImmediateOrCancel};
  auto reject_auth = risk.authorize(rejected, market, 300, 300);
  check(oms.submit(std::move(reject_auth), broker, 300, risk) ==
            ManagedSubmitResult::Accepted &&
            drain(broker, oms, risk),
        "broker reject is a valid terminal lifecycle event");
  check(oms.record(3)->state == ManagedOrderState::Rejected &&
            risk.open_orders() == 0,
        "reject releases the full risk reservation");

  check(broker.enqueue_plan(BrokerPlan{SimNewOutcome::AckWorking}),
        "working-order plan queues");
  const usfq::exec::OrderRequest working{
      4, 400, 102, 1, 0, usfq::Side::Bid,
      usfq::exec::TimeInForce::GoodTillCancelled};
  auto working_auth = risk.authorize(working, market, 400, 400);
  check(oms.submit(std::move(working_auth), broker, 400, risk) ==
            ManagedSubmitResult::Accepted &&
            drain(broker, oms, risk),
        "new ack transitions pending order to working");
  auto resend_auth = risk.authorize(working, market, 401, 401);
  check(oms.submit(std::move(resend_auth), broker, 401, risk) ==
            ManagedSubmitResult::IdempotentReplay,
        "same client ID and identical payload is an idempotent resend");
  check(risk.open_orders() == 1 && oms.idempotent_resends() == 1,
        "idempotent resend does not duplicate working exposure");
  check(oms.cancel(4, broker, 402, risk) == CancelResult::Accepted &&
            drain(broker, oms, risk),
        "explicit cancel request reaches terminal cancel ack");
  check(oms.record(4)->state == ManagedOrderState::Cancelled &&
            risk.open_orders() == 0,
        "cancel ack closes remaining reservation exactly once");

  usfq::exec::BrokerSimulator<8, 32> restart_broker;
  usfq::exec::OrderManager<8> before_restart;
  usfq::exec::RiskGateway before_restart_risk(risk_config());
  check(before_restart.startup_reconcile(restart_broker.snapshot(),
                                         before_restart_risk) ==
            ReconcileResult::Clean,
        "restart scenario initializes");
  check(restart_broker.enqueue_plan(
            BrokerPlan{SimNewOutcome::PartialThenWorking, 2, 102, 1, false}),
        "restart partial-working plan queues");
  const usfq::exec::OrderRequest survives_restart{
      10, 1000, 102, 4, 0, usfq::Side::Bid,
      usfq::exec::TimeInForce::GoodTillCancelled};
  auto restart_auth =
      before_restart_risk.authorize(survives_restart, market, 1000, 1000);
  check(before_restart.submit(std::move(restart_auth), restart_broker, 1000,
                              before_restart_risk) ==
            ManagedSubmitResult::Accepted &&
            drain(restart_broker, before_restart, before_restart_risk),
        "partial working order exists before simulated process restart");

  const auto restart_snapshot = restart_broker.snapshot();
  usfq::exec::OrderManager<8> after_restart;
  usfq::exec::RiskGateway after_restart_risk(risk_config());
  check(after_restart.startup_reconcile(restart_snapshot, after_restart_risk) ==
            ReconcileResult::Adopted,
        "new OMS adopts broker working order at startup");
  const auto* adopted = after_restart.record(10);
  check(adopted != nullptr &&
            adopted->state == ManagedOrderState::PartiallyFilled &&
            adopted->cumulative_qty == 2 && adopted->leaves_qty == 2,
        "restart restores order lifecycle state");
  check(after_restart_risk.position(0) == 2 &&
            after_restart_risk.open_orders() == 1,
        "restart restores position and working risk exposure");
  check(after_restart.cancel(10, restart_broker, 1100,
                             after_restart_risk) == CancelResult::Accepted &&
            drain(restart_broker, after_restart, after_restart_risk),
        "adopted order remains controllable after restart");
  check(after_restart.continuous_reconcile(restart_broker.snapshot(),
                                           after_restart_risk) ==
            ReconcileResult::Clean,
        "post-restart cancel reconciles cleanly");

  auto mismatched = restart_broker.snapshot();
  ++mismatched.positions[0];
  check(after_restart.continuous_reconcile(mismatched, after_restart_risk) ==
            ReconcileResult::Mismatch &&
            after_restart.fault_code() == OmsFault::ReconciliationMismatch &&
            after_restart_risk.killed(),
        "position mismatch hard-kills instead of silently correcting");

  usfq::exec::BrokerSimulator<8, 32> reconnect_broker;
  usfq::exec::OrderManager<8> disconnected_oms;
  usfq::exec::RiskGateway disconnected_risk(risk_config());
  check(disconnected_oms.startup_reconcile(reconnect_broker.snapshot(),
                                           disconnected_risk) ==
            ReconcileResult::Clean &&
            reconnect_broker.enqueue_plan(
                BrokerPlan{SimNewOutcome::AckWorking}),
        "disconnect scenario initializes");
  const usfq::exec::OrderRequest reconnect_order{
      15, 1500, 102, 1, 0, usfq::Side::Bid,
      usfq::exec::TimeInForce::GoodTillCancelled};
  auto reconnect_auth =
      disconnected_risk.authorize(reconnect_order, market, 1500, 1500);
  check(disconnected_oms.submit(std::move(reconnect_auth), reconnect_broker,
                                1500, disconnected_risk) ==
            ManagedSubmitResult::Accepted &&
            drain(reconnect_broker, disconnected_oms, disconnected_risk),
        "working order exists before transport loss");
  reconnect_broker.disconnect();
  check(disconnected_oms.continuous_reconcile(reconnect_broker.snapshot(),
                                              disconnected_risk) ==
            ReconcileResult::Disconnected &&
            disconnected_risk.killed(),
        "disconnect latches risk kill immediately");
  reconnect_broker.reconnect();
  usfq::exec::OrderManager<8> reconnected_oms;
  usfq::exec::RiskGateway reconnected_risk(risk_config());
  check(reconnected_oms.startup_reconcile(reconnect_broker.snapshot(),
                                          reconnected_risk) ==
            ReconcileResult::Adopted,
        "new session adopts surviving order only through startup reconcile");
  check(reconnected_oms.cancel(15, reconnect_broker, 1600,
                               reconnected_risk) == CancelResult::Accepted &&
            drain(reconnect_broker, reconnected_oms, reconnected_risk) &&
            reconnected_oms.continuous_reconcile(reconnect_broker.snapshot(),
                                                 reconnected_risk) ==
                ReconcileResult::Clean,
        "reconnected session cancels and reconciles surviving order");

  usfq::exec::BrokerSimulator<4, 8> gap_broker;
  usfq::exec::OrderManager<4> gap_oms;
  usfq::exec::RiskGateway gap_risk(risk_config());
  check(gap_oms.startup_reconcile(gap_broker.snapshot(), gap_risk) ==
            ReconcileResult::Clean &&
            gap_broker.enqueue_plan(BrokerPlan{SimNewOutcome::AckWorking}),
        "sequence-gap scenario initializes");
  const usfq::exec::OrderRequest gap_order{
      20, 2000, 102, 1, 0, usfq::Side::Bid,
      usfq::exec::TimeInForce::GoodTillCancelled};
  auto gap_auth = gap_risk.authorize(gap_order, market, 2000, 2000);
  check(gap_oms.submit(std::move(gap_auth), gap_broker, 2000, gap_risk) ==
            ManagedSubmitResult::Accepted,
        "sequence-gap order submits");
  usfq::exec::BrokerEvent gap_event;
  check(gap_broker.poll(gap_event), "sequence-gap ack is available");
  gap_event.sequence = 2;
  check(gap_oms.on_broker_event(gap_event, gap_risk) ==
            EventApplyResult::Fault &&
            gap_oms.fault_code() == OmsFault::SequenceGap &&
            gap_risk.killed(),
        "missing report sequence fails closed");

  usfq::exec::BrokerSimulator<4, 8> collision_broker;
  usfq::exec::OrderManager<4> collision_oms;
  usfq::exec::RiskGateway collision_risk(risk_config());
  check(collision_oms.startup_reconcile(collision_broker.snapshot(),
                                        collision_risk) ==
            ReconcileResult::Clean &&
            collision_broker.enqueue_plan(BrokerPlan{SimNewOutcome::AckWorking}),
        "ID-collision scenario initializes");
  const usfq::exec::OrderRequest original{
      30, 3000, 102, 1, 0, usfq::Side::Bid,
      usfq::exec::TimeInForce::GoodTillCancelled};
  auto original_auth =
      collision_risk.authorize(original, market, 3000, 3000);
  check(collision_oms.submit(std::move(original_auth), collision_broker, 3000,
                             collision_risk) ==
            ManagedSubmitResult::Accepted &&
            drain(collision_broker, collision_oms, collision_risk),
        "original client ID becomes working");
  const usfq::exec::OrderRequest collision{
      30, 3001, 100, 1, 0, usfq::Side::Ask,
      usfq::exec::TimeInForce::ImmediateOrCancel};
  auto collision_auth =
      collision_risk.authorize(collision, market, 3001, 3001);
  check(collision_oms.submit(std::move(collision_auth), collision_broker, 3001,
                             collision_risk) ==
            ManagedSubmitResult::IdCollision &&
            collision_oms.fault_code() == OmsFault::IdCollision &&
            collision_risk.killed(),
        "same client ID with different payload hard-kills");

  return usfq::test::finish();
}
