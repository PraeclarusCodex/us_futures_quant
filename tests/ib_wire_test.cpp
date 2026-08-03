// SPDX-License-Identifier: MIT
#include <array>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>

#include "test_support.hpp"
#include "usfq/broker/ib_wire.hpp"

namespace {

using namespace usfq::broker::ib;

}  // namespace

int main() {
  using usfq::test::check;
  std::printf("ib_wire tests\n");

  // ---- encode_fields: each field NUL-terminated, in order ----
  {
    const std::array<std::string_view, 3> f{"71", "2", "0"};
    const std::string enc = encode_fields(f);
    check(enc == std::string("71\0" "2\0" "0\0", 7),
          "encode_fields NUL-terminates each field");
  }

  // ---- frame: 4-byte big-endian length prefix ----
  {
    const std::string fr = frame("ab");
    check(fr == std::string("\x00\x00\x00\x02" "ab", 6),
          "frame prepends a big-endian length");
    const std::string empty = frame("");
    check(empty == std::string("\x00\x00\x00\x00", 4), "an empty payload frames to len 0");
  }

  // ---- parse_frame: round-trips a framed field list ----
  {
    const std::array<std::string_view, 3> f{"a", "bc", ""};
    const std::string wire = frame_fields(f);
    const auto got = parse_frame(std::span<const char>{wire.data(), wire.size()});
    check(got.has_value(), "parse_frame reads a complete frame");
    check(got->consumed == wire.size(), "consumed spans the whole frame");
    check(got->fields.size() == 3 && got->fields[0] == "a" && got->fields[1] == "bc" &&
              got->fields[2].empty(),
          "fields split on NUL, including a trailing empty field");
  }

  // ---- parse_frame: partial input yields nullopt (need more bytes) ----
  {
    const std::string wire = frame_fields(std::array<std::string_view, 1>{"hello"});
    check(!parse_frame(std::span<const char>{wire.data(), 3}).has_value(),
          "a truncated header needs more bytes");
    check(!parse_frame(std::span<const char>{wire.data(), wire.size() - 1}).has_value(),
          "a truncated payload needs more bytes");
  }

  // ---- parse_frame: two concatenated frames — first consumes only itself ----
  {
    std::string wire = frame_fields(std::array<std::string_view, 1>{"one"});
    wire += frame_fields(std::array<std::string_view, 1>{"two"});
    const auto first = parse_frame(std::span<const char>{wire.data(), wire.size()});
    check(first.has_value() && first->fields.size() == 1 && first->fields[0] == "one",
          "first frame parses independently");
    const std::span<const char> rest{wire.data() + first->consumed,
                                      wire.size() - first->consumed};
    const auto second = parse_frame(rest);
    check(second.has_value() && second->fields[0] == "two",
          "the buffer advances by consumed to the next frame");
  }

  // ---- version_payload ----
  check(version_payload() == "v100..176", "version payload spans the client range");

  // ---- format_price_raw: integer-only decimal, tick-rounded ----
  {
    constexpr usfq::Price kEsTick = 250'000'000;  // 0.25
    check(format_price_raw(5'000'250'000'000, kEsTick) == "5000.25",
          "an exact tick price formats plainly");
    check(format_price_raw(5'000'000'000'000, kEsTick) == "5000",
          "a whole price drops the fraction");
    check(format_price_raw(5'000'260'000'000, kEsTick) == "5000.25",
          "an off-tick price rounds to the nearest tick");
    check(format_price_raw(-1'500'000'000, kEsTick) == "-1.5",
          "negative prices round and format with a sign");
    check(format_price_raw(1'234'000'000, 0) == "1.234",
          "tick 0 disables rounding and keeps the raw fraction");
  }

  std::printf("ib_wire: all checks passed\n");
  return 0;
}
