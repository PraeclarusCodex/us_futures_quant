// SPDX-License-Identifier: MIT
#include <cstdio>

#include "test_support.hpp"
#include "usfq/research/walk_forward.hpp"

namespace {

usfq::research::Bar bar(std::uint64_t index) {
  const usfq::Nanos offset = index >= 20 ? 3'600 : 0;
  const usfq::Nanos start =
      static_cast<usfq::Nanos>(index) * 60 + offset;
  const usfq::Price open =
      1'000 + static_cast<usfq::Price>(index) * 10;
  return {
      .start_ts = start,
      .end_ts = start + 60,
      .open = open,
      .high = open + 5,
      .low = open,
      .close = open + 5,
      .volume = 100,
  };
}

}  // namespace

int main() {
  using usfq::research::BlockedWalkForwardPlan;
  using usfq::research::CandidateFlags;
  using usfq::research::CandidateKind;
  using usfq::research::PurgedWalkForwardEvaluator;
  using usfq::research::WalkForwardPhase;
  using usfq::test::check;

  std::printf("purged walk-forward tests\n");

  BlockedWalkForwardPlan<4> plan;
  check(plan.configure(100, 10, 3, 6'000, 2),
        "valid blocked plan is accepted");
  check(plan.range(0).train_begin == 10 &&
            plan.range(0).train_end == 26 &&
            plan.range(0).embargo_end == 28 &&
            plan.range(0).test_end == 40,
        "first fold has deterministic train, embargo, and test ranges");
  check(plan.range(2).test_end == 100,
        "remainder distribution consumes every bar exactly once");
  check(plan.locate(9).phase == WalkForwardPhase::Warmup &&
            plan.locate(10).phase == WalkForwardPhase::Train &&
            plan.locate(26).phase == WalkForwardPhase::Embargo &&
            plan.locate(28).phase == WalkForwardPhase::Test &&
            plan.locate(100).phase == WalkForwardPhase::Done,
        "phase boundaries are half-open and non-overlapping");
  check(!plan.configure(20, 10, 4, 6'000, 3),
        "undersized folds fail closed");

  PurgedWalkForwardEvaluator<4> evaluator;
  check(evaluator.configure(60, 0, 2, 5'000, 1, 2, 0),
        "walk-forward evaluator accepts a bounded plan");
  for (std::uint64_t index = 0; index < 60; ++index) {
    const auto current = bar(index);
    evaluator.on_bar(index, 7, current);
    evaluator.add(index, CandidateFlags{.trend_pullback = true}, 7);
  }
  evaluator.finish();

  check(evaluator.healthy(), "walk-forward state machine stays healthy");
  check(evaluator.selected_folds() == 2,
        "positive training evidence selects one model in each fold");
  check(evaluator.fold_result(0).selected_kind ==
            CandidateKind::TrendPullback &&
            evaluator.fold_result(0).selected_horizon == 1,
        "training selects the highest average completed horizon");
  check(evaluator.selected_oos_stats().observations > 0 &&
            evaluator.selected_oos_stats().positive ==
                evaluator.selected_oos_stats().observations,
        "selected model is evaluated only on untouched positive test bars");
  check(evaluator.diagnostic_oos_stats(
            CandidateKind::TrendPullback, 1)
                .excluded_session_gap > 0,
        "timestamp discontinuity purges unresolved OOS outcomes");
  check(evaluator.diagnostic_oos_stats(
            CandidateKind::TrendPullback, 2)
                .excluded_fold_boundary > 0,
        "fold boundary purges unresolved long-horizon outcomes");

  // Mandatory significance gate wired into selection. This scenario's folds have a
  // perfect in-sample win rate but only a handful of non-overlapping observations —
  // exactly the small-sample overfit the data-snooping control exists to reject.
  // With the gate off both folds select; with it on (even at a lenient 5% family-wise
  // level) neither survives, because a tiny sample cannot be significant. The gate
  // can only ever un-select, never manufacture a selection.
  auto selected_with = [](bool require_sig,
                          std::uint32_t alpha_ppm) -> std::uint64_t {
    PurgedWalkForwardEvaluator<4> ev;
    if (!ev.configure(60, 0, 2, 5'000, 1, 2, 0, true, require_sig, alpha_ppm)) {
      return 999;
    }
    for (std::uint64_t index = 0; index < 60; ++index) {
      ev.on_bar(index, 7, bar(index));
      ev.add(index, CandidateFlags{.trend_pullback = true}, 7);
    }
    ev.finish();
    return ev.healthy() ? ev.selected_folds() : 999;
  };
  check(selected_with(false, usfq::research::kDefaultFamilyAlphaPpm) == 2,
        "significance off reproduces the two-fold selection");
  check(selected_with(true, usfq::research::kDefaultFamilyAlphaPpm) == 0,
        "5% family-wise gate rejects the insignificant small-sample folds");
  check(selected_with(true, 1) == 0,
        "an even stricter bar also rejects them (never re-selects)");

  // Cost stress: raising the round-trip cost can only remove selections. A fold that
  // survives a 1x cost but not a 2x+ cost had a cost-fragile edge. Significance is off
  // here to isolate the cost effect.
  auto folds_at_cost = [](usfq::Price cost) -> std::uint64_t {
    PurgedWalkForwardEvaluator<4> ev;
    if (!ev.configure(60, 0, 2, 5'000, 1, 2, cost, true, false)) return 999;
    for (std::uint64_t index = 0; index < 60; ++index) {
      ev.on_bar(index, 7, bar(index));
      ev.add(index, CandidateFlags{.trend_pullback = true}, 7);
    }
    ev.finish();
    return ev.healthy() ? ev.selected_folds() : 999;
  };
  const std::uint64_t low_cost = folds_at_cost(0);
  const std::uint64_t high_cost = folds_at_cost(1'000'000);
  check(low_cost == 2 && high_cost == 0,
        "a cost above any per-observation edge un-selects every fold");
  check(high_cost <= low_cost,
        "selected folds are monotone non-increasing in cost (2x stress holds)");

  return usfq::test::finish();
}
