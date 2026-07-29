// SPDX-License-Identifier: MIT
// Deterministic in-memory feed for tests and generated scenarios.
#pragma once

#include <span>
#include <string_view>

#include "usfq/md/ifeed.hpp"

namespace usfq::md {

class ArrayReplayFeed final : public IFeed {
 public:
  explicit constexpr ArrayReplayFeed(std::span<const MboEvent> events) noexcept
      : events_(events) {}

  [[nodiscard]] FeedRunResult run(IEventSink& sink) noexcept override {
    FeedRunResult result;
    for (const MboEvent& event : events_) {
      if (!sink.on_event(event)) {
        result.status = FeedStatus::StoppedBySink;
        return result;
      }
      ++result.records;
    }
    return result;
  }

  [[nodiscard]] std::string_view name() const noexcept override {
    return "array-replay";
  }

 private:
  std::span<const MboEvent> events_;
};

}  // namespace usfq::md
