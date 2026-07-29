// SPDX-License-Identifier: MIT
// Fixed-storage latency telemetry; percentile calculation stays off the hot path.
#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace usfq {

template <std::size_t Capacity>
class LatencyRecorder {
  static_assert(Capacity > 0);

 public:
  void record(std::uint64_t nanos) noexcept {
    samples_[write_index_] = nanos;
    write_index_ = (write_index_ + 1) % Capacity;
    if (sample_count_ < Capacity) ++sample_count_;
    ++total_count_;
    total_nanos_ += nanos;
    if (nanos < min_nanos_) min_nanos_ = nanos;
    if (nanos > max_nanos_) max_nanos_ = nanos;
  }

  [[nodiscard]] std::uint64_t percentile(double quantile) const noexcept {
    if (sample_count_ == 0) return 0;
    std::array<std::uint64_t, Capacity> sorted{};
    std::copy_n(samples_.begin(), sample_count_, sorted.begin());
    std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(sample_count_));
    if (quantile < 0.0) quantile = 0.0;
    if (quantile > 1.0) quantile = 1.0;
    const std::size_t index = static_cast<std::size_t>(
        quantile * static_cast<double>(sample_count_ - 1));
    return sorted[index];
  }

  [[nodiscard]] std::uint64_t total_count() const noexcept { return total_count_; }
  [[nodiscard]] std::uint64_t min_nanos() const noexcept {
    return total_count_ == 0 ? 0 : min_nanos_;
  }
  [[nodiscard]] std::uint64_t max_nanos() const noexcept { return max_nanos_; }
  [[nodiscard]] std::uint64_t mean_nanos() const noexcept {
    return total_count_ == 0 ? 0 : total_nanos_ / total_count_;
  }

 private:
  std::array<std::uint64_t, Capacity> samples_{};
  std::size_t write_index_{};
  std::size_t sample_count_{};
  std::uint64_t total_count_{};
  std::uint64_t total_nanos_{};
  std::uint64_t min_nanos_{std::numeric_limits<std::uint64_t>::max()};
  std::uint64_t max_nanos_{};
};

template <std::size_t Capacity>
class ScopedLatency {
 public:
  explicit ScopedLatency(LatencyRecorder<Capacity>& recorder) noexcept
      : recorder_(recorder), started_(Clock::now()) {}

  ~ScopedLatency() {
    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
        Clock::now() - started_);
    recorder_.record(static_cast<std::uint64_t>(elapsed.count()));
  }

  ScopedLatency(const ScopedLatency&) = delete;
  ScopedLatency& operator=(const ScopedLatency&) = delete;

 private:
  using Clock = std::chrono::steady_clock;
  LatencyRecorder<Capacity>& recorder_;
  Clock::time_point started_;
};

}  // namespace usfq
