#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "garrison.hpp"

namespace neon::sim {

// Road-Chunk Vehicle Transit Ledger & Multi-Car Convoy Director
// (docs/architecture.md §4, docs/design/node-garrison-and-assault.md §6).
//
// Core primitive: VehicleTransit (1..N vehicles traveling along an A* road-graph
// route across Night City). Single-car VIP transports, couriers, patrols,
// supply convoys, and 4-per-car assault convoys (with an optional dedicated
// passenger seat for V) all share this one pure C++20 state machine.
// Pure C++20: zero OS, SQLite, RED4ext, or engine dependencies.

inline constexpr int32_t kVehicleSeatCount = 4;  // front_left, front_right, back_left, back_right
inline constexpr int32_t kPlayerPassengerSeatIdx = 1;  // seat_front_right
inline constexpr int32_t kMaxConvoyVehicles = 8;
// Terminal transits (Arrived, Intercepted, Cancelled, HandedOff) stay readable
// this long so adapters can observe the final status, then AdvanceAbstract
// erases them so the ledger stays bounded during long play.
inline constexpr float kRetiredTransitKeepSec = 30.0f;

enum class TransitKind : uint8_t {
  SingleVehicle = 0,
  VipTransport = 1,
  SupplyConvoy = 2,
  AssaultConvoy = 3,
  Patrol = 4,
};

enum class TransitStatus : uint8_t {
  Abstract = 0,          // Simulated off-screen along road graph (zero game entities).
  Materialized = 1,      // Active physical vehicle(s) driving en route along road graph.
  Arrived = 2,           // Reached destination without interception.
  Intercepted = 3,       // Destroyed or crew/VIP eliminated en route.
  Cancelled = 4,         // Explicitly cancelled.
  StagingApproach = 5,   // Raid convoy driving from off-screen spawn anchor to origin road stop.
  WaitingForPlayer = 6,  // Parked curbside at origin stop; Car 0 seat_front_right unlocked for V.
  Dismounting = 7,       // Parked curbside at target stop; fireteams unmounting onto sidewalk.
  HandedOff = 8,         // Live crew adopted by AssaultSystem; empty cars stay parked curbside.
};

enum class ConvoyPace : uint8_t {
  Normal = 0,  // Brisk everyday street driving.
  Fast = 1,    // Highest convoy pace; clears blocking traffic on open straightaways.
};

struct TransitWaypoint {
  int32_t road_node_id = 0;
  int32_t chunk_id = 0;
  GarrisonPoint pos;
  float seg_length_m = 0.0f;  // Distance from this waypoint to the next (0 on final node).
  float speed_mps = 14.0f;    // Target cruising speed on this segment.
  bool is_tunnel = false;
};

struct TransitPose {
  GarrisonPoint pos;
  double yaw_deg = 0.0;
};

struct RouteSpawnCandidate {
  GarrisonPoint pos;
  double yaw_deg = 0.0;
  double distance_traveled_m = 0.0;
};

struct TransitOccupantSpec {
  int32_t seat_index = 0;            // 0=FL(driver), 1=FR(passenger/V), 2=BL, 3=BR
  int32_t squad_slot_index = -1;     // Maps to AssaultSystem slot on raid handoff.
  bool occupied = false;             // True if an NPC occupies this seat.
  bool reserved_for_player = false;  // True on Car 0 seat 1 when V is part of the squad.
  std::string record_id;
  GarrisonRole role = GarrisonRole::GuardRanged;
  UnitRarity rarity = UnitRarity::Normal;
  int32_t power_level = kMinPowerLevel;
  bool is_captain = false;
  std::string display_name;

  // Live runtime bindings while materialized.
  uint64_t entity_hash = 0;
  bool alive = true;
  bool mounted = false;
};

struct TransitVehicleSpec {
  int32_t veh_index = 0;
  std::string vehicle_record_id;
  // Legacy 2-seat summary fields mirrored from occupants[0] & occupants[2] for
  // existing single-car/supply-convoy callers.
  std::string driver_record_id;
  std::string escort_record_id;
  int32_t occupant_power_level = kMinPowerLevel;
  bool is_lead = false;
  std::string vip_display_name;

  // Full 4-seat fireteam roster (seats 0..3).
  std::array<TransitOccupantSpec, kVehicleSeatCount> occupants;

  // Polyline-accurate spawn & curbside stop poses along incoming road_edges.
  TransitPose spawn_pose;
  TransitPose stage_stop_pose;
  TransitPose target_stop_pose;

  // Live physical state & per-vehicle road-graph steering while materialized.
  uint64_t vehicle_entity_hash = 0;
  uint64_t driver_entity_hash = 0;
  uint64_t escort_entity_hash = 0;
  bool vehicle_alive = true;
  bool driver_alive = true;
  bool escort_alive = true;

  GarrisonPoint live_pos;
  GarrisonPoint prev_live_pos;
  bool has_live_pos = false;
  bool has_prev_live_pos = false;
  double last_step_move_m = 0.0;
  float live_speed_mps = 0.0f;
  double live_heading_x = 0.0;
  double live_heading_y = 1.0;
  bool has_live_heading = false;
  double live_proj_err_m = 0.0;
  float stopped_near_stop_sec = 0.0f;
  float overshoot_hold_sec = 0.0f;
  size_t live_seg_idx = 0;
  double live_route_dist_m = 0.0;
  size_t target_wp_idx = 0;
  bool has_target_wp = false;
  GarrisonPoint lookahead_pos;
  float lookahead_speed_mps = 14.0f;
  float lookahead_min_speed_mps = 0.0f;
  bool clear_traffic_on_path = false;
  bool holding_for_headway = false;
  double signed_gap_m = 0.0;
  bool reached_stop = false;
  bool dismount_released = false;
};

struct RaidConvoyRequest {
  int32_t attacker_faction_id = 0;
  int32_t defender_faction_id = 0;
  int32_t origin_node_id = 0;
  int32_t dest_node_id = 0;
  int32_t battle_id = 0;
  int32_t squad_size = 8;  // Total slots including V when player_in_squad == true.
  bool player_in_squad = true;
  FactionTechTiers tech;
  OrgKind player_org_kind = OrgKind::Gang;
  std::string custom_visual_style;
  uint64_t seed = 1;

  // Approach route (off-screen R_spawn -> origin R_stage) and main route (R_stage -> R_target).
  std::vector<TransitWaypoint> approach_route;
  std::vector<TransitWaypoint> main_route;
  // Per-vehicle polyline poses (sized >= vehicle_count; falls back to route interpolation).
  std::vector<TransitPose> spawn_poses;
  std::vector<TransitPose> stage_stop_poses;
  std::vector<TransitPose> target_stop_poses;
  GarrisonPoint stage_walk_pos;
  GarrisonPoint target_walk_pos;
};

struct VehicleTransit {
  int32_t transit_id = 0;
  TransitKind kind = TransitKind::SingleVehicle;
  TransitStatus status = TransitStatus::Abstract;
  int32_t faction_id = 0;
  int32_t defender_faction_id = 0;
  int32_t origin_node_id = 0;
  int32_t dest_node_id = 0;
  int32_t battle_id = 0;
  int32_t payload_amount = 0;
  bool player_in_squad = false;

  // Active driving route (approach_route during StagingApproach, main_route when EnRoute).
  std::vector<TransitWaypoint> route;
  // Stored second leg (R_stage -> R_target) for raid convoys starting in StagingApproach.
  std::vector<TransitWaypoint> main_route;
  GarrisonPoint stage_walk_pos;
  GarrisonPoint target_walk_pos;

  double total_length_m = 0.0;
  double distance_traveled_m = 0.0;
  size_t current_seg_idx = 0;
  GarrisonPoint current_pos;
  double current_yaw_deg = 0.0;
  int32_t current_chunk_id = 0;

  bool player_riding = false;
  bool player_ever_boarded = false;
  ConvoyPace pace = ConvoyPace::Normal;
  float state_elapsed_sec = 0.0f;
  float lead_arrived_sec = 0.0f;
  float player_boarded_sec = 0.0f;
  float retired_sec = 0.0f;  // Time spent in a terminal status (see kRetiredTransitKeepSec).

  GarrisonPoint lookahead_pos;
  float lookahead_speed_mps = 14.0f;

  std::vector<TransitVehicleSpec> vehicles;
};

[[nodiscard]] const char* TransitKindName(TransitKind kind);
[[nodiscard]] const char* TransitStatusName(TransitStatus status);
[[nodiscard]] const char* ConvoyPaceName(ConvoyPace pace);

// Resolves a verified vanilla 4-seat Vehicle.* record driven by vehicles_tier (1-5)
// and faction visual identity. Zero hardcoded faction tiers.
[[nodiscard]] std::string ResolveFactionVehicleRecord(
    int32_t faction_id,
    int32_t vehicles_tier,
    TransitKind kind,
    bool is_lead);

// Pure C++20 ledger managing all city-wide abstract and materialized vehicle transits.
class TransitLedger {
 public:
  void Clear();

  // Schedules a new 1..N vehicle transit along a pre-computed road-graph waypoint list.
  // Returns new transit_id (> 0), or 0 if route has fewer than 2 waypoints.
  int32_t ScheduleTransit(
      TransitKind kind,
      int32_t faction_id,
      const FactionTechTiers& tech,
      int32_t origin_node_id,
      int32_t dest_node_id,
      std::vector<TransitWaypoint> route,
      int32_t vehicle_count = 0,
      int32_t payload_amount = 0,
      OrgKind player_org_kind = OrgKind::Gang,
      std::string_view custom_visual_style = {});

  // Schedules a 4-per-car raid convoy that spawns off-screen along approach_route,
  // rolls up to origin_node's curbside stop, optionally waits for V to enter
  // Car 0's front passenger seat (deducting 1 NPC slot so total = squad_size),
  // drives along main_route to dest_node's curbside stop, and dismounts fireteams.
  int32_t ScheduleRaidConvoy(const RaidConvoyRequest& req);

  bool CancelTransit(int32_t transit_id);

  // Advances every Abstract transit along its road-graph route by dt_sec and
  // erases transits that have been terminal for kRetiredTransitKeepSec.
  // Returns number of still-active transits.
  int32_t AdvanceAbstract(float dt_sec);

  // Active transits not carrying V (Abstract or materialized ambient traffic).
  [[nodiscard]] int32_t CountActiveAmbient() const;
  // True if an active transit of `kind` already runs origin_node_id -> dest_node_id.
  [[nodiscard]] bool HasActiveTransit(TransitKind kind, int32_t origin_node_id, int32_t dest_node_id) const;
  // Transit id of an active player raid convoy bound for battle_id, or 0.
  [[nodiscard]] int32_t FindActivePlayerRaid(int32_t battle_id) const;

  // Finds the nearest Abstract transit within max_radius_m of (x, y, z). Returns 0 if none.
  [[nodiscard]] int32_t FindNearestAbstractToStream(
      double x,
      double y,
      double z,
      double max_radius_m) const;

  // Returns prioritized Abstract transit IDs within max_radius_m of V's projected
  // position (x + vx*lead, y + vy*lead) for multi-transit streaming.
  [[nodiscard]] std::vector<int32_t> FindAbstractTransitsToStream(
      double x,
      double y,
      double z,
      double vx,
      double vy,
      double max_radius_m,
      int32_t max_results = 3) const;

  // Returns candidate spawn poses slid along an Abstract transit's road-graph
  // route (0, -35 m, +35 m, -65 m, +65 m, ...) so the adapter can pick the
  // first pose that is out of V's unobstructed vision and on streamed road.
  [[nodiscard]] std::vector<RouteSpawnCandidate> ComputeRouteSpawnCandidates(
      int32_t transit_id,
      int32_t max_candidates = 7) const;

  // Materializes an Abstract transit at its current (or slid) road distance.
  bool MarkMaterialized(int32_t transit_id, double override_distance_m = -1.0);
  bool Dematerialize(int32_t transit_id);

  // Legacy single-lead sync helper (preserved for existing callers & unit tests).
  TransitStatus SyncMaterializedLead(
      int32_t transit_id,
      double x,
      double y,
      double z,
      bool vehicle_alive,
      bool driver_alive,
      bool escort_alive,
      bool player_riding);

  // Per-vehicle telemetry update for multi-car convoys (called before StepMaterializedConvoy).
  void UpdateVehicleTelemetry(
      int32_t transit_id,
      int32_t veh_index,
      double x,
      double y,
      double z,
      bool vehicle_alive,
      bool driver_alive,
      int32_t alive_occupants,
      int32_t mounted_occupants);

  // Advances a materialized raid/multi-car convoy by dt_sec: updates per-car
  // road-graph lookaheads with headway speed control, handles StagingApproach ->
  // WaitingForPlayer -> Materialized (EnRoute, keeps driving even if V exits
  // mid-ride!) -> Dismounting (staggered car-by-car release) -> HandedOff.
  TransitStatus StepMaterializedConvoy(
      int32_t transit_id,
      float dt_sec,
      bool player_in_lead_car);

  bool MarkHandedOff(int32_t transit_id);

  // Updates the convoy's desired driving pace (Normal / Fast / Rush) and immediately
  // recomputes per-vehicle lookaheads & headway speed targets.
  bool SetConvoyPace(int32_t transit_id, ConvoyPace pace);
  [[nodiscard]] ConvoyPace GetConvoyPace(int32_t transit_id) const;

  // Computes staggered spawn pose for vehicle veh_index along the active road polyline.
  [[nodiscard]] GarrisonPoint ComputeVehicleSpawnPos(int32_t transit_id, int32_t veh_index) const;
  [[nodiscard]] TransitPose ComputeVehicleSpawnPose(int32_t transit_id, int32_t veh_index) const;
  [[nodiscard]] TransitPose GetActiveStopPose(int32_t transit_id, int32_t veh_index) const;

  [[nodiscard]] const VehicleTransit* Find(int32_t transit_id) const;
  [[nodiscard]] VehicleTransit* FindMutable(int32_t transit_id);
  [[nodiscard]] const std::vector<VehicleTransit>& All() const { return transits_; }

 private:
  static double NormalizeRoute(std::vector<TransitWaypoint>& route);
  static TransitPose SampleAlongRoute(
      const std::vector<TransitWaypoint>& route,
      double dist_m,
      size_t* out_seg_idx = nullptr,
      int32_t* out_chunk_id = nullptr);
  static bool ProjectOntoRoute(
      const std::vector<TransitWaypoint>& route,
      const GarrisonPoint& pos,
      size_t hint_seg_idx,
      size_t* out_seg_idx,
      double* out_route_dist_m,
      double* out_proj_err_m = nullptr);
  static void UpdateInterpolatedState(VehicleTransit& t);
  static void UpdateLookahead(VehicleTransit& t, double lookahead_m);
  static void UpdateConvoyLookaheads(VehicleTransit& t);

  int32_t next_id_ = 1;
  std::vector<VehicleTransit> transits_;
};

}  // namespace neon::sim
