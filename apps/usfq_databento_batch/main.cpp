// SPDX-License-Identifier: MIT
// Control-plane batch downloader. The official client verifies size and SHA-256.
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>

#include <databento/historical.hpp>

namespace {

void usage(const char* executable) {
  std::fprintf(stderr, "usage: %s --job <Databento-job-id> --output <directory>\n",
               executable);
}

}  // namespace

int main(int argc, char** argv) {
  std::string_view job_id;
  std::filesystem::path output;
  for (int i = 1; i < argc; ++i) {
    const std::string_view argument{argv[i]};
    if (argument == "--job" && i + 1 < argc) {
      job_id = argv[++i];
    } else if (argument == "--output" && i + 1 < argc) {
      output = argv[++i];
    } else {
      usage(argv[0]);
      return 64;
    }
  }
  if (job_id.empty() || output.empty()) {
    usage(argv[0]);
    return 64;
  }

  try {
    auto client =
        databento::Historical::Builder().SetKeyFromEnv().Build();
    const databento::BatchJob job =
        client.BatchGetJobDetails(std::string{job_id});
    if (job.state != databento::JobState::Done) {
      std::fprintf(stderr, "batch job %.*s is %s, not done\n",
                   static_cast<int>(job_id.size()), job_id.data(),
                   databento::ToString(job.state));
      return 75;
    }

    const auto files = client.BatchListFiles(std::string{job_id});
    std::uint64_t required = 0;
    for (const databento::BatchFileDesc& file : files) {
      if (file.size > std::numeric_limits<std::uint64_t>::max() - required) {
        std::fprintf(stderr, "batch file sizes overflow\n");
        return 74;
      }
      required += file.size;
    }
    std::filesystem::create_directories(output);
    const std::filesystem::space_info space =
        std::filesystem::space(output);
    constexpr std::uint64_t kSafetyReserve = 100ULL * 1024ULL * 1024ULL;
    if (space.available < required ||
        space.available - required < kSafetyReserve) {
      std::fprintf(stderr,
                   "insufficient disk: required=%llu available=%llu "
                   "safety_reserve=%llu\n",
                   static_cast<unsigned long long>(required),
                   static_cast<unsigned long long>(space.available),
                   static_cast<unsigned long long>(kSafetyReserve));
      return 73;
    }

    const auto paths =
        client.BatchDownload(output, std::string{job_id});
    std::printf(
        "job=%.*s state=done cost_usd=%.9f records=%llu billed_bytes=%llu "
        "download_bytes=%llu files=%zu\n",
        static_cast<int>(job_id.size()), job_id.data(), job.cost_usd,
        static_cast<unsigned long long>(job.record_count),
        static_cast<unsigned long long>(job.billed_size),
        static_cast<unsigned long long>(required), paths.size());
    for (const std::filesystem::path& path : paths) {
      std::printf("verified=%s bytes=%llu\n", path.c_str(),
                  static_cast<unsigned long long>(
                      std::filesystem::file_size(path)));
    }
  } catch (const std::exception& error) {
    std::fprintf(stderr, "Databento batch error: %s\n", error.what());
    return 69;
  }
  return 0;
}
