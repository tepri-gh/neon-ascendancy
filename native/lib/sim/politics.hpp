#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "clock.hpp"
#include "economy.hpp"
#include "garrison.hpp"
#include "modifiers.hpp"

namespace neon::sim {

// Pure C++20 Politics Simulation Engine (docs/design/politics-data-model.md).
// Owns internal blocs (vassals), demand/severity, satisfaction & escalation ladder,
// Loyalists vs. Dissenters civil wars (with 3-layer anti-steamroll protection),
// relations/rivalry/pacts/wars/peace settlement (pure bloc war-support model),
// City Hall 3-way party politics, party favor, claim/coring approval rolls (06:00 AM
// re-filing reset), 3-month regular elections & 7-day special elections on Mayor death,
// and policy slots via the shared ModifierRegistry. Zero OS, SQLite, or engine deps.

inline constexpr int32_t kPoliticsScavFactionId = 7;

enum class FactionKind : uint8_t {
  Territorial = 0,
  Political = 1,
  External = 2,
};

enum class GovernmentModel : uint8_t {
  Autocracy = 0,
  Council = 1,
  Packs = 2,
  Collective = 3,
  Cells = 4, // Scavs only
};

enum class LeadershipState : uint8_t {
  Stable = 0,
  Tension = 1,
  InternalWar = 2,
};

enum class BlocEscalation : uint8_t {
  Content = 0,
  Demanding = 1,
  Refusing = 2,
  Revolt = 3,
};

enum class CivilWarSide : uint8_t {
  None = 0,
  Loyalists = 1,
  Dissenters = 2,
};

enum class CityParty : uint8_t {
  ProCorp = 0,    // Incumbent Rhyne/Holt line (NCPD counts as Corp) / anti-gang
  Federalist = 1, // Jefferson Peralez line: anti-corp federalist / anti-gang
  ProGang = 2,    // Third Candidate: pro-gang / anti-corp
};

enum class ClaimStatus : uint8_t {
  None = 0,
  Coring = 1,
  Completed = 2,
};

enum class PactOrigin : uint8_t {
  Initial = 0,
  Peace = 1,
  Deal = 2,
};

enum class PoliticsEventType : uint8_t {
  BlocEscalationChanged = 1,
  LeadershipStateChanged = 2,
  CivilWarStarted = 3,
  CivilWarResolved = 4,
  FactionRenamed = 5,
  GovernmentChanged = 6,
  PolicyAdopted = 7,
  RelationChanged = 8,
  NonAggressionPactStarted = 9,
  NonAggressionPactExpired = 10,
  NonAggressionPactBroken = 11,
  WarDeclared = 12,
  WarPeaceSettled = 13,
  ClaimFilingApproved = 14,
  ClaimFilingRejected = 15,
  ClaimCompleted = 16,
  PoliticianAssassinated = 17,
  MayoralElectionHeld = 18,
  CityHallOpened = 19,
  PlayerSubLeaderNodeGranted = 20,
};

struct PoliticsEvent {
  PoliticsEventType type = PoliticsEventType::LeadershipStateChanged;
  int32_t game_seconds = 0;
  int32_t primary_id = 0;   // faction_id, war_id, node_id, or party
  int32_t secondary_id = 0; // bloc_id, partner faction_id, old state, or sponsor_id
  int32_t tertiary_id = 0;  // new state, side, discovered flag, or is_special
  int64_t amount = 0;       // war support bp, goals transferred, retry_seconds, or margin bp
};

struct PoliticsTunables {
  double initial_satisfaction = 75.0;
  double demanding_threshold = 55.0;
  double refusing_threshold = 35.0;
  double revolt_threshold = 15.0;
  double rebel_alignment_satisfaction_cutoff = 40.0;
  double loyalist_rally_bonus = 15.0;
  double two_front_war_drag = -15.0;
  double dissenter_start_satisfaction = 75.0;
  double node_lost_satisfaction_hit = -14.0;
  double lieutenant_death_satisfaction_hit = -8.0;
  double manpower_loss_own_node_weight = 0.4;
  double manpower_loss_other_bloc_weight = 0.85;
  double node_grant_satisfaction_bonus = 15.0;
  double policy_pref_daily_drift = 0.6;
  double unmet_demand_daily_drain = 1.2;
  double deficit_satisfaction_drain_base = 12.0;
  double deficit_curve_exponent = 1.5;

  int32_t external_mobilization_delay_hours = 72;
  double homeland_resolve_defense_bonus = 0.15;
  double vulture_coalition_drift_mul = 2.0;
  double internal_war_economy_mul = 0.80;
  double internal_war_military_mul = 0.80;
  double reconciliation_pressure_on_external_attack = 12.0;

  double default_war_support_peace_threshold = 30.0;
  int32_t peace_pact_duration_days = 14;
  double pact_break_influence_cost = 60.0;
  double pact_break_dovish_satisfaction_hit = -15.0;
  int32_t anti_snowball_weekly_node_gain_trigger = 2;
  double rivalry_casus_belli_cost_mul = 0.65;
  double rivalry_coalition_drift_mul = 1.5;

  std::array<double, 4> filing_influence_cost = {25.0, 50.0, 80.0, 120.0}; // Small..VeryLarge
  std::array<int32_t, 4> coring_days = {7, 10, 14, 21};                    // Small..VeryLarge
  double corp_coring_duration_mul = 1.4;
  double high_favor_threshold = 67.0;
  double mid_favor_threshold = 34.0;
  double mid_favor_pass_chance = 0.60;
  double low_favor_pass_chance = 0.40;

  int32_t regular_election_interval_days = 90; // ~3 months
  int32_t campaign_season_days = 14;
  int32_t special_election_days = 7;
  double weekly_favor_baseline_drift = 1.5;
  double discovered_assassination_favor_hit = -35.0;
  double discovered_assassination_influence_mul = 0.70;
  int32_t discovered_assassination_penalty_days = 14;
  double lobby_favor_per_5000_eddies = 6.0;
  double lobby_favor_per_25_influence = 8.0;
  double election_victory_backer_favor_bonus = 15.0;
  double election_swing_range = 12.0;
};

struct PolicyOptionDef {
  std::string option_code;
  std::string slot_code;
  std::string display_name;
  double adoption_cost = 30.0;
  int32_t cooldown_days = 14;
  std::vector<FactionArchetype> allowed_archetypes; // Empty = allowed for all non-Special
  std::vector<ModifierEntry> modifiers;
};

struct PoliticsDefs {
  PoliticsTunables tunables;
  std::vector<PolicyOptionDef> policy_options;
};

struct BlocRuntime {
  int32_t bloc_id = 0;
  int32_t faction_id = 0;
  std::string display_name;
  int32_t leader_person_id = 0;
  double demand = 25.0;  // Expected % of faction influence [0..100]
  double severity = 1.0; // Escalation/effect multiplier (MaxTac = low demand, very high severity)
  double base_daily_influence = 1.0;
  double satisfaction = 75.0; // [0..100]
  BlocEscalation escalation = BlocEscalation::Content;
  CivilWarSide civil_war_side = CivilWarSide::None;
  std::vector<std::string> traits; // e.g. "elite_response" for MaxTac
  std::unordered_map<std::string, int32_t> policy_preferences; // option_code -> [-2..+2]

  [[nodiscard]] bool IsWithholdingSupport() const {
    return escalation == BlocEscalation::Refusing || escalation == BlocEscalation::Revolt;
  }
};

struct FactionPolitics {
  int32_t faction_id = 0;
  FactionKind kind = FactionKind::Territorial;
  FactionArchetype archetype = FactionArchetype::Special;
  std::string original_display_name;
  std::string display_name;
  GovernmentModel government = GovernmentModel::Autocracy;
  LeadershipState leadership_state = LeadershipState::Stable;
  int32_t leader_person_id = 0;
  int32_t leading_bloc_id = 0;
  double political_influence = 0.0;

  // Civil war state ("<Faction> Loyalists" vs "<Faction> Dissenters").
  bool civil_war_active = false;
  std::string dissenter_display_name;
  int32_t civil_war_start_seconds = 0;
  int32_t civil_war_hours_elapsed = 0;
  bool homeland_resolve_active = false; // Triggered if attacked externally during internal_war

  int32_t assassination_penalty_days_remaining = 0;
  double coalition_heat = 0.0;

  std::unordered_map<std::string, std::string> active_policies; // slot_code -> option_code
  std::unordered_map<std::string, int32_t> policy_adopted_day;
  std::array<double, 3> party_favor = {30.0, 30.0, 30.0};
  bool player_founded = false; // ProCorp, Federalist, ProGang
};

struct PairRelationState {
  int32_t faction_a = 0; // Always < faction_b
  int32_t faction_b = 0;
  RelationLevel level = RelationLevel::Neutral;
  bool rivalry = false;
  double drift_pressure = 0.0; // Negative drifts toward Hostile
};

struct PactRecord {
  int32_t faction_a = 0;
  int32_t faction_b = 0;
  PactOrigin origin = PactOrigin::Peace;
  int32_t start_day = 0;
  int32_t end_day = 0;
  bool active = true;
};

struct WarGoal {
  int32_t node_id = 0;
  int32_t claimant_faction_id = 0;
};

struct WarRecord {
  int32_t war_id = 0;
  int32_t attacker_faction_id = 0;
  int32_t defender_faction_id = 0;
  int32_t start_day = 0;
  int32_t end_day = 0;
  bool active = true;
  bool is_opportunistic_vulture = false;
  std::vector<WarGoal> war_goals;
  std::vector<int32_t> attacker_allies;
  std::vector<int32_t> defender_allies;
};

struct ClaimRecord {
  int32_t faction_id = 0;
  int32_t node_id = 0;
  ClaimStatus status = ClaimStatus::None;
  double progress_days = 0.0;
  double required_days = 10.0;
  int32_t next_retry_after_seconds = 0; // Set to next 06:00 AM on City Hall rejection
};

struct CityStatePolitics {
  bool mayor_vacant = false;
  CityParty seated_party = CityParty::ProCorp;
  std::array<std::string, 3> party_candidates = {
      "Lucius Rhyne",
      "Jefferson Peralez",
      "Street Coalition Candidate",
  };
  std::array<double, 3> civic_baseline = {45.0, 35.0, 30.0};
  std::array<double, 3> campaign_backing = {0.0, 0.0, 0.0};
  std::array<double, 3> scandal_penalty = {0.0, 0.0, 0.0};
  std::unordered_map<int32_t, CityParty> election_endorsers;
  int32_t days_until_next_election = 90;
  bool is_special_election = false;
  int32_t elections_held = 0;
};

struct PoliticsState {
  uint64_t rng_seed = 0x4E41504F4C4954ULL;
  uint64_t rng_counter = 0;
  int32_t current_day_index = 0;
  std::vector<FactionPolitics> factions;
  std::vector<BlocRuntime> blocs;
  std::vector<PairRelationState> relations;
  std::vector<PactRecord> pacts;
  std::vector<WarRecord> wars;
  int32_t next_war_id = 1;
  std::vector<ClaimRecord> claims;
  CityStatePolitics city_hall;
};

// Read-only territory snapshot supplied by caller (TerritoryEngine).
struct PoliticsExternalContext {
  std::unordered_map<int32_t, int32_t> node_controller;
  std::unordered_map<int32_t, int32_t> node_title;
  std::unordered_map<int32_t, int32_t> node_bloc;
  std::unordered_map<int32_t, int32_t> node_influence;
  std::unordered_map<int32_t, NodeSize> node_size;
  // faction_id -> neighboring faction IDs (for anti-snowball coalition drift).
  std::unordered_map<int32_t, std::vector<int32_t>> faction_neighbors;
};

struct ClaimFilingResult {
  bool ok = false;
  bool approved = false;
  double pass_chance = 0.0;
  int32_t next_retry_after_seconds = 0;
  std::string error;
  std::vector<PoliticsEvent> events;
};

struct PeaceSettlementPlan {
  int32_t war_id = 0;
  int32_t winner_faction_id = 0;
  int32_t loser_faction_id = 0;
  std::vector<int32_t> title_transfer_nodes;      // Held war goals -> transfer control & title
  std::vector<int32_t> kept_untitled_occupations; // Extra captured nodes allowed by winner war support
  std::vector<int32_t> reverted_nodes;            // Excess captured nodes returned to loser
  int32_t peace_pact_days = 14;
};

struct PlayerSubLeaderGrantResult {
  bool ok = false;
  int32_t donor_bloc_id = 0;
  int32_t granted_node_id = 0;
  std::string error;
};

struct PoliticsActionResult {
  bool ok = false;
  std::string error;
  int32_t id = 0;
  std::vector<PoliticsEvent> events;
};

[[nodiscard]] const char* GovernmentModelName(GovernmentModel gov);
[[nodiscard]] const char* LeadershipStateName(LeadershipState st);
[[nodiscard]] const char* BlocEscalationName(BlocEscalation esc);
[[nodiscard]] const char* CityPartyName(CityParty party);
[[nodiscard]] GovernmentModel DefaultGovernmentForArchetype(FactionArchetype archetype);
[[nodiscard]] PoliticsTunables DefaultPoliticsTunables();

class PoliticsEngine {
 public:
  explicit PoliticsEngine(PoliticsDefs defs);

  [[nodiscard]] const PoliticsDefs& Defs() const { return defs_; }

  [[nodiscard]] PoliticsState CreateInitialState(
      uint64_t rng_seed,
      std::vector<FactionPolitics> initial_factions,
      std::vector<BlocRuntime> initial_blocs,
      std::vector<PairRelationState> initial_relations,
      std::vector<PactRecord> initial_pacts = {}) const;

  // --- Tick integration (Hourly / CityHallOpen 06:00 / Daily 09:30 / Weekly 09:30) ---
  void StepHour(
      PoliticsState& state,
      int32_t game_seconds,
      std::vector<PoliticsEvent>& out_events) const;

  void StepCityHallOpen(
      PoliticsState& state,
      int32_t game_seconds,
      std::vector<PoliticsEvent>& out_events) const;

  void StepDay(
      PoliticsState& state,
      int32_t game_seconds,
      const PoliticsExternalContext& ctx,
      std::vector<PoliticsEvent>& out_events) const;

  void StepWeek(
      PoliticsState& state,
      int32_t game_seconds,
      const PoliticsExternalContext& ctx,
      const std::unordered_map<int32_t, int32_t>& weekly_node_deltas,
      std::vector<PoliticsEvent>& out_events) const;

  // --- Pure derived queries ---
  [[nodiscard]] static const FactionPolitics* FindFactionConst(
      const PoliticsState& state, int32_t faction_id);
  [[nodiscard]] static FactionPolitics* FindFaction(PoliticsState& state, int32_t faction_id);
  [[nodiscard]] static const BlocRuntime* FindBlocConst(const PoliticsState& state, int32_t bloc_id);
  [[nodiscard]] static BlocRuntime* FindBloc(PoliticsState& state, int32_t bloc_id);

  [[nodiscard]] RelationLevel GetRelation(
      const PoliticsState& state, int32_t faction_a, int32_t faction_b) const;
  [[nodiscard]] bool AreRivals(
      const PoliticsState& state, int32_t faction_a, int32_t faction_b) const;
  [[nodiscard]] bool HasActivePact(
      const PoliticsState& state, int32_t faction_a, int32_t faction_b) const;
  [[nodiscard]] bool AreAtWar(
      const PoliticsState& state, int32_t faction_a, int32_t faction_b) const;
  [[nodiscard]] bool HasAnyActiveExternalWar(
      const PoliticsState& state, int32_t faction_id) const;

  [[nodiscard]] int32_t ComputeFactionTotalInfluence(
      const PoliticsState& state,
      int32_t faction_id,
      const PoliticsExternalContext& ctx) const;

  [[nodiscard]] int32_t ComputeBlocInfluence(
      const PoliticsState& state,
      int32_t bloc_id,
      const PoliticsExternalContext& ctx) const;

  // Influence-weighted bloc satisfaction (0..100). Excludes Dissenters during civil war.
  [[nodiscard]] double ComputeWarSupport(
      const PoliticsState& state,
      int32_t faction_id,
      const PoliticsExternalContext& ctx) const;

  [[nodiscard]] double ComputeWarSupportThreshold(
      const PoliticsState& state,
      int32_t faction_id) const;

  [[nodiscard]] bool MustSueForPeace(
      const PoliticsState& state,
      int32_t faction_id,
      const PoliticsExternalContext& ctx) const;

  // Exports active policy, mayoral, civil-war, homeland-resolve, and assassination modifiers
  // for EconomyEngine / TerritoryEngine via the single shared ModifierRegistry.
  [[nodiscard]] std::vector<ModifierEntry> BuildEffectiveModifiersForFaction(
      const PoliticsState& state, int32_t faction_id) const;

  [[nodiscard]] std::array<double, 3> ComputeBaselinePartyFavor(
      int32_t faction_id, FactionArchetype archetype = FactionArchetype::Special) const;

  // --- Commands & Actions ---
  // Renames a custom or player faction/org (updates original_display_name + active name).
  bool RenameFaction(
      PoliticsState& state,
      int32_t faction_id,
      const std::string& new_display_name,
      int32_t game_seconds,
      std::vector<PoliticsEvent>& out_events) const;

  PoliticsActionResult AdoptPolicy(
      PoliticsState& state,
      int32_t faction_id,
      const std::string& option_code,
      int32_t game_seconds) const;

  // Changing government requires supporting blocs holding >= 50% of faction influence; sets Tension.
  PoliticsActionResult ChangeGovernment(
      PoliticsState& state,
      int32_t faction_id,
      GovernmentModel new_gov,
      const std::vector<int32_t>& supporting_bloc_ids,
      const PoliticsExternalContext& ctx,
      int32_t game_seconds) const;

  bool SetRelation(
      PoliticsState& state,
      int32_t faction_a,
      int32_t faction_b,
      RelationLevel new_level,
      int32_t game_seconds,
      std::vector<PoliticsEvent>& out_events) const;

  PoliticsActionResult BreakNonAggressionPact(
      PoliticsState& state,
      int32_t breaker_faction_id,
      int32_t other_faction_id,
      int32_t game_seconds) const;

  // Validates civil-war restrictions (no offensive wars in internal_war; 72h AI mobilization
  // delay against a faction in internal_war; triggers Homeland Resolve + 2x vulture coalition).
  PoliticsActionResult DeclareWar(
      PoliticsState& state,
      int32_t attacker_faction_id,
      int32_t defender_faction_id,
      std::vector<WarGoal> war_goals,
      bool is_ai_opportunist,
      const PoliticsExternalContext& ctx,
      int32_t game_seconds) const;

  // Settles war purely from held war goals + winner's War Support cap; starts 14-day peace pact.
  PeaceSettlementPlan ComputeAndSettlePeace(
      PoliticsState& state,
      int32_t war_id,
      int32_t winner_faction_id,
      const PoliticsExternalContext& ctx,
      int32_t game_seconds,
      std::vector<PoliticsEvent>& out_events) const;

  // Civil war lifecycle: "<Faction> Loyalists" vs "<Faction> Dissenters", restoring original name on win.
  bool StartCivilWar(
      PoliticsState& state,
      int32_t faction_id,
      int32_t triggering_bloc_id,
      int32_t game_seconds,
      std::vector<PoliticsEvent>& out_events) const;

  bool ResolveCivilWar(
      PoliticsState& state,
      int32_t faction_id,
      CivilWarSide winning_side,
      int32_t winning_bloc_id,
      int32_t game_seconds,
      std::vector<PoliticsEvent>& out_events) const;

  // City Hall claim filing: up-front Influence cost + immediate favor roll (High 100%, Mid 60%, Low 40%).
  // Rejected claims allow another roll starting at 06:00 AM next in-game day.
  ClaimFilingResult FileNodeClaim(
      PoliticsState& state,
      int32_t faction_id,
      int32_t node_id,
      const PoliticsExternalContext& ctx,
      int32_t game_seconds) const;

  // City-State Politics: Lobbying, Campaign Endorsements, Assassinations, and Elections.
  bool LobbyParty(
      PoliticsState& state,
      int32_t faction_id,
      CityParty party,
      int64_t eddies_spent,
      double influence_spent) const;

  bool EndorsePartyInElection(
      PoliticsState& state,
      int32_t faction_id,
      CityParty party,
      int64_t eddies_spent,
      double influence_spent) const;

  // Assassinate any of the 3 city politicians; if seated Mayor dies, nulls modifiers & triggers 7-day special election.
  PoliticsActionResult AssassinatePolitician(
      PoliticsState& state,
      CityParty target_party,
      int32_t sponsor_faction_id,
      double discovery_chance,
      int32_t game_seconds) const;

  CityParty RunMayoralElection(
      PoliticsState& state,
      const PoliticsExternalContext& ctx,
      int32_t game_seconds,
      std::vector<PoliticsEvent>& out_events) const;

  // Pure player sub-leader node grant rule (gameplay-systems.md §5).
  PlayerSubLeaderGrantResult PickPlayerSubLeaderGrantNode(
      PoliticsState& state,
      int32_t faction_id,
      const PoliticsExternalContext& ctx) const;

  // Cross-pillar reactors (from Territory / Economy / Military).
  void OnUpkeepDeficit(
      PoliticsState& state,
      int32_t faction_id,
      double severity,
      int32_t game_seconds,
      std::vector<PoliticsEvent>& out_events) const;

  void OnBlocNodeLost(
      PoliticsState& state,
      int32_t faction_id,
      int32_t bloc_id) const;

  void OnBlocLieutenantKilled(
      PoliticsState& state,
      int32_t faction_id,
      int32_t bloc_id) const;

  void OnBlocManpowerLost(
      PoliticsState& state,
      int32_t bloc_id,
      int32_t casualties,
      bool defending_other_bloc_node) const;

  void OnBlocNodeGranted(
      PoliticsState& state,
      int32_t bloc_id) const;

 private:
  [[nodiscard]] const PolicyOptionDef* FindPolicyOption(const std::string& option_code) const;
  [[nodiscard]] PairRelationState* FindOrCreateRelation(
      PoliticsState& state, int32_t faction_a, int32_t faction_b) const;
  [[nodiscard]] double NextUnitRandom(PoliticsState& state) const;
  void UpdateBlocEscalation(
      PoliticsState& state,
      BlocRuntime& bloc,
      int32_t game_seconds,
      std::vector<PoliticsEvent>& out_events) const;
  void RefreshLeadershipState(
      PoliticsState& state,
      FactionPolitics& fac,
      const PoliticsExternalContext& ctx,
      int32_t game_seconds,
      std::vector<PoliticsEvent>& out_events) const;

  PoliticsDefs defs_;
  std::unordered_map<std::string, size_t> policy_index_;
};

} // namespace neon::sim
