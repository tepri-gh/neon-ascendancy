#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "bounty_plan.hpp"
#include "clock.hpp"
#include "economy.hpp"
#include "espionage.hpp"
#include "garrison.hpp"
#include "military.hpp"
#include "modifiers.hpp"
#include "politics.hpp"

namespace neon::sim {

// Pure C++20 Faction AI & Dynamic Mission Generator Engine
// (docs/design/faction-ai-and-missions.md).
// Two-cadence AI: Weekly Strategic Posture + Daily Intel-First Campaign Pipeline using the exact
// same rules/budgets/pacts/anti-steamroll limits as the player (zero cheating, zero omniscience).
// Dynamic Mission Generator derives every contract on V's board from real world state, active
// campaigns/ops, and independent fixer networks (all 7 district fixers + Dexter DeShawn),
// with a 16-offer board cap (11 faction + 4-5 fixer), 3 active accepted cap, and 48-hour hold.
// Zero OS, SQLite, RED4ext, or game-engine dependencies.

inline constexpr int32_t kAiScavFactionId = 7;

enum class StrategicPosture : uint8_t {
  Consolidate = 0,
  Expand = 1,
  Defend = 2,
  TechPush = 3,
  Opportunist = 4,
  SwarmRaid = 5, // Scavs only
};

enum class CampaignPhase : uint8_t {
  SelectingTarget = 0,
  Recon = 1,
  CovertPrep = 2,
  ReadyToStrike = 3,
  Assaulting = 4,
  Consolidating = 5,
  Done = 6,
  Aborted = 7,
};

enum class FixerId : int32_t {
  None = 0,
  ReginaJones = 1,   // Watson (district 1)
  WakakoOkada = 2,   // Westbrook (district 2)
  PadreIbarra = 3,   // Heywood (district 3)
  ElCapitan = 4,     // Santo Domingo (district 4)
  MrHands = 5,       // Pacifica + Dogtown (districts 5 & 8)
  DinoDinovic = 6,   // City Center (district 6)
  DakotaSmith = 7,   // Badlands (district 7)
  DexterDeShawn = 8, // Afterlife (citywide high-stakes Medium/Large)
};

enum class AiActionKind : uint8_t {
  SetLoyaltySpending = 1,
  SetResearchFocus = 2,
  FileClaim = 3,
  LobbyCityHall = 4,
  LaunchEspionageOp = 5,
  LaunchAssault = 6,
  SettlePeace = 7,
  FundSpecialTech = 8,
};

struct AiActionIntent {
  AiActionKind kind = AiActionKind::SetLoyaltySpending;
  int32_t faction_id = 0;
  int32_t target_faction_id = 0;
  int32_t node_id = 0;
  int32_t bloc_id = 0;
  int32_t war_id = 0;
  int32_t amount = 0; // eddies or requested_troops
  TechCategory tech_category = TechCategory::Weapons;
  CityParty party = CityParty::ProCorp;
  CovertOpKind covert_op_kind = CovertOpKind::Wiretap;
  ContractorTier contractor_tier = ContractorTier::Street;
  int32_t campaign_id = 0;
};

enum class ContractChannel : uint8_t {
  FreelanceBoard = 0, // Fixer / Net contract -> pays V's pocket wallet + standing
  FactionOrder = 1,   // Employer faction assignment -> boosts weekly performance + stipend
};

enum class ContractKind : uint8_t {
  AssaultSupport = 0,
  NodeDefense = 1,
  CovertWiretap = 2,
  CovertSabotage = 3,
  CovertDataHeist = 4,
  CovertScandalLeak = 5,
  CovertAssassination = 6,
  LoyaltyStabilize = 7,
  SupplyRun = 8,
  // P-06: NCPD Criminal Bounty on non-node hustle sites (pinned ID = 9).
  NcpdBounty = 9,
  CovertRecon = 10,
  CovertInformantKill = 11,
  FixerInformantHit = 12,
  WhistleblowerDrop = 13,
  BlackMarketDrop = 14,
  RogueDataWipe = 15,
};

enum class ContractStatus : uint8_t {
  Offered = 0,
  Accepted = 1,
  Completed = 2,
  Failed = 3,
  Expired = 4,
  Cancelled = 5,
};

enum class MissionEventType : uint8_t {
  PostureUpdated = 1,
  ContractOffered = 2,
  ContractAccepted = 3,
  ContractCompleted = 4,
  ContractFailed = 5,
  ContractExpired = 6,
  ContractCancelled = 7,
  WeeklyAiSummary = 8,
};

struct MissionEvent {
  MissionEventType type = MissionEventType::ContractOffered;
  int32_t game_seconds = 0;
  int32_t primary_id = 0;   // contract_id or faction_id
  int32_t secondary_id = 0; // sponsor_faction_id, linked_op_id, or StrategicPosture
  int32_t tertiary_id = 0;  // target_node_id or linked_battle_id
  int64_t amount = 0;       // payout_eddies or contracts_count
};

struct FactionAiTunables {
  int32_t max_daily_actions_per_faction = 2;
  double assault_min_reserve_ratio = 1.35;
  int64_t assault_min_treasury_eddies = 15000;
  double scav_assault_min_reserve_ratio = 1.15;
  double scav_daily_raid_chance = 0.45;
  double espionage_min_intel = 12.0;
  int64_t espionage_min_eddies = 4000;
  double loyalty_intervention_threshold = 55.0;
  int64_t loyalty_intervention_spend_eddies = 2500;
  double claim_min_political_influence = 25.0;
  int32_t civil_war_vulture_delay_hours = 72;

  int32_t campaign_prep_timeout_hours = 96;
  int32_t campaign_ready_timeout_days = 7;
  int32_t campaign_abort_cooldown_min_hours = 48;
  int32_t campaign_abort_cooldown_max_hours = 72;

  size_t max_offered_board_contracts = 16;
  size_t max_offered_faction_contracts = 11;
  size_t min_offered_fixer_contracts = 4;
  size_t max_offered_fixer_contracts = 5;
  size_t max_active_player_contracts = 3;
  int32_t offer_expiry_hours = 72;
  int32_t accepted_hold_window_hours = 48;
  int32_t fixer_node_cooldown_hours = 72;
  int32_t fixer_cooldown_hours = 24;
  int32_t terminal_contract_prune_days = 14;
  double ghost_bonus_multiplier = 0.25;

  int64_t base_reward_assault = 9500;
  int64_t base_reward_defense = 8000;
  int64_t base_reward_covert_wiretap = 5500;
  int64_t base_reward_covert_sabotage = 8500;
  int64_t base_reward_covert_data_heist = 11000;
  int64_t base_reward_covert_scandal = 9000;
  int64_t base_reward_covert_assassination = 16000;
  int64_t base_reward_covert_recon = 5000;
  int64_t base_reward_covert_informant = 8500;
  int64_t base_reward_fixer_informant = 7500;
  int64_t base_reward_whistleblower = 6500;
  int64_t base_reward_black_market = 5500;
  int64_t base_reward_rogue_wipe = 7000;
  int64_t base_reward_loyalty = 5000;
  int64_t base_reward_supply_run = 6000;
  double faction_order_performance_bonus = 18.0;
  double loyalty_stabilize_restore = 20.0;

  // P-06: Rotating NCPD Criminal Bounty board parameters.
  size_t min_offered_bounty_contracts = 4;
  size_t max_offered_bounty_contracts = 6;
  int32_t bounty_site_cooldown_hours = kBountyCooldownHours;
};

struct FactionPostureState {
  int32_t faction_id = 0;
  StrategicPosture posture = StrategicPosture::Consolidate;
  int32_t planned_target_node_id = 0;
  int32_t planned_target_faction_id = 0;
};

struct FactionCampaign {
  int32_t campaign_id = 0;
  int32_t faction_id = 0;
  int32_t target_node_id = 0;
  int32_t target_faction_id = 0;
  CampaignPhase phase = CampaignPhase::SelectingTarget;
  int32_t phase_entered_seconds = 0;
  int32_t prep_ops_completed = 0;
  int32_t prep_ops_required = 1;
  int32_t active_op_id = 0;
  int32_t active_battle_id = 0;
  bool is_scav_target = false;
  // Set on abort/loss: the faction does not re-target this node before this time (48-72h).
  int32_t retry_after_seconds = 0;
};

struct DynamicContract {
  int32_t contract_id = 0;
  ContractChannel channel = ContractChannel::FreelanceBoard;
  ContractKind kind = ContractKind::AssaultSupport;
  ContractStatus status = ContractStatus::Offered;

  int32_t sponsor_faction_id = 0;
  int32_t target_faction_id = 0;
  int32_t target_node_id = 0;
  int32_t linked_battle_id = 0;
  int32_t linked_op_id = 0;
  TechCategory target_tech_category = TechCategory::Weapons;
  CityParty target_party = CityParty::ProCorp;

  int64_t reward_eddies = 0;
  double performance_bonus = 0.0;
  int32_t offered_at_seconds = 0;
  int32_t accepted_at_seconds = 0;
  int32_t expires_at_seconds = 0;

  std::string title;
  std::string briefing;

  // P-06: NCPD Criminal Bounty metadata (codec v6+).
  int32_t target_site_id = 0;
  uint8_t bounty_tier = 0;  // 1..4 (BountyTier), 0 for non-bounty contracts.
  std::string bounty_target_name;
  int64_t bounty_clear_bonus = 0;
  int32_t bounty_street_cred = 0;
  int32_t fixer_id = 0;        // 0 = faction-sponsored; 1..8 = independent fixer (FixerId)
  int32_t campaign_id = 0;     // > 0 when derived from a FactionCampaign
  int32_t sponsor_bloc_id = 0; // Internal bloc sponsoring this faction contract (codec v7+)
};

struct FactionAiState {
  uint64_t rng_seed = 0x4E4146414953494DULL;
  uint64_t rng_counter = 0;
  std::vector<FactionPostureState> postures;
  std::vector<DynamicContract> contracts;
  int32_t next_contract_id = 1;
  // P-06: site_id -> game_seconds until eligible again (72h cooldown after clear; codec v6+).
  std::unordered_map<int32_t, int32_t> site_cooldowns;

  std::vector<FactionCampaign> campaigns;
  int32_t next_campaign_id = 1;
  // Independent fixer gigs: node_id -> game_seconds until the node may host another fixer gig
  // (72h after completion).
  std::unordered_map<int32_t, int32_t> node_cooldowns;
  // fixer_id -> game_seconds until that fixer posts again (24h after their gig closes).
  std::unordered_map<int32_t, int32_t> fixer_cooldowns;
};

// Read-only world snapshot supplied by WorldSimEngine so FactionAiEngine stays 100% pure
// with zero direct mutation of other pillars.
struct AiFactionSnapshot {
  int32_t faction_id = 0;
  FactionArchetype archetype = FactionArchetype::Special;
  std::string display_name;
  bool is_player_controlled = false;
  bool is_scav = false;
  bool civil_war_active = false;
  int32_t civil_war_hours_elapsed = 0;
  LeadershipState leadership_state = LeadershipState::Stable;
  int32_t leading_bloc_id = 0;
  int32_t leading_bloc_reserve_manpower = 0;
  std::vector<int32_t> bloc_ids; // All active bloc IDs belonging to this faction (sorted)
  int64_t eddies = 0;
  double intel = 0.0;
  double political_influence = 0.0;
  bool has_supply_chokepoint = false;
  bool at_external_war = false;
  int32_t node_count = 0;
  int32_t active_covert_ops = 0;
  int32_t max_covert_ops = 1;
  FactionTechTiers tech_tiers;
  int32_t special_tech_tier = 0;
  bool can_fund_special_tech = false;
  bool research_focus_special = false;
  CityParty preferred_party = CityParty::ProCorp;
  int32_t founding_grace_until_seconds = 0;
};

struct AiNodeSnapshot {
  int32_t node_id = 0;
  std::string code;
  int32_t district_id = 0;
  int32_t controller_faction_id = 0;
  int32_t title_faction_id = 0;
  int32_t bloc_id = 0;
  NodeSize size = NodeSize::Small;
  NodeType type = NodeType::Economy;
  bool is_hq = false;
  bool is_wiretap_eligible = false;
  double loyalty = 80.0;
  int64_t loyalty_spending_eddies = 0;
  int32_t disruption_hours = 0;
  int32_t intel_compromised_hours = 0;
  int32_t controller_tech_tier = 1;
  int32_t contested_by_faction_id = 0;
  bool has_active_claim = false;
  std::vector<int32_t> adjacent_node_ids;
};

struct AiBattleSnapshot {
  int32_t battle_id = 0;
  int32_t attacker_faction_id = 0;
  int32_t defender_faction_id = 0;
  int32_t target_node_id = 0;
  bool active = true;
  int32_t attacker_bloc_id = 0;
  int32_t defender_bloc_id = 0;
};

struct AiWarSnapshot {
  int32_t war_id = 0;
  int32_t attacker_faction_id = 0;
  int32_t defender_faction_id = 0;
  bool attacker_must_sue = false;
  bool defender_must_sue = false;
};

struct AiActiveOpSnapshot {
  int32_t op_id = 0;
  int32_t sponsor_faction_id = 0;
  int32_t target_faction_id = 0;
  int32_t target_node_id = 0;
  CovertOpKind kind = CovertOpKind::Wiretap;
  bool active = true;
  int32_t hours_remaining = 0;
  bool in_world_player_contract = false;
};

struct AiHustleSiteSnapshot {
  int32_t site_id = 0;
  std::string code;
  int32_t district_id = 0;
  std::string district_name;
  int32_t sub_territory_id = 0;
  std::string sub_territory_name;
  double anchor_x = 0.0;
  double anchor_y = 0.0;
  double anchor_z = 0.0;
  double radius_m = 40.0;
  int32_t criminal_faction_id = 7;
  int32_t spot_count = 0;
};

struct FactionAiWorldSnapshot {
  int32_t player_faction_id = 0; // 0 = freelance V
  bool mayor_vacant = false;
  int32_t days_until_election = 90;

  // P-06: Optional player world position for weighting 1 bounty offer near V.
  bool has_player_pos = false;
  double player_x = 0.0;
  double player_y = 0.0;
  double player_z = 0.0;

  std::vector<AiFactionSnapshot> factions;
  std::vector<AiNodeSnapshot> nodes;
  std::vector<AiBattleSnapshot> battles;
  std::vector<AiWarSnapshot> wars;
  std::vector<AiActiveOpSnapshot> active_ops;
  // P-06: Eligible non-node scanner_hustle sites & sub-territories currently under battle.
  std::vector<AiHustleSiteSnapshot> hustle_sites;
  std::unordered_set<int32_t> active_battle_sub_territories;

  // Status maps for tracking completion of campaign-linked ops & battles.
  std::unordered_map<int32_t, CovertOpStatus> op_statuses;
  std::unordered_map<int32_t, BattleStatus> battle_statuses;
  // Directed pair key ((owner << 32) | target) -> spy network penetration [0..100].
  std::unordered_map<uint64_t, double> spy_penetration;

  // Ordered pair key (min << 32 | max) -> true if active non-aggression pact exists.
  std::unordered_set<uint64_t> active_pacts;
  // Ordered pair key -> RelationLevel.
  std::unordered_map<uint64_t, RelationLevel> relations;

  // Player personal standing (-100..+100) and fixer abandonment lockouts (game_seconds).
  std::unordered_map<int32_t, int32_t> player_faction_standing;
  std::unordered_map<int32_t, int32_t> player_fixer_lockout_until;

  [[nodiscard]] int32_t GetPlayerFactionStanding(int32_t faction_id) const {
    const auto it = player_faction_standing.find(faction_id);
    return (it != player_faction_standing.end()) ? it->second : 0;
  }
  [[nodiscard]] bool IsFixerLockedOut(int32_t fixer_id, int32_t game_seconds) const {
    const auto it = player_fixer_lockout_until.find(fixer_id);
    return it != player_fixer_lockout_until.end() && it->second > game_seconds;
  }

  [[nodiscard]] static uint64_t PairKey(int32_t a, int32_t b) {
    const uint32_t lo = static_cast<uint32_t>(a < b ? a : b);
    const uint32_t hi = static_cast<uint32_t>(a < b ? b : a);
    return (static_cast<uint64_t>(lo) << 32U) | static_cast<uint64_t>(hi);
  }
  [[nodiscard]] static uint64_t DirectedPairKey(int32_t owner_fid, int32_t target_fid) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(owner_fid)) << 32U) |
           static_cast<uint64_t>(static_cast<uint32_t>(target_fid));
  }
  [[nodiscard]] bool HasPact(int32_t a, int32_t b) const {
    return active_pacts.find(PairKey(a, b)) != active_pacts.end();
  }
  [[nodiscard]] RelationLevel GetRelation(int32_t a, int32_t b) const {
    const auto it = relations.find(PairKey(a, b));
    return (it != relations.end()) ? it->second : RelationLevel::Neutral;
  }
  [[nodiscard]] bool IsAtWar(int32_t a, int32_t b) const {
    for (const auto& w : wars) {
      if ((w.attacker_faction_id == a && w.defender_faction_id == b) ||
          (w.attacker_faction_id == b && w.defender_faction_id == a)) {
        return true;
      }
    }
    return false;
  }
  [[nodiscard]] double GetSpyPenetration(int32_t owner_fid, int32_t target_fid) const {
    const auto it = spy_penetration.find(DirectedPairKey(owner_fid, target_fid));
    return (it != spy_penetration.end()) ? it->second : 0.0;
  }
};

struct ContractActionResult {
  bool ok = false;
  int32_t contract_id = 0;
  int64_t reward_eddies = 0;
  double performance_bonus = 0.0;
  std::string error;
  std::vector<MissionEvent> events;
};

[[nodiscard]] const char* StrategicPostureName(StrategicPosture p);
[[nodiscard]] const char* CampaignPhaseName(CampaignPhase p);
[[nodiscard]] const char* ContractKindName(ContractKind k);
[[nodiscard]] const char* FixerDisplayName(FixerId fixer);
[[nodiscard]] const char* FixerDisplayNameById(int32_t fixer_id);
[[nodiscard]] FixerId FixerForDistrict(int32_t district_id);
[[nodiscard]] bool IsCovertContractKind(ContractKind kind);
[[nodiscard]] bool IsIndependentFixerContractKind(ContractKind kind);
[[nodiscard]] ContractKind ContractKindForCovertOp(CovertOpKind op_kind);
// The covert op V runs in the world for an accepted covert contract (nullopt: no op backs it).
[[nodiscard]] std::optional<CovertOpKind> CovertOpForContractKind(ContractKind kind);
[[nodiscard]] FactionAiTunables DefaultFactionAiTunables();

class FactionAiEngine {
 public:
  explicit FactionAiEngine(FactionAiTunables tunables = DefaultFactionAiTunables());

  [[nodiscard]] const FactionAiTunables& Tunables() const { return tunables_; }

  [[nodiscard]] FactionAiState CreateInitialState(uint64_t rng_seed) const;

  // --- Queries ---
  [[nodiscard]] static const FactionPostureState* FindPostureConst(
      const FactionAiState& state, int32_t faction_id);
  [[nodiscard]] static FactionPostureState* FindPosture(
      FactionAiState& state, int32_t faction_id);
  [[nodiscard]] static const FactionCampaign* FindCampaignConst(
      const FactionAiState& state, int32_t campaign_id);
  [[nodiscard]] static FactionCampaign* FindCampaign(
      FactionAiState& state, int32_t campaign_id);
  [[nodiscard]] static const DynamicContract* FindContractConst(
      const FactionAiState& state, int32_t contract_id);
  [[nodiscard]] static DynamicContract* FindContract(
      FactionAiState& state, int32_t contract_id);
  [[nodiscard]] static size_t CountContractsByStatus(
      const FactionAiState& state, ContractStatus status);

  // --- Player Contract Lifecycle ---
  ContractActionResult AcceptContract(
      FactionAiState& state,
      int32_t contract_id,
      int32_t game_seconds) const;

  ContractActionResult CompleteContract(
      FactionAiState& state,
      int32_t contract_id,
      bool succeeded,
      int32_t game_seconds,
      bool discovered = true) const;

  // --- Posture, Campaign & Mission Board ---
  void ClassifyPostures(
      FactionAiState& state,
      const FactionAiWorldSnapshot& snap,
      int32_t game_seconds,
      std::vector<MissionEvent>& out_events) const;

  // Board order: battles, AI-op takeovers, campaign prep jobs, upkeep (loyalty / supply), then
  // independent fixer gigs. include_upkeep_jobs = false on the Day-0 board.
  void RefreshMissionBoard(
      FactionAiState& state,
      const FactionAiWorldSnapshot& snap,
      int32_t game_seconds,
      std::vector<MissionEvent>& out_events,
      bool include_upkeep_jobs = true) const;

  // --- Tick Integration ---
  // Hourly: expires overdue Offered/Accepted contracts (48h hold), prunes invalid ones,
  // and advances campaign completion/timeout checks.
  void StepHour(
      FactionAiState& state,
      const FactionAiWorldSnapshot& snap,
      int32_t game_seconds,
      std::vector<MissionEvent>& out_events) const;

  // Day 0: classifies postures and opens 1-2 staggered campaigns per territorial faction
  // (adjacent Scav nodes first, then rival flashpoints), emitting the first prep-op intents.
  // Callers execute out_intents, link them with LinkCampaignOp, then RefreshMissionBoard().
  void SeedInitialActivity(
      FactionAiState& state,
      const FactionAiWorldSnapshot& snap,
      int32_t game_seconds,
      std::vector<AiActionIntent>& out_intents,
      std::vector<MissionEvent>& out_events) const;

  // Binds a launched op / battle to its campaign (no-op when the campaign is gone or busy).
  static void LinkCampaignOp(FactionAiState& state, int32_t campaign_id, int32_t op_id);
  static void LinkCampaignBattle(FactionAiState& state, int32_t campaign_id, int32_t battle_id,
                                 int32_t game_seconds);

  // Daily (09:30): runs AI operational intents & intel-first campaigns for each territorial faction.
  // Callers execute out_intents and then call RefreshMissionBoard() to surface fresh ops/battles!
  void StepDay(
      FactionAiState& state,
      const FactionAiWorldSnapshot& snap,
      int32_t game_seconds,
      std::vector<AiActionIntent>& out_intents,
      std::vector<MissionEvent>& out_events) const;

  // Weekly (09:30): updates strategic postures & weekly research focus for every AI faction.
  void StepWeek(
      FactionAiState& state,
      const FactionAiWorldSnapshot& snap,
      int32_t game_seconds,
      std::vector<AiActionIntent>& out_intents,
      std::vector<MissionEvent>& out_events) const;

  // P-06: Seeds/rotates 4-6 NCPD Criminal Bounty offers on Day 0 and daily refreshes.
  void RefreshBountyBoard(
      FactionAiState& state,
      const FactionAiWorldSnapshot& snap,
      int32_t game_seconds,
      std::vector<MissionEvent>& out_events) const;
  [[nodiscard]] int32_t PickBestBorderTarget(
      const AiFactionSnapshot& fac,
      const FactionAiWorldSnapshot& snap,
      bool scav_mode,
      const FactionAiState* state = nullptr,
      int32_t game_seconds = 0,
      bool loose_reserve_for_recon = false,
      const std::unordered_set<int32_t>* exclude_nodes = nullptr) const;

  [[nodiscard]] static const AiFactionSnapshot* FindFactionSnap(
      const FactionAiWorldSnapshot& snap, int32_t faction_id);
  [[nodiscard]] static const AiNodeSnapshot* FindNodeSnap(
      const FactionAiWorldSnapshot& snap, int32_t node_id);

 private:
  [[nodiscard]] double NextUnitRandom(FactionAiState& state) const;
  [[nodiscard]] FactionPostureState& FindOrCreatePosture(
      FactionAiState& state, int32_t faction_id) const;

  [[nodiscard]] static bool IsContractStillValid(
      const DynamicContract& c, const FactionAiWorldSnapshot& snap);
  [[nodiscard]] static bool HasDuplicateOpenContract(
      const FactionAiState& state, ContractKind kind, int32_t sponsor_id, int32_t node_id);
  [[nodiscard]] static bool HasOpenContractOfKind(
      const FactionAiState& state, ContractKind kind, int32_t sponsor_id);
  [[nodiscard]] static bool HasOpenContractForOp(const FactionAiState& state, int32_t op_id);
  [[nodiscard]] static bool HasOpenContractForFixer(const FactionAiState& state, int32_t fixer_id);

  void AdvanceCampaignStates(
      FactionAiState& state,
      const FactionAiWorldSnapshot& snap,
      int32_t game_seconds) const;

  void PruneOldTerminalContracts(FactionAiState& state, int32_t game_seconds) const;
  void StartFixerCooldown(FactionAiState& state, const DynamicContract& c, int32_t game_seconds) const;

  [[nodiscard]] int64_t ScaleFixerReward(
      int64_t base_reward, NodeSize size, int32_t tech_tier, bool dex_premium) const;

  FactionAiTunables tunables_;
};

} // namespace neon::sim
