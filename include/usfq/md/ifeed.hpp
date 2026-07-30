// SPDX-License-Identifier: MIT
// Replay/live parity boundary.
#pragma once

#include <cstdint>
#include <string_view>

#include "usfq/md/market_event.hpp"

namespace usfq::md {

class IEventSink {
 public:
  virtual ~IEventSink() = default;

  // false requests an orderly stop (for example, a hard risk kill).
  [[nodiscard]] virtual bool on_event(const MboEvent& event) noexcept = 0;
};

enum class FeedStatus : std::uint8_t {
  Completed = 0,
  StoppedBySink,
  OpenFailed,
  MalformedInput,
  ExternalAdapterError,
};

struct FeedRunResult {
  FeedStatus status{FeedStatus::Completed};
  std::uint64_t records{};
  std::uint64_t line{};
  // Cross-file receive-timestamp ties observed by a merged replay feed.
  std::uint64_t timestamp_ties{};

  [[nodiscard]] constexpr bool ok() const noexcept {
    return status == FeedStatus::Completed || status == FeedStatus::StoppedBySink;
  }
};

class IFeed {
 public:
  virtual ~IFeed() = default;
  [[nodiscard]] virtual FeedRunResult run(IEventSink& sink) noexcept = 0;
  [[nodiscard]] virtual std::string_view name() const noexcept = 0;
};

[[nodiscard]] constexpr std::string_view feed_status_name(FeedStatus status) noexcept {
  switch (status) {
    case FeedStatus::Completed: return "completed";
    case FeedStatus::StoppedBySink: return "stopped_by_sink";
    case FeedStatus::OpenFailed: return "open_failed";
    case FeedStatus::MalformedInput: return "malformed_input";
    case FeedStatus::ExternalAdapterError: return "external_adapter_error";
  }
  return "unknown";
}

}  // namespace usfq::md
