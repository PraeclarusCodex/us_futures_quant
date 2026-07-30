// SPDX-License-Identifier: MIT
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

#include "test_support.hpp"
#include "usfq/config/runtime_config.hpp"

namespace {

// A complete, valid configuration used as the baseline for negative mutations.
constexpr std::string_view kValidConfig =
    "near_instrument=0\n"
    "far_instrument=1\n"
    "source_near_instrument=100\n"
    "source_far_instrument=200\n"
    "fair_spread_raw=10000000000\n"
    "entry_threshold_raw=20000000\n"
    "exit_threshold_raw=5000000\n"
    "order_qty=1\n"
    "tick_size_raw=25000000\n"
    "max_order_qty=10\n"
    "max_abs_position=20\n"
    "price_collar_ticks=2\n"
    "max_market_age_ns=1000000000\n"
    "max_open_orders=4\n"
    "max_orders_per_second=100\n"
    "max_daily_loss_raw=10000000000\n";

usfq::config::ConfigLoadResult load_content(const std::string& content) {
  const auto path =
      std::filesystem::temp_directory_path() / "usfq_config_negative_test.conf";
  {
    std::ofstream out(path, std::ios::trunc | std::ios::binary);
    out << content;
  }
  usfq::config::RuntimeConfig cfg;
  const auto result = usfq::config::load_runtime_config(path, cfg);
  std::error_code ec;
  std::filesystem::remove(path, ec);
  return result;
}

std::string with_replacement(std::string_view from, std::string_view to) {
  std::string s{kValidConfig};
  const auto pos = s.find(from);
  if (pos != std::string::npos) s.replace(pos, from.size(), to);
  return s;
}

std::string without_line(std::string_view line) {
  std::string s{kValidConfig};
  const auto pos = s.find(line);
  if (pos != std::string::npos) s.erase(pos, line.size());
  return s;
}

}  // namespace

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

  // Fail-closed parser contract on untrusted config input.
  using usfq::config::ConfigStatus;
  check(load_content(std::string{kValidConfig}).ok(),
        "the negative-test baseline is itself a valid config");
  check(load_content(std::string{kValidConfig} + "bogus_key=1\n").status ==
            ConfigStatus::UnknownKey,
        "unknown key fails closed");
  check(load_content(std::string{kValidConfig} + "no_equals_line\n").status ==
            ConfigStatus::Malformed,
        "a line without '=' fails closed");
  check(load_content(std::string{kValidConfig} + "order_qty=1\n").status ==
            ConfigStatus::Malformed,
        "a duplicate key fails closed");
  check(load_content(without_line("order_qty=1\n")).status ==
            ConfigStatus::MissingValue,
        "a missing required field fails closed");
  check(load_content(with_replacement("order_qty=1\n", "order_qty=abc\n")).status ==
            ConfigStatus::InvalidValue,
        "a non-integer value fails closed");
  check(load_content(with_replacement("order_qty=1\n", "order_qty=-1\n")).status ==
            ConfigStatus::InvalidValue,
        "a negative order quantity fails closed");
  check(load_content(with_replacement("near_instrument=0\n",
                                      "near_instrument=99999999999\n"))
                .status == ConfigStatus::InvalidValue,
        "a value above uint32 range fails closed");
  check(load_content(with_replacement("source_far_instrument=200\n",
                                      "source_far_instrument=100\n"))
                .status == ConfigStatus::InvalidValue,
        "colliding source instruments fail closed");
  check(load_content(with_replacement("exit_threshold_raw=5000000\n",
                                      "exit_threshold_raw=20000000\n"))
                .status == ConfigStatus::InvalidValue,
        "exit threshold not below entry fails semantic validation");
  check(load_content(with_replacement("order_qty=1\n", "order_qty=11\n")).status ==
            ConfigStatus::InvalidValue,
        "order quantity above the per-order limit fails semantic validation");
  check(load_content(with_replacement("fair_spread_raw=10000000000\n",
                                      "fair_spread_raw=-10000000000\n"))
            .ok(),
        "a negative fair spread is accepted (only fair spread may be negative)");
  {
    std::string crlf;
    for (char c : kValidConfig) {
      if (c == '\n') crlf.push_back('\r');
      crlf.push_back(c);
    }
    check(load_content(crlf).ok(), "CRLF line endings are trimmed and accepted");
  }

  // Optional contract-product binding cross-checks the tick against the reference.
  const std::string es_tick =
      with_replacement("tick_size_raw=25000000\n", "tick_size_raw=250000000\n");
  check(load_content(es_tick).ok(),
        "config without contract_product still loads (backward compatible)");
  check(load_content(es_tick + "contract_product=0\n").ok(),
        "contract_product ES with the matching reference tick loads");
  check(load_content(std::string{kValidConfig} + "contract_product=0\n").status ==
            ConfigStatus::InvalidValue,
        "contract_product ES with a mismatched tick fails closed");
  check(load_content(es_tick + "contract_product=8\n").status ==
            ConfigStatus::InvalidValue,
        "contract_product beyond the product table fails closed");
  check(load_content(es_tick + "contract_product=-1\n").status ==
            ConfigStatus::InvalidValue,
        "negative contract_product fails closed");
  check(load_content(es_tick + "contract_product=0\ncontract_product=1\n").status ==
            ConfigStatus::Malformed,
        "duplicate contract_product fails closed");
  {
    const auto path =
        std::filesystem::temp_directory_path() / "usfq_config_bind_test.conf";
    {
      std::ofstream out(path, std::ios::trunc | std::ios::binary);
      out << es_tick << "contract_product=0\n";
    }
    usfq::config::RuntimeConfig bound;
    const auto bound_result =
        usfq::config::load_runtime_config(path, bound);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    check(bound_result.ok() && bound.contract_product_code == 0,
          "contract_product value is parsed and stored");
  }

  // Optional commission_per_contract_raw (execution cost).
  check(load_content(std::string{kValidConfig} +
                     "commission_per_contract_raw=50000000\n")
            .ok(),
        "commission_per_contract_raw loads");
  check(load_content(std::string{kValidConfig} +
                     "commission_per_contract_raw=-1\n")
                .status == ConfigStatus::InvalidValue,
        "negative commission fails closed");
  check(load_content(std::string{kValidConfig} +
                     "commission_per_contract_raw=1\ncommission_per_contract_raw=2\n")
                .status == ConfigStatus::Malformed,
        "duplicate commission fails closed");
  {
    const auto path =
        std::filesystem::temp_directory_path() / "usfq_config_comm_test.conf";
    {
      std::ofstream out(path, std::ios::trunc | std::ios::binary);
      out << kValidConfig << "commission_per_contract_raw=50000000\n";
    }
    usfq::config::RuntimeConfig cfg;
    const auto r = usfq::config::load_runtime_config(path, cfg);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    check(r.ok() && cfg.risk.commission_per_contract == 50'000'000,
          "commission value is parsed and stored on the risk config");
  }
  {
    const auto path =
        std::filesystem::temp_directory_path() / "usfq_config_nocomm_test.conf";
    {
      std::ofstream out(path, std::ios::trunc | std::ios::binary);
      out << kValidConfig;
    }
    usfq::config::RuntimeConfig cfg;
    const auto r = usfq::config::load_runtime_config(path, cfg);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    check(r.ok() && cfg.risk.commission_per_contract == 0,
          "commission defaults to 0 when unset (frictionless)");
  }

  // Optional slippage_per_contract_raw (execution cost).
  check(load_content(std::string{kValidConfig} +
                     "slippage_per_contract_raw=25000000\n")
            .ok(),
        "slippage_per_contract_raw loads");
  check(load_content(std::string{kValidConfig} +
                     "slippage_per_contract_raw=-1\n")
                .status == ConfigStatus::InvalidValue,
        "negative slippage fails closed");
  check(load_content(std::string{kValidConfig} +
                     "slippage_per_contract_raw=1\nslippage_per_contract_raw=2\n")
                .status == ConfigStatus::Malformed,
        "duplicate slippage fails closed");
  {
    const auto path =
        std::filesystem::temp_directory_path() / "usfq_config_slip_test.conf";
    {
      std::ofstream out(path, std::ios::trunc | std::ios::binary);
      out << kValidConfig << "commission_per_contract_raw=50000000\n"
          << "slippage_per_contract_raw=25000000\n";
    }
    usfq::config::RuntimeConfig cfg;
    const auto r = usfq::config::load_runtime_config(path, cfg);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    check(r.ok() && cfg.risk.commission_per_contract == 50'000'000 &&
              cfg.risk.slippage_per_contract == 25'000'000,
          "commission and slippage parse and store together");
  }
  return usfq::test::finish();
}
