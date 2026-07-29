# OMS state, reconciliation, and recovery procedure

Status: **SIMULATION VERIFIED — LIVE LOCKED**

This document is the saved execution/recovery sequence for the current system.
It separates code that is deterministic today from external broker work that
still requires certification evidence.

## 1. Before accepting any order

1. Open `ClientIdStore` under its exclusive file lock.
2. Durably reserve an ID block. Never reconstruct the next ID from an execution
   log and never reuse unused IDs after restart.
3. Connect to the broker simulator/session.
4. Request one coherent snapshot containing session ID, open orders,
   cumulative/leaves quantities, positions, and cash.
5. Run `OrderManager::startup_reconcile`.
6. Keep submission locked if the snapshot is disconnected, malformed,
   duplicated, over capacity, or inconsistent.
7. Submit only a single-use `RiskGateway::Authorization`.

`ClientIdStore::next_id()` consumes a pre-reserved in-memory value. Block
refill and filesystem sync are control-plane operations and must not run inside
market-event processing.

## 2. Valid lifecycle

```text
PendingNew -> Working -> PartiallyFilled -> Filled
     |          |              |
     |          +-> PendingCancel -> Cancelled
     |                         |
     +------------------------> Rejected
```

The implementation additionally accepts the simulator's IOC
`PartiallyFilled -> Cancelled` transition. Every fill must satisfy:

- nonzero execution ID and fill quantity;
- exact cumulative increase;
- `leaves = requested - cumulative`;
- the expected per-order sequence;
- stable client and broker order identities.

A fill converts only the executed reservation into position. A cancel/reject
releases only the unfilled remainder. Terminal messages cannot close risk twice.

## 3. Duplicate and resend rules

- Same client ID plus byte-equivalent order fields: idempotent resend; the
  duplicate risk reservation is released and no second broker order is created.
- Same client ID plus different fields: identity collision, hard kill.
- Exact duplicate of the latest broker event: count and ignore.
- Same sequence with different contents, a missing sequence, unknown order, or
  wrong session: hard kill and reconcile.

The current duplicate window stores the latest event per working order.
Production integration must map the broker's durable execution IDs and resend
window before this rule can be certified.

## 4. Timeout, disconnect, and restart

Timeout policy in the simulator is represented by an acknowledged working order
with no fill (a simulated GTC order). The coordinator requests cancel only
after new acknowledgement and waits for cancel ack; absence of terminal
confirmation is not treated as cancellation. The synchronous `PaperOms`
explicitly refuses GTC authorization because it implements IOC semantics only.

On disconnect:

1. latch the hard kill;
2. stop new submissions;
3. preserve the last local state without guessing remote outcomes;
4. reconnect into a new session;
5. obtain a fresh coherent broker snapshot;
6. create/recover the OMS through `startup_reconcile`;
7. cancel or otherwise control adopted working orders;
8. run continuous reconciliation.

A session change is never silently applied to a running manager. The simulated
restart test restores a partially filled working order, position, cash,
cumulative quantity, leaves quantity, and working risk before cancellation.

## 5. Continuous reconciliation

At a quiescent snapshot boundary compare:

- active client IDs and immutable order fields;
- broker order IDs;
- cumulative and leaves quantities;
- active order count;
- positions for every compact instrument;
- cash for every compact instrument;
- connection and session ID.

Any difference is a hard kill. The current implementation deliberately reports
the mismatch; it does not overwrite a running manager with remote values.

## 6. Paired-leg emergency unwind

Both spread legs are risk-authorized before the first paper IOC is sent. If
either leg is not completely filled:

1. release any unsent authorization;
2. read actual filled quantity from execution reports;
3. for each nonzero fill, create the exact opposite order at the current touch;
4. require `authorize_reduce_only`;
5. submit bounded IOC unwind orders;
6. verify both instrument positions are zero;
7. record attempts, fills, and failures;
8. hard-kill regardless of recovery success.

`leg_execution_failure_recovered` means inventory reached zero, not that the
strategy is safe to resume. `leg_execution_failure` can include explicit
residual inventory and requires operator incident handling.

## 7. Evidence and remaining external work

Automated evidence:

- `client_id_store_test`: locking, durable block reservation, restart skip,
  exhaustion without hot-path I/O, corruption refusal;
- `simulated_oms_test`: ack, full/partial fill, IOC cancel, reject, working-order
  timeout/cancel, duplicate report, idempotent resend, restart adoption,
  disconnect/reconnect, sequence gap, identity collision, and continuous
  reconciliation mismatch;
- `leg_unwind_test`: first-leg partial, second-leg partial, successful flatten,
  insufficient unwind liquidity, residual inventory, and latched kill.

Still required before live order entry:

- real broker/FCM adapter and certification environment;
- broker-specific execution-ID/resend/session semantics;
- durable execution/audit journal and crash-boundary fault injection;
- real account cash, fees, margin, and settlement mapping;
- independent emergency kill and operator reset ceremony;
- paper soak across roll, maintenance, disconnect, and recovery windows.
