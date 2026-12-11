#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

#include "bounty_plan.hpp"
#include "contract_runner.hpp"
#include "store.hpp"
#include "world_sim.hpp"

// P-06: NCPD criminal bounty contracts on non-node hustle sites.

namespace {

int g_bounty_failures = 0;

#define BP_CHECK(expr)                                                               \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
      ++g_bounty_failures;                                                           \
      return;                                                                        \
    }                                                                                \
  } while (0)

using namespace neon::sim;

double Dist3(double ax, double ay, double az, double bx, double by, double bz) {
  return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by) + (az - bz) * (az - bz));
}

double MinPairwiseXY(const BountyEncounterPlan& plan) {
  double best = 1e30;
  for (size_t i = 0; i < plan.slots.size(); ++i) {
    for (size_t j = i + 1; j < plan.slots.size(); ++j) {
      const auto& a = plan.slots[i].spawn_pos;
      const auto& b = plan.slots[j].spawn_pos;
      best = std::min(best, std::hypot(a.x - b.x, a.y - b.y));
    }
  }
  return best;
}

std::unordered_set<std::string> LoadTemplateRecords(const std::string& world_db_path) {
  const auto yaml_path = std::filesystem::path(world_db_path).parent_path().parent_path() / "src" /
                         "r6" / "tweaks" / "NeonAscendancy" / "GarrisonTemplates.yaml";
  std::unordered_set<std::string> records;
  std::ifstream in(yaml_path);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line[0] != '#' && line[0] != ' ' && line.back() == ':') {
      records.insert(line.substr(0, line.size() - 1));
    }
  }
  return records;
}

HustleSiteDef MakeSite() {
  HustleSiteDef site;
  site.site_id = 900;
  site.code = "sts_test_site_01";
  site.district_id = 1;
  site.sub_territory_id = 11;
  site.anchor_x = 1000.0;
  site.anchor_y = 2000.0;
  site.anchor_z = 10.0;
  site.radius_m = 30.0;
  site.default_faction_id = 50;        // NCPD: never a criminal target.
  site.initial_owner_faction_id = 2;   // Tyger Claws.
  int32_t id = 1;
  auto add = [&](double dx, double dy, const char* role) {
    site.spots.push_back(HustleSpotDef{id, "#spot_" + std::to_string(id), role,
                                       site.anchor_x + dx, site.anchor_y + dy, site.anchor_z, 0.0});
    ++id;
  };
  add(0.0, 0.0, "guard");
  add(0.5, 0.5, "guard");  // Too close to spot 1: must be skipped.
  add(4.0, 0.0, "cover");
  add(-4.0, 0.0, "idle");
  add(0.0, 4.0, "sit");
  add(0.0, -4.0, "unknown");
  add(6.0, 6.0, "crowd");
  add(-6.0, 6.0, "sleep");
  add(6.0, -6.0, "driver");
  add(-6.0, -6.0, "work");
  HustlePatrolDef patrol;
  patrol.patrol_id = 1;
  patrol.node_ref = "#patrol_1";
  patrol.points = {{site.anchor_x + 10.0, site.anchor_y, site.anchor_z},
                   {site.anchor_x + 10.0, site.anchor_y + 10.0, site.anchor_z}};
  site.patrols.push_back(patrol);
  return site;
}

void TestCriminalFactionHygiene() {
  BP_CHECK(ResolveBountyCriminalFaction(50, 0) == 7);    // NCPD -> Scavengers fallback.
  BP_CHECK(ResolveBountyCriminalFaction(9, 53) == 7);    // Aldecaldos / Afterlife.
  BP_CHECK(ResolveBountyCriminalFaction(25, 3) == 3);    // NetWatch -> owner Valentinos.
  BP_CHECK(ResolveBountyCriminalFaction(2, 4) == 2);     // Default gang wins.
  BP_CHECK(ResolveBountyCriminalFaction(21, 8) == 8);    // Corp -> owner Wraiths.
  BP_CHECK(ResolveBountyCriminalFaction(0, 0) == 7);
  for (int32_t fid : {0, 9, 20, 25, 50, 53}) {
    BP_CHECK(!IsCriminalGangFaction(fid));
  }
}

void TestEligibilityFilter() {
  const auto site = MakeSite();
  GarrisonNodeAnchors far_node;
  far_node.code = "wat_far_node";
  far_node.area_radius_m = 30.0;
  far_node.area_pos = {site.anchor_x + 151.0, site.anchor_y, site.anchor_z};  // 121 m clearance.
  BP_CHECK(IsEligibleBountyHustleSite(site, {far_node}));

  auto near_node = far_node;
  near_node.area_pos = {site.anchor_x + 149.0, site.anchor_y, site.anchor_z};  // 119 m clearance.
  BP_CHECK(!IsEligibleBountyHustleSite(site, {near_node}));

  auto tied = far_node;
  tied.code = "hustle_test_site_01";  // Same hustle as the site, by code.
  tied.area_pos = {site.anchor_x + 5000.0, site.anchor_y, site.anchor_z};
  BP_CHECK(!IsEligibleBountyHustleSite(site, {tied}));

  auto few = site;
  few.spots.resize(3);
  BP_CHECK(!IsEligibleBountyHustleSite(few, {far_node}));
}

void TestEncounterPlanTiers(const std::unordered_set<std::string>& records) {
  const auto site = MakeSite();
  for (uint8_t t = 1; t <= 4; ++t) {
    const auto tier = SanitizeBountyTier(t);
    const auto spec = GetBountyTierSpec(tier);
    for (uint64_t seed = 1; seed <= 40; ++seed) {
      const auto plan = BuildBountyEncounterPlan(site, 77, tier, 2, "", seed);
      const auto n = static_cast<int32_t>(plan.slots.size());
      BP_CHECK(n >= spec.min_units && n <= spec.max_units);
      BP_CHECK(plan.criminal_faction_id == 2);
      BP_CHECK(MinPairwiseXY(plan) >= kBountyMinSpotSeparationM);

      const auto& target = plan.slots[0];
      BP_CHECK(target.is_boss && target.slot_index == 0);
      BP_CHECK(target.boss_display_name == plan.target_name && !plan.target_name.empty());
      BP_CHECK(target.power_level >= spec.target_pl_min && target.power_level <= spec.target_pl_max);
      BP_CHECK(target.record_id.rfind("Character.NA_Boss_TygerClaws_", 0) == 0);
      const bool boss_rarity = (tier == BountyTier::High || tier == BountyTier::Extreme);
      BP_CHECK(target.rarity == (boss_rarity ? UnitRarity::Boss : UnitRarity::Elite));
      if (tier == BountyTier::Extreme) {
        BP_CHECK(target.record_id.find("_Vanguard_") != std::string::npos ||
                 target.record_id.find("_Netrunner_") != std::string::npos);
      }

      int32_t netrunners = 0;
      int32_t elites = 0;
      int32_t heavies = 0;
      for (const auto& s : plan.slots) {
        BP_CHECK(s.faction_id == 2);
        BP_CHECK(records.contains(s.record_id));
        if (s.slot_index == 0) continue;
        BP_CHECK(!s.is_boss);
        BP_CHECK(s.power_level >= spec.escort_pl_min && s.power_level <= spec.escort_pl_max);
        netrunners += s.role == GarrisonRole::Netrunner ? 1 : 0;
        elites += s.role == GarrisonRole::Elite ? 1 : 0;
        heavies += s.role == GarrisonRole::Heavy ? 1 : 0;
        if (s.assignment == AssignmentKind::Patrol) {
          BP_CHECK(s.patrol_points.size() >= 2U);
        }
      }
      if (tier == BountyTier::High) {
        BP_CHECK(netrunners >= 1 && heavies >= 1);
      }
      if (tier == BountyTier::Extreme) {
        BP_CHECK(netrunners >= 1 && elites >= 2);
      }

      // The 0.7 m duplicate spot is never used; crowd / sleep / driver spots (7-9) are only a
      // fallback once the six combat-friendly spots are taken.
      for (const auto& s : plan.slots) {
        BP_CHECK(s.spot_ref != "#spot_2");
        if (n <= 6) {
          BP_CHECK(s.spot_ref != "#spot_7" && s.spot_ref != "#spot_8" && s.spot_ref != "#spot_9");
        }
      }
      BP_CHECK(BuildBountyEncounterPlan(site, 77, tier, 2, "", seed).target_name == plan.target_name);
    }
  }
  // A thin site still yields a full, spaced roster from the fallback ring.
  auto thin = MakeSite();
  thin.spots.resize(1);
  const auto plan = BuildBountyEncounterPlan(thin, 5, BountyTier::Extreme, 2, "Named Target", 9);
  BP_CHECK(static_cast<int32_t>(plan.slots.size()) >= GetBountyTierSpec(BountyTier::Extreme).min_units);
  BP_CHECK(plan.target_name == "Named Target");
  BP_CHECK(MinPairwiseXY(plan) >= kBountyMinSpotSeparationM);
}

void TestWorldDbEligibleSites(const std::string& world_db_path,
                              const std::unordered_set<std::string>& records) {
  neon::store::WorldDb world;
  std::string err;
  BP_CHECK(world.Open(world_db_path, true, err));
  const auto& sites = world.EligibleHustleSites();
  BP_CHECK(sites.size() >= 80U);
  const auto& nodes = world.GarrisonNodes();
  BP_CHECK(nodes.size() == 123U);
  for (const auto& site : sites) {
    BP_CHECK(static_cast<int32_t>(site.spots.size()) >= kBountyMinSpotsLowMod);
    BP_CHECK(world.FindHustleSite(site.site_id) == &site);
    for (const auto& n : nodes) {
      const double d = Dist3(site.anchor_x, site.anchor_y, site.anchor_z, n.area_pos.x, n.area_pos.y,
                             n.area_pos.z);
      BP_CHECK(d - n.area_radius_m >= kBountyMinNodeClearanceM);
    }
    const int32_t gang = ResolveBountyCriminalFaction(site.default_faction_id, site.initial_owner_faction_id);
    BP_CHECK(IsCriminalGangFaction(gang));
    const auto tier = static_cast<int32_t>(site.spots.size()) >= kBountyMinSpotsHighExt
                          ? BountyTier::Extreme
                          : BountyTier::Moderate;
    const auto plan = BuildBountyEncounterPlan(site, 1, tier, gang, "", 42);
    BP_CHECK(MinPairwiseXY(plan) >= kBountyMinSpotSeparationM);
    for (const auto& s : plan.slots) {
      BP_CHECK(records.contains(s.record_id));
    }
  }
}

void TestBountyBoardCompletionAndCooldown(const std::string& world_db_path) {
  neon::store::WorldDb world;
  std::string err;
  BP_CHECK(world.Open(world_db_path, true, err));
  WorldSimEngine sim(world.BuildWorldSimDefs());
  BP_CHECK(sim.HustleSites().size() >= 80U);
  const int32_t t0 = kDailySettlementOffsetSeconds;
  auto st = world.BuildInitialWorldSimState(sim, 4242ULL, t0);
  BP_CHECK(st.economy.player.faction_id == 0);  // Freelance V.

  // Day 0: 4-6 NCPD warrants open to freelance V across distinct districts.
  std::vector<const DynamicContract*> offers;
  std::set<int32_t> districts;
  for (const auto& c : st.ai.contracts) {
    if (c.kind != ContractKind::NcpdBounty) continue;
    BP_CHECK(c.status == ContractStatus::Offered);
    BP_CHECK(c.sponsor_faction_id == kNcpdFactionId);
    BP_CHECK(c.channel == ContractChannel::FreelanceBoard);
    BP_CHECK(IsCriminalGangFaction(c.target_faction_id));
    BP_CHECK(c.bounty_tier >= 1 && c.bounty_tier <= 4);
    const auto spec = GetBountyTierSpec(SanitizeBountyTier(c.bounty_tier));
    BP_CHECK(c.reward_eddies >= spec.reward_min_eddies && c.reward_eddies <= spec.reward_max_eddies);
    BP_CHECK(c.bounty_clear_bonus == spec.clear_bonus_eddies);
    BP_CHECK(c.bounty_street_cred == spec.street_cred_xp);
    const auto* site = sim.FindHustleSite(c.target_site_id);
    BP_CHECK(site != nullptr);
    BP_CHECK(static_cast<int32_t>(site->spots.size()) >= spec.min_spots_required);
    districts.insert(site->district_id);
    offers.push_back(&c);
  }
  BP_CHECK(offers.size() >= 4U && offers.size() <= 6U);
  BP_CHECK(districts.size() == offers.size());

  // Accept and clear one warrant with the full site cleared (Option B: base + clear bonus).
  const DynamicContract bounty = *offers.front();
  WorldSimStepResult out;
  BP_CHECK(sim.AcceptContract(st, bounty.contract_id, t0 + 60, out).ok);
  int32_t reserve_before = 0;
  for (const auto& b : st.military.blocs) {
    if (b.faction_id == bounty.target_faction_id) reserve_before += b.reserve_manpower;
  }
  const int32_t done_at = t0 + 3600;
  const auto done = CompleteBountyInWorld(sim, st, bounty.contract_id, true, true, 3, done_at, out);
  BP_CHECK(done.ok);
  BP_CHECK(done.base_eddies == bounty.reward_eddies);
  BP_CHECK(done.clear_bonus_eddies == bounty.bounty_clear_bonus);
  BP_CHECK(done.total_eddies == bounty.reward_eddies + bounty.bounty_clear_bonus);
  BP_CHECK(done.street_cred_xp == bounty.bounty_street_cred);
  BP_CHECK(st.economy.player.pending_wallet_payout == 0);  // Paid to the wallet, not the Hub.
  int32_t reserve_after = 0;
  for (const auto& b : st.military.blocs) {
    if (b.faction_id == bounty.target_faction_id) reserve_after += b.reserve_manpower;
  }
  BP_CHECK(done.attrition_drained == std::min(3, reserve_before));
  BP_CHECK(reserve_after == reserve_before - done.attrition_drained);

  // A closed warrant never pays twice.
  BP_CHECK(!CompleteBountyInWorld(sim, st, bounty.contract_id, true, true, 3, done_at, out).ok);

  // 72 h site cooldown: the site stays off the board until it lapses.
  const auto cd = st.ai.site_cooldowns.find(bounty.target_site_id);
  BP_CHECK(cd != st.ai.site_cooldowns.end());
  BP_CHECK(cd->second == done_at + kBountyCooldownHours * kSecondsPerHour);
  auto site_offered = [&](const WorldSimState& s) {
    return std::any_of(s.ai.contracts.begin(), s.ai.contracts.end(), [&](const DynamicContract& c) {
      return c.kind == ContractKind::NcpdBounty && c.status == ContractStatus::Offered &&
             c.target_site_id == bounty.target_site_id;
    });
  };
  for (int32_t h = 1; h < kBountyCooldownHours; h += 6) {
    std::vector<MissionEvent> evts;
    sim.Ai().RefreshBountyBoard(st.ai, sim.BuildFactionAiSnapshot(st), done_at + h * kSecondsPerHour, evts);
    BP_CHECK(!site_offered(st));
  }
  std::vector<MissionEvent> evts;
  sim.Ai().RefreshBountyBoard(
      st.ai, sim.BuildFactionAiSnapshot(st), done_at + kBountyCooldownHours * kSecondsPerHour, evts);
  BP_CHECK(st.ai.site_cooldowns.find(bounty.target_site_id) == st.ai.site_cooldowns.end());

  // Target down with escorts left: base payout only.
  const DynamicContract* second = nullptr;
  for (const auto& c : st.ai.contracts) {
    if (c.kind == ContractKind::NcpdBounty && c.status == ContractStatus::Offered) {
      second = &c;
      break;
    }
  }
  BP_CHECK(second != nullptr);
  const DynamicContract partial = *second;
  BP_CHECK(sim.AcceptContract(st, partial.contract_id, done_at + 100, out).ok);
  const auto base_only = CompleteBountyInWorld(sim, st, partial.contract_id, true, false, 1, done_at + 200, out);
  BP_CHECK(base_only.ok && base_only.clear_bonus_eddies == 0);
  BP_CHECK(base_only.total_eddies == partial.reward_eddies);
}

void TestOwnFactionWarrantCostsStanding(const std::string& world_db_path) {
  neon::store::WorldDb world;
  std::string err;
  BP_CHECK(world.Open(world_db_path, true, err));
  WorldSimEngine sim(world.BuildWorldSimDefs());
  const int32_t t0 = kDailySettlementOffsetSeconds;
  auto st = world.BuildInitialWorldSimState(sim, 99ULL, t0);
  const DynamicContract* offer = nullptr;
  for (const auto& c : st.ai.contracts) {
    if (c.kind == ContractKind::NcpdBounty && c.status == ContractStatus::Offered) {
      offer = &c;
      break;
    }
  }
  BP_CHECK(offer != nullptr);
  const DynamicContract bounty = *offer;
  WorldSimStepResult out;
  BP_CHECK(sim.AcceptContract(st, bounty.contract_id, t0 + 60, out).ok);
  st.economy.player.faction_id = bounty.target_faction_id;
  st.economy.player.faction_reputation = 20;
  const auto done = CompleteBountyInWorld(sim, st, bounty.contract_id, true, false, 0, t0 + 120, out);
  BP_CHECK(done.ok && done.own_faction_penalty);
  BP_CHECK(st.economy.player.faction_reputation == 15);
}

}  // namespace

int RunBountyPlanTests(const std::string& world_db_path) {
  g_bounty_failures = 0;
  const auto records = LoadTemplateRecords(world_db_path);
  if (records.empty()) {
    std::cerr << "[FAIL] GarrisonTemplates.yaml not found next to world.db\n";
    return 1;
  }
  TestCriminalFactionHygiene();
  TestEligibilityFilter();
  TestEncounterPlanTiers(records);
  TestWorldDbEligibleSites(world_db_path, records);
  TestBountyBoardCompletionAndCooldown(world_db_path);
  TestOwnFactionWarrantCostsStanding(world_db_path);
  if (g_bounty_failures == 0) {
    std::cout << "NCPD bounty plan, board, and completion tests passed.\n";
  }
  return g_bounty_failures;
}
