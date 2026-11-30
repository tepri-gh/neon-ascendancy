#pragma once

#include <cstdint>
#include <vector>

namespace neon::sim {

// Hierarchical simulation clock anchored to real Night City schedule boundaries:
//   - Hourly ticks at every :00 (3,600 s)
//   - City Hall daily opening at 06:00 (21,600 s past midnight; resets rejected claim rolls)
//   - Daily settlement & NYSE-style Stock Market Open at 09:30 (34,200 s past midnight)
//   - Weekly settlement on every 7th Daily settlement (09:30)
//
// Driven strictly by in-game GameTime seconds so sleep, time-skip, and save/reload
// produce identical deterministic tick sequences. Pure C++20: zero OS/SQLite/engine deps.

inline constexpr int32_t kSecondsPerMinute = 60;
inline constexpr int32_t kSecondsPerHour = 3600;
inline constexpr int32_t kHoursPerDay = 24;
inline constexpr int32_t kDaysPerWeek = 7;
inline constexpr int32_t kSecondsPerDay = kSecondsPerHour * kHoursPerDay;
inline constexpr int32_t kSecondsPerWeek = kSecondsPerDay * kDaysPerWeek;
inline constexpr int32_t kDefaultMaxCatchupHours = 720; // 30 in-game days

// Daily boundary offsets from 00:00 (seconds).
inline constexpr int32_t kCityHallOpenOffsetSeconds = 6 * kSecondsPerHour;                    // 06:00
inline constexpr int32_t kDailySettlementOffsetSeconds = 9 * kSecondsPerHour + 30 * 60;       // 09:30 (Market Open)
inline constexpr int32_t kMarketPreOpenOffsetSeconds = 4 * kSecondsPerHour;                   // 04:00 (NYSE Pre-Market)
inline constexpr int32_t kMarketRegularOpenOffsetSeconds = kDailySettlementOffsetSeconds;     // 09:30 (NYSE Open)
inline constexpr int32_t kMarketRegularCloseOffsetSeconds = 16 * kSecondsPerHour;             // 16:00 (NYSE Close)
inline constexpr int32_t kMarketAfterCloseOffsetSeconds = 20 * kSecondsPerHour;               // 20:00 (NYSE After-Hours Close)

enum class TickCadence : uint8_t {
  Hourly = 0,
  CityHallOpen = 1, // 06:00 daily boundary (re-opens claim filing after rejected rolls)
  Daily = 2,        // 09:30 daily settlement (aligned with Market Open)
  Weekly = 3,       // Every 7th 09:30 daily settlement
};

enum class MarketSessionPhase : uint8_t {
  Closed = 0,
  PreMarket = 1,    // Mon-Fri 04:00 .. 09:30
  RegularOpen = 2,  // Mon-Fri 09:30 .. 16:00
  AfterHours = 3,   // Mon-Fri 16:00 .. 20:00
};

struct TickEvent {
  TickCadence cadence = TickCadence::Hourly;
  int32_t game_seconds = 0;
  int32_t hour_index = 0;
  int32_t day_index = 0;
  int32_t week_index = 0;
};

struct HierarchicalClock {
  int32_t last_processed_seconds = 0;
  int32_t hour_index = 0;
  int32_t city_hall_day_index = 0;
  int32_t day_index = 0;
  int32_t week_index = 0;

  [[nodiscard]] int32_t SecondOfDay() const {
    const int32_t m = last_processed_seconds % kSecondsPerDay;
    return (m < 0) ? (m + kSecondsPerDay) : m;
  }
  [[nodiscard]] int32_t HourOfDay() const { return SecondOfDay() / kSecondsPerHour; }
  [[nodiscard]] int32_t CalendarDay() const { return last_processed_seconds / kSecondsPerDay; }
  [[nodiscard]] int32_t DayOfWeek() const { return CalendarDay() % kDaysPerWeek; } // 0=Mon .. 6=Sun
};

struct ClockAdvanceResult {
  int32_t hours_settled = 0;
  int32_t city_hall_opens_settled = 0;
  int32_t days_settled = 0;
  int32_t weeks_settled = 0;
  int32_t hours_skipped_over_cap = 0;
  std::vector<TickEvent> ticks;
};

[[nodiscard]] const char* TickCadenceName(TickCadence cadence);
[[nodiscard]] const char* MarketSessionPhaseName(MarketSessionPhase phase);

// NYSE-modeled stock market session helper (day 0 = Monday; Sat/Sun = days 5, 6 closed).
[[nodiscard]] MarketSessionPhase GetMarketSessionPhase(int32_t game_seconds);
[[nodiscard]] bool IsStockMarketOpen(int32_t game_seconds);

// Returns the absolute GameTime second of the next 06:00 AM City Hall opening strictly after game_seconds.
[[nodiscard]] int32_t NextCityHallOpenSeconds(int32_t game_seconds);

// Advances clock from last_processed_seconds to current_game_seconds in strict chronological
// order across Hourly (:00), CityHallOpen (06:00), Daily (09:30), and Weekly (every 7th 09:30).
// Caps simulated span per call at max_catchup_hours while advancing remaining time cleanly.
[[nodiscard]] ClockAdvanceResult AdvanceHierarchicalClock(
    HierarchicalClock& clock,
    int32_t current_game_seconds,
    int32_t max_catchup_hours = kDefaultMaxCatchupHours);

} // namespace neon::sim
