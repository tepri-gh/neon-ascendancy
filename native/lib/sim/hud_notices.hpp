#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>

namespace neon::sim {

enum class HudPriority : uint8_t { Ambient, Breaking, High };

struct HudNotice {
  std::string text;
  HudPriority priority = HudPriority::Ambient;
  bool warning = false;
  int32_t node_id = 0; // Append the localized venue name at the game boundary.

  bool operator==(const HudNotice&) const = default;
};

class HudNoticeQueue {
 public:
  void Push(HudNotice notice);
  [[nodiscard]] std::optional<HudNotice> Poll(std::chrono::steady_clock::time_point now);

 private:
  static constexpr size_t kCapacity = 8;
  static constexpr auto kAmbientInterval = std::chrono::seconds(90);
  std::deque<HudNotice> notices_;
  std::optional<std::chrono::steady_clock::time_point> last_ambient_;
};

} // namespace neon::sim
