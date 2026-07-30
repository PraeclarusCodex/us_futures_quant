// SPDX-License-Identifier: MIT
// Optional official-Databento DBN adapter. Built with USFQ_WITH_DATABENTO=ON.
#pragma once

#include <array>
#include <cstddef>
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
      : paths_{std::move(path), {}}, mappings_(mappings), path_count_(1) {}

  DbnReplayFeed(std::array<std::filesystem::path, 2> paths,
                std::array<InstrumentMapping, 2> mappings)
      : paths_(std::move(paths)), mappings_(mappings), path_count_(2) {}

  [[nodiscard]] FeedRunResult run(IEventSink& sink) noexcept override;
  [[nodiscard]] std::string_view name() const noexcept override {
    return path_count_ == 1 ? "databento-dbn-mbo"
                            : "databento-dbn-mbo-merged";
  }

 private:
  std::array<std::filesystem::path, 2> paths_;
  std::array<InstrumentMapping, 2> mappings_;
  std::size_t path_count_{};
};

}  // namespace usfq::md
