#include <cmath>
#include <iostream>
#include <string>
#include <vector>

#include "faction_ai.hpp"
#include "world_sim.hpp"

namespace {

int g_ai_failures = 0;

#define AI_CHECK(expr)                                                               \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
      ++g_ai_failures;                                                               \
      return;                                                                        \
    }                                                                                \
  } while (0)

constexpr int32_t kDay0Open = 9 * 3600 + 30 * 60;

neon::sim::WorldSimDefs MakeAiTestWorldDefs() {
  using namespace neon::sim;
  WorldSimDefs defs;
  defs.territory.sub_districts = {{1, "watson_core", 1, 10}};
  defs.territory.nodes = {
      {1, "arasaka_hq", NodeSize::Medium, NodeType::Economy, true, true, false, false, 1, 5, 0, 0, 0, 20, 20, false},
      {2, "militech_fort", NodeSize::Medium, NodeType::Espionage, true, false, false, false, 1, 5, 100, 0, 0, 21, 21, false},
      {3, "tyger_den", NodeSize::Small, NodeType::Economy, false, false, false, false, 1, 1, 200, 0, 0, 2, 2, false},
      {4, "maelstrom_plant", NodeSize::Small, NodeType::Tech, false, false, false, false, 1, 1, 300, 0, 0, 1, 1, false},
      {5, "scav_lair", NodeSize::Small, NodeType::Military, false, false, false, false, 1, 1, 400, 0, 0, 7, 0, false},
  };
  defs.territory.links = {
      {1, 2, 100.0, false},
      {2, 3, 100.0, false},
      {3, 4, 100.0, false},
      {4, 5, 100.0, false},
      {1, 3, 120.0, false},
  };
  defs.economy.nodes = {
      {1, NodeSize::Medium, NodeType::Economy, true, true, false, 1, {"finance"}, {2, 3}},
      {2, NodeSize::Medium, NodeType::Espionage, true, false, false, 1, {"black_ops"}, {1, 3}},
      {3, NodeSize::Small, NodeType::Economy, false, false, false, 1, {"nightlife"}, {1, 2, 4}},
      {4, NodeSize::Small, NodeType::Tech, false, false, false, 1, {"cyberware"}, {3, 5}},
      {5, NodeSize::Small, NodeType::Military, false, false, false, 1, {"scavenging"}, {4}},
  };
  return defs;
}

neon::sim::WorldSimState MakeAiTestWorldState(const neon::sim::WorldSimEngine& sim, int32_t start_sec) {
  using namespace neon::sim;
  auto mk_fac = [](int32_t id, const char* name, FactionArchetype arch) {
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
      mk_fac(20, "Arasaka", FactionArchetype::Corporation),
      mk_fac(21, "Militech", FactionArchetype::Corporation),
      mk_fac(2, "Tyger Claws", FactionArchetype::Syndicate),
      mk_fac(1, "Maelstrom", FactionArchetype::IdeologicalCollective),
      mk_fac(7, "Scavengers", FactionArchetype::Special),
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
  std::unordered_map<int32_t, FactionTechTiers> tech;
  auto st = sim.CreateInitialState(5555ULL, start_sec, facs, blocs, {}, tech);
  for (auto& ef : st.economy.factions) {
    ef.eddies = 100000;
    ef.intel = 120.0;
  }
  for (auto& bm : st.military.blocs) {
    bm.reserve_manpower = 40;
  }
  return st;
}

void TestWeeklyPosturesAndScavSwarmRules() {
  using namespace neon::sim;

  WorldSimEngine sim(MakeAiTestWorldDefs());
  auto st = MakeAiTestWorldState(sim, kDay0Open);

  // Put Maelstrom (1) in low cash -> Defend; Tyger Claws (2) holding untitled node -> Consolidate.
  EconomyEngine::FindFaction(st.economy, 1)->eddies = 2000;
  TerritoryEngine::FindNode(st.territory, 3)->title_faction_id = 0;

  const auto snap = sim.BuildFactionAiSnapshot(st);
  std::vector<AiActionIntent> intents;
  std::vector<MissionEvent> evs;
  sim.Ai().StepWeek(st.ai, snap, kDay0Open, intents, evs);

  AI_CHECK(FactionAiEngine::FindPostureConst(st.ai, kAiScavFactionId)->posture ==
           StrategicPosture::SwarmRaid);
  AI_CHECK(FactionAiEngine::FindPostureConst(st.ai, 20)->posture == StrategicPosture::TechPush);
  AI_CHECK(FactionAiEngine::FindPostureConst(st.ai, 1)->posture == StrategicPosture::Defend);
  AI_CHECK(FactionAiEngine::FindPostureConst(st.ai, 2)->posture == StrategicPosture::Consolidate);

  // Verify Scavs NEVER emit claim, espionage, lobby, or research intents, and have no ticker!
  for (const auto& intent : intents) {
    if (intent.faction_id == kAiScavFactionId) {
      AI_CHECK(intent.kind == AiActionKind::LaunchAssault);
    }
  }
  AI_CHECK(MarketEngine::FindTickerByFactionConst(st.market, kAiScavFactionId) == nullptr);

  // Run several Daily passes -> Scavs must never file claims, run espionage, or post board contracts.
  intents.clear();
  evs.clear();
  for (int d = 0; d < 6; ++d) {
    sim.Ai().StepDay(st.ai, snap, kDay0Open + d * 86400, intents, evs);
  }
  for (const auto& intent : intents) {
    if (intent.faction_id == kAiScavFactionId) {
      AI_CHECK(intent.kind == AiActionKind::LaunchAssault);
    }
  }
  for (const auto& c : st.ai.contracts) {
    AI_CHECK(c.sponsor_faction_id != kAiScavFactionId);
  }
}

void TestAiRespectsNonAggressionPactsAndCivilWar72hDelay() {
  using namespace neon::sim;

  WorldSimEngine sim(MakeAiTestWorldDefs());
  auto st = MakeAiTestWorldState(sim, kDay0Open);

  // Militech (21) has finished prep on two targets: Arasaka HQ (1) and Tyger Claws node 3.
  // Arasaka signs a pact; Tyger Claws (2) is in civil war (<72h).
  st.ai.postures.push_back(FactionPostureState{21, StrategicPosture::Expand, 0, 0});
  st.politics.pacts.push_back(PactRecord{20, 21, PactOrigin::Deal, 0, 30, true});
  auto ready_campaign = [&](int32_t node_id, int32_t target_fid) {
    FactionCampaign camp;
    camp.campaign_id = st.ai.next_campaign_id++;
    camp.faction_id = 21;
    camp.target_node_id = node_id;
    camp.target_faction_id = target_fid;
    camp.phase = CampaignPhase::ReadyToStrike;
    camp.phase_entered_seconds = kDay0Open;
    st.ai.campaigns.push_back(camp);
    return camp.campaign_id;
  };
  const int32_t pact_campaign = ready_campaign(1, 20);
  const int32_t war_campaign = ready_campaign(3, 2);

  auto* tyger = PoliticsEngine::FindFaction(st.politics, 2);
  tyger->civil_war_active = true;
  tyger->leadership_state = LeadershipState::InternalWar;
  tyger->civil_war_hours_elapsed = 24; // Within 72-hour anti-steamroll window!

  auto check_militech_attacks_node = [&](int32_t target_nid) {
    const auto snap = sim.BuildFactionAiSnapshot(st);
    std::vector<AiActionIntent> intents;
    std::vector<MissionEvent> evs;
    sim.Ai().StepDay(st.ai, snap, kDay0Open, intents, evs);
    for (const auto& i : intents) {
      if (i.faction_id == 21 && i.kind == AiActionKind::LaunchAssault && i.node_id == target_nid) {
        return true;
      }
    }
    return false;
  };

  // Must NOT attack Arasaka (pact aborts that campaign) or Tyger Claws (civil war < 72h).
  AI_CHECK(!check_militech_attacks_node(1));
  AI_CHECK(FactionAiEngine::FindCampaignConst(st.ai, pact_campaign)->phase == CampaignPhase::Aborted);
  AI_CHECK(!check_militech_attacks_node(3));
  AI_CHECK(FactionAiEngine::FindCampaignConst(st.ai, war_campaign)->phase ==
           CampaignPhase::ReadyToStrike);

  // Once 72h civil-war window passes, Militech MAY strike Tyger Claws node 3!
  tyger->civil_war_hours_elapsed = 80;
  AI_CHECK(check_militech_attacks_node(3));
}

void TestDynamicBoardCapsAnd48HourHoldFallback() {
  using namespace neon::sim;

  WorldSimEngine sim(MakeAiTestWorldDefs());
  auto st = MakeAiTestWorldState(sim, kDay0Open);
  st.autonomous_ai_enabled = false; // Drive board refresh explicitly to inspect caps & 48h expiry.

  // Create low loyalty + disruption across multiple nodes so many real contracts qualify.
  for (auto& en : st.economy.nodes) {
    if (en.controller_faction_id != kAiScavFactionId) {
      en.loyalty = 35.0;
      en.disruption_hours = 24;
    }
  }
  st.ai.postures.push_back(FactionPostureState{21, StrategicPosture::Expand, 3, 2});
  st.ai.postures.push_back(FactionPostureState{20, StrategicPosture::Expand, 2, 21});

  const auto snap = sim.BuildFactionAiSnapshot(st);
  std::vector<AiActionIntent> intents;
  std::vector<MissionEvent> evs;
  sim.Ai().StepDay(st.ai, snap, kDay0Open, intents, evs);
  sim.Ai().RefreshMissionBoard(st.ai, snap, kDay0Open, evs);

  const size_t offered = FactionAiEngine::CountContractsByStatus(st.ai, ContractStatus::Offered);
  AI_CHECK(offered >= 4U && offered <= sim.Ai().Tunables().max_offered_board_contracts);

  // Find a covert contract + 3 other contracts to verify the 3-active cap and 48h hold window.
  int32_t covert_cid = 0;
  std::vector<int32_t> other_cids;
  for (const auto& c : st.ai.contracts) {
    if (c.status == ContractStatus::Offered) {
      if ((c.kind == ContractKind::CovertSabotage || c.kind == ContractKind::CovertWiretap) &&
          covert_cid == 0) {
        covert_cid = c.contract_id;
      } else {
        other_cids.push_back(c.contract_id);
      }
    }
  }
  AI_CHECK(covert_cid > 0 && other_cids.size() >= 3U);

  WorldSimStepResult out;
  // Accept 3 contracts (including the covert contract).
  AI_CHECK(sim.AcceptContract(st, covert_cid, kDay0Open, out).ok);
  AI_CHECK(sim.AcceptContract(st, other_cids[0], kDay0Open, out).ok);
  AI_CHECK(sim.AcceptContract(st, other_cids[1], kDay0Open, out).ok);
  // 4th accept must fail (max 3 concurrent accepted contracts).
  AI_CHECK(!sim.AcceptContract(st, other_cids[2], kDay0Open, out).ok);

  // Accepting the covert contract must have created a real CovertOpRecord paused for V!
  const auto* cc = FactionAiEngine::FindContractConst(st.ai, covert_cid);
  AI_CHECK(cc != nullptr && cc->linked_op_id > 0);
  AI_CHECK(cc->expires_at_seconds == kDay0Open + 48 * 3600);
  const auto* op = EspionageEngine::FindOpConst(st.espionage, cc->linked_op_id);
  AI_CHECK(op != nullptr && op->in_world_player_contract && op->status == CovertOpStatus::Active);

  // Advance 24 hours: still held for V (neither expired nor auto-resolved off-screen).
  (void)sim.AdvanceTime(st, kDay0Open + 24 * 3600);
  AI_CHECK(FactionAiEngine::FindContractConst(st.ai, covert_cid)->status == ContractStatus::Accepted);
  AI_CHECK(EspionageEngine::FindOpConst(st.espionage, cc->linked_op_id)->status ==
           CovertOpStatus::Active);

  // Advance past 48-hour hold window -> contract expires cleanly AND op falls back to off-screen!
  const auto exp_step = sim.AdvanceTime(st, kDay0Open + 49 * 3600);
  AI_CHECK(FactionAiEngine::FindContractConst(st.ai, covert_cid)->status == ContractStatus::Expired);
  AI_CHECK(!EspionageEngine::FindOpConst(st.espionage, cc->linked_op_id)->in_world_player_contract);
  bool saw_expired_evt = false;
  for (const auto& me : exp_step.mission_events) {
    if (me.type == MissionEventType::ContractExpired && me.primary_id == covert_cid) {
      saw_expired_evt = true;
    }
  }
  AI_CHECK(saw_expired_evt);
}

void TestEndToEndContractCompletionResolvesRealWorldState() {
  using namespace neon::sim;

  WorldSimEngine sim(MakeAiTestWorldDefs());
  auto st = MakeAiTestWorldState(sim, kDay0Open);
  st.autonomous_ai_enabled = false;

  // Employ V at Arasaka (20) so Arasaka contracts arrive as FactionOrder with performance bonuses.
  sim.Economy().SetPlayerEmployment(st.economy, 20, PlayerRank::Enforcer);
  sim.Economy().SetPlayerWeeklyPerformance(st.economy, 40.0);

  // 1. Trigger a low-loyalty Arasaka node + active assault on Arasaka HQ by Militech.
  EconomyEngine::FindNode(st.economy, 1)->loyalty = 35.0;
  WorldSimStepResult out;
  const auto atk = sim.LaunchNodeAssault(st, 21, 211, 1, 20, kDay0Open, out);
  AI_CHECK(atk.ok);

  // Also set Militech planned target to Tyger Claws node 3 for a freelance covert sabotage contract.
  st.ai.postures.push_back(FactionPostureState{21, StrategicPosture::Expand, 3, 2});

  const auto snap = sim.BuildFactionAiSnapshot(st);
  std::vector<AiActionIntent> intents;
  std::vector<MissionEvent> evs;
  sim.Ai().StepDay(st.ai, snap, kDay0Open, intents, evs);
  sim.Ai().RefreshMissionBoard(st.ai, snap, kDay0Open, evs);

  int32_t loyalty_cid = 0;
  int32_t defense_cid = 0;
  int32_t sabotage_cid = 0;
  for (const auto& c : st.ai.contracts) {
    if (c.kind == ContractKind::LoyaltyStabilize && c.sponsor_faction_id == 20) {
      loyalty_cid = c.contract_id;
    } else if (c.kind == ContractKind::NodeDefense && c.sponsor_faction_id == 20) {
      defense_cid = c.contract_id;
    } else if (c.kind == ContractKind::CovertSabotage && c.sponsor_faction_id == 21) {
      sabotage_cid = c.contract_id;
    }
  }
  AI_CHECK(loyalty_cid > 0 && defense_cid > 0 && sabotage_cid > 0);
  AI_CHECK(FactionAiEngine::FindContractConst(st.ai, loyalty_cid)->channel ==
           ContractChannel::FactionOrder);
  AI_CHECK(FactionAiEngine::FindContractConst(st.ai, sabotage_cid)->channel ==
           ContractChannel::FreelanceBoard);

  // Complete FactionOrder LoyaltyStabilize -> +20 loyalty, wallet paid, weekly performance boosted!
  AI_CHECK(sim.AcceptContract(st, loyalty_cid, kDay0Open, out).ok);
  const auto lcomp = sim.CompleteContract(st, loyalty_cid, true, false, kDay0Open + 600, out);
  AI_CHECK(lcomp.ok && lcomp.reward_eddies > 0);
  AI_CHECK(EconomyEngine::FindNodeConst(st.economy, 1)->loyalty >= 54.9);
  AI_CHECK(st.economy.player.weekly_performance_score >= 57.9);

  // Accept & complete NodeDefense -> battle resolves DefenderWon & Arasaka keeps HQ!
  AI_CHECK(sim.AcceptContract(st, defense_cid, kDay0Open + 600, out).ok);
  AI_CHECK(MilitaryEngine::FindBattleConst(st.military, atk.battle_id)->in_world_override);
  const auto dcomp = sim.CompleteContract(st, defense_cid, true, false, kDay0Open + 1200, out);
  AI_CHECK(dcomp.ok);
  AI_CHECK(MilitaryEngine::FindBattleConst(st.military, atk.battle_id)->status ==
           BattleStatus::DefenderWon);
  AI_CHECK(TerritoryEngine::FindNodeConst(st.territory, 1)->controller_faction_id == 20);

  // Accept & complete CovertSabotage against Tyger Claws node 3 -> disrupts node + shocks KROG!
  const double krog_before = MarketEngine::FindTickerConst(st.market, "KROG")->price;
  AI_CHECK(sim.AcceptContract(st, sabotage_cid, kDay0Open + 1200, out).ok);
  const auto scomp = sim.CompleteContract(st, sabotage_cid, true, false, kDay0Open + 1800, out);
  AI_CHECK(scomp.ok);
  AI_CHECK(EconomyEngine::FindNodeConst(st.economy, 3)->disruption_hours > 0);
  AI_CHECK(MarketEngine::FindTickerConst(st.market, "KROG")->price < krog_before);
}

} // namespace

int RunFactionAiTests() {
  g_ai_failures = 0;
  TestWeeklyPosturesAndScavSwarmRules();
  TestAiRespectsNonAggressionPactsAndCivilWar72hDelay();
  TestDynamicBoardCapsAnd48HourHoldFallback();
  TestEndToEndContractCompletionResolvesRealWorldState();
  if (g_ai_failures == 0) {
    std::cout << "Faction AI & Dynamic Mission Generator tests passed.\n";
  }
  return g_ai_failures;
}
