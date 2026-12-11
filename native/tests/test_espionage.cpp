#include <algorithm>
#include <cmath>
#include <iostream>
#include <vector>

#include "espionage.hpp"
#include "world_sim.hpp"

namespace {

int g_esp_failures = 0;
constexpr int32_t kEspionageScavFactionIdForTest = 7;

#define NESP_CHECK(expr)                                                             \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
      ++g_esp_failures;                                                              \
      return;                                                                        \
    }                                                                                \
  } while (0)

void TestCounterIntelContractorTiersAndWiretaps() {
  using namespace neon::sim;

  EspionageEngine engine;
  auto state = engine.CreateInitialState(777);

  EspionageExternalContext ctx;
  ctx.faction_intel[5] = 200.0;   // Voodoo Boys (Espionage strength)
  ctx.faction_eddies[5] = 200000;
  ctx.faction_espionage_nodes[5] = 2; // Max concurrent ops = 1 + 2 = 3
  ctx.faction_total_netrunners[5] = 8;

  ctx.faction_intel[20] = 200.0;  // Arasaka (Espionage strength)
  ctx.faction_eddies[20] = 500000;
  ctx.faction_espionage_nodes[20] = 2;
  ctx.faction_total_netrunners[20] = 10;

  ctx.faction_espionage_nodes[6] = 0; // Animals (Tribe -> Espionage weakness)
  ctx.faction_total_netrunners[6] = 2;
  ctx.node_controller[10] = 6;
  ctx.node_wiretap_eligible[10] = true;

  // Arasaka Counter-Intel strictly exceeds Animals Counter-Intel.
  NESP_CHECK(engine.ComputeCounterIntelRating(state, 20, 5, ctx) >
             engine.ComputeCounterIntelRating(state, 6, 5, ctx));

  // Concurrent op cap scales with espionage nodes: VDB (2) -> 3, Animals (0) -> 1.
  NESP_CHECK(engine.ComputeMaxConcurrentOps(5, ctx) == 3);
  NESP_CHECK(engine.ComputeMaxConcurrentOps(6, ctx) == 1);

  // Contractor tiers: Legend > Pro > Street in both cost and success, lower in discovery.
  CovertOpRequest base_req;
  base_req.kind = CovertOpKind::SabotageNode;
  base_req.sponsor_faction_id = 5;
  base_req.target_faction_id = 6;
  base_req.target_node_id = 10;

  base_req.contractor_tier = ContractorTier::Street;
  const auto o_street = engine.PreviewOpOdds(state, base_req, ctx);
  base_req.contractor_tier = ContractorTier::Pro;
  const auto o_pro = engine.PreviewOpOdds(state, base_req, ctx);
  base_req.contractor_tier = ContractorTier::Legend;
  const auto o_legend = engine.PreviewOpOdds(state, base_req, ctx);

  NESP_CHECK(o_street.eddies_cost < o_pro.eddies_cost && o_pro.eddies_cost < o_legend.eddies_cost);
  NESP_CHECK(o_street.success_chance < o_pro.success_chance &&
             o_pro.success_chance < o_legend.success_chance);
  NESP_CHECK(o_street.discovery_chance > o_pro.discovery_chance &&
             o_pro.discovery_chance > o_legend.discovery_chance);

  // Plant a persistent wiretap via player contract handoff -> boosts network daily until swept/purged.
  CovertOpRequest wt_req;
  wt_req.kind = CovertOpKind::Wiretap;
  wt_req.sponsor_faction_id = 5;
  wt_req.target_faction_id = 6;
  wt_req.target_node_id = 10;
  wt_req.in_world_player_contract = true;

  const auto launched = engine.LaunchCovertOp(state, wt_req, ctx, 0);
  NESP_CHECK(launched.ok);
  std::vector<EspionageEvent> evts;
  // Player contract must NOT auto-resolve on StepHour!
  for (int h = 1; h <= 24; ++h) {
    engine.StepHour(state, h * 3600, ctx, evts);
  }
  NESP_CHECK(EspionageEngine::FindOpConst(state, launched.op_id)->status == CovertOpStatus::Active);

  // V completes the wiretap in-world undetected!
  NESP_CHECK(engine.ResolveInWorldOp(state, launched.op_id, true, false, 24 * 3600, evts));
  NESP_CHECK(state.wiretaps.size() == 1U && state.wiretaps[0].active);
  const double pen0 = engine.GetNetworkPenetration(state, 5, 6);
  NESP_CHECK(pen0 >= 12.0);

  // Advance daily ticks -> persistent wiretap passively grows Spy Network past Operational (25+).
  for (int d = 1; d <= 5; ++d) {
    engine.StepDay(state, (d + 1) * 86400, ctx, evts);
  }
  NESP_CHECK(engine.GetNetworkPenetration(state, 5, 6) > pen0);
  NESP_CHECK(engine.GetVisibilityTier(state, 5, 6) >= SpyVisibilityTier::Operational);

  // Target purges wiretap cleanly.
  NESP_CHECK(engine.PurgeWiretap(state, state.wiretaps[0].wiretap_id, 10 * 86400, evts));
  NESP_CHECK(!state.wiretaps[0].active);
}

void TestEspionageWorldSimCrossPillarIntegration() {
  using namespace neon::sim;

  WorldSimDefs defs;
  defs.territory.sub_districts = {{1, "pacifica", 1, 4}};
  defs.territory.nodes = {
      {1, "vdb_hub", NodeSize::Large, NodeType::Espionage, true, true, false, false, 1, 5, 0, 0, 0, 5, 5, false},
      {2, "ar_tower", NodeSize::VeryLarge, NodeType::Economy, true, true, true, true, 1, 5, 200, 0, 0, 20, 20, false},
  };
  defs.territory.links = {{1, 2, 200.0, false}};
  defs.economy.nodes = {
      {1, NodeSize::Large, NodeType::Espionage, true, true, false, 1, {"netrunning"}, {2}},
      {2, NodeSize::VeryLarge, NodeType::Economy, true, true, true, 1, {"finance"}, {1}},
  };

  WorldSimEngine engine(defs);

  FactionPolitics vdb;
  vdb.faction_id = 5;
  vdb.archetype = FactionArchetype::IdeologicalCollective;
  vdb.original_display_name = "Voodoo Boys";
  vdb.leader_person_id = 50;
  vdb.leading_bloc_id = 501;

  FactionPolitics ar;
  ar.faction_id = 20;
  ar.archetype = FactionArchetype::Corporation;
  ar.original_display_name = "Arasaka";
  ar.leader_person_id = 200;
  ar.leading_bloc_id = 201;

  BlocRuntime b_vdb{501, 5, "Coastview Cell", 50, 40.0, 1.0, 2.0, 80.0, BlocEscalation::Content, CivilWarSide::None, {}, {}};
  BlocRuntime b_ar{201, 20, "Arasaka Board", 200, 40.0, 1.0, 2.0, 80.0, BlocEscalation::Content, CivilWarSide::None, {}, {}};

  std::unordered_map<int32_t, FactionTechTiers> tech;
  tech[5] = {1, 2, 1, 1, 1};
  tech[20] = {5, 5, 5, 4, 5};

  auto state = engine.CreateInitialState(
      404, kDailySettlementOffsetSeconds, {vdb, ar}, {b_vdb, b_ar}, {}, tech);
  EconomyEngine::FindFaction(state.economy, 5)->intel = 500.0;
  EconomyEngine::FindFaction(state.economy, 5)->eddies = 500000;

  WorldSimStepResult evts;

  // 1. StealResearch transfers research_progress into VDB's Weapons track!
  CovertOpRequest sr;
  sr.kind = CovertOpKind::StealResearch;
  sr.sponsor_faction_id = 5;
  sr.target_faction_id = 20;
  sr.target_tech_category = TechCategory::Weapons;
  sr.in_world_player_contract = true;
  const auto sr_launch = engine.LaunchCovertOp(state, sr, kDailySettlementOffsetSeconds, evts);
  NESP_CHECK(sr_launch.ok);
  NESP_CHECK(engine.ResolveInWorldCovertOp(
      state, sr_launch.op_id, true, false, kDailySettlementOffsetSeconds + 100, evts));
  NESP_CHECK(EconomyEngine::FindFactionConst(state.economy, 5)->research_progress[0] >= 45.0);

  // 2. SabotageNode disrupts node 2 & damages garrison strength!
  CovertOpRequest sab;
  sab.kind = CovertOpKind::SabotageNode;
  sab.sponsor_faction_id = 5;
  sab.target_faction_id = 20;
  sab.target_node_id = 2;
  sab.in_world_player_contract = true;
  const auto sab_launch = engine.LaunchCovertOp(state, sab, kDailySettlementOffsetSeconds + 200, evts);
  NESP_CHECK(sab_launch.ok);
  NESP_CHECK(engine.ResolveInWorldCovertOp(
      state, sab_launch.op_id, true, false, kDailySettlementOffsetSeconds + 300, evts));
  NESP_CHECK(EconomyEngine::FindNodeConst(state.economy, 2)->disruption_hours == 48);
  NESP_CHECK(TerritoryEngine::FindNodeConst(state.territory, 2)->strength < 1.0);

  // 3. AssassinateLeader blocked while Spy Network < 75, allowed once >= 75 -> triggers InternalWar!
  CovertOpRequest hit;
  hit.kind = CovertOpKind::AssassinateLeader;
  hit.sponsor_faction_id = 5;
  hit.target_faction_id = 20;
  hit.in_world_player_contract = true;
  NESP_CHECK(!engine.LaunchCovertOp(state, hit, kDailySettlementOffsetSeconds + 400, evts).ok);

  engine.Espionage().AdjustNetworkPenetration(state.espionage, 5, 20, 80.0);
  const auto hit_launch = engine.LaunchCovertOp(state, hit, kDailySettlementOffsetSeconds + 500, evts);
  NESP_CHECK(hit_launch.ok);
  NESP_CHECK(engine.ResolveInWorldCovertOp(
      state, hit_launch.op_id, true, true, kDailySettlementOffsetSeconds + 600, evts));

  // Arasaka leader killed -> leader_person_id == 0 -> InternalWar!
  // Discovered -> VDB network burned (-25) & relation degraded toward Hostile!
  const auto* ar_pol = PoliticsEngine::FindFactionConst(state.politics, 20);
  NESP_CHECK(ar_pol->leader_person_id == 0);
  NESP_CHECK(ar_pol->leadership_state == LeadershipState::InternalWar);
  NESP_CHECK(engine.Espionage().GetNetworkPenetration(state.espionage, 5, 20) <= 55.0);
  NESP_CHECK(engine.Politics().GetRelation(state.politics, 5, 20) == RelationLevel::Hostile);
}

} // namespace

void TestReconSweepInformantAndSelfOps() {
  using namespace neon::sim;

  EspionageEngine engine;
  auto state = engine.CreateInitialState(4242);
  EspionageExternalContext ctx;
  ctx.faction_intel[2] = 100.0;
  ctx.faction_eddies[2] = 100000;
  ctx.node_controller[9] = kEspionageScavFactionIdForTest;

  // Scav nodes are valid recon / informant targets; a node is required.
  CovertOpRequest recon;
  recon.kind = CovertOpKind::ReconSweep;
  recon.sponsor_faction_id = 2;
  recon.target_faction_id = kEspionageScavFactionIdForTest;
  recon.target_node_id = 9;
  recon.contractor_tier = ContractorTier::Street;
  auto no_node = recon;
  no_node.target_node_id = 0;
  NESP_CHECK(!engine.LaunchCovertOp(state, no_node, ctx, 0).ok);

  // Contractors charge eddies; a V-run (in-world) op costs intel only.
  const auto hired = engine.PreviewOpOdds(state, recon, ctx);
  auto self = recon;
  self.in_world_player_contract = true;
  const auto own = engine.PreviewOpOdds(state, self, ctx);
  NESP_CHECK(hired.intel_cost == 12.0 && hired.eddies_cost > 0);
  NESP_CHECK(own.intel_cost == 12.0 && own.eddies_cost == 0);

  const auto launched = engine.LaunchCovertOp(state, self, ctx, 0);
  NESP_CHECK(launched.ok && launched.eddies_cost == 0 && launched.intel_cost == 12.0);
  NESP_CHECK(EspionageEngine::FindOpConst(state, launched.op_id)->hours_remaining == 12);
  std::vector<EspionageEvent> evs;
  NESP_CHECK(engine.ResolveInWorldOp(state, launched.op_id, true, false, 3600, evs));
  NESP_CHECK(std::abs(engine.GetNetworkPenetration(state, 2, kEspionageScavFactionIdForTest) - 18.0) < 1e-9);
  NESP_CHECK(std::any_of(evs.begin(), evs.end(), [](const EspionageEvent& e) {
    return e.type == EspionageEventType::ReconCompleted;
  }));

  CovertOpRequest hit = recon;
  hit.kind = CovertOpKind::EliminateInformant;
  hit.in_world_player_contract = true;
  const auto hit_op = engine.LaunchCovertOp(state, hit, ctx, 0);
  NESP_CHECK(hit_op.ok);
  evs.clear();
  NESP_CHECK(engine.ResolveInWorldOp(state, hit_op.op_id, true, false, 7200, evs));
  const auto informant = std::find_if(evs.begin(), evs.end(), [](const EspionageEvent& e) {
    return e.type == EspionageEventType::InformantEliminated;
  });
  NESP_CHECK(informant != evs.end());
  NESP_CHECK(informant->primary_id == 9 && informant->secondary_id == kEspionageScavFactionIdForTest);
  NESP_CHECK(informant->tertiary_id == 72 && informant->amount == -1500);
  NESP_CHECK(std::abs(engine.GetNetworkPenetration(state, 2, kEspionageScavFactionIdForTest) - 33.0) < 1e-9);
}

int RunEspionageTests() {
  g_esp_failures = 0;
  TestCounterIntelContractorTiersAndWiretaps();
  TestEspionageWorldSimCrossPillarIntegration();
  TestReconSweepInformantAndSelfOps();
  return g_esp_failures;
}
