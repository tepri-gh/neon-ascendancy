#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "garrison.hpp"

namespace neon::sim {

// Road-Chunk Vehicle Transit Ledger (docs/architecture.md §4,
// docs/design/node-garrison-and-assault.md §6).
//
// Core primitive: VehicleTransit (1..N vehicles traveling along an A* road-graph
// route across Night City). Single-car VIP transports, couriers, patrols, and
// multi-vehicle supply/assault convoys are all derivatives of this one primitive.
// Pure C++20: zero OS, SQLite, RED4ext, or engine dependencies.

enum class TransitKind : uint8_t {
  SingleVehicle = 0,
  VipTransport = 1,
  SupplyConvoy = 2,
  AssaultConvoy = 3,
  Patrol = 4,
};

enum class TransitStatus : uint8_t {
  Abstract = 0,      // Simulated off-screen along road graph (zero game entities).
  Materialized = 1,  // Active physical vehicle(s) + crew in 3D world.
  Arrived = 2,       // Reached destination without interception.
  Intercepted = 3,   // Destroyed or crew/VIP eliminated en route.
  Cancelled = 4,
};

struct TransitWaypoint {
  int32_t road_node_id = 0;
  int32_t chunk_id = 0;
  GarrisonPoint pos;
  float seg_length_m = 0.0f;  // Distance from this waypoint to the next (0 on final node).
  float speed_mps = 14.0f;    // Target cruising speed on this segment.
  bool is_tunnel = false;
};

struct TransitVehicleSpec {
  int32_t veh_index = 0;
  std::string vehicle_record_id;
  std::string driver_record_id;
  std::string escort_record_id;  // VIP on VipTransport lead, guard/escort otherwise.
  int32_t occupant_power_level = kMinPowerLevel;
  bool is_lead = false;
  std::string vip_display_name;  // Non-empty for VIP / Convoy Commander scanner label.

  // Live bound entity hashes when Materialized.
  uint64_t vehicle_entity_hash = 0;
  uint64_t driver_entity_hash = 0;
  uint64_t escort_entity_hash = 0;
  bool vehicle_alive = true;
  bool driver_alive = true;
  bool escort_alive = true;
};

struct VehicleTransit {
  int32_t transit_id = 0;
  TransitKind kind = TransitKind::SingleVehicle;
  TransitStatus status = TransitStatus::Abstract;
  int32_t faction_id = 0;
  int32_t origin_node_id = 0;
  int32_t dest_node_id = 0;
  int32_t payload_amount = 0;

  std::vector<TransitWaypoint> route;
  double total_length_m = 0.0;
  double distance_traveled_m = 0.0;
  size_t current_seg_idx = 0;
  GarrisonPoint current_pos;
  double current_yaw_deg = 0.0;
  int32_t current_chunk_id = 0;

  bool player_riding = false;
  GarrisonPoint lookahead_pos;
  float lookahead_speed_mps = 14.0f;

  std::vector<TransitVehicleSpec> vehicles;
};

[[nodiscard]] const char* TransitKindName(TransitKind kind);
[[nodiscard]] const char* TransitStatusName(TransitStatus status);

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
      OrgKind player_org_kind = OrgKind::Gang);

  bool CancelTransit(int32_t transit_id);

  // Advances every Abstract transit along its road-graph route by dt_sec.
  // Returns number of still-active (Abstract + Materialized) transits.
  int32_t AdvanceAbstract(float dt_sec);

  // Finds the nearest Abstract transit within max_radius_m of (x, y, z). Returns 0 if none.
  [[nodiscard]] int32_t FindNearestAbstractToStream(
      double x,
      double y,
      double z,
      double max_radius_m) const;

  bool MarkMaterialized(int32_t transit_id);
  bool Dematerialize(int32_t transit_id);

  // Syncs physical lead-vehicle telemetry, computes smooth road-graph lookahead point,
  // and settles Arrived / Intercepted transitions.
  TransitStatus SyncMaterializedLead(
      int32_t transit_id,
      double x,
      double y,
      double z,
      bool vehicle_alive,
      bool driver_alive,
      bool escort_alive,
      bool player_riding);

  // Computes staggered spawn transform for vehicle veh_index (escorts spaced behind lead).
  [[nodiscard]] GarrisonPoint ComputeVehicleSpawnPos(int32_t transit_id, int32_t veh_index) const;

  [[nodiscard]] const VehicleTransit* Find(int32_t transit_id) const;
  [[nodiscard]] VehicleTransit* FindMutable(int32_t transit_id);
  [[nodiscard]] const std::vector<VehicleTransit>& All() const { return transits_; }

 private:
  static void UpdateInterpolatedState(VehicleTransit& t);
  static void UpdateLookahead(VehicleTransit& t, double lookahead_m);

  int32_t next_id_ = 1;
  std::vector<VehicleTransit> transits_;
};

}  // namespace neon::sim
