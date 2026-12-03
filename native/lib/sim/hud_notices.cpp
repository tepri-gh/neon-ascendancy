#include "hud_notices.hpp"

#include <algorithm>
#include <utility>

namespace neon::sim {

void HudNoticeQueue::Push(HudNotice notice) {
  if (notice.text.empty() || std::find(notices_.begin(), notices_.end(), notice) != notices_.end()) {
    return;
  }
  if (notice.priority != HudPriority::High) {
    // Keep only the strongest pending city item and refresh it with newer news
    // of equal importance. Sim catch-up can generate days of headlines at once.
    const auto pending = std::find_if(notices_.begin(), notices_.end(), [](const HudNotice& item) {
      return item.priority != HudPriority::High;
    });
    if (pending != notices_.end()) {
      if (notice.priority >= pending->priority) {
        *pending = std::move(notice);
      }
      return;
    }
    if (notices_.size() == kCapacity) {
      return;
    }
  } else if (notices_.size() == kCapacity) {
    // Evict city news first. If all eight slots hold urgent notices, keep the
    // newest eight in arrival order.
    const auto lowest = std::min_element(notices_.begin(), notices_.end(),
        [](const HudNotice& left, const HudNotice& right) {
          return left.priority < right.priority;
        });
    notices_.erase(lowest);
  }
  notices_.push_back(std::move(notice));
}

std::optional<HudNotice> HudNoticeQueue::Poll(std::chrono::steady_clock::time_point now) {
  if (notices_.empty()) {
    return std::nullopt;
  }
  const auto next = std::find_if(notices_.begin(), notices_.end(), [](const HudNotice& item) {
    return item.priority == HudPriority::High;
  });
  if (next != notices_.end()) {
    HudNotice notice = std::move(*next);
    notices_.erase(next);
    return notice;
  }
  if (last_ambient_ && now - *last_ambient_ < kAmbientInterval) {
    return std::nullopt;
  }
  last_ambient_ = now;
  HudNotice notice = std::move(notices_.front());
  notices_.pop_front();
  return notice;
}

} // namespace neon::sim
