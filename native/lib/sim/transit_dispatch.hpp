#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "transit.hpp"

namespace neon::sim {

// Live world-sim -> road traffic dispatch (Milestone #3).
//
// Turns live sim activity (AI battles launched or reinforced, faction logistics,
// neighbouring owned nodes) into off-screen Abstract transits in the
// TransitLedger, and picks the friendly staging node a player raid convoy
// leaves from. Pure C++20: road routes and faction tech come in through
// callbacks so the plugin can back them with world.db and tests with fakes.

// Citywide ceiling on active ambient (non-player) transits, Abstract and
// materialized together, so memory and CPU stay flat and roads never jam.
inline constexpr int32_t kMaxCitywideAmbientTransits = 12;

struct DispatchNode {
  int32_t node_id = 0;
  int32_t controller_faction_id = 0;
  GarrisonPoint pos;
  bool is_logistics = false;
};

struct DispatchLink {
  int32_t node_a = 0;
  int32_t node_b = 0;
};

enum class AmbientSimEventKind : uint8_t {
  BattleLaunched = 0,    // Attacker faction committed troops against target_node_id.
  BattleReinforced = 1,  // Defender faction sent a QRF wave to target_node_id.
};

struct AmbientSimEvent {
  AmbientSimEventKind kind = AmbientSimEventKind::BattleLaunched;
  int32_t battle_id = 0;
  int32_t faction_id = 0;  // The faction whose convoy drives to target_node_id.
  int32_t target_node_id = 0;
  int32_t troops = 0;
};

struct AmbientTrafficInput {
  std::vector<DispatchNode> nodes;
  std::vector<DispatchLink> links;
  std::vector<AmbientSimEvent> events;
  int32_t hours_settled = 0;      // Routine patrols and supply runs only on settled hours.
  int32_t player_faction_id = 0;  // Player battles get a player raid convoy instead.
  uint64_t seed = 1;              // Deterministic variety (e.g. settled game hour).
};

struct AmbientTrafficTunables {
  int32_t max_orders_per_step = 6;  // Bounds road A* work per sim step.
  int32_t patrols_per_hour = 1;
  int32_t supply_runs_per_hour = 1;
  int32_t battle_convoy_vehicles = 2;
};

struct AmbientTransitOrder {
  TransitKind kind = TransitKind::Patrol;
  int32_t faction_id = 0;
  int32_t origin_node_id = 0;
  int32_t dest_node_id = 0;
  int32_t battle_id = 0;
  int32_t vehicle_count = 1;
  int32_t payload_amount = 0;
};

// Plans prioritised orders: battle convoys first, then supply runs, then patrols.
// Never emits an order whose origin equals its destination or that names an
// unknown node.
[[nodiscard]] std::vector<AmbientTransitOrder> PlanAmbientTraffic(
    const AmbientTrafficInput& input,
    const AmbientTrafficTunables& tunables = {});

using TransitRouteResolver =
    std::function<std::vector<TransitWaypoint>(int32_t origin_node_id, int32_t dest_node_id)>;
using FactionTechResolver = std::function<FactionTechTiers(int32_t faction_id)>;

struct AmbientDispatchResult {
  int32_t scheduled = 0;
  int32_t skipped_no_route = 0;
  int32_t skipped_cap = 0;
  int32_t skipped_duplicate = 0;
  std::vector<int32_t> transit_ids;
};

// Schedules orders as Abstract transits until the citywide ambient cap is hit.
// An order with no road route (fewer than 2 waypoints) is skipped, never fatal.
AmbientDispatchResult DispatchAmbientOrders(
    TransitLedger& ledger,
    const std::vector<AmbientTransitOrder>& orders,
    const TransitRouteResolver& route_for,
    const FactionTechResolver& tech_for,
    int32_t max_active_ambient = kMaxCitywideAmbientTransits,
    OrgKind player_org_kind = OrgKind::Gang);

using NodeRouteCheck = std::function<bool(int32_t origin_node_id)>;

// Picks the friendly node a player raid convoy stages from: the node owned by
// faction_id closest to target_node_id whose road route to the target exists.
// Routes are checked nearest-first, at most max_route_checks times. Returns 0
// when no owned node has a route (the caller then picks V up where V stands).
[[nodiscard]] int32_t SelectRaidStagingOrigin(
    const std::vector<DispatchNode>& nodes,
    int32_t faction_id,
    int32_t target_node_id,
    const NodeRouteCheck& has_route,
    int32_t max_route_checks = 6);

}  // namespace neon::sim
