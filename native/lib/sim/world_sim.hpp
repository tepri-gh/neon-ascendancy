#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "bounty_plan.hpp"
#include "clock.hpp"
#include "economy.hpp"
#include "espionage.hpp"
#include "faction_ai.hpp"
#include "hud_notices.hpp"
#include "market.hpp"
#include "military.hpp"
#include "people.hpp"
#include "politics.hpp"
#include "sim.hpp"
#include "territory.hpp"

namespace neon::sim {

// Unified pure C++20 Causal Simulation Coordinator.
// Wires Clock, Modifiers, Economy, Territory, Politics, Military, Espionage, Market/News,
// Faction AI / Dynamic Missions, and PersonLedger through typed cross-pillar event routing
// with zero direct cross-pillar mutation and zero OS, SQLite, RED4ext, or game-engine deps.

struct WorldSimDefs {
  EconomyDefs economy;
  TerritoryDefs territory;
  PoliticsDefs politics;
  MilitaryTunables military;
  EspionageTunables espionage;
  MarketTunables market;
  FactionAiTunables ai;
  int32_t highest_world_faction_id = 0;
  // P-06: Eligible non-node scanner_hustle sites loaded read-only from world.db.
  std::vector<HustleSiteDef> hustle_sites;
};

struct WorldSimState {
  HierarchicalClock clock;
  EconomyState economy;
  TerritoryState territory;
  PoliticsState politics;
  MilitaryState military;
  EspionageState espionage;
  MarketState market;
  FactionAiState ai;
  PersonLedger people;

  HudNoticeQueue hud_notices; // Session feedback is intentionally omitted from save snapshots.

  // P-06: Transient last known player position for weighting 1 bounty near V (not serialized).
  bool has_player_pos = false;
  double player_x = 0.0;
  double player_y = 0.0;
  double player_z = 0.0;

  bool autonomous_ai_enabled = true;

  // Weekly macro counters feeding secondary tickers (e.g. Trauma Team, NetWatch).
  int32_t weekly_city_casualties = 0;
  int32_t weekly_espionage_events = 0;
};

struct WorldSimStepResult {
  int32_t hours_settled = 0;
  int32_t city_hall_opens_settled = 0;
  int32_t days_settled = 0;
  int32_t weeks_settled = 0;
  int32_t hours_skipped_over_cap = 0;

  std::vector<EconomyEvent> economy_events;
  std::vector<TerritoryEvent> territory_events;
  std::vector<PoliticsEvent> politics_events;
  std::vector<MilitaryEvent> military_events;
  std::vector<EspionageEvent> espionage_events;
  std::vector<MarketEvent> market_events;
  std::vector<MissionEvent> mission_events;
};

struct PlayerAffiliationResult {
  SimEvent event;
  std::string error;
  int32_t battle_id = 0;     // Non-zero when Founding HQ Takeover starts a live assault.
  int64_t eddies_spent = 0;  // Real wallet eddies consumed (seed cash + optional buyout).
  [[nodiscard]] bool Ok() const { return error.empty(); }
};

struct PlayerOrgFoundingOptions {
  std::string display_name;
  std::string ticker_override;  // Optional 2..5 uppercase chars for Corp NCSE listing.
  bool is_corporation = false;
  int32_t target_node_id = 0;   // Eligible non-HQ node to seize or buy out on founding (0 = landless).
  bool corp_hq_buyout = false;  // Corp only: pay +kCorpHqBuyoutFee for peaceful title acquisition.
  std::string tech_track_code;
  std::string visual_style_key;
  uint32_t custom_color_rgba = 0;
  std::string emblem_key;
  std::string doctrine_key;     // "street_muscle", "netrunner_cell", "chrome_syndicate", "black_ops_sec"
  int32_t player_street_cred = 0;
  int64_t player_real_eddies = 0;
};

struct PersonalLobbyResult {
  bool ok = false;
  double favor_gained = 0.0;
  double total_party_favor = 0.0;
  double remaining_daily_cap = 0.0;
  int64_t eddies_spent = 0;
  std::string error;
};

struct CapitalInjectionResult {
  bool ok = false;
  int64_t eddies_injected = 0;
  int64_t new_treasury = 0;
  int32_t bloc_standing_delta = 0;
  double bloc_satisfaction_delta = 0.0;
  int32_t rank_reputation_delta = 0;
  std::string message;
  std::string error;
};

struct WorldAssaultResult {
  bool ok = false;
  int32_t battle_id = 0;
  AttackCheckReason attack_check = AttackCheckReason::Allowed;
  std::string error;
};

struct GarrisonCasualtyResult {
  bool ok = false;
  int32_t battle_id = 0;
  bool battle_resolved = false;
  int32_t winner_faction_id = 0;
  int32_t remaining_attackers = 0;
  int32_t remaining_defenders = 0;
  double node_strength_after = 0.0;
  std::string error;
};

struct AbandonContractResult {
  bool ok = false;
  int32_t contract_id = 0;
  int32_t faction_standing_delta = 0;
  int32_t bloc_standing_delta = 0;
  int32_t fixer_standing_delta = 0;
  int32_t rank_reputation_delta = 0;
  double performance_delta = 0.0;
  double bloc_satisfaction_delta = 0.0;
  int32_t fixer_lockout_until_seconds = 0;
  std::string message;
  std::string error;
  std::vector<MissionEvent> events;
};

class WorldSimEngine {
 public:
  explicit WorldSimEngine(WorldSimDefs defs);

  [[nodiscard]] const EconomyEngine& Economy() const { return economy_; }
  [[nodiscard]] const TerritoryEngine& Territory() const { return territory_; }
  [[nodiscard]] const PoliticsEngine& Politics() const { return politics_; }
  [[nodiscard]] const MilitaryEngine& Military() const { return military_; }
  [[nodiscard]] const EspionageEngine& Espionage() const { return espionage_; }
  [[nodiscard]] const MarketEngine& Market() const { return market_; }
  [[nodiscard]] const FactionAiEngine& Ai() const { return ai_; }
  [[nodiscard]] const std::vector<HustleSiteDef>& HustleSites() const { return hustle_sites_; }
  [[nodiscard]] const HustleSiteDef* FindHustleSite(int32_t site_id) const;

  // Creates a fully synchronized day-0 WorldSimState from defs, initial factions, blocs,
  // relations, starting tech, and optional garrison anchors (to seed lore bosses).
  [[nodiscard]] WorldSimState CreateInitialState(
      uint64_t rng_seed,
      int32_t start_game_seconds,
      std::vector<FactionPolitics> initial_factions,
      std::vector<BlocRuntime> initial_blocs,
      std::vector<PairRelationState> initial_relations,
      const std::unordered_map<int32_t, FactionTechTiers>& starting_tech,
      const std::vector<GarrisonNodeAnchors>& garrison_anchors = {},
      std::vector<PactRecord> initial_pacts = {}) const;

  // Single authoritative time step across Hourly (:00), CityHallOpen (06:00),
  // Daily (09:30), and Weekly (every 7th 09:30), routing cross-pillar events cleanly.
  WorldSimStepResult AdvanceTime(
      WorldSimState& state,
      int32_t current_game_seconds,
      int32_t max_catchup_hours = kDefaultMaxCatchupHours) const;

  [[nodiscard]] static constexpr int32_t PlayerOrgFoundingFee(bool is_corporation) {
    return is_corporation ? 250000 : 100000;
  }
  [[nodiscard]] static constexpr int32_t PlayerOrgMinStreetCred(bool is_corporation) {
    return is_corporation ? kMinCorpStreetCred : kMinGangStreetCred;
  }

  // A landless seeded faction must recover a node before it can recruit V.
  [[nodiscard]] static bool IsFactionJoinable(const WorldSimState& state, int32_t faction_id);
  [[nodiscard]] PlayerAffiliationResult JoinFaction(
      WorldSimState& state, int32_t faction_id, int32_t game_seconds) const;
  [[nodiscard]] PlayerAffiliationResult LeaveFaction(
      WorldSimState& state, int32_t game_seconds) const;
  [[nodiscard]] PlayerAffiliationResult FoundPlayerOrg(
      WorldSimState& state,
      std::string display_name,
      bool is_corporation,
      int32_t home_node_id,
      std::string_view tech_track_code,
      int32_t game_seconds,
      int64_t player_real_eddies) const;
  [[nodiscard]] PlayerAffiliationResult FoundPlayerOrgWithOptions(
      WorldSimState& state,
      const PlayerOrgFoundingOptions& opts,
      int32_t game_seconds,
      WorldSimStepResult* out_events = nullptr) const;
  [[nodiscard]] bool CustomizePlayerOrgIdentity(
      WorldSimState& state,
      std::string_view visual_style_key,
      uint32_t custom_color_rgba,
      std::string_view emblem_key,
      std::string& out_error) const;
  [[nodiscard]] PersonalLobbyResult PersonalLobbyCityHall(
      WorldSimState& state,
      CityParty party,
      int64_t eddies_amount,
      int64_t player_real_eddies,
      int32_t game_seconds) const;
  [[nodiscard]] CapitalInjectionResult InjectPersonalCapital(
      WorldSimState& state,
      int64_t eddies_amount,
      int64_t player_real_eddies,
      int32_t game_seconds,
      WorldSimStepResult* out_events = nullptr) const;
  [[nodiscard]] PlayerAffiliationResult SecedePlayerBloc(
      WorldSimState& state,
      const PlayerOrgFoundingOptions& opts,
      int32_t game_seconds,
      WorldSimStepResult* out_events = nullptr) const;
  // Ensures Captain (SubLeader) V is bound to a concrete internal bloc.
  static int32_t ResolvePlayerLedBlocId(const WorldSimState& state);
  static bool IsValidDoctrineKey(std::string_view key);
  static bool IsValidEmblemKey(std::string_view key);

  // --- Coordinated Cross-Pillar Commands ---
  WorldAssaultResult LaunchNodeAssault(
      WorldSimState& state,
      int32_t attacker_faction_id,
      int32_t attacker_bloc_id,
      int32_t target_node_id,
      int32_t requested_troops,
      int32_t game_seconds,
      WorldSimStepResult& out_events,
      bool player_ordered = false) const;

  // The live caller reports each death once. Slot, rank and killer side identify
  // the incident for the caller. Named-person lifecycle remains in PersonLedger.
  GarrisonCasualtyResult RecordGarrisonCasualty(
      WorldSimState& state,
      const GarrisonCasualtyReport& report,
      WorldSimStepResult& out_events) const;

  bool AbortBattle(
      WorldSimState& state,
      int32_t battle_id,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  ClaimFilingResult FileNodeClaim(
      WorldSimState& state,
      int32_t faction_id,
      int32_t node_id,
      int32_t game_seconds) const;

  PoliticsActionResult SetElectionEndorsement(
      WorldSimState& state,
      int32_t faction_id,
      CityParty party,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  PoliticsActionResult DonateToCampaign(
      WorldSimState& state,
      int32_t faction_id,
      CityParty party,
      int64_t eddies_spent,
      double influence_spent,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  PoliticsActionResult MobilizeDistrictVoters(
      WorldSimState& state,
      int32_t faction_id,
      int32_t sub_district_id,
      CityParty party,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  PoliticsActionResult EnactCityPolicyByLobby(
      WorldSimState& state,
      int32_t faction_id,
      const std::string& policy_code,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  PoliticsActionResult RepealCityPolicyByLobby(
      WorldSimState& state,
      int32_t faction_id,
      const std::string& policy_code,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  PeaceSettlementPlan SettleWarPeace(
      WorldSimState& state,
      int32_t war_id,
      int32_t winner_faction_id,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  // ISS-14 diplomacy actions. The WorldSim layer prices and moves goodwill offers
  // (political influence and faction-treasury eddies) while the Politics engine
  // owns acceptance and the resulting pact/war state.
  DiplomacyActionResult ProposeNonAggressionPact(
      WorldSimState& state,
      int32_t proposer_faction_id,
      int32_t target_faction_id,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  DiplomacyActionResult ProposePeace(
      WorldSimState& state,
      int32_t proposer_faction_id,
      int32_t target_faction_id,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  DiplomacyActionResult ProposeAlliance(
      WorldSimState& state,
      int32_t proposer_faction_id,
      int32_t target_faction_id,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  LaunchOpResult LaunchCovertOp(
      WorldSimState& state,
      const CovertOpRequest& req,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  bool ResolveInWorldCovertOp(
      WorldSimState& state,
      int32_t op_id,
      bool succeeded,
      bool discovered,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  // V trades with real inventory eddies: player orders validate against player_wallet_eddies
  // (read from the game just before the call) and the caller must apply the returned cash_delta
  // to that wallet. Faction orders trade against the faction treasury.
  PlaceOrderResult PlaceMarketOrder(
      WorldSimState& state,
      int32_t trader_id,
      const std::string& symbol,
      OrderSide side,
      int32_t shares,
      int32_t game_seconds,
      WorldSimStepResult& out_events,
      int64_t player_wallet_eddies = 0) const;

  // Returns and clears the asynchronous player market credits for transfer into V's wallet.
  int64_t DrainPlayerMarketSettlement(WorldSimState& state) const;

  [[nodiscard]] bool IsMarketTraderEligible(const WorldSimState& state, int32_t trader_id) const;

  ContractActionResult AcceptContract(
      WorldSimState& state,
      int32_t contract_id,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  ContractActionResult CompleteContract(
      WorldSimState& state,
      int32_t contract_id,
      bool succeeded,
      bool discovered,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  AbandonContractResult AbandonContract(
      WorldSimState& state,
      int32_t contract_id,
      int32_t game_seconds,
      WorldSimStepResult* out_events = nullptr) const;

  // P-06: Drains criminal gang reserve manpower after an open-world hustle bounty encounter.
  int32_t RecordHustleAttrition(
      WorldSimState& state,
      int32_t faction_id,
      int32_t kills,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  // Shared with Hub diplomacy, which calls the politics engine directly.
  static void QueuePoliticsNotice(WorldSimState& state, const PoliticsEvent& event);

  // --- C6 Special Tech Tree Commands ---
  SpecialTechActionResult AssignPlayerSpecialTechTrack(
      WorldSimState& state,
      int32_t faction_id,
      std::string_view track_code) const;

  bool SetResearchFocusSpecial(
      WorldSimState& state,
      int32_t faction_id,
      bool focus_special) const;

  SpecialTechActionResult FundNextSpecialTechTier(
      WorldSimState& state,
      int32_t faction_id,
      int32_t game_seconds,
      WorldSimStepResult& out_events) const;

  // Merged faction modifiers (archetype + policies + mayor + unlocked Special Tech tiers).
  [[nodiscard]] std::vector<ModifierEntry> BuildCombinedFactionModifiers(
      const WorldSimState& state,
      int32_t faction_id) const;

  // Read-only context builders exposed for UI/AI inspection and tests.
  [[nodiscard]] EconomyExternalContext BuildEconomyContext(const WorldSimState& state) const;
  [[nodiscard]] TerritoryExternalContext BuildTerritoryContext(const WorldSimState& state) const;
  [[nodiscard]] PoliticsExternalContext BuildPoliticsContext(const WorldSimState& state) const;
  [[nodiscard]] MilitaryExternalContext BuildMilitaryContext(const WorldSimState& state) const;
  [[nodiscard]] EspionageExternalContext BuildEspionageContext(const WorldSimState& state) const;
  [[nodiscard]] MarketExternalContext BuildMarketContext(const WorldSimState& state) const;
  [[nodiscard]] FactionAiWorldSnapshot BuildFactionAiSnapshot(const WorldSimState& state) const;

 private:
  void SyncNodeStatesToEconomy(WorldSimState& state) const;
  // Day 0: initial postures, staggered campaigns, live prep ops and a populated mission board.
  void SeedInitialWorldActivity(WorldSimState& state, int32_t game_seconds) const;
  void SyncActiveManpowerToEconomy(WorldSimState& state, const MilitaryExternalContext& mctx) const;

  void AwardPlayerReputation(
      WorldSimState& state, int32_t faction_id, int32_t points, int32_t game_seconds,
      WorldSimStepResult& out) const;

  void CheckPlayerOrgOrganicSubBlocs(
      WorldSimState& state, int32_t faction_id, int32_t game_seconds,
      WorldSimStepResult& out) const;

  void RouteEconomyEvents(
      WorldSimState& state,
      const std::vector<EconomyEvent>& events,
      WorldSimStepResult& out) const;

  void RouteTerritoryEvents(
      WorldSimState& state,
      const std::vector<TerritoryEvent>& events,
      const EconomyExternalContext& ectx,
      WorldSimStepResult& out) const;

  void RouteMilitaryEvents(
      WorldSimState& state,
      const std::vector<MilitaryEvent>& events,
      const EconomyExternalContext& ectx,
      WorldSimStepResult& out,
      bool use_defender_survivor_strength = true) const;

  void RoutePoliticsEvents(
      WorldSimState& state,
      const std::vector<PoliticsEvent>& events,
      WorldSimStepResult& out) const;

  void RouteEspionageEvents(
      WorldSimState& state,
      const std::vector<EspionageEvent>& events,
      WorldSimStepResult& out) const;

  // player_cash_settled_by_caller: the player's cash for these events is applied to the real
  // wallet by the caller (synchronous orders); otherwise it accrues to the settlement ledger.
  void RouteMarketEvents(
      WorldSimState& state,
      const std::vector<MarketEvent>& events,
      WorldSimStepResult& out,
      bool player_cash_settled_by_caller = false) const;

  void RouteMissionEvents(
      WorldSimState& state,
      const std::vector<MissionEvent>& events,
      WorldSimStepResult& out) const;

  void ExecuteAiIntents(
      WorldSimState& state,
      const std::vector<AiActionIntent>& intents,
      int32_t game_seconds,
      WorldSimStepResult& out) const;

  const int32_t highest_world_faction_id_;
  std::vector<HustleSiteDef> hustle_sites_;
  EconomyEngine economy_;
  TerritoryEngine territory_;
  PoliticsEngine politics_;
  MilitaryEngine military_;
  EspionageEngine espionage_;
  MarketEngine market_;
  FactionAiEngine ai_;
};

} // namespace neon::sim
