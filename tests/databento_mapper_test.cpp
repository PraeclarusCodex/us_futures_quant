// SPDX-License-Identifier: MIT
#include <array>
#include <cstdio>

#include <databento/flag_set.hpp>
#include <databento/record.hpp>

#include "test_support.hpp"
#include "usfq/md/dbn_replay_feed.hpp"

int main() {
  using usfq::test::check;
  std::printf("Databento mapper tests\n");

  databento::MboMsg source{};
  source.hd.instrument_id = 1234;
  source.hd.ts_event =
      databento::UnixNanos{databento::UnixNanos::duration{1'000}};
  source.ts_recv =
      databento::UnixNanos{databento::UnixNanos::duration{1'010}};
  source.price = 5'000'250'000'000LL;
  source.size = 7;
  source.order_id = 99;
  source.sequence = 42;
  source.action = databento::action::Add;
  source.side = databento::side::Ask;
  source.flags.SetLast();
  source.channel_id = 3;

  const std::array<usfq::md::InstrumentMapping, 2> mappings{{{1234, 0}, {5678, 1}}};
  usfq::md::MboEvent mapped;
  check(usfq::md::map_databento_mbo(source, mappings, mapped), "DBN MBO maps");
  check(mapped.instrument_id == 0 && mapped.price == source.price,
        "instrument and fixed price preserved");
  check(mapped.action == usfq::md::Action::Add && mapped.side == usfq::Side::Ask,
        "action and side preserved");
  check(mapped.is_last() && mapped.channel_id == 3, "flags and channel preserved");

  source.hd.instrument_id = 9999;
  check(!usfq::md::map_databento_mbo(source, mappings, mapped),
        "unknown instrument fails closed");
  return usfq::test::finish();
}
