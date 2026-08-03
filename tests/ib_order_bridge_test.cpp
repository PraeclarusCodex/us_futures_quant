// SPDX-License-Identifier: MIT
// Known-answer test for the engine-order <-> IB-order bridge (ib_order_bridge.hpp).
// It proves that an engine `exec::OrderRequest` translated to an IB order and encoded is
// byte-for-byte the reference PLACE_ORDER (cross-checked against the same v157 golden the
// ib_orders test pins), that a LMT price formats correctly, and that a broker fill price
// string parses back into the engine's 1e-9 raw scale (round-trip with the formatter).
#include <cstdio>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "usfq/broker/ib_order_bridge.hpp"
#include "usfq/broker/ib_orders.hpp"
#include "usfq/broker/ib_wire.hpp"
#include "usfq/core/types.hpp"
#include "usfq/exec/order.hpp"
#include "usfq/ref/instrument_ref.hpp"

namespace {

usfq::exec::OrderRequest engine_order(std::uint64_t coid, usfq::Side side,
                                      usfq::Qty qty, usfq::Price limit) {
  usfq::exec::OrderRequest o;
  o.client_order_id = coid;
  o.created_ts = 0;
  o.limit_price = limit;
  o.qty = qty;
  o.instrument_id = 0;
  o.side = side;
  o.tif = usfq::exec::TimeInForce::ImmediateOrCancel;
  return o;
}

}  // namespace

int main() {
  using usfq::test::check;
  using namespace usfq::broker::ib;
  using usfq::Price;
  using usfq::Side;
  std::printf("ib_order_bridge tests\n");

  const usfq::ref::ContractSpec* mes = usfq::ref::find_product("MES");
  check(mes != nullptr, "MES product is defined in the reference");
  const ContractRoute route{"202609", "CME", "USD", "FUT"};

  // 1) Engine BUY 1 MES market order, encoded via the bridge, equals the pinned v157
  //    golden (the exact field list the official IB client emits — same as ib_orders_test).
  const std::vector<std::string> golden = {
      "3", "1", "0", "MES", "FUT", "202609",
      "0.0", "", "", "CME", "", "USD",
      "", "", "", "", "BUY", "1",
      "MKT", "", "", "", "", "",
      "", "0", "", "1", "0", "0",
      "0", "0", "0", "0", "0", "",
      "0", "", "", "", "", "",
      "", "", "0", "", "-1", "0",
      "", "", "0", "", "", "0",
      "0", "", "0", "", "", "",
      "", "", "0", "", "", "",
      "", "0", "", "", "", "",
      "", "", "", "", "", "",
      "0", "", "", "0", "0", "",
      "", "0", "", "0", "0", "0",
      "0", "", "1.7976931348623157e+308", "1.7976931348623157e+308",
      "1.7976931348623157e+308", "1.7976931348623157e+308",
      "1.7976931348623157e+308", "0", "", "", "", "1.7976931348623157e+308",
      "", "", "", "", "0", "0",
      "0", ""};
  const OrderRequest buy_mkt =
      to_ib_order(engine_order(1, Side::Bid, 1, usfq::kNullPrice), *mes, route, 1);
  check(encode_place_order_fields(buy_mkt) == golden,
        "engine BUY 1 MES MKT -> bridge -> encoded == v157 golden");

  // 2) A limit (non-sentinel) engine order becomes a LMT at the tick-rounded price.
  const Price px = 7559'500'000'000LL;  // 7559.50 in 1e-9 raw
  const OrderRequest sell_lmt =
      to_ib_order(engine_order(2, Side::Ask, 2, px), *mes, route, 42);
  check(sell_lmt.action == "SELL", "Side::Ask maps to SELL");
  check(sell_lmt.quantity == 2, "quantity carries through");
  check(sell_lmt.order_id == 42, "IB orderId is the one supplied");
  check(sell_lmt.order_type == "LMT", "a priced engine order becomes LMT");
  check(sell_lmt.lmt_price == "7559.5", "limit price formats with no floating point");
  check(sell_lmt.symbol == "MES" && sell_lmt.last_trade == "202609",
        "contract fields come from the spec + route");

  // 3) Action mapping, including the untradeable None.
  check(ib_action(Side::Bid) == "BUY", "ib_action Bid -> BUY");
  check(ib_action(Side::Ask) == "SELL", "ib_action Ask -> SELL");
  check(ib_action(Side::None).empty(), "ib_action None -> empty (untradeable)");

  // 4) Fill-price parse-back: the inverse of format_price_raw, round-tripping exactly for
  //    tick-aligned prices, and parsing a raw broker string into 1e-9 raw scale.
  const Price tick = mes->tick_raw;
  for (Price raw : {7559'500'000'000LL, 7560'250'000'000LL, 100'000'000'000LL,
                    12'750'000'000LL}) {
    const std::string formatted = format_price_raw(raw, tick);
    check(ib_price_raw_from_string(formatted, tick) == raw,
          "format_price_raw -> ib_price_raw_from_string round-trips");
  }
  check(ib_price_raw_from_string("7559.5", tick) == 7559'500'000'000LL,
        "parse \"7559.5\" -> 7559.5e9 raw");
  check(ib_price_raw_from_string("5000", tick) == 5000'000'000'000LL,
        "parse integer \"5000\" -> 5000e9 raw");
  check(ib_price_raw_from_string("-12.25", tick) == -12'250'000'000LL,
        "parse negative decimal");
  check(ib_price_raw_from_string("", tick) == usfq::kNullPrice,
        "empty string parses fail-closed to kNullPrice");
  check(ib_price_raw_from_string("abc", tick) == usfq::kNullPrice,
        "non-numeric string parses fail-closed to kNullPrice");
  // Sub-tick input is snapped to the nearest tick (0.25 for MES): 7559.30 -> 7559.25.
  check(ib_price_raw_from_string("7559.30", tick) == 7559'250'000'000LL,
        "sub-tick price is rounded to the instrument tick");

  return usfq::test::finish();
}
