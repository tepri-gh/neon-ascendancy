#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "bounty_plan.hpp"
#include "comms.hpp"
#include "garrison.hpp"
#include "sim.hpp"
#include "world_sim.hpp"

struct sqlite3;

namespace neon::store {

struct WorldFaction {
  int32_t faction_id = 0;
  std::string code;
  std::string display_name;
  std::string category;
  uint32_t color_rgba_packed = 0xCCCCCCFFU;
};

struct WorldDistrict {
  int32_t district_id = 0;
  std::string code;
  std::string display_name;
  std::string kind;
  double bbox_min_x = 0.0;
  double bbox_min_y = 0.0;
  double bbox_max_x = 0.0;
  double bbox_max_y = 0.0;
};

struct WorldControlCenter {
  int32_t control_center_id = 0;
  int32_t sub_territory_id = 0;
  std::string code;
  std::string display_name;
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
  double capture_radius_m = 40.0;
};

struct WorldFactionHq {
  int32_t faction_id = 0;
  std::string code;
  std::string display_name;
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
};

struct WorldSubTerritory {
  int32_t sub_territory_id = 0;
  int32_t district_id = 0;
  std::string code;
  std::string display_name;
  std::string gamedata_subdistrict;
  std::string owner_kind;
  int32_t initial_owner_faction_id = 0;
  int32_t base_income_per_cycle = 0;
  int32_t defense_rating = 0;
  double centroid_x = 0.0;
  double centroid_y = 0.0;
  double centroid_z = 0.0;
};

struct WorldRoadChunk {
  int32_t chunk_id = 0;
  int32_t district_id = 0;
  int32_t grid_x = 0;
  int32_t grid_y = 0;
  int32_t grid_z = 0;
  int32_t lane_count = 0;
  bool navmesh_ready = false;
};

struct WorldRoadNode {
  int32_t node_id = 0;
  int32_t chunk_id = 0;
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
  int32_t lane = 0;
};

struct RoadPathWaypoint {
  int32_t node_id = 0;
  int32_t chunk_id = 0;
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
  float speed_kph = 54.0f;
  bool is_tunnel = false;
};

struct RoadPathResult {
  bool found = false;
  double total_length_m = 0.0;
  double estimated_seconds = 0.0;
  std::vector<RoadPathWaypoint> waypoints;
};

struct UpstreamRoadAnchor {
  int32_t road_node_id = 0;
  int32_t chunk_id = 0;
  sim::GarrisonPoint pos;
  double yaw_deg = 0.0;
  double road_dist_m = 0.0;
  double crow_dist_m = 0.0;
  bool clean_lane = false;
};

struct RoadLanePose {
  int32_t road_node_id = 0;
  sim::GarrisonPoint pos;
  double yaw_deg = 0.0;
};

// Read-only static world.db loader with O(1) boot-loaded level-0 grid lookup.
class WorldDb {
 public:
  WorldDb() = default;
  ~WorldDb();

  WorldDb(const WorldDb&) = delete;
  WorldDb& operator=(const WorldDb&) = delete;

  bool Open(const std::string& path, bool immutable, std::string& err);
  void Close();

  [[nodiscard]] bool IsOpen() const { return db_ != nullptr; }
  [[nodiscard]] const std::string& ContentHash() const { return content_hash_; }
  [[nodiscard]] double CellSizeMeters() const { return cell_size_m_; }
  [[nodiscard]] const std::vector<WorldFaction>& Factions() const { return factions_; }
  [[nodiscard]] const std::vector<WorldDistrict>& Districts() const { return districts_; }
  [[nodiscard]] const std::vector<WorldSubTerritory>& SubTerritories() const { return sub_territories_; }
  // Active control centers only; dormant rows (is_active = 0) are never loaded.
  [[nodiscard]] const std::vector<WorldControlCenter>& ControlCenters() const { return control_centers_; }
  [[nodiscard]] const std::vector<WorldFactionHq>& FactionHeadquarters() const { return faction_hqs_; }
  // Only sub-territories with an active control center enter the sim.
  [[nodiscard]] std::vector<sim::TerritoryDef> BuildTerritoryDefs() const;

  // O(1) RAM metadata lookups: zero SQL queries on hot path.
  [[nodiscard]] const WorldFaction* FindFaction(int32_t faction_id) const;
  [[nodiscard]] const WorldDistrict* FindDistrict(int32_t district_id) const;
  [[nodiscard]] const WorldSubTerritory* FindSubTerritory(int32_t sub_territory_id) const;
  [[nodiscard]] const WorldControlCenter* FindControlCenterBySubTerritory(int32_t sub_territory_id) const;

  // O(1) RAM spatial lookup: zero SQL queries on hot path.
  [[nodiscard]] int32_t LookupSubTerritoryAt(double x, double y) const;
  [[nodiscard]] int32_t FindNearestSubTerritory(double x, double y) const;
  [[nodiscard]] int32_t FindNearestRivalSubTerritory(
      double x,
      double y,
      int32_t exclude_faction_id,
      const std::vector<sim::TerritoryRuntime>& territories) const;

  // 2D R-Tree prefilter + 3D distance check in C++.
  [[nodiscard]] std::vector<int32_t> QuerySpawnPointsNear(
      double x, double y, double z, double radius_m) const;

  // Lazy-loaded drivable road graph & sub-millisecond A* routing.
  // Loaded on first road query so WorldDb::Open() stays ~1 ms during world attach.
  [[nodiscard]] const std::vector<WorldRoadChunk>& RoadChunks() const;
  [[nodiscard]] const std::vector<WorldRoadNode>& RoadNodes() const;
  [[nodiscard]] size_t RoadEdgeCount() const;
  [[nodiscard]] double RoadChunkSizeXY() const { return road_chunk_xy_m_; }
  [[nodiscard]] const WorldRoadChunk* FindRoadChunk(int32_t chunk_id) const;
  [[nodiscard]] const WorldRoadNode* FindRoadNode(int32_t node_id) const;
  [[nodiscard]] std::vector<int32_t> QueryRoadChunksNear(
      double x, double y, double radius_m) const;
  [[nodiscard]] int32_t FindNearestRoadNode(
      double x, double y, double z, double max_radius_m = 750.0) const;
  [[nodiscard]] RoadPathResult FindRoadPath(
      int32_t start_node_id, int32_t goal_node_id) const;
  [[nodiscard]] RoadPathResult FindRoadPathBetween(
      double from_x, double from_y, double from_z,
      double to_x, double to_y, double to_z,
      double snap_radius_m = 750.0) const;
  [[nodiscard]] sim::GarrisonRoadStop ResolveNodeRoadStop(int32_t node_id) const;
  [[nodiscard]] RoadPathResult FindRoadPathBetweenNodes(
      int32_t origin_node_id, int32_t dest_node_id) const;
  [[nodiscard]] std::vector<UpstreamRoadAnchor> FindUpstreamRoadAnchors(
      int32_t goal_road_node_id,
      double min_road_dist_m,
      double max_road_dist_m,
      double min_crow_dist_m,
      int32_t max_results = 24) const;
  [[nodiscard]] std::vector<RoadLanePose> SampleUpstreamRoadPositions(
      int32_t anchor_road_node_id,
      int32_t count,
      double spacing_m = 12.0) const;

  // Lazy-loaded dynamic garrison node anchors & per-faction starting tech tiers.
  // Loaded on first garrison/tech query so WorldDb::Open() stays ~1 ms during world attach.
  [[nodiscard]] const std::vector<sim::GarrisonNodeAnchors>& GarrisonNodes() const;
  [[nodiscard]] const sim::GarrisonNodeAnchors* FindGarrisonNode(int32_t node_id) const;
  [[nodiscard]] const sim::GarrisonNodeAnchors* FindGarrisonNodeByCode(const std::string& code) const;
  [[nodiscard]] sim::FactionTechTiers GetFactionStartingTech(int32_t faction_id) const;

  // Lazy-loaded eligible non-node scanner_hustle sites for NCPD Criminal Bounties (P-06).
  // Read-only from existing world_sites / site_spots / site_patrols / site_suitabilities tables.
  [[nodiscard]] const std::vector<sim::HustleSiteDef>& EligibleHustleSites() const;
  [[nodiscard]] const sim::HustleSiteDef* FindHustleSite(int32_t site_id) const;

  // Lazy-loaded world_v3 simulation tables (node links, revenue streams, tickers, tunables).
  [[nodiscard]] const std::vector<sim::NodeLinkDef>& TerritoryNodeLinks() const;
  [[nodiscard]] const std::vector<sim::RevenueStreamDef>& RevenueStreams() const;
  [[nodiscard]] const std::vector<sim::MarketTicker>& MarketTickerSeeds() const;
  [[nodiscard]] std::string PillarTunablesJson(const std::string& pillar) const;
  [[nodiscard]] const sim::SpecialTechDefs& SpecialTechDefs() const;

  // Lazy-loaded Living Night City cultural comms presets from world.db.
  [[nodiscard]] const std::vector<sim::CommsPreset>& CommsPresets() const;

  // Builds full 7-pillar WorldSimDefs & Day-0 WorldSimState directly from world.db v3.
  [[nodiscard]] sim::WorldSimDefs BuildWorldSimDefs() const;
  [[nodiscard]] sim::WorldSimState BuildInitialWorldSimState(
      const sim::WorldSimEngine& engine,
      uint64_t rng_seed,
      int32_t start_game_seconds) const;

  [[nodiscard]] static uint32_t ParseHexColorRgba(const std::string& hex);

 private:
  struct CompactRoadEdge {
    uint32_t to_idx = 0;
    float length_m = 0.0f;
    float travel_sec = 0.0f;
    float speed_kph = 54.0f;
    uint8_t is_tunnel = 0;
  };

  static uint64_t PackCellKey(int32_t cx, int32_t cy);
  void EnsureRoadsLoaded() const;
  void EnsureGarrisonsLoaded() const;
  void EnsureHustlesLoaded() const;
  void EnsureSimV3Loaded() const;
  void EnsureCommsLoaded() const;

  sqlite3* db_ = nullptr;
  std::string content_hash_;
  double cell_size_m_ = 100.0;
  double road_chunk_xy_m_ = 200.0;
  mutable std::mutex road_load_mu_;
  mutable bool roads_loaded_ = false;
  mutable double road_max_speed_mps_ = 17.0;
  mutable std::mutex garrison_load_mu_;
  mutable bool garrisons_loaded_ = false;
  mutable std::mutex hustle_load_mu_;
  mutable bool hustles_loaded_ = false;
  mutable std::mutex sim_v3_load_mu_;
  mutable bool sim_v3_loaded_ = false;
  mutable std::mutex comms_load_mu_;
  mutable bool comms_loaded_ = false;
  mutable std::vector<sim::CommsPreset> comms_presets_;
  mutable std::vector<sim::HustleSiteDef> hustle_sites_;
  mutable std::unordered_map<int32_t, size_t> hustle_site_index_;
  mutable std::vector<sim::NodeLinkDef> territory_node_links_;
  mutable std::vector<sim::RevenueStreamDef> revenue_streams_;
  mutable std::vector<sim::MarketTicker> market_ticker_seeds_;
  mutable std::unordered_map<std::string, std::string> pillar_tunables_json_;
  mutable sim::SpecialTechDefs special_tech_defs_;
  std::vector<WorldFaction> factions_;
  std::vector<WorldDistrict> districts_;
  std::vector<WorldSubTerritory> sub_territories_;
  std::vector<WorldControlCenter> control_centers_;
  std::vector<WorldFactionHq> faction_hqs_;
  mutable std::vector<WorldRoadChunk> road_chunks_;
  mutable std::vector<WorldRoadNode> road_nodes_;
  mutable std::vector<uint32_t> road_adj_offset_;
  mutable std::vector<CompactRoadEdge> road_adj_edges_;
  mutable std::vector<uint32_t> road_rev_offset_;
  mutable std::vector<CompactRoadEdge> road_rev_edges_;
  mutable std::vector<sim::GarrisonNodeAnchors> garrison_nodes_;
  std::unordered_map<int32_t, size_t> faction_index_;
  std::unordered_map<int32_t, size_t> district_index_;
  std::unordered_map<int32_t, size_t> sub_territory_index_;
  std::unordered_map<int32_t, size_t> cc_by_st_index_;
  mutable std::unordered_map<int32_t, size_t> road_chunk_index_;
  mutable std::unordered_map<int32_t, uint32_t> road_node_index_;
  mutable std::unordered_map<uint64_t, std::vector<uint32_t>> road_nodes_by_xy_cell_;
  mutable std::unordered_map<int32_t, size_t> garrison_node_index_;
  mutable std::unordered_map<std::string, size_t> garrison_node_by_code_;
  mutable std::unordered_map<int32_t, sim::FactionTechTiers> faction_tech_start_;
  std::unordered_map<uint64_t, int32_t> cell_grid_;
};

enum class SessionStatus : uint8_t {
  Error = 0,
  Created = 1,
  Restored = 2,
  ReadOnlyFutureSchema = 3,
};

struct SessionBeginResult {
  SessionStatus status = SessionStatus::Error;
  uint32_t playthrough_id_hi = 0;
  uint32_t playthrough_id_lo = 0;
  int32_t durable_revision = 0;
  std::string warning_or_error;
};

// Durable per-playthrough dynamic SQLite store implementing the revision-watermark
// checkpoint/restore/fork protocol from docs/research/native-db-architecture.md.
class PlaythroughDb {
 public:
  static constexpr int32_t kSchemaVersion = 1;
  static constexpr int32_t kCheckpointInterval = 64;
  static constexpr uint16_t kPayloadFormatVersion = 2;

  PlaythroughDb() = default;
  ~PlaythroughDb();

  PlaythroughDb(const PlaythroughDb&) = delete;
  PlaythroughDb& operator=(const PlaythroughDb&) = delete;

  // Open or create playthrough DB, restore exact state at anchor_revision (if > 0),
  // and fork at max(db_max, anchor_revision) + 1 with a full checkpoint.
  SessionBeginResult SessionBegin(
      const std::string& db_path,
      const WorldDb& world,
      int32_t anchor_schema_version,
      uint32_t id_hi,
      uint32_t id_lo,
      int32_t anchor_revision,
      int32_t start_game_seconds,
      sim::SimState& out_state);

  // Atomically persist live state + checkpoint at next revision.
  // Returns the new durable revision (> 0) AFTER SQLite COMMIT returns, or 0 on error.
  int32_t CommitState(
      const sim::SimState& state,
      const std::vector<sim::SimEvent>& events,
      bool force_full_checkpoint,
      std::string& err);

  // Prune unpinned checkpoints if total stored payload exceeds max_bytes.
  bool PruneCheckpoints(int64_t max_bytes, std::string& err);

  bool Close(bool truncate_wal = true);

  [[nodiscard]] bool IsOpen() const { return db_ != nullptr; }
  [[nodiscard]] int32_t DurableRevision() const { return durable_revision_; }
  [[nodiscard]] bool IsReadOnlyFallback() const { return read_only_fallback_; }

  // Exposed for deterministic codec tests.
  static std::vector<uint8_t> EncodeFullSnapshot(const sim::SimState& state);
  static bool DecodeFullSnapshot(const std::vector<uint8_t>& blob, sim::SimState& out_state);

  // Full 7-pillar WorldSimState checkpointing & save-branching (playthrough_v2.sql).
  bool CommitWorldSimState(
      const sim::WorldSimState& state,
      int32_t revision,
      bool pinned,
      std::string& err);
  bool RestoreWorldSimAtRevision(
      int32_t target_rev,
      sim::WorldSimState& out_state,
      std::string& err);
  bool RestoreOrInitWorldSim(
      const WorldDb& world,
      const sim::WorldSimEngine& engine,
      int32_t anchor_revision,
      int32_t fork_revision,
      int32_t start_game_seconds,
      sim::WorldSimState& out_state,
      std::string& err);
  // Atomically bumps durable_revision_ (preserving save-branching) and commits both states.
  int32_t CommitWorldSimAdvance(
      const sim::SimState& sim_state,
      const sim::WorldSimState& world_state,
      std::string& err,
      const std::vector<sim::SimEvent>& events = {});

 private:
  int32_t CommitRevision(
      const sim::SimState& state,
      const std::vector<sim::SimEvent>& events,
      bool force_full_checkpoint,
      const sim::WorldSimState* world_state,
      std::string& err);
  bool WriteWorldSimCheckpoint(const sim::WorldSimState& state, int32_t revision, bool pinned, std::string& err);
  bool ApplyLiveTables(const sim::SimState& state, std::string& err);
  bool ApplyWorldSimLiveViews(const sim::WorldSimState& state, std::string& err);
  bool WriteCheckpointRow(
      int32_t revision,
      const char* kind,
      std::optional<int32_t> base_revision,
      const std::vector<uint8_t>& payload,
      int32_t row_count,
      bool pinned,
      std::string& err);
  bool RestoreAtRevision(int32_t target_rev, sim::SimState& out_state, std::string& err);
  int32_t MaxCheckpointRevision() const;

  sqlite3* db_ = nullptr;
  uint32_t id_hi_ = 0;
  uint32_t id_lo_ = 0;
  int32_t durable_revision_ = 0;
  int32_t last_full_revision_ = 0;
  bool read_only_fallback_ = false;
};

} // namespace neon::store
