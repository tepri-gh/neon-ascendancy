#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "bounty_plan.hpp"
#include "faction_ai.hpp"
#include "garrison.hpp"
#include "world_sim.hpp"

namespace neon::sim {

// Pure C++20 "Living Night City" Cultural Comms & Phone SMS Engine.
// Zero OS, SQLite, RED4ext, or game-engine dependencies.
//
// Responsibilities:
//  - Stores loaded cultural presets from world.db (10 flairs x 150 presets = 1,500).
//  - Resolves faction/fixer/bounty/race senders to canonical cultural flairs.
//  - Prevents repetition via a 64-entry ring buffer per flair.
//  - Synthesizes live {SIM_REASON} context from real WorldSimState (campaigns,
//    wars, elections, loyalty crises, bloc maneuvers, NCPD crime telemetry).
//  - Extracts real Target Dossiers (target name, chrome, weapon, squad size,
//    and deterministic NCPD felony charges matching the Kiroshi scanner).
//  - Drives a 2-beat accept (Narrative SMS + delayed Tactical Dossier) + Beat 3
//    post-job/post-race Debrief into a 50-message threaded CommsInbox.

inline constexpr size_t kCommsAntiRepeatWindow = 64;
inline constexpr size_t kCommsMaxInboxMessages = 50;

struct CommsPreset {
  std::string id;
  std::string flair;
  std::string category;
  std::string subject;
  std::string body;
  std::string signoff;
};

enum class CommsMessageKind : uint8_t {
  ContractBriefing = 0,
  TargetDossier = 1,
  ContractDebrief = 2,
  RaceBriefing = 3,
  RaceDebrief = 4,
  BountyWarrant = 5,
};

struct TargetDossier {
  std::string target_name;
  std::string target_chrome;
  std::string target_weapon;
  int32_t squad_size = 0;
  std::vector<std::string> bounty_charges;
  std::string charges_joined;
  std::string location_name;
  std::string district_name;
};

struct CommsMessage {
  int32_t message_id = 0;
  int32_t thread_id = 0;
  int32_t game_seconds = 0;
  CommsMessageKind kind = CommsMessageKind::ContractBriefing;
  int32_t contract_id = 0;
  int32_t race_id = 0;
  int32_t sender_faction_id = 0;
  uint32_t accent_rgba = 0x38D9E8FFU;
  std::string flair;
  std::string sender_name;
  std::string sender_tag;
  std::string portrait_key;
  std::string subject;
  std::string body;
  std::string signoff;
  std::string attachment_title;
  std::string attachment_body;
  bool is_read = false;
  int32_t delay_seconds = 0;
};

struct CommsContractInput {
  const DynamicContract* contract = nullptr;
  const WorldSimState* sim_state = nullptr;
  const WorldSimDefs* sim_defs = nullptr;
  const GarrisonNodeAnchors* target_node = nullptr;
  const HustleSiteDef* bounty_site = nullptr;
  const BountyEncounterPlan* bounty_plan = nullptr;
  std::string sponsor_faction_name;
  std::string sponsor_bloc_name;
  std::string target_faction_name;
  std::string district_name;
  uint32_t sender_accent_rgba = 0x38D9E8FFU;
  bool sponsor_is_player_corp = false;
  int32_t game_seconds = 0;
};

struct CommsRaceInput {
  int32_t race_id = 0;
  std::string race_name;
  std::string race_mode;      // "Circuit", "Sprint", "Duel", "Death Race"
  std::string category;       // "race_circuit" | "race_sprint" | "race_duel" | "race_death"
  std::string district_name;
  std::string rival_name;
  std::string rival_car;
  int64_t buy_in_eddies = 0;
  int64_t reward_eddies = 0;
  int32_t laps = 1;
  int32_t checkpoints = 0;
  int32_t game_seconds = 0;
};

struct CommsThreadSummary {
  int32_t thread_id = 0;
  int32_t latest_message_id = 0;
  int32_t latest_game_seconds = 0;
  int32_t contract_id = 0;
  int32_t race_id = 0;
  int32_t sender_faction_id = 0;
  uint32_t accent_rgba = 0x38D9E8FFU;
  CommsMessageKind latest_kind = CommsMessageKind::ContractBriefing;
  std::string flair;
  std::string sender_name;
  std::string sender_tag;
  std::string portrait_key;
  std::string subject;
  std::string preview;
  int32_t message_count = 0;
  int32_t unread_count = 0;
};

// Pure helpers shared between CommsEngine and NCPD Bounty Scanner sync.
[[nodiscard]] std::string ResolveCommsFlair(
    int32_t faction_id,
    FixerId fixer_id,
    ContractKind contract_kind,
    bool is_player_corp = false);

[[nodiscard]] std::string ResolveContractCommsCategory(ContractKind kind, FixerId fixer_id);

[[nodiscard]] std::string ResolveCommsPortraitKey(
    int32_t faction_id,
    FixerId fixer_id,
    ContractKind contract_kind,
    bool is_race = false);

[[nodiscard]] std::string ResolveFixerSenderName(FixerId fixer_id);

[[nodiscard]] std::string FormatEddiesComms(int64_t eddies);

// Deterministic NCPD felony charge list used by BOTH the NCPD CAD SMS and
// Kiroshi optics scanning (BountyEncounterSystem.reds) so they always match.
[[nodiscard]] std::vector<std::string> BuildDeterministicBountyCharges(
    int32_t contract_id,
    int32_t criminal_faction_id,
    BountyTier tier);

[[nodiscard]] std::string JoinBountyCharges(
    const std::vector<std::string>& charges,
    std::string_view separator = ", ");

[[nodiscard]] std::string SynthesizeSimReason(const CommsContractInput& input);

[[nodiscard]] TargetDossier BuildTargetDossier(const CommsContractInput& input);

[[nodiscard]] std::string RenderCommsTemplate(
    std::string_view templ,
    const std::unordered_map<std::string, std::string>& vars);

class CommsEngine {
 public:
  CommsEngine() = default;

  void LoadPresets(std::vector<CommsPreset> presets);
  void ResetSession();

  [[nodiscard]] size_t PresetCount() const { return presets_.size(); }
  [[nodiscard]] size_t FlairCount() const { return by_flair_cat_.size(); }

  // Emits Beat 1 (Narrative SMS / Warrant) + Beat 2 (delayed Tactical Dossier)
  // on a shared thread_id for an accepted contract. Returns the thread_id (>0).
  int32_t EmitContractAccepted(const CommsContractInput& input);

  // Emits Beat 3 (Post-Job Debrief: stealth / loud / abandon) onto the contract's
  // existing thread (or creates one if absent). Returns the new message_id (>0).
  int32_t EmitContractOutcome(
      const CommsContractInput& input,
      bool success,
      bool discovered,
      bool abandoned,
      int64_t paid_eddies);

  // Emits pre-race SMS for Circuit / Sprint / Duel / Death Race. Returns thread_id (>0).
  int32_t EmitRaceBriefing(const CommsRaceInput& input);

  // Emits post-race win / loss SMS onto the race's thread. Returns message_id (>0).
  int32_t EmitRaceOutcome(
      const CommsRaceInput& input,
      bool won,
      int32_t place,
      int64_t payout_eddies,
      int32_t takedowns);

  // Inbox & toast queries.
  [[nodiscard]] int32_t PopPendingToastMessageId();
  [[nodiscard]] int32_t PendingToastCount() const {
    return static_cast<int32_t>(pending_toasts_.size());
  }
  [[nodiscard]] int32_t UnreadCount() const;
  [[nodiscard]] int32_t MessageCount() const {
    return static_cast<int32_t>(messages_.size());
  }
  [[nodiscard]] const CommsMessage* FindMessage(int32_t message_id) const;
  [[nodiscard]] std::vector<CommsThreadSummary> ListThreads() const;
  [[nodiscard]] std::vector<const CommsMessage*> GetThreadMessages(int32_t thread_id) const;
  [[nodiscard]] int32_t FindThreadForContract(int32_t contract_id) const;
  [[nodiscard]] int32_t FindThreadForRace(int32_t race_id) const;
  bool MarkThreadRead(int32_t thread_id);
  void MarkAllRead();

 private:
  const CommsPreset* SelectPreset(
      const std::string& flair,
      const std::string& category,
      uint64_t salt);
  void RecordUsedPreset(const std::string& flair, const std::string& preset_id);
  int32_t AllocateThreadForContract(int32_t contract_id);
  int32_t AllocateThreadForRace(int32_t race_id);
  int32_t PushMessage(CommsMessage msg, bool enqueue_toast);
  void TrimInbox();

  std::vector<CommsPreset> presets_;
  // Keyed by flair -> category -> indices into presets_.
  std::unordered_map<std::string, std::unordered_map<std::string, std::vector<size_t>>> by_flair_cat_;
  // 64-entry anti-repeat ring buffer per flair.
  std::unordered_map<std::string, std::deque<std::string>> recent_by_flair_;

  std::vector<CommsMessage> messages_;
  std::deque<int32_t> pending_toasts_;
  std::unordered_map<int32_t, int32_t> contract_threads_;
  std::unordered_map<int32_t, int32_t> race_threads_;
  int32_t next_message_id_ = 1;
  int32_t next_thread_id_ = 1;
  uint64_t pick_seq_ = 1;
};

}  // namespace neon::sim
