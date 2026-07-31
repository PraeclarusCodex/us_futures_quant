// SPDX-License-Identifier: MIT
// Offline OHLCV context report. It emits research candidates, never orders.
#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <limits>
#include <optional>

#include <databento/dbn_store.hpp>
#include <databento/record.hpp>

#include "usfq/research/forward_diagnostic.hpp"
#include "usfq/research/session_clock.hpp"
#include "usfq/research/technical_context.hpp"
#include "usfq/research/walk_forward.hpp"

namespace {

constexpr usfq::Price kEsTickRaw = 250'000'000;

struct CandidateCounts {
  std::uint64_t ready_bars{};
  std::uint64_t bullish_regime{};
  std::uint64_t trend_pullback{};
  std::uint64_t breakout{};
  std::uint64_t support_reversal{};
};

using CandidateFlags = usfq::research::CandidateFlags;
using CandidateKind = usfq::research::CandidateKind;
using ForwardStats = usfq::research::ForwardStats;
using ForwardAnalyzer = usfq::research::PurgedForwardAnalyzer<>;
using WalkForwardEvaluator =
    usfq::research::PurgedWalkForwardEvaluator<8>;

constexpr std::uint64_t kWalkForwardWarmupBars = 200;
constexpr std::uint64_t kWalkForwardEmbargoBars = 20;
constexpr std::uint16_t kWalkForwardTrainFractionBps = 6'500;
constexpr usfq::Price kProvisionalCostRaw = 1'000'000'000;
// Bind the family-wise sign test into selection: a fold must beat both the cost
// gate and a 5% multiple-testing-corrected significance bar, or it stays unselected.
constexpr bool kRequireSignificance = true;

struct SessionCounts {
  std::uint64_t rth{};
  std::uint64_t eth{};
  std::uint64_t closed{};
};

struct WalkForwardBundle {
  WalkForwardEvaluator all;
  WalkForwardEvaluator rth;
  WalkForwardEvaluator eth;
  bool minute{};
  bool healthy{};
};

[[nodiscard]] constexpr std::optional<usfq::Nanos> bar_duration(
    databento::Schema schema) noexcept {
  using databento::Schema;
  switch (schema) {
    case Schema::Ohlcv1M: return 60LL * 1'000'000'000LL;
    case Schema::Ohlcv1D: return 86'400LL * 1'000'000'000LL;
    default: return std::nullopt;
  }
}

[[nodiscard]] constexpr bool within_pullback_band(
    const usfq::research::TechnicalSnapshot& technical) noexcept {
  if (technical.atr14 <= 0) return false;
  const __int128 upper =
      static_cast<__int128>(technical.ema20_hoffman) +
      static_cast<__int128>(technical.atr14) * 7'500 / 10'000;
  const __int128 lower =
      static_cast<__int128>(technical.ema20_hoffman) -
      static_cast<__int128>(technical.atr14) * 2'500 / 10'000;
  return technical.close >= lower && technical.close <= upper;
}

[[nodiscard]] constexpr bool support_near(
    const usfq::research::TechnicalSnapshot& technical) noexcept {
  if (technical.prior_support == usfq::kNullPrice ||
      technical.close < technical.prior_support) {
    return false;
  }
  return static_cast<__int128>(technical.close) -
             technical.prior_support <=
         static_cast<__int128>(8) * kEsTickRaw;
}

[[nodiscard]] CandidateFlags evaluate_candidates(
    const usfq::research::TechnicalSnapshot& technical) noexcept {
  CandidateFlags flags;
  if (!technical.ready) return flags;
  const bool bullish_regime =
      technical.close > technical.sma200 &&
      technical.sma21 > technical.sma50 &&
      technical.hoffman_slope_atr_bps >= 500;

  flags.trend_pullback =
      bullish_regime && technical.rsi14_bps >= 4'800 &&
      technical.rsi14_bps <= 6'800 &&
      (technical.macd_histogram >= 0 ||
       technical.macd_histogram_change > 0) &&
      within_pullback_band(technical);

  flags.breakout =
      bullish_regime &&
      technical.prior_resistance != usfq::kNullPrice &&
      static_cast<__int128>(technical.close) >=
          static_cast<__int128>(technical.prior_resistance) + kEsTickRaw &&
      technical.volume_ratio_bps >= 12'000 &&
      technical.rsi14_bps >= 5'200 &&
      technical.rsi14_bps <= 7'500 &&
      technical.macd_histogram > 0;

  flags.support_reversal =
      technical.close > technical.sma200 &&
      technical.ema20_hoffman > technical.sma50 &&
      support_near(technical) &&
      technical.rsi14_bps >= 3'500 &&
      technical.rsi14_bps <= 5'500 &&
      technical.macd_histogram_change > 0;
  return flags;
}

void update_candidates(const usfq::research::TechnicalSnapshot& technical,
                       CandidateFlags flags,
                       CandidateCounts& counts) noexcept {
  if (!technical.ready) return;
  ++counts.ready_bars;
  const bool bullish_regime =
      technical.close > technical.sma200 &&
      technical.sma21 > technical.sma50 &&
      technical.hoffman_slope_atr_bps >= 500;
  counts.bullish_regime += bullish_regime ? 1U : 0U;
  counts.trend_pullback += flags.trend_pullback ? 1U : 0U;
  counts.breakout += flags.breakout ? 1U : 0U;
  counts.support_reversal += flags.support_reversal ? 1U : 0U;
}

[[nodiscard]] constexpr std::uint8_t context_confirmations(
    const usfq::research::TechnicalSnapshot& technical) noexcept {
  std::uint8_t count = 0;
  count += technical.close > technical.sma200 ? 1U : 0U;
  count += technical.sma21 > technical.sma50 ? 1U : 0U;
  count += technical.sma21 > technical.sma50 &&
                   technical.sma50 > technical.sma100 &&
                   technical.sma100 > technical.sma200
               ? 1U
               : 0U;
  count += technical.close >= technical.ema20_hoffman ? 1U : 0U;
  count += technical.hoffman_slope_atr_bps >= 500 ? 1U : 0U;
  return count;
}

[[nodiscard]] constexpr usfq::Price protective_stop(
    const usfq::research::TechnicalSnapshot& technical) noexcept {
  if (technical.atr14 <= 0) return usfq::kNullPrice;
  __int128 result =
      static_cast<__int128>(technical.close) -
      static_cast<__int128>(technical.atr14) * 15'000 / 10'000;
  if (technical.prior_support != usfq::kNullPrice &&
      technical.prior_support <= technical.close) {
    const __int128 support_stop =
        static_cast<__int128>(technical.prior_support) -
        static_cast<__int128>(2) * kEsTickRaw;
    if (support_stop > result) result = support_stop;
  }
  if (result < std::numeric_limits<usfq::Price>::min() ||
      result > std::numeric_limits<usfq::Price>::max()) {
    return usfq::kNullPrice;
  }
  return static_cast<usfq::Price>(result);
}

[[nodiscard]] double display(usfq::Price price) noexcept {
  if (price == usfq::kNullPrice) return 0.0;
  return static_cast<double>(price) / 1'000'000'000.0;
}

[[nodiscard]] constexpr const char* candidate_kind_name(
    CandidateKind kind) noexcept {
  switch (kind) {
    case CandidateKind::TrendPullback: return "trend_pullback";
    case CandidateKind::Breakout: return "breakout";
    case CandidateKind::SupportReversal: return "support_reversal";
  }
  return "unknown";
}

void print_stats_object(const ForwardStats& stats) {
  if (stats.observations == 0) {
    std::printf(
        "{\"observations\":0,\"positive_rate_pct\":null,"
        "\"average_points_gross\":null,"
        "\"average_points_after_provisional_1pt_cost\":null,"
        "\"excluded_roll\":%llu,\"excluded_fold_boundary\":%llu,"
        "\"excluded_session_gap\":%llu,"
        "\"suppressed_overlap\":%llu}",
        static_cast<unsigned long long>(stats.excluded_roll),
        static_cast<unsigned long long>(stats.excluded_fold_boundary),
        static_cast<unsigned long long>(stats.excluded_session_gap),
        static_cast<unsigned long long>(stats.suppressed_overlap));
    return;
  }
  const double average_points =
      static_cast<double>(stats.sum_return_raw) /
      static_cast<double>(stats.observations) /
      1'000'000'000.0;
  const double positive_rate =
      static_cast<double>(stats.positive) * 100.0 /
      static_cast<double>(stats.observations);
  std::printf(
      "{\"observations\":%llu,\"positive_rate_pct\":%.4f,"
      "\"average_points_gross\":%.9f,"
      "\"average_points_after_provisional_1pt_cost\":%.9f,"
      "\"excluded_roll\":%llu,\"excluded_fold_boundary\":%llu,"
      "\"excluded_session_gap\":%llu,\"suppressed_overlap\":%llu}",
      static_cast<unsigned long long>(stats.observations),
      positive_rate, average_points, average_points - 1.0,
      static_cast<unsigned long long>(stats.excluded_roll),
      static_cast<unsigned long long>(stats.excluded_fold_boundary),
      static_cast<unsigned long long>(stats.excluded_session_gap),
      static_cast<unsigned long long>(stats.suppressed_overlap));
}

void print_forward_kind(const char* name, CandidateKind kind,
                        const ForwardAnalyzer& analyzer,
                        std::uint64_t minimum_observations) {
  std::printf("\"%s\":[", name);
  constexpr std::array<unsigned, 3> kHorizons{1, 5, 20};
  for (std::size_t index = 0; index < kHorizons.size(); ++index) {
    const ForwardStats& stats = analyzer.stats(kind, index);
    if (stats.observations == 0) {
      std::printf(
          "%s{\"horizon_bars\":%u,\"observations\":0,"
          "\"positive_rate_pct\":null,\"average_points_gross\":null,"
          "\"average_bps_gross\":null,"
          "\"average_points_after_provisional_1pt_cost\":null,"
          "\"minimum_observations_met\":false,"
          "\"cost_stress_positive\":false,"
          "\"research_gate_passed\":false,"
          "\"positive\":0,\"negative\":0,\"flat\":0,"
          "\"excluded_roll\":%llu,"
          "\"excluded_fold_boundary\":%llu,"
          "\"excluded_session_gap\":%llu,"
          "\"suppressed_overlap\":%llu,"
          "\"incomplete_tail\":%llu}",
          index == 0 ? "" : ",", kHorizons[index],
          static_cast<unsigned long long>(stats.excluded_roll),
          static_cast<unsigned long long>(
              stats.excluded_fold_boundary),
          static_cast<unsigned long long>(
              stats.excluded_session_gap),
          static_cast<unsigned long long>(stats.suppressed_overlap),
          static_cast<unsigned long long>(
              analyzer.incomplete_tail(kind, index)));
      continue;
    }
    const double average_points =
        static_cast<double>(stats.sum_return_raw) /
        static_cast<double>(stats.observations) /
        1'000'000'000.0;
    const double average_bps =
        static_cast<double>(stats.sum_return_bps) /
        static_cast<double>(stats.observations);
    const double positive_rate =
        static_cast<double>(stats.positive) * 100.0 /
        static_cast<double>(stats.observations);
    const bool minimum_observations_met =
        stats.observations >= minimum_observations;
    const bool cost_stress_positive = average_points - 1.0 > 0.0;
    std::printf(
        "%s{\"horizon_bars\":%u,\"observations\":%llu,"
        "\"positive_rate_pct\":%.4f,\"average_points_gross\":%.9f,"
        "\"average_bps_gross\":%.4f,"
        "\"average_points_after_provisional_1pt_cost\":%.9f,"
        "\"minimum_observations_met\":%s,"
        "\"cost_stress_positive\":%s,"
        "\"research_gate_passed\":%s,"
        "\"positive\":%llu,\"negative\":%llu,\"flat\":%llu,"
        "\"excluded_roll\":%llu,"
        "\"excluded_fold_boundary\":%llu,"
        "\"excluded_session_gap\":%llu,"
        "\"suppressed_overlap\":%llu,"
        "\"incomplete_tail\":%llu}",
        index == 0 ? "" : ",", kHorizons[index],
        static_cast<unsigned long long>(stats.observations),
        positive_rate, average_points, average_bps,
        average_points - 1.0,
        minimum_observations_met ? "true" : "false",
        cost_stress_positive ? "true" : "false",
        minimum_observations_met && cost_stress_positive ? "true" : "false",
        static_cast<unsigned long long>(stats.positive),
        static_cast<unsigned long long>(stats.negative),
        static_cast<unsigned long long>(stats.flat),
        static_cast<unsigned long long>(stats.excluded_roll),
        static_cast<unsigned long long>(
            stats.excluded_fold_boundary),
        static_cast<unsigned long long>(
            stats.excluded_session_gap),
        static_cast<unsigned long long>(stats.suppressed_overlap),
        static_cast<unsigned long long>(
            analyzer.incomplete_tail(kind, index)));
  }
  std::printf("]");
}

void print_walk_forward(const WalkForwardEvaluator& evaluator) {
  constexpr std::array<unsigned, 3> kHorizons{1, 5, 20};
  const auto& plan = evaluator.plan();
  std::printf(
      "{\"bars\":%llu,\"fold_count\":%u,\"warmup_bars\":%llu,"
      "\"train_fraction_bps\":%u,\"embargo_bars\":%llu,"
      "\"selection_rule\":\"max_positive_training_average_after_cost\","
      "\"selected_folds\":%llu,\"folds\":[",
      static_cast<unsigned long long>(plan.total_bars()),
      static_cast<unsigned>(plan.fold_count()),
      static_cast<unsigned long long>(plan.warmup_bars()),
      static_cast<unsigned>(kWalkForwardTrainFractionBps),
      static_cast<unsigned long long>(kWalkForwardEmbargoBars),
      static_cast<unsigned long long>(evaluator.selected_folds()));
  for (std::uint8_t fold = 0; fold < plan.fold_count(); ++fold) {
    const auto& result = evaluator.fold_result(fold);
    std::printf(
        "%s{\"fold\":%u,\"train_begin\":%llu,\"train_end\":%llu,"
        "\"test_begin\":%llu,\"test_end\":%llu,\"selected\":%s",
        fold == 0 ? "" : ",", static_cast<unsigned>(fold),
        static_cast<unsigned long long>(result.range.train_begin),
        static_cast<unsigned long long>(result.range.train_end),
        static_cast<unsigned long long>(result.range.embargo_end),
        static_cast<unsigned long long>(result.range.test_end),
        result.selected ? "true" : "false");
    if (result.selected) {
      std::printf(",\"setup\":\"%s\",\"horizon_bars\":%u,\"training\":",
                  candidate_kind_name(result.selected_kind),
                  kHorizons[result.selected_horizon]);
      print_stats_object(result.training);
      std::printf(",\"untouched_test\":");
      print_stats_object(result.test);
    }
    std::printf("}");
  }
  std::printf("],\"selected_untouched_oos\":");
  print_stats_object(evaluator.selected_oos_stats());
  std::printf(",\"fixed_specification_oos_diagnostic\":{");
  for (std::size_t kind_index = 0; kind_index < 3; ++kind_index) {
    const CandidateKind kind =
        static_cast<CandidateKind>(kind_index);
    std::printf("%s\"%s\":[", kind_index == 0 ? "" : ",",
                candidate_kind_name(kind));
    for (std::size_t horizon = 0; horizon < 3; ++horizon) {
      std::printf("%s{\"horizon_bars\":%u,\"stats\":",
                  horizon == 0 ? "" : ",", kHorizons[horizon]);
      print_stats_object(
          evaluator.diagnostic_oos_stats(kind, horizon));
      std::printf("}");
    }
    std::printf("]");
  }
  std::printf("}}");
}

struct SessionReplayState {
  usfq::research::TechnicalContext context;
  usfq::Nanos previous_end{};
  std::uint32_t previous_instrument{};
  std::uint64_t index{};
  bool has_previous{};
};

[[nodiscard]] bool process_session_bar(
    SessionReplayState& state, WalkForwardEvaluator& evaluator,
    std::uint32_t instrument_id,
    const usfq::research::Bar& bar,
    bool reset_context_on_discontinuity) noexcept {
  if (reset_context_on_discontinuity && state.has_previous &&
      (bar.start_ts != state.previous_end ||
       instrument_id != state.previous_instrument)) {
    state.context.reset();
  }
  evaluator.on_bar(state.index, instrument_id, bar);
  if (!state.context.update(bar)) return false;
  evaluator.add(state.index,
                evaluate_candidates(state.context.snapshot()),
                instrument_id);
  state.previous_end = bar.end_ts;
  state.previous_instrument = instrument_id;
  state.has_previous = true;
  ++state.index;
  return true;
}

[[nodiscard]] bool run_walk_forward(
    int argc, char** argv, databento::Schema schema,
    std::uint64_t total_records, SessionCounts expected_sessions,
    WalkForwardBundle& bundle) {
  const bool minute = schema == databento::Schema::Ohlcv1M;
  const std::uint64_t minimum_observations = minute ? 1'000U : 100U;
  const std::uint8_t fold_count = minute ? 5U : 3U;
  bundle.minute = minute;
  if (minute) {
    if (!bundle.rth.configure(
            expected_sessions.rth, kWalkForwardWarmupBars,
            fold_count, kWalkForwardTrainFractionBps,
            kWalkForwardEmbargoBars, minimum_observations,
            kProvisionalCostRaw, true, kRequireSignificance) ||
        !bundle.eth.configure(
            expected_sessions.eth, kWalkForwardWarmupBars,
            fold_count, kWalkForwardTrainFractionBps,
            kWalkForwardEmbargoBars, minimum_observations,
            kProvisionalCostRaw, true, kRequireSignificance)) {
      return false;
    }
  } else if (!bundle.all.configure(
                 total_records, kWalkForwardWarmupBars,
                 fold_count, kWalkForwardTrainFractionBps,
                 kWalkForwardEmbargoBars, minimum_observations,
                 kProvisionalCostRaw, false, kRequireSignificance)) {
    return false;
  }

  SessionReplayState all_state;
  SessionReplayState rth_state;
  SessionReplayState eth_state;
  usfq::Nanos last_timestamp = 0;
  bool has_timestamp = false;

  for (int index = 1; index < argc; ++index) {
    databento::DbnStore store(std::filesystem::path{argv[index]});
    const databento::Metadata& metadata = store.GetMetadata();
    if (!metadata.schema.has_value() || *metadata.schema != schema) {
      return false;
    }
    const std::optional<usfq::Nanos> duration =
        bar_duration(schema);
    if (!duration.has_value()) return false;
    while (const databento::Record* record = store.NextRecord()) {
      const databento::OhlcvMsg* ohlcv =
          record->GetIf<databento::OhlcvMsg>();
      if (ohlcv == nullptr) return false;
      const usfq::Nanos timestamp =
          ohlcv->hd.ts_event.time_since_epoch().count();
      if (timestamp < 0 ||
          (has_timestamp && timestamp <= last_timestamp) ||
          timestamp >
              std::numeric_limits<usfq::Nanos>::max() - *duration ||
          ohlcv->volume >
              static_cast<std::uint64_t>(
                  std::numeric_limits<usfq::Qty>::max())) {
        return false;
      }
      has_timestamp = true;
      last_timestamp = timestamp;
      const usfq::research::Bar bar{
          .start_ts = timestamp,
          .end_ts = timestamp + *duration,
          .open = ohlcv->open,
          .high = ohlcv->high,
          .low = ohlcv->low,
          .close = ohlcv->close,
          .volume = static_cast<usfq::Qty>(ohlcv->volume),
      };
      if (!minute) {
        if (!process_session_bar(
                all_state, bundle.all,
                ohlcv->hd.instrument_id, bar, false)) {
          return false;
        }
        continue;
      }
      const usfq::research::SessionStamp session =
          usfq::research::classify_cme_equity_session(timestamp);
      if (session.bucket == usfq::research::SessionBucket::Rth) {
        if (!process_session_bar(
                rth_state, bundle.rth,
                ohlcv->hd.instrument_id, bar, true)) {
          return false;
        }
      } else if (session.bucket ==
                 usfq::research::SessionBucket::Eth) {
        if (!process_session_bar(
                eth_state, bundle.eth,
                ohlcv->hd.instrument_id, bar, true)) {
          return false;
        }
      }
    }
  }
  if (minute) {
    bundle.rth.finish();
    bundle.eth.finish();
    bundle.healthy =
        rth_state.index == expected_sessions.rth &&
        eth_state.index == expected_sessions.eth &&
        bundle.rth.healthy() && bundle.eth.healthy();
  } else {
    bundle.all.finish();
    bundle.healthy = all_state.index == total_records &&
                     bundle.all.healthy();
  }
  return bundle.healthy;
}

void usage(const char* executable) {
  std::fprintf(
      stderr,
      "usage: %s <chronological ohlcv-1d or ohlcv-1m DBN files...>\n",
      executable);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    usage(argv[0]);
    return 64;
  }

  try {
    usfq::research::TechnicalContext context;
    CandidateCounts candidates;
    ForwardAnalyzer forward;
    std::optional<databento::Schema> expected_schema;
    usfq::Nanos duration = 0;
    usfq::Nanos last_timestamp = 0;
    std::uint32_t last_instrument = 0;
    std::uint64_t records = 0;
    std::uint64_t invalid = 0;
    std::uint64_t instrument_transitions = 0;
    SessionCounts session_counts;
    bool has_timestamp = false;
    bool has_instrument = false;

    for (int index = 1; index < argc; ++index) {
      const std::filesystem::path path{argv[index]};
      databento::DbnStore store(path);
      const databento::Metadata& metadata = store.GetMetadata();
      if (!metadata.schema.has_value()) {
        std::fprintf(stderr, "mixed-schema DBN is not accepted: %s\n",
                     path.c_str());
        return 65;
      }
      const std::optional<usfq::Nanos> file_duration =
          bar_duration(*metadata.schema);
      if (!file_duration.has_value()) {
        std::fprintf(stderr, "DBN is not ohlcv-1d/ohlcv-1m: %s\n",
                     path.c_str());
        return 65;
      }
      if (expected_schema.has_value() &&
          *expected_schema != *metadata.schema) {
        std::fprintf(stderr, "mixed OHLCV timeframes are not accepted\n");
        return 65;
      }
      expected_schema = *metadata.schema;
      duration = *file_duration;

      while (const databento::Record* record = store.NextRecord()) {
        const databento::OhlcvMsg* ohlcv =
            record->GetIf<databento::OhlcvMsg>();
        if (ohlcv == nullptr) {
          std::fprintf(stderr, "non-OHLCV record in fixed-schema DBN\n");
          return 65;
        }
        const usfq::Nanos timestamp =
            ohlcv->hd.ts_event.time_since_epoch().count();
        if (timestamp < 0 ||
            (has_timestamp && timestamp <= last_timestamp) ||
            timestamp > std::numeric_limits<usfq::Nanos>::max() - duration ||
            ohlcv->volume >
                static_cast<std::uint64_t>(
                    std::numeric_limits<usfq::Qty>::max())) {
          ++invalid;
          continue;
        }
        if (has_instrument &&
            ohlcv->hd.instrument_id != last_instrument) {
          ++instrument_transitions;
        }
        has_instrument = true;
        last_instrument = ohlcv->hd.instrument_id;
        has_timestamp = true;
        last_timestamp = timestamp;
        ++records;
        if (*expected_schema == databento::Schema::Ohlcv1M) {
          const usfq::research::SessionStamp session =
              usfq::research::classify_cme_equity_session(timestamp);
          session_counts.rth +=
              session.bucket == usfq::research::SessionBucket::Rth
                  ? 1U
                  : 0U;
          session_counts.eth +=
              session.bucket == usfq::research::SessionBucket::Eth
                  ? 1U
                  : 0U;
          session_counts.closed +=
              session.bucket == usfq::research::SessionBucket::Closed
                  ? 1U
                  : 0U;
        }

        const usfq::research::Bar bar{
            .start_ts = timestamp,
            .end_ts = timestamp + duration,
            .open = ohlcv->open,
            .high = ohlcv->high,
            .low = ohlcv->low,
            .close = ohlcv->close,
            .volume = static_cast<usfq::Qty>(ohlcv->volume),
        };
        forward.on_bar(ohlcv->hd.instrument_id, bar);
        if (!context.update(bar)) {
          ++invalid;
          continue;
        }
        const CandidateFlags flags =
            evaluate_candidates(context.snapshot());
        update_candidates(context.snapshot(), flags, candidates);
        if (!forward.add(flags, ohlcv->hd.instrument_id)) {
          std::fprintf(stderr, "forward-analysis capacity exceeded\n");
          return 65;
        }
      }
    }

    const usfq::research::TechnicalSnapshot& technical = context.snapshot();
    if (records == 0 || !context.healthy() || !forward.healthy()) {
      std::fprintf(stderr, "no healthy OHLCV context produced\n");
      return 65;
    }
    WalkForwardBundle walk_forward;
    if (!run_walk_forward(argc, argv, *expected_schema, records,
                          session_counts, walk_forward)) {
      std::fprintf(stderr, "walk-forward analysis failed closed\n");
      return 65;
    }
    const CandidateFlags latest_flags = evaluate_candidates(technical);
    const usfq::Price stop = protective_stop(technical);
    const std::uint64_t minimum_observations =
        *expected_schema == databento::Schema::Ohlcv1D ? 100U : 1'000U;

    std::printf(
        "{\"schema\":\"%s\",\"records\":%llu,\"invalid\":%llu,"
        "\"instrument_transitions\":%llu,\"last_instrument_id\":%u,"
        "\"last_bar_start_ns\":%lld,\"ready\":%s,"
        "\"unadjusted_continuous\":true,\"context_only\":true,"
        "\"actionable\":false,"
        "\"latest\":{\"close\":%.9f,\"sma21\":%.9f,\"sma50\":%.9f,"
        "\"sma100\":%.9f,\"sma200\":%.9f,\"ema20_hoffman\":%.9f,"
        "\"ema21\":%.9f,\"atr14\":%.9f,\"rsi14\":%.4f,"
        "\"macd\":%.9f,\"macd_signal\":%.9f,"
        "\"macd_histogram\":%.9f,\"macd_histogram_change\":%.9f,"
        "\"prior_support\":%.9f,\"prior_resistance\":%.9f,"
        "\"volume_ratio\":%.4f,\"hoffman_slope_atr\":%.4f,"
        "\"protective_stop_reference\":%.9f,"
        "\"context_confirmations\":%u},"
        "\"latest_candidates\":{\"trend_pullback\":%s,"
        "\"breakout\":%s,\"support_reversal\":%s},"
        "\"history\":{\"ready_bars\":%llu,\"bullish_regime\":%llu,"
        "\"trend_pullback_candidates\":%llu,"
        "\"breakout_candidates\":%llu,"
        "\"support_reversal_candidates\":%llu},",
        databento::ToString(*expected_schema),
        static_cast<unsigned long long>(records),
        static_cast<unsigned long long>(invalid),
        static_cast<unsigned long long>(instrument_transitions),
        last_instrument, static_cast<long long>(last_timestamp),
        technical.ready ? "true" : "false", display(technical.close),
        display(technical.sma21), display(technical.sma50),
        display(technical.sma100), display(technical.sma200),
        display(technical.ema20_hoffman), display(technical.ema21),
        display(technical.atr14),
        static_cast<double>(technical.rsi14_bps) / 100.0,
        display(technical.macd), display(technical.macd_signal),
        display(technical.macd_histogram),
        display(technical.macd_histogram_change),
        display(technical.prior_support),
        display(technical.prior_resistance),
        static_cast<double>(technical.volume_ratio_bps) / 100.0,
        static_cast<double>(technical.hoffman_slope_atr_bps) / 100.0,
        display(stop),
        static_cast<unsigned>(context_confirmations(technical)),
        latest_flags.trend_pullback ? "true" : "false",
        latest_flags.breakout ? "true" : "false",
        latest_flags.support_reversal ? "true" : "false",
        static_cast<unsigned long long>(candidates.ready_bars),
        static_cast<unsigned long long>(candidates.bullish_regime),
        static_cast<unsigned long long>(candidates.trend_pullback),
        static_cast<unsigned long long>(candidates.breakout),
        static_cast<unsigned long long>(candidates.support_reversal));
    std::printf(
        "\"forward_candidate_diagnostic\":{\"gross_only\":true,"
        "\"not_a_strategy_backtest\":true,"
        "\"overlap_policy\":\"one_active_candidate_per_setup_horizon\","
        "\"minimum_observations\":%llu,"
        "\"provisional_round_trip_cost_points\":1.0,",
        static_cast<unsigned long long>(minimum_observations));
    print_forward_kind("trend_pullback",
                       CandidateKind::TrendPullback, forward,
                       minimum_observations);
    std::printf(",");
    print_forward_kind("breakout", CandidateKind::Breakout, forward,
                       minimum_observations);
    std::printf(",");
    print_forward_kind("support_reversal",
                       CandidateKind::SupportReversal, forward,
                       minimum_observations);
    if (*expected_schema == databento::Schema::Ohlcv1M) {
      std::printf(
          "},\"session_counts\":{\"rth\":%llu,\"eth\":%llu,"
          "\"closed\":%llu},\"walk_forward\":{\"rth\":",
          static_cast<unsigned long long>(session_counts.rth),
          static_cast<unsigned long long>(session_counts.eth),
          static_cast<unsigned long long>(session_counts.closed));
      print_walk_forward(walk_forward.rth);
      std::printf(",\"eth\":");
      print_walk_forward(walk_forward.eth);
      std::printf("}");
    } else {
      std::printf(
          "},\"session_counts\":{\"all\":%llu},"
          "\"walk_forward\":{\"all\":",
          static_cast<unsigned long long>(records));
      print_walk_forward(walk_forward.all);
      std::printf("}");
    }
    std::printf(
        ",\"decision\":\"no_trade_without_execution_confirmation\"}\n");
  } catch (const std::exception& error) {
    std::fprintf(stderr, "context report error: %s\n", error.what());
    return 65;
  }
  return 0;
}
