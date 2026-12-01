#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "garrison.hpp"

namespace neon::sim {

// Reusable tactical squad choreography primitives shared by node assaults,
// lift boarding/disembarking, and future QRF/breach/convoy behaviors.
// Pure C++20: zero OS, SQLite, RED4ext, or engine dependencies.

inline constexpr int32_t kFireteamSize = 4;

[[nodiscard]] constexpr int32_t FireteamIdForSlot(int32_t slot_index) {
  return slot_index >= 0 ? (slot_index / kFireteamSize) : 0;
}

[[nodiscard]] constexpr int32_t FireteamMemberIndex(int32_t slot_index) {
  return slot_index >= 0 ? (slot_index % kFireteamSize) : 0;
}

// ---------------------------------------------------------------------------
// 1. Fireteam Echelon Advance
// ---------------------------------------------------------------------------
// Moves large squads in staggered 4-man fireteams instead of ordering all
// 16-32 units into narrow stairs/alleys/corridors simultaneously.
// Fireteam 0 always advances immediately; Fireteam g holds until Fireteam g-1's
// trailing living unit clears `clear_dist_m` from its spawn anchor AND
// `min_hold_sec` has elapsed (with a `max_hold_sec` fail-open cap so a single
// snagged unit never deadlocks the squad).

struct EchelonUnitSample {
  int32_t slot_index = 0;
  bool spawned = false;
  bool alive = false;
  GarrisonPoint spawn_pos;
  GarrisonPoint pos;
};

struct FireteamEchelonConfig {
  float min_hold_sec = 4.0f;
  float max_hold_sec = 7.0f;
  double clear_dist_m = 14.0;
};

struct FireteamEchelonState {
  int32_t released_fireteams = 1;
  float since_last_release_sec = 0.0f;
  bool started = false;
};

void StepFireteamEchelon(
    FireteamEchelonState& state,
    float dt_sec,
    const std::vector<EchelonUnitSample>& units,
    const FireteamEchelonConfig& cfg = {});

[[nodiscard]] bool IsFireteamReleased(
    const FireteamEchelonState& state,
    int32_t slot_index);

// ---------------------------------------------------------------------------
// 2. Portal / Chokepoint Stagger Queue
// ---------------------------------------------------------------------------
// Ordered slot-by-slot release queue for narrow doorways, breach thresholds,
// and elevator cabs (back-to-front boarding {0, 1, 2, 3}; front-to-back
// disembarking {2, 3, 0, 1}). Uses hybrid clearance + time gating: slot k
// releases after `min_delay_sec` once slot k-1 has moved `clear_move_m` from
// its release position (or completed/exited), with a `max_delay_sec` fail-open
// cap so a stalled unit never blocks the queue.

struct PortalSlotSample {
  int32_t slot_id = -1;
  bool present = false;
  bool completed = false;
  GarrisonPoint pos;
};

struct PortalStaggerConfig {
  std::array<int32_t, kFireteamSize> order = {0, 1, 2, 3};
  float min_delay_sec = 0.7f;
  float max_delay_sec = 1.5f;
  double clear_move_m = 1.5;
};

struct PortalStaggerQueue {
  std::array<int32_t, kFireteamSize> order = {0, 1, 2, 3};
  int32_t released_count = 0;
  int32_t last_active_order_idx = -1;
  float since_last_release_sec = 0.0f;
  GarrisonPoint last_release_origin{};
  bool has_last_origin = false;
};

[[nodiscard]] PortalStaggerQueue MakePortalStaggerQueue(const PortalStaggerConfig& cfg);

void StepPortalStagger(
    PortalStaggerQueue& queue,
    float dt_sec,
    const std::array<PortalSlotSample, kFireteamSize>& slots,
    const PortalStaggerConfig& cfg);

[[nodiscard]] bool IsPortalSlotReleased(
    const PortalStaggerQueue& queue,
    int32_t slot_id);

}  // namespace neon::sim
