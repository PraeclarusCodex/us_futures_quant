// SPDX-License-Identifier: MIT
// O(1), fixed-capacity pool for POD hot-path objects.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace usfq {

template <class T, std::size_t Capacity>
class ObjectPool {
  static_assert(Capacity > 0);
  static_assert(Capacity < std::numeric_limits<std::uint32_t>::max());
  static_assert(std::is_trivially_copyable_v<T>);
  static_assert(std::is_nothrow_default_constructible_v<T>);

 public:
  ObjectPool() noexcept {
    for (std::size_t i = 0; i < Capacity; ++i) {
      next_[i] = i + 1 < Capacity ? static_cast<std::uint32_t>(i + 1) : kEnd;
    }
  }

  ObjectPool(const ObjectPool&) = delete;
  ObjectPool& operator=(const ObjectPool&) = delete;

  [[nodiscard]] T* acquire() noexcept {
    if (free_head_ == kEnd) return nullptr;
    const std::uint32_t index = free_head_;
    free_head_ = next_[index];
    occupied_[index] = true;
    ++in_use_;
    objects_[index] = T{};
    return &objects_[index];
  }

  [[nodiscard]] bool release(T* object) noexcept {
    if (object == nullptr) return false;
    const std::uintptr_t begin = reinterpret_cast<std::uintptr_t>(objects_.data());
    const std::uintptr_t end = begin + sizeof(T) * Capacity;
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(object);
    if (address < begin || address >= end || (address - begin) % sizeof(T) != 0) {
      return false;
    }
    const std::size_t index = (address - begin) / sizeof(T);
    if (!occupied_[index]) return false;
    occupied_[index] = false;
    next_[index] = free_head_;
    free_head_ = static_cast<std::uint32_t>(index);
    --in_use_;
    return true;
  }

  [[nodiscard]] std::size_t in_use() const noexcept { return in_use_; }
  [[nodiscard]] static constexpr std::size_t capacity() noexcept { return Capacity; }

 private:
  static constexpr std::uint32_t kEnd = std::numeric_limits<std::uint32_t>::max();

  std::array<T, Capacity> objects_{};
  std::array<std::uint32_t, Capacity> next_{};
  std::array<bool, Capacity> occupied_{};
  std::uint32_t free_head_{};
  std::size_t in_use_{};
};

}  // namespace usfq
