#include "transit.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace neon::sim {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kArrivalRadiusM = 28.0;
constexpr double kCurbStopRadiusM = 16.0;
constexpr double kCurbStallRadiusM = 28.0;
constexpr float kCurbStallSec = 2.0f;
constexpr double kLookaheadDistanceM = 75.0;
constexpr double kWaypointAdvanceAheadM = 75.0;
constexpr double kWaypointSwitchRemM = 45.0;
constexpr double kWaypointSwitchEuclidM = 40.0;
constexpr double kWaypointFinalSnapRemM = 95.0;
constexpr double kConvoyVehicleSpacingM = 12.0;
constexpr double kConvoyTargetGapM = 15.5;
constexpr double kConvoyComfortDecelMps2 = 2.8;
constexpr float kOvershootDeadlockClearSec = 5.0f;
constexpr float kPlayerDoorCloseDelaySec = 1.0f;
constexpr float kCarDismountStaggerSec = 2.0f;
constexpr float kDismountFailOpenSec = 8.0f;

double Dist3(const GarrisonPoint& a, const GarrisonPoint& b) {
  const double dx = a.x - b.x;
  const double dy = a.y - b.y;
  const double dz = a.z - b.z;
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

double Dist2D(const GarrisonPoint& a, const GarrisonPoint& b) {
  return std::hypot(a.x - b.x, a.y - b.y);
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

bool IsActiveStatus(TransitStatus s) {
  return s == TransitStatus::Abstract ||
         s == TransitStatus::Materialized ||
         s == TransitStatus::StagingApproach ||
         s == TransitStatus::WaitingForPlayer ||
         s == TransitStatus::Dismounting;
}

// Picks an exact discrete road_node vertex from `route` (0.0 m off-road) or the
// vehicle's exact curbside `stop.pos`, latched with hysteresis so targetPosition
// only advances 4-6 times across a 550 m trip (never linearly interpolating
// mid-chord across curved road edges, and keeping all convoy cars on the same turns).
GarrisonPoint ComputeDiscreteWaypointTarget(
    const std::vector<TransitWaypoint>& route,
    const std::vector<double>& cum_m,
    double cur_d,
    const GarrisonPoint& live_pos,
    bool has_live_pos,
    const TransitPose& stop,
    double car_stop_dist_m,
    size_t& io_wp_idx,
    bool& io_has_wp) {
  if (route.size() < 2U || cum_m.size() != route.size()) {
    io_wp_idx = 0;
    io_has_wp = true;
    return stop.pos;
  }
  const size_t last_idx = route.size() - 1U;
  if (car_stop_dist_m - cur_d <= kWaypointFinalSnapRemM) {
    io_wp_idx = last_idx;
    io_has_wp = true;
    return stop.pos;
  }

  // Hold the currently latched discrete vertex until the car gets within
  // ~45 m along-route (or ~40 m straight-line) so AI never brakes early at
  // intermediate waypoints and never spams target updates.
  if (io_has_wp && io_wp_idx > 0U && io_wp_idx < last_idx) {
    const double wp_rem = cum_m[io_wp_idx] - cur_d;
    const double wp_euclid =
        has_live_pos ? Dist2D(live_pos, route[io_wp_idx].pos) : wp_rem;
    if (wp_rem > kWaypointSwitchRemM && wp_euclid > kWaypointSwitchEuclidM && wp_rem < 260.0) {
      return route[io_wp_idx].pos;
    }
  }

  // Advance to the first exact road_node vertex at least kWaypointAdvanceAheadM
  // ahead of cur_d (strictly past the previous latched index when possible).
  const double want_d = cur_d + kWaypointAdvanceAheadM;
  const size_t start_k =
      (io_has_wp && io_wp_idx + 1U < route.size()) ? (io_wp_idx + 1U) : 1U;
  for (size_t k = start_k; k < last_idx; ++k) {
    if (cum_m[k] >= want_d) {
      io_wp_idx = k;
      io_has_wp = true;
      return route[k].pos;
    }
  }
  // If start_k was ahead due to a route projection reset, scan from vertex 1.
  for (size_t k = 1U; k < std::min(start_k, last_idx); ++k) {
    if (cum_m[k] >= want_d) {
      io_wp_idx = k;
      io_has_wp = true;
      return route[k].pos;
    }
  }

  io_wp_idx = last_idx;
  io_has_wp = true;
  return stop.pos;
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
    case TransitStatus::Abstract:         return "Abstract (Offscreen)";
    case TransitStatus::Materialized:     return "Materialized (En Route)";
    case TransitStatus::Arrived:          return "Arrived";
    case TransitStatus::Intercepted:      return "Intercepted";
    case TransitStatus::Cancelled:        return "Cancelled";
    case TransitStatus::StagingApproach:  return "Rolling Up to Staging";
    case TransitStatus::WaitingForPlayer: return "Waiting for V";
    case TransitStatus::Dismounting:      return "Dismounting Squad";
    case TransitStatus::HandedOff:        return "Assault Handed Off";
  }
  return "Abstract";
}

const char* ConvoyPaceName(ConvoyPace pace) {
  switch (pace) {
    case ConvoyPace::Normal: return "Normal";
    case ConvoyPace::Fast:   return "Fast";
  }
  return "Normal";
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

double TransitLedger::NormalizeRoute(std::vector<TransitWaypoint>& route) {
  if (route.size() < 2U) {
    return 0.0;
  }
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
  return total_m;
}

TransitPose TransitLedger::SampleAlongRoute(
    const std::vector<TransitWaypoint>& route,
    double dist_m,
    size_t* out_seg_idx,
    int32_t* out_chunk_id) {
  TransitPose pose;
  if (route.empty()) {
    return pose;
  }
  if (route.size() == 1U || dist_m <= 0.0) {
    pose.pos = route.front().pos;
    pose.yaw_deg = route.size() >= 2U ? HeadingYawDeg(route[0].pos, route[1].pos) : 0.0;
    if (out_seg_idx != nullptr) *out_seg_idx = 0;
    if (out_chunk_id != nullptr) *out_chunk_id = route.front().chunk_id;
    return pose;
  }

  double rem = dist_m;
  for (size_t i = 0; i + 1U < route.size(); ++i) {
    const double seg = std::max(0.01, static_cast<double>(route[i].seg_length_m));
    if (rem <= seg || i + 2U == route.size()) {
      const double alpha = std::clamp(rem / seg, 0.0, 1.0);
      const auto& a = route[i].pos;
      const auto& b = route[i + 1U].pos;
      pose.pos = GarrisonPoint{
          a.x + (b.x - a.x) * alpha,
          a.y + (b.y - a.y) * alpha,
          a.z + (b.z - a.z) * alpha,
      };
      pose.yaw_deg = HeadingYawDeg(a, b);
      if (out_seg_idx != nullptr) *out_seg_idx = i;
      if (out_chunk_id != nullptr) *out_chunk_id = route[i].chunk_id;
      return pose;
    }
    rem -= seg;
  }
  pose.pos = route.back().pos;
  pose.yaw_deg = HeadingYawDeg(route[route.size() - 2U].pos, route.back().pos);
  if (out_seg_idx != nullptr) *out_seg_idx = route.size() - 1U;
  if (out_chunk_id != nullptr) *out_chunk_id = route.back().chunk_id;
  return pose;
}

bool TransitLedger::ProjectOntoRoute(
    const std::vector<TransitWaypoint>& route,
    const GarrisonPoint& pos,
    size_t hint_seg_idx,
    size_t* out_seg_idx,
    double* out_route_dist_m,
    double* out_proj_err_m) {
  if (route.size() < 2U) {
    if (out_seg_idx != nullptr) *out_seg_idx = 0;
    if (out_route_dist_m != nullptr) *out_route_dist_m = 0.0;
    if (out_proj_err_m != nullptr) *out_proj_err_m = 0.0;
    return false;
  }

  const size_t seg_count = route.size() - 1U;
  auto scan_range = [&](size_t start_seg, size_t end_seg, size_t& best_seg, double& best_t,
                        double& best_raw_proj, double& best_d2, double& best_accum) {
    double accum = 0.0;
    for (size_t i = 0; i < start_seg; ++i) {
      accum += static_cast<double>(route[i].seg_length_m);
    }
    for (size_t i = start_seg; i < end_seg; ++i) {
      const auto& a = route[i].pos;
      const auto& b = route[i + 1U].pos;
      const double dx = b.x - a.x;
      const double dy = b.y - a.y;
      const double len2 = dx * dx + dy * dy;
      double t = 0.0;
      double raw_proj = 0.0;
      if (len2 > 1e-6) {
        const double inv_len = 1.0 / std::sqrt(len2);
        raw_proj = ((pos.x - a.x) * dx + (pos.y - a.y) * dy) * inv_len;
        t = std::clamp(((pos.x - a.x) * dx + (pos.y - a.y) * dy) / len2, 0.0, 1.0);
      }
      const double px = a.x + dx * t;
      const double py = a.y + dy * t;
      const double d2 = (pos.x - px) * (pos.x - px) + (pos.y - py) * (pos.y - py);
      if (d2 < best_d2) {
        best_d2 = d2;
        best_seg = i;
        best_t = t;
        best_raw_proj = raw_proj;
        best_accum = accum;
      }
      accum += static_cast<double>(route[i].seg_length_m);
    }
  };

  const size_t clamped_hint = std::min(hint_seg_idx, seg_count - 1U);
  const size_t win_start = clamped_hint >= 2U ? (clamped_hint - 2U) : 0U;
  const size_t win_end = std::min(seg_count, clamped_hint + 14U);

  size_t best_seg = clamped_hint;
  double best_t = 0.0;
  double best_raw_proj = 0.0;
  double best_d2 = std::numeric_limits<double>::max();
  double best_accum = 0.0;
  scan_range(win_start, win_end, best_seg, best_t, best_raw_proj, best_d2, best_accum);

  // If far from the local window (e.g. just switched to main_route or wide detour),
  // fall back to scanning the full route polyline.
  if (best_d2 > 45.0 * 45.0 && (win_start > 0U || win_end < seg_count)) {
    scan_range(0U, seg_count, best_seg, best_t, best_raw_proj, best_d2, best_accum);
  }

  double dist_m = best_accum + best_t * static_cast<double>(route[best_seg].seg_length_m);
  // Allow negative signed distance behind segment 0 so trailing cars parked behind
  // route[0] retain an exact positive headway gap right at launch.
  if (best_seg == 0U && best_raw_proj < 0.0) {
    dist_m = std::max(-60.0, best_raw_proj);
  }

  if (out_seg_idx != nullptr) *out_seg_idx = best_seg;
  if (out_route_dist_m != nullptr) *out_route_dist_m = dist_m;
  if (out_proj_err_m != nullptr) *out_proj_err_m = std::sqrt(std::max(0.0, best_d2));
  return true;
}

void TransitLedger::UpdateInterpolatedState(VehicleTransit& t) {
  if (t.route.empty()) {
    return;
  }
  const TransitPose pose = SampleAlongRoute(
      t.route, t.distance_traveled_m, &t.current_seg_idx, &t.current_chunk_id);
  t.current_pos = pose.pos;
  t.current_yaw_deg = pose.yaw_deg;
  UpdateLookahead(t, kLookaheadDistanceM);
}

void TransitLedger::UpdateLookahead(VehicleTransit& t, double lookahead_m) {
  if (t.route.empty()) {
    return;
  }
  const size_t idx = std::min(t.current_seg_idx, t.route.size() - 1U);
  t.lookahead_speed_mps = std::clamp(t.route[idx].speed_mps, 8.0f, 22.0f);
  const double target_d = std::min(t.total_length_m, t.distance_traveled_m + lookahead_m);
  t.lookahead_pos = SampleAlongRoute(t.route, target_d).pos;
}

void TransitLedger::UpdateConvoyLookaheads(VehicleTransit& t) {
  if (t.route.empty() || t.vehicles.empty()) {
    return;
  }
  const bool is_staging = (t.status == TransitStatus::StagingApproach ||
                           t.status == TransitStatus::WaitingForPlayer);
  // Keep staging roll-up calm and precise; apply Fast pace to the whole convoy en route.
  const ConvoyPace active_pace = is_staging ? ConvoyPace::Normal : t.pace;

  // Precompute cumulative arc distances for exact discrete road_node vertices.
  std::vector<double> cum_m(t.route.size(), 0.0);
  for (size_t k = 1U; k < t.route.size(); ++k) {
    cum_m[k] = cum_m[k - 1U] + static_cast<double>(t.route[k - 1U].seg_length_m);
  }

  for (size_t i = 0; i < t.vehicles.size(); ++i) {
    auto& v = t.vehicles[i];
    const TransitPose& stop = is_staging ? v.stage_stop_pose : v.target_stop_pose;
    const double car_stop_dist_m = std::max(
        0.0, t.total_length_m - kConvoyVehicleSpacingM * static_cast<double>(i));
    const double cur_d = v.has_live_pos ? v.live_route_dist_m
                                        : std::max(0.0, t.distance_traveled_m -
                                                            kConvoyVehicleSpacingM * static_cast<double>(i));
    const double poly_rem = std::max(0.0, car_stop_dist_m - cur_d);
    const double rem_to_stop =
        v.has_live_pos ? std::max(poly_rem, Dist2D(v.live_pos, stop.pos)) : poly_rem;
    const size_t seg_idx = std::min(v.live_seg_idx, t.route.size() - 1U);
    const float road_spd = std::clamp(t.route[seg_idx].speed_mps, 10.0f, 22.0f);

    // Convoy-wide pace envelope (Normal vs Fast — Fast is the highest speed).
    // Cyberpunk's AIVehicleDriveToPointAutonomousCommand drops to ~2.1 m/s on
    // 90-degree corners whenever minSpeed == 0. Keep Normal at minSpeed = 0 for
    // calm street driving, and give Fast a controlled ~8.5 m/s (~31 km/h)
    // cornering floor (just below PreventionSystem's 10 m/s) while dropping
    // cleanly to 0 for curb parking and close headway.
    float cruise_spd = std::clamp(road_spd * 1.15f, 16.0f, 19.0f);
    float base_min_spd = 0.0f;
    bool base_clear_traffic = false;
    if (is_staging) {
      cruise_spd = std::clamp(road_spd, 13.0f, 15.0f);
      base_min_spd = 0.0f;
      base_clear_traffic = false;
    } else if (active_pace == ConvoyPace::Fast) {
      cruise_spd = std::clamp(road_spd * 1.65f, 24.0f, 27.0f);
      base_min_spd = 8.5f;
      base_clear_traffic = true;
    }

    float speed = cruise_spd;
    float min_speed = (rem_to_stop > 38.0) ? base_min_spd : 0.0f;
    bool clear_traffic = base_clear_traffic && (rem_to_stop > 28.0);
    bool holding = false;

    // Smooth deceleration into curbside parking slot.
    if (rem_to_stop <= 65.0) {
      speed = std::min(speed, 18.0f);
    }
    if (rem_to_stop <= 42.0) {
      speed = std::min(speed, is_staging ? 10.0f : 12.0f);
    }
    if (rem_to_stop <= 22.0) {
      speed = std::min(speed, is_staging ? 5.5f : 6.0f);
      min_speed = 0.0f;
      clear_traffic = false;
    }

    v.signed_gap_m = 0.0;

    // Strict single-file formation controller for trailing vehicles (i > 0):
    // Track signed along-route headway relative to nearest living predecessor and
    // regulate formation through kinematic stopping-distance speed envelopes + clean holds.
    if (i > 0) {
      const TransitVehicleSpec* ahead_ptr = nullptr;
      for (size_t j = i; j > 0; --j) {
        const auto& cand = t.vehicles[j - 1U];
        if (cand.vehicle_alive && cand.driver_alive) {
          ahead_ptr = &cand;
          break;
        }
      }

      if (ahead_ptr != nullptr) {
        const auto& ahead = *ahead_ptr;
        const double ahead_d = ahead.has_live_pos
                                   ? ahead.live_route_dist_m
                                   : std::max(0.0, t.distance_traveled_m -
                                                       kConvoyVehicleSpacingM * static_cast<double>(ahead.veh_index));
        double signed_gap =
            (v.has_live_pos && ahead.has_live_pos)
                ? (ahead_d - cur_d)
                : (kConvoyVehicleSpacingM * static_cast<double>(i - static_cast<size_t>(ahead.veh_index)));
        // If Cyberpunk's native GPS took an alternate road curve off our polyline,
        // fall back to longitudinal projection along the lead car's travel direction.
        if (v.has_live_pos && ahead.has_live_pos && ahead.has_live_heading &&
            (v.live_proj_err_m > 35.0 || ahead.live_proj_err_m > 35.0)) {
          signed_gap = (ahead.live_pos.x - v.live_pos.x) * ahead.live_heading_x +
                       (ahead.live_pos.y - v.live_pos.y) * ahead.live_heading_y;
        }
        const double euclid_gap = (v.has_live_pos && ahead.has_live_pos)
                                      ? Dist2D(ahead.live_pos, v.live_pos)
                                      : kConvoyTargetGapM;
        v.signed_gap_m = signed_gap;

        if (ahead.reached_stop) {
          // Predecessor is already parked at its curb stop: keep full convoy pace
          // until nearing the curb/predecessor, then pull up cleanly behind its bumper.
          if (signed_gap < 8.0 || euclid_gap < 9.0) {
            holding = true;
            speed = 0.0f;
            min_speed = 0.0f;
            clear_traffic = false;
          } else if (euclid_gap < 22.0) {
            speed = std::min(speed, (euclid_gap < 14.0) ? 5.5f : 9.5f);
            min_speed = 0.0f;
            clear_traffic = false;
          } else if (euclid_gap <= 28.0) {
            min_speed = 0.0f;
          }
        } else {
          // Predecessor is actively driving: match its speed + signed gap while honoring convoy pace.
          const float ahead_live_spd = ahead.has_prev_live_pos
                                           ? ahead.live_speed_mps
                                           : (ahead.lookahead_speed_mps * 0.85f);

          if (signed_gap < -2.0 && ahead_live_spd < 1.5f && euclid_gap < 28.0 &&
              v.overshoot_hold_sec >= kOvershootDeadlockClearSec) {
            // Deadlock escape: if trailing car yielded ahead of a still-stopped
            // predecessor for 5 s inside the same intersection, creep forward slowly
            // to clear the lane so the lead car has space to turn and retake the lead.
            holding = false;
            speed = std::min(speed, 5.0f);
            min_speed = 0.0f;
            clear_traffic = false;
          } else if (signed_gap < 7.0) {
            // Trailing car somehow pulled alongside or ahead of predecessor -> hard yield!
            holding = true;
            speed = 0.0f;
            min_speed = 0.0f;
            clear_traffic = false;
          } else if (signed_gap < 12.0 || (euclid_gap < 11.0 && signed_gap < 14.5)) {
            // Inside minimum safe headway -> hold behind predecessor's rear bumper.
            holding = true;
            min_speed = 0.0f;
            clear_traffic = false;
            if (ahead_live_spd < 3.0f) {
              speed = 0.0f;
            } else {
              speed = std::clamp(ahead_live_spd * 0.55f, 0.0f, std::min(speed, ahead.lookahead_speed_mps * 0.65f));
            }
          } else {
            // Kinematic stopping-distance ceiling: start easing off 45-55 m out whenever
            // the lead car slows or stops at an intersection so Car 1 never rockets onto
            // Car 0's bumper or swerves around it.
            const double brake_buffer = std::max(0.0, signed_gap - 13.0);
            const float safe_approach_spd =
                ahead_live_spd +
                static_cast<float>(std::sqrt(2.0 * kConvoyComfortDecelMps2 * brake_buffer));

            if (signed_gap <= 21.0) {
              // Ideal single-file convoy pocket (~16 m): match predecessor smoothly and accelerate together.
              if (ahead_live_spd < 2.0f && signed_gap < 15.5) {
                holding = true;
                speed = 0.0f;
                min_speed = 0.0f;
                clear_traffic = false;
              } else {
                const float ref_spd = (signed_gap >= 15.0)
                                          ? std::max(ahead_live_spd, std::min(ahead.lookahead_speed_mps, ahead_live_spd + 2.5f))
                                          : ahead_live_spd;
                const float desired = ref_spd + static_cast<float>((signed_gap - 16.0) * 0.45);
                speed = std::clamp(
                    std::min(desired, safe_approach_spd),
                    0.0f,
                    std::min(speed, ahead.lookahead_speed_mps * 1.05f));
                if (signed_gap >= 16.0 && ahead_live_spd >= 5.0f && speed >= 10.0f) {
                  min_speed = std::min(min_speed, ahead_live_spd * 0.85f);
                } else {
                  min_speed = 0.0f;
                }
                if (signed_gap < 18.0 || ahead_live_spd < 6.0f) {
                  clear_traffic = false;
                }
              }
            } else {
              // Trailing behind (> 21 m): smooth catch-up scaled to active pace,
              // strictly bounded by kinematic braking distance into predecessor's speed.
              const float catchup_cap = std::min(cruise_spd * 1.20f, 29.0f);
              const float catchup = std::max(ahead.lookahead_speed_mps, cruise_spd) +
                                    static_cast<float>((signed_gap - 18.0) * 0.25);
              speed = std::min({catchup, catchup_cap, safe_approach_spd});
              if (ahead_live_spd < 3.0f && signed_gap < 40.0) {
                min_speed = 0.0f;
                clear_traffic = false;
              } else if (speed < 11.0f) {
                min_speed = 0.0f;
              } else {
                min_speed = std::min(min_speed, speed * 0.65f);
              }
              if (rem_to_stop <= 42.0) {
                speed = std::min(speed, is_staging ? 10.0f : 12.0f);
              }
              if (rem_to_stop <= 22.0) {
                speed = std::min(speed, is_staging ? 5.5f : 6.0f);
                min_speed = 0.0f;
              }
            }
          }
        }
      }
    }

    min_speed = std::clamp(min_speed, 0.0f, std::max(0.0f, speed * 0.75f));

    // Feed Cyberpunk's autonomous vehicle router exact discrete road_node vertices
    // (0.0 m off-road) latched with hysteresis until the final ~95 m curb snap.
    // This eliminates off-road mid-chord points on curved streets while keeping
    // all convoy cars committed to the exact same turns at every intersection.
    v.lookahead_speed_mps = speed;
    v.lookahead_min_speed_mps = min_speed;
    v.clear_traffic_on_path = clear_traffic;
    v.holding_for_headway = holding;
    v.lookahead_pos = ComputeDiscreteWaypointTarget(
        t.route, cum_m, cur_d, v.live_pos, v.has_live_pos, stop, car_stop_dist_m,
        v.target_wp_idx, v.has_target_wp);
  }
  t.lookahead_pos = t.vehicles.front().lookahead_pos;
  t.lookahead_speed_mps = t.vehicles.front().lookahead_speed_mps;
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
    OrgKind player_org_kind,
    std::string_view custom_visual_style) {
  if (route.size() < 2U || faction_id <= 0) {
    return 0;
  }

  const double total_m = NormalizeRoute(route);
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
      kMaxConvoyVehicles);
  const std::string fac_key =
      ResolveFactionTemplateKey(faction_id, player_org_kind, custom_visual_style);
  const int32_t veh_fid =
      (faction_id >= kPlayerFactionIdBase && IsValidVisualStyleKey(custom_visual_style))
          ? VisualStyleVehicleFactionId(custom_visual_style)
          : faction_id;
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
    v.vehicle_record_id = ResolveFactionVehicleRecord(veh_fid, tech.vehicles_tier, kind, v.is_lead);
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

    for (int32_t s = 0; s < kVehicleSeatCount; ++s) {
      v.occupants[static_cast<size_t>(s)].seat_index = s;
    }
    // Mirror driver (seat 0) and escort/VIP (seat 2) into the unified 4-seat array.
    auto& drv = v.occupants[0];
    drv.occupied = true;
    drv.record_id = v.driver_record_id;
    drv.role = GarrisonRole::GuardRanged;
    drv.rarity = UnitRarity::Normal;
    drv.power_level = guard_pl;

    auto& esc = v.occupants[2];
    esc.occupied = true;
    esc.record_id = v.escort_record_id;
    esc.role = v.is_lead ? GarrisonRole::Elite : GarrisonRole::GuardRanged;
    esc.rarity = v.is_lead ? UnitRarity::Elite : UnitRarity::Normal;
    esc.power_level = v.occupant_power_level;
    esc.display_name = v.vip_display_name;

    const double stop_d = std::max(0.0, t.total_length_m - kConvoyVehicleSpacingM * static_cast<double>(i));
    v.target_stop_pose = SampleAlongRoute(t.route, stop_d);
    v.stage_stop_pose = SampleAlongRoute(t.route, 0.0);
    t.vehicles.push_back(std::move(v));
  }

  UpdateInterpolatedState(t);
  const int32_t tid = t.transit_id;
  transits_.push_back(std::move(t));
  if (auto* stored = FindMutable(tid); stored != nullptr) {
    for (int32_t i = 0; i < vcount; ++i) {
      stored->vehicles[static_cast<size_t>(i)].spawn_pose = ComputeVehicleSpawnPose(tid, i);
    }
  }
  return tid;
}

int32_t TransitLedger::ScheduleRaidConvoy(const RaidConvoyRequest& req) {
  if (req.attacker_faction_id <= 0 || req.main_route.size() < 2U) {
    return 0;
  }

  std::vector<TransitWaypoint> main_rt = req.main_route;
  const double main_len = NormalizeRoute(main_rt);
  if (main_len < 1.0) {
    return 0;
  }

  const bool has_approach = req.approach_route.size() >= 2U;
  std::vector<TransitWaypoint> approach_rt = has_approach ? req.approach_route : main_rt;
  const double approach_len = has_approach ? NormalizeRoute(approach_rt) : main_len;

  const int32_t total_slots = std::clamp(req.squad_size, 4, kMaxConvoyVehicles * kVehicleSeatCount);
  const int32_t vcount = std::clamp((total_slots + kVehicleSeatCount - 1) / kVehicleSeatCount,
                                    1, kMaxConvoyVehicles);
  const int32_t npc_target = req.player_in_squad ? std::max(1, total_slots - 1) : total_slots;

  VehicleTransit t;
  t.transit_id = next_id_++;
  t.kind = TransitKind::AssaultConvoy;
  t.status = has_approach ? TransitStatus::StagingApproach
                          : (req.player_in_squad ? TransitStatus::WaitingForPlayer
                                                 : TransitStatus::Materialized);
  t.faction_id = req.attacker_faction_id;
  t.defender_faction_id = req.defender_faction_id;
  t.origin_node_id = req.origin_node_id;
  t.dest_node_id = req.dest_node_id;
  t.battle_id = req.battle_id;
  t.player_in_squad = req.player_in_squad;
  t.stage_walk_pos = req.stage_walk_pos;
  t.target_walk_pos = req.target_walk_pos;

  if (has_approach) {
    t.route = std::move(approach_rt);
    t.total_length_m = approach_len;
    t.main_route = std::move(main_rt);
  } else {
    t.route = std::move(main_rt);
    t.total_length_m = main_len;
  }

  const std::string fac_key = ResolveFactionTemplateKey(
      req.attacker_faction_id, req.player_org_kind, req.custom_visual_style);
  const int32_t veh_fid =
      (req.attacker_faction_id >= kPlayerFactionIdBase &&
       IsValidVisualStyleKey(req.custom_visual_style))
          ? VisualStyleVehicleFactionId(req.custom_visual_style)
          : req.attacker_faction_id;
  const GearBracket bracket = ComputeGearBracket(req.tech.weapons_tier);

  t.vehicles.reserve(static_cast<size_t>(vcount));
  int32_t npc_assigned = 0;

  for (int32_t vi = 0; vi < vcount; ++vi) {
    TransitVehicleSpec v;
    v.veh_index = vi;
    v.is_lead = (vi == 0);
    v.vehicle_record_id = ResolveFactionVehicleRecord(
        veh_fid, req.tech.vehicles_tier, TransitKind::AssaultConvoy, v.is_lead);

    for (int32_t s = 0; s < kVehicleSeatCount; ++s) {
      auto& occ = v.occupants[static_cast<size_t>(s)];
      occ.seat_index = s;
      if (vi == 0 && s == kPlayerPassengerSeatIdx && req.player_in_squad) {
        occ.occupied = false;
        occ.reserved_for_player = true;
        occ.alive = true;
        continue;
      }
      if (npc_assigned >= npc_target) {
        continue;
      }
      const int32_t slot = npc_assigned++;
      occ.occupied = true;
      occ.squad_slot_index = slot;
      if (slot == 0) {
        // Squad Captain rides in Car 0 (driver or rear command seat).
        occ.is_captain = true;
        occ.role = GarrisonRole::Elite;
        occ.rarity = UnitRarity::Elite;
        occ.record_id = FormatBossRecordId(fac_key, BossArchetype::Vanguard, UnitRarity::Elite);
        occ.display_name = GenerateBossDisplayName(
            req.attacker_faction_id, BossArchetype::Vanguard, false, true,
            req.seed ^ 0x55AA55AA12345678ULL);
      } else if (slot == 1) {
        occ.role = GarrisonRole::Netrunner;
        occ.rarity = RoleDefaultRarity(occ.role);
        occ.record_id = FormatUnitRecordId(fac_key, occ.role, bracket);
      } else if ((slot % 4) == 2) {
        occ.role = GarrisonRole::Heavy;
        occ.rarity = RoleDefaultRarity(occ.role);
        occ.record_id = FormatUnitRecordId(fac_key, occ.role, bracket);
      } else if ((slot % 5) == 3) {
        occ.role = GarrisonRole::Elite;
        occ.rarity = RoleDefaultRarity(occ.role);
        occ.record_id = FormatUnitRecordId(fac_key, occ.role, bracket);
      } else if ((slot % 3) == 0) {
        occ.role = GarrisonRole::GuardMelee;
        occ.rarity = RoleDefaultRarity(occ.role);
        occ.record_id = FormatUnitRecordId(fac_key, occ.role, bracket);
      } else {
        occ.role = GarrisonRole::GuardRanged;
        occ.rarity = RoleDefaultRarity(occ.role);
        occ.record_id = FormatUnitRecordId(fac_key, occ.role, bracket);
      }
      occ.power_level = ComputePowerLevel(
          req.tech.weapons_tier, req.tech.cyberware_tier, occ.rarity, NodeSize::Medium);
    }

    // Mirror legacy summary fields for logging / backward-compatible getters.
    v.driver_record_id = v.occupants[0].record_id;
    v.escort_record_id = v.occupants[2].occupied ? v.occupants[2].record_id : v.occupants[1].record_id;
    v.occupant_power_level = v.occupants[0].power_level;
    if (v.occupants[0].is_captain) {
      v.vip_display_name = v.occupants[0].display_name;
    }

    // Assign polyline-accurate spawn, staging curb stop, and target curb stop poses.
    if (static_cast<size_t>(vi) < req.spawn_poses.size()) {
      v.spawn_pose = req.spawn_poses[static_cast<size_t>(vi)];
    } else if (has_approach && vcount > 1) {
      // Line trailing cars up from d=0 forward along the clean approach lane
      // (v_last at d=0, v_0 in front) so trailing vehicles stay out of upstream intersections.
      const double d_spawn = std::min(
          std::max(0.0, t.total_length_m - 30.0),
          kConvoyVehicleSpacingM * static_cast<double>(vcount - 1 - vi));
      v.spawn_pose = SampleAlongRoute(t.route, d_spawn);
    } else {
      v.spawn_pose = SampleAlongRoute(t.route, 0.0);
    }
    if (static_cast<size_t>(vi) < req.stage_stop_poses.size()) {
      v.stage_stop_pose = req.stage_stop_poses[static_cast<size_t>(vi)];
    } else {
      const double d_stage = std::max(0.0, t.total_length_m - kConvoyVehicleSpacingM * static_cast<double>(vi));
      v.stage_stop_pose = SampleAlongRoute(t.route, d_stage);
    }
    if (static_cast<size_t>(vi) < req.target_stop_poses.size()) {
      v.target_stop_pose = req.target_stop_poses[static_cast<size_t>(vi)];
    } else {
      const auto& tr = has_approach ? t.main_route : t.route;
      const double tr_len = has_approach ? main_len : t.total_length_m;
      const double d_tgt = std::max(0.0, tr_len - kConvoyVehicleSpacingM * static_cast<double>(vi));
      v.target_stop_pose = SampleAlongRoute(tr, d_tgt);
    }
    v.live_pos = v.spawn_pose.pos;
    t.vehicles.push_back(std::move(v));
  }

  UpdateInterpolatedState(t);
  UpdateConvoyLookaheads(t);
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
    if (t.status != TransitStatus::Abstract) {
      if (IsActiveStatus(t.status)) {
        ++active;
      } else {
        t.retired_sec += static_cast<float>(dt);
      }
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
  std::erase_if(transits_, [](const VehicleTransit& t) {
    return !IsActiveStatus(t.status) && t.retired_sec >= kRetiredTransitKeepSec;
  });
  return active;
}

int32_t TransitLedger::CountActiveAmbient() const {
  int32_t n = 0;
  for (const auto& t : transits_) {
    if (IsActiveStatus(t.status) && !t.player_in_squad) {
      ++n;
    }
  }
  return n;
}

bool TransitLedger::HasActiveTransit(
    TransitKind kind,
    int32_t origin_node_id,
    int32_t dest_node_id) const {
  for (const auto& t : transits_) {
    if (IsActiveStatus(t.status) && t.kind == kind && t.origin_node_id == origin_node_id &&
        t.dest_node_id == dest_node_id) {
      return true;
    }
  }
  return false;
}

int32_t TransitLedger::FindActivePlayerRaid(int32_t battle_id) const {
  if (battle_id <= 0) {
    return 0;
  }
  for (const auto& t : transits_) {
    if (IsActiveStatus(t.status) && t.player_in_squad && t.battle_id == battle_id) {
      return t.transit_id;
    }
  }
  return 0;
}

int32_t TransitLedger::FindNearestAbstractToStream(
    double x,
    double y,
    double z,
    double max_radius_m) const {
  const auto ids = FindAbstractTransitsToStream(x, y, z, 0.0, 0.0, max_radius_m, 1);
  return ids.empty() ? 0 : ids.front();
}

std::vector<int32_t> TransitLedger::FindAbstractTransitsToStream(
    double x,
    double y,
    double z,
    double vx,
    double vy,
    double max_radius_m,
    int32_t max_results) const {
  std::vector<int32_t> out;
  if (max_radius_m <= 0.0 || max_results <= 0) {
    return out;
  }
  // Bias slightly ahead along V's velocity (capped at 40 m) so oncoming cars
  // materialize around a corner before V flies past their abstract dot.
  double lead_x = vx * 2.0;
  double lead_y = vy * 2.0;
  const double lead_len = std::hypot(lead_x, lead_y);
  if (lead_len > 40.0) {
    lead_x *= 40.0 / lead_len;
    lead_y *= 40.0 / lead_len;
  }
  const GarrisonPoint p{x + lead_x, y + lead_y, z};

  struct Cand {
    int32_t priority;
    double dist;
    int32_t id;
  };
  std::vector<Cand> cands;
  for (const auto& t : transits_) {
    if (t.status != TransitStatus::Abstract) {
      continue;
    }
    const double d = Dist3(p, t.current_pos);
    if (d <= max_radius_m) {
      const int32_t prio = (t.kind == TransitKind::AssaultConvoy) ? 0
                         : (t.kind == TransitKind::VipTransport ? 1 : 2);
      cands.push_back(Cand{prio, d, t.transit_id});
    }
  }
  std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
    if (a.priority != b.priority) return a.priority < b.priority;
    if (std::abs(a.dist - b.dist) > 1e-3) return a.dist < b.dist;
    return a.id < b.id;
  });
  const size_t take = std::min<size_t>(cands.size(), static_cast<size_t>(max_results));
  out.reserve(take);
  for (size_t i = 0; i < take; ++i) {
    out.push_back(cands[i].id);
  }
  return out;
}

std::vector<RouteSpawnCandidate> TransitLedger::ComputeRouteSpawnCandidates(
    int32_t transit_id,
    int32_t max_candidates) const {
  std::vector<RouteSpawnCandidate> out;
  const auto* t = Find(transit_id);
  if (t == nullptr || t->route.size() < 2U || max_candidates <= 0) {
    return out;
  }
  const double min_d = std::min(
      t->total_length_m * 0.25,
      kConvoyVehicleSpacingM * static_cast<double>(std::max<size_t>(1U, t->vehicles.size()) - 1U));
  const double max_d = std::max(min_d, t->total_length_m - 35.0);
  static constexpr double kSlides[7] = {0.0, -35.0, 35.0, -65.0, 65.0, -95.0, 95.0};
  for (double delta : kSlides) {
    if (static_cast<int32_t>(out.size()) >= max_candidates) {
      break;
    }
    const double d = std::clamp(t->distance_traveled_m + delta, min_d, max_d);
    bool dup = false;
    for (const auto& existing : out) {
      if (std::abs(existing.distance_traveled_m - d) < 8.0) {
        dup = true;
        break;
      }
    }
    if (dup) continue;
    const TransitPose pose = SampleAlongRoute(t->route, d);
    out.push_back(RouteSpawnCandidate{pose.pos, pose.yaw_deg, d});
  }
  return out;
}

bool TransitLedger::MarkMaterialized(int32_t transit_id, double override_distance_m) {
  auto* t = FindMutable(transit_id);
  if (t == nullptr || t->status != TransitStatus::Abstract) {
    return false;
  }
  if (override_distance_m >= 0.0) {
    t->distance_traveled_m = std::clamp(override_distance_m, 0.0, t->total_length_m);
    UpdateInterpolatedState(*t);
  }
  t->status = TransitStatus::Materialized;
  t->state_elapsed_sec = 0.0f;
  for (size_t i = 0; i < t->vehicles.size(); ++i) {
    const double vd = std::max(0.0, t->distance_traveled_m - kConvoyVehicleSpacingM * static_cast<double>(i));
    t->vehicles[i].spawn_pose = SampleAlongRoute(t->route, vd);
    t->vehicles[i].live_pos = t->vehicles[i].spawn_pose.pos;
    t->vehicles[i].live_route_dist_m = vd;
    t->vehicles[i].has_live_pos = true;
    t->vehicles[i].reached_stop = false;
    t->vehicles[i].target_wp_idx = 0;
    t->vehicles[i].has_target_wp = false;
    t->vehicles[i].overshoot_hold_sec = 0.0f;
  }
  UpdateLookahead(*t, kLookaheadDistanceM);
  UpdateConvoyLookaheads(*t);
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
    v.has_live_pos = false;
    v.reached_stop = false;
    v.target_wp_idx = 0;
    v.has_target_wp = false;
    v.overshoot_hold_sec = 0.0f;
    for (auto& occ : v.occupants) {
      occ.entity_hash = 0;
      occ.mounted = false;
    }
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
    lead.live_pos = {x, y, z};
    lead.has_live_pos = true;
    lead.occupants[0].alive = driver_alive;
    lead.occupants[2].alive = escort_alive;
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
    if (!t->vehicles.empty()) {
      t->vehicles.front().live_seg_idx = t->current_seg_idx;
      t->vehicles.front().live_route_dist_m = t->distance_traveled_m;
    }
    UpdateLookahead(*t, kLookaheadDistanceM);
    UpdateConvoyLookaheads(*t);
  }

  return t->status;
}

void TransitLedger::UpdateVehicleTelemetry(
    int32_t transit_id,
    int32_t veh_index,
    double x,
    double y,
    double z,
    bool vehicle_alive,
    bool driver_alive,
    int32_t alive_occupants,
    int32_t mounted_occupants) {
  auto* t = FindMutable(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) {
    return;
  }
  auto& v = t->vehicles[static_cast<size_t>(veh_index)];
  const GarrisonPoint next_pos{x, y, z};
  if (v.has_live_pos) {
    v.prev_live_pos = v.live_pos;
    v.has_prev_live_pos = true;
    const double dx = next_pos.x - v.prev_live_pos.x;
    const double dy = next_pos.y - v.prev_live_pos.y;
    v.last_step_move_m = std::hypot(dx, dy);
    if (v.last_step_move_m >= 0.4) {
      v.live_heading_x = dx / v.last_step_move_m;
      v.live_heading_y = dy / v.last_step_move_m;
      v.has_live_heading = true;
    }
  } else {
    v.last_step_move_m = 0.0;
  }
  v.live_pos = next_pos;
  v.has_live_pos = true;
  v.vehicle_alive = vehicle_alive;
  v.driver_alive = driver_alive;

  // Sync coarse alive/mounted counts into occupant slots when caller supplies summary counts.
  int32_t rem_alive = std::max(0, alive_occupants);
  int32_t rem_mounted = std::max(0, mounted_occupants);
  for (auto& occ : v.occupants) {
    if (!occ.occupied) continue;
    occ.alive = rem_alive > 0;
    if (rem_alive > 0) --rem_alive;
    occ.mounted = occ.alive && rem_mounted > 0;
    if (occ.mounted) --rem_mounted;
  }

  // Project continuously onto the active route polyline for sub-meter headway tracking.
  if (t->route.size() >= 2U) {
    size_t proj_seg = v.live_seg_idx;
    double proj_dist_m = v.live_route_dist_m;
    double proj_err_m = 0.0;
    if (ProjectOntoRoute(t->route, v.live_pos, v.live_seg_idx, &proj_seg, &proj_dist_m, &proj_err_m)) {
      v.live_seg_idx = proj_seg;
      v.live_route_dist_m = std::min(t->total_length_m, proj_dist_m);
      v.live_proj_err_m = proj_err_m;
      if (veh_index == 0) {
        t->current_pos = v.live_pos;
        t->current_seg_idx = v.live_seg_idx;
        t->distance_traveled_m = std::clamp(v.live_route_dist_m, 0.0, t->total_length_m);
        t->current_chunk_id = t->route[proj_seg].chunk_id;
      }
    }
  }
}

TransitStatus TransitLedger::StepMaterializedConvoy(
    int32_t transit_id,
    float dt_sec,
    bool player_in_lead_car) {
  auto* t = FindMutable(transit_id);
  if (t == nullptr) {
    return TransitStatus::Cancelled;
  }
  const float dt = std::max(0.0f, dt_sec);
  t->state_elapsed_sec += dt;
  t->player_riding = player_in_lead_car;
  if (player_in_lead_car) {
    t->player_ever_boarded = true;
  }

  if (t->vehicles.empty()) {
    t->status = TransitStatus::Cancelled;
    return t->status;
  }

  // Update smoothed per-vehicle live ground speed and overshoot hold timer.
  if (dt > 0.01f) {
    for (auto& v : t->vehicles) {
      if (v.has_prev_live_pos) {
        if (v.last_step_move_m < 0.05) {
          v.live_speed_mps = 0.0f;
        } else {
          const float inst = static_cast<float>(v.last_step_move_m / static_cast<double>(dt));
          v.live_speed_mps = std::clamp(v.live_speed_mps * 0.30f + inst * 0.70f, 0.0f, 60.0f);
        }
      }
      if (v.signed_gap_m < -2.0 && v.holding_for_headway) {
        v.overshoot_hold_sec += dt;
      } else if (v.signed_gap_m >= 0.0) {
        v.overshoot_hold_sec = 0.0f;
      }
    }
  }

  // Interception check: if every convoy vehicle or driver is gone before Dismounting/HandedOff.
  if (t->status == TransitStatus::StagingApproach ||
      t->status == TransitStatus::WaitingForPlayer ||
      t->status == TransitStatus::Materialized) {
    bool any_viable_car = false;
    for (const auto& v : t->vehicles) {
      if (v.vehicle_alive && v.driver_alive) {
        any_viable_car = true;
        break;
      }
    }
    if (!any_viable_car) {
      t->status = TransitStatus::Intercepted;
      return t->status;
    }
  }

  auto check_curb_stop = [&](size_t vi, TransitVehicleSpec& v, const GarrisonPoint& stop_pos) {
    if (v.reached_stop) {
      return;
    }
    if (!v.vehicle_alive || !v.driver_alive) {
      v.reached_stop = true;
      return;
    }
    if (!v.has_live_pos) {
      return;
    }
    const double d = Dist2D(v.live_pos, stop_pos);
    if (d <= kCurbStopRadiusM) {
      v.reached_stop = true;
      v.stopped_near_stop_sec = 0.0f;
      return;
    }
    // If a trailing vehicle has pulled up cleanly behind a parked predecessor,
    // accept its parked slot so it doesn't try to creep past the lead car.
    bool parked_behind_ahead = false;
    if (vi > 0 && d <= 42.0) {
      const auto& ahead = t->vehicles[vi - 1U];
      if (ahead.reached_stop && ahead.has_live_pos &&
          Dist2D(v.live_pos, ahead.live_pos) <= 13.0) {
        parked_behind_ahead = true;
      }
    }
    // If street traffic or curb braking brings the car to a halt close to its
    // stop point, accept the parked position instead of wedging in Approach.
    if ((d <= kCurbStallRadiusM || parked_behind_ahead) && v.has_prev_live_pos) {
      const double speed_mps = dt > 0.01f ? (v.last_step_move_m / static_cast<double>(dt)) : 0.0;
      if (speed_mps < 0.75) {
        v.stopped_near_stop_sec += dt;
        const float req_sec = parked_behind_ahead ? 1.0f : kCurbStallSec;
        if (v.stopped_near_stop_sec >= req_sec) {
          v.reached_stop = true;
          v.stopped_near_stop_sec = 0.0f;
        }
      } else {
        v.stopped_near_stop_sec = 0.0f;
      }
    } else {
      v.stopped_near_stop_sec = 0.0f;
    }
  };

  switch (t->status) {
    case TransitStatus::StagingApproach: {
      // Check whether each car has pulled up curbside at its staging slot.
      bool all_parked = true;
      for (size_t i = 0; i < t->vehicles.size(); ++i) {
        auto& v = t->vehicles[i];
        check_curb_stop(i, v, v.stage_stop_pose.pos);
        if (!v.reached_stop) {
          all_parked = false;
        }
      }
      if (t->vehicles.front().reached_stop) {
        t->lead_arrived_sec += dt;
      }
      // When V is riding in Car 0, transition to WaitingForPlayer as soon as
      // Car 0 pulls up so V can board immediately while trailing cars finish
      // parking behind Car 0. For NPC-only convoys, wait for all cars (or 5 s).
      const bool lead_ready_for_player = t->player_in_squad && t->vehicles.front().reached_stop;
      const bool lead_ready_npc = !t->player_in_squad && t->vehicles.front().reached_stop &&
                                  t->lead_arrived_sec >= 5.0f;
      if (all_parked || lead_ready_for_player || lead_ready_npc) {
        t->state_elapsed_sec = 0.0f;
        t->lead_arrived_sec = 0.0f;
        t->player_boarded_sec = 0.0f;
        if (t->player_in_squad) {
          t->status = TransitStatus::WaitingForPlayer;
          UpdateConvoyLookaheads(*t);
        } else {
          // Non-player raid convoy immediately starts the main route.
          if (t->main_route.size() >= 2U) {
            t->route = t->main_route;
            t->total_length_m = NormalizeRoute(t->route);
            t->distance_traveled_m = 0.0;
            t->current_seg_idx = 0;
            for (auto& v : t->vehicles) {
              v.live_seg_idx = 0;
              v.live_route_dist_m = 0.0;
              if (v.has_live_pos) {
                ProjectOntoRoute(t->route, v.live_pos, 0U, &v.live_seg_idx, &v.live_route_dist_m);
              }
              v.reached_stop = false;
              v.stopped_near_stop_sec = 0.0f;
              v.target_wp_idx = 0;
              v.has_target_wp = false;
              v.overshoot_hold_sec = 0.0f;
            }
          }
          t->status = TransitStatus::Materialized;
          UpdateConvoyLookaheads(*t);
        }
      } else {
        UpdateConvoyLookaheads(*t);
      }
      break;
    }

    case TransitStatus::WaitingForPlayer: {
      // Let trailing cars finish pulling up to their curbside staging slots
      // while Car 0 waits for V to climb into seat_front_right.
      bool any_trailing_moving = false;
      for (size_t i = 0; i < t->vehicles.size(); ++i) {
        auto& v = t->vehicles[i];
        check_curb_stop(i, v, v.stage_stop_pose.pos);
        if (!v.reached_stop) {
          any_trailing_moving = true;
        }
      }
      if (any_trailing_moving) {
        UpdateConvoyLookaheads(*t);
      }
      // Wait patiently until V climbs into Car 0's passenger seat, then give the
      // door-close animation kPlayerDoorCloseDelaySec before pulling out.
      if (player_in_lead_car) {
        t->player_boarded_sec += dt;
        if (t->player_boarded_sec >= kPlayerDoorCloseDelaySec) {
          if (t->main_route.size() >= 2U) {
            t->route = t->main_route;
            t->total_length_m = NormalizeRoute(t->route);
            t->distance_traveled_m = 0.0;
            t->current_seg_idx = 0;
            for (auto& v : t->vehicles) {
              v.live_seg_idx = 0;
              v.live_route_dist_m = 0.0;
              if (v.has_live_pos) {
                ProjectOntoRoute(t->route, v.live_pos, 0U, &v.live_seg_idx, &v.live_route_dist_m);
              }
              v.reached_stop = false;
              v.stopped_near_stop_sec = 0.0f;
              v.target_wp_idx = 0;
              v.has_target_wp = false;
              v.overshoot_hold_sec = 0.0f;
            }
          }
          t->status = TransitStatus::Materialized;
          t->state_elapsed_sec = 0.0f;
          t->lead_arrived_sec = 0.0f;
          UpdateConvoyLookaheads(*t);
        }
      } else {
        t->player_boarded_sec = 0.0f;
      }
      break;
    }

    case TransitStatus::Materialized: {
      // Owner rule: if V exits Car 0 mid-ride, KEEP DRIVING to R_target!
      bool all_arrived = true;
      bool any_unarrived_moving = false;
      for (size_t i = 0; i < t->vehicles.size(); ++i) {
        auto& v = t->vehicles[i];
        check_curb_stop(i, v, v.target_stop_pose.pos);
        if (!v.reached_stop) {
          all_arrived = false;
          if (!v.has_prev_live_pos || v.live_speed_mps >= 0.75f) {
            any_unarrived_moving = true;
          }
        }
      }
      const bool lead_arrived = t->vehicles.front().reached_stop;
      if (lead_arrived) {
        t->lead_arrived_sec += dt;
      }

      // If an assault convoy car reaches the destination curb before trailing
      // cars arrive, let the arrived car(s) dismount at the curb while trailing
      // cars keep driving all the way to the disembark location (never dismount mid-road!).
      if (!all_arrived && t->kind == TransitKind::AssaultConvoy) {
        for (size_t i = 0; i < t->vehicles.size(); ++i) {
          auto& v = t->vehicles[i];
          if (!v.reached_stop || v.dismount_released) {
            continue;
          }
          bool prev_ready = true;
          if (i > 0) {
            const auto& prev = t->vehicles[i - 1U];
            if (!prev.reached_stop) {
              prev_ready = false;
            } else {
              for (const auto& po : prev.occupants) {
                if (po.occupied && po.alive && po.mounted) {
                  prev_ready = false;
                  break;
                }
              }
            }
          }
          if (prev_ready) {
            v.dismount_released = true;
          }
        }
      }

      // Only fail-open out of Materialized if unarrived cars are genuinely stalled
      // for 20 s (or hit an absolute 45 s safety ceiling); never cut off a moving rear car!
      const bool trailing_stalled_fail_open =
          lead_arrived && ((!any_unarrived_moving && t->lead_arrived_sec >= 20.0f) ||
                           t->lead_arrived_sec >= 45.0f);
      if (all_arrived || trailing_stalled_fail_open) {
        t->distance_traveled_m = t->total_length_m;
        if (!t->route.empty()) {
          t->current_seg_idx = t->route.size() - 1U;
        }
        t->state_elapsed_sec = 0.0f;
        t->lead_arrived_sec = 0.0f;
        if (t->kind == TransitKind::AssaultConvoy) {
          t->status = TransitStatus::Dismounting;
          for (size_t i = 0; i < t->vehicles.size(); ++i) {
            if (i == 0 && t->vehicles[i].reached_stop) {
              t->vehicles[i].dismount_released = true;
            }
          }
        } else {
          t->status = TransitStatus::Arrived;
        }
      } else {
        UpdateConvoyLookaheads(*t);
      }
      break;
    }

    case TransitStatus::Dismounting: {
      // Stagger car-by-car fireteam dismount at the disembark location (Car 0
      // immediately, Car i once arrived and either Car i-1 finished unmounting or
      // stagger elapsed). Never release dismount on a still-driving unarrived car
      // until the fail-open timeout.
      bool any_npc_still_mounted = false;
      bool any_still_driving = false;
      for (size_t i = 0; i < t->vehicles.size(); ++i) {
        auto& v = t->vehicles[i];
        if (!v.reached_stop) {
          check_curb_stop(i, v, v.target_stop_pose.pos);
        }
        bool prev_empty = true;
        if (i > 0) {
          for (const auto& po : t->vehicles[i - 1U].occupants) {
            if (po.occupied && po.alive && po.mounted) {
              prev_empty = false;
              break;
            }
          }
        }
        if (!v.dismount_released && v.reached_stop &&
            (i == 0 || prev_empty ||
             t->state_elapsed_sec >= kCarDismountStaggerSec * static_cast<float>(i))) {
          v.dismount_released = true;
        }
        if (!v.reached_stop && !v.dismount_released) {
          any_still_driving = true;
        }
        for (const auto& occ : v.occupants) {
          if (occ.occupied && occ.alive && occ.mounted) {
            any_npc_still_mounted = true;
          }
        }
      }
      if (any_still_driving) {
        UpdateConvoyLookaheads(*t);
      }
      const bool all_released = std::all_of(
          t->vehicles.begin(), t->vehicles.end(),
          [](const TransitVehicleSpec& v) { return v.dismount_released; });
      if ((all_released && !any_npc_still_mounted) || t->state_elapsed_sec >= kDismountFailOpenSec) {
        t->status = TransitStatus::HandedOff;
        t->state_elapsed_sec = 0.0f;
      }
      break;
    }

    case TransitStatus::Abstract:
    case TransitStatus::Arrived:
    case TransitStatus::Intercepted:
    case TransitStatus::Cancelled:
    case TransitStatus::HandedOff:
      break;
  }

  return t->status;
}

bool TransitLedger::MarkHandedOff(int32_t transit_id) {
  auto* t = FindMutable(transit_id);
  if (t == nullptr) return false;
  t->status = TransitStatus::HandedOff;
  return true;
}

bool TransitLedger::SetConvoyPace(int32_t transit_id, ConvoyPace pace) {
  auto* t = FindMutable(transit_id);
  if (t == nullptr) return false;
  t->pace = pace;
  UpdateConvoyLookaheads(*t);
  return true;
}

ConvoyPace TransitLedger::GetConvoyPace(int32_t transit_id) const {
  const auto* t = Find(transit_id);
  return t != nullptr ? t->pace : ConvoyPace::Normal;
}

TransitPose TransitLedger::ComputeVehicleSpawnPose(int32_t transit_id, int32_t veh_index) const {
  const auto* t = Find(transit_id);
  if (t == nullptr) {
    return {};
  }
  if (veh_index >= 0 && static_cast<size_t>(veh_index) < t->vehicles.size()) {
    const auto& v = t->vehicles[static_cast<size_t>(veh_index)];
    if (v.spawn_pose.pos.x != 0.0 || v.spawn_pose.pos.y != 0.0 || v.spawn_pose.pos.z != 0.0) {
      return v.spawn_pose;
    }
  }
  if (veh_index <= 0 || t->route.size() < 2U) {
    return TransitPose{t->current_pos, t->current_yaw_deg};
  }
  // Walk backward along the actual road polyline when route distance allows,
  // falling back to tangent offset behind the route start.
  const double back = kConvoyVehicleSpacingM * static_cast<double>(veh_index);
  if (t->distance_traveled_m >= back) {
    return SampleAlongRoute(t->route, t->distance_traveled_m - back);
  }
  const size_t i = std::min(t->current_seg_idx, t->route.size() - 2U);
  const auto& a = t->route[i].pos;
  const auto& b = t->route[i + 1U].pos;
  const double dx = b.x - a.x;
  const double dy = b.y - a.y;
  const double len = std::sqrt(dx * dx + dy * dy);
  if (len < 1e-4) {
    return TransitPose{t->current_pos, t->current_yaw_deg};
  }
  return TransitPose{
      GarrisonPoint{
          t->current_pos.x - (dx / len) * back,
          t->current_pos.y - (dy / len) * back,
          t->current_pos.z,
      },
      HeadingYawDeg(a, b),
  };
}

GarrisonPoint TransitLedger::ComputeVehicleSpawnPos(int32_t transit_id, int32_t veh_index) const {
  return ComputeVehicleSpawnPose(transit_id, veh_index).pos;
}

TransitPose TransitLedger::GetActiveStopPose(int32_t transit_id, int32_t veh_index) const {
  const auto* t = Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) {
    return {};
  }
  const auto& v = t->vehicles[static_cast<size_t>(veh_index)];
  if (t->status == TransitStatus::StagingApproach || t->status == TransitStatus::WaitingForPlayer) {
    return v.stage_stop_pose;
  }
  return v.target_stop_pose;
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
