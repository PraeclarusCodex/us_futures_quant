# Long-only strategy research contract

Durum: **FEATURE/SIGNAL TESTLERİ TAMAM — ALPHA CALIBRATION BEKLİYOR —
LIVE KAPALI**

Bu modül “çok indicator aynı anda yeşilse al” yaklaşımı değildir. Her karar üç
ayrı katmandan geçer:

```text
Daily/slow context                 Session location
SMA/EMA/RSI/MACD/ATR         +     Volume Profile/POC/HVN
              \                     /
               -> setup candidate <-
                         |
                 MBO execution gate
             OFI/depth/aggressor flow
                         |
                explainable LongSignal
                         |
       (ileride) RiskGateway -> paper OMS
```

`LongSignal` bir `OrderRequest` değildir. Strategy katmanı doğrudan executor'a
emir gönderemez; gerçek bir entegrasyonda intent yine zorunlu
`RiskGateway::authorize` kontrolünden geçmek zorundadır.

## Implemented features

### Trend ve momentum

- `SMA21`, `SMA50`, `SMA100`, `SMA200`;
- `EMA21`;
- Hoffman yaklaşımı için `EMA20`;
- Wilder `RSI14` ve `ATR14`;
- klasik `MACD(12,26,9)`;
- önceki 20 completed bar'dan rolling Support/Resistance;
- current bar volume / önceki `SMA20(volume)` oranı.

Indicator state yalnızca completed bar ile güncellenir. Breakout için kullanılan
`prior_resistance`, karar verilen current bar'ı içermez; bu açık bir
no-lookahead kuralıdır.

Rob Hoffman kaynaklarında trend filtresi chart üzerinde yükselen/düşen EMA20 ve
görsel “45 derece” diliyle anlatılır. Chart açısı zoom ve eksen ölçeğine bağlı
olduğu için sistem bunu doğrudan kodlamaz. Bunun yerine:

```text
hoffman_slope_atr_bps =
  (EMA20[now] - EMA20[5 bars ago]) / ATR14 * 10,000
```

kullanılır. Böylece aynı eşik farklı fiyat ölçeklerinde karşılaştırılabilir.
Buradaki “Hoffman MA” yorumu EMA20 trend/pullback filtresidir; kullanıcı farklı
bir proprietary script kastediyorsa formülü ayrıca doğrulanmalıdır.

### Volume ve market microstructure

- exact trade-at-price session `Volume Profile`;
- `Point of Control (POC)`;
- POC hacminin configurable oranını aşan en yakın `HVN Support/Resistance`;
- en yüksek hacimli ilk üç price node;
- aggressive Buy/Sell ve side-unknown volume ayrı muhasebe;
- rolling aggressive-buy ratio;
- top-of-book depth imbalance;
- rolling, current depth ile normalize edilmiş best-level `OFI`;
- spread/tick ve fixed-capacity sağlık kontrolleri.

`Volume Profile` yalnızca MBO `Trade` event'ini sayar. `Fill` event'i ayrıca
sayılmaz; aynı execution volume'u iki kez saymak yasaktır. Side `None` olan
trade toplam hacme girer fakat aggressive Buy olarak varsayılmaz.

## Long setup families

### 1. Trend Pullback

- bullish higher-timeframe context;
- EMA20/HVN Support çevresine kontrollü pullback;
- kabul edilen RSI bandı;
- pozitif veya toparlanan MACD histogram;
- en az iki bağımsız execution confirmation.

Amaç yükselişin uzağından chase etmek değil, bullish regime içinde likit bir
location'da tekrar başlayan order flow'u yakalamaktır.

### 2. Breakout Acceptance

- current close, önceki 20-bar Resistance'ın en az configured buffer üstünde;
- rolling average'a göre volume expansion;
- breakout RSI bandı ve pozitif MACD;
- normal confirmation'a ek olarak en az bir strong OFI/depth/aggressor ölçümü.

Resistance current bar'a bakılarak üretilmez. Böylece aynı bar'ın high değerini
önceden biliyormuş gibi davranan look-ahead hatası engellenir.

### 3. Support Reversal

- uzun dönem bullish regime korunuyor;
- POC/HVN veya rolling Support yakınında fiyat;
- RSI pullback bandında;
- MACD histogram kötüleşmek yerine yukarı dönüyor;
- MBO execution flow pozitif.

Bu setup, genel trend bearish iken dip yakalamaya çalışmaz.

## Exit policy

Bir long position için signal-level exit:

- EMA20 eksi ATR buffer altında structural break;
- rolling Support veya POC altında confirmed break;
- veya negatif MACD/RSI ile negatif OFI, zayıf Bid depth ve düşük aggressive
  buying birlikte görülürse tetiklenir.

Entry sırasında ayrıca Support ve ATR'den deterministic bir
`protective_stop` referansı üretilir. Bu reference henüz gerçek broker stop
order değildir. Order lifecycle ve emergency flatten yalnızca OMS/Risk katmanı
tarafından yönetilebilir.

## Calibration ve “optimal” tanımı

Kod içindeki default eşikler **provisional safety defaults** değerleridir; alpha
kanıtı değildir. Bir parameter set ancak aşağıdaki süreçten sonra aday olabilir:

1. `ohlcv-1d` ile en az 400 session, tercihen 3–5 yıllık context;
2. `ohlcv-1m` ile farklı volatility/session regime'leri;
3. `trades/TBBO` ile Volume Profile ve aggressor cross-check;
4. seçilmiş günlerde `MBO` ile OFI/depth/queue davranışı;
5. contract roll günleri ayrılmış, purged/embargoed walk-forward split;
6. fee, Bid/Ask spread, slippage, market impact ve conservative fill modeli;
7. training'de seçilen parametrenin yalnızca sonraki untouched fold'da
   değerlendirilmesi;
8. parameter-neighborhood stability, trade-count sufficiency, drawdown ve
   2x-cost stress testi.

Tek bir dönemde en yüksek P&L veren parameter “optimal” kabul edilmez. Gerçek
Databento dosyaları gelmeden expectancy, Sharpe, drawdown veya kârlılık sonucu
üretilmeyecektir.

## Current verified evidence

- Release warnings-as-errors: bütün testler green;
- ASan/UBSan: bütün testler green;
- optional Databento C++ mapper build: bütün testler green;
- licensed ESU6/ESZ6 MBO: 15,962,987-record full replay healthy;
- licensed `ES.v.0` context: 1,557 daily bars, 354,136 minute bars, and
  751,305 statistics records downloaded with official size/SHA-256 checks;
- SMA/EMA/RSI exact known answers;
- no-lookahead rolling Resistance;
- Volume Profile/POC/HVN known answers;
- side-unknown trade attribution;
- OFI normalization and capacity failure;
- positive, contradictory, wide-spread, no-pyramiding, breakout, reversal and
  structural-exit scenarios.

The overlap-purged, context-only next-bar-open diagnostic found no current
candidate on the final `2026-07-28` historical bar. It permits only one active
candidate per setup/horizon, purges outcomes crossing a contract roll, and
reports incomplete tail outcomes. Default one-minute candidates met the
1,000-observation gate but every setup/horizon average remained negative after
a provisional 1-point round-trip cost. Daily breakout averages were positive
after that provisional cost, but only 17/14/9 independent observations were
available at 1/5/20 bars versus the 100-observation gate. Consequently all
research gates failed. The continuous series is unadjusted and conditions
include degraded dates. This diagnostic deliberately does not promote or
silently optimize thresholds; session-aware, purged walk-forward selection and
untouched folds remain required.

Türkçe operator özeti:
[`USFQ_RESEARCH_REPORT_TR_2026-07-29.md`](reports/USFQ_RESEARCH_REPORT_TR_2026-07-29.md).

The next verification layer now separates the one-minute history into
`99,029` RTH and `255,107` ETH bars using CME Central Time and US DST rules.
Each session runs through five blocked folds with a 20-bar embargo. Training
may select only a setup/horizon that meets the observation gate and remains
positive after a provisional 1-point round-trip cost. No Daily, RTH, or ETH
fold qualified, so selected untouched OOS observations are zero by design.
The separately reported fixed-specification OOS matrix was negative after the
provisional cost for every RTH and ETH setup/horizon combination. This is
stronger rejection evidence, not proof that a parameter search has been
completed. Roll adjustment, parameter-neighborhood stability, real execution
costs, and MBO confirmation remain required.

Güncel durum (2026-08-01): calibration için gereken **araç seti artık mevcut ve
test'li** — roll-adjustment (`research/roll_adjust.hpp`), parameter-neighborhood
stability (`research/parameter_stability.hpp`), tam metrikler + bootstrap CI
(`research/performance_metrics.hpp`), cost-stress monotonicity ve **zorunlu**
family-wise significance gate (walk-forward selection'a bağlı), commission/slippage
cost model, ve signals→returns event-driven backtest (`research/strategy_backtest.hpp`).
Süreç [RESEARCH_METHODOLOGY.md](RESEARCH_METHODOLOGY.md)'de. Gerçek ES paper koşusunda
mean round-trip return %95 CI = [−$297.50, −$152.05] (tamamı sıfırın altında), Sharpe
−1.789, significance 0 fold: **firm NO-TRADE**. Kalan gerçek gereksinim artık kod
değil, **daha fazla lisanslı veri** (birden fazla contract cycle/regime) ve MBO
confirmation. Live kapalı.

Research basis:

- [Databento MBO schema](https://databento.com/docs/schemas-and-data-formats/mbo)
- [Cont, Kukanov, Stoikov — The Price Impact of Order Book Events](https://arxiv.org/abs/1011.6402)
- [Databento schema guide](https://databento.com/docs/schemas-and-data-formats/whats-a-schema)
