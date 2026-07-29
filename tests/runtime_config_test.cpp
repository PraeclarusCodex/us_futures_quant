// SPDX-License-Identifier: MIT
#include <cstdio>
#include <filesystem>

#include "test_support.hpp"
#include "usfq/config/runtime_config.hpp"

int main(int argc, char** argv) {
  using usfq::test::check;
  std::printf("runtime config tests\n");
  if (argc < 2) {
    check(false, "sample config supplied by CTest");
    return usfq::test::finish();
  }
  usfq::config::RuntimeConfig config;
  const auto result =
      usfq::config::load_runtime_config(std::filesystem::path{argv[1]}, config);
  check(result.ok(), "strict runtime config loads");
  check(config.strategy.fair_spread == 10'000'000'000LL, "fixed price stays exact");
  check(config.risk.instruments[0].max_abs_position == 20, "risk limit maps");
  check(config.risk.max_open_orders == 4, "global risk setting maps");
  check(config.source_near_instrument == 100 && config.source_far_instrument == 200,
        "source instrument mapping loads");

  const auto missing = usfq::config::load_runtime_config(
      std::filesystem::path{argv[1]}.parent_path() / "missing.conf", config);
  check(missing.status == usfq::config::ConfigStatus::OpenFailed,
        "missing config fails closed");
  return usfq::test::finish();
}
