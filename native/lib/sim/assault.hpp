#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "garrison.hpp"
#include "squad_tactics.hpp"

namespace neon::sim {

inline constexpr int32_t kMaxAssaultSquadSize = 32;  // D1: 32 vs 32 fits the 64 engagement budget inside the 96 live ceiling.

// Generic 4-Phase Node Assault & Elevator Boarding state machine
// (docs/design/node-garrison-and-assault.md §5 + Q4 verification spike rules).
// Pure C++20: zero OS, SQLite, RED4ext, or engine dependencies.

enum class AssaultPhase : uint8_t {
  Idle = 0,
  RallyAndAdvance = 1,
  LiftTransit = 2,
  CombatAndLeapfrog = 3,
  CaptureHandover = 4,
  Repelled = 5,
};

enum class LiftWaveState : uint8_t {
  Idle = 0,
  CallingCab = 1,
  Boarding = 2,
  Riding = 3,
  Disembarking = 4,
};

enum class SquadCommandMode : uint8_t {
  Auto = 0,    // NPC Captain/Lieutenant drives 4-phase assault AI.
  Follow = 1,  // V commands squad: AIFollowTargetCommand(player).
  Push = 2,    // V commands squad: aggressive advance + AddThreat.
  Hold = 3,    // V commands squad: AIHoldPositionCommand.
};

enum class UnitDirectiveKind : uint8_t {
  None = 0,
  MoveTo = 1,
  Engage = 2,
  FollowPlayer = 3,
  Hold = 4,
  // S18: place the unit at target_pos at once: the fallback for a rider the
  // car didn't carry, and for one still in the car when it must leave.
  Teleport = 5,
  // Attach the unit to the lift car's moving platform for the ride, and
  // detach it on arrival. An NPC that only stands in the car stays behind in
  // the shaft (the owner's first lift run); the car carries what is attached
  // to it (gameMovingPlatformAttachEntity / DetachEntity).
  RideLift = 6,
  LeaveLift = 7,
};

struct UnitDirective {
  UnitDirectiveKind kind = UnitDirectiveKind::None;
  GarrisonPoint target_pos;
  uint64_t target_entity_hash = 0;
  // A MoveTo the unit must finish even in combat: the walk to the lift, the
  // rally at it and boarding. Other moves give way to combat. When the first
  // wave reached the server room, the whole squad entered combat with guards
  // 48 m below. The waiting waves then dropped their boarding moves and the
  // lift gave up (owner's run, 2026-11-30: 12 of 16 stuck upstairs).
  bool keep_in_combat = false;
};

struct AssaultUnitSlot {
  int32_t slot_index = 0;
  std::string record_id;
  GarrisonRole role = GarrisonRole::GuardRanged;
  UnitRarity rarity = UnitRarity::Normal;
  int32_t power_level = kMinPowerLevel;
  bool is_captain = false;
  std::string captain_display_name;
  GarrisonPoint spawn_pos;

  // Live runtime state (updated by redscript adapter every 2-3 s).
  uint64_t entity_hash = 0;
  bool spawned = false;
  bool alive = false;
  GarrisonPoint pos;
  int32_t waypoint_index = 0;
  bool in_lift_wave = false;
  int32_t cab_slot = -1;  // Fixed 0..3 interior cab slot while boarding a wave.
  bool reached_target_floor = false;
  // S17: latched lift progress for the QC log, so a run says whether the squad
  // ever boarded a cab and ever reached the target floor through it.
  bool boarded_lift = false;
  bool lift_arrived = false;
  UnitDirective directive;
};

struct DefenderSnapshot {
  uint64_t entity_hash = 0;
  GarrisonPoint pos;
  bool alive = true;
};

struct LiftTelemetry {
  bool valid = false;
  bool is_moving = false;
  bool player_inside = false;
  GarrisonPoint cab_pos;
  // S18: the lift's own floor index (LiftControllerPS active floor, set when
  // the car arrives); -1 when unknown. Arrival accepts it as well as the car's
  // height, so a car origin that isn't its floor can't hold a wave forever.
  int32_t active_floor = -1;
  // The car's door side in world space (unit x, y; 0, 0 when unknown): the
  // car's local +X axis (owner's run). The fallback when no exit was probed.
  double exit_dx = 0.0;
  double exit_dy = 0.0;
  // The walk-out point the script probed on the navmesh for the car's
  // current floor: walkable, on that floor, with a path to the defenders,
  // and the nearest such point to the car (its doorway).
  bool exit_point_valid = false;
  GarrisonPoint exit_point{};
};

struct AssaultState {
  AssaultPhase phase = AssaultPhase::Idle;
  int32_t target_node_id = 0;
  int32_t attacker_faction_id = 0;
  int32_t defender_faction_id = 0;
  // S15 / L30.1: the sim battle this live slice is a view of. 0 = no battle
  // (a direct/QC slice); > 0 = the battle id the slice must not decide for.
  int32_t battle_id = 0;
  SquadCommandMode squad_command = SquadCommandMode::Auto;

  // Ordered assault path: [breach_point, interior_waypoints..., boss_seat].
  std::vector<GarrisonPoint> assault_waypoints;
  GarrisonPoint staging_pos;
  GarrisonPoint boss_seat;

  // Optional elevator transit metadata (active only when target floor != ground floor).
  bool requires_lift = false;
  GarrisonLiftLink lift_link;
  LiftWaveState lift_state = LiftWaveState::Idle;
  float lift_state_elapsed_sec = 0.0f;
  float lift_cmd_cooldown_sec = 0.0f;
  int32_t pending_lift_floor = -1;  // -1 = no command; >= 0 = send QuestForceGoToFloor.
  int32_t lift_board_stalls = 0;    // Consecutive zero-aboard boarding timeouts.
  // Riders that reached the target floor with the car, and riders it left
  // behind that were placed in the car instead (the telemetry for the attach).
  int32_t lift_riders_carried = 0;
  int32_t lift_riders_placed = 0;
  // Riders still in the car when it had to leave, teleported out (a
  // walk-out that failed).
  int32_t lift_exit_teleports = 0;

  float elapsed_sec = 0.0f;
  bool defenders_ever_seen = false;
  // S14 / L30: true while the target node's garrison slice is streamed in.
  // "Zero living defenders" only means a win while the slice exists; when V
  // leaves and the node streams out, the live machine must decide nothing.
  bool defenders_streamed = false;
  // Squad choreography state: 4-man fireteam echelon advance and ordered
  // portal stagger queues for elevator boarding (back-to-front) and
  // disembarking (front-to-back).
  FireteamEchelonState echelon;
  PortalStaggerQueue board_queue;
  PortalStaggerQueue exit_queue;
  std::vector<AssaultUnitSlot> attackers;
};

[[nodiscard]] const char* AssaultPhaseName(AssaultPhase phase);
[[nodiscard]] const char* LiftWaveStateName(LiftWaveState state);

[[nodiscard]] int32_t DefaultAssaultSquadSize(NodeSize target_size);

// S15 / L30.1: a live slice of a sim battle fields that battle's remaining
// attacker troops, capped at the 32-unit assault ceiling. A battle always has
// at least one troop, so the floor is the same 2 units CreateAssaultPlan needs.
[[nodiscard]] int32_t AssaultSquadSizeForBattle(int32_t remaining_troops);

// Initializes a deterministic 4-phase assault plan against target node anchors.
[[nodiscard]] AssaultState CreateAssaultPlan(
    const GarrisonNodeAnchors& target_node,
    int32_t attacker_faction_id,
    int32_t defender_faction_id,
    const FactionTechTiers& attacker_tech,
    uint64_t seed,
    int32_t squad_size_override = 0,
    OrgKind player_org_kind = OrgKind::Gang,
    int32_t battle_id = 0,
    const GarrisonPoint* entry_ref = nullptr,
    std::string_view custom_visual_style = {});

// Advances the 4-phase assault & lift-boarding state machine by dt_sec and computes
// per-unit directives + optional pending_lift_floor command.
// defenders_streamed: whether the target node's garrison slice exists this tick.
// Capture needs it; a streamed-out node never captures. The default preserves the
// pre-S14 semantics for callers that model an already-streamed node (unit tests).
void StepAssault(
    AssaultState& state,
    float dt_sec,
    const std::vector<DefenderSnapshot>& defenders,
    const LiftTelemetry& lift,
    bool defenders_streamed = true);

[[nodiscard]] int32_t CountAliveAttackers(const AssaultState& state);
[[nodiscard]] int32_t CountSpawnedAttackers(const AssaultState& state);
// S17: how many attackers ever boarded a lift wave / ever reached the target
// floor through the lift. Both stay 0 when the plan needs no lift.
[[nodiscard]] int32_t CountLiftBoardedAttackers(const AssaultState& state);
[[nodiscard]] int32_t CountLiftArrivedAttackers(const AssaultState& state);

}  // namespace neon::sim
