#include <algorithm>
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

neon::sim::FactionPolitics MakeCityFaction(int32_t id, neon::sim::FactionArchetype arch, const char* name) {
  neon::sim::FactionPolitics f;
  f.faction_id = id;
  f.archetype = arch;
  f.original_display_name = name;
  f.political_influence = 500.0;
  return f;
}

std::vector<neon::sim::FactionPolitics> MakeCityFactions() {
  using neon::sim::FactionArchetype;
  return {
      MakeCityFaction(20, FactionArchetype::Corporation, "Arasaka"),
      MakeCityFaction(21, FactionArchetype::Corporation, "Militech"),
      MakeCityFaction(50, FactionArchetype::Paramilitary, "NCPD"),
      MakeCityFaction(1, FactionArchetype::IdeologicalCollective, "Maelstrom"),
      MakeCityFaction(11, FactionArchetype::IdeologicalCollective, "The Mox"),
  };
}

// Five territorial factions, each holding one node worth 10 influence.
neon::sim::PoliticsExternalContext MakeCityContext() {
  neon::sim::PoliticsExternalContext ctx;
  for (int32_t fid : {20, 21, 50, 1, 11}) {
    ctx.node_controller[fid * 10] = fid;
    ctx.node_influence[fid * 10] = 10;
  }
  return ctx;
}

bool HasEvent(const std::vector<neon::sim::PoliticsEvent>& evts, neon::sim::PoliticsEventType type) {
  for (const auto& e : evts) {
    if (e.type == type) return true;
  }
  return false;
}

int32_t ActivePactEndDay(
    const neon::sim::PoliticsState& state, int32_t faction_a, int32_t faction_b) {
  const int32_t lo = std::min(faction_a, faction_b);
  const int32_t hi = std::max(faction_a, faction_b);
  for (const auto& p : state.pacts) {
    if (p.active && p.faction_a == lo && p.faction_b == hi) {
      return p.end_day;
    }
  }
  return -1;
}

void TestDiplomacyNonAggressionPactAcceptanceAndRefusal() {
  using namespace neon::sim;

  PoliticsEngine engine(PoliticsDefs{});
  auto tyger = MakeCityFaction(2, FactionArchetype::Syndicate, "Tyger Claws");
  auto valentinos = MakeCityFaction(3, FactionArchetype::Syndicate, "Valentinos");
  auto maelstrom = MakeCityFaction(1, FactionArchetype::IdeologicalCollective, "Maelstrom");
  auto barghest = MakeCityFaction(4, FactionArchetype::Paramilitary, "Barghest");
  auto wraiths = MakeCityFaction(6, FactionArchetype::IdeologicalCollective, "Wraiths");
  auto scavengers = MakeCityFaction(7, FactionArchetype::Special, "Scavengers");

  auto state = engine.CreateInitialState(
      2024,
      {tyger, valentinos, maelstrom, barghest, wraiths, scavengers},
      {},
      {
          {2, 3, RelationLevel::Friendly, false, 0.0},
          {1, 2, RelationLevel::Neutral, true, 0.0},
          {2, 4, RelationLevel::Hostile, false, 0.0},
      });

  PoliticsExternalContext ctx;
  for (int32_t fid : {2, 3, 1, 4, 6, 7}) {
    ctx.node_controller[fid * 10] = fid;
    ctx.node_title[fid * 10] = fid;
    ctx.node_influence[fid * 10] = 10;
  }

  // Friendly neighbours accept a pact, which lasts 14 days and stays Friendly.
  const auto friendly = engine.ProposeNonAggressionPact(state, 2, 3, 0.0, 0, ctx, 0);
  NP_CHECK(friendly.ok && friendly.accepted);
  NP_CHECK(friendly.duration_days == 14);
  NP_CHECK(engine.HasActivePact(state, 2, 3));
  NP_CHECK(ActivePactEndDay(state, 2, 3) == 14);
  NP_CHECK(engine.GetRelation(state, 2, 3) == RelationLevel::Friendly);
  NP_CHECK(!engine.ProposeNonAggressionPact(state, 2, 3, 0.0, 0, ctx, 10).ok);

  // A rival refuses a bare proposal and no pact is created.
  const auto rival_no = engine.ProposeNonAggressionPact(state, 2, 1, 0.0, 0, ctx, 20);
  NP_CHECK(rival_no.ok && !rival_no.accepted);
  NP_CHECK(!rival_no.refusal.empty());
  NP_CHECK(!engine.HasActivePact(state, 2, 1));

  // Shared enemies raise the score, and a weaker target wants the pact more.
  NP_CHECK(engine.DeclareWar(state, 6, 2, {}, false, ctx, 21).ok);
  NP_CHECK(engine.DeclareWar(state, 6, 1, {}, false, ctx, 22).ok);
  const auto rival_shared = engine.ProposeNonAggressionPact(state, 2, 1, 0.0, 0, ctx, 23);
  NP_CHECK(rival_shared.ok);
  NP_CHECK(rival_shared.shared_enemies >= 1);
  NP_CHECK(rival_shared.acceptance_score > rival_no.acceptance_score);
  ctx.node_controller[200] = 2;
  ctx.node_influence[200] = 10;
  const auto rival_weaker = engine.ProposeNonAggressionPact(state, 2, 1, 0.0, 0, ctx, 24);
  NP_CHECK(rival_weaker.ok);
  NP_CHECK(rival_weaker.acceptance_score > rival_shared.acceptance_score);

  // Scavengers never negotiate.
  const auto scav = engine.ProposeNonAggressionPact(state, 2, 7, 100.0, 100000, ctx, 30);
  NP_CHECK(!scav.ok);
  NP_CHECK(!scav.error.empty());

  // A Hostile faction refuses a bare proposal but accepts a paid goodwill offer.
  const auto hostile_no = engine.ProposeNonAggressionPact(state, 2, 4, 0.0, 0, ctx, 40);
  NP_CHECK(hostile_no.ok && !hostile_no.accepted);
  const double influence_before =
      PoliticsEngine::FindFactionConst(state, 2)->political_influence;
  const auto hostile_yes =
      engine.ProposeNonAggressionPact(state, 2, 4, 60.0, 25000, ctx, 50);
  NP_CHECK(hostile_yes.ok && hostile_yes.accepted);
  NP_CHECK(hostile_yes.influence_cost == 60.0);
  NP_CHECK(hostile_yes.eddies_cost == 25000);
  NP_CHECK(std::abs(PoliticsEngine::FindFactionConst(state, 2)->political_influence -
                    (influence_before - 60.0)) < 1e-9);
  NP_CHECK(engine.GetRelation(state, 2, 4) == RelationLevel::Neutral);
  NP_CHECK(engine.HasActivePact(state, 2, 4));
}

void TestDiplomacyPeaceEndsWarAndCreatesTruce() {
  using namespace neon::sim;

  PoliticsEngine engine(PoliticsDefs{});
  auto tyger = MakeCityFaction(2, FactionArchetype::Syndicate, "Tyger Claws");
  auto valentinos = MakeCityFaction(3, FactionArchetype::Syndicate, "Valentinos");
  auto barghest = MakeCityFaction(4, FactionArchetype::Paramilitary, "Barghest");
  auto sixth_street = MakeCityFaction(5, FactionArchetype::Paramilitary, "6th Street");

  BlocRuntime tyger_bloc{
      1, 2, "Tyger Council", 10, 40.0, 1.0, 2.0, 80.0, BlocEscalation::Content,
      CivilWarSide::None, {}, {}};
  BlocRuntime valentinos_bloc{
      2, 3, "Valentinos Core", 20, 50.0, 1.0, 2.0, 20.0, BlocEscalation::Content,
      CivilWarSide::None, {}, {}};
  BlocRuntime barghest_bloc{
      3, 4, "Barghest Crew", 30, 40.0, 1.0, 2.0, 20.0, BlocEscalation::Content,
      CivilWarSide::None, {}, {}};
  BlocRuntime sixth_bloc{
      4, 5, "6th Street Core", 40, 50.0, 1.0, 2.0, 80.0, BlocEscalation::Content,
      CivilWarSide::None, {}, {}};

  auto state = engine.CreateInitialState(
      77, {tyger, valentinos, barghest, sixth_street},
      {tyger_bloc, valentinos_bloc, barghest_bloc, sixth_bloc}, {});

  PoliticsExternalContext ctx;
  ctx.node_controller[20] = 2;
  ctx.node_title[20] = 2;
  ctx.node_bloc[20] = 1;
  ctx.node_influence[20] = 10;
  ctx.node_controller[30] = 3;
  ctx.node_title[30] = 3;
  ctx.node_bloc[30] = 2;
  ctx.node_influence[30] = 10;
  ctx.node_controller[40] = 4;
  ctx.node_title[40] = 4;
  ctx.node_bloc[40] = 3;
  ctx.node_influence[40] = 10;
  ctx.node_controller[50] = 5;
  ctx.node_title[50] = 5;
  ctx.node_bloc[50] = 4;
  ctx.node_influence[50] = 10;

  // A war-exhausted target accepts a white peace: the WarRecord ends, the relation
  // resets to Neutral, and a 7-day truce begins.
  const auto war = engine.DeclareWar(state, 2, 3, {{30, 2}}, false, ctx, 100);
  NP_CHECK(war.ok);
  NP_CHECK(engine.MustSueForPeace(state, 3, ctx));
  const auto exhausted = engine.ProposePeace(state, 2, 3, 0, ctx, 200);
  NP_CHECK(exhausted.ok && exhausted.accepted);
  NP_CHECK(exhausted.duration_days == 7);
  NP_CHECK(exhausted.eddies_cost == 0);
  NP_CHECK(!engine.AreAtWar(state, 2, 3));
  NP_CHECK(engine.GetRelation(state, 2, 3) == RelationLevel::Neutral);
  NP_CHECK(engine.HasActivePact(state, 2, 3));
  NP_CHECK(ActivePactEndDay(state, 2, 3) == 7);
  NP_CHECK(HasEvent(exhausted.events, PoliticsEventType::WarPeaceSettled));
  NP_CHECK(HasEvent(exhausted.events, PoliticsEventType::NonAggressionPactStarted));
  NP_CHECK(!engine.ProposePeace(state, 2, 3, 0, ctx, 300).ok);

  // A confident target refuses a white peace but accepts reparations.
  const auto second_war = engine.DeclareWar(state, 4, 5, {{50, 4}}, false, ctx, 400);
  NP_CHECK(second_war.ok);
  NP_CHECK(!engine.MustSueForPeace(state, 5, ctx));
  const auto refused = engine.ProposePeace(state, 4, 5, 0, ctx, 500);
  NP_CHECK(refused.ok && !refused.accepted);
  NP_CHECK(!refused.refusal.empty());
  NP_CHECK(engine.AreAtWar(state, 4, 5));
  const auto reparations = engine.ProposePeace(state, 4, 5, 50000, ctx, 600);
  NP_CHECK(reparations.ok && reparations.accepted);
  NP_CHECK(reparations.duration_days == 7);
  NP_CHECK(reparations.eddies_cost == 50000);
  NP_CHECK(!engine.AreAtWar(state, 4, 5));
  NP_CHECK(engine.GetRelation(state, 4, 5) == RelationLevel::Neutral);
  NP_CHECK(engine.HasActivePact(state, 4, 5));
  NP_CHECK(ActivePactEndDay(state, 4, 5) == 7);
}

void TestDiplomacyAllianceRelationUpgrade() {
  using namespace neon::sim;

  PoliticsEngine engine(PoliticsDefs{});
  auto tyger = MakeCityFaction(2, FactionArchetype::Syndicate, "Tyger Claws");
  auto valentinos = MakeCityFaction(3, FactionArchetype::Syndicate, "Valentinos");
  auto sixth_street = MakeCityFaction(5, FactionArchetype::Paramilitary, "6th Street");

  auto state = engine.CreateInitialState(
      9, {tyger, valentinos, sixth_street}, {},
      {
          {2, 3, RelationLevel::Friendly, false, 0.0},
          {2, 5, RelationLevel::Neutral, false, 0.0},
      });

  PoliticsExternalContext ctx;
  for (int32_t fid : {2, 3, 5}) {
    ctx.node_controller[fid * 10] = fid;
    ctx.node_title[fid * 10] = fid;
    ctx.node_influence[fid * 10] = 10;
  }

  // Neutral without a pact cannot ally; Friendly neighbours can.
  NP_CHECK(!engine.ProposeAlliance(state, 2, 5, ctx, 0).ok);
  const auto alliance = engine.ProposeAlliance(state, 2, 3, ctx, 100);
  NP_CHECK(alliance.ok && alliance.accepted);
  NP_CHECK(alliance.duration_days == 21);
  NP_CHECK(engine.GetRelation(state, 2, 3) == RelationLevel::Allied);
  NP_CHECK(engine.HasActivePact(state, 2, 3));
  NP_CHECK(ActivePactEndDay(state, 2, 3) == 21);
  NP_CHECK(!engine.ProposeAlliance(state, 2, 3, ctx, 200).ok);

  // Breaking the alliance pact ends the alliance but leaves Friendly relations.
  const auto broken = engine.BreakNonAggressionPact(state, 2, 3, 300);
  NP_CHECK(broken.ok);
  NP_CHECK(!engine.HasActivePact(state, 2, 3));
  NP_CHECK(engine.GetRelation(state, 2, 3) == RelationLevel::Friendly);
}

void TestDay0CityHallAndElectionCountdownRepair() {
  using namespace neon::sim;

  PoliticsEngine engine(PoliticsDefs{});
  auto state = engine.CreateInitialState(7, MakeCityFactions(), {}, {});
  const auto& ch = state.city_hall;

  // Day 0: Lucius Rhyne (Pro-Corp) seated, Weldon Holt deputy, 90-day countdown, named challengers.
  NP_CHECK(!ch.mayor_vacant);
  NP_CHECK(ch.seated_party == CityParty::ProCorp);
  NP_CHECK(ch.mayor_display_name == "Lucius Rhyne");
  NP_CHECK(ch.deputy_mayor_display_name == "Weldon Holt");
  NP_CHECK(ch.party_candidates[1] == "Jefferson Peralez");
  NP_CHECK(ch.party_candidates[2] == "Mateo \"Slick\" Vargas");
  NP_CHECK(ch.days_until_next_election == 90);
  NP_CHECK((ch.mayor_top_backers == std::vector<int32_t>{20, 21, 50}));
  NP_CHECK(ch.active_city_policies.size() == 1U);
  NP_CHECK(ch.active_city_policies[0].policy_code == "corporate_tax_holiday");
  NP_CHECK(ch.active_city_policies[0].expires_day == 30);

  // A stalled countdown (0 days) fires the election on the next day instead of freezing.
  const auto ctx = MakeCityContext();
  state.city_hall.days_until_next_election = 0;
  std::vector<PoliticsEvent> evts;
  engine.StepDay(state, kSecondsPerDay + kDailySettlementOffsetSeconds, ctx, evts);
  NP_CHECK(HasEvent(evts, PoliticsEventType::MayoralElectionHeld));
  NP_CHECK(state.city_hall.elections_held == 1);
  NP_CHECK(state.city_hall.days_until_next_election == 90);
  NP_CHECK(!state.city_hall.mayor_display_name.empty());

  // A normal countdown ticks down by one per day.
  evts.clear();
  engine.StepDay(state, 2 * kSecondsPerDay + kDailySettlementOffsetSeconds, ctx, evts);
  NP_CHECK(state.city_hall.days_until_next_election == 89);
  NP_CHECK(!HasEvent(evts, PoliticsEventType::MayoralElectionHeld));
}

void TestFourLeverCampaignBacking() {
  using namespace neon::sim;

  PoliticsEngine engine(PoliticsDefs{});
  auto state = engine.CreateInitialState(9, MakeCityFactions(), {}, {});
  const auto ctx = MakeCityContext();

  // One poll query: shares sum to 1. Corp turnout (Arasaka, Militech, NCPD) leads on Day 0.
  const auto day0 = engine.ComputeElectionPollShares(state, ctx);
  NP_CHECK(std::abs(day0.shares[0] + day0.shares[1] + day0.shares[2] - 1.0) < 1e-9);
  NP_CHECK(day0.shares[0] > day0.shares[1] && day0.shares[0] > day0.shares[2]);

  // Lever 1: endorsement moves Mox's whole turnout (10 influence * 0.5) from Pro-Gang to Federalist.
  NP_CHECK(engine.SetElectionEndorsement(state, 11, CityParty::Federalist, 0).ok);
  const auto endorsed = engine.ComputeElectionPollShares(state, ctx);
  NP_CHECK(std::abs(endorsed.raw_scores[1] - day0.raw_scores[1] - 5.0) < 1e-9);
  NP_CHECK(std::abs(day0.raw_scores[2] - endorsed.raw_scores[2] - 5.0) < 1e-9);
  NP_CHECK(engine.TurnoutPartyForFaction(state, 11) == CityParty::Federalist);

  // Switching before the 14-day lock costs 10 PI and 10 favor with the abandoned party.
  const double fav_before = PoliticsEngine::FindFactionConst(state, 11)->party_favor[1];
  NP_CHECK(engine.SetElectionEndorsement(state, 11, CityParty::ProGang, 0).ok);
  const auto* mox = PoliticsEngine::FindFactionConst(state, 11);
  NP_CHECK(std::abs(mox->political_influence - 490.0) < 1e-9);
  NP_CHECK(std::abs(mox->party_favor[1] - std::max(0.0, fav_before - 10.0)) < 1e-9);
  NP_CHECK(engine.SetElectionEndorsement(state, 11, CityParty::Federalist, 0).ok);

  // Lever 2: a 25 PI donation is worth 5 points, then diminishes (5 / 1.25 = 4).
  NP_CHECK(engine.DonateToCampaign(state, 11, CityParty::Federalist, 0, 25.0, 0).ok);
  NP_CHECK(std::abs(state.city_hall.campaign_backing[1] - 5.0) < 1e-9);
  NP_CHECK(engine.DonateToCampaign(state, 11, CityParty::Federalist, 5000, 0.0, 0).ok);
  NP_CHECK(std::abs(state.city_hall.campaign_backing[1] - 9.0) < 1e-9);

  // Lever 3 is campaign-season only and needs a held sub-district.
  auto mob_ctx = ctx;
  mob_ctx.sub_district_holders[7] = 11;
  mob_ctx.sub_district_holders[8] = 20;
  NP_CHECK(!engine.MobilizeDistrictVoters(state, 11, 7, CityParty::Federalist, mob_ctx, 0).ok);

  // Campaign season: endorsements lock, donations are worth 2x (third gift: 2 * 5 / 1.5).
  state.city_hall.days_until_next_election = 14;
  NP_CHECK(engine.IsCampaignSeason(state));
  NP_CHECK(!engine.SetElectionEndorsement(state, 11, CityParty::ProGang, 0).ok);
  NP_CHECK(engine.DonateToCampaign(state, 11, CityParty::Federalist, 0, 25.0, 0).ok);
  NP_CHECK(std::abs(state.city_hall.campaign_backing[1] - (9.0 + 10.0 / 1.5)) < 1e-9);

  NP_CHECK(!engine.MobilizeDistrictVoters(state, 11, 8, CityParty::Federalist, mob_ctx, 0).ok);
  const double pi_before = PoliticsEngine::FindFactionConst(state, 11)->political_influence;
  const auto mob = engine.MobilizeDistrictVoters(state, 11, 7, CityParty::Federalist, mob_ctx, 0);
  NP_CHECK(mob.ok && HasEvent(mob.events, PoliticsEventType::DistrictMobilized));
  NP_CHECK(std::abs(state.city_hall.district_mobilization[1] - 4.0) < 1e-9);
  NP_CHECK(std::abs(PoliticsEngine::FindFactionConst(state, 11)->political_influence - (pi_before - 15.0)) < 1e-9);
  NP_CHECK(!engine.MobilizeDistrictVoters(state, 11, 7, CityParty::Federalist, mob_ctx, 0).ok);

  // Lever 4: a scandal leak hits 1.5x in campaign season; a discovered smear costs the sponsor's
  // endorsed party 15 points.
  NP_CHECK(std::abs(engine.ApplyScandalLeak(state, CityParty::ProCorp, 10.0) - 15.0) < 1e-9);
  engine.ApplySmearBacklash(state, 11);
  NP_CHECK(std::abs(state.city_hall.scandal_penalty[1] - 15.0) < 1e-9);
  state.city_hall.scandal_penalty = {0.0, 0.0, 0.0};

  // The election uses the same poll: heavy Federalist backing seats Peralez, Mox becomes a top
  // backer with +15 favor, and the levers reset for the next cycle.
  state.city_hall.campaign_backing[1] += 500.0;
  const double mox_fav = PoliticsEngine::FindFactionConst(state, 11)->party_favor[1];
  std::vector<PoliticsEvent> evts;
  NP_CHECK(engine.RunMayoralElection(state, ctx, 0, evts) == CityParty::Federalist);
  NP_CHECK(state.city_hall.mayor_display_name == "Jefferson Peralez");
  NP_CHECK(state.city_hall.mayor_person_id == state.city_hall.party_candidate_person_ids[1]);
  NP_CHECK(!state.city_hall.mayor_top_backers.empty() && state.city_hall.mayor_top_backers[0] == 11);
  NP_CHECK(std::abs(PoliticsEngine::FindFactionConst(state, 11)->party_favor[1] -
                    std::min(100.0, mox_fav + 15.0)) < 1e-9);
  NP_CHECK(state.city_hall.election_endorsers.empty());
  NP_CHECK(state.city_hall.campaign_backing[1] == 0.0);
  NP_CHECK(state.city_hall.district_mobilization[1] == 0.0);
  NP_CHECK(state.city_hall.mobilized_sub_districts.empty());
}

void TestAssassinatedMayorIsReplacedByDeputy() {
  using namespace neon::sim;

  PoliticsEngine engine(PoliticsDefs{});
  auto state = engine.CreateInitialState(11, MakeCityFactions(), {}, {});
  state.city_hall.mayor_person_id = 1;
  state.city_hall.deputy_mayor_person_id = 2;
  state.city_hall.party_candidate_person_ids = {1, 3, 4};

  // Rhyne dies: the mayoralty is vacant, City Hall deadlocks, and Holt runs for Pro-Corp.
  const auto assn = engine.AssassinatePolitician(state, CityParty::ProCorp, 0, 0.0, 0);
  NP_CHECK(assn.ok && assn.id == 1);
  NP_CHECK(state.city_hall.mayor_vacant);
  NP_CHECK(state.city_hall.mayor_display_name.empty());
  NP_CHECK(state.city_hall.party_candidates[0] == "Weldon Holt");
  NP_CHECK(state.city_hall.party_candidate_person_ids[0] == 2);
  NP_CHECK(state.city_hall.deputy_mayor_person_id == 0);

  // A second Pro-Corp death draws a named replacement, never a placeholder.
  NP_CHECK(engine.AssassinatePolitician(state, CityParty::ProCorp, 0, 0.0, 0).ok);
  const auto& replacement = state.city_hall.party_candidates[0];
  NP_CHECK(!replacement.empty() && replacement != "Weldon Holt");
  NP_CHECK(replacement.find("replacement") == std::string::npos);
  NP_CHECK(state.city_hall.party_candidate_person_ids[0] == 0);
}

void TestCityPolicySlotsModifiersAndVacancy() {
  using namespace neon::sim;

  PoliticsEngine engine(PoliticsDefs{});
  NP_CHECK(engine.Defs().city_policies.size() == 10U);
  auto state = engine.CreateInitialState(13, MakeCityFactions(), {}, {});

  // The seated party's aura is a light +-5%: Pro-Corp gives corps 0.95x upkeep.
  const auto corp_mods = engine.BuildEffectiveModifiersForFaction(state, 20);
  bool soft_aura = false;
  for (const auto& m : corp_mods) {
    soft_aura = soft_aura || (m.target == ModifierTarget::EconomyUpkeepMul && m.value == 0.95);
  }
  NP_CHECK(soft_aura);

  // Slots: one per category, three in total.
  const auto maxtac = engine.EnactCityPolicyByLobby(state, 20, "maxtac_pacification_decree", 0);
  NP_CHECK(maxtac.ok && HasEvent(maxtac.events, PoliticsEventType::CityPolicyEnacted));
  NP_CHECK(std::abs(PoliticsEngine::FindFactionConst(state, 20)->political_influence - 460.0) < 1e-9);
  NP_CHECK(!engine.EnactCityPolicyByLobby(state, 20, "ncpd_privatization_charter", 0).ok);
  NP_CHECK(engine.EnactCityPolicyByLobby(state, 1, "black_market_crackdown", 0).ok);
  NP_CHECK(state.city_hall.active_city_policies.size() == kMaxActiveCityPolicies);
  NP_CHECK(!engine.EnactCityPolicyByLobby(state, 1, "cyberware_deregulation_act", 0).ok);

  // Active policies feed every pillar hook.
  NP_CHECK(engine.ComputeNcpdGarrisonPowerBonus(state) == 3);
  bool ncpd_military = false;
  for (const auto& m : engine.BuildEffectiveModifiersForFaction(state, 50)) {
    ncpd_military = ncpd_military || (m.target == ModifierTarget::PillarMilitaryStrength && m.value == 1.20);
  }
  NP_CHECK(ncpd_military);
  NP_CHECK(std::abs(engine.ComputeCityEspionageDiscoveryMul(state, 1) - 1.20 * 1.30) < 1e-9);
  NP_CHECK(std::abs(engine.ComputeCityEspionageDiscoveryMul(state, 20) - 1.30) < 1e-9);
  NP_CHECK(std::abs(engine.ComputeCityClaimCostMul(state, 20) - 0.80) < 1e-9); // top backer
  NP_CHECK(std::abs(engine.ComputeCityClaimCostMul(state, 1) - 1.0) < 1e-9);

  // Repeal frees the slot.
  const auto repeal = engine.RepealCityPolicyByLobby(state, 1, "maxtac_pacification_decree", 0);
  NP_CHECK(repeal.ok && HasEvent(repeal.events, PoliticsEventType::CityPolicyRepealed));
  NP_CHECK(engine.ComputeNcpdGarrisonPowerBonus(state) == 0);

  // The weekly AI Mayor fills the free slot with a policy its party favors.
  std::vector<PoliticsEvent> evts;
  const auto ctx = MakeCityContext();
  engine.StepWeek(state, 0, ctx, {}, evts);
  NP_CHECK(HasEvent(evts, PoliticsEventType::CityPolicyEnacted));
  NP_CHECK(state.city_hall.active_city_policies.size() == kMaxActiveCityPolicies);
  const auto& mayor_pick = state.city_hall.active_city_policies.back();
  NP_CHECK(mayor_pick.sponsor_faction_id == 0);
  const auto* pick_def = engine.FindCityPolicyDef(mayor_pick.policy_code);
  NP_CHECK(pick_def != nullptr);
  NP_CHECK(std::find(pick_def->favored_parties.begin(), pick_def->favored_parties.end(),
                     CityParty::ProCorp) != pick_def->favored_parties.end());

  // Policies expire on their own: the starter Tax Holiday ends on day 30.
  evts.clear();
  for (int32_t d = 1; d <= 30; ++d) {
    engine.StepDay(state, d * kSecondsPerDay + kDailySettlementOffsetSeconds, ctx, evts);
  }
  NP_CHECK(!engine.IsCityPolicyActive(state, "corporate_tax_holiday"));
  bool expired = false;
  for (const auto& e : evts) {
    expired = expired || (e.type == PoliticsEventType::CityPolicyRepealed && e.tertiary_id == 1);
  }
  NP_CHECK(expired);

  // A vacant mayoralty suspends every City Policy effect, lobbying, and the weekly agenda.
  NP_CHECK(engine.AssassinatePolitician(state, CityParty::ProCorp, 0, 0.0, 0).ok);
  NP_CHECK(!engine.EnactCityPolicyByLobby(state, 20, "corporate_tax_holiday", 0).ok);
  NP_CHECK(engine.ComputeCityEspionageDiscoveryMul(state, 1) == 1.0);
  NP_CHECK(engine.ComputeCityClaimCostMul(state, 20) == 1.0);
  const size_t before = state.city_hall.active_city_policies.size();
  evts.clear();
  engine.StepWeek(state, 0, ctx, {}, evts);
  NP_CHECK(state.city_hall.active_city_policies.size() == before);
  NP_CHECK(!HasEvent(evts, PoliticsEventType::CityPolicyEnacted));
}

void TestStarterFactionPolicyCatalogue() {
  using namespace neon::sim;

  PoliticsDefs defs;
  defs.policy_options = DefaultFactionPolicyOptions();
  NP_CHECK(defs.policy_options.size() >= 6U && defs.policy_options.size() <= 8U);
  PoliticsEngine engine(defs);
  auto state = engine.CreateInitialState(17, MakeCityFactions(), {}, {});

  // Every option is adoptable, one per slot, and replaces the slot's previous choice.
  NP_CHECK(engine.AdoptPolicy(state, 1, "free_enterprise_charter", 0).ok);
  NP_CHECK(PoliticsEngine::FindFactionConst(state, 1)->active_policies.at("economy") == "free_enterprise_charter");
  NP_CHECK(engine.AdoptPolicy(state, 1, "fortress_garrisons", 0).ok);
  bool fortress = false;
  for (const auto& m : engine.BuildEffectiveModifiersForFaction(state, 1)) {
    fortress = fortress || (m.target == ModifierTarget::NodeStrength && m.value == 1.12);
  }
  NP_CHECK(fortress);
}

void TestMultiBlocStabilityAndHighSeverityMaxTacEscalation() {
  using namespace neon::sim;

  PoliticsEngine engine(PoliticsDefs{});

  FactionPolitics ncpd;
  ncpd.faction_id = 50;
  ncpd.archetype = FactionArchetype::Paramilitary;
  ncpd.original_display_name = "NCPD";
  ncpd.leader_person_id = 500;
  ncpd.leading_bloc_id = 1;
  ncpd.political_influence = 50.0;

  BlocRuntime patrols{1, 50, "Precinct Patrols", 500, 45.0, 1.0, 2.0, 76.0, BlocEscalation::Content, CivilWarSide::None, {}, {}};
  BlocRuntime maxtac{2, 50, "MaxTac", 501, 25.0, 2.0, 1.0, 78.0, BlocEscalation::Content, CivilWarSide::None, {"elite_response"}, {}};
  BlocRuntime detectives{3, 50, "NCPD Detectives", 502, 14.0, 1.15, 1.0, 68.0, BlocEscalation::Content, CivilWarSide::None, {}, {}};

  auto state = engine.CreateInitialState(5050, {ncpd}, {patrols, maxtac, detectives}, {});

  // Total influence = 24: Patrols 13 (54.2%), MaxTac 7 (29.2%), Detectives 4 (16.7%).
  PoliticsExternalContext ctx;
  ctx.node_controller[1] = 50; ctx.node_title[1] = 50; ctx.node_bloc[1] = 1; ctx.node_influence[1] = 11;
  ctx.node_controller[2] = 50; ctx.node_title[2] = 50; ctx.node_bloc[2] = 2; ctx.node_influence[2] = 6;
  ctx.node_controller[3] = 50; ctx.node_title[3] = 50; ctx.node_bloc[3] = 3; ctx.node_influence[3] = 3;

  // Across 30 days with every bloc meeting demand and leading bloc >= 50%, NCPD stays Stable.
  std::vector<PoliticsEvent> evts;
  for (int32_t d = 1; d <= 30; ++d) {
    engine.StepDay(state, d * kSecondsPerDay + kDailySettlementOffsetSeconds, ctx, evts);
  }
  const auto* fac = PoliticsEngine::FindFactionConst(state, 50);
  NP_CHECK(fac != nullptr && !fac->civil_war_active && fac->leadership_state == LeadershipState::Stable);
  NP_CHECK(!PoliticsEngine::FindBlocConst(state, 2)->IsWithholdingSupport());
  NP_CHECK(engine.ComputeWarSupport(state, 50, ctx) >= 75.0);

  // When MaxTac loses its node (share drops to 1/18 = 5.6% < 25% demand) + node-loss hit scaled by
  // severity 2.0 (-28), MaxTac escalates steeply into Refusing, pushing NCPD into Tension.
  ctx.node_controller[2] = 1;
  ctx.node_bloc[2] = 99;
  engine.OnBlocNodeLost(state, 50, 2);
  evts.clear();
  for (int32_t d = 31; d <= 50; ++d) {
    engine.StepDay(state, d * kSecondsPerDay + kDailySettlementOffsetSeconds, ctx, evts);
    if (PoliticsEngine::FindBlocConst(state, 2)->IsWithholdingSupport()) {
      break;
    }
  }
  NP_CHECK(PoliticsEngine::FindBlocConst(state, 2)->IsWithholdingSupport());
  NP_CHECK(fac->leadership_state == LeadershipState::Tension ||
           fac->leadership_state == LeadershipState::InternalWar);
}

int RunPoliticsTests() {
  g_pol_failures = 0;
  TestCivilWarNamingAntiSteamrollAndWarSupport();
  TestCityHallClaims0600ResetAssassinationAndElections();
  TestPeaceSettlementPactsGovernmentAndPlayerGrant();
  TestDay0CityHallAndElectionCountdownRepair();
  TestFourLeverCampaignBacking();
  TestAssassinatedMayorIsReplacedByDeputy();
  TestCityPolicySlotsModifiersAndVacancy();
  TestStarterFactionPolicyCatalogue();
  TestMultiBlocStabilityAndHighSeverityMaxTacEscalation();
  TestDiplomacyNonAggressionPactAcceptanceAndRefusal();
  TestDiplomacyPeaceEndsWarAndCreatesTruce();
  TestDiplomacyAllianceRelationUpgrade();
  return g_pol_failures;
}
