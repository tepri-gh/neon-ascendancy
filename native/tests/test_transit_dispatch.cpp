#include <iostream>
#include <set>
#include <vector>

#include "transit.hpp"
#include "transit_dispatch.hpp"

namespace {

int g_dispatch_failures = 0;

#define ND_CHECK(expr)                                                               \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
      ++g_dispatch_failures;                                                         \
      return;                                                                        \
    }                                                                                \
  } while (0)

using namespace neon::sim;

// A straight two-waypoint road between any two node positions.
std::vector<TransitWaypoint> StraightRoute(const DispatchNode& a, const DispatchNode& b) {
  TransitWaypoint wa;
  wa.road_node_id = a.node_id * 10;
  wa.pos = a.pos;
  TransitWaypoint wb;
  wb.road_node_id = b.node_id * 10;
  wb.pos = b.pos;
  return {wa, wb};
}

// Line of nodes along X: 1(F2) - 2(F2, logistics) - 3(F3) - 4(F3) - 5(F2), plus
// 6 (F2) linked to 2. Links follow the line.
struct Fixture {
  std::vector<DispatchNode> nodes;
  std::vector<DispatchLink> links;

  Fixture() {
    nodes = {
        {1, 2, {0.0, 0.0, 0.0}, false},
        {2, 2, {300.0, 0.0, 0.0}, true},
        {3, 3, {600.0, 0.0, 0.0}, false},
        {4, 3, {900.0, 0.0, 0.0}, false},
        {5, 2, {1200.0, 0.0, 0.0}, false},
        {6, 2, {300.0, 300.0, 0.0}, false},
    };
    links = {{1, 2}, {2, 3}, {3, 4}, {4, 5}, {2, 6}};
  }

  const DispatchNode* Find(int32_t id) const {
    for (const auto& n : nodes) {
      if (n.node_id == id) return &n;
    }
    return nullptr;
  }

  TransitRouteResolver Routes() const {
    return [this](int32_t o, int32_t d) -> std::vector<TransitWaypoint> {
      const auto* a = Find(o);
      const auto* b = Find(d);
      if (a == nullptr || b == nullptr) return {};
      return StraightRoute(*a, *b);
    };
  }
};

FactionTechTiers Tech(int32_t) {
  return FactionTechTiers{};
}

void TestBattleEventsScheduleAbstractConvoys() {
  Fixture fx;
  AmbientTrafficInput in;
  in.nodes = fx.nodes;
  in.links = fx.links;
  // F3 attacks node 2 (from adjacent node 3); F2 sends a QRF to node 4's battle
  // from its neighbour 5. No settled hour, so no routine traffic.
  in.events = {
      {AmbientSimEventKind::BattleLaunched, 41, 3, 2, 10},
      {AmbientSimEventKind::BattleReinforced, 42, 2, 4, 3},
  };
  const auto orders = PlanAmbientTraffic(in);
  ND_CHECK(orders.size() == 2U);
  ND_CHECK(orders[0].kind == TransitKind::AssaultConvoy);
  ND_CHECK(orders[0].faction_id == 3 && orders[0].origin_node_id == 3 && orders[0].dest_node_id == 2);
  ND_CHECK(orders[0].battle_id == 41);
  ND_CHECK(orders[0].vehicle_count == 2);  // 10 troops, capped at 2 cars.
  ND_CHECK(orders[1].faction_id == 2 && orders[1].origin_node_id == 5 && orders[1].dest_node_id == 4);
  ND_CHECK(orders[1].vehicle_count == 1);  // 3 troops fit one car.

  TransitLedger ledger;
  const auto res = DispatchAmbientOrders(ledger, orders, fx.Routes(), Tech);
  ND_CHECK(res.scheduled == 2);
  ND_CHECK(ledger.CountActiveAmbient() == 2);
  const auto* t = ledger.Find(res.transit_ids[0]);
  ND_CHECK(t != nullptr);
  ND_CHECK(t->status == TransitStatus::Abstract);
  ND_CHECK(t->battle_id == 41);
  ND_CHECK(!t->player_in_squad);

  // Abstract transits advance along their road and retire after arriving.
  ledger.AdvanceAbstract(1000.0f);
  ND_CHECK(ledger.Find(res.transit_ids[0])->status == TransitStatus::Arrived);
  ND_CHECK(ledger.CountActiveAmbient() == 0);
  ledger.AdvanceAbstract(kRetiredTransitKeepSec + 1.0f);
  ND_CHECK(ledger.All().empty());
}

void TestPlayerLaunchesAndRoutineTrafficRules() {
  Fixture fx;
  AmbientTrafficInput in;
  in.nodes = fx.nodes;
  in.links = fx.links;
  in.player_faction_id = 3;
  in.events = {{AmbientSimEventKind::BattleLaunched, 7, 3, 2, 8}};
  // The player's own assault rides a player raid convoy, not ambient traffic.
  ND_CHECK(PlanAmbientTraffic(in).empty());

  // A settled hour adds one supply run from the logistics node and one patrol
  // between same-faction neighbours, deterministically per seed.
  in.events.clear();
  in.hours_settled = 1;
  in.seed = 99;
  const auto a = PlanAmbientTraffic(in);
  const auto b = PlanAmbientTraffic(in);
  ND_CHECK(a.size() == 2U);
  ND_CHECK(a.size() == b.size());
  ND_CHECK(a[0].kind == TransitKind::SupplyConvoy);
  ND_CHECK(a[0].origin_node_id == 2 && a[0].faction_id == 2);
  ND_CHECK(a[0].dest_node_id == 1 || a[0].dest_node_id == 6 || a[0].dest_node_id == 5);
  ND_CHECK(a[1].kind == TransitKind::Patrol);
  const std::set<std::pair<int32_t, int32_t>> same_faction_links = {
      {1, 2}, {2, 1}, {3, 4}, {4, 3}, {2, 6}, {6, 2}};
  ND_CHECK(same_faction_links.count({a[1].origin_node_id, a[1].dest_node_id}) == 1U);
  for (size_t i = 0; i < a.size(); ++i) {
    ND_CHECK(a[i].origin_node_id == b[i].origin_node_id && a[i].dest_node_id == b[i].dest_node_id);
  }
}

void TestCitywideCapAndDuplicates() {
  Fixture fx;
  TransitLedger ledger;
  // A player raid does not count against the ambient cap.
  RaidConvoyRequest raid;
  raid.attacker_faction_id = 2;
  raid.origin_node_id = 1;
  raid.dest_node_id = 3;
  raid.battle_id = 5;
  raid.player_in_squad = true;
  raid.main_route = StraightRoute(*fx.Find(1), *fx.Find(3));
  const int32_t raid_id = ledger.ScheduleRaidConvoy(raid);
  ND_CHECK(raid_id > 0);
  ND_CHECK(ledger.FindActivePlayerRaid(5) == raid_id);
  ND_CHECK(ledger.FindActivePlayerRaid(6) == 0);

  std::vector<AmbientTransitOrder> orders;
  for (int32_t o = 1; o <= 6; ++o) {
    for (int32_t d = 1; d <= 6; ++d) {
      if (o != d) {
        orders.push_back({TransitKind::Patrol, 2, o, d, 0, 1, 0});
      }
    }
  }
  const auto res = DispatchAmbientOrders(ledger, orders, fx.Routes(), Tech, 4);
  ND_CHECK(res.scheduled == 4);
  ND_CHECK(res.skipped_cap == static_cast<int32_t>(orders.size()) - 4);
  ND_CHECK(ledger.CountActiveAmbient() == 4);

  // Re-dispatching a running origin->dest pair is a duplicate, not a new car.
  const auto again = DispatchAmbientOrders(ledger, {orders[0]}, fx.Routes(), Tech, 12);
  ND_CHECK(again.scheduled == 0 && again.skipped_duplicate == 1);

  // The default citywide cap holds no matter how many orders arrive.
  TransitLedger big;
  const auto full = DispatchAmbientOrders(big, orders, fx.Routes(), Tech);
  ND_CHECK(full.scheduled == kMaxCitywideAmbientTransits);
  ND_CHECK(big.CountActiveAmbient() == kMaxCitywideAmbientTransits);
}

void TestInvalidRoutesAreSkipped() {
  Fixture fx;
  TransitLedger ledger;
  const TransitRouteResolver no_road = [](int32_t, int32_t) { return std::vector<TransitWaypoint>{}; };
  const TransitRouteResolver one_point = [&](int32_t o, int32_t) {
    TransitWaypoint w;
    w.pos = fx.Find(o)->pos;
    return std::vector<TransitWaypoint>{w};
  };
  const std::vector<AmbientTransitOrder> orders = {
      {TransitKind::Patrol, 2, 1, 2, 0, 1, 0},
      {TransitKind::SupplyConvoy, 2, 2, 6, 0, 2, 100},
  };
  const auto a = DispatchAmbientOrders(ledger, orders, no_road, Tech);
  const auto b = DispatchAmbientOrders(ledger, orders, one_point, Tech);
  const auto c = DispatchAmbientOrders(ledger, orders, nullptr, nullptr);
  ND_CHECK(a.scheduled == 0 && a.skipped_no_route == 2);
  ND_CHECK(b.scheduled == 0 && b.skipped_no_route == 2);
  ND_CHECK(c.scheduled == 0 && c.skipped_no_route == 2);
  ND_CHECK(ledger.All().empty());

  // Unknown nodes and a battle faction holding no node never become orders.
  AmbientTrafficInput in;
  in.nodes = fx.nodes;
  in.links = fx.links;
  in.events = {
      {AmbientSimEventKind::BattleLaunched, 1, 3, 999, 8},
      {AmbientSimEventKind::BattleLaunched, 2, 77, 2, 8},
  };
  ND_CHECK(PlanAmbientTraffic(in).empty());
}

void TestRaidStagingOriginSelection() {
  Fixture fx;
  // F2 attacking node 3: nearest F2 nodes are 2 (300 m) then 5/6.
  ND_CHECK(SelectRaidStagingOrigin(fx.nodes, 2, 3, [](int32_t) { return true; }) == 2);

  // Node 2 has no road route to the target: fall back to the next nearest.
  std::vector<int32_t> checked;
  const auto picked = SelectRaidStagingOrigin(fx.nodes, 2, 3, [&](int32_t id) {
    checked.push_back(id);
    return id != 2;
  });
  ND_CHECK(picked == 6);  // 6 at 424 m beats 1 and 5 at 600 m.
  ND_CHECK(checked.front() == 2);

  // No routed friendly node, an unknown target, or a landless faction: 0.
  ND_CHECK(SelectRaidStagingOrigin(fx.nodes, 2, 3, [](int32_t) { return false; }) == 0);
  ND_CHECK(SelectRaidStagingOrigin(fx.nodes, 2, 999, [](int32_t) { return true; }) == 0);
  ND_CHECK(SelectRaidStagingOrigin(fx.nodes, 42, 3, [](int32_t) { return true; }) == 0);

  // The route check budget bounds A* work.
  int32_t calls = 0;
  (void)SelectRaidStagingOrigin(
      fx.nodes, 2, 3, [&](int32_t) { ++calls; return false; }, 2);
  ND_CHECK(calls == 2);

  // The target itself is never its own staging node.
  ND_CHECK(SelectRaidStagingOrigin(fx.nodes, 3, 3, [](int32_t) { return true; }) == 4);
}

}  // namespace

int RunTransitDispatchTests() {
  g_dispatch_failures = 0;
  TestBattleEventsScheduleAbstractConvoys();
  TestPlayerLaunchesAndRoutineTrafficRules();
  TestCitywideCapAndDuplicates();
  TestInvalidRoutesAreSkipped();
  TestRaidStagingOriginSelection();
  return g_dispatch_failures;
}
