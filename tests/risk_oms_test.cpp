// SPDX-License-Identifier: MIT
#include <array>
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

  usfq::exec::RiskGateway invalid_side_risk(config());
  check(invalid_side_risk.authorize(
      {50, 100, 102, 1, 0, usfq::Side::None,
       usfq::exec::TimeInForce::ImmediateOrCancel},
      market, 100, 100).reason() == usfq::exec::RiskReject::InvalidOrder,
        "side-unspecified order fails closed");

  const usfq::exec::OrderRequest emergency_flatten{
      6, 103, 100, 3, 0, usfq::Side::Ask,
      usfq::exec::TimeInForce::ImmediateOrCancel};
  auto reduce_only =
      risk.authorize_reduce_only(emergency_flatten, market, 103, 103);
  check(reduce_only.allowed(),
        "strictly reducing emergency order remains available after kill");
  check(oms.submit(std::move(reduce_only), market, 103, risk) ==
            usfq::exec::PaperOms<8>::SubmitResult::Filled &&
            risk.position(0) == 0,
        "reduce-only authorization can flatten but does not clear kill");
  check(risk.killed(), "emergency flatten leaves hard kill latched");
  check(risk.authorize_reduce_only(
      {7, 104, 102, 1, 0, usfq::Side::Bid,
       usfq::exec::TimeInForce::ImmediateOrCancel},
      market, 104, 104).reason() == usfq::exec::RiskReject::NotReduceOnly,
        "reduce-only path cannot open or enlarge exposure");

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

  usfq::exec::PaperOms<2> ioc_only;
  auto resting_authorization = negative_price_risk.authorize(
      {21, 201, -9, 1, 0, usfq::Side::Bid,
       usfq::exec::TimeInForce::GoodTillCancelled},
      negative_market, 201, 201);
  check(resting_authorization.allowed(),
        "risk can authorize a broker-managed resting order");
  check(ioc_only.submit(std::move(resting_authorization), negative_market, 201,
                        negative_price_risk) ==
            usfq::exec::PaperOms<2>::SubmitResult::UnsupportedTimeInForce &&
            negative_price_risk.open_orders() == 0,
        "IOC paper executor refuses GTC without leaking reservation");

  // Aggregate depth sweep: a marketable IOC consumes each eligible level up to its
  // limit and reports a quantity-weighted average fill. It never invents liquidity
  // beyond the supplied book depth.
  auto sweep_config = config();
  sweep_config.instruments[0].max_order_qty = 10;
  sweep_config.instruments[0].max_abs_position = 10;
  usfq::exec::RiskGateway sweep_risk(sweep_config);
  usfq::exec::PaperOms<8> sweep_oms;
  sweep_oms.mark(0, 101, sweep_risk);
  const usfq::book::Bbo sweep_market{{100, 10, 1}, {102, 2, 1}};
  const std::array<usfq::book::Level, 3> asks{{
      {102, 2, 1}, {103, 3, 2}, {105, 4, 1}}};
  auto sweep_buy = sweep_risk.authorize(
      {30, 300, 103, 5, 0, usfq::Side::Bid,
       usfq::exec::TimeInForce::ImmediateOrCancel},
      sweep_market, 300, 300);
  check(sweep_buy.allowed(), "depth-sweep buy is risk authorized");
  check(sweep_oms.submit(std::move(sweep_buy), sweep_market, 300,
                         sweep_risk, asks) ==
            usfq::exec::PaperOms<8>::SubmitResult::Filled,
        "IOC consumes multiple eligible ask levels");
  check(sweep_oms.report(0).filled_qty == 5 &&
            sweep_oms.report(0).fill_price == 102 &&
            sweep_risk.position(0) == 5,
        "depth sweep reports full quantity and integer VWAP");
  check(sweep_oms.marked_pnl(sweep_risk) == -8,
        "depth-sweep marked PnL uses exact per-level cash, not rounded VWAP");

  usfq::exec::RiskGateway sell_sweep_risk(sweep_config);
  usfq::exec::PaperOms<8> sell_sweep_oms;
  sell_sweep_oms.mark(0, 101, sell_sweep_risk);
  const usfq::book::Bbo sell_sweep_market{{100, 2, 1}, {102, 10, 1}};
  const std::array<usfq::book::Level, 3> bids{{
      {100, 2, 1}, {99, 3, 2}, {97, 4, 1}}};
  auto sweep_sell = sell_sweep_risk.authorize(
      {33, 303, 99, 5, 0, usfq::Side::Ask,
       usfq::exec::TimeInForce::ImmediateOrCancel},
      sell_sweep_market, 303, 303);
  check(sell_sweep_oms.submit(std::move(sweep_sell), sell_sweep_market, 303,
                              sell_sweep_risk, bids) ==
            usfq::exec::PaperOms<8>::SubmitResult::Filled &&
            sell_sweep_oms.report(0).filled_qty == 5 &&
            sell_sweep_oms.report(0).fill_price == 99 &&
            sell_sweep_risk.position(0) == -5 &&
            sell_sweep_oms.marked_pnl(sell_sweep_risk) == -8,
        "sell IOC sweeps bid depth best-first with exact cash accounting");

  usfq::exec::RiskGateway partial_risk(sweep_config);
  usfq::exec::PaperOms<8> partial_oms;
  partial_oms.mark(0, 101, partial_risk);
  auto limited_buy = partial_risk.authorize(
      {31, 301, 102, 5, 0, usfq::Side::Bid,
       usfq::exec::TimeInForce::ImmediateOrCancel},
      sweep_market, 301, 301);
  check(partial_oms.submit(std::move(limited_buy), sweep_market, 301,
                           partial_risk, asks) ==
            usfq::exec::PaperOms<8>::SubmitResult::PartiallyFilledCancelled &&
            partial_oms.report(0).filled_qty == 2 &&
            partial_risk.position(0) == 2,
        "IOC stops at its limit and cancels quantity beyond eligible depth");

  usfq::exec::RiskGateway invalid_depth_risk(sweep_config);
  usfq::exec::PaperOms<8> invalid_depth_oms;
  auto invalid_depth_order = invalid_depth_risk.authorize(
      {32, 302, 103, 1, 0, usfq::Side::Bid,
       usfq::exec::TimeInForce::ImmediateOrCancel},
      sweep_market, 302, 302);
  const std::array<usfq::book::Level, 2> malformed_asks{{
      {103, 3, 1}, {102, 2, 1}}};
  check(invalid_depth_oms.submit(std::move(invalid_depth_order), sweep_market,
                                 302, invalid_depth_risk,
                                 malformed_asks) ==
            usfq::exec::PaperOms<8>::SubmitResult::InvalidDepth &&
            invalid_depth_risk.open_orders() == 0 &&
            invalid_depth_risk.position(0) == 0 &&
            invalid_depth_oms.report_count() == 0,
        "malformed or non-touch-first sweep fails closed without leaking risk");

  return usfq::test::finish();
}
