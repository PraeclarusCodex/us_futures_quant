# USFQ devam raporu — 2026-07-31

## Sonuç

Claude'un yarım bıraktığı `depth sweep` paper-execution işi tamamlandı, gerçek
Databento ESU6/ESZ6 capture üzerinde tekrar doğrulandı ve performance metrics içindeki
önemli bir sayım hatası düzeltildi. Sistem historical replay ve paper simulation için
çalışıyor. Fakat strateji şu an zarar ediyor; bu nedenle gerçek para ile işlem açmak
için hazır değil ve `--live` bilerek kilitli tutuluyor.

## Devralınan nokta

Claude; Databento fetch workflow, DBN adapter, trade blotter, cost model,
significance gate ve ilk performance metrics katmanını commit etmişti. Commit edilmemiş
yarım iş şunlardı:

- MBO book'tan aggregate depth çıkarma;
- Paper OMS'in birden fazla price level tüketmesi;
- buy tarafı için başlangıç testleri.

Bu yarım kod doğrudan kabul edilmedi; fail-closed sınırlar ve karşı yön testleri
eklenerek tamamlandı.

## Bu devamda tamamlananlar

1. `MboBook::depth`

   - Bid için yüksekten düşüğe, Ask için düşükten yükseğe best-first level üretir.
   - Sabit kapasiteli caller buffer kullanır; hot path'te allocation yapmaz.
   - İstenen aggregate quantity bulunduğunda taramayı durdurur.

2. `PaperOms` aggregate fill model

   - IOC order yalnızca limit içine giren gerçek aggregate depth'i tüketir.
   - Depth'in ilk level'ı BBO touch ile aynı değilse veya sıralama bozuksa
     `InvalidDepth` ile fail closed olur.
   - Cash/P&L her level'ın gerçek fiyatıyla hesaplanır; `ExecutionReport` integer VWAP
     gösterir.
   - Yetersiz depth full fill uydurmaz; partial fill + cancel üretir.

3. `ReplayEngine` entegrasyonu

   - Her normal leg ve emergency reduce-only unwind için en fazla 64 level sabit stack
     buffer'a alınır.
   - Partial/unfilled leg mevcut hedge/unwind policy'yi tetikler ve engine durur.

4. Performance metrics düzeltmesi

   - Eski kod entry pair ve exit pair'i ayrı ayrı “round trip” sayıyordu.
   - Artık `completed_pairs` paired action, `completed_round_trips` ise gerçekten
     kapanmış trade sayısıdır.
   - Sharpe/Sortino/drawdown/CVaR yalnız successful exit sonrası closed-trade equity
     serisinden hesaplanır.

5. UI ve dokümantasyon

   - Control panel ve dashboard paired action ile round trip'i ayrı gösterir.
   - README, Architecture, Contract Reference, Roadmap ve Live Readiness yeni fill
     modeline göre güncellendi.

## Gerçek veri sonucu

Kaynak: licensed Databento `GLBX.MDP3` MBO, ESU6 + ESZ6, 15,962,987 record.

| Ölçüm | Sonuç |
|---|---:|
| Replay health | healthy |
| Paired actions | 22 |
| Closed round trips | 11 |
| Execution reports | 44 |
| Leg failures | 0 |
| Final positions | 0 / 0 |
| Gross P&L | -$1,762.50 |
| Commission | -$110.00 |
| Slippage | -$550.00 |
| Net P&L | -$2,422.50 |
| Sharpe (per round trip, non-annualized) | -1.789 |
| Sortino (per round trip, non-annualized) | -0.873 |
| Win rate | 0.0% |
| Profit factor | 0.00 |
| Max drawdown | -$2,422.50 |
| Worst-decile CVaR | -$422.50 |

Bu sonuç “sistem bozuk” demek değildir; mekanik calendar-spread örneğinin bu veri ve
cost varsayımları altında edge üretmediğini gösterir. Position açılabilir hale gelmek
ile kârlı ve güvenli position açmak aynı şey değildir.

## Doğrulama kanıtı

| Gate | Sonuç |
|---|---:|
| Release + warnings-as-errors | 21/21 PASS |
| Databento Release | 23/23 PASS |
| ASan/UBSan | 21/21 PASS |
| Databento ASan/UBSan | 23/23 PASS |
| TSan | 21/21 PASS |
| One-command `codex_check.sh` | PASS |
| Real DBN replay | healthy, flat inventory |

## Profesyonel production yapıya göre kalanlar

Öncelik sırası şöyledir:

1. **Validated edge:** roll-adjusted continuous futures, train/validation/test
   separation, nested walk-forward, parameter-neighborhood stability, confidence
   intervals ve 2× cost stress. Şimdiki sonuç `NO-TRADE`.
2. **Execution realism:** passive FIFO queue position, feed/order/cancel latency,
   market impact, hidden liquidity ve calendar-spread combo atomicity.
3. **Live market data:** Databento live snapshot/heartbeat/reconnect/intraday replay,
   symbol remap ve exchange status handling.
4. **IBKR Paper:** callback state machine, order-ID reconciliation, pacing, durable
   journal ve long soak. İlk dış execution yalnız IBKR Paper olmalı.
5. **Production risk:** notional/margin/session/expiry/halt limits, independent kill
   channel, broker-side controls ve startup/continuous reconciliation.
6. **Operations:** structured audit log, metrics/alerts/watchdog, disk-full/network
   partition/clock-step drills ve contract-roll soak.

Bu gate'ler bitmeden gerçek `live trading` profesyonel olarak savunulamaz.

## Tekrar çalıştırma

```bash
cd /Users/efeurersoy/us_futures_quant
./tools/codex_check.sh
./tools/paper_demo.sh
```

Control panel açık ise browser'dan `http://127.0.0.1:8787` adresi
kullanılır. Panel yalnız local paper replay başlatır; `--live` açmaz.
