#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "store.hpp"
#include "world_sim.hpp"
#include "world_sim_codec.hpp"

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
  state.economy.player.faction_reputation = 10;

  const int32_t ar_weapons_before = EconomyEngine::FindFactionConst(state.economy, 20)->materiel_stock[0][4];
  const int64_t ar_sub_before = EconomyEngine::FindFactionConst(state.economy, 20)->current_weekly_subsidy;

  // 1. Arasaka launches coordinated assault on adjacent Maelstrom node 2.
  WorldSimStepResult launch_evts;
  const auto assault = engine.LaunchNodeAssault(state, 20, 101, 2, 24, t0, launch_evts, true);
  NWS_CHECK(assault.ok);
  NWS_CHECK(TerritoryEngine::FindNodeConst(state.territory, 2)->contested_by_faction_id == 20);

  WorldSimState loaded;
  NWS_CHECK(neon::store::DecodeWorldSimSnapshot(neon::store::EncodeWorldSimSnapshot(state), loaded));
  state = std::move(loaded);

  // 2. Step 12 hours -> battle resolves -> Territory captures node 2 -> PersonLedger kills Dum Dum
  //    -> Economy charges replacement cost + disrupts node 2 + consumes Arasaka materiel!
  const auto battle_step = engine.AdvanceTime(state, t0 + 12 * kSecondsPerHour);
  NWS_CHECK(battle_step.hours_settled == 12);
  NWS_CHECK(state.economy.player.rank == PlayerRank::Lieutenant &&
            state.economy.player.faction_reputation == 25);
  const auto now = std::chrono::steady_clock::time_point{};
  const auto capture = state.hud_notices.Poll(now);
  const auto promotion = state.hud_notices.Poll(now);
  NWS_CHECK(capture && capture->text == "TERRITORY CAPTURED" && capture->node_id == 2);
  NWS_CHECK(promotion && promotion->text.starts_with("PROMOTED TO Lieutenant — Arasaka"));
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
  // Lieutenant at 100% performance: 6000 + 4500 = 10500/week.
  NWS_CHECK(state.economy.player.pending_wallet_payout == 21000);
}

neon::sim::WorldSimEngine MakeRaidEngine() {
  using namespace neon::sim;
  WorldSimDefs defs;
  defs.territory.sub_districts = {{1, "watson_core", 1, 4}};
  defs.territory.nodes = {
      {1, "mael_outpost", NodeSize::Small, NodeType::Military, false, false, false, false,
       1, 1, 0, 0, 0, 1, 1, false},
      {2, "arasaka_outpost", NodeSize::Small, NodeType::Military, false, false, false, false,
       1, 1, 100, 0, 0, 20, 20, false},
  };
  defs.territory.links = {{1, 2, 100.0, false}};
  defs.economy.nodes = {
      {1, NodeSize::Small, NodeType::Military, false, false, false, 1, {}, {2}},
      {2, NodeSize::Small, NodeType::Military, false, false, false, 1, {}, {1}},
  };
  return WorldSimEngine(defs);
}

neon::sim::WorldSimState MakeRaidState(const neon::sim::WorldSimEngine& engine) {
  using namespace neon::sim;
  FactionPolitics attacker;
  attacker.faction_id = 1;
  attacker.display_name = "Maelstrom";
  attacker.leading_bloc_id = 101;
  FactionPolitics defender;
  defender.faction_id = 20;
  defender.display_name = "Arasaka";
  defender.leading_bloc_id = 201;
  BlocRuntime attackers;
  attackers.bloc_id = 101;
  attackers.faction_id = 1;
  attackers.satisfaction = 80.0;
  BlocRuntime defenders;
  defenders.bloc_id = 201;
  defenders.faction_id = 20;
  defenders.satisfaction = 80.0;
  return engine.CreateInitialState(
      99, 0, {attacker, defender}, {attackers, defenders}, {}, {{20, {1, 1, 1, 1, 3}}});
}

void TestHudQueuePriorityAndThrottle() {
  using namespace neon::sim;
  using namespace std::chrono_literals;
  HudNoticeQueue queue;
  const auto now = std::chrono::steady_clock::time_point{};
  queue.Push({"City headline", HudPriority::Ambient});
  queue.Push({"Breaking update", HudPriority::Breaking});
  queue.Push({"Minor update", HudPriority::Ambient});
  queue.Push({"Attack", HudPriority::High, true, 1});
  queue.Push({"Attack", HudPriority::High, true, 1});
  const auto attack = queue.Poll(now);
  NWS_CHECK(attack && attack->text == "Attack");
  const auto breaking_update = queue.Poll(now);
  NWS_CHECK(breaking_update && breaking_update->text == "Breaking update");
  queue.Push({"New city headline", HudPriority::Ambient});
  queue.Push({"Promotion", HudPriority::High});
  const auto promotion = queue.Poll(now + 1s);
  NWS_CHECK(promotion && promotion->text == "Promotion");
  NWS_CHECK(!queue.Poll(now + 89s));
  const auto new_city_headline = queue.Poll(now + 90s);
  NWS_CHECK(new_city_headline && new_city_headline->text == "New city headline");

  queue.Push({"City headline", HudPriority::Breaking});
  for (int32_t i = 0; i < 9; ++i) {
    queue.Push({"Attack", HudPriority::High, true, i});
  }
  for (int32_t i = 1; i < 9; ++i) {
    const auto notice = queue.Poll(now + 180s);
    NWS_CHECK(notice && notice->warning && notice->node_id == i);
  }
  NWS_CHECK(!queue.Poll(now + 180s));
}

void TestWarAndPeaceHudNotices() {
  using namespace neon::sim;
  using namespace std::chrono_literals;
  const auto engine = MakeRaidEngine();
  auto state = MakeRaidState(engine);
  engine.Economy().SetPlayerEmployment(state.economy, 20, PlayerRank::Grunt);
  const auto war = engine.Politics().DeclareWar(
      state.politics, 1, 20, {}, false, engine.BuildPoliticsContext(state), 1);
  NWS_CHECK(war.ok);
  auto city_view = state;
  engine.Economy().SetPlayerEmployment(city_view.economy, 0, PlayerRank::None);
  // Direct Hub diplomacy uses this same event path.
  for (const auto& event : war.events) {
    WorldSimEngine::QueuePoliticsNotice(state, event);
    WorldSimEngine::QueuePoliticsNotice(city_view, event);
  }
  const auto now = std::chrono::steady_clock::time_point{};
  const auto declaration = state.hud_notices.Poll(now);
  NWS_CHECK(declaration && declaration->warning && declaration->priority == HudPriority::High);
  NWS_CHECK(declaration->text == "Maelstrom declares war on Arasaka");
  const auto city_declaration = city_view.hud_notices.Poll(now);
  NWS_CHECK(city_declaration && !city_declaration->warning &&
            city_declaration->priority == HudPriority::Breaking &&
            city_declaration->text.starts_with("N54 BREAKING: "));

  WorldSimStepResult events;
  NWS_CHECK(engine.SettleWarPeace(state, war.id, 20, 2, events).war_id == war.id);
  const auto peace = state.hud_notices.Poll(now + 1s);
  NWS_CHECK(peace && !peace->warning && peace->priority == HudPriority::High);
  NWS_CHECK(peace->text == "Arasaka and Maelstrom sign peace");
}

void TestContractAndCovertReputation() {
  using namespace neon::sim;
  const auto engine = MakeRaidEngine();
  auto state = MakeRaidState(engine);
  engine.Economy().SetPlayerEmployment(state.economy, 1, PlayerRank::Grunt);
  auto& player = state.economy.player;
  const auto starting_salary = engine.Economy().ComputeWeeklyPlayerSalary(player);
  WorldSimStepResult events;
  // Ids come from the board's allocator: the Day-0 board already holds seeded offers.
  std::vector<int32_t> ids;
  const auto complete = [&](int32_t sponsor, bool success) {
    const int32_t id = state.ai.next_contract_id++;
    ids.push_back(id);
    DynamicContract contract;
    contract.contract_id = id;
    contract.sponsor_faction_id = sponsor;
    contract.status = ContractStatus::Offered;
    contract.channel = ContractChannel::FactionOrder;
    contract.kind = ContractKind::LoyaltyStabilize;
    contract.performance_bonus = 18.0;
    contract.reward_eddies = 1000;
    state.ai.contracts.push_back(contract);
    return engine.AcceptContract(state, id, id, events).ok &&
           engine.CompleteContract(state, id, success, false, id, events).ok;
  };

  NWS_CHECK(complete(20, true) && complete(1, false));
  NWS_CHECK(player.faction_reputation == 0 && player.weekly_performance_score == 50.0);
  NWS_CHECK(complete(1, true));
  NWS_CHECK(player.rank == PlayerRank::Grunt && player.faction_reputation == 10);
  NWS_CHECK(!engine.CompleteContract(state, ids.back(), true, false, 3, events).ok);
  NWS_CHECK(player.faction_reputation == 10);

  // In-world assassination provides the second reputation award and a real N54 headline.
  CovertOpRequest req;
  req.kind = CovertOpKind::AssassinateLeader;
  req.sponsor_faction_id = 1;
  req.target_faction_id = 20;
  req.in_world_player_contract = true;
  engine.Espionage().AdjustNetworkPenetration(state.espionage, 1, 20, 100.0);
  auto* sponsor = EconomyEngine::FindFaction(state.economy, 1);
  sponsor->eddies = 100000;
  sponsor->intel = 999.0;
  const auto op = engine.LaunchCovertOp(state, req, 4, events);
  NWS_CHECK(op.ok && engine.ResolveInWorldCovertOp(state, op.op_id, true, false, 5, events));
  NWS_CHECK(player.rank == PlayerRank::Lieutenant && player.faction_reputation == 20);
  const auto lieutenant_salary = engine.Economy().ComputeWeeklyPlayerSalary(player);
  NWS_CHECK(lieutenant_salary > starting_salary);

  const auto now = std::chrono::steady_clock::time_point{};
  const auto promotion = state.hud_notices.Poll(now);
  NWS_CHECK(promotion && promotion->text.starts_with("PROMOTED TO Lieutenant — Maelstrom"));
  bool saw_headline = false;
  while (const auto notice = state.hud_notices.Poll(now)) {
    saw_headline |= notice->text.starts_with("N54 BREAKING: ") &&
                    notice->text.find("Arasaka") != std::string::npos;
  }
  NWS_CHECK(saw_headline);

  NWS_CHECK(complete(1, true) && complete(1, true));
  NWS_CHECK(player.rank == PlayerRank::Lieutenant && player.faction_reputation == 40);
  NWS_CHECK(complete(1, true));
  NWS_CHECK(player.rank == PlayerRank::SubLeader && player.faction_reputation == 50);
  NWS_CHECK(engine.Economy().ComputeWeeklyPlayerSalary(player) > lieutenant_salary);
  NWS_CHECK(std::count_if(events.economy_events.begin(), events.economy_events.end(),
      [](const EconomyEvent& e) { return e.type == EconomyEventType::PlayerPromoted && e.amount > 0; }) == 2);

  WorldSimState loaded;
  NWS_CHECK(neon::store::DecodeWorldSimSnapshot(neon::store::EncodeWorldSimSnapshot(state), loaded));
  NWS_CHECK(loaded.economy.player.rank == PlayerRank::SubLeader &&
            loaded.economy.player.faction_reputation == 50);
  engine.Economy().SetPlayerEmployment(loaded.economy, 20, PlayerRank::Grunt);
  NWS_CHECK(loaded.economy.player.faction_reputation == 0);
}

void TestStandingGarrisonCasualtiesAndPayroll() {
  using namespace neon::sim;
  const auto engine = MakeRaidEngine();
  auto state = MakeRaidState(engine);
  const auto& node = *TerritoryEngine::FindNodeConst(state.territory, 2);
  const auto& econ_node = *EconomyEngine::FindNodeConst(state.economy, 2);
  const auto& faction = *EconomyEngine::FindFactionConst(state.economy, 20);
  const auto& bloc = *PoliticsEngine::FindBlocConst(state.politics, 201);
  const auto& manpower = *MilitaryEngine::FindBlocConst(state.military, 201);
  const int32_t payroll_before = faction.active_manpower;
  const int32_t reserve_before = manpower.reserve_manpower;
  const double satisfaction_before = bloc.satisfaction;
  const auto robotics = static_cast<size_t>(TechCategory::Robotics);
  const auto weapons = static_cast<size_t>(TechCategory::Weapons);
  const int32_t robots_before = faction.materiel_stock[robotics][2];
  const int32_t weapons_before = faction.materiel_stock[weapons][0];
  const int32_t slots = FixedGarrisonHeadcountForSize(NodeSize::Small);
  const double slot_strength = 1.0 / slots;

  WorldSimStepResult events;
  const auto robot = engine.RecordGarrisonCasualty(
      state, {2, 20, 0, GarrisonCasualtyRank::Regular, true, CasualtyKillerSide::Player, 1}, events);
  NWS_CHECK(robot.ok && robot.battle_id == 0 && !robot.battle_resolved);
  NWS_CHECK(node.strength == 1.0 - slot_strength && robot.node_strength_after == node.strength);
  NWS_CHECK(econ_node.garrison_strength == node.strength);
  NWS_CHECK(faction.materiel_stock[robotics][2] == robots_before - 1);
  NWS_CHECK(faction.materiel_stock[weapons][0] == weapons_before);
  NWS_CHECK(faction.active_manpower == payroll_before && manpower.reserve_manpower == reserve_before);
  NWS_CHECK(bloc.satisfaction == satisfaction_before && state.weekly_city_casualties == 0);
  NWS_CHECK(events.military_events.size() == 1 && events.military_events[0].amount == 0);

  WorldSimState restored;
  NWS_CHECK(neon::store::DecodeWorldSimSnapshot(
      neon::store::EncodeWorldSimSnapshot(state), restored));
  NWS_CHECK(engine.Military().ComputeFactionActiveHumanManpower(
      restored.military, 20, engine.BuildMilitaryContext(restored)) == payroll_before);

  const auto human = engine.RecordGarrisonCasualty(
      state, {2, 20, 1, GarrisonCasualtyRank::Regular, false, CasualtyKillerSide::Environment, 2},
      events);
  NWS_CHECK(human.ok && node.strength == 1.0 - 2.0 * slot_strength);
  NWS_CHECK(econ_node.garrison_strength == node.strength);
  NWS_CHECK(faction.active_manpower == payroll_before - 1 && bloc.satisfaction < satisfaction_before);
  NWS_CHECK(state.weekly_city_casualties == 1 && faction.materiel_stock[weapons][0] == weapons_before - 1);

  NWS_CHECK(engine.Territory().ApplyGarrisonDamage(state.territory, 2, -slot_strength / 2.0));
  for (int32_t slot = 2; slot < slots; ++slot) {
    NWS_CHECK(engine.RecordGarrisonCasualty(
        state, {2, 20, slot, GarrisonCasualtyRank::Regular, false, CasualtyKillerSide::Player, 3},
        events).ok);
  }
  NWS_CHECK(node.strength == 0.0 && econ_node.garrison_strength == 0.0);
  NWS_CHECK(node.controller_faction_id == 20 && node.title_faction_id == 20);
  NWS_CHECK(events.territory_events.empty());
  NWS_CHECK(!engine.RecordGarrisonCasualty(
      state, {2, 1, 0, GarrisonCasualtyRank::Regular, false, CasualtyKillerSide::Player, 4},
      events).ok);
}

void TestLiveRaidResolvesThroughTerritory() {
  using namespace neon::sim;
  const auto engine = MakeRaidEngine();
  auto state = MakeRaidState(engine);
  engine.Economy().SetPlayerEmployment(state.economy, 20, PlayerRank::Grunt);
  const auto now = std::chrono::steady_clock::time_point{};
  WorldSimStepResult launch_events;
  const auto raid = engine.LaunchNodeAssault(state, 1, 101, 2, 4, 0, launch_events);
  NWS_CHECK(raid.ok && engine.Military().SetBattleInWorldOverride(state.military, raid.battle_id, true));
  const auto attack_notice = state.hud_notices.Poll(now);
  NWS_CHECK(attack_notice && attack_notice->warning && attack_notice->node_id == 2 &&
            attack_notice->text == "UNDER ATTACK BY Maelstrom");
  const auto& battle = *MilitaryEngine::FindBattleConst(state.military, raid.battle_id);
  const auto& node = *TerritoryEngine::FindNodeConst(state.territory, 2);
  const auto& econ_node = *EconomyEngine::FindNodeConst(state.economy, 2);
  const int32_t defenders = battle.defender_troops;
  const double slot_strength = 1.0 / FixedGarrisonHeadcountForSize(NodeSize::Small);

  WorldSimStepResult events;
  NWS_CHECK(!engine.RecordGarrisonCasualty(
      state, {2, 3, 0, GarrisonCasualtyRank::Regular, false, CasualtyKillerSide::Unknown, 1},
      events).ok);
  NWS_CHECK(events.military_events.empty());
  const auto attacker = engine.RecordGarrisonCasualty(
      state, {2, 1, 0, GarrisonCasualtyRank::Regular, false, CasualtyKillerSide::Defender, 2}, events);
  NWS_CHECK(attacker.ok && attacker.battle_id == raid.battle_id && !attacker.battle_resolved);
  NWS_CHECK(attacker.remaining_attackers == 3 && attacker.remaining_defenders == defenders);
  NWS_CHECK(node.strength == 1.0 && battle.attacker_human_losses == 1);

  const auto robot = engine.RecordGarrisonCasualty(
      state, {2, 20, 0, GarrisonCasualtyRank::Regular, true, CasualtyKillerSide::Attacker, 3}, events);
  NWS_CHECK(robot.ok && robot.remaining_defenders == defenders - 1);
  NWS_CHECK(battle.defender_robotics_losses == 1 && battle.defender_human_losses == 0);
  NWS_CHECK(node.strength == 1.0 - slot_strength && econ_node.garrison_strength == node.strength);

  auto defense_state = state;
  WorldSimStepResult defense_events;
  GarrisonCasualtyResult defense;
  for (int32_t slot = 1; slot < 4; ++slot) {
    defense = engine.RecordGarrisonCasualty(
        defense_state,
        {2, 1, slot, GarrisonCasualtyRank::Regular, false, CasualtyKillerSide::Defender, 4},
        defense_events);
    NWS_CHECK(defense.ok);
  }
  NWS_CHECK(defense.battle_resolved && defense.winner_faction_id == 20);
  NWS_CHECK(defense.remaining_attackers == 0 && defense.remaining_defenders == defenders - 1);
  const auto& defended_node = *TerritoryEngine::FindNodeConst(defense_state.territory, 2);
  NWS_CHECK(defended_node.controller_faction_id == 20 && defended_node.contested_by_faction_id == 0);
  NWS_CHECK(defense.node_strength_after == 1.0 - slot_strength);

  NWS_CHECK(defense_state.economy.player.faction_reputation == 15);

  auto attacker_view = state;
  engine.Economy().SetPlayerEmployment(attacker_view.economy, 1, PlayerRank::Grunt);
  WorldSimStepResult attacker_events;
  for (int32_t slot = 1; slot < defenders; ++slot) {
    NWS_CHECK(engine.RecordGarrisonCasualty(
        attacker_view, {2, 20, slot, GarrisonCasualtyRank::Regular, false, CasualtyKillerSide::Player, 4},
        attacker_events).ok);
  }
  const auto capture_notice = attacker_view.hud_notices.Poll(now);
  NWS_CHECK(capture_notice && !capture_notice->warning && capture_notice->text == "TERRITORY CAPTURED" &&
            capture_notice->node_id == 2);
  NWS_CHECK(attacker_view.economy.player.faction_reputation == 15);

  GarrisonCasualtyReport defender{2, 20, 1, GarrisonCasualtyRank::Boss, false, CasualtyKillerSide::Player, 4};
  const auto boss = engine.RecordGarrisonCasualty(state, defender, events);
  NWS_CHECK(boss.ok && !boss.battle_resolved && boss.remaining_defenders == defenders - 2);
  NWS_CHECK(node.controller_faction_id == 20);
  defender.rank = GarrisonCasualtyRank::Regular;
  for (int32_t slot = 2; slot < defenders - 1; ++slot) {
    defender.slot_index = slot;
    NWS_CHECK(engine.RecordGarrisonCasualty(state, defender, events).ok);
  }
  defender.slot_index = defenders - 1;
  const auto capture = engine.RecordGarrisonCasualty(state, defender, events);
  NWS_CHECK(capture.ok && capture.battle_resolved && capture.winner_faction_id == 1);
  const auto loss_notice = state.hud_notices.Poll(now);
  NWS_CHECK(loss_notice && loss_notice->warning && loss_notice->text == "TERRITORY LOST TO Maelstrom" &&
            loss_notice->node_id == 2);
  NWS_CHECK(state.economy.player.faction_reputation == 0);
  NWS_CHECK(capture.remaining_attackers == 3 && capture.remaining_defenders == 0);
  NWS_CHECK(battle.status == BattleStatus::AttackerWon && !battle.in_world_override);
  NWS_CHECK(events.military_events.size() == static_cast<size_t>(defenders + 2));
  NWS_CHECK(events.military_events.back().type == MilitaryEventType::BattleResolved);
  NWS_CHECK(node.controller_faction_id == 1 && node.title_faction_id == 20);
  NWS_CHECK(node.contested_by_faction_id == 0 && econ_node.controller_faction_id == 1);
  NWS_CHECK(capture.node_strength_after == 0.35 && node.strength == capture.node_strength_after);
  NWS_CHECK(econ_node.garrison_strength == node.strength);
  NWS_CHECK(!engine.AbortBattle(state, raid.battle_id, 5, events));
}

void TestAbortRaidAndRestore() {
  using namespace neon::sim;
  const auto engine = MakeRaidEngine();
  auto state = MakeRaidState(engine);
  const auto& node = *TerritoryEngine::FindNodeConst(state.territory, 2);
  const auto& manpower = *MilitaryEngine::FindBlocConst(state.military, 101);
  const int32_t reserve_before = manpower.reserve_manpower;
  WorldSimStepResult launch_events;
  const auto raid = engine.LaunchNodeAssault(state, 1, 101, 2, 4, 0, launch_events);
  NWS_CHECK(raid.ok && engine.Military().SetBattleInWorldOverride(state.military, raid.battle_id, true));
  NWS_CHECK(node.contested_by_faction_id == 1 && manpower.reserve_manpower == reserve_before - 4);

  WorldSimStepResult events;
  NWS_CHECK(!engine.AbortBattle(state, raid.battle_id + 1, 1, events));
  NWS_CHECK(node.contested_by_faction_id == 1);
  NWS_CHECK(engine.AbortBattle(state, raid.battle_id, 1, events));
  NWS_CHECK(manpower.reserve_manpower == reserve_before);
  NWS_CHECK(node.controller_faction_id == 20 && node.title_faction_id == 20);
  NWS_CHECK(node.strength == 1.0 && node.contested_by_faction_id == 0);
  NWS_CHECK(events.military_events.empty() && events.territory_events.empty());

  WorldSimState restored;
  NWS_CHECK(neon::store::DecodeWorldSimSnapshot(neon::store::EncodeWorldSimSnapshot(state), restored));
  const auto& battle = *MilitaryEngine::FindBattleConst(restored.military, raid.battle_id);
  NWS_CHECK(battle.status == BattleStatus::Aborted && !battle.in_world_override);
  NWS_CHECK(!engine.AbortBattle(restored, raid.battle_id, 2, events));
  NWS_CHECK(MilitaryEngine::FindBlocConst(restored.military, 101)->reserve_manpower == reserve_before);
  NWS_CHECK(TerritoryEngine::FindNodeConst(restored.territory, 2)->contested_by_faction_id == 0);
}

void TestJoinAndLeaveFaction() {
  using namespace neon::sim;
  const auto engine = MakeRaidEngine();
  auto state = MakeRaidState(engine);
  const int32_t t0 = kDailySettlementOffsetSeconds;
  auto* faction = PoliticsEngine::FindFaction(state.politics, 1);
  NWS_CHECK(faction != nullptr);
  faction->leader_person_id = 1010;
  state.economy.player.pending_wallet_payout = 42;
  const auto before = neon::store::EncodeWorldSimSnapshot(state);
  NWS_CHECK(!engine.JoinFaction(state, 999, t0).Ok());
  NWS_CHECK(!engine.JoinFaction(state, kScavFactionId, t0).Ok());
  NWS_CHECK(!engine.LeaveFaction(state, t0).Ok());
  // Friendly standing (>= 25) is required to enlist.
  const auto blocked = engine.JoinFaction(state, 1, t0);
  NWS_CHECK(!blocked.Ok() && blocked.error.find("Friendly") != std::string::npos);
  NWS_CHECK(neon::store::EncodeWorldSimSnapshot(state) == before);

  // A faction that lost its last node cannot take on new members even with Friendly standing.
  auto defeated = state;
  defeated.economy.player.faction_standing[20] = kMinEnlistStanding;
  std::vector<TerritoryEvent> capture;
  NWS_CHECK(engine.Territory().ResolveCapture(
      defeated.territory, 2, 1, true, CaptureReason::Assault, t0, capture));
  NWS_CHECK(!engine.JoinFaction(defeated, 20, t0).Ok());

  state.economy.player.faction_standing[1] = kMinEnlistStanding;
  state.economy.player.faction_standing[20] = kMinEnlistStanding;
  const auto joined = engine.JoinFaction(state, 1, t0 + kSecondsPerWeek);
  NWS_CHECK(joined.Ok() && joined.event.type == SimEventType::FactionJoined && joined.event.a == 1);
  NWS_CHECK(state.economy.player.faction_id == 1 && state.economy.player.rank == PlayerRank::Grunt);
  NWS_CHECK(state.economy.player.joined_game_seconds == joined.event.game_seconds);
  NWS_CHECK(!engine.JoinFaction(state, 20, t0 + kSecondsPerWeek).Ok());

  state.autonomous_ai_enabled = false;
  engine.AdvanceTime(state, t0 + kSecondsPerWeek);
  NWS_CHECK(state.economy.player.pending_wallet_payout == 42);
  EconomyEngine::FindFaction(state.economy, 1)->eddies = 100000;
  engine.AdvanceTime(state, t0 + 2 * kSecondsPerWeek);
  NWS_CHECK(state.economy.player.last_salary_paid > 0);
  const auto payout = state.economy.player.pending_wallet_payout;
  NWS_CHECK(payout > 42);

  const auto resigned = engine.LeaveFaction(state, t0 + 2 * kSecondsPerWeek);
  NWS_CHECK(resigned.Ok() && resigned.event.type == SimEventType::FactionLeft && resigned.event.a == 1);
  NWS_CHECK(state.economy.player.faction_id == 0 && state.economy.player.rank == PlayerRank::None);
  NWS_CHECK(state.economy.player.joined_game_seconds == -1 && state.economy.player.last_salary_paid == 0);
  NWS_CHECK(state.economy.player.pending_wallet_payout == payout);
  NWS_CHECK(PoliticsEngine::FindFactionConst(state.politics, 1)->leader_person_id == 1010);
  NWS_CHECK(engine.JoinFaction(state, 20, t0 + 2 * kSecondsPerWeek).Ok());
}

void TestFoundPlayerOrganizations(const std::string& world_db_path) {
  using namespace neon::sim;
  neon::store::WorldDb world;
  std::string error;
  NWS_CHECK(world.Open(world_db_path, true, error));
  auto defs = world.BuildWorldSimDefs();
  // A high reserved DB ID must remain unused even when it has no simulation row.
  defs.highest_world_faction_id = 2000;
  const WorldSimEngine engine(defs);
  const int32_t t0 = kDailySettlementOffsetSeconds;
  auto state = world.BuildInitialWorldSimState(engine, 2077ULL, t0);
  const auto original = neon::store::EncodeWorldSimSnapshot(state);
  const auto fees = WorldSimEngine::PlayerOrgFoundingFee;
  NWS_CHECK(fees(true) > fees(false) && fees(false) > 0);
  for (bool corp : {false, true}) {
    NWS_CHECK(!engine.FoundPlayerOrg(state, "Unfunded", corp, 0, "", t0, fees(corp) - 1).Ok());
  }
  NWS_CHECK(!engine.FoundPlayerOrg(state, "  ", false, 0, "", t0, fees(false)).Ok());
  NWS_CHECK(!engine.FoundPlayerOrg(state, "Locked Tech", false, 0, "bad_track", t0, fees(false)).Ok());
  const int32_t held_node = state.territory.nodes.front().node_id;
  NWS_CHECK(!engine.FoundPlayerOrg(state, "Occupied", true, held_node, "", t0, fees(true)).Ok());
  NWS_CHECK(neon::store::EncodeWorldSimSnapshot(state) == original);

  // Founding an org stays ungated by personal standing (0 standing with all factions).
  NWS_CHECK(state.economy.player.faction_standing.empty());
  const auto gang = engine.FoundPlayerOrg(state, "  Neon Vipers  ", false, 0, "", t0, fees(false));
  NWS_CHECK(gang.Ok() && gang.event.type == SimEventType::OrgFounded && gang.event.amount == fees(false));
  const int32_t gang_id = gang.event.a;
  NWS_CHECK(gang_id > 2000 && world.FindFaction(gang_id) == nullptr);
  NWS_CHECK(state.economy.player.faction_id == gang_id && state.economy.player.rank == PlayerRank::Leader);
  const auto* politics = PoliticsEngine::FindFactionConst(state.politics, gang_id);
  NWS_CHECK(politics != nullptr && politics->player_founded && politics->display_name == "Neon Vipers");
  NWS_CHECK(politics->archetype == FactionArchetype::Syndicate);
  NWS_CHECK(MilitaryEngine::FindBlocConst(state.military, politics->leading_bloc_id)->reserve_manpower > 0);
  NWS_CHECK(EconomyEngine::FindFactionConst(state.economy, gang_id)->eddies == fees(false));
  NWS_CHECK(!EconomyEngine::FindFactionConst(state.economy, gang_id)->special_track_code.empty());
  NWS_CHECK(MarketEngine::FindTickerByFactionConst(state.market, gang_id) == nullptr);
  NWS_CHECK(engine.Territory().CountFactionNodes(state.territory, gang_id) == 0);

  NWS_CHECK(!engine.FoundPlayerOrg(state, "Duplicate", true, 0, "", t0, fees(true)).Ok());
  NWS_CHECK(!engine.JoinFaction(state, 20, t0).Ok());
  NWS_CHECK(engine.LeaveFaction(state, t0 + 1).Ok());
  for (const auto& faction : engine.BuildFactionAiSnapshot(state).factions) {
    NWS_CHECK(!faction.is_player_controlled);
  }

  const auto corp = engine.FoundPlayerOrg(
      state, "Neon Dynamics", true, 0, "player_autonomous_grid", t0 + 1, fees(true));
  NWS_CHECK(corp.Ok() && corp.event.a > gang_id);
  const int32_t corp_id = corp.event.a;
  const auto* corp_politics = PoliticsEngine::FindFactionConst(state.politics, corp_id);
  NWS_CHECK(corp_politics != nullptr && corp_politics->archetype == FactionArchetype::Corporation);
  NWS_CHECK(corp_politics->party_favor[0] > corp_politics->party_favor[2]);
  NWS_CHECK(EconomyEngine::FindFactionConst(state.economy, corp_id)->special_track_code == "player_autonomous_grid");
  NWS_CHECK(std::any_of(state.politics.relations.begin(), state.politics.relations.end(), [&](const auto& pair) {
    return pair.faction_a == gang_id && pair.faction_b == corp_id && pair.level == RelationLevel::Neutral;
  }));
  NWS_CHECK(engine.Politics().GetRelation(state.politics, kScavFactionId, corp_id) == RelationLevel::Hostile);

  const auto tick = engine.AdvanceTime(state, t0 + kSecondsPerWeek);
  NWS_CHECK(tick.hours_settled == 168 && tick.weeks_settled == 1);
  for (const auto id : {gang_id, corp_id}) {
    const auto* economy = EconomyEngine::FindFactionConst(state.economy, id);
    NWS_CHECK(economy != nullptr && economy->eddies >= 0 && economy->weekly_ledger.size() == 1U);
    NWS_CHECK(std::isfinite(economy->influence) && std::isfinite(economy->intel) && std::isfinite(economy->research));
  }
  const auto* ticker = MarketEngine::FindTickerByFactionConst(state.market, corp_id);
  NWS_CHECK(ticker != nullptr && ticker->kind == TickerKind::PlayerCorp && std::isfinite(ticker->price));
  NWS_CHECK(ticker->display_name == "Neon Dynamics" && !ticker->close_history.empty());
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
  // Real Night City day-0 check: Mox (11), Animals (6), Voodoo Boys (5) have 0 logistics nodes ->
  // chokepoint. Checked after the first settlement: by week 14 live campaigns may have moved borders.
  auto state_day1 = engine.CreateInitialState(2077, t0, factions, blocs, {}, start_tech, gnodes);
  (void)engine.AdvanceTime(state_day1, t0 + kSecondsPerDay);
  NWS_CHECK(EconomyEngine::FindFactionConst(state_day1.economy, 11)->has_supply_chokepoint);
  NWS_CHECK(EconomyEngine::FindFactionConst(state_day1.economy, 6)->has_supply_chokepoint);
  NWS_CHECK(EconomyEngine::FindFactionConst(state_day1.economy, 5)->has_supply_chokepoint);
  NWS_CHECK(!EconomyEngine::FindFactionConst(state_day1.economy, 20)->has_supply_chokepoint);
}

} // namespace

void TestCityHallPoliticsOnRealWorld(const std::string& world_db_path) {
  using namespace neon::sim;
  neon::store::WorldDb world;
  std::string error;
  NWS_CHECK(world.Open(world_db_path, true, error));
  const auto defs = world.BuildWorldSimDefs();
  NWS_CHECK(defs.politics.city_policies.size() == 10U);
  NWS_CHECK(defs.politics.policy_options.size() >= 6U);
  const WorldSimEngine engine(defs);
  const int32_t t0 = kDailySettlementOffsetSeconds;
  auto state = world.BuildInitialWorldSimState(engine, 4242ULL, t0);
  const auto& ch = state.politics.city_hall;

  // Day 0: City Hall links to real Politician records in the world-sim PersonLedger.
  const auto* rhyne = state.people.Find(ch.mayor_person_id);
  NWS_CHECK(rhyne != nullptr && rhyne->display_name == "Lucius Rhyne");
  NWS_CHECK(rhyne->role == PersonRole::Politician && rhyne->record_id == "Character.sq012_lucius_rhyne");
  NWS_CHECK((rhyne->politician_venues == std::vector<int32_t>{26, 46, 76, 44}));
  const auto* holt = state.people.Find(ch.deputy_mayor_person_id);
  NWS_CHECK(holt != nullptr && holt->display_name == "Weldon Holt");
  const auto* peralez = state.people.Find(ch.party_candidate_person_ids[1]);
  NWS_CHECK(peralez != nullptr && peralez->display_name == "Jefferson Peralez");
  const auto* vargas = state.people.Find(ch.party_candidate_person_ids[2]);
  NWS_CHECK(vargas != nullptr && vargas->display_name == ch.party_candidates[2]);
  NWS_CHECK(ch.party_candidate_person_ids[0] == ch.mayor_person_id);
  NWS_CHECK(engine.Politics().IsCityPolicyActive(state.politics, "corporate_tax_holiday"));

  // Moderates campaign for Federalist reform; hegemon corps for Pro-Corp; street gangs for Pro-Gang.
  const auto snap = engine.BuildFactionAiSnapshot(state);
  auto preferred = [&](int32_t fid) {
    for (const auto& f : snap.factions) {
      if (f.faction_id == fid) return static_cast<int32_t>(f.preferred_party);
    }
    return -1;
  };
  NWS_CHECK(preferred(11) == static_cast<int32_t>(CityParty::Federalist));
  NWS_CHECK(preferred(20) == static_cast<int32_t>(CityParty::ProCorp));
  NWS_CHECK(preferred(1) == static_cast<int32_t>(CityParty::ProGang));

  // Lobbying a City Policy charges the treasury and makes news.
  auto* arasaka = EconomyEngine::FindFaction(state.economy, 20);
  NWS_CHECK(arasaka != nullptr);
  arasaka->eddies = 100000;
  PoliticsEngine::FindFaction(state.politics, 20)->political_influence = 200.0;
  const auto* maxtac = engine.Politics().FindCityPolicyDef("maxtac_pacification_decree");
  NWS_CHECK(maxtac != nullptr);
  const size_t news_before = state.market.news_feed.size();
  WorldSimStepResult out;
  NWS_CHECK(engine.EnactCityPolicyByLobby(state, 20, "maxtac_pacification_decree", t0, out).ok);
  NWS_CHECK(arasaka->eddies == 100000 - maxtac->lobby_eddies_cost);
  NWS_CHECK(state.market.news_feed.size() > news_before);
  NWS_CHECK(state.market.news_feed.back().headline.find("MaxTac") != std::string::npos);

  // Treasury-backed donations go through the same lever as the Hub's FUND button.
  NWS_CHECK(engine.DonateToCampaign(state, 20, CityParty::ProCorp, 5000, 0.0, t0, out).ok);
  NWS_CHECK(arasaka->eddies == 95000 - maxtac->lobby_eddies_cost);
  NWS_CHECK(state.politics.city_hall.campaign_backing[0] > 0.0);

  // In campaign season the AI endorses and funds candidates, so backer chips move the poll.
  state.politics.city_hall.days_until_next_election = 12;
  (void)engine.AdvanceTime(state, t0 + kSecondsPerDay);
  NWS_CHECK(!state.politics.city_hall.election_endorsers.empty());
  bool ai_backer = false;
  for (const auto& [fid, amount] : state.politics.city_hall.backer_contributions) {
    ai_backer = ai_backer || (fid != 20 && amount > 0.0);
  }
  NWS_CHECK(ai_backer);
}

void TestEspionageToCombatModifiers() {
  using namespace neon::sim;

  // Medium node 10 (Maelstrom, two friendly neighbours) assaulted by Arasaka.
  auto make_ctx = [](double penetration, int32_t disruption, int32_t compromised, int32_t friends = 2,
                     NodeSize size = NodeSize::Medium) {
    MilitaryExternalContext ctx;
    MilitaryNodeSnapshot node;
    node.node_id = 10;
    node.controller_faction_id = 1;
    node.title_faction_id = 1;
    node.bloc_id = 201;
    node.size = size;
    node.influence = 2;
    node.adjacent_friendly_nodes = friends;
    node.disruption_hours = disruption;
    node.intel_compromised_hours = compromised;
    ctx.nodes = {node};
    ctx.faction_fielded_tech[20] = {1, 1, 1, 1, 1};
    ctx.faction_fielded_tech[1] = {1, 1, 1, 1, 1};
    ctx.SetSpyPenetration(20, 1, penetration);
    return ctx;
  };
  struct Run {
    OffscreenBattle launched;
    int32_t defender_losses_hour1 = 0;
    bool qrf_hour1 = false;
    bool qrf_hour2 = false;
  };
  auto run = [&](const MilitaryExternalContext& ctx, int32_t troops = 20) {
    MilitaryEngine engine;
    auto state = engine.CreateInitialState({{101, 20, 120, 0.0, false}, {201, 1, 80, 0.0, false}});
    const auto launch = engine.LaunchAssault(state, 20, 101, 10, troops, ctx, 0);
    Run r;
    if (!launch.ok) return r;
    r.launched = *MilitaryEngine::FindBattleConst(state, launch.battle_id);
    for (int32_t h = 1; h <= 2; ++h) {
      std::vector<MilitaryEvent> evts;
      engine.StepHour(state, h * 3600, ctx, evts);
      for (const auto& e : evts) {
        if (e.type == MilitaryEventType::QrfDispatched) (h == 1 ? r.qrf_hour1 : r.qrf_hour2) = true;
      }
      const auto* bat = MilitaryEngine::FindBattleConst(state, launch.battle_id);
      if (h == 1) r.defender_losses_hour1 = bat->defender_human_losses + bat->defender_robotics_losses;
    }
    return r;
  };

  const auto blind = run(make_ctx(0.0, 0, 0));
  const auto operational = run(make_ctx(30.0, 0, 0));
  const auto full = run(make_ctx(65.0, 0, 0));
  const auto sabotaged = run(make_ctx(0.0, 12, 0));
  const auto compromised = run(make_ctx(0.0, 0, 12));

  // Modifiers are fixed on the battle at launch.
  NWS_CHECK(blind.launched.battle_id > 0 && blind.launched.attacker_intel_bonus == 0.0 &&
            !blind.launched.defender_qrf_suppressed && blind.launched.defender_cover_penalty == 0.0);
  NWS_CHECK(std::abs(operational.launched.attacker_intel_bonus - 0.08) < 1e-9);
  NWS_CHECK(std::abs(full.launched.attacker_intel_bonus - 0.15) < 1e-9);
  NWS_CHECK(sabotaged.launched.defender_qrf_suppressed);
  NWS_CHECK(std::abs(compromised.launched.defender_cover_penalty + 0.10) < 1e-9);

  // QRF: hour 1 normally, one hour later under Full intel, never while the node is sabotaged.
  NWS_CHECK(blind.qrf_hour1);
  NWS_CHECK(!full.qrf_hour1 && full.qrf_hour2);
  NWS_CHECK(!sabotaged.qrf_hour1 && !sabotaged.qrf_hour2);

  // Intel and a dead informant both make the first exchange bloodier for the defenders (a large
  // garrison without reinforcements, so the defender count is the same in every run).
  const auto big = [&](double pen, int32_t compromised) {
    return run(make_ctx(pen, 0, compromised, 0, NodeSize::VeryLarge), 64).defender_losses_hour1;
  };
  const int32_t alone = big(0.0, 0);
  NWS_CHECK(alone > 0);
  NWS_CHECK(big(30.0, 0) >= alone);
  NWS_CHECK(big(65.0, 0) > alone);
  NWS_CHECK(big(0.0, 12) > alone);
}

void TestHybridStandingEnlistmentGateAndBlowback() {
  using namespace neon::sim;
  // Verify pure standing tier boundaries and clamping.
  NWS_CHECK(ClampPersonalStanding(-150) == -100 && ClampPersonalStanding(150) == 100);
  NWS_CHECK(std::string(PersonalStandingTierName(-100)) == "Hostile");
  NWS_CHECK(std::string(PersonalStandingTierName(-25)) == "Hostile");
  NWS_CHECK(std::string(PersonalStandingTierName(-24)) == "Cold");
  NWS_CHECK(std::string(PersonalStandingTierName(-1)) == "Cold");
  NWS_CHECK(std::string(PersonalStandingTierName(0)) == "Neutral");
  NWS_CHECK(std::string(PersonalStandingTierName(24)) == "Neutral");
  NWS_CHECK(std::string(PersonalStandingTierName(25)) == "Friendly");
  NWS_CHECK(std::string(PersonalStandingTierName(59)) == "Friendly");
  NWS_CHECK(std::string(PersonalStandingTierName(60)) == "Trusted");
  NWS_CHECK(std::string(PersonalStandingTierName(100)) == "Trusted");

  const auto engine = MakeRaidEngine();
  auto state = MakeRaidState(engine);
  const int32_t t0 = kDailySettlementOffsetSeconds;
  WorldSimStepResult events;

  // Enlistment blocked below Friendly (0/25 and 24/25).
  NWS_CHECK(!engine.JoinFaction(state, 1, t0).Ok());
  state.economy.player.faction_standing[1] = 24;
  NWS_CHECK(!engine.JoinFaction(state, 1, t0).Ok());
  state.economy.player.faction_standing[1] = 0;

  // Complete 3 freelance covert contracts for faction 1 targeting faction 20 (with bloc 101).
  auto push_and_finish = [&](ContractKind kind, int32_t sponsor_fid, int32_t sponsor_bid,
                             int32_t target_fid, int32_t target_nid, int32_t fixer_id,
                             bool discovered, uint8_t bounty_tier = 0) {
    DynamicContract c;
    c.contract_id = state.ai.next_contract_id++;
    c.channel = (state.economy.player.faction_id == sponsor_fid && sponsor_fid > 0)
                    ? ContractChannel::FactionOrder
                    : ContractChannel::FreelanceBoard;
    c.kind = kind;
    c.status = ContractStatus::Offered;
    c.sponsor_faction_id = sponsor_fid;
    c.sponsor_bloc_id = sponsor_bid;
    c.target_faction_id = target_fid;
    c.target_node_id = target_nid;
    c.fixer_id = fixer_id;
    c.bounty_tier = bounty_tier;
    c.reward_eddies = 5000;
    c.offered_at_seconds = t0;
    c.expires_at_seconds = t0 + 72 * kSecondsPerHour;
    state.ai.contracts.push_back(c);
    NWS_CHECK(engine.AcceptContract(state, c.contract_id, t0, events).ok);
    NWS_CHECK(engine.CompleteContract(state, c.contract_id, true, discovered, t0 + 600, events).ok);
  };

  // Stealth covert sabotage (tier 1 on Small node): +8 faction 1, +5 bloc 101 head-start,
  // halved blowback on faction 20 (-2 instead of -5).
  push_and_finish(ContractKind::CovertSabotage, 1, 101, 20, 2, 0, /*discovered=*/false);
  NWS_CHECK(state.economy.player.GetFactionStanding(1) == 8);
  NWS_CHECK(state.economy.player.GetBlocStanding(101) == 5);
  NWS_CHECK(state.economy.player.GetFactionStanding(20) == -2);

  // Loud covert sabotage: +8 faction 1 (total 16), +5 bloc 101 (total 10), full -5 blowback on 20 (-7).
  push_and_finish(ContractKind::CovertSabotage, 1, 101, 20, 2, 0, /*discovered=*/true);
  NWS_CHECK(state.economy.player.GetFactionStanding(1) == 16);
  NWS_CHECK(state.economy.player.GetBlocStanding(101) == 10);
  NWS_CHECK(state.economy.player.GetFactionStanding(20) == -7);
  NWS_CHECK(!engine.JoinFaction(state, 1, t0 + 1200).Ok());

  // Third contract pushes faction 1 to 24? No, CovertAssassination on Small is tier 2 (+10 -> 26 >= 25)!
  push_and_finish(ContractKind::CovertAssassination, 1, 101, 20, 2, 0, /*discovered=*/false);
  NWS_CHECK(state.economy.player.GetFactionStanding(1) == 26);
  NWS_CHECK(state.economy.player.GetBlocStanding(101) == 15);
  NWS_CHECK(engine.JoinFaction(state, 1, t0 + 1800).Ok());

  // Inside faction 1, completing a bloc-tagged contract awards +10..+15 bloc standing.
  const int32_t bloc_before = state.economy.player.GetBlocStanding(101);
  push_and_finish(ContractKind::LoyaltyStabilize, 1, 101, 0, 1, 0, /*discovered=*/true);
  NWS_CHECK(state.economy.player.GetBlocStanding(101) - bloc_before >= 10);

  // Independent fixer contract grants +8..+12 fixer standing.
  push_and_finish(ContractKind::RogueDataWipe, 0, 0, 20, 2, 2, /*discovered=*/false);
  NWS_CHECK(state.economy.player.GetFixerStanding(2) >= 8 &&
            state.economy.player.GetFixerStanding(2) <= 12);

  // NCPD bounty grants +6..+12 NCPD standing and -3..-6 target gang blowback.
  const int32_t target_before = state.economy.player.GetFactionStanding(20);
  push_and_finish(ContractKind::NcpdBounty, kNcpdFactionId, 0, 20, 0, 0, /*discovered=*/true, 3);
  NWS_CHECK(state.economy.player.GetFactionStanding(kNcpdFactionId) == 10);
  NWS_CHECK(state.economy.player.GetFactionStanding(20) == target_before - 5);
}

void TestContractAbandonmentPenaltiesAndResume() {
  using namespace neon::sim;
  const auto engine = MakeRaidEngine();
  auto state = MakeRaidState(engine);
  const int32_t t0 = kDailySettlementOffsetSeconds;
  WorldSimStepResult events;

  // 1. Freelance faction contract linked to an active battle:
  //    abandoning cancels contract, clears battle in_world_override so off-screen battle resumes,
  //    applies -10..-20 faction standing and -5 bloc standing.
  const auto raid = engine.LaunchNodeAssault(state, 1, 101, 2, 8, t0, events);
  NWS_CHECK(raid.ok);
  DynamicContract battle_c;
  battle_c.contract_id = state.ai.next_contract_id++;
  battle_c.kind = ContractKind::AssaultSupport;
  battle_c.status = ContractStatus::Offered;
  battle_c.sponsor_faction_id = 1;
  battle_c.sponsor_bloc_id = 101;
  battle_c.target_faction_id = 20;
  battle_c.target_node_id = 2;
  battle_c.linked_battle_id = raid.battle_id;
  battle_c.reward_eddies = 9500;
  battle_c.offered_at_seconds = t0;
  battle_c.expires_at_seconds = t0 + 72 * kSecondsPerHour;
  state.ai.contracts.push_back(battle_c);
  NWS_CHECK(engine.AcceptContract(state, battle_c.contract_id, t0, events).ok);
  NWS_CHECK(MilitaryEngine::FindBattleConst(state.military, raid.battle_id)->in_world_override);

  const auto ab1 = engine.AbandonContract(state, battle_c.contract_id, t0 + 300, &events);
  NWS_CHECK(ab1.ok && !ab1.message.empty());
  NWS_CHECK(FactionAiEngine::FindContractConst(state.ai, battle_c.contract_id)->status ==
            ContractStatus::Cancelled);
  NWS_CHECK(!MilitaryEngine::FindBattleConst(state.military, raid.battle_id)->in_world_override);
  NWS_CHECK(ab1.faction_standing_delta <= -10 && ab1.faction_standing_delta >= -20);
  NWS_CHECK(ab1.bloc_standing_delta == -5);
  NWS_CHECK(state.economy.player.GetFactionStanding(1) == ab1.faction_standing_delta);
  NWS_CHECK(state.economy.player.GetBlocStanding(101) == -5);
  // Confirm off-screen battle now advances on hourly tick.
  const int32_t hrs_before = MilitaryEngine::FindBattleConst(state.military, raid.battle_id)->hours_elapsed;
  engine.AdvanceTime(state, t0 + kSecondsPerHour);
  NWS_CHECK(MilitaryEngine::FindBattleConst(state.military, raid.battle_id)->hours_elapsed > hrs_before);
  // Reject double abandon.
  NWS_CHECK(!engine.AbandonContract(state, battle_c.contract_id, t0 + 600).ok);

  // 2. In-faction bloc contract (tier >= 3): rank rep clamped at rank floor (20 for Lieutenant),
  //    -12 performance, -15..-25 bloc standing, -4 bloc satisfaction, linked covert op released.
  state.economy.player.faction_standing[1] = 40;
  NWS_CHECK(engine.JoinFaction(state, 1, t0 + 1000).Ok());
  state.economy.player.rank = PlayerRank::Lieutenant;
  state.economy.player.faction_reputation = 23; // Only 3 above Lieutenant floor (20) -> must clamp at 20!
  state.economy.player.weekly_performance_score = 50.0;
  const double sat_before = PoliticsEngine::FindBlocConst(state.politics, 101)->satisfaction;
  const int32_t bloc_before = state.economy.player.GetBlocStanding(101);

  // Make a linked covert op on a Large-equivalent tier (>= 3) or use CovertAssassination on tier 3+.
  // Node 2 is Small (size 0), so create an active op + contract targeting a synthetic tier 3 kind
  // (AssaultSupport on Medium, or add a Large node? Let's test via a dedicated Large-node engine
  // or check tier: CovertAssassination on Small is tier 2; let's build a 2-node engine with Large node!).
  {
    WorldSimDefs ldefs;
    ldefs.territory.sub_districts = {{1, "watson_core", 1, 4}};
    ldefs.territory.nodes = {
        {1, "n1", NodeSize::Small, NodeType::Economy, true, false, false, false,
         1, 1, 0, 0, 0, 1, 1, false},
        {2, "n2", NodeSize::Large, NodeType::Military, false, false, false, false,
         1, 1, 100, 0, 0, 20, 20, false},
    };
    ldefs.territory.links = {{1, 2, 100.0, false}};
    ldefs.economy.nodes = {
        {1, NodeSize::Small, NodeType::Economy, true, false, false, 1, {}, {2}},
        {2, NodeSize::Large, NodeType::Military, false, false, false, 1, {}, {1}},
    };
    WorldSimEngine lengine(ldefs);
    FactionPolitics f1;
    f1.faction_id = 1;
    f1.archetype = FactionArchetype::Syndicate;
    f1.original_display_name = "Claws";
    f1.display_name = "Claws";
    f1.leading_bloc_id = 101;
    FactionPolitics f20;
    f20.faction_id = 20;
    f20.archetype = FactionArchetype::Corporation;
    f20.original_display_name = "Saka";
    f20.display_name = "Saka";
    f20.leading_bloc_id = 201;
    BlocRuntime b101;
    b101.bloc_id = 101;
    b101.faction_id = 1;
    b101.display_name = "Wakako's Parlor Syndicate";
    b101.demand = 40.0;
    b101.satisfaction = 75.0;
    BlocRuntime b201;
    b201.bloc_id = 201;
    b201.faction_id = 20;
    b201.display_name = "Arasaka Security";
    b201.demand = 40.0;
    b201.satisfaction = 75.0;
    auto lstate = lengine.CreateInitialState(
        99ULL, t0,
        {f1, f20},
        {b101, b201},
        {{1, 20, RelationLevel::Hostile, true, 0.0}},
        {{1, {2, 2, 2, 2, 2}}, {20, {2, 2, 2, 2, 2}}});
    lstate.autonomous_ai_enabled = false;
    lstate.economy.player.faction_standing[1] = 35;
    NWS_CHECK(lengine.JoinFaction(lstate, 1, t0).Ok());
    lstate.economy.player.rank = PlayerRank::Lieutenant;
    lstate.economy.player.faction_reputation = 23;
    lstate.economy.player.weekly_performance_score = 50.0;

    DynamicContract op_c;
    op_c.contract_id = lstate.ai.next_contract_id++;
    op_c.channel = ContractChannel::FactionOrder;
    op_c.kind = ContractKind::CovertSabotage; // Large node -> tier 3!
    op_c.status = ContractStatus::Offered;
    op_c.sponsor_faction_id = 1;
    op_c.sponsor_bloc_id = 101;
    op_c.target_faction_id = 20;
    op_c.target_node_id = 2;
    op_c.reward_eddies = 8500;
    op_c.offered_at_seconds = t0;
    op_c.expires_at_seconds = t0 + 72 * kSecondsPerHour;
    lstate.ai.contracts.push_back(op_c);
    WorldSimStepResult lev;
    NWS_CHECK(lengine.AcceptContract(lstate, op_c.contract_id, t0, lev).ok);
    const int32_t linked_op = FactionAiEngine::FindContractConst(lstate.ai, op_c.contract_id)->linked_op_id;
    NWS_CHECK(linked_op > 0);
    NWS_CHECK(EspionageEngine::FindOpConst(lstate.espionage, linked_op)->in_world_player_contract);

    const auto ab2 = lengine.AbandonContract(lstate, op_c.contract_id, t0 + 600, &lev);
    NWS_CHECK(ab2.ok);
    NWS_CHECK(lstate.economy.player.faction_reputation == 20); // Clamped at Lieutenant floor!
    NWS_CHECK(ab2.rank_reputation_delta == -3);
    NWS_CHECK(std::abs(lstate.economy.player.weekly_performance_score - 38.0) < 1e-9);
    NWS_CHECK(ab2.bloc_standing_delta == -20); // Tier 3 in-faction bloc penalty
    NWS_CHECK(lstate.economy.player.GetBlocStanding(101) == -20);
    NWS_CHECK(std::abs(PoliticsEngine::FindBlocConst(lstate.politics, 101)->satisfaction - 71.0) < 1e-9);
    NWS_CHECK(!EspionageEngine::FindOpConst(lstate.espionage, linked_op)->in_world_player_contract);
  }
  (void)sat_before;
  (void)bloc_before;

  // 3. Independent fixer contract: -10 fixer standing + 48h lockout + blocks new accept.
  DynamicContract fix_c;
  fix_c.contract_id = state.ai.next_contract_id++;
  fix_c.kind = ContractKind::BlackMarketDrop;
  fix_c.status = ContractStatus::Offered;
  fix_c.fixer_id = 2; // Wakako Okada
  fix_c.target_faction_id = 20;
  fix_c.target_node_id = 2;
  fix_c.reward_eddies = 5500;
  fix_c.offered_at_seconds = t0;
  fix_c.expires_at_seconds = t0 + 72 * kSecondsPerHour;
  state.ai.contracts.push_back(fix_c);
  NWS_CHECK(engine.AcceptContract(state, fix_c.contract_id, t0 + 1200, events).ok);

  const int32_t ab_time = t0 + 1500;
  const auto ab3 = engine.AbandonContract(state, fix_c.contract_id, ab_time, &events);
  NWS_CHECK(ab3.ok && ab3.fixer_standing_delta == -10);
  NWS_CHECK(state.economy.player.GetFixerStanding(2) == -10);
  NWS_CHECK(state.economy.player.GetFixerLockoutUntil(2) == ab_time + 48 * kSecondsPerHour);

  // Another gig from Wakako is blocked during the 48h lockout, allowed right after.
  DynamicContract fix_c2 = fix_c;
  fix_c2.contract_id = state.ai.next_contract_id++;
  fix_c2.status = ContractStatus::Offered;
  state.ai.contracts.push_back(fix_c2);
  NWS_CHECK(!engine.AcceptContract(state, fix_c2.contract_id, ab_time + 100, events).ok);
  NWS_CHECK(engine.AcceptContract(state, fix_c2.contract_id, ab_time + 48 * kSecondsPerHour, events).ok);

  // 4. NCPD Bounty abandonment (freelance vs enlisted in NCPD).
  NWS_CHECK(engine.LeaveFaction(state, t0 + 2000).Ok());
  DynamicContract bty;
  bty.contract_id = state.ai.next_contract_id++;
  bty.kind = ContractKind::NcpdBounty;
  bty.status = ContractStatus::Offered;
  bty.sponsor_faction_id = kNcpdFactionId;
  bty.sponsor_bloc_id = 501;
  bty.target_faction_id = 1;
  bty.target_site_id = 99;
  bty.bounty_tier = 2;
  bty.reward_eddies = 4000;
  bty.offered_at_seconds = t0;
  bty.expires_at_seconds = t0 + 72 * kSecondsPerHour;
  state.ai.contracts.push_back(bty);
  NWS_CHECK(engine.AcceptContract(state, bty.contract_id, t0 + 2100, events).ok);
  const auto ab4 = engine.AbandonContract(state, bty.contract_id, t0 + 2200, &events);
  NWS_CHECK(ab4.ok && ab4.faction_standing_delta == -10 && ab4.rank_reputation_delta == 0);
  NWS_CHECK(state.economy.player.GetFactionStanding(kNcpdFactionId) == -10);

  // Enlisted in NCPD: also deducts -5 rank rep (clamped at floor) and -15 bloc standing.
  state.economy.player.faction_id = kNcpdFactionId;
  state.economy.player.rank = PlayerRank::SubLeader;
  state.economy.player.faction_reputation = 52; // Captain floor is 50 -> clamps at 50 (-2).
  DynamicContract bty2 = bty;
  bty2.contract_id = state.ai.next_contract_id++;
  bty2.status = ContractStatus::Offered;
  state.ai.contracts.push_back(bty2);
  NWS_CHECK(engine.AcceptContract(state, bty2.contract_id, t0 + 2300, events).ok);
  const auto ab5 = engine.AbandonContract(state, bty2.contract_id, t0 + 2400, &events);
  NWS_CHECK(ab5.ok && ab5.faction_standing_delta == -10);
  NWS_CHECK(state.economy.player.GetFactionStanding(kNcpdFactionId) == -20);
  NWS_CHECK(state.economy.player.faction_reputation == 50 && ab5.rank_reputation_delta == -2);
  NWS_CHECK(ab5.bloc_standing_delta == -15 && state.economy.player.GetBlocStanding(501) == -15);
}

void TestFoundingOverhaulCityHallSecessionAndSubBlocs(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  NWS_CHECK(world.Open(world_db_path, true, err));
  WorldSimEngine engine(world.BuildWorldSimDefs());
  const int32_t t0 = kDailySettlementOffsetSeconds;
  auto state = world.BuildInitialWorldSimState(engine, 8888ULL, t0);

  // 1. Verify updated founding fees (100k gang / 250k corp).
  NWS_CHECK(WorldSimEngine::PlayerOrgFoundingFee(false) == 100000);
  NWS_CHECK(WorldSimEngine::PlayerOrgFoundingFee(true) == 250000);
  NWS_CHECK(WorldSimEngine::PlayerOrgMinStreetCred(false) == 11);
  NWS_CHECK(WorldSimEngine::PlayerOrgMinStreetCred(true) == 21);

  // Pick a vulnerable non-HQ Scav or small node for HQ takeover.
  int32_t target_node = 0;
  for (const auto& tn : state.territory.nodes) {
    const auto* nd = engine.Territory().FindNodeDef(tn.node_id);
    if (nd != nullptr && !nd->is_hq && nd->size == NodeSize::Small && tn.contested_by_faction_id == 0) {
      target_node = tn.node_id;
      break;
    }
  }
  NWS_CHECK(target_node > 0);

  // 2. Street Cred > 10 gate on gang founding.
  PlayerOrgFoundingOptions gopt;
  gopt.display_name = "Chrome Vipers";
  gopt.is_corporation = false;
  gopt.target_node_id = target_node;
  gopt.visual_style_key = "Maelstrom";
  gopt.custom_color_rgba = 0xFF00AAFFU;
  gopt.emblem_key = "na_emblem_viper";
  gopt.doctrine_key = "street_muscle";
  gopt.player_real_eddies = 100000;
  gopt.player_street_cred = 10;
  WorldSimStepResult ev;
  NWS_CHECK(!engine.FoundPlayerOrgWithOptions(state, gopt, t0, &ev).Ok());

  // 3. Valid gang founding launches Founding HQ Takeover Op + 7-day grace + custom style/color/emblem.
  gopt.player_street_cred = 11;
  const auto gang = engine.FoundPlayerOrgWithOptions(state, gopt, t0, &ev);
  NWS_CHECK(gang.Ok() && gang.battle_id > 0 && gang.eddies_spent == 100000);
  const int32_t gang_fid = gang.event.a;
  const auto* gang_pf = PoliticsEngine::FindFactionConst(state.politics, gang_fid);
  NWS_CHECK(gang_pf != nullptr && gang_pf->player_founded);
  NWS_CHECK(gang_pf->visual_style_key == "Maelstrom");
  NWS_CHECK(gang_pf->custom_color_rgba == 0xFF00AAFFU);
  NWS_CHECK(gang_pf->emblem_key == "na_emblem_viper");
  NWS_CHECK(gang_pf->doctrine_key == "street_muscle");
  NWS_CHECK(gang_pf->founding_grace_until_seconds == t0 + 7 * kSecondsPerDay);
  NWS_CHECK(ResolveFactionTemplateKey(gang_fid, OrgKind::Gang, gang_pf->visual_style_key) == "Maelstrom");

  // Boss can customize identity and inject personal capital.
  NWS_CHECK(engine.CustomizePlayerOrgIdentity(state, "Barghest", 0x00FF88FFU, "na_emblem_skull", err));
  NWS_CHECK(gang_pf->visual_style_key == "Barghest" && gang_pf->custom_color_rgba == 0x00FF88FFU);
  const auto inj = engine.InjectPersonalCapital(state, 20000, 50000, t0 + 10, &ev);
  NWS_CHECK(inj.ok && inj.eddies_injected == 20000);

  // 4. Organic sub-blocs spawn at 2, 4, and 8 controlled nodes.
  std::vector<int32_t> extra_nodes;
  for (const auto& tn : state.territory.nodes) {
    const auto* nd = engine.Territory().FindNodeDef(tn.node_id);
    if (nd != nullptr && !nd->is_hq && tn.node_id != target_node && tn.controller_faction_id != gang_fid) {
      extra_nodes.push_back(tn.node_id);
      if (extra_nodes.size() == 8U) break;
    }
  }
  NWS_CHECK(extra_nodes.size() == 8U);
  auto count_blocs = [&](int32_t fid) {
    int32_t n = 0;
    for (const auto& b : state.politics.blocs) {
      if (b.faction_id == fid) ++n;
    }
    return n;
  };
  auto check_daily_blocs = [&](int32_t day_idx) {
    (void)engine.AdvanceTime(state, t0 + day_idx * kSecondsPerDay);
  };
  NWS_CHECK(count_blocs(gang_fid) == 1);
  // Capture 2 nodes -> unlocks milestone 1 (2 blocs total).
  for (size_t i = 0; i < 2U; ++i) {
    std::vector<TerritoryEvent> te;
    engine.Territory().ResolveCapture(
        state.territory, extra_nodes[i], gang_fid, true, CaptureReason::PurchaseDeal,
        t0 + 100 + static_cast<int32_t>(i) * 10, te, gang_pf->leading_bloc_id);
  }
  check_daily_blocs(1);
  NWS_CHECK(count_blocs(gang_fid) == 2);
  // Capture 2 more (4 total) -> unlocks milestone 2 (3 blocs total).
  for (size_t i = 2; i < 4U; ++i) {
    std::vector<TerritoryEvent> te;
    engine.Territory().ResolveCapture(
        state.territory, extra_nodes[i], gang_fid, true, CaptureReason::PurchaseDeal,
        t0 + kSecondsPerDay + 100 + static_cast<int32_t>(i) * 10, te, gang_pf->leading_bloc_id);
  }
  check_daily_blocs(2);
  NWS_CHECK(count_blocs(gang_fid) == 3);
  // Capture 4 more (8 total) -> unlocks milestone 3 (4 blocs total).
  for (size_t i = 4; i < 8U; ++i) {
    std::vector<TerritoryEvent> te;
    engine.Territory().ResolveCapture(
        state.territory, extra_nodes[i], gang_fid, true, CaptureReason::PurchaseDeal,
        t0 + 2 * kSecondsPerDay + 100 + static_cast<int32_t>(i) * 10, te, gang_pf->leading_bloc_id);
  }
  check_daily_blocs(3);
  NWS_CHECK(count_blocs(gang_fid) == 4);
  // Verify organic sub-blocs via clean capture path on a fresh org.
  {
    auto st2 = world.BuildInitialWorldSimState(engine, 8889ULL, t0);
    // Test City Hall personal lobbying daily cap (+8/day) and Corporate Charter >= 30 gate.
    const auto mp = st2.politics.city_hall.seated_party;
    const auto lob1 = engine.PersonalLobbyCityHall(st2, mp, 10000, 100000, t0);
    NWS_CHECK(lob1.ok && lob1.favor_gained >= 3.9);
    const auto lob2 = engine.PersonalLobbyCityHall(st2, mp, 10000, 90000, t0 + 60);
    NWS_CHECK(lob2.ok && lob2.total_party_favor <= 8.01);
    const auto lob3 = engine.PersonalLobbyCityHall(st2, mp, 10000, 80000, t0 + 120);
    NWS_CHECK(!lob3.ok); // Daily +8 cap hit!

    // Corp founding fails below 30 personal favor even with cash & SC > 20.
    PlayerOrgFoundingOptions copt;
    copt.display_name = "Apex Dynamics";
    copt.ticker_override = "APEX";
    copt.is_corporation = true;
    copt.target_node_id = target_node;
    copt.corp_hq_buyout = true;
    copt.visual_style_key = "Militech";
    copt.custom_color_rgba = 0x33CCFFFFU;
    copt.emblem_key = "na_emblem_tower";
    copt.doctrine_key = "chrome_syndicate";
    copt.player_street_cred = 21;
    copt.player_real_eddies = 300000;
    NWS_CHECK(!engine.FoundPlayerOrgWithOptions(st2, copt, t0 + 200, &ev).Ok());

    // Push personal favor to 30 across days -> Corp HQ buyout succeeds & transfers favor!
    st2.economy.player.personal_party_favor[static_cast<size_t>(mp)] = 32.0;
    // Pick a non-Scav non-HQ node for peaceful buyout.
    int32_t buyout_node = 0;
    for (const auto& tn : st2.territory.nodes) {
      const auto* nd = engine.Territory().FindNodeDef(tn.node_id);
      if (nd != nullptr && !nd->is_hq && tn.controller_faction_id != kScavFactionId &&
          tn.contested_by_faction_id == 0) {
        buyout_node = tn.node_id;
        break;
      }
    }
    NWS_CHECK(buyout_node > 0);
    copt.target_node_id = buyout_node;
    const auto corp = engine.FoundPlayerOrgWithOptions(st2, copt, t0 + 300, &ev);
    NWS_CHECK(corp.Ok() && corp.battle_id == 0 && corp.eddies_spent == 300000);
    const int32_t cfid = corp.event.a;
    NWS_CHECK(TerritoryEngine::FindNodeConst(st2.territory, buyout_node)->controller_faction_id == cfid);
    const auto* ticker = MarketEngine::FindTickerByFactionConst(st2.market, cfid);
    NWS_CHECK(ticker != nullptr && ticker->symbol == "APEX");
    // Verify 7-day grace protects corp from non-war AI border target picking.
    const auto snap = engine.BuildFactionAiSnapshot(st2);
    const auto* af = FactionAiEngine::FindFactionSnap(snap, cfid);
    NWS_CHECK(af != nullptr && af->founding_grace_until_seconds == t0 + 300 + 7 * kSecondsPerDay);
  }

  // 5. Captain / Bloc Leader Capital Injection + Splinter / Secession into War!
  {
    auto st3 = world.BuildInitialWorldSimState(engine, 8890ULL, t0);
    // Enlist in Maelstrom (1) as Captain (SubLeader).
    st3.economy.player.faction_standing[1] = 40;
    NWS_CHECK(engine.JoinFaction(st3, 1, t0).Ok());
    st3.economy.player.rank = PlayerRank::SubLeader;
    st3.economy.player.faction_reputation = 50;
    st3.economy.player.led_bloc_id = WorldSimEngine::ResolvePlayerLedBlocId(st3);
    NWS_CHECK(st3.economy.player.led_bloc_id > 0);

    // Captain can inject capital into Maelstrom treasury and gain bloc standing + satisfaction.
    const auto cap_inj = engine.InjectPersonalCapital(st3, 20000, 100000, t0 + 60, &ev);
    NWS_CHECK(cap_inj.ok && cap_inj.bloc_standing_delta > 0 && cap_inj.bloc_satisfaction_delta > 0.0);

    // Non-Captain cannot secede; Captain CAN secede with their bloc's nodes & starts war with Maelstrom!
    PlayerOrgFoundingOptions sopt;
    sopt.display_name = "Brick's Splinter";
    sopt.visual_style_key = "Maelstrom";
    sopt.custom_color_rgba = 0xFF4444FFU;
    sopt.emblem_key = "na_emblem_blade";
    sopt.doctrine_key = "street_muscle";
    const auto sec = engine.SecedePlayerBloc(st3, sopt, t0 + 120, &ev);
    NWS_CHECK(sec.Ok());
    const int32_t sfid = sec.event.a;
    NWS_CHECK(st3.economy.player.faction_id == sfid && st3.economy.player.rank == PlayerRank::Leader);
    NWS_CHECK(engine.Territory().CountFactionNodes(st3.territory, sfid) >= 1);
    NWS_CHECK(engine.Politics().AreAtWar(st3.politics, 1, sfid));
  }
}

int RunWorldSimTests(const std::string& world_db_path) {
  g_ws_failures = 0;
  TestEndToEndCrossPillarCausalLoop();
  TestHudQueuePriorityAndThrottle();
  TestWarAndPeaceHudNotices();
  TestContractAndCovertReputation();
  TestStandingGarrisonCasualtiesAndPayroll();
  TestLiveRaidResolvesThroughTerritory();
  TestAbortRaidAndRestore();
  TestJoinAndLeaveFaction();
  TestHybridStandingEnlistmentGateAndBlowback();
  TestContractAbandonmentPenaltiesAndResume();
  TestEspionageToCombatModifiers();
  TestFoundPlayerOrganizations(world_db_path);
  TestFoundingOverhaulCityHallSecessionAndSubBlocs(world_db_path);
  TestCityHallPoliticsOnRealWorld(world_db_path);
  TestReal123NodeNightCityHeadlessSimulation(world_db_path);
  return g_ws_failures;
}
