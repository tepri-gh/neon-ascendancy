#include "clock.hpp"

#include <algorithm>
#include <cstdint>

namespace neon::sim {

namespace {

int32_t FloorDiv(int32_t a, int32_t b) {
  int32_t q = a / b;
  const int32_t r = a % b;
  if (r != 0 && ((r < 0) != (b < 0))) {
    --q;
  }
  return q;
}

int32_t NextBoundaryAfter(int32_t t, int32_t period, int32_t offset) {
  // Smallest k*period + offset strictly greater than t.
  const int32_t k = FloorDiv(t - offset, period) + 1;
  return k * period + offset;
}

int32_t CountBoundariesInRange(int32_t start_excl, int32_t end_incl, int32_t period, int32_t offset) {
  if (end_incl <= start_excl) {
    return 0;
  }
  const int32_t first_k = FloorDiv(start_excl - offset, period) + 1;
  const int32_t last_k = FloorDiv(end_incl - offset, period);
  return std::max(0, last_k - first_k + 1);
}

} // namespace

const char* TickCadenceName(TickCadence cadence) {
  switch (cadence) {
    case TickCadence::Hourly:
      return "hourly";
    case TickCadence::CityHallOpen:
      return "city_hall_open";
    case TickCadence::Daily:
      return "daily";
    case TickCadence::Weekly:
      return "weekly";
  }
  return "hourly";
}

const char* MarketSessionPhaseName(MarketSessionPhase phase) {
  switch (phase) {
    case MarketSessionPhase::Closed:
      return "closed";
    case MarketSessionPhase::PreMarket:
      return "pre_market";
    case MarketSessionPhase::RegularOpen:
      return "regular_open";
    case MarketSessionPhase::AfterHours:
      return "after_hours";
  }
  return "closed";
}

MarketSessionPhase GetMarketSessionPhase(int32_t game_seconds) {
  const int32_t day = FloorDiv(game_seconds, kSecondsPerDay);
  int32_t dow = day % kDaysPerWeek;
  if (dow < 0) {
    dow += kDaysPerWeek;
  }
  // Days 0..4 = Mon..Fri, Days 5..6 = Sat..Sun (closed).
  if (dow >= 5) {
    return MarketSessionPhase::Closed;
  }
  int32_t sod = game_seconds % kSecondsPerDay;
  if (sod < 0) {
    sod += kSecondsPerDay;
  }
  if (sod >= kMarketRegularOpenOffsetSeconds && sod < kMarketRegularCloseOffsetSeconds) {
    return MarketSessionPhase::RegularOpen;
  }
  if (sod >= kMarketPreOpenOffsetSeconds && sod < kMarketRegularOpenOffsetSeconds) {
    return MarketSessionPhase::PreMarket;
  }
  if (sod >= kMarketRegularCloseOffsetSeconds && sod < kMarketAfterCloseOffsetSeconds) {
    return MarketSessionPhase::AfterHours;
  }
  return MarketSessionPhase::Closed;
}

bool IsStockMarketOpen(int32_t game_seconds) {
  return GetMarketSessionPhase(game_seconds) == MarketSessionPhase::RegularOpen;
}

int32_t NextCityHallOpenSeconds(int32_t game_seconds) {
  return NextBoundaryAfter(game_seconds, kSecondsPerDay, kCityHallOpenOffsetSeconds);
}

ClockAdvanceResult AdvanceHierarchicalClock(
    HierarchicalClock& clock,
    int32_t current_game_seconds,
    int32_t max_catchup_hours) {
  ClockAdvanceResult res;
  if (current_game_seconds <= clock.last_processed_seconds) {
    return res;
  }

  const int32_t cap_hours = std::max(1, max_catchup_hours);
  const int64_t cap_span = static_cast<int64_t>(cap_hours) * static_cast<int64_t>(kSecondsPerHour);
  const int64_t total_delta =
      static_cast<int64_t>(current_game_seconds) - static_cast<int64_t>(clock.last_processed_seconds);
  const int32_t sim_end = (total_delta > cap_span)
                              ? static_cast<int32_t>(clock.last_processed_seconds + cap_span)
                              : current_game_seconds;

  int32_t next_hour = NextBoundaryAfter(clock.last_processed_seconds, kSecondsPerHour, 0);
  int32_t next_cityhall =
      NextBoundaryAfter(clock.last_processed_seconds, kSecondsPerDay, kCityHallOpenOffsetSeconds);
  int32_t next_daily =
      NextBoundaryAfter(clock.last_processed_seconds, kSecondsPerDay, kDailySettlementOffsetSeconds);

  while (true) {
    const int32_t earliest = std::min({next_hour, next_cityhall, next_daily});
    if (earliest > sim_end) {
      break;
    }

    clock.last_processed_seconds = earliest;

    // Deterministic order when boundaries coincide at the same second:
    // Hourly -> CityHallOpen -> Daily -> Weekly.
    if (next_hour == earliest) {
      clock.hour_index += 1;
      res.hours_settled += 1;
      res.ticks.push_back(TickEvent{
          TickCadence::Hourly,
          earliest,
          clock.hour_index,
          clock.day_index,
          clock.week_index,
      });
      next_hour += kSecondsPerHour;
    }

    if (next_cityhall == earliest) {
      clock.city_hall_day_index += 1;
      res.city_hall_opens_settled += 1;
      res.ticks.push_back(TickEvent{
          TickCadence::CityHallOpen,
          earliest,
          clock.hour_index,
          clock.day_index,
          clock.week_index,
      });
      next_cityhall += kSecondsPerDay;
    }

    if (next_daily == earliest) {
      clock.day_index += 1;
      res.days_settled += 1;
      res.ticks.push_back(TickEvent{
          TickCadence::Daily,
          earliest,
          clock.hour_index,
          clock.day_index,
          clock.week_index,
      });
      if ((clock.day_index % kDaysPerWeek) == 0) {
        clock.week_index += 1;
        res.weeks_settled += 1;
        res.ticks.push_back(TickEvent{
            TickCadence::Weekly,
            earliest,
            clock.hour_index,
            clock.day_index,
            clock.week_index,
        });
      }
      next_daily += kSecondsPerDay;
    }
  }

  // Advance cursor to sim_end (preserving exact sub-boundary remainder),
  // and if total_delta exceeded cap_span, fast-forward skipped boundaries cleanly.
  clock.last_processed_seconds = sim_end;
  if (current_game_seconds > sim_end) {
    const int32_t skipped_hours =
        CountBoundariesInRange(sim_end, current_game_seconds, kSecondsPerHour, 0);
    const int32_t skipped_ch = CountBoundariesInRange(
        sim_end, current_game_seconds, kSecondsPerDay, kCityHallOpenOffsetSeconds);
    const int32_t skipped_days = CountBoundariesInRange(
        sim_end, current_game_seconds, kSecondsPerDay, kDailySettlementOffsetSeconds);

    res.hours_skipped_over_cap = skipped_hours;
    clock.hour_index += skipped_hours;
    clock.city_hall_day_index += skipped_ch;
    clock.day_index += skipped_days;
    clock.week_index = clock.day_index / kDaysPerWeek;
    clock.last_processed_seconds = current_game_seconds;
  }

  return res;
}

} // namespace neon::sim
