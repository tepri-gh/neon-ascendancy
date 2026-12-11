#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "garrison.hpp"
#include "modifiers.hpp"

namespace neon::sim {

// Pure C++20 Military & Manpower (Muscle) Simulation Engine.
// Owns per-bloc reserve manpower regeneration (from military nodes + culture),
// drafting from non-refusing blocs, MaxTac elite_response bonus, Robotics T3-T5
// manpower/casualty substitution (T5 androids reduce human payroll & morale hit),
// multi-hour off-screen AI-vs-AI node assaults with QRF / HQ internal reserve waves,
// in-world battle handoff, and hustle-encounter attrition. Zero OS/SQLite/engine deps.

inline constexpr int32_t kMilitaryMaxAssaultTroops = 32; // L22: 32 vs 32 engagement budget

enum class BattleStatus : uint8_t {
  Active = 0,
  AttackerWon = 1,
  DefenderWon = 2,
  Aborted = 3,
};

enum class MilitaryEventType : uint8_t {
  BlocDrafted = 1,
  AssaultLaunched = 2,
  QrfDispatched = 3,
  CasualtiesSustained = 4, // Feeds Economy (materiel consumption + hourly payroll) & Politics (bloc morale)
  BattleResolved = 5,
  GarrisonReplenished = 6,
};

struct MilitaryEvent {
  MilitaryEventType type = MilitaryEventType::AssaultLaunched;
  int32_t game_seconds = 0;
  int32_t primary_id = 0;   // faction_id or battle_id
  int32_t secondary_id = 0; // bloc_id or target_node_id
  int32_t tertiary_id = 0;  // winner/loser, robotics_losses, or defending_other_bloc flag
  int64_t amount = 0;       // human_losses, drafted count, or wave size
  bool player_present = false; // Captured before clearing a live battle override.
};

enum class GarrisonCasualtyRank : uint8_t {
  Regular = 0,
  Lieutenant = 1,
  Boss = 2,
};

enum class CasualtyKillerSide : uint8_t {
  Player = 0,
  Attacker = 1,
  Defender = 2,
  Environment = 3,
  Unknown = 4,
};

struct GarrisonCasualtyReport {
  int32_t node_id = 0;
  int32_t faction_id = 0;
  int32_t slot_index = -1;
  GarrisonCasualtyRank rank = GarrisonCasualtyRank::Regular;
  bool is_robot = false;
  CasualtyKillerSide killer_side = CasualtyKillerSide::Unknown;
  int32_t game_seconds = 0;
};

struct MilitaryTunables {
  double base_daily_regen_per_bloc = 1.0;
  std::array<double, 4> military_node_daily_regen = {1.5, 3.0, 4.5, 6.5}; // Small..VeryLarge
  double culture_recruitment_factor = 0.15;
  int32_t reserve_cap_per_node_influence = 12;
  int32_t min_bloc_reserve_cap = 16;
  double draft_satisfaction_cost_per_unit = 0.6;
  double chokepoint_regen_mul = 0.5;

  // Fraction of standing manpower / battle casualties absorbed by Robotics materiel by robotics_tier (1..5).
  std::array<double, 5> robotics_substitution_share = {0.0, 0.0, 0.10, 0.20, 0.35};

  int32_t max_assault_squad_size = kMilitaryMaxAssaultTroops;
  double hourly_casualty_rate = 0.22;
  double defender_cover_bonus = 1.15;
  double untitled_defender_mul = 0.80;
  double maxtac_elite_response_bonus = 1.25;
  int32_t qrf_adjacent_wave_size = 6;
  int32_t qrf_hq_internal_wave_size = 8;
  int32_t qrf_hq_max_waves = 2;
  int32_t qrf_adjacent_trigger_hour = 1;
  int32_t qrf_hq_second_wave_hour = 3;
  double operational_intel_combat_bonus = 0.08;
  double full_intel_combat_bonus = 0.15;
  int32_t full_intel_qrf_delay_hours = 1;
  double compromised_defender_cover_penalty = -0.10;
};

struct BlocManpowerRuntime {
  int32_t bloc_id = 0;
  int32_t faction_id = 0;
  int32_t reserve_manpower = 0;
  double regen_accumulator = 0.0;
  bool is_maxtac_elite = false;
};

struct OffscreenBattle {
  int32_t battle_id = 0;
  int32_t target_node_id = 0;
  int32_t attacker_faction_id = 0;
  int32_t defender_faction_id = 0;
  int32_t attacker_bloc_id = 0;
  int32_t defender_bloc_id = 0;

  int32_t attacker_troops = 0;
  int32_t defender_troops = 0;
  int32_t attacker_initial_troops = 0;
  int32_t defender_initial_troops = 0;
  int32_t attacker_human_losses = 0;
  int32_t defender_human_losses = 0;
  int32_t attacker_robotics_losses = 0;
  int32_t defender_robotics_losses = 0;

  NodeSize target_size = NodeSize::Medium;
  bool is_hq_or_very_large = false;
  bool defender_has_title = true;
  bool in_world_override = false; // True while V is physically fighting at the node

  int32_t hours_elapsed = 0;
  int32_t qrf_waves_called = 0;
  BattleStatus status = BattleStatus::Active;
  bool player_ordered = false; // V commissioned this assault from the Strategic Map.
  double attacker_intel_bonus = 0.0;      // +0.08 Operational (>=25), +0.15 Full (>=60)
  double defender_cover_penalty = 0.0;    // -0.10 when intel_compromised_hours > 0
  bool defender_qrf_suppressed = false;   // true when disruption_hours > 0
};

struct MilitaryState {
  std::vector<BlocManpowerRuntime> blocs;
  std::vector<OffscreenBattle> battles;
  int32_t next_battle_id = 1;
};

// Read-only cross-pillar context from Territory, Politics, and Economy.
struct MilitaryNodeSnapshot {
  int32_t node_id = 0;
  int32_t controller_faction_id = 0;
  int32_t title_faction_id = 0;
  int32_t bloc_id = 0;
  NodeSize size = NodeSize::Small;
  NodeType type = NodeType::Economy;
  bool is_hq = false;
  double strength = 1.0; // [0..1]
  int32_t influence = 1;
  int32_t adjacent_friendly_nodes = 0;
  double human_strength_adjustment = 0.0;
  int32_t disruption_hours = 0;
  int32_t intel_compromised_hours = 0;
};

struct MilitaryExternalContext {
  std::vector<MilitaryNodeSnapshot> nodes;
  std::unordered_set<int32_t> refusing_bloc_ids;   // Blocs at Refusing/Revolt withhold manpower & traits
  std::unordered_set<int32_t> chokepoint_factions; // Economy Supply Chokepoint
  std::unordered_map<int32_t, FactionTechTiers> faction_fielded_tech;
  std::unordered_map<int32_t, std::vector<ModifierEntry>> extra_modifiers;
  // Directed pair key ((owner << 32) | target) -> spy network penetration [0..100].
  std::unordered_map<uint64_t, double> spy_penetration;

  [[nodiscard]] static uint64_t DirectedPairKey(int32_t owner_fid, int32_t target_fid) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(owner_fid)) << 32U) |
           static_cast<uint64_t>(static_cast<uint32_t>(target_fid));
  }
  void SetSpyPenetration(int32_t owner_fid, int32_t target_fid, double pen) {
    spy_penetration[DirectedPairKey(owner_fid, target_fid)] = pen;
  }
  [[nodiscard]] double GetSpyPenetration(int32_t owner_fid, int32_t target_fid) const {
    const auto it = spy_penetration.find(DirectedPairKey(owner_fid, target_fid));
    return (it != spy_penetration.end()) ? it->second : 0.0;
  }
};

struct DraftResult {
  bool ok = false;
  int32_t drafted = 0;
  double satisfaction_cost = 0.0;
  std::string error;
};

struct LaunchAssaultResult {
  bool ok = false;
  int32_t battle_id = 0;
  int32_t committed_troops = 0;
  std::string error;
  std::vector<MilitaryEvent> events;
};

[[nodiscard]] int32_t FixedGarrisonHeadcountForSize(NodeSize size);
[[nodiscard]] MilitaryTunables DefaultMilitaryTunables();

class MilitaryEngine {
 public:
  explicit MilitaryEngine(MilitaryTunables tunables = DefaultMilitaryTunables());

  [[nodiscard]] const MilitaryTunables& Tunables() const { return tunables_; }

  [[nodiscard]] MilitaryState CreateInitialState(
      std::vector<BlocManpowerRuntime> initial_blocs) const;

  // --- Pure derived queries ---
  [[nodiscard]] static const BlocManpowerRuntime* FindBlocConst(
      const MilitaryState& state, int32_t bloc_id);
  [[nodiscard]] static BlocManpowerRuntime* FindBloc(MilitaryState& state, int32_t bloc_id);
  [[nodiscard]] static const OffscreenBattle* FindBattleConst(
      const MilitaryState& state, int32_t battle_id);
  [[nodiscard]] static OffscreenBattle* FindBattle(MilitaryState& state, int32_t battle_id);
  [[nodiscard]] static const OffscreenBattle* FindActiveBattleAtNodeConst(
      const MilitaryState& state, int32_t node_id);

  [[nodiscard]] double RoboticsSubstitutionShare(int32_t robotics_tier) const;

  [[nodiscard]] bool HasActiveMaxTacEliteResponse(
      const MilitaryState& state,
      int32_t faction_id,
      const MilitaryExternalContext& ctx) const;

  [[nodiscard]] int32_t ComputeBlocReserveCap(
      const MilitaryState& state,
      int32_t bloc_id,
      const MilitaryExternalContext& ctx) const;

  // Standing human garrison headcount (discounted by robotics substitution) + non-refusing reserves.
  // Feeds EconomyEngine's hourly manpower upkeep accrual cleanly without double-counting.
  [[nodiscard]] int32_t ComputeFactionActiveHumanManpower(
      const MilitaryState& state,
      int32_t faction_id,
      const MilitaryExternalContext& ctx) const;

  [[nodiscard]] int32_t ComputeFactionAvailableReserve(
      const MilitaryState& state,
      int32_t faction_id,
      const MilitaryExternalContext& ctx) const;

  // --- Commands ---
  DraftResult DraftFromBloc(
      MilitaryState& state,
      int32_t bloc_id,
      int32_t requested_count,
      const MilitaryExternalContext& ctx,
      int32_t game_seconds,
      std::vector<MilitaryEvent>& out_events) const;

  LaunchAssaultResult LaunchAssault(
      MilitaryState& state,
      int32_t attacker_faction_id,
      int32_t attacker_bloc_id,
      int32_t target_node_id,
      int32_t requested_troops,
      const MilitaryExternalContext& ctx,
      int32_t game_seconds) const;

  bool SetBattleInWorldOverride(
      MilitaryState& state,
      int32_t battle_id,
      bool in_world) const;

  // For active battles, apply one observed loss to the corresponding troop count.
  // Otherwise, emit replacement and morale effects for the standing garrison.
  bool RecordGarrisonCasualty(
      MilitaryState& state,
      const GarrisonCasualtyReport& report,
      int32_t garrison_bloc_id,
      std::vector<MilitaryEvent>& out_events) const;

  bool AbortBattle(
      MilitaryState& state,
      int32_t battle_id,
      int32_t game_seconds,
      std::vector<MilitaryEvent>& out_events) const;

  // Syncs real in-world kills into an active battle (emits CasualtiesSustained & resolves if 0 left).
  bool RecordInWorldBattleCasualties(
      MilitaryState& state,
      int32_t battle_id,
      int32_t attacker_losses,
      int32_t defender_losses,
      const MilitaryExternalContext& ctx,
      int32_t game_seconds,
      std::vector<MilitaryEvent>& out_events) const;

  // Hustle encounter attrition: kills at open-world encounter spots drain gang reserve muscle.
  int32_t RecordHustleEncounterAttrition(
      MilitaryState& state,
      int32_t faction_id,
      int32_t bloc_id,
      int32_t kills,
      const MilitaryExternalContext& ctx,
      int32_t game_seconds,
      std::vector<MilitaryEvent>& out_events) const;

  // --- Tick integration (Hourly / Daily) ---
  void StepHour(
      MilitaryState& state,
      int32_t game_seconds,
      const MilitaryExternalContext& ctx,
      std::vector<MilitaryEvent>& out_events) const;

  void StepDay(
      MilitaryState& state,
      int32_t game_seconds,
      const MilitaryExternalContext& ctx,
      std::vector<MilitaryEvent>& out_events) const;

 private:
  [[nodiscard]] const MilitaryNodeSnapshot* FindNodeSnapshot(
      const MilitaryExternalContext& ctx, int32_t node_id) const;

  [[nodiscard]] double ComputeUnitCombatRating(
      int32_t faction_id,
      NodeSize size,
      bool is_defender,
      bool defender_has_title,
      const MilitaryState& state,
      const MilitaryExternalContext& ctx,
      double attacker_intel_bonus = 0.0,
      double defender_cover_penalty = 0.0) const;

  void SplitAndEmitCasualties(
      int32_t faction_id,
      int32_t bloc_id,
      int32_t total_losses,
      bool defending_other_bloc_node,
      const MilitaryExternalContext& ctx,
      int32_t game_seconds,
      int32_t& out_human,
      int32_t& out_robotics,
      std::vector<MilitaryEvent>& out_events) const;

  int32_t DrawFactionQrfTroops(
      MilitaryState& state,
      int32_t faction_id,
      int32_t preferred_bloc_id,
      int32_t requested,
      const MilitaryExternalContext& ctx) const;

  MilitaryTunables tunables_;
};

} // namespace neon::sim
