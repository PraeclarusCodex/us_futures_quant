// SPDX-License-Identifier: MIT
// Known-answer test for the IB market-data request encoders (ib_market_data.hpp). The
// golden field lists were captured live from the OFFICIAL ibapi client against a Gateway at
// server version 157 (scratchpad md_probe.py), so this pins our encoders byte-for-byte to
// the reference, offline. Also checks the inbound tickType -> book-side classification.
#include <cstdio>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "usfq/broker/ib_market_data.hpp"

int main() {
  using usfq::test::check;
  using namespace usfq::broker::ib;
  std::printf("ib_market_data tests\n");

  // REQ_MKT_DATA golden: reqMktData(1001, MES FUT 202609 CME USD, "", False, False, []).
  const std::vector<std::string> mkt_golden = {
      "1", "11", "1001", "0", "MES", "FUT", "202609", "0.0", "", "",
      "CME", "", "USD", "", "", "0", "", "0", "0", ""};
  MktDataRequest req;
  req.ticker_id = 1001;
  req.symbol = "MES";
  req.last_trade = "202609";
  check(encode_req_mkt_data(req) == mkt_golden,
        "REQ_MKT_DATA encodes byte-for-byte the v157 golden");

  // REQ_MARKET_DATA_TYPE golden: [59, 1, type].
  check(encode_req_market_data_type(MarketDataType::RealTime) ==
            std::vector<std::string>({"59", "1", "1"}),
        "REQ_MARKET_DATA_TYPE(RealTime) == [59,1,1]");
  check(encode_req_market_data_type(MarketDataType::Delayed) ==
            std::vector<std::string>({"59", "1", "3"}),
        "REQ_MARKET_DATA_TYPE(Delayed) == [59,1,3]");

  // CANCEL_MKT_DATA golden: [2, 2, tickerId].
  check(encode_cancel_mkt_data(1001) == std::vector<std::string>({"2", "2", "1001"}),
        "CANCEL_MKT_DATA == [2,2,tickerId]");

  // Tick classification: real-time AND delayed variants map to the same book side.
  check(classify_tick(1) == TickField::BidPrice, "tickType 1 -> BidPrice (real-time)");
  check(classify_tick(66) == TickField::BidPrice, "tickType 66 -> BidPrice (delayed)");
  check(classify_tick(2) == TickField::AskPrice, "tickType 2 -> AskPrice (real-time)");
  check(classify_tick(67) == TickField::AskPrice, "tickType 67 -> AskPrice (delayed)");
  check(classify_tick(0) == TickField::BidSize, "tickType 0 -> BidSize (real-time)");
  check(classify_tick(69) == TickField::BidSize, "tickType 69 -> BidSize (delayed)");
  check(classify_tick(3) == TickField::AskSize, "tickType 3 -> AskSize (real-time)");
  check(classify_tick(70) == TickField::AskSize, "tickType 70 -> AskSize (delayed)");
  check(classify_tick(68) == TickField::None, "tickType 68 (last) -> None");
  check(classify_tick(74) == TickField::None, "tickType 74 (volume) -> None");
  check(is_delayed_tick(66) && !is_delayed_tick(1),
        "is_delayed_tick flags the delayed variants only");

  return usfq::test::finish();
}
