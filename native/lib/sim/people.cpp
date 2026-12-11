#include "people.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace neon::sim {

namespace {

double DistSq3(const GarrisonPoint& a, const GarrisonPoint& b) {
  const double dx = a.x - b.x;
  const double dy = a.y - b.y;
  const double dz = a.z - b.z;
  return dx * dx + dy * dy + dz * dz;
}

int32_t TypePriorityForFaction(NodeType type, bool is_corp) {
  if (is_corp) {
    // Corps prefer economy first, then tech, espionage, military.
    switch (type) {
      case NodeType::Economy:   return 3;
      case NodeType::Tech:      return 2;
      case NodeType::Espionage: return 1;
      case NodeType::Military:  return 0;
    }
  } else {
    // Gangs prefer military first, then economy, espionage, tech.
    switch (type) {
      case NodeType::Military:  return 3;
      case NodeType::Economy:   return 2;
      case NodeType::Espionage: return 1;
      case NodeType::Tech:      return 0;
    }
  }
  return 0;
}

int32_t SeniorityKey(const PersonRecord& p) {
  switch (p.role) {
    case PersonRole::Leader:        return 0;
    case PersonRole::CouncilMember: return 100 + std::max(0, p.rank_order);
    case PersonRole::Lieutenant:    return 10000 + p.person_id;
    case PersonRole::Politician:    return 100000 + p.person_id;
  }
  return 100000;
}

}  // namespace

const char* PersonStateName(PersonState state) {
  switch (state) {
    case PersonState::Seated:   return "Seated";
    case PersonState::Away:     return "Away";
    case PersonState::Unseated: return "Unseated";
    case PersonState::Hiding:   return "Hiding";
    case PersonState::Dead:     return "Dead";
  }
  return "Unknown";
}

bool IsPrincipalRole(PersonRole role) {
  return role == PersonRole::Leader || role == PersonRole::CouncilMember;
}

void PersonLedger::Clear() {
  people_.clear();
  next_person_id_ = 1;
}

void PersonLedger::SeedFromGarrisonNodes(const std::vector<GarrisonNodeAnchors>& nodes) {
  Clear();
  for (const auto& n : nodes) {
    if (n.lore_boss_name.empty()) {
      continue;
    }
    PersonRecord rec;
    rec.display_name = n.lore_boss_name;
    rec.record_id = n.lore_boss_record_id;
    rec.faction_id = n.initial_faction_id;
    rec.role = n.is_hq ? PersonRole::Leader : PersonRole::Lieutenant;
    rec.rank_order = 0;
    rec.is_lore = true;
    rec.state = PersonState::Seated;
    rec.seated_node_id = n.node_id;
    rec.origin_node_id = n.node_id;
    AddPerson(std::move(rec));
  }
}

std::vector<int32_t> PoliticianCampaignVenues(size_t party_index) {
  switch (party_index) {
    case 0: // Pro-Corp: Konpeki 26, Embers 46, Biotechnica 76, Arasaka Estate 44
      return {26, 46, 76, 44};
    case 1: // Federalist: Peralez Apt 55, Slayton Apt 83, Gutierrez Apt 118, Yacht 77
      return {55, 83, 118, 77};
    default: // Pro-Gang: Clouds 34, Dark Matter 58, Albach Condo 82, Black Sapphire 50
      return {34, 58, 82, 50};
  }
}

int32_t PersonLedger::AddPolitician(
    const std::string& name, const std::string& record_id, bool is_lore, std::vector<int32_t> venues) {
  PersonRecord rec;
  rec.display_name = name;
  rec.record_id = record_id;
  rec.faction_id = 0;
  rec.role = PersonRole::Politician;
  rec.rank_order = 0;
  rec.is_lore = is_lore;
  rec.state = PersonState::Seated;
  rec.seated_node_id = venues.empty() ? 0 : venues.front();
  rec.origin_node_id = rec.seated_node_id;
  rec.politician_venues = std::move(venues);
  return AddPerson(std::move(rec));
}

SeededPoliticians PersonLedger::SeedPoliticians() {
  auto find_or_add = [&](const std::string& name,
                         const std::string& record_id,
                         bool is_lore,
                         std::vector<int32_t> venues) -> int32_t {
    for (const auto& p : people_) {
      if (p.role == PersonRole::Politician && p.display_name == name) {
        return p.person_id;
      }
    }
    return AddPolitician(name, record_id, is_lore, std::move(venues));
  };

  // Canonical Day-0 Night City roster (P-01). Weldon Holt is Deputy Mayor and the Pro-Corp
  // replacement candidate if Rhyne dies.
  SeededPoliticians out;
  out.mayor_person_id = find_or_add(
      "Lucius Rhyne", "Character.sq012_lucius_rhyne", true, PoliticianCampaignVenues(0));
  out.deputy_mayor_person_id =
      find_or_add("Weldon Holt", "Character.sq012_weldon_holt", true, {26, 50, 76, 46});
  const int32_t peralez_id = find_or_add(
      "Jefferson Peralez", "Character.Jefferson_Peralez", true, PoliticianCampaignVenues(1));
  const int32_t vargas_id =
      find_or_add("Mateo \"Slick\" Vargas", "", false, PoliticianCampaignVenues(2));
  out.party_candidate_person_ids = {out.mayor_person_id, peralez_id, vargas_id};
  return out;
}

int32_t PersonLedger::AddPerson(PersonRecord rec) {
  if (rec.person_id <= 0) {
    rec.person_id = next_person_id_++;
  } else {
    next_person_id_ = std::max(next_person_id_, rec.person_id + 1);
  }
  const int32_t id = rec.person_id;
  people_.push_back(std::move(rec));
  return id;
}

const PersonRecord* PersonLedger::Find(int32_t person_id) const {
  for (const auto& p : people_) {
    if (p.person_id == person_id) {
      return &p;
    }
  }
  return nullptr;
}

PersonRecord* PersonLedger::FindMutable(int32_t person_id) {
  for (auto& p : people_) {
    if (p.person_id == person_id) {
      return &p;
    }
  }
  return nullptr;
}

bool PersonLedger::HasSeatedPrincipal(
    int32_t node_id,
    int32_t faction_id,
    int32_t exclude_person_id) const {
  for (const auto& p : people_) {
    if (p.person_id == exclude_person_id) continue;
    if (p.faction_id == faction_id &&
        p.state == PersonState::Seated &&
        p.seated_node_id == node_id &&
        IsPrincipalRole(p.role)) {
      return true;
    }
  }
  return false;
}

ResolvedNodeBosses PersonLedger::ResolveNodeBosses(
    int32_t node_id,
    int32_t controller_faction_id) const {
  ResolvedNodeBosses out;
  std::vector<const PersonRecord*> candidates;
  for (const auto& p : people_) {
    if (p.role == PersonRole::Politician) {
      continue;
    }
    if (p.state == PersonState::Seated &&
        p.seated_node_id == node_id &&
        p.faction_id == controller_faction_id) {
      candidates.push_back(&p);
    }
  }
  if (candidates.empty()) {
    return out;
  }
  std::sort(candidates.begin(), candidates.end(), [](const PersonRecord* a, const PersonRecord* b) {
    return SeniorityKey(*a) < SeniorityKey(*b);
  });
  out.primary = candidates.front();
  for (size_t i = 1; i < candidates.size(); ++i) {
    if (IsPrincipalRole(candidates[i]->role)) {
      out.extra_principals.push_back(candidates[i]);
    }
  }
  return out;
}

int32_t PersonLedger::ResolveActingHqNode(int32_t faction_id) const {
  for (const auto& p : people_) {
    if (p.faction_id == faction_id &&
        p.role == PersonRole::Leader &&
        p.state == PersonState::Seated &&
        p.seated_node_id > 0) {
      return p.seated_node_id;
    }
  }
  return 0;
}

bool PersonLedger::MarkAway(int32_t person_id, int32_t action_id) {
  auto* p = FindMutable(person_id);
  if (p == nullptr || p->state == PersonState::Dead) {
    return false;
  }
  p->state = PersonState::Away;
  p->away_action_id = action_id;
  return true;
}

bool PersonLedger::MarkDead(int32_t person_id) {
  auto* p = FindMutable(person_id);
  if (p == nullptr) {
    return false;
  }
  p->state = PersonState::Dead;
  p->seated_node_id = 0;
  p->away_action_id = 0;
  return true;
}

int32_t PersonLedger::PickBestNodeForPrincipal(
    int32_t faction_id,
    bool faction_is_corp,
    const GarrisonPoint& lost_seat_pos,
    const std::vector<NodeControlInfo>& all_nodes) const {
  auto pick_with_filter = [&](bool require_no_principal) -> int32_t {
    const NodeControlInfo* best = nullptr;
    double best_dist_sq = std::numeric_limits<double>::max();
    for (const auto& n : all_nodes) {
      if (n.controller_faction_id != faction_id) {
        continue;
      }
      if (require_no_principal && HasSeatedPrincipal(n.node_id, faction_id, 0)) {
        continue;
      }
      const double d2 = DistSq3(n.pos, lost_seat_pos);
      if (best == nullptr) {
        best = &n;
        best_dist_sq = d2;
        continue;
      }
      // L14.2 exact ordering:
      // 1) Original HQ; 2) Influence (size); 3) Node type (military for gangs, economy for corps); 4) Distance.
      if (n.is_original_hq_for_faction != best->is_original_hq_for_faction) {
        if (n.is_original_hq_for_faction) {
          best = &n;
          best_dist_sq = d2;
        }
        continue;
      }
      const int32_t inf_n = ComputeNodeInfluence(n.size, n.is_original_hq_for_faction);
      const int32_t inf_b = ComputeNodeInfluence(best->size, best->is_original_hq_for_faction);
      if (inf_n != inf_b) {
        if (inf_n > inf_b) {
          best = &n;
          best_dist_sq = d2;
        }
        continue;
      }
      const int32_t tp_n = TypePriorityForFaction(n.type, faction_is_corp);
      const int32_t tp_b = TypePriorityForFaction(best->type, faction_is_corp);
      if (tp_n != tp_b) {
        if (tp_n > tp_b) {
          best = &n;
          best_dist_sq = d2;
        }
        continue;
      }
      if (d2 < best_dist_sq) {
        best = &n;
        best_dist_sq = d2;
      }
    }
    return best != nullptr ? best->node_id : 0;
  };

  // Prefer a held node with no principal already seated; if none, join the most valuable node anyway (L14.2).
  const int32_t unshared = pick_with_filter(true);
  if (unshared > 0) {
    return unshared;
  }
  return pick_with_filter(false);
}

PersonState PersonLedger::ReturnFromAction(
    int32_t person_id,
    const std::vector<NodeControlInfo>& all_nodes,
    bool faction_is_corp,
    const std::vector<int32_t>& hostile_faction_ids) {
  auto* p = FindMutable(person_id);
  if (p == nullptr || p->state == PersonState::Dead) {
    return PersonState::Dead;
  }
  p->away_action_id = 0;

  auto find_node = [&](int32_t nid) -> const NodeControlInfo* {
    for (const auto& n : all_nodes) {
      if (n.node_id == nid) return &n;
    }
    return nullptr;
  };

  // L14.5: Politician picks highest-ranked acceptable venue whose controller is not hostile.
  if (p->role == PersonRole::Politician) {
    for (int32_t vid : p->politician_venues) {
      const auto* n = find_node(vid);
      if (n == nullptr) continue;
      const bool hostile = std::find(
                               hostile_faction_ids.begin(),
                               hostile_faction_ids.end(),
                               n->controller_faction_id) != hostile_faction_ids.end();
      if (!hostile) {
        p->state = PersonState::Seated;
        p->seated_node_id = vid;
        return p->state;
      }
    }
    p->state = PersonState::Hiding;
    p->seated_node_id = 0;
    return p->state;
  }

  // If their previous seat is still held by their faction, return directly to it.
  if (p->seated_node_id > 0) {
    if (const auto* cur = find_node(p->seated_node_id);
        cur != nullptr && cur->controller_faction_id == p->faction_id) {
      p->state = PersonState::Seated;
      return p->state;
    }
  }

  const GarrisonPoint lost_pos = [&]() -> GarrisonPoint {
    if (const auto* lost = find_node(p->seated_node_id); lost != nullptr) {
      return lost->pos;
    }
    return GarrisonPoint{};
  }();

  // Check if faction holds any node at all (L14.4).
  bool has_any_node = false;
  for (const auto& n : all_nodes) {
    if (n.controller_faction_id == p->faction_id) {
      has_any_node = true;
      break;
    }
  }
  if (!has_any_node) {
    p->state = PersonState::Hiding;
    p->seated_node_id = 0;
    return p->state;
  }

  // L14.1: Lieutenants whose node fell while away move into the Unseated pool.
  if (p->role == PersonRole::Lieutenant) {
    p->state = PersonState::Unseated;
    p->seated_node_id = 0;
    return p->state;
  }

  // L14.2: Principal takes the most valuable held node (stepping any seated lieutenant into pool).
  const int32_t target_node =
      PickBestNodeForPrincipal(p->faction_id, faction_is_corp, lost_pos, all_nodes);
  if (target_node <= 0) {
    p->state = PersonState::Hiding;
    p->seated_node_id = 0;
    return p->state;
  }
  for (auto& other : people_) {
    if (other.person_id != p->person_id &&
        other.faction_id == p->faction_id &&
        other.role == PersonRole::Lieutenant &&
        other.state == PersonState::Seated &&
        other.seated_node_id == target_node) {
      other.state = PersonState::Unseated;
      other.seated_node_id = 0;
    }
  }
  p->state = PersonState::Seated;
  p->seated_node_id = target_node;
  return p->state;
}

NodeCapturePeopleOutcome PersonLedger::OnNodeCaptured(
    int32_t node_id,
    int32_t old_faction_id,
    int32_t new_faction_id) {
  NodeCapturePeopleOutcome out;

  // 1. Everyone currently Seated at node_id dies (L12.5 + L14.2 + L14.5).
  for (auto& p : people_) {
    if (p.state != PersonState::Seated || p.seated_node_id != node_id) {
      continue;
    }
    if (p.role == PersonRole::Politician) {
      p.state = PersonState::Dead;
      p.seated_node_id = 0;
      out.killed_politician_ids.push_back(p.person_id);
    } else if (p.faction_id == old_faction_id || old_faction_id == 0) {
      p.state = PersonState::Dead;
      p.seated_node_id = 0;
      out.killed_person_ids.push_back(p.person_id);
    }
  }

  // 2. Seat a Hiding principal of new_faction_id first (most senior first, L14.4).
  PersonRecord* hiding_principal = nullptr;
  for (auto& p : people_) {
    if (p.faction_id == new_faction_id &&
        p.state == PersonState::Hiding &&
        IsPrincipalRole(p.role)) {
      if (hiding_principal == nullptr || SeniorityKey(p) < SeniorityKey(*hiding_principal)) {
        hiding_principal = &p;
      }
    }
  }
  if (hiding_principal != nullptr) {
    hiding_principal->state = PersonState::Seated;
    hiding_principal->seated_node_id = node_id;
    out.seated_person_id = hiding_principal->person_id;
    return out;
  }

  // 3. Otherwise seat a pooled Unseated (or Hiding) lieutenant of new_faction_id (L14.1).
  for (auto& p : people_) {
    if (p.faction_id == new_faction_id &&
        p.role == PersonRole::Lieutenant &&
        (p.state == PersonState::Unseated || p.state == PersonState::Hiding)) {
      p.state = PersonState::Seated;
      p.seated_node_id = node_id;
      out.seated_person_id = p.person_id;
      return out;
    }
  }

  return out;
}

}  // namespace neon::sim
