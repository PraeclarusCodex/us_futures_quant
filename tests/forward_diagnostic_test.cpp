// SPDX-License-Identifier: MIT
#include <cstdio>

#include "test_support.hpp"
#include "usfq/research/forward_diagnostic.hpp"

namespace {

usfq::research::Bar bar(usfq::Nanos start, usfq::Price open,
                        usfq::Price close) {
  return usfq::research::Bar{
      .start_ts = start,
      .end_ts = start + 1,
      .open = open,
      .high = open > close ? open : close,
      .low = open < close ? open : close,
      .close = close,
      .volume = 1,
  };
}

}  // namespace

int main() {
  using usfq::research::CandidateFlags;
  using usfq::research::CandidateKind;
  using usfq::research::PurgedForwardAnalyzer;
  using usfq::test::check;

  std::printf("purged forward diagnostic tests\n");

  PurgedForwardAnalyzer<> analyzer;
  const CandidateFlags pullback{.trend_pullback = true};
  check(analyzer.add(pullback, 7), "first candidate is accepted");
  analyzer.on_bar(7, bar(1, 100, 110));
  check(analyzer.stats(CandidateKind::TrendPullback, 0).observations == 1 &&
            analyzer.stats(CandidateKind::TrendPullback, 0).positive == 1 &&
            analyzer.stats(CandidateKind::TrendPullback, 0).sum_return_raw ==
                10,
        "one-bar outcome enters at next open and exits at that close");

  check(analyzer.add(pullback, 7),
        "repeated candidate does not exhaust capacity");
  check(analyzer.stats(CandidateKind::TrendPullback, 1)
                .suppressed_overlap == 1 &&
            analyzer.stats(CandidateKind::TrendPullback, 2)
                .suppressed_overlap == 1,
        "open five- and twenty-bar outcomes suppress overlap");

  for (int index = 0; index < 4; ++index) {
    analyzer.on_bar(7, bar(2 + index, 100, 100));
  }
  check(analyzer.stats(CandidateKind::TrendPullback, 1).observations == 1,
        "five-bar outcome closes only after five forward bars");

  PurgedForwardAnalyzer<> roll_analyzer;
  check(roll_analyzer.add(
            CandidateFlags{.breakout = true}, 11),
        "roll test candidate is accepted");
  roll_analyzer.on_bar(12, bar(1, 100, 101));
  check(roll_analyzer.stats(CandidateKind::Breakout, 0).excluded_roll == 1 &&
            roll_analyzer.stats(CandidateKind::Breakout, 1).excluded_roll ==
                1 &&
            roll_analyzer.stats(CandidateKind::Breakout, 2).excluded_roll ==
                1 &&
            roll_analyzer.stats(CandidateKind::Breakout, 0).observations == 0,
        "contract transition purges every unresolved horizon");

  PurgedForwardAnalyzer<> tail_analyzer;
  check(tail_analyzer.add(
            CandidateFlags{.support_reversal = true}, 21),
        "tail candidate is accepted");
  check(tail_analyzer.incomplete_tail(
            CandidateKind::SupportReversal, 2) == 1,
        "unresolved end-of-sample outcomes stay visible");

  tail_analyzer.purge_pending(
      usfq::research::ForwardPurgeReason::FoldBoundary);
  check(tail_analyzer.stats(CandidateKind::SupportReversal, 2)
                .excluded_fold_boundary == 1 &&
            tail_analyzer.incomplete_tail(
                CandidateKind::SupportReversal, 2) == 0,
        "fold boundary purges unresolved outcomes");

  PurgedForwardAnalyzer<> targeted;
  check(targeted.add(CandidateKind::Breakout, 1, 31),
        "targeted setup and horizon candidate is accepted");
  targeted.on_bar(31, bar(1, 100, 101));
  targeted.purge_pending(
      usfq::research::ForwardPurgeReason::SessionGap);
  check(targeted.stats(CandidateKind::Breakout, 1)
                .excluded_session_gap == 1 &&
            targeted.stats(CandidateKind::Breakout, 0).observations == 0,
        "session gap purges only the targeted unresolved horizon");
  check(analyzer.healthy() && roll_analyzer.healthy() &&
            tail_analyzer.healthy() && targeted.healthy(),
        "known-answer analyzers remain healthy");

  return usfq::test::finish();
}
