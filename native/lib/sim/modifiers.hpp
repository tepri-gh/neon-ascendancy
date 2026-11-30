#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace neon::sim {

// Single canonical modifier registry shared by Economy, Politics (policies & archetypes),
// Territory, and Military (docs/design/politics-data-model.md §2, gameplay-systems.md §1).
// Pure C++20: zero OS, SQLite, or engine dependencies.

enum class Pillar : uint8_t {
  Politics = 0,
  Espionage = 1,
  Economy = 2,
  Military = 3,
  Culture = 4,
  Technology = 5,
};

enum class FactionArchetype : uint8_t {
  Syndicate = 0,
  Corporation = 1,
  Paramilitary = 2,
  Tribe = 3,
  IdeologicalCollective = 4,
  Special = 5, // Scavs / unaligned
};

struct FactionPillarProfile {
  FactionArchetype archetype = FactionArchetype::Special;
  Pillar archetype_strength = Pillar::Economy;
  Pillar archetype_weakness = Pillar::Military;
  Pillar faction_strength = Pillar::Economy;
  Pillar faction_weakness = Pillar::Military;
  bool has_profile = false;
};

enum class ModifierTarget : uint8_t {
  PillarEconomyOutput = 0,
  PillarTechSpeed = 1,
  PillarEspionageOutput = 2,
  PillarInfluenceOutput = 3,
  PillarCultureOutput = 4,
  PillarMilitaryStrength = 5,
  EconomyUpkeepMul = 6,
  TradeHostilePenalty = 7,
  MaterielCostMul = 8,
  NodeStrength = 9,
  NodeLoyaltyResist = 10,
  BlocDemand = 11,
  BlocSeverity = 12,
  BlocManpowerRegen = 13,
  WarSupportThreshold = 14,
};

enum class ModifierOp : uint8_t {
  Add = 0,
  Mul = 1,
};

struct ModifierEntry {
  ModifierTarget target = ModifierTarget::PillarEconomyOutput;
  ModifierOp op = ModifierOp::Mul;
  double value = 1.0;
};

[[nodiscard]] const char* PillarName(Pillar pillar);
[[nodiscard]] const char* ArchetypeName(FactionArchetype archetype);
[[nodiscard]] const char* ModifierTargetName(ModifierTarget target);
[[nodiscard]] std::optional<ModifierTarget> ParseModifierTarget(std::string_view code);
[[nodiscard]] ModifierTarget PillarOutputTarget(Pillar pillar);

// Canonical archetype & faction pillar profile from gameplay-systems.md §1.
[[nodiscard]] FactionPillarProfile GetFactionPillarProfile(int32_t faction_id);

// Builds deterministic multiplier entries for a faction's archetype + individual
// strength/weakness pillars.
[[nodiscard]] std::vector<ModifierEntry> BuildFactionBaseModifiers(
    int32_t faction_id,
    double arch_strength_mul = 1.15,
    double arch_weakness_mul = 0.85,
    double faction_strength_mul = 1.15,
    double faction_weakness_mul = 0.85);

// Evaluates (base_value + sum(Add)) * product(Mul) for all entries matching target.
[[nodiscard]] double EvaluateModifier(
    ModifierTarget target,
    double base_value,
    const std::vector<ModifierEntry>& entries,
    double min_value = 0.0);

} // namespace neon::sim
