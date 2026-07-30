// SPDX-License-Identifier: MIT
// Fixed-capacity trade-at-price, signed-flow, and normalized OFI features.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "usfq/book/mbo_book.hpp"
#include "usfq/md/market_event.hpp"
#include "usfq/strategy/ofi.hpp"

namespace usfq::research {
namespace micro_detail {

[[nodiscard]] constexpr std::uint64_t mix64(std::uint64_t value) noexcept {
  value ^= value >> 30U;
  value *= 0xbf58476d1ce4e5b9ULL;
  value ^= value >> 27U;
  value *= 0x94d049bb133111ebULL;
  return value ^ (value >> 31U);
}

[[nodiscard]] constexpr bool checked_add(Qty lhs, Qty rhs,
                                         Qty& output) noexcept {
  const __int128 value = static_cast<__int128>(lhs) + rhs;
  if (value < std::numeric_limits<Qty>::min() ||
      value > std::numeric_limits<Qty>::max()) {
    return false;
  }
  output = static_cast<Qty>(value);
  return true;
}

[[nodiscard]] constexpr std::int32_t ratio_bps(
    __int128 numerator, __int128 denominator) noexcept {
  if (denominator <= 0) return 0;
  __int128 result = numerator * 10'000 / denominator;
  if (result < std::numeric_limits<std::int32_t>::min()) {
    result = std::numeric_limits<std::int32_t>::min();
  }
  if (result > std::numeric_limits<std::int32_t>::max()) {
    result = std::numeric_limits<std::int32_t>::max();
  }
  return static_cast<std::int32_t>(result);
}

[[nodiscard]] constexpr Nanos cutoff(Nanos now, Nanos window) noexcept {
  return now > window ? now - window : 0;
}

}  // namespace micro_detail

struct VolumeNode {
  Price price{kNullPrice};
  Qty total{};
  Qty aggressive_buy{};
  Qty aggressive_sell{};
  Qty unknown{};

  [[nodiscard]] constexpr bool present() const noexcept {
    return price != kNullPrice && total > 0;
  }
};

struct VolumeProfileSnapshot {
  Price point_of_control{kNullPrice};
  Price nearest_support{kNullPrice};
  Price nearest_resistance{kNullPrice};
  Qty total_volume{};
  Qty aggressive_buy{};
  Qty aggressive_sell{};
  Qty unknown{};
  std::array<VolumeNode, 3> top_nodes{};
  std::size_t price_levels{};
  bool ready{};
  bool healthy{true};
};

template <std::size_t MaxLevels>
class VolumeProfile {
  static_assert(MaxLevels >= 8);

 public:
  explicit VolumeProfile(Price tick_size) noexcept : tick_size_(tick_size) {
    if (tick_size_ <= 0) healthy_ = false;
  }

  [[nodiscard]] bool on_trade(Price price, Qty quantity,
                              AggressorSide aggressor) noexcept {
    if (!healthy_ || price == kNullPrice || quantity <= 0 ||
        price % tick_size_ != 0) {
      healthy_ = false;
      return false;
    }
    Slot* slot = find_or_insert(price);
    if (slot == nullptr) {
      healthy_ = false;
      return false;
    }
    if (!slot->occupied) {
      slot->occupied = true;
      slot->price = price;
      ++level_count_;
    }
    if (!add_volume(slot->total, quantity) ||
        !add_volume(total_volume_, quantity)) {
      healthy_ = false;
      return false;
    }
    Qty* side_volume = &slot->unknown;
    Qty* side_total = &unknown_;
    if (aggressor == AggressorSide::Buy) {
      side_volume = &slot->aggressive_buy;
      side_total = &aggressive_buy_;
    } else if (aggressor == AggressorSide::Sell) {
      side_volume = &slot->aggressive_sell;
      side_total = &aggressive_sell_;
    }
    if (!add_volume(*side_volume, quantity) ||
        !add_volume(*side_total, quantity)) {
      healthy_ = false;
      return false;
    }
    if (point_of_control_ == kNullPrice ||
        slot->total > point_of_control_volume_ ||
        (slot->total == point_of_control_volume_ &&
         slot->price < point_of_control_)) {
      point_of_control_ = slot->price;
      point_of_control_volume_ = slot->total;
    }
    return true;
  }

  [[nodiscard]] VolumeProfileSnapshot snapshot(
      Price reference, std::uint32_t high_volume_fraction_bps) const noexcept {
    VolumeProfileSnapshot result;
    result.point_of_control = point_of_control_;
    result.total_volume = total_volume_;
    result.aggressive_buy = aggressive_buy_;
    result.aggressive_sell = aggressive_sell_;
    result.unknown = unknown_;
    result.price_levels = level_count_;
    result.healthy = healthy_;
    result.ready = healthy_ && level_count_ > 0 &&
                   high_volume_fraction_bps > 0 &&
                   high_volume_fraction_bps <= 10'000 &&
                   reference != kNullPrice;
    if (!result.ready) return result;

    const Qty threshold = static_cast<Qty>(
        static_cast<__int128>(point_of_control_volume_) *
        high_volume_fraction_bps / 10'000);
    for (const Slot& slot : slots_) {
      if (!slot.occupied) continue;
      insert_top(result.top_nodes, to_node(slot));
      if (slot.total < threshold) continue;
      if (slot.price <= reference &&
          (result.nearest_support == kNullPrice ||
           slot.price > result.nearest_support)) {
        result.nearest_support = slot.price;
      }
      if (slot.price > reference &&
          (result.nearest_resistance == kNullPrice ||
           slot.price < result.nearest_resistance)) {
        result.nearest_resistance = slot.price;
      }
    }
    return result;
  }

  void reset() noexcept {
    slots_.fill({});
    point_of_control_ = kNullPrice;
    point_of_control_volume_ = 0;
    total_volume_ = 0;
    aggressive_buy_ = 0;
    aggressive_sell_ = 0;
    unknown_ = 0;
    level_count_ = 0;
    healthy_ = tick_size_ > 0;
  }

  [[nodiscard]] constexpr bool healthy() const noexcept { return healthy_; }
  [[nodiscard]] constexpr std::size_t level_count() const noexcept {
    return level_count_;
  }

 private:
  struct Slot {
    Price price{kNullPrice};
    Qty total{};
    Qty aggressive_buy{};
    Qty aggressive_sell{};
    Qty unknown{};
    bool occupied{};
  };

  [[nodiscard]] static bool add_volume(Qty& target, Qty value) noexcept {
    Qty output = 0;
    if (!micro_detail::checked_add(target, value, output) || output < 0) {
      return false;
    }
    target = output;
    return true;
  }

  [[nodiscard]] Slot* find_or_insert(Price price) noexcept {
    std::size_t index =
        micro_detail::mix64(static_cast<std::uint64_t>(price)) % MaxLevels;
    for (std::size_t probe = 0; probe < MaxLevels; ++probe) {
      Slot& slot = slots_[index];
      if (!slot.occupied || slot.price == price) return &slot;
      index = (index + 1) % MaxLevels;
    }
    return nullptr;
  }

  [[nodiscard]] static constexpr VolumeNode to_node(
      const Slot& slot) noexcept {
    return {slot.price, slot.total, slot.aggressive_buy,
            slot.aggressive_sell, slot.unknown};
  }

  static void insert_top(std::array<VolumeNode, 3>& top,
                         const VolumeNode& candidate) noexcept {
    for (std::size_t i = 0; i < top.size(); ++i) {
      if (!top[i].present() || candidate.total > top[i].total ||
          (candidate.total == top[i].total &&
           candidate.price < top[i].price)) {
        for (std::size_t j = top.size() - 1; j > i; --j) {
          top[j] = top[j - 1];
        }
        top[i] = candidate;
        return;
      }
    }
  }

  std::array<Slot, MaxLevels> slots_{};
  Price tick_size_{};
  Price point_of_control_{kNullPrice};
  Qty point_of_control_volume_{};
  Qty total_volume_{};
  Qty aggressive_buy_{};
  Qty aggressive_sell_{};
  Qty unknown_{};
  std::size_t level_count_{};
  bool healthy_{true};
};

template <std::size_t Capacity>
class TimedOfiWindow {
  static_assert(Capacity > 1);

 public:
  explicit TimedOfiWindow(Nanos window_ns) noexcept : window_ns_(window_ns) {
    if (window_ns_ <= 0) healthy_ = false;
  }

  [[nodiscard]] bool on_sample(Nanos timestamp,
                               std::int64_t value) noexcept {
    if (!advance(timestamp)) return false;
    if (size_ == Capacity) {
      healthy_ = false;
      return false;
    }
    const std::size_t index = (head_ + size_) % Capacity;
    samples_[index] = {timestamp, value};
    ++size_;
    sum_ += value;
    return true;
  }

  [[nodiscard]] bool advance(Nanos now) noexcept {
    if (!healthy_ || now < 0 || (has_timestamp_ && now < last_timestamp_)) {
      healthy_ = false;
      return false;
    }
    has_timestamp_ = true;
    last_timestamp_ = now;
    const Nanos oldest_allowed = micro_detail::cutoff(now, window_ns_);
    while (size_ > 0 && samples_[head_].timestamp < oldest_allowed) {
      sum_ -= samples_[head_].value;
      head_ = (head_ + 1) % Capacity;
      --size_;
    }
    return true;
  }

  void reset() noexcept {
    samples_.fill({});
    head_ = 0;
    size_ = 0;
    last_timestamp_ = 0;
    sum_ = 0;
    has_timestamp_ = false;
    healthy_ = window_ns_ > 0;
  }

  [[nodiscard]] constexpr __int128 sum() const noexcept { return sum_; }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return size_; }
  [[nodiscard]] constexpr bool healthy() const noexcept { return healthy_; }

 private:
  struct Sample {
    Nanos timestamp{};
    std::int64_t value{};
  };

  std::array<Sample, Capacity> samples_{};
  Nanos window_ns_{};
  Nanos last_timestamp_{};
  __int128 sum_{};
  std::size_t head_{};
  std::size_t size_{};
  bool has_timestamp_{};
  bool healthy_{true};
};

template <std::size_t Capacity>
class TimedTradeFlow {
  static_assert(Capacity > 1);

 public:
  explicit TimedTradeFlow(Nanos window_ns) noexcept : window_ns_(window_ns) {
    if (window_ns_ <= 0) healthy_ = false;
  }

  [[nodiscard]] bool on_trade(Nanos timestamp, Qty quantity,
                              AggressorSide aggressor) noexcept {
    if (quantity <= 0 || !advance(timestamp)) {
      healthy_ = false;
      return false;
    }
    if (size_ == Capacity) {
      healthy_ = false;
      return false;
    }
    Sample sample{timestamp, quantity, aggressor};
    if (!add(sample, 1)) {
      healthy_ = false;
      return false;
    }
    samples_[(head_ + size_) % Capacity] = sample;
    ++size_;
    return true;
  }

  [[nodiscard]] bool advance(Nanos now) noexcept {
    if (!healthy_ || now < 0 || (has_timestamp_ && now < last_timestamp_)) {
      healthy_ = false;
      return false;
    }
    has_timestamp_ = true;
    last_timestamp_ = now;
    const Nanos oldest_allowed = micro_detail::cutoff(now, window_ns_);
    while (size_ > 0 && samples_[head_].timestamp < oldest_allowed) {
      if (!add(samples_[head_], -1)) {
        healthy_ = false;
        return false;
      }
      head_ = (head_ + 1) % Capacity;
      --size_;
    }
    return true;
  }

  void reset() noexcept {
    samples_.fill({});
    head_ = 0;
    size_ = 0;
    last_timestamp_ = 0;
    buy_ = 0;
    sell_ = 0;
    unknown_ = 0;
    has_timestamp_ = false;
    healthy_ = window_ns_ > 0;
  }

  [[nodiscard]] constexpr Qty buy() const noexcept { return buy_; }
  [[nodiscard]] constexpr Qty sell() const noexcept { return sell_; }
  [[nodiscard]] constexpr Qty unknown() const noexcept { return unknown_; }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return size_; }
  [[nodiscard]] constexpr bool healthy() const noexcept { return healthy_; }

 private:
  struct Sample {
    Nanos timestamp{};
    Qty quantity{};
    AggressorSide aggressor{AggressorSide::None};
  };

  [[nodiscard]] bool add(const Sample& sample, Qty sign) noexcept {
    Qty* target = &unknown_;
    if (sample.aggressor == AggressorSide::Buy) target = &buy_;
    else if (sample.aggressor == AggressorSide::Sell) target = &sell_;
    Qty output = 0;
    if (!micro_detail::checked_add(*target, sign * sample.quantity, output) ||
        output < 0) {
      return false;
    }
    *target = output;
    return true;
  }

  std::array<Sample, Capacity> samples_{};
  Nanos window_ns_{};
  Nanos last_timestamp_{};
  Qty buy_{};
  Qty sell_{};
  Qty unknown_{};
  std::size_t head_{};
  std::size_t size_{};
  bool has_timestamp_{};
  bool healthy_{true};
};

struct MicrostructureConfig {
  Price tick_size{};
  Nanos ofi_window_ns{5'000'000'000};
  Nanos trade_flow_window_ns{30'000'000'000};
  std::uint32_t high_volume_fraction_bps{5'000};
};

struct MicrostructureSnapshot {
  VolumeProfileSnapshot profile{};
  Price mid{kNullPrice};
  Price spread{kNullPrice};
  std::uint32_t spread_ticks{};
  std::int32_t book_imbalance_bps{};
  std::int32_t ofi_depth_bps{};
  std::int32_t aggressive_buy_ratio_bps{};
  Qty rolling_buy_volume{};
  Qty rolling_sell_volume{};
  Qty rolling_unknown_volume{};
  bool ready{};
  bool healthy{true};
};

template <std::size_t MaxProfileLevels = 4096,
          std::size_t MaxWindowSamples = 8192>
class MicrostructureFeatures {
 public:
  explicit MicrostructureFeatures(MicrostructureConfig config) noexcept
      : config_(config), profile_(config.tick_size),
        ofi_window_(config.ofi_window_ns),
        trade_flow_(config.trade_flow_window_ns) {
    if (config_.tick_size <= 0 ||
        config_.high_volume_fraction_bps == 0 ||
        config_.high_volume_fraction_bps > 10'000) {
      healthy_ = false;
    }
  }

  [[nodiscard]] bool on_bbo(Nanos timestamp,
                            const book::Bbo& current) noexcept {
    if (!healthy_ || !current.two_sided() || current.crossed()) {
      healthy_ = false;
      return false;
    }
    const std::int64_t contribution = ofi_.update(current);
    if (!ofi_window_.on_sample(timestamp, contribution)) {
      healthy_ = false;
      return false;
    }
    ++bbo_samples_;
    return true;
  }

  [[nodiscard]] bool on_mbo_event(const md::MboEvent& event) noexcept {
    if (event.action != md::Action::Trade) return healthy_;
    AggressorSide aggressor = AggressorSide::None;
    if (event.side == Side::Bid) aggressor = AggressorSide::Buy;
    else if (event.side == Side::Ask) aggressor = AggressorSide::Sell;
    if (!profile_.on_trade(event.price, event.qty, aggressor) ||
        !trade_flow_.on_trade(event.ts_recv, event.qty, aggressor)) {
      healthy_ = false;
      return false;
    }
    return true;
  }

  [[nodiscard]] MicrostructureSnapshot snapshot(
      Nanos now, const book::Bbo& current) noexcept {
    MicrostructureSnapshot result;
    if (!healthy_ || !ofi_window_.advance(now) ||
        !trade_flow_.advance(now) || !current.two_sided() ||
        current.crossed()) {
      healthy_ = false;
      result.healthy = false;
      return result;
    }
    result.mid = current.mid();
    const __int128 spread =
        static_cast<__int128>(current.ask.price) - current.bid.price;
    if (spread < 0 || spread > std::numeric_limits<Price>::max() ||
        spread % config_.tick_size != 0) {
      healthy_ = false;
      result.healthy = false;
      return result;
    }
    result.spread = static_cast<Price>(spread);
    const __int128 spread_ticks = spread / config_.tick_size;
    if (spread_ticks > std::numeric_limits<std::uint32_t>::max()) {
      healthy_ = false;
      result.healthy = false;
      return result;
    }
    result.spread_ticks = static_cast<std::uint32_t>(spread_ticks);
    const __int128 depth =
        static_cast<__int128>(current.bid.qty) + current.ask.qty;
    result.book_imbalance_bps =
        micro_detail::ratio_bps(current.bid.qty, depth);
    result.ofi_depth_bps =
        micro_detail::ratio_bps(ofi_window_.sum(), depth);
    result.rolling_buy_volume = trade_flow_.buy();
    result.rolling_sell_volume = trade_flow_.sell();
    result.rolling_unknown_volume = trade_flow_.unknown();
    const __int128 known_flow =
        static_cast<__int128>(trade_flow_.buy()) + trade_flow_.sell();
    result.aggressive_buy_ratio_bps =
        micro_detail::ratio_bps(trade_flow_.buy(), known_flow);
    result.profile = profile_.snapshot(
        result.mid, config_.high_volume_fraction_bps);
    result.healthy = healthy_ && profile_.healthy() &&
                     ofi_window_.healthy() && trade_flow_.healthy();
    result.ready = result.healthy && bbo_samples_ >= 2 &&
                   result.profile.ready && known_flow > 0;
    return result;
  }

  void reset_session() noexcept {
    profile_.reset();
    ofi_.reset();
    ofi_window_.reset();
    trade_flow_.reset();
    bbo_samples_ = 0;
    healthy_ = config_.tick_size > 0 &&
               config_.high_volume_fraction_bps > 0 &&
               config_.high_volume_fraction_bps <= 10'000;
  }

  [[nodiscard]] constexpr bool healthy() const noexcept { return healthy_; }

 private:
  MicrostructureConfig config_{};
  VolumeProfile<MaxProfileLevels> profile_;
  strategy::OrderFlowImbalance ofi_{};
  TimedOfiWindow<MaxWindowSamples> ofi_window_;
  TimedTradeFlow<MaxWindowSamples> trade_flow_;
  std::uint64_t bbo_samples_{};
  bool healthy_{true};
};

}  // namespace usfq::research
