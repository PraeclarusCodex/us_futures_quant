// SPDX-License-Identifier: MIT
#include <array>
#include <cstdio>
#include <filesystem>

#include "test_support.hpp"
#include "usfq/md/array_replay_feed.hpp"
#include "usfq/md/csv_replay_feed.hpp"

namespace {

class CapturingSink final : public usfq::md::IEventSink {
 public:
  [[nodiscard]] bool on_event(const usfq::md::MboEvent& event) noexcept override {
    if (count < events.size()) events[count++] = event;
    return count < stop_after;
  }

  std::array<usfq::md::MboEvent, 16> events{};
  std::size_t count{};
  std::size_t stop_after{events.size()};
};

}  // namespace

int main(int argc, char** argv) {
  using usfq::test::check;
  std::printf("market data tests\n");

  const std::array<usfq::md::MboEvent, 2> source{{
      {1, 2, 100, 10, 3, 1, 0, usfq::md::Action::Add, usfq::Side::Bid,
       usfq::md::kLast, 0},
      {3, 4, 101, 11, 2, 2, 0, usfq::md::Action::Add, usfq::Side::Ask,
       usfq::md::kLast, 0},
  }};
  usfq::md::ArrayReplayFeed array_feed(source);
  CapturingSink array_sink;
  const auto array_result = array_feed.run(array_sink);
  check(array_result.ok() && array_result.records == 2, "array replay emits all records");
  check(array_sink.events[1].price == 101, "array replay preserves event bytes");

  if (argc < 2) {
    check(false, "sample CSV path supplied by CTest");
    return usfq::test::finish();
  }
  usfq::md::CsvReplayFeed csv_feed(std::filesystem::path{argv[1]});
  CapturingSink csv_sink;
  const auto csv_result = csv_feed.run(csv_sink);
  check(csv_result.ok(), "CSV replay completes");
  check(csv_result.records == 12 && csv_sink.count == 12, "CSV replay record count");
  check(csv_sink.events[0].action == usfq::md::Action::Clear, "CSV maps action");
  check(csv_sink.events[1].is_snapshot(), "CSV maps flags");
  check(csv_sink.events[2].side == usfq::Side::Ask, "CSV maps side");

  CapturingSink stop_sink;
  stop_sink.stop_after = 3;
  const auto stop_result = csv_feed.run(stop_sink);
  check(stop_result.status == usfq::md::FeedStatus::StoppedBySink,
        "sink can stop replay deterministically");
  check(stop_result.records == 2 && stop_sink.count == 3,
        "stopping record is delivered but not counted as completed");

  return usfq::test::finish();
}
