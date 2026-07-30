// SPDX-License-Identifier: MIT
// usfq — US Futures Quant · core types
//
// WHAT / NE: The venue-neutral integer types every layer shares. HFT rule:
// prices and sizes are INTEGERS, never float — exchange-native ticks, no rounding
// drift, deterministic math. Timestamps are int64 nanoseconds.
//
// @why  CME MDP 3.0 delivers prices as scaled integers (mantissa + exponent) and
//       sizes as integers. Keeping them integer end-to-end means the hot path never
//       touches floating point, so results are exact and reproducible byte-for-byte
//       between backtest and live (the whole point of the Databento replay==live model).
#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

namespace usfq {

//! One cache line. Hot structs align to this to avoid false sharing between cores.
inline constexpr std::size_t kCacheLine = 64;

//! Exchange-native scaled integer price (e.g. CME sends price * 10^exponent as int64).
//! The per-instrument tick size / display scale lives in the instrument reference,
//! not here — the engine compares and arithmetics raw integer prices.
using Price = std::int64_t;

//! Contract quantity / size (integer number of contracts or lots).
using Qty = std::int64_t;

//! Monotonic or exchange nanoseconds since epoch. Never a float.
using Nanos = std::int64_t;

//! Per-order identity on a Market-By-Order (MBO / L3) feed.
using OrderId = std::uint64_t;

//! Instrument identity = a compact index into the instrument registry (no hashing
//! on the hot path).
using InstrumentId = std::uint32_t;

inline constexpr Price   kNullPrice = std::numeric_limits<Price>::min();
inline constexpr OrderId kNullOrder = 0;

//! Normalized side. None is valid for side-unspecified market-data records but
//! is never valid for a resting book mutation or an order request.
enum class Side : std::uint8_t { Bid = 0, Ask = 1, None = 2 };

[[nodiscard]] constexpr Side opposite(Side s) noexcept {
  if (s == Side::Bid) return Side::Ask;
  if (s == Side::Ask) return Side::Bid;
  return Side::None;
}

//! Aggressor / order action side for trades and order entry.
enum class AggressorSide : std::uint8_t { Buy = 0, Sell = 1, None = 2 };

}  // namespace usfq
