// SPDX-License-Identifier: MIT
#include "usfq/exec/client_id_store.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

#include <fcntl.h>
#include <limits.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace usfq::exec {
namespace {

constexpr std::size_t kStateSize = 32;
constexpr std::array<std::uint8_t, 8> kMagic{
    'U', 'S', 'F', 'Q', 'I', 'D', '0', '1'};
constexpr std::uint64_t kVersion = 1;
constexpr std::uint64_t kFnvOffset = 14695981039346656037ULL;
constexpr std::uint64_t kFnvPrime = 1099511628211ULL;

void put_u64(std::array<std::uint8_t, kStateSize>& bytes, std::size_t offset,
             std::uint64_t value) noexcept {
  for (std::size_t i = 0; i < 8; ++i) {
    bytes[offset + i] =
        static_cast<std::uint8_t>((value >> static_cast<unsigned>(i * 8)) & 0xffU);
  }
}

[[nodiscard]] std::uint64_t get_u64(
    const std::array<std::uint8_t, kStateSize>& bytes,
    std::size_t offset) noexcept {
  std::uint64_t value = 0;
  for (std::size_t i = 0; i < 8; ++i) {
    value |= static_cast<std::uint64_t>(bytes[offset + i])
             << static_cast<unsigned>(i * 8);
  }
  return value;
}

[[nodiscard]] std::uint64_t checksum(
    const std::array<std::uint8_t, kStateSize>& bytes) noexcept {
  std::uint64_t result = kFnvOffset;
  for (std::size_t i = 0; i < 24; ++i) {
    result ^= bytes[i];
    result *= kFnvPrime;
  }
  return result;
}

[[nodiscard]] bool read_exact(int fd,
                              std::array<std::uint8_t, kStateSize>& bytes) noexcept {
  std::size_t offset = 0;
  while (offset < bytes.size()) {
    const ssize_t count =
        ::pread(fd, bytes.data() + offset, bytes.size() - offset,
                static_cast<off_t>(offset));
    if (count == 0) return false;
    if (count < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    offset += static_cast<std::size_t>(count);
  }
  return true;
}

[[nodiscard]] bool write_exact(
    int fd, int directory_fd,
    const std::array<std::uint8_t, kStateSize>& bytes) noexcept {
  std::size_t offset = 0;
  while (offset < bytes.size()) {
    const ssize_t count =
        ::pwrite(fd, bytes.data() + offset, bytes.size() - offset,
                 static_cast<off_t>(offset));
    if (count < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    if (count == 0) return false;
    offset += static_cast<std::size_t>(count);
  }
  return ::ftruncate(fd, static_cast<off_t>(bytes.size())) == 0 &&
         ::fsync(fd) == 0 && ::fsync(directory_fd) == 0;
}

[[nodiscard]] int open_parent_directory(const char* path) noexcept {
  const char* slash = std::strrchr(path, '/');
  if (slash == nullptr) {
    return ::open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  }
  const std::size_t length =
      slash == path ? 1 : static_cast<std::size_t>(slash - path);
  if (length >= static_cast<std::size_t>(PATH_MAX)) return -1;
  std::array<char, PATH_MAX> parent{};
  std::memcpy(parent.data(), path, length);
  parent[length] = '\0';
  return ::open(parent.data(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

[[nodiscard]] std::array<std::uint8_t, kStateSize> encode(
    std::uint64_t reserved_through) noexcept {
  std::array<std::uint8_t, kStateSize> bytes{};
  for (std::size_t i = 0; i < kMagic.size(); ++i) bytes[i] = kMagic[i];
  put_u64(bytes, 8, kVersion);
  put_u64(bytes, 16, reserved_through);
  put_u64(bytes, 24, checksum(bytes));
  return bytes;
}

[[nodiscard]] bool decode(
    const std::array<std::uint8_t, kStateSize>& bytes,
    std::uint64_t& reserved_through) noexcept {
  for (std::size_t i = 0; i < kMagic.size(); ++i) {
    if (bytes[i] != kMagic[i]) return false;
  }
  if (get_u64(bytes, 8) != kVersion || get_u64(bytes, 24) != checksum(bytes)) {
    return false;
  }
  reserved_through = get_u64(bytes, 16);
  return true;
}

}  // namespace

ClientIdStore::~ClientIdStore() { close(); }

ClientIdStatus ClientIdStore::open(const std::filesystem::path& path,
                                   std::uint64_t block_size) noexcept {
  if (is_open() || path.empty() || block_size == 0) {
    return ClientIdStatus::InvalidArgument;
  }

  const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (fd < 0) return ClientIdStatus::IoError;
  const int directory_fd = open_parent_directory(path.c_str());
  if (directory_fd < 0) {
    static_cast<void>(::close(fd));
    return ClientIdStatus::IoError;
  }
  if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
    const ClientIdStatus result =
        errno == EWOULDBLOCK ? ClientIdStatus::Locked : ClientIdStatus::IoError;
    static_cast<void>(::close(fd));
    static_cast<void>(::close(directory_fd));
    return result;
  }

  struct stat state {};
  if (::fstat(fd, &state) != 0) {
    static_cast<void>(::flock(fd, LOCK_UN));
    static_cast<void>(::close(fd));
    static_cast<void>(::close(directory_fd));
    return ClientIdStatus::IoError;
  }

  std::uint64_t reserved = 0;
  if (state.st_size != 0) {
    if (state.st_size != static_cast<off_t>(kStateSize)) {
      static_cast<void>(::flock(fd, LOCK_UN));
      static_cast<void>(::close(fd));
      static_cast<void>(::close(directory_fd));
      return ClientIdStatus::Corrupt;
    }
    std::array<std::uint8_t, kStateSize> bytes{};
    if (!read_exact(fd, bytes) || !decode(bytes, reserved)) {
      static_cast<void>(::flock(fd, LOCK_UN));
      static_cast<void>(::close(fd));
      static_cast<void>(::close(directory_fd));
      return ClientIdStatus::Corrupt;
    }
  }

  fd_ = fd;
  directory_fd_ = directory_fd;
  block_size_ = block_size;
  reserved_through_ = reserved;
  next_ = reserved == std::numeric_limits<std::uint64_t>::max()
              ? reserved
              : reserved + 1;
  const ClientIdStatus result = reserve_next_block();
  if (result != ClientIdStatus::Ok) close();
  return result;
}

void ClientIdStore::close() noexcept {
  if (!is_open()) return;
  static_cast<void>(::flock(fd_, LOCK_UN));
  static_cast<void>(::close(fd_));
  static_cast<void>(::close(directory_fd_));
  fd_ = -1;
  directory_fd_ = -1;
  block_size_ = 0;
  next_ = 1;
  reserved_through_ = 0;
}

ClientIdStatus ClientIdStore::next_id(std::uint64_t& id) noexcept {
  if (!is_open()) return ClientIdStatus::NotOpen;
  if (next_ == 0 || next_ > reserved_through_) return ClientIdStatus::Exhausted;
  id = next_;
  ++next_;
  return ClientIdStatus::Ok;
}

ClientIdStatus ClientIdStore::reserve_next_block() noexcept {
  if (!is_open()) return ClientIdStatus::NotOpen;
  if (next_ <= reserved_through_) return ClientIdStatus::InvalidArgument;
  if (reserved_through_ >
      std::numeric_limits<std::uint64_t>::max() - block_size_) {
    return ClientIdStatus::Exhausted;
  }

  const std::uint64_t new_reserved = reserved_through_ + block_size_;
  const auto bytes = encode(new_reserved);
  if (!write_exact(fd_, directory_fd_, bytes)) {
    return ClientIdStatus::IoError;
  }
  next_ = reserved_through_ + 1;
  reserved_through_ = new_reserved;
  return ClientIdStatus::Ok;
}

}  // namespace usfq::exec
