// SPDX-License-Identifier: MIT
// IB account-position query (reqPositions) — the broker's authoritative open positions, used
// to reconcile the daemon's tracked state after a (re)connect so it never operates on a phantom
// position. Pure encoders (I/O-free, byte-for-byte the ibapi client at server v157, captured
// live) + the parsed row type; the socket client (ib_paper_client.hpp) sends and parses.
//
// @why  An always-on trading process must, on startup or after a disconnect, make its position
//       equal the BROKER's truth — otherwise its risk checks and its flatten-on-exit act on the
//       wrong quantity. This is the request side of that reconciliation.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace usfq::broker::ib {

//! REQ_POSITIONS (msg 61, version 1): [61, 1]. Streams every account position, then a
//! POSITION_END. Captured from ibapi at server v157.
[[nodiscard]] inline std::vector<std::string> encode_req_positions() {
  return {"61", "1"};
}

//! CANCEL_POSITIONS (msg 64, version 1): [64, 1].
[[nodiscard]] inline std::vector<std::string> encode_cancel_positions() {
  return {"64", "1"};
}

//! One parsed position row from an inbound POSITION (msg 61) message. `position` is signed
//! (long > 0, short < 0). The contract is identified by symbol + the expiry the broker reports
//! (a full date like "20260919"); match a config month ("202609") as a PREFIX of it.
struct BrokerPosition {
  std::string account{};
  std::string symbol{};
  std::string sec_type{};
  std::string last_trade{};  // broker's lastTradeDateOrContractMonth (may be a full date)
  long long position{};
};

//! True if `config_month` (e.g. "202609") identifies `broker_last_trade` (e.g. "20260919").
[[nodiscard]] inline bool month_matches(std::string_view config_month,
                                        std::string_view broker_last_trade) noexcept {
  return !config_month.empty() && broker_last_trade.size() >= config_month.size() &&
         broker_last_trade.substr(0, config_month.size()) == config_month;
}

//! Parse a signed integer prefix (POSITION quantity is a whole number of contracts).
[[nodiscard]] inline long long parse_signed(std::string_view s) noexcept {
  long long value = 0;
  bool negative = false;
  std::size_t i = 0;
  if (i < s.size() && (s[i] == '+' || s[i] == '-')) { negative = s[i] == '-'; ++i; }
  for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i) value = value * 10 + (s[i] - '0');
  return negative ? -value : value;
}

// Parse a POSITION (msg 61) field list into a row. The early fields (account/symbol/secType/
// lastTrade) are stable across message versions; `position` and `avgCost` are ALWAYS the last
// two fields, so they are read by offset from the end — robust to version differences in the
// middle (multiplier/localSymbol/tradingClass). Returns false if the list is too short.
[[nodiscard]] inline bool parse_position_fields(std::span<const std::string_view> fields,
                                                BrokerPosition& out) {
  if (fields.size() < 9) return false;
  out.account = std::string(fields[2]);
  out.symbol = std::string(fields[4]);
  out.sec_type = std::string(fields[5]);
  out.last_trade = std::string(fields[6]);
  out.position = parse_signed(fields[fields.size() - 2]);
  return true;
}

}  // namespace usfq::broker::ib
