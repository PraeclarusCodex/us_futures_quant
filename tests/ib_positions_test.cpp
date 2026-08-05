// SPDX-License-Identifier: MIT
// Known-answer test for the IB position-query encoders + the contract-month matcher
// (ib_positions.hpp). The outbound field lists were captured live from ibapi at server v157.
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "usfq/broker/ib_positions.hpp"

int main() {
  using usfq::test::check;
  using namespace usfq::broker::ib;
  std::printf("ib_positions tests\n");

  check(encode_req_positions() == std::vector<std::string>({"61", "1"}),
        "REQ_POSITIONS == [61,1] (captured from ibapi v157)");
  check(encode_cancel_positions() == std::vector<std::string>({"64", "1"}),
        "CANCEL_POSITIONS == [64,1]");

  // The broker reports a full expiry date; a config month must match it as a prefix.
  check(month_matches("202609", "20260919"), "config 202609 matches broker 20260919");
  check(month_matches("202612", "202612"), "an exact month matches");
  check(!month_matches("202609", "20261219"), "202609 does not match a Dec expiry");
  check(!month_matches("", "20260919"), "an empty config month never matches");
  check(!month_matches("202609", "2026"), "a too-short broker field does not match");

  // parse_position_fields against a representative v3 POSITION layout (ibapi):
  // [61, ver, account, conId, symbol, secType, lastTrade, strike, right, multiplier, exchange,
  //  currency, localSymbol, tradingClass, position, avgCost] — position/avgCost are the last two.
  {
    const std::vector<std::string_view> f = {
        "61", "3", "DUR597098", "515598928", "ES", "FUT", "20260919", "0", "", "50",
        "CME", "USD", "ESU6", "ES", "2", "381937.5"};
    BrokerPosition p;
    check(parse_position_fields(std::span<const std::string_view>{f.data(), f.size()}, p),
          "parse_position_fields accepts a full POSITION message");
    check(p.account == "DUR597098" && p.symbol == "ES" && p.sec_type == "FUT" &&
              p.last_trade == "20260919" && p.position == 2,
          "fields map correctly (position from the second-to-last field)");
  }
  {
    // A short SELL position reads as negative, even with a different (shorter) field count.
    const std::vector<std::string_view> f = {
        "61", "3", "DUR597098", "1", "MES", "FUT", "20260919", "0", "", "5",
        "CME", "USD", "MESU6", "MES", "-3", "0"};
    BrokerPosition p;
    check(parse_position_fields(std::span<const std::string_view>{f.data(), f.size()}, p) &&
              p.symbol == "MES" && p.position == -3,
          "a short position parses as a negative quantity");
  }
  {
    const std::vector<std::string_view> too_short = {"61", "3", "DUR"};
    BrokerPosition p;
    check(!parse_position_fields(std::span<const std::string_view>{too_short.data(), too_short.size()}, p),
          "a too-short field list is rejected (fail-closed)");
  }

  return usfq::test::finish();
}
