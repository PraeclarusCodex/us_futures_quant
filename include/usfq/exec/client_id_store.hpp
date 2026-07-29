// SPDX-License-Identifier: MIT
// Durable monotonic client-order ID blocks. All file I/O is control-plane work;
// next_id() only consumes an already-persisted in-memory reservation.
#pragma once

#include <cstdint>
#include <filesystem>

namespace usfq::exec {

enum class ClientIdStatus : std::uint8_t {
  Ok = 0,
  InvalidArgument,
  NotOpen,
  Locked,
  IoError,
  Corrupt,
  Exhausted,
};

class ClientIdStore {
 public:
  ClientIdStore() noexcept = default;
  ~ClientIdStore();

  ClientIdStore(const ClientIdStore&) = delete;
  ClientIdStore& operator=(const ClientIdStore&) = delete;
  ClientIdStore(ClientIdStore&&) = delete;
  ClientIdStore& operator=(ClientIdStore&&) = delete;

  // Opens and exclusively locks the state file, then durably reserves a block.
  // Unused IDs are intentionally skipped after restart.
  [[nodiscard]] ClientIdStatus open(const std::filesystem::path& path,
                                    std::uint64_t block_size = 4096) noexcept;
  void close() noexcept;

  // Hot-path safe: no allocation, locks, syscalls, or exceptions.
  [[nodiscard]] ClientIdStatus next_id(std::uint64_t& id) noexcept;

  // Control-plane call used before the current in-memory block is exhausted.
  [[nodiscard]] ClientIdStatus reserve_next_block() noexcept;

  [[nodiscard]] bool is_open() const noexcept { return fd_ >= 0; }
  [[nodiscard]] std::uint64_t remaining() const noexcept {
    return next_ <= reserved_through_ ? reserved_through_ - next_ + 1 : 0;
  }
  [[nodiscard]] std::uint64_t reserved_through() const noexcept {
    return reserved_through_;
  }

 private:
  int fd_{-1};
  int directory_fd_{-1};
  std::uint64_t block_size_{};
  std::uint64_t next_{1};
  std::uint64_t reserved_through_{};
};

[[nodiscard]] constexpr const char* client_id_status_name(
    ClientIdStatus status) noexcept {
  switch (status) {
    case ClientIdStatus::Ok: return "ok";
    case ClientIdStatus::InvalidArgument: return "invalid_argument";
    case ClientIdStatus::NotOpen: return "not_open";
    case ClientIdStatus::Locked: return "locked";
    case ClientIdStatus::IoError: return "io_error";
    case ClientIdStatus::Corrupt: return "corrupt";
    case ClientIdStatus::Exhausted: return "exhausted";
  }
  return "unknown";
}

}  // namespace usfq::exec
