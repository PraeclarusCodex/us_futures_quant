// SPDX-License-Identifier: MIT
#include "usfq/md/csv_replay_feed.hpp"

#include <array>
#include <charconv>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace usfq::md {
namespace {

constexpr std::size_t kFieldCount = 10;

[[nodiscard]] bool split(std::string_view line,
                         std::array<std::string_view, kFieldCount>& fields) noexcept {
  std::size_t start = 0;
  for (std::size_t i = 0; i < kFieldCount; ++i) {
    const std::size_t comma = line.find(',', start);
    if (i + 1 == kFieldCount) {
      if (comma != std::string_view::npos) return false;
      fields[i] = line.substr(start);
      return !fields[i].empty();
    }
    if (comma == std::string_view::npos || comma == start) return false;
    fields[i] = line.substr(start, comma - start);
    start = comma + 1;
  }
  return false;
}

template <class T>
[[nodiscard]] bool parse_integer(std::string_view text, T& out) noexcept {
  static_assert(std::is_integral_v<T>);
  if (text.empty()) return false;
  const char* first = text.data();
  const char* last = first + text.size();
  const auto [ptr, error] = std::from_chars(first, last, out);
  return error == std::errc{} && ptr == last;
}

[[nodiscard]] bool parse_event(std::string_view line, MboEvent& event) noexcept {
  std::array<std::string_view, kFieldCount> fields{};
  if (!split(line, fields)) return false;

  std::uint32_t instrument = 0;
  std::uint64_t order_id = 0;
  std::uint64_t sequence = 0;
  std::uint32_t flags = 0;
  if (!parse_integer(fields[0], event.ts_event) ||
      !parse_integer(fields[1], event.ts_recv) ||
      !parse_integer(fields[2], instrument) ||
      fields[3].size() != 1 || !valid_action(fields[3][0]) ||
      fields[4].size() != 1 || (fields[4][0] != 'B' && fields[4][0] != 'A' &&
                                fields[4][0] != 'N') ||
      !parse_integer(fields[5], event.price) ||
      !parse_integer(fields[6], event.qty) ||
      !parse_integer(fields[7], order_id) ||
      !parse_integer(fields[8], sequence) ||
      !parse_integer(fields[9], flags) ||
      flags > std::numeric_limits<std::uint8_t>::max()) {
    return false;
  }

  event.instrument_id = instrument;
  event.action = static_cast<Action>(fields[3][0]);
  event.side = fields[4][0] == 'A'
                   ? Side::Ask
                   : (fields[4][0] == 'B' ? Side::Bid : Side::None);
  event.order_id = order_id;
  event.sequence = sequence;
  event.flags = static_cast<std::uint8_t>(flags);
  return true;
}

}  // namespace

FeedRunResult CsvReplayFeed::run(IEventSink& sink) noexcept {
  std::ifstream input(path_);
  if (!input) return FeedRunResult{FeedStatus::OpenFailed, 0, 0};

  FeedRunResult result;
  std::string line;
  while (std::getline(input, line)) {
    ++result.line;
    if (line.empty() || line[0] == '#') continue;
    if (result.line == 1 && line.starts_with("ts_event,")) continue;

    MboEvent event;
    if (!parse_event(line, event)) {
      result.status = FeedStatus::MalformedInput;
      return result;
    }
    if (!sink.on_event(event)) {
      result.status = FeedStatus::StoppedBySink;
      return result;
    }
    ++result.records;
  }
  if (input.bad()) result.status = FeedStatus::MalformedInput;
  return result;
}

}  // namespace usfq::md
