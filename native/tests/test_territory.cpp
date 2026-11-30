#include <cmath>
#include <iostream>
#include <vector>

#include "territory.hpp"

namespace {

int g_terr_failures = 0;

#define NT_CHECK(expr)                                                               \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
      ++g_terr_failures;                                                             \
      return;                                                                        \
    }                                                                                \
  } while (0)

void TestGuardRingsAndActingHq() {
  using namespace neon::sim;

  // Star graph:
  //   10 (HQ, Large, F=2) linked to 11, 12, 13 (Medium, F=2)
  //   20 (Large non-HQ, F=2) linked to 11, 12, 13, 21 (Small, F=1)
  //   11 (Medium, F=2) linked to 21 (Small, F=1)
  TerritoryDefs defs;
  defs.nodes = {
      {10, "hq", NodeSize::Large, NodeType::Economy, true, false, false, false, 1, 0, 0, 0, 0, 2, 0, false},
      {11, "n11", NodeSize::Medium, NodeType::Economy, false, false, false, false, 1, 0, 0, 0, 0, 2, 0, false},
      {12, "n12", NodeSize::Medium, NodeType::Tech, false, false, false, false, 1, 0, 0, 0, 0, 2, 0, false},
      {13, "n13", NodeSize::Medium, NodeType::Military, false, false, false, false, 1, 0, 0, 0, 0, 2, 0, false},
      {20, "lg20", NodeSize::Large, NodeType::Military, false, false, false, false, 1, 0, 0, 0, 0, 2, 0, false},
      {21, "att21", NodeSize::Small, NodeType::Military, false, false, false, false, 1, 0, 0, 0, 0, 1, 0, false},
  };
  defs.links = {
      {10, 11, 100.0, false},
      {10, 12, 100.0, false},
      {10, 13, 100.0, false},
      {10, 21, 150.0, false},
      {20, 11, 100.0, false},
      {20, 12, 100.0, false},
      {20, 13, 100.0, false},
      {20, 21, 100.0, false},
      {11, 21, 100.0, false},
  };

  TerritoryEngine engine(defs);
  auto state = engine.CreateInitialState(0);
  TerritoryExternalContext ctx;

  // Influence check: HQ = 5 regardless of Large size; Medium = 2; Large non-HQ = 3.
  NT_CHECK(engine.FindNodeDef(10)->influence == 5);
  NT_CHECK(engine.FindNodeDef(20)->influence == 3);
  NT_CHECK(engine.FindNodeDef(11)->influence == 2);

  // Small/Medium adjacent node (11) is directly attackable by faction 1.
  NT_CHECK(engine.CanAttackNode(state, 1, 11, ctx).Allowed());
  // Non-adjacent medium node (12) is blocked.
  NT_CHECK(engine.CanAttackNode(state, 1, 12, ctx).reason == AttackCheckReason::NotAdjacent);

  // Large node (20): controller F=2 holds 3 of 4 neighbors (75% > 50%) -> blocked!
  NT_CHECK(engine.CanAttackNode(state, 1, 20, ctx).reason == AttackCheckReason::LargeGuardRingBlocked);

  // HQ node (10): controller F=2 holds 3 of 4 neighbors (> 0) -> blocked!
  NT_CHECK(engine.CanAttackNode(state, 1, 10, ctx).reason == AttackCheckReason::HqGuardRingBlocked);

  // F=1 captures neighbor 11 -> F=2 now holds 2 of 4 neighbors of 20 (50% <= 50%) -> 20 unlocks!
  std::vector<TerritoryEvent> evts;
  NT_CHECK(engine.ResolveCapture(state, 11, 1, false, CaptureReason::Assault, 100, evts));
  NT_CHECK(engine.CanAttackNode(state, 1, 20, ctx).Allowed());
  // HQ 10 still has 2 controller neighbors (12, 13) -> still blocked!
  NT_CHECK(engine.CanAttackNode(state, 1, 10, ctx).reason == AttackCheckReason::HqGuardRingBlocked);

  // Clear remaining HQ neighbors 12 and 13 -> HQ 10 unlocks!
  NT_CHECK(engine.ResolveCapture(state, 12, 1, false, CaptureReason::Assault, 200, evts));
  NT_CHECK(engine.ResolveCapture(state, 13, 1, false, CaptureReason::Assault, 300, evts));
  NT_CHECK(engine.CanAttackNode(state, 1, 10, ctx).Allowed());

  // Acting HQ rule (L14.3): F=2's leader relocates to medium node 12 (let's give 12 and 13 back to F=2
  // and link 12 to 13; 12 becomes acting HQ -> blocked while F=2 still holds neighbor 13!).
  NT_CHECK(engine.ResolveCapture(state, 12, 2, false, CaptureReason::Assault, 400, evts));
  NT_CHECK(engine.ResolveCapture(state, 13, 2, false, CaptureReason::Assault, 400, evts));
  NT_CHECK(engine.ResolveCapture(state, 10, 1, false, CaptureReason::Assault, 450, evts));
  // Link 10 (now F=1) is adjacent to 12 (F=2), and 20 (F=2) is ALSO adjacent to 12 (F=2).
  // Without acting HQ, medium node 12 is directly attackable from 10.
  NT_CHECK(engine.CanAttackNode(state, 1, 12, ctx).Allowed());
  // Mark node 12 as F=2's acting HQ -> now F=2 holds neighbor 20 -> HQ guard ring blocks attack!
  ctx.acting_hq_by_faction[2] = 12;
  NT_CHECK(engine.CanAttackNode(state, 1, 12, ctx).reason == AttackCheckReason::HqGuardRingBlocked);
  // Original HQ (10) still carries static influence 5 even after F=1 captured it.
  NT_CHECK(engine.FindNodeDef(10)->influence == 5);
  NT_CHECK(engine.FindNodeDef(12)->influence == 2);
}

void TestFoundingLandlessScavSwarmAndNoTitleInvariant() {
  using namespace neon::sim;

  TerritoryDefs defs;
  defs.nodes = {
      {1, "scav_small", NodeSize::Small, NodeType::Tech, false, false, false, false, 1, 0, 0, 0, 0, 7, 0, false},
      {2, "gang_med", NodeSize::Medium, NodeType::Economy, false, false, false, false, 1, 0, 0, 0, 0, 2, 0, false},
      {3, "gang_large", NodeSize::Large, NodeType::Military, false, false, false, false, 1, 0, 0, 0, 0, 2, 0, false},
      {4, "far_med", NodeSize::Medium, NodeType::Economy, false, false, false, false, 2, 0, 0, 0, 0, 3, 0, false},
  };
  defs.links = {
      {1, 2, 100.0, false},
      {2, 3, 100.0, false},
      {3, 4, 300.0, true},
  };

  TerritoryEngine engine(defs);
  auto state = engine.CreateInitialState(0);
  TerritoryExternalContext ctx;

  // Scav node starts strictly untitled (title == 0); organized gang starts titled.
  NT_CHECK(TerritoryEngine::FindNodeConst(state, 1)->title_faction_id == 0);
  NT_CHECK(TerritoryEngine::FindNodeConst(state, 2)->title_faction_id == 2);

  // Scavs can never be granted legal title.
  std::vector<TerritoryEvent> evts;
  NT_CHECK(!engine.TransferTitle(state, 1, kTerritoryScavFactionId, 10, evts));
  NT_CHECK(!engine.TransferTitle(state, 2, kTerritoryScavFactionId, 10, evts));

  // Player (faction 1000) holds 0 nodes -> cannot found gang yet.
  constexpr int32_t kPlayerFid = 1000;
  NT_CHECK(!engine.CanFoundGang(state, kPlayerFid));

  // Landless player can attack small/medium non-HQ nodes (Scav or gang), NOT large/HQ.
  const auto c_scav = engine.CanAttackNode(state, kPlayerFid, 1, ctx);
  NT_CHECK(c_scav.Allowed() && c_scav.used_landless_entry);
  NT_CHECK(engine.CanAttackNode(state, kPlayerFid, 2, ctx).Allowed());
  NT_CHECK(engine.CanAttackNode(state, kPlayerFid, 3, ctx).reason == AttackCheckReason::LandlessTargetTooLarge);

  // Player captures Scav node 1 -> now holds 1 node -> CanFoundGang == true!
  // Captured Scav node stays untitled (0) so player must still core it via Politics.
  NT_CHECK(engine.ResolveCapture(state, 1, kPlayerFid, false, CaptureReason::Assault, 50, evts));
  NT_CHECK(engine.CanFoundGang(state, kPlayerFid));
  NT_CHECK(TerritoryEngine::FindNodeConst(state, 1)->title_faction_id == 0);

  // Now that player holds 1 node, strict adjacency applies: node 2 (adjacent) OK, node 4 (far) blocked.
  NT_CHECK(engine.CanAttackNode(state, kPlayerFid, 2, ctx).Allowed());
  NT_CHECK(engine.CanAttackNode(state, kPlayerFid, 4, ctx).reason == AttackCheckReason::NotAdjacent);

  // Non-aggression pact blocks player vs faction 2, but NEVER blocks Scavs.
  ctx.AddNonAggressionPact(kPlayerFid, 2);
  NT_CHECK(engine.CanAttackNode(state, kPlayerFid, 2, ctx).reason == AttackCheckReason::NonAggressionPactBlocked);

  // Scavs now hold 0 nodes -> swarm faction can STILL raid small/medium non-HQ nodes!
  NT_CHECK(engine.CountFactionNodes(state, kTerritoryScavFactionId) == 0);
  ctx.AddNonAggressionPact(kTerritoryScavFactionId, 2); // Ignored for Scavs
  const auto scav_raid = engine.CanAttackNode(state, kTerritoryScavFactionId, 2, ctx);
  NT_CHECK(scav_raid.Allowed() && scav_raid.used_landless_entry);
}

void TestSubDistrictHoldingAndDailyTransitions() {
  using namespace neon::sim;

  TerritoryDefs defs;
  defs.sub_districts = {
      {1, "sub_main", 1, 4},
      {2, "sub_tiny", 1, 4},
  };
  defs.nodes = {
      // Sub-district 1: total inf = 5 + 3 + 2 = 10
      {1, "hq5", NodeSize::VeryLarge, NodeType::Economy, true, false, false, false, 1, 5, 0, 0, 0, 2, 0, false},
      {2, "lg3", NodeSize::Large, NodeType::Military, false, false, false, false, 1, 3, 0, 0, 0, 3, 0, false},
      {3, "scav2", NodeSize::Medium, NodeType::Tech, false, false, false, false, 1, 2, 0, 0, 0, 7, 0, false},
      // Sub-district 2: total inf = 3 (< min_hold_influence 4 -> always contested)
      {4, "tiny3", NodeSize::Large, NodeType::Tech, false, false, false, false, 2, 3, 0, 0, 0, 2, 0, false},
  };

  TerritoryEngine engine(defs);
  auto state = engine.CreateInitialState(0);

  // Sub-district 1: F=2 has 5/10 (50%, strictly highest over F=3 (3) and Scavs (2)) -> F=2 holds!
  const auto h1 = engine.ResolveSubDistrictHolder(state, 1);
  NT_CHECK(h1.holder_faction_id == 2 && h1.holder_influence == 5 && h1.total_influence == 10);

  // Sub-district 2: total_inf 3 < min_hold_influence 4 -> contested (0).
  NT_CHECK(engine.ResolveSubDistrictHolder(state, 2).holder_faction_id == 0);

  // F=3 captures Scav node 3 -> now F=2 has 5 and F=3 has 5 (50/50 TIE) -> contested (0)!
  std::vector<TerritoryEvent> evts;
  NT_CHECK(engine.ResolveCapture(state, 3, 3, false, CaptureReason::Assault, 100, evts));
  NT_CHECK(engine.ResolveSubDistrictHolder(state, 1).holder_faction_id == 0);

  // StepDay emits SubDistrictHolderChanged (2 -> 0).
  evts.clear();
  engine.StepDay(state, 86400, evts);
  bool saw_change = false;
  for (const auto& e : evts) {
    if (e.type == TerritoryEventType::SubDistrictHolderChanged && e.primary_id == 1 &&
        e.secondary_id == 2 && e.tertiary_id == 0) {
      saw_change = true;
    }
  }
  NT_CHECK(saw_change);
}

void TestRevolt24HourWindowStrengthRegenAndWeeklySummary() {
  using namespace neon::sim;

  TerritoryDefs defs;
  defs.nodes = {
      {1, "revolt_flip", NodeSize::Medium, NodeType::Economy, false, false, false, false, 1, 2, 0, 0, 0, 2, 0, false},
      {2, "revolt_quell", NodeSize::Medium, NodeType::Economy, false, false, false, false, 1, 2, 0, 0, 0, 2, 0, false},
      {3, "regen_normal", NodeSize::Small, NodeType::Tech, false, true, false, false, 1, 1, 0, 0, 0, 3, 0, false},
      {4, "regen_choke", NodeSize::Small, NodeType::Tech, false, false, false, false, 1, 1, 0, 0, 0, 11, 0, false},
  };

  TerritoryEngine engine(defs);
  auto state = engine.CreateInitialState(0);
  TerritoryExternalContext ctx;
  ctx.chokepoint_factions.insert(11);

  // Damage nodes 3 and 4 equally to compare normal vs Supply Chokepoint hourly regen.
  NT_CHECK(engine.ApplyGarrisonDamage(state, 3, -0.5));
  NT_CHECK(engine.ApplyGarrisonDamage(state, 4, -0.5));

  std::vector<TerritoryEvent> evts;
  NT_CHECK(engine.TriggerLoyaltyRevolt(state, 1, 20, 0, evts)); // Arasaka pushing node 1
  NT_CHECK(engine.TriggerLoyaltyRevolt(state, 2, 20, 0, evts));
  NT_CHECK(TerritoryEngine::FindNodeConst(state, 1)->revolt_hours_remaining == 24);
  NT_CHECK(TerritoryEngine::FindNodeConst(state, 1)->strength < 1.0);

  // Stabilize loyalty on node 2 at hour 5 -> should quell cleanly on hour 5!
  for (int32_t h = 1; h <= 23; ++h) {
    if (h == 5) {
      ctx.node_loyalty[2] = 30.0;
    }
    engine.StepHour(state, h * 3600, ctx, evts);
  }

  // After 23 hours: node 2 quelled, node 1 still held by F=2 with 1 hour left.
  NT_CHECK(TerritoryEngine::FindNodeConst(state, 2)->controller_faction_id == 2);
  NT_CHECK(TerritoryEngine::FindNodeConst(state, 2)->revolt_hours_remaining == 0);
  NT_CHECK(TerritoryEngine::FindNodeConst(state, 1)->controller_faction_id == 2);
  NT_CHECK(TerritoryEngine::FindNodeConst(state, 1)->revolt_hours_remaining == 1);

  // Normal node 3 regenerated strictly faster than chokepoint node 4.
  NT_CHECK(TerritoryEngine::FindNodeConst(state, 3)->strength >
           TerritoryEngine::FindNodeConst(state, 4)->strength);

  // Hour 24: node 1 flips to Arasaka (20) via RevoltFlip while F=2 retains legal title!
  evts.clear();
  engine.StepHour(state, 24 * 3600, ctx, evts);
  const auto* n1 = TerritoryEngine::FindNodeConst(state, 1);
  NT_CHECK(n1->controller_faction_id == 20);
  NT_CHECK(n1->title_faction_id == 2);
  NT_CHECK(n1->revolt_hours_remaining == 0);

  // StepWeek reports exact weekly net deltas: F=2 (-1), F=20 (+1).
  evts.clear();
  engine.StepWeek(state, 7 * 86400, evts);
  bool saw_f2_loss = false;
  bool saw_f20_gain = false;
  for (const auto& e : evts) {
    if (e.type == TerritoryEventType::WeeklyTerritorySummary) {
      if (e.primary_id == 2 && e.amount == -1) saw_f2_loss = true;
      if (e.primary_id == 20 && e.amount == 1) saw_f20_gain = true;
    }
  }
  NT_CHECK(saw_f2_loss);
  NT_CHECK(saw_f20_gain);
}

} // namespace

int RunTerritoryTests() {
  g_terr_failures = 0;
  TestGuardRingsAndActingHq();
  TestFoundingLandlessScavSwarmAndNoTitleInvariant();
  TestSubDistrictHoldingAndDailyTransitions();
  TestRevolt24HourWindowStrengthRegenAndWeeklySummary();
  return g_terr_failures;
}
