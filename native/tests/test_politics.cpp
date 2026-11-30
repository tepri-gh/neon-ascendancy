#include <cmath>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

#include "clock.hpp"
#include "politics.hpp"

namespace {

int g_pol_failures = 0;

#define NP_CHECK(expr)                                                               \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
      ++g_pol_failures;                                                              \
      return;                                                                        \
    }                                                                                \
  } while (0)

void TestCivilWarNamingAntiSteamrollAndWarSupport() {
  using namespace neon::sim;

  PoliticsEngine engine(PoliticsDefs{});

  FactionPolitics tc;
  tc.faction_id = 2;
  tc.archetype = FactionArchetype::Syndicate;
  tc.original_display_name = "Tyger Claws";
  tc.government = GovernmentModel::Council;
  tc.leader_person_id = 10;
  tc.leading_bloc_id = 101;
  tc.political_influence = 200.0;

  FactionPolitics mael;
  mael.faction_id = 1;
  mael.archetype = FactionArchetype::IdeologicalCollective;
  mael.original_display_name = "Maelstrom";
  mael.leader_person_id = 20;
  mael.leading_bloc_id = 201;
  mael.political_influence = 200.0;

  FactionPolitics mox;
  mox.faction_id = 11;
  mox.archetype = FactionArchetype::IdeologicalCollective;
  mox.original_display_name = "The Mox";
  mox.leader_person_id = 30;
  mox.leading_bloc_id = 301;

  BlocRuntime tc_lead{101, 2, "Old Guard", 10, 40.0, 1.0, 2.0, 60.0, BlocEscalation::Content, CivilWarSide::None, {}, {}};
  BlocRuntime tc_rebel{102, 2, "Young Turks", 11, 30.0, 1.2, 1.0, 10.0, BlocEscalation::Refusing, CivilWarSide::None, {}, {}};
  BlocRuntime mael_lead{201, 1, "Royce Crew", 20, 50.0, 1.0, 2.0, 80.0, BlocEscalation::Content, CivilWarSide::None, {}, {}};
  BlocRuntime mox_lead{301, 11, "Lizzie Core", 30, 50.0, 1.0, 2.0, 80.0, BlocEscalation::Content, CivilWarSide::None, {}, {}};

  auto state = engine.CreateInitialState(
      42,
      {tc, mael, mox},
      {tc_lead, tc_rebel, mael_lead, mox_lead},
      {{1, 11, RelationLevel::Neutral, false, 0.0}});

  PoliticsExternalContext ctx;
  ctx.node_controller[1] = 2;
  ctx.node_title[1] = 2;
  ctx.node_bloc[1] = 101;
  ctx.node_influence[1] = 5;
  ctx.node_controller[2] = 2;
  ctx.node_title[2] = 2;
  ctx.node_bloc[2] = 102;
  ctx.node_influence[2] = 3;
  ctx.faction_neighbors[1] = {2, 11};

  // Before civil war, war support is weighted average of 60 (weight 7) and 10 (weight 4) ~ 41.8.
  const double ws_before = engine.ComputeWarSupport(state, 2, ctx);
  NP_CHECK(ws_before < 45.0);

  // Start civil war: Loyalists vs Dissenters; remaining loyalists rally (+15 -> 75).
  std::vector<PoliticsEvent> evts;
  NP_CHECK(engine.StartCivilWar(state, 2, 102, 0, evts));
  const auto* tc_st = PoliticsEngine::FindFactionConst(state, 2);
  NP_CHECK(tc_st->civil_war_active);
  NP_CHECK(tc_st->display_name == "Tyger Claws Loyalists");
  NP_CHECK(tc_st->dissenter_display_name == "Tyger Claws Dissenters");
  NP_CHECK(std::abs(engine.ComputeWarSupport(state, 2, ctx) - 75.0) < 1e-6);

  // Faction in internal_war cannot declare an offensive external war.
  {
    const auto off = engine.DeclareWar(state, 2, 1, {}, false, ctx, 3600);
    NP_CHECK(!off.ok);
  }

  // Layer 1 anti-steamroll: AI opportunist blocked during first 72 hours of internal_war.
  {
    const auto early = engine.DeclareWar(state, 1, 2, {{1, 1}}, true, ctx, 3600);
    NP_CHECK(!early.ok);
  }

  // Advance 72 hours -> AI opportunist now allowed.
  for (int32_t h = 1; h <= 72; ++h) {
    engine.StepHour(state, h * kSecondsPerHour, evts);
  }
  const auto vulture = engine.DeclareWar(state, 1, 2, {{1, 1}}, true, ctx, 72 * kSecondsPerHour);
  NP_CHECK(vulture.ok);

  // Layer 2 anti-steamroll: Homeland Resolve activated (+15% NodeStrength), plus Two-Front Drag (-15).
  NP_CHECK(tc_st->homeland_resolve_active);
  const auto tc_mods = engine.BuildEffectiveModifiersForFaction(state, 2);
  NP_CHECK(EvaluateModifier(ModifierTarget::NodeStrength, 1.0, tc_mods) > 1.10);
  // War support now includes the -15 two-front war drag.
  NP_CHECK(engine.ComputeWarSupport(state, 2, ctx) < 75.0);

  // Layer 3 anti-steamroll: Vulture attacker got 2x coalition heat (>= 50), pushing neighbor Mox toward Hostile!
  NP_CHECK(PoliticsEngine::FindFactionConst(state, 1)->coalition_heat >= 50.0);
  evts.clear();
  engine.StepWeek(state, kSecondsPerWeek, ctx, {{1, 0}}, evts);
  NP_CHECK(engine.GetRelation(state, 1, 11) == RelationLevel::Hostile);

  // Resolve civil war: winning side reclaims original name "Tyger Claws"; losing bloc remains as vassal.
  evts.clear();
  NP_CHECK(engine.ResolveCivilWar(state, 2, CivilWarSide::Dissenters, 102, kSecondsPerWeek + 100, evts));
  NP_CHECK(!tc_st->civil_war_active);
  NP_CHECK(tc_st->display_name == "Tyger Claws");
  NP_CHECK(tc_st->leading_bloc_id == 102);
  NP_CHECK(PoliticsEngine::FindBlocConst(state, 101) != nullptr); // Never purged!

  // Custom rename works cleanly.
  NP_CHECK(engine.RenameFaction(state, 2, "Neon Tigers", kSecondsPerWeek + 200, evts));
  NP_CHECK(tc_st->display_name == "Neon Tigers");
  NP_CHECK(tc_st->original_display_name == "Neon Tigers");
}

void TestCityHallClaims0600ResetAssassinationAndElections() {
  using namespace neon::sim;

  PoliticsEngine engine(PoliticsDefs{});

  FactionPolitics arasaka;
  arasaka.faction_id = 20;
  arasaka.archetype = FactionArchetype::Corporation;
  arasaka.original_display_name = "Arasaka";
  arasaka.political_influence = 500.0;

  FactionPolitics mael;
  mael.faction_id = 1;
  mael.archetype = FactionArchetype::IdeologicalCollective;
  mael.original_display_name = "Maelstrom";
  mael.political_influence = 500.0;

  auto state = engine.CreateInitialState(12345, {arasaka, mael}, {}, {});
  PoliticsExternalContext ctx;
  ctx.node_size[10] = NodeSize::Medium;
  ctx.node_title[10] = 0; // Untitled Scav turf
  ctx.node_size[11] = NodeSize::Small;
  ctx.node_title[11] = 0;

  // Seated party starts as ProCorp -> Arasaka has High favor (70 >= 67) -> GUARANTEED (100%) pass!
  const int32_t day0_noon = 12 * kSecondsPerHour;
  const auto corp_claim = engine.FileNodeClaim(state, 20, 10, ctx, day0_noon);
  NP_CHECK(corp_claim.ok && corp_claim.approved && corp_claim.pass_chance == 1.0);
  // Corp coring duration has 1.4x multiplier (Medium 10 * 1.4 = 14 days).
  NP_CHECK(state.claims.back().required_days == 14.0);

  // Maelstrom has Low favor with ProCorp (18 < 34 -> 40% chance). Keep filing on distinct nodes
  // until one rejects, then verify retry is locked until 06:00 AM next day!
  int32_t rejected_node = 0;
  int32_t retry_at = 0;
  for (int32_t nid = 200; nid < 230; ++nid) {
    ctx.node_size[nid] = NodeSize::Small;
    ctx.node_title[nid] = 0;
    const auto r = engine.FileNodeClaim(state, 1, nid, ctx, day0_noon);
    NP_CHECK(r.ok);
    NP_CHECK(std::abs(r.pass_chance - 0.40) < 1e-6);
    if (!r.approved) {
      rejected_node = nid;
      retry_at = r.next_retry_after_seconds;
      break;
    }
  }
  NP_CHECK(rejected_node > 0);
  NP_CHECK(retry_at == kSecondsPerDay + kCityHallOpenOffsetSeconds); // Next day 06:00 AM!

  // Attempting to re-file at 05:59 AM next day is blocked.
  const auto too_early = engine.FileNodeClaim(state, 1, rejected_node, ctx, retry_at - 60);
  NP_CHECK(!too_early.ok);

  // At 06:00 AM City Hall opens -> retry unlocked!
  std::vector<PoliticsEvent> evts;
  engine.StepCityHallOpen(state, retry_at, evts);
  const auto on_time = engine.FileNodeClaim(state, 1, rejected_node, ctx, retry_at);
  NP_CHECK(on_time.ok);

  // Assassinate the seated ProCorp Mayor (discovered=1.0 -> guaranteed discovery for test):
  // - Mayor becomes vacant (nulls mayoral modifiers & freezes City Hall claims)
  // - Sponsor (Maelstrom) gets 14-day 0.70x influence penalty
  // - Special election scheduled 7 days later
  const auto assn = engine.AssassinatePolitician(state, CityParty::ProCorp, 1, 1.0, retry_at + 100);
  NP_CHECK(assn.ok);
  NP_CHECK(state.city_hall.mayor_vacant);
  NP_CHECK(state.city_hall.is_special_election);
  NP_CHECK(state.city_hall.days_until_next_election == 7);
  NP_CHECK(PoliticsEngine::FindFactionConst(state, 1)->assassination_penalty_days_remaining == 14);

  // Claims frozen while Mayor is vacant!
  ctx.node_size[300] = NodeSize::Small;
  ctx.node_title[300] = 0;
  NP_CHECK(!engine.FileNodeClaim(state, 20, 300, ctx, retry_at + 200).ok);

  // Maelstrom heavily endorses ProGang during the 7-day special election -> ProGang wins!
  NP_CHECK(engine.EndorsePartyInElection(state, 1, CityParty::ProGang, 200000, 100.0));
  evts.clear();
  for (int32_t d = 1; d <= 7; ++d) {
    engine.StepDay(state, d * kSecondsPerDay + kDailySettlementOffsetSeconds, ctx, evts);
  }
  NP_CHECK(!state.city_hall.mayor_vacant);
  NP_CHECK(state.city_hall.seated_party == CityParty::ProGang);
  NP_CHECK(state.city_hall.days_until_next_election == 90); // Reset to 3-month (90-day) regular cycle!
  NP_CHECK(state.city_hall.elections_held == 1);
}

void TestPeaceSettlementPactsGovernmentAndPlayerGrant() {
  using namespace neon::sim;

  PoliticsDefs defs;
  defs.policy_options = {
      {"open_markets", "economy_1", "Open Markets", 25.0, 14, {},
       {{ModifierTarget::PillarEconomyOutput, ModifierOp::Mul, 1.10}}},
  };
  PoliticsEngine engine(defs);

  FactionPolitics f2;
  f2.faction_id = 2;
  f2.kind = FactionKind::Territorial;
  f2.archetype = FactionArchetype::Syndicate;
  f2.original_display_name = "Tyger Claws";
  f2.display_name = "Tyger Claws";
  f2.government = GovernmentModel::Council;
  f2.leadership_state = LeadershipState::Stable;
  f2.leader_person_id = 10;
  f2.leading_bloc_id = 1;
  f2.political_influence = 150.0;

  FactionPolitics f3;
  f3.faction_id = 3;
  f3.kind = FactionKind::Territorial;
  f3.archetype = FactionArchetype::Syndicate;
  f3.original_display_name = "Valentinos";
  f3.display_name = "Valentinos";
  f3.government = GovernmentModel::Autocracy;
  f3.leadership_state = LeadershipState::Stable;
  f3.leader_person_id = 20;
  f3.leading_bloc_id = 3;
  f3.political_influence = 150.0;

  BlocRuntime b1{1, 2, "Council Majority", 10, 40.0, 1.0, 2.0, 80.0, BlocEscalation::Content, CivilWarSide::None, {}, {{"open_markets", 2}}};
  BlocRuntime b2{2, 2, "Council Minority", 11, 25.0, 1.0, 1.0, 70.0, BlocEscalation::Content, CivilWarSide::None, {}, {}};
  BlocRuntime b3{3, 3, "Heywood Core", 20, 50.0, 1.0, 2.0, 20.0, BlocEscalation::Refusing, CivilWarSide::None, {}, {}};

  auto state = engine.CreateInitialState(77, {f2, f3}, {b1, b2, b3}, {});

  PoliticsExternalContext ctx;
  // F=2 total influence: b1 (base 2 + node 1 [4] + node 2 [2] = 8), b2 (base 1 + node 3 [2] = 3) -> total 11.
  // Taking smallest node (2 inf) from b1 drops b1 from 8 to 6 (6*2=12 >= 11, keeps control).
  // Instead make b1 hold base 2 + node 1 [3] + node 2 [2] = 7, b2 hold base 1 + node 3 [5] = 6 -> total 13.
  // Taking node 2 (2 inf) from b1 drops b1 to 5 (5*2=10 < 13 -> BREAKS control!) -> must pick from b2!
  ctx.node_controller[1] = 2; ctx.node_title[1] = 2; ctx.node_bloc[1] = 1; ctx.node_influence[1] = 3;
  ctx.node_controller[2] = 2; ctx.node_title[2] = 2; ctx.node_bloc[2] = 1; ctx.node_influence[2] = 2;
  ctx.node_controller[3] = 2; ctx.node_title[3] = 2; ctx.node_bloc[3] = 2; ctx.node_influence[3] = 5;

  const auto grant = engine.PickPlayerSubLeaderGrantNode(state, 2, ctx);
  NP_CHECK(grant.ok);
  NP_CHECK(grant.donor_bloc_id == 2 && grant.granted_node_id == 3);

  // Government change fails with minority bloc (< 50%), succeeds with majority bloc (>= 50%) and sets Tension.
  NP_CHECK(!engine.ChangeGovernment(state, 2, GovernmentModel::Autocracy, {2}, ctx, 100).ok);
  const auto gov = engine.ChangeGovernment(state, 2, GovernmentModel::Autocracy, {1}, ctx, 100);
  NP_CHECK(gov.ok);
  NP_CHECK(PoliticsEngine::FindFactionConst(state, 2)->government == GovernmentModel::Autocracy);
  NP_CHECK(PoliticsEngine::FindFactionConst(state, 2)->leadership_state == LeadershipState::Tension);

  // Policy adoption deducts influence and boosts preferring bloc satisfaction.
  const auto pol = engine.AdoptPolicy(state, 2, "open_markets", 200);
  NP_CHECK(pol.ok);
  NP_CHECK(PoliticsEngine::FindBlocConst(state, 1)->satisfaction > 80.0);

  // War & Peace settlement: F=2 declares war on F=3 with war goal node 10, captures nodes 10, 11, 12, 13.
  ctx.node_controller[10] = 2; ctx.node_title[10] = 3; ctx.node_influence[10] = 2;
  ctx.node_controller[11] = 2; ctx.node_title[11] = 3; ctx.node_influence[11] = 2;
  ctx.node_controller[12] = 2; ctx.node_title[12] = 3; ctx.node_influence[12] = 2;
  ctx.node_controller[13] = 2; ctx.node_title[13] = 3; ctx.node_influence[13] = 2;

  const auto war = engine.DeclareWar(state, 2, 3, {{10, 2}}, false, ctx, 300);
  NP_CHECK(war.ok);
  // F=3 has war support 20 < 30 threshold -> MustSueForPeace == true.
  NP_CHECK(engine.MustSueForPeace(state, 3, ctx));

  // F=2 war support ~78 -> keeps held war goal (10) as title, keeps 2 extra untitled occupations (11,12), reverts 13.
  std::vector<PoliticsEvent> evts;
  const auto peace = engine.ComputeAndSettlePeace(state, war.id, 2, ctx, 400, evts);
  NP_CHECK(peace.title_transfer_nodes.size() == 1U && peace.title_transfer_nodes[0] == 10);
  NP_CHECK(peace.kept_untitled_occupations.size() == 2U);
  NP_CHECK(peace.reverted_nodes.size() == 1U && peace.reverted_nodes[0] == 13);
  // Automatic 14-day non-aggression pact blocks immediate re-declaration.
  NP_CHECK(engine.HasActivePact(state, 2, 3));
  NP_CHECK(!engine.DeclareWar(state, 2, 3, {}, false, ctx, 500).ok);

  // Breaking pact costs 60 influence and lifts block.
  const double inf_before = PoliticsEngine::FindFactionConst(state, 2)->political_influence;
  const auto brk = engine.BreakNonAggressionPact(state, 2, 3, 600);
  NP_CHECK(brk.ok);
  NP_CHECK(!engine.HasActivePact(state, 2, 3));
  NP_CHECK(PoliticsEngine::FindFactionConst(state, 2)->political_influence < inf_before);
}

} // namespace

int RunPoliticsTests() {
  g_pol_failures = 0;
  TestCivilWarNamingAntiSteamrollAndWarSupport();
  TestCityHallClaims0600ResetAssassinationAndElections();
  TestPeaceSettlementPactsGovernmentAndPlayerGrant();
  return g_pol_failures;
}
