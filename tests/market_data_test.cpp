// SPDX-License-Identifier: MIT
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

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

// Write CSV content to a temp file and replay it through a fresh feed. Used to lock
// in the parser's fail-closed contract against untrusted external input.
usfq::md::FeedRunResult run_csv_content(const std::string& content) {
  const auto path =
      std::filesystem::temp_directory_path() / "usfq_csv_negative_test.csv";
  {
    std::ofstream out(path, std::ios::trunc | std::ios::binary);
    out << content;
  }
  usfq::md::CsvReplayFeed feed(path);
  CapturingSink sink;
  const auto result = feed.run(sink);
  std::error_code ec;
  std::filesystem::remove(path, ec);
  return result;
}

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

  // Fail-closed parser contract on untrusted input.
  using usfq::md::FeedStatus;
  const std::string header =
      "ts_event,ts_recv,instrument,action,side,price,qty,order_id,sequence,flags\n";
  const std::string valid_row = "1,2,0,A,B,100,5,10,1,0\n";

  check(run_csv_content(header + valid_row).ok(),
        "header line plus one valid row parses");
  check(run_csv_content("# comment\n\n" + valid_row).records == 1,
        "blank and comment lines are skipped, not parsed");
  check(run_csv_content("1,2,0,A,B,100,5,10,1\n").status ==
            FeedStatus::MalformedInput,
        "too few fields fail closed");
  check(run_csv_content("1,2,0,A,B,100,5,10,1,0,7\n").status ==
            FeedStatus::MalformedInput,
        "too many fields fail closed");
  check(run_csv_content("1,2,,A,B,100,5,10,1,0\n").status ==
            FeedStatus::MalformedInput,
        "empty field fails closed");
  check(run_csv_content("1,2,0,A,B,100x,5,10,1,0\n").status ==
            FeedStatus::MalformedInput,
        "trailing junk after an integer fails closed");
  check(run_csv_content("1,2,0,Z,B,100,5,10,1,0\n").status ==
            FeedStatus::MalformedInput,
        "invalid action code fails closed");
  check(run_csv_content("1,2,0,A,X,100,5,10,1,0\n").status ==
            FeedStatus::MalformedInput,
        "invalid side code fails closed");
  check(run_csv_content("1,2,0,A,B,100,5,10,1,256\n").status ==
            FeedStatus::MalformedInput,
        "flags above one byte fail closed");
  check(run_csv_content("1,2,0,A,B,999999999999999999999999,5,10,1,0\n").status ==
            FeedStatus::MalformedInput,
        "integer overflow fails closed");
  check(run_csv_content("-1,-2,0,A,B,-100,5,10,1,0\n").ok(),
        "negative timestamps and prices are accepted by the parser");
  check(run_csv_content("1,2,0,N,N,100,5,10,1,32\n").ok(),
        "side None with a snapshot flag is accepted by the parser");
  check(run_csv_content("# lead\n" + header).status == FeedStatus::MalformedInput,
        "header is only recognized on physical line 1");

  return usfq::test::finish();
}
