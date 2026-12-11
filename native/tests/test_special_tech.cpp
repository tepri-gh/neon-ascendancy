#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "economy.hpp"
#include "garrison.hpp"
#include "modifiers.hpp"
#include "special_tech.hpp"
#include "store.hpp"
#include "world_sim.hpp"
#include "world_sim_codec.hpp"

namespace {

int g_sp_failures = 0;

#define NC_SP_CHECK(expr)                                                             \
  do {                                                                                \
    if (!(expr)) {                                                                    \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";    \
      ++g_sp_failures;                                                                \
      return;                                                                         \
    }                                                                                 \
  } while (0)

void TestWorldDbCatalogAndDayZeroInvariants(const std::string& world_db_path) {
  using namespace neon::sim;
  neon::store::WorldDb db;
  std::string err;
  NC_SP_CHECK(db.Open(world_db_path, true, err));

  const auto& defs = db.SpecialTechDefs();
  NC_SP_CHECK(defs.tracks.size() == 20U);

  const auto player_tracks = ListPlayerSelectableSpecialTracks(defs);
  NC_SP_CHECK(player_tracks.size() == 4U);

  // Scavs (7) never get a special tech track.
  NC_SP_CHECK(FindSpecialTrackForFaction(defs, 7) == nullptr);

  // Verify all 16 real territory factions have a 3-tier track.
  const std::vector<int32_t> kAll16Factions = {
      1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 20, 21, 22, 23, 43, 50};
  for (int32_t fid : kAll16Factions) {
    const auto* tr = FindSpecialTrackForFaction(defs, fid);
    NC_SP_CHECK(tr != nullptr);
    NC_SP_CHECK(!tr->player_selectable);
    for (int32_t ti = 1; ti <= 3; ++ti) {
      const auto* td = FindSpecialTier(*tr, ti);
      NC_SP_CHECK(td != nullptr);
      NC_SP_CHECK(td->tier == ti);
      NC_SP_CHECK(td->prereq_tier == ti + 2); // Tier 1->3, Tier 2->4, Tier 3->5
      NC_SP_CHECK(!td->capability_tag.empty());
      NC_SP_CHECK(!td->modifiers.empty());
    }
  }

  // Every faction starts at special_tech_tier = 0 (unresearched) on day 0.
  const auto ws_defs = db.BuildWorldSimDefs();
  WorldSimEngine engine(ws_defs);
  const auto st = db.BuildInitialWorldSimState(engine, 12345ULL, 0);
  for (const auto& ef : st.economy.factions) {
    NC_SP_CHECK(ef.special_tech_tier == 0);
    NC_SP_CHECK(ef.special_funded_tier == 0);
    NC_SP_CHECK(!ef.special_tech_unlocked);
    NC_SP_CHECK(!ef.research_focus_special);
    if (ef.faction_id == 7) {
      NC_SP_CHECK(ef.special_track_code.empty());
    }
  }
}

void TestFundingResearchModifiersAndNews(const std::string& world_db_path) {
  using namespace neon::sim;
  neon::store::WorldDb db;
  std::string err;
  NC_SP_CHECK(db.Open(world_db_path, true, err));

  const auto ws_defs = db.BuildWorldSimDefs();
  WorldSimEngine engine(ws_defs);
  auto st = db.BuildInitialWorldSimState(engine, 777ULL, 0);
  st.autonomous_ai_enabled = false;

  auto* mil = EconomyEngine::FindFaction(st.economy, 21); // Militech
  NC_SP_CHECK(mil != nullptr);
  NC_SP_CHECK(mil->special_track_code == "militech_centaur");

  // 1. Fails while prerequisite core category (weapons) < Tier 3.
  mil->tech_tier[0] = 2;
  mil->eddies = 500000;
  WorldSimStepResult ev;
  auto r_prereq = engine.FundNextSpecialTechTier(st, 21, 3600, ev);
  NC_SP_CHECK(!r_prereq.ok);

  // 2. Fails when Eddies insufficient even with prereq met.
  mil->tech_tier[0] = 3;
  mil->eddies = 10000;
  auto r_cash = engine.FundNextSpecialTechTier(st, 21, 3600, ev);
  NC_SP_CHECK(!r_cash.ok);

  // 3. Succeeds once Weapons >= 3 and Eddies >= 45000.
  mil->eddies = 200000;
  const double base_mil_mul = EvaluateModifier(
      ModifierTarget::PillarMilitaryStrength, 1.0,
      engine.BuildCombinedFactionModifiers(st, 21));

  auto r_fund = engine.FundNextSpecialTechTier(st, 21, 3600, ev);
  NC_SP_CHECK(r_fund.ok);
  NC_SP_CHECK(r_fund.tier == 1);
  NC_SP_CHECK(r_fund.eddies_spent == 45000);
  NC_SP_CHECK(mil->eddies == 155000);
  NC_SP_CHECK(mil->special_funded_tier == 1);
  NC_SP_CHECK(mil->research_focus_special);

  // 4. Advance one day with sufficient research -> unlocks Tier 1 + N54 headline + modifier boost!
  mil->research = 150.0;
  const size_t news_before = st.market.news_feed.size();
  auto day_ev = engine.AdvanceTime(st, 86400 + 3600);
  NC_SP_CHECK(mil->special_tech_tier == 1);
  NC_SP_CHECK(mil->special_tech_unlocked);
  NC_SP_CHECK(!mil->research_focus_special); // Auto-released until Tier 2 is funded
  NC_SP_CHECK(engine.Economy().HasSpecialCapability(st.economy, 21, "militech_exo_harness"));
  NC_SP_CHECK(!engine.Economy().HasSpecialCapability(st.economy, 21, "militech_centaur_power_armor"));

  const double boosted_mil_mul = EvaluateModifier(
      ModifierTarget::PillarMilitaryStrength, 1.0,
      engine.BuildCombinedFactionModifiers(st, 21));
  NC_SP_CHECK(boosted_mil_mul > base_mil_mul * 1.09);
  NC_SP_CHECK(st.market.news_feed.size() > news_before);

  // Scavs can never fund or focus special tech.
  auto r_scav = engine.FundNextSpecialTechTier(st, 7, 90000, ev);
  NC_SP_CHECK(!r_scav.ok);
  NC_SP_CHECK(!engine.SetResearchFocusSpecial(st, 7, true));
}

void TestPlayerOrgSelectionNoStealingAndCodecV2(const std::string& world_db_path) {
  using namespace neon::sim;
  neon::store::WorldDb db;
  std::string err;
  NC_SP_CHECK(db.Open(world_db_path, true, err));

  const auto ws_defs = db.BuildWorldSimDefs();
  WorldSimEngine engine(ws_defs);
  auto st = db.BuildInitialWorldSimState(engine, 999ULL, 0);
  st.autonomous_ai_enabled = false;

  // Add a player-founded org (faction_id = 1001) to EconomyState.
  FactionEconomy player_org;
  player_org.faction_id = 1001;
  player_org.eddies = 500000;
  player_org.tech_tier = {3, 3, 2, 2, 2};
  player_org.fielded_tier = player_org.tech_tier;
  st.economy.factions.push_back(player_org);

  // Cannot pick an AI faction's exclusive track.
  auto bad_pick = engine.AssignPlayerSpecialTechTrack(st, 1001, "militech_centaur");
  NC_SP_CHECK(!bad_pick.ok);

  // Can pick a curated player-org track once.
  auto good_pick = engine.AssignPlayerSpecialTechTrack(st, 1001, "player_apex_exo");
  NC_SP_CHECK(good_pick.ok);

  // Cannot overwrite once chosen.
  auto second_pick = engine.AssignPlayerSpecialTechTrack(st, 1001, "player_blackwall_ghost");
  NC_SP_CHECK(!second_pick.ok);

  // Fund Tier 1 and verify codec v2 round-trip preserves all 5 special tech fields.
  WorldSimStepResult ev;
  NC_SP_CHECK(engine.FundNextSpecialTechTier(st, 1001, 1000, ev).ok);
  auto* pf = EconomyEngine::FindFaction(st.economy, 1001);
  NC_SP_CHECK(pf != nullptr);
  pf->special_research_progress = 73.5;

  const auto blob = neon::store::EncodeWorldSimSnapshot(st);
  WorldSimState decoded;
  NC_SP_CHECK(neon::store::DecodeWorldSimSnapshot(blob, decoded));
  const auto* dpf = EconomyEngine::FindFactionConst(decoded.economy, 1001);
  NC_SP_CHECK(dpf != nullptr);
  NC_SP_CHECK(dpf->special_track_code == "player_apex_exo");
  NC_SP_CHECK(dpf->special_tech_tier == 0);
  NC_SP_CHECK(dpf->special_funded_tier == 1);
  NC_SP_CHECK(std::fabs(dpf->special_research_progress - 73.5) < 1e-6);
  NC_SP_CHECK(dpf->research_focus_special);

  // Strict NO TECH STEALING invariant: espionage StealResearch against Arasaka (with Special Tier 3)
  // never transfers Arasaka's special tech or capability tags to the thief.
  auto* arasaka = EconomyEngine::FindFaction(st.economy, 20);
  auto* vdb = EconomyEngine::FindFaction(st.economy, 5);
  NC_SP_CHECK(arasaka != nullptr && vdb != nullptr);
  arasaka->special_tech_tier = 3;
  arasaka->special_tech_unlocked = true;
  arasaka->tech_tier[1] = 4; // cyberware T4
  vdb->tech_tier[1] = 1;
  vdb->intel = 200.0;
  vdb->eddies = 200000;

  CovertOpRequest req;
  req.kind = CovertOpKind::StealResearch;
  req.sponsor_faction_id = 5;
  req.target_faction_id = 20;
  req.target_tech_category = TechCategory::Cyberware;
  req.contractor_tier = ContractorTier::Legend;
  req.in_world_player_contract = true;
  auto launch = engine.LaunchCovertOp(st, req, 2000, ev);
  NC_SP_CHECK(launch.ok);
  NC_SP_CHECK(engine.ResolveInWorldCovertOp(st, launch.op_id, true, false, 3000, ev));

  NC_SP_CHECK(vdb->special_track_code == "vdb_blackwall");
  NC_SP_CHECK(vdb->special_tech_tier == 0);
  NC_SP_CHECK(!engine.Economy().HasSpecialCapability(st.economy, 5, "arasaka_oni_exoskeleton"));
}

bool IsRoboticGarrisonRole(neon::sim::GarrisonRole role) {
  using neon::sim::GarrisonRole;
  switch (role) {
    case GarrisonRole::DroneRecon:
    case GarrisonRole::DroneCombat:
    case GarrisonRole::DroneGunship:
    case GarrisonRole::Mech:
    case GarrisonRole::Android:
      return true;
    default:
      return false;
  }
}

int32_t CountGarrisonRole(const neon::sim::GarrisonRoster& roster, neon::sim::GarrisonRole role) {
  int32_t count = 0;
  for (const auto& unit : roster.units) {
    if (unit.role == role) {
      ++count;
    }
  }
  return count;
}

std::unordered_set<std::string> ReadGarrisonTemplateRecordIds(const std::string& world_db_path) {
  const auto yaml_path =
      std::filesystem::path(world_db_path).parent_path().parent_path() /
      "src" / "r6" / "tweaks" / "NeonAscendancy" / "GarrisonTemplates.yaml";
  std::ifstream in(yaml_path);
  std::unordered_set<std::string> records;
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line[0] != '#' && line[0] != ' ' && line.back() == ':') {
      records.insert(line.substr(0, line.size() - 1));
    }
  }
  return records;
}

void TestDayZeroFactionTechTiers(const std::string& world_db_path) {
  using namespace neon::sim;
  neon::store::WorldDb db;
  std::string err;
  NC_SP_CHECK(db.Open(world_db_path, true, err));

  struct ExpectedTechRow {
    int32_t faction_id;
    const char* code;
    int32_t weapons;
    int32_t cyberware;
    int32_t vehicles;
    int32_t drugs;
    int32_t robotics;
  };

  // Canonical Day-0 tiers for the 16 node-holding territorial factions
  // (data/economy/faction_tech_start.json). Scavs stay street-tier; everyone
  // else keeps the tier-1 default.
  const std::array<ExpectedTechRow, 16> expected = {{
      {1, "maelstrom", 2, 2, 1, 1, 2},
      {2, "tyger_claws", 2, 2, 2, 2, 1},
      {3, "valentinos", 2, 2, 2, 2, 1},
      {4, "sixth_street", 2, 1, 2, 1, 1},
      {5, "voodoo_boys", 1, 3, 1, 1, 1},
      {6, "animals", 2, 2, 1, 2, 1},
      {7, "scavengers", 1, 1, 1, 1, 1},
      {8, "wraiths", 2, 1, 2, 1, 1},
      {9, "aldecaldos", 2, 1, 2, 1, 1},
      {10, "barghest", 3, 2, 3, 1, 2},
      {11, "the_mox", 2, 2, 1, 1, 1},
      {20, "arasaka", 3, 4, 3, 1, 3},
      {21, "militech", 4, 3, 4, 1, 4},
      {22, "kang_tao", 4, 2, 2, 1, 4},
      {23, "biotechnica", 2, 3, 2, 4, 3},
      {50, "ncpd", 3, 2, 3, 1, 2},
  }};

  for (const auto& row : expected) {
    const auto* faction = db.FindFaction(row.faction_id);
    NC_SP_CHECK(faction != nullptr);
    NC_SP_CHECK(faction->code == row.code);
    const auto tech = db.GetFactionStartingTech(row.faction_id);
    NC_SP_CHECK(tech.weapons_tier == row.weapons);
    NC_SP_CHECK(tech.cyberware_tier == row.cyberware);
    NC_SP_CHECK(tech.vehicles_tier == row.vehicles);
    NC_SP_CHECK(tech.drugs_tier == row.drugs);
    NC_SP_CHECK(tech.robotics_tier == row.robotics);
  }

  // Megacorps field their core specialties, not street-tier placeholder gear.
  const auto arasaka = db.GetFactionStartingTech(20);
  NC_SP_CHECK(arasaka.cyberware_tier == 4);  // netrunning/cyberware
  NC_SP_CHECK(arasaka.weapons_tier == 3 && arasaka.robotics_tier == 3 &&
              arasaka.vehicles_tier == 3);
  const auto militech = db.GetFactionStartingTech(21);
  NC_SP_CHECK(militech.weapons_tier == 4 && militech.robotics_tier == 4 &&
              militech.vehicles_tier == 4);
  NC_SP_CHECK(militech.cyberware_tier == 3);
  const auto kangtao = db.GetFactionStartingTech(22);
  NC_SP_CHECK(kangtao.weapons_tier == 4 && kangtao.robotics_tier == 4);
  const auto biotechnica = db.GetFactionStartingTech(23);
  NC_SP_CHECK(biotechnica.cyberware_tier == 3 && biotechnica.robotics_tier == 3);

  // Paramilitary/law factions sit between the corps and the street gangs.
  const auto barghest = db.GetFactionStartingTech(10);
  NC_SP_CHECK(barghest.weapons_tier == 3 && barghest.vehicles_tier == 3 &&
              barghest.robotics_tier == 2);
  const auto ncpd = db.GetFactionStartingTech(50);
  NC_SP_CHECK(ncpd.weapons_tier == 3 && ncpd.vehicles_tier == 3 &&
              ncpd.cyberware_tier == 2 && ncpd.robotics_tier == 2);

  // Gang strengths remain tier 1-2 (Voodoo Boys' netrunning is the documented
  // exception at cyberware tier 3).
  const auto voodoo = db.GetFactionStartingTech(5);
  NC_SP_CHECK(voodoo.cyberware_tier == 3);
  const auto maelstrom = db.GetFactionStartingTech(1);
  NC_SP_CHECK(maelstrom.weapons_tier == 2 && maelstrom.cyberware_tier == 2);
  const auto aldecaldos = db.GetFactionStartingTech(9);
  NC_SP_CHECK(aldecaldos.vehicles_tier == 2);
  const auto sixth_street = db.GetFactionStartingTech(4);
  NC_SP_CHECK(sixth_street.weapons_tier == 2);

  // Scavs never rise above street tier.
  const auto scavs = db.GetFactionStartingTech(7);
  NC_SP_CHECK(scavs.weapons_tier == 1 && scavs.cyberware_tier == 1 &&
              scavs.vehicles_tier == 1 && scavs.drugs_tier == 1 &&
              scavs.robotics_tier == 1);

  // Non-territorial factions keep the default tier-1 placeholder.
  const auto zetatech = db.GetFactionStartingTech(24);
  NC_SP_CHECK(zetatech.weapons_tier == 1 && zetatech.cyberware_tier == 1 &&
              zetatech.vehicles_tier == 1 && zetatech.drugs_tier == 1 &&
              zetatech.robotics_tier == 1);

  // The Day-0 WorldSimState the runtime starts from mirrors the static table.
  const auto ws_defs = db.BuildWorldSimDefs();
  WorldSimEngine engine(ws_defs);
  const auto state = db.BuildInitialWorldSimState(engine, 12345ULL, 0);
  for (const auto& row : expected) {
    const auto* faction = EconomyEngine::FindFactionConst(state.economy, row.faction_id);
    NC_SP_CHECK(faction != nullptr);
    NC_SP_CHECK(faction->tech_tier[0] == row.weapons);
    NC_SP_CHECK(faction->tech_tier[1] == row.cyberware);
    NC_SP_CHECK(faction->tech_tier[2] == row.vehicles);
    NC_SP_CHECK(faction->tech_tier[3] == row.drugs);
    NC_SP_CHECK(faction->tech_tier[4] == row.robotics);
    NC_SP_CHECK(faction->fielded_tier == faction->tech_tier);
  }
}

void TestDayZeroMegacorpRoboticGarrisons(const std::string& world_db_path) {
  using namespace neon::sim;
  neon::store::WorldDb db;
  std::string err;
  NC_SP_CHECK(db.Open(world_db_path, true, err));

  const auto records = ReadGarrisonTemplateRecordIds(world_db_path);
  NC_SP_CHECK(records.size() >= 432);

  auto verify_robot_records = [&](const GarrisonRoster& roster) {
    for (const auto& unit : roster.units) {
      if (IsRoboticGarrisonRole(unit.role)) {
        NC_SP_CHECK(records.contains(unit.record_id));
      }
    }
  };

  // Day-0 megacorps already field robotic security from their starting tech:
  // Arasaka/Biotechnica combat drones, Militech/Kang Tao mechs.
  const int32_t megacorps[] = {20, 21, 22, 23};
  for (int32_t faction_id : megacorps) {
    const auto tech = db.GetFactionStartingTech(faction_id);
    GarrisonSpec spec;
    spec.faction_id = faction_id;
    spec.weapons_tier = tech.weapons_tier;
    spec.cyberware_tier = tech.cyberware_tier;
    spec.robotics_tier = tech.robotics_tier;
    spec.size = NodeSize::Large;
    spec.type = NodeType::Military;
    spec.is_hq = true;
    spec.node_seed = static_cast<uint64_t>(faction_id) * 131ULL + 17ULL;

    const auto roster = BuildGarrisonRoster(spec);
    NC_SP_CHECK(roster.units.size() == static_cast<size_t>(roster.budget.total_security));
    verify_robot_records(roster);
    int32_t robots = 0;
    for (const auto& unit : roster.units) {
      if (IsRoboticGarrisonRole(unit.role)) {
        ++robots;
      }
    }
    NC_SP_CHECK(robots >= 1);
  }

  // Robotics ladder for every territorial faction: each tier fields the
  // verified drone/mech/android records from GarrisonTemplates.yaml.
  const std::vector<int32_t> kTerritorialFactions = {
      1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 20, 21, 22, 23, 50};
  for (int32_t faction_id : kTerritorialFactions) {
    for (int32_t tier = 2; tier <= 5; ++tier) {
      GarrisonSpec spec;
      spec.faction_id = faction_id;
      spec.weapons_tier = 3;
      spec.cyberware_tier = 3;
      spec.robotics_tier = tier;
      spec.size = NodeSize::Large;
      spec.type = NodeType::Military;
      spec.is_hq = true;
      spec.node_seed = static_cast<uint64_t>(faction_id) * 257ULL +
                       static_cast<uint64_t>(tier) * 31ULL;

      const auto roster = BuildGarrisonRoster(spec);
      verify_robot_records(roster);
      if (tier == 2) {
        NC_SP_CHECK(CountGarrisonRole(roster, GarrisonRole::DroneRecon) >= 1);
      } else if (tier == 3) {
        NC_SP_CHECK(CountGarrisonRole(roster, GarrisonRole::DroneCombat) >= 1);
      } else if (tier == 4) {
        NC_SP_CHECK(CountGarrisonRole(roster, GarrisonRole::Mech) >= 1);
        NC_SP_CHECK(CountGarrisonRole(roster, GarrisonRole::Android) == 0);
      } else {
        NC_SP_CHECK(CountGarrisonRole(roster, GarrisonRole::Mech) >= 1);
        NC_SP_CHECK(CountGarrisonRole(roster, GarrisonRole::DroneGunship) >= 1);
        NC_SP_CHECK(CountGarrisonRole(roster, GarrisonRole::Android) >= 1);
      }
    }
  }

  // Exoskeleton-capable factions field a mech on medium venues, not only on
  // large HQs (special-tech robotic tiers must show up in ordinary garrisons).
  GarrisonSpec medium;
  medium.faction_id = 21;  // Militech
  medium.weapons_tier = 4;
  medium.cyberware_tier = 3;
  medium.robotics_tier = 4;
  medium.size = NodeSize::Medium;
  medium.type = NodeType::Economy;
  medium.node_seed = 4242;
  const auto medium_roster = BuildGarrisonRoster(medium);
  verify_robot_records(medium_roster);
  NC_SP_CHECK(CountGarrisonRole(medium_roster, GarrisonRole::Mech) >= 1);
}

} // namespace

int RunSpecialTechTests(const std::string& world_db_path) {
  g_sp_failures = 0;
  TestWorldDbCatalogAndDayZeroInvariants(world_db_path);
  TestFundingResearchModifiersAndNews(world_db_path);
  TestPlayerOrgSelectionNoStealingAndCodecV2(world_db_path);
  TestDayZeroFactionTechTiers(world_db_path);
  TestDayZeroMegacorpRoboticGarrisons(world_db_path);
  return g_sp_failures;
}
