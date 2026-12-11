#include "faction_ai.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "assault.hpp"
#include "military.hpp"

namespace neon::sim {

namespace {

uint64_t SplitMix64(uint64_t x) {
  x += 0x9E3779B97F4A7C15ULL;
  x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
  x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
  return x ^ (x >> 31U);
}

int32_t TechTierByCategory(const FactionTechTiers& t, TechCategory cat) {
  switch (cat) {
    case TechCategory::Weapons:
      return t.weapons_tier;
    case TechCategory::Cyberware:
      return t.cyberware_tier;
    case TechCategory::Vehicles:
      return t.vehicles_tier;
    case TechCategory::Drugs:
      return t.drugs_tier;
    case TechCategory::Robotics:
      return t.robotics_tier;
  }
  return t.weapons_tier;
}

TechCategory PickWeeklyResearchCategory(const AiFactionSnapshot& fac) {
  // Choose the lowest tier category biased by archetype.
  const std::array<TechCategory, 5> order =
      (fac.archetype == FactionArchetype::Corporation)
          ? std::array<TechCategory, 5>{TechCategory::Robotics, TechCategory::Cyberware,
                                        TechCategory::Weapons, TechCategory::Vehicles,
                                        TechCategory::Drugs}
          : (fac.archetype == FactionArchetype::Tribe
                 ? std::array<TechCategory, 5>{TechCategory::Vehicles, TechCategory::Weapons,
                                               TechCategory::Cyberware, TechCategory::Drugs,
                                               TechCategory::Robotics}
                 : std::array<TechCategory, 5>{TechCategory::Weapons, TechCategory::Drugs,
                                               TechCategory::Cyberware, TechCategory::Vehicles,
                                               TechCategory::Robotics});

  TechCategory best = order[0];
  int32_t best_tier = TechTierByCategory(fac.tech_tiers, best);
  for (TechCategory c : order) {
    const int32_t tier = TechTierByCategory(fac.tech_tiers, c);
    if (tier < best_tier) {
      best_tier = tier;
      best = c;
    }
  }
  return best;
}

// Factions holding >= 2 nodes run one campaign; >= 9 nodes run two.
int32_t MaxCampaignsForNodeCount(int32_t node_count) {
  return (node_count >= 9) ? 2 : (node_count >= 2 ? 1 : 0);
}

bool IsCampaignActive(const FactionCampaign& c) {
  return c.phase != CampaignPhase::Done && c.phase != CampaignPhase::Aborted;
}

int32_t DeterministicAbortCooldownHours(const FactionAiTunables& t, int32_t node_id, int32_t camp_id) {
  const int32_t span = std::max(1, t.campaign_abort_cooldown_max_hours - t.campaign_abort_cooldown_min_hours + 1);
  const int32_t offset = std::abs(node_id * 7 + camp_id * 13) % span;
  return t.campaign_abort_cooldown_min_hours + offset;
}

// Selects the sponsoring internal bloc for a faction-sponsored contract:
// prefers an explicit bloc (battle bloc / owned node bloc), then a staging neighbor node's bloc
// controlled by the sponsor, then distributes deterministically across the faction's active blocs.
int32_t PickSponsorBlocId(
    const FactionAiWorldSnapshot& snap,
    int32_t sponsor_faction_id,
    int32_t preferred_bloc_id,
    int32_t target_node_id,
    int32_t salt) {
  if (sponsor_faction_id <= 0) {
    return 0;
  }
  const auto* fac = FactionAiEngine::FindFactionSnap(snap, sponsor_faction_id);
  std::vector<int32_t> active_blocs;
  if (fac != nullptr) {
    if (!fac->bloc_ids.empty()) {
      active_blocs = fac->bloc_ids;
    } else if (fac->leading_bloc_id > 0) {
      active_blocs.push_back(fac->leading_bloc_id);
    }
  }
  auto is_active = [&](int32_t bid) -> bool {
    if (bid <= 0) return false;
    if (active_blocs.empty()) return true;
    return std::find(active_blocs.begin(), active_blocs.end(), bid) != active_blocs.end();
  };

  if (is_active(preferred_bloc_id)) {
    return preferred_bloc_id;
  }

  if (target_node_id > 0) {
    if (const auto* tn = FactionAiEngine::FindNodeSnap(snap, target_node_id); tn != nullptr) {
      if (tn->controller_faction_id == sponsor_faction_id && is_active(tn->bloc_id)) {
        return tn->bloc_id;
      }
      std::vector<int32_t> staging_blocs;
      for (int32_t adj_id : tn->adjacent_node_ids) {
        const auto* adj = FactionAiEngine::FindNodeSnap(snap, adj_id);
        if (adj != nullptr && adj->controller_faction_id == sponsor_faction_id &&
            is_active(adj->bloc_id)) {
          staging_blocs.push_back(adj->bloc_id);
        }
      }
      if (!staging_blocs.empty()) {
        std::sort(staging_blocs.begin(), staging_blocs.end());
        staging_blocs.erase(std::unique(staging_blocs.begin(), staging_blocs.end()),
                            staging_blocs.end());
        const size_t idx =
            static_cast<size_t>(std::abs(salt * 31 + target_node_id * 17)) % staging_blocs.size();
        return staging_blocs[idx];
      }
    }
  }

  if (active_blocs.empty()) {
    return 0;
  }
  const size_t idx =
      static_cast<size_t>(std::abs(salt * 31 + target_node_id * 17 + sponsor_faction_id * 13)) %
      active_blocs.size();
  return active_blocs[idx];
}

bool IsOfferedContractBlockedByStanding(
    const DynamicContract& c, const FactionAiWorldSnapshot& snap, int32_t game_seconds) {
  if (c.status != ContractStatus::Offered) {
    return false;
  }
  if (c.sponsor_faction_id > 0 && snap.player_faction_id != c.sponsor_faction_id &&
      snap.GetPlayerFactionStanding(c.sponsor_faction_id) <= kHostileStandingThreshold) {
    return true;
  }
  if (c.fixer_id > 0 && snap.IsFixerLockedOut(c.fixer_id, game_seconds)) {
    return true;
  }
  return false;
}

int64_t BaseRewardForContractKind(const FactionAiTunables& t, ContractKind kind) {
  switch (kind) {
    case ContractKind::AssaultSupport:
      return t.base_reward_assault;
    case ContractKind::NodeDefense:
      return t.base_reward_defense;
    case ContractKind::CovertWiretap:
      return t.base_reward_covert_wiretap;
    case ContractKind::CovertSabotage:
      return t.base_reward_covert_sabotage;
    case ContractKind::CovertDataHeist:
      return t.base_reward_covert_data_heist;
    case ContractKind::CovertScandalLeak:
      return t.base_reward_covert_scandal;
    case ContractKind::CovertAssassination:
      return t.base_reward_covert_assassination;
    case ContractKind::LoyaltyStabilize:
      return t.base_reward_loyalty;
    case ContractKind::SupplyRun:
      return t.base_reward_supply_run;
    case ContractKind::CovertRecon:
      return t.base_reward_covert_recon;
    case ContractKind::CovertInformantKill:
      return t.base_reward_covert_informant;
    case ContractKind::FixerInformantHit:
      return t.base_reward_fixer_informant;
    case ContractKind::WhistleblowerDrop:
      return t.base_reward_whistleblower;
    case ContractKind::BlackMarketDrop:
      return t.base_reward_black_market;
    case ContractKind::RogueDataWipe:
      return t.base_reward_rogue_wipe;
    case ContractKind::NcpdBounty:
      return 0;  // Bounty pay comes from its threat tier (bounty_plan), not the fixer table.
  }
  return t.base_reward_covert_sabotage;
}

void FillCovertContractCopy(ContractKind ck, const std::string& nlabel, std::string& title, std::string& briefing) {
  switch (ck) {
    case ContractKind::CovertWiretap:
      title = "Plant Wiretap at " + nlabel;
      briefing = "Slip past security and jack a persistent listening daemon into their subnet.";
      break;
    case ContractKind::CovertSabotage:
      title = "Sabotage Infrastructure at " + nlabel;
      briefing = "Cripple garrison comms and power relays ahead of upcoming operations.";
      break;
    case ContractKind::CovertDataHeist:
      title = "Extract R&D Schematics at " + nlabel;
      briefing = "Breach their local terminal and exfiltrate proprietary research schematics.";
      break;
    case ContractKind::CovertScandalLeak:
      title = "Exfiltrate Dossier at " + nlabel;
      briefing = "Pull compromising records from their local subnet and leak them to N54.";
      break;
    case ContractKind::CovertAssassination:
      title = "Eliminate Commander at " + nlabel;
      briefing = "Neutralize the sector commander to fracture local garrison leadership.";
      break;
    case ContractKind::CovertRecon:
      title = "Recon Sweep: " + nlabel;
      briefing = "Infiltrate the perimeter, scan security subnets, and map patrol rotations.";
      break;
    case ContractKind::CovertInformantKill:
      title = "Eliminate Informant at " + nlabel;
      briefing = "Locate and neutralize the garrison's marked field informant without tipping off leadership.";
      break;
    default:
      title = "Covert Operation at " + nlabel;
      briefing = "Execute covert preparation at " + nlabel + ".";
      break;
  }
}

void FillFixerContractCopy(
    FixerId fixer, ContractKind ck, const std::string& nlabel, std::string& title, std::string& briefing) {
  const std::string fname = FixerDisplayName(fixer);
  const bool is_dex = (fixer == FixerId::DexterDeShawn);
  switch (ck) {
    case ContractKind::FixerInformantHit:
      title = (is_dex ? "Major League Hit: " : "Silence Informant at ") + nlabel;
      briefing = fname + (is_dex
                              ? " has a high-stakes Afterlife client paying top eddies to flatline a compromised informant at "
                              : " needs a loose-lipped field informant at ") +
                 nlabel + (is_dex ? ". Stay quiet for a Ghost Bonus." : " permanently silenced. Stay quiet for a Ghost Bonus.");
      break;
    case ContractKind::WhistleblowerDrop:
      title = (is_dex ? "Afterlife Leak: " : "Whistleblower Drop at ") + nlabel;
      briefing = fname + " arranged a dead-drop whistleblower cache on an internal terminal at " +
                 nlabel + ". Jack in, pull the archive, and ghost out for a +25% bonus.";
      break;
    case ContractKind::BlackMarketDrop:
      title = "Black-Market Drop: " + nlabel;
      briefing = fname + " needs discreet hardware delivered to the staging curb near " +
                 nlabel + ". Drop the parcel and clear the area.";
      break;
    case ContractKind::RogueDataWipe:
      title = (is_dex ? "Major League Wipe: " : "Rogue Data Wipe at ") + nlabel;
      briefing = fname + "'s client wants incriminating black-box logs scrubbed from a terminal inside " +
                 nlabel + ". Purge the cores undetected for a Ghost Bonus.";
      break;
    default:
      title = "Fixer Gig: " + nlabel;
      briefing = fname + " has freelance work waiting at " + nlabel + ".";
      break;
  }
}

} // namespace

const char* StrategicPostureName(StrategicPosture p) {
  switch (p) {
    case StrategicPosture::Consolidate:
      return "consolidate";
    case StrategicPosture::Expand:
      return "expand";
    case StrategicPosture::Defend:
      return "defend";
    case StrategicPosture::TechPush:
      return "tech_push";
    case StrategicPosture::Opportunist:
      return "opportunist";
    case StrategicPosture::SwarmRaid:
      return "swarm_raid";
  }
  return "consolidate";
}

const char* CampaignPhaseName(CampaignPhase p) {
  switch (p) {
    case CampaignPhase::SelectingTarget:
      return "selecting_target";
    case CampaignPhase::Recon:
      return "recon";
    case CampaignPhase::CovertPrep:
      return "covert_prep";
    case CampaignPhase::ReadyToStrike:
      return "ready_to_strike";
    case CampaignPhase::Assaulting:
      return "assaulting";
    case CampaignPhase::Consolidating:
      return "consolidating";
    case CampaignPhase::Done:
      return "done";
    case CampaignPhase::Aborted:
      return "aborted";
  }
  return "selecting_target";
}

const char* ContractKindName(ContractKind k) {
  switch (k) {
    case ContractKind::AssaultSupport:
      return "assault_support";
    case ContractKind::NodeDefense:
      return "node_defense";
    case ContractKind::CovertWiretap:
      return "covert_wiretap";
    case ContractKind::CovertSabotage:
      return "covert_sabotage";
    case ContractKind::CovertDataHeist:
      return "covert_data_heist";
    case ContractKind::CovertScandalLeak:
      return "covert_scandal_leak";
    case ContractKind::CovertAssassination:
      return "covert_assassination";
    case ContractKind::LoyaltyStabilize:
      return "loyalty_stabilize";
    case ContractKind::SupplyRun:
      return "supply_run";
    case ContractKind::NcpdBounty:
      return "ncpd_bounty";
    case ContractKind::CovertRecon:
      return "covert_recon";
    case ContractKind::CovertInformantKill:
      return "covert_informant_kill";
    case ContractKind::FixerInformantHit:
      return "fixer_informant_hit";
    case ContractKind::WhistleblowerDrop:
      return "whistleblower_drop";
    case ContractKind::BlackMarketDrop:
      return "black_market_drop";
    case ContractKind::RogueDataWipe:
      return "rogue_data_wipe";
  }
  return "assault_support";
}

const char* FixerDisplayName(FixerId fixer) {
  switch (fixer) {
    case FixerId::ReginaJones:
      return "Regina Jones";
    case FixerId::WakakoOkada:
      return "Wakako Okada";
    case FixerId::PadreIbarra:
      return "Padre Ibarra";
    case FixerId::ElCapitan:
      return "Muamar \"El Capitan\" Reyes";
    case FixerId::MrHands:
      return "Mr. Hands";
    case FixerId::DinoDinovic:
      return "Dino Dinovic";
    case FixerId::DakotaSmith:
      return "Dakota Smith";
    case FixerId::DexterDeShawn:
      return "Dexter DeShawn";
    case FixerId::None:
      break;
  }
  return "Independent Fixer";
}

const char* FixerDisplayNameById(int32_t fixer_id) {
  if (fixer_id < 1 || fixer_id > 8) {
    return FixerDisplayName(FixerId::None);
  }
  return FixerDisplayName(static_cast<FixerId>(fixer_id));
}

FixerId FixerForDistrict(int32_t district_id) {
  switch (district_id) {
    case 1:
      return FixerId::ReginaJones; // Watson
    case 2:
      return FixerId::WakakoOkada; // Westbrook
    case 3:
      return FixerId::PadreIbarra; // Heywood
    case 4:
      return FixerId::ElCapitan; // Santo Domingo
    case 5:
    case 8:
      return FixerId::MrHands; // Pacifica + Dogtown
    case 6:
    case 9:
      return FixerId::DinoDinovic; // City Center (+ Morro Rock)
    case 7:
      return FixerId::DakotaSmith; // Badlands
    default:
      return FixerId::ReginaJones;
  }
}

bool IsCovertContractKind(ContractKind kind) {
  switch (kind) {
    case ContractKind::CovertWiretap:
    case ContractKind::CovertSabotage:
    case ContractKind::CovertDataHeist:
    case ContractKind::CovertScandalLeak:
    case ContractKind::CovertAssassination:
    case ContractKind::CovertRecon:
    case ContractKind::CovertInformantKill:
    case ContractKind::FixerInformantHit:
    case ContractKind::WhistleblowerDrop:
    case ContractKind::RogueDataWipe:
      return true;
    default:
      return false;
  }
}

bool IsIndependentFixerContractKind(ContractKind kind) {
  switch (kind) {
    case ContractKind::FixerInformantHit:
    case ContractKind::WhistleblowerDrop:
    case ContractKind::BlackMarketDrop:
    case ContractKind::RogueDataWipe:
      return true;
    default:
      return false;
  }
}

ContractKind ContractKindForCovertOp(CovertOpKind op_kind) {
  switch (op_kind) {
    case CovertOpKind::Wiretap:
      return ContractKind::CovertWiretap;
    case CovertOpKind::SabotageNode:
    case CovertOpKind::FomentUnrest:
      return ContractKind::CovertSabotage;
    case CovertOpKind::StealResearch:
      return ContractKind::CovertDataHeist;
    case CovertOpKind::LeakScandal:
      return ContractKind::CovertScandalLeak;
    case CovertOpKind::AssassinatePolitician:
    case CovertOpKind::AssassinateLieutenant:
    case CovertOpKind::AssassinateLeader:
      return ContractKind::CovertAssassination;
    case CovertOpKind::ReconSweep:
      return ContractKind::CovertRecon;
    case CovertOpKind::EliminateInformant:
      return ContractKind::CovertInformantKill;
  }
  return ContractKind::CovertSabotage;
}

std::optional<CovertOpKind> CovertOpForContractKind(ContractKind kind) {
  switch (kind) {
    case ContractKind::CovertWiretap:
      return CovertOpKind::Wiretap;
    case ContractKind::CovertSabotage:
      return CovertOpKind::SabotageNode;
    case ContractKind::CovertDataHeist:
      return CovertOpKind::StealResearch;
    case ContractKind::CovertScandalLeak:
      return CovertOpKind::LeakScandal;
    case ContractKind::CovertAssassination:
      return CovertOpKind::AssassinateLieutenant;
    case ContractKind::CovertRecon:
      return CovertOpKind::ReconSweep;
    case ContractKind::CovertInformantKill:
      return CovertOpKind::EliminateInformant;
    case ContractKind::AssaultSupport:
    case ContractKind::NodeDefense:
    case ContractKind::LoyaltyStabilize:
    case ContractKind::SupplyRun:
    case ContractKind::FixerInformantHit:
    case ContractKind::WhistleblowerDrop:
    case ContractKind::BlackMarketDrop:
    case ContractKind::RogueDataWipe:
    case ContractKind::NcpdBounty:
      return std::nullopt;
  }
  return std::nullopt;
}

FactionAiTunables DefaultFactionAiTunables() {
  return FactionAiTunables{};
}

FactionAiEngine::FactionAiEngine(FactionAiTunables tunables)
    : tunables_(std::move(tunables)) {}

FactionAiState FactionAiEngine::CreateInitialState(uint64_t rng_seed) const {
  FactionAiState st;
  st.rng_seed = rng_seed;
  return st;
}

double FactionAiEngine::NextUnitRandom(FactionAiState& state) const {
  state.rng_counter += 1;
  const uint64_t h = SplitMix64(state.rng_seed ^ (state.rng_counter * 0x9E3779B97F4A7C15ULL));
  return static_cast<double>(h >> 11U) * (1.0 / 9007199254740992.0);
}

const FactionPostureState* FactionAiEngine::FindPostureConst(
    const FactionAiState& state, int32_t faction_id) {
  for (const auto& p : state.postures) {
    if (p.faction_id == faction_id) {
      return &p;
    }
  }
  return nullptr;
}

FactionPostureState* FactionAiEngine::FindPosture(
    FactionAiState& state, int32_t faction_id) {
  for (auto& p : state.postures) {
    if (p.faction_id == faction_id) {
      return &p;
    }
  }
  return nullptr;
}

FactionPostureState& FactionAiEngine::FindOrCreatePosture(
    FactionAiState& state, int32_t faction_id) const {
  if (auto* p = FindPosture(state, faction_id); p != nullptr) {
    return *p;
  }
  state.postures.push_back(FactionPostureState{faction_id, StrategicPosture::Consolidate, 0, 0});
  return state.postures.back();
}

const FactionCampaign* FactionAiEngine::FindCampaignConst(
    const FactionAiState& state, int32_t campaign_id) {
  for (const auto& c : state.campaigns) {
    if (c.campaign_id == campaign_id) {
      return &c;
    }
  }
  return nullptr;
}

FactionCampaign* FactionAiEngine::FindCampaign(
    FactionAiState& state, int32_t campaign_id) {
  for (auto& c : state.campaigns) {
    if (c.campaign_id == campaign_id) {
      return &c;
    }
  }
  return nullptr;
}

const DynamicContract* FactionAiEngine::FindContractConst(
    const FactionAiState& state, int32_t contract_id) {
  for (const auto& c : state.contracts) {
    if (c.contract_id == contract_id) {
      return &c;
    }
  }
  return nullptr;
}

DynamicContract* FactionAiEngine::FindContract(FactionAiState& state, int32_t contract_id) {
  for (auto& c : state.contracts) {
    if (c.contract_id == contract_id) {
      return &c;
    }
  }
  return nullptr;
}

size_t FactionAiEngine::CountContractsByStatus(
    const FactionAiState& state, ContractStatus status) {
  size_t count = 0;
  for (const auto& c : state.contracts) {
    if (c.status == status) {
      ++count;
    }
  }
  return count;
}

const AiFactionSnapshot* FactionAiEngine::FindFactionSnap(
    const FactionAiWorldSnapshot& snap, int32_t faction_id) {
  for (const auto& f : snap.factions) {
    if (f.faction_id == faction_id) {
      return &f;
    }
  }
  return nullptr;
}

const AiNodeSnapshot* FactionAiEngine::FindNodeSnap(
    const FactionAiWorldSnapshot& snap, int32_t node_id) {
  for (const auto& n : snap.nodes) {
    if (n.node_id == node_id) {
      return &n;
    }
  }
  return nullptr;
}

bool FactionAiEngine::HasDuplicateOpenContract(
    const FactionAiState& state, ContractKind kind, int32_t sponsor_id, int32_t node_id) {
  for (const auto& c : state.contracts) {
    if ((c.status == ContractStatus::Offered || c.status == ContractStatus::Accepted) &&
        c.kind == kind && c.sponsor_faction_id == sponsor_id && c.target_node_id == node_id) {
      return true;
    }
  }
  return false;
}

bool FactionAiEngine::HasOpenContractOfKind(
    const FactionAiState& state, ContractKind kind, int32_t sponsor_id) {
  return std::any_of(state.contracts.begin(), state.contracts.end(), [&](const DynamicContract& c) {
    return (c.status == ContractStatus::Offered || c.status == ContractStatus::Accepted) &&
           c.kind == kind && c.sponsor_faction_id == sponsor_id;
  });
}

bool FactionAiEngine::HasOpenContractForOp(const FactionAiState& state, int32_t op_id) {
  if (op_id <= 0) return false;
  for (const auto& c : state.contracts) {
    if ((c.status == ContractStatus::Offered || c.status == ContractStatus::Accepted) &&
        c.linked_op_id == op_id) {
      return true;
    }
  }
  return false;
}

bool FactionAiEngine::HasOpenContractForFixer(const FactionAiState& state, int32_t fixer_id) {
  if (fixer_id <= 0) return false;
  for (const auto& c : state.contracts) {
    if ((c.status == ContractStatus::Offered || c.status == ContractStatus::Accepted) &&
        c.fixer_id == fixer_id) {
      return true;
    }
  }
  return false;
}

bool FactionAiEngine::IsContractStillValid(
    const DynamicContract& c, const FactionAiWorldSnapshot& snap) {
  if (c.linked_op_id > 0) {
    bool op_active = false;
    for (const auto& op : snap.active_ops) {
      if (op.op_id == c.linked_op_id && op.active) {
        op_active = true;
        break;
      }
    }
    if (!op_active) {
      return false;
    }
  }
  if (c.linked_battle_id > 0) {
    bool bat_active = false;
    for (const auto& b : snap.battles) {
      if (b.battle_id == c.linked_battle_id && b.active) {
        bat_active = true;
        break;
      }
    }
    if (!bat_active) {
      return false;
    }
  }

  const auto* node = (c.target_node_id > 0) ? FindNodeSnap(snap, c.target_node_id) : nullptr;
  switch (c.kind) {
    case ContractKind::AssaultSupport:
      return node != nullptr && node->controller_faction_id != c.sponsor_faction_id;
    case ContractKind::NodeDefense:
      return node != nullptr && node->controller_faction_id == c.sponsor_faction_id &&
             node->contested_by_faction_id > 0;
    case ContractKind::LoyaltyStabilize:
      return node != nullptr && node->controller_faction_id == c.sponsor_faction_id &&
             node->loyalty < 75.0;
    case ContractKind::SupplyRun: {
      const auto* sf = FindFactionSnap(snap, c.sponsor_faction_id);
      const bool node_disrupted = (node != nullptr && node->disruption_hours > 0);
      return sf != nullptr && (sf->has_supply_chokepoint || node_disrupted);
    }
    case ContractKind::CovertWiretap:
    case ContractKind::CovertSabotage:
    case ContractKind::CovertRecon:
    case ContractKind::CovertInformantKill:
      return node != nullptr && node->controller_faction_id != c.sponsor_faction_id;
    case ContractKind::CovertDataHeist:
    case ContractKind::CovertScandalLeak:
    case ContractKind::CovertAssassination:
      return FindFactionSnap(snap, c.target_faction_id) != nullptr;
    case ContractKind::NcpdBounty: {
      if (c.target_site_id <= 0) {
        return false;
      }
      if (c.status == ContractStatus::Offered && !snap.active_battle_sub_territories.empty()) {
        for (const auto& hs : snap.hustle_sites) {
          if (hs.site_id == c.target_site_id) {
            return snap.active_battle_sub_territories.find(hs.sub_territory_id) ==
                   snap.active_battle_sub_territories.end();
          }
        }
      }
      return true;
    }
    case ContractKind::FixerInformantHit:
    case ContractKind::WhistleblowerDrop:
    case ContractKind::BlackMarketDrop:
    case ContractKind::RogueDataWipe:
      if (node == nullptr) return false;
      if (snap.player_faction_id > 0 && node->controller_faction_id == snap.player_faction_id) {
        return false;
      }
      return true;
  }
  return true;
}

int64_t FactionAiEngine::ScaleFixerReward(
    int64_t base_reward, NodeSize size, int32_t tech_tier, bool dex_premium) const {
  double size_mul = 1.0;
  switch (size) {
    case NodeSize::Small:
      size_mul = 1.0;
      break;
    case NodeSize::Medium:
      size_mul = 1.25;
      break;
    case NodeSize::Large:
      size_mul = 1.55;
      break;
    case NodeSize::VeryLarge:
      size_mul = 1.85;
      break;
  }
  const int32_t clamped_tier = std::clamp(tech_tier, 1, 5);
  const double tech_mul = 1.0 + 0.08 * static_cast<double>(clamped_tier - 1);
  const double dex_mul = dex_premium ? 1.25 : 1.0;
  const double raw = static_cast<double>(base_reward) * size_mul * tech_mul * dex_mul;
  return std::max<int64_t>(1000, static_cast<int64_t>(std::llround(raw / 100.0)) * 100);
}

ContractActionResult FactionAiEngine::AcceptContract(
    FactionAiState& state,
    int32_t contract_id,
    int32_t game_seconds) const {
  ContractActionResult res;
  res.contract_id = contract_id;
  auto* c = FindContract(state, contract_id);
  if (c == nullptr) {
    res.error = "unknown contract_id";
    return res;
  }
  if (c->status != ContractStatus::Offered) {
    res.error = "contract is not available to accept";
    return res;
  }
  if (CountContractsByStatus(state, ContractStatus::Accepted) >=
      tunables_.max_active_player_contracts) {
    res.error = "player reached maximum concurrent accepted contracts";
    return res;
  }

  c->status = ContractStatus::Accepted;
  c->accepted_at_seconds = game_seconds;
  // Owner-locked rule: 48-hour hold window upon acceptance so sponsor never deadlocks.
  c->expires_at_seconds = game_seconds + tunables_.accepted_hold_window_hours * kSecondsPerHour;

  res.ok = true;
  res.events.push_back(MissionEvent{
      MissionEventType::ContractAccepted,
      game_seconds,
      c->contract_id,
      c->sponsor_faction_id,
      c->target_node_id,
      c->reward_eddies,
  });
  return res;
}

ContractActionResult FactionAiEngine::CompleteContract(
    FactionAiState& state,
    int32_t contract_id,
    bool succeeded,
    int32_t game_seconds,
    bool discovered) const {
  ContractActionResult res;
  res.contract_id = contract_id;
  auto* c = FindContract(state, contract_id);
  if (c == nullptr) {
    res.error = "unknown contract_id";
    return res;
  }
  if (c->status != ContractStatus::Accepted) {
    res.error = "contract is not currently accepted";
    return res;
  }

  c->status = succeeded ? ContractStatus::Completed : ContractStatus::Failed;
  res.ok = true;
  if (succeeded) {
    int64_t payout = c->reward_eddies;
    if (!discovered && IsCovertContractKind(c->kind) && tunables_.ghost_bonus_multiplier > 0.0) {
      payout += static_cast<int64_t>(
          std::llround(static_cast<double>(c->reward_eddies) * tunables_.ghost_bonus_multiplier));
    }
    res.reward_eddies = payout;
    res.performance_bonus = c->performance_bonus;
  }

  // Independent fixer gigs: 24h fixer cooldown, plus a 72h node cooldown after a run.
  StartFixerCooldown(state, *c, game_seconds);
  if (c->fixer_id > 0) {
    if (c->target_node_id > 0) {
      state.node_cooldowns[c->target_node_id] =
          std::max(state.node_cooldowns[c->target_node_id],
                   game_seconds + tunables_.fixer_node_cooldown_hours * kSecondsPerHour);
    }
  }

  res.events.push_back(MissionEvent{
      succeeded ? MissionEventType::ContractCompleted : MissionEventType::ContractFailed,
      game_seconds,
      c->contract_id,
      c->sponsor_faction_id,
      c->target_node_id,
      res.reward_eddies,
  });
  return res;
}

void FactionAiEngine::StartFixerCooldown(
    FactionAiState& state, const DynamicContract& c, int32_t game_seconds) const {
  if (c.fixer_id <= 0) {
    return;
  }
  auto& until = state.fixer_cooldowns[c.fixer_id];
  until = std::max(until, game_seconds + tunables_.fixer_cooldown_hours * kSecondsPerHour);
}

void FactionAiEngine::PruneOldTerminalContracts(FactionAiState& state, int32_t game_seconds) const {
  const int32_t max_age_sec = tunables_.terminal_contract_prune_days * kSecondsPerDay;
  state.contracts.erase(
      std::remove_if(
          state.contracts.begin(), state.contracts.end(),
          [&](const DynamicContract& c) {
            if (c.status == ContractStatus::Offered || c.status == ContractStatus::Accepted) {
              return false;
            }
            const int32_t ref_sec = std::max(c.offered_at_seconds, c.accepted_at_seconds);
            return (game_seconds - ref_sec) > max_age_sec;
          }),
      state.contracts.end());
}

void FactionAiEngine::AdvanceCampaignStates(
    FactionAiState& state,
    const FactionAiWorldSnapshot& snap,
    int32_t game_seconds) const {
  const int32_t prep_timeout_sec = tunables_.campaign_prep_timeout_hours * kSecondsPerHour;
  const int32_t ready_timeout_sec = tunables_.campaign_ready_timeout_days * kSecondsPerDay;
  const int32_t consolidate_done_sec = 48 * kSecondsPerHour;

  auto abort_with_cooldown = [&](FactionCampaign& camp) {
    camp.phase = CampaignPhase::Aborted;
    camp.phase_entered_seconds = game_seconds;
    camp.active_op_id = 0;
    camp.active_battle_id = 0;
    const int32_t cd_h = DeterministicAbortCooldownHours(tunables_, camp.target_node_id, camp.campaign_id);
    camp.retry_after_seconds = game_seconds + cd_h * kSecondsPerHour;
  };

  for (auto& camp : state.campaigns) {
    if (!IsCampaignActive(camp)) {
      continue;
    }
    const auto* tn = FindNodeSnap(snap, camp.target_node_id);
    if (tn == nullptr) {
      abort_with_cooldown(camp);
      continue;
    }

    // Track active battle resolution. An assault whose battle is gone failed to resolve for us.
    if (camp.phase == CampaignPhase::Assaulting &&
        (camp.active_battle_id <= 0 ||
         snap.battle_statuses.find(camp.active_battle_id) == snap.battle_statuses.end()) &&
        tn->controller_faction_id != camp.faction_id) {
      abort_with_cooldown(camp);
      continue;
    }
    if (camp.active_battle_id > 0) {
      const auto bit = snap.battle_statuses.find(camp.active_battle_id);
      if (bit != snap.battle_statuses.end()) {
        if (bit->second == BattleStatus::AttackerWon) {
          camp.active_battle_id = 0;
          camp.phase = CampaignPhase::Consolidating;
          camp.phase_entered_seconds = game_seconds;
        } else if (bit->second == BattleStatus::DefenderWon || bit->second == BattleStatus::Aborted) {
          abort_with_cooldown(camp);
          continue;
        }
      }
    }

    // Check target ownership transitions.
    if (tn->controller_faction_id == camp.faction_id) {
      if (camp.phase == CampaignPhase::Consolidating) {
        if (tn->title_faction_id == camp.faction_id || tn->has_active_claim ||
            (game_seconds - camp.phase_entered_seconds) >= consolidate_done_sec) {
          camp.phase = CampaignPhase::Done;
          camp.phase_entered_seconds = game_seconds;
        }
      } else if (camp.phase == CampaignPhase::Assaulting) {
        camp.phase = CampaignPhase::Consolidating;
        camp.phase_entered_seconds = game_seconds;
        camp.active_battle_id = 0;
      } else {
        camp.phase = CampaignPhase::Done;
        camp.phase_entered_seconds = game_seconds;
        camp.active_op_id = 0;
      }
      continue;
    } else if (camp.phase == CampaignPhase::Consolidating) {
      // Lost the node during consolidation.
      abort_with_cooldown(camp);
      continue;
    }

    // Update target faction if node flipped before assault.
    camp.target_faction_id = tn->controller_faction_id;
    camp.is_scav_target = (tn->controller_faction_id == kAiScavFactionId);

    // Abort if diplomatic barrier appeared before assault started.
    if (camp.phase != CampaignPhase::Assaulting && !camp.is_scav_target) {
      const RelationLevel rel = snap.GetRelation(camp.faction_id, camp.target_faction_id);
      if (snap.HasPact(camp.faction_id, camp.target_faction_id) ||
          rel == RelationLevel::Allied || rel == RelationLevel::Friendly) {
        abort_with_cooldown(camp);
        continue;
      }
    }

    // Track active covert op completion.
    if (camp.active_op_id > 0) {
      const auto oit = snap.op_statuses.find(camp.active_op_id);
      if (oit != snap.op_statuses.end()) {
        if (oit->second == CovertOpStatus::Succeeded) {
          camp.active_op_id = 0;
          if (camp.phase == CampaignPhase::Recon) {
            if (camp.is_scav_target) {
              camp.prep_ops_completed += 1;
              if (camp.prep_ops_completed >= camp.prep_ops_required) {
                camp.phase = CampaignPhase::ReadyToStrike;
                camp.phase_entered_seconds = game_seconds;
              } else {
                camp.phase = CampaignPhase::CovertPrep;
                camp.phase_entered_seconds = game_seconds;
              }
            } else {
              camp.phase = CampaignPhase::CovertPrep;
              camp.phase_entered_seconds = game_seconds;
            }
          } else if (camp.phase == CampaignPhase::CovertPrep) {
            camp.prep_ops_completed += 1;
            if (camp.prep_ops_completed >= camp.prep_ops_required) {
              camp.phase = CampaignPhase::ReadyToStrike;
              camp.phase_entered_seconds = game_seconds;
            }
          }
        } else if (oit->second == CovertOpStatus::Failed ||
                   oit->second == CovertOpStatus::Cancelled) {
          camp.active_op_id = 0;
        }
      } else {
        camp.active_op_id = 0;
      }
    }

    // Anti-deadlock timeouts: 96h in Recon/CovertPrep, 7d in ReadyToStrike.
    const int32_t elapsed = std::max(0, game_seconds - camp.phase_entered_seconds);
    if (camp.phase == CampaignPhase::Recon && elapsed >= prep_timeout_sec) {
      if (snap.GetSpyPenetration(camp.faction_id, camp.target_faction_id) >= 25.0) {
        camp.phase = camp.is_scav_target ? CampaignPhase::ReadyToStrike : CampaignPhase::CovertPrep;
        camp.phase_entered_seconds = game_seconds;
        camp.active_op_id = 0;
      } else {
        abort_with_cooldown(camp);
      }
    } else if (camp.phase == CampaignPhase::CovertPrep && elapsed >= prep_timeout_sec) {
      if (camp.prep_ops_completed >= 1) {
        camp.phase = CampaignPhase::ReadyToStrike;
        camp.phase_entered_seconds = game_seconds;
        camp.active_op_id = 0;
      } else {
        abort_with_cooldown(camp);
      }
    } else if (camp.phase == CampaignPhase::ReadyToStrike && elapsed >= ready_timeout_sec) {
      abort_with_cooldown(camp);
    }
  }

  // Prune old Done/Aborted campaigns after 7 days.
  const int32_t prune_camp_sec = 7 * kSecondsPerDay;
  state.campaigns.erase(
      std::remove_if(
          state.campaigns.begin(), state.campaigns.end(),
          [&](const FactionCampaign& c) {
            return !IsCampaignActive(c) && (game_seconds - c.phase_entered_seconds) > prune_camp_sec;
          }),
      state.campaigns.end());
}

void FactionAiEngine::StepHour(
    FactionAiState& state,
    const FactionAiWorldSnapshot& snap,
    int32_t game_seconds,
    std::vector<MissionEvent>& out_events) const {
  AdvanceCampaignStates(state, snap, game_seconds);

  for (auto& c : state.contracts) {
    if (c.status != ContractStatus::Offered && c.status != ContractStatus::Accepted) {
      continue;
    }

    if (game_seconds >= c.expires_at_seconds) {
      c.status = ContractStatus::Expired;
      StartFixerCooldown(state, c, game_seconds);
      out_events.push_back(MissionEvent{
          MissionEventType::ContractExpired,
          game_seconds,
          c.contract_id,
          c.linked_op_id,
          c.linked_battle_id,
          c.sponsor_faction_id,
      });
      continue;
    }

    // A campaign offer with no op behind it lapses once the campaign ends or runs its own op
    // (that op is then re-offered with linked_op_id so V can take it over).
    bool campaign_moved_on = false;
    if (c.status == ContractStatus::Offered && c.campaign_id > 0 && c.linked_op_id == 0) {
      const auto* camp = FindCampaignConst(state, c.campaign_id);
      campaign_moved_on = camp == nullptr || !IsCampaignActive(*camp) || camp->active_op_id > 0;
    }
    if (campaign_moved_on || !IsContractStillValid(c, snap) ||
        IsOfferedContractBlockedByStanding(c, snap, game_seconds)) {
      c.status = ContractStatus::Cancelled;
      StartFixerCooldown(state, c, game_seconds);
      out_events.push_back(MissionEvent{
          MissionEventType::ContractCancelled,
          game_seconds,
          c.contract_id,
          c.linked_op_id,
          c.linked_battle_id,
          c.sponsor_faction_id,
      });
    }
  }
}

int32_t FactionAiEngine::PickBestBorderTarget(
    const AiFactionSnapshot& fac,
    const FactionAiWorldSnapshot& snap,
    bool scav_mode,
    const FactionAiState* state,
    int32_t game_seconds,
    bool loose_reserve_for_recon,
    const std::unordered_set<int32_t>* exclude_nodes) const {
  // Gather candidate targets: adjacent nodes for normal factions; any small/medium non-HQ for Scavs.
  std::unordered_set<int32_t> candidates;
  if (scav_mode || fac.node_count == 0) {
    for (const auto& n : snap.nodes) {
      if (n.controller_faction_id != fac.faction_id && !n.is_hq &&
          (n.size == NodeSize::Small || n.size == NodeSize::Medium)) {
        candidates.insert(n.node_id);
      }
    }
  } else {
    for (const auto& n : snap.nodes) {
      if (n.controller_faction_id != fac.faction_id) {
        continue;
      }
      for (int32_t adj_id : n.adjacent_node_ids) {
        const auto* adj = FindNodeSnap(snap, adj_id);
        if (adj != nullptr && adj->controller_faction_id != fac.faction_id) {
          candidates.insert(adj_id);
        }
      }
    }
  }

  int32_t best_node = 0;
  double best_score = -1e9;
  const double req_ratio = scav_mode
                               ? tunables_.scav_assault_min_reserve_ratio
                               : (loose_reserve_for_recon ? 0.75 : tunables_.assault_min_reserve_ratio);

  std::vector<int32_t> sorted_cands(candidates.begin(), candidates.end());
  std::sort(sorted_cands.begin(), sorted_cands.end());

  for (int32_t nid : sorted_cands) {
    if (exclude_nodes != nullptr && exclude_nodes->find(nid) != exclude_nodes->end()) {
      continue;
    }
    if (state != nullptr) {
      bool already_campaigned = false;
      for (const auto& camp : state->campaigns) {
        if (camp.faction_id == fac.faction_id && camp.target_node_id == nid &&
            (IsCampaignActive(camp) || camp.retry_after_seconds > game_seconds)) {
          already_campaigned = true;
          break;
        }
      }
      if (already_campaigned) {
        continue;
      }
    }

    const auto* tn = FindNodeSnap(snap, nid);
    if (tn == nullptr || tn->contested_by_faction_id > 0) {
      continue;
    }
    const int32_t def_fid = tn->controller_faction_id;
    if (!scav_mode) {
      if (snap.HasPact(fac.faction_id, def_fid)) {
        continue;
      }
      const RelationLevel rel = snap.GetRelation(fac.faction_id, def_fid);
      if (rel == RelationLevel::Allied || rel == RelationLevel::Friendly) {
        continue;
      }
    }

    // Respect 72-hour civil-war anti-steamroll delay against targets in internal war!
    const auto* def_fac = FindFactionSnap(snap, def_fid);
    if (!scav_mode && def_fac != nullptr &&
        (def_fac->civil_war_active || def_fac->leadership_state == LeadershipState::InternalWar) &&
        def_fac->civil_war_hours_elapsed < tunables_.civil_war_vulture_delay_hours) {
      continue;
    }
    // Respect 7-day "Under the Radar" grace window for newly founded player orgs
    // unless already at war (so V isn't dogpiled on Day 1-7 unless V picks a fight).
    if (def_fac != nullptr && def_fac->founding_grace_until_seconds > game_seconds &&
        !snap.IsAtWar(fac.faction_id, def_fid)) {
      continue;
    }

    const int32_t def_hc = FixedGarrisonHeadcountForSize(tn->size);
    if (static_cast<double>(fac.leading_bloc_reserve_manpower) <
        static_cast<double>(def_hc) * req_ratio) {
      continue;
    }

    double score = 100.0 - static_cast<double>(def_hc) * 2.0;
    if (def_fid == kAiScavFactionId) {
      score += 45.0; // Factions strongly prioritize clearing adjacent Scav infestations first.
    }
    if (tn->title_faction_id == fac.faction_id) {
      score += 50.0; // Reclaiming titled homeland is highest priority.
    }
    if (snap.GetRelation(fac.faction_id, def_fid) == RelationLevel::Hostile) {
      score += 30.0;
    }
    if (tn->disruption_hours > 0) {
      score += 15.0; // Exploit sabotaged/disrupted garrisons.
    }
    if (tn->intel_compromised_hours > 0) {
      score += 12.0; // Exploit compromised informant intel.
    }
    if (tn->is_hq) {
      score -= 40.0; // HQs are heavily defended.
    }
    if (score > best_score) {
      best_score = score;
      best_node = nid;
    }
  }
  return best_node;
}

void FactionAiEngine::ClassifyPostures(
    FactionAiState& state,
    const FactionAiWorldSnapshot& snap,
    int32_t game_seconds,
    std::vector<MissionEvent>& out_events) const {
  for (const auto& fac : snap.factions) {
    if (fac.is_player_controlled || fac.faction_id <= 0) {
      continue;
    }

    auto& pst = FindOrCreatePosture(state, fac.faction_id);
    StrategicPosture next = StrategicPosture::Consolidate;

    if (fac.is_scav || fac.faction_id == kAiScavFactionId) {
      next = StrategicPosture::SwarmRaid;
    } else if (fac.civil_war_active || fac.leadership_state == LeadershipState::InternalWar ||
               fac.eddies < tunables_.assault_min_treasury_eddies) {
      next = StrategicPosture::Defend;
    } else {
      int32_t untitled_owned = 0;
      for (const auto& n : snap.nodes) {
        if (n.controller_faction_id == fac.faction_id && n.title_faction_id != fac.faction_id) {
          ++untitled_owned;
        }
      }
      if (untitled_owned > 0) {
        next = StrategicPosture::Consolidate;
      } else if (fac.archetype == FactionArchetype::Corporation && !fac.at_external_war) {
        next = StrategicPosture::TechPush;
      } else if (fac.leading_bloc_reserve_manpower >= 24 &&
                 fac.eddies >= tunables_.assault_min_treasury_eddies * 2) {
        next = StrategicPosture::Expand;
      } else {
        next = StrategicPosture::Opportunist;
      }
    }

    if (pst.posture != next) {
      pst.posture = next;
      out_events.push_back(MissionEvent{
          MissionEventType::PostureUpdated,
          game_seconds,
          fac.faction_id,
          static_cast<int32_t>(next),
          0,
          0,
      });
    }
  }
}

void FactionAiEngine::StepWeek(
    FactionAiState& state,
    const FactionAiWorldSnapshot& snap,
    int32_t game_seconds,
    std::vector<AiActionIntent>& out_intents,
    std::vector<MissionEvent>& out_events) const {
  ClassifyPostures(state, snap, game_seconds, out_events);

  int32_t updated_count = 0;
  for (const auto& fac : snap.factions) {
    if (fac.is_player_controlled || fac.faction_id <= 0) {
      continue;
    }

    // Weekly tech research direction (non-Scavs only; never interrupt an active funded Special Tech run).
    if (!fac.is_scav && fac.faction_id != kAiScavFactionId && !fac.research_focus_special) {
      AiActionIntent res_intent;
      res_intent.kind = AiActionKind::SetResearchFocus;
      res_intent.faction_id = fac.faction_id;
      res_intent.tech_category = PickWeeklyResearchCategory(fac);
      out_intents.push_back(res_intent);
    }
    ++updated_count;
  }

  out_events.push_back(MissionEvent{
      MissionEventType::WeeklyAiSummary,
      game_seconds,
      updated_count,
      static_cast<int32_t>(CountContractsByStatus(state, ContractStatus::Offered)),
      static_cast<int32_t>(CountContractsByStatus(state, ContractStatus::Accepted)),
      0,
  });
}

void FactionAiEngine::StepDay(
    FactionAiState& state,
    const FactionAiWorldSnapshot& snap,
    int32_t game_seconds,
    std::vector<AiActionIntent>& out_intents,
    std::vector<MissionEvent>& /*out_events*/) const {
  PruneOldTerminalContracts(state, game_seconds);
  AdvanceCampaignStates(state, snap, game_seconds);

  // 1. Settle any exhausted wars where one side's bloc War Support collapsed.
  for (const auto& w : snap.wars) {
    if (w.attacker_must_sue || w.defender_must_sue) {
      AiActionIntent peace;
      peace.kind = AiActionKind::SettlePeace;
      peace.war_id = w.war_id;
      peace.faction_id = w.attacker_must_sue ? w.defender_faction_id : w.attacker_faction_id;
      out_intents.push_back(peace);
    }
  }

  // 2. Daily operational pass per AI faction (deterministic sorted order).
  std::vector<const AiFactionSnapshot*> sorted_facs;
  sorted_facs.reserve(snap.factions.size());
  for (const auto& f : snap.factions) {
    if (!f.is_player_controlled && f.faction_id > 0) {
      sorted_facs.push_back(&f);
    }
  }
  std::sort(sorted_facs.begin(), sorted_facs.end(),
            [](const AiFactionSnapshot* a, const AiFactionSnapshot* b) {
              return a->faction_id < b->faction_id;
            });

  for (const auto* fac : sorted_facs) {
    auto& pst = FindOrCreatePosture(state, fac->faction_id);
    int32_t actions_used = 0;
    int32_t local_active_ops = fac->active_covert_ops;

    // --- Scav Swarm AI: purely opportunistic border raids, NEVER claims/espionage/politics ---
    if (fac->is_scav || fac->faction_id == kAiScavFactionId) {
      pst.posture = StrategicPosture::SwarmRaid;
      if (NextUnitRandom(state) <= tunables_.scav_daily_raid_chance) {
        const int32_t target_nid = PickBestBorderTarget(*fac, snap, true, &state, game_seconds);
        if (target_nid > 0 && fac->leading_bloc_id > 0) {
          const auto* tn = FindNodeSnap(snap, target_nid);
          const int32_t hc = (tn != nullptr) ? FixedGarrisonHeadcountForSize(tn->size) : 8;
          const int32_t troops = std::min(fac->leading_bloc_reserve_manpower,
                                          std::max(hc, static_cast<int32_t>(std::ceil(hc * 1.25))));
          AiActionIntent raid;
          raid.kind = AiActionKind::LaunchAssault;
          raid.faction_id = fac->faction_id;
          raid.bloc_id = fac->leading_bloc_id;
          raid.node_id = target_nid;
          raid.amount = troops;
          out_intents.push_back(raid);
        }
      }
      continue;
    }

    // --- Standard AI Faction Operational Priority ---
    // A. Loyalty intervention on threatened owned nodes.
    if (actions_used < tunables_.max_daily_actions_per_faction &&
        fac->eddies >= tunables_.loyalty_intervention_spend_eddies * 2) {
      for (const auto& n : snap.nodes) {
        if (n.controller_faction_id == fac->faction_id &&
            n.loyalty < tunables_.loyalty_intervention_threshold &&
            n.loyalty_spending_eddies < tunables_.loyalty_intervention_spend_eddies) {
          AiActionIntent loy;
          loy.kind = AiActionKind::SetLoyaltySpending;
          loy.faction_id = fac->faction_id;
          loy.node_id = n.node_id;
          loy.amount = static_cast<int32_t>(tunables_.loyalty_intervention_spend_eddies);
          out_intents.push_back(loy);
          ++actions_used;
          break;
        }
      }
    }

    // A2. Fund faction-exclusive Special Tech tier when prerequisites and Eddies are met.
    if (actions_used < tunables_.max_daily_actions_per_faction && fac->can_fund_special_tech &&
        !fac->research_focus_special) {
      AiActionIntent sp;
      sp.kind = AiActionKind::FundSpecialTech;
      sp.faction_id = fac->faction_id;
      out_intents.push_back(sp);
      ++actions_used;
    }

    // B. File City Hall claim on untitled controlled node (requires seated Mayor + influence).
    if (actions_used < tunables_.max_daily_actions_per_faction && !snap.mayor_vacant &&
        fac->political_influence >= tunables_.claim_min_political_influence) {
      for (const auto& n : snap.nodes) {
        if (n.controller_faction_id == fac->faction_id && n.title_faction_id != fac->faction_id &&
            !n.has_active_claim) {
          AiActionIntent clm;
          clm.kind = AiActionKind::FileClaim;
          clm.faction_id = fac->faction_id;
          clm.node_id = n.node_id;
          out_intents.push_back(clm);
          ++actions_used;
          break;
        }
      }
    }

    // Factions in InternalWar / Defend pause offensive campaigns & espionage.
    if (fac->civil_war_active || fac->leadership_state == LeadershipState::InternalWar ||
        pst.posture == StrategicPosture::Defend) {
      continue;
    }

    // C. Intel-First Campaign Pipeline: select targets and advance Recon -> CovertPrep -> Strike.
    const int32_t max_campaigns = MaxCampaignsForNodeCount(fac->node_count);
    int32_t active_campaigns = 0;
    for (const auto& camp : state.campaigns) {
      if (camp.faction_id == fac->faction_id && IsCampaignActive(camp)) {
        ++active_campaigns;
      }
    }

    const bool posture_allows_campaign =
        (pst.posture == StrategicPosture::Expand || pst.posture == StrategicPosture::Opportunist ||
         pst.posture == StrategicPosture::TechPush);
    while (posture_allows_campaign && active_campaigns < max_campaigns) {
      const int32_t target_nid = PickBestBorderTarget(
          *fac, snap, false, &state, game_seconds, true);
      if (target_nid <= 0) {
        break;
      }
      const auto* tn = FindNodeSnap(snap, target_nid);
      if (tn == nullptr) {
        break;
      }
      FactionCampaign camp;
      camp.campaign_id = state.next_campaign_id++;
      camp.faction_id = fac->faction_id;
      camp.target_node_id = target_nid;
      camp.target_faction_id = tn->controller_faction_id;
      camp.is_scav_target = (tn->controller_faction_id == kAiScavFactionId);
      camp.prep_ops_required =
          camp.is_scav_target
              ? 1
              : ((tn->size == NodeSize::Large || tn->size == NodeSize::VeryLarge || tn->is_hq) ? 2 : 1);
      const double pen = snap.GetSpyPenetration(fac->faction_id, camp.target_faction_id);
      camp.phase = (pen >= 25.0) ? CampaignPhase::CovertPrep : CampaignPhase::Recon;
      camp.phase_entered_seconds = game_seconds;
      state.campaigns.push_back(camp);
      ++active_campaigns;
    }

    // Sync posture planned_target_* from primary active campaign (or best border target fallback).
    int32_t primary_target_nid = 0;
    int32_t primary_target_fid = 0;
    for (const auto& camp : state.campaigns) {
      if (camp.faction_id == fac->faction_id && IsCampaignActive(camp)) {
        primary_target_nid = camp.target_node_id;
        primary_target_fid = camp.target_faction_id;
        break;
      }
    }
    pst.planned_target_node_id = primary_target_nid;
    pst.planned_target_faction_id = primary_target_fid;

    // Drive active campaigns forward in phase order. V running an accepted contract for a
    // campaign is that campaign's prep op, so the faction waits for it.
    auto v_runs_campaign = [&](int32_t campaign_id) {
      return std::any_of(state.contracts.begin(), state.contracts.end(), [&](const DynamicContract& c) {
        return c.status == ContractStatus::Accepted && c.campaign_id == campaign_id;
      });
    };
    for (auto& camp : state.campaigns) {
      if (actions_used >= tunables_.max_daily_actions_per_faction) {
        break;
      }
      if (camp.faction_id != fac->faction_id || !IsCampaignActive(camp) ||
          v_runs_campaign(camp.campaign_id)) {
        continue;
      }
      const auto* tn = FindNodeSnap(snap, camp.target_node_id);
      if (tn == nullptr) {
        continue;
      }

      if (camp.phase == CampaignPhase::Recon) {
        if (camp.active_op_id == 0 && local_active_ops < fac->max_covert_ops &&
            fac->intel >= tunables_.espionage_min_intel && fac->eddies >= 2000) {
          AiActionIntent op;
          op.kind = AiActionKind::LaunchEspionageOp;
          op.faction_id = fac->faction_id;
          op.target_faction_id = camp.target_faction_id;
          op.node_id = camp.target_node_id;
          op.campaign_id = camp.campaign_id;
          op.covert_op_kind = (!camp.is_scav_target && tn->is_wiretap_eligible &&
                               NextUnitRandom(state) < 0.45)
                                  ? CovertOpKind::Wiretap
                                  : CovertOpKind::ReconSweep;
          op.contractor_tier = (fac->eddies > 60000) ? ContractorTier::Pro : ContractorTier::Street;
          out_intents.push_back(op);
          ++actions_used;
          ++local_active_ops;
        }
      } else if (camp.phase == CampaignPhase::CovertPrep) {
        if (camp.active_op_id == 0 && local_active_ops < fac->max_covert_ops &&
            fac->intel >= 22.0 && fac->eddies >= tunables_.espionage_min_eddies) {
          AiActionIntent op;
          op.kind = AiActionKind::LaunchEspionageOp;
          op.faction_id = fac->faction_id;
          op.target_faction_id = camp.target_faction_id;
          op.node_id = camp.target_node_id;
          op.campaign_id = camp.campaign_id;
          if (tn->disruption_hours == 0 &&
              (camp.prep_ops_completed == 0 || NextUnitRandom(state) < 0.5)) {
            op.covert_op_kind = CovertOpKind::SabotageNode;
          } else if (tn->intel_compromised_hours == 0) {
            op.covert_op_kind = CovertOpKind::EliminateInformant;
          } else if (!camp.is_scav_target && tn->is_wiretap_eligible) {
            op.covert_op_kind = CovertOpKind::Wiretap;
          } else {
            op.covert_op_kind = CovertOpKind::SabotageNode;
          }
          op.contractor_tier = (fac->eddies > 60000) ? ContractorTier::Pro : ContractorTier::Street;
          out_intents.push_back(op);
          ++actions_used;
          ++local_active_ops;
        }
      } else if (camp.phase == CampaignPhase::ReadyToStrike) {
        const auto* def_fac = FindFactionSnap(snap, camp.target_faction_id);
        const bool blocked_civil_war =
            !camp.is_scav_target && def_fac != nullptr &&
            (def_fac->civil_war_active || def_fac->leadership_state == LeadershipState::InternalWar) &&
            def_fac->civil_war_hours_elapsed < tunables_.civil_war_vulture_delay_hours;
        const bool blocked_diplo =
            !camp.is_scav_target &&
            (snap.HasPact(fac->faction_id, camp.target_faction_id) ||
             snap.GetRelation(fac->faction_id, camp.target_faction_id) == RelationLevel::Allied ||
             snap.GetRelation(fac->faction_id, camp.target_faction_id) == RelationLevel::Friendly);
        if (!blocked_civil_war && !blocked_diplo && tn->contested_by_faction_id == 0 &&
            fac->leading_bloc_id > 0 && fac->eddies >= tunables_.assault_min_treasury_eddies) {
          const int32_t hc = FixedGarrisonHeadcountForSize(tn->size);
          if (static_cast<double>(fac->leading_bloc_reserve_manpower) >=
              static_cast<double>(hc) * tunables_.assault_min_reserve_ratio) {
            const int32_t troops = std::min(
                fac->leading_bloc_reserve_manpower,
                std::min(kMaxAssaultSquadSize,
                         static_cast<int32_t>(std::ceil(static_cast<double>(hc) * 1.4))));
            if (troops >= hc) {
              AiActionIntent atk;
              atk.kind = AiActionKind::LaunchAssault;
              atk.faction_id = fac->faction_id;
              atk.bloc_id = fac->leading_bloc_id;
              atk.node_id = camp.target_node_id;
              atk.amount = troops;
              atk.campaign_id = camp.campaign_id;
              out_intents.push_back(atk);
              ++actions_used;
            }
          }
        }
      }
    }

    // D. TechPush StealResearch bonus pass if a corp still has spare actions & op slots.
    if (actions_used < tunables_.max_daily_actions_per_faction &&
        pst.posture == StrategicPosture::TechPush &&
        local_active_ops < fac->max_covert_ops &&
        fac->intel >= 35.0 && fac->eddies >= 16000) {
      for (const auto& other : snap.factions) {
        if (other.faction_id == fac->faction_id || other.is_scav) continue;
        if (other.tech_tiers.weapons_tier > fac->tech_tiers.weapons_tier ||
            other.tech_tiers.cyberware_tier > fac->tech_tiers.cyberware_tier ||
            other.tech_tiers.robotics_tier > fac->tech_tiers.robotics_tier) {
          AiActionIntent op;
          op.kind = AiActionKind::LaunchEspionageOp;
          op.faction_id = fac->faction_id;
          op.target_faction_id = other.faction_id;
          op.covert_op_kind = CovertOpKind::StealResearch;
          op.tech_category = (other.tech_tiers.robotics_tier > fac->tech_tiers.robotics_tier)
                                 ? TechCategory::Robotics
                                 : (other.tech_tiers.cyberware_tier > fac->tech_tiers.cyberware_tier
                                        ? TechCategory::Cyberware
                                        : TechCategory::Weapons);
          op.contractor_tier = ContractorTier::Pro;
          out_intents.push_back(op);
          ++actions_used;
          ++local_active_ops;
          break;
        }
      }
    }

    // E. Pre-election City Hall lobbying if election is within 14 days.
    if (actions_used < tunables_.max_daily_actions_per_faction && snap.days_until_election <= 14 &&
        fac->political_influence >= 15.0) {
      AiActionIntent lob;
      lob.kind = AiActionKind::LobbyCityHall;
      lob.faction_id = fac->faction_id;
      lob.party = fac->preferred_party;
      out_intents.push_back(lob);
      ++actions_used;
    }
  }
}

void FactionAiEngine::LinkCampaignOp(FactionAiState& state, int32_t campaign_id, int32_t op_id) {
  auto* camp = FindCampaign(state, campaign_id);
  if (camp != nullptr && op_id > 0 && IsCampaignActive(*camp) && camp->active_op_id == 0) {
    camp->active_op_id = op_id;
  }
}

void FactionAiEngine::LinkCampaignBattle(
    FactionAiState& state, int32_t campaign_id, int32_t battle_id, int32_t game_seconds) {
  auto* camp = FindCampaign(state, campaign_id);
  if (camp == nullptr || battle_id <= 0 || !IsCampaignActive(*camp)) {
    return;
  }
  camp->active_battle_id = battle_id;
  camp->active_op_id = 0;
  camp->phase = CampaignPhase::Assaulting;
  camp->phase_entered_seconds = game_seconds;
}

void FactionAiEngine::SeedInitialActivity(
    FactionAiState& state,
    const FactionAiWorldSnapshot& snap,
    int32_t game_seconds,
    std::vector<AiActionIntent>& out_intents,
    std::vector<MissionEvent>& out_events) const {
  // Classify immediately so non-Scav factions do not sit in Consolidate until the first week.
  ClassifyPostures(state, snap, game_seconds, out_events);

  std::vector<const AiFactionSnapshot*> facs;
  for (const auto& f : snap.factions) {
    if (!f.is_player_controlled && !f.is_scav && f.faction_id > 0 &&
        f.faction_id != kAiScavFactionId && MaxCampaignsForNodeCount(f.node_count) > 0 &&
        !f.civil_war_active && f.leadership_state != LeadershipState::InternalWar) {
      facs.push_back(&f);
    }
  }
  std::sort(facs.begin(), facs.end(), [](const AiFactionSnapshot* a, const AiFactionSnapshot* b) {
    return a->faction_id < b->faction_id;
  });

  std::unordered_set<int32_t> scav_nodes;
  for (const auto& n : snap.nodes) {
    if (n.controller_faction_id == kAiScavFactionId) {
      scav_nodes.insert(n.node_id);
    }
  }

  // 1. Open 1-2 campaigns per faction: the best border target (Scav nodes score highest), then a
  //    rival flashpoint when one borders the faction. Stagger phases ~60% Recon / ~40% CovertPrep
  //    and their start times so the 96h prep timeouts do not all land on the same hour.
  constexpr int32_t kStaggerStepHours = 12;
  int32_t seeded = 0;
  std::vector<int32_t> new_campaigns;
  for (const auto* fac : facs) {
    const auto* pst = FindPostureConst(state, fac->faction_id);
    if (pst != nullptr && pst->posture == StrategicPosture::Defend) {
      continue;
    }
    std::unordered_set<int32_t> picked;
    const int32_t want = MaxCampaignsForNodeCount(fac->node_count);
    for (int32_t k = 0; k < want; ++k) {
      int32_t target = 0;
      if (k > 0) {
        std::unordered_set<int32_t> rivals_only = picked;
        rivals_only.insert(scav_nodes.begin(), scav_nodes.end());
        target = PickBestBorderTarget(*fac, snap, false, &state, game_seconds, true, &rivals_only);
      }
      if (target <= 0) {
        target = PickBestBorderTarget(*fac, snap, false, &state, game_seconds, true, &picked);
      }
      const auto* tn = (target > 0) ? FindNodeSnap(snap, target) : nullptr;
      if (tn == nullptr) {
        break;
      }
      picked.insert(target);
      FactionCampaign camp;
      camp.campaign_id = state.next_campaign_id++;
      camp.faction_id = fac->faction_id;
      camp.target_node_id = target;
      camp.target_faction_id = tn->controller_faction_id;
      camp.is_scav_target = (tn->controller_faction_id == kAiScavFactionId);
      camp.prep_ops_required =
          camp.is_scav_target
              ? 1
              : ((tn->size == NodeSize::Large || tn->size == NodeSize::VeryLarge || tn->is_hq) ? 2 : 1);
      const bool prep_slot = (seeded % 5 == 1 || seeded % 5 == 3);
      const double pen = snap.GetSpyPenetration(fac->faction_id, camp.target_faction_id);
      camp.phase = (prep_slot || pen >= 25.0) ? CampaignPhase::CovertPrep : CampaignPhase::Recon;
      camp.phase_entered_seconds = game_seconds - (seeded % 4) * kStaggerStepHours * kSecondsPerHour;
      state.campaigns.push_back(camp);
      new_campaigns.push_back(camp.campaign_id);
      ++seeded;
    }
    if (auto* posture = FindPosture(state, fac->faction_id); posture != nullptr) {
      if (const auto* first = FindCampaignConst(state, new_campaigns.empty() ? 0 : new_campaigns.back());
          first != nullptr && first->faction_id == fac->faction_id) {
        posture->planned_target_node_id = first->target_node_id;
        posture->planned_target_faction_id = first->target_faction_id;
      }
    }
  }

  // 2. Launch the first live prep ops (one per faction, Scav-target campaigns first) so the Hub
  //    has running operations V can take over from minute one.
  constexpr size_t kSeedOpsMax = 6;
  std::vector<const FactionCampaign*> order;
  for (int32_t cid : new_campaigns) {
    if (const auto* c = FindCampaignConst(state, cid); c != nullptr) {
      order.push_back(c);
    }
  }
  std::stable_sort(order.begin(), order.end(), [](const FactionCampaign* a, const FactionCampaign* b) {
    return a->is_scav_target && !b->is_scav_target;
  });
  std::unordered_set<int32_t> launched_by;
  size_t launched = 0;
  for (const auto* camp : order) {
    if (launched >= kSeedOpsMax) {
      break;
    }
    if (launched_by.contains(camp->faction_id)) {
      continue;
    }
    const auto* fac = FindFactionSnap(snap, camp->faction_id);
    const auto* tn = FindNodeSnap(snap, camp->target_node_id);
    if (fac == nullptr || tn == nullptr || fac->max_covert_ops <= fac->active_covert_ops) {
      continue;
    }
    const bool recon = camp->phase == CampaignPhase::Recon;
    if (fac->intel < (recon ? tunables_.espionage_min_intel : 22.0) ||
        fac->eddies < (recon ? 2000 : tunables_.espionage_min_eddies)) {
      continue;
    }
    AiActionIntent op;
    op.kind = AiActionKind::LaunchEspionageOp;
    op.faction_id = camp->faction_id;
    op.target_faction_id = camp->target_faction_id;
    op.node_id = camp->target_node_id;
    op.campaign_id = camp->campaign_id;
    op.covert_op_kind = !recon ? CovertOpKind::SabotageNode
                               : ((!camp->is_scav_target && tn->is_wiretap_eligible)
                                      ? CovertOpKind::Wiretap
                                      : CovertOpKind::ReconSweep);
    op.contractor_tier = (fac->eddies > 60000) ? ContractorTier::Pro : ContractorTier::Street;
    out_intents.push_back(op);
    launched_by.insert(camp->faction_id);
    ++launched;
  }
}

// --- P-06: NCPD Criminal Bounty Board Refresh --------------------------------
void FactionAiEngine::RefreshBountyBoard(
    FactionAiState& state,
    const FactionAiWorldSnapshot& snap,
    int32_t game_seconds,
    std::vector<MissionEvent>& out_events) const {
  if (snap.hustle_sites.empty()) {
    return;
  }
  if (snap.player_faction_id != kNcpdFactionId &&
      snap.GetPlayerFactionStanding(kNcpdFactionId) <= kHostileStandingThreshold) {
    return;
  }

  // 1. Prune expired site cooldowns.
  for (auto it = state.site_cooldowns.begin(); it != state.site_cooldowns.end();) {
    if (it->second <= game_seconds) {
      it = state.site_cooldowns.erase(it);
    } else {
      ++it;
    }
  }

  // 2. Inspect existing open/accepted bounties to avoid duplicates & preserve district/tier spread.
  size_t current_offered_bounties = 0;
  std::unordered_set<int32_t> active_site_ids;
  std::unordered_set<int32_t> used_districts;
  std::array<int32_t, 5> tier_counts{};  // index 1..4
  for (const auto& c : state.contracts) {
    if (c.kind != ContractKind::NcpdBounty) continue;
    if (c.status == ContractStatus::Offered || c.status == ContractStatus::Accepted) {
      active_site_ids.insert(c.target_site_id);
      if (c.status == ContractStatus::Offered) {
        ++current_offered_bounties;
        if (c.bounty_tier >= 1 && c.bounty_tier <= 4) {
          ++tier_counts[c.bounty_tier];
        }
        for (const auto& hs : snap.hustle_sites) {
          if (hs.site_id == c.target_site_id) {
            used_districts.insert(hs.district_id);
            break;
          }
        }
      }
    }
  }

  const size_t min_b = tunables_.min_offered_bounty_contracts;
  const size_t max_b = std::max(min_b, tunables_.max_offered_bounty_contracts);
  const size_t span = max_b - min_b + 1U;
  const size_t rolled_target =
      min_b + static_cast<size_t>(std::floor(NextUnitRandom(state) * static_cast<double>(span))) % span;
  const size_t desired_bounties = std::max(current_offered_bounties, rolled_target);
  if (current_offered_bounties >= desired_bounties) {
    return;
  }

  // 3. Collect eligible candidate hustle sites.
  std::vector<const AiHustleSiteSnapshot*> candidates;
  candidates.reserve(snap.hustle_sites.size());
  for (const auto& hs : snap.hustle_sites) {
    if (hs.site_id <= 0 || hs.spot_count < kBountyMinSpotsLowMod) continue;
    if (!IsCriminalGangFaction(hs.criminal_faction_id)) continue;
    if (active_site_ids.find(hs.site_id) != active_site_ids.end()) continue;
    if (const auto cit = state.site_cooldowns.find(hs.site_id);
        cit != state.site_cooldowns.end() && cit->second > game_seconds) {
      continue;
    }
    if (snap.active_battle_sub_territories.find(hs.sub_territory_id) !=
        snap.active_battle_sub_territories.end()) {
      continue;
    }
    candidates.push_back(&hs);
  }
  if (candidates.empty()) {
    return;
  }

  auto gang_display_name = [&](int32_t fid) -> std::string {
    const auto* f = FindFactionSnap(snap, fid);
    return (f != nullptr && !f->display_name.empty()) ? f->display_name : "gang";
  };

  auto pick_tier = [&](const AiHustleSiteSnapshot& hs) -> BountyTier {
    if (hs.spot_count < kBountyMinSpotsHighExt) {
      return (tier_counts[1] <= tier_counts[2]) ? BountyTier::Low : BountyTier::Moderate;
    }
    // Ensure broad threat tier spread across open warrants (1..4).
    for (uint8_t t = 1; t <= 4; ++t) {
      if (tier_counts[t] == 0) {
        return SanitizeBountyTier(t);
      }
    }
    const double u = NextUnitRandom(state);
    if (u < 0.30) return BountyTier::Low;
    if (u < 0.60) return BountyTier::Moderate;
    if (u < 0.85) return BountyTier::High;
    return BountyTier::Extreme;
  };

  bool picked_near_player = false;
  // The bounty board is its own 4-6 slot rotation and does not consume the fixer board's cap.
  while (current_offered_bounties < desired_bounties && !candidates.empty()) {
    size_t chosen_idx = 0;

    // Weight 1 bounty slot toward V's current world position when known.
    if (snap.has_player_pos && !picked_near_player) {
      picked_near_player = true;
      bool found_unused_district = false;
      double best_d2 = 1e30;
      for (size_t i = 0; i < candidates.size(); ++i) {
        const auto* hs = candidates[i];
        const bool unused_dist = (used_districts.find(hs->district_id) == used_districts.end());
        const double dx = hs->anchor_x - snap.player_x;
        const double dy = hs->anchor_y - snap.player_y;
        const double dz = hs->anchor_z - snap.player_z;
        const double d2 = dx * dx + dy * dy + dz * dz;
        if (unused_dist && !found_unused_district) {
          found_unused_district = true;
          best_d2 = d2;
          chosen_idx = i;
        } else if (unused_dist == found_unused_district && d2 < best_d2) {
          best_d2 = d2;
          chosen_idx = i;
        }
      }
    } else {
      // Prefer distinct districts first so warrants span Night City.
      std::vector<size_t> pool;
      pool.reserve(candidates.size());
      for (size_t i = 0; i < candidates.size(); ++i) {
        if (used_districts.find(candidates[i]->district_id) == used_districts.end()) {
          pool.push_back(i);
        }
      }
      if (pool.empty()) {
        pool.resize(candidates.size());
        for (size_t i = 0; i < candidates.size(); ++i) pool[i] = i;
      }
      const size_t pick =
          static_cast<size_t>(std::floor(NextUnitRandom(state) * static_cast<double>(pool.size()))) %
          pool.size();
      chosen_idx = pool[pick];
    }

    const AiHustleSiteSnapshot* hs = candidates[chosen_idx];
    candidates.erase(candidates.begin() + static_cast<std::ptrdiff_t>(chosen_idx));

    const BountyTier tier = pick_tier(*hs);
    const BountyTierSpec spec = GetBountyTierSpec(tier);
    const uint64_t name_seed =
        state.rng_seed ^ (static_cast<uint64_t>(state.next_contract_id) * 0x9E3779B97F4A7C15ULL) ^
        (static_cast<uint64_t>(hs->site_id) << 16U) ^ static_cast<uint64_t>(game_seconds);
    const std::string target_name = GenerateBountyTargetName(hs->criminal_faction_id, tier, name_seed);

    // Roll base reward rounded to nearest 100 eddies inside [reward_min, reward_max].
    const int64_t steps = std::max<int64_t>(1, (spec.reward_max_eddies - spec.reward_min_eddies) / 100 + 1);
    const int64_t step_pick =
        static_cast<int64_t>(std::floor(NextUnitRandom(state) * static_cast<double>(steps))) % steps;
    const int64_t base_reward =
        std::clamp(spec.reward_min_eddies + step_pick * 100, spec.reward_min_eddies, spec.reward_max_eddies);

    const std::string gang_name = gang_display_name(hs->criminal_faction_id);
    const std::string loc_label =
        !hs->district_name.empty()
            ? (hs->sub_territory_name.empty() ? hs->district_name
                                              : (hs->district_name + " — " + hs->sub_territory_name))
            : hs->code;

    DynamicContract c;
    c.contract_id = state.next_contract_id++;
    c.status = ContractStatus::Offered;
    c.kind = ContractKind::NcpdBounty;
    c.sponsor_faction_id = kNcpdFactionId;
    c.sponsor_bloc_id = PickSponsorBlocId(snap, kNcpdFactionId, 0, 0, hs->site_id + c.contract_id);
    c.target_faction_id = hs->criminal_faction_id;
    c.target_node_id = 0;
    c.target_site_id = hs->site_id;
    c.bounty_tier = static_cast<uint8_t>(tier);
    c.bounty_target_name = target_name;
    c.bounty_clear_bonus = spec.clear_bonus_eddies;
    c.bounty_street_cred = spec.street_cred_xp;
    c.channel = (snap.player_faction_id == kNcpdFactionId)
                    ? ContractChannel::FactionOrder
                    : ContractChannel::FreelanceBoard;
    c.performance_bonus = (c.channel == ContractChannel::FactionOrder)
                              ? tunables_.faction_order_performance_bonus
                              : 0.0;
    c.reward_eddies = base_reward;
    c.offered_at_seconds = game_seconds;
    c.expires_at_seconds = game_seconds + tunables_.offer_expiry_hours * kSecondsPerHour;
    c.title = std::string("NCPD Warrant [") + spec.label + "]: " + target_name;
    c.briefing = std::string(spec.warrant_class) + " (" + gang_name + ") sighted at " + loc_label +
                 ". Neutralize " + target_name + " for E$ " + std::to_string(base_reward) +
                 " (+E$ " + std::to_string(spec.clear_bonus_eddies) + " full site clear, +" +
                 std::to_string(spec.street_cred_xp) + " Street Cred).";

    state.contracts.push_back(c);
    out_events.push_back(MissionEvent{
        MissionEventType::ContractOffered,
        game_seconds,
        c.contract_id,
        c.sponsor_faction_id,
        c.target_node_id,  // 0: a bounty has a site, not a node.
        c.reward_eddies,
    });

    active_site_ids.insert(hs->site_id);
    used_districts.insert(hs->district_id);
    ++tier_counts[static_cast<size_t>(tier)];
    ++current_offered_bounties;
  }
}

void FactionAiEngine::RefreshMissionBoard(
    FactionAiState& state,
    const FactionAiWorldSnapshot& snap,
    int32_t game_seconds,
    std::vector<MissionEvent>& out_events,
    bool include_upkeep_jobs) const {
  // Cancel any stale Offered contracts whose sponsor is now Hostile or whose fixer is locked out.
  for (auto& c : state.contracts) {
    if (IsOfferedContractBlockedByStanding(c, snap, game_seconds)) {
      c.status = ContractStatus::Cancelled;
      out_events.push_back(MissionEvent{
          MissionEventType::ContractCancelled,
          game_seconds,
          c.contract_id,
          c.linked_op_id,
          c.linked_battle_id,
          c.sponsor_faction_id,
      });
    }
  }

  // P-06: Maintain 4-6 rotating NCPD Criminal Bounty offers first so freelance V always has work.
  RefreshBountyBoard(state, snap, game_seconds, out_events);
  PruneOldTerminalContracts(state, game_seconds);

  // NCPD bounties run on their own 4-6 rotation (P-06): they never count against the faction
  // or fixer board, or the bounty rotation would push other contracts off the board.
  auto offered_on_board = [&]() -> size_t {
    size_t n = 0;
    for (const auto& c : state.contracts) {
      if (c.status == ContractStatus::Offered && c.kind != ContractKind::NcpdBounty) ++n;
    }
    return n;
  };
  auto count_offered_faction = [&]() -> size_t {
    size_t n = 0;
    for (const auto& c : state.contracts) {
      if (c.status == ContractStatus::Offered && c.sponsor_faction_id > 0 &&
          c.kind != ContractKind::NcpdBounty) {
        ++n;
      }
    }
    return n;
  };
  auto count_offered_fixer = [&]() -> size_t {
    size_t n = 0;
    for (const auto& c : state.contracts) {
      if (c.status == ContractStatus::Offered && c.fixer_id > 0) ++n;
    }
    return n;
  };
  auto count_offered_faction_covert = [&]() -> size_t {
    size_t n = 0;
    for (const auto& c : state.contracts) {
      if (c.status == ContractStatus::Offered && c.sponsor_faction_id > 0 &&
          IsCovertContractKind(c.kind)) {
        ++n;
      }
    }
    return n;
  };
  auto can_offer_faction = [&]() -> bool {
    return offered_on_board() < tunables_.max_offered_board_contracts &&
           count_offered_faction() < tunables_.max_offered_faction_contracts;
  };
  auto can_offer_fixer = [&]() -> bool {
    return offered_on_board() < tunables_.max_offered_board_contracts &&
           count_offered_fixer() < tunables_.max_offered_fixer_contracts;
  };
  auto is_sponsor_friendly_to_player = [&](int32_t sponsor_fid) {
    if (sponsor_fid <= 0 || sponsor_fid == kAiScavFactionId) {
      return false; // Scavs never hire V on the fixer board.
    }
    if (snap.player_faction_id != sponsor_fid &&
        snap.GetPlayerFactionStanding(sponsor_fid) <= kHostileStandingThreshold) {
      return false; // Hostile personal standing: faction refuses to offer freelance contracts.
    }
    if (snap.player_faction_id > 0 && sponsor_fid != snap.player_faction_id) {
      if (snap.GetRelation(snap.player_faction_id, sponsor_fid) == RelationLevel::Hostile) {
        return false;
      }
    }
    return true;
  };
  auto push_contract = [&](DynamicContract c) {
    c.contract_id = state.next_contract_id++;
    if (c.sponsor_faction_id > 0 && c.sponsor_bloc_id == 0) {
      c.sponsor_bloc_id = PickSponsorBlocId(snap, c.sponsor_faction_id, 0, c.target_node_id, c.contract_id);
    }
    c.status = ContractStatus::Offered;
    c.channel = (snap.player_faction_id > 0 && c.sponsor_faction_id == snap.player_faction_id)
                    ? ContractChannel::FactionOrder
                    : ContractChannel::FreelanceBoard;
    c.performance_bonus = (c.channel == ContractChannel::FactionOrder)
                              ? tunables_.faction_order_performance_bonus
                              : 0.0;
    c.offered_at_seconds = game_seconds;
    c.expires_at_seconds = game_seconds + tunables_.offer_expiry_hours * kSecondsPerHour;
    state.contracts.push_back(c);
    out_events.push_back(MissionEvent{
        MissionEventType::ContractOffered,
        game_seconds,
        c.contract_id,
        c.sponsor_faction_id,
        c.target_node_id,
        c.reward_eddies,
    });
  };

  // 1. Active Battles -> NodeDefense & AssaultSupport contracts.
  for (const auto& bat : snap.battles) {
    if (!bat.active || !can_offer_faction()) break;
    const auto* node = FindNodeSnap(snap, bat.target_node_id);
    const std::string nlabel =
        (node != nullptr && !node->code.empty()) ? node->code : ("Sector #" + std::to_string(bat.target_node_id));

    if (is_sponsor_friendly_to_player(bat.defender_faction_id) &&
        !HasDuplicateOpenContract(state, ContractKind::NodeDefense, bat.defender_faction_id,
                                  bat.target_node_id)) {
      DynamicContract c;
      c.kind = ContractKind::NodeDefense;
      c.sponsor_faction_id = bat.defender_faction_id;
      c.sponsor_bloc_id = PickSponsorBlocId(
          snap, bat.defender_faction_id,
          bat.defender_bloc_id > 0 ? bat.defender_bloc_id : (node != nullptr ? node->bloc_id : 0),
          bat.target_node_id, bat.battle_id);
      c.target_faction_id = bat.attacker_faction_id;
      c.target_node_id = bat.target_node_id;
      c.linked_battle_id = bat.battle_id;
      c.reward_eddies = tunables_.base_reward_defense;
      c.title = "Emergency QRF: Defend " + nlabel;
      c.briefing = "Hostile strike team assaulting " + nlabel + ". Reinforce defenders immediately.";
      push_contract(std::move(c));
    }

    if (can_offer_faction() && is_sponsor_friendly_to_player(bat.attacker_faction_id) &&
        !HasDuplicateOpenContract(state, ContractKind::AssaultSupport, bat.attacker_faction_id,
                                  bat.target_node_id)) {
      DynamicContract c;
      c.kind = ContractKind::AssaultSupport;
      c.sponsor_faction_id = bat.attacker_faction_id;
      c.sponsor_bloc_id = PickSponsorBlocId(
          snap, bat.attacker_faction_id, bat.attacker_bloc_id, bat.target_node_id, bat.battle_id);
      c.target_faction_id = bat.defender_faction_id;
      c.target_node_id = bat.target_node_id;
      c.linked_battle_id = bat.battle_id;
      c.reward_eddies = tunables_.base_reward_assault;
      c.title = "Breach & Clear: Seize " + nlabel;
      c.briefing = "Join active assault on " + nlabel + " and neutralize garrison command.";
      push_contract(std::move(c));
    }
  }

  // 2. Active AI CovertOpRecords (!in_world_player_contract && hours_remaining >= 6) -> sponsor contracts!
  for (const auto& op : snap.active_ops) {
    if (!can_offer_faction()) break;
    if (!op.active || op.in_world_player_contract || op.hours_remaining < 6) {
      continue;
    }
    if (!is_sponsor_friendly_to_player(op.sponsor_faction_id)) {
      continue;
    }
    if (HasOpenContractForOp(state, op.op_id)) {
      continue;
    }
    const ContractKind ck = ContractKindForCovertOp(op.kind);
    if (HasDuplicateOpenContract(state, ck, op.sponsor_faction_id, op.target_node_id)) {
      continue;
    }
    const auto* tn = FindNodeSnap(snap, op.target_node_id);
    const std::string nlabel =
        (tn != nullptr && !tn->code.empty()) ? tn->code : ("Sector #" + std::to_string(op.target_node_id));

    int32_t matched_campaign_id = 0;
    for (const auto& camp : state.campaigns) {
      if (IsCampaignActive(camp) && camp.active_op_id == op.op_id) {
        matched_campaign_id = camp.campaign_id;
        break;
      }
    }

    DynamicContract c;
    c.kind = ck;
    c.sponsor_faction_id = op.sponsor_faction_id;
    c.sponsor_bloc_id =
        PickSponsorBlocId(snap, op.sponsor_faction_id, 0, op.target_node_id, op.op_id);
    c.target_faction_id = op.target_faction_id;
    c.target_node_id = op.target_node_id;
    c.linked_op_id = op.op_id;
    c.campaign_id = matched_campaign_id;
    c.reward_eddies = BaseRewardForContractKind(tunables_, ck);
    FillCovertContractCopy(ck, nlabel, c.title, c.briefing);
    push_contract(std::move(c));
  }

  // 3. Active FactionCampaigns in Recon / CovertPrep (including Scav targets!) without an active op ->
  //    additional covert offers (capped at 8 total faction covert offers so Day-0 sits at 6-8 faction + 4 fixer).
  constexpr size_t kMaxFactionCovertOffers = 8;
  std::unordered_set<int32_t> factions_with_campaign_offer;
  for (const auto& camp : state.campaigns) {
    if (!can_offer_faction() || count_offered_faction_covert() >= kMaxFactionCovertOffers) break;
    if (!IsCampaignActive(camp) || camp.active_op_id > 0) continue;
    if (camp.phase != CampaignPhase::Recon && camp.phase != CampaignPhase::CovertPrep) continue;
    if (!is_sponsor_friendly_to_player(camp.faction_id)) continue;
    const auto* tn = FindNodeSnap(snap, camp.target_node_id);
    if (tn == nullptr || tn->controller_faction_id == camp.faction_id) continue;

    ContractKind ck = ContractKind::CovertRecon;
    if (camp.phase == CampaignPhase::Recon) {
      ck = (!camp.is_scav_target && tn->is_wiretap_eligible) ? ContractKind::CovertWiretap
                                                             : ContractKind::CovertRecon;
    } else {
      ck = (camp.prep_ops_completed == 0 && tn->disruption_hours == 0)
               ? ContractKind::CovertSabotage
               : ContractKind::CovertInformantKill;
    }
    if (HasDuplicateOpenContract(state, ck, camp.faction_id, tn->node_id)) continue;

    DynamicContract c;
    c.kind = ck;
    c.sponsor_faction_id = camp.faction_id;
    c.sponsor_bloc_id =
        PickSponsorBlocId(snap, camp.faction_id, 0, tn->node_id, camp.campaign_id);
    c.target_faction_id = tn->controller_faction_id;
    c.target_node_id = tn->node_id;
    c.campaign_id = camp.campaign_id;
    c.reward_eddies = BaseRewardForContractKind(tunables_, ck);
    FillCovertContractCopy(ck, tn->code, c.title, c.briefing);
    push_contract(std::move(c));
    factions_with_campaign_offer.insert(camp.faction_id);
  }

  // 3b. Fallback for manually-set planned targets without campaigns (e.g. direct posture overrides).
  for (const auto& pst : state.postures) {
    if (!can_offer_faction() || count_offered_faction_covert() >= kMaxFactionCovertOffers) break;
    if (pst.planned_target_node_id <= 0 || pst.planned_target_faction_id <= 0) {
      continue;
    }
    if (factions_with_campaign_offer.find(pst.faction_id) != factions_with_campaign_offer.end()) {
      continue;
    }
    if (!is_sponsor_friendly_to_player(pst.faction_id)) {
      continue;
    }
    const auto* tn = FindNodeSnap(snap, pst.planned_target_node_id);
    if (tn == nullptr || tn->controller_faction_id == pst.faction_id) {
      continue;
    }
    const ContractKind ck =
        (tn->controller_faction_id != kAiScavFactionId && tn->is_wiretap_eligible)
            ? ContractKind::CovertWiretap
            : ContractKind::CovertSabotage;
    if (HasDuplicateOpenContract(state, ck, pst.faction_id, tn->node_id)) {
      continue;
    }
    DynamicContract c;
    c.kind = ck;
    c.sponsor_faction_id = pst.faction_id;
    c.target_faction_id = tn->controller_faction_id;
    c.target_node_id = tn->node_id;
    c.reward_eddies = BaseRewardForContractKind(tunables_, ck);
    FillCovertContractCopy(ck, tn->code, c.title, c.briefing);
    push_contract(std::move(c));
  }

  // Upkeep jobs (loyalty, supply) come from the daily economy; the Day-0 board has none yet.
  if (include_upkeep_jobs) {
    // 4. Low-loyalty nodes -> LoyaltyStabilize contracts.
    for (const auto& n : snap.nodes) {
      if (!can_offer_faction()) break;
      if (n.loyalty < tunables_.loyalty_intervention_threshold &&
          is_sponsor_friendly_to_player(n.controller_faction_id) &&
          !HasDuplicateOpenContract(state, ContractKind::LoyaltyStabilize, n.controller_faction_id,
                                    n.node_id)) {
        DynamicContract c;
        c.kind = ContractKind::LoyaltyStabilize;
        c.sponsor_faction_id = n.controller_faction_id;
        c.sponsor_bloc_id = PickSponsorBlocId(
            snap, n.controller_faction_id, n.bloc_id, n.node_id, state.next_contract_id);
        c.target_node_id = n.node_id;
        c.reward_eddies = tunables_.base_reward_loyalty;
        c.title = "Pacify Unrest in " + n.code;
        c.briefing = "Local loyalty has plunged. Silence agitators and restore order before revolt.";
        push_contract(std::move(c));
      }
    }

    // 5. Disrupted nodes / chokepoint factions -> SupplyRun contracts.
    for (const auto& n : snap.nodes) {
      if (!can_offer_faction()) break;
      const auto* sf = FindFactionSnap(snap, n.controller_faction_id);
      // A disrupted node asks for its own run; a supply chokepoint is faction-wide, so a
      // chokepoint faction keeps one open run at a time.
      const bool chokepoint_run = n.disruption_hours <= 0 && sf != nullptr && sf->has_supply_chokepoint &&
                                  !HasOpenContractOfKind(state, ContractKind::SupplyRun, n.controller_faction_id);
      const bool needs_supply = (n.disruption_hours > 0) || chokepoint_run;
      if (needs_supply && is_sponsor_friendly_to_player(n.controller_faction_id) &&
          !HasDuplicateOpenContract(state, ContractKind::SupplyRun, n.controller_faction_id,
                                    n.node_id)) {
        DynamicContract c;
        c.kind = ContractKind::SupplyRun;
        c.sponsor_faction_id = n.controller_faction_id;
        c.sponsor_bloc_id = PickSponsorBlocId(
            snap, n.controller_faction_id, n.bloc_id, n.node_id, state.next_contract_id);
        c.target_node_id = n.node_id;
        c.reward_eddies = tunables_.base_reward_supply_run;
        c.title = "Black-Market Supply Run to " + n.code;
        c.briefing = "Deliver emergency hardware and clear supply disruption at " + n.code + ".";
        push_contract(std::move(c));
      }
    }
  }

  // 6. Independent Fixer Contracts (FixerId 1..8: all 7 district fixers + Dexter DeShawn).
  //    Target 4 offers on fresh board, up to max_offered_fixer_contracts (5) when room allows.
  if (!snap.nodes.empty() && can_offer_fixer()) {
    const size_t desired_fixers =
        (count_offered_faction() <= 8) ? tunables_.min_offered_fixer_contracts
                                       : tunables_.max_offered_fixer_contracts;

    auto node_on_cooldown = [&](int32_t nid) -> bool {
      const auto it = state.node_cooldowns.find(nid);
      return it != state.node_cooldowns.end() && it->second > game_seconds;
    };
    auto fixer_on_cooldown = [&](int32_t fid) -> bool {
      if (snap.IsFixerLockedOut(fid, game_seconds)) {
        return true;
      }
      const auto it = state.fixer_cooldowns.find(fid);
      return it != state.fixer_cooldowns.end() && it->second > game_seconds;
    };
    auto node_has_open_fixer_contract = [&](int32_t nid) -> bool {
      for (const auto& c : state.contracts) {
        if ((c.status == ContractStatus::Offered || c.status == ContractStatus::Accepted) &&
            c.fixer_id > 0 && c.target_node_id == nid) {
          return true;
        }
      }
      return false;
    };

    // Build deterministic rotated order of fixers 1..8 (putting Dexter DeShawn in rotation!).
    std::array<int32_t, 8> fixer_order = {8, 1, 2, 3, 4, 5, 6, 7};
    const size_t rot = static_cast<size_t>(
        std::floor(NextUnitRandom(state) * static_cast<double>(fixer_order.size()))) %
        fixer_order.size();
    std::rotate(fixer_order.begin(), fixer_order.begin() + static_cast<std::ptrdiff_t>(rot),
                fixer_order.end());
    // Ensure Dexter DeShawn gets a fair early slot so high-stakes Afterlife gigs surface regularly.
    if (std::find(fixer_order.begin(), fixer_order.begin() + 4,
                  static_cast<int32_t>(FixerId::DexterDeShawn)) == fixer_order.begin() + 4) {
      auto dex_it = std::find(fixer_order.begin(), fixer_order.end(),
                              static_cast<int32_t>(FixerId::DexterDeShawn));
      if (dex_it != fixer_order.end()) {
        std::iter_swap(fixer_order.begin() + 1, dex_it);
      }
    }

    const std::array<ContractKind, 4> standard_kinds = {
        ContractKind::FixerInformantHit,
        ContractKind::WhistleblowerDrop,
        ContractKind::BlackMarketDrop,
        ContractKind::RogueDataWipe,
    };
    const std::array<ContractKind, 3> dex_kinds = {
        ContractKind::FixerInformantHit,
        ContractKind::WhistleblowerDrop,
        ContractKind::RogueDataWipe,
    };

    for (int32_t fid_raw : fixer_order) {
      if (!can_offer_fixer() || count_offered_fixer() >= desired_fixers) {
        break;
      }
      if (HasOpenContractForFixer(state, fid_raw) || fixer_on_cooldown(fid_raw)) {
        continue;
      }
      const FixerId fixer = static_cast<FixerId>(fid_raw);
      const bool is_dex = (fixer == FixerId::DexterDeShawn);

      std::vector<const AiNodeSnapshot*> cands;
      for (const auto& n : snap.nodes) {
        if (n.node_id <= 0 || node_on_cooldown(n.node_id) || node_has_open_fixer_contract(n.node_id)) {
          continue;
        }
        if (snap.player_faction_id > 0 && n.controller_faction_id == snap.player_faction_id) {
          continue;
        }
        if (is_dex) {
          if (n.size == NodeSize::Medium || n.size == NodeSize::Large) {
            cands.push_back(&n);
          }
        } else {
          if (n.district_id > 0 && FixerForDistrict(n.district_id) == fixer) {
            cands.push_back(&n);
          }
        }
      }

      // For Dex, prefer non-Scav corporate/syndicate Medium/Large nodes first.
      if (is_dex) {
        std::vector<const AiNodeSnapshot*> non_scav;
        for (const auto* n : cands) {
          if (n->controller_faction_id != kAiScavFactionId) {
            non_scav.push_back(n);
          }
        }
        if (!non_scav.empty()) {
          cands = std::move(non_scav);
        }
      }

      if (cands.empty()) {
        continue;
      }

      const size_t pick = static_cast<size_t>(
          std::floor(NextUnitRandom(state) * static_cast<double>(cands.size()))) %
          cands.size();
      const AiNodeSnapshot* chosen = cands[pick];

      ContractKind ck = ContractKind::FixerInformantHit;
      if (is_dex) {
        const size_t kidx = static_cast<size_t>(
            std::floor(NextUnitRandom(state) * static_cast<double>(dex_kinds.size()))) %
            dex_kinds.size();
        ck = dex_kinds[kidx];
      } else {
        const size_t kidx = static_cast<size_t>(
            std::floor(NextUnitRandom(state) * static_cast<double>(standard_kinds.size()))) %
            standard_kinds.size();
        ck = standard_kinds[kidx];
      }

      DynamicContract c;
      c.kind = ck;
      c.sponsor_faction_id = 0; // Treasury-isolated independent fixer contract!
      c.fixer_id = fid_raw;
      c.target_faction_id = chosen->controller_faction_id;
      c.target_node_id = chosen->node_id;
      c.reward_eddies = ScaleFixerReward(
          BaseRewardForContractKind(tunables_, ck), chosen->size, chosen->controller_tech_tier, is_dex);
      const std::string nlabel =
          !chosen->code.empty() ? chosen->code : ("Sector #" + std::to_string(chosen->node_id));
      FillFixerContractCopy(fixer, ck, nlabel, c.title, c.briefing);
      push_contract(std::move(c));
    }
  }
}

} // namespace neon::sim
