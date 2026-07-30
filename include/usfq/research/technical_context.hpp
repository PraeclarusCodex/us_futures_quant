// SPDX-License-Identifier: MIT
// Fixed-memory technical context. Feed only completed bars; no look-ahead data.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "usfq/research/bar.hpp"

namespace usfq::research {
namespace detail {

[[nodiscard]] constexpr Price rounded_divide(__int128 numerator,
                                             std::int64_t denominator) noexcept {
  if (denominator <= 0) return kNullPrice;
  const __int128 half = denominator / 2;
  if (numerator >= 0) return static_cast<Price>((numerator + half) / denominator);
  return static_cast<Price>((numerator - half) / denominator);
}

[[nodiscard]] constexpr bool checked_difference(Price lhs, Price rhs,
                                                Price& output) noexcept {
  const __int128 value = static_cast<__int128>(lhs) - rhs;
  if (value < std::numeric_limits<Price>::min() ||
      value > std::numeric_limits<Price>::max()) {
    return false;
  }
  output = static_cast<Price>(value);
  return true;
}

[[nodiscard]] constexpr Price absolute(Price value) noexcept {
  if (value >= 0) return value;
  if (value == std::numeric_limits<Price>::min()) {
    return std::numeric_limits<Price>::max();
  }
  return -value;
}

[[nodiscard]] constexpr std::int32_t bounded_ratio_bps(
    __int128 numerator, __int128 denominator) noexcept {
  if (denominator <= 0) return 0;
  __int128 value = numerator * 10'000 / denominator;
  if (value < std::numeric_limits<std::int32_t>::min()) {
    value = std::numeric_limits<std::int32_t>::min();
  }
  if (value > std::numeric_limits<std::int32_t>::max()) {
    value = std::numeric_limits<std::int32_t>::max();
  }
  return static_cast<std::int32_t>(value);
}

}  // namespace detail

template <std::size_t Window>
class RollingSma {
  static_assert(Window > 0);

 public:
  [[nodiscard]] Price update(Price value) noexcept {
    if (count_ < Window) {
      values_[count_++] = value;
      sum_ += value;
      if (count_ == Window) index_ = 0;
    } else {
      sum_ -= values_[index_];
      values_[index_] = value;
      sum_ += value;
      index_ = (index_ + 1) % Window;
    }
    value_ = ready()
                 ? detail::rounded_divide(sum_, static_cast<std::int64_t>(Window))
                 : kNullPrice;
    return value_;
  }

  void reset() noexcept {
    values_.fill(0);
    sum_ = 0;
    count_ = 0;
    index_ = 0;
    value_ = kNullPrice;
  }

  [[nodiscard]] constexpr bool ready() const noexcept {
    return count_ == Window;
  }
  [[nodiscard]] constexpr Price value() const noexcept { return value_; }

 private:
  std::array<Price, Window> values_{};
  __int128 sum_{};
  std::size_t count_{};
  std::size_t index_{};
  Price value_{kNullPrice};
};

template <std::size_t Period>
class Ema {
  static_assert(Period > 0);

 public:
  [[nodiscard]] Price update(Price input) noexcept {
    if (!ready_) {
      const Price seed = seed_.update(input);
      if (seed_.ready()) {
        value_ = seed;
        ready_ = true;
      }
      return value_;
    }
    const __int128 numerator =
        static_cast<__int128>(2) * input +
        static_cast<__int128>(Period - 1) * value_;
    value_ = detail::rounded_divide(
        numerator, static_cast<std::int64_t>(Period + 1));
    return value_;
  }

  void reset() noexcept {
    seed_.reset();
    value_ = kNullPrice;
    ready_ = false;
  }

  [[nodiscard]] constexpr bool ready() const noexcept { return ready_; }
  [[nodiscard]] constexpr Price value() const noexcept { return value_; }

 private:
  RollingSma<Period> seed_{};
  Price value_{kNullPrice};
  bool ready_{};
};

template <std::size_t Period>
class WilderRsi {
  static_assert(Period > 0);

 public:
  [[nodiscard]] bool update(Price close) noexcept {
    if (!has_previous_) {
      previous_ = close;
      has_previous_ = true;
      return true;
    }
    Price delta = 0;
    if (!detail::checked_difference(close, previous_, delta)) return false;
    previous_ = close;
    const Price gain = delta > 0 ? delta : 0;
    const Price loss = delta < 0 ? detail::absolute(delta) : 0;
    if (!ready_) {
      gain_sum_ += gain;
      loss_sum_ += loss;
      ++seed_count_;
      if (seed_count_ == Period) {
        average_gain_ = detail::rounded_divide(
            gain_sum_, static_cast<std::int64_t>(Period));
        average_loss_ = detail::rounded_divide(
            loss_sum_, static_cast<std::int64_t>(Period));
        ready_ = true;
        refresh();
      }
      return true;
    }
    average_gain_ = detail::rounded_divide(
        static_cast<__int128>(Period - 1) * average_gain_ + gain,
        static_cast<std::int64_t>(Period));
    average_loss_ = detail::rounded_divide(
        static_cast<__int128>(Period - 1) * average_loss_ + loss,
        static_cast<std::int64_t>(Period));
    refresh();
    return true;
  }

  void reset() noexcept { *this = {}; }

  [[nodiscard]] constexpr bool ready() const noexcept { return ready_; }
  [[nodiscard]] constexpr std::int32_t value_bps() const noexcept {
    return value_bps_;
  }

 private:
  void refresh() noexcept {
    const __int128 denominator =
        static_cast<__int128>(average_gain_) + average_loss_;
    value_bps_ = denominator == 0
                     ? 5'000
                     : detail::bounded_ratio_bps(average_gain_, denominator);
  }

  Price previous_{};
  __int128 gain_sum_{};
  __int128 loss_sum_{};
  Price average_gain_{};
  Price average_loss_{};
  std::size_t seed_count_{};
  std::int32_t value_bps_{5'000};
  bool has_previous_{};
  bool ready_{};
};

template <std::size_t Period>
class WilderAtr {
  static_assert(Period > 0);

 public:
  [[nodiscard]] bool update(const Bar& bar) noexcept {
    Price high_low = 0;
    if (!detail::checked_difference(bar.high, bar.low, high_low)) return false;
    Price true_range = high_low;
    if (has_previous_) {
      Price high_previous = 0;
      Price low_previous = 0;
      if (!detail::checked_difference(bar.high, previous_close_, high_previous) ||
          !detail::checked_difference(bar.low, previous_close_, low_previous)) {
        return false;
      }
      high_previous = detail::absolute(high_previous);
      low_previous = detail::absolute(low_previous);
      if (high_previous > true_range) true_range = high_previous;
      if (low_previous > true_range) true_range = low_previous;
    }
    previous_close_ = bar.close;
    has_previous_ = true;
    if (!ready_) {
      seed_sum_ += true_range;
      ++seed_count_;
      if (seed_count_ == Period) {
        value_ = detail::rounded_divide(
            seed_sum_, static_cast<std::int64_t>(Period));
        ready_ = true;
      }
      return true;
    }
    value_ = detail::rounded_divide(
        static_cast<__int128>(Period - 1) * value_ + true_range,
        static_cast<std::int64_t>(Period));
    return true;
  }

  void reset() noexcept { *this = {}; }

  [[nodiscard]] constexpr bool ready() const noexcept { return ready_; }
  [[nodiscard]] constexpr Price value() const noexcept { return value_; }

 private:
  Price previous_close_{};
  __int128 seed_sum_{};
  std::size_t seed_count_{};
  Price value_{kNullPrice};
  bool has_previous_{};
  bool ready_{};
};

template <std::size_t Fast = 12, std::size_t Slow = 26,
          std::size_t Signal = 9>
class Macd {
  static_assert(Fast < Slow);

 public:
  [[nodiscard]] bool update(Price close) noexcept {
    static_cast<void>(fast_.update(close));
    static_cast<void>(slow_.update(close));
    if (!fast_.ready() || !slow_.ready()) return true;
    if (!detail::checked_difference(fast_.value(), slow_.value(), value_)) {
      return false;
    }
    static_cast<void>(signal_.update(value_));
    if (signal_.ready()) {
      if (!detail::checked_difference(value_, signal_.value(), histogram_)) {
        return false;
      }
      ready_ = true;
    }
    return true;
  }

  void reset() noexcept { *this = {}; }

  [[nodiscard]] constexpr bool ready() const noexcept { return ready_; }
  [[nodiscard]] constexpr Price value() const noexcept { return value_; }
  [[nodiscard]] constexpr Price signal() const noexcept {
    return signal_.value();
  }
  [[nodiscard]] constexpr Price histogram() const noexcept {
    return histogram_;
  }

 private:
  Ema<Fast> fast_{};
  Ema<Slow> slow_{};
  Ema<Signal> signal_{};
  Price value_{kNullPrice};
  Price histogram_{kNullPrice};
  bool ready_{};
};

template <std::size_t Window>
class RollingRange {
  static_assert(Window > 0);

 public:
  void update(Price low, Price high) noexcept {
    lows_[index_] = low;
    highs_[index_] = high;
    index_ = (index_ + 1) % Window;
    if (count_ < Window) ++count_;
  }

  void reset() noexcept { *this = {}; }

  [[nodiscard]] bool ready() const noexcept { return count_ == Window; }

  [[nodiscard]] Price low() const noexcept {
    if (!ready()) return kNullPrice;
    Price result = lows_[0];
    for (std::size_t i = 1; i < Window; ++i) {
      if (lows_[i] < result) result = lows_[i];
    }
    return result;
  }

  [[nodiscard]] Price high() const noexcept {
    if (!ready()) return kNullPrice;
    Price result = highs_[0];
    for (std::size_t i = 1; i < Window; ++i) {
      if (highs_[i] > result) result = highs_[i];
    }
    return result;
  }

 private:
  std::array<Price, Window> lows_{};
  std::array<Price, Window> highs_{};
  std::size_t count_{};
  std::size_t index_{};
};

struct TechnicalSnapshot {
  std::uint64_t bars{};
  Price close{kNullPrice};
  Price sma21{kNullPrice};
  Price sma50{kNullPrice};
  Price sma100{kNullPrice};
  Price sma200{kNullPrice};
  Price ema20_hoffman{kNullPrice};
  Price ema21{kNullPrice};
  Price atr14{kNullPrice};
  Price macd{kNullPrice};
  Price macd_signal{kNullPrice};
  Price macd_histogram{kNullPrice};
  Price macd_histogram_change{};
  Price prior_support{kNullPrice};
  Price prior_resistance{kNullPrice};
  std::int32_t rsi14_bps{};
  std::int32_t hoffman_slope_atr_bps{};
  std::int32_t volume_ratio_bps{};
  bool ready{};
};

// One instance represents one timeframe. Use separate instances for daily and
// intraday bars rather than mixing their periods.
class TechnicalContext {
 public:
  [[nodiscard]] bool update(const Bar& bar) noexcept {
    if (!valid_bar(bar)) return false;

    const Price prior_support = range20_.low();
    const Price prior_resistance = range20_.high();
    const Price previous_macd_histogram =
        macd_.ready() ? macd_.histogram() : kNullPrice;
    const Price prior_volume_average = volume20_.value();

    static_cast<void>(sma21_.update(bar.close));
    static_cast<void>(sma50_.update(bar.close));
    static_cast<void>(sma100_.update(bar.close));
    static_cast<void>(sma200_.update(bar.close));
    static_cast<void>(ema20_.update(bar.close));
    static_cast<void>(ema21_.update(bar.close));
    if (!rsi14_.update(bar.close) || !atr14_.update(bar) ||
        !macd_.update(bar.close)) {
      healthy_ = false;
      return false;
    }
    range20_.update(bar.low, bar.high);
    static_cast<void>(volume20_.update(bar.volume));
    update_hoffman_history();
    ++bars_;

    snapshot_.bars = bars_;
    snapshot_.close = bar.close;
    snapshot_.sma21 = sma21_.value();
    snapshot_.sma50 = sma50_.value();
    snapshot_.sma100 = sma100_.value();
    snapshot_.sma200 = sma200_.value();
    snapshot_.ema20_hoffman = ema20_.value();
    snapshot_.ema21 = ema21_.value();
    snapshot_.atr14 = atr14_.value();
    snapshot_.macd = macd_.value();
    snapshot_.macd_signal = macd_.signal();
    snapshot_.macd_histogram = macd_.histogram();
    snapshot_.macd_histogram_change = 0;
    if (macd_.ready() && previous_macd_histogram != kNullPrice &&
        !detail::checked_difference(macd_.histogram(),
                                    previous_macd_histogram,
                                    snapshot_.macd_histogram_change)) {
      healthy_ = false;
      return false;
    }
    snapshot_.prior_support = prior_support;
    snapshot_.prior_resistance = prior_resistance;
    snapshot_.rsi14_bps = rsi14_.ready() ? rsi14_.value_bps() : 0;
    snapshot_.hoffman_slope_atr_bps = hoffman_slope_atr_bps();
    snapshot_.volume_ratio_bps =
        prior_volume_average > 0
            ? detail::bounded_ratio_bps(bar.volume, prior_volume_average)
            : 0;
    snapshot_.ready =
        healthy_ && sma200_.ready() && ema20_.ready() && ema21_.ready() &&
        rsi14_.ready() && atr14_.ready() && macd_.ready() &&
        range20_.ready() && volume20_.ready();
    return true;
  }

  void reset() noexcept { *this = {}; }

  [[nodiscard]] constexpr bool healthy() const noexcept { return healthy_; }
  [[nodiscard]] constexpr const TechnicalSnapshot& snapshot() const noexcept {
    return snapshot_;
  }

 private:
  void update_hoffman_history() noexcept {
    if (!ema20_.ready()) return;
    ema20_history_[ema20_index_] = ema20_.value();
    ema20_index_ = (ema20_index_ + 1) % ema20_history_.size();
    if (ema20_count_ < ema20_history_.size()) ++ema20_count_;
  }

  [[nodiscard]] std::int32_t hoffman_slope_atr_bps() const noexcept {
    if (ema20_count_ < ema20_history_.size() || !atr14_.ready() ||
        atr14_.value() <= 0) {
      return 0;
    }
    const std::size_t newest =
        (ema20_index_ + ema20_history_.size() - 1) % ema20_history_.size();
    const std::size_t oldest = ema20_index_;
    Price change = 0;
    if (!detail::checked_difference(ema20_history_[newest],
                                    ema20_history_[oldest], change)) {
      return 0;
    }
    return detail::bounded_ratio_bps(change, atr14_.value());
  }

  RollingSma<21> sma21_{};
  RollingSma<50> sma50_{};
  RollingSma<100> sma100_{};
  RollingSma<200> sma200_{};
  Ema<20> ema20_{};
  Ema<21> ema21_{};
  WilderRsi<14> rsi14_{};
  WilderAtr<14> atr14_{};
  Macd<> macd_{};
  RollingRange<20> range20_{};
  RollingSma<20> volume20_{};
  std::array<Price, 6> ema20_history_{};
  std::size_t ema20_count_{};
  std::size_t ema20_index_{};
  std::uint64_t bars_{};
  TechnicalSnapshot snapshot_{};
  bool healthy_{true};
};

}  // namespace usfq::research
