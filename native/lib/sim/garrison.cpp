#include "garrison.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace neon::sim {

namespace {

// Deterministic SplitMix64 PRNG (zero global state, identical across Linux & MSVC).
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

struct SizeBounds {
  int32_t min_total;
  int32_t max_total;
  int32_t min_net;
  int32_t max_net;
  int32_t min_spec;
  int32_t max_spec;
  int32_t min_guards;
  int32_t max_guards;
  double base_patrol_ratio;
  int32_t econ_civ_min;
  int32_t econ_civ_max;
};

SizeBounds BoundsForSize(NodeSize size) {
  // Exact fixed headcount table (docs/design/venue-garrison-pass-decisions.md §1 D1):
  // Fixed headcounts: Small=8, Medium=16, Large=24, VeryLarge=32.
  // Ranges are constraint bounds; ComputeGarrisonBudget always solves the exact total.
  switch (size) {
    case NodeSize::Small:
      return SizeBounds{8, 8, 1, 1, 1, 2, 4, 5, 0.25, 4, 8};
    case NodeSize::Medium:
      return SizeBounds{16, 16, 1, 2, 3, 4, 8, 10, 0.30, 10, 18};
    case NodeSize::Large:
      return SizeBounds{24, 24, 2, 3, 5, 6, 13, 15, 0.35, 20, 35};
    case NodeSize::VeryLarge:
      return SizeBounds{32, 32, 3, 4, 7, 9, 16, 19, 0.40, 30, 40};
  }
  return SizeBounds{8, 8, 1, 1, 1, 2, 4, 5, 0.25, 4, 8};
}

BossArchetype PickBossArchetype(NodeType type, SplitMix64& rng) {
  // Type-aligned default with deterministic variety.
  const int32_t roll = rng.NextRange(0, 99);
  switch (type) {
    case NodeType::Espionage:
      return roll < 65 ? BossArchetype::Netrunner : BossArchetype::Vanguard;
    case NodeType::Military:
      return roll < 55 ? BossArchetype::Enforcer : BossArchetype::Vanguard;
    case NodeType::Tech:
      if (roll < 45) return BossArchetype::Netrunner;
      return roll < 75 ? BossArchetype::Enforcer : BossArchetype::Vanguard;
    case NodeType::Economy:
      if (roll < 50) return BossArchetype::Vanguard;
      return roll < 80 ? BossArchetype::Enforcer : BossArchetype::Netrunner;
  }
  return BossArchetype::Vanguard;
}

}  // namespace

GearBracket ComputeGearBracket(int32_t fielded_tier) {
  const int32_t tier = std::clamp(fielded_tier, kMinFactionFieldedTier, kMaxFactionFieldedTier);
  if (tier <= 2) {
    return GearBracket::Low;
  }
  if (tier == 3) {
    return GearBracket::Mid;
  }
  return GearBracket::High;
}

int32_t ComputeFactionTierBasePower(int32_t fielded_tier) {
  const int32_t tier = std::clamp(fielded_tier, kMinFactionFieldedTier, kMaxFactionFieldedTier);
  switch (tier) {
    case 1: return 14;
    case 2: return 22;
    case 3: return 32;
    case 4: return 44;
    case 5: return 54;
    default: return 14;
  }
}

int32_t ComputeRarityPowerOffset(UnitRarity rarity) {
  switch (rarity) {
    case UnitRarity::Normal: return 0;
    case UnitRarity::Specialist: return 3;
    case UnitRarity::Elite: return 6;
    case UnitRarity::Boss: return 10;
  }
  return 0;
}

int32_t ComputeSizePowerOffset(NodeSize size) {
  switch (size) {
    case NodeSize::Small: return 0;
    case NodeSize::Medium: return 2;
    case NodeSize::Large: return 5;
    case NodeSize::VeryLarge: return 8;
  }
  return 0;
}

int32_t ComputePowerLevel(
    int32_t weapons_tier,
    int32_t cyberware_tier,
    UnitRarity rarity,
    NodeSize size) {
  const int32_t tech_base =
      (ComputeFactionTierBasePower(weapons_tier) + ComputeFactionTierBasePower(cyberware_tier)) / 2;
  const int32_t raw = tech_base +
                      ComputeRarityPowerOffset(rarity) +
                      ComputeSizePowerOffset(size);
  return std::clamp(raw, kMinPowerLevel, kMaxPowerLevel);
}

int32_t ComputePowerLevel(int32_t uniform_tier, UnitRarity rarity, NodeSize size) {
  return ComputePowerLevel(uniform_tier, uniform_tier, rarity, size);
}

BossTierSpec ResolveBossTier(NodeSize size) {
  switch (size) {
    case NodeSize::Small:
      return BossTierSpec{UnitRarity::Elite, 1, 0, 0, 0, 1};
    case NodeSize::Medium:
      return BossTierSpec{UnitRarity::Boss, 1, 0, 0, 0, 1};
    case NodeSize::Large:
      return BossTierSpec{UnitRarity::Boss, 1, 0, 0, 2, 1};
    case NodeSize::VeryLarge:
      return BossTierSpec{UnitRarity::Boss, 1, 1, 1, 2, 3};
  }
  return BossTierSpec{UnitRarity::Elite, 1, 0, 0, 0, 1};
}

UnitRarity RoleDefaultRarity(GarrisonRole role) {
  switch (role) {
    case GarrisonRole::GuardRanged:
    case GarrisonRole::GuardMelee:
    case GarrisonRole::DroneRecon:
    case GarrisonRole::Android:
      return UnitRarity::Normal;
    case GarrisonRole::Heavy:
    case GarrisonRole::Sniper:
    case GarrisonRole::Netrunner:
    case GarrisonRole::DroneCombat:
      return UnitRarity::Specialist;
    case GarrisonRole::Elite:
    case GarrisonRole::DroneGunship:
    case GarrisonRole::Mech:
      return UnitRarity::Elite;
  }
  return UnitRarity::Normal;
}

int32_t ComputeNodeInfluence(NodeSize size, bool is_hq) {
  if (is_hq || size == NodeSize::VeryLarge) {
    return 5;
  }
  switch (size) {
    case NodeSize::Small: return 1;
    case NodeSize::Medium: return 2;
    case NodeSize::Large: return 3;
    case NodeSize::VeryLarge: return 5;
  }
  return 1;
}

const std::vector<PlayerVisualStyleDef>& ListPlayerVisualStyles() {
  static const std::vector<PlayerVisualStyleDef> kStyles = {
      {"Afterlife", "Afterlife Mercs", 53},
      {"Maelstrom", "Chrome Borgs", 1},
      {"TygerClaws", "Neon Street", 2},
      {"Valentinos", "Street Kings", 3},
      {"TheMox", "Neon Punk", 11},
      {"Aldecaldos", "Nomad Outriders", 9},
      {"Wraiths", "Raffen Raiders", 8},
      {"SixthStreet", "Tactical Militia", 4},
      {"Animals", "Heavy Muscle", 6},
      {"VoodooBoys", "Netrunner Cell", 5},
      {"Barghest", "Black-Ops PMC", 10},
      {"Militech", "Tactical Corpo-Sec", 21},
      {"Arasaka", "Zaibatsu Elite", 20},
      {"KangTao", "Smart-Tech Sec", 22},
      {"NCPD", "Law Enforcement", 50},
  };
  return kStyles;
}

bool IsValidVisualStyleKey(std::string_view key) {
  if (key.empty()) return false;
  for (const auto& s : ListPlayerVisualStyles()) {
    if (key == s.key) return true;
  }
  return false;
}

int32_t VisualStyleVehicleFactionId(std::string_view key) {
  for (const auto& s : ListPlayerVisualStyles()) {
    if (key == s.key) return s.vehicle_faction_id;
  }
  return 53;
}

std::string ResolveFactionTemplateKey(
    int32_t faction_id,
    OrgKind player_org_kind,
    std::string_view custom_visual_style) {
  if (faction_id >= kPlayerFactionIdBase) {
    if (IsValidVisualStyleKey(custom_visual_style)) {
      return std::string(custom_visual_style);
    }
    return player_org_kind == OrgKind::Corporation ? "Militech" : "Afterlife";
  }
  switch (faction_id) {
    case 1:  return "Maelstrom";
    case 2:  return "TygerClaws";
    case 3:  return "Valentinos";
    case 4:  return "SixthStreet";
    case 5:  return "VoodooBoys";
    case 6:  return "Animals";
    case 7:  return "Scavengers";
    case 8:  return "Wraiths";
    case 9:  return "Aldecaldos";
    case 10: return "Barghest";
    case 11: return "TheMox";
    case 20: return "Arasaka";
    case 21: return "Militech";
    case 22: return "KangTao";
    case 23: return "Biotechnica";
    case 43: return "Petrochem";
    case 50: return "NCPD";
    case 53: return "Afterlife";
    default: return "Scavengers";
  }
}

const char* GarrisonRoleName(GarrisonRole role) {
  switch (role) {
    case GarrisonRole::GuardRanged:  return "GuardRanged";
    case GarrisonRole::GuardMelee:   return "GuardMelee";
    case GarrisonRole::Heavy:        return "Heavy";
    case GarrisonRole::Sniper:       return "Sniper";
    case GarrisonRole::Netrunner:    return "Netrunner";
    case GarrisonRole::Elite:        return "Elite";
    case GarrisonRole::DroneRecon:   return "DroneRecon";
    case GarrisonRole::DroneCombat:  return "DroneCombat";
    case GarrisonRole::DroneGunship: return "DroneGunship";
    case GarrisonRole::Mech:         return "Mech";
    case GarrisonRole::Android:      return "Android";
  }
  return "GuardRanged";
}

const char* GearBracketName(GearBracket bracket) {
  switch (bracket) {
    case GearBracket::Low:  return "Low";
    case GearBracket::Mid:  return "Mid";
    case GearBracket::High: return "High";
  }
  return "Low";
}

const char* BossArchetypeName(BossArchetype archetype) {
  switch (archetype) {
    case BossArchetype::Enforcer:  return "Enforcer";
    case BossArchetype::Netrunner: return "Netrunner";
    case BossArchetype::Vanguard:  return "Vanguard";
  }
  return "Vanguard";
}

std::string FormatUnitRecordId(
    const std::string& faction_template_key,
    GarrisonRole role,
    GearBracket bracket) {
  switch (role) {
    case GarrisonRole::DroneRecon:
      return "Character.NA_" + faction_template_key + "_DroneRecon";
    case GarrisonRole::DroneCombat:
      return "Character.NA_" + faction_template_key + "_DroneCombat";
    case GarrisonRole::DroneGunship:
      return "Character.NA_" + faction_template_key + "_DroneGunship";
    case GarrisonRole::Mech:
      return bracket == GearBracket::High
                 ? ("Character.NA_" + faction_template_key + "_MechElite")
                 : ("Character.NA_" + faction_template_key + "_Mech");
    case GarrisonRole::Android:
      return "Character.NA_" + faction_template_key + "_Android";
    default:
      return "Character.NA_" + faction_template_key + "_" +
             GarrisonRoleName(role) + "_" + GearBracketName(bracket);
  }
}

std::string FormatBossRecordId(
    const std::string& faction_template_key,
    BossArchetype archetype,
    UnitRarity boss_rarity) {
  const char* tier_suffix = (boss_rarity == UnitRarity::Boss) ? "Boss" : "Elite";
  return "Character.NA_Boss_" + faction_template_key + "_" +
         BossArchetypeName(archetype) + "_" + tier_suffix;
}

GarrisonBudget ComputeGarrisonBudget(
    NodeSize size,
    NodeType type,
    uint64_t node_seed,
    float strength_ratio) {
  GarrisonBudget b;
  b.size = size;
  b.type = type;

  const BossTierSpec boss_spec = ResolveBossTier(size);
  b.zone_count = boss_spec.zone_count;

  const SizeBounds sb = BoundsForSize(size);
  SplitMix64 rng(node_seed ^
                 (static_cast<uint64_t>(size) << 40U) ^
                 (static_cast<uint64_t>(type) << 32U));

  if (type == NodeType::Economy) {
    b.civilian_crowd_target = rng.NextRange(sb.econ_civ_min, sb.econ_civ_max);
  }

  const float clamped_strength = std::clamp(strength_ratio, 0.0F, 1.0F);
  if (clamped_strength <= 0.0F) {
    return b;
  }

  // 1. Pick full-strength target headcount inside [min_total, max_total] with node-type bias.
  const int32_t span = sb.max_total - sb.min_total;
  int32_t total_lo = sb.min_total;
  int32_t total_hi = sb.max_total;
  switch (type) {
    case NodeType::Military:
      // Top of range (+25-30% within cap).
      total_lo = sb.min_total + (span * 3) / 4;
      total_hi = sb.max_total;
      break;
    case NodeType::Tech:
      total_lo = sb.min_total + span / 4;
      total_hi = sb.max_total - span / 5;
      break;
    case NodeType::Espionage:
      total_lo = sb.min_total + span / 6;
      total_hi = sb.max_total - span / 3;
      break;
    case NodeType::Economy:
      total_lo = sb.min_total;
      total_hi = sb.max_total - span / 3;
      break;
  }
  total_lo = std::clamp(total_lo, sb.min_total, sb.max_total);
  total_hi = std::clamp(total_hi, total_lo, sb.max_total);
  int32_t total = rng.NextRange(total_lo, total_hi);

  // 2. Bosses & sub-lieutenants.
  b.primary_bosses = boss_spec.primary_boss_count;
  if (boss_spec.max_sub_lt_count > boss_spec.min_sub_lt_count) {
    b.sub_lieutenants = (type == NodeType::Military)
                            ? boss_spec.max_sub_lt_count
                            : rng.NextRange(boss_spec.min_sub_lt_count, boss_spec.max_sub_lt_count);
  } else {
    b.sub_lieutenants = boss_spec.min_sub_lt_count;
  }
  int32_t total_bosses = b.primary_bosses + b.sub_lieutenants;

  // 3. Netrunners (hard rule: always >= 1 on any occupied node).
  int32_t netrunners = sb.min_net;
  if (sb.max_net > sb.min_net) {
    if (type == NodeType::Espionage) {
      netrunners = sb.max_net;
    } else if (type == NodeType::Tech) {
      netrunners = (rng.NextRange(0, 99) < 75) ? sb.max_net : sb.min_net;
    } else {
      netrunners = rng.NextRange(sb.min_net, sb.max_net);
    }
  }

  // Ensure remaining slots fit [min_spec + min_guards, max_spec + max_guards].
  const int32_t min_non_boss_non_net = sb.min_spec + sb.min_guards;
  const int32_t max_non_boss_non_net = sb.max_spec + sb.max_guards;
  int32_t rem = total - total_bosses - netrunners;
  if (rem < min_non_boss_non_net) {
    // Trim sub-Lts or netrunners within allowed bounds before raising total.
    while (rem < min_non_boss_non_net && b.sub_lieutenants > boss_spec.min_sub_lt_count) {
      --b.sub_lieutenants;
      --total_bosses;
      ++rem;
    }
    while (rem < min_non_boss_non_net && netrunners > sb.min_net) {
      --netrunners;
      ++rem;
    }
    if (rem < min_non_boss_non_net) {
      total += (min_non_boss_non_net - rem);
      rem = min_non_boss_non_net;
    }
  } else if (rem > max_non_boss_non_net) {
    while (rem > max_non_boss_non_net && netrunners < sb.max_net) {
      ++netrunners;
      --rem;
    }
    if (rem > max_non_boss_non_net) {
      total -= (rem - max_non_boss_non_net);
      rem = max_non_boss_non_net;
    }
  }

  // 4. Specialists & Elites vs Rank-and-File Guards (strictly inside §1 table bounds).
  const int32_t spec_lo = std::max(sb.min_spec, rem - sb.max_guards);
  const int32_t spec_hi = std::min(sb.max_spec, rem - sb.min_guards);
  int32_t spec_total = spec_lo;
  if (spec_hi > spec_lo) {
    switch (type) {
      case NodeType::Military:
        spec_total = (spec_hi - spec_lo >= 2)
                         ? rng.NextRange(spec_hi - 1, spec_hi)
                         : spec_hi;
        break;
      case NodeType::Espionage:
        spec_total = rng.NextRange(spec_lo, std::min(spec_hi, spec_lo + (spec_hi - spec_lo) / 2));
        break;
      case NodeType::Tech:
        spec_total = rng.NextRange(spec_lo + (spec_hi - spec_lo) / 2, spec_hi);
        break;
      case NodeType::Economy:
        spec_total = rng.NextRange(spec_lo, spec_hi);
        break;
    }
  }
  int32_t guards_total = rem - spec_total;

  // Apply weakened garrison scaling if strength_ratio < 1.0 (preserving boss + >= 1 netrunner).
  if (clamped_strength < 0.999F) {
    const int32_t target_total = std::max(
        2, static_cast<int32_t>(std::lround(static_cast<double>(total) * clamped_strength)));
    int32_t drop = total - target_total;
    if (drop > 0) {
      const int32_t drop_g = std::min(guards_total, (drop * 2 + 2) / 3);
      guards_total -= drop_g;
      drop -= drop_g;

      const int32_t drop_s = std::min(spec_total, drop);
      spec_total -= drop_s;
      drop -= drop_s;

      const int32_t drop_sub = std::min(b.sub_lieutenants, drop);
      b.sub_lieutenants -= drop_sub;
      total_bosses -= drop_sub;
      drop -= drop_sub;

      const int32_t drop_net = std::min(std::max(0, netrunners - 1), drop);
      netrunners -= drop_net;
      drop -= drop_net;

      if (drop > 0 && guards_total > 0) {
        const int32_t extra_g = std::min(guards_total, drop);
        guards_total -= extra_g;
        drop -= extra_g;
      }
      total = total_bosses + netrunners + spec_total + guards_total;
    }
  }

  // 5. Split Specialists & Elites into (Elites [incl. boss guards], Heavies, Snipers).
  b.boss_guard_elites = std::min(boss_spec.boss_guard_elites, spec_total);
  b.elites = b.boss_guard_elites;
  int32_t spec_rem = spec_total - b.elites;

  // Economy nodes place an Elite near the VIP/boss office when budget allows.
  if (type == NodeType::Economy && b.elites == 0 && spec_rem > 0) {
    ++b.elites;
    --spec_rem;
  }

  while (spec_rem > 0) {
    const int32_t roll = rng.NextRange(0, 99);
    switch (type) {
      case NodeType::Military:
        if (roll < 40) {
          ++b.heavies;
        } else if (roll < 72) {
          ++b.snipers;
        } else {
          ++b.elites;
        }
        break;
      case NodeType::Espionage:
        // Minimal heavies on espionage nodes.
        if (roll < 55) {
          ++b.snipers;
        } else {
          ++b.elites;
        }
        break;
      case NodeType::Tech:
        if (roll < 45) {
          ++b.snipers;
        } else if (roll < 75) {
          ++b.elites;
        } else {
          ++b.heavies;
        }
        break;
      case NodeType::Economy:
        if (roll < 45) {
          ++b.elites;
        } else if (roll < 80) {
          ++b.heavies;
        } else {
          ++b.snipers;
        }
        break;
    }
    --spec_rem;
  }

  // 6. Split rank-and-file guards into ranged vs melee (economy clubs lean more melee/bouncers).
  double melee_share = 0.25;
  if (type == NodeType::Economy) {
    melee_share = 0.35;
  } else if (type == NodeType::Military || type == NodeType::Espionage) {
    melee_share = 0.20;
  }
  b.guard_melee = static_cast<int32_t>(std::lround(static_cast<double>(guards_total) * melee_share));
  b.guard_melee = std::clamp(b.guard_melee, 0, guards_total);
  b.guard_ranged = guards_total - b.guard_melee;

  // 7. Split non-boss units into Posts vs Patrols.
  b.netrunners = netrunners;
  b.total_security = total_bosses + b.netrunners + b.SpecialistsAndElites() + b.RankAndFileGuards();
  b.netrunner_intel_bonus = b.netrunners;

  const int32_t non_boss = b.total_security - total_bosses;
  double patrol_ratio = sb.base_patrol_ratio;
  if (type == NodeType::Military) {
    patrol_ratio = std::min(0.60, patrol_ratio + 0.08);
  }
  const int32_t min_posts = b.boss_guard_elites;
  const int32_t max_patrols = std::max(0, non_boss - min_posts);
  b.patrol_units = std::clamp(
      static_cast<int32_t>(std::lround(static_cast<double>(non_boss) * patrol_ratio)),
      0,
      max_patrols);
  b.post_units = non_boss - b.patrol_units;
  return b;
}

GarrisonRoster BuildGarrisonRoster(const GarrisonSpec& spec) {
  GarrisonRoster out;
  const int32_t w_tier = std::clamp(spec.weapons_tier, kMinFactionFieldedTier, kMaxFactionFieldedTier);
  const int32_t c_tier = std::clamp(spec.cyberware_tier, kMinFactionFieldedTier, kMaxFactionFieldedTier);
  out.faction_template_key = ResolveFactionTemplateKey(
      spec.faction_id, spec.player_org_kind, spec.faction_visual_style);
  out.gear_bracket = ComputeGearBracket(w_tier);
  out.influence = ComputeNodeInfluence(spec.size, spec.is_hq);

  const BossTierSpec boss_tier = ResolveBossTier(spec.size);
  out.primary_boss_rarity = boss_tier.primary_boss_rarity;

  SplitMix64 rng(spec.node_seed ^ 0xD6E8FEB86659FD93ULL);
  out.boss_archetype = PickBossArchetype(spec.type, rng);
  out.budget = ComputeGarrisonBudget(spec.size, spec.type, spec.node_seed, spec.strength_ratio);

  const auto& b = out.budget;
  if (b.total_security <= 0) {
    return out;
  }

  out.units.reserve(static_cast<size_t>(b.total_security));
  int32_t next_slot = 0;

  // 1. Primary boss (HQ Leader / Lieutenant Boss).
  if (b.primary_bosses > 0) {
    GarrisonUnitSpec boss;
    boss.slot_index = next_slot++;
    boss.record_id = !spec.lore_boss_record_id.empty()
                         ? spec.lore_boss_record_id
                         : FormatBossRecordId(
                               out.faction_template_key,
                               out.boss_archetype,
                               out.primary_boss_rarity);
    boss.role = (out.boss_archetype == BossArchetype::Netrunner)
                    ? GarrisonRole::Netrunner
                    : (out.boss_archetype == BossArchetype::Enforcer
                           ? GarrisonRole::Heavy
                           : GarrisonRole::Elite);
    boss.rarity = out.primary_boss_rarity;
    boss.weapons_tier = w_tier;
    boss.cyberware_tier = c_tier;
    boss.power_level = ComputePowerLevel(w_tier, c_tier, boss.rarity, spec.size);
    boss.assignment = AssignmentKind::BossSeat;
    boss.zone_index = 0;
    boss.is_boss = true;
    out.units.push_back(std::move(boss));
  }

  // 2. Sub-lieutenants (very_large multi-zone HQs).
  for (int32_t i = 0; i < b.sub_lieutenants; ++i) {
    const BossArchetype sub_arch = static_cast<BossArchetype>((static_cast<int32_t>(out.boss_archetype) + i + 1) % 3);
    GarrisonUnitSpec sub;
    sub.slot_index = next_slot++;
    sub.record_id = FormatBossRecordId(out.faction_template_key, sub_arch, UnitRarity::Elite);
    sub.role = GarrisonRole::Elite;
    sub.rarity = UnitRarity::Elite;
    sub.weapons_tier = w_tier;
    sub.cyberware_tier = c_tier;
    sub.power_level = ComputePowerLevel(w_tier, c_tier, UnitRarity::Elite, spec.size);
    sub.assignment = AssignmentKind::BossSeat;
    sub.zone_index = (i + 1) % std::max(1, b.zone_count);
    sub.is_boss = true;
    sub.is_sub_lt = true;
    out.units.push_back(std::move(sub));
  }

  // 3. Emit non-boss units: boss-guard Elites first (pinned to boss zone Post), then rest.
  int32_t posts_left = b.post_units;
  int32_t patrols_left = b.patrol_units;
  int32_t zone_cursor = 0;

  auto next_zone = [&]() -> int32_t {
    const int32_t z = zone_cursor % std::max(1, b.zone_count);
    ++zone_cursor;
    return z;
  };

  auto push_unit = [&](GarrisonRole role, bool boss_guard, bool prefer_post) {
    GarrisonUnitSpec u;
    u.slot_index = next_slot++;
    u.record_id = FormatUnitRecordId(out.faction_template_key, role, out.gear_bracket);
    u.role = role;
    u.rarity = RoleDefaultRarity(role);
    u.weapons_tier = w_tier;
    u.cyberware_tier = c_tier;
    u.power_level = ComputePowerLevel(w_tier, c_tier, u.rarity, spec.size);
    u.is_boss_guard = boss_guard;
    u.zone_index = boss_guard ? 0 : next_zone();

    if (boss_guard || (prefer_post && posts_left > 0) || patrols_left <= 0) {
      u.assignment = AssignmentKind::Post;
      if (posts_left > 0) {
        --posts_left;
      }
    } else {
      u.assignment = AssignmentKind::Patrol;
      --patrols_left;
    }
    out.units.push_back(std::move(u));
  };

  for (int32_t i = 0; i < b.boss_guard_elites; ++i) {
    push_unit(GarrisonRole::Elite, true, true);
  }
  for (int32_t i = 0; i < b.netrunners; ++i) {
    // Netrunners prefer overwatch/security-room posts.
    push_unit(GarrisonRole::Netrunner, false, true);
  }
  for (int32_t i = 0; i < b.snipers; ++i) {
    push_unit(GarrisonRole::Sniper, false, true);
  }
  for (int32_t i = b.boss_guard_elites; i < b.elites; ++i) {
    push_unit(GarrisonRole::Elite, false, (i % 2) == 0);
  }
  for (int32_t i = 0; i < b.heavies; ++i) {
    push_unit(GarrisonRole::Heavy, false, (i % 2) == 0);
  }
  for (int32_t i = 0; i < b.guard_ranged; ++i) {
    // Interleave posts and patrols evenly across rank-and-file guards.
    const bool prefer_post = (posts_left >= patrols_left);
    push_unit(GarrisonRole::GuardRanged, false, prefer_post);
  }
  for (int32_t i = 0; i < b.guard_melee; ++i) {
    const bool prefer_post = (posts_left >= patrols_left);
    push_unit(GarrisonRole::GuardMelee, false, prefer_post);
  }

  // 4. C6 Robotics Tech Tree substitution (preserves total headcount budget):
  //    T1: none
  //    T2: non-combat recon drone (Bombus)
  //    T3: combat drones (Wyvern / Griffin)
  //    T4: standard Minotaur mech + combat drones
  //    T5: Elite/Prototype Mech + Heavy Octant Gunship + Autonomous Combat Androids
  // C6 special-tech tracks raise this effective tier (GarrisonSystem.reds maps
  // unlocked robotic/exoskeleton/drone capability tags to a robotics floor).
  const int32_t r_tier =
      std::clamp(spec.robotics_tier, kMinFactionFieldedTier, kMaxFactionFieldedTier);
  if (r_tier >= 2) {
    auto convert_role = [&](GarrisonRole from_a,
                            GarrisonRole from_b,
                            GarrisonRole to_role,
                            UnitRarity rarity,
                            GearBracket robot_bracket,
                            int32_t max_count,
                            bool allow_patrol) -> int32_t {
      int32_t converted = 0;
      for (auto& u : out.units) {
        if (converted >= max_count) break;
        if (u.is_boss || u.is_boss_guard) continue;
        if (u.role != from_a && u.role != from_b) continue;
        if (!allow_patrol && u.assignment == AssignmentKind::Patrol) continue;
        u.role = to_role;
        u.rarity = rarity;
        u.record_id = FormatUnitRecordId(out.faction_template_key, to_role, robot_bracket);
        u.power_level = ComputePowerLevel(
            std::max(w_tier, r_tier), std::max(c_tier, r_tier), rarity, spec.size);
        ++converted;
      }
      return converted;
    };

    // Exoskeleton-capable factions field their mechs on every venue larger than
    // a street corner; a small den has no space for a Minotaur chassis.
    const bool allow_mech = spec.size != NodeSize::Small;

    if (r_tier >= 4 && allow_mech) {
      const GearBracket mech_bracket = (r_tier >= 5) ? GearBracket::High : GearBracket::Mid;
      const UnitRarity mech_rarity = (r_tier >= 5) ? UnitRarity::Elite : UnitRarity::Specialist;
      const int32_t mech_count = (spec.size == NodeSize::VeryLarge) ? 2 : 1;
      int32_t placed = convert_role(
          GarrisonRole::Heavy, GarrisonRole::Elite, GarrisonRole::Mech,
          mech_rarity, mech_bracket, mech_count, false);
      if (placed < mech_count) {
        convert_role(
            GarrisonRole::GuardRanged, GarrisonRole::GuardMelee, GarrisonRole::Mech,
            mech_rarity, mech_bracket, mech_count - placed, false);
      }
    }

    if (r_tier >= 5) {
      // Heavy Octant Gunship + Autonomous Combat Androids (up to 40% of remaining guards).
      // Elite/heavy posts fall back to the robotic chassis when a small elite
      // node has no rank-and-file guards to convert, so an apex robotics
      // faction never fields an "empty" robotic roster.
      const int32_t gunship_count = (spec.size == NodeSize::Small) ? 1 : 2;
      int32_t gunships_placed = convert_role(
          GarrisonRole::GuardRanged, GarrisonRole::GuardMelee, GarrisonRole::DroneGunship,
          UnitRarity::Elite, GearBracket::High, gunship_count, true);
      if (gunships_placed < gunship_count) {
        convert_role(
            GarrisonRole::Heavy, GarrisonRole::Elite, GarrisonRole::DroneGunship,
            UnitRarity::Elite, GearBracket::High, gunship_count - gunships_placed, true);
      }
      int32_t remaining_guards = 0;
      for (const auto& u : out.units) {
        if (!u.is_boss && !u.is_boss_guard &&
            (u.role == GarrisonRole::GuardRanged || u.role == GarrisonRole::GuardMelee)) {
          ++remaining_guards;
        }
      }
      const int32_t android_count = std::max(1, (remaining_guards * 2) / 5);
      int32_t androids_placed = convert_role(
          GarrisonRole::GuardRanged, GarrisonRole::GuardMelee, GarrisonRole::Android,
          UnitRarity::Normal, GearBracket::High, android_count, true);
      if (androids_placed < android_count) {
        convert_role(
            GarrisonRole::Heavy, GarrisonRole::Elite, GarrisonRole::Android,
            UnitRarity::Normal, GearBracket::High, android_count - androids_placed, true);
      }
    } else if (r_tier >= 3) {
      const int32_t combat_drones = (spec.size == NodeSize::Small) ? 1 : 2;
      int32_t drones_placed = convert_role(
          GarrisonRole::GuardRanged, GarrisonRole::GuardMelee, GarrisonRole::DroneCombat,
          UnitRarity::Specialist, GearBracket::Mid, combat_drones, true);
      if (drones_placed < combat_drones) {
        convert_role(
            GarrisonRole::Heavy, GarrisonRole::Elite, GarrisonRole::DroneCombat,
            UnitRarity::Specialist, GearBracket::Mid, combat_drones - drones_placed, true);
      }
    } else if (r_tier == 2 && (spec.size != NodeSize::Small ||
                               spec.type == NodeType::Espionage ||
                               spec.type == NodeType::Tech)) {
      convert_role(
          GarrisonRole::GuardRanged, GarrisonRole::GuardMelee, GarrisonRole::DroneRecon,
          UnitRarity::Normal, GearBracket::Low, 1, true);
    }
  }

  return out;
}

NodeSize ParseNodeSize(std::string_view text) {
  if (text == "medium") return NodeSize::Medium;
  if (text == "large") return NodeSize::Large;
  if (text == "very_large") return NodeSize::VeryLarge;
  return NodeSize::Small;
}

NodeType ParseNodeType(std::string_view text) {
  if (text == "espionage") return NodeType::Espionage;
  if (text == "tech") return NodeType::Tech;
  if (text == "military") return NodeType::Military;
  return NodeType::Economy;
}

namespace {

double DistSq3(const GarrisonPoint& a, const GarrisonPoint& b) {
  const double dx = a.x - b.x;
  const double dy = a.y - b.y;
  const double dz = a.z - b.z;
  return dx * dx + dy * dy + dz * dz;
}

const char* FactionTitlePrefix(int32_t faction_id) {
  switch (faction_id) {
    case 1:  return "Maelstrom";
    case 2:  return "Tyger Claws";
    case 3:  return "Valentinos";
    case 4:  return "6th Street";
    case 5:  return "Voodoo Boys";
    case 6:  return "Animals";
    case 7:  return "Scavengers";
    case 8:  return "Wraiths";
    case 9:  return "Aldecaldos";
    case 10: return "Barghest";
    case 11: return "The Mox";
    case 20: return "Arasaka";
    case 21: return "Militech";
    case 22: return "Kang Tao";
    case 23: return "Biotechnica";
    case 43: return "Petrochem";
    case 50: return "NCPD";
    case 53: return "Afterlife";
    default: return "Syndicate";
  }
}

const char* BossRankLabel(int32_t faction_id, BossArchetype archetype, bool is_hq, bool is_sub_lt) {
  const bool is_corp =
      (faction_id >= 20 && faction_id <= 23) || faction_id == 43 || faction_id == 50;
  if (is_hq && !is_sub_lt) {
    return is_corp ? "Site Director" : "Boss";
  }
  if (is_sub_lt) {
    return is_corp ? "Security Captain" : "Underboss";
  }
  switch (archetype) {
    case BossArchetype::Netrunner:
      return is_corp ? "NetSec Chief" : "Netrunner Lt.";
    case BossArchetype::Enforcer:
      return is_corp ? "Tactical Cmdr." : "Enforcer Lt.";
    case BossArchetype::Vanguard:
      return is_corp ? "Operations Lt." : "Lieutenant";
  }
  return "Lieutenant";
}

}  // namespace

std::string GenerateBossDisplayName(
    int32_t faction_id,
    BossArchetype archetype,
    bool is_hq,
    bool is_sub_lt,
    uint64_t seed) {
  static constexpr std::array<const char*, 24> kFirstNames = {
      "Kenji", "Mateo", "Marek", "Darius", "Rina", "Sora",
      "Viktor", "Elena", "Kaito", "Rosa", "Tomasz", "Hana",
      "Devon", "Nadia", "Carlos", "Yuki", "Borys", "Lina",
      "Jax", "Tessa", "Raul", "Aiko", "Oleg", "Mira",
  };
  static constexpr std::array<const char*, 24> kHandles = {
      "Chrome", "Wire", "Razor", "Static", "Ash", "Viper",
      "Kuro", "Sledge", "Cipher", "Volt", "Grit", "Pulse",
      "Shard", "Flint", "Hex", "Fang", "Nerve", "Spark",
      "Brick", "Proxy", "Rivet", "Jinx", "Coil", "Blitz",
  };
  static constexpr std::array<const char*, 24> kSurnames = {
      "Tanaka", "Vega", "Kowal", "Mercer", "Sato", "Morales",
      "Volkov", "Chen", "Kurosawa", "Delgado", "Nowak", "Reyes",
      "Cross", "Petrov", "Nakamura", "Ortega", "Sokolov", "Lin",
      "Vance", "Silva", "Ito", "Bauer", "Mendez", "Hwang",
  };

  SplitMix64 rng(seed ^ (static_cast<uint64_t>(faction_id) * 0x517CC1B727220A95ULL));
  const char* first = kFirstNames[rng.Next() % kFirstNames.size()];
  const char* handle = kHandles[rng.Next() % kHandles.size()];
  const char* last = kSurnames[rng.Next() % kSurnames.size()];
  const char* fac = FactionTitlePrefix(faction_id);
  const char* rank = BossRankLabel(faction_id, archetype, is_hq, is_sub_lt);
  return std::string(first) + " \"" + handle + "\" " + last + " (" + fac + " " + rank + ")";
}

std::vector<GarrisonSpawnSlot> PlanGarrisonPlacement(
    const GarrisonRoster& roster,
    const GarrisonNodeAnchors& anchors,
    int32_t faction_id,
    uint64_t boss_generation,
    const std::string& lore_boss_name_override) {
  std::vector<GarrisonSpawnSlot> slots;
  slots.reserve(roster.units.size());
  if (roster.units.empty()) {
    return slots;
  }

  // C5 + L18/C11: Deduplicate guard posts while preserving confidence tier
  // (0=vanilla, 1=derived, 2=generated), on/off duty, and workspot spot_ref.
  constexpr double kMinSpacingSq = 1.2 * 1.2;
  struct CleanPost {
    GarrisonPoint pos;
    uint8_t confidence_rank = 0;
    bool is_off_duty = false;
    std::string spot_ref;
  };
  struct ClaimedPost {
    GarrisonPoint pos;
    std::string spot_ref;
    bool is_off_duty = false;
  };
  std::vector<CleanPost> clean_posts;
  clean_posts.reserve(anchors.guard_posts.size());
  for (size_t i = 0; i < anchors.guard_posts.size(); ++i) {
    const auto& p = anchors.guard_posts[i];
    const uint8_t conf =
        (i < anchors.guard_post_confidence.size()) ? anchors.guard_post_confidence[i] : 0U;
    const bool off_duty =
        (i < anchors.guard_post_off_duty.size()) && (anchors.guard_post_off_duty[i] != 0U);
    const std::string sref =
        (i < anchors.guard_post_spot_refs.size()) ? anchors.guard_post_spot_refs[i] : std::string{};
    if (DistSq3(p, anchors.boss_seat) < kMinSpacingSq) {
      continue;
    }
    bool dup = false;
    for (const auto& kept : clean_posts) {
      if (DistSq3(p, kept.pos) < kMinSpacingSq) {
        dup = true;
        break;
      }
    }
    if (!dup) {
      clean_posts.push_back(CleanPost{p, conf, off_duty, sref});
    }
  }

  // Order posts strictly by (confidence_rank ASC, distance to boss_seat ASC) so
  // vanilla and derived posts are always filled before deficit-fill generated posts (C5).
  std::vector<size_t> post_order(clean_posts.size());
  std::iota(post_order.begin(), post_order.end(), 0);
  std::stable_sort(post_order.begin(), post_order.end(), [&](size_t a, size_t b) {
    if (clean_posts[a].confidence_rank != clean_posts[b].confidence_rank) {
      return clean_posts[a].confidence_rank < clean_posts[b].confidence_rank;
    }
    return DistSq3(clean_posts[a].pos, anchors.boss_seat) <
           DistSq3(clean_posts[b].pos, anchors.boss_seat);
  });

  // C7: Prepare patrol routes BEFORE claiming static posts so static guards never
  // claim any active patrol waypoint. Prune legs shorter than 2.5 m so short splines
  // never churn inside the runtime reach radius (1.35 m).
  auto prune_short_legs = [](const std::vector<GarrisonPoint>& pts) -> std::vector<GarrisonPoint> {
    if (pts.size() < 2U) {
      return {};
    }
    constexpr double kMinLegSq = 2.5 * 2.5;
    std::vector<GarrisonPoint> out;
    out.reserve(pts.size());
    out.push_back(pts.front());
    for (size_t i = 1; i + 1 < pts.size(); ++i) {
      if (DistSq3(pts[i], out.back()) >= kMinLegSq) {
        out.push_back(pts[i]);
      }
    }
    if (DistSq3(pts.back(), out.back()) >= kMinLegSq) {
      out.push_back(pts.back());
    }
    return out.size() >= 2U ? out : std::vector<GarrisonPoint>{};
  };

  std::vector<GarrisonPatrolRoute> routes;
  if (!anchors.patrol_routes.empty()) {
    for (const auto& pr : anchors.patrol_routes) {
      auto cleaned = prune_short_legs(pr.points);
      if (cleaned.size() >= 2U) {
        GarrisonPatrolRoute copy = pr;
        copy.points = std::move(cleaned);
        routes.push_back(std::move(copy));
      }
    }
    std::stable_sort(routes.begin(), routes.end(), [](const auto& a, const auto& b) {
      return a.confidence_rank < b.confidence_rank;
    });
  } else {
    for (size_t i = 0; i < anchors.patrol_splines.size(); ++i) {
      auto cleaned = prune_short_legs(anchors.patrol_splines[i]);
      if (cleaned.size() >= 2U) {
        GarrisonPatrolRoute pr;
        pr.route_id = anchors.code + ":r" + std::to_string(i + 1U);
        pr.points = std::move(cleaned);
        routes.push_back(std::move(pr));
      }
    }
  }
  // L9.3: the generated fallback chains posts of ONE floor only, 4-15 m
  // between points, at most 6 points. It must never span floors: nid_06's
  // ring at z=17.1 (10 m above its 7.2 m floor) mixed a ground post with
  // rooftop points, so a patroller spawned on the ground was relocated onto a
  // rooftop waypoint (a 0 m stack with the unit already there) and two units
  // dropped. With fewer than two posts on a floor the node patrols nothing and
  // its patrol budget takes static posts instead (D5.2).
  if (routes.empty()) {
    std::vector<size_t> any_posts;
    std::vector<size_t> on_duty_posts;
    for (size_t i = 0; i < clean_posts.size(); ++i) {
      any_posts.push_back(i);
      if (!clean_posts[i].is_off_duty) {
        on_duty_posts.push_back(i);
      }
    }
    const std::vector<size_t>& candidates =
        on_duty_posts.size() >= 2U ? on_duty_posts : any_posts;

    // Floors are 3 m bands (mirrors extract-node-anchors.py floor_groups).
    std::vector<std::vector<size_t>> floors;
    if (candidates.size() >= 2U) {
      std::vector<size_t> ordered = candidates;
      std::sort(ordered.begin(), ordered.end(), [&](size_t a, size_t b) {
        const GarrisonPoint& pa = clean_posts[a].pos;
        const GarrisonPoint& pb = clean_posts[b].pos;
        if (pa.z != pb.z) return pa.z < pb.z;
        if (pa.x != pb.x) return pa.x < pb.x;
        return pa.y < pb.y;
      });
      for (size_t idx : ordered) {
        const double z = clean_posts[idx].pos.z;
        if (!floors.empty() &&
            std::fabs(z - clean_posts[floors.back().front()].pos.z) <= 3.0) {
          floors.back().push_back(idx);
        } else {
          floors.push_back(std::vector<size_t>{idx});
        }
      }
    }

    // Try floors nearest the node's own floor first; use the first one that
    // yields a chain of at least two posts.
    std::vector<size_t> floor_order(floors.size());
    std::iota(floor_order.begin(), floor_order.end(), 0);
    std::stable_sort(floor_order.begin(), floor_order.end(), [&](size_t a, size_t b) {
      return std::fabs(clean_posts[floors[a].front()].pos.z - anchors.area_pos.z) <
             std::fabs(clean_posts[floors[b].front()].pos.z - anchors.area_pos.z);
    });
    std::vector<size_t> chain;
    for (size_t fi : floor_order) {
      const std::vector<size_t>& pool = floors[fi];
      if (pool.size() < 2U) {
        continue;
      }
      // Greedy nearest-neighbour chain from every start; keep the longest.
      std::vector<size_t> best;
      for (size_t start : pool) {
        std::vector<size_t> seq{start};
        std::vector<bool> used(pool.size(), false);
        for (size_t k = 0; k < pool.size(); ++k) {
          if (pool[k] == start) {
            used[k] = true;
          }
        }
        while (seq.size() < 6U) {
          const GarrisonPoint& last = clean_posts[seq.back()].pos;
          int32_t pick = -1;
          double pick_d = 0.0;
          for (size_t k = 0; k < pool.size(); ++k) {
            if (used[k]) {
              continue;
            }
            const double d = std::sqrt(DistSq3(last, clean_posts[pool[k]].pos));
            if (d < 4.0 || d > 15.0) {
              continue;
            }
            if (pick < 0 || d < pick_d) {
              pick = static_cast<int32_t>(k);
              pick_d = d;
            }
          }
          if (pick < 0) {
            break;
          }
          used[static_cast<size_t>(pick)] = true;
          seq.push_back(pool[static_cast<size_t>(pick)]);
        }
        if (seq.size() > best.size()) {
          best = std::move(seq);
        }
      }
      if (best.size() >= 2U) {
        chain = std::move(best);
        break;
      }
    }
    if (chain.size() >= 2U) {
      GarrisonPatrolRoute pr;
      pr.route_id = anchors.code + ":synth";
      pr.confidence_rank = 2;
      pr.kind = "interior";
      for (size_t idx : chain) {
        pr.points.push_back(clean_posts[idx].pos);
      }
      bool perimeter = !anchors.breach_points.empty();
      for (const auto& pt : pr.points) {
        bool near_breach = false;
        for (const auto& bp : anchors.breach_points) {
          if (DistSq3(pt, bp) <= 12.0 * 12.0) {
            near_breach = true;
            break;
          }
        }
        if (!near_breach) {
          perimeter = false;
          break;
        }
      }
      if (perimeter) {
        pr.kind = "perimeter";
      }
      pr.pingpong =
          std::sqrt(DistSq3(pr.points.back(), pr.points.front())) > 15.0;
      routes.push_back(std::move(pr));
    }
  }

  // D5.2: Cap patrol units on each route by route length (1 unit per ~15 m, clamped [1, 3])
  // and assign patrol units round-robin across routes with spare capacity. Surplus patrols
  // spill cleanly into static posts instead of crowding one short corridor.
  std::vector<int32_t> route_capacity(routes.size(), 1);
  for (size_t r = 0; r < routes.size(); ++r) {
    const auto& pts = routes[r].points;
    double len = 0.0;
    for (size_t i = 1; i < pts.size(); ++i) {
      len += std::sqrt(DistSq3(pts[i - 1], pts[i]));
    }
    if (!routes[r].pingpong && pts.size() >= 2U) {
      len += std::sqrt(DistSq3(pts.back(), pts.front()));  // closing segment for loops
    }
    const int32_t by_len =
        std::clamp(static_cast<int32_t>(std::floor(len / 15.0)), 1, 3);
    // Never assign more patrol units than there are distinct waypoints to stagger across.
    route_capacity[r] = std::min(by_len, static_cast<int32_t>(pts.size()));
  }

  struct PatrolAssignment {
    int32_t route_index = -1;  // -1 => spilled to a static post.
    int32_t ord_on_route = 0;
    int32_t count_on_route = 0;
    std::vector<GarrisonPoint> points;
  };
  std::vector<PatrolAssignment> patrol_plan(roster.units.size());
  std::vector<int32_t> units_on_route(routes.size(), 0);
  int32_t next_route_hint = 0;
  for (size_t ui = 0; ui < roster.units.size(); ++ui) {
    if (roster.units[ui].assignment != AssignmentKind::Patrol || routes.empty()) {
      continue;
    }
    int32_t chosen = -1;
    for (size_t k = 0; k < routes.size(); ++k) {
      const size_t r = (static_cast<size_t>(next_route_hint) + k) % routes.size();
      if (units_on_route[r] < route_capacity[r]) {
        chosen = static_cast<int32_t>(r);
        next_route_hint = static_cast<int32_t>((r + 1U) % routes.size());
        break;
      }
    }
    if (chosen < 0) {
      continue;  // All routes at capacity: leave route_index == -1 to spill into a post.
    }
    patrol_plan[ui].route_index = chosen;
    patrol_plan[ui].ord_on_route = units_on_route[static_cast<size_t>(chosen)]++;
  }

  for (size_t ui = 0; ui < roster.units.size(); ++ui) {
    auto& pa = patrol_plan[ui];
    if (pa.route_index < 0) {
      continue;
    }
    const auto& route = routes[static_cast<size_t>(pa.route_index)];
    pa.count_on_route = units_on_route[static_cast<size_t>(pa.route_index)];
    const size_t npts = route.points.size();
    pa.points.reserve(npts);
    if (route.pingpong) {
      // D5.1: stagger pingpong units by walk order. Unit 0 walks 0 -> N-1, unit 1 walks
      // N-1 -> 0 (reversed array), unit 2 starts at the midpoint. This keeps every
      // staggered unit's spawn_pos distinct with zero new ABI functions.
      if (pa.ord_on_route == 1) {
        for (auto it = route.points.rbegin(); it != route.points.rend(); ++it) {
          pa.points.push_back(*it);
        }
      } else if (pa.ord_on_route >= 2) {
        // S11: the midpoint unit's list must stay a path along the route. A
        // rotation wrapped N-1 -> 0 (a leg across the route) and on six points
        // sent it to the same first waypoint as unit 1 (0.0 m stack at
        // hustle_wat_lch_01). It walks mid -> one end -> the other end, heading
        // first for a neighbour that units 0 and 1 don't target (the runtime
        // starts every patrol on index 1: units 0 and 1 head for 1 and N-2).
        const size_t mid = npts / 2U;
        const bool up_free = mid + 1U != npts - 2U && mid + 1U != 1U;
        const bool down_free = mid >= 1U && mid - 1U != 1U && mid - 1U != npts - 2U;
        const bool go_up = up_free || !down_free;
        pa.points.push_back(route.points[mid]);
        if (go_up) {
          for (size_t i = mid + 1U; i < npts; ++i) pa.points.push_back(route.points[i]);
          for (size_t i = npts - 1U; i-- > 0U;) pa.points.push_back(route.points[i]);
        } else {
          for (size_t i = mid; i-- > 0U;) pa.points.push_back(route.points[i]);
          for (size_t i = 1U; i < npts; ++i) pa.points.push_back(route.points[i]);
        }
      } else {
        pa.points.assign(route.points.begin(), route.points.end());
      }
    } else {
      // Loop route: rotate so the unit starts `start_idx` waypoints in, evenly spread.
      const size_t cnt = static_cast<size_t>(std::max(1, pa.count_on_route));
      const size_t start_idx = (static_cast<size_t>(pa.ord_on_route) * npts) / cnt;
      for (size_t i = 0; i < npts; ++i) {
        pa.points.push_back(route.points[(start_idx + i) % npts]);
      }
    }
  }

  // Collect every waypoint belonging to an active patrol route (at least one patroller
  // assigned) so static guards and fallback ring slots NEVER occupy a patrol waypoint.
  std::vector<GarrisonPoint> active_route_points;
  for (size_t r = 0; r < routes.size(); ++r) {
    if (units_on_route[r] > 0) {
      for (const auto& wp : routes[r].points) {
        active_route_points.push_back(wp);
      }
    }
  }

  constexpr double kActiveRouteExclusionSq = 1.5 * 1.5;
  auto near_active_route_point = [&](const GarrisonPoint& p) -> bool {
    for (const auto& wp : active_route_points) {
      if (DistSq3(p, wp) < kActiveRouteExclusionSq) {
        return true;
      }
    }
    return false;
  };

  // Shared D5.4 spaced fallback ring used by BOTH claim_nearest_post and claim_spread_post
  // whenever authored off-route posts are exhausted, guaranteeing >= 2.2 m clearance from
  // every already-placed slot and every active patrol waypoint (never dropping blind onto area_pos).
  int32_t fallback_ordinal = 0;
  auto claim_spaced_fallback = [&](int32_t hint_ordinal) -> ClaimedPost {
    constexpr double kFallbackMinSpacingSq = 2.2 * 2.2;
    const int32_t ord = hint_ordinal + fallback_ordinal++;
    const GarrisonPoint base =
        clean_posts.empty()
            ? anchors.boss_seat
            : clean_posts[static_cast<size_t>(ord) % clean_posts.size()].pos;
    const double angle = static_cast<double>(ord) * 2.399963229728653;  // golden angle
    const double radius = 2.5 + 0.6 * static_cast<double>(ord % 5);
    GarrisonPoint cand{
        base.x + std::cos(angle) * radius,
        base.y + std::sin(angle) * radius,
        base.z,
    };
    for (int attempt = 0; attempt < 32; ++attempt) {
      bool collides = false;
      for (const auto& placed : slots) {
        if (DistSq3(cand, placed.spawn_pos) < kFallbackMinSpacingSq) {
          collides = true;
          break;
        }
      }
      if (!collides) {
        for (const auto& wp : active_route_points) {
          if (DistSq3(cand, wp) < kFallbackMinSpacingSq) {
            collides = true;
            break;
          }
        }
      }
      if (!collides) {
        break;
      }
      const double r = radius + 1.4 * static_cast<double>(attempt + 1);
      const double a = angle + static_cast<double>(attempt) * 0.7853981633974483;  // 45 deg
      cand = GarrisonPoint{
          base.x + std::cos(a) * r,
          base.y + std::sin(a) * r,
          base.z,
      };
    }
    return ClaimedPost{cand, {}, false};
  };

  std::vector<bool> post_used(clean_posts.size(), false);
  auto claim_nearest_post = [&](bool prefer_off_duty) -> ClaimedPost {
    // D5.3: Tier FIRST (0=vanilla -> 1=derived -> 2=generated), duty SECOND.
    // Hard-exclude active patrol waypoints; fall back to spaced ring if exhausted.
    for (uint8_t tier = 0; tier <= 2; ++tier) {
      for (int pass = 0; pass < 2; ++pass) {
        const bool want_off = (pass == 0) ? prefer_off_duty : !prefer_off_duty;
        // post_order is sorted by (confidence_rank ASC, distance to boss ASC).
        for (size_t idx : post_order) {
          if (post_used[idx] || clean_posts[idx].confidence_rank != tier ||
              clean_posts[idx].is_off_duty != want_off) {
            continue;
          }
          if (near_active_route_point(clean_posts[idx].pos)) {
            continue;
          }
          post_used[idx] = true;
          return ClaimedPost{
              clean_posts[idx].pos, clean_posts[idx].spot_ref, clean_posts[idx].is_off_duty};
        }
      }
    }
    return claim_spaced_fallback(0);
  };

  // Pick evenly across the highest-confidence unclaimed tier first (C5/D5.3):
  // tier is the OUTER loop and duty is the INNER loop, so ALL Tier 1 posts are consumed
  // before any Tier 2 post, and ALL Tier 2 posts before any Tier 3 generated post.
  std::vector<size_t> unclaimed_cache;
  auto claim_spread_post = [&](int32_t unit_ordinal, bool prefer_off_duty) -> ClaimedPost {
    for (uint8_t tier = 0; tier <= 2; ++tier) {
      for (int pass = 0; pass < 2; ++pass) {
        const bool want_off = (pass == 0) ? prefer_off_duty : !prefer_off_duty;
        unclaimed_cache.clear();
        for (size_t idx : post_order) {
          if (post_used[idx] || clean_posts[idx].confidence_rank != tier ||
              clean_posts[idx].is_off_duty != want_off) {
            continue;
          }
          if (near_active_route_point(clean_posts[idx].pos)) {
            continue;
          }
          unclaimed_cache.push_back(idx);
        }
        if (!unclaimed_cache.empty()) {
          const size_t pick =
              (static_cast<size_t>(unit_ordinal) * 7ULL + 3ULL) % unclaimed_cache.size();
          const size_t idx = unclaimed_cache[pick];
          post_used[idx] = true;
          return ClaimedPost{
              clean_posts[idx].pos, clean_posts[idx].spot_ref, clean_posts[idx].is_off_duty};
        }
      }
    }
    return claim_spaced_fallback(unit_ordinal);
  };

  // C11/L18: Decide how many non-patrol posts take off_duty workspots
  // (sit, lean, bar, smoke, drink, terminal) so venues feel lived-in rather than static.
  int32_t eligible_off_duty_units = 0;
  for (const auto& u : roster.units) {
    const bool is_off_duty_eligible =
        !u.is_boss && !u.is_boss_guard &&
        (u.role == GarrisonRole::GuardRanged || u.role == GarrisonRole::GuardMelee ||
         u.role == GarrisonRole::Elite || u.role == GarrisonRole::Netrunner ||
         u.role == GarrisonRole::Android);
    if (is_off_duty_eligible && (u.assignment != AssignmentKind::Patrol || routes.empty())) {
      ++eligible_off_duty_units;
    }
  }
  const int32_t off_duty_pct =
      (anchors.type == NodeType::Economy || anchors.is_meeting_spot)
          ? 55
          : ((anchors.type == NodeType::Tech || anchors.type == NodeType::Espionage) ? 40 : 25);
  int32_t off_duty_remaining =
      (eligible_off_duty_units * off_duty_pct + 50) / 100;
  if (eligible_off_duty_units >= 2 && off_duty_remaining < 1) {
    off_duty_remaining = 1;
  }

  int32_t post_ordinal = 0;
  int32_t sub_lt_ordinal = 0;
  const uint64_t node_seed = static_cast<uint64_t>(anchors.node_id) * 0x9E3779B97F4A7C15ULL;

  for (size_t ui = 0; ui < roster.units.size(); ++ui) {
    const auto& u = roster.units[ui];
    GarrisonSpawnSlot s;
    s.slot_index = u.slot_index;
    s.record_id = u.record_id;
    s.role = u.role;
    s.rarity = u.rarity;
    s.weapons_tier = u.weapons_tier;
    s.cyberware_tier = u.cyberware_tier;
    s.power_level = u.power_level;
    s.assignment = u.assignment;
    s.faction_id = faction_id;
    s.is_boss = u.is_boss;
    s.is_sub_lt = u.is_sub_lt;
    s.is_boss_guard = u.is_boss_guard;

    if (u.is_boss) {
      if (!u.is_sub_lt && !lore_boss_name_override.empty()) {
        s.boss_display_name = lore_boss_name_override;
      } else {
        const uint64_t bseed = node_seed ^ (boss_generation * 0xD1B54A32D192ED03ULL) ^
                               (static_cast<uint64_t>(sub_lt_ordinal) * 0x94D049BB133111EBULL);
        s.boss_display_name = GenerateBossDisplayName(
            faction_id, roster.boss_archetype, anchors.is_hq, u.is_sub_lt, bseed);
      }
      if (!u.is_sub_lt) {
        s.spawn_pos = anchors.boss_seat;
        s.spot_ref = anchors.boss_spot_ref;
      } else {
        // Sub-lieutenants take secondary inner/mid on-duty posts.
        const auto cp = claim_spread_post(sub_lt_ordinal + 2, false);
        s.spawn_pos = cp.pos;
        s.spot_ref = cp.spot_ref;
        s.is_off_duty = cp.is_off_duty;
        ++sub_lt_ordinal;
      }
    } else if (u.is_boss_guard) {
      const auto cp = !clean_posts.empty()
                          ? claim_nearest_post(false)
                          : claim_spread_post(post_ordinal++, false);
      s.spawn_pos = cp.pos;
      s.spot_ref = cp.spot_ref;
      s.is_off_duty = cp.is_off_duty;
    } else if (u.assignment == AssignmentKind::Patrol && !routes.empty() &&
               patrol_plan[ui].route_index >= 0) {
      const auto& pa = patrol_plan[ui];
      const auto& route = routes[static_cast<size_t>(pa.route_index)];
      s.patrol_route_id = route.route_id;
      s.patrol_pingpong = route.pingpong;
      s.patrol_points = pa.points;
      s.spawn_pos = s.patrol_points.front();
    } else {
      // Static post (or a patrol unit spilled because every route hit its capacity cap).
      s.assignment = AssignmentKind::Post;
      const bool can_be_off_duty =
          (u.role == GarrisonRole::GuardRanged || u.role == GarrisonRole::GuardMelee ||
           u.role == GarrisonRole::Elite || u.role == GarrisonRole::Netrunner ||
           u.role == GarrisonRole::Android);
      const bool want_off = can_be_off_duty && (off_duty_remaining > 0);
      const auto cp = claim_spread_post(post_ordinal++, want_off);
      if (want_off && cp.is_off_duty) {
        --off_duty_remaining;
      }
      s.spawn_pos = cp.pos;
      s.spot_ref = cp.spot_ref;
      s.is_off_duty = cp.is_off_duty;
    }

    slots.push_back(std::move(s));
  }

  return slots;
}

}  // namespace neon::sim
