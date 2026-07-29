// SPDX-License-Identifier: MIT
#include <cstdio>
#include <array>
#include <filesystem>
#include <memory>
#include <string_view>

#include "usfq/config/runtime_config.hpp"
#include "usfq/engine/replay_engine.hpp"
#include "usfq/md/csv_replay_feed.hpp"
#ifdef USFQ_WITH_DATABENTO
#include "usfq/md/dbn_replay_feed.hpp"
#endif

namespace {

void usage(const char* executable) {
  std::fprintf(stderr,
               "usage: %s --input <normalized-mbo.csv> --config <paper.conf> [--paper]\n",
               executable);
}

}  // namespace

int main(int argc, char** argv) {
  std::filesystem::path input;
  std::filesystem::path config_path;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg{argv[i]};
    if (arg == "--input" && i + 1 < argc) {
      input = argv[++i];
    } else if (arg == "--config" && i + 1 < argc) {
      config_path = argv[++i];
    } else if (arg == "--paper") {
      continue;
    } else if (arg == "--live") {
      std::fprintf(stderr,
                   "live trading is locked: build and verify a broker adapter first\n");
      return 64;
    } else {
      usage(argv[0]);
      return 64;
    }
  }
  if (input.empty() || config_path.empty()) {
    usage(argv[0]);
    return 64;
  }

  usfq::config::RuntimeConfig config;
  const auto config_result = usfq::config::load_runtime_config(config_path, config);
  if (!config_result.ok()) {
    std::fprintf(stderr, "config error: %s at line %llu\n",
                 usfq::config::config_status_name(config_result.status),
                 static_cast<unsigned long long>(config_result.line));
    return 78;
  }
  using Engine = usfq::engine::ReplayEngine<8192, 2048, 4096>;
  // Large fixed books live on the heap, allocated once before the feed starts.
  const auto engine =
      std::make_unique<Engine>(config.strategy, config.risk);
  std::unique_ptr<usfq::md::IFeed> feed;
  const bool dbn_input = input.extension() == ".dbn" || input.extension() == ".zst";
  if (dbn_input) {
#ifdef USFQ_WITH_DATABENTO
    const std::array<usfq::md::InstrumentMapping, 2> mappings{{
        {config.source_near_instrument, config.strategy.near_instrument},
        {config.source_far_instrument, config.strategy.far_instrument},
    }};
    feed = std::make_unique<usfq::md::DbnReplayFeed>(input, mappings);
#else
    std::fprintf(stderr,
                 "DBN input requires a build with USFQ_WITH_DATABENTO=ON\n");
    return 69;
#endif
  } else {
    feed = std::make_unique<usfq::md::CsvReplayFeed>(input);
  }
  const usfq::md::FeedRunResult result = feed->run(*engine);

  std::printf(
      "{\"feed\":\"%.*s\",\"status\":\"%.*s\",\"records\":%llu,\"feed_line\":%llu,"
      "\"events\":%llu,\"signals\":%llu,\"completed_pairs\":%llu,"
      "\"risk_rejections\":%llu,\"leg_failures\":%llu,"
      "\"unwind_attempts\":%llu,\"unwind_fills\":%llu,"
      "\"unwind_failures\":%llu,"
      "\"reports\":%zu,\"position_near\":%lld,\"position_far\":%lld,"
      "\"pnl_raw\":%lld,\"event_latency_ns\":{\"mean\":%llu,\"p99\":%llu,\"max\":%llu},"
      "\"engine_fault\":\"%s\",\"healthy\":%s}\n",
      static_cast<int>(feed->name().size()), feed->name().data(),
      static_cast<int>(usfq::md::feed_status_name(result.status).size()),
      usfq::md::feed_status_name(result.status).data(),
      static_cast<unsigned long long>(result.records),
      static_cast<unsigned long long>(result.line),
      static_cast<unsigned long long>(engine->stats().events),
      static_cast<unsigned long long>(engine->stats().signals),
      static_cast<unsigned long long>(engine->stats().completed_pairs),
      static_cast<unsigned long long>(engine->stats().risk_rejections),
      static_cast<unsigned long long>(engine->stats().leg_failures),
      static_cast<unsigned long long>(engine->stats().unwind_attempts),
      static_cast<unsigned long long>(engine->stats().unwind_fills),
      static_cast<unsigned long long>(engine->stats().unwind_failures),
      engine->oms().report_count(),
      static_cast<long long>(engine->risk().position(0)),
      static_cast<long long>(engine->risk().position(1)),
      static_cast<long long>(engine->marked_pnl()),
      static_cast<unsigned long long>(engine->event_latency().mean_nanos()),
      static_cast<unsigned long long>(engine->event_latency().percentile(0.99)),
      static_cast<unsigned long long>(engine->event_latency().max_nanos()),
      usfq::engine::engine_fault_name(engine->fault()),
      engine->healthy() ? "true" : "false");

  return result.ok() && engine->healthy() ? 0 : 1;
}
