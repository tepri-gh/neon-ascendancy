#include "contract_runner.hpp"

#include <algorithm>

#include "transit.hpp"

namespace neon::sim {

ObjectiveMode ObjectiveModeForContract(ContractKind kind) {
  switch (kind) {
    case ContractKind::AssaultSupport:
    case ContractKind::NodeDefense:
      return ObjectiveMode::Battle;
    case ContractKind::CovertAssassination:
      return ObjectiveMode::Eliminate;
    case ContractKind::SupplyRun:
      return ObjectiveMode::Deliver;
    case ContractKind::LoyaltyStabilize:
      return ObjectiveMode::Stabilize;
    case ContractKind::CovertWiretap:
    case ContractKind::CovertSabotage:
    case ContractKind::CovertDataHeist:
    case ContractKind::CovertScandalLeak:
      return ObjectiveMode::Infiltrate;
    case ContractKind::NcpdBounty:
      return ObjectiveMode::Bounty;
  }
  return ObjectiveMode::Infiltrate;
}

ObjectiveMode ObjectiveModeForOp(CovertOpKind kind) {
  switch (kind) {
    case CovertOpKind::AssassinatePolitician:
    case CovertOpKind::AssassinateLieutenant:
    case CovertOpKind::AssassinateLeader:
      return ObjectiveMode::Eliminate;
    case CovertOpKind::Wiretap:
    case CovertOpKind::SabotageNode:
    case CovertOpKind::StealResearch:
    case CovertOpKind::FomentUnrest:
    case CovertOpKind::LeakScandal:
      return ObjectiveMode::Infiltrate;
  }
  return ObjectiveMode::Infiltrate;
}

ObjectiveAnchor ObjectiveAnchorForContract(ContractKind kind) {
  switch (kind) {
    case ContractKind::AssaultSupport:
    case ContractKind::SupplyRun:
      return ObjectiveAnchor::Staging;
    case ContractKind::NodeDefense:
    case ContractKind::LoyaltyStabilize:
      return ObjectiveAnchor::Area;
    case ContractKind::CovertWiretap:
    case ContractKind::CovertSabotage:
    case ContractKind::CovertDataHeist:
    case ContractKind::CovertScandalLeak:
    case ContractKind::CovertAssassination:
      return ObjectiveAnchor::BossSeat;
    case ContractKind::NcpdBounty:
      return ObjectiveAnchor::HustleSite;
  }
  return ObjectiveAnchor::Area;
}

int32_t ResolveObjectiveNode(
    const WorldSimEngine& sim,
    const WorldSimState& state,
    int32_t target_node_id,
    int32_t target_faction_id) {
  if (target_node_id > 0 &&
      TerritoryEngine::FindNodeConst(state.territory, target_node_id) != nullptr) {
    return target_node_id;
  }
  if (target_faction_id <= 0) {
    return 0;
  }
  int32_t fallback = 0;
  for (const auto& node : state.territory.nodes) {
    if (node.controller_faction_id != target_faction_id) {
      continue;
    }
    const auto* def = sim.Territory().FindNodeDef(node.node_id);
    if (def != nullptr && def->is_hq) {
      return node.node_id;
    }
    if (fallback == 0) {
      fallback = node.node_id;
    }
  }
  return fallback;
}

std::vector<PlayerObjective> CollectPlayerObjectives(
    const WorldSimEngine& sim, const WorldSimState& state, int32_t player_faction_id) {
  std::vector<PlayerObjective> out;
  std::vector<int32_t> contract_ops;
  for (const auto& c : state.ai.contracts) {
    if (c.status != ContractStatus::Accepted) {
      continue;
    }
    PlayerObjective o;
    o.contract_id = c.contract_id;
    o.op_id = c.linked_op_id;
    o.mode = ObjectiveModeForContract(c.kind);
    o.anchor = ObjectiveAnchorForContract(c.kind);
    if (c.kind == ContractKind::NcpdBounty) {
      o.node_id = 0;
      o.site_id = c.target_site_id;
    } else {
      o.node_id = ResolveObjectiveNode(sim, state, c.target_node_id, c.target_faction_id);
      o.site_id = 0;
    }
    o.sponsor_faction_id = c.sponsor_faction_id;
    o.target_faction_id = c.target_faction_id;
    o.linked_battle_id = c.linked_battle_id;
    o.reward_eddies = c.reward_eddies;
    out.push_back(o);
    if (c.linked_op_id > 0) {
      contract_ops.push_back(c.linked_op_id);
    }
  }
  if (player_faction_id <= 0) {
    return out;
  }
  for (const auto& op : state.espionage.ops) {
    if (op.status != CovertOpStatus::Active || !op.in_world_player_contract ||
        op.sponsor_faction_id != player_faction_id ||
        std::find(contract_ops.begin(), contract_ops.end(), op.op_id) != contract_ops.end()) {
      continue;
    }
    PlayerObjective o;
    o.op_id = op.op_id;
    o.mode = ObjectiveModeForOp(op.kind);
    o.anchor = ObjectiveAnchor::BossSeat;
    o.node_id = ResolveObjectiveNode(sim, state, op.target_node_id, op.target_faction_id);
    o.sponsor_faction_id = op.sponsor_faction_id;
    o.target_faction_id = op.target_faction_id;
    out.push_back(o);
  }
  return out;
}

BattleVerdict JudgeContractBattle(const WorldSimState& state, int32_t contract_id) {
  const auto* c = FactionAiEngine::FindContractConst(state.ai, contract_id);
  if (c == nullptr || c->linked_battle_id <= 0) {
    return BattleVerdict::None;
  }
  const auto* b = MilitaryEngine::FindBattleConst(state.military, c->linked_battle_id);
  if (b == nullptr) {
    return BattleVerdict::None;
  }
  switch (b->status) {
    case BattleStatus::Active:
      return BattleVerdict::Pending;
    case BattleStatus::Aborted:
      return BattleVerdict::Aborted;
    case BattleStatus::AttackerWon:
    case BattleStatus::DefenderWon: {
      const int32_t winner = b->status == BattleStatus::AttackerWon ? b->attacker_faction_id
                                                                    : b->defender_faction_id;
      return winner == c->sponsor_faction_id ? BattleVerdict::EmployerWon
                                             : BattleVerdict::EmployerLost;
    }
  }
  return BattleVerdict::None;
}

InWorldCompletion CompleteContractInWorld(
    const WorldSimEngine& sim,
    WorldSimState& state,
    int32_t contract_id,
    bool succeeded,
    bool discovered,
    int32_t game_seconds,
    WorldSimStepResult& out_events) {
  InWorldCompletion done;
  const auto res =
      sim.CompleteContract(state, contract_id, succeeded, discovered, game_seconds, out_events);
  if (!res.ok) {
    done.error = res.error;
    return done;
  }
  // CompleteContract queues the reward as a pending Hub payout; V is paid on the spot instead.
  auto& pending = state.economy.player.pending_wallet_payout;
  done.wallet_eddies = std::min(std::max<int64_t>(res.reward_eddies, 0), std::max<int64_t>(pending, 0));
  pending -= done.wallet_eddies;
  done.performance_bonus = res.performance_bonus;
  done.ok = true;
  return done;
}

BountyCompletionResult CompleteBountyInWorld(
    const WorldSimEngine& sim,
    WorldSimState& state,
    int32_t contract_id,
    bool succeeded,
    bool full_site_clear,
    int32_t kills,
    int32_t game_seconds,
    WorldSimStepResult& out_events) {
  BountyCompletionResult out;
  const auto* pre = FactionAiEngine::FindContractConst(state.ai, contract_id);
  if (pre == nullptr) {
    out.error = "unknown contract_id";
    return out;
  }
  if (pre->kind != ContractKind::NcpdBounty) {
    out.error = "contract is not an NCPD bounty";
    return out;
  }
  if (pre->status != ContractStatus::Accepted) {
    out.error = "bounty contract is not currently accepted";
    return out;
  }

  const DynamicContract snap = *pre;
  const bool own_faction =
      (snap.target_faction_id > 0 && state.economy.player.faction_id == snap.target_faction_id);

  const auto base_done = CompleteContractInWorld(
      sim, state, contract_id, succeeded, /*discovered=*/true, game_seconds, out_events);
  if (!base_done.ok) {
    out.error = base_done.error;
    return out;
  }

  out.ok = true;
  out.performance_bonus = base_done.performance_bonus;
  if (succeeded) {
    out.base_eddies = base_done.wallet_eddies;
    out.clear_bonus_eddies = full_site_clear ? std::max<int64_t>(0, snap.bounty_clear_bonus) : 0;
    out.total_eddies = out.base_eddies + out.clear_bonus_eddies;
    out.street_cred_xp = std::max<int32_t>(0, snap.bounty_street_cred);
    out.own_faction_penalty = own_faction;

    if (out.clear_bonus_eddies > 0) {
      if (auto* sf = EconomyEngine::FindFaction(state.economy, snap.sponsor_faction_id);
          sf != nullptr) {
        sf->eddies = std::max<int64_t>(0, sf->eddies - out.clear_bonus_eddies);
        sf->week_upkeep_paid += out.clear_bonus_eddies;
      }
    }
    if (kills > 0 && snap.target_faction_id > 0) {
      out.attrition_drained = sim.RecordHustleAttrition(
          state, snap.target_faction_id, kills, game_seconds, out_events);
    }
  }
  return out;
}

InWorldCompletion ResolvePlayerCovertOp(
    const WorldSimEngine& sim,
    WorldSimState& state,
    int32_t op_id,
    bool succeeded,
    bool discovered,
    int32_t game_seconds,
    WorldSimStepResult& out_events) {
  InWorldCompletion done;
  const auto* op = EspionageEngine::FindOpConst(state.espionage, op_id);
  if (op == nullptr || op->status != CovertOpStatus::Active) {
    done.error = "covert op is not active";
    return done;
  }
  if (!op->in_world_player_contract) {
    done.error = "covert op is not held for V";
    return done;
  }
  for (const auto& c : state.ai.contracts) {
    if (c.status == ContractStatus::Accepted && c.linked_op_id == op_id) {
      done.error = "covert op belongs to an accepted contract";
      return done;
    }
  }
  if (!sim.ResolveInWorldCovertOp(state, op_id, succeeded, discovered, game_seconds, out_events)) {
    done.error = "covert op could not be resolved";
    return done;
  }
  done.ok = true;
  return done;
}

bool IsBattleProtectedFromStaleOverrideClear(
    const WorldSimState& state,
    int32_t battle_id,
    int32_t pending_player_raid_battle_id,
    const TransitLedger* transit_ledger) {
  if (battle_id <= 0) {
    return false;
  }
  for (const auto& c : state.ai.contracts) {
    if (c.status == ContractStatus::Accepted && c.linked_battle_id == battle_id) {
      return true;
    }
  }
  if (pending_player_raid_battle_id == battle_id) {
    return true;
  }
  if (transit_ledger != nullptr && transit_ledger->FindActivePlayerRaid(battle_id) > 0) {
    return true;
  }
  return false;
}

bool ClearStaleBattleInWorldOverrides(
    WorldSimState& state,
    int32_t pending_player_raid_battle_id,
    const TransitLedger* transit_ledger) {
  bool changed = false;
  for (auto& b : state.military.battles) {
    if (!b.in_world_override) {
      continue;
    }
    if (b.status == BattleStatus::Active &&
        IsBattleProtectedFromStaleOverrideClear(
            state, b.battle_id, pending_player_raid_battle_id, transit_ledger)) {
      continue;
    }
    b.in_world_override = false;
    changed = true;
  }
  return changed;
}

}  // namespace neon::sim
