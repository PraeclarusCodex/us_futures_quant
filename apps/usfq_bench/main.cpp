// SPDX-License-Identifier: MIT
// Local microbenchmark. Results are machine-specific; no latency claim is hard-coded.
#include <chrono>
#include <cstdio>
#include <memory>

#include "usfq/book/mbo_book.hpp"
#include "usfq/core/latency.hpp"
#include "usfq/exec/risk_gateway.hpp"

namespace {

using Clock = std::chrono::steady_clock;

usfq::md::MboEvent make_event(usfq::md::Action action, usfq::Side side,
                              usfq::Price price, usfq::Qty qty,
                              usfq::OrderId id, std::uint64_t sequence) {
  return {static_cast<usfq::Nanos>(sequence), static_cast<usfq::Nanos>(sequence),
          price, id, qty, sequence, 0, action, side, usfq::md::kLast, 0};
}

}  // namespace

int main() {
  constexpr std::uint64_t kIterations = 200'000;
  usfq::LatencyRecorder<65'536> book_latency;
  usfq::LatencyRecorder<65'536> risk_latency;

  using Book = usfq::book::MboBook<4096, 256>;
  const auto book = std::make_unique<Book>();
  if (book->apply(make_event(usfq::md::Action::Add, usfq::Side::Bid,
                             100, 100, 1, 1)) != usfq::book::ApplyResult::Applied ||
      book->apply(make_event(usfq::md::Action::Add, usfq::Side::Ask,
                             102, 100, 2, 2)) != usfq::book::ApplyResult::Applied) {
    return 1;
  }

  for (std::uint64_t i = 0; i < kIterations; ++i) {
    const usfq::OrderId id = 1000 + i;
    const auto add = make_event(usfq::md::Action::Add, usfq::Side::Bid, 99, 1,
                                id, 3 + i * 2);
    const auto cancel = make_event(usfq::md::Action::Cancel, usfq::Side::Bid, 99, 1,
                                   id, 4 + i * 2);
    const auto started = Clock::now();
    const auto add_result = book->apply(add);
    const auto cancel_result = book->apply(cancel);
    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
        Clock::now() - started);
    if (add_result != usfq::book::ApplyResult::Applied ||
        cancel_result != usfq::book::ApplyResult::Applied) {
      return 2;
    }
    book_latency.record(static_cast<std::uint64_t>(elapsed.count()));
  }

  usfq::exec::RiskConfig risk_config;
  risk_config.instruments[0] = {1, 10, 100, 4};
  risk_config.max_market_age_ns = 1'000'000;
  risk_config.max_open_orders = 2;
  risk_config.max_orders_per_second = 4096;
  risk_config.max_daily_loss = 1'000'000;
  usfq::exec::RiskGateway risk(risk_config);
  const usfq::book::Bbo market{{100, 100, 1}, {102, 100, 1}};

  for (std::uint64_t i = 0; i < kIterations; ++i) {
    const usfq::Nanos now =
        static_cast<usfq::Nanos>((i / 4000) * 1'000'000'000ULL +
                                 (i % 4000) * 250'000ULL + 1);
    const usfq::exec::OrderRequest order{
        i + 1, now, 102, 1, 0, usfq::Side::Bid,
        usfq::exec::TimeInForce::ImmediateOrCancel};
    const auto started = Clock::now();
    auto authorization = risk.authorize(order, market, now, now);
    if (!authorization.allowed()) return 3;
    risk.release(authorization);
    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
        Clock::now() - started);
    risk_latency.record(static_cast<std::uint64_t>(elapsed.count()));
  }

  std::printf(
      "{\"iterations\":%llu,"
      "\"book_add_cancel_ns\":{\"p50\":%llu,\"p99\":%llu,\"p999\":%llu},"
      "\"risk_authorize_release_ns\":{\"p50\":%llu,\"p99\":%llu,\"p999\":%llu}}\n",
      static_cast<unsigned long long>(kIterations),
      static_cast<unsigned long long>(book_latency.percentile(0.50)),
      static_cast<unsigned long long>(book_latency.percentile(0.99)),
      static_cast<unsigned long long>(book_latency.percentile(0.999)),
      static_cast<unsigned long long>(risk_latency.percentile(0.50)),
      static_cast<unsigned long long>(risk_latency.percentile(0.99)),
      static_cast<unsigned long long>(risk_latency.percentile(0.999)));
  return 0;
}
