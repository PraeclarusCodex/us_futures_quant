// SPDX-License-Identifier: MIT
#include "usfq/md/dbn_replay_feed.hpp"

#include <array>
#include <cstdint>
#include <limits>
#include <memory>

#include <databento/constants.hpp>
#include <databento/dbn_store.hpp>
#include <databento/record.hpp>

namespace usfq::md {
namespace {

[[nodiscard]] const databento::MboMsg* next_mbo(
    databento::DbnStore& store) {
  while (const databento::Record* record = store.NextRecord()) {
    if (const databento::MboMsg* mbo =
            record->GetIf<databento::MboMsg>();
        mbo != nullptr) {
      return mbo;
    }
  }
  return nullptr;
}

[[nodiscard]] bool before(const databento::MboMsg& lhs,
                          const databento::MboMsg& rhs) noexcept {
  if (lhs.ts_recv != rhs.ts_recv) return lhs.ts_recv < rhs.ts_recv;
  if (lhs.hd.ts_event != rhs.hd.ts_event) {
    return lhs.hd.ts_event < rhs.hd.ts_event;
  }
  if (lhs.sequence != rhs.sequence) return lhs.sequence < rhs.sequence;
  return lhs.hd.instrument_id < rhs.hd.instrument_id;
}

}  // namespace

bool map_databento_mbo(const databento::MboMsg& source,
                       const std::array<InstrumentMapping, 2>& mappings,
                       MboEvent& output) noexcept {
  const std::uint64_t ts_event = source.hd.ts_event.time_since_epoch().count();
  const std::uint64_t ts_recv = source.ts_recv.time_since_epoch().count();
  if (ts_event >
          static_cast<std::uint64_t>(std::numeric_limits<Nanos>::max()) ||
      ts_recv >
          static_cast<std::uint64_t>(std::numeric_limits<Nanos>::max())) {
    return false;
  }
  InstrumentId compact_id = std::numeric_limits<InstrumentId>::max();
  for (const InstrumentMapping& mapping : mappings) {
    if (mapping.source_id == source.hd.instrument_id) {
      compact_id = mapping.compact_id;
      break;
    }
  }
  const char action = static_cast<char>(source.action);
  const char side = static_cast<char>(source.side);
  const bool book_side_required =
      action == 'A' || action == 'C' || action == 'M';
  // Add/Modify place the order at source.price; a DBN undefined price (INT64_MAX)
  // there would corrupt the book, and the book only special-cases INT64_MIN. Reject
  // it here so a malformed record fails closed instead of poisoning the BBO.
  const bool price_required = action == 'A' || action == 'M';
  if (compact_id == std::numeric_limits<InstrumentId>::max() ||
      !valid_action(action) || (side != 'A' && side != 'B' && side != 'N') ||
      (book_side_required && side == 'N') ||
      (price_required && source.price == databento::kUndefPrice)) {
    return false;
  }

  output.ts_event = static_cast<Nanos>(ts_event);
  output.ts_recv = static_cast<Nanos>(ts_recv);
  output.price = source.price;
  output.order_id = source.order_id;
  output.qty = source.size;
  output.sequence = source.sequence;
  output.instrument_id = compact_id;
  output.action = static_cast<Action>(action);
  output.side =
      side == 'A' ? Side::Ask : (side == 'B' ? Side::Bid : Side::None);
  output.flags = source.flags.Raw();
  output.channel_id = source.channel_id;
  return true;
}

FeedRunResult DbnReplayFeed::run(IEventSink& sink) noexcept {
  FeedRunResult result;
  try {
    std::array<std::unique_ptr<databento::DbnStore>, 2> stores;
    std::array<const databento::MboMsg*, 2> pending{};
    for (std::size_t i = 0; i < path_count_; ++i) {
      stores[i] = std::make_unique<databento::DbnStore>(paths_[i]);
      pending[i] = next_mbo(*stores[i]);
    }
    while (pending[0] != nullptr ||
           (path_count_ == 2 && pending[1] != nullptr)) {
      if (path_count_ == 2 && pending[0] != nullptr &&
          pending[1] != nullptr &&
          pending[0]->ts_recv == pending[1]->ts_recv) {
        ++result.timestamp_ties;
      }
      std::size_t selected = 0;
      if (pending[0] == nullptr ||
          (path_count_ == 2 && pending[1] != nullptr &&
           before(*pending[1], *pending[0]))) {
        selected = 1;
      }
      const databento::MboMsg* mbo = pending[selected];
      MboEvent normalized;
      if (!map_databento_mbo(*mbo, mappings_, normalized)) {
        result.status = FeedStatus::MalformedInput;
        return result;
      }
      if (!sink.on_event(normalized)) {
        result.status = FeedStatus::StoppedBySink;
        return result;
      }
      ++result.records;
      pending[selected] = next_mbo(*stores[selected]);
    }
  } catch (...) {
    result.status = FeedStatus::ExternalAdapterError;
  }
  return result;
}

}  // namespace usfq::md
