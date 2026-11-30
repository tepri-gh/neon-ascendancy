#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "store.hpp"
#include "world_sim.hpp"

namespace {

int g_ws_failures = 0;

#define NWS_CHECK(expr)                                                              \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
      ++g_ws_failures;                                                               \
      return;                                                                        \
    }                                                                                \
  } while (0)

void TestEndToEndCrossPillarCausalLoop() {
  using namespace neon::sim;

  WorldSimDefs defs;
  defs.territory.sub_districts = {{1, "watson_core", 1, 4}};
  defs.territory.nodes = {
      {1, "arasaka_hub", NodeSize::Large, NodeType::Economy, true, true, false, false, 1, 5, 0, 0, 0, 20, 20, false},
      {2, "mael_outpost", NodeSize::Medium, NodeType::Tech, false, false, false, false, 1, 2, 100, 0, 0, 1, 1, false},
  };
  defs.territory.links = {{1, 2, 100.0, false}};

  defs.economy.nodes = {
      {1, NodeSize::Large, NodeType::Economy, true, true, false, 1, {"finance", "logistics"}, {2}},
      {2, NodeSize::Medium, NodeType::Tech, false, false, false, 1, {"cyberware"}, {1}},
  };

  WorldSimEngine engine(defs);

  FactionPolitics ar;
  ar.faction_id = 20;
  ar.archetype = FactionArchetype::Corporation;
  ar.original_display_name = "Arasaka";
  ar.leader_person_id = 1;
  ar.leading_bloc_id = 101;
  ar.political_influence = 200.0;

  FactionPolitics mael;
  mael.faction_id = 1;
  mael.archetype = FactionArchetype::IdeologicalCollective;
  mael.original_display_name = "Maelstrom";
  mael.leader_person_id = 2;
  mael.leading_bloc_id = 201;
  mael.political_influence = 100.0;

  BlocRuntime ar_bloc{101, 20, "Arasaka Execs", 1, 40.0, 1.0, 2.0, 80.0, BlocEscalation::Content, CivilWarSide::None, {}, {}};
  BlocRuntime mael_bloc{201, 1, "Maelstrom Core", 2, 40.0, 1.0, 2.0, 80.0, BlocEscalation::Content, CivilWarSide::None, {}, {}};

  std::unordered_map<int32_t, FactionTechTiers> tech;
  tech[20] = {5, 5, 5, 4, 5}; // Arasaka T5 across the board (incl. Robotics T5!)
  tech[1] = {1, 1, 1, 1, 1};

  // Seed a lore lieutenant seated at Maelstrom node 2 so capture kills them & charges replacement cost.
  GarrisonNodeAnchors anc2;
  anc2.node_id = 2;
  anc2.code = "mael_outpost";
  anc2.initial_faction_id = 1;
  anc2.lore_boss_name = "Dum Dum";
  anc2.lore_boss_record_id = "Character.q003_dumdum";

  const int32_t t0 = kDailySettlementOffsetSeconds; // Day 0, 09:30 AM
  auto state = engine.CreateInitialState(99, t0, {ar, mael}, {ar_bloc, mael_bloc}, {}, tech, {anc2});
  engine.Economy().SetPlayerEmployment(state.economy, 20, PlayerRank::Enforcer);
  engine.Economy().SetPlayerWeeklyPerformance(state.economy, 100.0);

  const int32_t ar_weapons_before = EconomyEngine::FindFactionConst(state.economy, 20)->materiel_stock[0][4];
  const int64_t ar_sub_before = EconomyEngine::FindFactionConst(state.economy, 20)->current_weekly_subsidy;

  // 1. Arasaka launches coordinated assault on adjacent Maelstrom node 2.
  WorldSimStepResult launch_evts;
  const auto assault = engine.LaunchNodeAssault(state, 20, 101, 2, 24, t0, launch_evts);
  NWS_CHECK(assault.ok);
  NWS_CHECK(TerritoryEngine::FindNodeConst(state.territory, 2)->contested_by_faction_id == 20);

  // 2. Step 12 hours -> battle resolves -> Territory captures node 2 -> PersonLedger kills Dum Dum
  //    -> Economy charges replacement cost + disrupts node 2 + consumes Arasaka materiel!
  const auto battle_step = engine.AdvanceTime(state, t0 + 12 * kSecondsPerHour);
  NWS_CHECK(battle_step.hours_settled == 12);
  NWS_CHECK(TerritoryEngine::FindNodeConst(state.territory, 2)->controller_faction_id == 20);
  // Assault takes physical control untitled (Maelstrom still holds legal title 1).
  NWS_CHECK(TerritoryEngine::FindNodeConst(state.territory, 2)->title_faction_id == 1);
  NWS_CHECK(EconomyEngine::FindNodeConst(state.economy, 2)->controller_faction_id == 20);
  NWS_CHECK(EconomyEngine::FindNodeConst(state.economy, 2)->disruption_hours > 0);
  NWS_CHECK(EconomyEngine::FindFactionConst(state.economy, 20)->materiel_stock[0][4] < ar_weapons_before);

  // Dum Dum was seated at node 2 -> must now be Dead in PersonLedger, and Maelstrom charged replacement cost.
  bool saw_replacement_cost = false;
  for (const auto& e : battle_step.economy_events) {
    if (e.type == EconomyEventType::ReplacementCostCharged && e.primary_id == 1) {
      saw_replacement_cost = true;
    }
  }
  NWS_CHECK(saw_replacement_cost);
  NWS_CHECK(state.people.ResolveNodeBosses(2, 1).primary == nullptr);

  // 3. Arasaka files City Hall claim on node 2 (High ProCorp favor -> guaranteed 100% approval!).
  const auto claim = engine.FileNodeClaim(state, 20, 2, t0 + 12 * kSecondsPerHour);
  NWS_CHECK(claim.ok && claim.approved);

  // 4. Advance 15 full days -> coring (14 days for Corp Medium) completes -> ClaimCompleted
  //    automatically routes to Territory::TransferTitle and syncs Economy title = 20!
  //    Also settles 2 weekly ticks: Arasaka subsidy rises and player receives 2 weekly salaries!
  const auto two_weeks = engine.AdvanceTime(state, t0 + 15 * kSecondsPerDay);
  NWS_CHECK(two_weeks.days_settled == 15);
  NWS_CHECK(two_weeks.weeks_settled == 2);
  NWS_CHECK(TerritoryEngine::FindNodeConst(state.territory, 2)->title_faction_id == 20);
  NWS_CHECK(EconomyEngine::FindNodeConst(state.economy, 2)->title_faction_id == 20);
  NWS_CHECK(EconomyEngine::FindFactionConst(state.economy, 20)->current_weekly_subsidy > ar_sub_before);
  // Enforcer at 100% performance: 3000 + 2500 = 5500/week -> 11000 queued over 2 weeks.
  NWS_CHECK(state.economy.player.pending_wallet_payout == 11000);
}

void TestReal123NodeNightCityHeadlessSimulation(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  NWS_CHECK(world.Open(world_db_path, true, err));
  const auto& gnodes = world.GarrisonNodes();
  NWS_CHECK(gnodes.size() == 123U);

  WorldSimDefs defs;
  std::unordered_set<int32_t> fid_set;

  for (const auto& gn : gnodes) {
    const int32_t sd_id = std::max(1, world.FindNearestSubTerritory(gn.area_pos.x, gn.area_pos.y));
    TerritoryNodeDef tnd;
    tnd.node_id = gn.node_id;
    tnd.code = gn.code;
    tnd.size = gn.size;
    tnd.type = gn.type;
    tnd.is_hq = gn.is_hq;
    tnd.is_logistics = gn.is_logistics;
    tnd.is_meeting_spot = gn.is_meeting_spot;
    tnd.sub_district_id = sd_id;
    tnd.x = gn.area_pos.x;
    tnd.y = gn.area_pos.y;
    tnd.z = gn.area_pos.z;
    tnd.initial_controller_faction_id = gn.initial_faction_id;
    defs.territory.nodes.push_back(tnd);

    EconomyNodeDef end;
    end.node_id = gn.node_id;
    end.size = gn.size;
    end.type = gn.type;
    end.is_hq = gn.is_hq;
    end.is_logistics = gn.is_logistics;
    end.sub_district_id = sd_id;
    defs.economy.nodes.push_back(end);

    fid_set.insert(gn.initial_faction_id);
  }

  // Connect each node to its 2 nearest neighbors for realistic local cultural/border topology.
  for (size_t i = 0; i < defs.territory.nodes.size(); ++i) {
    std::vector<std::pair<double, int32_t>> dists;
    dists.reserve(defs.territory.nodes.size());
    for (size_t j = 0; j < defs.territory.nodes.size(); ++j) {
      if (i == j) continue;
      const double dx = defs.territory.nodes[i].x - defs.territory.nodes[j].x;
      const double dy = defs.territory.nodes[i].y - defs.territory.nodes[j].y;
      dists.push_back({std::hypot(dx, dy), defs.territory.nodes[j].node_id});
    }
    std::sort(dists.begin(), dists.end());
    for (size_t k = 0; k < 2 && k < dists.size(); ++k) {
      const int32_t a = std::min(defs.territory.nodes[i].node_id, dists[k].second);
      const int32_t b = std::max(defs.territory.nodes[i].node_id, dists[k].second);
      defs.territory.links.push_back({a, b, dists[k].first, false});
    }
  }
  // Mirror adjacency into EconomyNodeDef so cultural pressure flows across the exact same graph.
  for (const auto& lnk : defs.territory.links) {
    for (auto& en : defs.economy.nodes) {
      if (en.node_id == lnk.node_a) en.adjacent_node_ids.push_back(lnk.node_b);
      if (en.node_id == lnk.node_b) en.adjacent_node_ids.push_back(lnk.node_a);
    }
  }

  std::vector<FactionPolitics> factions;
  std::vector<BlocRuntime> blocs;
  std::unordered_map<int32_t, FactionTechTiers> start_tech;
  int32_t next_bloc_id = 1;

  for (int32_t fid : fid_set) {
    const auto prof = GetFactionPillarProfile(fid);
    const auto* wf = world.FindFaction(fid);
    FactionPolitics fp;
    fp.faction_id = fid;
    fp.archetype = prof.archetype;
    fp.original_display_name = (wf != nullptr) ? wf->display_name : ("Faction " + std::to_string(fid));
    fp.display_name = fp.original_display_name;
    fp.government = DefaultGovernmentForArchetype(prof.archetype);
    fp.leader_person_id = fid * 10;
    fp.leading_bloc_id = next_bloc_id;
    fp.political_influence = 50.0;
    factions.push_back(fp);

    BlocRuntime br;
    br.bloc_id = next_bloc_id++;
    br.faction_id = fid;
    br.display_name = fp.original_display_name + " Core";
    br.leader_person_id = fp.leader_person_id;
    br.demand = 40.0;
    br.severity = 1.0;
    br.base_daily_influence = 2.0;
    br.satisfaction = 80.0;
    if (fid == 50) {
      br.traits.push_back("elite_response");
    }
    blocs.push_back(br);

    start_tech[fid] = world.GetFactionStartingTech(fid);
  }

  WorldSimEngine engine(defs);
  const int32_t t0 = kDailySettlementOffsetSeconds;

  // Determinism check: single 1-week jump vs. 168 individual 1-hour steps produce identical state!
  auto state_jump = engine.CreateInitialState(2077, t0, factions, blocs, {}, start_tech, gnodes);
  auto state_step = engine.CreateInitialState(2077, t0, factions, blocs, {}, start_tech, gnodes);

  (void)engine.AdvanceTime(state_jump, t0 + kSecondsPerWeek);
  for (int32_t h = 1; h <= 168; ++h) {
    (void)engine.AdvanceTime(state_step, t0 + h * kSecondsPerHour);
  }
  NWS_CHECK(state_jump.clock.hour_index == state_step.clock.hour_index);
  NWS_CHECK(state_jump.clock.day_index == state_step.clock.day_index);
  NWS_CHECK(state_jump.clock.week_index == state_step.clock.week_index);
  NWS_CHECK(state_jump.economy.factions.size() == state_step.economy.factions.size());
  for (size_t i = 0; i < state_jump.economy.factions.size(); ++i) {
    NWS_CHECK(state_jump.economy.factions[i].eddies == state_step.economy.factions[i].eddies);
    NWS_CHECK(state_jump.economy.factions[i].active_manpower ==
              state_step.economy.factions[i].active_manpower);
  }

  // Run 14 full weeks (98 days -> crosses the 90-day 3-month regular Mayoral election!).
  bool saw_election = false;
  for (int32_t w = 2; w <= 14; ++w) {
    const auto r = engine.AdvanceTime(state_jump, t0 + w * kSecondsPerWeek);
    NWS_CHECK(r.hours_settled == 168 && r.days_settled == 7 && r.weeks_settled == 1);
    for (const auto& pe : r.politics_events) {
      if (pe.type == PoliticsEventType::MayoralElectionHeld) {
        saw_election = true;
      }
    }
  }

  NWS_CHECK(saw_election);
  NWS_CHECK(state_jump.politics.city_hall.elections_held == 1);
  NWS_CHECK(state_jump.territory.nodes.size() == 123U);
  NWS_CHECK(state_jump.economy.nodes.size() == 123U);

  // Verify zero negative cash, zero NaN, and 12-week capped rolling ledgers across all factions.
  for (const auto& ef : state_jump.economy.factions) {
    NWS_CHECK(ef.eddies >= 0);
    NWS_CHECK(std::isfinite(ef.influence) && std::isfinite(ef.intel) && std::isfinite(ef.research));
    NWS_CHECK(ef.weekly_ledger.size() == kWeeklyLedgerMaxEntries);
  }
  // Real Night City day-0 check: Mox (11), Animals (6), Voodoo Boys (5) have 0 logistics nodes -> chokepoint!
  NWS_CHECK(EconomyEngine::FindFactionConst(state_jump.economy, 11)->has_supply_chokepoint);
  NWS_CHECK(EconomyEngine::FindFactionConst(state_jump.economy, 6)->has_supply_chokepoint);
  NWS_CHECK(EconomyEngine::FindFactionConst(state_jump.economy, 5)->has_supply_chokepoint);
  NWS_CHECK(!EconomyEngine::FindFactionConst(state_jump.economy, 20)->has_supply_chokepoint);
}

} // namespace

int RunWorldSimTests(const std::string& world_db_path) {
  g_ws_failures = 0;
  TestEndToEndCrossPillarCausalLoop();
  TestReal123NodeNightCityHeadlessSimulation(world_db_path);
  return g_ws_failures;
}
