// SPDX-License-Identifier: MIT
// Best-level order-flow imbalance (Cont-style event contribution).
#pragma once

#include <cstdint>

#include "usfq/book/mbo_book.hpp"

namespace usfq::strategy {

class OrderFlowImbalance {
 public:
  [[nodiscard]] std::int64_t update(const book::Bbo& current) noexcept {
    if (!current.two_sided()) {
      previous_ = current;
      ready_ = false;
      last_ = 0;
      return 0;
    }
    if (!ready_) {
      previous_ = current;
      ready_ = true;
      last_ = 0;
      return 0;
    }

    std::int64_t value = 0;
    if (current.bid.price >= previous_.bid.price) value += current.bid.qty;
    if (current.bid.price <= previous_.bid.price) value -= previous_.bid.qty;
    if (current.ask.price <= previous_.ask.price) value -= current.ask.qty;
    if (current.ask.price >= previous_.ask.price) value += previous_.ask.qty;
    previous_ = current;
    last_ = value;
    cumulative_ += value;
    return value;
  }

  void reset() noexcept {
    previous_ = {};
    ready_ = false;
    last_ = 0;
    cumulative_ = 0;
  }

  [[nodiscard]] std::int64_t last() const noexcept { return last_; }
  [[nodiscard]] std::int64_t cumulative() const noexcept { return cumulative_; }

 private:
  book::Bbo previous_{};
  bool ready_{};
  std::int64_t last_{};
  std::int64_t cumulative_{};
};

}  // namespace usfq::strategy
