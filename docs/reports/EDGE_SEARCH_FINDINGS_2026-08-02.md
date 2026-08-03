# Edge search — findings (2026-08-02)

**Verdict: firm NO-TRADE.** Across **four hypothesis classes** (three taker + one maker),
**four markets**, and **four frequencies** — 129 pre-registered candidates — **zero** clear
the multiple-testing gate and hold out-of-sample. No edge was found; none was fabricated.
`--live` stays LOCKED.

This report exists so the search is not blindly repeated and so no one talks themselves
into a mirage. Every number below is reproducible with the commands in the last section.

## Method (the honesty gates)

- **Pre-registered families.** A fixed set of rules × parameters, chosen before looking,
  run once. Adding rules until one passes is p-hacking and was deliberately not done.
- **Drift adjustment.** Single-instrument returns subtract the unconditional per-bar drift,
  so the test measures *timing skill*, not the market's beta.
- **Bonferroni family-wise gate.** The sign test's alpha is divided by the family size, so
  looking at many candidates does not manufacture a false positive.
- **Out-of-sample split.** Design on the early ~65%, validate on the held-out late ~35%,
  with an embargo ≥ the longest horizon. A candidate only "holds" if it clears the gate
  *in-sample* AND stays positive *out-of-sample*.
- **Integer-only & deterministic.** Every statistic is fixed-point, reproducible byte-for-byte.

## What was tested

| Class | Tool | Data (bars) | Candidates | Result |
|---|---|---|---|---|
| Single-instrument timing | `usfq_research` | ES daily (1,557), NQ daily (3,578), NQ hourly (67,742), ES minute (354,136), CL daily (3,573), GC daily (3,083) — 6 datasets × 18 | 108 | 0 hold |
| Microstructure (OFI) | `usfq_micro` | ES MBO (14.3M events) | 6 | 0 pass |
| Cross-instrument relative value | `usfq_pairs` | ES↔NQ spread (1,533 common days) | 12 | 0 hold |
| Passive market-making (maker) | `usfq_maker` | ES MBO (14.3M events, 20,348 fills) | 3 | 0 pass |
| **Total** | | | **129** | **0 hold** |

Rules (timing): momentum 10/20, mean-reversion after 2/3 down closes, 20-day breakout,
5/20 MA cross, at horizons {1,5,10}. Microstructure: OFI event-bars {200,1000,5000} × {1,3}.
Relative value: spread z-score windows {20,60} × thresholds {1.0,2.0} × horizons {1,5,10}.
Maker: symmetric two-sided touch quoting, mark-out horizons {10,100,1000} book-updates.

## Notable result — why out-of-sample matters

On **NQ hourly**, three rules cleared the in-sample sign-test gate (they won more often
than not). But their mean returns were not clearly positive even in-sample, and all three
**vanished out-of-sample** (held-out CI straddles zero). A high win rate with occasional
large losses is a mirage; the held-out test is what tells the truth. The OOS split earned
its keep immediately by rejecting these three.

## The maker angle — spread capture vs. adverse selection

The three taker classes above all *cross* the spread, so they must overcome it. The maker
probe (`usfq_maker`) tests the opposite thesis: continuously rest one lot at the touch on
both sides, *earn* the half-spread on the fills you get, and see whether adverse selection
gives it back. It drives the real price-time queue model (`exec::MakerOrder`, validated
against the GLBX MDP 3.0 stream) so a passive fill is charged the true cost of standing in
line, and marks each fill out against the mid 10 / 100 / 1000 book-updates later, net of a
$5 round-trip commission. On the licensed ESU6 MBO (20,348 fills):

| Mark-out horizon | Win rate | Mean P&L / fill | 95% CI |
|---|---|---|---|
| 10 updates | 28.2% | −$6.10 | [−$6.17, −$6.01] |
| 100 updates | 44.8% | −$5.34 | [−$5.49, −$5.19] |
| 1000 updates | 49.1% | −$5.10 | [−$5.57, −$4.62] |

The shape *is* the finding. At a short horizon the fills are heavily adversely selected —
you get filled precisely as the mid moves through you (win rate 28%). As the horizon grows,
adverse selection decays and the win rate approaches a coin flip, so the raw spread capture
roughly breaks even against adverse selection — but the mean loss then converges to almost
exactly the **commission**. Passive quoting cannot beat the fee here. Every CI is entirely
below zero; 0 of 3 horizons survive the Bonferroni gate. Firm NO-TRADE.

## Markets, and why the negative is broad

- ES / NQ (equity indices), CL (energy), GC (metals) — different asset classes and regimes.
  NQ rose +24,043 pt (a huge bull market), CL went essentially nowhere (+33 pt), yet no
  simple rule beat any of them by timing.
- The two most correlated instruments (ES, NQ) do not offer a profitable mean-reverting
  pair either — they are arbitraged too efficiently for a retail-cost spread trade.

## Cost of the data

Total market-data spend for this entire search: **~$0.77** — NQ daily + hourly, CL daily,
GC daily (licensed Databento OHLCV). ES daily/minute and the ES MBO were already licensed.

## Reproduce

```bash
./tools/setup_databento.sh          # build the DBN-enabled tools if needed
./tools/edge_search.sh              # single-instrument timing, per instrument, with OOS
./build-dbn/usfq_micro 42140870 data/private/GLBX-20260729-WRLNVMU5F8/glbx-mdp3-20260728.mbo.ESU6.dbn.zst
./build-dbn/usfq_pairs data/private/GLBX-20260729-HGPE6JWQVF/GLBX-20260729-HGPE6JWQVF/*ohlcv-1d*.dbn.zst \
  -- data/private/nq/nq.ohlcv-1d.dbn.zst
./tools/maker_probe.sh              # passive market-making, adverse-selection mark-out
```

A shareable dashboard of these results is published as a private Artifact.

## Honest conclusion

Simple, low-cost systematic edges are not present in these markets at these frequencies
with these four classes of rules — taker timing, order-flow, relative value, and passive
market-making alike. This is the expected result for efficient, liquid futures — it is a
*feature* of the discipline, not a failure of the engine.

A genuine edge from here would require a **different kind of input**, not more rules on the
same data: e.g., higher-frequency execution edges (needs colocation and real queue/latency
capture — see the FIFO/latency work in the engine), longer or alternative-data histories,
or a fundamentally different signal source. Until such an edge exists and clears **every**
gate above out-of-sample, the engine remains REPLAY/PAPER only and `--live` exits 64.
