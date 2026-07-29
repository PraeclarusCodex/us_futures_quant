// SPDX-License-Identifier: MIT
#include <cstdio>
#include <utility>

#include "test_support.hpp"
#include "usfq/exec/paper_oms.hpp"

namespace {

usfq::exec::RiskConfig config() {
  usfq::exec::RiskConfig result;
  result.instruments[0] = {1, 4, 5, 2};
  result.max_market_age_ns = 1000;
  result.max_open_orders = 2;
  result.max_orders_per_second = 10;
  result.max_daily_loss = 1000;
  return result;
}

}  // namespace

int main() {
  using usfq::test::check;
  std::printf("risk + paper OMS tests\n");
  const usfq::book::Bbo market{{100, 10, 1}, {102, 3, 1}};

  usfq::exec::RiskGateway risk(config());
  usfq::exec::PaperOms<8> oms;
  oms.mark(0, 101, risk);

  const usfq::exec::OrderRequest buy{1, 100, 102, 4, 0, usfq::Side::Bid,
                                     usfq::exec::TimeInForce::ImmediateOrCancel};
  auto approved = risk.authorize(buy, market, 100, 100);
  check(approved.allowed(), "valid IOC order is authorized");
  check(risk.open_orders() == 1, "authorization reserves working order");
  const auto result = oms.submit(std::move(approved), market, 100, risk);
  check(result == usfq::exec::PaperOms<8>::SubmitResult::PartiallyFilledCancelled,
        "IOC fills displayed quantity and cancels remainder");
  check(risk.position(0) == 3, "fill updates position");
  check(risk.open_orders() == 0, "IOC closes working reservation");
  check(oms.report(0).filled_qty == 3, "execution report records partial fill");
  check(oms.marked_pnl(risk) == -3, "marked PnL known answer");
  check(!approved.allowed(), "authorization is single-use");

  const usfq::exec::OrderRequest too_large{2, 101, 102, 3, 0, usfq::Side::Bid,
                                           usfq::exec::TimeInForce::ImmediateOrCancel};
  check(risk.authorize(too_large, market, 101, 101).reason() ==
            usfq::exec::RiskReject::MaxPosition,
        "position plus working exposure enforces limit");

  const usfq::exec::OrderRequest fat_finger{3, 102, 90, 1, 0, usfq::Side::Ask,
                                            usfq::exec::TimeInForce::ImmediateOrCancel};
  check(risk.authorize(fat_finger, market, 102, 102).reason() ==
            usfq::exec::RiskReject::PriceCollar,
        "fat-finger price collar rejects order");

  const usfq::exec::OrderRequest stale{4, 0, 102, 1, 0, usfq::Side::Bid,
                                      usfq::exec::TimeInForce::ImmediateOrCancel};
  check(risk.authorize(stale, market, 0, 1001).reason() ==
            usfq::exec::RiskReject::StaleMarket,
        "stale decision is rejected");

  risk.kill();
  check(risk.authorize({5, 100, 102, 1, 0, usfq::Side::Bid,
                        usfq::exec::TimeInForce::ImmediateOrCancel},
                       market, 100, 100).reason() == usfq::exec::RiskReject::KillSwitch,
        "hard kill switch cannot be bypassed");

  auto rate_config = config();
  rate_config.max_orders_per_second = 1;
  usfq::exec::RiskGateway rate_risk(rate_config);
  auto first = rate_risk.authorize(
      {10, 100, 102, 1, 0, usfq::Side::Bid,
       usfq::exec::TimeInForce::ImmediateOrCancel}, market, 100, 100);
  check(first.allowed(), "first order passes rate gate");
  rate_risk.release(first);
  rate_risk.release(first);
  check(rate_risk.open_orders() == 0, "double release is harmless");
  check(rate_risk.authorize(
      {11, 101, 102, 1, 0, usfq::Side::Bid,
       usfq::exec::TimeInForce::ImmediateOrCancel}, market, 101, 101).reason() ==
        usfq::exec::RiskReject::OrderRate,
        "rolling one-second rate limit rejects burst");

  usfq::exec::RiskGateway negative_price_risk(config());
  const usfq::book::Bbo negative_market{{-10, 5, 1}, {-9, 5, 1}};
  auto negative_price_order = negative_price_risk.authorize(
      {20, 200, -9, 1, 0, usfq::Side::Bid,
       usfq::exec::TimeInForce::ImmediateOrCancel},
      negative_market, 200, 200);
  check(negative_price_order.allowed(), "valid negative futures price is supported");
  negative_price_risk.release(negative_price_order);

  return usfq::test::finish();
}
