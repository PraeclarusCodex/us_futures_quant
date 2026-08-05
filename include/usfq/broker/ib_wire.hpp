// SPDX-License-Identifier: MIT
// Interactive Brokers TWS API wire codec (v100+ framing) — the pure, I/O-free half of
// the paper-trading adapter, so the framing and field encode/decode are known-answer
// tested (tests/ib_wire_test.cpp) rather than tangled with sockets.
//
// WHAT / NE: The modern IB API is a length-prefixed stream of NUL-delimited string
// fields. Every message is a 4-byte big-endian payload length followed by that many
// bytes; the payload is a run of fields, each terminated by '\0'. The very first bytes
// a client sends are the literal handshake token "API\0" (NOT length-prefixed), then
// the first framed message. This header encodes/decodes exactly that — no networking,
// no floating point (prices are formatted from the engine's integer 1e-9 scale).
//
// @why  Kept dependency-free and integer-only to match the engine. This is deliberately
//       a SMALL surface: connect handshake, START_API, place/cancel one order, and the
//       inbound messages needed to confirm a paper fill — not the full API.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "usfq/core/types.hpp"

namespace usfq::broker::ib {

// The client version range this codec speaks (v100+ framing). We deliberately cap the
// max at 157: the server negotiates the session to min(its version, our max), and our
// PLACE_ORDER encoder (ib_orders.hpp) reproduces exactly the field layout the official IB
// client emits at server version 157 — a known-good target with no guessing about the
// newest (158+) conditional fields. A modern Gateway (v176+) negotiates down to 157.
inline constexpr int kMinClientVersion = 100;
inline constexpr int kMaxClientVersion = 157;

// Outbound message type ids (client → TWS). Only the ones this adapter sends.
enum class Outgoing : int {
  ReqMktData = 1,
  CancelMktData = 2,
  PlaceOrder = 3,
  CancelOrder = 4,
  ReqOpenOrders = 5,
  ReqIds = 8,
  ReqMarketDataType = 59,
  ReqPositions = 61,
  CancelPositions = 64,
  StartApi = 71,
};

// Inbound message type ids (TWS → client). Only the ones this adapter reads.
enum class Incoming : int {
  TickPrice = 1,
  TickSize = 2,
  OrderStatus = 3,
  ErrMsg = 4,
  OpenOrder = 5,
  NextValidId = 9,
  ExecutionData = 11,
  ManagedAccts = 15,
  MarketDataType = 58,
  Position = 61,
  PositionEnd = 62,
};

//! The literal, un-framed handshake token that precedes the first message.
[[nodiscard]] inline std::string api_prefix() {
  return std::string("API\0", 4);  // 'A' 'P' 'I' '\0'
}

//! Encode one message payload: each field's bytes followed by a single '\0'.
[[nodiscard]] inline std::string encode_fields(
    std::span<const std::string_view> fields) {
  std::string out;
  std::size_t total = fields.size();
  for (std::string_view f : fields) total += f.size();
  out.reserve(total);
  for (std::string_view f : fields) {
    out.append(f.data(), f.size());
    out.push_back('\0');
  }
  return out;
}

//! Prepend the 4-byte big-endian length prefix to a payload (the on-wire frame).
[[nodiscard]] inline std::string frame(std::string_view payload) {
  const auto n = static_cast<std::uint32_t>(payload.size());
  std::string out;
  out.reserve(payload.size() + 4);
  out.push_back(static_cast<char>((n >> 24) & 0xFFU));
  out.push_back(static_cast<char>((n >> 16) & 0xFFU));
  out.push_back(static_cast<char>((n >> 8) & 0xFFU));
  out.push_back(static_cast<char>(n & 0xFFU));
  out.append(payload.data(), payload.size());
  return out;
}

//! Convenience: frame an encoded field list in one step.
[[nodiscard]] inline std::string frame_fields(
    std::span<const std::string_view> fields) {
  return frame(encode_fields(fields));
}

//! One decoded frame: its field payload and how many bytes of the buffer it consumed.
struct Frame {
  std::vector<std::string_view> fields;  // views into the SAME buffer passed to parse
  std::size_t consumed{};
};

// Try to parse ONE frame from the front of `buffer`. Returns nullopt if fewer than a
// whole frame is present yet (caller reads more bytes and retries). The returned field
// views alias `buffer`, so keep it alive until the fields are used/copied.
[[nodiscard]] inline std::optional<Frame> parse_frame(
    std::span<const char> buffer) noexcept {
  if (buffer.size() < 4) return std::nullopt;
  const auto len = (static_cast<std::uint32_t>(static_cast<unsigned char>(buffer[0]))
                    << 24) |
                   (static_cast<std::uint32_t>(static_cast<unsigned char>(buffer[1]))
                    << 16) |
                   (static_cast<std::uint32_t>(static_cast<unsigned char>(buffer[2]))
                    << 8) |
                   static_cast<std::uint32_t>(static_cast<unsigned char>(buffer[3]));
  if (buffer.size() < 4U + len) return std::nullopt;
  Frame out;
  out.consumed = 4U + len;
  const char* p = buffer.data() + 4;
  const char* end = p + len;
  const char* field_start = p;
  for (; p < end; ++p) {
    if (*p == '\0') {
      out.fields.emplace_back(field_start, static_cast<std::size_t>(p - field_start));
      field_start = p + 1;
    }
  }
  // A trailing run without a closing '\0' (shouldn't happen from TWS) is ignored.
  return out;
}

//! Build the initial version message payload: "v{MIN}..{MAX}" (framed by the caller).
[[nodiscard]] inline std::string version_payload() {
  return "v" + std::to_string(kMinClientVersion) + ".." +
         std::to_string(kMaxClientVersion);
}

// Format an engine raw price (1e-9 fixed-point) as the plain decimal string IB expects,
// with no floating point. `tick_raw` rounds to the instrument tick so we never send a
// sub-tick price. Returns e.g. "5000.25" for raw 5'000'250'000'000 at ES tick.
[[nodiscard]] inline std::string format_price_raw(Price raw, Price tick_raw) {
  if (tick_raw > 0) {
    // Round to the nearest tick (half-up on magnitude), staying in integer math.
    const Price half = tick_raw / 2;
    if (raw >= 0) raw = ((raw + half) / tick_raw) * tick_raw;
    else raw = -(((-raw + half) / tick_raw) * tick_raw);
  }
  const bool neg = raw < 0;
  std::uint64_t mag = neg ? static_cast<std::uint64_t>(-(raw + 1)) + 1U
                          : static_cast<std::uint64_t>(raw);
  const std::uint64_t scale = 1'000'000'000ULL;
  const std::uint64_t whole = mag / scale;
  std::uint64_t frac = mag % scale;
  std::string out = (neg ? "-" : "") + std::to_string(whole);
  if (frac == 0) return out;
  // Emit the fractional part, trimming trailing zeros, 9 digits max.
  std::array<char, 9> digits{};
  for (int i = 8; i >= 0; --i) {
    digits[static_cast<std::size_t>(i)] = static_cast<char>('0' + (frac % 10));
    frac /= 10;
  }
  std::size_t last = 9;
  while (last > 0 && digits[last - 1] == '0') --last;
  out.push_back('.');
  out.append(digits.data(), last);
  return out;
}

}  // namespace usfq::broker::ib
