// SPDX-License-Identifier: MIT
// Known-answer coverage for parameter-neighborhood stability.
#include <array>
#include <cstdio>

#include "test_support.hpp"
#include "usfq/research/parameter_stability.hpp"

namespace {

using usfq::test::check;
namespace r = usfq::research;

}  // namespace

int main() {
  std::printf("Parameter stability tests\n");

  // An isolated spike: best cell surrounded by negatives -> not stable.
  const std::array<std::int64_t, 5> spike{-5, -3, 10, -4, -6};
  const auto s = r::assess_stability(spike, 1, 0, 0);
  check(s.best_index == 2 && s.best_value == 10 && !s.stable,
        "isolated spike with poor neighbors is rejected");

  // A plateau: best cell with good neighbors -> stable.
  const std::array<std::int64_t, 5> plateau{2, 4, 6, 5, 3};
  const auto p = r::assess_stability(plateau, 1, 0, 0);
  check(p.best_index == 2 && p.best_value == 6 && p.neighborhood_mean == 5 &&
            p.stable,
        "a plateau around the best parameter is stable");

  // Below the floor: even a plateau of small positives fails a higher floor.
  const std::array<std::int64_t, 3> small{1, 2, 3};
  check(!r::assess_stability(small, 1, 5, 0).stable,
        "a neighborhood below the floor is not stable");

  // Edge clamping: best at the boundary uses the available neighbors.
  const std::array<std::int64_t, 3> edge{9, 4, 3};
  const auto e = r::assess_stability(edge, 1, 0, 0);
  check(e.best_index == 0 && e.neighborhood_mean == (9 + 4) / 2 && e.stable,
        "boundary best clamps its neighborhood window");

  const std::array<std::int64_t, 3> edge_bad{9, -4, 3};
  check(!r::assess_stability(edge_bad, 1, 0, 0).stable,
        "boundary best with a negative neighbor is not stable");

  std::array<std::int64_t, 0> empty{};
  check(!r::assess_stability(empty, 1, 0, 0).stable, "empty sweep is not stable");

  return usfq::test::finish();
}
