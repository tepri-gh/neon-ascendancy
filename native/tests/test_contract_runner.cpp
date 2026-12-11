#include <cmath>
#include <iostream>
#include <vector>

#include "bounty_plan.hpp"
#include "contract_runner.hpp"
#include "transit.hpp"

namespace {

int g_runner_failures = 0;

#define RUN_CHECK(expr)                                                              \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
      ++g_runner_failures;                                                           \
      return;                                                                        \
    }                                                                                \
  } while (0)

constexpr int32_t kOpen = 9 * 3600 + 30 * 60;

neon::sim::WorldSimDefs MakeRunnerDefs() {
  using namespace neon::sim;
  WorldSimDefs defs;
  defs.territory.sub_districts = {{1, "watson_core", 1, 10}};
  defs.territory.nodes = {
      {1, "arasaka_hq", NodeSize::Medium, NodeType::Economy, true, true, false, false, 1, 5, 0, 0, 0, 20, 20, false},
      {2, "militech_fort", NodeSize::Medium, NodeType::Espionage, true, false, false, false, 1, 5, 100, 0, 0, 21, 21, false},
      {3, "tyger_den", NodeSize::Small, NodeType::Economy, false, false, false, false, 1, 1, 200, 0, 0, 2, 2, false},
  };
  defs.territory.links = {{1, 2, 100.0, false}, {2, 3, 100.0, false}, {1, 3, 120.0, false}};
  defs.economy.nodes = {
      {1, NodeSize::Medium, NodeType::Economy, true, true, false, 1, {"finance"}, {2, 3}},
      {2, NodeSize::Medium, NodeType::Espionage, true, false, false, 1, {"black_ops"}, {1, 3}},
      {3, NodeSize::Small, NodeType::Economy, false, false, false, 1, {"nightlife"}, {1, 2}},
  };
  return defs;
}

neon::sim::WorldSimState MakeRunnerState(const neon::sim::WorldSimEngine& sim) {
  using namespace neon::sim;
  auto mk = [](int32_t id, const char* name, FactionArchetype arch) {
    FactionPolitics f;
    f.faction_id = id;
    f.kind = FactionKind::Territorial;
    f.archetype = arch;
    f.original_display_name = name;
    f.display_name = name;
    f.leader_person_id = id * 100 + 1;
    f.leading_bloc_id = id * 10 + 1;
    f.political_influence = 80.0;
    return f;
  };
  std::vector<FactionPolitics> facs = {
      mk(20, "Arasaka", FactionArchetype::Corporation),
      mk(21, "Militech", FactionArchetype::Corporation),
      mk(2, "Tyger Claws", FactionArchetype::Syndicate),
  };
  std::vector<BlocRuntime> blocs;
  for (const auto& f : facs) {
    BlocRuntime b;
    b.bloc_id = f.leading_bloc_id;
    b.faction_id = f.faction_id;
    b.display_name = f.display_name + " Core";
    b.leader_person_id = f.leader_person_id;
    b.satisfaction = 80.0;
    blocs.push_back(b);
  }
  auto st = sim.CreateInitialState(777ULL, kOpen, facs, blocs, {}, {});
  st.autonomous_ai_enabled = false;
  for (auto& ef : st.economy.factions) {
    ef.eddies = 100000;
    ef.intel = 120.0;
  }
  for (auto& bm : st.military.blocs) {
    bm.reserve_manpower = 40;
  }
  return st;
}

// Board: Militech assault on Arasaka HQ (defense contract) + Militech covert job on node 3.
struct RunnerBoard {
  int32_t battle_id = 0;
  int32_t defense_cid = 0;
  int32_t covert_cid = 0;
};

RunnerBoard PostBoard(const neon::sim::WorldSimEngine& sim, neon::sim::WorldSimState& st) {
  using namespace neon::sim;
  RunnerBoard board;
  WorldSimStepResult out;
  board.battle_id = sim.LaunchNodeAssault(st, 21, 211, 1, 20, kOpen, out).battle_id;
  st.ai.postures.push_back(FactionPostureState{21, StrategicPosture::Expand, 3, 2});
  std::vector<AiActionIntent> intents;
  std::vector<MissionEvent> evs;
  sim.Ai().StepDay(st.ai, sim.BuildFactionAiSnapshot(st), kOpen, intents, evs);
  sim.Ai().RefreshMissionBoard(st.ai, sim.BuildFactionAiSnapshot(st), kOpen, evs);
  for (const auto& c : st.ai.contracts) {
    if (c.kind == ContractKind::NodeDefense && c.sponsor_faction_id == 20) {
      board.defense_cid = c.contract_id;
    } else if ((c.kind == ContractKind::CovertSabotage || c.kind == ContractKind::CovertWiretap) &&
               c.sponsor_faction_id == 21) {
      board.covert_cid = c.contract_id;
    }
  }
  return board;
}

void TestObjectiveModesAndNodeFallback() {
  using namespace neon::sim;
  WorldSimEngine sim(MakeRunnerDefs());
  const auto st = MakeRunnerState(sim);

  RUN_CHECK(ObjectiveModeForContract(ContractKind::AssaultSupport) == ObjectiveMode::Battle);
  RUN_CHECK(ObjectiveModeForContract(ContractKind::NodeDefense) == ObjectiveMode::Battle);
  RUN_CHECK(ObjectiveModeForContract(ContractKind::CovertDataHeist) == ObjectiveMode::Infiltrate);
  RUN_CHECK(ObjectiveModeForContract(ContractKind::CovertAssassination) == ObjectiveMode::Eliminate);
  RUN_CHECK(ObjectiveModeForContract(ContractKind::SupplyRun) == ObjectiveMode::Deliver);
  RUN_CHECK(ObjectiveModeForContract(ContractKind::LoyaltyStabilize) == ObjectiveMode::Stabilize);
  RUN_CHECK(ObjectiveModeForOp(CovertOpKind::AssassinateLeader) == ObjectiveMode::Eliminate);
  RUN_CHECK(ObjectiveModeForOp(CovertOpKind::LeakScandal) == ObjectiveMode::Infiltrate);
  RUN_CHECK(ObjectiveAnchorForContract(ContractKind::AssaultSupport) == ObjectiveAnchor::Staging);
  RUN_CHECK(ObjectiveAnchorForContract(ContractKind::NodeDefense) == ObjectiveAnchor::Area);
  RUN_CHECK(ObjectiveAnchorForContract(ContractKind::CovertWiretap) == ObjectiveAnchor::Terminal);
  RUN_CHECK(ObjectiveAnchorForContract(ContractKind::CovertAssassination) == ObjectiveAnchor::BossSeat);
  RUN_CHECK(ObjectiveAnchorForContract(ContractKind::SupplyRun) == ObjectiveAnchor::Staging);
  RUN_CHECK(ObjectiveAnchorForContract(ContractKind::LoyaltyStabilize) == ObjectiveAnchor::Area);

  // A real target node wins; a node-less target falls back to the faction's HQ, then any node.
  RUN_CHECK(ResolveObjectiveNode(sim, st, 3, 21) == 3);
  RUN_CHECK(ResolveObjectiveNode(sim, st, 0, 21) == 2);
  RUN_CHECK(ResolveObjectiveNode(sim, st, 999, 20) == 1);
  RUN_CHECK(ResolveObjectiveNode(sim, st, 0, 2) == 3);
  RUN_CHECK(ResolveObjectiveNode(sim, st, 0, 99) == 0);
}

void TestContractDifficultyUsesObjectiveAndTarget() {
  using namespace neon::sim;
  DynamicContract contract;
  contract.kind = ContractKind::SupplyRun;
  RUN_CHECK(ContractDifficulty(contract, NodeSize::Small) == 1);
  contract.kind = ContractKind::CovertDataHeist;
  RUN_CHECK(ContractDifficulty(contract, NodeSize::Large) == 3);
  contract.kind = ContractKind::AssaultSupport;
  RUN_CHECK(ContractDifficulty(contract, NodeSize::Large) == 4);
  RUN_CHECK(ContractDifficulty(contract, NodeSize::VeryLarge) == 5);

  contract.kind = ContractKind::NcpdBounty;
  contract.bounty_tier = static_cast<uint8_t>(BountyTier::Low);
  RUN_CHECK(ContractDifficulty(contract, NodeSize::Small) == 2);
  contract.bounty_tier = static_cast<uint8_t>(BountyTier::Extreme);
  RUN_CHECK(ContractDifficulty(contract, NodeSize::Small) == 5);
}

void TestCovertContractPaysWalletOnceAndKeepsPendingPayout() {
  using namespace neon::sim;
  WorldSimEngine sim(MakeRunnerDefs());
  auto st = MakeRunnerState(sim);
  const auto board = PostBoard(sim, st);
  RUN_CHECK(board.covert_cid > 0);

  WorldSimStepResult out;
  RUN_CHECK(sim.AcceptContract(st, board.covert_cid, kOpen, out).ok);
  const auto objectives = CollectPlayerObjectives(sim, st, 0);
  RUN_CHECK(objectives.size() == 1U);
  const auto& obj = objectives[0];
  const auto* contract = FactionAiEngine::FindContractConst(st.ai, board.covert_cid);
  RUN_CHECK(obj.contract_id == board.covert_cid && obj.op_id == contract->linked_op_id);
  RUN_CHECK(obj.op_id > 0 && obj.mode == ObjectiveMode::Infiltrate && obj.node_id == 3);
  RUN_CHECK(obj.reward_eddies == contract->reward_eddies);

  // An earlier salary stays claimable in the Hub; the contract reward goes to the wallet only.
  st.economy.player.pending_wallet_payout = 1234;
  const int64_t sponsor_before = EconomyEngine::FindFactionConst(st.economy, 21)->eddies;
  const auto done = CompleteContractInWorld(sim, st, board.covert_cid, true, false, kOpen + 600, out);
  // Undetected covert run: the listed reward plus the +25% Ghost Bonus, paid by the sponsor.
  const int64_t ghost_paid = obj.reward_eddies + (obj.reward_eddies + 2) / 4;
  RUN_CHECK(done.ok && done.wallet_eddies == ghost_paid && done.wallet_eddies > 0);
  RUN_CHECK(st.economy.player.pending_wallet_payout == 1234);
  RUN_CHECK(EconomyEngine::FindFactionConst(st.economy, 21)->eddies == sponsor_before - ghost_paid);
  const auto* op = EspionageEngine::FindOpConst(st.espionage, obj.op_id);
  RUN_CHECK(op->status == CovertOpStatus::Succeeded && !op->discovered);
  RUN_CHECK(FactionAiEngine::FindContractConst(st.ai, board.covert_cid)->status ==
            ContractStatus::Completed);
  RUN_CHECK(CollectPlayerObjectives(sim, st, 0).empty());

  // A second completion (double report, reload race) is rejected and pays nothing.
  const auto again = CompleteContractInWorld(sim, st, board.covert_cid, true, false, kOpen + 660, out);
  RUN_CHECK(!again.ok && again.wallet_eddies == 0);
  RUN_CHECK(st.economy.player.pending_wallet_payout == 1234);
  // The contract owns its op: the standalone op path refuses it.
  RUN_CHECK(!ResolvePlayerCovertOp(sim, st, obj.op_id, true, false, kOpen + 660, out).ok);
}

void TestFailedContractPaysNothing() {
  using namespace neon::sim;
  WorldSimEngine sim(MakeRunnerDefs());
  auto st = MakeRunnerState(sim);
  const auto board = PostBoard(sim, st);
  RUN_CHECK(board.covert_cid > 0);
  WorldSimStepResult out;
  RUN_CHECK(sim.AcceptContract(st, board.covert_cid, kOpen, out).ok);
  const auto done = CompleteContractInWorld(sim, st, board.covert_cid, false, true, kOpen + 60, out);
  RUN_CHECK(done.ok && done.wallet_eddies == 0);
  RUN_CHECK(st.economy.player.pending_wallet_payout == 0);
  RUN_CHECK(FactionAiEngine::FindContractConst(st.ai, board.covert_cid)->status ==
            ContractStatus::Failed);
  const auto op_id = FactionAiEngine::FindContractConst(st.ai, board.covert_cid)->linked_op_id;
  const auto* op = EspionageEngine::FindOpConst(st.espionage, op_id);
  RUN_CHECK(op->status == CovertOpStatus::Failed && op->discovered);
}

void TestStandaloneInWorldOpStealthAndDiscovery() {
  using namespace neon::sim;
  auto defs = MakeRunnerDefs();
  defs.espionage.concurrent_base_slots = 3;  // Three ops at once from one sponsor.
  WorldSimEngine sim(defs);
  auto st = MakeRunnerState(sim);
  WorldSimStepResult out;

  auto launch = [&](CovertOpKind kind, bool in_world) {
    CovertOpRequest req;
    req.kind = kind;
    req.sponsor_faction_id = 20;
    req.target_faction_id = 2;
    req.target_node_id = 3;
    req.in_world_player_contract = in_world;
    return sim.LaunchCovertOp(st, req, kOpen, out).op_id;
  };
  const int32_t ghost_op = launch(CovertOpKind::Wiretap, true);
  const int32_t loud_op = launch(CovertOpKind::AssassinateLieutenant, true);
  const int32_t contractor_op = launch(CovertOpKind::SabotageNode, false);
  RUN_CHECK(ghost_op > 0 && loud_op > 0 && contractor_op > 0);

  // Only the player faction's in-world ops are V's objectives; contractor ops stay off-screen.
  RUN_CHECK(CollectPlayerObjectives(sim, st, 21).empty());
  const auto objectives = CollectPlayerObjectives(sim, st, 20);
  RUN_CHECK(objectives.size() == 2U);
  RUN_CHECK(objectives[0].contract_id == 0 && objectives[0].op_id == ghost_op);
  RUN_CHECK(objectives[0].mode == ObjectiveMode::Infiltrate && objectives[0].node_id == 3);
  RUN_CHECK(objectives[1].op_id == loud_op && objectives[1].mode == ObjectiveMode::Eliminate);
  RUN_CHECK(objectives[1].anchor == ObjectiveAnchor::BossSeat);

  RUN_CHECK(ResolvePlayerCovertOp(sim, st, ghost_op, true, false, kOpen + 60, out).ok);
  RUN_CHECK(!EspionageEngine::FindOpConst(st.espionage, ghost_op)->discovered);
  RUN_CHECK(ResolvePlayerCovertOp(sim, st, loud_op, true, true, kOpen + 60, out).ok);
  const auto* loud = EspionageEngine::FindOpConst(st.espionage, loud_op);
  RUN_CHECK(loud->status == CovertOpStatus::Succeeded && loud->discovered);
  // Being made burns the sponsor's network in the target and puts it on alert.
  bool alerted = false;
  for (const auto& net : st.espionage.networks) {
    if (net.owner_faction_id == 20 && net.target_faction_id == 2) {
      alerted = net.alert_hours_remaining > 0;
    }
  }
  RUN_CHECK(alerted);

  // Resolved ops and contractor ops are refused.
  RUN_CHECK(!ResolvePlayerCovertOp(sim, st, ghost_op, true, false, kOpen + 120, out).ok);
  RUN_CHECK(!ResolvePlayerCovertOp(sim, st, contractor_op, true, false, kOpen + 120, out).ok);
  RUN_CHECK(CollectPlayerObjectives(sim, st, 20).empty());
}

void TestBattleVerdictFollowsTheSimBattle() {
  using namespace neon::sim;
  WorldSimEngine sim(MakeRunnerDefs());
  auto st = MakeRunnerState(sim);
  const auto board = PostBoard(sim, st);
  RUN_CHECK(board.battle_id > 0 && board.defense_cid > 0);
  WorldSimStepResult out;
  RUN_CHECK(sim.AcceptContract(st, board.defense_cid, kOpen, out).ok);

  const auto objectives = CollectPlayerObjectives(sim, st, 0);
  RUN_CHECK(objectives.size() == 1U && objectives[0].mode == ObjectiveMode::Battle);
  RUN_CHECK(objectives[0].linked_battle_id == board.battle_id && objectives[0].node_id == 1);
  RUN_CHECK(JudgeContractBattle(st, board.defense_cid) == BattleVerdict::Pending);
  RUN_CHECK(JudgeContractBattle(st, 999) == BattleVerdict::None);

  // The losing side for the employer reads as a loss, without touching the contract.
  auto lost = st;
  MilitaryEngine::FindBattle(lost.military, board.battle_id)->status = BattleStatus::AttackerWon;
  RUN_CHECK(JudgeContractBattle(lost, board.defense_cid) == BattleVerdict::EmployerLost);
  MilitaryEngine::FindBattle(lost.military, board.battle_id)->status = BattleStatus::Aborted;
  RUN_CHECK(JudgeContractBattle(lost, board.defense_cid) == BattleVerdict::Aborted);

  // The live slice wipes the attackers: the sim resolves the battle for the employer.
  const auto* battle = MilitaryEngine::FindBattleConst(st.military, board.battle_id);
  std::vector<MilitaryEvent> me;
  RUN_CHECK(sim.Military().RecordInWorldBattleCasualties(
      st.military, board.battle_id, battle->attacker_troops, 0, sim.BuildMilitaryContext(st),
      kOpen + 300, me));
  RUN_CHECK(JudgeContractBattle(st, board.defense_cid) == BattleVerdict::EmployerWon);

  const auto reward = FactionAiEngine::FindContractConst(st.ai, board.defense_cid)->reward_eddies;
  const auto done = CompleteContractInWorld(sim, st, board.defense_cid, true, false, kOpen + 310, out);
  RUN_CHECK(done.ok && done.wallet_eddies == reward);
  RUN_CHECK(st.economy.player.pending_wallet_payout == 0);
}

void TestStaleOverrideCleanupProtectsAcceptedContractsAndRaids() {
  using namespace neon::sim;
  WorldSimEngine sim(MakeRunnerDefs());
  auto st = MakeRunnerState(sim);
  const auto board = PostBoard(sim, st);
  RUN_CHECK(board.battle_id > 0 && board.defense_cid > 0);

  // Add an AssaultSupport contract on a second active battle and a third unprotected battle.
  WorldSimStepResult out;
  const int32_t raid_battle_id = sim.LaunchNodeAssault(st, 20, 201, 3, 2, kOpen, out).battle_id;
  RUN_CHECK(raid_battle_id > 0);
  RUN_CHECK(sim.Military().SetBattleInWorldOverride(st.military, raid_battle_id, true));

  // Accept the defense contract -> arms in_world_override on board.battle_id.
  RUN_CHECK(sim.AcceptContract(st, board.defense_cid, kOpen, out).ok);
  RUN_CHECK(MilitaryEngine::FindBattleConst(st.military, board.battle_id)->in_world_override);

  // Stale override cleanup clears the unprotected battle but preserves the accepted contract's battle.
  RUN_CHECK(ClearStaleBattleInWorldOverrides(st));
  RUN_CHECK(MilitaryEngine::FindBattleConst(st.military, board.battle_id)->in_world_override);
  RUN_CHECK(!MilitaryEngine::FindBattleConst(st.military, raid_battle_id)->in_world_override);
  RUN_CHECK(!ClearStaleBattleInWorldOverrides(st));

  // A pending player raid or an active player-in-squad convoy protects its target battle too.
  RUN_CHECK(sim.Military().SetBattleInWorldOverride(st.military, raid_battle_id, true));
  RUN_CHECK(!ClearStaleBattleInWorldOverrides(st, raid_battle_id, nullptr));
  RUN_CHECK(MilitaryEngine::FindBattleConst(st.military, raid_battle_id)->in_world_override);

  TransitLedger ledger;
  RaidConvoyRequest req;
  req.attacker_faction_id = 20;
  req.defender_faction_id = 2;
  req.origin_node_id = 1;
  req.dest_node_id = 3;
  req.battle_id = raid_battle_id;
  req.player_in_squad = true;
  req.main_route = {
      TransitWaypoint{1, 1, GarrisonPoint{0.0, 0.0, 0.0}, 100.0f, 14.0f, false},
      TransitWaypoint{2, 1, GarrisonPoint{100.0, 0.0, 0.0}, 0.0f, 14.0f, false},
  };
  const int32_t transit_id = ledger.ScheduleRaidConvoy(req);
  RUN_CHECK(transit_id > 0);
  RUN_CHECK(!ClearStaleBattleInWorldOverrides(st, 0, &ledger));
  RUN_CHECK(MilitaryEngine::FindBattleConst(st.military, raid_battle_id)->in_world_override);

  // Once the raid convoy is cancelled (no longer active) and not pending, cleanup clears the override.
  ledger.CancelTransit(transit_id);
  RUN_CHECK(ClearStaleBattleInWorldOverrides(st, 0, &ledger));
  RUN_CHECK(!MilitaryEngine::FindBattleConst(st.military, raid_battle_id)->in_world_override);
  RUN_CHECK(MilitaryEngine::FindBattleConst(st.military, board.battle_id)->in_world_override);

  // Hourly ticks must not resolve the protected battle off screen while V travels to the node,
  // whereas the unprotected battle resumes off-screen resolution.
  (void)sim.AdvanceTime(st, kOpen + 6 * 3600);
  const auto* protected_bat = MilitaryEngine::FindBattleConst(st.military, board.battle_id);
  RUN_CHECK(protected_bat != nullptr && protected_bat->status == BattleStatus::Active);
  RUN_CHECK(protected_bat->in_world_override && protected_bat->hours_elapsed == 0);
  const auto* unprotected_bat = MilitaryEngine::FindBattleConst(st.military, raid_battle_id);
  RUN_CHECK(unprotected_bat != nullptr &&
            (unprotected_bat->hours_elapsed > 0 || unprotected_bat->status != BattleStatus::Active));

  // Once the contract is no longer Accepted (e.g. Expired/Failed/Completed), cleanup clears the override.
  auto* contract = FactionAiEngine::FindContract(st.ai, board.defense_cid);
  RUN_CHECK(contract != nullptr);
  contract->status = ContractStatus::Expired;
  RUN_CHECK(ClearStaleBattleInWorldOverrides(st, 0, &ledger));
  RUN_CHECK(!MilitaryEngine::FindBattleConst(st.military, board.battle_id)->in_world_override);
}

}  // namespace

void TestTerminalAndInformantAnchors() {
  using namespace neon::sim;

  RUN_CHECK(ObjectiveModeForContract(ContractKind::CovertRecon) == ObjectiveMode::Infiltrate);
  RUN_CHECK(ObjectiveModeForContract(ContractKind::WhistleblowerDrop) == ObjectiveMode::Infiltrate);
  RUN_CHECK(ObjectiveModeForContract(ContractKind::RogueDataWipe) == ObjectiveMode::Infiltrate);
  RUN_CHECK(ObjectiveModeForContract(ContractKind::BlackMarketDrop) == ObjectiveMode::Deliver);
  RUN_CHECK(ObjectiveModeForContract(ContractKind::CovertInformantKill) == ObjectiveMode::EliminateInformant);
  RUN_CHECK(ObjectiveModeForContract(ContractKind::FixerInformantHit) == ObjectiveMode::EliminateInformant);
  RUN_CHECK(ObjectiveModeForOp(CovertOpKind::ReconSweep) == ObjectiveMode::Infiltrate);
  RUN_CHECK(ObjectiveModeForOp(CovertOpKind::EliminateInformant) == ObjectiveMode::EliminateInformant);
  RUN_CHECK(ObjectiveAnchorForContract(ContractKind::RogueDataWipe) == ObjectiveAnchor::Terminal);
  RUN_CHECK(ObjectiveAnchorForContract(ContractKind::FixerInformantHit) == ObjectiveAnchor::InformantPost);
  RUN_CHECK(ObjectiveAnchorForContract(ContractKind::BlackMarketDrop) == ObjectiveAnchor::Staging);
  RUN_CHECK(ObjectiveAnchorForOp(CovertOpKind::SabotageNode) == ObjectiveAnchor::Terminal);
  RUN_CHECK(ObjectiveAnchorForOp(CovertOpKind::AssassinateLeader) == ObjectiveAnchor::BossSeat);
  RUN_CHECK(ObjectiveAnchorForOp(CovertOpKind::EliminateInformant) == ObjectiveAnchor::InformantPost);

  // Terminal spots: devices near the node, then work spots inside it, then 'work' posts, then the boss.
  GarrisonNodeAnchors node;
  node.area_pos = {0.0, 0.0, 0.0};
  node.area_radius_m = 20.0;
  node.boss_seat = {5.0, 0.0, 0.0};
  const std::vector<GarrisonPoint> devices = {{100.0, 0.0, 0.0}, {45.0, 0.0, 0.0}, {12.0, 0.0, 0.0}};
  const std::vector<GarrisonPoint> work = {{30.0, 0.0, 0.0}, {10.0, 0.0, 0.0}};
  auto spots = ComputeTerminalSpots(node, devices, work);
  RUN_CHECK(spots.size() == 2U && spots[0].x == 12.0 && spots[1].x == 45.0);
  spots = ComputeTerminalSpots(node, {{100.0, 0.0, 0.0}}, work);
  RUN_CHECK(spots.size() == 1U && spots[0].x == 10.0);
  node.guard_posts = {{3.0, 3.0, 0.0}, {6.0, 6.0, 0.0}};
  node.guard_post_spot_kinds = {"guard", "work"};
  spots = ComputeTerminalSpots(node, {}, {});
  RUN_CHECK(spots.size() == 1U && spots[0].x == 6.0 && spots[0].y == 6.0);
  node.guard_post_spot_kinds = {"guard", "sit"};
  spots = ComputeTerminalSpots(node, {}, {});
  RUN_CHECK(spots.size() == 1U && spots[0].x == 5.0);

  // Informant post: off duty and >= 8 m from the boss, else off duty, else far, else the area.
  node.guard_posts = {{5.5, 0.0, 0.0}, {15.0, 0.0, 0.0}, {-20.0, 0.0, 0.0}};
  node.guard_post_off_duty = {1, 0, 1};
  RUN_CHECK(ComputeInformantPost(node).x == -20.0);
  node.guard_post_off_duty = {1, 0, 0};
  RUN_CHECK(ComputeInformantPost(node).x == 5.5);
  node.guard_post_off_duty = {0, 0, 0};
  RUN_CHECK(ComputeInformantPost(node).x == 15.0);
  node.guard_posts.clear();
  node.guard_post_off_duty.clear();
  RUN_CHECK(ComputeInformantPost(node).x == 0.0);

  // Waypoints: jobs spread across terminal spots; missing anchors fall back to the area.
  node.terminal_spots = {{1.0, 0.0, 0.0}, {2.0, 0.0, 0.0}};
  node.informant_post = {-7.0, 1.0, 0.0};
  RUN_CHECK(ResolveObjectivePoint(node, ObjectiveAnchor::Terminal, 3).x == 2.0);
  RUN_CHECK(ResolveObjectivePoint(node, ObjectiveAnchor::Terminal, 4).x == 1.0);
  RUN_CHECK(ResolveObjectivePoint(node, ObjectiveAnchor::InformantPost, 1).x == -7.0);
  RUN_CHECK(ResolveObjectivePoint(node, ObjectiveAnchor::BossSeat, 1).x == 5.0);
  node.informant_post = {};
  RUN_CHECK(ResolveObjectivePoint(node, ObjectiveAnchor::InformantPost, 1).x == 0.0);
}

void TestSelfRunInformantOpCompromisesTheNode() {
  using namespace neon::sim;
  WorldSimEngine sim(MakeRunnerDefs());
  auto st = MakeRunnerState(sim);
  WorldSimStepResult out;

  // SELF (V): an in-world op costs intel only and becomes V's objective at the informant post.
  auto* sponsor = EconomyEngine::FindFaction(st.economy, 20);
  const int64_t eddies_before = sponsor->eddies;
  const double intel_before = sponsor->intel;
  CovertOpRequest req;
  req.kind = CovertOpKind::EliminateInformant;
  req.sponsor_faction_id = 20;
  req.target_faction_id = 2;
  req.target_node_id = 3;
  req.contractor_tier = ContractorTier::Street;
  req.in_world_player_contract = true;
  const auto op = sim.LaunchCovertOp(st, req, kOpen, out);
  RUN_CHECK(op.ok && op.eddies_cost == 0);
  RUN_CHECK(sponsor->eddies == eddies_before && sponsor->intel == intel_before - op.intel_cost);
  const auto objectives = CollectPlayerObjectives(sim, st, 20);
  RUN_CHECK(objectives.size() == 1U && objectives[0].op_id == op.op_id);
  RUN_CHECK(objectives[0].mode == ObjectiveMode::EliminateInformant);
  RUN_CHECK(objectives[0].anchor == ObjectiveAnchor::InformantPost);
  RUN_CHECK(objectives[0].subtype == ContractKind::CovertInformantKill);

  // Informant down: compromised for 72h, -10 loyalty, -15% strength.
  const double loyalty_before = EconomyEngine::FindNodeConst(st.economy, 3)->loyalty;
  const double strength_before = TerritoryEngine::FindNodeConst(st.territory, 3)->strength;
  RUN_CHECK(ResolvePlayerCovertOp(sim, st, op.op_id, true, false, kOpen + 60, out).ok);
  const auto* node = EconomyEngine::FindNodeConst(st.economy, 3);
  RUN_CHECK(node->intel_compromised_hours == 72);
  RUN_CHECK(std::abs(node->loyalty - (loyalty_before - 10.0)) < 1e-9);
  RUN_CHECK(std::abs(TerritoryEngine::FindNodeConst(st.territory, 3)->strength - (strength_before - 0.15)) < 1e-9);

  // The compromise wears off hour by hour.
  (void)sim.AdvanceTime(st, kOpen + 3 * 3600);
  RUN_CHECK(EconomyEngine::FindNodeConst(st.economy, 3)->intel_compromised_hours < 72);
}

int RunContractRunnerTests() {
  g_runner_failures = 0;
  TestObjectiveModesAndNodeFallback();
  TestContractDifficultyUsesObjectiveAndTarget();
  TestCovertContractPaysWalletOnceAndKeepsPendingPayout();
  TestFailedContractPaysNothing();
  TestStandaloneInWorldOpStealthAndDiscovery();
  TestBattleVerdictFollowsTheSimBattle();
  TestStaleOverrideCleanupProtectsAcceptedContractsAndRaids();
  TestTerminalAndInformantAnchors();
  TestSelfRunInformantOpCompromisesTheNode();
  if (g_runner_failures == 0) {
    std::cout << "Contract runner tests passed.\n";
  }
  return g_runner_failures;
}
