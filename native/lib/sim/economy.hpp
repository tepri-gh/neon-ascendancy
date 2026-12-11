#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "clock.hpp"
#include "garrison.hpp"
#include "modifiers.hpp"
#include "special_tech.hpp"

namespace neon::sim {

// Pure C++20 Economy Simulation Engine (docs/design/economy-data-model.md).
// Runs on the Hourly / Daily / Weekly tick hierarchy with zero OS, SQLite,
// RED4ext, or game engine dependencies.

inline constexpr size_t kTechCategoryCount = 5; // weapons, cyberware, vehicles, drugs, robotics
inline constexpr size_t kMaterielTierCount = 5; // tiers 1..5
inline constexpr size_t kWeeklyLedgerMaxEntries = 12;
inline constexpr int32_t kScavFactionId = 7;

// Hybrid personal standing bounds and tier thresholds (-100..+100).
inline constexpr int32_t kMinPersonalStanding = -100;
inline constexpr int32_t kMaxPersonalStanding = 100;
inline constexpr int32_t kHostileStandingThreshold = -25; // <= -25: Hostile (refuses freelance offers)
inline constexpr int32_t kMinEnlistStanding = 25;
inline constexpr int32_t kMinGangStreetCred = 11;             // Street Cred > 10
inline constexpr int32_t kMinCorpStreetCred = 21;             // Street Cred > 20
inline constexpr double kMinCorpCharterCityHallFavor = 30.0;  // Seated Mayor party favor
inline constexpr int32_t kFoundingGraceDays = 7;              // 7-day "Under the Radar" grace
inline constexpr double kPersonalLobbyDailyCap = 8.0;         // Max personal City Hall favor/day
inline constexpr int64_t kPersonalLobbyChunkEddies = 10000;   // Personal donation increment
inline constexpr int64_t kCorpHqBuyoutFee = 50000;            // Extra cost for peaceful Corp HQ buyout         // >= 25: Friendly (required to enlist)
inline constexpr int32_t kTrustedStandingThreshold = 60;  // >= 60: Trusted
inline constexpr int32_t kFixerAbandonLockoutHours = 48;

enum class RelationLevel : uint8_t {
  Hostile = 0,
  Neutral = 1,
  Friendly = 2,
  Allied = 3,
};

enum class DealGoodKind : uint8_t {
  Materiel = 0,
  Intel = 1,
  Manpower = 2,
  Protection = 3,
  LogisticsAccess = 4,
  NodeTransfer = 5,
  TitleTransfer = 6,
};

enum class DealCadence : uint8_t {
  OneOff = 0,
  Weekly = 1,
};

enum class DealState : uint8_t {
  Proposed = 0,
  Active = 1,
  SuspendedNonpayment = 2,
  Completed = 3,
  Breached = 4,
  Cancelled = 5,
};

enum class PlayerRank : uint8_t {
  None = 0,
  Grunt = 1,
  Enforcer = 2,
  Lieutenant = 3,
  SubLeader = 4,
  Leader = 5,
};

// Legacy Grunt and Enforcer saves share the Member title. Boss requires
// faction leadership, which is handled by the leadership and founding systems.
[[nodiscard]] const char* PlayerRankTitle(PlayerRank rank);
[[nodiscard]] int32_t NextPlayerRankReputation(PlayerRank rank);
[[nodiscard]] int32_t PlayerRankReputationFloor(PlayerRank rank);

// Personal standing helpers (-100..+100 clamped).
[[nodiscard]] int32_t ClampPersonalStanding(int32_t standing);
[[nodiscard]] const char* PersonalStandingTierName(int32_t standing);

enum class NodeSupplyStatus : uint8_t {
  Supplied = 0,
  Delayed = 1,
  Chokepoint = 2,
};

enum class EconomyEventType : uint8_t {
  HourSettled = 1,
  DaySettled = 2,
  WeekSettled = 3,
  IncomeSettled = 4,
  UpkeepDeficit = 5,
  SupplyChokepointChanged = 6,
  SupplyConvoyRequested = 7,
  NodeLoyaltyLow = 8,
  NodeLoyaltyCollapsed = 9,
  FactionFieldedTierChanged = 10,
  TechTierUnlocked = 11,
  MaterielDepleted = 12,
  DealExecuted = 13,
  DealBreached = 14,
  DealExpired = 15,
  BranchBudgetReviewed = 16,
  PlayerSalaryPaid = 17,
  ReplacementCostCharged = 18,
  WeeklyLedgerRecorded = 19,
  SpecialTechFunded = 20,
  SpecialTechTierUnlocked = 21,
  PlayerPromoted = 22,
};

struct EconomyEvent {
  EconomyEventType type = EconomyEventType::HourSettled;
  int32_t game_seconds = 0;
  int32_t primary_id = 0;   // faction_id, node_id, or deal_id
  int32_t secondary_id = 0; // partner faction_id, category, pushing faction_id, or rank
  int32_t tertiary_id = 0;  // tier, dest_node_id, is_weekly flag, etc.
  int64_t amount = 0;       // eddies, basis points (0..10000), or count
};

struct SalaryBand {
  int64_t base_weekly = 0;
  int64_t max_performance_bonus = 0;
};

struct EconomyTunables {
  std::array<double, 4> node_size_income_mul = {1.0, 1.6, 2.5, 4.0}; // Small..VeryLarge
  double node_multi_type_mul = 1.25;
  double sub_district_hold_income_bonus = 1.15;

  double titled_income_mul = 1.0;
  double untitled_income_mul = 0.65;
  double titled_upkeep_mul = 1.0;
  double untitled_upkeep_mul = 1.5;
  double untitled_max_loyalty = 70.0;

  double initial_loyalty = 80.0;
  double capture_initial_loyalty = 35.0;
  double min_income_factor_at_zero_loyalty = 0.5;
  double low_loyalty_warning_threshold = 25.0;
  double garrison_resist_weight = 12.0;
  double spending_resist_per_1000_eddies = 8.0;
  double max_spending_resist = 24.0;
  double pressure_drift_scale = 0.35;
  double loyalty_recovery_per_day = 2.5;
  int32_t capture_disruption_hours = 48;
  int32_t convoy_intercept_disruption_hours = 24;
  double disrupted_income_mul = 0.6;

  // Culture output by NodeType (Economy > Espionage > Tech > Military).
  std::array<double, 4> culture_by_node_type = {4.0, 3.0, 2.0, 1.0};

  double espionage_base_daily_intel = 4.0;
  double tech_base_daily_research = 5.0;
  double intel_per_netrunner = 1.0;

  std::array<int64_t, 4> daily_node_upkeep = {250, 500, 900, 1500}; // Small..VeryLarge
  double hourly_manpower_upkeep = 1.5;
  int64_t lieutenant_replacement_cost = 4000;
  int64_t hq_leader_replacement_cost = 12000;

  double deficit_loyalty_drain_base = 14.0;
  double deficit_curve_exponent = 1.5;

  double chokepoint_materiel_cost_mul = 1.5;
  double chokepoint_recovery_mul = 0.5;
  int32_t convoy_dispatch_interval_hours = 6;
  int32_t max_missed_weekly_payments_before_breach = 2;

  // Indexed by RelationLevel: Hostile, Neutral, Friendly, Allied.
  std::array<double, 4> relation_price_mul = {1.25, 1.0, 0.95, 0.85};
  double hostile_trade_penalty_mul = 1.35;
  double production_node_discount_step = 0.05;
  double production_node_discount_cap = 0.25;

  int64_t base_price_intel_per_unit = 250;
  int64_t base_price_manpower_per_unit = 600;
  int64_t base_price_protection_weekly = 6000;
  int64_t base_price_logistics_access_weekly = 4500;
  int64_t base_price_node_per_influence = 25000;
  int64_t base_price_title_per_influence = 18000;

  // [TechCategory][tier-1]
  std::array<std::array<int64_t, kMaterielTierCount>, kTechCategoryCount> materiel_unit_prices = {{
      {400, 900, 1800, 3400, 6000},   // Weapons
      {500, 1100, 2200, 4200, 7500},  // Cyberware
      {1200, 2600, 5000, 9000, 15000},// Vehicles
      {250, 550, 1100, 2000, 3500},   // Drugs
      {0, 1800, 3800, 8000, 16000},   // Robotics (T1 = none)
  }};

  // Research required to advance TO tier (index 0 unused, 1..4 for T2..T5).
  std::array<double, kMaterielTierCount> research_tier_costs = {0.0, 100.0, 250.0, 550.0, 1100.0};

  // Indexed by PlayerRank: None..Leader.
  std::array<SalaryBand, 6> player_weekly_salary = {{
      {0, 0},
      {1500, 1500},
      {3000, 2500},
      {6000, 4500},
      {11000, 7000},
      {18000, 10000},
  }};

  double branch_perf_ema_alpha = 0.35;
  double branch_points_per_node_gained = 18.0;
  double branch_points_per_node_lost = -24.0;
  double branch_points_per_convoy_lost = -6.0;
  double branch_profit_norm_eddies = 25000.0;

  double arch_strength_mul = 1.15;
  double arch_weakness_mul = 0.85;
  double faction_strength_mul = 1.15;
  double faction_weakness_mul = 0.85;
};

struct RevenueStreamDef {
  std::string code;
  int64_t base_eddies_per_day = 1000;
  std::optional<Pillar> pillar_bonus;
  double pillar_points = 0.0;
  std::optional<TechCategory> discount_category;
};

struct BranchBudgetDef {
  int32_t faction_id = 0;
  int64_t base_weekly_subsidy = 0;
  int64_t min_subsidy = 0;
  int64_t max_subsidy = 0;
  double sensitivity = 0.5;
};

struct EconomyNodeDef {
  int32_t node_id = 0;
  NodeSize size = NodeSize::Small;
  NodeType type = NodeType::Economy;
  bool is_hq = false;
  bool is_logistics = false;
  bool is_multi_type = false;
  int32_t sub_district_id = 0;
  std::vector<std::string> revenue_streams;
  std::vector<int32_t> adjacent_node_ids;
};

struct EconomyDefs {
  EconomyTunables tunables;
  std::vector<RevenueStreamDef> revenue_streams;
  std::vector<BranchBudgetDef> branch_budgets;
  std::vector<EconomyNodeDef> nodes;
  SpecialTechDefs special_tech;
};

struct WeeklyLedgerEntry {
  int32_t week_index = 0;
  int64_t gross_income = 0;
  int64_t upkeep_paid = 0;
  int64_t trade_net = 0;
  int64_t subsidy_paid = 0;
  int32_t deficit_events = 0;
  int64_t end_eddies = 0;
};

struct FactionEconomy {
  int32_t faction_id = 0;
  int64_t eddies = 0; // Cash floor at 0 (deferred: Emergency Loan system for negative debt).
  double influence = 0.0;
  double intel = 0.0;
  double research = 0.0;

  // Manpower/Muscle upkeep accrues hourly and pays as a weekly lump sum
  // (mid-week casualties still pay out accrued wages to families/spouses).
  int32_t active_manpower = 0;
  double accrued_weekly_manpower_upkeep = 0.0;

  int64_t last_daily_income = 0;
  int64_t last_daily_upkeep = 0;
  int64_t week_gross_income = 0;
  int64_t week_upkeep_paid = 0;
  int64_t week_trade_net = 0;
  int64_t week_subsidy_paid = 0;
  int32_t week_deficit_events = 0;

  double last_deficit_severity = 0.0;
  int32_t consecutive_deficit_days = 0;
  bool has_supply_chokepoint = false;

  std::array<int32_t, kTechCategoryCount> tech_tier = {1, 1, 1, 1, 1};
  std::array<double, kTechCategoryCount> research_progress = {0.0, 0.0, 0.0, 0.0, 0.0};
  std::array<int32_t, kTechCategoryCount> fielded_tier = {1, 1, 1, 1, 1};
  TechCategory research_focus = TechCategory::Weapons;
  bool special_tech_unlocked = false;

  // C6 Faction-Exclusive 3-Tier Special Tech Tree runtime state (starts unresearched at tier 0).
  std::string special_track_code; // Empty for Scavs (7) or unassigned player org
  int32_t special_tech_tier = 0;  // 0..3 unlocked
  int32_t special_funded_tier = 0; // 0..3 up-front Eddies funding committed
  double special_research_progress = 0.0;
  bool research_focus_special = false;

  // Per-category, per-tier (index = tier - 1) stockpile & convoy-reserved counts.
  std::array<std::array<int32_t, kMaterielTierCount>, kTechCategoryCount> materiel_stock{};
  std::array<std::array<int32_t, kMaterielTierCount>, kTechCategoryCount> materiel_reserved{};

  bool has_branch_budget = false;
  int64_t current_weekly_subsidy = 0;
  double branch_performance_score = 0.0; // [-100, +100]
  int32_t week_nodes_gained = 0;
  int32_t week_nodes_lost = 0;
  int32_t week_convoy_losses = 0;

  std::vector<WeeklyLedgerEntry> weekly_ledger;
};

struct NodeEconomyRuntime {
  int32_t node_id = 0;
  int32_t controller_faction_id = 0;
  int32_t title_faction_id = 0; // 0 = untitled occupation
  double garrison_strength = 1.0; // [0.0, 1.0]
  int32_t netrunner_count = 1;    // Hard rule: >= 1 on every node
  double loyalty = 80.0;          // [0.0, 100.0]
  int64_t loyalty_spending_eddies = 0;
  int32_t disruption_hours = 0;
  NodeSupplyStatus supply_status = NodeSupplyStatus::Supplied;
  int32_t last_pushing_faction_id = 0;
  int32_t intel_compromised_hours = 0; // EliminateInformant: defender cover penalty window.
};

struct DealRecord {
  int32_t deal_id = 0;
  int32_t seller_faction_id = 0; // 0 = off-map/black-market supplier (materiel/intel only)
  int32_t buyer_faction_id = 0;
  DealGoodKind good_kind = DealGoodKind::Materiel;
  TechCategory good_category = TechCategory::Weapons;
  int32_t good_tier = 1;
  int32_t good_ref_id = 0; // node_id for NodeTransfer/TitleTransfer
  int32_t quantity = 1;
  int64_t price_per_settlement = 0;
  DealCadence cadence = DealCadence::OneOff;
  int32_t weeks_remaining = 0; // > 0 for Weekly deals; 0 for OneOff
  int32_t missed_payments = 0;
  DealState state = DealState::Proposed;
  int32_t created_day = 0;
};

// Player never withdraws directly from faction treasury: receives a weekly salary
// based on rank and performance when in a faction, or mission board payouts when freelance.
struct PlayerEmployment {
  int32_t faction_id = 0; // 0 = freelance
  PlayerRank rank = PlayerRank::None;
  double weekly_performance_score = 50.0; // [0.0, 100.0]
  int64_t last_salary_paid = 0;
  int64_t pending_wallet_payout = 0;
  int32_t joined_game_seconds = -1; // Unknown for older saves.
  int32_t faction_reputation = 0;

  // Hybrid personal standing (-100..+100, default 0 = Neutral; persisted in codec v7+).
  std::unordered_map<int32_t, int32_t> faction_standing;
  std::unordered_map<int32_t, int32_t> bloc_standing;
  std::unordered_map<int32_t, int32_t> fixer_standing;
  // 48h lockout timestamp (game_seconds) after abandoning an independent fixer gig.
  std::unordered_map<int32_t, int32_t> fixer_lockout_until_seconds;

  // Codec v8+: personal City Hall party favor (ProCorp, Federalist, ProGang) [0..100],
  // daily personal lobbying throttle, Captain/Bloc-Leader bound bloc, and capital injection cap.
  std::array<double, 3> personal_party_favor = {0.0, 0.0, 0.0};
  int32_t personal_lobby_day = -1;
  double personal_lobby_daily_gain = 0.0;
  int32_t led_bloc_id = 0;
  int32_t capital_inject_day = -1;
  int32_t capital_inject_daily_rep = 0;

  [[nodiscard]] int32_t GetFactionStanding(int32_t fid) const {
    const auto it = faction_standing.find(fid);
    return it != faction_standing.end() ? it->second : 0;
  }
  [[nodiscard]] int32_t GetBlocStanding(int32_t bid) const {
    const auto it = bloc_standing.find(bid);
    return it != bloc_standing.end() ? it->second : 0;
  }
  [[nodiscard]] int32_t GetFixerStanding(int32_t fxid) const {
    const auto it = fixer_standing.find(fxid);
    return it != fixer_standing.end() ? it->second : 0;
  }
  [[nodiscard]] int32_t GetFixerLockoutUntil(int32_t fxid) const {
    const auto it = fixer_lockout_until_seconds.find(fxid);
    return it != fixer_lockout_until_seconds.end() ? it->second : 0;
  }
};

struct EconomyState {
  HierarchicalClock clock;
  std::vector<FactionEconomy> factions;
  std::vector<NodeEconomyRuntime> nodes;
  std::vector<DealRecord> deals;
  int32_t next_deal_id = 1;
  PlayerEmployment player;
};

// Read-only cross-pillar context supplied by caller (Politics/Territory/Military).
struct EconomyExternalContext {
  // Keyed by packed (min(a,b) << 32 | max(a,b)).
  std::unordered_map<uint64_t, RelationLevel> relations;
  // Extra modifiers from active policies, mayor effects, etc.
  std::unordered_map<int32_t, std::vector<ModifierEntry>> extra_modifiers;
  // sub_district_id -> holder_faction_id (0 if contested).
  std::unordered_map<int32_t, int32_t> sub_district_holders;
  // faction_id -> daily loyalty delta from active City Policies.
  std::unordered_map<int32_t, double> city_daily_loyalty_delta;

  void SetRelation(int32_t faction_a, int32_t faction_b, RelationLevel level);
  [[nodiscard]] RelationLevel GetRelation(int32_t faction_a, int32_t faction_b) const;
};

struct EconomyActionResult {
  bool ok = false;
  std::string error;
  int32_t deal_id = 0;
  int64_t eddies_transferred = 0;
  std::vector<EconomyEvent> events;
};

struct EconomyStepResult {
  int32_t hours_settled = 0;
  int32_t days_settled = 0;
  int32_t weeks_settled = 0;
  int32_t hours_skipped_over_cap = 0;
  std::vector<EconomyEvent> events;
};

struct MaterielConsumptionResult {
  int32_t requested = 0;
  int32_t consumed = 0;
  int32_t highest_tier_used = 1;
  bool fell_back_to_lower_tier = false;
  bool completely_depleted = false;
};

// Default static seed helpers matching data/economy/tunables.json & revenue_streams.json.
[[nodiscard]] EconomyTunables DefaultEconomyTunables();
[[nodiscard]] std::vector<RevenueStreamDef> DefaultRevenueStreamDefs();
[[nodiscard]] std::vector<BranchBudgetDef> DefaultBranchBudgetDefs();

class EconomyEngine {
 public:
  explicit EconomyEngine(EconomyDefs defs);

  [[nodiscard]] const EconomyDefs& Defs() const { return defs_; }

  // Builds a valid day-0 EconomyState from initial faction IDs, starting tech, and nodes.
  [[nodiscard]] EconomyState CreateInitialState(
      int32_t start_game_seconds,
      const std::vector<int32_t>& faction_ids,
      const std::unordered_map<int32_t, FactionTechTiers>& starting_tech,
      const std::vector<NodeEconomyRuntime>& initial_nodes) const;

  // Advances the hierarchical clock and executes Hourly -> Daily -> Weekly ticks in order.
  EconomyStepResult AdvanceTime(
      EconomyState& state,
      int32_t current_game_seconds,
      const EconomyExternalContext& ctx,
      int32_t max_catchup_hours = kDefaultMaxCatchupHours) const;

  void StepHour(
      EconomyState& state,
      int32_t game_seconds,
      const EconomyExternalContext& ctx,
      std::vector<EconomyEvent>& out_events) const;

  void StepDay(
      EconomyState& state,
      int32_t game_seconds,
      const EconomyExternalContext& ctx,
      std::vector<EconomyEvent>& out_events) const;

  void StepWeek(
      EconomyState& state,
      int32_t game_seconds,
      const EconomyExternalContext& ctx,
      std::vector<EconomyEvent>& out_events) const;

  // --- Pure derived queries ---
  [[nodiscard]] std::vector<ModifierEntry> ResolveFactionModifiers(
      int32_t faction_id,
      const EconomyExternalContext& ctx) const;

  [[nodiscard]] int32_t CountActiveLogisticsNodes(
      const EconomyState& state,
      int32_t faction_id) const;

  [[nodiscard]] bool HasActiveLogisticsAccessDeal(
      const EconomyState& state,
      int32_t faction_id,
      const EconomyExternalContext& ctx) const;

  [[nodiscard]] double ComputeProductionDiscount(
      const EconomyState& state,
      int32_t faction_id,
      TechCategory category) const;

  [[nodiscard]] int32_t ComputeAccessTier(
      const EconomyState& state,
      int32_t faction_id,
      TechCategory category,
      const EconomyExternalContext& ctx) const;

  [[nodiscard]] int32_t ComputeFieldedTier(
      const EconomyState& state,
      int32_t faction_id,
      TechCategory category,
      const EconomyExternalContext& ctx) const;

  [[nodiscard]] int64_t ComputeMaterielUnitPrice(
      const EconomyState& state,
      int32_t buyer_faction_id,
      int32_t seller_faction_id,
      TechCategory category,
      int32_t tier,
      const EconomyExternalContext& ctx) const;

  [[nodiscard]] int64_t ComputeDealPrice(
      const EconomyState& state,
      const DealRecord& deal,
      const EconomyExternalContext& ctx) const;

  [[nodiscard]] int64_t ComputeNodeDailyIncome(
      const EconomyState& state,
      int32_t node_id,
      const EconomyExternalContext& ctx) const;

  [[nodiscard]] int64_t ComputeFactionDailyNodeUpkeep(
      const EconomyState& state,
      int32_t faction_id,
      const EconomyExternalContext& ctx) const;

  [[nodiscard]] double ComputeFactionHourlyManpowerUpkeep(
      const EconomyState& state,
      int32_t faction_id,
      const EconomyExternalContext& ctx) const;

  [[nodiscard]] int64_t ComputeWeeklyPlayerSalary(const PlayerEmployment& emp) const;

  [[nodiscard]] static const FactionEconomy* FindFactionConst(
      const EconomyState& state, int32_t faction_id);
  [[nodiscard]] static FactionEconomy* FindFaction(
      EconomyState& state, int32_t faction_id);
  [[nodiscard]] static const NodeEconomyRuntime* FindNodeConst(
      const EconomyState& state, int32_t node_id);
  [[nodiscard]] static NodeEconomyRuntime* FindNode(
      EconomyState& state, int32_t node_id);

  // --- Commands & cross-pillar event reactors ---
  EconomyActionResult BuyMateriel(
      EconomyState& state,
      int32_t buyer_faction_id,
      int32_t seller_faction_id,
      TechCategory category,
      int32_t tier,
      int32_t quantity,
      const EconomyExternalContext& ctx,
      int32_t game_seconds) const;

  // Consumes materiel on unit losses/replacements, drawing from highest stocked tier <= fielded_tier.
  MaterielConsumptionResult ConsumeMaterielForReplacement(
      EconomyState& state,
      int32_t faction_id,
      TechCategory category,
      int32_t count,
      int32_t game_seconds,
      std::vector<EconomyEvent>& out_events) const;

  EconomyActionResult ExecuteOrActivateDeal(
      EconomyState& state,
      DealRecord proposal,
      const EconomyExternalContext& ctx,
      int32_t game_seconds) const;

  bool CancelDeal(
      EconomyState& state,
      int32_t deal_id,
      int32_t game_seconds,
      std::vector<EconomyEvent>& out_events) const;

  bool SetNodeLoyaltySpending(
      EconomyState& state,
      int32_t node_id,
      int64_t daily_eddies) const;

  bool SetResearchFocus(
      EconomyState& state,
      int32_t faction_id,
      TechCategory category) const;

  // --- C6 Faction-Exclusive 3-Tier Special Tech Tree ---
  [[nodiscard]] const SpecialTechDefs& SpecialTech() const { return defs_.special_tech; }

  // Assigns one curated player-selectable track at org founding (refuses Scavs & non-player tracks).
  SpecialTechActionResult AssignPlayerSpecialTechTrack(
      EconomyState& state,
      int32_t faction_id,
      std::string_view track_code) const;

  // Switches daily Research focus between the 5 core categories and the faction's Special track.
  bool SetResearchFocusSpecial(
      EconomyState& state,
      int32_t faction_id,
      bool focus_special) const;

  // Checks if faction can pay for and begin researching its next special tier (tier + 1).
  [[nodiscard]] bool CanFundNextSpecialTechTier(
      const EconomyState& state,
      int32_t faction_id,
      std::string* out_error = nullptr) const;

  // Pays up-front Eddies R&D funding for next special tier and switches focus to Special.
  SpecialTechActionResult FundNextSpecialTechTier(
      EconomyState& state,
      int32_t faction_id,
      int32_t game_seconds,
      std::vector<EconomyEvent>& out_events) const;

  [[nodiscard]] std::vector<ModifierEntry> BuildSpecialTechModifiersForFaction(
      const EconomyState& state,
      int32_t faction_id) const;

  [[nodiscard]] bool HasSpecialCapability(
      const EconomyState& state,
      int32_t faction_id,
      std::string_view capability_tag) const;

  [[nodiscard]] std::vector<std::string> GetUnlockedSpecialCapabilities(
      const EconomyState& state,
      int32_t faction_id) const;

  void SetPlayerEmployment(
      EconomyState& state,
      int32_t faction_id,
      PlayerRank rank) const;

  void SetPlayerWeeklyPerformance(
      EconomyState& state,
      double performance_score) const;

  // Drains queued salary payout for V's wallet (separate from faction treasury).
  int64_t DrainPendingPlayerWalletPayout(EconomyState& state) const;

  // Cross-pillar reactors.
  void OnNodeCaptured(
      EconomyState& state,
      int32_t node_id,
      int32_t old_faction_id,
      int32_t new_faction_id,
      const EconomyExternalContext& ctx,
      int32_t game_seconds,
      std::vector<EconomyEvent>& out_events) const;

  void OnConvoyArrived(
      EconomyState& state,
      int32_t faction_id,
      int32_t dest_node_id) const;

  void OnConvoyIntercepted(
      EconomyState& state,
      int32_t faction_id,
      int32_t dest_node_id,
      TechCategory lost_category,
      int32_t lost_tier,
      int32_t lost_quantity,
      int32_t game_seconds,
      std::vector<EconomyEvent>& out_events) const;

  void OnLieutenantKilled(
      EconomyState& state,
      int32_t faction_id,
      bool is_hq_leader,
      int32_t game_seconds,
      std::vector<EconomyEvent>& out_events) const;

 private:
  [[nodiscard]] const RevenueStreamDef* FindStreamDef(const std::string& code) const;
  [[nodiscard]] const BranchBudgetDef* FindBranchDef(int32_t faction_id) const;
  [[nodiscard]] const EconomyNodeDef* FindNodeDef(int32_t node_id) const;

  void ApplyDeficit(
      EconomyState& state,
      FactionEconomy& fac,
      int64_t required,
      int64_t shortfall,
      bool is_weekly,
      int32_t game_seconds,
      std::vector<EconomyEvent>& out_events) const;

  void RefreshSupplyChokepoints(
      EconomyState& state,
      const EconomyExternalContext& ctx,
      int32_t game_seconds,
      std::vector<EconomyEvent>& out_events) const;

  void RecomputeFieldedTiers(
      EconomyState& state,
      const EconomyExternalContext& ctx,
      int32_t game_seconds,
      std::vector<EconomyEvent>& out_events) const;

  EconomyDefs defs_;
  std::unordered_map<std::string, size_t> stream_index_;
  std::unordered_map<int32_t, size_t> branch_index_;
  std::unordered_map<int32_t, size_t> node_index_;
};

} // namespace neon::sim
