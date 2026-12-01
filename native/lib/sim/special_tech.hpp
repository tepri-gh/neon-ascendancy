#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "garrison.hpp"
#include "modifiers.hpp"

namespace neon::sim {

// Pure C++20 C6 Faction-Exclusive 3-Tier Special Tech Tree definitions and
// read-only evaluators (docs/design/special-tech-data-model.md).
// Zero OS, SQLite, RED4ext, or game-engine dependencies.

inline constexpr int32_t kMaxSpecialTechTier = 3;

struct SpecialTechTierDef {
  int32_t tier = 1; // 1 = Prototype, 2 = Fielded Doctrine, 3 = Apex Capstone
  std::string code;
  std::string display_name;
  std::string description;
  TechCategory prereq_category = TechCategory::Weapons;
  int32_t prereq_tier = 3; // 3, 4, or 5 in prereq_category
  double research_cost = 120.0;
  int64_t eddies_cost = 45000;
  std::string capability_tag; // Declarative garrison/UI unit-unlock tag
  std::vector<ModifierEntry> modifiers;
};

struct SpecialTechTrackDef {
  std::string track_code;
  std::string display_name;
  int32_t owner_faction_id = 0; // 0 for player-org selectable tracks; never Scavs (7)
  bool player_selectable = false;
  std::array<SpecialTechTierDef, kMaxSpecialTechTier> tiers{};
};

struct SpecialTechDefs {
  std::vector<SpecialTechTrackDef> tracks;
};

struct SpecialTechActionResult {
  bool ok = false;
  int32_t tier = 0;
  int64_t eddies_spent = 0;
  std::string capability_tag;
  std::string error;
};

// Canonical fallback catalog matching data/economy/special_tech.json (20 tracks, 60 tiers).
[[nodiscard]] SpecialTechDefs DefaultSpecialTechDefs();

[[nodiscard]] std::optional<TechCategory> ParseTechCategoryName(std::string_view name);
[[nodiscard]] const char* TechCategoryDisplayName(TechCategory cat);

[[nodiscard]] const SpecialTechTrackDef* FindSpecialTrackByCode(
    const SpecialTechDefs& defs,
    std::string_view track_code);

// Returns nullptr for Scavs (7) and factions with no exclusive track.
[[nodiscard]] const SpecialTechTrackDef* FindSpecialTrackForFaction(
    const SpecialTechDefs& defs,
    int32_t faction_id);

[[nodiscard]] const SpecialTechTierDef* FindSpecialTier(
    const SpecialTechTrackDef& track,
    int32_t tier);

[[nodiscard]] std::vector<const SpecialTechTrackDef*> ListPlayerSelectableSpecialTracks(
    const SpecialTechDefs& defs);

// Returns cumulative ModifierEntry list for all unlocked tiers 1..unlocked_tier.
[[nodiscard]] std::vector<ModifierEntry> CollectUnlockedSpecialModifiers(
    const SpecialTechDefs& defs,
    std::string_view track_code,
    int32_t unlocked_tier);

// Returns true if any unlocked tier (1..unlocked_tier) grants `capability_tag`.
[[nodiscard]] bool HasUnlockedSpecialCapability(
    const SpecialTechDefs& defs,
    std::string_view track_code,
    int32_t unlocked_tier,
    std::string_view capability_tag);

// Returns all capability tags unlocked at tiers 1..unlocked_tier.
[[nodiscard]] std::vector<std::string> CollectUnlockedSpecialCapabilities(
    const SpecialTechDefs& defs,
    std::string_view track_code,
    int32_t unlocked_tier);

} // namespace neon::sim
