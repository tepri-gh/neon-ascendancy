#include "squad_tactics.hpp"

#include <algorithm>
#include <cmath>

namespace neon::sim {

namespace {

double Dist2D(const GarrisonPoint& a, const GarrisonPoint& b) {
  const double dx = a.x - b.x;
  const double dy = a.y - b.y;
  return std::hypot(dx, dy);
}

}  // namespace

void StepFireteamEchelon(
    FireteamEchelonState& state,
    float dt_sec,
    const std::vector<EchelonUnitSample>& units,
    const FireteamEchelonConfig& cfg) {
  if (state.released_fireteams < 1) {
    state.released_fireteams = 1;
  }

  int32_t total_fireteams = 0;
  bool has_waiting_spawned = false;
  for (const auto& u : units) {
    const int32_t ft = FireteamIdForSlot(u.slot_index);
    if (ft + 1 > total_fireteams) {
      total_fireteams = ft + 1;
    }
    if (u.spawned && u.alive && ft >= state.released_fireteams) {
      has_waiting_spawned = true;
    }
  }
  if (state.released_fireteams >= total_fireteams) {
    return;
  }

  const float clamped_dt = std::max(0.0f, dt_sec);
  const float min_hold = std::max(0.0f, cfg.min_hold_sec);
  const float max_hold = std::max(min_hold, cfg.max_hold_sec);

  // Skip over empty/dead preceding fireteams immediately so casualties never
  // stall trailing fireteams.
  auto eval_prev_fireteam = [&](int32_t prev_ft, int32_t& out_living, bool& out_all_cleared) {
    out_living = 0;
    out_all_cleared = true;
    for (const auto& u : units) {
      if (!u.spawned || !u.alive) {
        continue;
      }
      if (FireteamIdForSlot(u.slot_index) != prev_ft) {
        continue;
      }
      ++out_living;
      if (Dist2D(u.pos, u.spawn_pos) < cfg.clear_dist_m) {
        out_all_cleared = false;
      }
    }
  };

  if (!has_waiting_spawned) {
    // No later fireteam has spawned yet; track elapsed time up to max_hold so
    // a late spawn batch can move promptly if the prior fireteam already cleared,
    // without prematurely releasing fireteams that aren't on the field yet.
    if (state.started) {
      state.since_last_release_sec = std::min(max_hold, state.since_last_release_sec + clamped_dt);
    } else {
      state.started = true;
    }
    return;
  }

  int32_t prev_living = 0;
  bool prev_all_cleared = true;
  eval_prev_fireteam(state.released_fireteams - 1, prev_living, prev_all_cleared);

  // On the very first tick when Fireteam 0 is still standing at spawn_pos
  // receiving its opening MoveTo order, arm the echelon clock at 0 so Fireteam 0
  // gets the full min/max window to move before Fireteam 1 releases. If Fireteam 0
  // has already cleared spawn_pos (e.g. mid-advance start), advance normally.
  if (!state.started) {
    state.started = true;
    if (prev_living > 0 && !prev_all_cleared) {
      return;
    }
  }

  state.since_last_release_sec += clamped_dt;

  while (state.released_fireteams < total_fireteams) {
    eval_prev_fireteam(state.released_fireteams - 1, prev_living, prev_all_cleared);
    if (prev_living == 0) {
      ++state.released_fireteams;
      state.since_last_release_sec = 0.0f;
      continue;
    }
    const bool ready_by_clearance =
        prev_all_cleared && (state.since_last_release_sec + 1e-5f >= min_hold);
    const bool ready_by_timeout = state.since_last_release_sec + 1e-5f >= max_hold;
    if (ready_by_clearance || ready_by_timeout) {
      ++state.released_fireteams;
      state.since_last_release_sec = 0.0f;
    }
    // Release at most one live fireteam per tick so trailing teams never dogpile.
    break;
  }
}

bool IsFireteamReleased(const FireteamEchelonState& state, int32_t slot_index) {
  const int32_t released = std::max(1, state.released_fireteams);
  return FireteamIdForSlot(slot_index) < released;
}

PortalStaggerQueue MakePortalStaggerQueue(const PortalStaggerConfig& cfg) {
  PortalStaggerQueue q;
  q.order = cfg.order;
  return q;
}

void StepPortalStagger(
    PortalStaggerQueue& queue,
    float dt_sec,
    const std::array<PortalSlotSample, kFireteamSize>& slots,
    const PortalStaggerConfig& cfg) {
  auto find_sample = [&](int32_t slot_id) -> const PortalSlotSample* {
    for (const auto& s : slots) {
      if (s.present && s.slot_id == slot_id) {
        return &s;
      }
    }
    return nullptr;
  };

  auto skip_inactive_or_completed = [&]() {
    while (queue.released_count < kFireteamSize) {
      const int32_t slot_id = queue.order[static_cast<size_t>(queue.released_count)];
      const PortalSlotSample* s = find_sample(slot_id);
      if (s == nullptr || s->completed) {
        ++queue.released_count;
      } else {
        break;
      }
    }
  };

  const float clamped_dt = std::max(0.0f, dt_sec);
  const float min_delay = std::max(0.0f, cfg.min_delay_sec);
  const float max_delay = std::max(min_delay, cfg.max_delay_sec);
  float remaining_dt = clamped_dt;

  // Release the first present, non-completed slot immediately once the portal opens.
  if (queue.last_active_order_idx < 0) {
    skip_inactive_or_completed();
    if (queue.released_count >= kFireteamSize) {
      return;
    }
    const int32_t slot_id = queue.order[static_cast<size_t>(queue.released_count)];
    const PortalSlotSample* s = find_sample(slot_id);
    queue.last_active_order_idx = queue.released_count;
    queue.last_release_origin = s->pos;
    queue.has_last_origin = true;
    ++queue.released_count;
    queue.since_last_release_sec = 0.0f;
    // On fine live ticks (<= max_delay), let the newly released unit start
    // moving before advancing the next slot. On coarse multi-second ticks,
    // allow remaining_dt to step subsequent slots cleanly.
    if (remaining_dt <= max_delay) {
      return;
    }
  }

  while (queue.released_count < kFireteamSize) {
    skip_inactive_or_completed();
    if (queue.released_count >= kFireteamSize) {
      break;
    }

    const int32_t prev_slot_id =
        queue.order[static_cast<size_t>(queue.last_active_order_idx)];
    const PortalSlotSample* prev = find_sample(prev_slot_id);
    const bool prev_gone_or_done = (prev == nullptr || prev->completed);
    const bool prev_cleared_space =
        prev_gone_or_done ||
        (queue.has_last_origin &&
         Dist2D(prev->pos, queue.last_release_origin) >= cfg.clear_move_m);

    const float needed_sec =
        prev_gone_or_done ? 0.0f : (prev_cleared_space ? min_delay : max_delay);
    const float wait_left = std::max(0.0f, needed_sec - queue.since_last_release_sec);

    if (remaining_dt + 1e-5f < wait_left) {
      queue.since_last_release_sec += remaining_dt;
      break;
    }

    remaining_dt = std::max(0.0f, remaining_dt - wait_left);
    const int32_t next_slot_id = queue.order[static_cast<size_t>(queue.released_count)];
    const PortalSlotSample* next = find_sample(next_slot_id);
    queue.last_active_order_idx = queue.released_count;
    queue.last_release_origin = next->pos;
    queue.has_last_origin = true;
    ++queue.released_count;
    queue.since_last_release_sec = 0.0f;

    // On fine ticks, release at most one newly active unit per tick so it
    // actually receives its MoveTo command before the next unit's timer runs.
    if (clamped_dt <= max_delay) {
      break;
    }
  }
}

bool IsPortalSlotReleased(const PortalStaggerQueue& queue, int32_t slot_id) {
  if (slot_id < 0 || slot_id >= kFireteamSize) {
    return queue.released_count >= kFireteamSize;
  }
  const int32_t limit = std::clamp(queue.released_count, 0, kFireteamSize);
  for (int32_t i = 0; i < limit; ++i) {
    if (queue.order[static_cast<size_t>(i)] == slot_id) {
      return true;
    }
  }
  return false;
}

}  // namespace neon::sim
