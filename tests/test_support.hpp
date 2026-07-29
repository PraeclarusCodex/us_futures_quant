// SPDX-License-Identifier: MIT
#pragma once

#include <cstdio>

namespace usfq::test {

inline int failures = 0;

inline void check(bool condition, const char* description) {
  if (condition) {
    std::printf("  ok  : %s\n", description);
  } else {
    std::printf("  FAIL: %s\n", description);
    ++failures;
  }
}

inline int finish() {
  if (failures == 0) {
    std::printf("\nALL PASSED\n");
    return 0;
  }
  std::printf("\n%d FAILURE(S)\n", failures);
  return 1;
}

}  // namespace usfq::test
