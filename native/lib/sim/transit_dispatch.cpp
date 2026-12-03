#include "transit_dispatch.hpp"

#include <algorithm>
#include <unordered_map>
#include <utility>

#include "territory.hpp"

namespace neon::sim {

namespace {

double DistSq2D(const GarrisonPoint& a, const GarrisonPoint& b) {
  const double dx = a.x - b.x;
  const double dy = a.y - b.y;
  return dx * dx + dy * dy;
}

uint64_t Mix(uint64_t x) {
  // splitmix64 finalizer: deterministic, well-spread picks from a small seed.
  x += 0x9E3779B97F4A7C15ULL;
  x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
  x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
  return x ^ (x >> 31U);
}

size_t Pick(uint64_t seed, uint64_t salt, size_t n) {
  return n == 0U ? 0U : static_cast<size_t>(Mix(seed ^ (salt * 0xD1B54A32D192ED03ULL)) % n);
}

using NodeIndex = std::unordered_map<int32_t, const DispatchNode*>;

NodeIndex IndexNodes(const std::vector<DispatchNode>& nodes) {
  NodeIndex idx;
  idx.reserve(nodes.size());
  for (const auto& n : nodes) {
    if (n.node_id > 0) {
      idx.emplace(n.node_id, &n);
    }
  }
  return idx;
}

// Owned nodes of faction_id sorted nearest-first to `to` (excluding exclude_id).
std::vector<const DispatchNode*> OwnedNodesNearest(
    const std::vector<DispatchNode>& nodes,
    int32_t faction_id,
    const GarrisonPoint& to,
    int32_t exclude_id) {
  std::vector<const DispatchNode*> out;
  for (const auto& n : nodes) {
    if (n.node_id > 0 && n.node_id != exclude_id && n.controller_faction_id == faction_id) {
      out.push_back(&n);
    }
  }
  std::sort(out.begin(), out.end(), [&](const DispatchNode* a, const DispatchNode* b) {
    const double da = DistSq2D(a->pos, to);
    const double db = DistSq2D(b->pos, to);
    if (da != db) return da < db;
    return a->node_id < b->node_id;
  });
  return out;
}

// A battle convoy leaves from the faction's nearest node adjacent to the target,
// or from its nearest owned node anywhere when it holds no neighbour.
int32_t BattleConvoyOrigin(
    const std::vector<DispatchNode>& nodes,
    const std::vector<DispatchLink>& links,
    const NodeIndex& idx,
    int32_t faction_id,
    int32_t target_node_id) {
  const auto tit = idx.find(target_node_id);
  if (tit == idx.end()) {
    return 0;
  }
  const GarrisonPoint& tpos = tit->second->pos;
  int32_t best = 0;
  double best_d = 0.0;
  for (const auto& l : links) {
    int32_t other = 0;
    if (l.node_a == target_node_id) {
      other = l.node_b;
    } else if (l.node_b == target_node_id) {
      other = l.node_a;
    } else {
      continue;
    }
    const auto oit = idx.find(other);
    if (oit == idx.end() || oit->second->controller_faction_id != faction_id) {
      continue;
    }
    const double d = DistSq2D(oit->second->pos, tpos);
    if (best == 0 || d < best_d || (d == best_d && other < best)) {
      best = other;
      best_d = d;
    }
  }
  if (best > 0) {
    return best;
  }
  const auto owned = OwnedNodesNearest(nodes, faction_id, tpos, target_node_id);
  return owned.empty() ? 0 : owned.front()->node_id;
}

}  // namespace

std::vector<AmbientTransitOrder> PlanAmbientTraffic(
    const AmbientTrafficInput& input,
    const AmbientTrafficTunables& tunables) {
  std::vector<AmbientTransitOrder> out;
  const size_t max_orders = static_cast<size_t>(std::max(0, tunables.max_orders_per_step));
  if (max_orders == 0U) {
    return out;
  }
  const NodeIndex idx = IndexNodes(input.nodes);

  auto push = [&](AmbientTransitOrder o) {
    if (out.size() >= max_orders || o.faction_id <= 0 || o.origin_node_id <= 0 ||
        o.dest_node_id <= 0 || o.origin_node_id == o.dest_node_id ||
        idx.find(o.origin_node_id) == idx.end() || idx.find(o.dest_node_id) == idx.end()) {
      return;
    }
    for (const auto& e : out) {
      if (e.kind == o.kind && e.origin_node_id == o.origin_node_id &&
          e.dest_node_id == o.dest_node_id) {
        return;
      }
    }
    out.push_back(o);
  };

  // 1. Battle convoys: AI attackers rolling to a fresh assault, defenders' QRF
  //    waves reinforcing. The player's own launches ride a player raid convoy.
  for (const auto& ev : input.events) {
    if (ev.faction_id <= 0 || ev.target_node_id <= 0) {
      continue;
    }
    if (ev.kind == AmbientSimEventKind::BattleLaunched && input.player_faction_id > 0 &&
        ev.faction_id == input.player_faction_id) {
      continue;
    }
    AmbientTransitOrder o;
    o.kind = TransitKind::AssaultConvoy;
    o.faction_id = ev.faction_id;
    o.origin_node_id =
        BattleConvoyOrigin(input.nodes, input.links, idx, ev.faction_id, ev.target_node_id);
    o.dest_node_id = ev.target_node_id;
    o.battle_id = ev.battle_id;
    o.vehicle_count = std::clamp(
        (std::max(1, ev.troops) + kVehicleSeatCount - 1) / kVehicleSeatCount,
        1,
        std::max(1, tunables.battle_convoy_vehicles));
    o.payload_amount = std::max(0, ev.troops);
    push(o);
  }

  if (input.hours_settled <= 0) {
    return out;
  }

  // 2. Supply runs: a logistics node ships to one of its faction's three
  //    nearest other nodes. Scavs keep no logistics.
  std::vector<const DispatchNode*> logistics;
  for (const auto& n : input.nodes) {
    if (n.is_logistics && n.controller_faction_id > 0 &&
        n.controller_faction_id != kTerritoryScavFactionId) {
      logistics.push_back(&n);
    }
  }
  for (int32_t k = 0; k < tunables.supply_runs_per_hour && !logistics.empty(); ++k) {
    const DispatchNode* src = logistics[Pick(input.seed, 11U + static_cast<uint64_t>(k), logistics.size())];
    const auto dests =
        OwnedNodesNearest(input.nodes, src->controller_faction_id, src->pos, src->node_id);
    if (dests.empty()) {
      continue;
    }
    const size_t choices = std::min<size_t>(3U, dests.size());
    AmbientTransitOrder o;
    o.kind = TransitKind::SupplyConvoy;
    o.faction_id = src->controller_faction_id;
    o.origin_node_id = src->node_id;
    o.dest_node_id = dests[Pick(input.seed, 23U + static_cast<uint64_t>(k), choices)]->node_id;
    o.vehicle_count = 2;
    o.payload_amount = 100;
    push(o);
  }

  // 3. Patrols: one car between two neighbouring nodes held by the same faction.
  std::vector<const DispatchLink*> patrol_links;
  for (const auto& l : input.links) {
    const auto a = idx.find(l.node_a);
    const auto b = idx.find(l.node_b);
    if (a != idx.end() && b != idx.end() && l.node_a != l.node_b &&
        a->second->controller_faction_id > 0 &&
        a->second->controller_faction_id == b->second->controller_faction_id) {
      patrol_links.push_back(&l);
    }
  }
  for (int32_t k = 0; k < tunables.patrols_per_hour && !patrol_links.empty(); ++k) {
    const DispatchLink* l =
        patrol_links[Pick(input.seed, 37U + static_cast<uint64_t>(k), patrol_links.size())];
    const bool flip = (Mix(input.seed + 53U + static_cast<uint64_t>(k)) & 1U) != 0U;
    AmbientTransitOrder o;
    o.kind = TransitKind::Patrol;
    o.faction_id = idx.at(l->node_a)->controller_faction_id;
    o.origin_node_id = flip ? l->node_b : l->node_a;
    o.dest_node_id = flip ? l->node_a : l->node_b;
    o.vehicle_count = 1;
    push(o);
  }
  return out;
}

AmbientDispatchResult DispatchAmbientOrders(
    TransitLedger& ledger,
    const std::vector<AmbientTransitOrder>& orders,
    const TransitRouteResolver& route_for,
    const FactionTechResolver& tech_for,
    int32_t max_active_ambient,
    OrgKind player_org_kind) {
  AmbientDispatchResult res;
  for (const auto& o : orders) {
    if (ledger.CountActiveAmbient() >= max_active_ambient) {
      ++res.skipped_cap;
      continue;
    }
    if (ledger.HasActiveTransit(o.kind, o.origin_node_id, o.dest_node_id)) {
      ++res.skipped_duplicate;
      continue;
    }
    std::vector<TransitWaypoint> route;
    if (route_for) {
      route = route_for(o.origin_node_id, o.dest_node_id);
    }
    if (route.size() < 2U) {
      ++res.skipped_no_route;
      continue;
    }
    const FactionTechTiers tech = tech_for ? tech_for(o.faction_id) : FactionTechTiers{};
    const int32_t tid = ledger.ScheduleTransit(
        o.kind,
        o.faction_id,
        tech,
        o.origin_node_id,
        o.dest_node_id,
        std::move(route),
        o.vehicle_count,
        o.payload_amount,
        player_org_kind);
    if (tid <= 0) {
      ++res.skipped_no_route;
      continue;
    }
    if (o.battle_id > 0) {
      if (auto* t = ledger.FindMutable(tid); t != nullptr) {
        t->battle_id = o.battle_id;
      }
    }
    ++res.scheduled;
    res.transit_ids.push_back(tid);
  }
  return res;
}

int32_t SelectRaidStagingOrigin(
    const std::vector<DispatchNode>& nodes,
    int32_t faction_id,
    int32_t target_node_id,
    const NodeRouteCheck& has_route,
    int32_t max_route_checks) {
  if (faction_id <= 0 || target_node_id <= 0) {
    return 0;
  }
  const DispatchNode* target = nullptr;
  for (const auto& n : nodes) {
    if (n.node_id == target_node_id) {
      target = &n;
      break;
    }
  }
  if (target == nullptr) {
    return 0;
  }
  const auto owned = OwnedNodesNearest(nodes, faction_id, target->pos, target_node_id);
  int32_t checks = 0;
  for (const auto* n : owned) {
    if (checks >= max_route_checks) {
      break;
    }
    ++checks;
    if (!has_route || has_route(n->node_id)) {
      return n->node_id;
    }
  }
  return 0;
}

}  // namespace neon::sim
