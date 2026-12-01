#include <cmath>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

#include "economy.hpp"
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

} // namespace

int RunSpecialTechTests(const std::string& world_db_path) {
  g_sp_failures = 0;
  TestWorldDbCatalogAndDayZeroInvariants(world_db_path);
  TestFundingResearchModifiersAndNews(world_db_path);
  TestPlayerOrgSelectionNoStealingAndCodecV2(world_db_path);
  return g_sp_failures;
}
