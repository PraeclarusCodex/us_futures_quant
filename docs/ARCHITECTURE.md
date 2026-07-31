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
Databento `DbnStore` historical adapter. Its field mapper is tested against
Databento C++ and hardened against an undefined price on a book-placing record, and
the historical path is validated on a licensed 15,962,987-record ESU6/ESZ6 MBO
capture (healthy, flat inventory). The **live** adapter remains P0 — it needs live
data access, symbol-remap/status handling, and snapshot/heartbeat/reconnect recovery.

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

## Research and strategy layer

Strategy research is deliberately separated from execution: the research code emits
candidates and measurements only and can never construct an order or reach the
`RiskGateway`. It is integer/fixed-point end-to-end (no floating point) so results are
byte-for-byte reproducible.

```text
bars (OHLCV) / MBO
  -> TechnicalContext (SMA/EMA, Wilder RSI/ATR, MACD, rolling levels)
     + microstructure features (OFI, trade flow)
  -> long setups (trend-pullback / breakout / support-reversal)  [research signals]
  -> PurgedForwardAnalyzer (next-open entry, horizon exit, overlap-purged, roll-purged)
  -> PurgedWalkForwardEvaluator (Train -> Embargo -> untouched Test, per session)
     + mandatory family-wise significance gate
  -> decision: NO-TRADE unless every gate passes  (--live stays locked regardless)
```

Gate components:

- **Contract reference** (`ref/instrument_ref.hpp`): validated CME equity-index specs
  (tick, point value, expiry = third Friday, roll convention, price-limit bands,
  symbol parse/format). `ref/risk_limits.hpp` derives risk limits and dollar↔raw.
- **Session clock** (`research/session_clock.hpp`): allocation-free CME Central-Time
  classifier (RTH `08:30–15:00`, ETH, closed) with the post-2007 US DST rule.
- **Cost model**: the paper OMS pays the spread at the touch and charges configurable
  per-contract commission and slippage; marked P&L is reported net of costs.
- **Data-snooping control** (`research/multiple_testing.hpp`): a Bonferroni-corrected
  binomial sign test, MANDATORY in the walk-forward — a fold must clear both the
  cost-stressed expectancy and the family-wise significance bar to be selected.

Measurement toolkit (all integer-only, known-answer tested):

- **Performance metrics** (`research/performance_metrics.hpp`): Sharpe, Sortino, max
  drawdown, CVaR/tail loss, win rate, profit factor, turnover (128-bit integer sqrt),
  and a deterministic bootstrap confidence interval for the mean return.
- **Roll adjustment** (`research/roll_adjust.hpp`): additive back-adjustment removing
  front-month roll jumps while preserving intra-contract returns.
- **Parameter stability** (`research/parameter_stability.hpp`): rejects an isolated
  overfit spike vs. a stable plateau across a parameter sweep.
- **Event-driven backtest** (`research/strategy_backtest.hpp`): turns a signal stream
  into a realized per-trade return series that feeds the metrics and CI directly.

On the licensed capture the mechanical calendar-spread example is a firm NO-TRADE:
the walk-forward selects zero folds and the mean round-trip return's 95% bootstrap CI
lies entirely below zero. See [RESEARCH_METHODOLOGY.md](RESEARCH_METHODOLOGY.md) for
how these compose into an edge-validation process, and [LIVE_READINESS.md](LIVE_READINESS.md)
for the gates that remain.

## Research sources

- [Databento DBN encoding](https://databento.com/docs/standards-and-conventions/databento-binary-encoding)
- [Databento MBO schema](https://databento.com/docs/schemas-and-data-formats/mbo)
- [Databento resting-order state management](https://databento.com/docs/examples/order-book/order-tracking)
- [Databento live/historical parity](https://databento.com/docs/api-reference-live/client/live-blocking)
- [CME MDP 3.0 dissemination and recovery](https://cmegroupclientsite.atlassian.net/wiki/spaces/EPICSANDBOX/pages/457222936/)
- [CME MBO book management](https://cmegroupclientsite.atlassian.net/wiki/spaces/EPICSANDBOX/pages/457605721)
- [Real Logic SBE generator](https://github.com/real-logic/simple-binary-encoding/wiki/Sbe-Tool-Guide)
- [CME risk controls and kill switch](https://www.cmegroup.com/tools-information/webhelp/globex-credit-controls/Content/Getting-Started.html)
