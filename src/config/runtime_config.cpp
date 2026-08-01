// SPDX-License-Identifier: MIT
#include "usfq/config/runtime_config.hpp"

#include <array>
#include <charconv>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

#include "usfq/ref/instrument_ref.hpp"

namespace usfq::config {
namespace {

enum Field : std::size_t {
  NearInstrument = 0,
  FarInstrument,
  SourceNearInstrument,
  SourceFarInstrument,
  FairSpread,
  EntryThreshold,
  ExitThreshold,
  OrderQty,
  TickSize,
  MaxOrderQty,
  MaxAbsPosition,
  PriceCollarTicks,
  MaxMarketAge,
  MaxOpenOrders,
  MaxOrdersPerSecond,
  MaxDailyLoss,
  Count,
};

template <class T>
[[nodiscard]] bool parse(std::string_view text, T& output) noexcept {
  static_assert(std::is_integral_v<T>);
  if (text.empty()) return false;
  const auto [ptr, error] =
      std::from_chars(text.data(), text.data() + text.size(), output);
  return error == std::errc{} && ptr == text.data() + text.size();
}

[[nodiscard]] std::string_view trim(std::string_view text) noexcept {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t' ||
                           text.front() == '\r')) {
    text.remove_prefix(1);
  }
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t' ||
                           text.back() == '\r')) {
    text.remove_suffix(1);
  }
  return text;
}

[[nodiscard]] bool validate(const RuntimeConfig& config) noexcept {
  const auto& strategy = config.strategy;
  if (strategy.near_instrument >= 2 || strategy.far_instrument >= 2 ||
      strategy.near_instrument == strategy.far_instrument ||
      strategy.entry_threshold <= 0 || strategy.exit_threshold < 0 ||
      strategy.exit_threshold >= strategy.entry_threshold ||
      strategy.order_qty <= 0) {
    return false;
  }
  if (config.risk.max_market_age_ns <= 0 || config.risk.max_open_orders < 2 ||
      config.risk.max_orders_per_second < 2 ||
      config.risk.max_orders_per_second > exec::kRateHistoryCapacity ||
      config.risk.max_daily_loss <= 0) {
    return false;
  }
  for (InstrumentId id : {strategy.near_instrument, strategy.far_instrument}) {
    const exec::InstrumentRiskLimits& limits = config.risk.instruments[id];
    if (limits.tick_size <= 0 || limits.max_order_qty < strategy.order_qty ||
        limits.max_abs_position < strategy.order_qty ||
        limits.price_collar_ticks == 0) {
      return false;
    }
  }
  // When a contract product is declared, the configured tick must equal its
  // validated reference tick. A calendar spread's two legs share one product.
  if (config.contract_product_code >= 0) {
    const auto index = static_cast<std::size_t>(config.contract_product_code);
    if (index >= ref::kEquityIndexProducts.size()) return false;
    const Price reference_tick = ref::kEquityIndexProducts[index].tick_raw;
    for (InstrumentId id : {strategy.near_instrument, strategy.far_instrument}) {
      if (config.risk.instruments[id].tick_size != reference_tick) return false;
    }
  }
  return true;
}

}  // namespace

ConfigLoadResult load_runtime_config(const std::filesystem::path& path,
                                     RuntimeConfig& output) noexcept {
  std::ifstream input(path);
  if (!input) return {ConfigStatus::OpenFailed, 0};

  RuntimeConfig candidate;
  std::array<bool, Field::Count> seen{};
  bool seen_contract_product = false;
  bool seen_commission = false;
  bool seen_slippage = false;
  bool seen_order_latency = false;
  bool seen_cancel_latency = false;
  ConfigLoadResult result;
  std::string line;
  while (std::getline(input, line)) {
    ++result.line;
    std::string_view view = trim(line);
    if (view.empty() || view.front() == '#') continue;
    const std::size_t equals = view.find('=');
    if (equals == std::string_view::npos) {
      result.status = ConfigStatus::Malformed;
      return result;
    }
    const std::string_view key = trim(view.substr(0, equals));
    const std::string_view value = trim(view.substr(equals + 1));
    std::int64_t parsed = 0;
    if (!parse(value, parsed)) {
      result.status = ConfigStatus::InvalidValue;
      return result;
    }
    const bool unsigned_32_key =
        key == "near_instrument" || key == "far_instrument" ||
        key == "source_near_instrument" || key == "source_far_instrument" ||
        key == "price_collar_ticks" || key == "max_open_orders" ||
        key == "max_orders_per_second";
    if (unsigned_32_key &&
        (parsed < 0 ||
         parsed > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()))) {
      result.status = ConfigStatus::InvalidValue;
      return result;
    }

    Field field = Field::Count;
    if (key == "near_instrument") {
      field = NearInstrument;
      candidate.strategy.near_instrument = static_cast<InstrumentId>(parsed);
    } else if (key == "far_instrument") {
      field = FarInstrument;
      candidate.strategy.far_instrument = static_cast<InstrumentId>(parsed);
    } else if (key == "source_near_instrument") {
      field = SourceNearInstrument;
      candidate.source_near_instrument = static_cast<std::uint32_t>(parsed);
    } else if (key == "source_far_instrument") {
      field = SourceFarInstrument;
      candidate.source_far_instrument = static_cast<std::uint32_t>(parsed);
    } else if (key == "fair_spread_raw") {
      field = FairSpread;
      candidate.strategy.fair_spread = parsed;
    } else if (key == "entry_threshold_raw") {
      field = EntryThreshold;
      candidate.strategy.entry_threshold = parsed;
    } else if (key == "exit_threshold_raw") {
      field = ExitThreshold;
      candidate.strategy.exit_threshold = parsed;
    } else if (key == "order_qty") {
      field = OrderQty;
      candidate.strategy.order_qty = parsed;
    } else if (key == "tick_size_raw") {
      field = TickSize;
      for (auto& limits : candidate.risk.instruments) limits.tick_size = parsed;
    } else if (key == "max_order_qty") {
      field = MaxOrderQty;
      for (auto& limits : candidate.risk.instruments) limits.max_order_qty = parsed;
    } else if (key == "max_abs_position") {
      field = MaxAbsPosition;
      for (auto& limits : candidate.risk.instruments) limits.max_abs_position = parsed;
    } else if (key == "price_collar_ticks") {
      field = PriceCollarTicks;
      for (auto& limits : candidate.risk.instruments) {
        limits.price_collar_ticks = static_cast<std::uint32_t>(parsed);
      }
    } else if (key == "max_market_age_ns") {
      field = MaxMarketAge;
      candidate.risk.max_market_age_ns = parsed;
    } else if (key == "max_open_orders") {
      field = MaxOpenOrders;
      candidate.risk.max_open_orders = static_cast<std::uint32_t>(parsed);
    } else if (key == "max_orders_per_second") {
      field = MaxOrdersPerSecond;
      candidate.risk.max_orders_per_second = static_cast<std::uint32_t>(parsed);
    } else if (key == "max_daily_loss_raw") {
      field = MaxDailyLoss;
      candidate.risk.max_daily_loss = parsed;
    } else if (key == "contract_product") {
      // Optional: no required-field bookkeeping, so validate and continue here.
      if (parsed < 0 ||
          parsed >= static_cast<std::int64_t>(ref::kEquityIndexProducts.size())) {
        result.status = ConfigStatus::InvalidValue;
        return result;
      }
      if (seen_contract_product) {
        result.status = ConfigStatus::Malformed;
        return result;
      }
      seen_contract_product = true;
      candidate.contract_product_code = static_cast<std::int32_t>(parsed);
      continue;
    } else if (key == "commission_per_contract_raw") {
      // Optional execution cost; no required-field bookkeeping.
      if (parsed < 0) {
        result.status = ConfigStatus::InvalidValue;
        return result;
      }
      if (seen_commission) {
        result.status = ConfigStatus::Malformed;
        return result;
      }
      seen_commission = true;
      candidate.risk.commission_per_contract = parsed;
      continue;
    } else if (key == "slippage_per_contract_raw") {
      if (parsed < 0) {
        result.status = ConfigStatus::InvalidValue;
        return result;
      }
      if (seen_slippage) {
        result.status = ConfigStatus::Malformed;
        return result;
      }
      seen_slippage = true;
      candidate.risk.slippage_per_contract = parsed;
      continue;
    } else if (key == "feed_to_order_latency_ns") {
      if (parsed < 0) {
        result.status = ConfigStatus::InvalidValue;
        return result;
      }
      if (seen_order_latency) {
        result.status = ConfigStatus::Malformed;
        return result;
      }
      seen_order_latency = true;
      candidate.risk.feed_to_order_latency_ns = parsed;
      continue;
    } else if (key == "feed_to_cancel_latency_ns") {
      if (parsed < 0) {
        result.status = ConfigStatus::InvalidValue;
        return result;
      }
      if (seen_cancel_latency) {
        result.status = ConfigStatus::Malformed;
        return result;
      }
      seen_cancel_latency = true;
      candidate.risk.feed_to_cancel_latency_ns = parsed;
      continue;
    } else {
      result.status = ConfigStatus::UnknownKey;
      return result;
    }
    if (parsed < 0 && field != FairSpread) {
      result.status = ConfigStatus::InvalidValue;
      return result;
    }
    if (seen[field]) {
      result.status = ConfigStatus::Malformed;
      return result;
    }
    seen[field] = true;
  }

  if (input.bad()) return {ConfigStatus::Malformed, result.line};
  for (bool present : seen) {
    if (!present) return {ConfigStatus::MissingValue, result.line};
  }
  if (candidate.source_near_instrument == candidate.source_far_instrument) {
    return {ConfigStatus::InvalidValue, result.line};
  }
  if (!validate(candidate)) return {ConfigStatus::InvalidValue, result.line};
  output = candidate;
  return result;
}

}  // namespace usfq::config
