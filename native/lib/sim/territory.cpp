#include "territory.hpp"

#include <algorithm>
#include <utility>

namespace neon::sim {

namespace {

uint64_t PackPair(int32_t a, int32_t b) {
  const uint32_t lo = static_cast<uint32_t>(std::min(a, b));
  const uint32_t hi = static_cast<uint32_t>(std::max(a, b));
  return (static_cast<uint64_t>(lo) << 32U) | static_cast<uint64_t>(hi);
}

void SetGarrisonStrength(TerritoryNodeRuntime& node, double strength) {
  if (strength > node.strength && node.strength < 1.0) {
    // Replenishment fills observed vacancies along with other missing slots.
    node.human_strength_adjustment *= (1.0 - strength) / (1.0 - node.strength);
  }
  node.strength = strength;
}

} // namespace

void TerritoryExternalContext::AddNonAggressionPact(int32_t faction_a, int32_t faction_b) {
  if (faction_a <= 0 || faction_b <= 0 || faction_a == faction_b) {
    return;
  }
  non_aggression_pacts.insert(PackPair(faction_a, faction_b));
}

bool TerritoryExternalContext::HasNonAggressionPact(int32_t faction_a, int32_t faction_b) const {
  if (faction_a <= 0 || faction_b <= 0 || faction_a == faction_b) {
    return false;
  }
  // Scavs are always at war with everyone and never bound by pacts.
  if (faction_a == kTerritoryScavFactionId || faction_b == kTerritoryScavFactionId) {
    return false;
  }
  return non_aggression_pacts.find(PackPair(faction_a, faction_b)) != non_aggression_pacts.end();
}

const char* AttackCheckReasonName(AttackCheckReason reason) {
  switch (reason) {
    case AttackCheckReason::Allowed:
      return "allowed";
    case AttackCheckReason::UnknownNode:
      return "unknown_node";
    case AttackCheckReason::InvalidAttacker:
      return "invalid_attacker";
    case AttackCheckReason::AlreadyControlled:
      return "already_controlled";
    case AttackCheckReason::NonAggressionPactBlocked:
      return "non_aggression_pact_blocked";
    case AttackCheckReason::NotAdjacent:
      return "not_adjacent";
    case AttackCheckReason::LargeGuardRingBlocked:
      return "large_guard_ring_blocked";
    case AttackCheckReason::HqGuardRingBlocked:
      return "hq_guard_ring_blocked";
    case AttackCheckReason::LandlessTargetTooLarge:
      return "landless_target_too_large";
  }
  return "unknown_node";
}

TerritoryTunables DefaultTerritoryTunables() {
  return TerritoryTunables{};
}

TerritoryEngine::TerritoryEngine(TerritoryDefs defs) : defs_(std::move(defs)) {
  for (size_t i = 0; i < defs_.sub_districts.size(); ++i) {
    sub_district_index_[defs_.sub_districts[i].sub_district_id] = i;
  }
  for (size_t i = 0; i < defs_.nodes.size(); ++i) {
    auto& nd = defs_.nodes[i];
    if (nd.influence <= 0) {
      nd.influence = ComputeNodeInfluence(nd.size, nd.is_hq);
    }
    if (nd.initial_controller_faction_id <= 0) {
      nd.initial_controller_faction_id = kTerritoryScavFactionId;
    }
    // Enforce Scav no-title invariant at definition boundary.
    if (nd.initial_controller_faction_id == kTerritoryScavFactionId ||
        nd.initial_title_faction_id == kTerritoryScavFactionId) {
      nd.initial_title_faction_id = 0;
    } else if (nd.initial_title_faction_id == 0 && !nd.initial_untitled) {
      nd.initial_title_faction_id = nd.initial_controller_faction_id;
    }
    node_def_index_[nd.node_id] = i;
  }
  for (const auto& link : defs_.links) {
    if (link.node_a == link.node_b) {
      continue;
    }
    if (node_def_index_.find(link.node_a) == node_def_index_.end() ||
        node_def_index_.find(link.node_b) == node_def_index_.end()) {
      continue;
    }
    auto& adj_a = adjacency_[link.node_a];
    if (std::find(adj_a.begin(), adj_a.end(), link.node_b) == adj_a.end()) {
      adj_a.push_back(link.node_b);
    }
    auto& adj_b = adjacency_[link.node_b];
    if (std::find(adj_b.begin(), adj_b.end(), link.node_a) == adj_b.end()) {
      adj_b.push_back(link.node_a);
    }
  }
  for (auto& [nid, neighbors] : adjacency_) {
    std::sort(neighbors.begin(), neighbors.end());
  }
}

TerritoryState TerritoryEngine::CreateInitialState(int32_t start_game_seconds) const {
  TerritoryState st;
  st.nodes.reserve(defs_.nodes.size());
  for (const auto& nd : defs_.nodes) {
    TerritoryNodeRuntime rt;
    rt.node_id = nd.node_id;
    rt.controller_faction_id = nd.initial_controller_faction_id;
    rt.title_faction_id =
        (nd.initial_title_faction_id == kTerritoryScavFactionId) ? 0 : nd.initial_title_faction_id;
    rt.bloc_id = 0;
    rt.strength = 1.0;
    rt.heat = 0.0;
    rt.contested_by_faction_id = 0;
    rt.revolt_hours_remaining = 0;
    rt.last_flip_seconds = start_game_seconds;
    st.nodes.push_back(rt);
  }
  st.last_sub_district_holders = ComputeAllSubDistrictHolders(st);
  for (const auto& n : st.nodes) {
    st.week_start_node_counts[n.controller_faction_id] += 1;
  }
  return st;
}

const TerritoryNodeDef* TerritoryEngine::FindNodeDef(int32_t node_id) const {
  const auto it = node_def_index_.find(node_id);
  return (it != node_def_index_.end()) ? &defs_.nodes[it->second] : nullptr;
}

const SubDistrictDef* TerritoryEngine::FindSubDistrictDef(int32_t sub_district_id) const {
  const auto it = sub_district_index_.find(sub_district_id);
  return (it != sub_district_index_.end()) ? &defs_.sub_districts[it->second] : nullptr;
}

const TerritoryNodeRuntime* TerritoryEngine::FindNodeConst(
    const TerritoryState& state, int32_t node_id) {
  for (const auto& n : state.nodes) {
    if (n.node_id == node_id) {
      return &n;
    }
  }
  return nullptr;
}

TerritoryNodeRuntime* TerritoryEngine::FindNode(TerritoryState& state, int32_t node_id) {
  for (auto& n : state.nodes) {
    if (n.node_id == node_id) {
      return &n;
    }
  }
  return nullptr;
}

const std::vector<int32_t>& TerritoryEngine::Neighbors(int32_t node_id) const {
  const auto it = adjacency_.find(node_id);
  return (it != adjacency_.end()) ? it->second : empty_neighbors_;
}

bool TerritoryEngine::AreAdjacent(int32_t node_a, int32_t node_b) const {
  const auto& nb = Neighbors(node_a);
  return std::binary_search(nb.begin(), nb.end(), node_b);
}

int32_t TerritoryEngine::CountFactionNodes(const TerritoryState& state, int32_t faction_id) const {
  int32_t count = 0;
  for (const auto& n : state.nodes) {
    if (n.controller_faction_id == faction_id) {
      ++count;
    }
  }
  return count;
}

int32_t TerritoryEngine::ComputeFactionInfluence(
    const TerritoryState& state, int32_t faction_id) const {
  int32_t total = 0;
  for (const auto& n : state.nodes) {
    if (n.controller_faction_id != faction_id) {
      continue;
    }
    const auto* ndef = FindNodeDef(n.node_id);
    if (ndef != nullptr) {
      total += ndef->influence;
    }
  }
  return total;
}

int32_t TerritoryEngine::ComputeBlocInfluence(
    const TerritoryState& state, int32_t faction_id, int32_t bloc_id) const {
  int32_t total = 0;
  for (const auto& n : state.nodes) {
    if (n.controller_faction_id != faction_id || n.bloc_id != bloc_id) {
      continue;
    }
    const auto* ndef = FindNodeDef(n.node_id);
    if (ndef != nullptr) {
      total += ndef->influence;
    }
  }
  return total;
}

bool TerritoryEngine::CanFoundGang(
    const TerritoryState& state, int32_t candidate_faction_id) const {
  if (candidate_faction_id <= 0 || candidate_faction_id == kTerritoryScavFactionId) {
    return false;
  }
  return CountFactionNodes(state, candidate_faction_id) >= 1;
}

bool TerritoryEngine::IsEffectiveHq(
    const TerritoryState& state,
    int32_t node_id,
    const TerritoryExternalContext& ctx) const {
  const auto* ndef = FindNodeDef(node_id);
  const auto* node = FindNodeConst(state, node_id);
  if (ndef == nullptr || node == nullptr) {
    return false;
  }
  if (ndef->is_hq) {
    return true;
  }
  const auto it = ctx.acting_hq_by_faction.find(node->controller_faction_id);
  return (it != ctx.acting_hq_by_faction.end() && it->second == node_id);
}

AttackCheckResult TerritoryEngine::CanAttackNode(
    const TerritoryState& state,
    int32_t attacker_faction_id,
    int32_t node_id,
    const TerritoryExternalContext& ctx) const {
  AttackCheckResult res;
  if (attacker_faction_id <= 0) {
    res.reason = AttackCheckReason::InvalidAttacker;
    return res;
  }
  const auto* ndef = FindNodeDef(node_id);
  const auto* node = FindNodeConst(state, node_id);
  if (ndef == nullptr || node == nullptr) {
    res.reason = AttackCheckReason::UnknownNode;
    return res;
  }
  const int32_t ctrl = node->controller_faction_id;
  if (ctrl == attacker_faction_id) {
    res.reason = AttackCheckReason::AlreadyControlled;
    return res;
  }
  if (ctx.HasNonAggressionPact(attacker_faction_id, ctrl)) {
    res.reason = AttackCheckReason::NonAggressionPactBlocked;
    return res;
  }

  const auto& nb = Neighbors(node_id);
  res.total_neighbors = static_cast<int32_t>(nb.size());
  bool has_adjacent_attacker = false;
  for (int32_t adj_id : nb) {
    const auto* adj = FindNodeConst(state, adj_id);
    if (adj == nullptr) {
      continue;
    }
    if (adj->controller_faction_id == ctrl) {
      res.controller_neighbors_held += 1;
    }
    if (adj->controller_faction_id == attacker_faction_id) {
      has_adjacent_attacker = true;
    }
  }

  const bool effective_hq = IsEffectiveHq(state, node_id, ctx);
  const int32_t attacker_nodes = CountFactionNodes(state, attacker_faction_id);

  // Landless (0-node) entry: player seizing first node to found a gang, wiped-out
  // faction in hiding re-entering, or Scav swarm raiding with 0 held nodes.
  if (attacker_nodes == 0) {
    res.used_landless_entry = true;
    if (effective_hq || ndef->size == NodeSize::Large || ndef->size == NodeSize::VeryLarge) {
      res.reason = AttackCheckReason::LandlessTargetTooLarge;
      return res;
    }
    res.reason = AttackCheckReason::Allowed;
    return res;
  }

  // Once a faction holds >= 1 node, strict adjacency applies.
  if (!has_adjacent_attacker) {
    res.reason = AttackCheckReason::NotAdjacent;
    return res;
  }

  // Guard ring check:
  // - HQ / Acting HQ / VeryLarge: controller must hold <= hq_max_controller_neighbors (0).
  // - Large: controller must hold <= 50% of adjacent nodes.
  // - Small / Medium: directly attackable from any adjacent owned node.
  if (effective_hq || ndef->size == NodeSize::VeryLarge) {
    if (res.controller_neighbors_held > defs_.tunables.hq_max_controller_neighbors) {
      res.reason = AttackCheckReason::HqGuardRingBlocked;
      return res;
    }
  } else if (ndef->size == NodeSize::Large) {
    if (res.total_neighbors > 0) {
      const double share = static_cast<double>(res.controller_neighbors_held) /
                           static_cast<double>(res.total_neighbors);
      if (share > defs_.tunables.large_max_controller_neighbor_share + 1e-9) {
        res.reason = AttackCheckReason::LargeGuardRingBlocked;
        return res;
      }
    }
  }

  res.reason = AttackCheckReason::Allowed;
  return res;
}

std::vector<int32_t> TerritoryEngine::GetAttackableNodes(
    const TerritoryState& state,
    int32_t attacker_faction_id,
    const TerritoryExternalContext& ctx) const {
  std::vector<int32_t> out;
  for (const auto& n : state.nodes) {
    if (CanAttackNode(state, attacker_faction_id, n.node_id, ctx).Allowed()) {
      out.push_back(n.node_id);
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

std::vector<int32_t> TerritoryEngine::GetBorderNodes(
    const TerritoryState& state, int32_t faction_id) const {
  std::vector<int32_t> out;
  for (const auto& n : state.nodes) {
    if (n.controller_faction_id != faction_id) {
      continue;
    }
    bool touches_other = false;
    for (int32_t adj_id : Neighbors(n.node_id)) {
      const auto* adj = FindNodeConst(state, adj_id);
      if (adj != nullptr && adj->controller_faction_id != faction_id) {
        touches_other = true;
        break;
      }
    }
    if (touches_other) {
      out.push_back(n.node_id);
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

SubDistrictHolding TerritoryEngine::ResolveSubDistrictHolder(
    const TerritoryState& state, int32_t sub_district_id) const {
  SubDistrictHolding res;
  res.sub_district_id = sub_district_id;
  const auto* sd = FindSubDistrictDef(sub_district_id);
  res.min_hold_influence =
      (sd != nullptr && sd->min_hold_influence > 0) ? sd->min_hold_influence
                                                    : defs_.tunables.default_min_hold_influence;

  std::unordered_map<int32_t, int32_t> inf_by_faction;
  for (const auto& n : state.nodes) {
    const auto* ndef = FindNodeDef(n.node_id);
    if (ndef == nullptr || ndef->sub_district_id != sub_district_id) {
      continue;
    }
    res.total_influence += ndef->influence;
    if (n.controller_faction_id > 0) {
      inf_by_faction[n.controller_faction_id] += ndef->influence;
    }
  }

  if (res.total_influence < res.min_hold_influence || inf_by_faction.empty()) {
    return res;
  }

  int32_t best_fid = 0;
  int32_t best_inf = 0;
  bool tied = false;
  for (const auto& [fid, inf] : inf_by_faction) {
    if (inf > best_inf) {
      best_inf = inf;
      best_fid = fid;
      tied = false;
    } else if (inf == best_inf) {
      tied = true;
    }
  }

  if (!tied && best_fid > 0) {
    const double share =
        static_cast<double>(best_inf) / static_cast<double>(res.total_influence);
    if (share + 1e-9 >= defs_.tunables.hold_share_threshold) {
      res.holder_faction_id = best_fid;
      res.holder_influence = best_inf;
    }
  }
  return res;
}

std::unordered_map<int32_t, int32_t> TerritoryEngine::ComputeAllSubDistrictHolders(
    const TerritoryState& state) const {
  std::unordered_set<int32_t> sd_ids;
  for (const auto& sd : defs_.sub_districts) {
    sd_ids.insert(sd.sub_district_id);
  }
  for (const auto& nd : defs_.nodes) {
    if (nd.sub_district_id > 0) {
      sd_ids.insert(nd.sub_district_id);
    }
  }
  std::unordered_map<int32_t, int32_t> out;
  out.reserve(sd_ids.size());
  for (int32_t sd_id : sd_ids) {
    out[sd_id] = ResolveSubDistrictHolder(state, sd_id).holder_faction_id;
  }
  return out;
}

AttackCheckResult TerritoryEngine::StartContest(
    TerritoryState& state,
    int32_t attacker_faction_id,
    int32_t node_id,
    const TerritoryExternalContext& ctx,
    int32_t game_seconds,
    std::vector<TerritoryEvent>& out_events) const {
  const auto check = CanAttackNode(state, attacker_faction_id, node_id, ctx);
  if (!check.Allowed()) {
    return check;
  }
  auto* node = FindNode(state, node_id);
  if (node == nullptr) {
    return check;
  }
  node->contested_by_faction_id = attacker_faction_id;
  node->heat = std::min(defs_.tunables.max_node_heat, node->heat + defs_.tunables.contest_heat_spike);
  out_events.push_back(TerritoryEvent{
      TerritoryEventType::NodeContested,
      game_seconds,
      node_id,
      node->controller_faction_id,
      attacker_faction_id,
      0,
  });
  return check;
}

bool TerritoryEngine::ClearContest(TerritoryState& state, int32_t node_id) const {
  auto* node = FindNode(state, node_id);
  if (node == nullptr) {
    return false;
  }
  node->contested_by_faction_id = 0;
  return true;
}

bool TerritoryEngine::ResolveCapture(
    TerritoryState& state,
    int32_t node_id,
    int32_t new_controller_faction_id,
    bool transfer_title,
    CaptureReason reason,
    int32_t game_seconds,
    std::vector<TerritoryEvent>& out_events,
    int32_t new_bloc_id) const {
  if (new_controller_faction_id <= 0) {
    return false;
  }
  auto* node = FindNode(state, node_id);
  if (node == nullptr) {
    return false;
  }
  const int32_t old_controller = node->controller_faction_id;
  if (old_controller == new_controller_faction_id) {
    return false;
  }

  node->controller_faction_id = new_controller_faction_id;
  node->bloc_id = std::max(0, new_bloc_id);
  node->contested_by_faction_id = 0;
  node->revolt_hours_remaining = 0;
  node->last_flip_seconds = game_seconds;
  node->human_strength_adjustment = 0.0;

  if (reason == CaptureReason::PurchaseDeal || reason == CaptureReason::PeaceSettlement) {
    node->strength = std::max(node->strength, 0.75);
  } else {
    node->strength = defs_.tunables.capture_initial_strength;
    node->heat = std::min(defs_.tunables.max_node_heat, node->heat + defs_.tunables.capture_heat_spike);
  }

  out_events.push_back(TerritoryEvent{
      TerritoryEventType::NodeControllerChanged,
      game_seconds,
      node_id,
      old_controller,
      new_controller_faction_id,
      static_cast<int64_t>(reason),
  });

  // Scavs never hold legal title. If capturing a Scav node without explicit title grant,
  // title remains 0 (untitled occupation -> must core via Politics).
  if (transfer_title && new_controller_faction_id != kTerritoryScavFactionId &&
      node->title_faction_id != new_controller_faction_id) {
    const int32_t old_title = node->title_faction_id;
    node->title_faction_id = new_controller_faction_id;
    out_events.push_back(TerritoryEvent{
        TerritoryEventType::NodeTitleChanged,
        game_seconds,
        node_id,
        old_title,
        new_controller_faction_id,
        0,
    });
  }
  return true;
}

bool TerritoryEngine::TransferTitle(
    TerritoryState& state,
    int32_t node_id,
    int32_t new_title_faction_id,
    int32_t game_seconds,
    std::vector<TerritoryEvent>& out_events) const {
  // Hard invariant: Scavs never hold legal title to a node.
  if (new_title_faction_id < 0 || new_title_faction_id == kTerritoryScavFactionId) {
    return false;
  }
  auto* node = FindNode(state, node_id);
  if (node == nullptr) {
    return false;
  }
  if (node->title_faction_id == new_title_faction_id) {
    return true;
  }
  const int32_t old_title = node->title_faction_id;
  node->title_faction_id = new_title_faction_id;
  out_events.push_back(TerritoryEvent{
      TerritoryEventType::NodeTitleChanged,
      game_seconds,
      node_id,
      old_title,
      new_title_faction_id,
      0,
  });
  return true;
}

bool TerritoryEngine::AssignBloc(
    TerritoryState& state,
    int32_t node_id,
    int32_t new_bloc_id,
    int32_t game_seconds,
    std::vector<TerritoryEvent>& out_events) const {
  if (new_bloc_id < 0) {
    return false;
  }
  auto* node = FindNode(state, node_id);
  if (node == nullptr) {
    return false;
  }
  if (node->bloc_id == new_bloc_id) {
    return true;
  }
  const int32_t old_bloc = node->bloc_id;
  node->bloc_id = new_bloc_id;
  out_events.push_back(TerritoryEvent{
      TerritoryEventType::NodeBlocChanged,
      game_seconds,
      node_id,
      old_bloc,
      new_bloc_id,
      0,
  });
  return true;
}

bool TerritoryEngine::ApplyGarrisonDamage(
    TerritoryState& state, int32_t node_id, double delta) const {
  auto* node = FindNode(state, node_id);
  if (node == nullptr) {
    return false;
  }
  SetGarrisonStrength(*node, std::clamp(node->strength + delta, 0.0, 1.0));
  return true;
}

void TerritoryEngine::ApplyGarrisonCasualty(
    TerritoryNodeRuntime& node, double slot_strength, double human_fraction, bool is_robot) const {
  const double previous_strength = node.strength;
  node.strength = std::clamp(previous_strength - slot_strength, 0.0, 1.0);
  const double estimated_before = previous_strength * human_fraction;
  const double human_before = std::clamp(estimated_before + node.human_strength_adjustment, 0.0, 1.0);
  const double human_after = is_robot ? human_before : std::max(0.0, human_before - slot_strength);
  node.human_strength_adjustment = human_after - node.strength * human_fraction;
}

bool TerritoryEngine::TriggerLoyaltyRevolt(
    TerritoryState& state,
    int32_t node_id,
    int32_t pushing_faction_id,
    int32_t game_seconds,
    std::vector<TerritoryEvent>& out_events) const {
  auto* node = FindNode(state, node_id);
  if (node == nullptr) {
    return false;
  }
  // If already in an active revolt window, don't reset the timer.
  if (node->revolt_hours_remaining > 0) {
    return true;
  }
  const int32_t rebel_faction =
      (pushing_faction_id > 0 && pushing_faction_id != node->controller_faction_id)
          ? pushing_faction_id
          : kTerritoryScavFactionId;
  if (rebel_faction == node->controller_faction_id) {
    return false;
  }

  const int32_t window = std::max(1, defs_.tunables.loyalty_revolt_window_hours);
  node->contested_by_faction_id = rebel_faction;
  node->revolt_hours_remaining = window;
  SetGarrisonStrength(*node, std::max(
      defs_.tunables.revolt_min_strength,
      node->strength - defs_.tunables.revolt_strength_shock));
  node->heat = std::min(defs_.tunables.max_node_heat, node->heat + defs_.tunables.contest_heat_spike);

  out_events.push_back(TerritoryEvent{
      TerritoryEventType::NodeRevoltStarted,
      game_seconds,
      node_id,
      node->controller_faction_id,
      rebel_faction,
      window,
  });
  return true;
}

bool TerritoryEngine::ResolveRevoltDefended(
    TerritoryState& state,
    int32_t node_id,
    int32_t game_seconds,
    std::vector<TerritoryEvent>& out_events) const {
  auto* node = FindNode(state, node_id);
  if (node == nullptr || node->revolt_hours_remaining <= 0) {
    return false;
  }
  node->revolt_hours_remaining = 0;
  node->contested_by_faction_id = 0;
  out_events.push_back(TerritoryEvent{
      TerritoryEventType::NodeRevoltQuelled,
      game_seconds,
      node_id,
      node->controller_faction_id,
      0,
      0,
  });
  return true;
}

void TerritoryEngine::StepHour(
    TerritoryState& state,
    int32_t game_seconds,
    const TerritoryExternalContext& ctx,
    std::vector<TerritoryEvent>& out_events) const {
  for (auto& n : state.nodes) {
    // 1. Active loyalty revolt countdown (default 24h tunable window).
    if (n.revolt_hours_remaining > 0) {
      const auto loy_it = ctx.node_loyalty.find(n.node_id);
      if (loy_it != ctx.node_loyalty.end() &&
          loy_it->second >= defs_.tunables.quell_loyalty_threshold) {
        n.revolt_hours_remaining = 0;
        n.contested_by_faction_id = 0;
        out_events.push_back(TerritoryEvent{
            TerritoryEventType::NodeRevoltQuelled,
            game_seconds,
            n.node_id,
            n.controller_faction_id,
            0,
            0,
        });
      } else {
        n.revolt_hours_remaining -= 1;
        if (n.revolt_hours_remaining == 0) {
          const int32_t winner = (n.contested_by_faction_id > 0) ? n.contested_by_faction_id
                                                                 : kTerritoryScavFactionId;
          // Old owner retains legal title (if any) so they keep a claim to retake it.
          ResolveCapture(
              state,
              n.node_id,
              winner,
              false,
              CaptureReason::RevoltFlip,
              game_seconds,
              out_events,
              0);
        }
      }
    }

    // 2. Passive garrison strength recovery on peaceful/uncontested nodes.
    if (n.contested_by_faction_id == 0 && n.strength < 1.0) {
      double regen = defs_.tunables.hourly_strength_regen;
      if (ctx.chokepoint_factions.find(n.controller_faction_id) != ctx.chokepoint_factions.end()) {
        regen *= defs_.tunables.chokepoint_recovery_mul;
      }
      SetGarrisonStrength(n, std::min(1.0, n.strength + regen));
    }

    // 3. Local heat cooling.
    if (n.heat > 0.0) {
      n.heat = std::max(0.0, n.heat - defs_.tunables.hourly_heat_decay);
    }
  }
}

void TerritoryEngine::StepDay(
    TerritoryState& state,
    int32_t game_seconds,
    std::vector<TerritoryEvent>& out_events) const {
  const auto current_holders = ComputeAllSubDistrictHolders(state);
  std::vector<int32_t> sd_ids;
  sd_ids.reserve(current_holders.size());
  for (const auto& [sd_id, _] : current_holders) {
    sd_ids.push_back(sd_id);
  }
  std::sort(sd_ids.begin(), sd_ids.end());

  for (int32_t sd_id : sd_ids) {
    const int32_t new_holder = current_holders.at(sd_id);
    const auto prev_it = state.last_sub_district_holders.find(sd_id);
    const int32_t old_holder = (prev_it != state.last_sub_district_holders.end()) ? prev_it->second : 0;
    if (new_holder != old_holder) {
      const auto holding = ResolveSubDistrictHolder(state, sd_id);
      state.last_sub_district_holders[sd_id] = new_holder;
      out_events.push_back(TerritoryEvent{
          TerritoryEventType::SubDistrictHolderChanged,
          game_seconds,
          sd_id,
          old_holder,
          new_holder,
          holding.holder_influence,
      });
    }
  }
}

void TerritoryEngine::StepWeek(
    TerritoryState& state,
    int32_t game_seconds,
    std::vector<TerritoryEvent>& out_events) const {
  std::unordered_map<int32_t, int32_t> counts;
  std::unordered_map<int32_t, int32_t> inf_totals;
  std::unordered_set<int32_t> all_fids;

  for (const auto& n : state.nodes) {
    counts[n.controller_faction_id] += 1;
    all_fids.insert(n.controller_faction_id);
    if (const auto* ndef = FindNodeDef(n.node_id); ndef != nullptr) {
      inf_totals[n.controller_faction_id] += ndef->influence;
    }
  }
  for (const auto& [fid, _] : state.week_start_node_counts) {
    all_fids.insert(fid);
  }

  std::vector<int32_t> sorted_fids(all_fids.begin(), all_fids.end());
  std::sort(sorted_fids.begin(), sorted_fids.end());

  for (int32_t fid : sorted_fids) {
    const int32_t cur = counts[fid];
    const int32_t prev = state.week_start_node_counts[fid];
    const int32_t delta = cur - prev;
    out_events.push_back(TerritoryEvent{
        TerritoryEventType::WeeklyTerritorySummary,
        game_seconds,
        fid,
        cur,
        inf_totals[fid],
        delta,
    });
  }

  state.week_start_node_counts = std::move(counts);
}

} // namespace neon::sim
