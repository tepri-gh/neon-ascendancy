#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "garrison.hpp"

namespace neon::sim {

// Pure C++20 NCPD Criminal Bounty Encounter Planner & Non-Node Hustle Site Definitions (P-06).
// Zero OS, SQLite, RED4ext, or game-engine dependencies.

inline constexpr int32_t kNcpdFactionId = 50;
inline constexpr int32_t kBountyCooldownHours = 72;
inline constexpr double kBountyMinNodeClearanceM = 120.0;
inline constexpr double kBountyHustleNodeOverlapM = 50.0;
inline constexpr double kBountyMinSpotSeparationM = 2.0;
inline constexpr int32_t kBountyMinSpotsLowMod = 4;
inline constexpr int32_t kBountyMinSpotsHighExt = 6;

enum class BountyTier : uint8_t {
  Low = 1,
  Moderate = 2,
  High = 3,
  Extreme = 4,
};

struct HustleSpotDef {
  int32_t spot_id = 0;
  std::string node_ref;
  std::string spot_role;
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
  double yaw = 0.0;
};

struct HustlePatrolDef {
  int32_t patrol_id = 0;
  std::string node_ref;
  std::vector<GarrisonPoint> points;
};

struct HustleSuitabilityDef {
  std::string suitability;
  int32_t score = 0;
};

struct HustleSiteDef {
  int32_t site_id = 0;
  std::string code;
  int32_t district_id = 0;
  std::string district_name;
  int32_t sub_territory_id = 0;
  std::string sub_territory_name;
  double anchor_x = 0.0;
  double anchor_y = 0.0;
  double anchor_z = 0.0;
  double radius_m = 40.0;
  int32_t default_faction_id = 0;
  int32_t initial_owner_faction_id = 0;
  std::vector<HustleSpotDef> spots;
  std::vector<HustlePatrolDef> patrols;
  std::vector<HustleSuitabilityDef> suitabilities;
};

struct BountyTierSpec {
  BountyTier tier = BountyTier::Low;
  const char* label = "Low";
  const char* warrant_class = "Street Warrant";
  int32_t min_units = 3;
  int32_t max_units = 4;
  int32_t min_spots_required = kBountyMinSpotsLowMod;
  int32_t target_pl_min = 16;
  int32_t target_pl_max = 22;
  int32_t escort_pl_min = 12;
  int32_t escort_pl_max = 18;
  int64_t reward_min_eddies = 1800;
  int64_t reward_max_eddies = 2500;
  int64_t clear_bonus_eddies = 400;
  int32_t street_cred_xp = 150;
};

struct BountyEncounterPlan {
  int32_t contract_id = 0;
  int32_t site_id = 0;
  std::string site_code;
  int32_t district_id = 0;
  std::string district_name;
  int32_t sub_territory_id = 0;
  std::string sub_territory_name;
  int32_t criminal_faction_id = 7;
  BountyTier tier = BountyTier::Low;
  std::string target_name;
  GarrisonPoint anchor;
  double radius_m = 40.0;
  // Slot 0 is always the named Bounty Target (is_boss = true).
  std::vector<GarrisonSpawnSlot> slots;
};

// Criminal gang allowlist {1..8}: never returns NCPD (50), Aldecaldos (9), Afterlife (53),
// NetWatch (25), or corporations.
[[nodiscard]] bool IsCriminalGangFaction(int32_t faction_id);
[[nodiscard]] int32_t ResolveBountyCriminalFaction(
    int32_t default_faction_id, int32_t initial_owner_faction_id);

[[nodiscard]] BountyTier SanitizeBountyTier(uint8_t raw_tier);
[[nodiscard]] BountyTierSpec GetBountyTierSpec(BountyTier tier);
[[nodiscard]] const char* BountyTierLabel(BountyTier tier);
[[nodiscard]] const char* BountyWarrantClass(BountyTier tier);

// Evaluates the hard non-node hustle eligibility filter (clearance >= 120m from every garrison
// node's perimeter, not tied to any hustle_* node by code or < 50m proximity, >= 4 spots).
[[nodiscard]] bool IsEligibleBountyHustleSite(
    const HustleSiteDef& site,
    const std::vector<GarrisonNodeAnchors>& garrison_nodes,
    double min_clearance_m = kBountyMinNodeClearanceM);

// Deterministic warrant target name for a criminal gang & tier.
[[nodiscard]] std::string GenerateBountyTargetName(
    int32_t criminal_faction_id, BountyTier tier, uint64_t seed);

// Deterministic encounter placement onto spaced site_spots (>= 2.0 m XY separation, deprioritizing
// crowd/sleep/driver) + site_patrol_points using existing Character.NA_* / Character.NA_Boss_*
// records from GarrisonTemplates.yaml.
[[nodiscard]] BountyEncounterPlan BuildBountyEncounterPlan(
    const HustleSiteDef& site,
    int32_t contract_id,
    BountyTier tier,
    int32_t criminal_faction_id,
    const std::string& target_name_override,
    uint64_t seed);

}  // namespace neon::sim
