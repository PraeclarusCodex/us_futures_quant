# Architecture and decisions

## Honest operating envelope

This project uses low-latency engineering patterns but targets an individual
running research, replay, paper, and eventually broker-routed MFT/stat-arb.
Direct microsecond HFT requires exchange connectivity, colocation, redundant
feed arbitration, certified order-entry sessions, hardware timestamping, and
operational staff. Those are deployment capabilities, not C++ compiler flags.

## Correct data paths

There are two valid, separate paths into the same normalized `MboEvent`:

```text
Databento historical/live
  -> DBN MboMsg (already normalized and fixed-layout)
  -> Databento adapter
  -> usfq::md::MboEvent

Direct CME connectivity
  -> redundant UDP A/B arbitration + recovery
  -> generated CME MDP 3.0 SBE codecs
  -> direct CME adapter
  -> usfq::md::MboEvent
```

The first path must not decode CME SBE again. Databento's official clients use
DBN on disk, on the wire, and in memory and expose the same record structures for
historical and live services. The second path needs generated SBE flyweights plus
packet arbitration and recovery before normalization.

Current code implements the normalized replay boundary and an optional official
Databento `DbnStore` historical adapter. Its field mapper is compile-tested
against Databento C++, but a licensed real-file known-answer and the live adapter
remain P0 because they require data access, contract mappings, and recovery tests.

## Event and book semantics

- `MboEvent` is a 56-byte trivially-copyable POD.
- Negative futures prices are valid. Only `kNullPrice` is a missing-price
  sentinel; risk collars continue to work across zero.
- Add inserts an order. Cancel subtracts the cancellation quantity and removes
  the order at zero. Modify replaces price/size. Clear discards all state.
- Trade, Fill, and None do not mutate resting state; Databento accompanies
  executions with Cancel records that do.
- State is strategy-visible only after `F_LAST`.
- DBN `sequence` is channel-level. A filtered symbol stream can legitimately
  jump, so gaps are not inferred from `sequence + 1`. Backward sequences are
  stale; `F_MAYBE_BAD_BOOK` is an explicit gap and stops the engine.
- Snapshot sequences are reconstruction metadata and are accepted until the
  snapshot's final record.
- `ts_recv` drives replay ordering and pre-trade freshness. `ts_event` remains
  available for exchange-time research; using it as the snapshot clock would
  make old resting orders look like newly arriving events.
- Orders and price levels use fixed open-addressed tables. The book never
  allocates while processing. Capacity overflow poisons the book rather than
  truncating it.

The current book aggregates BBO quantities and tracks individual order IDs. It
does not yet preserve exact FIFO queue order/priority, so passive queue-position
simulation is not claimed.

## Execution safety boundary

```text
CalendarSpreadStrategy
  -> two OrderRequest intents
  -> RiskGateway authorizes and reserves both legs
  -> PaperOms accepts Authorization only
  -> fill/cancel updates working exposure and position
```

Risk checks include:

- hard kill and marked daily-loss gate;
- configured instrument and positive values;
- two-sided, uncrossed, fresh market;
- price collar/fat-finger bound;
- maximum order quantity;
- position plus same-side working-order exposure;
- maximum open orders;
- exact rolling one-second order-rate bound.

For paired execution, both legs are authorized before the first is sent. Any
partial/unfilled leg triggers a bounded reduce-only unwind for every actual
fill. A reduce-only authorization can operate while the hard kill is latched,
but can never open, cross through zero, or enlarge a position. Whether flattening
succeeds or leaves residual inventory, the engine stops and remains killed.

For paper IOC execution, `ReplayEngine` copies at most 64 aggregate levels from the
crossing side into a fixed stack buffer. `PaperOms` validates that depth against the
current touch and strict best-to-worse price ordering, then consumes only levels
inside the order limit. P&L uses exact per-level cash; the report price is an integer
VWAP. Malformed supplied depth fails closed; the empty optional argument preserves
the legacy touch-only path for isolated unit/simulator callers. `ReplayEngine` always
supplies book depth. This improves aggressive-fill realism, but it is not a passive
FIFO queue, market-impact, latency, or hidden-liquidity model.

The separate asynchronous OMS simulation boundary is:

```text
OrderRequest
  -> RiskGateway::Authorization
  -> OrderManager (pending-new/working/partial/pending-cancel/terminal)
  -> deterministic BrokerSimulator
  -> sequenced BrokerEvent
  -> fill + working exposure update
  -> continuous broker snapshot reconciliation
```

The manager starts locked. A connected startup snapshot must be validated before
submission. It adopts broker working orders after a simulated restart, restores
positions/cash/working exposure, ignores an exact duplicate of the latest
report, and hard-kills on sequence gaps, identity collisions, invalid
transitions, session changes, disconnects, or reconciliation differences.
`ClientIdStore` durably reserves ID blocks under an exclusive file lock; its
hot-path `next_id()` performs no I/O. Restart intentionally skips unused IDs
instead of risking reuse.

This is broker-independent simulated evidence. It is not proof that any real
FCM's event vocabulary, session recovery, cash fields, or resend rules have been
mapped correctly.

## Research sources

- [Databento DBN encoding](https://databento.com/docs/standards-and-conventions/databento-binary-encoding)
- [Databento MBO schema](https://databento.com/docs/schemas-and-data-formats/mbo)
- [Databento resting-order state management](https://databento.com/docs/examples/order-book/order-tracking)
- [Databento live/historical parity](https://databento.com/docs/api-reference-live/client/live-blocking)
- [CME MDP 3.0 dissemination and recovery](https://cmegroupclientsite.atlassian.net/wiki/spaces/EPICSANDBOX/pages/457222936/)
- [CME MBO book management](https://cmegroupclientsite.atlassian.net/wiki/spaces/EPICSANDBOX/pages/457605721)
- [Real Logic SBE generator](https://github.com/real-logic/simple-binary-encoding/wiki/Sbe-Tool-Guide)
- [CME risk controls and kill switch](https://www.cmegroup.com/tools-information/webhelp/globex-credit-controls/Content/Getting-Started.html)
