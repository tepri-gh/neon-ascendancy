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
  for (size_t i = 0; i < defs_.policy_options.size(); ++i) {
    policy_index_[defs_.policy_options[i].option_code] = i;
  }
}

const PolicyOptionDef* PoliticsEngine::FindPolicyOption(const std::string& option_code) const {
  const auto it = policy_index_.find(option_code);
  return (it != policy_index_.end()) ? &defs_.policy_options[it->second] : nullptr;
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

  // 2. Seated Mayoral city-state modifiers (nulled while Mayoralty is vacant).
  if (!state.city_hall.mayor_vacant) {
    const bool corp = IsCorpAligned(faction_id, fac->archetype);
    const bool gang = IsGangAligned(faction_id, fac->archetype);
    switch (state.city_hall.seated_party) {
      case CityParty::ProCorp:
        if (corp) {
          out.push_back({ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 0.90});
          out.push_back({ModifierTarget::PillarInfluenceOutput, ModifierOp::Mul, 1.15});
        } else if (gang) {
          out.push_back({ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 1.10});
        }
        break;
      case CityParty::Federalist:
        out.push_back({ModifierTarget::NodeLoyaltyResist, ModifierOp::Add, 3.0});
        if (corp) {
          out.push_back({ModifierTarget::PillarEconomyOutput, ModifierOp::Mul, 0.95});
        }
        if (gang) {
          out.push_back({ModifierTarget::PillarInfluenceOutput, ModifierOp::Mul, 0.95});
        }
        break;
      case CityParty::ProGang:
        if (gang) {
          out.push_back({ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 0.90});
          out.push_back({ModifierTarget::PillarEconomyOutput, ModifierOp::Mul, 1.10});
        } else if (corp) {
          out.push_back({ModifierTarget::EconomyUpkeepMul, ModifierOp::Mul, 1.12});
        }
        break;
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

bool PoliticsEngine::EndorsePartyInElection(
    PoliticsState& state,
    int32_t faction_id,
    CityParty party,
    int64_t eddies_spent,
    double influence_spent) const {
  if (!LobbyParty(state, faction_id, party, eddies_spent, influence_spent)) {
    return false;
  }
  const double backing =
      (static_cast<double>(std::max<int64_t>(0, eddies_spent)) / 2500.0) +
      (std::max(0.0, influence_spent) * 0.5);
  state.city_hall.campaign_backing[PartyIndex(party)] += backing;
  state.city_hall.election_endorsers[faction_id] = party;
  return true;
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

  // Immediate dynamically generated replacement candidate.
  state.city_hall.party_candidates[pidx] =
      std::string(CityPartyName(target_party)) + "_replacement_" +
      std::to_string(state.rng_counter + 1);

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
    // Scandal also hurts the party aligned with the discovered sponsor.
    const auto archetype = sponsor != nullptr ? sponsor->archetype : FactionArchetype::Special;
    if (IsCorpAligned(sponsor_faction_id, archetype)) {
      state.city_hall.scandal_penalty[PartyIndex(CityParty::ProCorp)] += 15.0;
    } else if (IsGangAligned(sponsor_faction_id, archetype)) {
      state.city_hall.scandal_penalty[PartyIndex(CityParty::ProGang)] += 15.0;
    }
  }

  if (was_mayor) {
    state.city_hall.mayor_vacant = true;
    state.city_hall.is_special_election = true;
    state.city_hall.days_until_next_election = defs_.tunables.special_election_days;
  }

  res.ok = true;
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
  std::array<double, 3> scores = state.city_hall.civic_baseline;
  for (size_t i = 0; i < 3; ++i) {
    scores[i] += state.city_hall.campaign_backing[i];
    scores[i] -= state.city_hall.scandal_penalty[i];
  }

  // Aligned territorial influence contributes to party turnout.
  for (const auto& f : state.factions) {
    if (f.kind != FactionKind::Territorial || f.faction_id == kPoliticsScavFactionId) {
      continue;
    }
    const double inf = static_cast<double>(ComputeFactionTotalInfluence(state, f.faction_id, ctx));
    if (IsCorpAligned(f.faction_id, f.archetype)) {
      scores[PartyIndex(CityParty::ProCorp)] += inf * 0.5;
    } else if (IsGangAligned(f.faction_id, f.archetype)) {
      scores[PartyIndex(CityParty::ProGang)] += inf * 0.5;
    } else {
      scores[PartyIndex(CityParty::Federalist)] += inf * 0.5;
    }
  }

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
  state.city_hall.is_special_election = false;
  state.city_hall.days_until_next_election = defs_.tunables.regular_election_interval_days;
  state.city_hall.elections_held += 1;

  // Reward factions that endorsed the winning party.
  for (const auto& [fid, endorsed] : state.city_hall.election_endorsers) {
    if (endorsed == winner) {
      if (auto* fac = FindFaction(state, fid); fac != nullptr) {
        double& fav = fac->party_favor[best_idx];
        fav = std::clamp(fav + defs_.tunables.election_victory_backer_favor_bonus, 0.0, 100.0);
      }
    }
  }
  state.city_hall.campaign_backing = {0.0, 0.0, 0.0};
  state.city_hall.scandal_penalty = {0.0, 0.0, 0.0};
  state.city_hall.election_endorsers.clear();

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

  // 5. City Hall regular (90-day) & special (7-day) election countdown.
  if (state.city_hall.days_until_next_election > 0) {
    state.city_hall.days_until_next_election -= 1;
    if (state.city_hall.days_until_next_election == 0) {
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
