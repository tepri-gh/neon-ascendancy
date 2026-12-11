#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <random>
#include <string>

namespace neon::test {

// Creates an isolated per-test temporary directory under temp_directory_path()
// and removes it (including SQLite .db/-wal/-shm files) on scope exit so
// concurrent test processes never collide on /tmp.
struct ScopedTempDir {
  std::filesystem::path dir;

  ScopedTempDir() {
    static std::atomic<uint64_t> counter{0};
    std::random_device rd;
    const auto base = std::filesystem::temp_directory_path();
    const auto tick = static_cast<uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    for (int attempt = 0; attempt < 64; ++attempt) {
      const uint64_t seq = counter.fetch_add(1, std::memory_order_relaxed);
      const uint64_t salt =
          (static_cast<uint64_t>(rd()) << 32U) ^ static_cast<uint64_t>(rd());
      const auto candidate =
          base / ("neon_test_" + std::to_string(tick) + "_" +
                  std::to_string(seq) + "_" + std::to_string(salt));
      std::error_code ec;
      if (std::filesystem::create_directory(candidate, ec) && !ec) {
        dir = candidate;
        return;
      }
    }
  }

  ~ScopedTempDir() {
    if (!dir.empty()) {
      std::error_code ec;
      std::filesystem::remove_all(dir, ec);
    }
  }

  ScopedTempDir(const ScopedTempDir&) = delete;
  ScopedTempDir& operator=(const ScopedTempDir&) = delete;

  [[nodiscard]] bool Ok() const { return !dir.empty(); }
  [[nodiscard]] std::string Path(const char* filename) const {
    return (dir / filename).string();
  }
};

}  // namespace neon::test
