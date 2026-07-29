// SPDX-License-Identifier: MIT
// Normalized MBO/L3 event shared by replay and live adapters.
#pragma once

#include <cstdint>
#include <type_traits>

#include "usfq/core/types.hpp"

namespace usfq::md {

// Values intentionally match Databento's normalized MBO Action values.
enum class Action : char {
  Add = 'A',
  Cancel = 'C',
  Modify = 'M',
  Clear = 'R',
  Trade = 'T',
  Fill = 'F',
  None = 'N',
};

enum EventFlags : std::uint8_t {
  kNone = 0,
  kMaybeBadBook = 1U << 2U,
  kBadReceiveTimestamp = 1U << 3U,
  kSnapshot = 1U << 5U,
  kTopOfBook = 1U << 6U,
  kLast = 1U << 7U,
};

// This is the stable boundary of the engine. A Databento adapter maps DBN MBOMsg
// into this POD; a direct CME adapter maps generated SBE messages into the same POD.
struct MboEvent {
  Nanos ts_event{};
  Nanos ts_recv{};
  Price price{};
  OrderId order_id{};
  Qty qty{};
  std::uint64_t sequence{};
  InstrumentId instrument_id{};
  Action action{Action::None};
  Side side{Side::Bid};
  std::uint8_t flags{kNone};
  std::uint8_t channel_id{};

  [[nodiscard]] constexpr bool is_last() const noexcept {
    return (flags & kLast) != 0;
  }
  [[nodiscard]] constexpr bool is_snapshot() const noexcept {
    return (flags & kSnapshot) != 0;
  }
  [[nodiscard]] constexpr bool affects_book() const noexcept {
    return action == Action::Add || action == Action::Cancel ||
           action == Action::Modify || action == Action::Clear;
  }
};

static_assert(std::is_trivially_copyable_v<MboEvent>);
static_assert(sizeof(MboEvent) == 56, "Keep normalized events cache compact");

[[nodiscard]] constexpr bool valid_action(char value) noexcept {
  return value == 'A' || value == 'C' || value == 'M' || value == 'R' ||
         value == 'T' || value == 'F' || value == 'N';
}

}  // namespace usfq::md
