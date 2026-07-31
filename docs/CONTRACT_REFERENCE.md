# CME equity-index contract reference

`include/usfq/ref/instrument_ref.hpp` is the single source of truth for CME
equity-index futures contract data. It replaces ES-like values copied by hand into a
config with validated, header-only, allocation-free reference data. Everything is
exact integer math in the engine's native 1e-9 price scale, so it is deterministic
and identical between backtest and live.

This file is **reference data, not a trading recommendation**, and it does not unlock
live trading. See [`LIVE_READINESS.md`](LIVE_READINESS.md).

## Products

| Root | Description               | Tick (pts) | `tick_raw` (1e-9) | Point value | Tick value |
|------|---------------------------|-----------:|------------------:|------------:|-----------:|
| ES   | E-mini S&P 500            | 0.25       | 250,000,000       | $50.00      | $12.50     |
| MES  | Micro E-mini S&P 500      | 0.25       | 250,000,000       | $5.00       | $1.25      |
| NQ   | E-mini Nasdaq-100         | 0.25       | 250,000,000       | $20.00      | $5.00      |
| MNQ  | Micro E-mini Nasdaq-100   | 0.25       | 250,000,000       | $2.00       | $0.50      |
| YM   | E-mini Dow ($5)           | 1.00       | 1,000,000,000     | $5.00       | $5.00      |
| MYM  | Micro E-mini Dow ($0.50)  | 1.00       | 1,000,000,000     | $0.50       | $0.50      |
| RTY  | E-mini Russell 2000       | 0.10       | 100,000,000       | $50.00      | $5.00      |
| M2K  | Micro E-mini Russell 2000 | 0.10       | 100,000,000       | $5.00       | $0.50      |

Point values are stored as integer USD cents; tick value is verified against the
published specs at compile time (`static_assert`). The ES tick is consistent with the
tick observed in the licensed ES DBN definition schema (`250,000,000`).

## P&L conversion

`marked_pnl` / `pnl_raw` from the paper OMS is `Σ price·qty` in the 1e-9 scale. Convert
to dollars with the product's point value:

```
cents = pnl_raw_to_cents(pnl_raw, spec.point_value_cents)
```

For example the checked-in sample replay reports `pnl_raw = -400,000,000`; at ES's
$50/pt that is exactly **-$20.00**. This is how an operator sets `max_daily_loss`
(expressed in raw units) from a dollar limit.

## Expiry and roll

- **Expiry / last trade day**: the third Friday of the contract month (Special
  Opening Quotation). `expiry_date(year, month)` returns the civil date.
  Holiday adjustment (e.g. Good Friday) is **not** modeled — an explicit non-claim.
- **Roll**: `roll_date(year, month)` returns the Thursday eight days before expiry.
  This is a **liquidity convention, not an exchange rule**. Measure the real roll
  from volume / open interest in the actual data before relying on it.

Contracts are quarterly only (H, M, U, Z → Mar, Jun, Sep, Dec).

## Price-limit bands

`compute_limit_bands(spec, reference_price)` returns the CME/NYSE market-wide
circuit-breaker decline tiers (7% / 13% / 20% from the prior-day settlement) and the
±7% overnight band, each rounded to the tick. These are the published rule tiers;
**verify exact levels and rounding against the current CME rulebook** before use.

## Symbols

`parse_contract_symbol("ESU6", pivot_year)` → `{root=ES, month=9, year=2026}`.
`format_contract_symbol("ES", 9, 2026, /*two_digit=*/false)` → `"ESU6"`.

The CME single-digit-year convention is ambiguous over a decade; pass the capture's
reference year as `pivot_year` (the ESU6/ESZ6 licensed set used 2026). A single digit
resolves to the year in `[pivot-4, pivot+5]` ending in that digit; a two-digit year is
`2000+YY`.

## Operator tool

Build `usfq_contract_ref` (always built) and query a symbol; an optional settlement
price adds the price-limit bands:

```bash
./build/usfq_contract_ref --symbol ESZ6 --pivot-year 2026 --settlement 7500.00
```

It writes one JSON object. Exit `64` on a usage error, `65` on an unrecognized symbol.

## Runtime config binding

A runtime config may optionally bind its compact instruments to a validated product
with the integer key `contract_product` (index into the product table above:
`0=ES, 1=MES, 2=NQ, 3=MNQ, 4=YM, 5=MYM, 6=RTY, 7=M2K`). A calendar spread's two legs
share one product, so a single code covers both.

When set, the loader **cross-checks** that `tick_size_raw` equals that product's
reference tick and rejects the config (`invalid_value`) otherwise — a hand-copied
tick can no longer silently disagree with the declared contract. The key is optional
and unbound by default, so existing configs are unaffected.

```text
tick_size_raw=250000000
contract_product=0        # ES — loader verifies tick_size_raw == 250,000,000
```

## Execution costs

The paper OMS reports marked P&L **net of costs**. For IOC orders it validates and
consumes aggregate crossing-side depth best-first, but never beyond the order limit
or supplied depth. The current calendar strategy submits at the touch (paying the
spread). Two optional per-contract, per-fill costs use raw P&L units:

```text
commission_per_contract_raw=50000000   # $2.50 on ES (ref::commission_raw_from_cents(ES, 250))
slippage_per_contract_raw=250000000    # one ES tick (0.25 pt = $12.50) of adverse slippage
```

Express a real dollar figure in raw units with `ref::commission_raw_from_cents(spec,
cents)` (or `ref::raw_from_cents`). The replay JSON reports `gross_pnl_raw`,
`commission_raw`, `slippage_raw`, and the net `pnl_raw`; `tools/paper_demo.sh` prints
the USD breakdown.

## What remains

Holiday-adjusted expiry, per-leg distinct products, and non-equity-index products
(e.g. CME rates, energy, metals) are open. The reference does not assert any edge and
does not change the live lock.
