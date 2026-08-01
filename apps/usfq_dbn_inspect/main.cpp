// SPDX-License-Identifier: MIT
// Offline control-plane inspector for licensed DBN definition and MBO files.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <limits>
#include <map>
#include <string>

#include <databento/dbn_store.hpp>
#include <databento/record.hpp>

namespace {

// Optional raw-record dump budget, set by the `--dump N` control-plane flag. When
// positive, each MBO record is printed verbatim (action/side/price/order_id/qty/
// sequence/timestamps/flags) and the budget decremented. Used to resolve the exact
// within-trade ordering of Cancel vs Trade/Fill events against real licensed data,
// which the FIFO queue-position model depends on. Purely diagnostic; no effect on
// the summary statistics.
std::uint64_t g_dump_remaining = 0;

struct MboStats {
  std::uint64_t records{};
  std::uint64_t snapshot_records{};
  std::uint64_t last_records{};
  std::uint64_t maybe_bad_book_records{};
  std::uint64_t bad_receive_timestamp_records{};
  std::uint64_t backward_sequences{};
  std::uint64_t receive_time_regressions{};
  std::uint64_t event_after_receive{};
  std::uint64_t invalid_actions{};
  std::uint64_t invalid_sides{};
  std::uint64_t first_sequence{};
  std::uint64_t last_sequence{};
  std::uint64_t first_recv{};
  std::uint64_t last_recv{};
  std::uint64_t adds{};
  std::uint64_t cancels{};
  std::uint64_t modifies{};
  std::uint64_t clears{};
  std::uint64_t trades{};
  std::uint64_t fills{};
  std::uint64_t none{};
};

struct OhlcvStats {
  std::uint64_t records{};
  std::uint64_t invalid_records{};
  std::uint64_t timestamp_regressions{};
  std::uint64_t first_ts{};
  std::uint64_t last_ts{};
  std::int64_t first_open{};
  std::int64_t last_close{};
  std::int64_t minimum_low{std::numeric_limits<std::int64_t>::max()};
  std::int64_t maximum_high{std::numeric_limits<std::int64_t>::min()};
  std::uint64_t total_volume{};
};

struct StatStats {
  std::uint64_t records{};
  std::uint64_t new_records{};
  std::uint64_t delete_records{};
  std::uint64_t price_records{};
  std::uint64_t quantity_records{};
  std::uint64_t timestamp_regressions{};
  std::uint64_t first_recv{};
  std::uint64_t last_recv{};
};

void inspect(const std::filesystem::path& path) {
  databento::DbnStore store(path);
  const databento::Metadata& metadata = store.GetMetadata();
  std::printf(
      "file=%s bytes=%llu dbn_version=%u dataset=%s schema=%s "
      "start_ns=%lld end_ns=%lld stype_in=%s stype_out=%s ts_out=%s "
      "requested_symbols=%zu mappings=%zu partial=%zu not_found=%zu\n",
      path.c_str(),
      static_cast<unsigned long long>(std::filesystem::file_size(path)),
      static_cast<unsigned>(metadata.version), metadata.dataset.c_str(),
      metadata.schema.has_value() ? databento::ToString(*metadata.schema)
                                  : "mixed",
      static_cast<long long>(metadata.start.time_since_epoch().count()),
      static_cast<long long>(metadata.end.time_since_epoch().count()),
      metadata.stype_in.has_value() ? databento::ToString(*metadata.stype_in)
                                    : "mixed",
      databento::ToString(metadata.stype_out),
      metadata.ts_out ? "true" : "false",
      metadata.symbols.size(), metadata.mappings.size(),
      metadata.partial.size(), metadata.not_found.size());
  for (const databento::SymbolMapping& mapping : metadata.mappings) {
    for (const databento::MappingInterval& interval : mapping.intervals) {
      std::printf("mapping requested=%s instrument_id=%s\n",
                  mapping.raw_symbol.c_str(), interval.symbol.c_str());
    }
  }
  for (const std::string& symbol : metadata.partial) {
    std::printf("partial_symbol=%s\n", symbol.c_str());
  }
  for (const std::string& symbol : metadata.not_found) {
    std::printf("not_found_symbol=%s\n", symbol.c_str());
  }

  std::map<std::uint32_t, MboStats> mbo_by_instrument;
  std::map<std::uint32_t, OhlcvStats> ohlcv_by_instrument;
  std::map<std::pair<std::uint32_t, databento::StatType>, StatStats>
      stats_by_instrument_and_type;
  std::uint64_t total_records = 0;
  std::uint64_t definition_records = 0;
  while (const databento::Record* record = store.NextRecord()) {
    ++total_records;
    if (const databento::InstrumentDefMsg* definition =
            record->GetIf<databento::InstrumentDefMsg>();
        definition != nullptr) {
      ++definition_records;
      std::printf(
          "definition symbol=%s instrument_id=%u raw_instrument_id=%llu "
          "class=%s tick_raw=%lld multiplier=%d expiration_ns=%llu "
          "activation_ns=%llu high_limit_raw=%lld low_limit_raw=%lld "
          "maturity=%u-%u-%u\n",
          definition->RawSymbol(), definition->hd.instrument_id,
          static_cast<unsigned long long>(definition->raw_instrument_id),
          databento::ToString(definition->instrument_class),
          static_cast<long long>(definition->min_price_increment),
          definition->contract_multiplier,
          static_cast<unsigned long long>(
              definition->expiration.time_since_epoch().count()),
          static_cast<unsigned long long>(
              definition->activation.time_since_epoch().count()),
          static_cast<long long>(definition->high_limit_price),
          static_cast<long long>(definition->low_limit_price),
          static_cast<unsigned>(definition->maturity_year),
          static_cast<unsigned>(definition->maturity_month),
          static_cast<unsigned>(definition->maturity_day));
    }
    if (const databento::OhlcvMsg* ohlcv =
            record->GetIf<databento::OhlcvMsg>();
        ohlcv != nullptr) {
      OhlcvStats& stats = ohlcv_by_instrument[ohlcv->hd.instrument_id];
      const std::int64_t timestamp_count =
          ohlcv->hd.ts_event.time_since_epoch().count();
      const std::uint64_t timestamp =
          timestamp_count < 0 ? 0 : static_cast<std::uint64_t>(timestamp_count);
      if (stats.records == 0) {
        stats.first_ts = timestamp;
        stats.first_open = ohlcv->open;
      } else if (timestamp < stats.last_ts) {
        ++stats.timestamp_regressions;
      }
      ++stats.records;
      stats.last_ts = timestamp;
      stats.last_close = ohlcv->close;
      if (ohlcv->low < stats.minimum_low) stats.minimum_low = ohlcv->low;
      if (ohlcv->high > stats.maximum_high) stats.maximum_high = ohlcv->high;
      if (ohlcv->volume >
          std::numeric_limits<std::uint64_t>::max() - stats.total_volume) {
        ++stats.invalid_records;
      } else {
        stats.total_volume += ohlcv->volume;
      }
      if (timestamp_count < 0 || ohlcv->open == databento::kUndefPrice ||
          ohlcv->high == databento::kUndefPrice ||
          ohlcv->low == databento::kUndefPrice ||
          ohlcv->close == databento::kUndefPrice ||
          ohlcv->high < ohlcv->low || ohlcv->open < ohlcv->low ||
          ohlcv->open > ohlcv->high || ohlcv->close < ohlcv->low ||
          ohlcv->close > ohlcv->high) {
        ++stats.invalid_records;
      }
    }
    if (const databento::StatMsg* stat =
            record->GetIf<databento::StatMsg>();
        stat != nullptr) {
      StatStats& stats =
          stats_by_instrument_and_type[{stat->hd.instrument_id,
                                        stat->stat_type}];
      const std::int64_t receive_count =
          stat->ts_recv.time_since_epoch().count();
      const std::uint64_t receive_timestamp =
          receive_count < 0 ? 0 : static_cast<std::uint64_t>(receive_count);
      if (stats.records == 0) {
        stats.first_recv = receive_timestamp;
      } else if (receive_timestamp < stats.last_recv) {
        ++stats.timestamp_regressions;
      }
      ++stats.records;
      stats.last_recv = receive_timestamp;
      stats.new_records +=
          stat->update_action == databento::StatUpdateAction::New ? 1U : 0U;
      stats.delete_records +=
          stat->update_action == databento::StatUpdateAction::Delete ? 1U : 0U;
      stats.price_records += stat->price != databento::kUndefPrice ? 1U : 0U;
      stats.quantity_records +=
          stat->quantity != databento::kUndefStatQuantity ? 1U : 0U;
    }
    const databento::MboMsg* mbo = record->GetIf<databento::MboMsg>();
    if (mbo == nullptr) continue;
    if (g_dump_remaining > 0) {
      --g_dump_remaining;
      std::printf(
          "raw instrument_id=%u action=%c side=%c price_raw=%lld order_id=%llu "
          "qty=%u sequence=%llu ts_event=%lld ts_recv=%lld flags=0x%02x\n",
          mbo->hd.instrument_id, static_cast<char>(mbo->action),
          static_cast<char>(mbo->side), static_cast<long long>(mbo->price),
          static_cast<unsigned long long>(mbo->order_id),
          static_cast<unsigned>(mbo->size),
          static_cast<unsigned long long>(mbo->sequence),
          static_cast<long long>(mbo->hd.ts_event.time_since_epoch().count()),
          static_cast<long long>(mbo->ts_recv.time_since_epoch().count()),
          static_cast<unsigned>(mbo->flags.Raw()));
    }
    MboStats& stats = mbo_by_instrument[mbo->hd.instrument_id];
    const std::int64_t receive_count =
        mbo->ts_recv.time_since_epoch().count();
    const std::int64_t event_count =
        mbo->hd.ts_event.time_since_epoch().count();
    const std::uint64_t receive_timestamp =
        receive_count < 0 ? 0 : static_cast<std::uint64_t>(receive_count);
    if (stats.records == 0) {
      stats.first_sequence = mbo->sequence;
      stats.first_recv = receive_timestamp;
    } else if (!mbo->flags.IsSnapshot() &&
               mbo->sequence < stats.last_sequence &&
               !(stats.last_sequence == std::numeric_limits<std::uint32_t>::max() &&
                 mbo->sequence == 0)) {
      ++stats.backward_sequences;
    }
    if (stats.records != 0 && receive_timestamp < stats.last_recv) {
      ++stats.receive_time_regressions;
    }
    if (receive_count < 0 || event_count < 0 || event_count > receive_count) {
      ++stats.event_after_receive;
    }
    ++stats.records;
    stats.last_sequence = mbo->sequence;
    stats.last_recv = receive_timestamp;
    stats.snapshot_records += mbo->flags.IsSnapshot() ? 1U : 0U;
    stats.last_records += mbo->flags.IsLast() ? 1U : 0U;
    stats.maybe_bad_book_records += mbo->flags.IsMaybeBadBook() ? 1U : 0U;
    stats.bad_receive_timestamp_records += mbo->flags.IsBadTsRecv() ? 1U : 0U;
    switch (static_cast<char>(mbo->action)) {
      case 'A': ++stats.adds; break;
      case 'C': ++stats.cancels; break;
      case 'M': ++stats.modifies; break;
      case 'R': ++stats.clears; break;
      case 'T': ++stats.trades; break;
      case 'F': ++stats.fills; break;
      case 'N': ++stats.none; break;
      default: ++stats.invalid_actions; break;
    }
    const char side = static_cast<char>(mbo->side);
    if (side != 'A' && side != 'B' && side != 'N') {
      ++stats.invalid_sides;
    }
  }
  std::printf("summary total_records=%llu definition_records=%llu instruments=%zu\n",
              static_cast<unsigned long long>(total_records),
              static_cast<unsigned long long>(definition_records),
              mbo_by_instrument.size());
  for (const auto& [instrument_id, stats] : ohlcv_by_instrument) {
    std::printf(
        "ohlcv instrument_id=%u records=%llu invalid=%llu "
        "timestamp_regression=%llu first_ts=%llu last_ts=%llu "
        "first_open_raw=%lld last_close_raw=%lld min_low_raw=%lld "
        "max_high_raw=%lld total_volume=%llu\n",
        instrument_id, static_cast<unsigned long long>(stats.records),
        static_cast<unsigned long long>(stats.invalid_records),
        static_cast<unsigned long long>(stats.timestamp_regressions),
        static_cast<unsigned long long>(stats.first_ts),
        static_cast<unsigned long long>(stats.last_ts),
        static_cast<long long>(stats.first_open),
        static_cast<long long>(stats.last_close),
        static_cast<long long>(stats.minimum_low),
        static_cast<long long>(stats.maximum_high),
        static_cast<unsigned long long>(stats.total_volume));
  }
  for (const auto& [key, stats] : stats_by_instrument_and_type) {
    std::printf(
        "statistics instrument_id=%u type=%s records=%llu new=%llu "
        "delete=%llu price_present=%llu quantity_present=%llu "
        "timestamp_regression=%llu first_recv=%llu last_recv=%llu\n",
        key.first, databento::ToString(key.second),
        static_cast<unsigned long long>(stats.records),
        static_cast<unsigned long long>(stats.new_records),
        static_cast<unsigned long long>(stats.delete_records),
        static_cast<unsigned long long>(stats.price_records),
        static_cast<unsigned long long>(stats.quantity_records),
        static_cast<unsigned long long>(stats.timestamp_regressions),
        static_cast<unsigned long long>(stats.first_recv),
        static_cast<unsigned long long>(stats.last_recv));
  }
  for (const auto& [instrument_id, stats] : mbo_by_instrument) {
    std::printf(
        "mbo instrument_id=%u records=%llu snapshot=%llu last=%llu "
        "maybe_bad_book=%llu bad_ts_recv=%llu backward_sequence=%llu "
        "recv_regression=%llu event_after_recv=%llu invalid_action=%llu "
        "invalid_side=%llu "
        "first_sequence=%llu last_sequence=%llu first_recv=%llu last_recv=%llu "
        "actions=A:%llu,C:%llu,M:%llu,R:%llu,T:%llu,F:%llu,N:%llu\n",
        instrument_id, static_cast<unsigned long long>(stats.records),
        static_cast<unsigned long long>(stats.snapshot_records),
        static_cast<unsigned long long>(stats.last_records),
        static_cast<unsigned long long>(stats.maybe_bad_book_records),
        static_cast<unsigned long long>(stats.bad_receive_timestamp_records),
        static_cast<unsigned long long>(stats.backward_sequences),
        static_cast<unsigned long long>(stats.receive_time_regressions),
        static_cast<unsigned long long>(stats.event_after_receive),
        static_cast<unsigned long long>(stats.invalid_actions),
        static_cast<unsigned long long>(stats.invalid_sides),
        static_cast<unsigned long long>(stats.first_sequence),
        static_cast<unsigned long long>(stats.last_sequence),
        static_cast<unsigned long long>(stats.first_recv),
        static_cast<unsigned long long>(stats.last_recv),
        static_cast<unsigned long long>(stats.adds),
        static_cast<unsigned long long>(stats.cancels),
        static_cast<unsigned long long>(stats.modifies),
        static_cast<unsigned long long>(stats.clears),
        static_cast<unsigned long long>(stats.trades),
        static_cast<unsigned long long>(stats.fills),
        static_cast<unsigned long long>(stats.none));
  }
}

}  // namespace

int main(int argc, char** argv) {
  int first_file = 1;
  // Optional leading `--dump N`: print the first N MBO records verbatim (diagnostic).
  if (argc >= 3 && std::string{argv[1]} == "--dump") {
    g_dump_remaining = std::strtoull(argv[2], nullptr, 10);
    first_file = 3;
  }
  if (first_file >= argc) {
    std::fprintf(stderr, "usage: %s [--dump N] <file.dbn[.zst]> [...]\n", argv[0]);
    return 64;
  }
  try {
    for (int i = first_file; i < argc; ++i) inspect(std::filesystem::path{argv[i]});
  } catch (const std::exception& error) {
    std::fprintf(stderr, "DBN inspect error: %s\n", error.what());
    return 65;
  }
  return 0;
}
