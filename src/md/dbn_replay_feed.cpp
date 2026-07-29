// SPDX-License-Identifier: MIT
#include "usfq/md/dbn_replay_feed.hpp"

#include <cstdint>
#include <limits>

#include <databento/dbn_store.hpp>
#include <databento/record.hpp>

namespace usfq::md {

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
  if (compact_id == std::numeric_limits<InstrumentId>::max() ||
      !valid_action(action) || (side != 'A' && side != 'B' && side != 'N')) {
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
  output.side = side == 'A' ? Side::Ask : Side::Bid;
  output.flags = source.flags.Raw();
  output.channel_id = source.channel_id;
  return true;
}

FeedRunResult DbnReplayFeed::run(IEventSink& sink) noexcept {
  FeedRunResult result;
  try {
    databento::DbnStore store(path_);
    while (const databento::Record* record = store.NextRecord()) {
      const databento::MboMsg* mbo = record->GetIf<databento::MboMsg>();
      if (mbo == nullptr) continue;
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
    }
  } catch (...) {
    result.status = FeedStatus::ExternalAdapterError;
  }
  return result;
}

}  // namespace usfq::md
