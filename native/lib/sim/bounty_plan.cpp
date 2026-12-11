#include "bounty_plan.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace neon::sim {

namespace {

struct SplitMix64 {
  uint64_t state;

  explicit SplitMix64(uint64_t seed) : state(seed ^ 0x9E3779B97F4A7C15ULL) {}

  uint64_t Next() {
    uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
  }

  int32_t NextRange(int32_t lo, int32_t hi) {
    if (hi <= lo) {
      return lo;
    }
    const uint64_t span = static_cast<uint64_t>(hi - lo) + 1ULL;
    return lo + static_cast<int32_t>(Next() % span);
  }
};

double Dist3D(double ax, double ay, double az, double bx, double by, double bz) {
  const double dx = ax - bx;
  const double dy = ay - by;
  const double dz = az - bz;
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

double DistXY(const GarrisonPoint& a, const GarrisonPoint& b) {
  const double dx = a.x - b.x;
  const double dy = a.y - b.y;
  return std::sqrt(dx * dx + dy * dy);
}

bool EndsWith(std::string_view s, std::string_view suffix) {
  return suffix.size() <= s.size() &&
         s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool StartsWith(std::string_view s, std::string_view prefix) {
  return prefix.size() <= s.size() && s.compare(0, prefix.size(), prefix) == 0;
}

// Lower score = higher priority for combat/bounty placement.
// Deprioritize crowd, sleep, driver roles while preferring guard/patrol/sniper/cover/idle.
int32_t SpotRolePriority(std::string_view role) {
  if (role == "guard" || role == "cover" || role == "sniper") return 0;
  if (role == "patrol" || role == "inspect" || role == "search") return 1;
  if (role == "idle" || role == "unknown" || role.empty()) return 2;
  if (role == "sit" || role == "work" || role == "drink" || role == "eat" ||
      role == "drug" || role == "dance") {
    return 3;
  }
  if (role == "crowd" || role == "sleep" || role == "driver") return 10;
  return 4;
}

bool IsWellSeparatedXY(
    const GarrisonPoint& pt,
    const std::vector<GarrisonPoint>& placed,
    double min_sep_m) {
  for (const auto& existing : placed) {
    if (DistXY(pt, existing) < min_sep_m) {
      return false;
    }
  }
  return true;
}

}  // namespace

bool IsCriminalGangFaction(int32_t faction_id) {
  return faction_id >= 1 && faction_id <= 8;
}

int32_t ResolveBountyCriminalFaction(
    int32_t default_faction_id, int32_t initial_owner_faction_id) {
  if (IsCriminalGangFaction(default_faction_id)) {
    return default_faction_id;
  }
  if (IsCriminalGangFaction(initial_owner_faction_id)) {
    return initial_owner_faction_id;
  }
  return 7;  // Scavengers fallback
}

BountyTier SanitizeBountyTier(uint8_t raw_tier) {
  switch (raw_tier) {
    case 1:
      return BountyTier::Low;
    case 2:
      return BountyTier::Moderate;
    case 3:
      return BountyTier::High;
    case 4:
      return BountyTier::Extreme;
    default:
      return BountyTier::Low;
  }
}

BountyTierSpec GetBountyTierSpec(BountyTier tier) {
  switch (tier) {
    case BountyTier::Low:
      return BountyTierSpec{
          BountyTier::Low,
          "Low",
          "Street Warrant",
          3,
          4,
          kBountyMinSpotsLowMod,
          16,
          22,
          12,
          18,
          1800,
          2500,
          400,
          150,
      };
    case BountyTier::Moderate:
      return BountyTierSpec{
          BountyTier::Moderate,
          "Moderate",
          "Gang Enforcer",
          4,
          6,
          kBountyMinSpotsLowMod,
          24,
          32,
          20,
          28,
          3500,
          4800,
          750,
          300,
      };
    case BountyTier::High:
      return BountyTierSpec{
          BountyTier::High,
          "High",
          "Syndicate Captain",
          6,
          7,
          kBountyMinSpotsHighExt,
          36,
          46,
          32,
          42,
          6500,
          8500,
          1200,
          500,
      };
    case BountyTier::Extreme:
      return BountyTierSpec{
          BountyTier::Extreme,
          "Extreme",
          "High-Value",
          6,
          8,
          kBountyMinSpotsHighExt,
          50,
          60,
          44,
          54,
          11000,
          14000,
          2000,
          800,
      };
  }
  return GetBountyTierSpec(BountyTier::Low);
}

const char* BountyTierLabel(BountyTier tier) {
  return GetBountyTierSpec(tier).label;
}

const char* BountyWarrantClass(BountyTier tier) {
  return GetBountyTierSpec(tier).warrant_class;
}

bool IsEligibleBountyHustleSite(
    const HustleSiteDef& site,
    const std::vector<GarrisonNodeAnchors>& garrison_nodes,
    double min_clearance_m) {
  if (static_cast<int32_t>(site.spots.size()) < kBountyMinSpotsLowMod) {
    return false;
  }
  for (const auto& gn : garrison_nodes) {
    const double d3 = Dist3D(
        site.anchor_x, site.anchor_y, site.anchor_z,
        gn.area_pos.x, gn.area_pos.y, gn.area_pos.z);

    if (StartsWith(gn.code, "hustle_")) {
      const std::string_view tail(gn.code.data() + 7, gn.code.size() - 7);
      if (site.code == gn.code || EndsWith(site.code, tail)) {
        return false;
      }
      if (d3 < kBountyHustleNodeOverlapM) {
        return false;
      }
    }

    const double perimeter_clearance = d3 - gn.area_radius_m;
    if (perimeter_clearance < min_clearance_m) {
      return false;
    }
  }
  return true;
}

std::string GenerateBountyTargetName(
    int32_t criminal_faction_id, BountyTier tier, uint64_t seed) {
  SplitMix64 rng(seed ^ (static_cast<uint64_t>(criminal_faction_id) * 0x9E3779B97F4A7C15ULL) ^
                 (static_cast<uint64_t>(tier) << 40U));

  static constexpr std::array<const char*, 16> kFirstNames = {
      "Rico",  "Vex",    "Kira",  "Dante", "Mina",   "Tarek", "Sable",  "Juno",
      "Koji",  "Zara",   "Bram",  "Niko",  "Yuri",   "Elena", "Hector", "Raze",
  };
  static constexpr std::array<const char*, 16> kNicknames = {
      "\"Chromejaw\"", "\"Flatline\"", "\"Zero-G\"",    "\"Razor\"",
      "\"Blackout\"",  "\"Ripper\"",   "\"Voltage\"",   "\"Shiver\"",
      "\"Sledge\"",    "\"Ghost\"",    "\"Burnout\"",   "\"Viper\"",
      "\"Grinder\"",   "\"Cinder\"",   "\"Shortwave\"", "\"Kilo\"",
  };
  static constexpr std::array<const char*, 16> kSurnames = {
      "Vargas", "Kowalski", "Sato",    "Volkov", "Reyes",  "Okafor", "Novak",  "Chen",
      "Morales", "Kovac",   "Tanaka",  "Silva",  "Orlov",  "Diaz",   "Bauer",  "Kessler",
  };

  const char* first = kFirstNames[static_cast<size_t>(rng.Next() % kFirstNames.size())];
  const char* nick = kNicknames[static_cast<size_t>(rng.Next() % kNicknames.size())];
  const char* last = kSurnames[static_cast<size_t>(rng.Next() % kSurnames.size())];

  if (tier == BountyTier::High || tier == BountyTier::Extreme) {
    return std::string(first) + " " + nick + " " + last;
  }
  return std::string(first) + " " + last;
}

BountyEncounterPlan BuildBountyEncounterPlan(
    const HustleSiteDef& site,
    int32_t contract_id,
    BountyTier tier,
    int32_t criminal_faction_id,
    const std::string& target_name_override,
    uint64_t seed) {
  const int32_t gang_id = IsCriminalGangFaction(criminal_faction_id)
                              ? criminal_faction_id
                              : ResolveBountyCriminalFaction(
                                    site.default_faction_id, site.initial_owner_faction_id);
  const BountyTierSpec spec = GetBountyTierSpec(tier);
  SplitMix64 rng(seed ^ (static_cast<uint64_t>(site.site_id) * 0xBF58476D1CE4E5B9ULL) ^
                 (static_cast<uint64_t>(contract_id) * 0x94D049BB133111EBULL));

  BountyEncounterPlan plan;
  plan.contract_id = contract_id;
  plan.site_id = site.site_id;
  plan.site_code = site.code;
  plan.district_id = site.district_id;
  plan.district_name = site.district_name;
  plan.sub_territory_id = site.sub_territory_id;
  plan.sub_territory_name = site.sub_territory_name;
  plan.criminal_faction_id = gang_id;
  plan.tier = tier;
  plan.target_name = target_name_override.empty()
                         ? GenerateBountyTargetName(gang_id, tier, seed)
                         : target_name_override;
  plan.anchor = GarrisonPoint{site.anchor_x, site.anchor_y, site.anchor_z};
  plan.radius_m = std::max(12.0, site.radius_m);

  const int32_t total_units = rng.NextRange(spec.min_units, spec.max_units);
  const std::string faction_key = ResolveFactionTemplateKey(gang_id);

  // 1. Build candidate spot list ordered by combat role priority, then proximity to anchor.
  std::vector<const HustleSpotDef*> ordered_spots;
  ordered_spots.reserve(site.spots.size());
  for (const auto& sp : site.spots) {
    ordered_spots.push_back(&sp);
  }
  std::sort(ordered_spots.begin(), ordered_spots.end(),
            [&](const HustleSpotDef* a, const HustleSpotDef* b) {
              const int32_t pa = SpotRolePriority(a->spot_role);
              const int32_t pb = SpotRolePriority(b->spot_role);
              if (pa != pb) return pa < pb;
              const double da = Dist3D(a->x, a->y, a->z, site.anchor_x, site.anchor_y, site.anchor_z);
              const double db = Dist3D(b->x, b->y, b->z, site.anchor_x, site.anchor_y, site.anchor_z);
              if (std::abs(da - db) > 1e-4) return da < db;
              return a->spot_id < b->spot_id;
            });

  // Select spaced spots enforcing minimum 2.0 m XY separation.
  struct ChosenSpot {
    GarrisonPoint pos;
    std::string spot_ref;
    std::string role;
  };
  std::vector<ChosenSpot> chosen;
  std::vector<GarrisonPoint> placed_pts;
  chosen.reserve(static_cast<size_t>(total_units));
  placed_pts.reserve(static_cast<size_t>(total_units));

  for (const auto* sp : ordered_spots) {
    if (static_cast<int32_t>(chosen.size()) >= total_units) {
      break;
    }
    const GarrisonPoint pt{sp->x, sp->y, sp->z};
    if (IsWellSeparatedXY(pt, placed_pts, kBountyMinSpotSeparationM)) {
      chosen.push_back(ChosenSpot{pt, sp->node_ref, sp->spot_role});
      placed_pts.push_back(pt);
    }
  }

  // Fallback ring around anchor (or first spot) if fewer than total_units spaced spots exist.
  const GarrisonPoint ring_center =
      !placed_pts.empty() ? placed_pts.front() : plan.anchor;
  int32_t ring_step = 0;
  while (static_cast<int32_t>(chosen.size()) < total_units && ring_step < 64) {
    const double ring_radius = 2.6 + static_cast<double>(ring_step / 8) * 2.5;
    const double angle = (static_cast<double>(ring_step % 8) / 8.0) * 6.283185307179586;
    const GarrisonPoint cand{
        ring_center.x + std::cos(angle) * ring_radius,
        ring_center.y + std::sin(angle) * ring_radius,
        ring_center.z,
    };
    if (IsWellSeparatedXY(cand, placed_pts, kBountyMinSpotSeparationM)) {
      chosen.push_back(ChosenSpot{cand, "", ""});
      placed_pts.push_back(cand);
    }
    ++ring_step;
  }

  // Collect valid patrols (>= 2 waypoints).
  std::vector<const HustlePatrolDef*> valid_patrols;
  for (const auto& p : site.patrols) {
    if (p.points.size() >= 2U) {
      valid_patrols.push_back(&p);
    }
  }

  // 2. Build slot 0: Named Bounty Target.
  {
    GarrisonSpawnSlot target;
    target.slot_index = 0;
    target.faction_id = gang_id;
    target.is_boss = true;
    target.boss_display_name = plan.target_name;
    target.power_level = rng.NextRange(spec.target_pl_min, spec.target_pl_max);

    BossArchetype arch = BossArchetype::Enforcer;
    UnitRarity rarity = UnitRarity::Elite;
    if (tier == BountyTier::Low) {
      const int32_t r = rng.NextRange(0, 2);
      arch = (r == 0) ? BossArchetype::Enforcer
                      : (r == 1 ? BossArchetype::Vanguard : BossArchetype::Netrunner);
      rarity = UnitRarity::Elite;
      target.weapons_tier = 1;
      target.cyberware_tier = 1;
    } else if (tier == BountyTier::Moderate) {
      const int32_t r = rng.NextRange(0, 2);
      arch = (r == 0) ? BossArchetype::Enforcer
                      : (r == 1 ? BossArchetype::Vanguard : BossArchetype::Netrunner);
      rarity = UnitRarity::Elite;
      target.weapons_tier = 2;
      target.cyberware_tier = 2;
    } else if (tier == BountyTier::High) {
      const int32_t r = rng.NextRange(0, 2);
      arch = (r == 0) ? BossArchetype::Vanguard
                      : (r == 1 ? BossArchetype::Enforcer : BossArchetype::Netrunner);
      rarity = UnitRarity::Boss;
      target.weapons_tier = 4;
      target.cyberware_tier = 4;
    } else {
      // Tier 4 Extreme: Vanguard or Netrunner Boss.
      arch = (rng.NextRange(0, 1) == 0) ? BossArchetype::Vanguard : BossArchetype::Netrunner;
      rarity = UnitRarity::Boss;
      target.weapons_tier = 5;
      target.cyberware_tier = 5;
    }

    target.rarity = rarity;
    target.role = (arch == BossArchetype::Netrunner) ? GarrisonRole::Netrunner : GarrisonRole::Elite;
    target.record_id = FormatBossRecordId(faction_key, arch, rarity);
    target.assignment = AssignmentKind::BossSeat;
    if (!chosen.empty()) {
      target.spawn_pos = chosen[0].pos;
      target.spot_ref = chosen[0].spot_ref;
    } else {
      target.spawn_pos = plan.anchor;
    }
    plan.slots.push_back(std::move(target));
  }

  // 3. Build escort roles per threat tier specification.
  const int32_t escort_count = std::max(0, static_cast<int32_t>(chosen.size()) - 1);
  struct EscortTemplate {
    GarrisonRole role;
    GearBracket bracket;
    UnitRarity rarity;
    int32_t tech_tier;
  };
  std::vector<EscortTemplate> escorts;
  escorts.reserve(static_cast<size_t>(escort_count));

  for (int32_t i = 0; i < escort_count; ++i) {
    EscortTemplate et{GarrisonRole::GuardRanged, GearBracket::Low, UnitRarity::Normal, 1};
    switch (tier) {
      case BountyTier::Low: {
        // Low: Low gear guards (mix ranged/melee).
        et.bracket = GearBracket::Low;
        et.tech_tier = 1;
        et.role = (i % 3 == 1) ? GarrisonRole::GuardMelee : GarrisonRole::GuardRanged;
        et.rarity = UnitRarity::Normal;
        break;
      }
      case BountyTier::Moderate: {
        // Moderate: Low/Mid + 1 Specialist.
        if (i == 0) {
          const int32_t sr = rng.NextRange(0, 2);
          et.role = (sr == 0) ? GarrisonRole::Heavy
                              : (sr == 1 ? GarrisonRole::Sniper : GarrisonRole::Netrunner);
          et.bracket = GearBracket::Mid;
          et.rarity = UnitRarity::Specialist;
          et.tech_tier = 3;
        } else {
          et.role = (i % 3 == 2) ? GarrisonRole::GuardMelee : GarrisonRole::GuardRanged;
          et.bracket = (i % 2 == 0) ? GearBracket::Mid : GearBracket::Low;
          et.rarity = UnitRarity::Normal;
          et.tech_tier = (et.bracket == GearBracket::Mid) ? 3 : 2;
        }
        break;
      }
      case BountyTier::High: {
        // High: Mid/High + Netrunner + Heavy.
        if (i == 0) {
          et.role = GarrisonRole::Netrunner;
          et.bracket = GearBracket::High;
          et.rarity = UnitRarity::Specialist;
          et.tech_tier = 4;
        } else if (i == 1) {
          et.role = GarrisonRole::Heavy;
          et.bracket = GearBracket::High;
          et.rarity = UnitRarity::Specialist;
          et.tech_tier = 4;
        } else if (i == 2) {
          et.role = (rng.NextRange(0, 1) == 0) ? GarrisonRole::Sniper : GarrisonRole::Elite;
          et.bracket = GearBracket::Mid;
          et.rarity = RoleDefaultRarity(et.role);
          et.tech_tier = 3;
        } else {
          et.role = (i % 2 == 0) ? GarrisonRole::GuardRanged : GarrisonRole::GuardMelee;
          et.bracket = (i % 2 == 0) ? GearBracket::High : GearBracket::Mid;
          et.rarity = UnitRarity::Normal;
          et.tech_tier = (et.bracket == GearBracket::High) ? 4 : 3;
        }
        break;
      }
      case BountyTier::Extreme: {
        // Extreme: High + Netrunner + 2 Elites.
        if (i == 0) {
          et.role = GarrisonRole::Netrunner;
          et.bracket = GearBracket::High;
          et.rarity = UnitRarity::Specialist;
          et.tech_tier = 5;
        } else if (i == 1 || i == 2) {
          et.role = GarrisonRole::Elite;
          et.bracket = GearBracket::High;
          et.rarity = UnitRarity::Elite;
          et.tech_tier = 5;
        } else if (i == 3) {
          et.role = GarrisonRole::Heavy;
          et.bracket = GearBracket::High;
          et.rarity = UnitRarity::Specialist;
          et.tech_tier = 5;
        } else {
          et.role = (i % 2 == 0) ? GarrisonRole::GuardRanged : GarrisonRole::GuardMelee;
          et.bracket = GearBracket::High;
          et.rarity = UnitRarity::Normal;
          et.tech_tier = 4;
        }
        break;
      }
    }
    escorts.push_back(et);
  }

  // Assign patrols to up to min(valid_patrols.size(), max(1, escort_count / 2)) escorts.
  size_t next_patrol_idx = 0;
  const size_t max_patrollers =
      valid_patrols.empty() ? 0U
                            : std::min<size_t>(valid_patrols.size(),
                                               static_cast<size_t>(std::max(1, escort_count / 2)));

  for (int32_t i = 0; i < escort_count; ++i) {
    const auto& et = escorts[static_cast<size_t>(i)];
    const auto& sp = chosen[static_cast<size_t>(i + 1)];

    GarrisonSpawnSlot slot;
    slot.slot_index = i + 1;
    slot.faction_id = gang_id;
    slot.role = et.role;
    slot.rarity = et.rarity;
    slot.weapons_tier = et.tech_tier;
    slot.cyberware_tier = et.tech_tier;
    slot.record_id = FormatUnitRecordId(faction_key, et.role, et.bracket);
    slot.power_level = rng.NextRange(spec.escort_pl_min, spec.escort_pl_max);
    slot.spawn_pos = sp.pos;
    slot.spot_ref = sp.spot_ref;
    slot.is_boss = false;

    const bool can_patrol =
        (next_patrol_idx < max_patrollers) &&
        (et.role == GarrisonRole::GuardRanged || et.role == GarrisonRole::GuardMelee ||
         et.role == GarrisonRole::Elite);
    if (can_patrol) {
      const auto* pat = valid_patrols[next_patrol_idx++];
      slot.assignment = AssignmentKind::Patrol;
      slot.patrol_route_id = pat->node_ref;
      slot.patrol_points = pat->points;
      slot.patrol_pingpong = (pat->points.size() == 2U);
      slot.spot_ref.clear();
    } else {
      slot.assignment = AssignmentKind::Post;
    }
    plan.slots.push_back(std::move(slot));
  }

  return plan;
}

}  // namespace neon::sim
