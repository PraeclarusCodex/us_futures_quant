// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <filesystem>

#include "usfq/exec/risk_gateway.hpp"
#include "usfq/strategy/calendar_spread.hpp"

namespace usfq::config {

struct RuntimeConfig {
  strategy::CalendarSpreadConfig strategy{};
  exec::RiskConfig risk{};
  std::uint32_t source_near_instrument{};
  std::uint32_t source_far_instrument{1};
};

enum class ConfigStatus : std::uint8_t {
  Loaded = 0,
  OpenFailed,
  Malformed,
  UnknownKey,
  InvalidValue,
  MissingValue,
};

struct ConfigLoadResult {
  ConfigStatus status{ConfigStatus::Loaded};
  std::uint64_t line{};

  [[nodiscard]] constexpr bool ok() const noexcept {
    return status == ConfigStatus::Loaded;
  }
};

[[nodiscard]] ConfigLoadResult load_runtime_config(
    const std::filesystem::path& path, RuntimeConfig& output) noexcept;

[[nodiscard]] constexpr const char* config_status_name(ConfigStatus status) noexcept {
  switch (status) {
    case ConfigStatus::Loaded: return "loaded";
    case ConfigStatus::OpenFailed: return "open_failed";
    case ConfigStatus::Malformed: return "malformed";
    case ConfigStatus::UnknownKey: return "unknown_key";
    case ConfigStatus::InvalidValue: return "invalid_value";
    case ConfigStatus::MissingValue: return "missing_value";
  }
  return "unknown";
}

}  // namespace usfq::config
