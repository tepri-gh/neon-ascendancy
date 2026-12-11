#include "politics.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace neon::sim {

namespace {

size_t SizeIndex(NodeSize size) {
  switch (size) {
    case NodeSize::Small:
      return 0;
    case NodeSize::Medium:
      return 1;
    case NodeSize::Large:
      return 2;
    case NodeSize::VeryLarge:
      return 3;
  }
  return 0;
}

size_t PartyIndex(CityParty party) {
  switch (party) {
    case CityParty::ProCorp:
      return 0;
    case CityParty::Federalist:
      return 1;
    case CityParty::ProGang:
      return 2;
  }
  return 0;
}

CityParty PartyFromIndex(size_t idx) {
  switch (idx) {
    case 0:
      return CityParty::ProCorp;
    case 1:
      return CityParty::Federalist;
    case 2:
      return CityParty::ProGang;
    default:
      return CityParty::ProCorp;
  }
}

uint64_t SplitMix64(uint64_t x) {
  x += 0x9E3779B97F4A7C15ULL;
  x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
  x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
  return x ^ (x >> 31U);
}

bool IsCorpAligned(int32_t faction_id, FactionArchetype archetype) {
  if (faction_id == 50) {
    return true; // NCPD counts as corp in city mayoral politics (gameplay-systems.md §1)
  }
  return archetype == FactionArchetype::Corporation ||
         GetFactionPillarProfile(faction_id).archetype == FactionArchetype::Corporation;
}

bool IsGangAligned(int32_t faction_id, FactionArchetype archetype) {
  if (faction_id == kPoliticsScavFactionId || IsCorpAligned(faction_id, archetype)) {
    return false;
  }
  const auto arch = GetFactionPillarProfile(faction_id).archetype;
  return arch == FactionArchetype::Syndicate || arch == FactionArchetype::Tribe ||
         arch == FactionArchetype::IdeologicalCollective || arch == FactionArchetype::Paramilitary ||
         faction_id >= kPlayerFactionIdBase;
}

} // namespace

const char* GovernmentModelName(GovernmentModel gov) {
  switch (gov) {
    case GovernmentModel::Autocracy:
      return "autocracy";
    case GovernmentModel::Council:
      return "council";
    case GovernmentModel::Packs:
      return "packs";
    case GovernmentModel::Collective:
      return "collective";
    case GovernmentModel::Cells:
      return "cells";
  }
  return "autocracy";
}

const char* LeadershipStateName(LeadershipState st) {
  switch (st) {
    case LeadershipState::Stable:
      return "stable";
    case LeadershipState::Tension:
      return "tension";
    case LeadershipState::InternalWar:
      return "internal_war";
  }
  return "stable";
}

const char* BlocEscalationName(BlocEscalation esc) {
  switch (esc) {
    case BlocEscalation::Content:
      return "content";
    case BlocEscalation::Demanding:
      return "demanding";
    case BlocEscalation::Refusing:
      return "refusing";
    case BlocEscalation::Revolt:
      return "revolt";
  }
  return "content";
}

const char* CityPartyName(CityParty party) {
  switch (party) {
    case CityParty::ProCorp:
      return "pro_corp";
    case CityParty::Federalist:
      return "federalist";
    case CityParty::ProGang:
      return "pro_gang";
  }
  return "pro_corp";
}

const char* CityPartyDisplayName(CityParty party) {
  switch (party) {
    case CityParty::ProCorp:
      return "Pro-Corp";
    case CityParty::Federalist:
      return "Federalist";
    case CityParty::ProGang:
      return "Pro-Gang";
  }
  return "Pro-Corp";
}

const char* CityPolicyCategoryName(CityPolicyCategory cat) {
  switch (cat) {
    case CityPolicyCategory::Policing:
      return "Policing";
    case CityPolicyCategory::CorpTaxAndSubsidies:
      return "Corp Tax & Subsidies";
    case CityPolicyCategory::DistrictInvestment:
      return "District Investment";
    case CityPolicyCategory::BlackMarketEnforcement:
      return "Black-Market Enforcement";
    case CityPolicyCategory::TechCyberwareReg:
      return "Tech & Cyberware Reg";
  }
  return "Policing";
}

std::string ReplacementPoliticianName(CityParty party, size_t index) {
  static constexpr std::array<const char*, 6> kProCorpPool = {
      "Weldon Holt",
      "Dante Kowalski",
      "Helena Vance",
      "Marcus Thorne",
      "Sora Takahashi",
      "Victor Lindholm",
  };
  static constexpr std::array<const char*, 6> kFederalistPool = {
      "Elizabeth Peralez",
      "Nadia Okafor",
      "Julian Reyes",
      "Kira Lindqvist",
      "Tomasz Nowak",
      "Elena Solis",
  };
  static constexpr std::array<const char*, 6> kProGangPool = {
      "Rico \"Choom\" Morales",
      "Tasha \"Chrome\" Vance",
      "Darius \"Jacks\" Cole",
      "Yuki \"Neon\" Sato",
      "Manny \"Fix\" Ortega",
      "Zara \"Wires\" Novak",
  };
  switch (party) {
    case CityParty::ProCorp:
      return kProCorpPool[index % kProCorpPool.size()];
    case CityParty::Federalist:
      return kFederalistPool[index % kFederalistPool.size()];
    case CityParty::ProGang:
      return kProGangPool[index % kProGangPool.size()];
  }
  return kProCorpPool[index % kProCorpPool.size()];
}

std::string DefaultDeputyNameForParty(
    CityParty party, const std::string& mayor_name, const std::string& exclude) {
  if (party == CityParty::ProCorp && mayor_name == "Lucius Rhyne" && exclude != "Weldon Holt") {
    return "Weldon Holt";
  }
  for (size_t i = 0; i < 6; ++i) {
    std::string cand = ReplacementPoliticianName(party, i);
    if (cand != mayor_name && cand != exclude) {
      return cand;
    }
  }
  return ReplacementPoliticianName(party, 2);
}

CityParty PreferredCityParty(int32_t faction_id, FactionArchetype archetype) {
  switch (faction_id) {
    case 3:  // Valentinos
    case 9:  // Aldecaldos
    case 11: // The Mox
    case 22: // Kang Tao
    case 23: // Biotechnica
      return CityParty::Federalist;
    default:
      break;
  }
  if (IsCorpAligned(faction_id, archetype)) {
    return CityParty::ProCorp;
  }
  return CityParty::ProGang;
}

void SeedIncumbentCityHall(PoliticsState& state, const CityPolicyDef* starter_policy) {
  auto& ch = state.city_hall;
  ch.mayor_top_backers.clear();
  for (int32_t default_backer : {20, 21, 50}) {
    if (PoliticsEngine::FindFactionConst(state, default_backer) != nullptr) {
      ch.mayor_top_backers.push_back(default_backer);
    }
  }
  ch.active_city_policies.clear();
  if (starter_policy != nullptr && !ch.mayor_vacant) {
    ch.active_city_policies.push_back(ActiveCityPolicy{
        starter_policy->policy_code,
        starter_policy->category,
        0,
        state.current_day_index,
        state.current_day_index + starter_policy->duration_days,
    });
  }
}

std::vector<CityPolicyDef> DefaultCityPolicyDefs() {
  std::vector<CityPolicyDef> out;
  out.reserve(10);

  // 1. NCPD Privatization Charter (Policing, ProCorp, 30d)
  {
    CityPolicyDef p;
    p.policy_code = "ncpd_privatization_charter";
    p.display_name = "NCPD Privatization Charter";
    p.summary = "Corps -15% upkeep & +10% garrison strength; NCPD +15% manpower regen; Gangs +12% upkeep.";
    p.category = CityPolicyCategory::Policing;
    p.favored_parties = {CityParty::ProCorp};
    p.duration_days = 30;
    p.lobby_eddies_cost = 12000;
    p.lobby_influence_cost = 35.0;
    p.modifiers = {
        {CityPolicyTargetScope::CorpAligned, {ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 0.85}},
        {CityPolicyTargetScope::CorpAligned, {ModifierTarget::NodeStrength, ModifierOp::Mul, 1.10}},
        {CityPolicyTargetScope::NcpdOnly, {ModifierTarget::BlocManpowerRegen, ModifierOp::Mul, 1.15}},
        {CityPolicyTargetScope::GangAligned, {ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 1.12}},
    };
    p.market_shock_bp = 250;
    p.shock_megacorps = true;
    out.push_back(std::move(p));
  }

  // 2. MaxTac Pacification Decree (Policing, ProCorp/Fed, 21d)
  {
    CityPolicyDef p;
    p.policy_code = "maxtac_pacification_decree";
    p.display_name = "MaxTac Pacification Decree";
    p.summary = "NCPD garrisons +3 Power Level & +20% military strength; Gangs -10% economy & +20% op discovery.";
    p.category = CityPolicyCategory::Policing;
    p.favored_parties = {CityParty::ProCorp, CityParty::Federalist};
    p.duration_days = 21;
    p.lobby_eddies_cost = 14000;
    p.lobby_influence_cost = 40.0;
    p.modifiers = {
        {CityPolicyTargetScope::NcpdOnly, {ModifierTarget::PillarMilitaryStrength, ModifierOp::Mul, 1.20}},
        {CityPolicyTargetScope::NcpdOnly, {ModifierTarget::NodeStrength, ModifierOp::Mul, 1.15}},
        {CityPolicyTargetScope::GangAligned, {ModifierTarget::PillarEconomyOutput, ModifierOp::Mul, 0.90}},
    };
    p.espionage_discovery_mul = 1.20;
    p.espionage_scope = CityPolicyTargetScope::GangAligned;
    p.ncpd_garrison_power_bonus = 3;
    p.market_shock_bp = -200;
    p.shock_gang_fronts = true;
    out.push_back(std::move(p));
  }

  // 3. Community Precinct Compact (Policing, ProGang/Fed, 30d)
  {
    CityPolicyDef p;
    p.policy_code = "community_precinct_compact";
    p.display_name = "Community Precinct Compact";
    p.summary = "All factions +1.2 daily loyalty & +5 loyalty resist; Gangs -10% upkeep; NCPD -10% military.";
    p.category = CityPolicyCategory::Policing;
    p.favored_parties = {CityParty::ProGang, CityParty::Federalist};
    p.duration_days = 30;
    p.lobby_eddies_cost = 10000;
    p.lobby_influence_cost = 30.0;
    p.modifiers = {
        {CityPolicyTargetScope::AllFactions, {ModifierTarget::NodeLoyaltyResist, ModifierOp::Add, 5.0}},
        {CityPolicyTargetScope::GangAligned, {ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 0.90}},
        {CityPolicyTargetScope::NcpdOnly, {ModifierTarget::PillarMilitaryStrength, ModifierOp::Mul, 0.90}},
    };
    p.daily_loyalty_delta = 1.2;
    p.loyalty_scope = CityPolicyTargetScope::AllFactions;
    p.market_shock_bp = 150;
    p.shock_gang_fronts = true;
    out.push_back(std::move(p));
  }

  // 4. Corporate Tax Holiday (Corp Tax & Subsidies, ProCorp, 30d — Day-0 starting policy)
  {
    CityPolicyDef p;
    p.policy_code = "corporate_tax_holiday";
    p.display_name = "Corporate Tax Holiday";
    p.summary = "Corps +15% economy & -10% upkeep; Top backers -20% claim cost; Non-backers +10% upkeep.";
    p.category = CityPolicyCategory::CorpTaxAndSubsidies;
    p.favored_parties = {CityParty::ProCorp};
    p.duration_days = 30;
    p.lobby_eddies_cost = 15000;
    p.lobby_influence_cost = 40.0;
    p.modifiers = {
        {CityPolicyTargetScope::CorpAligned, {ModifierTarget::PillarEconomyOutput, ModifierOp::Mul, 1.15}},
        {CityPolicyTargetScope::CorpAligned, {ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 0.90}},
        {CityPolicyTargetScope::NonBackers, {ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 1.10}},
    };
    p.claim_cost_mul = 0.80;
    p.claim_scope = CityPolicyTargetScope::MayorTopBackers;
    p.market_shock_bp = 300;
    p.shock_megacorps = true;
    out.push_back(std::move(p));
  }

  // 5. Municipal Corp Windfall Tax (Corp Tax & Subsidies, Fed/ProGang, 30d)
  {
    CityPolicyDef p;
    p.policy_code = "municipal_corp_windfall_tax";
    p.display_name = "Municipal Corp Windfall Tax";
    p.summary = "Corps +20% upkeep, -10% economy & +15% claim cost; Gangs +10% economy output.";
    p.category = CityPolicyCategory::CorpTaxAndSubsidies;
    p.favored_parties = {CityParty::Federalist, CityParty::ProGang};
    p.duration_days = 30;
    p.lobby_eddies_cost = 12000;
    p.lobby_influence_cost = 35.0;
    p.modifiers = {
        {CityPolicyTargetScope::CorpAligned, {ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 1.20}},
        {CityPolicyTargetScope::CorpAligned, {ModifierTarget::PillarEconomyOutput, ModifierOp::Mul, 0.90}},
        {CityPolicyTargetScope::GangAligned, {ModifierTarget::PillarEconomyOutput, ModifierOp::Mul, 1.10}},
    };
    p.claim_cost_mul = 1.15;
    p.claim_scope = CityPolicyTargetScope::CorpAligned;
    p.market_shock_bp = -320;
    p.shock_megacorps = true;
    out.push_back(std::move(p));
  }

  // 6. District Redevelopment Grants (District Investment, Federalist, 30d)
  {
    CityPolicyDef p;
    p.policy_code = "district_redevelopment_grants";
    p.display_name = "District Redevelopment Grants";
    p.summary = "All factions +1.5 daily loyalty, +10% culture & -15% claim cost; Top backers +10% influence.";
    p.category = CityPolicyCategory::DistrictInvestment;
    p.favored_parties = {CityParty::Federalist};
    p.duration_days = 30;
    p.lobby_eddies_cost = 11000;
    p.lobby_influence_cost = 30.0;
    p.modifiers = {
        {CityPolicyTargetScope::AllFactions, {ModifierTarget::PillarCultureOutput, ModifierOp::Mul, 1.10}},
        {CityPolicyTargetScope::MayorTopBackers, {ModifierTarget::PillarInfluenceOutput, ModifierOp::Mul, 1.10}},
    };
    p.daily_loyalty_delta = 1.5;
    p.loyalty_scope = CityPolicyTargetScope::AllFactions;
    p.claim_cost_mul = 0.85;
    p.claim_scope = CityPolicyTargetScope::AllFactions;
    p.market_shock_bp = 180;
    p.shock_megacorps = true;
    out.push_back(std::move(p));
  }

  // 7. Free Turf Protection Zone (District Investment, ProGang, 21d)
  {
    CityPolicyDef p;
    p.policy_code = "free_turf_protection_zone";
    p.display_name = "Free Turf Protection Zone";
    p.summary = "Gangs +15% garrison strength, +1.5 daily loyalty & -25% claim cost; Corps -3 loyalty resist.";
    p.category = CityPolicyCategory::DistrictInvestment;
    p.favored_parties = {CityParty::ProGang};
    p.duration_days = 21;
    p.lobby_eddies_cost = 10000;
    p.lobby_influence_cost = 30.0;
    p.modifiers = {
        {CityPolicyTargetScope::GangAligned, {ModifierTarget::NodeStrength, ModifierOp::Mul, 1.15}},
        {CityPolicyTargetScope::GangAligned, {ModifierTarget::NodeLoyaltyResist, ModifierOp::Add, 4.0}},
        {CityPolicyTargetScope::CorpAligned, {ModifierTarget::NodeLoyaltyResist, ModifierOp::Add, -3.0}},
    };
    p.daily_loyalty_delta = 1.5;
    p.loyalty_scope = CityPolicyTargetScope::GangAligned;
    p.claim_cost_mul = 0.75;
    p.claim_scope = CityPolicyTargetScope::GangAligned;
    p.market_shock_bp = 220;
    p.shock_gang_fronts = true;
    out.push_back(std::move(p));
  }

  // 8. Black-Market Crackdown (Black-Market Enforcement, Fed/ProCorp, 21d)
  {
    CityPolicyDef p;
    p.policy_code = "black_market_crackdown";
    p.display_name = "Black-Market Crackdown";
    p.summary = "+30% covert op discovery citywide; Gangs +18% materiel cost & -12% espionage; Corps +10% espionage.";
    p.category = CityPolicyCategory::BlackMarketEnforcement;
    p.favored_parties = {CityParty::Federalist, CityParty::ProCorp};
    p.duration_days = 21;
    p.lobby_eddies_cost = 12000;
    p.lobby_influence_cost = 35.0;
    p.modifiers = {
        {CityPolicyTargetScope::GangAligned, {ModifierTarget::MaterielCostMul, ModifierOp::Mul, 1.18}},
        {CityPolicyTargetScope::GangAligned, {ModifierTarget::PillarEspionageOutput, ModifierOp::Mul, 0.88}},
        {CityPolicyTargetScope::CorpAligned, {ModifierTarget::PillarEspionageOutput, ModifierOp::Mul, 1.10}},
    };
    p.espionage_discovery_mul = 1.30;
    p.espionage_scope = CityPolicyTargetScope::AllFactions;
    p.market_shock_bp = -240;
    p.shock_gang_fronts = true;
    out.push_back(std::move(p));
  }

  // 9. Fixer Amnesty Freeport (Black-Market Enforcement, ProGang, 30d)
  {
    CityPolicyDef p;
    p.policy_code = "fixer_amnesty_freeport";
    p.display_name = "Fixer Amnesty Freeport";
    p.summary = "-25% covert op discovery citywide; Gangs -15% materiel cost & +15% espionage; Lower hostile trade tax.";
    p.category = CityPolicyCategory::BlackMarketEnforcement;
    p.favored_parties = {CityParty::ProGang};
    p.duration_days = 30;
    p.lobby_eddies_cost = 11000;
    p.lobby_influence_cost = 35.0;
    p.modifiers = {
        {CityPolicyTargetScope::GangAligned, {ModifierTarget::MaterielCostMul, ModifierOp::Mul, 0.85}},
        {CityPolicyTargetScope::GangAligned, {ModifierTarget::PillarEspionageOutput, ModifierOp::Mul, 1.15}},
        {CityPolicyTargetScope::AllFactions, {ModifierTarget::TradeHostilePenalty, ModifierOp::Mul, 0.85}},
    };
    p.espionage_discovery_mul = 0.75;
    p.espionage_scope = CityPolicyTargetScope::AllFactions;
    p.market_shock_bp = 200;
    p.shock_gang_fronts = true;
    out.push_back(std::move(p));
  }

  // 10. Cyberware Deregulation Act (Tech/Cyberware Reg, ProCorp/ProGang, 30d)
  {
    CityPolicyDef p;
    p.policy_code = "cyberware_deregulation_act";
    p.display_name = "Cyberware Deregulation Act";
    p.summary = "All factions +18% tech speed & -12% materiel cost; -1.0 daily node loyalty from street strain.";
    p.category = CityPolicyCategory::TechCyberwareReg;
    p.favored_parties = {CityParty::ProCorp, CityParty::ProGang};
    p.duration_days = 30;
    p.lobby_eddies_cost = 13000;
    p.lobby_influence_cost = 35.0;
    p.modifiers = {
        {CityPolicyTargetScope::AllFactions, {ModifierTarget::PillarTechSpeed, ModifierOp::Mul, 1.18}},
        {CityPolicyTargetScope::AllFactions, {ModifierTarget::MaterielCostMul, ModifierOp::Mul, 0.88}},
    };
    p.daily_loyalty_delta = -1.0;
    p.loyalty_scope = CityPolicyTargetScope::AllFactions;
    p.market_shock_bp = 260;
    p.shock_megacorps = true;
    out.push_back(std::move(p));
  }

  return out;
}

std::vector<PolicyOptionDef> DefaultFactionPolicyOptions() {
  return {
      {"free_enterprise_charter",
       "economy",
       "Free Enterprise Charter (+12% Econ, +4 Bloc Demand)",
       25.0,
       14,
       {},
       {{ModifierTarget::PillarEconomyOutput, ModifierOp::Mul, 1.12},
        {ModifierTarget::BlocDemand, ModifierOp::Add, 4.0}}},
      {"austerity_rationing",
       "economy",
       "Austerity & Upkeep Controls (-12% Upkeep, -8% Culture)",
       25.0,
       14,
       {},
       {{ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 0.88},
        {ModifierTarget::PillarCultureOutput, ModifierOp::Mul, 0.92}}},
      {"fortress_garrisons",
       "security",
       "Fortress Garrisons (+12% Garrison Str, +6% Upkeep)",
       30.0,
       14,
       {},
       {{ModifierTarget::NodeStrength, ModifierOp::Mul, 1.12},
        {ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 1.06}}},
      {"counter_intel_sweep",
       "security",
       "Counter-Intel Protocols (+15% Espionage, +3 Loyalty Resist)",
       30.0,
       14,
       {},
       {{ModifierTarget::PillarEspionageOutput, ModifierOp::Mul, 1.15},
        {ModifierTarget::NodeLoyaltyResist, ModifierOp::Add, 3.0}}},
      {"street_propaganda_net",
       "propaganda",
       "Street Propaganda Net (+15% Culture, +8% Influence)",
       25.0,
       14,
       {},
       {{ModifierTarget::PillarCultureOutput, ModifierOp::Mul, 1.15},
        {ModifierTarget::PillarInfluenceOutput, ModifierOp::Mul, 1.08}}},
      {"public_relations_drive",
       "propaganda",
       "Civic Relations Drive (-15% Hostile Trade Tax, +4 Loyalty Resist)",
       25.0,
       14,
       {},
       {{ModifierTarget::TradeHostilePenalty, ModifierOp::Mul, 0.85},
        {ModifierTarget::NodeLoyaltyResist, ModifierOp::Add, 4.0}}},
      {"conscription_quotas",
       "recruitment",
       "Accelerated Recruitment (+20% Muscle Regen, +15% Bloc Severity)",
       30.0,
       14,
       {},
       {{ModifierTarget::BlocManpowerRegen, ModifierOp::Mul, 1.20},
        {ModifierTarget::BlocSeverity, ModifierOp::Mul, 1.15}}},
      {"vassal_autonomy_pact",
       "recruitment",
       "Bloc Autonomy Accord (-6 Bloc Demand, -5 War Support Floor)",
       30.0,
       14,
       {},
       {{ModifierTarget::BlocDemand, ModifierOp::Add, -6.0},
        {ModifierTarget::WarSupportThreshold, ModifierOp::Add, -5.0}}},
  };
}

GovernmentModel DefaultGovernmentForArchetype(FactionArchetype archetype) {
  switch (archetype) {
    case FactionArchetype::Syndicate:
      return GovernmentModel::Council;
    case FactionArchetype::Corporation:
    case FactionArchetype::Paramilitary:
    case FactionArchetype::IdeologicalCollective:
      return GovernmentModel::Autocracy;
    case FactionArchetype::Tribe:
      return GovernmentModel::Packs;
    case FactionArchetype::Special:
      return GovernmentModel::Cells;
  }
  return GovernmentModel::Autocracy;
}

PoliticsTunables DefaultPoliticsTunables() {
  return PoliticsTunables{};
}

PoliticsEngine::PoliticsEngine(PoliticsDefs defs) : defs_(std::move(defs)) {
  if (defs_.city_policies.empty()) {
    defs_.city_policies = DefaultCityPolicyDefs();
  }
  for (size_t i = 0; i < defs_.policy_options.size(); ++i) {
    policy_index_[defs_.policy_options[i].option_code] = i;
  }
  for (size_t i = 0; i < defs_.city_policies.size(); ++i) {
    city_policy_index_[defs_.city_policies[i].policy_code] = i;
  }
}

const PolicyOptionDef* PoliticsEngine::FindPolicyOption(const std::string& option_code) const {
  const auto it = policy_index_.find(option_code);
  return (it != policy_index_.end()) ? &defs_.policy_options[it->second] : nullptr;
}

const CityPolicyDef* PoliticsEngine::FindCityPolicyDef(const std::string& policy_code) const {
  const auto it = city_policy_index_.find(policy_code);
  return (it != city_policy_index_.end()) ? &defs_.city_policies[it->second] : nullptr;
}

const CityPolicyDef* PoliticsEngine::FindCityPolicyDefByIndex(int32_t index) const {
  if (index < 0 || static_cast<size_t>(index) >= defs_.city_policies.size()) {
    return nullptr;
  }
  return &defs_.city_policies[static_cast<size_t>(index)];
}

int32_t PoliticsEngine::FindCityPolicyDefIndex(const std::string& policy_code) const {
  const auto it = city_policy_index_.find(policy_code);
  return (it != city_policy_index_.end()) ? static_cast<int32_t>(it->second) : -1;
}

bool PoliticsEngine::IsCampaignSeason(const PoliticsState& state) const {
  return state.city_hall.is_special_election ||
         state.city_hall.days_until_next_election <= defs_.tunables.campaign_season_days;
}

bool PoliticsEngine::IsCityPolicyActive(
    const PoliticsState& state, const std::string& policy_code) const {
  for (const auto& ap : state.city_hall.active_city_policies) {
    if (ap.policy_code == policy_code) {
      return true;
    }
  }
  return false;
}

bool PoliticsEngine::IsCityPolicyCategoryOccupied(
    const PoliticsState& state, CityPolicyCategory category) const {
  for (const auto& ap : state.city_hall.active_city_policies) {
    if (ap.category == category) {
      return true;
    }
  }
  return false;
}

bool PoliticsEngine::MatchesCityPolicyScope(
    const PoliticsState& state,
    int32_t faction_id,
    FactionArchetype archetype,
    CityPolicyTargetScope scope) const {
  switch (scope) {
    case CityPolicyTargetScope::AllFactions:
      return true;
    case CityPolicyTargetScope::CorpAligned:
      return IsCorpAligned(faction_id, archetype);
    case CityPolicyTargetScope::GangAligned:
      return IsGangAligned(faction_id, archetype);
    case CityPolicyTargetScope::NcpdOnly:
      return faction_id == 50;
    case CityPolicyTargetScope::MayorTopBackers:
      return std::find(
                 state.city_hall.mayor_top_backers.begin(),
                 state.city_hall.mayor_top_backers.end(),
                 faction_id) != state.city_hall.mayor_top_backers.end();
    case CityPolicyTargetScope::NonBackers:
      return std::find(
                 state.city_hall.mayor_top_backers.begin(),
                 state.city_hall.mayor_top_backers.end(),
                 faction_id) == state.city_hall.mayor_top_backers.end();
  }
  return false;
}

double PoliticsEngine::ComputeCityDailyLoyaltyDelta(
    const PoliticsState& state, int32_t faction_id) const {
  if (state.city_hall.mayor_vacant) {
    return 0.0;
  }
  const auto* fac = FindFactionConst(state, faction_id);
  const auto arch = (fac != nullptr) ? fac->archetype : FactionArchetype::Special;
  double delta = 0.0;
  for (const auto& ap : state.city_hall.active_city_policies) {
    const auto* def = FindCityPolicyDef(ap.policy_code);
    if (def != nullptr && def->daily_loyalty_delta != 0.0 &&
        MatchesCityPolicyScope(state, faction_id, arch, def->loyalty_scope)) {
      delta += def->daily_loyalty_delta;
    }
  }
  return delta;
}

double PoliticsEngine::ComputeCityEspionageDiscoveryMul(
    const PoliticsState& state, int32_t sponsor_faction_id) const {
  if (state.city_hall.mayor_vacant) {
    return 1.0;
  }
  const auto* fac = FindFactionConst(state, sponsor_faction_id);
  const auto arch = (fac != nullptr) ? fac->archetype : FactionArchetype::Special;
  double mul = 1.0;
  for (const auto& ap : state.city_hall.active_city_policies) {
    const auto* def = FindCityPolicyDef(ap.policy_code);
    if (def != nullptr && def->espionage_discovery_mul != 1.0 &&
        MatchesCityPolicyScope(state, sponsor_faction_id, arch, def->espionage_scope)) {
      mul *= def->espionage_discovery_mul;
    }
  }
  return mul;
}

double PoliticsEngine::ComputeCityClaimCostMul(
    const PoliticsState& state, int32_t faction_id) const {
  if (state.city_hall.mayor_vacant) {
    return 1.0;
  }
  const auto* fac = FindFactionConst(state, faction_id);
  const auto arch = (fac != nullptr) ? fac->archetype : FactionArchetype::Special;
  double mul = 1.0;
  for (const auto& ap : state.city_hall.active_city_policies) {
    const auto* def = FindCityPolicyDef(ap.policy_code);
    if (def != nullptr && def->claim_cost_mul != 1.0 &&
        MatchesCityPolicyScope(state, faction_id, arch, def->claim_scope)) {
      mul *= def->claim_cost_mul;
    }
  }
  return std::clamp(mul, 0.25, 2.5);
}

int32_t PoliticsEngine::ComputeNcpdGarrisonPowerBonus(const PoliticsState& state) const {
  if (state.city_hall.mayor_vacant) {
    return 0;
  }
  int32_t bonus = 0;
  for (const auto& ap : state.city_hall.active_city_policies) {
    const auto* def = FindCityPolicyDef(ap.policy_code);
    if (def != nullptr) {
      bonus += def->ncpd_garrison_power_bonus;
    }
  }
  return bonus;
}

std::string PoliticsEngine::FormatMayorAuraSummary(const PoliticsState& state) const {
  if (state.city_hall.mayor_vacant) {
    return "DEADLOCK: Mayor vacant — party aura, city policies, and claim approvals suspended.";
  }
  switch (state.city_hall.seated_party) {
    case CityParty::ProCorp:
      return "Pro-Corp Aura (±5%): Corps -5% upkeep, +5% PI | Gangs +5% upkeep";
    case CityParty::Federalist:
      return "Federalist Aura: +1.5 loyalty resist | Corps -3% econ | Gangs -3% PI";
    case CityParty::ProGang:
      return "Pro-Gang Aura (±5%): Gangs -5% upkeep, +5% econ | Corps +5% upkeep";
  }
  return "";
}

const FactionPolitics* PoliticsEngine::FindFactionConst(
    const PoliticsState& state, int32_t faction_id) {
  for (const auto& f : state.factions) {
    if (f.faction_id == faction_id) {
      return &f;
    }
  }
  return nullptr;
}

FactionPolitics* PoliticsEngine::FindFaction(PoliticsState& state, int32_t faction_id) {
  for (auto& f : state.factions) {
    if (f.faction_id == faction_id) {
      return &f;
    }
  }
  return nullptr;
}

const BlocRuntime* PoliticsEngine::FindBlocConst(const PoliticsState& state, int32_t bloc_id) {
  for (const auto& b : state.blocs) {
    if (b.bloc_id == bloc_id) {
      return &b;
    }
  }
  return nullptr;
}

BlocRuntime* PoliticsEngine::FindBloc(PoliticsState& state, int32_t bloc_id) {
  for (auto& b : state.blocs) {
    if (b.bloc_id == bloc_id) {
      return &b;
    }
  }
  return nullptr;
}

double PoliticsEngine::NextUnitRandom(PoliticsState& state) const {
  state.rng_counter += 1;
  const uint64_t h = SplitMix64(state.rng_seed ^ (state.rng_counter * 0x9E3779B97F4A7C15ULL));
  // 53-bit uniform double in [0, 1).
  return static_cast<double>(h >> 11U) * (1.0 / 9007199254740992.0);
}

std::array<double, 3> PoliticsEngine::ComputeBaselinePartyFavor(
    int32_t faction_id, FactionArchetype archetype) const {
  if (IsCorpAligned(faction_id, archetype)) {
    return {70.0, 22.0, 18.0}; // ProCorp high, Federalist & ProGang low
  }
  if (faction_id == kPoliticsScavFactionId) {
    return {5.0, 5.0, 15.0};
  }
  // Moderate street groups (Mox, Aldecaldos, Valentinos) have mid baseline with Federalists.
  if (faction_id == 11 || faction_id == 9 || faction_id == 3) {
    return {22.0, 45.0, 68.0};
  }
  return {18.0, 22.0, 68.0};
}

PoliticsState PoliticsEngine::CreateInitialState(
    uint64_t rng_seed,
    std::vector<FactionPolitics> initial_factions,
    std::vector<BlocRuntime> initial_blocs,
    std::vector<PairRelationState> initial_relations,
    std::vector<PactRecord> initial_pacts) const {
  PoliticsState st;
  st.rng_seed = rng_seed;
  st.factions = std::move(initial_factions);
  for (auto& f : st.factions) {
    if (f.original_display_name.empty()) {
      f.original_display_name = f.display_name;
    } else if (f.display_name.empty()) {
      f.display_name = f.original_display_name;
    }
    f.party_favor = ComputeBaselinePartyFavor(f.faction_id, f.archetype);
  }
  st.blocs = std::move(initial_blocs);

  // Normalize relations: faction_a < faction_b, NO Allied at game start, Scavs always Hostile.
  for (auto& r : initial_relations) {
    if (r.faction_a == r.faction_b) {
      continue;
    }
    if (r.faction_a > r.faction_b) {
      std::swap(r.faction_a, r.faction_b);
    }
    if (r.level == RelationLevel::Allied) {
      r.level = RelationLevel::Friendly;
    }
    if (r.faction_a == kPoliticsScavFactionId || r.faction_b == kPoliticsScavFactionId) {
      r.level = RelationLevel::Hostile;
    }
    st.relations.push_back(r);
  }

  for (auto& p : initial_pacts) {
    if (p.faction_a == p.faction_b) {
      continue;
    }
    if (p.faction_a > p.faction_b) {
      std::swap(p.faction_a, p.faction_b);
    }
    st.pacts.push_back(p);
  }

  st.city_hall.days_until_next_election = defs_.tunables.regular_election_interval_days;
  SeedIncumbentCityHall(st, FindCityPolicyDef(kStarterCityPolicyCode));
  return st;
}

PairRelationState* PoliticsEngine::FindOrCreateRelation(
    PoliticsState& state, int32_t faction_a, int32_t faction_b) const {
  if (faction_a == faction_b || faction_a <= 0 || faction_b <= 0) {
    return nullptr;
  }
  const int32_t lo = std::min(faction_a, faction_b);
  const int32_t hi = std::max(faction_a, faction_b);
  for (auto& r : state.relations) {
    if (r.faction_a == lo && r.faction_b == hi) {
      return &r;
    }
  }
  PairRelationState nr;
  nr.faction_a = lo;
  nr.faction_b = hi;
  nr.level = (lo == kPoliticsScavFactionId || hi == kPoliticsScavFactionId) ? RelationLevel::Hostile
                                                                            : RelationLevel::Neutral;
  state.relations.push_back(nr);
  return &state.relations.back();
}

RelationLevel PoliticsEngine::GetRelation(
    const PoliticsState& state, int32_t faction_a, int32_t faction_b) const {
  if (faction_a == faction_b) {
    return RelationLevel::Allied;
  }
  if (faction_a == kPoliticsScavFactionId || faction_b == kPoliticsScavFactionId) {
    return RelationLevel::Hostile;
  }
  const int32_t lo = std::min(faction_a, faction_b);
  const int32_t hi = std::max(faction_a, faction_b);
  for (const auto& r : state.relations) {
    if (r.faction_a == lo && r.faction_b == hi) {
      return r.level;
    }
  }
  return RelationLevel::Neutral;
}

bool PoliticsEngine::AreRivals(
    const PoliticsState& state, int32_t faction_a, int32_t faction_b) const {
  const int32_t lo = std::min(faction_a, faction_b);
  const int32_t hi = std::max(faction_a, faction_b);
  for (const auto& r : state.relations) {
    if (r.faction_a == lo && r.faction_b == hi) {
      return r.rivalry;
    }
  }
  return false;
}

bool PoliticsEngine::HasActivePact(
    const PoliticsState& state, int32_t faction_a, int32_t faction_b) const {
  if (faction_a == kPoliticsScavFactionId || faction_b == kPoliticsScavFactionId) {
    return false;
  }
  const int32_t lo = std::min(faction_a, faction_b);
  const int32_t hi = std::max(faction_a, faction_b);
  for (const auto& p : state.pacts) {
    if (p.active && p.faction_a == lo && p.faction_b == hi) {
      return true;
    }
  }
  return false;
}

bool PoliticsEngine::AreAtWar(
    const PoliticsState& state, int32_t faction_a, int32_t faction_b) const {
  if (faction_a == faction_b) {
    return false;
  }
  if (faction_a == kPoliticsScavFactionId || faction_b == kPoliticsScavFactionId) {
    return true; // Scavs are perpetually at war with everyone.
  }
  for (const auto& w : state.wars) {
    if (!w.active) {
      continue;
    }
    const bool a_att = (w.attacker_faction_id == faction_a) ||
                       (std::find(w.attacker_allies.begin(), w.attacker_allies.end(), faction_a) !=
                        w.attacker_allies.end());
    const bool b_att = (w.attacker_faction_id == faction_b) ||
                       (std::find(w.attacker_allies.begin(), w.attacker_allies.end(), faction_b) !=
                        w.attacker_allies.end());
    const bool a_def = (w.defender_faction_id == faction_a) ||
                       (std::find(w.defender_allies.begin(), w.defender_allies.end(), faction_a) !=
                        w.defender_allies.end());
    const bool b_def = (w.defender_faction_id == faction_b) ||
                       (std::find(w.defender_allies.begin(), w.defender_allies.end(), faction_b) !=
                        w.defender_allies.end());
    if ((a_att && b_def) || (b_att && a_def)) {
      return true;
    }
  }
  return false;
}

bool PoliticsEngine::HasAnyActiveExternalWar(
    const PoliticsState& state, int32_t faction_id) const {
  for (const auto& w : state.wars) {
    if (!w.active) {
      continue;
    }
    if (w.attacker_faction_id == faction_id || w.defender_faction_id == faction_id ||
        std::find(w.attacker_allies.begin(), w.attacker_allies.end(), faction_id) !=
            w.attacker_allies.end() ||
        std::find(w.defender_allies.begin(), w.defender_allies.end(), faction_id) !=
            w.defender_allies.end()) {
      return true;
    }
  }
  return false;
}

WarRecord* PoliticsEngine::FindActiveWar(
    PoliticsState& state, int32_t faction_a, int32_t faction_b) const {
  if (faction_a == faction_b || faction_a <= 0 || faction_b <= 0 ||
      faction_a == kPoliticsScavFactionId || faction_b == kPoliticsScavFactionId) {
    return nullptr;
  }
  for (auto& w : state.wars) {
    if (!w.active) {
      continue;
    }
    const bool direct = (w.attacker_faction_id == faction_a && w.defender_faction_id == faction_b) ||
                        (w.attacker_faction_id == faction_b && w.defender_faction_id == faction_a);
    if (direct) {
      return &w;
    }
  }
  return nullptr;
}

int32_t PoliticsEngine::CountSharedEnemies(
    const PoliticsState& state, int32_t faction_a, int32_t faction_b) const {
  int32_t count = 0;
  for (const auto& f : state.factions) {
    const int32_t other = f.faction_id;
    if (other == faction_a || other == faction_b || other == kPoliticsScavFactionId) {
      continue; // Scavs are perpetually hostile to everyone and are not a diplomatic bloc.
    }
    if (AreAtWar(state, faction_a, other) && AreAtWar(state, faction_b, other)) {
      count = std::min(count + 1, defs_.tunables.diplomacy_max_shared_enemies);
    }
  }
  return count;
}

double PoliticsEngine::DiplomacyPowerScore(
    int32_t proposer_power, int32_t target_power) const {
  const double proposer = static_cast<double>(std::max(1, proposer_power));
  const double target = static_cast<double>(std::max(1, target_power));
  const double ratio = target / proposer;
  if (ratio > 1.0) {
    return -std::min(
        defs_.tunables.diplomacy_relative_power_penalty_cap, (ratio - 1.0) * 20.0);
  }
  return std::min(
      defs_.tunables.diplomacy_relative_power_bonus_cap, (1.0 - ratio) * 15.0);
}

double PoliticsEngine::RelationDiplomacyScore(RelationLevel level) const {
  switch (level) {
    case RelationLevel::Hostile:
      return defs_.tunables.diplomacy_hostile_relation_score;
    case RelationLevel::Neutral:
      return defs_.tunables.diplomacy_neutral_relation_score;
    case RelationLevel::Friendly:
      return defs_.tunables.diplomacy_friendly_relation_score;
    case RelationLevel::Allied:
      return defs_.tunables.diplomacy_allied_relation_score;
  }
  return 0.0;
}

PactRecord& PoliticsEngine::UpsertActivePact(
    PoliticsState& state,
    int32_t faction_a,
    int32_t faction_b,
    PactOrigin origin,
    int32_t duration_days) const {
  const int32_t lo = std::min(faction_a, faction_b);
  const int32_t hi = std::max(faction_a, faction_b);
  const int32_t end_day = state.current_day_index + duration_days;
  for (auto& p : state.pacts) {
    if (p.active && p.faction_a == lo && p.faction_b == hi) {
      p.origin = origin;
      p.end_day = std::max(p.end_day, end_day);
      return p;
    }
  }
  state.pacts.push_back(PactRecord{
      lo,
      hi,
      origin,
      state.current_day_index,
      end_day,
      true,
  });
  return state.pacts.back();
}

int32_t PoliticsEngine::ComputeFactionTotalInfluence(
    const PoliticsState& state,
    int32_t faction_id,
    const PoliticsExternalContext& ctx) const {
  int32_t total = 0;
  for (const auto& [nid, ctrl] : ctx.node_controller) {
    if (ctrl != faction_id) {
      continue;
    }
    const auto it = ctx.node_influence.find(nid);
    total += (it != ctx.node_influence.end()) ? it->second : 1;
  }
  for (const auto& b : state.blocs) {
    if (b.faction_id == faction_id) {
      total += std::max(1, static_cast<int32_t>(std::llround(b.base_daily_influence)));
    }
  }
  return total;
}

int32_t PoliticsEngine::ComputeBlocInfluence(
    const PoliticsState& state,
    int32_t bloc_id,
    const PoliticsExternalContext& ctx) const {
  const auto* bloc = FindBlocConst(state, bloc_id);
  if (bloc == nullptr) {
    return 0;
  }
  int32_t total = std::max(1, static_cast<int32_t>(std::llround(bloc->base_daily_influence)));
  for (const auto& [nid, bid] : ctx.node_bloc) {
    if (bid != bloc_id) {
      continue;
    }
    const auto ctrl_it = ctx.node_controller.find(nid);
    if (ctrl_it != ctx.node_controller.end() && ctrl_it->second == bloc->faction_id) {
      const auto inf_it = ctx.node_influence.find(nid);
      total += (inf_it != ctx.node_influence.end()) ? inf_it->second : 1;
    }
  }
  return total;
}

double PoliticsEngine::ComputeWarSupport(
    const PoliticsState& state,
    int32_t faction_id,
    const PoliticsExternalContext& ctx) const {
  const auto* fac = FindFactionConst(state, faction_id);
  if (fac == nullptr) {
    return 50.0;
  }
  double weighted_sum = 0.0;
  double total_weight = 0.0;
  for (const auto& b : state.blocs) {
    if (b.faction_id != faction_id) {
      continue;
    }
    if (fac->civil_war_active && b.civil_war_side == CivilWarSide::Dissenters) {
      continue; // Dissenters walked out; Loyalists determine parent war support.
    }
    const double w = static_cast<double>(std::max(1, ComputeBlocInfluence(state, b.bloc_id, ctx)));
    weighted_sum += b.satisfaction * w;
    total_weight += w;
  }
  if (total_weight <= 0.0) {
    return 50.0;
  }
  double support = weighted_sum / total_weight;
  // Two-front war drag while fighting both civil war and an external war simultaneously.
  if (fac->civil_war_active && HasAnyActiveExternalWar(state, faction_id)) {
    support += defs_.tunables.two_front_war_drag;
  }
  return std::clamp(support, 0.0, 100.0);
}

double PoliticsEngine::ComputeWarSupportThreshold(
    const PoliticsState& state,
    int32_t faction_id) const {
  const auto mods = BuildEffectiveModifiersForFaction(state, faction_id);
  return std::clamp(
      EvaluateModifier(
          ModifierTarget::WarSupportThreshold,
          defs_.tunables.default_war_support_peace_threshold,
          mods,
          5.0),
      5.0,
      85.0);
}

bool PoliticsEngine::MustSueForPeace(
    const PoliticsState& state,
    int32_t faction_id,
    const PoliticsExternalContext& ctx) const {
  return ComputeWarSupport(state, faction_id, ctx) < ComputeWarSupportThreshold(state, faction_id);
}

std::vector<ModifierEntry> PoliticsEngine::BuildEffectiveModifiersForFaction(
    const PoliticsState& state, int32_t faction_id) const {
  std::vector<ModifierEntry> out;
  const auto* fac = FindFactionConst(state, faction_id);
  if (fac == nullptr) {
    return out;
  }

  // 1. Active policy option modifiers.
  for (const auto& [slot, opt_code] : fac->active_policies) {
    const auto* opt = FindPolicyOption(opt_code);
    if (opt != nullptr) {
      out.insert(out.end(), opt->modifiers.begin(), opt->modifiers.end());
    }
  }

  // 2. Seated Mayoral base party aura (softened ±5%) & Active City Policies (nulled while vacant).
  if (!state.city_hall.mayor_vacant) {
    const bool corp = IsCorpAligned(faction_id, fac->archetype);
    const bool gang = IsGangAligned(faction_id, fac->archetype);
    switch (state.city_hall.seated_party) {
      case CityParty::ProCorp:
        if (corp) {
          out.push_back({ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 0.95});
          out.push_back({ModifierTarget::PillarInfluenceOutput, ModifierOp::Mul, 1.05});
        } else if (gang) {
          out.push_back({ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 1.05});
        }
        break;
      case CityParty::Federalist:
        out.push_back({ModifierTarget::NodeLoyaltyResist, ModifierOp::Add, 1.5});
        if (corp) {
          out.push_back({ModifierTarget::PillarEconomyOutput, ModifierOp::Mul, 0.97});
        }
        if (gang) {
          out.push_back({ModifierTarget::PillarInfluenceOutput, ModifierOp::Mul, 0.97});
        }
        break;
      case CityParty::ProGang:
        if (gang) {
          out.push_back({ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 0.95});
          out.push_back({ModifierTarget::PillarEconomyOutput, ModifierOp::Mul, 1.05});
        } else if (corp) {
          out.push_back({ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 1.05});
        }
        break;
    }

    // 2b. Active City Policies (3 slots, max 1 per category).
    for (const auto& ap : state.city_hall.active_city_policies) {
      const auto* def = FindCityPolicyDef(ap.policy_code);
      if (def == nullptr) {
        continue;
      }
      for (const auto& sm : def->modifiers) {
        if (MatchesCityPolicyScope(state, faction_id, fac->archetype, sm.scope)) {
          out.push_back(sm.modifier);
        }
      }
    }
  }

  // 3. Civil war penalties & Rally-Against-the-Outsider Homeland Resolve.
  if (fac->leadership_state == LeadershipState::InternalWar) {
    out.push_back({ModifierTarget::PillarEconomyOutput, ModifierOp::Mul,
                   defs_.tunables.internal_war_economy_mul});
    out.push_back({ModifierTarget::PillarMilitaryStrength, ModifierOp::Mul,
                   defs_.tunables.internal_war_military_mul});
    if (fac->homeland_resolve_active) {
      out.push_back({ModifierTarget::NodeStrength, ModifierOp::Mul,
                     1.0 + defs_.tunables.homeland_resolve_defense_bonus});
      out.push_back({ModifierTarget::NodeLoyaltyResist, ModifierOp::Mul,
                     1.0 + defs_.tunables.homeland_resolve_defense_bonus});
    }
  }

  // 4. Discovered political assassination influence gain penalty.
  if (fac->assassination_penalty_days_remaining > 0) {
    out.push_back({ModifierTarget::PillarInfluenceOutput, ModifierOp::Mul,
                   defs_.tunables.discovered_assassination_influence_mul});
  }

  return out;
}

bool PoliticsEngine::RenameFaction(
    PoliticsState& state,
    int32_t faction_id,
    const std::string& new_display_name,
    int32_t game_seconds,
    std::vector<PoliticsEvent>& out_events) const {
  if (new_display_name.empty()) {
    return false;
  }
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr) {
    return false;
  }
  fac->original_display_name = new_display_name;
  if (fac->civil_war_active) {
    fac->display_name = new_display_name + " Loyalists";
    fac->dissenter_display_name = new_display_name + " Dissenters";
  } else {
    fac->display_name = new_display_name;
  }
  out_events.push_back(PoliticsEvent{
      PoliticsEventType::FactionRenamed,
      game_seconds,
      faction_id,
      0,
      0,
      0,
  });
  return true;
}

PoliticsActionResult PoliticsEngine::AdoptPolicy(
    PoliticsState& state,
    int32_t faction_id,
    const std::string& option_code,
    int32_t game_seconds) const {
  PoliticsActionResult res;
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr) {
    res.error = "unknown faction_id";
    return res;
  }
  if (fac->leadership_state == LeadershipState::InternalWar) {
    res.error = "cannot adopt policy during internal war";
    return res;
  }
  const auto* opt = FindPolicyOption(option_code);
  if (opt == nullptr) {
    res.error = "unknown policy option_code";
    return res;
  }
  if (!opt->allowed_archetypes.empty() &&
      std::find(opt->allowed_archetypes.begin(), opt->allowed_archetypes.end(), fac->archetype) ==
          opt->allowed_archetypes.end()) {
    res.error = "policy option restricted for faction archetype";
    return res;
  }

  const auto cd_it = fac->policy_adopted_day.find(opt->slot_code);
  if (cd_it != fac->policy_adopted_day.end() &&
      (state.current_day_index - cd_it->second) < opt->cooldown_days) {
    res.error = "policy slot is on cooldown";
    return res;
  }
  if (fac->political_influence < opt->adoption_cost) {
    res.error = "insufficient political influence";
    return res;
  }

  fac->political_influence -= opt->adoption_cost;
  fac->active_policies[opt->slot_code] = opt->option_code;
  fac->policy_adopted_day[opt->slot_code] = state.current_day_index;

  // Shift bloc satisfaction immediately from preference weights (-2..+2).
  for (auto& b : state.blocs) {
    if (b.faction_id != faction_id) {
      continue;
    }
    const auto pit = b.policy_preferences.find(opt->option_code);
    if (pit != b.policy_preferences.end()) {
      b.satisfaction = std::clamp(b.satisfaction + static_cast<double>(pit->second) * 4.0, 0.0, 100.0);
    }
  }

  res.ok = true;
  res.events.push_back(PoliticsEvent{
      PoliticsEventType::PolicyAdopted,
      game_seconds,
      faction_id,
      0,
      0,
      static_cast<int64_t>(std::llround(opt->adoption_cost)),
  });
  return res;
}

PoliticsActionResult PoliticsEngine::ChangeGovernment(
    PoliticsState& state,
    int32_t faction_id,
    GovernmentModel new_gov,
    const std::vector<int32_t>& supporting_bloc_ids,
    const PoliticsExternalContext& ctx,
    int32_t game_seconds) const {
  PoliticsActionResult res;
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr) {
    res.error = "unknown faction_id";
    return res;
  }
  if (fac->archetype == FactionArchetype::Special) {
    res.error = "scav cells cannot change government";
    return res;
  }
  if (fac->leadership_state == LeadershipState::InternalWar) {
    res.error = "cannot change government during internal war";
    return res;
  }

  const int32_t total_inf = ComputeFactionTotalInfluence(state, faction_id, ctx);
  int32_t support_inf = 0;
  for (int32_t bid : supporting_bloc_ids) {
    const auto* b = FindBlocConst(state, bid);
    if (b != nullptr && b->faction_id == faction_id) {
      support_inf += ComputeBlocInfluence(state, bid, ctx);
    }
  }
  if (total_inf <= 0 || support_inf * 2 < total_inf) {
    res.error = "changing government requires supporting blocs with >= 50% faction influence";
    return res;
  }

  fac->government = new_gov;
  const LeadershipState old_ls = fac->leadership_state;
  fac->leadership_state = LeadershipState::Tension;

  res.ok = true;
  res.events.push_back(PoliticsEvent{
      PoliticsEventType::GovernmentChanged,
      game_seconds,
      faction_id,
      static_cast<int32_t>(new_gov),
      0,
      0,
  });
  if (old_ls != LeadershipState::Tension) {
    res.events.push_back(PoliticsEvent{
        PoliticsEventType::LeadershipStateChanged,
        game_seconds,
        faction_id,
        static_cast<int32_t>(old_ls),
        static_cast<int32_t>(LeadershipState::Tension),
        0,
    });
  }
  return res;
}

bool PoliticsEngine::SetRelation(
    PoliticsState& state,
    int32_t faction_a,
    int32_t faction_b,
    RelationLevel new_level,
    int32_t game_seconds,
    std::vector<PoliticsEvent>& out_events) const {
  if (faction_a == faction_b || faction_a <= 0 || faction_b <= 0) {
    return false;
  }
  if (faction_a == kPoliticsScavFactionId || faction_b == kPoliticsScavFactionId) {
    return false; // Scavs stay perpetually Hostile.
  }
  auto* rel = FindOrCreateRelation(state, faction_a, faction_b);
  if (rel == nullptr) {
    return false;
  }
  if (rel->level == new_level) {
    return true;
  }
  const auto old_level = rel->level;
  rel->level = new_level;
  out_events.push_back(PoliticsEvent{
      PoliticsEventType::RelationChanged,
      game_seconds,
      rel->faction_a,
      rel->faction_b,
      static_cast<int32_t>(new_level),
      static_cast<int32_t>(old_level),
  });
  return true;
}

PoliticsActionResult PoliticsEngine::BreakNonAggressionPact(
    PoliticsState& state,
    int32_t breaker_faction_id,
    int32_t other_faction_id,
    int32_t game_seconds) const {
  PoliticsActionResult res;
  auto* breaker = FindFaction(state, breaker_faction_id);
  if (breaker == nullptr) {
    res.error = "unknown breaker_faction_id";
    return res;
  }
  const int32_t lo = std::min(breaker_faction_id, other_faction_id);
  const int32_t hi = std::max(breaker_faction_id, other_faction_id);

  PactRecord* found = nullptr;
  for (auto& p : state.pacts) {
    if (p.active && p.faction_a == lo && p.faction_b == hi) {
      found = &p;
      break;
    }
  }
  if (found == nullptr) {
    res.error = "no active non-aggression pact";
    return res;
  }

  found->active = false;
  breaker->political_influence =
      std::max(0.0, breaker->political_influence - defs_.tunables.pact_break_influence_cost);
  breaker->coalition_heat += 20.0;

  // Breaking a pact also cools the relation: an alliance falls back to Friendly,
  // a normal pact falls back to Neutral. This keeps the Hub's relation label and
  // its available actions consistent after a break.
  const RelationLevel rel_level = GetRelation(state, breaker_faction_id, other_faction_id);
  if (rel_level == RelationLevel::Allied) {
    SetRelation(state, breaker_faction_id, other_faction_id, RelationLevel::Friendly, game_seconds,
                res.events);
  } else if (rel_level == RelationLevel::Friendly) {
    SetRelation(state, breaker_faction_id, other_faction_id, RelationLevel::Neutral, game_seconds,
                res.events);
  }

  // Dovish / lower-satisfaction blocs lose satisfaction when leadership breaks a pact.
  for (auto& b : state.blocs) {
    if (b.faction_id == breaker_faction_id && b.satisfaction < 70.0) {
      b.satisfaction = std::clamp(
          b.satisfaction + defs_.tunables.pact_break_dovish_satisfaction_hit, 0.0, 100.0);
    }
  }

  res.ok = true;
  res.events.push_back(PoliticsEvent{
      PoliticsEventType::NonAggressionPactBroken,
      game_seconds,
      breaker_faction_id,
      other_faction_id,
      0,
      static_cast<int64_t>(std::llround(defs_.tunables.pact_break_influence_cost)),
  });
  return res;
}

DiplomacyActionResult PoliticsEngine::ProposeNonAggressionPact(
    PoliticsState& state,
    int32_t proposer_faction_id,
    int32_t target_faction_id,
    double influence_offer,
    int64_t eddies_offer,
    const PoliticsExternalContext& ctx,
    int32_t game_seconds) const {
  DiplomacyActionResult res;
  if (proposer_faction_id == target_faction_id) {
    res.error = "cannot propose a pact to self";
    return res;
  }
  auto* proposer = FindFaction(state, proposer_faction_id);
  auto* target = FindFaction(state, target_faction_id);
  if (proposer == nullptr || target == nullptr) {
    res.error = "unknown proposer or target faction";
    return res;
  }
  if (target_faction_id == kPoliticsScavFactionId || target->archetype == FactionArchetype::Special) {
    res.error = "Scavengers do not negotiate pacts";
    return res;
  }
  if (target->kind != FactionKind::Territorial) {
    res.error = "only territorial factions sign non-aggression pacts";
    return res;
  }
  if (AreAtWar(state, proposer_faction_id, target_faction_id)) {
    res.error = "factions are at war; propose peace first";
    return res;
  }
  if (HasActivePact(state, proposer_faction_id, target_faction_id)) {
    res.error = "a non-aggression pact is already active";
    return res;
  }
  const RelationLevel relation = GetRelation(state, proposer_faction_id, target_faction_id);
  if (relation == RelationLevel::Allied) {
    res.error = "factions are already allied";
    return res;
  }
  if (influence_offer < 0.0 || eddies_offer < 0) {
    res.error = "goodwill offers cannot be negative";
    return res;
  }
  if (influence_offer > proposer->political_influence) {
    res.error = "not enough political influence for the goodwill offer";
    return res;
  }

  const bool rivals = AreRivals(state, proposer_faction_id, target_faction_id);
  res.shared_enemies = CountSharedEnemies(state, proposer_faction_id, target_faction_id);
  const int32_t proposer_power =
      ComputeFactionTotalInfluence(state, proposer_faction_id, ctx);
  const int32_t target_power = ComputeFactionTotalInfluence(state, target_faction_id, ctx);

  double score = RelationDiplomacyScore(relation);
  if (rivals) {
    score -= defs_.tunables.diplomacy_rivalry_penalty;
  }
  score += static_cast<double>(res.shared_enemies) * defs_.tunables.diplomacy_shared_enemy_bonus;
  score += DiplomacyPowerScore(proposer_power, target_power);
  score += influence_offer * defs_.tunables.diplomacy_influence_offer_weight;
  if (defs_.tunables.diplomacy_eddies_per_acceptance_point > 0.0) {
    score += std::min(
        defs_.tunables.diplomacy_max_offer_points,
        static_cast<double>(eddies_offer) / defs_.tunables.diplomacy_eddies_per_acceptance_point);
  }

  res.ok = true;
  res.acceptance_score = score;
  res.acceptance_threshold = defs_.tunables.diplomacy_pact_accept_threshold;
  res.relation_after = relation;
  if (score < res.acceptance_threshold) {
    if (rivals) {
      res.refusal = "our rivalry runs too deep for a pact";
    } else if (relation == RelationLevel::Hostile) {
      res.refusal = "hostility is too fresh; a larger goodwill offer may change our mind";
    } else if (target_power > proposer_power * 5 / 4) {
      res.refusal = "they see no need for a pact with a weaker faction";
    } else {
      res.refusal = "the offer does not offset the risk";
    }
    return res;
  }

  if (influence_offer > 0.0) {
    proposer->political_influence =
        std::max(0.0, proposer->political_influence - influence_offer);
    target->political_influence += influence_offer;
  }

  // A signed pact improves the relation one step toward Friendly.
  RelationLevel improved = relation;
  if (relation == RelationLevel::Hostile) {
    improved = RelationLevel::Neutral;
  } else if (relation == RelationLevel::Neutral) {
    improved = RelationLevel::Friendly;
  }
  SetRelation(state, proposer_faction_id, target_faction_id, improved, game_seconds, res.events);

  const int32_t duration_days = defs_.tunables.diplomacy_pact_duration_days;
  const auto& pact = UpsertActivePact(
      state, proposer_faction_id, target_faction_id, PactOrigin::Deal, duration_days);
  res.events.push_back(PoliticsEvent{
      PoliticsEventType::NonAggressionPactStarted,
      game_seconds,
      pact.faction_a,
      pact.faction_b,
      static_cast<int32_t>(PactOrigin::Deal),
      duration_days,
  });

  res.accepted = true;
  res.duration_days = duration_days;
  res.influence_cost = influence_offer;
  res.eddies_cost = eddies_offer;
  res.relation_after = GetRelation(state, proposer_faction_id, target_faction_id);
  return res;
}

DiplomacyActionResult PoliticsEngine::ProposePeace(
    PoliticsState& state,
    int32_t proposer_faction_id,
    int32_t target_faction_id,
    int64_t reparations_offer,
    const PoliticsExternalContext& ctx,
    int32_t game_seconds) const {
  DiplomacyActionResult res;
  if (proposer_faction_id == target_faction_id) {
    res.error = "cannot propose peace to self";
    return res;
  }
  auto* proposer = FindFaction(state, proposer_faction_id);
  auto* target = FindFaction(state, target_faction_id);
  if (proposer == nullptr || target == nullptr) {
    res.error = "unknown proposer or target faction";
    return res;
  }
  if (proposer_faction_id == kPoliticsScavFactionId || target_faction_id == kPoliticsScavFactionId) {
    res.error = "Scavengers do not negotiate ceasefires";
    return res;
  }
  WarRecord* war = FindActiveWar(state, proposer_faction_id, target_faction_id);
  if (war == nullptr) {
    res.error = "no active war with that faction";
    return res;
  }
  if (reparations_offer < 0) {
    res.error = "reparations cannot be negative";
    return res;
  }

  const double proposer_support = ComputeWarSupport(state, proposer_faction_id, ctx);
  const double target_support = ComputeWarSupport(state, target_faction_id, ctx);
  const bool target_must_sue = MustSueForPeace(state, target_faction_id, ctx);
  const int32_t war_days = std::max(0, state.current_day_index - war->start_day);

  int32_t proposer_goals = 0;
  int32_t target_goals = 0;
  for (const auto& goal : war->war_goals) {
    const auto ctrl = ctx.node_controller.find(goal.node_id);
    if (ctrl == ctx.node_controller.end()) {
      continue;
    }
    if (goal.claimant_faction_id == proposer_faction_id) {
      if (ctrl->second == proposer_faction_id) {
        ++proposer_goals;
      } else if (ctrl->second == target_faction_id) {
        ++target_goals; // The defender denied the attacker's war goal.
      }
    } else if (goal.claimant_faction_id == target_faction_id) {
      if (ctrl->second == target_faction_id) {
        ++target_goals;
      } else if (ctrl->second == proposer_faction_id) {
        ++proposer_goals;
      }
    }
  }
  const double goal_balance = war->war_goals.empty()
      ? 0.0
      : static_cast<double>(proposer_goals - target_goals) /
            static_cast<double>(war->war_goals.size());

  double score =
      (proposer_support - target_support) * defs_.tunables.diplomacy_peace_support_weight;
  score += goal_balance * defs_.tunables.diplomacy_peace_goal_weight;
  score += static_cast<double>(
               std::min(war_days, defs_.tunables.diplomacy_peace_duration_bonus_days_cap)) *
      defs_.tunables.diplomacy_peace_duration_bonus_per_day;
  if (target_must_sue) {
    score += defs_.tunables.diplomacy_peace_exhaustion_bonus;
  }
  if (defs_.tunables.diplomacy_eddies_per_acceptance_point > 0.0) {
    score += std::min(
        defs_.tunables.diplomacy_max_offer_points,
        static_cast<double>(reparations_offer) /
            defs_.tunables.diplomacy_eddies_per_acceptance_point);
  }

  res.ok = true;
  res.acceptance_score = score;
  res.acceptance_threshold = 0.0;
  res.relation_after = GetRelation(state, proposer_faction_id, target_faction_id);
  if (!target_must_sue && score < res.acceptance_threshold) {
    if (target_support > proposer_support || target_goals > proposer_goals) {
      res.refusal = "we still hold the upper hand";
    } else {
      res.refusal = "the terms do not compensate us for the war";
    }
    return res;
  }

  war->active = false;
  war->end_day = state.current_day_index;
  SetRelation(
      state, proposer_faction_id, target_faction_id, RelationLevel::Neutral, game_seconds,
      res.events);

  const int32_t duration_days = defs_.tunables.diplomacy_peace_truce_days;
  const auto& pact = UpsertActivePact(
      state, proposer_faction_id, target_faction_id, PactOrigin::Peace, duration_days);
  res.events.push_back(PoliticsEvent{
      PoliticsEventType::WarPeaceSettled,
      game_seconds,
      war->war_id,
      proposer_faction_id,
      target_faction_id,
      0,
  });
  res.events.push_back(PoliticsEvent{
      PoliticsEventType::NonAggressionPactStarted,
      game_seconds,
      pact.faction_a,
      pact.faction_b,
      static_cast<int32_t>(PactOrigin::Peace),
      duration_days,
  });

  res.accepted = true;
  res.duration_days = duration_days;
  res.eddies_cost = reparations_offer;
  res.relation_after = RelationLevel::Neutral;
  return res;
}

DiplomacyActionResult PoliticsEngine::ProposeAlliance(
    PoliticsState& state,
    int32_t proposer_faction_id,
    int32_t target_faction_id,
    const PoliticsExternalContext& ctx,
    int32_t game_seconds) const {
  DiplomacyActionResult res;
  if (proposer_faction_id == target_faction_id) {
    res.error = "cannot ally with self";
    return res;
  }
  auto* proposer = FindFaction(state, proposer_faction_id);
  auto* target = FindFaction(state, target_faction_id);
  if (proposer == nullptr || target == nullptr) {
    res.error = "unknown proposer or target faction";
    return res;
  }
  if (target_faction_id == kPoliticsScavFactionId || target->archetype == FactionArchetype::Special) {
    res.error = "Scavengers do not negotiate alliances";
    return res;
  }
  if (target->kind != FactionKind::Territorial) {
    res.error = "only territorial factions sign alliances";
    return res;
  }
  if (AreAtWar(state, proposer_faction_id, target_faction_id)) {
    res.error = "factions are at war; propose peace first";
    return res;
  }
  if (AreRivals(state, proposer_faction_id, target_faction_id)) {
    res.error = "rivals cannot ally";
    return res;
  }

  const RelationLevel relation = GetRelation(state, proposer_faction_id, target_faction_id);
  if (relation == RelationLevel::Allied) {
    res.error = "factions are already allied";
    return res;
  }
  const bool has_pact = HasActivePact(state, proposer_faction_id, target_faction_id);
  if (relation == RelationLevel::Hostile) {
    res.error = "alliances require Friendly relations or an active pact";
    return res;
  }
  if (relation == RelationLevel::Neutral && !has_pact) {
    res.error = "alliances require Friendly relations or an active pact";
    return res;
  }

  res.shared_enemies = CountSharedEnemies(state, proposer_faction_id, target_faction_id);
  const int32_t proposer_power =
      ComputeFactionTotalInfluence(state, proposer_faction_id, ctx);
  const int32_t target_power = ComputeFactionTotalInfluence(state, target_faction_id, ctx);

  double score = relation == RelationLevel::Friendly
      ? defs_.tunables.diplomacy_friendly_relation_score
      : defs_.tunables.diplomacy_pact_relation_score;
  score += static_cast<double>(res.shared_enemies) * defs_.tunables.diplomacy_shared_enemy_bonus;
  score += DiplomacyPowerScore(proposer_power, target_power);
  if (HasAnyActiveExternalWar(state, target_faction_id) &&
      MustSueForPeace(state, target_faction_id, ctx)) {
    score += defs_.tunables.diplomacy_alliance_exhaustion_bonus;
  }

  res.ok = true;
  res.acceptance_score = score;
  res.acceptance_threshold = defs_.tunables.diplomacy_alliance_accept_threshold;
  res.relation_after = relation;
  if (score < res.acceptance_threshold) {
    res.refusal = relation == RelationLevel::Neutral
        ? "an alliance needs Friendly relations, not just a pact"
        : "they are not ready for a military alliance";
    return res;
  }

  SetRelation(
      state, proposer_faction_id, target_faction_id, RelationLevel::Allied, game_seconds,
      res.events);
  const int32_t duration_days = defs_.tunables.diplomacy_alliance_pact_days;
  const auto& pact = UpsertActivePact(
      state, proposer_faction_id, target_faction_id, PactOrigin::Deal, duration_days);
  res.events.push_back(PoliticsEvent{
      PoliticsEventType::NonAggressionPactStarted,
      game_seconds,
      pact.faction_a,
      pact.faction_b,
      static_cast<int32_t>(PactOrigin::Deal),
      duration_days,
  });

  res.accepted = true;
  res.duration_days = duration_days;
  res.relation_after = RelationLevel::Allied;
  return res;
}

PoliticsActionResult PoliticsEngine::DeclareWar(
    PoliticsState& state,
    int32_t attacker_faction_id,
    int32_t defender_faction_id,
    std::vector<WarGoal> war_goals,
    bool is_ai_opportunist,
    const PoliticsExternalContext& ctx,
    int32_t game_seconds) const {
  PoliticsActionResult res;
  if (attacker_faction_id == defender_faction_id) {
    res.error = "cannot declare war on self";
    return res;
  }
  auto* att = FindFaction(state, attacker_faction_id);
  auto* def = FindFaction(state, defender_faction_id);
  if (att == nullptr || def == nullptr) {
    res.error = "unknown attacker or defender faction";
    return res;
  }
  if (att->leadership_state == LeadershipState::InternalWar) {
    res.error = "faction in internal war cannot declare offensive external wars";
    return res;
  }
  if (HasActivePact(state, attacker_faction_id, defender_faction_id)) {
    res.error = "blocked by active non-aggression pact";
    return res;
  }
  if (AreAtWar(state, attacker_faction_id, defender_faction_id)) {
    res.error = "factions are already at war";
    return res;
  }

  // Layer 1 anti-steamroll: 72-hour mobilization delay for AI opportunists targeting
  // a faction currently in internal_war.
  bool vulture_war = false;
  if (def->leadership_state == LeadershipState::InternalWar) {
    if (is_ai_opportunist &&
        def->civil_war_hours_elapsed < defs_.tunables.external_mobilization_delay_hours) {
      res.error = "external AI mobilization window (72h) has not elapsed since internal war began";
      return res;
    }

    // Check if attacker already holds a legal title on any declared war goal.
    bool has_legal_title_claim = false;
    for (const auto& wg : war_goals) {
      const auto tit = ctx.node_title.find(wg.node_id);
      if (tit != ctx.node_title.end() && tit->second == attacker_faction_id) {
        has_legal_title_claim = true;
        break;
      }
    }
    vulture_war = !has_legal_title_claim;

    // Layer 2 anti-steamroll: "Rally Against the Outsider" activates Homeland Resolve
    // and pushes moderate internal blocs toward reconciliation.
    def->homeland_resolve_active = true;
    for (auto& b : state.blocs) {
      if (b.faction_id == defender_faction_id && b.satisfaction >= 25.0) {
        b.satisfaction = std::clamp(
            b.satisfaction + defs_.tunables.reconciliation_pressure_on_external_attack,
            0.0,
            100.0);
      }
    }

    // Layer 3 anti-steamroll: 2x vulture coalition backlash against attacker.
    if (vulture_war) {
      att->coalition_heat += 25.0 * defs_.tunables.vulture_coalition_drift_mul;
    }
  }

  WarRecord w;
  w.war_id = state.next_war_id++;
  w.attacker_faction_id = attacker_faction_id;
  w.defender_faction_id = defender_faction_id;
  w.start_day = state.current_day_index;
  w.active = true;
  w.is_opportunistic_vulture = vulture_war;
  w.war_goals = std::move(war_goals);

  // Military alliances: allies MUST join defensive wars automatically.
  for (const auto& f : state.factions) {
    if (f.faction_id == attacker_faction_id || f.faction_id == defender_faction_id) {
      continue;
    }
    if (GetRelation(state, f.faction_id, defender_faction_id) == RelationLevel::Allied &&
        !HasActivePact(state, f.faction_id, attacker_faction_id)) {
      w.defender_allies.push_back(f.faction_id);
    }
  }

  state.wars.push_back(w);
  SetRelation(state, attacker_faction_id, defender_faction_id, RelationLevel::Hostile, game_seconds,
              res.events);

  res.ok = true;
  res.id = w.war_id;
  res.events.push_back(PoliticsEvent{
      PoliticsEventType::WarDeclared,
      game_seconds,
      w.war_id,
      attacker_faction_id,
      defender_faction_id,
      vulture_war ? 1 : 0,
  });
  return res;
}

PeaceSettlementPlan PoliticsEngine::ComputeAndSettlePeace(
    PoliticsState& state,
    int32_t war_id,
    int32_t winner_faction_id,
    const PoliticsExternalContext& ctx,
    int32_t game_seconds,
    std::vector<PoliticsEvent>& out_events) const {
  PeaceSettlementPlan plan;
  WarRecord* war = nullptr;
  for (auto& w : state.wars) {
    if (w.war_id == war_id && w.active) {
      war = &w;
      break;
    }
  }
  if (war == nullptr) {
    return plan;
  }

  const int32_t loser_faction_id =
      (winner_faction_id == war->attacker_faction_id) ? war->defender_faction_id
                                                      : war->attacker_faction_id;
  plan.war_id = war_id;
  plan.winner_faction_id = winner_faction_id;
  plan.loser_faction_id = loser_faction_id;
  plan.peace_pact_days = defs_.tunables.peace_pact_duration_days;

  // Winner's War Support caps how many extra non-goal occupied nodes it can retain untitled:
  // e.g., < 45 -> 0 extra, 45..64 -> 1 extra, 65..84 -> 2 extra, >= 85 -> 3 extra.
  const double winner_support = ComputeWarSupport(state, winner_faction_id, ctx);
  int32_t max_extra_occupations = 0;
  if (winner_support >= 85.0) {
    max_extra_occupations = 3;
  } else if (winner_support >= 65.0) {
    max_extra_occupations = 2;
  } else if (winner_support >= 45.0) {
    max_extra_occupations = 1;
  }

  std::unordered_map<int32_t, bool> is_winner_goal;
  for (const auto& wg : war->war_goals) {
    if (wg.claimant_faction_id == winner_faction_id) {
      is_winner_goal[wg.node_id] = true;
    }
  }

  std::vector<int32_t> captured_non_goals;
  for (const auto& [nid, ctrl] : ctx.node_controller) {
    if (ctrl != winner_faction_id) {
      continue;
    }
    const auto tit = ctx.node_title.find(nid);
    const bool loser_titled = (tit != ctx.node_title.end() && tit->second == loser_faction_id);
    if (is_winner_goal[nid]) {
      plan.title_transfer_nodes.push_back(nid);
    } else if (loser_titled) {
      captured_non_goals.push_back(nid);
    }
  }
  std::sort(plan.title_transfer_nodes.begin(), plan.title_transfer_nodes.end());
  std::sort(captured_non_goals.begin(), captured_non_goals.end());

  for (int32_t nid : captured_non_goals) {
    if (static_cast<int32_t>(plan.kept_untitled_occupations.size()) < max_extra_occupations) {
      plan.kept_untitled_occupations.push_back(nid);
    } else {
      plan.reverted_nodes.push_back(nid);
    }
  }

  war->active = false;
  war->end_day = state.current_day_index;

  // Automatic non-aggression pact on peace.
  const int32_t lo = std::min(winner_faction_id, loser_faction_id);
  const int32_t hi = std::max(winner_faction_id, loser_faction_id);
  if (lo != kPoliticsScavFactionId && hi != kPoliticsScavFactionId) {
    state.pacts.push_back(PactRecord{
        lo,
        hi,
        PactOrigin::Peace,
        state.current_day_index,
        state.current_day_index + defs_.tunables.peace_pact_duration_days,
        true,
    });
    out_events.push_back(PoliticsEvent{
        PoliticsEventType::NonAggressionPactStarted,
        game_seconds,
        lo,
        hi,
        static_cast<int32_t>(PactOrigin::Peace),
        defs_.tunables.peace_pact_duration_days,
    });
  }

  out_events.push_back(PoliticsEvent{
      PoliticsEventType::WarPeaceSettled,
      game_seconds,
      war_id,
      winner_faction_id,
      loser_faction_id,
      static_cast<int64_t>(plan.title_transfer_nodes.size()),
  });
  return plan;
}

bool PoliticsEngine::StartCivilWar(
    PoliticsState& state,
    int32_t faction_id,
    int32_t triggering_bloc_id,
    int32_t game_seconds,
    std::vector<PoliticsEvent>& out_events) const {
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr || fac->civil_war_active) {
    return false;
  }

  const LeadershipState old_ls = fac->leadership_state;
  fac->civil_war_active = true;
  fac->leadership_state = LeadershipState::InternalWar;
  fac->civil_war_start_seconds = game_seconds;
  fac->civil_war_hours_elapsed = 0;
  fac->homeland_resolve_active = HasAnyActiveExternalWar(state, faction_id);
  fac->display_name = fac->original_display_name + " Loyalists";
  fac->dissenter_display_name = fac->original_display_name + " Dissenters";

  // Align blocs: leader's bloc stays Loyalist; triggering bloc leads Dissenters;
  // other blocs split by satisfaction < rebel_alignment_satisfaction_cutoff (40).
  for (auto& b : state.blocs) {
    if (b.faction_id != faction_id) {
      continue;
    }
    if (b.bloc_id == triggering_bloc_id) {
      b.civil_war_side = CivilWarSide::Dissenters;
      b.satisfaction = defs_.tunables.dissenter_start_satisfaction;
      b.escalation = BlocEscalation::Revolt;
    } else if (b.bloc_id == fac->leading_bloc_id) {
      b.civil_war_side = CivilWarSide::Loyalists;
      b.satisfaction = std::clamp(b.satisfaction + defs_.tunables.loyalist_rally_bonus, 0.0, 100.0);
    } else if (b.satisfaction < defs_.tunables.rebel_alignment_satisfaction_cutoff) {
      b.civil_war_side = CivilWarSide::Dissenters;
      b.satisfaction = defs_.tunables.dissenter_start_satisfaction;
      b.escalation = BlocEscalation::Revolt;
    } else {
      b.civil_war_side = CivilWarSide::Loyalists;
      b.satisfaction = std::clamp(b.satisfaction + defs_.tunables.loyalist_rally_bonus, 0.0, 100.0);
    }
  }

  if (old_ls != LeadershipState::InternalWar) {
    out_events.push_back(PoliticsEvent{
        PoliticsEventType::LeadershipStateChanged,
        game_seconds,
        faction_id,
        static_cast<int32_t>(old_ls),
        static_cast<int32_t>(LeadershipState::InternalWar),
        0,
    });
  }
  out_events.push_back(PoliticsEvent{
      PoliticsEventType::CivilWarStarted,
      game_seconds,
      faction_id,
      triggering_bloc_id,
      0,
      0,
  });
  return true;
}

bool PoliticsEngine::ResolveCivilWar(
    PoliticsState& state,
    int32_t faction_id,
    CivilWarSide winning_side,
    int32_t winning_bloc_id,
    int32_t game_seconds,
    std::vector<PoliticsEvent>& out_events) const {
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr || !fac->civil_war_active || winning_side == CivilWarSide::None) {
    return false;
  }

  // Winning side reclaims the original faction name (owner, 2026-11-29).
  fac->civil_war_active = false;
  fac->leadership_state = LeadershipState::Stable;
  fac->homeland_resolve_active = false;
  fac->civil_war_hours_elapsed = 0;
  fac->display_name = fac->original_display_name;
  fac->dissenter_display_name.clear();

  if (winning_bloc_id > 0) {
    if (const auto* wb = FindBlocConst(state, winning_bloc_id);
        wb != nullptr && wb->faction_id == faction_id) {
      fac->leading_bloc_id = winning_bloc_id;
      fac->leader_person_id = wb->leader_person_id;
    }
  }

  // Losing blocs are vassals (never absorbed/purged): reset to Demanding/subdued state.
  for (auto& b : state.blocs) {
    if (b.faction_id != faction_id) {
      continue;
    }
    if (b.civil_war_side == winning_side) {
      b.satisfaction = std::clamp(std::max(b.satisfaction, 75.0), 0.0, 100.0);
      b.escalation = BlocEscalation::Content;
    } else {
      b.satisfaction = 45.0;
      b.escalation = BlocEscalation::Demanding;
    }
    b.civil_war_side = CivilWarSide::None;
  }

  out_events.push_back(PoliticsEvent{
      PoliticsEventType::LeadershipStateChanged,
      game_seconds,
      faction_id,
      static_cast<int32_t>(LeadershipState::InternalWar),
      static_cast<int32_t>(LeadershipState::Stable),
      0,
  });
  out_events.push_back(PoliticsEvent{
      PoliticsEventType::CivilWarResolved,
      game_seconds,
      faction_id,
      static_cast<int32_t>(winning_side),
      winning_bloc_id,
      0,
  });
  return true;
}

ClaimFilingResult PoliticsEngine::FileNodeClaim(
    PoliticsState& state,
    int32_t faction_id,
    int32_t node_id,
    const PoliticsExternalContext& ctx,
    int32_t game_seconds) const {
  ClaimFilingResult res;
  if (faction_id == kPoliticsScavFactionId) {
    res.error = "scavs cannot file legal claims";
    return res;
  }
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr) {
    res.error = "unknown faction_id";
    return res;
  }
  if (state.city_hall.mayor_vacant) {
    res.error = "city hall is deadlocked while mayoralty is vacant";
    return res;
  }

  const auto tit = ctx.node_title.find(node_id);
  const int32_t current_title = (tit != ctx.node_title.end()) ? tit->second : 0;
  if (current_title == faction_id) {
    res.error = "faction already holds title to this node";
    return res;
  }
  if (current_title > 0 && AreAtWar(state, faction_id, current_title)) {
    res.error = "cannot file claim during active war with current title holder";
    return res;
  }

  ClaimRecord* existing = nullptr;
  for (auto& c : state.claims) {
    if (c.faction_id == faction_id && c.node_id == node_id) {
      existing = &c;
      break;
    }
  }
  if (existing != nullptr) {
    if (existing->status == ClaimStatus::Coring || existing->status == ClaimStatus::Completed) {
      res.error = "claim already active or completed on this node";
      return res;
    }
    if (game_seconds < existing->next_retry_after_seconds) {
      res.error = "claim re-filing locked until 06:00 AM next in-game day";
      res.next_retry_after_seconds = existing->next_retry_after_seconds;
      return res;
    }
  }

  const auto sz_it = ctx.node_size.find(node_id);
  const NodeSize sz = (sz_it != ctx.node_size.end()) ? sz_it->second : NodeSize::Medium;
  double cost = defs_.tunables.filing_influence_cost[SizeIndex(sz)];
  if (current_title > 0 && AreRivals(state, faction_id, current_title)) {
    cost *= defs_.tunables.rivalry_casus_belli_cost_mul;
  }
  cost *= ComputeCityClaimCostMul(state, faction_id);
  if (fac->political_influence < cost) {
    res.error = "insufficient political influence to file claim";
    return res;
  }

  // Deduct up-front Political Influence cost.
  fac->political_influence -= cost;

  // Immediate City Hall approval roll against seated Mayor's party favor:
  // High (>= 67) = 100%, Mid (34..66) = 60%, Low (0..33) = 40%.
  const double favor = fac->party_favor[PartyIndex(state.city_hall.seated_party)];
  double chance = defs_.tunables.low_favor_pass_chance;
  if (favor >= defs_.tunables.high_favor_threshold) {
    chance = 1.0;
  } else if (favor >= defs_.tunables.mid_favor_threshold) {
    chance = defs_.tunables.mid_favor_pass_chance;
  }
  res.pass_chance = chance;

  const bool passed = (chance >= 1.0) || (NextUnitRandom(state) < chance);
  if (existing == nullptr) {
    state.claims.push_back(ClaimRecord{faction_id, node_id, ClaimStatus::None, 0.0, 0.0, 0});
    existing = &state.claims.back();
  }

  res.ok = true;
  res.approved = passed;

  if (passed) {
    double req_days = static_cast<double>(defs_.tunables.coring_days[SizeIndex(sz)]);
    if (fac->archetype == FactionArchetype::Corporation) {
      req_days *= defs_.tunables.corp_coring_duration_mul;
    }
    existing->status = ClaimStatus::Coring;
    existing->progress_days = 0.0;
    existing->required_days = req_days;
    existing->next_retry_after_seconds = 0;
    res.events.push_back(PoliticsEvent{
        PoliticsEventType::ClaimFilingApproved,
        game_seconds,
        node_id,
        faction_id,
        static_cast<int32_t>(state.city_hall.seated_party),
        static_cast<int64_t>(std::llround(req_days)),
    });
  } else {
    // Rejected: retry allowed starting at 06:00 AM next in-game day.
    existing->status = ClaimStatus::None;
    existing->next_retry_after_seconds = NextCityHallOpenSeconds(game_seconds);
    res.next_retry_after_seconds = existing->next_retry_after_seconds;
    res.events.push_back(PoliticsEvent{
        PoliticsEventType::ClaimFilingRejected,
        game_seconds,
        node_id,
        faction_id,
        static_cast<int32_t>(state.city_hall.seated_party),
        existing->next_retry_after_seconds,
    });
  }
  return res;
}

bool PoliticsEngine::LobbyParty(
    PoliticsState& state,
    int32_t faction_id,
    CityParty party,
    int64_t eddies_spent,
    double influence_spent) const {
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr || (eddies_spent <= 0 && influence_spent <= 0.0)) {
    return false;
  }
  if (influence_spent > 0.0 && fac->political_influence < influence_spent) {
    return false;
  }
  fac->political_influence -= std::max(0.0, influence_spent);
  const double gain =
      (static_cast<double>(std::max<int64_t>(0, eddies_spent)) / 5000.0) *
          defs_.tunables.lobby_favor_per_5000_eddies +
      (std::max(0.0, influence_spent) / 25.0) * defs_.tunables.lobby_favor_per_25_influence;
  double& fav = fac->party_favor[PartyIndex(party)];
  fav = std::clamp(fav + gain, 0.0, 100.0);
  return true;
}

CityParty PoliticsEngine::TurnoutPartyForFaction(
    const PoliticsState& state, int32_t faction_id) const {
  const auto eit = state.city_hall.election_endorsers.find(faction_id);
  if (eit != state.city_hall.election_endorsers.end()) {
    return eit->second;
  }
  const auto* fac = FindFactionConst(state, faction_id);
  const auto arch = (fac != nullptr) ? fac->archetype : FactionArchetype::Special;
  if (IsCorpAligned(faction_id, arch)) {
    return CityParty::ProCorp;
  }
  if (IsGangAligned(faction_id, arch)) {
    return CityParty::ProGang;
  }
  return CityParty::Federalist;
}

double PoliticsEngine::ApplyScandalLeak(
    PoliticsState& state, CityParty target, double base_points) const {
  const double applied =
      std::max(0.0, base_points) * (IsCampaignSeason(state) ? defs_.tunables.smear_campaign_season_mul : 1.0);
  state.city_hall.scandal_penalty[PartyIndex(target)] += applied;
  return applied;
}

void PoliticsEngine::ApplySmearBacklash(PoliticsState& state, int32_t sponsor_faction_id) const {
  if (sponsor_faction_id <= 0 || sponsor_faction_id == kPoliticsScavFactionId) {
    return;
  }
  state.city_hall.scandal_penalty[PartyIndex(TurnoutPartyForFaction(state, sponsor_faction_id))] +=
      defs_.tunables.smear_backlash_penalty;
}

ElectionPollSnapshot PoliticsEngine::ComputeElectionPollShares(
    const PoliticsState& state, const PoliticsExternalContext& ctx) const {
  std::array<double, 3> turnout = {0.0, 0.0, 0.0};

  // Aligned territorial influence contributes to party turnout; formal endorsement
  // redirects 100% of a faction's territorial turnout to its endorsed party.
  for (const auto& f : state.factions) {
    if (f.kind != FactionKind::Territorial || f.faction_id == kPoliticsScavFactionId) {
      continue;
    }
    const double inf = static_cast<double>(ComputeFactionTotalInfluence(state, f.faction_id, ctx));
    turnout[PartyIndex(TurnoutPartyForFaction(state, f.faction_id))] += inf * 0.5;
  }

  ElectionPollSnapshot snap;
  double total = 0.0;
  for (size_t i = 0; i < 3; ++i) {
    const double score = std::max(
        1.0,
        state.city_hall.civic_baseline[i] + turnout[i] +
            state.city_hall.campaign_backing[i] +
            state.city_hall.district_mobilization[i] -
            state.city_hall.scandal_penalty[i]);
    snap.raw_scores[i] = score;
    total += score;
  }
  for (size_t i = 0; i < 3; ++i) {
    snap.shares[i] = (total > 0.0) ? (snap.raw_scores[i] / total) : (1.0 / 3.0);
  }
  return snap;
}

PoliticsActionResult PoliticsEngine::SetElectionEndorsement(
    PoliticsState& state,
    int32_t faction_id,
    CityParty party,
    int32_t game_seconds) const {
  PoliticsActionResult res;
  if (faction_id == kPoliticsScavFactionId) {
    res.error = "scavs cannot endorse city hall candidates";
    return res;
  }
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr) {
    res.error = "unknown faction_id";
    return res;
  }
  const auto existing = state.city_hall.election_endorsers.find(faction_id);
  if (existing != state.city_hall.election_endorsers.end()) {
    if (existing->second == party) {
      res.error = "already endorsing this candidate";
      return res;
    }
    if (IsCampaignSeason(state)) {
      res.error = "endorsements are locked within 14 days of election";
      return res;
    }
    if (fac->political_influence < defs_.tunables.endorsement_switch_influence_cost) {
      res.error = "switching endorsement requires 10 political influence";
      return res;
    }
    fac->political_influence -= defs_.tunables.endorsement_switch_influence_cost;
    double& old_fav = fac->party_favor[PartyIndex(existing->second)];
    old_fav = std::clamp(old_fav + defs_.tunables.endorsement_switch_favor_hit, 0.0, 100.0);
  }

  state.city_hall.election_endorsers[faction_id] = party;
  state.city_hall.backer_party[faction_id] = party;

  res.ok = true;
  res.id = static_cast<int32_t>(party);
  res.events.push_back(PoliticsEvent{
      PoliticsEventType::ElectionEndorsed,
      game_seconds,
      faction_id,
      static_cast<int32_t>(party),
      0,
      0,
  });
  return res;
}

PoliticsActionResult PoliticsEngine::DonateToCampaign(
    PoliticsState& state,
    int32_t faction_id,
    CityParty party,
    int64_t eddies_spent,
    double influence_spent,
    int32_t game_seconds) const {
  PoliticsActionResult res;
  if (faction_id == kPoliticsScavFactionId) {
    res.error = "scavs cannot donate to campaigns";
    return res;
  }
  if (!LobbyParty(state, faction_id, party, eddies_spent, influence_spent)) {
    res.error = (influence_spent > 0.0) ? "insufficient political influence" : "invalid donation";
    return res;
  }

  const int32_t prev_count = state.city_hall.faction_donation_count[faction_id];
  const auto& tun = defs_.tunables;
  const double base =
      (static_cast<double>(std::max<int64_t>(0, eddies_spent)) * tun.donation_points_per_eddie) +
      (std::max(0.0, influence_spent) * tun.donation_points_per_influence);
  const double season_mul = IsCampaignSeason(state) ? tun.donation_campaign_season_mul : 1.0;
  const double diminishing =
      1.0 + tun.donation_diminishing_step * static_cast<double>(std::max(0, prev_count));
  const double effective = (base * season_mul) / diminishing;

  state.city_hall.campaign_backing[PartyIndex(party)] += effective;
  state.city_hall.faction_donation_count[faction_id] = prev_count + 1;
  state.city_hall.backer_contributions[faction_id] += effective;
  state.city_hall.backer_party[faction_id] = party;

  res.ok = true;
  res.id = static_cast<int32_t>(party);
  res.events.push_back(PoliticsEvent{
      PoliticsEventType::CampaignDonated,
      game_seconds,
      faction_id,
      static_cast<int32_t>(party),
      IsCampaignSeason(state) ? 1 : 0,
      static_cast<int64_t>(std::llround(effective * 100.0)),
  });
  return res;
}

PoliticsActionResult PoliticsEngine::MobilizeDistrictVoters(
    PoliticsState& state,
    int32_t faction_id,
    int32_t sub_district_id,
    CityParty party,
    const PoliticsExternalContext& ctx,
    int32_t game_seconds) const {
  PoliticsActionResult res;
  if (faction_id == kPoliticsScavFactionId) {
    res.error = "scavs cannot mobilize district voters";
    return res;
  }
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr) {
    res.error = "unknown faction_id";
    return res;
  }
  if (!IsCampaignSeason(state)) {
    res.error = "voter mobilization is only available during campaign season (final 14 days)";
    return res;
  }
  const auto hit = ctx.sub_district_holders.find(sub_district_id);
  if (hit == ctx.sub_district_holders.end() || hit->second != faction_id) {
    res.error = "faction must hold >= 50% control of the sub-district";
    return res;
  }
  if (state.city_hall.mobilized_sub_districts.find(sub_district_id) !=
      state.city_hall.mobilized_sub_districts.end()) {
    res.error = "district voters already mobilized this election cycle";
    return res;
  }
  if (fac->political_influence < defs_.tunables.mobilization_influence_cost) {
    res.error = "insufficient political influence for voter mobilization";
    return res;
  }

  fac->political_influence -= defs_.tunables.mobilization_influence_cost;
  state.city_hall.district_mobilization[PartyIndex(party)] += defs_.tunables.mobilization_poll_bonus;
  state.city_hall.mobilized_sub_districts[sub_district_id] = faction_id;
  state.city_hall.backer_contributions[faction_id] += defs_.tunables.mobilization_poll_bonus;
  state.city_hall.backer_party[faction_id] = party;

  res.ok = true;
  res.id = sub_district_id;
  res.events.push_back(PoliticsEvent{
      PoliticsEventType::DistrictMobilized,
      game_seconds,
      faction_id,
      sub_district_id,
      static_cast<int32_t>(party),
      static_cast<int64_t>(std::llround(defs_.tunables.mobilization_poll_bonus * 100.0)),
  });
  return res;
}

bool PoliticsEngine::EndorsePartyInElection(
    PoliticsState& state,
    int32_t faction_id,
    CityParty party,
    int64_t eddies_spent,
    double influence_spent) const {
  const auto donated = DonateToCampaign(state, faction_id, party, eddies_spent, influence_spent, 0);
  if (!donated.ok) {
    return false;
  }
  if (state.city_hall.election_endorsers.find(faction_id) ==
      state.city_hall.election_endorsers.end()) {
    state.city_hall.election_endorsers[faction_id] = party;
  }
  return true;
}

PoliticsActionResult PoliticsEngine::EnactCityPolicyByLobby(
    PoliticsState& state,
    int32_t faction_id,
    const std::string& policy_code,
    int32_t game_seconds) const {
  PoliticsActionResult res;
  if (state.city_hall.mayor_vacant) {
    res.error = "city hall is deadlocked while mayoralty is vacant";
    return res;
  }
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr || faction_id == kPoliticsScavFactionId) {
    res.error = "faction cannot lobby city policies";
    return res;
  }
  const int32_t def_idx = FindCityPolicyDefIndex(policy_code);
  const auto* def = FindCityPolicyDefByIndex(def_idx);
  if (def == nullptr) {
    res.error = "unknown city policy code";
    return res;
  }
  if (IsCityPolicyActive(state, policy_code)) {
    res.error = "city policy is already active";
    return res;
  }
  if (state.city_hall.active_city_policies.size() >= kMaxActiveCityPolicies) {
    res.error = "all 3 city policy slots are full; repeal one first";
    return res;
  }
  if (IsCityPolicyCategoryOccupied(state, def->category)) {
    res.error = "a city policy in this category is already active";
    return res;
  }
  if (fac->political_influence < def->lobby_influence_cost) {
    res.error = "insufficient political influence to lobby city policy";
    return res;
  }

  fac->political_influence -= def->lobby_influence_cost;
  state.city_hall.active_city_policies.push_back(ActiveCityPolicy{
      def->policy_code,
      def->category,
      faction_id,
      state.current_day_index,
      state.current_day_index + def->duration_days,
  });

  res.ok = true;
  res.id = def_idx;
  res.events.push_back(PoliticsEvent{
      PoliticsEventType::CityPolicyEnacted,
      game_seconds,
      def_idx,
      faction_id,
      static_cast<int32_t>(def->category),
      def->duration_days,
  });
  return res;
}

PoliticsActionResult PoliticsEngine::RepealCityPolicyByLobby(
    PoliticsState& state,
    int32_t faction_id,
    const std::string& policy_code,
    int32_t game_seconds) const {
  PoliticsActionResult res;
  if (state.city_hall.mayor_vacant) {
    res.error = "city hall is deadlocked while mayoralty is vacant";
    return res;
  }
  auto* fac = FindFaction(state, faction_id);
  if (fac == nullptr || faction_id == kPoliticsScavFactionId) {
    res.error = "faction cannot repeal city policies";
    return res;
  }
  const auto it = std::find_if(
      state.city_hall.active_city_policies.begin(),
      state.city_hall.active_city_policies.end(),
      [&](const ActiveCityPolicy& ap) { return ap.policy_code == policy_code; });
  if (it == state.city_hall.active_city_policies.end()) {
    res.error = "city policy is not currently active";
    return res;
  }
  if (fac->political_influence < defs_.tunables.city_policy_repeal_influence_cost) {
    res.error = "insufficient political influence to repeal city policy";
    return res;
  }

  const int32_t def_idx = FindCityPolicyDefIndex(policy_code);
  fac->political_influence -= defs_.tunables.city_policy_repeal_influence_cost;
  state.city_hall.active_city_policies.erase(it);

  res.ok = true;
  res.id = def_idx;
  res.events.push_back(PoliticsEvent{
      PoliticsEventType::CityPolicyRepealed,
      game_seconds,
      def_idx,
      faction_id,
      0, // 0 = active repeal via lobby
      0,
  });
  return res;
}

PoliticsActionResult PoliticsEngine::AssassinatePolitician(
    PoliticsState& state,
    CityParty target_party,
    int32_t sponsor_faction_id,
    double discovery_chance,
    int32_t game_seconds) const {
  PoliticsActionResult res;
  const size_t pidx = PartyIndex(target_party);
  const bool was_mayor = (!state.city_hall.mayor_vacant && state.city_hall.seated_party == target_party);
  const int32_t killed_person_id = state.city_hall.party_candidate_person_ids[pidx];
  const std::string prev_name = state.city_hall.party_candidates[pidx];

  // Deterministic replacement candidate: if Lucius Rhyne (or ProCorp candidate with a distinct
  // living Deputy Mayor) is assassinated, Weldon Holt steps up as the Pro-Corp replacement!
  if (target_party == CityParty::ProCorp &&
      state.city_hall.deputy_mayor_person_id > 0 &&
      state.city_hall.deputy_mayor_person_id != killed_person_id &&
      !state.city_hall.deputy_mayor_display_name.empty() &&
      state.city_hall.deputy_mayor_display_name != prev_name) {
    state.city_hall.party_candidates[pidx] = state.city_hall.deputy_mayor_display_name;
    state.city_hall.party_candidate_person_ids[pidx] = state.city_hall.deputy_mayor_person_id;
    state.city_hall.deputy_mayor_person_id = 0;
    state.city_hall.deputy_mayor_display_name =
        DefaultDeputyNameForParty(CityParty::ProCorp, state.city_hall.party_candidates[pidx]);
  } else {
    const size_t base_idx = static_cast<size_t>(state.city_hall.elections_held) +
                            static_cast<size_t>(state.rng_counter) + 1U;
    std::string replacement = ReplacementPoliticianName(target_party, base_idx);
    if (replacement == prev_name) {
      replacement = ReplacementPoliticianName(target_party, base_idx + 1U);
    }
    state.city_hall.party_candidates[pidx] = replacement;
    state.city_hall.party_candidate_person_ids[pidx] = 0;
  }

  const bool discovered =
      (sponsor_faction_id > 0) &&
      (NextUnitRandom(state) < std::clamp(discovery_chance, 0.0, 1.0));
  if (discovered) {
    auto* sponsor = FindFaction(state, sponsor_faction_id);
    if (sponsor != nullptr) {
      sponsor->assassination_penalty_days_remaining =
          defs_.tunables.discovered_assassination_penalty_days;
      for (double& fav : sponsor->party_favor) {
        fav = std::clamp(fav + defs_.tunables.discovered_assassination_favor_hit, 0.0, 100.0);
      }
      sponsor->coalition_heat += 30.0;
    }
    // Scandal also hurts the party endorsed by (or aligned with) the discovered sponsor.
    state.city_hall.scandal_penalty[PartyIndex(TurnoutPartyForFaction(state, sponsor_faction_id))] +=
        15.0;
  }

  if (was_mayor) {
    state.city_hall.mayor_vacant = true;
    state.city_hall.mayor_person_id = 0;
    state.city_hall.mayor_display_name.clear();
    state.city_hall.is_special_election = true;
    state.city_hall.days_until_next_election = defs_.tunables.special_election_days;
  }

  res.ok = true;
  res.id = killed_person_id;
  res.events.push_back(PoliticsEvent{
      PoliticsEventType::PoliticianAssassinated,
      game_seconds,
      static_cast<int32_t>(target_party),
      sponsor_faction_id,
      discovered ? 1 : 0,
      was_mayor ? 1 : 0,
  });
  return res;
}

CityParty PoliticsEngine::RunMayoralElection(
    PoliticsState& state,
    const PoliticsExternalContext& ctx,
    int32_t game_seconds,
    std::vector<PoliticsEvent>& out_events) const {
  auto scores = ComputeElectionPollShares(state, ctx).raw_scores;

  // Deterministic turnout swing in [-swing/2, +swing/2].
  for (size_t i = 0; i < 3; ++i) {
    const double swing = (NextUnitRandom(state) - 0.5) * defs_.tunables.election_swing_range;
    scores[i] += swing;
  }

  size_t best_idx = 0;
  size_t second_idx = 1;
  if (scores[1] > scores[0]) {
    best_idx = 1;
    second_idx = 0;
  }
  if (scores[2] > scores[best_idx]) {
    second_idx = best_idx;
    best_idx = 2;
  } else if (scores[2] > scores[second_idx]) {
    second_idx = 2;
  }

  const CityParty winner = PartyFromIndex(best_idx);
  const bool was_special = state.city_hall.is_special_election;
  const double margin = std::max(0.0, scores[best_idx] - scores[second_idx]);

  state.city_hall.seated_party = winner;
  state.city_hall.mayor_vacant = false;
  state.city_hall.mayor_person_id = state.city_hall.party_candidate_person_ids[best_idx];
  state.city_hall.mayor_display_name = state.city_hall.party_candidates[best_idx];
  state.city_hall.deputy_mayor_display_name =
      DefaultDeputyNameForParty(winner, state.city_hall.mayor_display_name);
  if (winner != CityParty::ProCorp || state.city_hall.mayor_display_name != "Lucius Rhyne") {
    state.city_hall.deputy_mayor_person_id = 0;
  }
  state.city_hall.is_special_election = false;
  state.city_hall.days_until_next_election = defs_.tunables.regular_election_interval_days;
  state.city_hall.elections_held += 1;

  // Rank top 3 backers of the winning party (by donations/mobilization + endorsement turnout).
  std::vector<std::pair<double, int32_t>> winner_backers;
  for (const auto& f : state.factions) {
    if (f.faction_id == kPoliticsScavFactionId) {
      continue;
    }
    const auto eit = state.city_hall.election_endorsers.find(f.faction_id);
    const bool endorsed_winner =
        (eit != state.city_hall.election_endorsers.end() && eit->second == winner);
    const auto bpit = state.city_hall.backer_party.find(f.faction_id);
    const auto bcit = state.city_hall.backer_contributions.find(f.faction_id);
    const double contrib =
        (bpit != state.city_hall.backer_party.end() && bpit->second == winner &&
         bcit != state.city_hall.backer_contributions.end())
            ? bcit->second
            : 0.0;
    if (endorsed_winner || contrib > 0.0) {
      const double inf_weight =
          endorsed_winner
              ? static_cast<double>(ComputeFactionTotalInfluence(state, f.faction_id, ctx)) * 0.05
              : 0.0;
      winner_backers.push_back({contrib + inf_weight, f.faction_id});
    }
  }
  std::sort(winner_backers.begin(), winner_backers.end(), [](const auto& a, const auto& b) {
    if (std::abs(a.first - b.first) > 1e-6) return a.first > b.first;
    return a.second < b.second;
  });
  state.city_hall.mayor_top_backers.clear();
  for (size_t i = 0; i < std::min<size_t>(3U, winner_backers.size()); ++i) {
    state.city_hall.mayor_top_backers.push_back(winner_backers[i].second);
  }

  // Reward factions that endorsed the winning party (+15 favor).
  for (const auto& [fid, endorsed] : state.city_hall.election_endorsers) {
    if (endorsed == winner) {
      if (auto* fac = FindFaction(state, fid); fac != nullptr) {
        double& fav = fac->party_favor[best_idx];
        fav = std::clamp(fav + defs_.tunables.election_victory_backer_favor_bonus, 0.0, 100.0);
      }
    }
  }
  state.city_hall.campaign_backing = {0.0, 0.0, 0.0};
  state.city_hall.district_mobilization = {0.0, 0.0, 0.0};
  state.city_hall.scandal_penalty = {0.0, 0.0, 0.0};
  state.city_hall.election_endorsers.clear();
  state.city_hall.backer_contributions.clear();
  state.city_hall.backer_party.clear();
  state.city_hall.faction_donation_count.clear();
  state.city_hall.mobilized_sub_districts.clear();

  out_events.push_back(PoliticsEvent{
      PoliticsEventType::MayoralElectionHeld,
      game_seconds,
      static_cast<int32_t>(winner),
      state.city_hall.elections_held,
      was_special ? 1 : 0,
      static_cast<int64_t>(std::llround(margin * 100.0)),
  });
  return winner;
}

PlayerSubLeaderGrantResult PoliticsEngine::PickPlayerSubLeaderGrantNode(
    PoliticsState& state,
    int32_t faction_id,
    const PoliticsExternalContext& ctx) const {
  PlayerSubLeaderGrantResult res;
  const int32_t total_inf = ComputeFactionTotalInfluence(state, faction_id, ctx);
  if (total_inf <= 0) {
    res.error = "faction holds no influence";
    return res;
  }

  struct BlocCandidate {
    int32_t bloc_id = 0;
    int32_t influence = 0;
    std::vector<int32_t> nodes;
  };
  std::vector<BlocCandidate> cands;
  for (const auto& b : state.blocs) {
    if (b.faction_id != faction_id) {
      continue;
    }
    BlocCandidate bc;
    bc.bloc_id = b.bloc_id;
    bc.influence = ComputeBlocInfluence(state, b.bloc_id, ctx);
    for (const auto& [nid, bid] : ctx.node_bloc) {
      const auto cit = ctx.node_controller.find(nid);
      if (bid == b.bloc_id && cit != ctx.node_controller.end() && cit->second == faction_id) {
        bc.nodes.push_back(nid);
      }
    }
    std::sort(bc.nodes.begin(), bc.nodes.end());
    if (!bc.nodes.empty()) {
      cands.push_back(std::move(bc));
    }
  }
  if (cands.empty()) {
    res.error = "no bloc holds a grantable node";
    return res;
  }

  std::sort(cands.begin(), cands.end(), [](const BlocCandidate& a, const BlocCandidate& b) {
    if (a.influence != b.influence) return a.influence > b.influence;
    return a.bloc_id < b.bloc_id;
  });

  // Helper: pick smallest non-HQ node from bloc (falls back to first node).
  auto pick_node_from = [&](const BlocCandidate& bc) -> int32_t {
    int32_t best_nid = bc.nodes.front();
    int32_t best_inf = 999;
    for (int32_t nid : bc.nodes) {
      const auto it = ctx.node_influence.find(nid);
      const int32_t inf = (it != ctx.node_influence.end()) ? it->second : 1;
      if (inf < best_inf) {
        best_inf = inf;
        best_nid = nid;
      }
    }
    return best_nid;
  };

  // Pick from top-tied strongest bloc(s) unless giving a node breaks leadership (>= 50%) control.
  std::vector<size_t> top_group;
  const int32_t max_inf = cands.front().influence;
  for (size_t i = 0; i < cands.size() && cands[i].influence == max_inf; ++i) {
    top_group.push_back(i);
  }
  size_t chosen_idx = top_group[static_cast<size_t>(
      NextUnitRandom(state) * static_cast<double>(top_group.size())) % top_group.size()];

  const int32_t candidate_node = pick_node_from(cands[chosen_idx]);
  const int32_t node_inf =
      ctx.node_influence.count(candidate_node) ? ctx.node_influence.at(candidate_node) : 1;
  const bool had_control = (cands[chosen_idx].influence * 2 >= total_inf);
  const bool loses_control = had_control && ((cands[chosen_idx].influence - node_inf) * 2 < total_inf);

  if (loses_control && cands.size() > 1) {
    // Fall back to second most powerful bloc (seeded RNG roll on ties).
    size_t second_start = top_group.size();
    if (second_start < cands.size()) {
      const int32_t sec_inf = cands[second_start].influence;
      std::vector<size_t> sec_group;
      for (size_t i = second_start; i < cands.size() && cands[i].influence == sec_inf; ++i) {
        sec_group.push_back(i);
      }
      chosen_idx = sec_group[static_cast<size_t>(
          NextUnitRandom(state) * static_cast<double>(sec_group.size())) % sec_group.size()];
    }
  }

  res.ok = true;
  res.donor_bloc_id = cands[chosen_idx].bloc_id;
  res.granted_node_id = pick_node_from(cands[chosen_idx]);
  return res;
}

void PoliticsEngine::UpdateBlocEscalation(
    PoliticsState& state,
    BlocRuntime& bloc,
    int32_t game_seconds,
    std::vector<PoliticsEvent>& out_events) const {
  const BlocEscalation old_esc = bloc.escalation;
  BlocEscalation next_esc = BlocEscalation::Content;
  if (bloc.satisfaction <= defs_.tunables.revolt_threshold) {
    next_esc = BlocEscalation::Revolt;
  } else if (bloc.satisfaction <= defs_.tunables.refusing_threshold) {
    next_esc = BlocEscalation::Refusing;
  } else if (bloc.satisfaction <= defs_.tunables.demanding_threshold) {
    next_esc = BlocEscalation::Demanding;
  }

  if (next_esc != old_esc) {
    bloc.escalation = next_esc;
    out_events.push_back(PoliticsEvent{
        PoliticsEventType::BlocEscalationChanged,
        game_seconds,
        bloc.faction_id,
        bloc.bloc_id,
        static_cast<int32_t>(next_esc),
        0,
    });
    if (next_esc == BlocEscalation::Revolt) {
      StartCivilWar(state, bloc.faction_id, bloc.bloc_id, game_seconds, out_events);
    }
  }
}

void PoliticsEngine::RefreshLeadershipState(
    PoliticsState& state,
    FactionPolitics& fac,
    const PoliticsExternalContext& ctx,
    int32_t game_seconds,
    std::vector<PoliticsEvent>& out_events) const {
  if (fac.civil_war_active || fac.archetype == FactionArchetype::Special) {
    return;
  }

  const int32_t total_inf = ComputeFactionTotalInfluence(state, fac.faction_id, ctx);
  int32_t top_inf = 0;
  bool any_refusing = false;
  for (const auto& b : state.blocs) {
    if (b.faction_id != fac.faction_id) {
      continue;
    }
    const int32_t bi = ComputeBlocInfluence(state, b.bloc_id, ctx);
    if (bi > top_inf) {
      top_inf = bi;
    }
    if (b.IsWithholdingSupport()) {
      any_refusing = true;
    }
  }

  const LeadershipState old_ls = fac.leadership_state;
  LeadershipState next_ls = LeadershipState::Stable;
  if (fac.leader_person_id <= 0 || (total_inf > 0 && top_inf * 2 < total_inf)) {
    next_ls = LeadershipState::InternalWar;
  } else if (any_refusing) {
    next_ls = LeadershipState::Tension;
  }

  if (next_ls != old_ls) {
    fac.leadership_state = next_ls;
    out_events.push_back(PoliticsEvent{
        PoliticsEventType::LeadershipStateChanged,
        game_seconds,
        fac.faction_id,
        static_cast<int32_t>(old_ls),
        static_cast<int32_t>(next_ls),
        0,
    });
  }
}

void PoliticsEngine::StepHour(
    PoliticsState& state,
    int32_t /*game_seconds*/,
    std::vector<PoliticsEvent>& /*out_events*/) const {
  for (auto& f : state.factions) {
    if (f.civil_war_active || f.leadership_state == LeadershipState::InternalWar) {
      f.civil_war_hours_elapsed += 1;
    }
  }
}

void PoliticsEngine::StepCityHallOpen(
    PoliticsState& state,
    int32_t game_seconds,
    std::vector<PoliticsEvent>& out_events) const {
  // 06:00 AM daily City Hall opening: clears expired rejection locks so factions can roll again.
  for (auto& c : state.claims) {
    if (c.status == ClaimStatus::None && c.next_retry_after_seconds > 0 &&
        c.next_retry_after_seconds <= game_seconds) {
      c.next_retry_after_seconds = 0;
    }
  }
  out_events.push_back(PoliticsEvent{
      PoliticsEventType::CityHallOpened,
      game_seconds,
      0,
      0,
      0,
      0,
  });
}

void PoliticsEngine::StepDay(
    PoliticsState& state,
    int32_t game_seconds,
    const PoliticsExternalContext& ctx,
    std::vector<PoliticsEvent>& out_events) const {
  state.current_day_index += 1;

  // 1. Base daily bloc influence & assassination penalty countdown.
  for (auto& f : state.factions) {
    double base_inf = 0.0;
    for (const auto& b : state.blocs) {
      if (b.faction_id == f.faction_id) {
        base_inf += b.base_daily_influence;
      }
    }
    const auto mods = BuildEffectiveModifiersForFaction(state, f.faction_id);
    f.political_influence += EvaluateModifier(ModifierTarget::PillarInfluenceOutput, base_inf, mods, 0.0);
    if (f.assassination_penalty_days_remaining > 0) {
      f.assassination_penalty_days_remaining -= 1;
    }
  }

  // 2. Bloc satisfaction drift (influence share vs demand, active policy preferences) & escalation.
  for (size_t i = 0; i < state.blocs.size(); ++i) {
    auto& b = state.blocs[i];
    const auto* fac = FindFactionConst(state, b.faction_id);
    if (fac == nullptr) {
      continue;
    }
    const auto mods = BuildEffectiveModifiersForFaction(state, b.faction_id);
    const double eff_demand = EvaluateModifier(ModifierTarget::BlocDemand, b.demand, mods, 0.0);
    const double eff_sev = EvaluateModifier(ModifierTarget::BlocSeverity, b.severity, mods, 0.25);

    const int32_t f_tot = std::max(1, ComputeFactionTotalInfluence(state, b.faction_id, ctx));
    const double share_pct =
        100.0 * static_cast<double>(ComputeBlocInfluence(state, b.bloc_id, ctx)) /
        static_cast<double>(f_tot);

    double delta = 0.0;
    if (share_pct < eff_demand) {
      delta -= defs_.tunables.unmet_demand_daily_drain * eff_sev;
    } else {
      delta += 0.5;
    }

    for (const auto& [slot, opt_code] : fac->active_policies) {
      const auto pit = b.policy_preferences.find(opt_code);
      if (pit != b.policy_preferences.end()) {
        delta += static_cast<double>(pit->second) * defs_.tunables.policy_pref_daily_drift;
      }
    }

    b.satisfaction = std::clamp(b.satisfaction + delta, 0.0, 100.0);
    UpdateBlocEscalation(state, b, game_seconds, out_events);
  }

  for (auto& f : state.factions) {
    RefreshLeadershipState(state, f, ctx, game_seconds, out_events);
  }

  // 3. Advance active coring claims (paused while at war with current title holder).
  for (auto& c : state.claims) {
    if (c.status != ClaimStatus::Coring) {
      continue;
    }
    const auto tit = ctx.node_title.find(c.node_id);
    const int32_t cur_title = (tit != ctx.node_title.end()) ? tit->second : 0;
    if (cur_title > 0 && AreAtWar(state, c.faction_id, cur_title)) {
      continue; // Paused during active war with title holder.
    }
    c.progress_days += 1.0;
    if (c.progress_days >= c.required_days) {
      c.status = ClaimStatus::Completed;
      out_events.push_back(PoliticsEvent{
          PoliticsEventType::ClaimCompleted,
          game_seconds,
          c.node_id,
          c.faction_id,
          0,
          0,
      });
    }
  }

  // 4. Expire finished non-aggression pacts.
  for (auto& p : state.pacts) {
    if (p.active && p.end_day > 0 && state.current_day_index >= p.end_day) {
      p.active = false;
      out_events.push_back(PoliticsEvent{
          PoliticsEventType::NonAggressionPactExpired,
          game_seconds,
          p.faction_a,
          p.faction_b,
          0,
          0,
      });
    }
  }

  // 5. Expire finished City Policies.
  for (auto it = state.city_hall.active_city_policies.begin();
       it != state.city_hall.active_city_policies.end();) {
    if (state.current_day_index >= it->expires_day) {
      const int32_t def_idx = FindCityPolicyDefIndex(it->policy_code);
      out_events.push_back(PoliticsEvent{
          PoliticsEventType::CityPolicyRepealed,
          game_seconds,
          def_idx,
          it->sponsor_faction_id,
          1, // 1 = expired naturally
          0,
      });
      it = state.city_hall.active_city_policies.erase(it);
    } else {
      ++it;
    }
  }

  // 6. City Hall regular (90-day) & special (7-day) election countdown.
  // Guard: if days_until_next_election <= 0 (e.g. corrupt/legacy save), fire immediately
  // instead of stalling permanently at 0.
  if (state.city_hall.days_until_next_election <= 0) {
    RunMayoralElection(state, ctx, game_seconds, out_events);
  } else {
    state.city_hall.days_until_next_election -= 1;
    if (state.city_hall.days_until_next_election <= 0) {
      RunMayoralElection(state, ctx, game_seconds, out_events);
    }
  }
}

void PoliticsEngine::StepWeek(
    PoliticsState& state,
    int32_t game_seconds,
    const PoliticsExternalContext& ctx,
    const std::unordered_map<int32_t, int32_t>& weekly_node_deltas,
    std::vector<PoliticsEvent>& out_events) const {
  // 1. Weekly party favor drift back toward ideological baseline.
  for (auto& f : state.factions) {
    const auto base = ComputeBaselinePartyFavor(f.faction_id, f.archetype);
    for (size_t i = 0; i < 3; ++i) {
      const double diff = base[i] - f.party_favor[i];
      if (std::abs(diff) <= defs_.tunables.weekly_favor_baseline_drift) {
        f.party_favor[i] = base[i];
      } else {
        f.party_favor[i] +=
            (diff > 0.0 ? 1.0 : -1.0) * defs_.tunables.weekly_favor_baseline_drift;
      }
    }
  }

  // 2. Anti-snowball coalition drift: fast growers & vultures push neighbors toward Hostile.
  for (auto& f : state.factions) {
    const auto dit = weekly_node_deltas.find(f.faction_id);
    const int32_t gained = (dit != weekly_node_deltas.end()) ? dit->second : 0;
    if (gained >= defs_.tunables.anti_snowball_weekly_node_gain_trigger) {
      f.coalition_heat += static_cast<double>(gained) * 12.0;
    }

    if (f.coalition_heat >= 25.0) {
      const auto nit = ctx.faction_neighbors.find(f.faction_id);
      if (nit != ctx.faction_neighbors.end()) {
        for (int32_t neighbor_fid : nit->second) {
          if (neighbor_fid == f.faction_id || neighbor_fid == kPoliticsScavFactionId) {
            continue;
          }
          auto* rel = FindOrCreateRelation(state, f.faction_id, neighbor_fid);
          if (rel == nullptr || rel->level == RelationLevel::Hostile) {
            continue;
          }
          const double rival_mul = rel->rivalry ? defs_.tunables.rivalry_coalition_drift_mul : 1.0;
          rel->drift_pressure -= f.coalition_heat * 0.5 * rival_mul;
          if (rel->drift_pressure <= -25.0) {
            rel->drift_pressure = 0.0;
            const RelationLevel downgraded =
                (rel->level == RelationLevel::Allied)
                    ? RelationLevel::Friendly
                    : (rel->level == RelationLevel::Friendly ? RelationLevel::Neutral
                                                             : RelationLevel::Hostile);
            SetRelation(state, rel->faction_a, rel->faction_b, downgraded, game_seconds, out_events);
          }
        }
      }
    }
    f.coalition_heat = std::max(0.0, f.coalition_heat - 8.0);
  }

  // 3. Weekly AI Mayor City Policy enactment (suspended while mayor_vacant == true).
  if (!state.city_hall.mayor_vacant &&
      state.city_hall.active_city_policies.size() < kMaxActiveCityPolicies) {
    bool active_war_or_civil_war = false;
    for (const auto& w : state.wars) {
      if (w.active) {
        active_war_or_civil_war = true;
        break;
      }
    }
    if (!active_war_or_civil_war) {
      for (const auto& f : state.factions) {
        if (f.civil_war_active) {
          active_war_or_civil_war = true;
          break;
        }
      }
    }

    int32_t corp_backers = 0;
    int32_t gang_backers = 0;
    for (int32_t bfid : state.city_hall.mayor_top_backers) {
      const auto* bf = FindFactionConst(state, bfid);
      const auto arch = (bf != nullptr) ? bf->archetype : FactionArchetype::Special;
      if (IsCorpAligned(bfid, arch)) {
        ++corp_backers;
      } else if (IsGangAligned(bfid, arch)) {
        ++gang_backers;
      }
    }

    int32_t best_idx = -1;
    double best_score = -1e9;
    for (size_t i = 0; i < defs_.city_policies.size(); ++i) {
      const auto& def = defs_.city_policies[i];
      if (IsCityPolicyActive(state, def.policy_code) ||
          IsCityPolicyCategoryOccupied(state, def.category)) {
        continue;
      }
      double score = 10.0;
      if (std::find(def.favored_parties.begin(), def.favored_parties.end(),
                    state.city_hall.seated_party) != def.favored_parties.end()) {
        score += 40.0;
      }
      // Top backers weight (+25).
      bool helps_corps = false;
      bool helps_gangs = false;
      for (const auto& sm : def.modifiers) {
        const bool positive =
            (sm.modifier.target == ModifierTarget::EconomyUpkeepMul ||
             sm.modifier.target == ModifierTarget::MaterielCostMul ||
             sm.modifier.target == ModifierTarget::TradeHostilePenalty)
                ? (sm.modifier.op == ModifierOp::Mul ? sm.modifier.value < 1.0 : sm.modifier.value < 0.0)
                : (sm.modifier.op == ModifierOp::Mul ? sm.modifier.value > 1.0 : sm.modifier.value > 0.0);
        if (positive && sm.scope == CityPolicyTargetScope::CorpAligned) helps_corps = true;
        if (positive && sm.scope == CityPolicyTargetScope::GangAligned) helps_gangs = true;
      }
      if ((corp_backers > gang_backers && helps_corps) ||
          (gang_backers > corp_backers && helps_gangs)) {
        score += 25.0;
      }
      // Crisis weight (+15).
      if (active_war_or_civil_war && def.category == CityPolicyCategory::Policing) {
        score += 15.0;
      } else if (!active_war_or_civil_war && def.category == CityPolicyCategory::DistrictInvestment) {
        score += 15.0;
      }
      score += NextUnitRandom(state) * 5.0;
      if (score > best_score) {
        best_score = score;
        best_idx = static_cast<int32_t>(i);
      }
    }

    if (best_idx >= 0) {
      const auto& chosen = defs_.city_policies[static_cast<size_t>(best_idx)];
      state.city_hall.active_city_policies.push_back(ActiveCityPolicy{
          chosen.policy_code,
          chosen.category,
          0, // Mayor's Office
          state.current_day_index,
          state.current_day_index + chosen.duration_days,
      });
      out_events.push_back(PoliticsEvent{
          PoliticsEventType::CityPolicyEnacted,
          game_seconds,
          best_idx,
          0,
          static_cast<int32_t>(chosen.category),
          chosen.duration_days,
      });
    }
  }
}

void PoliticsEngine::OnUpkeepDeficit(
    PoliticsState& state,
    int32_t faction_id,
    double severity,
    int32_t game_seconds,
    std::vector<PoliticsEvent>& out_events) const {
  const double clamped = std::clamp(severity, 0.0, 1.0);
  if (clamped <= 0.0) {
    return;
  }
  const double base_drain =
      defs_.tunables.deficit_satisfaction_drain_base *
      std::pow(clamped, defs_.tunables.deficit_curve_exponent);
  for (auto& b : state.blocs) {
    if (b.faction_id != faction_id) {
      continue;
    }
    b.satisfaction = std::clamp(b.satisfaction - base_drain * b.severity, 0.0, 100.0);
    UpdateBlocEscalation(state, b, game_seconds, out_events);
  }
}

void PoliticsEngine::OnBlocNodeLost(
    PoliticsState& state, int32_t faction_id, int32_t bloc_id) const {
  if (auto* b = FindBloc(state, bloc_id); b != nullptr && b->faction_id == faction_id) {
    b->satisfaction =
        std::clamp(b->satisfaction + defs_.tunables.node_lost_satisfaction_hit * b->severity, 0.0, 100.0);
  }
}

void PoliticsEngine::OnBlocLieutenantKilled(
    PoliticsState& state, int32_t faction_id, int32_t bloc_id) const {
  if (auto* b = FindBloc(state, bloc_id); b != nullptr && b->faction_id == faction_id) {
    b->satisfaction = std::clamp(
        b->satisfaction + defs_.tunables.lieutenant_death_satisfaction_hit * b->severity, 0.0, 100.0);
  }
}

void PoliticsEngine::OnBlocManpowerLost(
    PoliticsState& state,
    int32_t bloc_id,
    int32_t casualties,
    bool defending_other_bloc_node) const {
  if (casualties <= 0) {
    return;
  }
  if (auto* b = FindBloc(state, bloc_id); b != nullptr) {
    const double weight = defending_other_bloc_node
                              ? defs_.tunables.manpower_loss_other_bloc_weight
                              : defs_.tunables.manpower_loss_own_node_weight;
    b->satisfaction =
        std::clamp(b->satisfaction - static_cast<double>(casualties) * weight * b->severity, 0.0, 100.0);
  }
}

void PoliticsEngine::OnBlocNodeGranted(PoliticsState& state, int32_t bloc_id) const {
  if (auto* b = FindBloc(state, bloc_id); b != nullptr) {
    b->satisfaction =
        std::clamp(b->satisfaction + defs_.tunables.node_grant_satisfaction_bonus, 0.0, 100.0);
  }
}

} // namespace neon::sim
