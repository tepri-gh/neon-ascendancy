#include "transit.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace neon::sim {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kArrivalRadiusM = 28.0;
constexpr double kLookaheadDistanceM = 85.0;
constexpr double kConvoyVehicleSpacingM = 12.0;

double Dist3(const GarrisonPoint& a, const GarrisonPoint& b) {
  const double dx = a.x - b.x;
  const double dy = a.y - b.y;
  const double dz = a.z - b.z;
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

double HeadingYawDeg(const GarrisonPoint& from, const GarrisonPoint& to) {
  const double dx = to.x - from.x;
  const double dy = to.y - from.y;
  if (dx * dx + dy * dy < 1e-6) {
    return 0.0;
  }
  // Cyberpunk 2077 world yaw: 0 deg = +Y (North), -90 deg = +X (East), matching atan2(-dx, dy).
  return std::atan2(-dx, dy) * (180.0 / kPi);
}

int32_t DefaultVehicleCountForKind(TransitKind kind) {
  switch (kind) {
    case TransitKind::SingleVehicle:
    case TransitKind::VipTransport:
    case TransitKind::Patrol:
      return 1;
    case TransitKind::SupplyConvoy:
    case TransitKind::AssaultConvoy:
      return 2;
  }
  return 1;
}

}  // namespace

const char* TransitKindName(TransitKind kind) {
  switch (kind) {
    case TransitKind::SingleVehicle: return "Single Vehicle";
    case TransitKind::VipTransport:  return "VIP Transport";
    case TransitKind::SupplyConvoy:  return "Supply Convoy";
    case TransitKind::AssaultConvoy: return "Assault Convoy";
    case TransitKind::Patrol:        return "Road Patrol";
  }
  return "Single Vehicle";
}

const char* TransitStatusName(TransitStatus status) {
  switch (status) {
    case TransitStatus::Abstract:     return "Abstract (Offscreen)";
    case TransitStatus::Materialized: return "Materialized (Active)";
    case TransitStatus::Arrived:      return "Arrived";
    case TransitStatus::Intercepted:  return "Intercepted";
    case TransitStatus::Cancelled:    return "Cancelled";
  }
  return "Abstract";
}

std::string ResolveFactionVehicleRecord(
    int32_t faction_id,
    int32_t vehicles_tier,
    TransitKind kind,
    bool is_lead) {
  const int32_t tier = std::clamp(vehicles_tier, kMinFactionFieldedTier, kMaxFactionFieldedTier);

  // Special faction-branded vanilla 4-seat records (all verified in tweakdb_ep1.bin).
  if (faction_id == 50) {  // NCPD
    if (tier >= 4) return "Vehicle.v_standard3_chevalier_emperor_police";
    if (tier >= 2) return "Vehicle.v_standard2_villefort_cortes_police";
    return "Vehicle.v_standard2_archer_hella_police";
  }
  if (faction_id == 9 || faction_id == 8) {  // Aldecaldos / Wraiths
    if (tier >= 3 && kind == TransitKind::SupplyConvoy && is_lead) {
      return "Vehicle.v_standard3_thorton_mackinaw";
    }
    return "Vehicle.v_standard2_thorton_galena_nomad";
  }
  if (faction_id == 10) {  // Barghest
    if (tier >= 4) return "Vehicle.v_standard3_militech_hellhound";
    return "Vehicle.v_standard25_thorton_colby_pickup_kurtz";
  }
  if (faction_id == 3 && tier >= 2) {  // Valentinos
    if (tier >= 4) return "Vehicle.v_sport2_villefort_alvarado";
    return "Vehicle.v_standard2_chevalier_thrax_valentino";
  }
  if (faction_id == 21 || faction_id == 43 || faction_id == 22) {  // Militech / Petrochem / Kang Tao
    if (tier >= 5 && kind == TransitKind::SupplyConvoy && is_lead) {
      return "Vehicle.v_utility4_militech_behemoth";
    }
    if (tier >= 4) return "Vehicle.v_standard3_chevalier_emperor_militech";
    if (tier >= 2) return "Vehicle.v_standard2_chevalier_thrax";
    return "Vehicle.v_standard2_archer_hella";
  }
  if (faction_id == 20 || faction_id == 23) {  // Arasaka / Biotechnica
    if (tier >= 4 && kind == TransitKind::VipTransport && is_lead) {
      return "Vehicle.v_sport1_herrera_outlaw";
    }
    if (tier >= 4) return "Vehicle.v_standard3_chevalier_emperor";
    if (tier >= 2) return "Vehicle.v_standard2_villefort_cortes";
    return "Vehicle.v_standard2_archer_hella";
  }

  // Generic tier-driven pool (all verified 4-seat vehicles in tweakdb_ep1.bin).
  if (kind == TransitKind::SupplyConvoy && is_lead) {
    if (tier >= 4) return "Vehicle.v_standard3_chevalier_emperor";
    if (tier >= 2) return "Vehicle.v_standard3_thorton_mackinaw";
    return "Vehicle.v_011_scavenger_van";
  }
  if (kind == TransitKind::VipTransport && is_lead) {
    if (tier >= 4) return "Vehicle.v_sport1_herrera_outlaw";
    if (tier >= 2) return "Vehicle.v_standard2_villefort_cortes";
    return "Vehicle.v_standard2_archer_hella";
  }
  if (tier >= 4) return "Vehicle.v_standard3_chevalier_emperor";
  if (tier >= 3) return "Vehicle.v_standard2_chevalier_thrax";
  if (tier >= 2) return "Vehicle.v_standard2_villefort_cortes";
  return faction_id == 7 ? "Vehicle.v_standard2_thorton_galena" : "Vehicle.v_standard2_archer_hella";
}

void TransitLedger::Clear() {
  transits_.clear();
  next_id_ = 1;
}

void TransitLedger::UpdateInterpolatedState(VehicleTransit& t) {
  if (t.route.empty()) {
    return;
  }
  if (t.route.size() == 1U || t.distance_traveled_m <= 0.0) {
    t.current_seg_idx = 0;
    t.current_pos = t.route.front().pos;
    t.current_chunk_id = t.route.front().chunk_id;
    t.current_yaw_deg = t.route.size() >= 2U ? HeadingYawDeg(t.route[0].pos, t.route[1].pos) : 0.0;
    UpdateLookahead(t, kLookaheadDistanceM);
    return;
  }

  double rem = t.distance_traveled_m;
  for (size_t i = 0; i + 1U < t.route.size(); ++i) {
    const double seg = std::max(0.01, static_cast<double>(t.route[i].seg_length_m));
    if (rem <= seg || i + 2U == t.route.size()) {
      const double alpha = std::clamp(rem / seg, 0.0, 1.0);
      const auto& a = t.route[i].pos;
      const auto& b = t.route[i + 1U].pos;
      t.current_seg_idx = i;
      t.current_pos = GarrisonPoint{
          a.x + (b.x - a.x) * alpha,
          a.y + (b.y - a.y) * alpha,
          a.z + (b.z - a.z) * alpha,
      };
      t.current_chunk_id = t.route[i].chunk_id;
      t.current_yaw_deg = HeadingYawDeg(a, b);
      UpdateLookahead(t, kLookaheadDistanceM);
      return;
    }
    rem -= seg;
  }
}

void TransitLedger::UpdateLookahead(VehicleTransit& t, double lookahead_m) {
  if (t.route.empty()) {
    return;
  }
  double rem = lookahead_m;
  size_t idx = std::min(t.current_seg_idx, t.route.size() - 1U);
  t.lookahead_speed_mps = std::clamp(t.route[idx].speed_mps, 8.0f, 24.0f);
  while (idx + 1U < t.route.size() && rem > 0.0) {
    rem -= std::max(1.0, static_cast<double>(t.route[idx].seg_length_m));
    ++idx;
  }
  t.lookahead_pos = t.route[idx].pos;
}

int32_t TransitLedger::ScheduleTransit(
    TransitKind kind,
    int32_t faction_id,
    const FactionTechTiers& tech,
    int32_t origin_node_id,
    int32_t dest_node_id,
    std::vector<TransitWaypoint> route,
    int32_t vehicle_count,
    int32_t payload_amount,
    OrgKind player_org_kind) {
  if (route.size() < 2U || faction_id <= 0) {
    return 0;
  }

  // Recompute exact segment lengths so caller-supplied waypoints are always consistent.
  double total_m = 0.0;
  for (size_t i = 0; i + 1U < route.size(); ++i) {
    const double d = Dist3(route[i].pos, route[i + 1U].pos);
    route[i].seg_length_m = static_cast<float>(d);
    if (route[i].speed_mps <= 1.0f) {
      route[i].speed_mps = 14.0f;
    }
    total_m += d;
  }
  route.back().seg_length_m = 0.0f;
  if (total_m < 1.0) {
    return 0;
  }

  VehicleTransit t;
  t.transit_id = next_id_++;
  t.kind = kind;
  t.status = TransitStatus::Abstract;
  t.faction_id = faction_id;
  t.origin_node_id = origin_node_id;
  t.dest_node_id = dest_node_id;
  t.payload_amount = payload_amount;
  t.route = std::move(route);
  t.total_length_m = total_m;

  const int32_t vcount = std::clamp(
      vehicle_count > 0 ? vehicle_count : DefaultVehicleCountForKind(kind),
      1,
      3);
  const std::string fac_key = ResolveFactionTemplateKey(faction_id, player_org_kind);
  const GearBracket bracket = ComputeGearBracket(tech.weapons_tier);
  const int32_t guard_pl = ComputePowerLevel(
      tech.weapons_tier, tech.cyberware_tier, UnitRarity::Normal, NodeSize::Medium);
  const int32_t vip_pl = ComputePowerLevel(
      tech.weapons_tier, tech.cyberware_tier, UnitRarity::Elite, NodeSize::Medium);

  t.vehicles.reserve(static_cast<size_t>(vcount));
  for (int32_t i = 0; i < vcount; ++i) {
    TransitVehicleSpec v;
    v.veh_index = i;
    v.is_lead = (i == 0);
    v.vehicle_record_id = ResolveFactionVehicleRecord(faction_id, tech.vehicles_tier, kind, v.is_lead);
    v.driver_record_id = FormatUnitRecordId(fac_key, GarrisonRole::GuardRanged, bracket);

    if (v.is_lead && (kind == TransitKind::VipTransport || kind == TransitKind::AssaultConvoy)) {
      v.escort_record_id = FormatBossRecordId(fac_key, BossArchetype::Vanguard, UnitRarity::Elite);
      v.occupant_power_level = vip_pl;
      const uint64_t seed =
          static_cast<uint64_t>(t.transit_id) * 0x9E3779B97F4A7C15ULL ^
          static_cast<uint64_t>(faction_id) * 0xBF58476D1CE4E5B9ULL;
      v.vip_display_name = GenerateBossDisplayName(
          faction_id,
          BossArchetype::Vanguard,
          kind == TransitKind::VipTransport,
          kind != TransitKind::VipTransport,
          seed);
    } else {
      v.escort_record_id = FormatUnitRecordId(
          fac_key,
          v.is_lead ? GarrisonRole::Elite : GarrisonRole::GuardRanged,
          bracket);
      v.occupant_power_level = guard_pl;
    }
    t.vehicles.push_back(std::move(v));
  }

  UpdateInterpolatedState(t);
  const int32_t tid = t.transit_id;
  transits_.push_back(std::move(t));
  return tid;
}

bool TransitLedger::CancelTransit(int32_t transit_id) {
  auto* t = FindMutable(transit_id);
  if (t == nullptr) return false;
  t->status = TransitStatus::Cancelled;
  t->player_riding = false;
  return true;
}

int32_t TransitLedger::AdvanceAbstract(float dt_sec) {
  const double dt = std::max(0.0, static_cast<double>(dt_sec));
  int32_t active = 0;
  for (auto& t : transits_) {
    if (t.status == TransitStatus::Materialized) {
      ++active;
      continue;
    }
    if (t.status != TransitStatus::Abstract) {
      continue;
    }
    const double speed =
        t.current_seg_idx < t.route.size()
            ? std::max(6.0, static_cast<double>(t.route[t.current_seg_idx].speed_mps))
            : 14.0;
    t.distance_traveled_m += speed * dt;
    if (t.distance_traveled_m >= t.total_length_m) {
      t.distance_traveled_m = t.total_length_m;
      UpdateInterpolatedState(t);
      t.status = TransitStatus::Arrived;
    } else {
      UpdateInterpolatedState(t);
      ++active;
    }
  }
  return active;
}

int32_t TransitLedger::FindNearestAbstractToStream(
    double x,
    double y,
    double z,
    double max_radius_m) const {
  if (max_radius_m <= 0.0) {
    return 0;
  }
  const GarrisonPoint p{x, y, z};
  double best_d = max_radius_m;
  int32_t best_id = 0;
  for (const auto& t : transits_) {
    if (t.status != TransitStatus::Abstract) {
      continue;
    }
    const double d = Dist3(p, t.current_pos);
    if (d <= max_radius_m && (best_id == 0 || d < best_d)) {
      best_d = d;
      best_id = t.transit_id;
    }
  }
  return best_id;
}

bool TransitLedger::MarkMaterialized(int32_t transit_id) {
  auto* t = FindMutable(transit_id);
  if (t == nullptr || t->status != TransitStatus::Abstract) {
    return false;
  }
  t->status = TransitStatus::Materialized;
  UpdateLookahead(*t, kLookaheadDistanceM);
  return true;
}

bool TransitLedger::Dematerialize(int32_t transit_id) {
  auto* t = FindMutable(transit_id);
  if (t == nullptr || t->status != TransitStatus::Materialized) {
    return false;
  }
  t->status = TransitStatus::Abstract;
  t->player_riding = false;
  for (auto& v : t->vehicles) {
    v.vehicle_entity_hash = 0;
    v.driver_entity_hash = 0;
    v.escort_entity_hash = 0;
  }
  return true;
}

TransitStatus TransitLedger::SyncMaterializedLead(
    int32_t transit_id,
    double x,
    double y,
    double z,
    bool vehicle_alive,
    bool driver_alive,
    bool escort_alive,
    bool player_riding) {
  auto* t = FindMutable(transit_id);
  if (t == nullptr) {
    return TransitStatus::Cancelled;
  }
  if (t->status != TransitStatus::Materialized) {
    return t->status;
  }

  t->player_riding = player_riding;
  t->current_pos = {x, y, z};

  if (!t->vehicles.empty()) {
    auto& lead = t->vehicles.front();
    lead.vehicle_alive = vehicle_alive;
    lead.driver_alive = driver_alive;
    lead.escort_alive = escort_alive;
    // VIP assassination or lead vehicle destruction/driver elimination = Intercepted.
    const bool vip_killed = (t->kind == TransitKind::VipTransport && !escort_alive);
    if (!vehicle_alive || !driver_alive || vip_killed) {
      t->status = TransitStatus::Intercepted;
      return t->status;
    }
  }

  // Check arrival at destination.
  if (!t->route.empty() && Dist3(t->current_pos, t->route.back().pos) <= kArrivalRadiusM) {
    t->distance_traveled_m = t->total_length_m;
    t->current_seg_idx = t->route.size() - 1U;
    t->status = TransitStatus::Arrived;
    return t->status;
  }

  // Snap forward along route waypoints to keep lookahead advancing cleanly.
  if (!t->route.empty()) {
    const size_t search_end = std::min(t->route.size(), t->current_seg_idx + 12U);
    size_t best_idx = t->current_seg_idx;
    double best_d = Dist3(t->current_pos, t->route[best_idx].pos);
    for (size_t i = t->current_seg_idx + 1U; i < search_end; ++i) {
      const double d = Dist3(t->current_pos, t->route[i].pos);
      if (d < best_d) {
        best_d = d;
        best_idx = i;
      }
    }
    if (best_idx > t->current_seg_idx) {
      t->current_seg_idx = best_idx;
      double accum = 0.0;
      for (size_t i = 0; i < best_idx; ++i) {
        accum += static_cast<double>(t->route[i].seg_length_m);
      }
      t->distance_traveled_m = std::min(t->total_length_m, accum);
      t->current_chunk_id = t->route[best_idx].chunk_id;
    }
    UpdateLookahead(*t, kLookaheadDistanceM);
  }

  return t->status;
}

GarrisonPoint TransitLedger::ComputeVehicleSpawnPos(int32_t transit_id, int32_t veh_index) const {
  const auto* t = Find(transit_id);
  if (t == nullptr) {
    return {};
  }
  if (veh_index <= 0 || t->route.size() < 2U) {
    return t->current_pos;
  }
  // Place trailing convoy vehicles spaced kConvoyVehicleSpacingM behind lead along road vector.
  const size_t i = std::min(t->current_seg_idx, t->route.size() - 2U);
  const auto& a = t->route[i].pos;
  const auto& b = t->route[i + 1U].pos;
  const double dx = b.x - a.x;
  const double dy = b.y - a.y;
  const double len = std::sqrt(dx * dx + dy * dy);
  if (len < 1e-4) {
    return t->current_pos;
  }
  const double back = kConvoyVehicleSpacingM * static_cast<double>(veh_index);
  return GarrisonPoint{
      t->current_pos.x - (dx / len) * back,
      t->current_pos.y - (dy / len) * back,
      t->current_pos.z,
  };
}

const VehicleTransit* TransitLedger::Find(int32_t transit_id) const {
  for (const auto& t : transits_) {
    if (t.transit_id == transit_id) return &t;
  }
  return nullptr;
}

VehicleTransit* TransitLedger::FindMutable(int32_t transit_id) {
  for (auto& t : transits_) {
    if (t.transit_id == transit_id) return &t;
  }
  return nullptr;
}

}  // namespace neon::sim
