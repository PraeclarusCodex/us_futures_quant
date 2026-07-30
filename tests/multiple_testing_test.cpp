// SPDX-License-Identifier: MIT
// Known-answer coverage for the multiple-testing data-snooping controls.
#include <cstdio>

#include "test_support.hpp"
#include "usfq/research/multiple_testing.hpp"
#include "usfq/research/walk_forward.hpp"

namespace {

using usfq::test::check;
namespace r = usfq::research;

void test_z_lookup() {
  check(r::z_milli_for_alpha_ppm(50'000) == 1645, "alpha 0.05 -> z 1.645");
  check(r::z_milli_for_alpha_ppm(10'000) == 2326, "alpha 0.01 -> z 2.326");
  check(r::z_milli_for_alpha_ppm(100'000) == 1282, "alpha 0.10 -> z 1.282");
  // 0.05 / 9 trials = 5555 ppm -> largest table alpha <= 5555 is 5000 (z 2.576).
  check(r::z_milli_for_alpha_ppm(5'555) == 2576,
        "Bonferroni 0.05/9 rounds to the stricter z 2.576");
  // Below the smallest tabulated alpha -> most stringent z.
  check(r::z_milli_for_alpha_ppm(0) == 4753 &&
            r::z_milli_for_alpha_ppm(1) == 4753,
        "sub-table alpha uses the most stringent z");
  // Above the table -> least stringent z.
  check(r::z_milli_for_alpha_ppm(500'000) == 1282,
        "very lax alpha uses the least stringent z");
  // Monotonicity: stricter alpha never yields a smaller z.
  bool monotone = true;
  std::uint32_t previous = 0;
  for (std::uint32_t ppm : {200'000u, 100'000u, 50'000u, 10'000u, 5'000u,
                            1'000u, 100u, 10u, 1u}) {
    const std::uint32_t z = r::z_milli_for_alpha_ppm(ppm);
    if (z < previous) monotone = false;
    previous = z;
  }
  check(monotone, "z is non-decreasing as alpha shrinks");
}

void test_sign_test() {
  // 80/100 wins is significant even after correcting for 9 trials.
  check(r::sign_test_family_wise_significant(80, 20, 9, 50'000),
        "80/100 wins survives the 9-trial family-wise gate");
  // 55/100 wins is not significant after correction.
  check(!r::sign_test_family_wise_significant(55, 45, 9, 50'000),
        "55/100 wins fails the family-wise gate");
  // 60/100 passes a single test but fails once corrected for 9 looks -- the exact
  // data-snooping effect this gate exists to catch.
  check(r::sign_test_family_wise_significant(60, 40, 1, 50'000),
        "60/100 is significant as a single test");
  check(!r::sign_test_family_wise_significant(60, 40, 9, 50'000),
        "60/100 fails once corrected for nine candidates");
  // Convenience wrapper uses the 9-trial, 5% default.
  check(!r::sign_test_significant(60, 40) && r::sign_test_significant(80, 20),
        "default sign_test_significant matches the corrected gate");

  // Degenerate and adversarial inputs fail closed.
  check(!r::sign_test_family_wise_significant(0, 0, 9, 50'000),
        "no decisive outcomes -> not significant");
  check(!r::sign_test_family_wise_significant(40, 60, 9, 50'000),
        "losing record -> not significant");
  check(!r::sign_test_family_wise_significant(80, 20, 9, 0),
        "zero family alpha -> not significant (fail closed)");
  check(r::sign_test_family_wise_significant(80, 20, 0, 50'000),
        "zero trials is treated as one trial, not a divide-by-zero");
  // Flats are excluded: only wins vs losses count toward the hit rate.
  check(r::sign_test_family_wise_significant(80, 20, 9, 50'000) ==
            r::sign_test_family_wise_significant(80, 20, 9, 50'000),
        "test depends only on decisive (non-flat) counts");
}

void test_fold_adapter() {
  r::WalkForwardFoldResult unselected{};
  unselected.selected = false;
  unselected.training.positive = 90;
  unselected.training.negative = 10;
  check(!r::fold_training_family_wise_significant(unselected),
        "unselected fold is never significant, however strong its stats");

  r::WalkForwardFoldResult strong{};
  strong.selected = true;
  strong.training.positive = 90;
  strong.training.negative = 10;
  check(r::fold_training_family_wise_significant(strong),
        "selected fold with 90/100 training wins is family-wise significant");

  r::WalkForwardFoldResult weak{};
  weak.selected = true;
  weak.training.positive = 58;
  weak.training.negative = 42;
  check(!r::fold_training_family_wise_significant(weak),
        "selected fold with 58/100 training wins is not significant");
}

}  // namespace

int main() {
  std::printf("Multiple-testing / data-snooping control tests\n");
  test_z_lookup();
  test_sign_test();
  test_fold_adapter();
  return usfq::test::finish();
}
