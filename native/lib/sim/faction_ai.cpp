#include "faction_ai.hpp"

#include <algorithm>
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
  }
  return "assault_support";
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

FactionPostureState& FactionAiEngine::FindOrCreatePosture(
    FactionAiState& state, int32_t faction_id) const {
  for (auto& p : state.postures) {
    if (p.faction_id == faction_id) {
      return p;
    }
  }
  state.postures.push_back(FactionPostureState{faction_id, StrategicPosture::Consolidate, 0, 0});
  return state.postures.back();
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
      // Invalid if sponsor already captured the node.
      return node != nullptr && node->controller_faction_id != c.sponsor_faction_id;
    case ContractKind::NodeDefense:
      // Invalid if node is no longer contested or already lost by sponsor.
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
      return node != nullptr && node->controller_faction_id != c.sponsor_faction_id;
    case ContractKind::CovertDataHeist:
    case ContractKind::CovertScandalLeak:
    case ContractKind::CovertAssassination:
      return FindFactionSnap(snap, c.target_faction_id) != nullptr;
  }
  return true;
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
    int32_t game_seconds) const {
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
    res.reward_eddies = c->reward_eddies;
    res.performance_bonus = c->performance_bonus;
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

void FactionAiEngine::StepHour(
    FactionAiState& state,
    const FactionAiWorldSnapshot& snap,
    int32_t game_seconds,
    std::vector<MissionEvent>& out_events) const {
  for (auto& c : state.contracts) {
    if (c.status != ContractStatus::Offered && c.status != ContractStatus::Accepted) {
      continue;
    }

    if (game_seconds >= c.expires_at_seconds) {
      c.status = ContractStatus::Expired;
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

    if (!IsContractStillValid(c, snap)) {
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
}

int32_t FactionAiEngine::PickBestBorderTarget(
    const AiFactionSnapshot& fac,
    const FactionAiWorldSnapshot& snap,
    bool scav_mode) const {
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
  const double req_ratio =
      scav_mode ? tunables_.scav_assault_min_reserve_ratio : tunables_.assault_min_reserve_ratio;

  std::vector<int32_t> sorted_cands(candidates.begin(), candidates.end());
  std::sort(sorted_cands.begin(), sorted_cands.end());

  for (int32_t nid : sorted_cands) {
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

    const int32_t def_hc = FixedGarrisonHeadcountForSize(tn->size);
    if (static_cast<double>(fac.leading_bloc_reserve_manpower) <
        static_cast<double>(def_hc) * req_ratio) {
      continue;
    }

    double score = 100.0 - static_cast<double>(def_hc) * 2.0;
    if (def_fid == kAiScavFactionId) {
      score += 35.0; // Factions prefer clearing Scav infestations first.
    }
    if (tn->title_faction_id == fac.faction_id) {
      score += 50.0; // Reclaiming titled homeland is highest priority.
    }
    if (snap.GetRelation(fac.faction_id, def_fid) == RelationLevel::Hostile) {
      score += 25.0;
    }
    if (tn->disruption_hours > 0) {
      score += 15.0; // Exploit sabotaged/disrupted garrisons.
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

void FactionAiEngine::StepWeek(
    FactionAiState& state,
    const FactionAiWorldSnapshot& snap,
    int32_t game_seconds,
    std::vector<AiActionIntent>& out_intents,
    std::vector<MissionEvent>& out_events) const {
  int32_t updated_count = 0;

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
      // Check if faction holds untitled nodes that need coring/consolidation.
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
    std::vector<MissionEvent>& out_events) const {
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

    // --- Scav Swarm AI: purely opportunistic border raids, NEVER claims/espionage/politics ---
    if (fac->is_scav || fac->faction_id == kAiScavFactionId) {
      pst.posture = StrategicPosture::SwarmRaid;
      if (NextUnitRandom(state) <= tunables_.scav_daily_raid_chance) {
        const int32_t target_nid = PickBestBorderTarget(*fac, snap, true);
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

    // Factions in InternalWar / Defend pause offensive expansion & espionage.
    if (fac->civil_war_active || fac->leadership_state == LeadershipState::InternalWar) {
      continue;
    }

    // Pick a border target for Expand / Opportunist / TechPush factions.
    const int32_t target_nid = PickBestBorderTarget(*fac, snap, false);
    pst.planned_target_node_id = target_nid;
    if (const auto* tn = FindNodeSnap(snap, target_nid); tn != nullptr) {
      pst.planned_target_faction_id = tn->controller_faction_id;
    } else {
      pst.planned_target_faction_id = 0;
    }

    // C. Espionage pass (Sabotage planned target, Wiretap rival, or StealResearch).
    if (actions_used < tunables_.max_daily_actions_per_faction &&
        fac->active_covert_ops < fac->max_covert_ops &&
        fac->intel >= tunables_.espionage_min_intel &&
        fac->eddies >= tunables_.espionage_min_eddies) {
      bool emitted_op = false;

      // Prefer StealResearch for TechPush corps if any rival has higher tier.
      if (pst.posture == StrategicPosture::TechPush) {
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
            emitted_op = true;
            break;
          }
        }
      }

      // Otherwise Sabotage or Wiretap our planned border target (skipping Scavs).
      if (!emitted_op && target_nid > 0 && pst.planned_target_faction_id > 0 &&
          pst.planned_target_faction_id != kAiScavFactionId) {
        const auto* tn = FindNodeSnap(snap, target_nid);
        if (tn != nullptr) {
          AiActionIntent op;
          op.kind = AiActionKind::LaunchEspionageOp;
          op.faction_id = fac->faction_id;
          op.target_faction_id = pst.planned_target_faction_id;
          op.node_id = target_nid;
          op.covert_op_kind =
              (tn->is_wiretap_eligible && NextUnitRandom(state) < 0.5)
                  ? CovertOpKind::Wiretap
                  : CovertOpKind::SabotageNode;
          op.contractor_tier =
              (fac->eddies > 60000) ? ContractorTier::Pro : ContractorTier::Street;
          out_intents.push_back(op);
          ++actions_used;
        }
      }
    }

    // D. Military Assault when posture allows and cash + reserve margins hold.
    if (actions_used < tunables_.max_daily_actions_per_faction &&
        (pst.posture == StrategicPosture::Expand || pst.posture == StrategicPosture::Opportunist) &&
        target_nid > 0 && fac->leading_bloc_id > 0 &&
        fac->eddies >= tunables_.assault_min_treasury_eddies) {
      const auto* tn = FindNodeSnap(snap, target_nid);
      if (tn != nullptr) {
        const int32_t hc = FixedGarrisonHeadcountForSize(tn->size);
        const int32_t troops = std::min(
            fac->leading_bloc_reserve_manpower,
            std::min(kMaxAssaultSquadSize,
                     static_cast<int32_t>(std::ceil(static_cast<double>(hc) * 1.4))));
        if (troops >= hc) {
          AiActionIntent atk;
          atk.kind = AiActionKind::LaunchAssault;
          atk.faction_id = fac->faction_id;
          atk.bloc_id = fac->leading_bloc_id;
          atk.node_id = target_nid;
          atk.amount = troops;
          out_intents.push_back(atk);
          ++actions_used;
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

  // 3. Refresh Dynamic Mission Board from real live world state & AI plans.
  RefreshMissionBoard(state, snap, game_seconds, out_events);
}

void FactionAiEngine::RefreshMissionBoard(
    FactionAiState& state,
    const FactionAiWorldSnapshot& snap,
    int32_t game_seconds,
    std::vector<MissionEvent>& out_events) const {
  auto can_offer_more = [&]() {
    return CountContractsByStatus(state, ContractStatus::Offered) <
           tunables_.max_offered_board_contracts;
  };
  auto is_sponsor_friendly_to_player = [&](int32_t sponsor_fid) {
    if (sponsor_fid <= 0 || sponsor_fid == kAiScavFactionId) {
      return false; // Scavs never hire V on the fixer board.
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
    if (!bat.active || !can_offer_more()) break;
    const auto* node = FindNodeSnap(snap, bat.target_node_id);
    const std::string nlabel =
        (node != nullptr && !node->code.empty()) ? node->code : ("Sector #" + std::to_string(bat.target_node_id));

    if (is_sponsor_friendly_to_player(bat.defender_faction_id) &&
        !HasDuplicateOpenContract(state, ContractKind::NodeDefense, bat.defender_faction_id,
                                  bat.target_node_id)) {
      DynamicContract c;
      c.kind = ContractKind::NodeDefense;
      c.sponsor_faction_id = bat.defender_faction_id;
      c.target_faction_id = bat.attacker_faction_id;
      c.target_node_id = bat.target_node_id;
      c.linked_battle_id = bat.battle_id;
      c.reward_eddies = tunables_.base_reward_defense;
      c.title = "Emergency QRF: Defend " + nlabel;
      c.briefing = "Hostile strike team assaulting " + nlabel + ". Reinforce defenders immediately.";
      push_contract(std::move(c));
    }

    if (can_offer_more() && is_sponsor_friendly_to_player(bat.attacker_faction_id) &&
        !HasDuplicateOpenContract(state, ContractKind::AssaultSupport, bat.attacker_faction_id,
                                  bat.target_node_id)) {
      DynamicContract c;
      c.kind = ContractKind::AssaultSupport;
      c.sponsor_faction_id = bat.attacker_faction_id;
      c.target_faction_id = bat.defender_faction_id;
      c.target_node_id = bat.target_node_id;
      c.linked_battle_id = bat.battle_id;
      c.reward_eddies = tunables_.base_reward_assault;
      c.title = "Breach & Clear: Seize " + nlabel;
      c.briefing = "Join active assault on " + nlabel + " and neutralize garrison command.";
      push_contract(std::move(c));
    }
  }

  // 2. Low-loyalty nodes -> LoyaltyStabilize contracts.
  for (const auto& n : snap.nodes) {
    if (!can_offer_more()) break;
    if (n.loyalty < tunables_.loyalty_intervention_threshold &&
        is_sponsor_friendly_to_player(n.controller_faction_id) &&
        !HasDuplicateOpenContract(state, ContractKind::LoyaltyStabilize, n.controller_faction_id,
                                  n.node_id)) {
      DynamicContract c;
      c.kind = ContractKind::LoyaltyStabilize;
      c.sponsor_faction_id = n.controller_faction_id;
      c.target_node_id = n.node_id;
      c.reward_eddies = tunables_.base_reward_loyalty;
      c.title = "Pacify Unrest in " + n.code;
      c.briefing = "Local loyalty has plunged. Silence agitators and restore order before revolt.";
      push_contract(std::move(c));
    }
  }

  // 3. Disrupted nodes / chokepoint factions -> SupplyRun contracts.
  for (const auto& n : snap.nodes) {
    if (!can_offer_more()) break;
    const auto* sf = FindFactionSnap(snap, n.controller_faction_id);
    const bool needs_supply = (n.disruption_hours > 0) || (sf != nullptr && sf->has_supply_chokepoint);
    if (needs_supply && is_sponsor_friendly_to_player(n.controller_faction_id) &&
        !HasDuplicateOpenContract(state, ContractKind::SupplyRun, n.controller_faction_id,
                                  n.node_id)) {
      DynamicContract c;
      c.kind = ContractKind::SupplyRun;
      c.sponsor_faction_id = n.controller_faction_id;
      c.target_node_id = n.node_id;
      c.reward_eddies = tunables_.base_reward_supply_run;
      c.title = "Black-Market Supply Run to " + n.code;
      c.briefing = "Deliver emergency hardware and clear supply disruption at " + n.code + ".";
      push_contract(std::move(c));
    }
  }

  // 4. Planned AI rival targets -> Covert Contracts (Wiretap / Sabotage / Scandal Leak).
  for (const auto& pst : state.postures) {
    if (!can_offer_more()) break;
    if (pst.planned_target_node_id <= 0 || pst.planned_target_faction_id <= 0 ||
        pst.planned_target_faction_id == kAiScavFactionId) {
      continue;
    }
    if (!is_sponsor_friendly_to_player(pst.faction_id)) {
      continue;
    }
    const auto* tn = FindNodeSnap(snap, pst.planned_target_node_id);
    if (tn == nullptr || tn->controller_faction_id == pst.faction_id) {
      continue;
    }
    const ContractKind ck = tn->is_wiretap_eligible ? ContractKind::CovertWiretap
                                                    : ContractKind::CovertSabotage;
    if (HasDuplicateOpenContract(state, ck, pst.faction_id, tn->node_id)) {
      continue;
    }
    DynamicContract c;
    c.kind = ck;
    c.sponsor_faction_id = pst.faction_id;
    c.target_faction_id = tn->controller_faction_id;
    c.target_node_id = tn->node_id;
    c.reward_eddies = (ck == ContractKind::CovertWiretap) ? tunables_.base_reward_covert_wiretap
                                                          : tunables_.base_reward_covert_sabotage;
    c.title = (ck == ContractKind::CovertWiretap) ? ("Plant Wiretap at " + tn->code)
                                                  : ("Sabotage Infrastructure at " + tn->code);
    c.briefing = (ck == ContractKind::CovertWiretap)
                     ? "Slip past security and jack a persistent listening daemon into their subnet."
                     : "Cripple garrison comms and power relays ahead of upcoming operations.";
    push_contract(std::move(c));
  }
}

} // namespace neon::sim
