// SPDX-License-Identifier: MIT
// Optional official-Databento DBN adapter. Built with USFQ_WITH_DATABENTO=ON.
#pragma once

#include <array>
#include <filesystem>
#include <string_view>
#include <utility>

#include "usfq/md/ifeed.hpp"

namespace databento {
struct MboMsg;
}

namespace usfq::md {

struct InstrumentMapping {
  std::uint32_t source_id{};
  InstrumentId compact_id{};
};

[[nodiscard]] bool map_databento_mbo(
    const databento::MboMsg& source,
    const std::array<InstrumentMapping, 2>& mappings,
    MboEvent& output) noexcept;

class DbnReplayFeed final : public IFeed {
 public:
  DbnReplayFeed(std::filesystem::path path,
                std::array<InstrumentMapping, 2> mappings)
      : path_(std::move(path)), mappings_(mappings) {}

  [[nodiscard]] FeedRunResult run(IEventSink& sink) noexcept override;
  [[nodiscard]] std::string_view name() const noexcept override {
    return "databento-dbn-mbo";
  }

 private:
  std::filesystem::path path_;
  std::array<InstrumentMapping, 2> mappings_;
};

}  // namespace usfq::md
