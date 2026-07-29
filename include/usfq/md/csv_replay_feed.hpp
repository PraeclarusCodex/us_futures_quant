// SPDX-License-Identifier: MIT
// Strict normalized-MBO CSV replay. Parsing is deliberately outside the hot path.
#pragma once

#include <filesystem>
#include <string_view>
#include <utility>

#include "usfq/md/ifeed.hpp"

namespace usfq::md {

class CsvReplayFeed final : public IFeed {
 public:
  explicit CsvReplayFeed(std::filesystem::path path) : path_(std::move(path)) {}

  [[nodiscard]] FeedRunResult run(IEventSink& sink) noexcept override;
  [[nodiscard]] std::string_view name() const noexcept override {
    return "normalized-mbo-csv";
  }
  [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

 private:
  std::filesystem::path path_;
};

}  // namespace usfq::md
