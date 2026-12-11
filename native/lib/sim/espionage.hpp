#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "garrison.hpp"
#include "modifiers.hpp"
#include "politics.hpp"

namespace neon::sim {

// Pure C++20 Espionage Simulation Engine (docs/design/espionage-data-model.md).
// Owns Spy Networks, Counter-Intel defense, persistent Wiretaps (with daily sweep
// detection & counter-op purge hooks), multi-hour Covert Operations across 3 freelancer
// contractor tiers + in-world player contract handoff, and independent Success / Discovery
// rolls. Zero OS, SQLite, RED4ext, or game-engine dependencies.

enum class SpyVisibilityTier : uint8_t {
  None = 0,        // < 25: territory & public relations only
  Operational = 1, // 25..59: treasury, manpower, active deals & convoy schedules
  Full = 2,        // 60..100: bloc satisfaction, war/claim plans, politician venues, market leaks
};

enum class ContractorTier : uint8_t {
  Street = 0, // Cheap, lower success, higher discovery risk
  Pro = 1,    // Balanced
  Legend = 2, // Expensive, high success, low discovery risk
};

enum class CovertOpKind : uint8_t {
  Wiretap = 0,
  SabotageNode = 1,
  StealResearch = 2,
  FomentUnrest = 3,
  LeakScandal = 4,
  AssassinatePolitician = 5,
  AssassinateLieutenant = 6,
  AssassinateLeader = 7,
  ReconSweep = 8,
  EliminateInformant = 9,
};

enum class CovertOpStatus : uint8_t {
  Active = 0,
  Succeeded = 1,
  Failed = 2,
  Cancelled = 3,
};

enum class EspionageEventType : uint8_t {
  OpLaunched = 1,
  OpResolved = 2,
  OpDiscovered = 3,
  WiretapPlanted = 4,
  WiretapDetected = 5,
  WiretapPurged = 6,
  NodeSabotaged = 7,
  ResearchStolen = 8,
  UnrestFomented = 9,
  ScandalLeaked = 10,
  PoliticianHitExecuted = 11,
  LieutenantHitExecuted = 12,
  LeaderHitExecuted = 13,
  WeeklyEspionageSummary = 14,
  ReconCompleted = 15,
  InformantEliminated = 16,
};

struct EspionageEvent {
  EspionageEventType type = EspionageEventType::OpLaunched;
  int32_t game_seconds = 0;
  int32_t primary_id = 0;   // op_id, wiretap_id, node_id, sponsor_id, or target_party
  int32_t secondary_id = 0; // sponsor_id or target_faction_id
  int32_t tertiary_id = 0;  // target_id, node_id, tech_category, bloc_id, or flags
  int64_t amount = 0;       // basis points, hours, or bitmask
};

struct ContractorTierSpec {
  double cost_mul = 1.0;
  double success_bonus = 0.0;
  double discovery_bonus = 0.0;
};

struct CovertOpSpec {
  double intel_cost = 20.0;
  int64_t eddies_cost = 4000;
  int32_t duration_hours = 24;
  double base_success = 0.55;
  double base_discovery = 0.30;
};

struct EspionageTunables {
  double operational_visibility_threshold = 25.0;
  double full_visibility_threshold = 60.0;
  double leader_assassination_min_network = 75.0;
  double daily_idle_decay = 1.0;
  double wiretap_daily_network_gain = 3.5;
  double wiretap_base_daily_detect_chance = 0.04;
  double discovery_network_burn = 25.0;
  int32_t discovery_alert_hours = 72;
  double alert_counter_intel_bonus = 20.0;

  double counter_intel_base = 20.0;
  double counter_intel_per_espionage_node = 10.0;
  double counter_intel_per_netrunner = 1.5;

  int32_t concurrent_base_slots = 1;
  int32_t concurrent_per_espionage_node = 1;
  int32_t concurrent_max_slots = 5;

  // Indexed by ContractorTier: Street, Pro, Legend.
  std::array<ContractorTierSpec, 3> contractor_tiers = {{
      {1.0, -0.10, 0.15},
      {2.0, 0.05, 0.00},
      {4.0, 0.22, -0.15},
  }};

  // Indexed by CovertOpKind (0..9).
  std::array<CovertOpSpec, 10> op_specs = {{
      {15.0, 2500, 12, 0.65, 0.25},  // Wiretap
      {25.0, 5000, 24, 0.58, 0.32},  // SabotageNode
      {35.0, 8000, 36, 0.50, 0.35},  // StealResearch
      {20.0, 4000, 24, 0.62, 0.28},  // FomentUnrest
      {30.0, 6000, 18, 0.60, 0.30},  // LeakScandal
      {55.0, 18000, 48, 0.35, 0.45}, // AssassinatePolitician
      {40.0, 10000, 36, 0.48, 0.38}, // AssassinateLieutenant
      {80.0, 35000, 72, 0.25, 0.55}, // AssassinateLeader
      {12.0, 2000, 12, 0.72, 0.20},  // ReconSweep
      {22.0, 4500, 18, 0.62, 0.28},  // EliminateInformant
  }};

  int32_t sabotage_disruption_hours = 48;
  double sabotage_strength_damage = -0.25;
  double steal_research_points = 45.0;
  double foment_node_loyalty_hit = -22.0;
  double foment_bloc_satisfaction_hit = -14.0;
  int32_t leak_scandal_market_shock_bp = -800; // -8.00%
  double leak_scandal_city_hall_penalty = 18.0;
  double recon_network_gain = 18.0;
  double informant_network_gain = 15.0;
  double informant_strength_damage = -0.15;
  double informant_loyalty_hit = -10.0;
  int32_t informant_compromised_hours = 72;
};

struct SpyNetworkState {
  int32_t owner_faction_id = 0;
  int32_t target_faction_id = 0;
  double penetration = 0.0; // [0..100]
  int32_t alert_hours_remaining = 0;
};

struct WiretapRecord {
  int32_t wiretap_id = 0;
  int32_t owner_faction_id = 0;
  int32_t target_faction_id = 0;
  int32_t node_id = 0;
  bool active = true;
  bool detected_by_target = false;
};

struct CovertOpRecord {
  int32_t op_id = 0;
  CovertOpKind kind = CovertOpKind::Wiretap;
  int32_t sponsor_faction_id = 0;
  int32_t target_faction_id = 0;
  int32_t target_node_id = 0;
  int32_t target_bloc_id = 0;
  TechCategory target_tech_category = TechCategory::Weapons;
  CityParty target_party = CityParty::ProCorp;
  ContractorTier contractor_tier = ContractorTier::Pro;
  bool in_world_player_contract = false; // Pauses off-screen auto-resolution for V to execute

  int32_t hours_remaining = 24;
  CovertOpStatus status = CovertOpStatus::Active;
  bool discovered = false;
};

struct EspionageState {
  uint64_t rng_seed = 0x4E41455350494FULL;
  uint64_t rng_counter = 0;
  std::vector<SpyNetworkState> networks;
  std::vector<WiretapRecord> wiretaps;
  std::vector<CovertOpRecord> ops;
  int32_t next_wiretap_id = 1;
  int32_t next_op_id = 1;
};

// Read-only cross-pillar context from Economy, Territory, Politics.
struct EspionageExternalContext {
  std::unordered_map<int32_t, double> faction_intel;
  std::unordered_map<int32_t, int64_t> faction_eddies;
  std::unordered_map<int32_t, int32_t> faction_espionage_nodes;
  std::unordered_map<int32_t, int32_t> faction_total_netrunners;
  std::unordered_map<int32_t, FactionTechTiers> faction_tech_tiers;
  std::unordered_map<int32_t, std::vector<ModifierEntry>> extra_modifiers;
  std::unordered_map<int32_t, int32_t> node_controller;
  std::unordered_map<int32_t, bool> node_wiretap_eligible; // is_meeting_spot || type == Espionage
  // sponsor_faction_id -> discovery chance multiplier from active City Policies (default 1.0).
  std::unordered_map<int32_t, double> city_discovery_chance_mul;
};

struct CovertOpRequest {
  CovertOpKind kind = CovertOpKind::Wiretap;
  int32_t sponsor_faction_id = 0;
  int32_t target_faction_id = 0;
  int32_t target_node_id = 0;
  int32_t target_bloc_id = 0;
  TechCategory target_tech_category = TechCategory::Weapons;
  CityParty target_party = CityParty::ProCorp;
  ContractorTier contractor_tier = ContractorTier::Pro;
  bool in_world_player_contract = false;
};

struct LaunchOpResult {
  bool ok = false;
  int32_t op_id = 0;
  double intel_cost = 0.0;
  int64_t eddies_cost = 0;
  std::string error;
  std::vector<EspionageEvent> events;
};

struct OpOddsPreview {
  double success_chance = 0.0;
  double discovery_chance = 0.0;
  double intel_cost = 0.0;
  int64_t eddies_cost = 0;
};

[[nodiscard]] const char* CovertOpKindName(CovertOpKind kind);
[[nodiscard]] const char* ContractorTierName(ContractorTier tier);
[[nodiscard]] EspionageTunables DefaultEspionageTunables();

class EspionageEngine {
 public:
  explicit EspionageEngine(EspionageTunables tunables = DefaultEspionageTunables());

  [[nodiscard]] const EspionageTunables& Tunables() const { return tunables_; }

  [[nodiscard]] EspionageState CreateInitialState(uint64_t rng_seed) const;

  // --- Pure derived queries ---
  [[nodiscard]] double GetNetworkPenetration(
      const EspionageState& state,
      int32_t owner_faction_id,
      int32_t target_faction_id) const;

  [[nodiscard]] SpyVisibilityTier GetVisibilityTier(
      const EspionageState& state,
      int32_t owner_faction_id,
      int32_t target_faction_id) const;

  [[nodiscard]] double ComputeCounterIntelRating(
      const EspionageState& state,
      int32_t target_faction_id,
      int32_t attacker_faction_id,
      const EspionageExternalContext& ctx) const;

  [[nodiscard]] double ComputeOffenseRating(
      int32_t sponsor_faction_id,
      const EspionageExternalContext& ctx) const;

  [[nodiscard]] int32_t ComputeMaxConcurrentOps(
      int32_t faction_id,
      const EspionageExternalContext& ctx) const;

  [[nodiscard]] int32_t CountActiveOps(
      const EspionageState& state,
      int32_t faction_id) const;

  [[nodiscard]] OpOddsPreview PreviewOpOdds(
      const EspionageState& state,
      const CovertOpRequest& req,
      const EspionageExternalContext& ctx) const;

  [[nodiscard]] static const CovertOpRecord* FindOpConst(
      const EspionageState& state, int32_t op_id);
  [[nodiscard]] static const WiretapRecord* FindWiretapConst(
      const EspionageState& state, int32_t wiretap_id);

  // --- Commands ---
  void AdjustNetworkPenetration(
      EspionageState& state,
      int32_t owner_faction_id,
      int32_t target_faction_id,
      double delta) const;

  LaunchOpResult LaunchCovertOp(
      EspionageState& state,
      const CovertOpRequest& req,
      const EspionageExternalContext& ctx,
      int32_t game_seconds) const;

  // Resolves an active in-world player contract directly with V's actual mission outcome.
  bool ResolveInWorldOp(
      EspionageState& state,
      int32_t op_id,
      bool succeeded,
      bool discovered,
      int32_t game_seconds,
      std::vector<EspionageEvent>& out_events) const;

  bool SetOpInWorldPlayerContract(
      EspionageState& state,
      int32_t op_id,
      bool in_world) const;

  // Purges a detected persistent wiretap (after counter-espionage sweep or player mission).
  bool PurgeWiretap(
      EspionageState& state,
      int32_t wiretap_id,
      int32_t game_seconds,
      std::vector<EspionageEvent>& out_events) const;

  // --- Tick integration (Hourly / Daily / Weekly) ---
  void StepHour(
      EspionageState& state,
      int32_t game_seconds,
      const EspionageExternalContext& ctx,
      std::vector<EspionageEvent>& out_events) const;

  void StepDay(
      EspionageState& state,
      int32_t game_seconds,
      const EspionageExternalContext& ctx,
      std::vector<EspionageEvent>& out_events) const;

  void StepWeek(
      EspionageState& state,
      int32_t game_seconds,
      std::vector<EspionageEvent>& out_events) const;

 private:
  [[nodiscard]] SpyNetworkState* FindOrCreateNetwork(
      EspionageState& state, int32_t owner_faction_id, int32_t target_faction_id) const;
  [[nodiscard]] double NextUnitRandom(EspionageState& state) const;
  void ApplyOpOutcome(
      EspionageState& state,
      CovertOpRecord& op,
      bool succeeded,
      bool discovered,
      int32_t game_seconds,
      std::vector<EspionageEvent>& out_events) const;

  EspionageTunables tunables_;
};

} // namespace neon::sim
