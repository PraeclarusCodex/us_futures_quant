# Research methodology

How the research toolkit composes into an honest edge-validation process. The guiding
rule is **fail-closed**: a strategy is `NO-TRADE` until it clears *every* gate below,
and `--live` stays locked regardless of any research result (see
[LIVE_READINESS.md](LIVE_READINESS.md)). None of these steps assert an edge; they
measure a return series and refuse to over-claim.

Everything here is integer/fixed-point and deterministic, so a result is reproducible
byte-for-byte and cannot silently drift between machines.

## 0. Data preparation

- **Roll-adjusted continuous series.** A stitched front-month series jumps at each
  contract roll; left unremoved, those jumps corrupt every indicator (SMA/EMA/ATR) and
  the drawdown. `research/roll_adjust.hpp` removes the jumps additively while
  preserving intra-contract returns. (Non-claim: the gap is the stitched transition
  jump; the exact roll spread needs both contracts' concurrent settlements.)
- **Train / validation / test separation.** Never select parameters on the data you
  report OOS results on. The blocked walk-forward enforces `Train → Embargo → untouched
  Test` per session bucket (RTH/ETH), and the 20-bar embargo prevents leakage across
  the boundary.

## 1. Signals → realized returns

Convert a signal stream into a realized per-trade return series with
`research/strategy_backtest.hpp`: next-bar-open entry, exit at the close after a fixed
horizon, a round-trip cost, non-overlapping positions, and a contract roll cancels an
open position. This is the object every downstream metric consumes.

## 2. Costs are not optional

The paper OMS already pays the spread (it fills at the touch) and now consumes real
aggregate depth for larger orders. On top of that, charge a realistic per-contract
`commission_per_contract_raw` and adverse `slippage_per_contract_raw`; marked P&L is
reported net of both. A candidate that is only profitable gross is not a candidate.

## 3. The gates (all must pass)

| Gate | Tool | Passes when |
|------|------|-------------|
| Cost-stressed expectancy | walk-forward selector | mean net return > 0 after the round-trip cost |
| **Cost robustness** | cost-stress monotonicity | still selected at **2×** cost (a fragile edge un-selects) |
| **Multiple testing** | `multiple_testing.hpp` (MANDATORY) | hit rate beats a fair coin at a 5% *family-wise* (Bonferroni) bar over the candidates compared |
| **Uncertainty** | bootstrap CI (`performance_metrics.hpp`) | the mean-return 95% CI lies **entirely above 0** |
| **Parameter stability** | `parameter_stability.hpp` | the best parameter sits on a plateau, not an isolated spike |
| Risk-adjusted quality | Sharpe / Sortino / max drawdown / CVaR | positive and economically sane, not a lottery |

A single failing gate means `NO-TRADE`. The significance gate is wired into selection
so a fold cannot be selected on expectancy alone.

## 4. Worked example — the calendar-spread demo (real ES data)

Running the mechanical example through the whole pipeline on the licensed ESU6/ESZ6
capture (11 closed round trips):

```text
walk-forward selected folds ............ 0   (RTH and ETH)
mean round-trip return 95% CI .......... [-$297.50, -$152.05]   entirely below 0
Sharpe / Sortino ....................... -1.789 / -0.873
win rate / profit factor ............... 0.0% / 0.00
hit-rate significant (5%) .............. no
```

Every gate fails. The CI lying entirely below zero means the loss is statistically
real, not noise. Decision: **NO-TRADE**. This is the toolkit working correctly — it
is *supposed* to reject a strategy with no edge.

## 5. What a *validated* edge would require

Beyond clearing the gates above on the current data, an honest go/no-go also needs:

1. **More data** — multiple contract cycles and market regimes, not one MBO day plus
   one year of minutes. This means additional licensed market data (a cost the
   operator must approve per query).
2. **Nested / rolling out-of-sample** across several periods, with parameter-neighborhood
   stability holding in each.
3. **Execution realism** the current paper model does not yet have: passive FIFO queue
   position, feed→order and cancel latency, market impact, and combo atomicity.
4. **A paper soak** across rolls and maintenance windows through a real broker (IBKR
   Paper first), then an independent live review — only after 1–3.

Until all of that is evidence, not intention, live trading is not defensible and
stays locked.

## Non-claims

These tools quantify a series; they do not create edge, and passing them on one
dataset is necessary but not sufficient. Data-snooping across many strategies re-opens
the multiple-testing problem at the portfolio level; the family-wise gate controls it
only within a single sweep. Reproducibility is guaranteed by the integer math, not the
correctness of any economic hypothesis.
