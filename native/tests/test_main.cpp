#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <unordered_set>
#include <vector>

#include "assault.hpp"
#include "era.hpp"
#include "garrison.hpp"
#include "people.hpp"
#include "sim.hpp"
#include "store.hpp"
#include "test_temp_dir.hpp"
#include "transit.hpp"

namespace {

int g_failures = 0;

#define NC_CHECK(expr)                                                               \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
      ++g_failures;                                                                  \
      return;                                                                        \
    }                                                                                \
  } while (0)

const neon::sim::TerritoryRuntime* FindTerr(const neon::sim::SimState& st, int32_t id) {
  for (const auto& t : st.territories) {
    if (t.sub_territory_id == id) return &t;
  }
  return nullptr;
}

void TestEraAndSanitizerPolicy() {
  // Disabled sanitizer never emits unlock or suppression flags.
  {
    neon::sim::EraFacts f;
    f.q001_done = 1;
    f.watson_prolog_lock = 1;
    const auto p = neon::sim::ComputeSanitizerPolicy(f, false);
    NC_CHECK(p.era == neon::sim::WorldEra::Act1PreHeist);
    NC_CHECK(!p.unlock_city && !p.unlock_act2_content && !p.suppress_campaign && !p.suppress_johnny);
  }

  // Enabled in Act 1 pre-Heist unlocks city & Act 2 content, suppresses campaign, skips Johnny.
  {
    neon::sim::EraFacts f;
    f.q001_done = 1;
    f.watson_prolog_lock = 1;
    const auto p = neon::sim::ComputeSanitizerPolicy(f, true);
    NC_CHECK(p.era == neon::sim::WorldEra::Act1PreHeist);
    NC_CHECK(p.unlock_city);
    NC_CHECK(p.unlock_act2_content);
    NC_CHECK(p.suppress_campaign);
    NC_CHECK(!p.suppress_johnny);
    const uint32_t mask = neon::sim::PackSanitizerPolicyMask(p);
    NC_CHECK((mask & 1U) != 0U);
    NC_CHECK((mask & 2U) != 0U);
    NC_CHECK((mask & 4U) != 0U);
    NC_CHECK((mask & 8U) == 0U);
    NC_CHECK(((mask >> 8U) & 0xFFU) == static_cast<uint32_t>(neon::sim::WorldEra::Act1PreHeist));
  }

  // PLStandalone via packed bitmask.
  {
    const uint32_t bits = (1U << 0U) | (1U << 7U) | (1U << 15U); // ep1_standalone + side_content + unlock
    const auto f = neon::sim::UnpackEraFactsMask(bits);
    const auto p = neon::sim::ComputeSanitizerPolicy(f, true);
    NC_CHECK(p.era == neon::sim::WorldEra::PLStandalone);
    NC_CHECK(!p.unlock_city); // already unlocked
    NC_CHECK(!p.unlock_act2_content); // side content already active
    NC_CHECK(p.suppress_campaign);
    NC_CHECK(p.suppress_johnny);
  }

  // Clean-slate boot (Watson open + side content with zero story progress) is
  // its own era: campaign suppressed, Johnny suppression off, no unlock flags.
  {
    neon::sim::EraFacts f;
    f.watson_prolog_unlock = 1;
    f.q101_enable_side_content = 1;
    const auto p = neon::sim::ComputeSanitizerPolicy(f, true);
    NC_CHECK(p.era == neon::sim::WorldEra::CleanSlate);
    NC_CHECK(!p.unlock_city);
    NC_CHECK(!p.unlock_act2_content);
    NC_CHECK(p.suppress_campaign);
    NC_CHECK(!p.suppress_johnny);
    const uint32_t mask = neon::sim::PackSanitizerPolicyMask(p);
    NC_CHECK(((mask >> 8U) & 0xFFU) == static_cast<uint32_t>(neon::sim::WorldEra::CleanSlate));
    NC_CHECK(!strcmp(neon::sim::WorldEraName(neon::sim::WorldEra::CleanSlate), "Clean Slate"));
  }

  // CleanSlate via packed bitmask (bits 7 + 15 only).
  {
    const uint32_t bits = (1U << 7U) | (1U << 15U); // side_content + unlock, no story bits
    const auto f = neon::sim::UnpackEraFactsMask(bits);
    NC_CHECK(neon::sim::ClassifyWorldEra(f) == neon::sim::WorldEra::CleanSlate);
  }

  // A sanitized vanilla save (q001_done) with the same unlock facts is NOT
  // CleanSlate: story progress exists, so Interlude classification is kept.
  {
    neon::sim::EraFacts f;
    f.q001_done = 1;
    f.watson_prolog_unlock = 1;
    f.q101_enable_side_content = 1;
    const auto p = neon::sim::ComputeSanitizerPolicy(f, true);
    NC_CHECK(p.era == neon::sim::WorldEra::Interlude);
    NC_CHECK(p.suppress_johnny);
  }

  // Raid combatant filter must reject civilians, crowds, vendors, and Unaffiliated/Unknown.
  NC_CHECK(!neon::sim::SimEngine::IsValidRaidCombatant(true, false, false, true, 34));
  NC_CHECK(!neon::sim::SimEngine::IsValidRaidCombatant(false, true, false, true, 34));
  NC_CHECK(!neon::sim::SimEngine::IsValidRaidCombatant(false, false, true, true, 34));
  NC_CHECK(!neon::sim::SimEngine::IsValidRaidCombatant(false, false, false, true, 7));  // Civilian
  NC_CHECK(!neon::sim::SimEngine::IsValidRaidCombatant(false, false, false, true, 30)); // Unaffiliated
  NC_CHECK(!neon::sim::SimEngine::IsValidRaidCombatant(false, false, false, true, 32)); // Unknown
  NC_CHECK(neon::sim::SimEngine::IsValidRaidCombatant(false, false, false, true, 34));  // VoodooBoys
  NC_CHECK(neon::sim::SimEngine::IsValidRaidCombatant(false, false, false, false, 4));  // Barghest

  // Values > 1 (e.g. q101_enable_side_content = 2) classify identically to > 0.
  {
    neon::sim::EraFacts f;
    f.q005_done = 1;
    f.q101_enable_side_content = 2;
    f.watson_prolog_unlock = 1;
    const auto p = neon::sim::ComputeSanitizerPolicy(f, true);
    NC_CHECK(p.era == neon::sim::WorldEra::Act2);
    NC_CHECK(p.suppress_johnny);
  }

  // Safe-zone allowlist: only V's apartments, stores, and ripperdocs remain safe zones.
  {
    using neon::sim::ClassifySafeSanctuaryVariant;
    using neon::sim::IsAllowedSafeZone;
    using neon::sim::SafeSanctuaryKind;
    using neon::sim::SafeSanctuaryZone;

    // Variant classification
    NC_CHECK(ClassifySafeSanctuaryVariant(10) == SafeSanctuaryKind::PlayerApartment);   // Apartment
    NC_CHECK(ClassifySafeSanctuaryVariant(125) == SafeSanctuaryKind::PlayerApartment);  // ApartmentToPurchase
    NC_CHECK(ClassifySafeSanctuaryVariant(106) == SafeSanctuaryKind::StoreOrRipperdoc); // Ripperdoc
    NC_CHECK(ClassifySafeSanctuaryVariant(100) == SafeSanctuaryKind::StoreOrRipperdoc); // Guns
    NC_CHECK(ClassifySafeSanctuaryVariant(96) == SafeSanctuaryKind::StoreOrRipperdoc);  // Clothes
    NC_CHECK(ClassifySafeSanctuaryVariant(102) == SafeSanctuaryKind::StoreOrRipperdoc); // Meds
    NC_CHECK(ClassifySafeSanctuaryVariant(103) == SafeSanctuaryKind::StoreOrRipperdoc); // Melee
    NC_CHECK(ClassifySafeSanctuaryVariant(104) == SafeSanctuaryKind::StoreOrRipperdoc); // Netrunner
    NC_CHECK(ClassifySafeSanctuaryVariant(101) == SafeSanctuaryKind::StoreOrRipperdoc); // Junk
    NC_CHECK(ClassifySafeSanctuaryVariant(135) == SafeSanctuaryKind::StoreOrRipperdoc); // BlackMarket
    NC_CHECK(ClassifySafeSanctuaryVariant(143) == SafeSanctuaryKind::StoreOrRipperdoc); // Glamdoc
    NC_CHECK(ClassifySafeSanctuaryVariant(95) == SafeSanctuaryKind::None);              // Bar (not store)
    NC_CHECK(ClassifySafeSanctuaryVariant(98) == SafeSanctuaryKind::None);              // DropPoint
    NC_CHECK(ClassifySafeSanctuaryVariant(99) == SafeSanctuaryKind::None);              // Food stall
    NC_CHECK(ClassifySafeSanctuaryVariant(25) == SafeSanctuaryKind::None);              // DefaultQuest

    std::vector<SafeSanctuaryZone> dynamic_zones = {
        {SafeSanctuaryKind::PlayerApartment, -2100.0, -2550.0, 45.0},   // Dynamic Dogtown apartment pin
        {SafeSanctuaryKind::StoreOrRipperdoc, -1549.0, 1188.0, 18.0},   // Viktor's clinic ripperdoc
        {SafeSanctuaryKind::StoreOrRipperdoc, -1700.0, -1835.0, 60.0},  // Nearby Coastview melee shop (~50m away)
    };

    // Static fallback apartments (even with empty dynamic list).
    const std::vector<SafeSanctuaryZone> empty_zones;
    NC_CHECK(IsAllowedSafeZone(-1381.758, 1271.708, 123.065, empty_zones)); // H10
    NC_CHECK(IsAllowedSafeZone(-1505.056, 2231.156, 22.200, empty_zones));  // Northside
    NC_CHECK(IsAllowedSafeZone(-785.577, 977.945, 28.210, empty_zones));    // Japantown
    NC_CHECK(IsAllowedSafeZone(-1520.291, -976.132, 86.803, empty_zones));  // The Glen
    NC_CHECK(IsAllowedSafeZone(-1609.054, 356.505, 49.236, empty_zones));   // Corpo Plaza
    // Wrong floor below H10 apartment must NOT be safe.
    NC_CHECK(!IsAllowedSafeZone(-1381.758, 1271.708, 100.0, empty_zones));

    // Dynamic apartment & store/ripperdoc pins.
    NC_CHECK(IsAllowedSafeZone(-2110.0, -2540.0, 46.0, dynamic_zones));     // Inside Dogtown apartment
    NC_CHECK(IsAllowedSafeZone(-1545.0, 1192.0, 19.5, dynamic_zones));      // Inside Viktor's clinic
    NC_CHECK(!IsAllowedSafeZone(-1545.0, 1192.0, 30.0, dynamic_zones));     // Floor above clinic (|dz|=12 > 6)
    NC_CHECK(!IsAllowedSafeZone(-1520.0, 1188.0, 18.0, dynamic_zones));     // 29m outside clinic

    // Coastview plaza safe area from playtest must NOT be a safe zone even with a shop 50m away.
    NC_CHECK(!IsAllowedSafeZone(-1750.597, -1835.524, 60.889, dynamic_zones));

    // Vanilla mappin suppression allow/deny policy.
    NC_CHECK(neon::sim::IsSuppressedVanillaMappinVariant(25));   // DefaultQuest
    NC_CHECK(neon::sim::IsSuppressedVanillaMappinVariant(49));   // ExclamationMark
    NC_CHECK(neon::sim::IsSuppressedVanillaMappinVariant(52));   // Fixer
    NC_CHECK(neon::sim::IsSuppressedVanillaMappinVariant(87));   // QuestGiver
    NC_CHECK(neon::sim::IsSuppressedVanillaMappinVariant(126));  // NCPDGig
    NC_CHECK(neon::sim::IsSuppressedVanillaMappinVariant(133));  // WorldEncounter
    NC_CHECK(!neon::sim::IsSuppressedVanillaMappinVariant(10));  // Apartment (kept)
    NC_CHECK(!neon::sim::IsSuppressedVanillaMappinVariant(51));  // FastTravel (kept)
    NC_CHECK(!neon::sim::IsSuppressedVanillaMappinVariant(98));  // DropPoint (kept)
    NC_CHECK(!neon::sim::IsSuppressedVanillaMappinVariant(106)); // Ripperdoc (kept)
    NC_CHECK(!neon::sim::IsSuppressedVanillaMappinVariant(100)); // Gun store (kept)
  }
}

void TestWorldDbAndSpatialLookups(const std::string& world_db_path) {
  neon::store::WorldDb world;
  std::string err;
  NC_CHECK(world.Open(world_db_path, true, err));
  NC_CHECK(!world.ContentHash().empty());
  NC_CHECK(world.Factions().size() >= 30);
  NC_CHECK(world.Districts().size() == 9);
  NC_CHECK(world.SubTerritories().size() == 96);
  // Only active control centers load; only their sub-territories enter the sim.
  NC_CHECK(!world.ControlCenters().empty());
  NC_CHECK(world.ControlCenters().size() <= world.SubTerritories().size());
  NC_CHECK(world.BuildTerritoryDefs().size() == world.ControlCenters().size());
  const auto* morro = world.FindDistrict(9);
  NC_CHECK(morro != nullptr && morro->code == "morro_rock");

  // Dormant sub-territories are invisible to the runtime spatial grid.
  for (const auto& st : world.SubTerritories()) {
    if (world.FindControlCenterBySubTerritory(st.sub_territory_id) == nullptr) {
      NC_CHECK(world.LookupSubTerritoryAt(st.centroid_x, st.centroid_y) != st.sub_territory_id);
    }
  }

  // Headquarters: at most one per faction, each tied to a known faction.
  {
    std::unordered_set<int32_t> hq_factions;
    for (const auto& hq : world.FactionHeadquarters()) {
      NC_CHECK(world.FindFaction(hq.faction_id) != nullptr);
      NC_CHECK(hq_factions.insert(hq.faction_id).second);
    }
  }

  // Color parsing & metadata lookup.
  NC_CHECK(neon::store::WorldDb::ParseHexColorRgba("#D92626CC") == 0xD92626CCU);
  NC_CHECK(neon::store::WorldDb::ParseHexColorRgba("#00F0FF") == 0x00F0FFFFU);
  const auto* maelstrom = world.FindFaction(1);
  NC_CHECK(maelstrom != nullptr && maelstrom->code == "maelstrom");
  NC_CHECK(maelstrom->color_rgba_packed != 0U);

  // Every control center resolves via O(1) RAM cell grid and metadata maps.
  for (const auto& cc : world.ControlCenters()) {
    const int32_t resolved = world.LookupSubTerritoryAt(cc.x, cc.y);
    NC_CHECK(resolved == cc.sub_territory_id);
    const auto* st = world.FindSubTerritory(cc.sub_territory_id);
    NC_CHECK(st != nullptr);
    NC_CHECK(world.FindDistrict(st->district_id) != nullptr);
    NC_CHECK(world.FindControlCenterBySubTerritory(cc.sub_territory_id) != nullptr);
  }

  // Verified live PLStandalone Coastview position (-1750.6, -1835.5) resolves cleanly.
  const int32_t coastview_st = world.FindNearestSubTerritory(-1750.597, -1835.524);
  NC_CHECK(coastview_st > 0);
  const auto* coastview_def = world.FindSubTerritory(coastview_st);
  NC_CHECK(coastview_def != nullptr);

  // R-Tree spatial prefilter + 3D check finds real spawns near most active control centers.
  size_t centers_with_spawns = 0;
  for (const auto& cc : world.ControlCenters()) {
    const auto nearby = world.QuerySpawnPointsNear(cc.x, cc.y, cc.z, 250.0);
    if (!nearby.empty()) {
      ++centers_with_spawns;
    }
  }
  NC_CHECK(centers_with_spawns * 2 >= world.ControlCenters().size());

  // Road graph boot-load, chunk R-Tree prefilter, snapping, and cross-district A* routing.
  NC_CHECK(world.RoadChunks().size() >= 1000);
  NC_CHECK(world.RoadNodes().size() >= 25000);
  NC_CHECK(world.RoadEdgeCount() >= 40000);

  // Every faction HQ snaps cleanly onto the strongly connected road graph.
  for (const auto& hq : world.FactionHeadquarters()) {
    const int32_t nid = world.FindNearestRoadNode(hq.x, hq.y, hq.z, 500.0);
    NC_CHECK(nid > 0);
    const auto* rn = world.FindRoadNode(nid);
    NC_CHECK(rn != nullptr);
    NC_CHECK(world.FindRoadChunk(rn->chunk_id) != nullptr);
  }

  // SQLite road_chunk_rtree query returns chunks near Corpo Plaza.
  NC_CHECK(!world.QueryRoadChunksNear(-1609.0, 356.0, 400.0).empty());

  // Cross-district bidirectional A* routes: Watson <-> Santo Domingo, Heywood <-> Dogtown,
  // and City Center <-> Badlands must all resolve with realistic driving distances.
  {
    const auto watson_to_sd = world.FindRoadPathBetween(
        -1381.8, 1271.7, 25.0,    // Watson (H10 area)
        -150.0, -1950.0, 10.0);   // Santo Domingo (Rancho Coronado)
    NC_CHECK(watson_to_sd.found);
    NC_CHECK(watson_to_sd.waypoints.size() >= 10);
    NC_CHECK(watson_to_sd.total_length_m > 3000.0 && watson_to_sd.total_length_m < 12000.0);
    NC_CHECK(watson_to_sd.estimated_seconds > 150.0);

    const auto sd_to_watson = world.FindRoadPathBetween(
        -150.0, -1950.0, 10.0,
        -1381.8, 1271.7, 25.0);
    NC_CHECK(sd_to_watson.found);
    NC_CHECK(sd_to_watson.total_length_m > 3000.0);

    // Heywood <-> Dogtown interior (verifies Dogtown checkpoint connectivity!)
    const auto heywood_to_dt = world.FindRoadPathBetween(
        -1520.0, -976.0, 25.0,    // Heywood (The Glen)
        -2134.3, -2692.7, 78.6);  // Dogtown (Luxor Heights)
    NC_CHECK(heywood_to_dt.found);
    NC_CHECK(heywood_to_dt.total_length_m > 1500.0 && heywood_to_dt.total_length_m < 10000.0);

    const auto dt_to_heywood = world.FindRoadPathBetween(
        -2134.3, -2692.7, 78.6,
        -1520.0, -976.0, 25.0);
    NC_CHECK(dt_to_heywood.found);
    NC_CHECK(dt_to_heywood.total_length_m > 1500.0);

    // City Center <-> Badlands
    const auto cc_to_badlands = world.FindRoadPathBetween(
        -1609.0, 356.5, 25.0,     // City Center
        3003.6, -2394.3, 118.5);  // Badlands (Wraith Compound area)
    NC_CHECK(cc_to_badlands.found);
    NC_CHECK(cc_to_badlands.total_length_m > 5000.0);
  }
}

void TestCausalSimAndSaveBranching(const std::string& world_db_path) {
  neon::store::WorldDb world;
  std::string err;
  NC_CHECK(world.Open(world_db_path, true, err));
  neon::sim::SimEngine engine(world.BuildTerritoryDefs());

  neon::test::ScopedTempDir tmp_dir;
  NC_CHECK(tmp_dir.Ok());
  const auto tmp_db = tmp_dir.Path("neon_test_pt.db");

  const int32_t home_st = world.ControlCenters()[0].sub_territory_id;
  const int32_t rival_st = world.ControlCenters()[1].sub_territory_id;
  const int32_t rival_cc = world.ControlCenters()[1].control_center_id;
  const int32_t rival_orig_owner = world.FindSubTerritory(rival_st)->initial_owner_faction_id;

  // 1. Fresh playthrough creation -> revision 0.
  neon::sim::SimState state;
  neon::store::PlaythroughDb pt;
  auto begin = pt.SessionBegin(tmp_db, world, 0, 0x11223344U, 0x55667788U, 0, 1000, state);
  NC_CHECK(begin.status == neon::store::SessionStatus::Created);
  NC_CHECK(begin.durable_revision == 0);
  NC_CHECK(state.territories.size() == world.ControlCenters().size());
  NC_CHECK(neon::sim::SimEngine::ResolvePauseMenuAction(state, false) ==
           neon::sim::PauseMenuAction::ActivateAscendancy);
  NC_CHECK(neon::sim::SimEngine::ResolvePauseMenuAction(state, true) ==
           neon::sim::PauseMenuAction::FoundGangHere);

  // 2. Found gang at home sub-territory -> commit rev 1.
  auto r_found = engine.FoundGang(state, "Neon Vipers", home_st, 1100);
  NC_CHECK(r_found.ok);
  const int32_t rev_after_found = pt.CommitState(state, r_found.emitted, false, err);
  NC_CHECK(rev_after_found == 1);
  const int64_t income_one = engine.ComputeCycleIncome(state, neon::sim::kPlayerFactionIdBase);
  NC_CHECK(income_one > 0);
  NC_CHECK(neon::sim::SimEngine::ResolvePauseMenuAction(state, true) ==
           neon::sim::PauseMenuAction::LaunchRivalRaid);

  // Nearest rival from home control center must not return home_st.
  const auto* home_cc = world.FindControlCenterBySubTerritory(home_st);
  NC_CHECK(home_cc != nullptr);
  const int32_t nearest_rival = world.FindNearestRivalSubTerritory(
      home_cc->x, home_cc->y, neon::sim::kPlayerFactionIdBase, state.territories);
  NC_CHECK(nearest_rival > 0 && nearest_rival != home_st);

  // 3. Offer combat mission (3 kills required) against rival sub-territory -> commit rev 2.
  auto r_offer = engine.OfferCombatMission(state, rival_st, rival_cc, 2500, 1200, 3);
  NC_CHECK(r_offer.ok);
  NC_CHECK(state.missions.size() == 1);
  NC_CHECK(neon::sim::SimEngine::ResolvePauseMenuAction(state, true) ==
           neon::sim::PauseMenuAction::ShowStatus);
  const int32_t mission_id = state.missions[0].mission_id;
  const int32_t rev_after_offer = pt.CommitState(state, r_offer.emitted, false, err);
  NC_CHECK(rev_after_offer == 2);

  // 4. Record kills 1 and 2 (must not flip yet); verify kill progress round-trips across snapshot!
  auto r_k1 = engine.RecordMissionKill(state, mission_id, 1300);
  NC_CHECK(r_k1.ok && r_k1.payout_eddies == 0);
  auto r_k2 = engine.RecordMissionKill(state, mission_id, 1400);
  NC_CHECK(r_k2.ok && r_k2.payout_eddies == 0);
  NC_CHECK(FindTerr(state, rival_st)->owner_faction_id == rival_orig_owner);
  {
    const auto snap = neon::store::PlaythroughDb::EncodeFullSnapshot(state);
    neon::sim::SimState decoded;
    NC_CHECK(neon::store::PlaythroughDb::DecodeFullSnapshot(snap, decoded));
    NC_CHECK(decoded.missions.size() == 1);
    NC_CHECK(decoded.missions[0].kills_done == 2 && decoded.missions[0].kills_required == 3);
  }

  // 5. Final kill (3/3) -> automatic completion, immediate flip, reward -> commit rev 3.
  auto r_k3 = engine.RecordMissionKill(state, mission_id, 1500);
  NC_CHECK(r_k3.ok);
  NC_CHECK(r_k3.payout_eddies == 2500);
  NC_CHECK(FindTerr(state, rival_st)->owner_faction_id == neon::sim::kPlayerFactionIdBase);
  NC_CHECK(neon::sim::SimEngine::FindActiveCombatMissionConst(state) == nullptr);
  const int64_t income_two = engine.ComputeCycleIncome(state, neon::sim::kPlayerFactionIdBase);
  NC_CHECK(income_two > income_one);
  const int32_t rev_after_flip = pt.CommitState(state, r_k3.emitted, false, err);
  NC_CHECK(rev_after_flip == 3);

  // 6. Advance 2 in-game days -> settles 2 cycles of income -> commit rev 4.
  auto r_time = engine.AdvanceTime(state, 1000 + 2 * neon::sim::kDefaultCycleSeconds);
  NC_CHECK(r_time.ok);
  NC_CHECK(r_time.payout_eddies == 2 * income_two);
  const int32_t rev_after_time = pt.CommitState(state, r_time.emitted, false, err);
  NC_CHECK(rev_after_time == 4);
  NC_CHECK(pt.Close(true));

  // 7. Save-branching / reload test: reload older save at rev 1 (before mission/flip).
  neon::sim::SimState restored_r1;
  auto r_load1 = pt.SessionBegin(
      tmp_db, world, neon::store::PlaythroughDb::kSchemaVersion,
      0x11223344U, 0x55667788U, rev_after_found, 1100, restored_r1);
  NC_CHECK(r_load1.status == neon::store::SessionStatus::Restored);
  NC_CHECK(r_load1.durable_revision == 5); // forked at max(4, 1) + 1
  NC_CHECK(restored_r1.orgs.size() == 1);
  NC_CHECK(restored_r1.orgs[0].display_name == "Neon Vipers");
  NC_CHECK(restored_r1.missions.empty());
  NC_CHECK(FindTerr(restored_r1, rival_st)->owner_faction_id == rival_orig_owner);

  // Advance on the forked branch -> rev 6 (must not clobber old rev 3).
  auto r_fork_time = engine.AdvanceTime(restored_r1, 1000 + neon::sim::kDefaultCycleSeconds);
  NC_CHECK(r_fork_time.ok);
  NC_CHECK(r_fork_time.payout_eddies == income_one);
  NC_CHECK(pt.CommitState(restored_r1, r_fork_time.emitted, false, err) == 6);
  NC_CHECK(pt.Close(true));

  // Reload the other manual save at rev 3 (post-flip branch) -> still intact!
  neon::sim::SimState restored_r3;
  auto r_load3 = pt.SessionBegin(
      tmp_db, world, neon::store::PlaythroughDb::kSchemaVersion,
      0x11223344U, 0x55667788U, rev_after_flip, 1500, restored_r3);
  NC_CHECK(r_load3.status == neon::store::SessionStatus::Restored);
  NC_CHECK(r_load3.durable_revision == 7);
  NC_CHECK(FindTerr(restored_r3, rival_st)->owner_faction_id == neon::sim::kPlayerFactionIdBase);
  NC_CHECK(restored_r3.orgs[0].treasury_eddies == 2500);
  NC_CHECK(pt.Close(true));

  // Reload an older manual save at rev 0 (pre-gang founding) -> must restore rev 0, NOT max_rev!
  neon::sim::SimState restored_r0;
  auto r_load0 = pt.SessionBegin(
      tmp_db, world, neon::store::PlaythroughDb::kSchemaVersion,
      0x11223344U, 0x55667788U, 0, 1000, restored_r0);
  NC_CHECK(r_load0.status == neon::store::SessionStatus::Restored);
  NC_CHECK(r_load0.durable_revision == 8);
  NC_CHECK(restored_r0.orgs.empty());
  NC_CHECK(restored_r0.missions.empty());
  NC_CHECK(FindTerr(restored_r0, rival_st)->owner_faction_id == rival_orig_owner);

  // 8. Prune checkpoints aggressively: pinned revisions (1, 3) must remain restorable.
  NC_CHECK(pt.PruneCheckpoints(1024, err));
  NC_CHECK(pt.Close(true));
  neon::sim::SimState restored_pinned;
  auto r_pin = pt.SessionBegin(
      tmp_db, world, neon::store::PlaythroughDb::kSchemaVersion,
      0x11223344U, 0x55667788U, rev_after_found, 1100, restored_pinned);
  NC_CHECK(r_pin.status == neon::store::SessionStatus::Restored);
  NC_CHECK(FindTerr(restored_pinned, rival_st)->owner_faction_id == rival_orig_owner);
  NC_CHECK(pt.Close(true));

  // 9. Future schema guard: downgrade refuses mutation cleanly.
  neon::sim::SimState future_state;
  auto r_future = pt.SessionBegin(tmp_db, world, 99, 0x11223344U, 0x55667788U, 1, 1100, future_state);
  NC_CHECK(r_future.status == neon::store::SessionStatus::ReadOnlyFutureSchema);
  NC_CHECK(pt.IsReadOnlyFallback());

  // 10. Snapshot codec rejects corrupted CRC32.
  auto blob = neon::store::PlaythroughDb::EncodeFullSnapshot(restored_r3);
  NC_CHECK(!blob.empty());
  blob[blob.size() / 2] ^= 0xFFU;
  neon::sim::SimState bad;
  NC_CHECK(!neon::store::PlaythroughDb::DecodeFullSnapshot(blob, bad));

  // 11. Formatting helpers produce non-empty UI text.
  const std::string tip = neon::sim::SimEngine::FormatTerritoryTooltipDesc(
      "Pacifica", "Barghest", 450, false, true, 2, 3);
  NC_CHECK(tip.find("ACTIVE RAID: 2/3") != std::string::npos);
  const std::string status = engine.FormatStatusSummary(restored_r3, "");
  NC_CHECK(status.find("Neon Vipers") != std::string::npos);
}

void TestGarrisonRosterAndPowerLevel(const std::string& world_db_path) {
  using namespace neon::sim;

  // 1. Gear bracket mapping across tiers 1..5 (plus out-of-range clamping).
  NC_CHECK(ComputeGearBracket(0) == GearBracket::Low);
  NC_CHECK(ComputeGearBracket(1) == GearBracket::Low);
  NC_CHECK(ComputeGearBracket(2) == GearBracket::Low);
  NC_CHECK(ComputeGearBracket(3) == GearBracket::Mid);
  NC_CHECK(ComputeGearBracket(4) == GearBracket::High);
  NC_CHECK(ComputeGearBracket(5) == GearBracket::High);
  NC_CHECK(ComputeGearBracket(9) == GearBracket::High);

  // 2. PowerLevel de-scaling formula: FactionTierBase + RarityOffset + SizeOffset clamped [10, 65].
  NC_CHECK(ComputePowerLevel(1, UnitRarity::Normal, NodeSize::Small) == 14);
  NC_CHECK(ComputePowerLevel(1, UnitRarity::Specialist, NodeSize::Small) == 17);
  NC_CHECK(ComputePowerLevel(1, UnitRarity::Elite, NodeSize::Small) == 20);
  NC_CHECK(ComputePowerLevel(2, UnitRarity::Normal, NodeSize::Medium) == 24);
  NC_CHECK(ComputePowerLevel(3, UnitRarity::Boss, NodeSize::Medium) == 44);
  NC_CHECK(ComputePowerLevel(4, UnitRarity::Elite, NodeSize::Large) == 55);
  NC_CHECK(ComputePowerLevel(5, UnitRarity::Specialist, NodeSize::Large) == 62);
  NC_CHECK(ComputePowerLevel(5, UnitRarity::Boss, NodeSize::Large) == 65);      // 54+10+5=69 -> clamp 65
  NC_CHECK(ComputePowerLevel(5, UnitRarity::Boss, NodeSize::VeryLarge) == 65);  // 54+10+8=72 -> clamp 65

  // 3. Boss tier & node influence rules.
  {
    const auto s = ResolveBossTier(NodeSize::Small);
    NC_CHECK(s.primary_boss_rarity == UnitRarity::Elite && s.boss_guard_elites == 0 && s.max_sub_lt_count == 0);
    const auto m = ResolveBossTier(NodeSize::Medium);
    NC_CHECK(m.primary_boss_rarity == UnitRarity::Boss && m.boss_guard_elites == 0 && m.max_sub_lt_count == 0);
    const auto l = ResolveBossTier(NodeSize::Large);
    NC_CHECK(l.primary_boss_rarity == UnitRarity::Boss && l.boss_guard_elites == 2 && l.max_sub_lt_count == 0);
    const auto vl = ResolveBossTier(NodeSize::VeryLarge);
    NC_CHECK(vl.primary_boss_rarity == UnitRarity::Boss && vl.boss_guard_elites == 2 &&
             vl.min_sub_lt_count == 1 && vl.max_sub_lt_count == 1 && vl.zone_count >= 2);

    NC_CHECK(ComputeNodeInfluence(NodeSize::Small, false) == 1);
    NC_CHECK(ComputeNodeInfluence(NodeSize::Medium, false) == 2);
    NC_CHECK(ComputeNodeInfluence(NodeSize::Large, false) == 3);
    NC_CHECK(ComputeNodeInfluence(NodeSize::VeryLarge, false) == 5);
    NC_CHECK(ComputeNodeInfluence(NodeSize::Small, true) == 5);
    NC_CHECK(ComputeNodeInfluence(NodeSize::Medium, true) == 5);
  }

  // 4. Exhaustive size x type x seed invariant check against §1 fixed-headcount table (L20 / C13).
  struct ExpectedRow {
    NodeSize size;
    int32_t min_tot, max_tot;
    int32_t min_net, max_net;
    int32_t min_spec, max_spec;
    int32_t min_g, max_g;
    int32_t min_boss, max_boss;
  };
  const ExpectedRow rows[] = {
      {NodeSize::Small, 8, 8, 1, 1, 1, 2, 4, 5, 1, 1},
      {NodeSize::Medium, 16, 16, 1, 2, 3, 4, 8, 10, 1, 1},
      {NodeSize::Large, 24, 24, 2, 3, 5, 6, 13, 15, 1, 1},
      {NodeSize::VeryLarge, 32, 32, 3, 4, 7, 9, 16, 19, 2, 2},
  };
  const NodeType types[] = {NodeType::Economy, NodeType::Espionage, NodeType::Tech, NodeType::Military};

  for (const auto& r : rows) {
    int32_t military_spec_sum = 0;
    int32_t economy_spec_sum = 0;
    int32_t military_patrol_sum = 0;
    int32_t economy_patrol_sum = 0;
    for (NodeType t : types) {
      for (uint64_t seed = 1; seed <= 25; ++seed) {
        const auto b = ComputeGarrisonBudget(r.size, t, seed);
        NC_CHECK(b.total_security == r.min_tot && b.total_security == r.max_tot);
        NC_CHECK(b.netrunners >= 1);  // Hard rule: always >= 1 Netrunner.
        NC_CHECK(b.netrunners >= r.min_net && b.netrunners <= r.max_net);
        NC_CHECK(b.SpecialistsAndElites() >= r.min_spec && b.SpecialistsAndElites() <= r.max_spec);
        NC_CHECK(b.RankAndFileGuards() >= r.min_g && b.RankAndFileGuards() <= r.max_g);
        NC_CHECK(b.TotalBosses() >= r.min_boss && b.TotalBosses() <= r.max_boss);
        NC_CHECK(b.TotalBosses() + b.netrunners + b.SpecialistsAndElites() + b.RankAndFileGuards() ==
                 b.total_security);
        NC_CHECK(b.post_units + b.patrol_units + b.TotalBosses() == b.total_security);
        NC_CHECK(b.netrunner_intel_bonus == b.netrunners);

        if (t == NodeType::Espionage) {
          NC_CHECK(b.netrunners == r.max_net);
          NC_CHECK(b.heavies == 0);
        }
        if (t == NodeType::Economy) {
          NC_CHECK(b.civilian_crowd_target > 0);
          economy_spec_sum += b.SpecialistsAndElites();
          economy_patrol_sum += b.patrol_units;
        } else {
          NC_CHECK(b.civilian_crowd_target == 0);
        }
        if (t == NodeType::Military) {
          military_spec_sum += b.SpecialistsAndElites();
          military_patrol_sum += b.patrol_units;
        }
      }
    }
    // Under L20 fixed headcounts, node type shifts role mix: Military fields more specialists/patrols than Economy.
    NC_CHECK(military_spec_sum >= economy_spec_sum);
    NC_CHECK(military_patrol_sum >= economy_patrol_sum);
  }

  // D1: exact fixed totals 8/16/24/32 across every NodeType at strength_ratio = 1.0.
  {
    const struct {
      NodeSize size;
      int32_t total;
    } fixed[] = {
        {NodeSize::Small, 8},
        {NodeSize::Medium, 16},
        {NodeSize::Large, 24},
        {NodeSize::VeryLarge, 32},
    };
    for (const auto& f : fixed) {
      for (NodeType t : types) {
        for (uint64_t seed = 1; seed <= 25; ++seed) {
          const auto b = ComputeGarrisonBudget(f.size, t, seed, 1.0F);
          NC_CHECK(b.TotalBosses() + b.netrunners + b.SpecialistsAndElites() +
                       b.RankAndFileGuards() ==
                   f.total);
          NC_CHECK(b.total_security == f.total);
        }
      }
    }
  }

  // D1: Assault squad size matches fixed garrison sizes and hard-caps at 32 (32v32 = 64 engagement budget).
  {
    NC_CHECK(kMaxAssaultSquadSize == 32);
    NC_CHECK(DefaultAssaultSquadSize(NodeSize::Small) == 8);
    NC_CHECK(DefaultAssaultSquadSize(NodeSize::Medium) == 16);
    NC_CHECK(DefaultAssaultSquadSize(NodeSize::Large) == 24);
    NC_CHECK(DefaultAssaultSquadSize(NodeSize::VeryLarge) == 32);
    GarrisonNodeAnchors vl_node;
    vl_node.node_id = 777;
    vl_node.size = NodeSize::VeryLarge;
    const auto capped = CreateAssaultPlan(vl_node, 1, 20, FactionTechTiers{}, 1, 40);
    NC_CHECK(capped.attackers.size() == 32U);
    const auto default_vl = CreateAssaultPlan(vl_node, 1, 20, FactionTechTiers{}, 1, 0);
    NC_CHECK(default_vl.attackers.size() == 32U);
  }

  // 5. Weakened garrison (strength_ratio < 1.0) still preserves Boss + >= 1 Netrunner; 0.0 clears node.
  {
    const auto cleared = ComputeGarrisonBudget(NodeSize::Large, NodeType::Military, 42, 0.0F);
    NC_CHECK(cleared.total_security == 0);
    const auto weakened = ComputeGarrisonBudget(NodeSize::Large, NodeType::Military, 42, 0.25F);
    NC_CHECK(weakened.total_security >= 2 && weakened.total_security < 15);
    NC_CHECK(weakened.primary_bosses == 1);
    NC_CHECK(weakened.netrunners >= 1);
  }

  // 6. Lore boss override + determinism + cross-check EVERY generated record ID against GarrisonTemplates.yaml!
  const auto yaml_path =
      std::filesystem::path(world_db_path).parent_path().parent_path() /
      "src" / "r6" / "tweaks" / "NeonAscendancy" / "GarrisonTemplates.yaml";
  std::unordered_set<std::string> defined_records;
  {
    std::ifstream in(yaml_path);
    NC_CHECK(in.is_open());
    std::string line;
    while (std::getline(in, line)) {
      if (!line.empty() && line[0] != '#' && line[0] != ' ' && line.back() == ':') {
        defined_records.insert(line.substr(0, line.size() - 1));
      }
    }
  }
  NC_CHECK(defined_records.size() >= 432);

  const int32_t all_factions[] = {
      1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 20, 21, 22, 23, 43, 50, 53, kPlayerFactionIdBase};
  for (int32_t fid : all_factions) {
    for (int32_t tier = 1; tier <= 5; ++tier) {
      for (const auto& r : rows) {
        GarrisonSpec spec;
        spec.faction_id = fid;
        spec.weapons_tier = tier;
        spec.cyberware_tier = tier;
        spec.size = r.size;
        spec.type = types[(static_cast<size_t>(fid) + static_cast<size_t>(tier)) % 4U];
        spec.is_hq = (r.size == NodeSize::VeryLarge);
        spec.node_seed = static_cast<uint64_t>(fid) * 131ULL + static_cast<uint64_t>(tier) * 17ULL;

        const auto roster_a = BuildGarrisonRoster(spec);
        const auto roster_b = BuildGarrisonRoster(spec);
        NC_CHECK(roster_a.units.size() == static_cast<size_t>(roster_a.budget.total_security));
        NC_CHECK(roster_a.units.size() == roster_b.units.size());

        int32_t boss_guards_seen = 0;
        int32_t netrunners_seen = 0;
        for (size_t i = 0; i < roster_a.units.size(); ++i) {
          const auto& u = roster_a.units[i];
          NC_CHECK(u.record_id == roster_b.units[i].record_id);
          NC_CHECK(u.power_level == roster_b.units[i].power_level);
          NC_CHECK(u.power_level >= kMinPowerLevel && u.power_level <= kMaxPowerLevel);
          NC_CHECK(defined_records.contains(u.record_id));
          if (u.is_boss_guard) {
            ++boss_guards_seen;
            NC_CHECK(u.rarity == UnitRarity::Elite);
            NC_CHECK(u.assignment == AssignmentKind::Post);
          }
          if (!u.is_boss && u.role == GarrisonRole::Netrunner) {
            ++netrunners_seen;
          }
        }
        NC_CHECK(boss_guards_seen == roster_a.budget.boss_guard_elites);
        NC_CHECK(netrunners_seen >= 1);
      }
    }
  }

  // Lore boss override replaces only the primary boss record_id cleanly.
  {
    GarrisonSpec spec;
    spec.faction_id = 2;  // Tyger Claws
    spec.weapons_tier = 3;
    spec.cyberware_tier = 3;
    spec.size = NodeSize::Large;
    spec.type = NodeType::Economy;
    spec.is_hq = true;
    spec.node_seed = 777;
    spec.lore_boss_record_id = "Character.sts_wat_kab_07_jotaro";
    const auto roster = BuildGarrisonRoster(spec);
    NC_CHECK(!roster.units.empty());
    NC_CHECK(roster.units[0].is_boss);
    NC_CHECK(roster.units[0].record_id == "Character.sts_wat_kab_07_jotaro");
    NC_CHECK(roster.units[0].rarity == UnitRarity::Boss);
    NC_CHECK(roster.units[0].power_level == ComputePowerLevel(3, UnitRarity::Boss, NodeSize::Large));
    NC_CHECK(roster.influence == 5);
  }
}

void TestGarrisonPlacementAndWorldAnchors(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  NC_CHECK(world.Open(world_db_path, true, err));

  // 1. Lazy-loaded garrison nodes from world.db match node_anchors.json + pilot_nodes.json.
  const auto& nodes = world.GarrisonNodes();
  NC_CHECK(nodes.size() == 123);

  int32_t pilot_count = 0;
  for (const auto& n : nodes) {
    if (n.is_pilot_enabled) {
      ++pilot_count;
    }
    NC_CHECK(!n.code.empty());
    NC_CHECK(n.initial_faction_id > 0);
  }
  NC_CHECK(pilot_count >= 4);

  // Faction starting tech tiers live on factions: the 16 node-holding
  // territorial factions carry canonical Day-0 overrides; other factions keep
  // the Tier 1 default. Exact values live in test_special_tech.cpp.
  for (const auto& f : world.Factions()) {
    const auto tech = world.GetFactionStartingTech(f.faction_id);
    NC_CHECK(tech.weapons_tier >= 1 && tech.weapons_tier <= 5);
    NC_CHECK(tech.cyberware_tier >= 1 && tech.cyberware_tier <= 5);
    NC_CHECK(tech.vehicles_tier >= 1 && tech.vehicles_tier <= 5);
    NC_CHECK(tech.drugs_tier >= 1 && tech.drugs_tier <= 5);
    NC_CHECK(tech.robotics_tier >= 1 && tech.robotics_tier <= 5);
  }
  NC_CHECK(world.GetFactionStartingTech(20).cyberware_tier > 1);
  NC_CHECK(world.GetFactionStartingTech(7).robotics_tier == 1);

  // Asymmetric weapons vs cyberware tech tiers drive weapon bracket & blended PowerLevel independently.
  {
    GarrisonSpec chrome_heavy;
    chrome_heavy.faction_id = 1;  // Maelstrom
    chrome_heavy.weapons_tier = 1;
    chrome_heavy.cyberware_tier = 5;
    chrome_heavy.size = NodeSize::Small;
    chrome_heavy.type = NodeType::Tech;
    chrome_heavy.node_seed = 99;
    const auto r_chrome = BuildGarrisonRoster(chrome_heavy);
    NC_CHECK(r_chrome.gear_bracket == GearBracket::Low);
    // TechTierBase = (14 + 54) / 2 = 34; Normal Small = 34.
    NC_CHECK(ComputePowerLevel(1, 5, UnitRarity::Normal, NodeSize::Small) == 34);

    GarrisonSpec gun_heavy = chrome_heavy;
    gun_heavy.weapons_tier = 5;
    gun_heavy.cyberware_tier = 1;
    const auto r_guns = BuildGarrisonRoster(gun_heavy);
    NC_CHECK(r_guns.gear_bracket == GearBracket::High);
    NC_CHECK(ComputePowerLevel(5, 1, UnitRarity::Normal, NodeSize::Small) == 34);
  }

  // 2. Verify all 4 pilot nodes exist and produce valid non-overlapping placements.
  const char* pilots[] = {
      "hustle_wat_lch_01",
      "loc_sts_wat_kab_102_cargo",
      "loc_sts_wat_nid_01",
      "loc_sts_wat_nid_12",
  };
  for (const char* code : pilots) {
    const auto* n = world.FindGarrisonNodeByCode(code);
    NC_CHECK(n != nullptr);
    if (n == nullptr) continue;
    NC_CHECK(n->is_pilot_enabled);
    NC_CHECK(world.FindGarrisonNode(n->node_id) == n);

    const auto tech = world.GetFactionStartingTech(n->initial_faction_id);
    GarrisonSpec spec;
    spec.faction_id = n->initial_faction_id;
    spec.weapons_tier = tech.weapons_tier;
    spec.cyberware_tier = tech.cyberware_tier;
    spec.size = n->size;
    spec.type = n->type;
    spec.is_hq = n->is_hq;
    spec.node_seed = static_cast<uint64_t>(n->node_id) * 0x9E3779B97F4A7C15ULL;

    const auto roster = BuildGarrisonRoster(spec);
    const auto plan_a = PlanGarrisonPlacement(roster, *n, spec.faction_id, 0);
    const auto plan_b = PlanGarrisonPlacement(roster, *n, spec.faction_id, 0);
    const auto plan_gen1 = PlanGarrisonPlacement(roster, *n, spec.faction_id, 1);

    NC_CHECK(plan_a.size() == roster.units.size());
    NC_CHECK(plan_a.size() == plan_b.size());
    NC_CHECK(!plan_a.empty());
    NC_CHECK(plan_a[0].is_boss);
    NC_CHECK(!plan_a[0].boss_display_name.empty());
    NC_CHECK(plan_a[0].boss_display_name == plan_b[0].boss_display_name);
    NC_CHECK(plan_a[0].boss_display_name != plan_gen1[0].boss_display_name);
    NC_CHECK(plan_a[0].spawn_pos.x == n->boss_seat.x && plan_a[0].spawn_pos.y == n->boss_seat.y);

    int32_t patrol_slots = 0;
    for (const auto& s : plan_a) {
      NC_CHECK(!s.record_id.empty());
      NC_CHECK(s.power_level >= kMinPowerLevel && s.power_level <= kMaxPowerLevel);
      if (s.assignment == AssignmentKind::Patrol) {
        ++patrol_slots;
        NC_CHECK(s.patrol_points.size() >= 2);
      }
    }
    NC_CHECK(patrol_slots >= 1);
  }

  // 3. Faction title check covers megacorps & NCPD IDs cleanly.
  NC_CHECK(GenerateBossDisplayName(20, BossArchetype::Vanguard, true, false, 1).find("Arasaka Site Director") !=
           std::string::npos);
  NC_CHECK(GenerateBossDisplayName(43, BossArchetype::Enforcer, false, false, 2).find("Petrochem Tactical Cmdr.") !=
           std::string::npos);
  NC_CHECK(GenerateBossDisplayName(50, BossArchetype::Netrunner, false, false, 3).find("NCPD NetSec Chief") !=
           std::string::npos);
  NC_CHECK(GenerateBossDisplayName(11, BossArchetype::Vanguard, false, false, 4).find("The Mox Lieutenant") !=
           std::string::npos);

  world.Close();
}

// S14 / L30: a streamed-out garrison must never be captured by an empty live
// fight. Zero living defenders means "dead" only while the slice is streamed.
void TestAssaultStreamedDefenderRule() {
  using namespace neon::sim;

  GarrisonNodeAnchors node;
  node.node_id = 4242;
  node.code = "test_stream_rule";
  node.size = NodeSize::Small;
  node.type = NodeType::Economy;
  node.initial_faction_id = 2;
  node.staging_pos = {0.0, 0.0, 0.0};
  node.breach_points = {{10.0, 0.0, 0.0}};
  node.interior_waypoints = {{10.0, 10.0, 0.0}, {20.0, 10.0, 0.0}};
  node.boss_seat = {20.0, 20.0, 0.0};

  const FactionTechTiers tech{2, 2, 1, 1};
  const LiftTelemetry no_lift{};

  auto spawn_all = [](AssaultState& st) {
    for (size_t i = 0; i < st.attackers.size(); ++i) {
      st.attackers[i].entity_hash = 70000ULL + i;
      st.attackers[i].spawned = true;
      st.attackers[i].alive = true;
      st.attackers[i].pos = st.staging_pos;
    }
  };

  // (a) Defenders not streamed, none alive: the squad reaches combat and parks
  // at the boss seat, but the machine must never capture.
  {
    auto st = CreateAssaultPlan(node, 1, 2, tech, 3131, 4);
    spawn_all(st);
    for (auto& u : st.attackers) u.pos = node.breach_points.front();
    StepAssault(st, 2.5f, {}, no_lift, false);
    NC_CHECK(st.phase == AssaultPhase::CombatAndLeapfrog);
    NC_CHECK(!st.defenders_streamed);
    for (auto& u : st.attackers) u.pos = node.boss_seat;
    for (int32_t i = 0; i < 20; ++i) {
      StepAssault(st, 2.5f, {}, no_lift, false);
      NC_CHECK(st.phase != AssaultPhase::CaptureHandover);
    }
    NC_CHECK(st.phase == AssaultPhase::CombatAndLeapfrog);
    NC_CHECK(st.elapsed_sec >= 10.0f);
  }

  // (b) Defenders were seen while the slice was streamed; once all are dead the
  // live fight captures.
  {
    auto st = CreateAssaultPlan(node, 1, 2, tech, 3132, 4);
    spawn_all(st);
    for (auto& u : st.attackers) u.pos = node.breach_points.front();
    std::vector<DefenderSnapshot> defs = {
        {80001ULL, node.interior_waypoints.front(), true},
        {80002ULL, node.interior_waypoints.front(), true},
    };
    StepAssault(st, 2.5f, defs, no_lift, true);
    NC_CHECK(st.defenders_streamed);
    NC_CHECK(st.defenders_ever_seen);
    NC_CHECK(st.phase == AssaultPhase::CombatAndLeapfrog);
    defs[0].alive = false;
    defs[1].alive = false;
    StepAssault(st, 2.5f, defs, no_lift, true);
    NC_CHECK(st.phase == AssaultPhase::CaptureHandover);
  }
}

void TestAssaultBattleStartPlan() {
  using namespace neon::sim;

  GarrisonNodeAnchors node;
  node.node_id = 5151;
  node.code = "test_battle_start";
  node.size = NodeSize::Small;
  node.type = NodeType::Economy;
  node.initial_faction_id = 2;
  node.staging_pos = {0.0, 0.0, 0.0};
  node.breach_points = {{10.0, 0.0, 0.0}};
  node.boss_seat = {20.0, 20.0, 0.0};

  // S15 / L30.1: a live slice fields the battle's remaining troops, capped at
  // the 32-unit assault ceiling; the plan carries the battle it belongs to.
  NC_CHECK(AssaultSquadSizeForBattle(16) == 16);
  NC_CHECK(AssaultSquadSizeForBattle(32) == 32);
  NC_CHECK(AssaultSquadSizeForBattle(40) == 32);
  NC_CHECK(AssaultSquadSizeForBattle(1) == 2);  // CreateAssaultPlan's floor

  const FactionTechTiers tech{2, 2, 1, 1};
  const auto battle = CreateAssaultPlan(
      node, 1, 2, tech, 9001, AssaultSquadSizeForBattle(16), OrgKind::Gang, 4242);
  NC_CHECK(battle.battle_id == 4242);
  NC_CHECK(battle.attackers.size() == 16U);

  const auto capped = CreateAssaultPlan(
      node, 1, 2, tech, 9002, AssaultSquadSizeForBattle(40), OrgKind::Gang, 4243);
  NC_CHECK(capped.battle_id == 4243);
  NC_CHECK(capped.attackers.size() == 32U);

  // A plan built without a battle (direct/QC slice) carries id 0.
  const auto direct = CreateAssaultPlan(node, 1, 2, tech, 9003);
  NC_CHECK(direct.battle_id == 0);
}

// S17: a defender on another floor is not a combat target. 3D distance alone
// made a squad "engage" a garrison 6.7 m below a closed door and never walk
// into the room (the server-room raid: 16 attackers, 0 downs). The squad must
// keep advancing along the waypoint path until it is on the defender's floor.
void TestAssaultFloorBandEngage() {
  using namespace neon::sim;

  GarrisonNodeAnchors node;
  node.node_id = 6161;
  node.code = "test_floor_band";
  node.size = NodeSize::Small;
  node.type = NodeType::Tech;
  node.initial_faction_id = 2;
  node.staging_pos = {0.0, 0.0, 0.0};
  node.breach_points = {{40.0, 0.0, 0.0}};
  node.interior_waypoints = {{50.0, 0.0, 0.0}};
  node.boss_seat = {60.0, 0.0, 0.0};

  const FactionTechTiers tech{2, 2, 1, 1};
  const LiftTelemetry no_lift{};

  auto spawn_all = [](AssaultState& st) {
    for (size_t i = 0; i < st.attackers.size(); ++i) {
      st.attackers[i].entity_hash = 71000ULL + i;
      st.attackers[i].spawned = true;
      st.attackers[i].alive = true;
      st.attackers[i].pos = st.attackers[i].spawn_pos;
    }
  };

  // (a) A defender 6.7 m below, within 28 m at the staging point, must not flip
  // the squad out of Rally & Advance: the breach is still 40 m away.
  {
    auto st = CreateAssaultPlan(node, 1, 2, tech, 5001, 4);
    spawn_all(st);
    const std::vector<DefenderSnapshot> defs = {{81001ULL, {12.0, 0.0, 6.7}, true}};
    StepAssault(st, 2.5f, defs, no_lift, true);
    NC_CHECK(st.phase == AssaultPhase::RallyAndAdvance);
    NC_CHECK(st.attackers[0].directive.kind == UnitDirectiveKind::MoveTo);
    NC_CHECK(st.attackers[0].directive.target_pos.x == node.breach_points.front().x);
  }

  // (b) At the breach the phase is Combat (breach proximity), but the squad is
  // told to keep moving to the interior waypoint, not Engage the floor below.
  {
    auto st = CreateAssaultPlan(node, 1, 2, tech, 5002, 4);
    spawn_all(st);
    for (auto& u : st.attackers) u.pos = node.breach_points.front();
    const std::vector<DefenderSnapshot> defs = {{81002ULL, {42.0, 0.0, 6.7}, true}};
    StepAssault(st, 2.5f, defs, no_lift, true);
    NC_CHECK(st.phase == AssaultPhase::CombatAndLeapfrog);
    NC_CHECK(st.attackers[0].directive.kind == UnitDirectiveKind::MoveTo);
    NC_CHECK(st.attackers[0].directive.target_pos.x == node.interior_waypoints.front().x);
    // Off a lift route a move gives way to combat.
    NC_CHECK(!st.attackers[0].directive.keep_in_combat);
  }

  // (c) The same defender on the squad's floor is engaged normally.
  {
    auto st = CreateAssaultPlan(node, 1, 2, tech, 5003, 4);
    spawn_all(st);
    for (auto& u : st.attackers) u.pos = node.breach_points.front();
    const std::vector<DefenderSnapshot> defs = {{81003ULL, {45.0, 0.0, 0.0}, true}};
    StepAssault(st, 2.5f, defs, no_lift, true);
    NC_CHECK(st.phase == AssaultPhase::CombatAndLeapfrog);
    NC_CHECK(st.attackers[0].directive.kind == UnitDirectiveKind::Engage);
    NC_CHECK(st.attackers[0].directive.target_entity_hash == 81003ULL);
  }
}

// A walk-out point probed on the navmesh wins over the car's door side: every
// rider heads for it (within a small square), not for a fan along the side.
void TestAssaultLiftProbedExitPoint() {
  using namespace neon::sim;

  GarrisonNodeAnchors tower;
  tower.node_id = 7173;
  tower.code = "test_lift_exit_point";
  tower.size = NodeSize::Small;
  tower.type = NodeType::Economy;
  tower.initial_faction_id = 2;
  tower.staging_pos = {0.0, 0.0, 10.0};
  tower.breach_points = {{10.0, 0.0, 10.0}};
  tower.interior_waypoints = {{10.0, 5.0, 50.0}};
  tower.boss_seat = {10.0, 15.0, 50.0};
  tower.lift_links = {{"12345", 0, 1, 10.0, 50.0, 4}};

  const FactionTechTiers tech{2, 2, 1, 1};
  auto st = CreateAssaultPlan(tower, 1, 2, tech, 7104, 6);
  for (size_t i = 0; i < st.attackers.size(); ++i) {
    st.attackers[i].entity_hash = 74000ULL + i;
    st.attackers[i].spawned = true;
    st.attackers[i].alive = true;
    st.attackers[i].pos = {10.0, 2.0, 10.0};
  }
  const std::vector<DefenderSnapshot> defs = {{91002ULL, tower.boss_seat, true}};
  LiftTelemetry lift{true, false, false, {10.0, 2.0, 10.0}};
  StepAssault(st, 2.5f, defs, lift);  // -> LiftTransit, cab here
  StepAssault(st, 2.5f, defs, lift);  // Boarding
  StepAssault(st, 2.5f, defs, lift);  // all aboard -> Riding
  NC_CHECK(st.lift_state == LiftWaveState::Riding);
  lift.cab_pos = {10.0, 2.0, 50.0};
  for (size_t i = 0; i < 4; ++i) st.attackers[i].pos = {10.0, 2.0, 50.0};
  StepAssault(st, 2.5f, defs, lift);  // arrived -> Disembarking
  NC_CHECK(st.lift_state == LiftWaveState::Disembarking);
  lift.exit_dx = 1.0;  // the door side says +x ...
  lift.exit_point_valid = true;
  lift.exit_point = {7.0, 2.0, 50.0};  // ... but the probed walkable exit is at -x
  StepAssault(st, 5.0f, defs, lift);
  for (size_t i = 0; i < 4; ++i) {
    const auto& d = st.attackers[i].directive;
    NC_CHECK(d.kind == UnitDirectiveKind::MoveTo);
    NC_CHECK(std::hypot(d.target_pos.x - 7.0, d.target_pos.y - 2.0) <= 0.6);
    NC_CHECK(std::abs(d.target_pos.z - 50.3) < 0.01);
  }
}

void TestAssaultLiftDoorwayClearanceAndFinalWave() {
  using namespace neon::sim;

  GarrisonNodeAnchors tower;
  tower.node_id = 7174;
  tower.code = "test_lift_doorway_final";
  tower.size = NodeSize::Small;
  tower.type = NodeType::Economy;
  tower.initial_faction_id = 2;
  tower.staging_pos = {0.0, 0.0, 10.0};
  tower.breach_points = {{10.0, 0.0, 10.0}};
  tower.interior_waypoints = {{14.0, 2.0, 50.0}};
  tower.boss_seat = {25.0, 2.0, 50.0};
  tower.lift_links = {{"12345", 0, 1, 10.0, 50.0, 4}};

  const FactionTechTiers tech{2, 2, 1, 1};
  // Exactly 4 attackers = 1 single (final) wave.
  auto st = CreateAssaultPlan(tower, 1, 2, tech, 7105, 4);
  for (size_t i = 0; i < 4; ++i) {
    st.attackers[i].entity_hash = 75000ULL + i;
    st.attackers[i].spawned = true;
    st.attackers[i].alive = true;
    st.attackers[i].pos = {10.0, 2.0, 10.0};
  }
  const std::vector<DefenderSnapshot> defs = {{91003ULL, tower.boss_seat, true}};
  LiftTelemetry lift{true, false, false, {10.0, 2.0, 50.0}};
  lift.active_floor = 1;

  // Fast 0.5 s CallingCab ticks respect lift_cmd_cooldown_sec (no spam).
  StepAssault(st, 0.5f, defs, lift);  // -> LiftTransit, CallingCab
  NC_CHECK(st.lift_state == LiftWaveState::CallingCab);
  NC_CHECK(st.pending_lift_floor == 0);
  StepAssault(st, 0.5f, defs, lift);  // within cooldown -> no duplicate send
  NC_CHECK(st.pending_lift_floor == -1);

  // Cab reaches ground floor -> Boarding.
  // Place attacker 0 in the ready zone (4.5 m from cab along exit_dir = +x)
  // and attacker 1 farther back (9 m from cab): during the 1.5 s door-open
  // delay both stage at BoardStagingSpot (clear of the call switch); once doors
  // are ready attacker 0 walks straight to its cab-local 2x2 spot while
  // attacker 1 (still > 6.0 m from cab) approaches staging on navmesh first.
  lift.exit_dx = 1.0;
  lift.exit_dy = 0.0;
  st.attackers[0].pos = {14.5, 2.0, 10.0};
  st.attackers[1].pos = {19.0, 2.0, 10.0};
  lift.cab_pos = {10.0, 2.0, 10.0};
  lift.active_floor = 0;
  StepAssault(st, 0.5f, defs, lift);  // CallingCab -> Boarding
  NC_CHECK(st.lift_state == LiftWaveState::Boarding);
  StepAssault(st, 0.5f, defs, lift);  // elapsed=0.5 < 1.5 s -> wait at ready spot
  NC_CHECK(st.attackers[0].directive.kind == UnitDirectiveKind::MoveTo);
  NC_CHECK(st.attackers[0].directive.target_pos.x >= 14.0);
  StepAssault(st, 1.0f, defs, lift);  // elapsed=1.5 s -> doors ready
  NC_CHECK(st.attackers[0].directive.kind == UnitDirectiveKind::MoveTo);
  NC_CHECK(std::hypot(st.attackers[0].directive.target_pos.x - 10.0,
                      st.attackers[0].directive.target_pos.y - 2.0) < 0.75);
  // Attacker 1 is 9 m away (> 6.0 m doorway radius) -> walks to staging first.
  NC_CHECK(st.attackers[1].directive.target_pos.x >= 14.0);

  // Doorway-threshold settle guard: attacker 0 still at 1.05 m from cab center
  // (crossing doorway, not yet settled at its 2x2 spot) holds Boarding instead
  // of prematurely shutting doors and warping it inward.
  st.attackers[2].pos = {9.68, 1.52, 10.0};
  st.attackers[3].pos = {9.68, 2.48, 10.0};
  st.attackers[1].pos = {10.36, 2.48, 10.0};
  st.attackers[0].pos = {11.05, 2.0, 10.0};
  StepAssault(st, 0.5f, defs, lift);
  NC_CHECK(st.lift_state == LiftWaveState::Boarding);

  // Once attacker 0 settles onto its front-left 2x2 spot -> Riding immediately.
  st.attackers[0].pos = {10.36, 1.52, 10.0};
  StepAssault(st, 0.5f, defs, lift);  // all 4 settled -> Riding
  NC_CHECK(st.lift_state == LiftWaveState::Riding);

  lift.cab_pos = {10.0, 2.0, 50.0};
  lift.active_floor = 1;
  lift.exit_point_valid = true;
  lift.exit_point = {15.6, 2.0, 50.0};
  for (size_t i = 0; i < 4; ++i) st.attackers[i].pos = {10.0, 2.0, 50.0};
  StepAssault(st, 0.5f, defs, lift);  // Riding -> Disembarking (LeaveLift)
  NC_CHECK(st.lift_state == LiftWaveState::Disembarking);

  // Next tick (elapsed=0.5 < 1.5 s) on the FINAL wave must NOT abort
  // Disembarking early and must hold riders inside while outer doors open.
  StepAssault(st, 0.5f, defs, lift);
  NC_CHECK(st.phase == AssaultPhase::LiftTransit);
  NC_CHECK(st.lift_state == LiftWaveState::Disembarking);
  for (size_t i = 0; i < 4; ++i) {
    NC_CHECK(st.attackers[i].directive.kind == UnitDirectiveKind::None);
    NC_CHECK(st.attackers[i].in_lift_wave);
  }

  // Once doors finish opening (elapsed >= 1.0 s), riders release front-to-back
  // (cab_slot 2 -> 3 -> 0 -> 1): front-left (attackers[0]) goes first while
  // back-row riders stay poised inside the cab, then front-right releases after
  // front-left steps forward >= 1.2 m, then back-row follows.
  StepAssault(st, 0.5f, defs, lift);  // elapsed=1.0 s -> front-left (cab_slot 2) releases
  NC_CHECK(st.lift_state == LiftWaveState::Disembarking);
  NC_CHECK(st.attackers[0].directive.kind == UnitDirectiveKind::MoveTo);
  NC_CHECK(st.attackers[1].directive.kind == UnitDirectiveKind::None);
  NC_CHECK(st.attackers[2].directive.kind == UnitDirectiveKind::None);
  NC_CHECK(st.attackers[3].directive.kind == UnitDirectiveKind::None);

  st.attackers[0].pos = {12.0, 2.0, 50.0};  // moved 2.0 m outward (>= 1.6 m)
  StepAssault(st, 1.0f, defs, lift);        // elapsed=2.0 s -> front-right (cab_slot 3) releases
  NC_CHECK(st.attackers[0].directive.kind == UnitDirectiveKind::MoveTo);
  NC_CHECK(st.attackers[1].directive.kind == UnitDirectiveKind::MoveTo);
  NC_CHECK(st.attackers[2].directive.kind == UnitDirectiveKind::None);
  NC_CHECK(st.attackers[3].directive.kind == UnitDirectiveKind::None);

  StepAssault(st, 3.5f, defs, lift);  // remaining back-row slots release cleanly
  NC_CHECK(st.lift_state == LiftWaveState::Disembarking);
  for (size_t i = 0; i < 4; ++i) {
    NC_CHECK(st.attackers[i].directive.kind == UnitDirectiveKind::MoveTo);
    NC_CHECK(st.attackers[i].in_lift_wave);
  }

  // Riders 0..2 walk clear of doorway (>= 4.2 m -> immediately enter combat),
  // while rider 3 is at 3.6 m (still in the outer vestibule gate < 4.2 m):
  // rider 3 holds the cab in Disembarking and keeps moving to LobbySpot.
  for (size_t i = 0; i < 3; ++i) st.attackers[i].pos = {14.6, 2.0, 50.0};
  st.attackers[3].pos = {13.6, 2.0, 50.0};
  StepAssault(st, 1.0f, defs, lift);
  NC_CHECK(st.lift_state == LiftWaveState::Disembarking);
  for (size_t i = 0; i < 3; ++i) {
    NC_CHECK(!st.attackers[i].in_lift_wave);
    NC_CHECK(st.attackers[i].directive.kind == UnitDirectiveKind::Engage);
  }
  NC_CHECK(st.attackers[3].in_lift_wave);
  NC_CHECK(st.attackers[3].directive.kind == UnitDirectiveKind::MoveTo);

  // Once rider 3 clears 4.2 m, the final wave finishes cleanly with 0 exit teleports.
  st.attackers[3].pos = {14.6, 2.0, 50.0};
  StepAssault(st, 0.5f, defs, lift);
  NC_CHECK(st.lift_state == LiftWaveState::Idle);
  NC_CHECK(st.phase == AssaultPhase::CombatAndLeapfrog);
  NC_CHECK(st.lift_exit_teleports == 0);
}

void TestAssaultLiftWaveSelectionAndRecovery() {
  using namespace neon::sim;

  GarrisonNodeAnchors tower;
  tower.node_id = 7175;
  tower.code = "test_lift_recovery";
  tower.size = NodeSize::Small;
  tower.type = NodeType::Economy;
  tower.initial_faction_id = 2;
  tower.staging_pos = {0.0, 0.0, 10.0};
  tower.breach_points = {{10.0, 0.0, 10.0}};
  tower.interior_waypoints = {{14.0, 2.0, 50.0}};
  tower.boss_seat = {25.0, 2.0, 50.0};
  tower.lift_links = {{"12345", 0, 1, 10.0, 50.0, 4}};

  const FactionTechTiers tech{2, 2, 1, 1};
  auto st = CreateAssaultPlan(tower, 1, 2, tech, 7106, 8);
  for (size_t i = 0; i < 8; ++i) {
    st.attackers[i].entity_hash = 76000ULL + i;
    st.attackers[i].spawned = true;
    st.attackers[i].alive = true;
    // Slots 4..7 stand right outside the lift door; slots 0..3 are 12 m back.
    st.attackers[i].pos =
        (i >= 4) ? GarrisonPoint{12.8, 2.0, 10.0} : GarrisonPoint{22.0, 2.0, 10.0};
  }
  const std::vector<DefenderSnapshot> defs = {{91004ULL, tower.boss_seat, true}};
  LiftTelemetry lift{true, false, false, {10.0, 2.0, 10.0}};
  lift.active_floor = 0;
  lift.exit_dx = 1.0;

  // Closest-first wave selection picks front-row slots 4..7 instead of back-row 0..3.
  StepAssault(st, 0.5f, defs, lift);  // Rally -> LiftTransit -> CallingCab -> Boarding
  NC_CHECK(st.lift_state == LiftWaveState::Boarding);
  for (size_t i = 0; i < 4; ++i) NC_CHECK(!st.attackers[i].in_lift_wave);
  for (size_t i = 4; i < 8; ++i) NC_CHECK(st.attackers[i].in_lift_wave);

  // First zero-aboard 26 s timeout cycles CallingCab -> Boarding to re-open
  // doors instead of killing the lift machine for all remaining waves.
  StepAssault(st, 26.5f, defs, lift);
  NC_CHECK(st.phase == AssaultPhase::LiftTransit);
  NC_CHECK(st.lift_state == LiftWaveState::CallingCab);
  NC_CHECK(st.lift_board_stalls == 1);

  // Next tick re-enters Boarding; if even 1 rider boards by 18 s it departs and
  // clears the stall counter.
  StepAssault(st, 0.5f, defs, lift);
  NC_CHECK(st.lift_state == LiftWaveState::Boarding);
  st.attackers[4].pos = {10.9, 2.0, 10.0};  // 0.9 m inside (<= 1.10 m radius)
  StepAssault(st, 18.5f, defs, lift);
  NC_CHECK(st.lift_state == LiftWaveState::Riding);
  NC_CHECK(st.lift_board_stalls == 0);

  // Wrong-floor self-healing: an arrived attacker that somehow returns to the
  // ground floor loses reached_target_floor so it re-isolates and rides down.
  st.attackers[0].reached_target_floor = true;
  st.attackers[0].pos = {13.0, 2.0, 10.0};
  StepAssault(st, 0.5f, defs, lift);
  NC_CHECK(!st.attackers[0].reached_target_floor);
}

void TestSquadTacticsEchelonAndPortalStagger() {
  using namespace neon::sim;

  const FactionTechTiers tech{2, 2, 1, 1};

  // 1. Fireteam echelon advance (12-man ground raid = 3 four-man fireteams):
  // Fireteam 0 advances immediately while FT-1 and FT-2 hold at spawn until
  // the prior team clears >= 7.0 m AND >= 2.5 s (or fail-opens at 4.5 s).
  {
    GarrisonNodeAnchors node;
    node.node_id = 7180;
    node.code = "test_echelon";
    node.size = NodeSize::Medium;
    node.type = NodeType::Military;
    node.initial_faction_id = 2;
    node.staging_pos = {0.0, 0.0, 0.0};
    node.breach_points = {{50.0, 0.0, 0.0}};
    node.interior_waypoints = {{70.0, 0.0, 0.0}};
    node.boss_seat = {90.0, 0.0, 0.0};

    auto st = CreateAssaultPlan(node, 1, 2, tech, 7180, 12);
    for (size_t i = 0; i < st.attackers.size(); ++i) {
      st.attackers[i].entity_hash = 78000ULL + i;
      st.attackers[i].spawned = true;
      st.attackers[i].alive = true;
      st.attackers[i].pos = st.attackers[i].spawn_pos;
    }
    const std::vector<DefenderSnapshot> defs = {{92001ULL, node.boss_seat, true}};
    const LiftTelemetry no_lift{};

    // Opening tick: only Fireteam 0 (slots 0..3) moves; FT-1 (4..7) and FT-2 (8..11) hold.
    StepAssault(st, 1.0f, defs, no_lift);
    NC_CHECK(st.phase == AssaultPhase::RallyAndAdvance);
    for (size_t i = 0; i < 4; ++i) NC_CHECK(st.attackers[i].directive.kind == UnitDirectiveKind::MoveTo);
    for (size_t i = 4; i < 12; ++i) NC_CHECK(st.attackers[i].directive.kind == UnitDirectiveKind::None);

    // FT-0 moved only 8 m (< 14.0 m) after 4.0 s (< 7.0 s cap): FT-1 still holds.
    for (size_t i = 0; i < 4; ++i) st.attackers[i].pos.x += 8.0;
    StepAssault(st, 4.0f, defs, no_lift);
    for (size_t i = 4; i < 12; ++i) NC_CHECK(st.attackers[i].directive.kind == UnitDirectiveKind::None);

    // FT-0 clears 16 m (>= 14.0 m) -> FT-1 releases while FT-2 still holds.
    for (size_t i = 0; i < 4; ++i) st.attackers[i].pos.x += 8.0;
    StepAssault(st, 0.5f, defs, no_lift);
    for (size_t i = 0; i < 8; ++i) NC_CHECK(st.attackers[i].directive.kind == UnitDirectiveKind::MoveTo);
    for (size_t i = 8; i < 12; ++i) NC_CHECK(st.attackers[i].directive.kind == UnitDirectiveKind::None);

    // FT-1 stays snagged at spawn for 7.0 s -> fail-open releases FT-2 so squad never deadlocks.
    StepAssault(st, 7.0f, defs, no_lift);
    for (size_t i = 0; i < 12; ++i) NC_CHECK(st.attackers[i].directive.kind == UnitDirectiveKind::MoveTo);
  }

  // 2. Self-defense override in CombatAndLeapfrog: a reserve fireteam holds at
  // spawn when FT-0 enters combat far away, but immediately engages if a
  // same-floor defender walks within 28 m of it.
  {
    GarrisonNodeAnchors node;
    node.node_id = 7181;
    node.code = "test_echelon_self_defense";
    node.size = NodeSize::Small;
    node.type = NodeType::Economy;
    node.initial_faction_id = 2;
    node.staging_pos = {0.0, 0.0, 0.0};
    node.breach_points = {{50.0, 0.0, 0.0}};
    node.boss_seat = {80.0, 0.0, 0.0};

    auto st = CreateAssaultPlan(node, 1, 2, tech, 7181, 8);
    for (size_t i = 0; i < 8; ++i) {
      st.attackers[i].entity_hash = 78100ULL + i;
      st.attackers[i].spawned = true;
      st.attackers[i].alive = true;
      st.attackers[i].pos = st.attackers[i].spawn_pos;
    }
    // FT-0 already at breach (50 m), FT-1 still at spawn (0 m).
    for (size_t i = 0; i < 4; ++i) st.attackers[i].pos = {50.0, 0.0, 0.0};
    const std::vector<DefenderSnapshot> far_defs = {{92002ULL, {60.0, 0.0, 0.0}, true}};
    const LiftTelemetry no_lift{};
    StepAssault(st, 0.5f, far_defs, no_lift);  // enters CombatAndLeapfrog, dt < 2.5 s -> FT-1 holds
    NC_CHECK(st.phase == AssaultPhase::CombatAndLeapfrog);
    NC_CHECK(st.attackers[0].directive.kind == UnitDirectiveKind::Engage);
    NC_CHECK(st.attackers[4].directive.kind == UnitDirectiveKind::None);

    // Flanker defender steps within 15 m of FT-1 on the same floor -> immediate self-defense Engage!
    const std::vector<DefenderSnapshot> flank_defs = {
        {92002ULL, {60.0, 0.0, 0.0}, true},
        {92003ULL, {15.0, 0.0, 0.0}, true},
    };
    StepAssault(st, 0.5f, flank_defs, no_lift);
    NC_CHECK(st.attackers[4].directive.kind == UnitDirectiveKind::Engage);
    NC_CHECK(st.attackers[4].directive.target_entity_hash == 92003ULL);
  }

  // 3. Back-to-front elevator boarding stagger (cab_slot 0 -> 1 -> 2 -> 3):
  // All 4 riders stand ready at the doorway; only one rider steps into the
  // narrow doorway at a time with hybrid clearance (>= 1.5 m) + time (0.7-1.5 s).
  {
    GarrisonNodeAnchors tower;
    tower.node_id = 7182;
    tower.code = "test_board_stagger";
    tower.size = NodeSize::Small;
    tower.type = NodeType::Economy;
    tower.initial_faction_id = 2;
    tower.staging_pos = {0.0, 0.0, 10.0};
    tower.breach_points = {{10.0, 0.0, 10.0}};
    tower.interior_waypoints = {{14.0, 2.0, 50.0}};
    tower.boss_seat = {25.0, 2.0, 50.0};
    tower.lift_links = {{"12345", 0, 1, 10.0, 50.0, 4}};

    auto st = CreateAssaultPlan(tower, 1, 2, tech, 7182, 4);
    // Ordered distances so slot i gets cab_slot == i (0..3).
    const double start_x[4] = {14.2, 14.4, 14.6, 14.8};
    for (size_t i = 0; i < 4; ++i) {
      st.attackers[i].entity_hash = 78200ULL + i;
      st.attackers[i].spawned = true;
      st.attackers[i].alive = true;
      st.attackers[i].pos = {start_x[i], 2.0, 10.0};
    }
    const std::vector<DefenderSnapshot> defs = {{92004ULL, tower.boss_seat, true}};
    LiftTelemetry lift{true, false, false, {10.0, 2.0, 10.0}};
    lift.active_floor = 0;
    lift.exit_dx = 1.0;

    auto directed_to_cab = [&](size_t idx) {
      return st.attackers[idx].directive.kind == UnitDirectiveKind::MoveTo &&
             std::hypot(st.attackers[idx].directive.target_pos.x - 10.0,
                        st.attackers[idx].directive.target_pos.y - 2.0) < 0.75;
    };

    StepAssault(st, 0.5f, defs, lift);  // Rally -> LiftTransit -> CallingCab -> Boarding
    NC_CHECK(st.lift_state == LiftWaveState::Boarding);
    for (size_t i = 0; i < 4; ++i) NC_CHECK(st.attackers[i].cab_slot == static_cast<int32_t>(i));

    // Doors open at elapsed = 1.5 s: ONLY cab_slot 0 (back-left) steps in!
    StepAssault(st, 1.5f, defs, lift);
    NC_CHECK(directed_to_cab(0));
    NC_CHECK(!directed_to_cab(1));
    NC_CHECK(!directed_to_cab(2));
    NC_CHECK(!directed_to_cab(3));

    // Slot 0 moves 2.5 m toward cab, but only 1.0 s (< 1.2 s min) elapsed -> slot 1 holds.
    st.attackers[0].pos = {11.7, 2.0, 10.0};
    StepAssault(st, 0.5f, defs, lift);
    StepAssault(st, 0.5f, defs, lift);
    NC_CHECK(directed_to_cab(0));
    NC_CHECK(!directed_to_cab(1));

    // Another 0.5 s (1.5 s >= 1.2 s min, slot 0 cleared >= 2.2 m) -> slot 1 releases!
    StepAssault(st, 0.5f, defs, lift);
    NC_CHECK(directed_to_cab(0));
    NC_CHECK(directed_to_cab(1));
    NC_CHECK(!directed_to_cab(2));
    NC_CHECK(!directed_to_cab(3));

    // Slot 1 stalls (0 m moved) for 2.5 s (max_delay_sec) -> fail-open releases slot 2!
    StepAssault(st, 1.0f, defs, lift);
    StepAssault(st, 1.0f, defs, lift);
    NC_CHECK(!directed_to_cab(2));  // 2.0 s < 2.5 s max cap
    StepAssault(st, 0.5f, defs, lift);
    NC_CHECK(directed_to_cab(2));   // 2.5 s >= 2.5 s fail-open
    NC_CHECK(!directed_to_cab(3));

    // Slot 2 steps all the way inside cab (completed) -> slot 3 releases on next tick!
    st.attackers[2].pos = {10.36, 1.52, 10.0};
    StepAssault(st, 0.5f, defs, lift);
    NC_CHECK(directed_to_cab(3));
  }
}

// S17: the QC log reports attackers that boarded a lift wave and reached the
// target floor through it. A plan without a lift keeps both at 0.
void TestAssaultLiftProgressCounts() {
  using namespace neon::sim;

  GarrisonNodeAnchors tower;
  tower.node_id = 7171;
  tower.code = "test_lift_counts";
  tower.size = NodeSize::Small;
  tower.type = NodeType::Economy;
  tower.initial_faction_id = 2;
  tower.staging_pos = {0.0, 0.0, 10.0};
  tower.breach_points = {{10.0, 0.0, 10.0}};
  tower.interior_waypoints = {{10.0, 5.0, 50.0}};
  tower.boss_seat = {10.0, 15.0, 50.0};
  tower.lift_links = {{"12345", 0, 1, 10.0, 50.0, 4}};

  const FactionTechTiers tech{2, 2, 1, 1};
  auto st = CreateAssaultPlan(tower, 1, 2, tech, 7101, 6);
  NC_CHECK(st.requires_lift);
  NC_CHECK(CountLiftBoardedAttackers(st) == 0);
  NC_CHECK(CountLiftArrivedAttackers(st) == 0);

  for (size_t i = 0; i < st.attackers.size(); ++i) {
    st.attackers[i].entity_hash = 72000ULL + i;
    st.attackers[i].spawned = true;
    st.attackers[i].alive = true;
    st.attackers[i].pos = {10.0, -3.0, 10.0};
  }
  const std::vector<DefenderSnapshot> defs = {{91001ULL, tower.boss_seat, true}};
  LiftTelemetry lift{true, false, false, {10.0, 2.0, 50.0}};

  StepAssault(st, 2.5f, defs, lift);  // CallingCab
  StepAssault(st, 7.0f, defs, lift);  // FT-1 releases while waiting in CallingCab
  // The rally at the lift and boarding hold through combat: the squad shares
  // threats, so units still waiting enter combat with guards they can't reach.
  NC_CHECK(st.attackers[5].directive.kind == UnitDirectiveKind::MoveTo);
  NC_CHECK(st.attackers[5].directive.keep_in_combat);
  lift.cab_pos = {10.0, 2.0, 10.0};
  StepAssault(st, 2.5f, defs, lift);  // Boarding wave 1 (4 of 6)
  NC_CHECK(st.lift_state == LiftWaveState::Boarding);
  NC_CHECK(CountLiftBoardedAttackers(st) == 4);

  for (size_t i = 0; i < 4; ++i) st.attackers[i].pos = {10.0, 2.0, 10.0};
  StepAssault(st, 2.5f, defs, lift);  // all aboard -> Riding
  NC_CHECK(st.lift_state == LiftWaveState::Riding);
  // Everyone in the car is attached to it for the ride.
  for (size_t i = 0; i < 4; ++i) {
    NC_CHECK(st.attackers[i].directive.kind == UnitDirectiveKind::RideLift);
  }
  // Carried riders pass the target height before the car stops: they stay in
  // the wave and arrive with the car, not on their own.
  lift.is_moving = true;
  lift.cab_pos = {10.0, 2.0, 48.0};
  for (size_t i = 0; i < 4; ++i) st.attackers[i].pos = {10.0, 2.0, 48.0};
  StepAssault(st, 2.5f, defs, lift);
  NC_CHECK(st.lift_state == LiftWaveState::Riding);
  NC_CHECK(CountLiftArrivedAttackers(st) == 0);
  // The car stops: two riders came with it, two stayed at the old floor.
  lift.is_moving = false;
  lift.cab_pos = {10.0, 2.0, 50.0};
  lift.exit_dx = -1.0;  // the car's door faces -x
  lift.exit_dy = 0.0;
  for (size_t i = 0; i < 2; ++i) st.attackers[i].pos = {10.0, 2.0, 50.0};
  for (size_t i = 2; i < 4; ++i) st.attackers[i].pos = {10.0, 2.0, 10.0};
  StepAssault(st, 2.5f, defs, lift);  // arrived -> Disembarking
  NC_CHECK(st.lift_state == LiftWaveState::Disembarking);
  NC_CHECK(CountLiftArrivedAttackers(st) == 4);
  NC_CHECK(st.lift_riders_carried == 2);
  NC_CHECK(st.lift_riders_placed == 2);
  // The carried two are detached inside the car; the two left behind land on
  // open walkable LobbySpot floor (never inside the roofed cab collider).
  for (size_t i = 0; i < 2; ++i) {
    NC_CHECK(st.attackers[i].directive.kind == UnitDirectiveKind::LeaveLift);
    NC_CHECK(st.attackers[i].in_lift_wave);
  }
  for (size_t i = 2; i < 4; ++i) {
    const auto& tp = st.attackers[i].directive;
    NC_CHECK(tp.kind == UnitDirectiveKind::Teleport);
    NC_CHECK(std::abs(tp.target_pos.z - 50.3) < 0.01);
    NC_CHECK(tp.target_pos.x <= 10.0 - 3.0);
    NC_CHECK(!st.attackers[i].in_lift_wave);
  }
  // S18: the riders are past the ground-floor entrance (waypoint 0), so on the
  // target floor they head for the lift exit, never back to the entrance.
  for (size_t i = 0; i < 4; ++i) NC_CHECK(st.attackers[i].waypoint_index >= 1);
  for (size_t i = 0; i < 2; ++i) st.attackers[i].pos = {10.0, 2.0, 50.0};
  for (size_t i = 2; i < 4; ++i) st.attackers[i].pos = {4.8, 2.0, 50.0};
  StepAssault(st, 6.0f, defs, lift);  // carried riders still in the car: the car waits
  NC_CHECK(st.lift_state == LiftWaveState::Disembarking);
  // Each carried rider walks out of the car's door (its -x side, not toward the
  // room at (10,15)) to its own spot clear of the doorway, and keeps that order
  // through combat.
  for (size_t i = 0; i < 2; ++i) {
    const auto& d = st.attackers[i].directive;
    NC_CHECK(d.kind == UnitDirectiveKind::MoveTo);
    NC_CHECK(d.keep_in_combat);
    NC_CHECK(d.target_pos.x <= 10.0 - 3.0);
    NC_CHECK(std::abs(d.target_pos.y - 2.0) <= 1.0);
    NC_CHECK(std::abs(d.target_pos.z - 50.0) < 1.0);
  }
  NC_CHECK(st.attackers[0].directive.target_pos.x != st.attackers[1].directive.target_pos.x ||
           st.attackers[0].directive.target_pos.y != st.attackers[1].directive.target_pos.y);
  // One carried rider never leaves: when the car must go, it lands in the lobby.
  st.attackers[1].pos = {10.0, 7.0, 50.0};
  StepAssault(st, 10.0f, defs, lift);  // past the 15 s limit -> fetch the next
  NC_CHECK(st.lift_state == LiftWaveState::CallingCab);
  NC_CHECK(st.attackers[0].directive.kind == UnitDirectiveKind::Teleport);
  NC_CHECK(st.attackers[0].directive.target_pos.x <= 10.0 - 3.0);
  NC_CHECK(st.lift_exit_teleports == 1);

  // S18: a car whose height never reads as the target floor (the raid used to
  // read the static LiftDevice entity) still arrives once the lift reports it
  // stopped at that floor; the wave then lands on the floor's own height.
  auto st2 = CreateAssaultPlan(tower, 1, 2, tech, 7103, 4);
  for (size_t i = 0; i < st2.attackers.size(); ++i) {
    st2.attackers[i].entity_hash = 73000ULL + i;
    st2.attackers[i].spawned = true;
    st2.attackers[i].alive = true;
    st2.attackers[i].pos = {10.0, 2.0, 10.0};
  }
  LiftTelemetry stuck{true, false, false, {10.0, 2.0, 10.0}};
  stuck.active_floor = 0;
  StepAssault(st2, 2.5f, defs, stuck);  // RallyAndAdvance -> LiftTransit (cab here)
  StepAssault(st2, 2.5f, defs, stuck);
  StepAssault(st2, 2.5f, defs, stuck);  // boarded -> Riding
  NC_CHECK(st2.lift_state == LiftWaveState::Riding);
  StepAssault(st2, 2.5f, defs, stuck);  // still floor 0: no arrival
  NC_CHECK(st2.lift_state == LiftWaveState::Riding);
  stuck.active_floor = 1;
  StepAssault(st2, 2.5f, defs, stuck);
  NC_CHECK(st2.lift_state == LiftWaveState::Disembarking);
  NC_CHECK(st2.attackers[0].directive.kind == UnitDirectiveKind::Teleport);
  NC_CHECK(std::abs(st2.attackers[0].directive.target_pos.z - 50.3) < 0.01);

  // A plan without a lift link counts nothing, even though every attacker is
  // marked as already on the target floor.
  GarrisonNodeAnchors flat;
  flat.node_id = 7172;
  flat.code = "test_no_lift";
  flat.size = NodeSize::Small;
  flat.type = NodeType::Economy;
  flat.initial_faction_id = 2;
  flat.staging_pos = {0.0, 0.0, 0.0};
  flat.breach_points = {{10.0, 0.0, 0.0}};
  flat.boss_seat = {20.0, 0.0, 0.0};
  auto flat_st = CreateAssaultPlan(flat, 1, 2, tech, 7102, 4);
  NC_CHECK(!flat_st.requires_lift);
  NC_CHECK(CountLiftBoardedAttackers(flat_st) == 0);
  NC_CHECK(CountLiftArrivedAttackers(flat_st) == 0);
}

void TestGenericAssaultAndLiftStateMachine(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  NC_CHECK(world.Open(world_db_path, true, err));

  // 1. Ground-level 4-phase assault on pilot node loc_sts_wat_nid_01 (Autowerks).
  {
    const auto* node = world.FindGarrisonNodeByCode("loc_sts_wat_nid_01");
    NC_CHECK(node != nullptr);
    if (node != nullptr) {
      NC_CHECK(!node->breach_points.empty());
      NC_CHECK(!node->interior_waypoints.empty());

      FactionTechTiers atk_tech{3, 2, 1, 1};
      auto st = CreateAssaultPlan(*node, 1 /* Maelstrom */, node->initial_faction_id, atk_tech, 1001);
      NC_CHECK(st.phase == AssaultPhase::RallyAndAdvance);
      NC_CHECK(!st.requires_lift);
      NC_CHECK(st.attackers.size() == 16);  // medium node default (D1)
      NC_CHECK(st.attackers[0].is_captain && !st.attackers[0].captain_display_name.empty());

      // Spawn all attackers at staging_pos.
      for (size_t i = 0; i < st.attackers.size(); ++i) {
        st.attackers[i].entity_hash = 50000ULL + i;
        st.attackers[i].spawned = true;
        st.attackers[i].alive = true;
        st.attackers[i].pos = st.attackers[i].spawn_pos;
      }

      const GarrisonPoint far_def{
          node->interior_waypoints.front().x + 12.0,
          node->interior_waypoints.front().y,
          node->interior_waypoints.front().z,
      };
      std::vector<DefenderSnapshot> defs = {
          {90001ULL, far_def, true},
          {90002ULL, node->interior_waypoints.front(), true},
      };
      LiftTelemetry no_lift{};

      // Phase 1: Rally & Advance -> attackers move toward breach point.
      StepAssault(st, 2.5f, defs, no_lift);
      NC_CHECK(st.phase == AssaultPhase::RallyAndAdvance);
      NC_CHECK(st.attackers[0].directive.kind == UnitDirectiveKind::MoveTo);

      // Move squad within 20 m of defender -> Phase 2/3 Combat & Leapfrog + Engage.
      for (auto& u : st.attackers) {
        u.pos = node->interior_waypoints.front();
      }
      StepAssault(st, 2.5f, defs, no_lift);
      NC_CHECK(st.phase == AssaultPhase::CombatAndLeapfrog);
      NC_CHECK(st.attackers[0].directive.kind == UnitDirectiveKind::Engage);
      NC_CHECK(st.attackers[0].directive.target_entity_hash == 90002ULL);

      // Squad command overrides: Follow & Hold.
      st.squad_command = SquadCommandMode::Follow;
      StepAssault(st, 2.5f, defs, no_lift);
      NC_CHECK(st.attackers[0].directive.kind == UnitDirectiveKind::FollowPlayer);
      st.squad_command = SquadCommandMode::Hold;
      StepAssault(st, 2.5f, defs, no_lift);
      NC_CHECK(st.attackers[0].directive.kind == UnitDirectiveKind::Hold);
      st.squad_command = SquadCommandMode::Auto;

      // Phase 4: All defenders eliminated -> CaptureHandover.
      defs[0].alive = false;
      defs[1].alive = false;
      StepAssault(st, 2.5f, defs, no_lift);
      NC_CHECK(st.phase == AssaultPhase::CaptureHandover);
    }
  }

  // 2. Vertical elevator boarding wave machine (Q4 full-squad gate + Z-height arrival check!).
  {
    GarrisonNodeAnchors tower;
    tower.node_id = 999;
    tower.code = "test_penthouse";
    tower.size = NodeSize::Small;
    tower.type = NodeType::Economy;
    tower.initial_faction_id = 2;
    tower.staging_pos = {0.0, 0.0, 10.0};
    tower.breach_points = {{10.0, 0.0, 10.0}};
    tower.interior_waypoints = {{10.0, 5.0, 50.0}};
    tower.boss_seat = {10.0, 15.0, 50.0};
    tower.lift_links = {{"12345", 0, 1, 10.0, 50.0, 4}};

    FactionTechTiers atk_tech{2, 2, 1, 1};
    auto st = CreateAssaultPlan(tower, 1, 2, atk_tech, 2002, 6);
    NC_CHECK(st.requires_lift);
    NC_CHECK(st.attackers.size() == 6);  // 6 attackers > cab_capacity 4 -> 2 waves!

    for (size_t i = 0; i < st.attackers.size(); ++i) {
      st.attackers[i].entity_hash = 60000ULL + i;
      st.attackers[i].spawned = true;
      st.attackers[i].alive = true;
      st.attackers[i].pos = {10.0, -3.0, 10.0};  // reached lift lobby (5 m outside cab center)
    }
    std::vector<DefenderSnapshot> defs = {{91001ULL, tower.boss_seat, true}};
    LiftTelemetry lift{true, false, false, {10.0, 2.0, 50.0}};  // cab starts upstairs!

    // Enter LiftTransit and call cab down to floor 0 (z=10).
    StepAssault(st, 2.5f, defs, lift);
    NC_CHECK(st.phase == AssaultPhase::LiftTransit);
    NC_CHECK(st.lift_state == LiftWaveState::CallingCab);
    NC_CHECK(st.pending_lift_floor == 0);

    // Cab arrives at ground Z=10 -> transitions to Boarding Wave 1 (4 units).
    lift.cab_pos = {10.0, 2.0, 10.0};
    StepAssault(st, 2.5f, defs, lift);
    NC_CHECK(st.lift_state == LiftWaveState::Boarding);

    // Only 3 of 4 inside at t=5s -> full-squad boarding gate MUST hold (not depart yet!).
    for (size_t i = 0; i < 3; ++i) st.attackers[i].pos = {10.0, 2.0, 10.0};
    StepAssault(st, 2.5f, defs, lift);
    NC_CHECK(st.lift_state == LiftWaveState::Boarding);
    NC_CHECK(st.pending_lift_floor == -1);

    // 4th unit enters cab -> departs immediately for floor 1!
    st.attackers[3].pos = {10.2, 2.2, 10.0};
    StepAssault(st, 2.5f, defs, lift);
    NC_CHECK(st.lift_state == LiftWaveState::Riding);
    NC_CHECK(st.pending_lift_floor == 1);

    // Cab still at Z=15 (not arrived yet!) -> MUST stay Riding!
    lift.is_moving = false;
    lift.cab_pos = {10.0, 2.0, 15.0};
    StepAssault(st, 2.0f, defs, lift);
    NC_CHECK(st.lift_state == LiftWaveState::Riding);

    // Cab reaches Z=50 -> Disembarking, then cycles back to CallingCab for Wave 2 (remaining 2 units)!
    lift.cab_pos = {10.0, 2.0, 50.0};
    StepAssault(st, 2.5f, defs, lift);
    NC_CHECK(st.lift_state == LiftWaveState::Disembarking);
    // S18: the wave was placed in the lobby, out of the car (the car only
    // leaves for wave 2 once nobody is inside it).
    for (size_t i = 0; i < 4; ++i) st.attackers[i].pos = {10.0, 6.5, 50.0};

    // After disembark timer -> Wave 2 CallingCab while Wave 1 fights upstairs!
    StepAssault(st, 5.0f, defs, lift);
    NC_CHECK(st.phase == AssaultPhase::LiftTransit);
    NC_CHECK(st.lift_state == LiftWaveState::CallingCab);
    NC_CHECK(st.attackers[0].reached_target_floor);
    NC_CHECK(st.attackers[0].directive.kind == UnitDirectiveKind::Engage);
    NC_CHECK(!st.attackers[4].reached_target_floor);
  }

  world.Close();
}

void TestVehicleTransitLedgerAndConvoy(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  NC_CHECK(world.Open(world_db_path, true, err));

  const auto* orig = world.FindGarrisonNodeByCode("loc_sts_wat_kab_102_cargo");
  const auto* dest = world.FindGarrisonNodeByCode("loc_sts_wat_nid_01");
  NC_CHECK(orig != nullptr && dest != nullptr);
  if (orig == nullptr || dest == nullptr) return;

  const auto path = world.FindRoadPathBetween(
      orig->staging_pos.x, orig->staging_pos.y, orig->staging_pos.z,
      dest->staging_pos.x, dest->staging_pos.y, dest->staging_pos.z, 750.0);
  NC_CHECK(path.found && path.waypoints.size() >= 2U);

  std::vector<TransitWaypoint> route;
  route.reserve(path.waypoints.size());
  for (const auto& rwp : path.waypoints) {
    const float speed_mps = rwp.speed_kph > 1.0f ? (rwp.speed_kph / 3.6f) : 15.0f;
    route.push_back(TransitWaypoint{rwp.node_id, rwp.chunk_id, {rwp.x, rwp.y, rwp.z}, 0.0f, speed_mps, rwp.is_tunnel});
  }

  TransitLedger ledger;

  // 1. Single-vehicle VIP transport (1 car, generated VIP name, vehicle tier-driven).
  const int32_t vip_tid = ledger.ScheduleTransit(
      TransitKind::VipTransport, 20 /* Arasaka */, FactionTechTiers{3, 3, 4, 1},
      orig->node_id, dest->node_id, route, 0, 0);
  NC_CHECK(vip_tid > 0);
  const auto* vip = ledger.Find(vip_tid);
  NC_CHECK(vip != nullptr);
  if (vip != nullptr) {
    NC_CHECK(vip->status == TransitStatus::Abstract);
    NC_CHECK(vip->vehicles.size() == 1U);
    NC_CHECK(vip->vehicles[0].vehicle_record_id == "Vehicle.v_sport1_herrera_outlaw");
    NC_CHECK(!vip->vehicles[0].vip_display_name.empty());
  }

  // 2. Multi-vehicle Supply Convoy derivative (2 cars, staggered spawns, offscreen advance -> arrival).
  const int32_t convoy_tid = ledger.ScheduleTransit(
      TransitKind::SupplyConvoy, 11 /* The Mox */, FactionTechTiers{2, 2, 2, 1},
      orig->node_id, dest->node_id, route, 2, 50);
  NC_CHECK(convoy_tid > 0);
  const auto* conv = ledger.Find(convoy_tid);
  NC_CHECK(conv != nullptr && conv->vehicles.size() == 2U);
  const auto lead_spawn = ledger.ComputeVehicleSpawnPos(convoy_tid, 0);
  const auto escort_spawn = ledger.ComputeVehicleSpawnPos(convoy_tid, 1);
  NC_CHECK(std::hypot(lead_spawn.x - escort_spawn.x, lead_spawn.y - escort_spawn.y) >= 10.0);

  // Advance offscreen 10 seconds -> moves along road graph; FindNearestAbstract detects VIP car.
  NC_CHECK(ledger.AdvanceAbstract(10.0f) == 2);
  const auto* vip_moved = ledger.Find(vip_tid);
  NC_CHECK(vip_moved->distance_traveled_m >= 100.0);
  NC_CHECK(ledger.FindNearestAbstractToStream(
               vip_moved->current_pos.x, vip_moved->current_pos.y, vip_moved->current_pos.z, 50.0) == vip_tid);

  // Materialize VIP car, sync live position, verify VIP assassination -> Intercepted!
  NC_CHECK(ledger.MarkMaterialized(vip_tid));
  NC_CHECK(ledger.SyncMaterializedLead(
               vip_tid,
               vip_moved->current_pos.x, vip_moved->current_pos.y, vip_moved->current_pos.z,
               true, true, true, true) == TransitStatus::Materialized);
  NC_CHECK(ledger.SyncMaterializedLead(
               vip_tid,
               vip_moved->current_pos.x, vip_moved->current_pos.y, vip_moved->current_pos.z,
               true, true, false /* VIP assassinated */, false) == TransitStatus::Intercepted);

  // Advance Supply Convoy offscreen until Arrived!
  for (int i = 0; i < 60 && ledger.Find(convoy_tid)->status == TransitStatus::Abstract; ++i) {
    ledger.AdvanceAbstract(10.0f);
  }
  NC_CHECK(ledger.Find(convoy_tid)->status == TransitStatus::Arrived);

  // 3. Curated road stops, upstream off-screen spawn anchors, 2-car Maelstrom
  // raid convoy (7 NPCs + V in Car 0 seat_front_right), StagingApproach ->
  // WaitingForPlayer -> Materialized (keeps driving if V exits mid-ride!) ->
  // Dismounting (staggered car-by-car) -> HandedOff!
  {
    const auto* totentanz = world.FindGarrisonNodeByCode("loc_sq011_totentanz");
    const auto* motel = world.FindGarrisonNodeByCode("loc_sts_wat_nid_03_abandoned_motel");
    NC_CHECK(totentanz != nullptr && motel != nullptr);
    if (totentanz != nullptr && motel != nullptr) {
      const auto stop_orig = world.ResolveNodeRoadStop(totentanz->node_id);
      const auto stop_dest = world.ResolveNodeRoadStop(motel->node_id);
      NC_CHECK(stop_orig.valid && stop_orig.is_curated && stop_orig.road_node_id == 7695);
      NC_CHECK(stop_dest.valid && stop_dest.is_curated && stop_dest.road_node_id == 9694);

      // Verify assault planning selects the ground-floor motel entrance (Breach 1, z~18.2)
      // over the elevated 2nd-floor balcony (Breach 0, z~22.2) when approaching from the street.
      const auto motel_plan = CreateAssaultPlan(
          *motel, 1, motel->initial_faction_id, FactionTechTiers{2, 2, 2, 1, 1},
          42ULL, 7, OrgKind::Gang, 0, &stop_dest.dismount_walk_pos);
      NC_CHECK(!motel_plan.assault_waypoints.empty());
      NC_CHECK(std::abs(motel_plan.assault_waypoints.front().z - stop_dest.dismount_walk_pos.z) <= 2.5);

      const auto main_path = world.FindRoadPathBetweenNodes(totentanz->node_id, motel->node_id);
      NC_CHECK(main_path.found && main_path.waypoints.size() >= 10U);
      NC_CHECK(main_path.total_length_m >= 350.0 && main_path.total_length_m <= 600.0);

      const auto upstream = world.FindUpstreamRoadAnchors(stop_orig.road_node_id, 150.0, 250.0, 130.0, 16);
      NC_CHECK(upstream.size() >= 8U);
      NC_CHECK(upstream.front().clean_lane);
      const auto upstream_near = world.FindUpstreamRoadAnchors(stop_orig.road_node_id, 95.0, 205.0, 85.0, 24);
      NC_CHECK(!upstream_near.empty() && upstream_near.front().road_node_id == 6128 && upstream_near.front().clean_lane);
      int32_t clean_near_count = 0;
      for (const auto& anc : upstream_near) {
        if (anc.clean_lane) ++clean_near_count;
      }
      NC_CHECK(clean_near_count >= 2);
      const auto spawn_rn = upstream.front().road_node_id;
      const auto approach_path = world.FindRoadPath(spawn_rn, stop_orig.road_node_id);
      NC_CHECK(approach_path.found && approach_path.waypoints.size() >= 2U);

      auto to_wps = [](const RoadPathResult& rp) {
        std::vector<TransitWaypoint> wps;
        wps.reserve(rp.waypoints.size());
        for (const auto& w : rp.waypoints) {
          const float spd = w.speed_kph > 1.0f ? (w.speed_kph / 3.6f) : 14.0f;
          wps.push_back(TransitWaypoint{w.node_id, w.chunk_id, {w.x, w.y, w.z}, 0.0f, spd, w.is_tunnel});
        }
        return wps;
      };
      auto to_poses = [](const std::vector<RoadLanePose>& lanes) {
        std::vector<TransitPose> ps;
        ps.reserve(lanes.size());
        for (const auto& l : lanes) ps.push_back(TransitPose{l.pos, l.yaw_deg});
        return ps;
      };

      RaidConvoyRequest req;
      req.attacker_faction_id = 1;  // Maelstrom
      req.defender_faction_id = motel->initial_faction_id;
      req.origin_node_id = totentanz->node_id;
      req.dest_node_id = motel->node_id;
      req.squad_size = 8;           // 2 cars of 4: 7 NPCs + V
      req.player_in_squad = true;
      req.tech = FactionTechTiers{2, 2, 2, 1, 1};
      req.approach_route = to_wps(approach_path);
      req.main_route = to_wps(main_path);
      req.spawn_poses = to_poses(world.SampleUpstreamRoadPositions(spawn_rn, 2, 12.0));
      req.stage_stop_poses = to_poses(world.SampleUpstreamRoadPositions(stop_orig.road_node_id, 2, 12.0));
      req.target_stop_poses = to_poses(world.SampleUpstreamRoadPositions(stop_dest.road_node_id, 2, 12.0));
      req.stage_walk_pos = stop_orig.dismount_walk_pos;
      req.target_walk_pos = stop_dest.dismount_walk_pos;
      NC_CHECK(req.spawn_poses.size() == 2U);
      NC_CHECK(req.stage_stop_poses.size() == 2U);
      NC_CHECK(req.target_stop_poses.size() == 2U);

      const int32_t raid_tid = ledger.ScheduleRaidConvoy(req);
      NC_CHECK(raid_tid > 0);
      const auto* rt = ledger.Find(raid_tid);
      NC_CHECK(rt != nullptr);
      if (rt != nullptr) {
        NC_CHECK(rt->status == TransitStatus::StagingApproach);
        NC_CHECK(rt->vehicles.size() == 2U);
        // Car 0: seats 0, 2, 3 occupied by NPCs; seat 1 reserved open for V!
        NC_CHECK(rt->vehicles[0].occupants[0].occupied);
        NC_CHECK(!rt->vehicles[0].occupants[1].occupied && rt->vehicles[0].occupants[1].reserved_for_player);
        NC_CHECK(rt->vehicles[0].occupants[2].occupied);
        NC_CHECK(rt->vehicles[0].occupants[3].occupied);
        // Car 1: all 4 seats occupied by NPCs -> total 7 NPCs + V = 8 slots.
        int32_t total_npcs = 0;
        for (const auto& v : rt->vehicles) {
          for (const auto& o : v.occupants) {
            if (o.occupied) ++total_npcs;
          }
        }
        NC_CHECK(total_npcs == 7);

        // Car 0 stops ~20 m shy of stage_stop_pose (traffic/curb braking) for 2 s:
        // transitions immediately to WaitingForPlayer while Car 1 finishes pulling up.
        ledger.UpdateVehicleTelemetry(
            raid_tid, 0, req.stage_stop_poses[0].pos.x + 20.0, req.stage_stop_poses[0].pos.y,
            req.stage_stop_poses[0].pos.z, true, true, 3, 3);
        ledger.UpdateVehicleTelemetry(
            raid_tid, 1, req.stage_stop_poses[1].pos.x + 45.0, req.stage_stop_poses[1].pos.y,
            req.stage_stop_poses[1].pos.z, true, true, 4, 4);
        NC_CHECK(ledger.StepMaterializedConvoy(raid_tid, 1.0f, false) == TransitStatus::StagingApproach);
        ledger.UpdateVehicleTelemetry(
            raid_tid, 0, req.stage_stop_poses[0].pos.x + 20.0, req.stage_stop_poses[0].pos.y,
            req.stage_stop_poses[0].pos.z, true, true, 3, 3);
        NC_CHECK(ledger.StepMaterializedConvoy(raid_tid, 1.0f, false) == TransitStatus::StagingApproach);
        ledger.UpdateVehicleTelemetry(
            raid_tid, 0, req.stage_stop_poses[0].pos.x + 20.0, req.stage_stop_poses[0].pos.y,
            req.stage_stop_poses[0].pos.z, true, true, 3, 3);
        NC_CHECK(ledger.StepMaterializedConvoy(raid_tid, 1.0f, false) == TransitStatus::WaitingForPlayer);
        // Car 1 still keeps stage_stop_pose lookahead during WaitingForPlayer until it parks.
        NC_CHECK(!ledger.Find(raid_tid)->vehicles[1].reached_stop);
        ledger.UpdateVehicleTelemetry(
            raid_tid, 1, req.stage_stop_poses[1].pos.x, req.stage_stop_poses[1].pos.y,
            req.stage_stop_poses[1].pos.z, true, true, 4, 4);
        NC_CHECK(ledger.StepMaterializedConvoy(raid_tid, 1.0f, false) == TransitStatus::WaitingForPlayer);
        NC_CHECK(ledger.Find(raid_tid)->vehicles[1].reached_stop);

        // Waits patiently while V hasn't boarded yet.
        NC_CHECK(ledger.StepMaterializedConvoy(raid_tid, 5.0f, false) == TransitStatus::WaitingForPlayer);

        // V boards Car 0 -> brief door-close grace -> departs EnRoute (Materialized)!
        NC_CHECK(ledger.StepMaterializedConvoy(raid_tid, 0.5f, true) == TransitStatus::WaitingForPlayer);
        NC_CHECK(ledger.StepMaterializedConvoy(raid_tid, 0.6f, true) == TransitStatus::Materialized);

        // Owner rule: V jumps out mid-ride -> convoy KEEPS DRIVING to target!
        const auto mid_pt = main_path.waypoints[main_path.waypoints.size() / 2U];
        ledger.UpdateVehicleTelemetry(raid_tid, 0, mid_pt.x, mid_pt.y, mid_pt.z, true, true, 3, 3);
        ledger.UpdateVehicleTelemetry(raid_tid, 1, mid_pt.x - 14.0, mid_pt.y, mid_pt.z, true, true, 4, 4);
        NC_CHECK(ledger.StepMaterializedConvoy(raid_tid, 1.0f, false) == TransitStatus::Materialized);

        // 3b. Verify single-file formation & pace control invariants along a straight synthetic route:
        // continuous polyline projection separates cars 10 m apart, Car 1 holds when Car 0 stops
        // or when Car 1 accidentally pulls ahead, and Fast/Rush pace boosts lead speed cleanly.
        {
          std::vector<TransitWaypoint> straight_rt;
          for (int k = 0; k <= 10; ++k) {
            straight_rt.push_back(TransitWaypoint{
                1000 + k, 1, {0.0, static_cast<double>(k * 50), 18.0}, 0.0f, 15.0f, false});
          }
          RaidConvoyRequest form_req;
          form_req.attacker_faction_id = 1;
          form_req.defender_faction_id = 2;
          form_req.origin_node_id = totentanz->node_id;
          form_req.dest_node_id = motel->node_id;
          form_req.squad_size = 8;
          form_req.player_in_squad = false;
          form_req.tech = FactionTechTiers{2, 2, 2, 1, 1};
          form_req.main_route = straight_rt;
          const int32_t ftid = ledger.ScheduleRaidConvoy(form_req);
          NC_CHECK(ftid > 0);

          // Place Car 0 at y=200m and Car 1 at y=190m (same 50m segment, 10m apart) and stop Car 0.
          ledger.UpdateVehicleTelemetry(ftid, 0, 0.0, 200.0, 18.0, true, true, 4, 4);
          ledger.UpdateVehicleTelemetry(ftid, 1, 0.0, 190.0, 18.0, true, true, 4, 4);
          ledger.StepMaterializedConvoy(ftid, 0.5f, false);
          ledger.UpdateVehicleTelemetry(ftid, 0, 0.0, 200.0, 18.0, true, true, 4, 4);
          ledger.UpdateVehicleTelemetry(ftid, 1, 0.0, 190.0, 18.0, true, true, 4, 4);
          ledger.StepMaterializedConvoy(ftid, 0.5f, false);
          const auto* ft = ledger.Find(ftid);
          NC_CHECK(ft != nullptr);
          if (ft != nullptr) {
            // Continuous projection gives ~10m signed gap; stopped lead forces Car 1 to hold at 0 m/s.
            NC_CHECK(std::abs(ft->vehicles[1].signed_gap_m - 10.0) < 0.5);
            NC_CHECK(ft->vehicles[1].holding_for_headway);
            NC_CHECK(ft->vehicles[1].lookahead_speed_mps < 0.5f);
            NC_CHECK(!ft->vehicles[1].clear_traffic_on_path);

            // If Car 1 accidentally ends up 8m AHEAD of Car 0, it must yield immediately (0 m/s).
            ledger.UpdateVehicleTelemetry(ftid, 0, 0.0, 200.0, 18.0, true, true, 4, 4);
            ledger.UpdateVehicleTelemetry(ftid, 1, 0.0, 208.0, 18.0, true, true, 4, 4);
            ledger.StepMaterializedConvoy(ftid, 0.5f, false);
            NC_CHECK(ft->vehicles[1].signed_gap_m < -7.0);
            NC_CHECK(ft->vehicles[1].holding_for_headway);
            NC_CHECK(ft->vehicles[1].lookahead_speed_mps < 0.5f);

            // If Car 0 stays stopped right behind yielding Car 1 for >= 5 s, Car 1 must
            // break the intersection deadlock by creeping forward cleanly (<= 5.5 m/s).
            for (int ds = 0; ds < 11; ++ds) {
              ledger.UpdateVehicleTelemetry(ftid, 0, 0.0, 200.0, 18.0, true, true, 4, 4);
              ledger.UpdateVehicleTelemetry(ftid, 1, 0.0, 208.0, 18.0, true, true, 4, 4);
              ledger.StepMaterializedConvoy(ftid, 0.5f, false);
            }
            NC_CHECK(!ft->vehicles[1].holding_for_headway);
            NC_CHECK(ft->vehicles[1].lookahead_speed_mps >= 4.0f &&
                     ft->vehicles[1].lookahead_speed_mps <= 5.5f);

            // Kinematic stopping-distance headway: when Car 0 is stopped at y=200m and Car 1
            // is 30m behind (y=170m), Car 1 must already be decelerating (<= 10.5 m/s) instead
            // of closing at 20+ m/s onto Car 0's bumper.
            ledger.UpdateVehicleTelemetry(ftid, 0, 0.0, 200.0, 18.0, true, true, 4, 4);
            ledger.UpdateVehicleTelemetry(ftid, 1, 0.0, 170.0, 18.0, true, true, 4, 4);
            ledger.StepMaterializedConvoy(ftid, 0.5f, false);
            NC_CHECK(ft->vehicles[1].signed_gap_m > 28.0 && ft->vehicles[1].signed_gap_m < 32.0);
            NC_CHECK(ft->vehicles[1].lookahead_speed_mps <= 10.5f);
            NC_CHECK(!ft->vehicles[1].clear_traffic_on_path);

            // Restore normal 18m spacing at speed and verify Normal -> Fast convoy-wide pace scaling
            // (with minSpeed strictly 0 so Cyberpunk's AI always brakes cleanly for corners).
            ledger.UpdateVehicleTelemetry(ftid, 0, 0.0, 220.0, 18.0, true, true, 4, 4);
            ledger.UpdateVehicleTelemetry(ftid, 1, 0.0, 202.0, 18.0, true, true, 4, 4);
            ledger.StepMaterializedConvoy(ftid, 0.5f, false);
            const float spd_normal_lead = ft->vehicles[0].lookahead_speed_mps;
            const float spd_normal_rear = ft->vehicles[1].lookahead_speed_mps;
            NC_CHECK(!ft->vehicles[0].clear_traffic_on_path);
            NC_CHECK(ft->vehicles[0].lookahead_min_speed_mps == 0.0f);
            NC_CHECK(ft->vehicles[1].lookahead_min_speed_mps == 0.0f);
            // Lookahead target must ALWAYS be an exact discrete road_node vertex from
            // straight_rt (every 50 m) or the vehicle's exact curb stop pose — never an
            // off-road interpolated mid-chord point.
            auto is_exact_route_vertex = [&](const GarrisonPoint& pt, const GarrisonPoint& stop_pt) {
              if (std::hypot(pt.x - stop_pt.x, pt.y - stop_pt.y) < 0.1) return true;
              for (const auto& wp : straight_rt) {
                if (std::hypot(pt.x - wp.pos.x, pt.y - wp.pos.y) < 0.1) return true;
              }
              return false;
            };
            NC_CHECK(is_exact_route_vertex(ft->vehicles[0].lookahead_pos, ft->vehicles[0].target_stop_pose.pos));
            NC_CHECK(is_exact_route_vertex(ft->vehicles[1].lookahead_pos, ft->vehicles[1].target_stop_pose.pos));
            NC_CHECK(ft->vehicles[0].lookahead_pos.y >= 295.0 && ft->vehicles[0].lookahead_pos.y <= 355.0);

            NC_CHECK(ledger.SetConvoyPace(ftid, ConvoyPace::Fast));
            const float spd_fast_lead = ft->vehicles[0].lookahead_speed_mps;
            const float spd_fast_rear = ft->vehicles[1].lookahead_speed_mps;
            NC_CHECK(spd_fast_lead > spd_normal_lead + 5.0f);
            NC_CHECK(spd_fast_rear >= spd_normal_rear);
            // Fast mode gives both cars a brisk ~8.5 m/s cornering floor on open road
            // so Cyberpunk's AI does not crawl around corners at 2.1 m/s.
            NC_CHECK(ft->vehicles[0].lookahead_min_speed_mps >= 8.0f &&
                     ft->vehicles[0].lookahead_min_speed_mps <= 9.0f);
            NC_CHECK(ft->vehicles[1].lookahead_min_speed_mps >= 6.0f &&
                     ft->vehicles[1].lookahead_min_speed_mps <= 9.0f);
            NC_CHECK(ft->vehicles[0].clear_traffic_on_path);
            NC_CHECK(ft->vehicles[1].clear_traffic_on_path);

            // When Car 0 slows/stops close ahead (10m), Car 1 drops minSpeed & clear_traffic and holds.
            ledger.UpdateVehicleTelemetry(ftid, 0, 0.0, 220.0, 18.0, true, true, 4, 4);
            ledger.UpdateVehicleTelemetry(ftid, 1, 0.0, 210.0, 18.0, true, true, 4, 4);
            ledger.StepMaterializedConvoy(ftid, 0.5f, false);
            NC_CHECK(ft->vehicles[1].holding_for_headway);
            NC_CHECK(ft->vehicles[1].lookahead_min_speed_mps == 0.0f);
            NC_CHECK(!ft->vehicles[1].clear_traffic_on_path);

            // Near the final curb stop (y=485m / 500m), Fast drops minSpeed to 0 and decelerates smoothly,
            // while a distant moving Car 1 (y=260m -> 285m) keeps full Fast cruise & cornering floor and
            // does NOT dismount early mid-road even after 10 s while Car 0 is parked!
            ledger.UpdateVehicleTelemetry(ftid, 0, 0.0, 485.0, 18.0, true, true, 4, 4);
            ledger.UpdateVehicleTelemetry(ftid, 1, 0.0, 260.0, 18.0, true, true, 4, 4);
            NC_CHECK(ledger.StepMaterializedConvoy(ftid, 0.5f, false) == TransitStatus::Materialized);
            NC_CHECK(ft->vehicles[0].reached_stop);
            NC_CHECK(ft->vehicles[0].dismount_released);
            NC_CHECK(!ft->vehicles[1].reached_stop);
            NC_CHECK(!ft->vehicles[1].dismount_released);
            NC_CHECK(ft->vehicles[0].lookahead_speed_mps <= 7.0f);
            NC_CHECK(ft->vehicles[0].lookahead_min_speed_mps == 0.0f);
            NC_CHECK(!ft->vehicles[0].clear_traffic_on_path);
            NC_CHECK(ft->vehicles[1].lookahead_speed_mps >= 23.0f);
            NC_CHECK(ft->vehicles[1].lookahead_min_speed_mps >= 8.0f);
            NC_CHECK(ft->vehicles[1].clear_traffic_on_path);

            // Advance 10 s while Car 1 keeps driving toward the curb: still Materialized,
            // Car 1 still NOT dismounting until it reaches the curb!
            for (int step = 1; step <= 10; ++step) {
              ledger.UpdateVehicleTelemetry(ftid, 0, 0.0, 485.0, 18.0, true, true, 4, 0);
              ledger.UpdateVehicleTelemetry(ftid, 1, 0.0, 260.0 + step * 15.0, 18.0, true, true, 4, 4);
              NC_CHECK(ledger.StepMaterializedConvoy(ftid, 1.0f, false) == TransitStatus::Materialized);
              NC_CHECK(!ft->vehicles[1].dismount_released);
            }
            // Once Car 1 reaches the disembark stop (y=480m), transition to Dismounting & release Car 1!
            ledger.UpdateVehicleTelemetry(ftid, 0, 0.0, 485.0, 18.0, true, true, 4, 0);
            ledger.UpdateVehicleTelemetry(ftid, 1, 0.0, 480.0, 18.0, true, true, 4, 4);
            NC_CHECK(ledger.StepMaterializedConvoy(ftid, 1.0f, false) == TransitStatus::Dismounting);
            NC_CHECK(ft->vehicles[1].reached_stop);
          }
          ledger.CancelTransit(ftid);

          // Verify long 130 m curved-style edge jumps directly to exact end road_node
          // vertex (never mid-chord) and snaps cleanly to exact curb stop within final 95 m.
          {
            std::vector<TransitWaypoint> long_edge_rt = {
                {2001, 1, {0.0, 0.0, 18.0}, 0.0f, 15.0f, false},
                {2002, 1, {0.0, 40.0, 18.0}, 0.0f, 15.0f, false},
                {2003, 1, {100.0, 120.0, 18.0}, 0.0f, 15.0f, false},  // ~128 m chord edge
                {2004, 1, {100.0, 260.0, 18.0}, 0.0f, 15.0f, false},
            };
            RaidConvoyRequest le_req = form_req;
            le_req.main_route = long_edge_rt;
            const int32_t letid = ledger.ScheduleRaidConvoy(le_req);
            NC_CHECK(letid > 0);
            ledger.UpdateVehicleTelemetry(letid, 0, 0.0, 35.0, 18.0, true, true, 4, 4);
            ledger.StepMaterializedConvoy(letid, 0.5f, false);
            const auto* lt = ledger.Find(letid);
            NC_CHECK(lt != nullptr);
            if (lt != nullptr) {
              // Must pick exact node 2003 (100, 120), NOT interpolated mid-chord!
              NC_CHECK(std::hypot(lt->vehicles[0].lookahead_pos.x - 100.0,
                                  lt->vehicles[0].lookahead_pos.y - 120.0) < 0.1);
              // Within final 95 m, snaps directly to exact stop pose (100, 260).
              ledger.UpdateVehicleTelemetry(letid, 0, 100.0, 190.0, 18.0, true, true, 4, 4);
              ledger.StepMaterializedConvoy(letid, 0.5f, false);
              NC_CHECK(std::hypot(lt->vehicles[0].lookahead_pos.x - lt->vehicles[0].target_stop_pose.pos.x,
                                  lt->vehicles[0].lookahead_pos.y - lt->vehicles[0].target_stop_pose.pos.y) < 0.1);
            }
            ledger.CancelTransit(letid);
          }
        }

        // Both cars arrive at Motel curb -> Dismounting (Car 0 releases first, Car 1 staggered!).
        ledger.UpdateVehicleTelemetry(
            raid_tid, 0, req.target_stop_poses[0].pos.x, req.target_stop_poses[0].pos.y,
            req.target_stop_poses[0].pos.z, true, true, 3, 3);
        ledger.UpdateVehicleTelemetry(
            raid_tid, 1, req.target_stop_poses[1].pos.x, req.target_stop_poses[1].pos.y,
            req.target_stop_poses[1].pos.z, true, true, 4, 4);
        NC_CHECK(ledger.StepMaterializedConvoy(raid_tid, 1.0f, false) == TransitStatus::Dismounting);
        NC_CHECK(ledger.Find(raid_tid)->vehicles[0].dismount_released);
        NC_CHECK(!ledger.Find(raid_tid)->vehicles[1].dismount_released);

        // Car 0 unmounts -> Car 1 releases cleanly -> all unmounted -> HandedOff!
        ledger.UpdateVehicleTelemetry(
            raid_tid, 0, req.target_stop_poses[0].pos.x, req.target_stop_poses[0].pos.y,
            req.target_stop_poses[0].pos.z, true, true, 3, 0);
        NC_CHECK(ledger.StepMaterializedConvoy(raid_tid, 0.5f, false) == TransitStatus::Dismounting);
        NC_CHECK(ledger.Find(raid_tid)->vehicles[1].dismount_released);
        ledger.UpdateVehicleTelemetry(
            raid_tid, 1, req.target_stop_poses[1].pos.x, req.target_stop_poses[1].pos.y,
            req.target_stop_poses[1].pos.z, true, true, 4, 0);
        NC_CHECK(ledger.StepMaterializedConvoy(raid_tid, 0.5f, false) == TransitStatus::HandedOff);
      }

      // 4. Multi-transit streaming & out-of-sight route-slide candidates.
      const int32_t amb_tid = ledger.ScheduleTransit(
          TransitKind::Patrol, 2, FactionTechTiers{2, 2, 2, 1, 1},
          totentanz->node_id, motel->node_id, to_wps(main_path), 1, 0);
      NC_CHECK(amb_tid > 0);
      ledger.AdvanceAbstract(10.0f);
      const auto* amb = ledger.Find(amb_tid);
      const auto stream_ids = ledger.FindAbstractTransitsToStream(
          amb->current_pos.x, amb->current_pos.y, amb->current_pos.z, 0.0, 0.0, 180.0, 3);
      NC_CHECK(!stream_ids.empty() && stream_ids.front() == amb_tid);
      const auto slides = ledger.ComputeRouteSpawnCandidates(amb_tid, 5);
      NC_CHECK(slides.size() >= 3U);
      NC_CHECK(ledger.MarkMaterialized(amb_tid, slides[1].distance_traveled_m));
      NC_CHECK(ledger.Find(amb_tid)->status == TransitStatus::Materialized);
    }
  }

  world.Close();
}

void TestGarrisonContractsAndPersonLedger(const std::string& world_db_path) {
  using namespace neon::sim;
  using namespace neon::store;

  WorldDb world;
  std::string err;
  NC_CHECK(world.Open(world_db_path, true, err));

  // C2: Lore boss records compiled into world.db (non-combat wrapped, Will Gunner name preserved).
  const auto* tower = world.FindGarrisonNodeByCode("loc_arasaka_tower");
  NC_CHECK(tower != nullptr);
  if (tower != nullptr) {
    NC_CHECK(tower->lore_boss_name == "Yorinobu Arasaka");
    NC_CHECK(tower->lore_boss_record_id == "Character.na_lore_boss_yorinobu");
  }
  const auto* h6 = world.FindGarrisonNodeByCode("loc_sts_std_arr_11");
  NC_CHECK(h6 != nullptr);
  if (h6 != nullptr) {
    NC_CHECK(h6->lore_boss_name == "Will Gunner");
    NC_CHECK(h6->lore_boss_record_id.empty());
  }

  // C5: Anchor confidence priority (vanilla posts claimed strictly before generated posts).
  GarrisonNodeAnchors synth_node;
  synth_node.node_id = 999;
  synth_node.code = "test_c5_node";
  synth_node.size = NodeSize::Small;
  synth_node.type = NodeType::Military;
  synth_node.boss_seat = {0.0, 0.0, 0.0};
  synth_node.area_pos = {0.0, 0.0, 0.0};
  // Put generated post closer to boss_seat than vanilla posts to verify confidence wins over distance!
  synth_node.guard_posts = {
      {2.0, 0.0, 0.0},   // generated (closest, must NOT be picked while vanilla exists!)
      {20.0, 0.0, 0.0},  // vanilla
      {25.0, 0.0, 0.0},  // vanilla
      {30.0, 0.0, 0.0},  // vanilla
      {35.0, 0.0, 0.0},  // vanilla
      {40.0, 0.0, 0.0},  // vanilla
      {45.0, 0.0, 0.0},  // vanilla
      {50.0, 0.0, 0.0},  // vanilla
      {55.0, 0.0, 0.0},  // vanilla
      {60.0, 0.0, 0.0},  // vanilla
  };
  synth_node.guard_post_confidence = {2, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  synth_node.patrol_routes = {
      GarrisonPatrolRoute{"test:r_gen", "interior", false, 2, {{10, 0, 0}, {15, 0, 0}}},
      GarrisonPatrolRoute{"test:r_van", "perimeter", true, 0, {{20, 5, 0}, {30, 5, 0}}},
  };

  GarrisonSpec c5_spec;
  c5_spec.faction_id = 20;
  c5_spec.weapons_tier = 2;
  c5_spec.cyberware_tier = 2;
  c5_spec.robotics_tier = 1;
  c5_spec.size = NodeSize::Small;
  c5_spec.type = NodeType::Military;
  c5_spec.node_seed = 42;
  const auto c5_roster = BuildGarrisonRoster(c5_spec);
  const auto c5_slots = PlanGarrisonPlacement(c5_roster, synth_node, 20, 0, "Test Boss");
  bool picked_generated_post = false;
  bool used_vanilla_route_first = false;
  for (const auto& s : c5_slots) {
    if (s.assignment == AssignmentKind::Post && s.spawn_pos.x == 2.0) {
      picked_generated_post = true;
    }
    if (s.assignment == AssignmentKind::Patrol && s.patrol_route_id == "test:r_van" && s.patrol_pingpong) {
      used_vanilla_route_first = true;
    }
  }
  NC_CHECK(!picked_generated_post);
  NC_CHECK(used_vanilla_route_first);

  // C6: Robotics tech tree ladder (T1 none -> T2 recon -> T3 combat -> T4 mech -> T5 elite mech+gunship+android).
  GarrisonSpec rspec;
  rspec.faction_id = 20;
  rspec.weapons_tier = 3;
  rspec.cyberware_tier = 3;
  rspec.size = NodeSize::Large;
  rspec.type = NodeType::Military;
  rspec.node_seed = 77;
  auto count_role = [](const GarrisonRoster& r, GarrisonRole role) {
    int n = 0;
    for (const auto& u : r.units) if (u.role == role) ++n;
    return n;
  };
  rspec.robotics_tier = 1;
  const auto r1 = BuildGarrisonRoster(rspec);
  NC_CHECK(count_role(r1, GarrisonRole::DroneRecon) == 0 && count_role(r1, GarrisonRole::Mech) == 0);
  rspec.robotics_tier = 2;
  const auto r2 = BuildGarrisonRoster(rspec);
  NC_CHECK(count_role(r2, GarrisonRole::DroneRecon) == 1);
  rspec.robotics_tier = 3;
  const auto r3 = BuildGarrisonRoster(rspec);
  NC_CHECK(count_role(r3, GarrisonRole::DroneCombat) >= 1 && count_role(r3, GarrisonRole::Mech) == 0);
  rspec.robotics_tier = 4;
  const auto r4 = BuildGarrisonRoster(rspec);
  NC_CHECK(count_role(r4, GarrisonRole::Mech) >= 1 && count_role(r4, GarrisonRole::Android) == 0);
  rspec.robotics_tier = 5;
  const auto r5 = BuildGarrisonRoster(rspec);
  NC_CHECK(count_role(r5, GarrisonRole::Mech) >= 1);
  NC_CHECK(count_role(r5, GarrisonRole::DroneGunship) >= 1);
  NC_CHECK(count_role(r5, GarrisonRole::Android) >= 1);

  // C8: PersonLedger L12 + L14 state machine.
  PersonLedger people;
  people.SeedFromGarrisonNodes(world.GarrisonNodes());
  NC_CHECK(people.All().size() >= 18U);
  if (tower != nullptr) {
    const auto rb = people.ResolveNodeBosses(tower->node_id, tower->initial_faction_id);
    NC_CHECK(rb.primary != nullptr && rb.primary->display_name == "Yorinobu Arasaka");
    NC_CHECK(people.ResolveActingHqNode(tower->initial_faction_id) == tower->node_id);

    // Away leader relocates to next most valuable node when HQ falls; acting HQ follows leader!
    const int32_t yori_id = rb.primary->person_id;
    NC_CHECK(people.MarkAway(yori_id, 101));
    std::vector<NodeControlInfo> nodes = {
        {tower->node_id, 21 /* Militech captured tower */, false, NodeSize::VeryLarge, NodeType::Economy, tower->area_pos},
        {5001, 20 /* Arasaka */, false, NodeSize::Medium, NodeType::Military, {100, 100, 0}},
        {5002, 20 /* Arasaka */, false, NodeSize::Large, NodeType::Economy, {200, 200, 0}},
    };
    const auto st = people.ReturnFromAction(yori_id, nodes, true /* is_corp */);
    NC_CHECK(st == PersonState::Seated);
    NC_CHECK(people.ResolveActingHqNode(20) == 5002);

    // Capturing 5002 while Yorinobu is seated there kills him permanently!
    const auto cap = people.OnNodeCaptured(5002, 20, 21);
    NC_CHECK(cap.killed_person_ids.size() == 1U && cap.killed_person_ids[0] == yori_id);
    NC_CHECK(people.Find(yori_id)->state == PersonState::Dead);
    NC_CHECK(people.ResolveActingHqNode(20) == 0);
  }

  // Lieutenant away when node falls -> Unseated pool -> re-seated on newly captured node.
  PersonRecord lt;
  lt.display_name = "Pooled Lt";
  lt.faction_id = 1;
  lt.role = PersonRole::Lieutenant;
  lt.state = PersonState::Seated;
  lt.seated_node_id = 6001;
  const int32_t lt_id = people.AddPerson(lt);
  NC_CHECK(people.MarkAway(lt_id, 202));
  std::vector<NodeControlInfo> gang_nodes = {
      {6001, 2 /* lost to Tyger Claws */, false, NodeSize::Small, NodeType::Military, {0, 0, 0}},
      {6002, 1 /* Maelstrom still holds 6002 */, false, NodeSize::Small, NodeType::Military, {50, 0, 0}},
  };
  NC_CHECK(people.ReturnFromAction(lt_id, gang_nodes, false) == PersonState::Unseated);
  const auto recap = people.OnNodeCaptured(6003, 2, 1);
  NC_CHECK(recap.seated_person_id == lt_id);
  NC_CHECK(people.Find(lt_id)->state == PersonState::Seated && people.Find(lt_id)->seated_node_id == 6003);

  // C11/L18: Lizzie's compiles spot_ref + off_duty posts and assigns a healthy off-duty workspot share.
  const auto* lizzies = world.FindGarrisonNodeByCode("loc_q004_lizzys_nightclub");
  NC_CHECK(lizzies != nullptr);
  if (lizzies != nullptr) {
    GarrisonSpec lspec;
    lspec.faction_id = lizzies->initial_faction_id;
    lspec.weapons_tier = 1;
    lspec.cyberware_tier = 1;
    lspec.size = lizzies->size;
    lspec.type = lizzies->type;
    lspec.node_seed = static_cast<uint64_t>(lizzies->node_id) * 0x9E3779B97F4A7C15ULL;
    const auto lroster = BuildGarrisonRoster(lspec);
    const auto lslots = PlanGarrisonPlacement(lroster, *lizzies, lspec.faction_id, 0, lizzies->lore_boss_name);
    int off_duty_count = 0;
    int with_spot_ref = 0;
    for (const auto& s : lslots) {
      if (s.is_off_duty) ++off_duty_count;
      if (!s.spot_ref.empty()) ++with_spot_ref;
    }
    NC_CHECK(off_duty_count >= 3);
    NC_CHECK(with_spot_ref >= 10);
  }

  world.Close();
}

// D5.3/D5.1/D5.2: strict tier-first post claiming and patrol-route crowding/staggering.
void TestGarrisonPlacementTierAndPatrolRules() {
  using namespace neon::sim;

  // 1. Strict Tier 0 -> 1 -> 2 post ordering even when Tier 1/2 posts prefer off-duty.
  {
    GarrisonNodeAnchors node;
    node.node_id = 5150;
    node.code = "test_tier_order";
    node.size = NodeSize::Small;
    node.type = NodeType::Military;
    node.boss_seat = {200.0, 200.0, 0.0};
    node.area_pos = {200.0, 200.0, 0.0};
    node.guard_posts = {
        {10.0, 0.0, 0.0},  // tier 0 on-duty
        {12.0, 0.0, 0.0},  // tier 0 on-duty
        {20.0, 0.0, 0.0},  // tier 1 off-duty
        {22.0, 0.0, 0.0},  // tier 1 on-duty
        {30.0, 0.0, 0.0},  // tier 2 off-duty
        {32.0, 0.0, 0.0},  // tier 2 on-duty
    };
    node.guard_post_confidence = {0, 0, 1, 1, 2, 2};
    node.guard_post_off_duty = {0, 0, 1, 0, 1, 0};
    node.patrol_routes = {
        GarrisonPatrolRoute{"tier:r1", "interior", true, 0, {{100.0, 0.0, 0.0}, {120.0, 0.0, 0.0}}},
    };

    GarrisonSpec spec;
    spec.faction_id = 20;
    spec.weapons_tier = 1;
    spec.cyberware_tier = 1;
    spec.robotics_tier = 1;
    spec.size = NodeSize::Small;
    spec.type = NodeType::Military;
    spec.node_seed = 7;

    const auto roster = BuildGarrisonRoster(spec);
    const auto slots = PlanGarrisonPlacement(roster, node, 20, 0, "Tier Boss");

    auto tier_of_x = [](double x) -> int32_t {
      if (x == 10.0 || x == 12.0) return 0;
      if (x == 20.0 || x == 22.0) return 1;
      if (x == 30.0 || x == 32.0) return 2;
      return -1;  // boss or overflow fallback ring
    };

    int32_t last_tier = -1;
    int32_t claimed_posts = 0;
    for (const auto& s : slots) {
      if (s.is_boss || s.assignment != AssignmentKind::Post) {
        continue;
      }
      const int32_t tier = tier_of_x(s.spawn_pos.x);
      if (tier < 0) {
        continue;
      }
      ++claimed_posts;
      NC_CHECK(tier >= last_tier);  // authored posts must be claimed in non-decreasing tier order
      last_tier = tier;
    }
    NC_CHECK(claimed_posts >= 5);
    NC_CHECK(last_tier == 2);
  }

  // 2. Long pingpong route: patrol budget capped at 3, staggered starts, surplus spills to posts.
  {
    GarrisonNodeAnchors node;
    node.node_id = 6161;
    node.code = "test_patrol_cap";
    node.size = NodeSize::Large;
    node.type = NodeType::Military;
    node.boss_seat = {0.0, 0.0, 0.0};
    node.area_pos = {0.0, 0.0, 60.0};
    node.guard_posts = {{5.0, 0.0, 5.0}, {5.0, 0.0, -5.0}};
    node.patrol_routes = {
        GarrisonPatrolRoute{
            "test:ping_long",
            "perimeter",
            true,
            0,
            {{0.0, 0.0, 0.0}, {20.0, 0.0, 0.0}, {40.0, 0.0, 0.0}, {60.0, 0.0, 0.0}}},
    };

    GarrisonSpec spec;
    spec.faction_id = 20;
    spec.weapons_tier = 1;
    spec.cyberware_tier = 1;
    spec.robotics_tier = 1;
    spec.size = NodeSize::Large;
    spec.type = NodeType::Military;
    spec.node_seed = 11;

    const auto roster = BuildGarrisonRoster(spec);
    const auto slots = PlanGarrisonPlacement(roster, node, 20, 0);

    int32_t on_route = 0;
    int32_t post_count = 0;
    std::vector<GarrisonPoint> starts;
    std::vector<double> first_targets;  // the runtime starts each patrol on index 1
    for (const auto& s : slots) {
      if (s.is_boss) {
        continue;
      }
      if (s.assignment == AssignmentKind::Patrol) {
        NC_CHECK(s.patrol_route_id == "test:ping_long");
        NC_CHECK(s.patrol_pingpong);
        NC_CHECK(s.patrol_points.size() >= 4U);
        // Every leg joins neighbouring route points (x step 20): never a jump
        // across the route.
        for (size_t k = 1; k < s.patrol_points.size(); ++k) {
          NC_CHECK(std::fabs(std::fabs(s.patrol_points[k].x - s.patrol_points[k - 1].x) - 20.0) < 1e-9);
        }
        ++on_route;
        starts.push_back(s.spawn_pos);
        first_targets.push_back(s.patrol_points[1].x);
      } else {
        ++post_count;
      }
    }

    // 60 m route => 1 unit per ~15 m capped at 3, never more than the 4 waypoints.
    NC_CHECK(on_route == 3);
    NC_CHECK(starts.size() == 3U);

    // No two staggered units may share a spawn position.
    for (size_t i = 0; i < starts.size(); ++i) {
      for (size_t j = i + 1; j < starts.size(); ++j) {
        const double dx = starts[i].x - starts[j].x;
        const double dy = starts[i].y - starts[j].y;
        const double dz = starts[i].z - starts[j].z;
        NC_CHECK(dx * dx + dy * dy + dz * dz > 4.0);
      }
    }

    // Two opposite ends plus the midpoint: x = {0, 40, 60}.
    std::vector<double> start_x;
    for (const auto& p : starts) {
      start_x.push_back(p.x);
    }
    std::sort(start_x.begin(), start_x.end());
    NC_CHECK(start_x[0] == 0.0 && start_x[1] == 40.0 && start_x[2] == 60.0);
    // No two staggered units head for the same first waypoint.
    std::sort(first_targets.begin(), first_targets.end());
    NC_CHECK(std::adjacent_find(first_targets.begin(), first_targets.end()) == first_targets.end());

    // Every non-boss unit not placed on the route spilled cleanly into a static post.
    const int32_t non_boss = static_cast<int32_t>(roster.units.size()) - 1;
    NC_CHECK(post_count == non_boss - 3);
  }

  // 3. Short 10 m route holds at most 1 patrol; the remaining patrol budget spills to posts.
  {
    GarrisonNodeAnchors node;
    node.node_id = 6262;
    node.code = "test_patrol_short";
    node.size = NodeSize::Small;
    node.type = NodeType::Military;
    node.boss_seat = {500.0, 0.0, 0.0};
    node.area_pos = {500.0, 0.0, 0.0};
    node.guard_posts = {{510.0, 0.0, 0.0}, {515.0, 0.0, 0.0}, {520.0, 0.0, 0.0}};
    node.patrol_routes = {
        GarrisonPatrolRoute{"test:ping_short", "interior", true, 0, {{500.0, 10.0, 0.0}, {510.0, 10.0, 0.0}}},
    };

    GarrisonSpec spec;
    spec.faction_id = 20;
    spec.weapons_tier = 1;
    spec.cyberware_tier = 1;
    spec.robotics_tier = 1;
    spec.size = NodeSize::Small;
    spec.type = NodeType::Military;
    spec.node_seed = 13;

    const auto roster = BuildGarrisonRoster(spec);
    const auto slots = PlanGarrisonPlacement(roster, node, 20, 0);

    int32_t on_route = 0;
    int32_t post_count = 0;
    for (const auto& s : slots) {
      if (s.is_boss) {
        continue;
      }
      if (s.assignment == AssignmentKind::Patrol) {
        NC_CHECK(s.patrol_route_id == "test:ping_short");
        ++on_route;
      } else {
        ++post_count;
      }
    }
    NC_CHECK(on_route == 1);
    NC_CHECK(post_count == static_cast<int32_t>(roster.units.size()) - 2);
  }

  // 4. Static posts and fallback slots must never overlap a patrol unit's starting waypoint
  // even when generated patrol routes reuse guard_post coordinates.
  {
    GarrisonNodeAnchors node;
    node.node_id = 6363;
    node.code = "test_no_patrol_post_stack";
    node.size = NodeSize::Medium;
    node.type = NodeType::Military;
    node.boss_seat = {0.0, 0.0, 0.0};
    node.area_pos = {0.0, 0.0, 0.0};
    for (int i = 0; i < 16; ++i) {
      node.guard_posts.push_back({10.0 + static_cast<double>(i) * 4.0, 0.0, 0.0});
      node.guard_post_confidence.push_back(0);
      node.guard_post_off_duty.push_back(0);
    }
    // Two generated routes sharing exact guard_post coordinates.
    node.patrol_routes = {
        GarrisonPatrolRoute{
            "test:gen_r1",
            "interior",
            false,
            2,
            {node.guard_posts[0], node.guard_posts[3], node.guard_posts[6]}},
        GarrisonPatrolRoute{
            "test:gen_r2",
            "interior",
            false,
            2,
            {node.guard_posts[1], node.guard_posts[4], node.guard_posts[7]}},
    };

    GarrisonSpec spec;
    spec.faction_id = 20;
    spec.weapons_tier = 1;
    spec.cyberware_tier = 1;
    spec.robotics_tier = 1;
    spec.size = NodeSize::Medium;
    spec.type = NodeType::Military;
    spec.node_seed = 19;

    const auto roster = BuildGarrisonRoster(spec);
    const auto slots = PlanGarrisonPlacement(roster, node, 20, 0);

    for (size_t i = 0; i < slots.size(); ++i) {
      for (size_t j = i + 1; j < slots.size(); ++j) {
        const double dx = slots[i].spawn_pos.x - slots[j].spawn_pos.x;
        const double dy = slots[i].spawn_pos.y - slots[j].spawn_pos.y;
        const double dz = slots[i].spawn_pos.z - slots[j].spawn_pos.z;
        NC_CHECK(dx * dx + dy * dy + dz * dz >= 1.1 * 1.1);
      }
      // Static posts must never occupy ANY active patrol route waypoint (not just starts).
      if (slots[i].assignment == AssignmentKind::Post) {
        for (const auto& s2 : slots) {
          if (s2.assignment != AssignmentKind::Patrol) continue;
          for (const auto& wp : s2.patrol_points) {
            const double dx = slots[i].spawn_pos.x - wp.x;
            const double dy = slots[i].spawn_pos.y - wp.y;
            const double dz = slots[i].spawn_pos.z - wp.z;
            NC_CHECK(dx * dx + dy * dy + dz * dz >= 1.5 * 1.5);
          }
        }
      }
    }
  }

  // 5. Short spline legs (< 2.5 m) collapse cleanly so patrollers always walk real legs,
  // and exhausted boss-guard posts use the spaced fallback ring instead of stacking on area_pos.
  {
    GarrisonNodeAnchors node;
    node.node_id = 6464;
    node.code = "test_short_legs_and_area_pos";
    node.size = NodeSize::Small;
    node.type = NodeType::Military;
    node.boss_seat = {0.0, 0.0, 0.0};
    node.area_pos = {10.0, 0.0, 0.0};  // intentionally identical to guard_posts[0]
    node.guard_posts = {{10.0, 0.0, 0.0}};
    node.guard_post_confidence = {1};
    node.guard_post_off_duty = {1};
    node.patrol_routes = {
        GarrisonPatrolRoute{
            "test:short_legs",
            "interior",
            true,
            0,
            {{30.0, 0.0, 0.0}, {31.8, 0.0, 0.0}, {33.6, 0.0, 0.0}}},
    };

    GarrisonSpec spec;
    spec.faction_id = 20;
    spec.weapons_tier = 1;
    spec.cyberware_tier = 1;
    spec.robotics_tier = 1;
    spec.size = NodeSize::Small;
    spec.type = NodeType::Military;
    spec.node_seed = 23;

    const auto roster = BuildGarrisonRoster(spec);
    const auto slots = PlanGarrisonPlacement(roster, node, 20, 0);

    bool checked_patrol = false;
    for (size_t i = 0; i < slots.size(); ++i) {
      if (slots[i].assignment == AssignmentKind::Patrol) {
        checked_patrol = true;
        NC_CHECK(slots[i].patrol_points.size() == 2U);
        const auto& a = slots[i].patrol_points[0];
        const auto& b = slots[i].patrol_points[1];
        const double dsq = (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z);
        NC_CHECK(dsq >= 2.5 * 2.5);
      }
      for (size_t j = i + 1; j < slots.size(); ++j) {
        const double dx = slots[i].spawn_pos.x - slots[j].spawn_pos.x;
        const double dy = slots[i].spawn_pos.y - slots[j].spawn_pos.y;
        const double dz = slots[i].spawn_pos.z - slots[j].spawn_pos.z;
        NC_CHECK(dx * dx + dy * dy + dz * dz >= 1.1 * 1.1);
      }
    }
    NC_CHECK(checked_patrol);
  }
}

} // namespace

int RunEconomyTests();
int RunTerritoryTests();
int RunPoliticsTests();
int RunMilitaryTests();
int RunEspionageTests();
int RunMarketTests();
int RunFactionAiTests();
int RunWorldSimTests(const std::string& world_db_path);
int RunWorldSimStoreTests(const std::string& world_db_path);
int RunMapOverlayTests(const std::string& world_db_path);
int RunSpecialTechTests(const std::string& world_db_path);
int RunContractRunnerTests();
int RunTransitDispatchTests();
int RunBountyPlanTests(const std::string& world_db_path);
int RunStreetRacingTests(const std::string& world_db_path);
int RunCommsTests(const std::string& world_db_path);

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "Usage: neon_tests <path/to/world.db>\n";
    return 2;
  }
  const std::string world_db_path = argv[1];
  TestEraAndSanitizerPolicy();
  TestGarrisonRosterAndPowerLevel(world_db_path);
  TestGarrisonPlacementTierAndPatrolRules();
  TestGarrisonPlacementAndWorldAnchors(world_db_path);
  TestGenericAssaultAndLiftStateMachine(world_db_path);
  TestAssaultStreamedDefenderRule();
  TestAssaultBattleStartPlan();
  TestAssaultFloorBandEngage();
  TestAssaultLiftProgressCounts();
  TestAssaultLiftProbedExitPoint();
  TestAssaultLiftDoorwayClearanceAndFinalWave();
  TestAssaultLiftWaveSelectionAndRecovery();
  TestSquadTacticsEchelonAndPortalStagger();
  TestVehicleTransitLedgerAndConvoy(world_db_path);
  TestGarrisonContractsAndPersonLedger(world_db_path);
  TestWorldDbAndSpatialLookups(world_db_path);
  TestCausalSimAndSaveBranching(world_db_path);
  g_failures += RunEconomyTests();
  g_failures += RunTerritoryTests();
  g_failures += RunPoliticsTests();
  g_failures += RunMilitaryTests();
  g_failures += RunEspionageTests();
  g_failures += RunMarketTests();
  g_failures += RunFactionAiTests();
  g_failures += RunWorldSimTests(world_db_path);
  g_failures += RunWorldSimStoreTests(world_db_path);
  g_failures += RunMapOverlayTests(world_db_path);
  g_failures += RunSpecialTechTests(world_db_path);
  g_failures += RunContractRunnerTests();
  g_failures += RunTransitDispatchTests();
  g_failures += RunBountyPlanTests(world_db_path);
  g_failures += RunStreetRacingTests(world_db_path);
  g_failures += RunCommsTests(world_db_path);

  if (g_failures == 0) {
    std::cout << "All native tests passed.\n";
    return 0;
  }
  std::cerr << g_failures << " test check(s) failed.\n";
  return 1;
}
