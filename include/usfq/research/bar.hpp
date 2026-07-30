// SPDX-License-Identifier: MIT
// Closed OHLCV bar used by deterministic, allocation-free research features.
#pragma once

#include "usfq/core/types.hpp"

namespace usfq::research {

struct Bar {
  Nanos start_ts{};
  Nanos end_ts{};
  Price open{kNullPrice};
  Price high{kNullPrice};
  Price low{kNullPrice};
  Price close{kNullPrice};
  Qty volume{};
};

[[nodiscard]] constexpr bool valid_bar(const Bar& bar) noexcept {
  return bar.start_ts >= 0 && bar.end_ts > bar.start_ts &&
         bar.open != kNullPrice && bar.high != kNullPrice &&
         bar.low != kNullPrice && bar.close != kNullPrice &&
         bar.volume >= 0 && bar.high >= bar.low &&
         bar.open >= bar.low && bar.open <= bar.high &&
         bar.close >= bar.low && bar.close <= bar.high;
}

}  // namespace usfq::research
