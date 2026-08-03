// SPDX-License-Identifier: MIT
// IB TWS API market-data request encoders + tick classification (server version 157).
//
// WHAT / NE: To feed the strategy a live book, the adapter subscribes to top-of-book
// quotes. This is the pure, I/O-free half: the exact field layout of REQ_MKT_DATA (msg 1),
// REQ_MARKET_DATA_TYPE (msg 59) and CANCEL_MKT_DATA (msg 2), captured byte-for-byte from
// the official ibapi client against a live Gateway at server version 157, plus a pure
// mapping from an inbound tickType to which side of the book it updates (real-time OR the
// 15-minute-delayed variants a paper account without a data subscription receives).
//
// @why  Kept pure so it is known-answer tested (tests/ib_market_data_test.cpp) against the
//       captured wire fields; the socket client (ib_paper_client.hpp) frames and sends the
//       result and parses the inbound ticks. Only outright single-contract L1 is supported
//       — the shape the CalendarSpreadStrategy needs (it consumes two BBOs, not full depth).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace usfq::broker::ib {

//! IB market-data mode. A paper account without a real-time subscription is served Delayed
//! (15-minute) data; RealTime requires a paid CME subscription on the account.
enum class MarketDataType : int {
  RealTime = 1,
  Frozen = 2,
  Delayed = 3,
  DelayedFrozen = 4,
};

//! The contract to subscribe to (outright single future). Mirrors the order request fields.
struct MktDataRequest {
  long long ticker_id{};
  std::string symbol{};       // e.g. "ES"
  std::string sec_type{"FUT"};
  std::string last_trade{};   // contract month, e.g. "202609"
  std::string exchange{"CME"};
  std::string currency{"USD"};
};

//! REQ_MARKET_DATA_TYPE (msg 59, version 1): [59, 1, marketDataType].
[[nodiscard]] inline std::vector<std::string> encode_req_market_data_type(
    MarketDataType type) {
  return {"59", "1", std::to_string(static_cast<int>(type))};
}

// REQ_MKT_DATA (msg 1, version 11). Captured byte-for-byte from ibapi at server v157 for an
// outright FUT: no combo legs (secType != BAG), no delta-neutral contract, empty generic
// tick list, streaming (snapshot=0), no regulatory snapshot, empty mktDataOptions. Do not
// reorder — the server parses strictly by position.
[[nodiscard]] inline std::vector<std::string> encode_req_mkt_data(
    const MktDataRequest& r) {
  return {
      "1",                            // 0  msg id = REQ_MKT_DATA
      "11",                           // 1  version
      std::to_string(r.ticker_id),    // 2  tickerId (reqId)
      "0",                            // 3  contract.conId
      r.symbol,                       // 4  symbol
      r.sec_type,                     // 5  secType
      r.last_trade,                   // 6  lastTradeDateOrContractMonth
      "0.0",                          // 7  strike
      "",                             // 8  right
      "",                             // 9  multiplier
      r.exchange,                     // 10 exchange
      "",                             // 11 primaryExchange
      r.currency,                     // 12 currency
      "",                             // 13 localSymbol
      "",                             // 14 tradingClass
      "0",                            // 15 deltaNeutralContract present? (0 = no)
      "",                             // 16 genericTickList
      "0",                            // 17 snapshot (0 = streaming)
      "0",                            // 18 regulatorySnapshot
      "",                             // 19 mktDataOptions
  };
}

//! CANCEL_MKT_DATA (msg 2, version 2): [2, 2, tickerId].
[[nodiscard]] inline std::vector<std::string> encode_cancel_mkt_data(
    long long ticker_id) {
  return {"2", "2", std::to_string(ticker_id)};
}

//! Which side/field of the top of book an inbound tickType updates. Handles both the
//! real-time tick types and the DELAYED_* variants (a paper account without a real-time
//! subscription only ever sends the delayed ones).
enum class TickField : std::uint8_t { None = 0, BidPrice, AskPrice, BidSize, AskSize };

[[nodiscard]] constexpr TickField classify_tick(int tick_type) noexcept {
  switch (tick_type) {
    case 1:  case 66: return TickField::BidPrice;  // BID_PRICE / DELAYED_BID
    case 2:  case 67: return TickField::AskPrice;  // ASK_PRICE / DELAYED_ASK
    case 0:  case 69: return TickField::BidSize;   // BID_SIZE  / DELAYED_BID_SIZE
    case 3:  case 70: return TickField::AskSize;   // ASK_SIZE  / DELAYED_ASK_SIZE
    default:          return TickField::None;
  }
}

//! True for the delayed tick types (66/67/69/70) — used only for reporting/labeling.
[[nodiscard]] constexpr bool is_delayed_tick(int tick_type) noexcept {
  return tick_type == 66 || tick_type == 67 || tick_type == 68 ||
         tick_type == 69 || tick_type == 70 || tick_type == 71;
}

}  // namespace usfq::broker::ib
