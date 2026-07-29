// SPDX-License-Identifier: MIT
#include <cstdio>
#include <filesystem>
#include <system_error>

#include <unistd.h>

#include "test_support.hpp"
#include "usfq/exec/client_id_store.hpp"

int main() {
  using usfq::exec::ClientIdStatus;
  using usfq::test::check;
  std::printf("persistent client-order ID tests\n");

  const std::filesystem::path path =
      std::filesystem::temp_directory_path() /
      ("usfq-client-id-" + std::to_string(static_cast<long long>(::getpid())));
  std::error_code error;
  static_cast<void>(std::filesystem::remove(path, error));

  usfq::exec::ClientIdStore store;
  check(store.open(path, 4) == ClientIdStatus::Ok,
        "new state file reserves the first block");
  check(store.reserved_through() == 4 && store.remaining() == 4,
        "reservation high-water mark is durable before use");

  usfq::exec::ClientIdStore contender;
  check(contender.open(path, 4) == ClientIdStatus::Locked,
        "a second process handle cannot share the ID state");

  std::uint64_t id = 0;
  check(store.next_id(id) == ClientIdStatus::Ok && id == 1,
        "first ID starts at one");
  check(store.next_id(id) == ClientIdStatus::Ok && id == 2,
        "IDs increase in memory without another reservation");
  store.close();

  usfq::exec::ClientIdStore restarted;
  check(restarted.open(path, 4) == ClientIdStatus::Ok,
        "restart opens valid persisted state");
  check(restarted.next_id(id) == ClientIdStatus::Ok && id == 5,
        "restart skips unused IDs from the previous durable block");
  check(restarted.next_id(id) == ClientIdStatus::Ok && id == 6,
        "restarted sequence remains monotonic");
  check(restarted.next_id(id) == ClientIdStatus::Ok && id == 7,
        "reserved block supplies its third ID");
  check(restarted.next_id(id) == ClientIdStatus::Ok && id == 8,
        "reserved block supplies its final ID");
  check(restarted.next_id(id) == ClientIdStatus::Exhausted,
        "hot-path allocator fails instead of doing file I/O");
  check(restarted.reserve_next_block() == ClientIdStatus::Ok,
        "control plane can durably reserve another block");
  check(restarted.next_id(id) == ClientIdStatus::Ok && id == 9,
        "next block continues strictly above persisted high-water mark");
  restarted.close();

  std::FILE* corrupt = std::fopen(path.c_str(), "wb");
  check(corrupt != nullptr, "corruption fixture opens");
  if (corrupt != nullptr) {
    static constexpr char bytes[] = "not-a-valid-client-id-state";
    check(std::fwrite(bytes, 1, sizeof(bytes), corrupt) == sizeof(bytes),
          "corruption fixture writes");
    check(std::fclose(corrupt) == 0, "corruption fixture closes");
  }
  usfq::exec::ClientIdStore corrupted;
  check(corrupted.open(path, 4) == ClientIdStatus::Corrupt,
        "corrupt or torn state fails closed");

  static_cast<void>(std::filesystem::remove(path, error));
  return usfq::test::finish();
}
