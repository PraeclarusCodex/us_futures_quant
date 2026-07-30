// SPDX-License-Identifier: MIT
#include <cstdio>

#include "test_support.hpp"
#include "usfq/research/microstructure.hpp"

namespace {

usfq::md::MboEvent trade(usfq::Nanos timestamp, usfq::Price price,
                         usfq::Qty quantity, usfq::Side side) {
  usfq::md::MboEvent result;
  result.ts_event = timestamp;
  result.ts_recv = timestamp;
  result.price = price;
  result.qty = quantity;
  result.action = usfq::md::Action::Trade;
  result.side = side;
  result.flags = usfq::md::kLast;
  return result;
}

}  // namespace

int main() {
  using usfq::test::check;
  std::printf("microstructure feature tests\n");

  usfq::research::VolumeProfile<8> profile(1);
  check(profile.on_trade(100, 100, usfq::AggressorSide::Buy) &&
            profile.on_trade(101, 50, usfq::AggressorSide::Sell) &&
            profile.on_trade(99, 60, usfq::AggressorSide::Buy),
        "trade-at-price volume accumulates");
  const auto profile_snapshot = profile.snapshot(100, 5'000);
  check(profile_snapshot.ready &&
            profile_snapshot.point_of_control == 100,
        "POC is the highest-volume price");
  check(profile_snapshot.nearest_support == 100 &&
            profile_snapshot.nearest_resistance == 101,
        "nearest high-volume support and resistance are deterministic");
  check(profile_snapshot.top_nodes[0].price == 100 &&
            profile_snapshot.top_nodes[1].price == 99 &&
            profile_snapshot.top_nodes[2].price == 101,
        "top volume nodes are ordered by total volume");
  check(!profile.on_trade(102, 0, usfq::AggressorSide::Buy) &&
            !profile.healthy(),
        "invalid trade poisons the profile");

  usfq::research::TimedOfiWindow<2> bounded_ofi(1'000);
  check(bounded_ofi.on_sample(1, 5) &&
            bounded_ofi.on_sample(2, 6) &&
            !bounded_ofi.on_sample(3, 7) &&
            !bounded_ofi.healthy(),
        "unexpired OFI capacity exhaustion fails closed");

  const usfq::research::MicrostructureConfig config{
      1, 1'000, 1'000, 5'000};
  usfq::research::MicrostructureFeatures<16, 16> features(config);
  const usfq::book::Bbo first{{100, 10, 1}, {102, 10, 1}};
  const usfq::book::Bbo second{{101, 20, 1}, {102, 5, 1}};
  check(features.on_bbo(100, first) &&
            features.on_mbo_event(trade(100, 100, 10, usfq::Side::Bid)) &&
            features.on_mbo_event(trade(101, 101, 4, usfq::Side::Ask)) &&
            features.on_mbo_event(trade(102, 100, 2, usfq::Side::None)) &&
            features.on_bbo(102, second),
        "BBO, signed trades, and side-unknown trades are accepted");
  const auto micro = features.snapshot(103, second);
  check(micro.ready && micro.healthy, "microstructure snapshot becomes ready");
  check(micro.spread_ticks == 1 &&
            micro.book_imbalance_bps == 8'000,
        "spread and top-level depth imbalance known answer");
  check(micro.ofi_depth_bps == 10'000,
        "rolling OFI is normalized by current top-level depth");
  check(micro.aggressive_buy_ratio_bps == 7'142 &&
            micro.rolling_unknown_volume == 2,
        "aggressor ratio excludes but reports unknown-side volume");
  check(micro.profile.total_volume == 16 &&
            micro.profile.aggressive_buy == 10 &&
            micro.profile.aggressive_sell == 4,
        "session profile preserves total and aggressor attribution");

  usfq::research::MicrostructureFeatures<8, 4> bad_tick(config);
  check(!bad_tick.on_mbo_event(trade(1, 100, 0, usfq::Side::Bid)) &&
            !bad_tick.healthy(),
        "malformed trade fails the feature path closed");

  return usfq::test::finish();
}
