#include "assault.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace neon::sim {

namespace {

constexpr double kCombatHandoverRadiusM = 28.0;
// S17: a defender only hands the squad over to combat when it is on the
// squad's floor. Distance is 3D, so without this a target 6-7 m below a closed
// door reads as "within 28 m", the squad is told to Engage from a spawn above
// it, and it never walks into the room. A double-height room or open mezzanine
// (e.g. -05 Server Room's -21 lobby overlooking the -25 pit, 4.0 m) stays a
// target, while sealed floors (6.7 m) and lift jumps (>= 8.0 m) stay separate.
constexpr double kCombatFloorBandM = 5.0;
constexpr double kWaypointReachRadiusM = 4.5;
constexpr double kBreachReachRadiusM = 8.0;
constexpr double kLiftArrivalZTolM = 1.8;
constexpr double kLiftTeleportLiftM = 0.3;
// From the car centre: clear of both the car and any outer vestibule gate.
constexpr double kLobbyStandOffM = 5.2;
constexpr double kLobbySpacingM = 0.9;
// The car only goes back for the next wave once the arrived wave is out of it,
// or after this long.
constexpr float kLiftDisembarkMaxSec = 15.0f;
constexpr double kLiftGroundBandZM = 4.0;
// Inside the car's footprint (still trapped inside the car if it departs).
constexpr double kLiftCabFootprint2DM = 2.2;
// Clear of both the car's inner doors AND any outer vestibule/lobby gate's
// proximity trigger (e.g. -05 Server Room's gate stands at 2.72 m with a
// ~1.5 m trigger radius). Riders stay guided to LobbySpot and hold the cab
// until they clear 4.2 m so they never stop inside the doorway trigger.
constexpr double kLiftDoorwayClear2DM = 4.2;
// Boarded means centered inside the car, well clear of the inner doorway and
// safeguard colliders (OffsetInCab points are <= 0.46 m from center; 1.10 m
// gives 4 capsules breathing room while still rejecting riders in the ~1.5 m
// doorway plane).
constexpr double kLiftCabInsideRadius2DM = 1.10;
// Only step straight into the off-navmesh cab once standing right outside the
// open lift doorway; farther units walk on navmesh to BoardStagingSpot first so
// AIMoveToCommand never fails pathing into the cab from 6-20 m away and warps.
constexpr double kLiftBoardDoorwayRadius2DM = 3.8;
constexpr double kLiftBoardStagingStandOffM = 2.8;
constexpr double kLiftCabBoardZTolM = 2.2;
constexpr float kLiftBoardTimeoutSec = 18.0f;
constexpr float kLiftHardAbortSec = 26.0f;
constexpr int32_t kLiftMaxBoardStalls = 2;
// Wait for lift/vestibule doors to finish opening before ordering riders into
// or out of the car. On Disembarking riders start inside the cab (2.7 m back
// from any outer vestibule gate), so 1.0 s lets inner doors open and riders
// reach the outer gate at ~1.5 s without an awkward pause inside the cab.
constexpr float kLiftDoorOpenDelaySec = 1.5f;
constexpr float kLiftDisembarkDoorDelaySec = 1.0f;
// Minimum disembark time (door-open delay + brief clearance grace).
constexpr float kLiftDisembarkMinSec = 2.0f;
// Minimum gap between repeated QuestForceGoToFloor requests on fast lift ticks.
constexpr float kLiftCmdCooldownSec = 2.0f;

double Dist3(const GarrisonPoint& a, const GarrisonPoint& b) {
  const double dx = a.x - b.x;
  const double dy = a.y - b.y;
  const double dz = a.z - b.z;
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

double Dist2D(const GarrisonPoint& a, const GarrisonPoint& b) {
  const double dx = a.x - b.x;
  const double dy = a.y - b.y;
  return std::sqrt(dx * dx + dy * dy);
}

const DefenderSnapshot* FindNearestLivingDefender(
    const GarrisonPoint& from,
    const std::vector<DefenderSnapshot>& defenders,
    double& out_dist) {
  const DefenderSnapshot* best = nullptr;
  double best_d = std::numeric_limits<double>::max();
  for (const auto& d : defenders) {
    if (!d.alive || d.entity_hash == 0ULL) {
      continue;
    }
    const double dist = Dist3(from, d.pos);
    if (dist < best_d) {
      best_d = dist;
      best = &d;
    }
  }
  out_dist = best_d;
  return best;
}

GarrisonPoint OffsetInCab(const GarrisonPoint& cab, int32_t wave_idx) {
  // Keep boarding points tightly centered inside the cab's off-mesh connection
  // footprint (older -0.65 offsets reached the back wall and triggered instant
  // engine warps on slot 2/7/15).
  static constexpr double kOffsets[5][2] = {
      {0.0, 0.0},
      {0.35, 0.30},
      {0.35, -0.30},
      {-0.20, 0.30},
      {-0.20, -0.30},
  };
  const int32_t idx = std::abs(wave_idx) % 5;
  return GarrisonPoint{cab.x + kOffsets[idx][0], cab.y + kOffsets[idx][1], cab.z};
}

// Navmesh-walkable staging point right outside the open lift doorway so units
// approach the door on navmesh before stepping straight into the navmesh-less cab.
GarrisonPoint BoardStagingSpot(
    const AssaultState& state,
    const LiftTelemetry& lift,
    int32_t wave_idx) {
  const double len = std::hypot(lift.exit_dx, lift.exit_dy);
  if (len >= 0.5) {
    const double dx = lift.exit_dx / len;
    const double dy = lift.exit_dy / len;
    static constexpr double kLateral[4] = {0.0, 0.45, -0.45, 0.85};
    const double lat = kLateral[std::abs(wave_idx) % 4];
    return GarrisonPoint{
        lift.cab_pos.x + dx * kLiftBoardStagingStandOffM - dy * lat,
        lift.cab_pos.y + dy * kLiftBoardStagingStandOffM + dx * lat,
        lift.cab_pos.z};
  }
  return state.assault_waypoints.empty() ? state.boss_seat : state.assault_waypoints.front();
}

bool HasWaitingGroundAttackers(const AssaultState& state) {
  for (const auto& u : state.attackers) {
    if (u.spawned && u.alive && !u.reached_target_floor) {
      return true;
    }
  }
  return false;
}

// S18: a unit the lift carried is past the path's first point (the lift's
// ground-floor entrance). Without this, one that never came within the
// waypoint radius up top keeps walking back to an entrance it can't reach
// from the target floor.
void MarkLiftArrived(AssaultUnitSlot& u) {
  u.reached_target_floor = true;
  u.lift_arrived = true;
  u.waypoint_index = std::max(u.waypoint_index, 1);
}

// S18: the car is at a floor when it has stopped there, by its height or by
// the lift's own active floor.
bool CabStoppedAt(const LiftTelemetry& lift, double floor_z, int32_t floor_idx) {
  if (lift.is_moving) return false;
  return std::abs(lift.cab_pos.z - floor_z) <= kLiftArrivalZTolM ||
         (lift.active_floor >= 0 && lift.active_floor == floor_idx);
}

// S18: a standing spot just outside the car's door on the target floor for a
// lift rider: a fan kLobbyStandOffM from the car's centre along its door side
// (LiftTelemetry exit_dx/dy). A spot off the walkable floor is unreachable;
// the game then drops the NPC on the nearest walkable point. Aimed past the
// call panel and then toward the room, the spots fell in the wall and the
// car's side: riders ran into it and reappeared in the room (owner's runs).
// Without a known door side the fan points toward the room.
GarrisonPoint LobbySpot(const AssaultState& state, const LiftTelemetry& lift, double floor_z, int32_t slot) {
  const GarrisonPoint& cab = lift.cab_pos;
  // A probed walkable exit point wins: every rider heads for it (a small
  // square around it so they don't stack). Spots fanned out from it could
  // land in a wall again.
  if (lift.exit_point_valid && std::abs(lift.exit_point.z - floor_z) <= 2.0) {
    static constexpr double kSpread[4][2] = {{0.0, 0.0}, {0.4, 0.0}, {0.0, 0.4}, {0.4, 0.4}};
    const auto& o = kSpread[std::abs(slot) % 4];
    return GarrisonPoint{lift.exit_point.x + o[0], lift.exit_point.y + o[1],
                         lift.exit_point.z + kLiftTeleportLiftM};
  }
  double dx = lift.exit_dx;
  double dy = lift.exit_dy;
  double len = std::hypot(dx, dy);
  if (len < 0.5) {
    const GarrisonPoint toward =
        state.assault_waypoints.size() >= 3 ? state.assault_waypoints[2] : state.boss_seat;
    dx = toward.x - cab.x;
    dy = toward.y - cab.y;
    len = std::hypot(dx, dy);
  }
  if (len < 0.01) {
    dx = 1.0;
    dy = 0.0;
  } else {
    dx /= len;
    dy /= len;
  }
  // Rows of three out of the door: forward, then sideways across it.
  static constexpr double kFan[6][2] = {
      {kLobbyStandOffM, 0.0},
      {kLobbyStandOffM, kLobbySpacingM},
      {kLobbyStandOffM, -kLobbySpacingM},
      {kLobbyStandOffM + kLobbySpacingM, 0.0},
      {kLobbyStandOffM + kLobbySpacingM, kLobbySpacingM},
      {kLobbyStandOffM + kLobbySpacingM, -kLobbySpacingM},
  };
  const auto& f = kFan[std::abs(slot) % 6];
  return GarrisonPoint{cab.x + dx * f[0] - dy * f[1], cab.y + dy * f[0] + dx * f[1],
                       floor_z + kLiftTeleportLiftM};
}

// S18: a unit is inside the car's footprint on its floor (must be moved out if
// the car is forced to depart).
bool InCab(const AssaultUnitSlot& u, const GarrisonPoint& cab) {
  return Dist2D(u.pos, cab) <= kLiftCabFootprint2DM &&
         std::abs(u.pos.z - cab.z) <= kLiftCabBoardZTolM;
}

// A unit still inside the car or its doorway/vestibule gate on the car's floor.
// Riders stay guided to LobbySpot and hold the cab until they clear this radius.
bool InCabOrDoorway(const AssaultUnitSlot& u, const GarrisonPoint& cab) {
  return Dist2D(u.pos, cab) < kLiftDoorwayClear2DM &&
         std::abs(u.pos.z - cab.z) <= kLiftCabBoardZTolM;
}

void RallyLateGroundAttackers(AssaultState& state) {
  const GarrisonPoint breach_target =
      state.assault_waypoints.empty() ? state.boss_seat : state.assault_waypoints.front();
  for (auto& u : state.attackers) {
    if (u.spawned && u.alive && !u.reached_target_floor && !u.in_lift_wave &&
        Dist3(u.pos, breach_target) > 5.0) {
      u.directive.kind = UnitDirectiveKind::MoveTo;
      u.directive.keep_in_combat = true;
      u.directive.target_pos = breach_target;
    }
  }
}

void AssignNextLiftWave(AssaultState& state, const LiftTelemetry& lift) {
  const int32_t cap = std::max(1, state.lift_link.cab_capacity);
  std::vector<size_t> candidates;
  candidates.reserve(state.attackers.size());
  for (size_t i = 0; i < state.attackers.size(); ++i) {
    auto& u = state.attackers[i];
    u.in_lift_wave = false;
    if (u.spawned && u.alive && !u.reached_target_floor) {
      candidates.push_back(i);
    }
  }
  // Pick the units already standing closest to the open lift doorway so front
  // rows board cleanly instead of body-blocking lower-indexed back-row units.
  if (lift.valid) {
    std::stable_sort(candidates.begin(), candidates.end(), [&](size_t a, size_t b) {
      const double da = Dist2D(state.attackers[a].pos, lift.cab_pos);
      const double db = Dist2D(state.attackers[b].pos, lift.cab_pos);
      if (std::abs(da - db) > 0.05) {
        return da < db;
      }
      return a < b;
    });
  }
  const size_t take = std::min<size_t>(candidates.size(), static_cast<size_t>(cap));
  for (size_t k = 0; k < take; ++k) {
    auto& u = state.attackers[candidates[k]];
    u.in_lift_wave = true;
    u.boarded_lift = true;
  }
}

void StepLiftSubMachine(
    AssaultState& state,
    float dt_sec,
    const LiftTelemetry& lift) {
  state.pending_lift_floor = -1;
  if (!state.requires_lift || !lift.valid) {
    // No reachable lift entity: fall back cleanly to ground advance.
    for (auto& u : state.attackers) {
      u.in_lift_wave = false;
      u.reached_target_floor = true;
    }
    state.lift_state = LiftWaveState::Idle;
    state.phase = AssaultPhase::CombatAndLeapfrog;
    return;
  }

  const float clamped_dt = std::max(0.0f, dt_sec);
  state.lift_state_elapsed_sec += clamped_dt;
  state.lift_cmd_cooldown_sec = std::max(0.0f, state.lift_cmd_cooldown_sec - clamped_dt);

  // Mark any non-riding/non-disembarking attacker already near target floor Z
  // as having arrived, and self-heal any arrived attacker that somehow ended up
  // back on the ground floor so it re-isolates and catches the next lift wave.
  for (auto& u : state.attackers) {
    if ((state.lift_state == LiftWaveState::Riding ||
         state.lift_state == LiftWaveState::Disembarking) &&
        u.in_lift_wave) {
      continue;
    }
    if (!u.spawned || !u.alive) {
      continue;
    }
    if (std::abs(u.pos.z - state.lift_link.target_floor_z) <= kLiftGroundBandZM) {
      MarkLiftArrived(u);
      u.in_lift_wave = false;
    } else if (u.reached_target_floor &&
               std::abs(u.pos.z - state.lift_link.ground_floor_z) <= kLiftGroundBandZM &&
               std::abs(u.pos.z - state.lift_link.target_floor_z) > kLiftGroundBandZM) {
      u.reached_target_floor = false;
      u.in_lift_wave = false;
    }
  }

  // Never abort Disembarking early on the final wave: let the last wave finish
  // walking out of the car and clearing the doorway before ending LiftTransit.
  if (state.lift_state != LiftWaveState::Disembarking && !HasWaitingGroundAttackers(state)) {
    state.lift_state = LiftWaveState::Idle;
    state.phase = AssaultPhase::CombatAndLeapfrog;
    return;
  }

  if (state.lift_state == LiftWaveState::Idle) {
    AssignNextLiftWave(state, lift);
    state.lift_state = LiftWaveState::CallingCab;
    state.lift_state_elapsed_sec = 0.0f;
    state.lift_cmd_cooldown_sec = 0.0f;
  }

  switch (state.lift_state) {
    case LiftWaveState::CallingCab: {
      // Wait for actual Z arrival at ground floor (Q4 lesson: don't trust GetActiveFloor alone).
      const bool at_ground =
          CabStoppedAt(lift, state.lift_link.ground_floor_z, state.lift_link.ground_floor_idx);
      if (at_ground) {
        AssignNextLiftWave(state, lift);
        state.lift_state = LiftWaveState::Boarding;
        state.lift_state_elapsed_sec = 0.0f;
        state.lift_cmd_cooldown_sec = 0.0f;
      } else {
        if (!lift.is_moving && !lift.player_inside && state.lift_cmd_cooldown_sec <= 0.0f) {
          state.pending_lift_floor = state.lift_link.ground_floor_idx;
          state.lift_cmd_cooldown_sec = kLiftCmdCooldownSec;
        }
        // Have waiting wave rally near the lift entry while waiting for cab.
        for (auto& u : state.attackers) {
          if (u.spawned && u.alive && !u.reached_target_floor) {
            u.directive.kind = UnitDirectiveKind::MoveTo;
            u.directive.keep_in_combat = true;
            u.directive.target_pos = state.assault_waypoints.empty()
                                         ? state.boss_seat
                                         : state.assault_waypoints.front();
          }
        }
      }
      break;
    }

    case LiftWaveState::Boarding: {
      const bool doors_ready = state.lift_state_elapsed_sec >= kLiftDoorOpenDelaySec;
      int32_t living_wave = 0;
      int32_t aboard_wave = 0;
      int32_t slot_in_cab = 0;
      for (auto& u : state.attackers) {
        if (!u.spawned || !u.alive || !u.in_lift_wave) {
          continue;
        }
        ++living_wave;
        const bool inside =
            Dist2D(u.pos, lift.cab_pos) <= kLiftCabInsideRadius2DM &&
            std::abs(u.pos.z - lift.cab_pos.z) <= kLiftCabBoardZTolM;
        if (inside) {
          ++aboard_wave;
        }
        const int32_t cab_slot = slot_in_cab++;
        const GarrisonPoint staging = BoardStagingSpot(state, lift, cab_slot);
        const bool at_doorway =
            Dist2D(u.pos, lift.cab_pos) <= kLiftBoardDoorwayRadius2DM ||
            Dist2D(u.pos, staging) <= 1.8;
        if (inside) {
          // Already inside the cab: keep holding its spot.
          u.directive.kind = UnitDirectiveKind::MoveTo;
          u.directive.keep_in_combat = true;
          u.directive.target_pos = OffsetInCab(lift.cab_pos, cab_slot);
        } else if (!doors_ready || !at_doorway) {
          // Approach the open lift doorway on navmesh (and wait for lift_door_1
          // to finish opening) before stepping straight into the navmesh-less cab.
          u.directive.kind = UnitDirectiveKind::MoveTo;
          u.directive.keep_in_combat = true;
          u.directive.target_pos = staging;
        } else {
          u.directive.kind = UnitDirectiveKind::MoveTo;
          u.directive.keep_in_combat = true;
          u.directive.target_pos = OffsetInCab(lift.cab_pos, cab_slot);
        }
      }
      RallyLateGroundAttackers(state);

      if (living_wave == 0) {
        AssignNextLiftWave(state, lift);
        state.lift_state_elapsed_sec = 0.0f;
        break;
      }

      // Full-squad boarding gate (Q4 user catch):
      // Depart immediately once ALL living wave members are inside.
      // After timeout, depart with whoever already boarded (>= 1) so stragglers
      // remain !reached_target_floor and are collected by the next wave.
      const bool all_aboard = (aboard_wave == living_wave);
      const bool partial_timeout =
          state.lift_state_elapsed_sec >= kLiftBoardTimeoutSec && aboard_wave >= 1;

      if (all_aboard || partial_timeout) {
        // Release any non-boarded straggler from this wave so Wave 2 collects
        // them; the riders are attached to the car for the ride.
        for (auto& u : state.attackers) {
          if (u.in_lift_wave) {
            const bool inside =
                Dist2D(u.pos, lift.cab_pos) <= kLiftCabInsideRadius2DM &&
                std::abs(u.pos.z - lift.cab_pos.z) <= kLiftCabBoardZTolM;
            if (!inside) {
              u.in_lift_wave = false;
            } else {
              u.directive = UnitDirective{};
              u.directive.kind = UnitDirectiveKind::RideLift;
            }
          }
        }
        state.lift_board_stalls = 0;
        state.pending_lift_floor = state.lift_link.target_floor_idx;
        state.lift_cmd_cooldown_sec = kLiftCmdCooldownSec;
        state.lift_state = LiftWaveState::Riding;
        state.lift_state_elapsed_sec = 0.0f;
      } else if (state.lift_state_elapsed_sec >= kLiftHardAbortSec) {
        if (state.lift_board_stalls < kLiftMaxBoardStalls) {
          // Retry boarding via CallingCab -> Boarding so the adapter re-opens
          // floor doors and picks the closest waiting attackers instead of
          // abandoning the lift machine on a single stalled wave.
          ++state.lift_board_stalls;
          AssignNextLiftWave(state, lift);
          state.lift_state = LiftWaveState::CallingCab;
          state.lift_state_elapsed_sec = 0.0f;
          state.lift_cmd_cooldown_sec = 0.0f;
        } else {
          // Safety valve: never deadlock an assault if a lift cab is permanently blocked.
          for (auto& u : state.attackers) {
            u.in_lift_wave = false;
            u.reached_target_floor = true;
          }
          state.lift_state = LiftWaveState::Idle;
          state.phase = AssaultPhase::CombatAndLeapfrog;
        }
      }
      break;
    }

    case LiftWaveState::Riding: {
      RallyLateGroundAttackers(state);
      // Wait for actual cab Z arrival at target floor (Q4 lesson #2).
      const bool at_target =
          CabStoppedAt(lift, state.lift_link.target_floor_z, state.lift_link.target_floor_idx);
      if (at_target) {
        // Riders the car carried are detached and walk out (Disembarking). A
        // rider that wasn't carried (e.g. left upstairs or pushed onto the cab
        // roof) lands on open walkable LobbySpot floor instead of inside the
        // roofed cab collider (where Teleport snaps them back onto the roof).
        const double floor_z =
            std::abs(lift.cab_pos.z - state.lift_link.target_floor_z) <= kLiftArrivalZTolM
                ? lift.cab_pos.z
                : state.lift_link.target_floor_z;
        int32_t slot = 0;
        for (auto& u : state.attackers) {
          if (u.in_lift_wave) {
            MarkLiftArrived(u);
            const bool carried = std::abs(u.pos.z - floor_z) <= kLiftCabBoardZTolM;
            if (carried) {
              GarrisonPoint in_car = OffsetInCab(lift.cab_pos, slot++);
              in_car.z = floor_z + kLiftTeleportLiftM;
              u.directive.kind = UnitDirectiveKind::LeaveLift;
              u.directive.target_pos = in_car;
              u.directive.target_entity_hash = 0;
              ++state.lift_riders_carried;
            } else {
              u.directive.kind = UnitDirectiveKind::Teleport;
              u.directive.target_pos = LobbySpot(state, lift, floor_z, slot++);
              u.directive.target_entity_hash = 0;
              u.in_lift_wave = false;
              ++state.lift_riders_placed;
            }
          }
        }
        state.lift_state = LiftWaveState::Disembarking;
        state.lift_state_elapsed_sec = 0.0f;
        state.lift_cmd_cooldown_sec = 0.0f;
      } else if (!lift.is_moving && state.lift_state_elapsed_sec >= 4.0f &&
                 state.lift_cmd_cooldown_sec <= 0.0f) {
        // Re-issue go-to-floor if cab didn't start moving.
        state.pending_lift_floor = state.lift_link.target_floor_idx;
        state.lift_cmd_cooldown_sec = kLiftCmdCooldownSec;
      }
      break;
    }

    case LiftWaveState::Disembarking: {
      RallyLateGroundAttackers(state);
      // Give the car's inner doors kLiftDisembarkDoorDelaySec to finish
      // opening before riders sprint out so they reach any outer vestibule
      // gate once it is wide open. Every living attacker still inside the car
      // or doorway trigger (< kLiftDoorwayClear2DM) keeps walking out to its
      // stable LobbySpot (keyed by slot_index so targets never shift mid-exit)
      // and holds the cab; once clear (>= 4.2 m), it leaves the lift wave and
      // advances into combat immediately.
      const bool doors_ready = state.lift_state_elapsed_sec >= kLiftDisembarkDoorDelaySec;
      bool anyone_in_doorway = false;
      for (auto& u : state.attackers) {
        if (!u.spawned || !u.alive) continue;
        if (InCabOrDoorway(u, lift.cab_pos)) {
          anyone_in_doorway = true;
          if (doors_ready) {
            u.directive.kind = UnitDirectiveKind::MoveTo;
            u.directive.keep_in_combat = true;
            u.directive.target_pos = LobbySpot(state, lift, lift.cab_pos.z, u.slot_index);
          }
        } else if (u.in_lift_wave && u.reached_target_floor) {
          u.in_lift_wave = false;
        }
      }
      const bool wave_clear =
          (!anyone_in_doorway && state.lift_state_elapsed_sec >= kLiftDisembarkMinSec) ||
          state.lift_state_elapsed_sec >= kLiftDisembarkMaxSec;
      if (wave_clear) {
        // The car has to go: whoever is still inside the car's footprint goes
        // to the lobby rather than down the shaft with it.
        int32_t slot = 0;
        for (auto& u : state.attackers) {
          if (!u.spawned || !u.alive || !InCab(u, lift.cab_pos)) continue;
          u.directive.kind = UnitDirectiveKind::Teleport;
          u.directive.keep_in_combat = false;
          u.directive.target_pos = LobbySpot(state, lift, lift.cab_pos.z, slot++);
          ++state.lift_exit_teleports;
        }
        for (auto& u : state.attackers) {
          u.in_lift_wave = false;
        }
        if (HasWaitingGroundAttackers(state)) {
          AssignNextLiftWave(state, lift);
          state.lift_state = LiftWaveState::CallingCab;
          state.lift_state_elapsed_sec = 0.0f;
          state.lift_cmd_cooldown_sec = 0.0f;
        } else {
          state.lift_state = LiftWaveState::Idle;
          state.phase = AssaultPhase::CombatAndLeapfrog;
        }
      }
      break;
    }

    case LiftWaveState::Idle:
      break;
  }
}

void DirectCombatAndLeapfrogUnit(
    AssaultState& state,
    AssaultUnitSlot& u,
    const std::vector<DefenderSnapshot>& defenders) {
  if (state.squad_command == SquadCommandMode::Follow) {
    u.directive.kind = UnitDirectiveKind::FollowPlayer;
    u.directive.target_entity_hash = 0;
    return;
  }
  if (state.squad_command == SquadCommandMode::Hold) {
    u.directive.kind = UnitDirectiveKind::Hold;
    u.directive.target_pos = u.pos;
    u.directive.target_entity_hash = 0;
    return;
  }

  double def_dist = std::numeric_limits<double>::max();
  const DefenderSnapshot* nearest = FindNearestLivingDefender(u.pos, defenders, def_dist);

  // Advance waypoint index if already near current waypoint.
  while (u.waypoint_index + 1 < static_cast<int32_t>(state.assault_waypoints.size())) {
    const auto& wp = state.assault_waypoints[static_cast<size_t>(u.waypoint_index)];
    if (Dist3(u.pos, wp) <= kWaypointReachRadiusM) {
      ++u.waypoint_index;
    } else {
      break;
    }
  }

  const bool at_final_waypoint =
      state.assault_waypoints.empty() ||
      u.waypoint_index >= static_cast<int32_t>(state.assault_waypoints.size()) - 1;
  const bool same_floor =
      nearest != nullptr && std::abs(nearest->pos.z - u.pos.z) <= kCombatFloorBandM;

  // Phase 2: Native Combat Handover within 28 m on this floor, or once the
  // squad reaches the final room (its own floor by then).
  if (nearest != nullptr &&
      (at_final_waypoint || (def_dist <= kCombatHandoverRadiusM && same_floor))) {
    u.directive.kind = UnitDirectiveKind::Engage;
    u.directive.target_pos = nearest->pos;
    u.directive.target_entity_hash = nearest->entity_hash;
    return;
  }

  // Phase 3: Anti-Stall Leapfrog. A defender below or above this floor is not a
  // target yet: keep walking the ordered path to its floor instead of standing
  // "engaged" through a door or floor slab.
  u.directive.kind = UnitDirectiveKind::MoveTo;
  u.directive.target_entity_hash = 0;
  if (!state.assault_waypoints.empty()) {
    const size_t idx = std::min<size_t>(
        static_cast<size_t>(std::max(0, u.waypoint_index)),
        state.assault_waypoints.size() - 1U);
    u.directive.target_pos = state.assault_waypoints[idx];
  } else if (nearest != nullptr) {
    u.directive.target_pos = nearest->pos;
  } else {
    u.directive.target_pos = state.boss_seat;
  }
}

}  // namespace

const char* AssaultPhaseName(AssaultPhase phase) {
  switch (phase) {
    case AssaultPhase::Idle:              return "Idle";
    case AssaultPhase::RallyAndAdvance:   return "Phase 1: Rally & Advance";
    case AssaultPhase::LiftTransit:       return "Lift Transit";
    case AssaultPhase::CombatAndLeapfrog: return "Phase 2/3: Combat & Leapfrog";
    case AssaultPhase::CaptureHandover:   return "Phase 4: Captured";
    case AssaultPhase::Repelled:          return "Repelled";
  }
  return "Idle";
}

const char* LiftWaveStateName(LiftWaveState state) {
  switch (state) {
    case LiftWaveState::Idle:         return "Idle";
    case LiftWaveState::CallingCab:   return "Calling Cab";
    case LiftWaveState::Boarding:     return "Boarding Wave";
    case LiftWaveState::Riding:       return "Riding";
    case LiftWaveState::Disembarking: return "Disembarking";
  }
  return "Idle";
}

int32_t DefaultAssaultSquadSize(NodeSize target_size) {
  switch (target_size) {
    case NodeSize::Small:     return 8;
    case NodeSize::Medium:    return 16;
    case NodeSize::Large:     return 24;
    case NodeSize::VeryLarge: return kMaxAssaultSquadSize;
  }
  return 8;
}

int32_t AssaultSquadSizeForBattle(int32_t remaining_troops) {
  return std::clamp(remaining_troops, 2, kMaxAssaultSquadSize);
}

AssaultState CreateAssaultPlan(
    const GarrisonNodeAnchors& target_node,
    int32_t attacker_faction_id,
    int32_t defender_faction_id,
    const FactionTechTiers& attacker_tech,
    uint64_t seed,
    int32_t squad_size_override,
    OrgKind player_org_kind,
    int32_t battle_id) {
  AssaultState st;
  st.phase = AssaultPhase::RallyAndAdvance;
  st.target_node_id = target_node.node_id;
  st.attacker_faction_id = attacker_faction_id;
  st.defender_faction_id = defender_faction_id;
  st.battle_id = battle_id;
  st.staging_pos = target_node.staging_pos;
  st.boss_seat = target_node.boss_seat;

  // Build ordered assault path: breach_points[0] -> interior_waypoints... -> boss_seat.
  if (!target_node.breach_points.empty()) {
    st.assault_waypoints.push_back(target_node.breach_points.front());
  }
  for (const auto& wp : target_node.interior_waypoints) {
    st.assault_waypoints.push_back(wp);
  }
  st.assault_waypoints.push_back(target_node.boss_seat);

  // Detect whether this node requires vertical elevator transit.
  for (const auto& lift : target_node.lift_links) {
    if (lift.ground_floor_idx != lift.target_floor_idx &&
        std::abs(lift.target_floor_z - lift.ground_floor_z) > 2.5) {
      st.requires_lift = true;
      st.lift_link = lift;
      break;
    }
  }

  const int32_t squad_size = std::clamp(
      squad_size_override > 0 ? squad_size_override : DefaultAssaultSquadSize(target_node.size),
      2,
      kMaxAssaultSquadSize);
  const std::string fac_key = ResolveFactionTemplateKey(attacker_faction_id, player_org_kind);
  const GearBracket bracket = ComputeGearBracket(attacker_tech.weapons_tier);

  st.attackers.reserve(static_cast<size_t>(squad_size));

  // Role composition: 1 Assault Captain (slot 0), 1 Netrunner, ~25% Heavy/Elite, rest Ranged/Melee.
  for (int32_t i = 0; i < squad_size; ++i) {
    AssaultUnitSlot u;
    u.slot_index = i;
    u.reached_target_floor = !st.requires_lift;

    if (i == 0) {
      u.is_captain = true;
      u.role = GarrisonRole::Elite;
      u.rarity = UnitRarity::Elite;
      u.record_id = FormatBossRecordId(fac_key, BossArchetype::Vanguard, UnitRarity::Elite);
      u.captain_display_name = GenerateBossDisplayName(
          attacker_faction_id, BossArchetype::Vanguard, false, true, seed ^ 0x55AA55AA12345678ULL);
    } else if (i == 1) {
      u.role = GarrisonRole::Netrunner;
      u.rarity = RoleDefaultRarity(u.role);
      u.record_id = FormatUnitRecordId(fac_key, u.role, bracket);
    } else if ((i % 4) == 2) {
      u.role = GarrisonRole::Heavy;
      u.rarity = RoleDefaultRarity(u.role);
      u.record_id = FormatUnitRecordId(fac_key, u.role, bracket);
    } else if ((i % 5) == 3) {
      u.role = GarrisonRole::Elite;
      u.rarity = RoleDefaultRarity(u.role);
      u.record_id = FormatUnitRecordId(fac_key, u.role, bracket);
    } else if ((i % 3) == 0) {
      u.role = GarrisonRole::GuardMelee;
      u.rarity = RoleDefaultRarity(u.role);
      u.record_id = FormatUnitRecordId(fac_key, u.role, bracket);
    } else {
      u.role = GarrisonRole::GuardRanged;
      u.rarity = RoleDefaultRarity(u.role);
      u.record_id = FormatUnitRecordId(fac_key, u.role, bracket);
    }

    u.power_level = ComputePowerLevel(
        attacker_tech.weapons_tier, attacker_tech.cyberware_tier, u.rarity, target_node.size);

    // Arrange squad in compact 2 m tactical arc around staging_pos.
    const double ring = (i == 0) ? 0.0 : (1.8 + 1.4 * static_cast<double>((i - 1) / 6));
    const double angle = static_cast<double>(i) * 1.0471975511965976;  // 60 deg steps
    u.spawn_pos = GarrisonPoint{
        target_node.staging_pos.x + std::cos(angle) * ring,
        target_node.staging_pos.y + std::sin(angle) * ring,
        target_node.staging_pos.z,
    };
    u.pos = u.spawn_pos;
    st.attackers.push_back(std::move(u));
  }

  return st;
}

void StepAssault(
    AssaultState& state,
    float dt_sec,
    const std::vector<DefenderSnapshot>& defenders,
    const LiftTelemetry& lift,
    bool defenders_streamed) {
  state.pending_lift_floor = -1;
  if (state.phase == AssaultPhase::Idle ||
      state.phase == AssaultPhase::CaptureHandover ||
      state.phase == AssaultPhase::Repelled) {
    return;
  }
  state.defenders_streamed = defenders_streamed;

  state.elapsed_sec += std::max(0.0f, dt_sec);

  int32_t living_defenders = 0;
  for (const auto& d : defenders) {
    if (d.alive && d.entity_hash != 0ULL) {
      ++living_defenders;
    }
  }
  if (living_defenders > 0) {
    state.defenders_ever_seen = true;
  }

  const int32_t spawned_attackers = CountSpawnedAttackers(state);
  const int32_t alive_attackers = CountAliveAttackers(state);

  // Wait until at least one attacker has spawned before checking win/loss.
  if (spawned_attackers == 0) {
    return;
  }

  // Repelled check: once all squad units have spawned (or after 15 s) and 0 are alive.
  const bool all_spawned = spawned_attackers >= static_cast<int32_t>(state.attackers.size());
  if (alive_attackers == 0 && (all_spawned || state.elapsed_sec >= 15.0f)) {
    state.phase = AssaultPhase::Repelled;
    return;
  }

  // Phase 4 Capture check: defenders were engaged and all neutralized. Only a
  // streamed slice can decide this: when the node is gone, zero living defenders
  // means "not loaded", not "dead" (S14 / R3 2.6).
  if (defenders_streamed && state.defenders_ever_seen && living_defenders == 0 &&
      alive_attackers > 0) {
    state.phase = AssaultPhase::CaptureHandover;
    return;
  }

  // Undefended node fallback: if zero defenders exist after 10 s and an attacker reaches boss_seat.
  if (defenders_streamed && !state.defenders_ever_seen && state.elapsed_sec >= 10.0f) {
    for (const auto& u : state.attackers) {
      if (u.spawned && u.alive && Dist3(u.pos, state.boss_seat) <= 10.0) {
        state.phase = AssaultPhase::CaptureHandover;
        return;
      }
    }
  }

  // Reset directives before computing this tick.
  for (auto& u : state.attackers) {
    u.directive = UnitDirective{};
  }

  // Phase 1: Rally & Advance -> Breach / Lift / Combat transition.
  if (state.phase == AssaultPhase::RallyAndAdvance) {
    const GarrisonPoint breach_target =
        state.assault_waypoints.empty() ? state.boss_seat : state.assault_waypoints.front();
    bool trigger_combat = false;
    bool trigger_lift = false;

    for (auto& u : state.attackers) {
      if (!u.spawned || !u.alive) continue;

      if (state.squad_command == SquadCommandMode::Follow) {
        u.directive.kind = UnitDirectiveKind::FollowPlayer;
        continue;
      }
      if (state.squad_command == SquadCommandMode::Hold) {
        u.directive.kind = UnitDirectiveKind::Hold;
        u.directive.target_pos = u.pos;
        continue;
      }

      double def_dist = std::numeric_limits<double>::max();
      const DefenderSnapshot* nearest = FindNearestLivingDefender(u.pos, defenders, def_dist);
      if (nearest != nullptr && def_dist <= kCombatHandoverRadiusM &&
          std::abs(nearest->pos.z - u.pos.z) <= kCombatFloorBandM) {
        trigger_combat = true;
      }
      if (Dist3(u.pos, breach_target) <= kBreachReachRadiusM) {
        if (state.requires_lift && HasWaitingGroundAttackers(state)) {
          trigger_lift = true;
        } else {
          trigger_combat = true;
        }
      }
      u.directive.kind = UnitDirectiveKind::MoveTo;
      // On a lift route the defended floor is out of reach until the ride.
      u.directive.keep_in_combat = state.requires_lift;
      u.directive.target_pos = breach_target;
    }

    if (trigger_lift && !trigger_combat) {
      state.phase = AssaultPhase::LiftTransit;
      state.lift_state = LiftWaveState::Idle;
      state.lift_state_elapsed_sec = 0.0f;
    } else if (trigger_combat) {
      state.phase = AssaultPhase::CombatAndLeapfrog;
    } else {
      return;
    }
  }

  // Elevator Transit sub-phase (ground units cycle waves while upstairs units already fight!).
  if (state.phase == AssaultPhase::LiftTransit) {
    StepLiftSubMachine(state, dt_sec, lift);
    for (auto& u : state.attackers) {
      // The lift sub-machine's order for this tick (walk out of the car)
      // wins over the combat director's.
      if (u.spawned && u.alive && u.reached_target_floor && !u.in_lift_wave &&
          u.directive.kind == UnitDirectiveKind::None) {
        DirectCombatAndLeapfrogUnit(state, u, defenders);
      }
    }
    return;
  }

  // Phase 2 & 3: Native Combat Handover + Anti-Stall Leapfrog.
  if (state.phase == AssaultPhase::CombatAndLeapfrog) {
    for (auto& u : state.attackers) {
      if (!u.spawned || !u.alive) continue;
      DirectCombatAndLeapfrogUnit(state, u, defenders);
    }
  }
}

int32_t CountAliveAttackers(const AssaultState& state) {
  int32_t n = 0;
  for (const auto& u : state.attackers) {
    if (u.spawned && u.alive) ++n;
  }
  return n;
}

int32_t CountSpawnedAttackers(const AssaultState& state) {
  int32_t n = 0;
  for (const auto& u : state.attackers) {
    if (u.spawned) ++n;
  }
  return n;
}

int32_t CountLiftBoardedAttackers(const AssaultState& state) {
  int32_t n = 0;
  for (const auto& u : state.attackers) {
    if (u.boarded_lift) ++n;
  }
  return n;
}

int32_t CountLiftArrivedAttackers(const AssaultState& state) {
  int32_t n = 0;
  for (const auto& u : state.attackers) {
    if (u.lift_arrived) ++n;
  }
  return n;
}

}  // namespace neon::sim
