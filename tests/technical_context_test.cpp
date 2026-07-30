// SPDX-License-Identifier: MIT
#include <cstdio>

#include "test_support.hpp"
#include "usfq/research/technical_context.hpp"

namespace {

usfq::research::Bar bar(std::int64_t index, usfq::Price close,
                        usfq::Qty volume = 100) {
  return {index * 60, (index + 1) * 60, close - 2, close + 5,
          close - 5, close, volume};
}

}  // namespace

int main() {
  using usfq::test::check;
  std::printf("technical context tests\n");

  usfq::research::RollingSma<3> sma;
  check(sma.update(10) == usfq::kNullPrice &&
            sma.update(20) == usfq::kNullPrice &&
            sma.update(30) == 20,
        "SMA seeds after its full window");
  check(sma.update(60) == 37,
        "SMA rolls without retaining expired observation");

  usfq::research::Ema<3> ema;
  check(ema.update(10) == usfq::kNullPrice &&
            ema.update(20) == usfq::kNullPrice &&
            ema.update(30) == 20,
        "EMA uses an SMA seed");
  check(ema.update(40) == 30, "EMA applies alpha 2/(period+1)");

  usfq::research::WilderRsi<2> rsi;
  check(rsi.update(100) && rsi.update(110) && rsi.update(100) &&
            rsi.ready() && rsi.value_bps() == 5'000,
        "Wilder RSI known answer balances one gain and one loss");

  usfq::research::TechnicalContext context;
  const usfq::research::Bar invalid{
      0, 60, 100, 90, 110, 100, 10};
  check(!context.update(invalid), "invalid OHLC ordering fails closed");
  context.reset();

  bool increasing_accepted = true;
  for (std::int64_t i = 0; i < 200; ++i) {
    increasing_accepted =
        context.update(bar(i, 10'000 + i * 10)) && increasing_accepted;
  }
  check(increasing_accepted, "completed increasing bars accepted");
  const auto& snapshot = context.snapshot();
  check(context.healthy() && snapshot.ready,
        "all long-horizon indicators become ready after 200 bars");
  check(snapshot.close == 11'990 && snapshot.sma200 == 10'995,
        "SMA200 exact known answer");
  check(snapshot.sma21 == 11'890 && snapshot.sma50 == 11'745 &&
            snapshot.sma100 == 11'495,
        "SMA21/50/100 exact known answers");
  check(snapshot.rsi14_bps == 10'000,
        "monotonic gains produce RSI 100");
  check(snapshot.macd > 0 &&
            snapshot.hoffman_slope_atr_bps > 0,
        "uptrend produces positive MACD and normalized Hoffman slope");
  check(snapshot.prior_resistance == 11'985,
        "rolling resistance excludes the bar being evaluated");
  check(snapshot.volume_ratio_bps == 10'000,
        "constant volume equals its prior rolling average");

  usfq::research::TechnicalContext flat;
  bool flat_accepted = true;
  for (std::int64_t i = 0; i < 40; ++i) {
    flat_accepted = flat.update(bar(i, 5'000)) && flat_accepted;
  }
  check(flat_accepted, "flat bars accepted");
  check(flat.snapshot().rsi14_bps == 5'000,
        "flat market RSI is neutral instead of divide-by-zero");

  return usfq::test::finish();
}
