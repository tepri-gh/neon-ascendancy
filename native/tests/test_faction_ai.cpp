#include <cmath>
#include <iostream>
#include <string>
#include <unordered_set>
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

void TestScavCampaignIntelFirstProgression() {
  using namespace neon::sim;

  WorldSimEngine sim(MakeAiTestWorldDefs());
  auto st = MakeAiTestWorldState(sim, kDay0Open);
  // Maelstrom takes Tyger node 3 so it holds two nodes bordering the Scav lair (5).
  auto* den = TerritoryEngine::FindNode(st.territory, 3);
  den->controller_faction_id = 1;
  den->title_faction_id = 1;
  EconomyEngine::FindNode(st.economy, 3)->controller_faction_id = 1;
  st.ai.campaigns.clear();
  st.ai.contracts.clear();

  std::vector<AiActionIntent> intents;
  std::vector<MissionEvent> evs;
  sim.Ai().SeedInitialActivity(st.ai, sim.BuildFactionAiSnapshot(st), kDay0Open, intents, evs);

  // One campaign (two nodes), aimed at the Scav lair, opened in Recon with a live recon op.
  const FactionCampaign* camp = nullptr;
  for (const auto& c : st.ai.campaigns) {
    AI_CHECK(c.faction_id == 1);
    camp = &c;
  }
  AI_CHECK(camp != nullptr && st.ai.campaigns.size() == 1U);
  AI_CHECK(camp->target_node_id == 5 && camp->is_scav_target && camp->prep_ops_required == 1);
  AI_CHECK(camp->phase == CampaignPhase::Recon);
  const int32_t cid = camp->campaign_id;
  bool recon_intent = false;
  for (const auto& i : intents) {
    recon_intent |= i.kind == AiActionKind::LaunchEspionageOp && i.campaign_id == cid &&
                    i.covert_op_kind == CovertOpKind::ReconSweep && i.node_id == 5;
  }
  AI_CHECK(recon_intent);

  // The recon op succeeds: against Scavs it is the one prep op, so the campaign is ready to strike.
  FactionAiEngine::LinkCampaignOp(st.ai, cid, 501);
  auto snap = sim.BuildFactionAiSnapshot(st);
  snap.op_statuses[501] = CovertOpStatus::Succeeded;
  sim.Ai().StepHour(st.ai, snap, kDay0Open + 12 * 3600, evs);
  AI_CHECK(FactionAiEngine::FindCampaignConst(st.ai, cid)->phase == CampaignPhase::ReadyToStrike);

  // Next daily pass launches the assault for this campaign.
  intents.clear();
  sim.Ai().StepDay(st.ai, snap, kDay0Open + 86400, intents, evs);
  bool assault = false;
  for (const auto& i : intents) {
    assault |= i.kind == AiActionKind::LaunchAssault && i.campaign_id == cid && i.node_id == 5;
  }
  AI_CHECK(assault);
  FactionAiEngine::LinkCampaignBattle(st.ai, cid, 777, kDay0Open + 86400);
  AI_CHECK(FactionAiEngine::FindCampaignConst(st.ai, cid)->phase == CampaignPhase::Assaulting);

  // Battle won and the node flips: consolidate, then done after 48h without a title.
  snap.battle_statuses[777] = BattleStatus::AttackerWon;
  for (auto& n : snap.nodes) {
    if (n.node_id == 5) n.controller_faction_id = 1;
  }
  sim.Ai().StepHour(st.ai, snap, kDay0Open + 90000, evs);
  AI_CHECK(FactionAiEngine::FindCampaignConst(st.ai, cid)->phase == CampaignPhase::Consolidating);
  sim.Ai().StepHour(st.ai, snap, kDay0Open + 90000 + 49 * 3600, evs);
  AI_CHECK(FactionAiEngine::FindCampaignConst(st.ai, cid)->phase == CampaignPhase::Done);
}

void TestStrongholdPrepLostBattleAndTimeouts() {
  using namespace neon::sim;

  WorldSimEngine sim(MakeAiTestWorldDefs());
  auto st = MakeAiTestWorldState(sim, kDay0Open);
  st.ai.campaigns.clear();
  auto add = [&](int32_t node_id, int32_t target_fid, CampaignPhase phase, int32_t required) {
    FactionCampaign c;
    c.campaign_id = st.ai.next_campaign_id++;
    c.faction_id = 21;
    c.target_node_id = node_id;
    c.target_faction_id = target_fid;
    c.phase = phase;
    c.phase_entered_seconds = kDay0Open;
    c.prep_ops_required = required;
    st.ai.campaigns.push_back(c);
    return c.campaign_id;
  };

  // Arasaka HQ needs recon plus two prep ops before the strike.
  const int32_t hq = add(1, 20, CampaignPhase::Recon, 2);
  auto snap = sim.BuildFactionAiSnapshot(st);
  std::vector<MissionEvent> evs;
  int32_t op_id = 600;
  auto succeed = [&](int32_t seconds) {
    FactionAiEngine::LinkCampaignOp(st.ai, hq, ++op_id);
    snap.op_statuses[op_id] = CovertOpStatus::Succeeded;
    sim.Ai().StepHour(st.ai, snap, seconds, evs);
    return FactionAiEngine::FindCampaignConst(st.ai, hq)->phase;
  };
  AI_CHECK(succeed(kDay0Open + 3600) == CampaignPhase::CovertPrep);
  AI_CHECK(succeed(kDay0Open + 7200) == CampaignPhase::CovertPrep);
  AI_CHECK(succeed(kDay0Open + 10800) == CampaignPhase::ReadyToStrike);

  // A lost battle aborts the campaign with a 48-72h retry cooldown on that node.
  FactionAiEngine::LinkCampaignBattle(st.ai, hq, 900, kDay0Open + 14400);
  snap.battle_statuses[900] = BattleStatus::DefenderWon;
  const int32_t lost_at = kDay0Open + 18000;
  sim.Ai().StepHour(st.ai, snap, lost_at, evs);
  const auto* aborted = FactionAiEngine::FindCampaignConst(st.ai, hq);
  AI_CHECK(aborted->phase == CampaignPhase::Aborted);
  AI_CHECK(aborted->retry_after_seconds >= lost_at + 48 * 3600 &&
           aborted->retry_after_seconds <= lost_at + 72 * 3600);

  // Recon with no network progress for 96h aborts; while cooling down the node is not re-picked.
  const int32_t stalled = add(3, 2, CampaignPhase::Recon, 1);
  sim.Ai().StepHour(st.ai, snap, kDay0Open + 95 * 3600, evs);
  AI_CHECK(FactionAiEngine::FindCampaignConst(st.ai, stalled)->phase == CampaignPhase::Recon);
  sim.Ai().StepHour(st.ai, snap, kDay0Open + 96 * 3600, evs);
  AI_CHECK(FactionAiEngine::FindCampaignConst(st.ai, stalled)->phase == CampaignPhase::Aborted);
  const auto* militech = FactionAiEngine::FindFactionSnap(snap, 21);
  const int32_t retry = FactionAiEngine::FindCampaignConst(st.ai, stalled)->retry_after_seconds;
  const std::unordered_set<int32_t> not_hq = {1};
  AI_CHECK(sim.Ai().PickBestBorderTarget(*militech, snap, false, &st.ai, retry - 1, true, &not_hq) != 3);
  AI_CHECK(sim.Ai().PickBestBorderTarget(*militech, snap, false, &st.ai, retry + 1, true, &not_hq) == 3);

  // Ready to strike for 7 days without striking aborts too.
  const int32_t idle = add(4, 1, CampaignPhase::ReadyToStrike, 1);
  sim.Ai().StepHour(st.ai, snap, kDay0Open + 7 * 86400, evs);
  AI_CHECK(FactionAiEngine::FindCampaignConst(st.ai, idle)->phase == CampaignPhase::Aborted);
}

void TestFixerRosterAndDistricts() {
  using namespace neon::sim;
  const char* names[] = {"Regina Jones", "Wakako Okada", "Padre Ibarra", "Muamar \"El Capitan\" Reyes",
                         "Mr. Hands", "Dino Dinovic", "Dakota Smith", "Dexter DeShawn"};
  for (int32_t id = 1; id <= 8; ++id) {
    AI_CHECK(std::string(FixerDisplayNameById(id)) == names[id - 1]);
  }
  AI_CHECK(FixerForDistrict(1) == FixerId::ReginaJones);
  AI_CHECK(FixerForDistrict(2) == FixerId::WakakoOkada);
  AI_CHECK(FixerForDistrict(3) == FixerId::PadreIbarra);
  AI_CHECK(FixerForDistrict(4) == FixerId::ElCapitan);
  AI_CHECK(FixerForDistrict(5) == FixerId::MrHands && FixerForDistrict(8) == FixerId::MrHands);
  AI_CHECK(FixerForDistrict(6) == FixerId::DinoDinovic);
  AI_CHECK(FixerForDistrict(7) == FixerId::DakotaSmith);
}

void TestBlocTaggedContractsAndStandingFiltering() {
  using namespace neon::sim;
  FactionAiEngine ai;
  auto st = ai.CreateInitialState(777ULL);
  const int32_t t0 = kDailySettlementOffsetSeconds;

  FactionAiWorldSnapshot snap;
  AiFactionSnapshot tc;
  tc.faction_id = 1;
  tc.archetype = FactionArchetype::Syndicate;
  tc.display_name = "Tyger Claws";
  tc.leading_bloc_id = 101;
  tc.bloc_ids = {101, 102, 103};
  tc.node_count = 3;
  tc.eddies = 60000;
  tc.intel = 40.0;
  snap.factions.push_back(tc);

  AiFactionSnapshot ml;
  ml.faction_id = 2;
  ml.archetype = FactionArchetype::Syndicate;
  ml.display_name = "Maelstrom";
  ml.leading_bloc_id = 201;
  ml.bloc_ids = {201, 202};
  ml.node_count = 2;
  ml.eddies = 40000;
  ml.intel = 30.0;
  snap.factions.push_back(ml);

  // Nodes owned by distinct blocs of Tyger Claws + border enemy node.
  AiNodeSnapshot n1;
  n1.node_id = 1;
  n1.code = "tc_wakako";
  n1.district_id = 2;
  n1.controller_faction_id = 1;
  n1.bloc_id = 102;
  n1.loyalty = 40.0; // Low loyalty -> triggers LoyaltyStabilize tagged with bloc 102!
  n1.adjacent_node_ids = {3};
  snap.nodes.push_back(n1);

  AiNodeSnapshot n2;
  n2.node_id = 2;
  n2.code = "tc_shinobi";
  n2.district_id = 2;
  n2.controller_faction_id = 1;
  n2.bloc_id = 103;
  n2.disruption_hours = 12; // Disrupted -> triggers SupplyRun tagged with bloc 103!
  n2.adjacent_node_ids = {3};
  snap.nodes.push_back(n2);

  AiNodeSnapshot n3;
  n3.node_id = 3;
  n3.code = "ml_totentanz";
  n3.district_id = 1;
  n3.controller_faction_id = 2;
  n3.bloc_id = 202;
  n3.adjacent_node_ids = {1, 2};
  snap.nodes.push_back(n3);

  snap.battles.push_back(AiBattleSnapshot{10, 1, 2, 3, true, 101, 202});

  std::vector<MissionEvent> evs;
  ai.RefreshMissionBoard(st, snap, t0, evs, /*include_upkeep_jobs=*/true);

  bool saw_loyalty_102 = false;
  bool saw_supply_103 = false;
  bool saw_assault_101 = false;
  bool saw_defense_202 = false;
  bool saw_fixer_gig = false;
  for (const auto& c : st.contracts) {
    if (c.status != ContractStatus::Offered) continue;
    if (c.sponsor_faction_id > 0) {
      AI_CHECK(c.sponsor_bloc_id > 0);
    }
    if (c.kind == ContractKind::LoyaltyStabilize && c.target_node_id == 1) {
      saw_loyalty_102 = (c.sponsor_bloc_id == 102);
    }
    if (c.kind == ContractKind::SupplyRun && c.target_node_id == 2) {
      saw_supply_103 = (c.sponsor_bloc_id == 103);
    }
    if (c.kind == ContractKind::AssaultSupport && c.linked_battle_id == 10) {
      saw_assault_101 = (c.sponsor_bloc_id == 101);
    }
    if (c.kind == ContractKind::NodeDefense && c.linked_battle_id == 10) {
      saw_defense_202 = (c.sponsor_bloc_id == 202);
    }
    if (c.fixer_id > 0) {
      saw_fixer_gig = true;
      AI_CHECK(c.sponsor_bloc_id == 0);
    }
  }
  AI_CHECK(saw_loyalty_102 && saw_supply_103 && saw_assault_101 && saw_defense_202 && saw_fixer_gig);

  // Hostile standing (<= -25) cancels existing Offered contracts from Tyger Claws and blocks new ones.
  snap.player_faction_standing[1] = kHostileStandingThreshold;
  // Lock out Regina (1) and Wakako (2) for 48h.
  snap.player_fixer_lockout_until[1] = t0 + 48 * kSecondsPerHour;
  snap.player_fixer_lockout_until[2] = t0 + 48 * kSecondsPerHour;
  evs.clear();
  ai.RefreshMissionBoard(st, snap, t0 + 3600, evs, /*include_upkeep_jobs=*/true);
  for (const auto& c : st.contracts) {
    if (c.status == ContractStatus::Offered) {
      AI_CHECK(c.sponsor_faction_id != 1);
      AI_CHECK(c.fixer_id != 1 && c.fixer_id != 2);
    }
  }
}

} // namespace

int RunFactionAiTests() {
  g_ai_failures = 0;
  TestWeeklyPosturesAndScavSwarmRules();
  TestAiRespectsNonAggressionPactsAndCivilWar72hDelay();
  TestDynamicBoardCapsAnd48HourHoldFallback();
  TestEndToEndContractCompletionResolvesRealWorldState();
  TestScavCampaignIntelFirstProgression();
  TestStrongholdPrepLostBattleAndTimeouts();
  TestFixerRosterAndDistricts();
  TestBlocTaggedContractsAndStandingFiltering();
  if (g_ai_failures == 0) {
    std::cout << "Faction AI & Dynamic Mission Generator tests passed.\n";
  }
  return g_ai_failures;
}
