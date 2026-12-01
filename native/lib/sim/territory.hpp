#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "garrison.hpp"

namespace neon::sim {

// Pure C++20 Territory Node Simulation Engine (docs/design/territory-data-model.md).
// Owns the 123-node adjacency graph, guard rings (including dynamic acting HQ per L14.3),
// sub-district >= 50% holding, Scav no-title/swarm invariants, 24h tunable loyalty revolt
// window, and Hourly / Daily / Weekly territory ticks. Zero OS, SQLite, or engine deps.

inline constexpr int32_t kTerritoryScavFactionId = 7;

enum class AttackCheckReason : uint8_t {
  Allowed = 0,
  UnknownNode = 1,
  InvalidAttacker = 2,
  AlreadyControlled = 3,
  NonAggressionPactBlocked = 4,
  NotAdjacent = 5,
  LargeGuardRingBlocked = 6,
  HqGuardRingBlocked = 7,
  LandlessTargetTooLarge = 8,
};

enum class CaptureReason : uint8_t {
  Assault = 0,
  PurchaseDeal = 1,
  PeaceSettlement = 2,
  RevoltFlip = 3,
};

enum class TerritoryEventType : uint8_t {
  NodeControllerChanged = 1,
  NodeTitleChanged = 2,
  NodeBlocChanged = 3,
  NodeContested = 4,
  NodeRevoltStarted = 5,
  NodeRevoltQuelled = 6,
  SubDistrictHolderChanged = 7,
  WeeklyTerritorySummary = 8,
};

struct TerritoryEvent {
  TerritoryEventType type = TerritoryEventType::NodeControllerChanged;
  int32_t game_seconds = 0;
  int32_t primary_id = 0;   // node_id, sub_district_id, or faction_id
  int32_t secondary_id = 0; // old faction/bloc, or node_count
  int32_t tertiary_id = 0;  // new faction/bloc, attacker, or total_influence
  int64_t amount = 0;       // CaptureReason, revolt_hours, influence, or weekly delta
};

struct TerritoryTunables {
  int32_t default_min_hold_influence = 4;
  double hold_share_threshold = 0.5;
  double large_max_controller_neighbor_share = 0.5;
  int32_t hq_max_controller_neighbors = 0;

  int32_t loyalty_revolt_window_hours = 24;
  double revolt_strength_shock = 0.35;
  double revolt_min_strength = 0.15;
  double quell_loyalty_threshold = 25.0;

  double hourly_strength_regen = 0.015;
  double chokepoint_recovery_mul = 0.5;
  double capture_initial_strength = 0.35;
  double hourly_heat_decay = 0.25;
  double contest_heat_spike = 8.0;
  double capture_heat_spike = 15.0;
  double max_node_heat = 100.0;
};

struct SubDistrictDef {
  int32_t sub_district_id = 0;
  std::string code;
  int32_t district_id = 0;
  int32_t min_hold_influence = 0; // <= 0 uses tunables.default_min_hold_influence
};

struct TerritoryNodeDef {
  int32_t node_id = 0;
  std::string code;
  NodeSize size = NodeSize::Small;
  NodeType type = NodeType::Economy;
  bool is_hq = false;
  bool is_logistics = false;
  bool is_meeting_spot = false;
  bool is_multi_type = false;
  int32_t sub_district_id = 0;
  int32_t influence = 0; // <= 0 auto-derived via ComputeNodeInfluence(size, is_hq)
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
  int32_t initial_controller_faction_id = kTerritoryScavFactionId;
  int32_t initial_title_faction_id = 0; // 0 = defaults to controller unless initial_untitled or Scavs
  bool initial_untitled = false;
};

struct NodeLinkDef {
  int32_t node_a = 0;
  int32_t node_b = 0;
  double distance_m = 0.0;
  bool crosses_sub_district = false;
};

struct TerritoryDefs {
  TerritoryTunables tunables;
  std::vector<SubDistrictDef> sub_districts;
  std::vector<TerritoryNodeDef> nodes;
  std::vector<NodeLinkDef> links;
};

struct TerritoryNodeRuntime {
  int32_t node_id = 0;
  int32_t controller_faction_id = kTerritoryScavFactionId;
  int32_t title_faction_id = 0; // Invariant: never kTerritoryScavFactionId
  int32_t bloc_id = 0;
  double strength = 1.0; // [0.0, 1.0]
  double heat = 0.0;     // [0.0, max_node_heat]
  int32_t contested_by_faction_id = 0;
  int32_t revolt_hours_remaining = 0;
  int32_t last_flip_seconds = 0;
  // Correction to the tech-based human staffing estimate for observed casualties.
  double human_strength_adjustment = 0.0;
};

struct TerritoryState {
  std::vector<TerritoryNodeRuntime> nodes;
  // Last settled sub_district_id -> holder_faction_id (0 = contested) to emit transitions cleanly.
  std::unordered_map<int32_t, int32_t> last_sub_district_holders;
  // Snapshot of faction_id -> node_count at start of current week for anti-snowball growth delta.
  std::unordered_map<int32_t, int32_t> week_start_node_counts;
};

// Read-only cross-pillar context passed from Politics / Economy / PersonLedger.
struct TerritoryExternalContext {
  // faction_id -> acting HQ node_id (from PersonLedger::ResolveActingHqNode, L14.3).
  std::unordered_map<int32_t, int32_t> acting_hq_by_faction;
  // Factions currently suffering Economy Supply Chokepoint (slower hourly strength regen).
  std::unordered_set<int32_t> chokepoint_factions;
  // Packed (min(a,b) << 32 | max(a,b)) non-aggression pact pairs blocking attacks.
  std::unordered_set<uint64_t> non_aggression_pacts;
  // Optional current loyalty [0..100] from EconomyState (used to quell active revolts when stabilized).
  std::unordered_map<int32_t, double> node_loyalty;

  void AddNonAggressionPact(int32_t faction_a, int32_t faction_b);
  [[nodiscard]] bool HasNonAggressionPact(int32_t faction_a, int32_t faction_b) const;
};

struct AttackCheckResult {
  AttackCheckReason reason = AttackCheckReason::UnknownNode;
  int32_t controller_neighbors_held = 0;
  int32_t total_neighbors = 0;
  bool used_landless_entry = false;

  [[nodiscard]] bool Allowed() const { return reason == AttackCheckReason::Allowed; }
};

struct SubDistrictHolding {
  int32_t sub_district_id = 0;
  int32_t holder_faction_id = 0; // 0 = contested (tie, < 50%, or < min_hold_influence)
  int32_t holder_influence = 0;
  int32_t total_influence = 0;
  int32_t min_hold_influence = 4;
};

[[nodiscard]] const char* AttackCheckReasonName(AttackCheckReason reason);
[[nodiscard]] TerritoryTunables DefaultTerritoryTunables();

class TerritoryEngine {
 public:
  explicit TerritoryEngine(TerritoryDefs defs);

  [[nodiscard]] const TerritoryDefs& Defs() const { return defs_; }

  [[nodiscard]] TerritoryState CreateInitialState(int32_t start_game_seconds) const;

  // --- Tick integration (Hourly / Daily / Weekly) ---
  void StepHour(
      TerritoryState& state,
      int32_t game_seconds,
      const TerritoryExternalContext& ctx,
      std::vector<TerritoryEvent>& out_events) const;

  void StepDay(
      TerritoryState& state,
      int32_t game_seconds,
      std::vector<TerritoryEvent>& out_events) const;

  void StepWeek(
      TerritoryState& state,
      int32_t game_seconds,
      std::vector<TerritoryEvent>& out_events) const;

  // --- Pure derived queries ---
  [[nodiscard]] const TerritoryNodeDef* FindNodeDef(int32_t node_id) const;
  [[nodiscard]] const SubDistrictDef* FindSubDistrictDef(int32_t sub_district_id) const;
  [[nodiscard]] static const TerritoryNodeRuntime* FindNodeConst(
      const TerritoryState& state, int32_t node_id);
  [[nodiscard]] static TerritoryNodeRuntime* FindNode(
      TerritoryState& state, int32_t node_id);

  [[nodiscard]] const std::vector<int32_t>& Neighbors(int32_t node_id) const;
  [[nodiscard]] bool AreAdjacent(int32_t node_a, int32_t node_b) const;

  [[nodiscard]] int32_t CountFactionNodes(const TerritoryState& state, int32_t faction_id) const;
  [[nodiscard]] int32_t ComputeFactionInfluence(const TerritoryState& state, int32_t faction_id) const;
  [[nodiscard]] int32_t ComputeBlocInfluence(
      const TerritoryState& state, int32_t faction_id, int32_t bloc_id) const;

  // Player must hold >= 1 node (via purchase, Scav capture, or gang/corp capture) to found a gang.
  [[nodiscard]] bool CanFoundGang(const TerritoryState& state, int32_t candidate_faction_id) const;

  [[nodiscard]] bool IsEffectiveHq(
      const TerritoryState& state,
      int32_t node_id,
      const TerritoryExternalContext& ctx) const;

  [[nodiscard]] AttackCheckResult CanAttackNode(
      const TerritoryState& state,
      int32_t attacker_faction_id,
      int32_t node_id,
      const TerritoryExternalContext& ctx) const;

  [[nodiscard]] std::vector<int32_t> GetAttackableNodes(
      const TerritoryState& state,
      int32_t attacker_faction_id,
      const TerritoryExternalContext& ctx) const;

  // Returns nodes held by faction_id that share an edge with a different controller.
  [[nodiscard]] std::vector<int32_t> GetBorderNodes(
      const TerritoryState& state, int32_t faction_id) const;

  [[nodiscard]] SubDistrictHolding ResolveSubDistrictHolder(
      const TerritoryState& state, int32_t sub_district_id) const;

  [[nodiscard]] std::unordered_map<int32_t, int32_t> ComputeAllSubDistrictHolders(
      const TerritoryState& state) const;

  // --- Mutations & event reactors ---
  AttackCheckResult StartContest(
      TerritoryState& state,
      int32_t attacker_faction_id,
      int32_t node_id,
      const TerritoryExternalContext& ctx,
      int32_t game_seconds,
      std::vector<TerritoryEvent>& out_events) const;

  bool ClearContest(TerritoryState& state, int32_t node_id) const;

  // Transfers physical control of node_id. Enforces Scav no-title invariant:
  // Scavs can never hold title; capturing a Scav node leaves title = 0 unless transfer_title
  // explicitly grants it (e.g. peace settlement or title purchase).
  bool ResolveCapture(
      TerritoryState& state,
      int32_t node_id,
      int32_t new_controller_faction_id,
      bool transfer_title,
      CaptureReason reason,
      int32_t game_seconds,
      std::vector<TerritoryEvent>& out_events,
      int32_t new_bloc_id = 0) const;

  // Legal title transfer (coring completion, peace settlement, or title deal).
  // Rejects Scavs (faction_id == 7) because Scavs never hold legal title.
  bool TransferTitle(
      TerritoryState& state,
      int32_t node_id,
      int32_t new_title_faction_id,
      int32_t game_seconds,
      std::vector<TerritoryEvent>& out_events) const;

  bool AssignBloc(
      TerritoryState& state,
      int32_t node_id,
      int32_t new_bloc_id,
      int32_t game_seconds,
      std::vector<TerritoryEvent>& out_events) const;

  bool ApplyGarrisonDamage(TerritoryState& state, int32_t node_id, double delta) const;

  void ApplyGarrisonCasualty(
      TerritoryNodeRuntime& node, double slot_strength, double human_fraction, bool is_robot) const;

  // Reacts to Economy's NodeLoyaltyCollapsed: starts the tunable 24h revolt window.
  bool TriggerLoyaltyRevolt(
      TerritoryState& state,
      int32_t node_id,
      int32_t pushing_faction_id,
      int32_t game_seconds,
      std::vector<TerritoryEvent>& out_events) const;

  // Explicitly quells an active loyalty revolt (e.g. player/faction wins defense mission).
  bool ResolveRevoltDefended(
      TerritoryState& state,
      int32_t node_id,
      int32_t game_seconds,
      std::vector<TerritoryEvent>& out_events) const;

 private:
  TerritoryDefs defs_;
  std::unordered_map<int32_t, size_t> node_def_index_;
  std::unordered_map<int32_t, size_t> sub_district_index_;
  std::unordered_map<int32_t, std::vector<int32_t>> adjacency_;
  std::vector<int32_t> empty_neighbors_;
};

} // namespace neon::sim
