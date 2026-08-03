// SPDX-License-Identifier: MIT
// IB TWS API order-message encoders (PLACE_ORDER / CANCEL_ORDER) for server version 157.
//
// WHAT / NE: PLACE_ORDER (msg id 3) is a long, version-gated field list. Rather than
// guess it, this reproduces EXACTLY the field sequence the official IB client emits at
// server version 157 for a simple outright order — captured as ground truth from the
// reference client and pinned byte-for-byte in tests/ib_orders_test.cpp. The wire session
// is capped to version 157 (ib_wire.hpp) precisely so this fixed layout is always correct.
//
// Only outright MKT/LMT orders on a single contract are supported (no combo/BAG, algo,
// volatility, scale, hedge, or FA fields) — every such field is sent as its documented
// default, matching the reference. Prices are formatted with no floating point.
//
// @why  Pure and I/O-free so it is unit-tested against the reference encoding offline;
//       the socket client (ib_paper_client.hpp) just frames and sends the result.
#pragma once

#include <string>
#include <vector>

namespace usfq::broker::ib {

// IB's "unset double" sentinel: the reference client sends this literal for optional
// double fields left at their default, and the server reads it as "unset".
inline constexpr const char* kUnsetDouble = "1.7976931348623157e+308";

//! A single outright order to place. Prices are pre-formatted decimal strings (empty for
//! a market order); quantity is an integer number of contracts.
struct OrderRequest {
  long long order_id{};
  std::string symbol{};        // e.g. "MES"
  std::string sec_type{};      // e.g. "FUT"
  std::string last_trade{};    // contract month, e.g. "202609"
  std::string exchange{};      // e.g. "CME"
  std::string currency{};      // e.g. "USD"
  std::string action{};        // "BUY" or "SELL"
  long long quantity{};        // integer contracts
  std::string order_type{};    // "MKT" or "LMT"
  std::string lmt_price{};     // "" for MKT; a decimal string for LMT
};

// Build the exact PLACE_ORDER field list (server version 157). The 110 fields below match
// the reference client's output field-for-field; only order id, contract, action,
// quantity, order type, and limit price vary — every other field is its documented
// default. Do not reorder: the server parses strictly by position.
[[nodiscard]] inline std::vector<std::string> encode_place_order_fields(
    const OrderRequest& r) {
  const std::string oid = std::to_string(r.order_id);
  const std::string qty = std::to_string(r.quantity);
  const std::string U = kUnsetDouble;
  return {
      "3",            // 0  msg id = PLACE_ORDER
      oid,            // 1  orderId
      "0",            // 2  contract.conId
      r.symbol,       // 3  symbol
      r.sec_type,     // 4  secType
      r.last_trade,   // 5  lastTradeDateOrContractMonth
      "0.0",          // 6  strike
      "",             // 7  right
      "",             // 8  multiplier
      r.exchange,     // 9  exchange
      "",             // 10 primaryExchange
      r.currency,     // 11 currency
      "",             // 12 localSymbol
      "",             // 13 tradingClass
      "",             // 14 secIdType
      "",             // 15 secId
      r.action,       // 16 action
      qty,            // 17 totalQuantity (integer)
      r.order_type,   // 18 orderType
      r.lmt_price,    // 19 lmtPrice ("" for MKT)
      "",             // 20 auxPrice
      "",             // 21 tif
      "",             // 22 ocaGroup
      "",             // 23 account
      "",             // 24 openClose
      "0",            // 25 origin (0 = customer)
      "",             // 26 orderRef
      "1",            // 27 transmit
      "0",            // 28 parentId
      "0",            // 29 blockOrder
      "0",            // 30 sweepToFill
      "0",            // 31 displaySize
      "0",            // 32 triggerMethod
      "0",            // 33 outsideRth
      "0",            // 34 hidden
      "",             // 35 (deprecated sharesAllocation)
      "0",            // 36 discretionaryAmt
      "",             // 37 goodAfterTime
      "",             // 38 goodTillDate
      "",             // 39 faGroup
      "",             // 40 faMethod
      "",             // 41 faPercentage
      "",             // 42 faProfile
      "",             // 43 modelCode
      "0",            // 44 shortSaleSlot
      "",             // 45 designatedLocation
      "-1",           // 46 exemptCode
      "0",            // 47 ocaType
      "",             // 48 rule80A
      "",             // 49 settlingFirm
      "0",            // 50 allOrNone
      "",             // 51 minQty
      "",             // 52 percentOffset
      "0",            // 53 eTradeOnly (cleared: v176 rejects a non-empty legacy attr)
      "0",            // 54 firmQuoteOnly
      "",             // 55 nbboPriceCap
      "0",            // 56 auctionStrategy
      "",             // 57 startingPrice
      "",             // 58 stockRefPrice
      "",             // 59 delta
      "",             // 60 stockRangeLower
      "",             // 61 stockRangeUpper
      "0",            // 62 overridePercentageConstraints
      "",             // 63 volatility
      "",             // 64 volatilityType
      "",             // 65 deltaNeutralOrderType
      "",             // 66 deltaNeutralAuxPrice
      "0",            // 67 continuousUpdate
      "",             // 68 referencePriceType
      "",             // 69 trailStopPrice
      "",             // 70 trailingPercent
      "",             // 71 scaleInitLevelSize
      "",             // 72 scaleSubsLevelSize
      "",             // 73 scalePriceIncrement
      "",             // 74 scaleTable
      "",             // 75 activeStartTime
      "",             // 76 activeStopTime
      "",             // 77 hedgeType
      "0",            // 78 optOutSmartRouting
      "",             // 79 clearingAccount
      "",             // 80 clearingIntent
      "0",            // 81 notHeld
      "0",            // 82 deltaNeutralContract present? (0 = no)
      "",             // 83 algoStrategy
      "",             // 84 algoId
      "0",            // 85 whatIf
      "",             // 86 orderMiscOptions
      "0",            // 87 solicited
      "0",            // 88 randomizeSize
      "0",            // 89 randomizePrice
      "0",            // 90 conditions count (0)
      "",             // 91 adjustedOrderType
      U,              // 92 triggerPrice
      U,              // 93 lmtPriceOffset
      U,              // 94 adjustedStopPrice
      U,              // 95 adjustedStopLimitPrice
      U,              // 96 adjustedTrailingAmount
      "0",            // 97 adjustableTrailingUnit
      "",             // 98 extOperator
      "",             // 99 softDollarTier.name
      "",             // 100 softDollarTier.val
      U,              // 101 cashQty
      "",             // 102 mifid2DecisionMaker
      "",             // 103 mifid2DecisionAlgo
      "",             // 104 mifid2ExecutionTrader
      "",             // 105 mifid2ExecutionAlgo
      "0",            // 106 dontUseAutoPriceForHedge
      "0",            // 107 isOmsContainer
      "0",            // 108 discretionaryUpToLimitPrice
      "",             // 109 usePriceMgmtAlgo (unset)
  };
}

//! CANCEL_ORDER (msg id 4) at server version 157: [msgId, version=1, orderId].
[[nodiscard]] inline std::vector<std::string> encode_cancel_order_fields(
    long long order_id) {
  return {"4", "1", std::to_string(order_id)};
}

}  // namespace usfq::broker::ib
