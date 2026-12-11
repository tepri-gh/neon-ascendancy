#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "sim.hpp"

namespace neon::sim {

// Node garrison domain types (docs/design/node-garrison-and-assault.md §1, §3, §4).
// Pure C++20: zero OS, SQLite, RED4ext, or anchor-file dependencies.

inline constexpr int32_t kMinFactionFieldedTier = 1;
inline constexpr int32_t kMaxFactionFieldedTier = 5;
inline constexpr int32_t kMinPowerLevel = 10;
inline constexpr int32_t kMaxPowerLevel = 65;

enum class NodeSize : uint8_t {
  Small = 0,
  Medium = 1,
  Large = 2,
  VeryLarge = 3,
};

enum class NodeType : uint8_t {
  Economy = 0,
  Espionage = 1,
  Tech = 2,
  Military = 3,
};

enum class GarrisonRole : uint8_t {
  GuardRanged = 0,
  GuardMelee = 1,
  Heavy = 2,
  Sniper = 3,
  Netrunner = 4,
  Elite = 5,
  DroneRecon = 6,    // Robotics T2: non-combat recon/surveillance drone (Bombus)
  DroneCombat = 7,   // Robotics T3+: combat drone (Wyvern / Griffin)
  DroneGunship = 8,  // Robotics T5: heavy Octant gunship drone
  Mech = 9,          // Robotics T4+: Minotaur bipedal mech (Elite/Prototype at T5)
  Android = 10,      // Robotics T5: autonomous combat android (zero manpower cost)
};

enum class BossArchetype : uint8_t {
  Enforcer = 0,
  Netrunner = 1,
  Vanguard = 2,
};

enum class UnitRarity : uint8_t {
  Normal = 0,
  Specialist = 1,
  Elite = 2,
  Boss = 3,
};

enum class GearBracket : uint8_t {
  Low = 0,   // Fielded tier 1-2
  Mid = 1,   // Fielded tier 3
  High = 2,  // Fielded tier 4-5
};

enum class TechCategory : uint8_t {
  Weapons = 0,
  Cyberware = 1,
  Vehicles = 2,
  Drugs = 3,
  Robotics = 4,
};

struct FactionTechTiers {
  int32_t weapons_tier = 1;
  int32_t cyberware_tier = 1;
  int32_t vehicles_tier = 1;
  int32_t drugs_tier = 1;
  int32_t robotics_tier = 1;
};

enum class AssignmentKind : uint8_t {
  BossSeat = 0,
  Post = 1,
  Patrol = 2,
};

struct BossTierSpec {
  UnitRarity primary_boss_rarity = UnitRarity::Elite;
  int32_t primary_boss_count = 1;
  int32_t min_sub_lt_count = 0;
  int32_t max_sub_lt_count = 0;
  int32_t boss_guard_elites = 0;  // Counted inside Specialists & Elites budget.
  int32_t zone_count = 1;
};

struct GarrisonBudget {
  NodeSize size = NodeSize::Small;
  NodeType type = NodeType::Economy;
  int32_t total_security = 0;
  int32_t netrunners = 0;
  int32_t heavies = 0;
  int32_t snipers = 0;
  int32_t elites = 0;        // Includes boss_guard_elites.
  int32_t guard_ranged = 0;
  int32_t guard_melee = 0;
  int32_t primary_bosses = 0;
  int32_t sub_lieutenants = 0;
  int32_t boss_guard_elites = 0;
  int32_t post_units = 0;    // Non-boss units on static posts.
  int32_t patrol_units = 0;  // Non-boss units on patrol loops.
  int32_t civilian_crowd_target = 0;
  int32_t netrunner_intel_bonus = 0;
  int32_t zone_count = 1;

  [[nodiscard]] int32_t SpecialistsAndElites() const { return heavies + snipers + elites; }
  [[nodiscard]] int32_t RankAndFileGuards() const { return guard_ranged + guard_melee; }
  [[nodiscard]] int32_t TotalBosses() const { return primary_bosses + sub_lieutenants; }
};

struct GarrisonUnitSpec {
  int32_t slot_index = 0;
  std::string record_id;
  GarrisonRole role = GarrisonRole::GuardRanged;
  UnitRarity rarity = UnitRarity::Normal;
  int32_t weapons_tier = 1;
  int32_t cyberware_tier = 1;
  int32_t power_level = kMinPowerLevel;
  AssignmentKind assignment = AssignmentKind::Post;
  int32_t zone_index = 0;
  bool is_boss = false;
  bool is_sub_lt = false;
  bool is_boss_guard = false;
};

struct GarrisonSpec {
  int32_t faction_id = 0;
  int32_t weapons_tier = 1;
  int32_t cyberware_tier = 1;
  // Effective robotics tier. GarrisonSystem.reds raises it to the floor granted
  // by unlocked robotic/exoskeleton/drone special-tech capability tags.
  int32_t robotics_tier = 1;
  NodeSize size = NodeSize::Small;
  NodeType type = NodeType::Economy;
  bool is_hq = false;
  uint64_t node_seed = 0;
  float strength_ratio = 1.0F;  // 0.0 = cleared, 1.0 = full garrison.
  OrgKind player_org_kind = OrgKind::Gang;
  // Optional visual template override for player-founded orgs (e.g. "Maelstrom", "Militech").
  std::string faction_visual_style;
  // Optional canonical lore boss Character.* record (overrides generated template on primary boss).
  std::string lore_boss_record_id;
};

struct GarrisonRoster {
  std::string faction_template_key;
  GearBracket gear_bracket = GearBracket::Low;
  BossArchetype boss_archetype = BossArchetype::Vanguard;
  UnitRarity primary_boss_rarity = UnitRarity::Elite;
  int32_t influence = 1;
  GarrisonBudget budget;
  std::vector<GarrisonUnitSpec> units;
};

struct GarrisonPoint {
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
};

struct GarrisonPatrolRoute {
  std::string route_id;
  std::string kind = "interior";
  bool pingpong = false;
  uint8_t confidence_rank = 2;  // 0=vanilla, 1=authored, 2=generated
  std::vector<GarrisonPoint> points;
};

struct GarrisonLiftLink {
  std::string lift_node_hash;
  int32_t ground_floor_idx = 0;
  int32_t target_floor_idx = 0;
  double ground_floor_z = 0.0;
  double target_floor_z = 0.0;
  int32_t cab_capacity = 4;
};

struct GarrisonRoadStop {
  bool valid = false;
  int32_t road_node_id = 0;
  GarrisonPoint road_pos;
  double approach_yaw_deg = 0.0;
  GarrisonPoint dismount_walk_pos;
  int32_t convoy_capacity = 4;
  bool is_curated = false;
};

struct GarrisonNodeAnchors {
  int32_t node_id = 0;
  std::string code;
  std::string display_name;
  NodeSize size = NodeSize::Small;
  NodeType type = NodeType::Economy;
  bool is_hq = false;
  bool is_logistics = false;
  bool is_meeting_spot = false;
  int32_t initial_faction_id = 0;
  GarrisonPoint area_pos;
  double area_radius_m = 40.0;
  GarrisonPoint boss_seat;
  std::string boss_spot_ref;
  std::string lore_boss_name;
  std::string lore_boss_record_id;
  std::string lore_boss_record_kind;
  GarrisonPoint staging_pos;
  bool is_pilot_enabled = false;
  std::vector<GarrisonPoint> guard_posts;
  std::vector<uint8_t> guard_post_confidence;  // 0=vanilla, 1=derived, 2=generated (parallel to guard_posts)
  std::vector<uint8_t> guard_post_off_duty;    // 0=on_duty, 1=off_duty (L18; parallel to guard_posts)
  std::vector<std::string> guard_post_spot_refs;  // Workspot NodeRef path (L18; parallel to guard_posts)
  std::vector<std::string> guard_post_spot_kinds; // garrison_node_posts.spot_kind (parallel to guard_posts)
  std::vector<std::vector<GarrisonPoint>> patrol_splines;
  std::vector<GarrisonPatrolRoute> patrol_routes;
  std::vector<GarrisonPoint> breach_points;
  std::vector<GarrisonPoint> interior_waypoints;
  std::vector<GarrisonLiftLink> lift_links;
  GarrisonRoadStop road_stop;
  // Contract runner anchors, cached at load (contract_runner.hpp ComputeTerminalSpots /
  // ComputeInformantPost): where uploads happen and where the informant idles.
  std::vector<GarrisonPoint> terminal_spots;
  GarrisonPoint informant_post;
};

struct GarrisonSpawnSlot {
  int32_t slot_index = 0;
  std::string record_id;
  GarrisonRole role = GarrisonRole::GuardRanged;
  UnitRarity rarity = UnitRarity::Normal;
  int32_t weapons_tier = 1;
  int32_t cyberware_tier = 1;
  int32_t power_level = kMinPowerLevel;
  AssignmentKind assignment = AssignmentKind::Post;
  GarrisonPoint spawn_pos;
  std::string spot_ref;   // L18/C11: Workspot NodeRef path for boss or post unit (empty => standing post).
  bool is_off_duty = false;
  std::vector<GarrisonPoint> patrol_points;
  std::string patrol_route_id;
  bool patrol_pingpong = false;
  int32_t faction_id = 0;
  bool is_boss = false;
  bool is_sub_lt = false;
  bool is_boss_guard = false;
  std::string boss_display_name;
};

// Pure rules & lookup helpers.
[[nodiscard]] NodeSize ParseNodeSize(std::string_view text);
[[nodiscard]] NodeType ParseNodeType(std::string_view text);
[[nodiscard]] GearBracket ComputeGearBracket(int32_t weapons_tier);
[[nodiscard]] int32_t ComputeFactionTierBasePower(int32_t tier);
[[nodiscard]] int32_t ComputeRarityPowerOffset(UnitRarity rarity);
[[nodiscard]] int32_t ComputeSizePowerOffset(NodeSize size);
[[nodiscard]] int32_t ComputePowerLevel(
    int32_t weapons_tier,
    int32_t cyberware_tier,
    UnitRarity rarity,
    NodeSize size);
[[nodiscard]] int32_t ComputePowerLevel(int32_t uniform_tier, UnitRarity rarity, NodeSize size);

[[nodiscard]] BossTierSpec ResolveBossTier(NodeSize size);
[[nodiscard]] UnitRarity RoleDefaultRarity(GarrisonRole role);
[[nodiscard]] int32_t ComputeNodeInfluence(NodeSize size, bool is_hq);

struct PlayerVisualStyleDef {
  const char* key = "";
  const char* display_name = "";
  int32_t vehicle_faction_id = 53;
};

[[nodiscard]] const std::vector<PlayerVisualStyleDef>& ListPlayerVisualStyles();
[[nodiscard]] bool IsValidVisualStyleKey(std::string_view key);
[[nodiscard]] int32_t VisualStyleVehicleFactionId(std::string_view key);

// Maps any territorial faction_id (or Afterlife / player org) to its TweakXL PascalCase family key.
[[nodiscard]] std::string ResolveFactionTemplateKey(
    int32_t faction_id,
    OrgKind player_org_kind = OrgKind::Gang,
    std::string_view custom_visual_style = {});

[[nodiscard]] const char* GarrisonRoleName(GarrisonRole role);
[[nodiscard]] const char* GearBracketName(GearBracket bracket);
[[nodiscard]] const char* BossArchetypeName(BossArchetype archetype);

[[nodiscard]] std::string FormatUnitRecordId(
    const std::string& faction_template_key,
    GarrisonRole role,
    GearBracket bracket);

[[nodiscard]] std::string FormatBossRecordId(
    const std::string& faction_template_key,
    BossArchetype archetype,
    UnitRarity boss_rarity);

// Deterministic headcount & role-mix solver obeying §1 size/type bounds.
[[nodiscard]] GarrisonBudget ComputeGarrisonBudget(
    NodeSize size,
    NodeType type,
    uint64_t node_seed,
    float strength_ratio = 1.0F);

// Deterministic full unit roster ready for anchor placement & spawning.
[[nodiscard]] GarrisonRoster BuildGarrisonRoster(const GarrisonSpec& spec);

// Deterministic cyberpunk boss handle + faction-flavored rank title for scanner display.
[[nodiscard]] std::string GenerateBossDisplayName(
    int32_t faction_id,
    BossArchetype archetype,
    bool is_hq,
    bool is_sub_lt,
    uint64_t seed);

// Deterministic placement of a GarrisonRoster onto a node's spatial anchors.
[[nodiscard]] std::vector<GarrisonSpawnSlot> PlanGarrisonPlacement(
    const GarrisonRoster& roster,
    const GarrisonNodeAnchors& anchors,
    int32_t faction_id,
    uint64_t boss_generation = 0,
    const std::string& lore_boss_name_override = "");

}  // namespace neon::sim
