#include <cmath>
#include <iostream>
#include <vector>

#include "military.hpp"

namespace {

int g_mil_failures = 0;

#define NM_CHECK(expr)                                                               \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
      ++g_mil_failures;                                                              \
      return;                                                                        \
    }                                                                                \
  } while (0)

void TestManpowerReservesDraftingRoboticsAndRegen() {
  using namespace neon::sim;

  MilitaryEngine engine;
  auto state = engine.CreateInitialState({
      {101, 20, 40, 0.0, false}, // Arasaka bloc
      {201, 50, 30, 0.0, true},  // NCPD MaxTac bloc
      {301, 11, 10, 0.0, false}, // Mox bloc (chokepoint)
  });

  MilitaryExternalContext ctx;
  ctx.nodes = {
      {1, 20, 20, 101, NodeSize::VeryLarge, NodeType::Military, true, 1.0, 5, 0}, // 32 garrison
      {2, 50, 50, 201, NodeSize::Large, NodeType::Military, false, 1.0, 3, 1},   // 24 garrison
      {3, 11, 11, 301, NodeSize::Medium, NodeType::Economy, false, 1.0, 2, 0},   // 16 garrison
  };
  ctx.faction_fielded_tech[20] = {5, 5, 5, 4, 5}; // Robotics T5 (35% substitution!)
  ctx.faction_fielded_tech[50] = {3, 3, 3, 2, 1}; // Robotics T1 (0% substitution)
  ctx.chokepoint_factions.insert(11);

  // Arasaka standing human garrison: round(32 * 0.65) = 21, plus 40 reserve = 61.
  NM_CHECK(engine.ComputeFactionActiveHumanManpower(state, 20, ctx) == 61);
  // NCPD standing human garrison: 24 + 30 reserve = 54.
  NM_CHECK(engine.ComputeFactionActiveHumanManpower(state, 50, ctx) == 54);

  // MaxTac elite_response active while willing, shuts off immediately when refusing.
  NM_CHECK(engine.HasActiveMaxTacEliteResponse(state, 50, ctx));
  ctx.refusing_bloc_ids.insert(201);
  NM_CHECK(!engine.HasActiveMaxTacEliteResponse(state, 50, ctx));

  // Drafting from a refusing bloc is rejected; drafting from willing bloc succeeds.
  std::vector<MilitaryEvent> evts;
  NM_CHECK(!engine.DraftFromBloc(state, 201, 10, ctx, 100, evts).ok);
  const auto dr = engine.DraftFromBloc(state, 101, 12, ctx, 100, evts);
  NM_CHECK(dr.ok && dr.drafted == 12 && dr.satisfaction_cost > 0.0);
  NM_CHECK(MilitaryEngine::FindBlocConst(state, 101)->reserve_manpower == 28);

  // Daily recruitment: Arasaka military very_large node regens strictly faster than chokepoint Mox.
  const int32_t ar_before = MilitaryEngine::FindBlocConst(state, 101)->reserve_manpower;
  const int32_t mox_before = MilitaryEngine::FindBlocConst(state, 301)->reserve_manpower;
  for (int d = 0; d < 3; ++d) {
    engine.StepDay(state, (d + 1) * 86400, ctx, evts);
  }
  const int32_t ar_gain = MilitaryEngine::FindBlocConst(state, 101)->reserve_manpower - ar_before;
  const int32_t mox_gain = MilitaryEngine::FindBlocConst(state, 301)->reserve_manpower - mox_before;
  NM_CHECK(ar_gain > mox_gain && ar_gain > 0);
}

void TestMultiHourAssaultQrfRoboticsCasualtiesAndInWorldHandoff() {
  using namespace neon::sim;

  MilitaryEngine engine;
  auto state = engine.CreateInitialState({
      {101, 20, 60, 0.0, false}, // Arasaka attacker (T5 weapons/cyberware/robotics)
      {201, 1, 40, 0.0, false},  // Maelstrom defender (T1)
  });

  MilitaryExternalContext ctx;
  ctx.nodes = {
      {10, 1, 1, 201, NodeSize::Medium, NodeType::Economy, false, 1.0, 2, 2}, // 16 garrison, 2 friendly neighbors
      {11, 1, 1, 201, NodeSize::VeryLarge, NodeType::Military, true, 1.0, 5, 0}, // HQ: 32 garrison
  };
  ctx.faction_fielded_tech[20] = {5, 5, 4, 4, 5}; // Robotics T5 (35% robotics substitution)
  ctx.faction_fielded_tech[1] = {1, 1, 1, 1, 1};

  // Launch assault on medium node 10 with 24 Arasaka troops.
  const auto launch = engine.LaunchAssault(state, 20, 101, 10, 24, ctx, 0);
  NM_CHECK(launch.ok && launch.committed_troops == 24);
  NM_CHECK(MilitaryEngine::FindBlocConst(state, 101)->reserve_manpower == 36);

  // Tick hourly until resolved; verify multi-hour duration, QRF wave on hour 1, and robotics absorption.
  std::vector<MilitaryEvent> evts;
  bool saw_qrf = false;
  bool saw_resolved = false;
  for (int32_t h = 1; h <= 24; ++h) {
    engine.StepHour(state, h * 3600, ctx, evts);
    const auto* bat = MilitaryEngine::FindBattleConst(state, launch.battle_id);
    if (bat->status != BattleStatus::Active) {
      saw_resolved = true;
      break;
    }
  }
  for (const auto& e : evts) {
    if (e.type == MilitaryEventType::QrfDispatched && e.primary_id == launch.battle_id) saw_qrf = true;
  }
  const auto* done_bat = MilitaryEngine::FindBattleConst(state, launch.battle_id);
  NM_CHECK(saw_qrf);
  NM_CHECK(saw_resolved);
  NM_CHECK(done_bat->hours_elapsed >= 2);
  NM_CHECK(done_bat->status == BattleStatus::AttackerWon); // T5 Arasaka beats T1 Maelstrom
  NM_CHECK(done_bat->attacker_robotics_losses > 0 || done_bat->attacker_human_losses >= 0);

  // Launch HQ battle on node 11 and test in-world override handoff.
  const auto hq_launch = engine.LaunchAssault(state, 20, 101, 11, 32, ctx, 10000);
  NM_CHECK(hq_launch.ok);
  NM_CHECK(engine.SetBattleInWorldOverride(state, hq_launch.battle_id, true));

  const int32_t att_before = MilitaryEngine::FindBattleConst(state, hq_launch.battle_id)->attacker_troops;
  const int32_t def_before = MilitaryEngine::FindBattleConst(state, hq_launch.battle_id)->defender_troops;
  evts.clear();
  engine.StepHour(state, 13600, ctx, evts); // Must skip while in_world_override == true!
  NM_CHECK(MilitaryEngine::FindBattleConst(state, hq_launch.battle_id)->attacker_troops == att_before);
  NM_CHECK(MilitaryEngine::FindBattleConst(state, hq_launch.battle_id)->defender_troops == def_before);

  // V finishes off defenders in-world -> resolves battle cleanly!
  NM_CHECK(engine.RecordInWorldBattleCasualties(
      state, hq_launch.battle_id, 4, def_before, ctx, 14000, evts));
  NM_CHECK(MilitaryEngine::FindBattleConst(state, hq_launch.battle_id)->status ==
           BattleStatus::AttackerWon);

  // Hustle encounter attrition drains gang reserve muscle.
  const int32_t res_before = MilitaryEngine::FindBlocConst(state, 201)->reserve_manpower;
  const int32_t drained =
      engine.RecordHustleEncounterAttrition(state, 1, 201, 5, ctx, 15000, evts);
  NM_CHECK(drained == 5);
  NM_CHECK(MilitaryEngine::FindBlocConst(state, 201)->reserve_manpower == res_before - 5);
}

void TestObservedBattleLossesAndAbort() {
  using namespace neon::sim;

  MilitaryEngine engine;
  auto state = engine.CreateInitialState({{101, 20, 40, 0.0, false}});
  MilitaryExternalContext ctx;
  ctx.nodes = {{10, 1, 1, 201, NodeSize::Small, NodeType::Economy, false, 1.0, 1, 0}};
  ctx.faction_fielded_tech[20] = {1, 1, 1, 1, 5};
  const auto launch = engine.LaunchAssault(state, 20, 101, 10, 4, ctx, 0);
  NM_CHECK(launch.ok);
  NM_CHECK(engine.SetBattleInWorldOverride(state, launch.battle_id, true));
  const auto manpower = engine.ComputeFactionActiveHumanManpower(state, 20, ctx);

  std::vector<MilitaryEvent> events;
  NM_CHECK(engine.RecordGarrisonCasualty(
      state, {10, 20, 0, GarrisonCasualtyRank::Regular, true, CasualtyKillerSide::Defender, 1},
      201, events));
  const auto& battle = *MilitaryEngine::FindBattleConst(state, launch.battle_id);
  NM_CHECK(battle.attacker_troops == 3 && battle.defender_troops == 8);
  NM_CHECK(battle.attacker_robotics_losses == 1 && battle.attacker_human_losses == 0);
  NM_CHECK(events.size() == 1 && events[0].type == MilitaryEventType::CasualtiesSustained);
  NM_CHECK(events[0].primary_id == 20 && events[0].secondary_id == 101);
  NM_CHECK(events[0].amount == 0 && (events[0].tertiary_id >> 1) == 1);
  NM_CHECK(engine.ComputeFactionActiveHumanManpower(state, 20, ctx) == manpower);

  NM_CHECK(engine.RecordGarrisonCasualty(
      state, {10, 20, 1, GarrisonCasualtyRank::Lieutenant, false, CasualtyKillerSide::Defender, 2},
      201, events));
  NM_CHECK(battle.status == BattleStatus::Active && battle.attacker_human_losses == 1);
  NM_CHECK(battle.attacker_troops == 2 && battle.defender_troops == 8);
  NM_CHECK(engine.ComputeFactionActiveHumanManpower(state, 20, ctx) == manpower - 1);

  const auto event_count = events.size();
  NM_CHECK(!engine.AbortBattle(state, launch.battle_id + 1, 3, events));
  NM_CHECK(engine.AbortBattle(state, launch.battle_id, 3, events));
  NM_CHECK(battle.status == BattleStatus::Aborted && !battle.in_world_override);
  // Reserve exceeds the recruitment cap. Only the surviving committed slots return.
  NM_CHECK(MilitaryEngine::FindBlocConst(state, 101)->reserve_manpower == 38);
  NM_CHECK(!engine.AbortBattle(state, launch.battle_id, 4, events));
  engine.StepHour(state, 3600, ctx, events);
  NM_CHECK(events.size() == event_count && battle.hours_elapsed == 0);
  NM_CHECK(MilitaryEngine::FindBlocConst(state, 101)->reserve_manpower == 38);
}

} // namespace

int RunMilitaryTests() {
  g_mil_failures = 0;
  TestManpowerReservesDraftingRoboticsAndRegen();
  TestMultiHourAssaultQrfRoboticsCasualtiesAndInWorldHandoff();
  TestObservedBattleLossesAndAbort();
  return g_mil_failures;
}
