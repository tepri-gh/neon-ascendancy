#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace neon::sim {

// Pure C++20 Street Racing Engine.
// Zero OS, SQLite, RED4ext, or engine dependencies.
// Owns track catalog loading (from data/racing/tracks.json or embedded catalog),
// staggered start-grid generation, race phase state machine, swept checkpoint
// sequencing, real-time position ranking, curvature-aware rival speed planning,
// wrong-way / off-track recovery detection, payout calculation, and personal
// best record tracking.

inline constexpr float kRacePromptRadiusM = 20.0f;
inline constexpr float kRaceStagingMinSec = 1.5f;
inline constexpr float kRaceStagingMaxSec = 4.5f;
inline constexpr float kRaceCountdownDurationSec = 3.0f;
inline constexpr float kRaceGoBannerDurationSec = 1.5f;
inline constexpr float kRaceMaxOutOfVehicleSec = 15.0f;
inline constexpr float kRaceOffTrackWarnDistM = 55.0f;
inline constexpr float kRaceOffTrackRecoverSec = 5.0f;
inline constexpr float kRaceWrongWayTriggerSec = 1.5f;
inline constexpr double kRaceGridFirstAheadM = kRacePromptRadiusM + 6.0;
inline constexpr double kRaceGridRowSpacingM = 7.5;
inline constexpr double kRaceGridLateralOffsetM = 1.25;
inline constexpr int32_t kRaceMaxRivals = 4;

enum class RaceMode : uint8_t { Circuit, Sprint, Duel, DeathRace };
enum class RaceTurn : uint8_t { Straight, Left, Right, HardLeft, HardRight, Hairpin };
struct RaceTurnGuidance {
  RaceTurn turn = RaceTurn::Straight;
  double distance_m = 0.0;
};
[[nodiscard]] const char* RaceModeName(RaceMode mode);
[[nodiscard]] const char* RaceTurnName(RaceTurn turn);

enum class RacePhase : uint8_t {
  Idle = 0,
  Staging = 1,
  Countdown = 2,
  Racing = 3,
  Finished = 4,
  Aborted = 5,
};

struct RacePoint {
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
};

struct RacePose {
  RacePoint pos;
  double yaw_deg = 0.0;
};

struct RaceRouteNode {
  int32_t node_id = 0;
  RacePoint pos;
  double yaw_deg = 0.0;
  float speed_mps = 74.0f;
  double dist_m = 0.0;
};

struct RaceCheckpoint {
  size_t route_idx = 0;
  RacePoint pos;
  float radius_m = 18.0f;
};

struct RivalProfile {
  std::string name;
  std::string faction;
  std::string vehicle_record;
  std::string driver_record;
  float base_speed_mps = 60.0f;
  std::string gunner_record;
  std::string car_name;
  float corner_skill = 0.90f;
};

struct RaceTrackDef {
  std::string id;
  std::string name;
  std::string district;
  std::string description;
  RaceMode mode = RaceMode::Sprint;
  int32_t laps = 1;
  int32_t checkpoints_per_lap = 0;
  bool is_loop = false;
  int32_t entry_fee = 2500;
  double total_length_m = 0.0;
  int32_t street_cred_first = 500;
  int32_t street_cred_second = 250;
  int32_t street_cred_third = 125;
  std::vector<RivalProfile> rivals;
  std::vector<RaceRouteNode> route_nodes;
  std::vector<RaceCheckpoint> checkpoints;
};

struct PersonalBestRecord {
  float best_time_sec = 0.0f;
  int32_t best_place = 0;
  int32_t wins = 0;
  int32_t races_completed = 0;
};

struct RaceRivalState {
  int32_t index = 0;
  RivalProfile profile;
  RacePose grid_pose;

  // Live vehicle telemetry
  RacePoint live_pos;
  RacePoint prev_pos;
  bool has_live_pos = false;
  bool has_previous_sample = false;
  bool vehicle_ready = false;
  bool retired = false;
  bool wrecked = false;

  int32_t checkpoint_index = 0;  // Next checkpoint to pass [0..checkpoint_count]
  double dist_to_next_cp_m = 0.0;
  size_t route_idx = 0;
  double route_dist_m = 0.0;
  bool finished = false;
  float finish_time_sec = 0.0f;
  int32_t live_position = 1;

  // Planned autonomous driving target (corner-aware lookahead along route_nodes)
  RacePoint lookahead_pos;
  float lookahead_speed_mps = 60.0f;
  float lookahead_min_speed_mps = 0.0f;
  bool clear_traffic = false;
};

struct RaceFinishSummary {
  bool valid = false;
  bool finished = false;
  bool aborted = false;
  int32_t track_index = -1;
  int32_t finish_place = 0;
  int32_t total_racers = 0;
  float elapsed_sec = 0.0f;
  int32_t entry_fee = 0;
  int32_t payout_eddies = 0;
  int32_t takedowns = 0;
  int32_t street_cred_xp = 0;
  bool new_personal_best = false;
  float personal_best_sec = 0.0f;
  std::string abort_reason;
};

struct RaceStepEvents {
  bool grid_failed = false;
  bool entered_countdown = false;
  bool countdown_beep = false;
  int32_t countdown_number = 0;  // 3, 2, 1 when countdown_beep is true
  bool race_started = false;
  bool player_passed_checkpoint = false;
  int32_t checkpoint_just_passed = -1;
  bool player_finished = false;
  bool race_aborted = false;
  bool recovery_requested = false;
};

[[nodiscard]] const char* RacePhaseName(RacePhase phase);

// Canonical payout formula (single source of truth):
//   1st = 3.5x entry_fee, 2nd = 1.5x entry_fee, 3rd = 1.0x entry_fee (refund), 4th+ = 0.
[[nodiscard]] int32_t ComputeRacePayout(int32_t entry_fee, int32_t finish_place);

[[nodiscard]] int32_t ComputeRacePayout(const RaceTrackDef& track, int32_t finish_place);

// Canonical Street Cred reward for finish_place (1..5; 0 on DNF/abort).
[[nodiscard]] int32_t ComputeRaceStreetCred(const RaceTrackDef& track, int32_t finish_place);

// Formats elapsed seconds as MM:SS.t (e.g. "01:42.3").
[[nodiscard]] std::string FormatRaceTime(float elapsed_sec);

// Formats ordinal rank ("1ST", "2ND", "3RD", "4TH", "5TH").
[[nodiscard]] std::string FormatOrdinalPlace(int32_t place);

class StreetRacingEngine {
 public:
  // Replaces the catalog only after validating every track in the JSON.
  bool LoadTracksFromJson(std::string_view json_text, std::string* out_err = nullptr);
  // Loads the embedded catalog compiled from data/racing/tracks.json.
  bool LoadEmbeddedTracks(std::string* out_err = nullptr);
  // Replaces tracks directly (primarily for deterministic unit tests).
  void SetTracks(std::vector<RaceTrackDef> tracks);

  [[nodiscard]] const std::vector<RaceTrackDef>& Tracks() const { return tracks_; }
  [[nodiscard]] int32_t TrackCount() const { return static_cast<int32_t>(tracks_.size()); }
  [[nodiscard]] const RaceTrackDef* FindTrack(int32_t track_index) const;
  [[nodiscard]] int32_t FindTrackIndexById(std::string_view track_id) const;

  // Returns track index whose start line is closest to (x, y, z) within max_radius_m, or -1.
  [[nodiscard]] int32_t FindNearestStartTrack(
      double x,
      double y,
      double z,
      double max_radius_m = kRacePromptRadiusM) const;

  // Starts staging a race on track_index. Validates idle state and player wallet >= entry_fee.
  // Returns entry fee deducted (> 0) on success, or 0 if refused (sets out_reason if provided).
  int32_t StartRace(
      int32_t track_index,
      int64_t player_wallet_eddies,
      std::string* out_reason = nullptr);

  // Feeds a rival's live vehicle telemetry before Step().
  void UpdateRivalTelemetry(
      int32_t rival_index,
      double x,
      double y,
      double z,
      bool vehicle_ready,
      bool alive);

  // Advances the active race by dt_sec with V's live position & vehicle state.
  RaceStepEvents Step(
      float dt_sec,
      double player_x,
      double player_y,
      double player_z,
      bool player_in_vehicle);

  // Discard the swept segment across a recovery teleport or a remount.
  void ResetPlayerSample();
  void RestoreBestTime(int32_t track_index, float seconds);

  // Aborts an active race cleanly (no payout, entry fee forfeited).
  bool AbortRace(std::string_view reason);

  // Transitions from Finished / Aborted (or any state) back to Idle.
  void ResetToIdle();

  // Clears active race and personal best records (for new playthrough / session reset).
  void ClearSessionState();

  [[nodiscard]] RacePhase Phase() const { return phase_; }
  [[nodiscard]] bool IsActive() const {
    return phase_ == RacePhase::Staging || phase_ == RacePhase::Countdown ||
           phase_ == RacePhase::Racing;
  }
  [[nodiscard]] int32_t ActiveTrackIndex() const { return active_track_idx_; }
  [[nodiscard]] const RaceTrackDef* ActiveTrack() const { return FindTrack(active_track_idx_); }
  [[nodiscard]] float ElapsedSec() const { return elapsed_sec_; }
  [[nodiscard]] float CountdownSec() const { return countdown_sec_; }
  [[nodiscard]] float GoBannerRemainingSec() const { return go_banner_sec_; }
  [[nodiscard]] int32_t PlayerCheckpointIndex() const { return player_cp_idx_; }
  [[nodiscard]] int32_t TotalCheckpoints() const;
  [[nodiscard]] int32_t PlayerPosition() const { return player_position_; }
  [[nodiscard]] int32_t TotalRacers() const { return 1 + static_cast<int32_t>(rivals_.size()); }
  [[nodiscard]] double PlayerDistanceToNextCp() const { return player_dist_to_next_cp_m_; }
  [[nodiscard]] bool IsWrongWay() const { return wrong_way_; }
  [[nodiscard]] bool IsOffTrack() const { return off_track_warning_; }
  [[nodiscard]] double OffTrackDistanceM() const { return off_track_dist_m_; }
  [[nodiscard]] float OutOfVehicleRemainingSec() const;
  [[nodiscard]] RacePose GetPlayerRecoveryPose() const;
  [[nodiscard]] RacePoint PlayerGuidePoint() const;
  [[nodiscard]] RacePoint CheckpointPoint(int32_t offset = 0) const;
  [[nodiscard]] RaceTurnGuidance TurnGuidance() const;
  [[nodiscard]] RaceTurn UpcomingTurn() const { return TurnGuidance().turn; }
  [[nodiscard]] double UpcomingTurnDistanceM() const { return TurnGuidance().distance_m; }
  [[nodiscard]] const std::string& LastCompletedEvent() const { return last_completed_event_; }
  [[nodiscard]] uint32_t CompletedEventSequence() const { return completed_event_sequence_; }
  [[nodiscard]] int32_t PlayerLap() const;
  [[nodiscard]] int32_t Takedowns() const;
  void RecordRivalWreck(int32_t rival_index);

  [[nodiscard]] const std::vector<RaceRivalState>& Rivals() const { return rivals_; }
  [[nodiscard]] const RaceRivalState* FindRival(int32_t rival_index) const;
  [[nodiscard]] const RaceFinishSummary& LastFinishSummary() const { return finish_summary_; }
  [[nodiscard]] PersonalBestRecord GetPersonalBest(std::string_view track_id) const;

 private:
  static double Dist2D(const RacePoint& a, const RacePoint& b);
  static double Dist3D(const RacePoint& a, const RacePoint& b);
  static RacePose SampleRoutePose(const std::vector<RaceRouteNode>& nodes, double dist_m);
  static RacePose ComputeStaggeredGridPose(
      const std::vector<RaceRouteNode>& nodes,
      int32_t rival_index);
  static std::optional<double> CheckpointHit(
      const RacePoint& prev_pos,
      const RacePoint& cur_pos,
      bool has_prev,
      const RaceCheckpoint& cp,
      float dt);

  void UpdateRivalLookahead(const RaceTrackDef& track, RaceRivalState& r);
  void RecomputeRankings();
  void FinishPlayerRace(const RaceTrackDef& track, float finish_time);

  std::vector<RaceTrackDef> tracks_;
  std::unordered_map<std::string, PersonalBestRecord> personal_bests_;

  RacePhase phase_ = RacePhase::Idle;
  int32_t active_track_idx_ = -1;
  float staging_sec_ = 0.0f;
  float countdown_sec_ = 0.0f;
  int32_t last_countdown_int_ = 0;
  float go_banner_sec_ = 0.0f;
  float elapsed_sec_ = 0.0f;

  // Player live telemetry
  RacePoint player_pos_;
  RacePoint player_prev_pos_;
  bool has_player_pos_ = false;
  int32_t player_cp_idx_ = 0;
  double player_dist_to_next_cp_m_ = 0.0;
  size_t player_route_idx_ = 0;
  double player_route_dist_m_ = 0.0;
  int32_t player_position_ = 1;
  bool player_finished_ = false;
  float player_finish_time_sec_ = 0.0f;

  // Warnings & recovery
  float wrong_way_sec_ = 0.0f;
  bool wrong_way_ = false;
  double off_track_dist_m_ = 0.0;
  float off_track_sec_ = 0.0f;
  bool off_track_warning_ = false;
  float out_of_vehicle_sec_ = 0.0f;

  std::vector<RaceRivalState> rivals_;
  RaceFinishSummary finish_summary_;
  std::string last_completed_event_;
  uint32_t completed_event_sequence_ = 0;
};

}  // namespace neon::sim
