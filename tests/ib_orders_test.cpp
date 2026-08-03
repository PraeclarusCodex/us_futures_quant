// SPDX-License-Identifier: MIT
// Known-answer test for the IB PLACE_ORDER / CANCEL_ORDER encoders. The golden field
// list below was captured from the OFFICIAL IB client (ibapi) for a MES market order at
// server version 157 — so this asserts our encoder is byte-for-byte identical to the
// reference, offline, with no Gateway needed.
#include <cstdio>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "usfq/broker/ib_orders.hpp"

int main() {
  using usfq::test::check;
  using namespace usfq::broker::ib;
  std::printf("ib_orders tests\n");

  // Ground truth: official ibapi PLACE_ORDER for BUY 1 MES 202609 MKT, orderId 1, v157.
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

  OrderRequest buy{};
  buy.order_id = 1;
  buy.symbol = "MES";
  buy.sec_type = "FUT";
  buy.last_trade = "202609";
  buy.exchange = "CME";
  buy.currency = "USD";
  buy.action = "BUY";
  buy.quantity = 1;
  buy.order_type = "MKT";
  buy.lmt_price = "";

  const std::vector<std::string> got = encode_place_order_fields(buy);
  check(got.size() == golden.size(), "PLACE_ORDER has the reference field count (110)");
  check(got == golden, "PLACE_ORDER is byte-for-byte identical to the official client");

  // Only orderId(1), action(16), quantity(17), orderType(18), lmtPrice(19) should vary.
  OrderRequest sell = buy;
  sell.order_id = 42;
  sell.action = "SELL";
  sell.quantity = 3;
  sell.order_type = "LMT";
  sell.lmt_price = "5000.25";
  const std::vector<std::string> s = encode_place_order_fields(sell);
  check(s.size() == golden.size(), "a LMT SELL keeps the field count");
  check(s[1] == "42" && s[16] == "SELL" && s[17] == "3" && s[18] == "LMT" &&
            s[19] == "5000.25",
        "the varying fields carry the order id, action, qty, type, and limit price");
  // Everything else must be untouched (spot-check a few fixed fields around the changes).
  check(s[0] == "3" && s[2] == "0" && s[3] == "MES" && s[20] == "" && s[46] == "-1" &&
            s[109] == "",
        "the fixed fields are unchanged by a LMT SELL");

  // CANCEL_ORDER.
  const std::vector<std::string> cancel = encode_cancel_order_fields(42);
  check(cancel == std::vector<std::string>({"4", "1", "42"}),
        "CANCEL_ORDER is [msgId, version, orderId]");

  std::printf("ib_orders: all checks passed\n");
  return 0;
}
