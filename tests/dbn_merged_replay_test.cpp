// SPDX-License-Identifier: MIT
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>

#include <databento/constants.hpp>
#include <databento/dbn.hpp>
#include <databento/dbn_encoder.hpp>
#include <databento/file_stream.hpp>
#include <databento/record.hpp>

#include "test_support.hpp"
#include "usfq/md/dbn_replay_feed.hpp"

namespace {

class TempDbn {
 public:
  explicit TempDbn(std::string_view suffix) {
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() /
            ("usfq-merged-" + std::to_string(nonce) + "-" +
             std::string{suffix} + ".dbn");
  }
  ~TempDbn() {
    std::error_code ignored;
    std::filesystem::remove(path_, ignored);
  }

  TempDbn(const TempDbn&) = delete;
  TempDbn& operator=(const TempDbn&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const noexcept {
    return path_;
  }

 private:
  std::filesystem::path path_;
};

databento::MboMsg make_mbo(std::uint32_t instrument_id,
                           std::uint64_t order_id,
                           std::int64_t event_ns,
                           std::int64_t receive_ns,
                           std::uint32_t sequence) {
  databento::MboMsg result{};
  result.hd = databento::RecordHeader{
      sizeof(databento::MboMsg) /
          databento::RecordHeader::kLengthMultiplier,
      databento::RType::Mbo,
      static_cast<std::uint16_t>(databento::Publisher::GlbxMdp3Glbx),
      instrument_id,
      databento::UnixNanos{databento::UnixNanos::duration{event_ns}}};
  result.order_id = order_id;
  result.price = 5'000'000'000'000LL;
  result.size = 1;
  result.action = databento::Action::Add;
  result.side = databento::Side::Bid;
  result.ts_recv =
      databento::UnixNanos{databento::UnixNanos::duration{receive_ns}};
  result.sequence = sequence;
  return result;
}

void write_dbn(const std::filesystem::path& path,
               const std::array<databento::MboMsg, 2>& records) {
  databento::OutFileStream output{path};
  const databento::Metadata metadata{
      databento::kDbnVersion,
      databento::dataset::kGlbxMdp3,
      databento::Schema::Mbo,
      {},
      {},
      0,
      databento::SType::InstrumentId,
      databento::SType::InstrumentId,
      false,
      databento::kSymbolCstrLen,
      {},
      {},
      {},
      {}};
  databento::DbnEncoder encoder{metadata, &output};
  for (const databento::MboMsg& record : records) {
    encoder.EncodeRecord(record);
  }
}

class CollectingSink final : public usfq::md::IEventSink {
 public:
  [[nodiscard]] bool on_event(
      const usfq::md::MboEvent& event) noexcept override {
    events[count++] = event;
    return true;
  }

  std::array<usfq::md::MboEvent, 4> events{};
  std::size_t count{};
};

}  // namespace

int main() {
  using usfq::test::check;
  std::printf("Merged DBN replay tests\n");

  TempDbn first{"first"};
  TempDbn second{"second"};
  write_dbn(first.path(),
            {make_mbo(101, 1, 90, 100, 1),
             make_mbo(101, 2, 295, 300, 3)});
  write_dbn(second.path(),
            {make_mbo(202, 3, 190, 200, 2),
             make_mbo(202, 4, 290, 300, 3)});

  const std::array<std::filesystem::path, 2> paths{
      first.path(), second.path()};
  const std::array<usfq::md::InstrumentMapping, 2> mappings{{
      {101, 0},
      {202, 1},
  }};
  usfq::md::DbnReplayFeed feed{paths, mappings};
  CollectingSink sink;
  const usfq::md::FeedRunResult result = feed.run(sink);

  check(result.ok() && result.records == 4 && sink.count == 4,
        "both split-symbol files are fully consumed");
  check(result.timestamp_ties == 1,
        "cross-file receive timestamp ties are counted");
  check(sink.events[0].order_id == 1 && sink.events[1].order_id == 3,
        "records merge by receive timestamp");
  check(sink.events[2].order_id == 4 && sink.events[3].order_id == 2,
        "receive timestamp ties use exchange timestamp");
  check(sink.events[0].instrument_id == 0 &&
            sink.events[1].instrument_id == 1,
        "source instrument IDs map to compact IDs");
  check(feed.name() == "databento-dbn-mbo-merged",
        "merged feed identifies itself");
  return usfq::test::finish();
}
