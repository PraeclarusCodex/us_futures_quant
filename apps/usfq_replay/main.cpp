// SPDX-License-Identifier: MIT
#include <cstdio>
#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <string_view>
#include <vector>

#include "usfq/config/runtime_config.hpp"
#include "usfq/engine/replay_engine.hpp"
#include "usfq/md/csv_replay_feed.hpp"
#include "usfq/research/multiple_testing.hpp"
#include "usfq/research/performance_metrics.hpp"
#ifdef USFQ_WITH_DATABENTO
#include "usfq/md/dbn_replay_feed.hpp"
#endif

namespace {

void usage(const char* executable) {
  std::fprintf(stderr,
               "usage: %s --input <mbo.csv|first.dbn.zst> "
               "[--input second.dbn.zst] --config <paper.conf> [--paper] [--trades]\n",
               executable);
}

}  // namespace

int main(int argc, char** argv) {
  std::array<std::filesystem::path, 2> inputs;
  std::size_t input_count = 0;
  std::filesystem::path config_path;
  bool emit_trades = false;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg{argv[i]};
    if (arg == "--input" && i + 1 < argc) {
      if (input_count == inputs.size()) {
        usage(argv[0]);
        return 64;
      }
      inputs[input_count++] = argv[++i];
    } else if (arg == "--config" && i + 1 < argc) {
      config_path = argv[++i];
    } else if (arg == "--trades") {
      emit_trades = true;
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
  if (input_count == 0 || config_path.empty()) {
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
  // Capacity is sized for real ES MBO validation. Acceptance still requires
  // measured per-capture peaks to remain below 50% of each fixed limit.
  using Engine = usfq::engine::ReplayEngine<65536, 8192, 4096>;
  // Large fixed books live on the heap, allocated once before the feed starts.
  const auto engine =
      std::make_unique<Engine>(config.strategy, config.risk);
  std::unique_ptr<usfq::md::IFeed> feed;
  const auto is_dbn = [](const std::filesystem::path& path) {
    return path.extension() == ".dbn" || path.extension() == ".zst";
  };
  const bool dbn_input = is_dbn(inputs[0]);
  if (input_count == 2 && (!dbn_input || !is_dbn(inputs[1]))) {
    std::fprintf(stderr, "two inputs require two DBN files\n");
    return 64;
  }
  if (dbn_input) {
#ifdef USFQ_WITH_DATABENTO
    const std::array<usfq::md::InstrumentMapping, 2> mappings{{
        {config.source_near_instrument, config.strategy.near_instrument},
        {config.source_far_instrument, config.strategy.far_instrument},
    }};
    if (input_count == 1) {
      feed =
          std::make_unique<usfq::md::DbnReplayFeed>(inputs[0], mappings);
    } else {
      feed =
          std::make_unique<usfq::md::DbnReplayFeed>(inputs, mappings);
    }
#else
    std::fprintf(stderr,
                 "DBN input requires a build with USFQ_WITH_DATABENTO=ON\n");
    return 69;
#endif
  } else {
    feed = std::make_unique<usfq::md::CsvReplayFeed>(inputs[0]);
  }
  const usfq::md::FeedRunResult result = feed->run(*engine);

  std::printf(
      "{\"feed\":\"%.*s\",\"status\":\"%.*s\",\"records\":%llu,\"feed_line\":%llu,"
      "\"merge_receive_timestamp_ties\":%llu,"
      "\"events\":%llu,\"signals\":%llu,\"completed_pairs\":%llu,"
      "\"completed_round_trips\":%llu,"
      "\"risk_rejections\":%llu,\"leg_failures\":%llu,"
      "\"unwind_attempts\":%llu,\"unwind_fills\":%llu,"
      "\"unwind_failures\":%llu,"
      "\"reports\":%zu,\"position_near\":%lld,\"position_far\":%lld,"
      "\"pnl_raw\":%lld,\"commission_raw\":%lld,\"slippage_raw\":%lld,"
      "\"gross_pnl_raw\":%lld,"
      "\"event_latency_ns\":{\"mean\":%llu,\"p99\":%llu,\"max\":%llu},"
      "\"book_state\":{\"near_orders\":%zu,\"near_levels\":%zu,"
      "\"far_orders\":%zu,\"far_levels\":%zu,"
      "\"near_peak_orders\":%zu,\"near_peak_levels\":%zu,"
      "\"far_peak_orders\":%zu,\"far_peak_levels\":%zu},"
      "\"last_book_apply\":\"%s\",\"engine_fault\":\"%s\",\"healthy\":%s}\n",
      static_cast<int>(feed->name().size()), feed->name().data(),
      static_cast<int>(usfq::md::feed_status_name(result.status).size()),
      usfq::md::feed_status_name(result.status).data(),
      static_cast<unsigned long long>(result.records),
      static_cast<unsigned long long>(result.line),
      static_cast<unsigned long long>(result.timestamp_ties),
      static_cast<unsigned long long>(engine->stats().events),
      static_cast<unsigned long long>(engine->stats().signals),
      static_cast<unsigned long long>(engine->stats().completed_pairs),
      static_cast<unsigned long long>(engine->stats().completed_round_trips),
      static_cast<unsigned long long>(engine->stats().risk_rejections),
      static_cast<unsigned long long>(engine->stats().leg_failures),
      static_cast<unsigned long long>(engine->stats().unwind_attempts),
      static_cast<unsigned long long>(engine->stats().unwind_fills),
      static_cast<unsigned long long>(engine->stats().unwind_failures),
      engine->oms().report_count(),
      static_cast<long long>(engine->risk().position(0)),
      static_cast<long long>(engine->risk().position(1)),
      static_cast<long long>(engine->marked_pnl()),
      static_cast<long long>(engine->commission_raw()),
      static_cast<long long>(engine->slippage_raw()),
      static_cast<long long>(engine->marked_pnl() + engine->commission_raw() +
                             engine->slippage_raw()),
      static_cast<unsigned long long>(engine->event_latency().mean_nanos()),
      static_cast<unsigned long long>(engine->event_latency().percentile(0.99)),
      static_cast<unsigned long long>(engine->event_latency().max_nanos()),
      engine->book_at(config.strategy.near_instrument).order_count(),
      engine->book_at(config.strategy.near_instrument).level_count(),
      engine->book_at(config.strategy.far_instrument).order_count(),
      engine->book_at(config.strategy.far_instrument).level_count(),
      engine->book_at(config.strategy.near_instrument).stats().peak_orders,
      engine->book_at(config.strategy.near_instrument).stats().peak_levels,
      engine->book_at(config.strategy.far_instrument).stats().peak_orders,
      engine->book_at(config.strategy.far_instrument).stats().peak_levels,
      usfq::book::apply_result_name(engine->last_apply_result()),
      usfq::engine::engine_fault_name(engine->fault()),
      engine->healthy() ? "true" : "false");

  // Optional per-fill trade blotter (paper/simulated fills only). Printed as a second
  // JSON line so the default summary output and its consumers stay unchanged.
  if (emit_trades) {
    const auto& oms = engine->oms();
    std::printf("{\"trades\":[");
    for (std::size_t i = 0; i < oms.report_count(); ++i) {
      const usfq::exec::ExecutionReport& r = oms.report(i);
      const char* side = r.side == usfq::Side::Bid ? "buy" : "sell";
      const char* state = r.state == usfq::exec::OrderState::Filled ? "filled"
                          : r.state == usfq::exec::OrderState::PartiallyFilledCancelled
                              ? "partial"
                          : r.state == usfq::exec::OrderState::Cancelled ? "cancelled"
                                                                         : "rejected";
      std::printf(
          "%s{\"n\":%zu,\"ts\":%lld,\"instrument\":%u,\"side\":\"%s\","
          "\"price_raw\":%lld,\"qty\":%lld,\"state\":\"%s\"}",
          i == 0 ? "" : ",", i + 1, static_cast<long long>(r.ts),
          static_cast<unsigned>(r.instrument_id), side,
          static_cast<long long>(r.fill_price), static_cast<long long>(r.filled_qty),
          state);
    }
    std::printf("]}\n");

    // Closed-round-trip return series -> backtest metrics (paper, marked equity).
    // Emitted as a third JSON line. These describe the realized paper series, not an
    // edge; any open exposure at the end of replay is excluded from this series.
    namespace pm = usfq::research;
    const std::span<const std::int64_t> equity = engine->equity_curve();
    std::vector<std::int64_t> returns;
    returns.reserve(equity.size());
    std::int64_t previous = 0;
    for (std::int64_t point : equity) {
      returns.push_back(point - previous);
      previous = point;
    }
    std::vector<std::int64_t> sortable(returns.begin(), returns.end());
    const pm::RatioResult sharpe = pm::sharpe_milli(returns);
    const pm::RatioResult sortino = pm::sortino_milli(returns);
    // 95% bootstrap CI on the mean round-trip return (fixed seed = reproducible) and a
    // single-test 5% sign-test verdict on the hit rate. A CI whose lower bound stays
    // above 0 with a significant hit rate would be positive evidence; here it is not.
    std::uint64_t wins = 0;
    std::uint64_t losses = 0;
    for (std::int64_t value : returns) {
      if (value > 0) ++wins;
      else if (value < 0) ++losses;
    }
    const pm::Interval ci = pm::bootstrap_mean_ci(returns, 2000, 0x5f3759dfULL, 250, 9750);
    const bool hit_rate_significant =
        pm::sign_test_family_wise_significant(wins, losses, 1, 50'000);
    std::printf(
        "{\"metrics\":{\"round_trips\":%zu,\"pairs\":%llu,"
        "\"sharpe_milli\":%lld,\"sharpe_valid\":%s,"
        "\"sortino_milli\":%lld,\"sortino_valid\":%s,\"max_drawdown_raw\":%lld,"
        "\"win_rate_bps\":%lld,\"profit_factor_milli\":%lld,"
        "\"cvar_worst_decile_raw\":%lld,"
        "\"mean_return_ci95_lo\":%lld,\"mean_return_ci95_hi\":%lld,"
        "\"hit_rate_significant\":%s}}\n",
        returns.size(),
        static_cast<unsigned long long>(engine->stats().completed_pairs),
        static_cast<long long>(sharpe.milli),
        sharpe.valid ? "true" : "false", static_cast<long long>(sortino.milli),
        sortino.valid ? "true" : "false",
        static_cast<long long>(pm::max_drawdown(returns)),
        static_cast<long long>(pm::win_rate_bps(returns)),
        static_cast<long long>(pm::profit_factor_milli(returns)),
        static_cast<long long>(pm::tail_loss_cvar(sortable, 1000)),
        static_cast<long long>(ci.lo), static_cast<long long>(ci.hi),
        hit_rate_significant ? "true" : "false");
  }

  return result.ok() && engine->healthy() ? 0 : 1;
}
