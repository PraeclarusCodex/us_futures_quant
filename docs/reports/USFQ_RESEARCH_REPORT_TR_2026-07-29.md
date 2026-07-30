# USFQ Research Raporu — 2026-07-29

Durum: **RESEARCH/PAPER ONLY — NO-TRADE — LIVE LOCKED**

Bu rapor, lisanslı Databento `ES.v.0` OHLCV/Statistics verisi ve bir günlük
`ESU6/ESZ6` MBO capture üzerinde yapılan doğrulamayı özetler. Bu bir yatırım
tavsiyesi veya kârlılık iddiası değildir.

[Görsel PDF raporunu aç](../../output/pdf/USFQ_Research_Report_TR_2026-07-29.pdf)

## Net sonuç

Sistem teknik olarak sağlıklı çalışıyor fakat mevcut Long setup'ların hiçbiri
research gate'i geçmiyor. Bu nedenle sistemin doğru kararı pozisyon açmamak:

```text
decision = NO-TRADE
actionable = false
--live = LOCKED
```

Daily slow structure tamamen bearish değil: `SMA21 > SMA50 > SMA100 > SMA200`.
Ancak son close `EMA20` altında, Hoffman slope negatif, Daily `MACD histogram`
negatif ve Minute `RSI14` 74.39. Son barda `Trend Pullback`, `Breakout
Acceptance` veya `Support Reversal` candidate oluşmadı. MBO execution gate
olmadan yalnız indicator sonucu emir üretilmiyor.

![Son market context](../../output/reports/screenshots/01_market_context.png)

## Bu turda sistemi nasıl güçlendirdik?

Yeni `PurgedForwardAnalyzer`, provisional forward diagnostic'teki başlıca
ölçüm hatalarını fail-closed biçimde azaltıyor:

- candidate sonrası entry yalnızca bir sonraki barın `open` fiyatından alınır;
- aynı setup/horizon için açık outcome varken yeni candidate bastırılır
  (`suppressed_overlap`);
- instrument değişiminde, yani contract roll sınırını geçen outcome sonuçtan
  çıkarılır (`excluded_roll`);
- veri sonundaki tamamlanmamış horizon ayrı raporlanır (`incomplete_tail`);
- fixed-capacity ve integer fixed-point hesap korunur;
- Daily için en az 100, Minute için en az 1.000 bağımsız observation ve
  provisional 1.0-point round-trip cost sonrası pozitif ortalama birlikte
  sağlanmadan `research_gate_passed=true` olamaz.

Bu hâlâ bir strategy backtest değildir. Session segmentation, roll-adjusted
return, real commission/spread/slippage/queue modeli ve untouched walk-forward
fold sonuçları tamamlanmadan alpha iddiası üretilemez.

## Son closed-bar market context

### Daily — 2026-07-28 UTC

| Ölçüm | Değer | Yorum |
|---|---:|---|
| Close | 7,494.75 | `EMA20` ve `SMA21` altında |
| SMA21 / 50 / 100 / 200 | 7,536.75 / 7,508.015 / 7,369.685 / 7,107.745 | Slow MA stack bullish |
| EMA20 (Hoffman) | 7,511.568 | Close altında kaldı |
| RSI14 | 48.34 | Neutral |
| MACD histogram / change | -10.966 / +2.953 | Negatif, fakat iyileşiyor |
| Support / Resistance | 7,411.75 / 7,632.00 | Entry değil, context level |
| Hoffman slope / ATR | -33.47% | Fast trend gate başarısız |
| Context confirmations | 3 / 5 | Tek başına yeterli değil |

### One-minute — son bar

Close 7,494.75; `SMA21 > SMA50 > SMA100`, `RSI14=74.39`, `MACD
histogram=+0.173` fakat histogram change negatiftir. Kısa vadeli yükseliş
momentumu görülse de RSI overbought ve hiçbir setup candidate oluşmadı.

## Purged diagnostic sonucu

Daily pozitif görünen bazı gross sonuçlar çok küçük örnekleme dayanıyor ve
minimum sample gate'i geçmiyor:

| Setup | Horizon | Observation | Suppressed overlap | 1-point cost sonrası ortalama | Gate |
|---|---:|---:|---:|---:|---|
| Trend Pullback | 1 | 47 | 0 | -2.543 pt | FAIL |
| Trend Pullback | 5 | 27 | 18 | -0.222 pt | FAIL |
| Trend Pullback | 20 | 17 | 26 | +40.074 pt | FAIL — N < 100 |
| Breakout | 1 | 17 | 0 | +7.529 pt | FAIL — N < 100 |
| Breakout | 5 | 14 | 3 | +40.554 pt | FAIL — N < 100 |
| Breakout | 20 | 9 | 5 | +65.278 pt | FAIL — N < 100 |

Minute örnek sayıları yeterli olsa da bütün setup/horizon kombinasyonları
provisional cost stress altında negatiftir:

| Setup | 1 bar | 5 bar | 20 bar |
|---|---:|---:|---:|
| Trend Pullback | -1.009 pt | -1.007 pt | -1.010 pt |
| Breakout | -1.014 pt | -1.098 pt | -0.954 pt |
| Support Reversal | -0.981 pt | -0.932 pt | -1.004 pt |

![Research gates](../../output/reports/screenshots/02_research_gates.png)

Bu sonuç “strateji asla çalışmaz” demek değildir. Mevcut provisional threshold
ve context-only candidate tanımının standalone edge göstermediğini söyler.
Threshold'ları aynı veri üzerinde sessizce optimize edip sonucu iyi göstermek
yasaktır.

## Session-aware blocked walk-forward

Minute history CME Central Time ve US DST kurallarıyla ayrıldı:

```text
RTH:    99.029 bar  (08:30-15:00 CT)
ETH:   255.107 bar  (kalan açık Globex dakikaları)
Closed:      0 bar
```

Saat referansları:
[CME E-mini S&P 500 trading hours](https://www.cmegroup.com/education/lessons/product-e-mini-s-and-p)
ve
[NIST Daylight Saving Time rules](https://www.nist.gov/pml/time-and-frequency-division/popular-links/daylight-saving-time-dst).

Daily için 3, RTH ve ETH için ayrı ayrı 5 blocked fold kullanıldı. Her fold:

```text
Train -> 20-bar Embargo -> untouched Test
```

Training yalnız minimum observation gate'ini karşılayan ve provisional
1.0-point round-trip cost sonrası pozitif kalan setup/horizon'ı seçebilir.
Daily, RTH ve ETH fold'larının hiçbirinde bu şartları sağlayan model çıkmadı:

| Scope | Fold | Selected fold | Selected untouched OOS |
|---|---:|---:|---:|
| Daily | 3 | 0 | 0 observation |
| RTH | 5 | 0 | 0 observation |
| ETH | 5 | 0 | 0 observation |

Bu sıfır sonuç test yapılmadığı anlamına gelmez. Train gate başarısız olduğunda
untouched Test tarafında trade üretmemek, data snooping'i engelleyen
fail-closed davranıştır.

Ayrı etiketlenen fixed-specification OOS diagnostic'in provisional cost sonrası
ortalamaları:

| Session / Setup | 1 bar | 5 bar | 20 bar |
|---|---:|---:|---:|
| RTH Trend Pullback | -0.985 | -1.007 | -0.722 |
| RTH Breakout | -0.945 | -1.091 | -0.854 |
| RTH Support Reversal | -1.005 | -1.127 | -1.674 |
| ETH Trend Pullback | -1.020 | -1.068 | -1.236 |
| ETH Breakout | -1.094 | -1.196 | -1.068 |
| ETH Support Reversal | -0.982 | -0.979 | -1.355 |

Her değer negatiftir. Bu matrix executed strategy sonucu değildir; mevcut
fixed threshold'ların OOS rejection evidence'ıdır.

![Session-aware walk-forward](../../output/reports/screenshots/03_walk_forward.png)

## Gerçek data ve engine kanıtı

- Databento Batch jobs:
  `GLBX-20260729-HGPE6JWQVF`, `GLBX-20260729-99T3LRFP5B`,
  `GLBX-20260729-LKSWLSNN8J`;
- toplam gerçek charge: `$1.35308422148228`;
- 1.557 Daily bar, 354.136 Minute bar, 751.305 Statistics record;
- bütün package/file size ve SHA-256 kontrolleri official Batch client ile
  geçti;
- OHLCV'de invalid bar ve per-instrument timestamp regression yok;
- MBO mapping: `ESU6=42140870`, `ESZ6=10252`;
- merged MBO replay: 15.962.987 event, `healthy=true`, `engine_fault=none`;
- peak book capacity: near 11.121 order / 1.426 level, far 127 order / 109
  level; configured 65.536 order / 8.192 level limitinin %50 kabul sınırının
  altında;
- `signals=0`, `position_near=0`, `position_far=0`: validation replay trade
  açmadı.

Continuous series unadjusted'dır. Condition dosyalarındaki degraded günler ve
Cumartesi missing kayıtları calibration sırasında açık exclusion/caveat olarak
korunmalıdır.

## Software doğrulaması

```text
Release + warnings-as-errors                 17/17 PASS
ASan + UBSan + warnings-as-errors            17/17 PASS
Databento v0.62.1 Release                    19/19 PASS
Databento v0.62.1 ASan + UBSan               19/19 PASS
Real Daily/Minute context under sanitizers   PASS
Real Daily/RTH/ETH walk-forward              PASS
Real Definition/MBO/Statistics inspection    PASS
Real merged MBO replay under sanitizers      PASS
No-argument usage gate                       exit 64
Mixed-timeframe fail-closed gate             exit 65
Negative --live gate                         exit 64
```

`--live` kilidini yalnız kod değişikliği açamaz. Real broker adapter,
reconciliation, account permissions ve paper certification tamamlanmalıdır.

## Bundan sonra

1. Continuous contract için roll-adjusted return katmanı ekle.
2. Training fold içinde parameter-neighborhood seçimini predeclared grid ile
   yap; yalnız sonraki untouched fold'a uygula.
3. Commission, Bid/Ask spread, slippage, impact ve conservative fill/queue
   modelini instrument bazında kalibre et.
4. Selected MBO günlerinde `OFI`, Book Imbalance, aggressive flow, spread ve
   Volume Profile'ı gerçek execution gate olarak birleştir.
5. Aynı engine'i IBKR Paper ortamında startup/continuous reconciliation,
   disconnect, duplicate, reject, partial fill ve emergency flatten soak
   testlerinden geçir.

Bu kapılar geçilene kadar tahmini Long pozisyon alınmayacak ve canlı emir
üretilmeyecektir.
