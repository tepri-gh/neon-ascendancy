#include "modifiers.hpp"

#include <algorithm>

namespace neon::sim {

const char* PillarName(Pillar pillar) {
  switch (pillar) {
    case Pillar::Politics:
      return "politics";
    case Pillar::Espionage:
      return "espionage";
    case Pillar::Economy:
      return "economy";
    case Pillar::Military:
      return "military";
    case Pillar::Culture:
      return "culture";
    case Pillar::Technology:
      return "technology";
  }
  return "economy";
}

const char* ArchetypeName(FactionArchetype archetype) {
  switch (archetype) {
    case FactionArchetype::Syndicate:
      return "syndicate";
    case FactionArchetype::Corporation:
      return "corporation";
    case FactionArchetype::Paramilitary:
      return "paramilitary";
    case FactionArchetype::Tribe:
      return "tribe";
    case FactionArchetype::IdeologicalCollective:
      return "ideological_collective";
    case FactionArchetype::Special:
      return "special";
  }
  return "special";
}

const char* ModifierTargetName(ModifierTarget target) {
  switch (target) {
    case ModifierTarget::PillarEconomyOutput:
      return "pillar.economy.output";
    case ModifierTarget::PillarTechSpeed:
      return "pillar.technology.output";
    case ModifierTarget::PillarEspionageOutput:
      return "pillar.espionage.output";
    case ModifierTarget::PillarInfluenceOutput:
      return "pillar.politics.output";
    case ModifierTarget::PillarCultureOutput:
      return "pillar.culture.output";
    case ModifierTarget::PillarMilitaryStrength:
      return "pillar.military.output";
    case ModifierTarget::EconomyUpkeepMul:
      return "economy.upkeep";
    case ModifierTarget::TradeHostilePenalty:
      return "trade.hostile_penalty";
    case ModifierTarget::MaterielCostMul:
      return "economy.materiel_cost";
    case ModifierTarget::NodeStrength:
      return "node.strength";
    case ModifierTarget::NodeLoyaltyResist:
      return "node.loyalty_resist";
    case ModifierTarget::BlocDemand:
      return "bloc.demand";
    case ModifierTarget::BlocSeverity:
      return "bloc.severity";
    case ModifierTarget::BlocManpowerRegen:
      return "bloc.manpower_regen";
    case ModifierTarget::WarSupportThreshold:
      return "war.support_threshold";
  }
  return "pillar.economy.output";
}

std::optional<ModifierTarget> ParseModifierTarget(std::string_view code) {
  if (code == "pillar.economy.output") return ModifierTarget::PillarEconomyOutput;
  if (code == "pillar.technology.output" || code == "pillar.tech.speed") {
    return ModifierTarget::PillarTechSpeed;
  }
  if (code == "pillar.espionage.output") return ModifierTarget::PillarEspionageOutput;
  if (code == "pillar.politics.output") return ModifierTarget::PillarInfluenceOutput;
  if (code == "pillar.culture.output") return ModifierTarget::PillarCultureOutput;
  if (code == "pillar.military.output") return ModifierTarget::PillarMilitaryStrength;
  if (code == "economy.upkeep") return ModifierTarget::EconomyUpkeepMul;
  if (code == "trade.hostile_penalty") return ModifierTarget::TradeHostilePenalty;
  if (code == "economy.materiel_cost") return ModifierTarget::MaterielCostMul;
  if (code == "node.strength") return ModifierTarget::NodeStrength;
  if (code == "node.loyalty_resist") return ModifierTarget::NodeLoyaltyResist;
  if (code == "bloc.demand") return ModifierTarget::BlocDemand;
  if (code == "bloc.severity") return ModifierTarget::BlocSeverity;
  if (code == "bloc.manpower_regen") return ModifierTarget::BlocManpowerRegen;
  if (code == "war.support_threshold") return ModifierTarget::WarSupportThreshold;
  return std::nullopt;
}

ModifierTarget PillarOutputTarget(Pillar pillar) {
  switch (pillar) {
    case Pillar::Politics:
      return ModifierTarget::PillarInfluenceOutput;
    case Pillar::Espionage:
      return ModifierTarget::PillarEspionageOutput;
    case Pillar::Economy:
      return ModifierTarget::PillarEconomyOutput;
    case Pillar::Military:
      return ModifierTarget::PillarMilitaryStrength;
    case Pillar::Culture:
      return ModifierTarget::PillarCultureOutput;
    case Pillar::Technology:
      return ModifierTarget::PillarTechSpeed;
  }
  return ModifierTarget::PillarEconomyOutput;
}

FactionPillarProfile GetFactionPillarProfile(int32_t faction_id) {
  // Matches docs/design/gameplay-systems.md §1 and data/factions.json faction_id assignments.
  switch (faction_id) {
    // Syndicates (Strength: Economy, Weakness: Military)
    case 2: // Tyger Claws
      return {FactionArchetype::Syndicate, Pillar::Economy, Pillar::Military, Pillar::Technology,
              Pillar::Culture, true};
    case 3: // Valentinos
      return {FactionArchetype::Syndicate, Pillar::Economy, Pillar::Military, Pillar::Culture,
              Pillar::Politics, true};

    // Corporations (Strength: Technology, Weakness: Culture)
    case 20: // Arasaka
      return {FactionArchetype::Corporation, Pillar::Technology, Pillar::Culture,
              Pillar::Espionage, Pillar::Politics, true};
    case 21: // Militech
      return {FactionArchetype::Corporation, Pillar::Technology, Pillar::Culture, Pillar::Military,
              Pillar::Espionage, true};
    case 22: // Kang Tao
      return {FactionArchetype::Corporation, Pillar::Technology, Pillar::Culture,
              Pillar::Espionage, Pillar::Economy, true};
    case 23: // Biotechnica
      return {FactionArchetype::Corporation, Pillar::Technology, Pillar::Culture, Pillar::Economy,
              Pillar::Military, true};
    case 43: // Petrochem
      return {FactionArchetype::Corporation, Pillar::Technology, Pillar::Culture, Pillar::Economy,
              Pillar::Espionage, true};

    // Paramilitary (Strength: Military, Weakness: Economy)
    case 10: // Barghest
      return {FactionArchetype::Paramilitary, Pillar::Military, Pillar::Economy, Pillar::Politics,
              Pillar::Espionage, true};
    case 4: // 6th Street
      return {FactionArchetype::Paramilitary, Pillar::Military, Pillar::Economy, Pillar::Culture,
              Pillar::Politics, true};
    case 50: // NCPD / MaxTac
      return {FactionArchetype::Paramilitary, Pillar::Military, Pillar::Economy, Pillar::Technology,
              Pillar::Politics, true};

    // Tribes (Strength: Culture, Weakness: Espionage)
    case 9: // Aldecaldos
      return {FactionArchetype::Tribe, Pillar::Culture, Pillar::Espionage, Pillar::Economy,
              Pillar::Technology, true};
    case 8: // Wraiths
      return {FactionArchetype::Tribe, Pillar::Culture, Pillar::Espionage, Pillar::Military,
              Pillar::Politics, true};
    case 6: // Animals
      return {FactionArchetype::Tribe, Pillar::Culture, Pillar::Espionage, Pillar::Military,
              Pillar::Technology, true};

    // Ideological Collectives (Strength: Culture, Weakness: Economy)
    case 11: // The Mox
      return {FactionArchetype::IdeologicalCollective, Pillar::Culture, Pillar::Economy,
              Pillar::Politics, Pillar::Military, true};
    case 1: // Maelstrom
      return {FactionArchetype::IdeologicalCollective, Pillar::Culture, Pillar::Economy,
              Pillar::Technology, Pillar::Politics, true};
    case 5: // Voodoo Boys
      return {FactionArchetype::IdeologicalCollective, Pillar::Culture, Pillar::Economy,
              Pillar::Espionage, Pillar::Politics, true};

    // Scavengers (Special unaligned swarm)
    case 7:
    default:
      return {FactionArchetype::Special, Pillar::Economy, Pillar::Military, Pillar::Economy,
              Pillar::Military, false};
  }
}

std::vector<ModifierEntry> BuildFactionBaseModifiers(
    int32_t faction_id,
    double arch_strength_mul,
    double arch_weakness_mul,
    double faction_strength_mul,
    double faction_weakness_mul) {
  std::vector<ModifierEntry> out;
  const auto profile = GetFactionPillarProfile(faction_id);
  if (!profile.has_profile) {
    return out;
  }
  out.reserve(4);
  out.push_back({PillarOutputTarget(profile.archetype_strength), ModifierOp::Mul, arch_strength_mul});
  out.push_back({PillarOutputTarget(profile.archetype_weakness), ModifierOp::Mul, arch_weakness_mul});
  out.push_back({PillarOutputTarget(profile.faction_strength), ModifierOp::Mul, faction_strength_mul});
  out.push_back({PillarOutputTarget(profile.faction_weakness), ModifierOp::Mul, faction_weakness_mul});
  return out;
}

double EvaluateModifier(
    ModifierTarget target,
    double base_value,
    const std::vector<ModifierEntry>& entries,
    double min_value) {
  double add_sum = 0.0;
  double mul_prod = 1.0;
  for (const auto& e : entries) {
    if (e.target != target) {
      continue;
    }
    if (e.op == ModifierOp::Add) {
      add_sum += e.value;
    } else {
      mul_prod *= e.value;
    }
  }
  return std::max(min_value, (base_value + add_sum) * mul_prod);
}

} // namespace neon::sim
