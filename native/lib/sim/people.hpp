#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "garrison.hpp"

namespace neon::sim {

// C8 / L12 / L14: Pure C++20 Node People & Boss Continuity State Machine.
// Tracks lore bosses, generated lieutenants, principals (leaders / council),
// and politicians across node captures, raids, and deaths.

enum class PersonState : uint8_t {
  Seated = 0,
  Away = 1,
  Unseated = 2,
  Hiding = 3,
  Dead = 4,
};

enum class PersonRole : uint8_t {
  Leader = 0,         // Principal: acting HQ follows this person (L14.3).
  CouncilMember = 1,  // Principal: ranked below Leader (L14.2).
  Lieutenant = 2,     // Node boss: pools into Unseated when node falls while away (L14.1).
  Politician = 3,     // Non-boss: ranked acceptable venue list (L14.5).
};

struct PersonRecord {
  int32_t person_id = 0;
  std::string display_name;
  std::string record_id;   // Canonical Character.* (or na_lore_boss_* combat wrapper). Empty => generated template.
  int32_t faction_id = 0;
  PersonRole role = PersonRole::Lieutenant;
  int32_t rank_order = 0;  // Lower = more senior among council members.
  bool is_lore = false;
  PersonState state = PersonState::Seated;
  int32_t seated_node_id = 0;
  int32_t origin_node_id = 0;
  int32_t away_action_id = 0;
  // For politicians (L14.5): ranked venue/node ids where they may appear.
  std::vector<int32_t> politician_venues;
};

struct NodeControlInfo {
  int32_t node_id = 0;
  int32_t controller_faction_id = 0;
  bool is_original_hq_for_faction = false;
  NodeSize size = NodeSize::Small;
  NodeType type = NodeType::Economy;
  GarrisonPoint pos;
};

struct ResolvedNodeBosses {
  const PersonRecord* primary = nullptr;
  std::vector<const PersonRecord*> extra_principals;
};

struct NodeCapturePeopleOutcome {
  std::vector<int32_t> killed_person_ids;
  std::vector<int32_t> killed_politician_ids;
  int32_t seated_person_id = 0;  // Re-seated hiding principal or pooled lieutenant, or 0 if newly generated needed.
};

[[nodiscard]] const char* PersonStateName(PersonState state);
[[nodiscard]] bool IsPrincipalRole(PersonRole role);

class PersonLedger {
 public:
  void Clear();

  // Seed canonical lore bosses from world.db garrison_nodes (L12.6).
  void SeedFromGarrisonNodes(const std::vector<GarrisonNodeAnchors>& nodes);

  int32_t AddPerson(PersonRecord rec);

  [[nodiscard]] const PersonRecord* Find(int32_t person_id) const;
  [[nodiscard]] const std::vector<PersonRecord>& All() const { return people_; }

  // L12.3 + L14.2: Resolve who sits at node_id for controller_faction_id.
  // Primary boss is the most senior living Seated person of controller_faction_id at node_id;
  // additional Seated principals at the same node spawn as extra bosses.
  [[nodiscard]] ResolvedNodeBosses ResolveNodeBosses(
      int32_t node_id,
      int32_t controller_faction_id) const;

  // L14.3: Returns the node_id where faction_id's living Leader currently sits (acting HQ), or 0.
  [[nodiscard]] int32_t ResolveActingHqNode(int32_t faction_id) const;

  bool MarkAway(int32_t person_id, int32_t action_id);
  bool MarkDead(int32_t person_id);

  // L14.1 / L14.2 / L14.4 / L14.5: Called when an away person's action finishes.
  // Re-evaluates whether their faction still holds their seat; relocates, pools, or hides them.
  PersonState ReturnFromAction(
      int32_t person_id,
      const std::vector<NodeControlInfo>& all_nodes,
      bool faction_is_corp,
      const std::vector<int32_t>& hostile_faction_ids = {});

  // L12.5 + L14: Node falls from old_faction_id to new_faction_id.
  // - Everyone currently Seated at node_id dies (principals, lieutenants, present politicians).
  // - New controller seats a Hiding principal first, else a pooled Unseated lieutenant.
  NodeCapturePeopleOutcome OnNodeCaptured(
      int32_t node_id,
      int32_t old_faction_id,
      int32_t new_faction_id);

  // Pure L14.2 node valuation helper: selects best held node for a relocated principal.
  [[nodiscard]] int32_t PickBestNodeForPrincipal(
      int32_t faction_id,
      bool faction_is_corp,
      const GarrisonPoint& lost_seat_pos,
      const std::vector<NodeControlInfo>& all_nodes) const;

 private:
  [[nodiscard]] PersonRecord* FindMutable(int32_t person_id);
  [[nodiscard]] bool HasSeatedPrincipal(int32_t node_id, int32_t faction_id, int32_t exclude_person_id) const;

  int32_t next_person_id_ = 1;
  std::vector<PersonRecord> people_;
};

}  // namespace neon::sim
