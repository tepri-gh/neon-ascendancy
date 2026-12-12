#include "store.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <ctime>
#include <limits>
#include <queue>
#include <random>
#include <unordered_set>

#include "contract_runner.hpp"
#include "embedded_schemas.hpp"
#include "world_sim_codec.hpp"

namespace neon::store {

namespace {

constexpr uint16_t kPayloadMagic = 0x4E43; // 'NC'

uint32_t ComputeCrc32(const uint8_t* data, size_t len) {
  uint32_t crc = 0xFFFFFFFFU;
  for (size_t i = 0; i < len; ++i) {
    crc ^= static_cast<uint32_t>(data[i]);
    for (int bit = 0; bit < 8; ++bit) {
      const uint32_t mask = -(crc & 1U);
      crc = (crc >> 1U) ^ (0xEDB88320U & mask);
    }
  }
  return ~crc;
}

class BinaryWriter {
 public:
  void PutU8(uint8_t v) { buf_.push_back(v); }
  void PutU16(uint16_t v) {
    buf_.push_back(static_cast<uint8_t>(v & 0xFFU));
    buf_.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
  }
  void PutU32(uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      buf_.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFU));
    }
  }
  void PutU64(uint64_t v) {
    for (int i = 0; i < 8; ++i) {
      buf_.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFU));
    }
  }
  void PutI32(int32_t v) { PutU32(static_cast<uint32_t>(v)); }
  void PutI64(int64_t v) { PutU64(static_cast<uint64_t>(v)); }
  void PutF32(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    PutU32(bits);
  }
  void PutString(const std::string& s) {
    PutU16(static_cast<uint16_t>(std::min<size_t>(s.size(), 65535)));
    buf_.insert(buf_.end(), s.begin(), s.begin() + std::min<size_t>(s.size(), 65535));
  }
  void AppendFooterCrc() {
    const uint32_t crc = ComputeCrc32(buf_.data(), buf_.size());
    PutU32(crc);
  }
  std::vector<uint8_t> Take() { return std::move(buf_); }

 private:
  std::vector<uint8_t> buf_;
};

class BinaryReader {
 public:
  BinaryReader(const uint8_t* data, size_t len) : data_(data), len_(len) {}

  bool GetU8(uint8_t& out) {
    if (pos_ + 1 > len_) return false;
    out = data_[pos_++];
    return true;
  }
  bool GetU16(uint16_t& out) {
    if (pos_ + 2 > len_) return false;
    out = static_cast<uint16_t>(data_[pos_]) | (static_cast<uint16_t>(data_[pos_ + 1]) << 8U);
    pos_ += 2;
    return true;
  }
  bool GetU32(uint32_t& out) {
    if (pos_ + 4 > len_) return false;
    out = 0;
    for (int i = 0; i < 4; ++i) {
      out |= static_cast<uint32_t>(data_[pos_ + i]) << (i * 8);
    }
    pos_ += 4;
    return true;
  }
  bool GetU64(uint64_t& out) {
    if (pos_ + 8 > len_) return false;
    out = 0;
    for (int i = 0; i < 8; ++i) {
      out |= static_cast<uint64_t>(data_[pos_ + i]) << (i * 8);
    }
    pos_ += 8;
    return true;
  }
  bool GetI32(int32_t& out) {
    uint32_t u = 0;
    if (!GetU32(u)) return false;
    out = static_cast<int32_t>(u);
    return true;
  }
  bool GetI64(int64_t& out) {
    uint64_t u = 0;
    if (!GetU64(u)) return false;
    out = static_cast<int64_t>(u);
    return true;
  }
  bool GetF32(float& out) {
    uint32_t bits = 0;
    if (!GetU32(bits)) return false;
    std::memcpy(&out, &bits, sizeof(out));
    return true;
  }
  bool GetString(std::string& out) {
    uint16_t n = 0;
    if (!GetU16(n) || pos_ + n > len_) return false;
    out.assign(reinterpret_cast<const char*>(data_ + pos_), n);
    pos_ += n;
    return true;
  }

 private:
  const uint8_t* data_;
  size_t len_;
  size_t pos_ = 0;
};

struct StmtGuard {
  sqlite3_stmt* stmt = nullptr;
  ~StmtGuard() {
    if (stmt != nullptr) {
      sqlite3_finalize(stmt);
    }
  }
};

std::string ColText(sqlite3_stmt* stmt, int col) {
  const unsigned char* p = sqlite3_column_text(stmt, col);
  return p != nullptr ? std::string(reinterpret_cast<const char*>(p)) : std::string();
}

const char* OrgKindStr(sim::OrgKind k) {
  return k == sim::OrgKind::Corporation ? "corporation" : "gang";
}

const char* MissionKindStr(sim::MissionKind k) {
  switch (k) {
    case sim::MissionKind::Combat: return "combat";
    case sim::MissionKind::Economic: return "economic";
    case sim::MissionKind::Espionage: return "espionage";
  }
  return "combat";
}

const char* MissionStateStr(sim::MissionState s) {
  switch (s) {
    case sim::MissionState::Offered: return "offered";
    case sim::MissionState::Active: return "active";
    case sim::MissionState::Succeeded: return "succeeded";
    case sim::MissionState::Failed: return "failed";
    case sim::MissionState::Expired: return "expired";
  }
  return "offered";
}

const char* EventTypeStr(sim::SimEventType t) {
  switch (t) {
    case sim::SimEventType::OrgFounded: return "OrgFounded";
    case sim::SimEventType::MissionOffered: return "MissionOffered";
    case sim::SimEventType::MissionCompleted: return "MissionCompleted";
    case sim::SimEventType::MissionFailed: return "MissionFailed";
    case sim::SimEventType::TerritoryOwnerChanged: return "TerritoryOwnerChanged";
    case sim::SimEventType::HeatChanged: return "HeatChanged";
    case sim::SimEventType::IncomeSettled: return "IncomeSettled";
    case sim::SimEventType::CycleElapsed: return "CycleElapsed";
    case sim::SimEventType::FactionJoined: return "FactionJoined";
    case sim::SimEventType::FactionLeft: return "FactionLeft";
  }
  return "Unknown";
}

bool ExecSql(sqlite3* db, const char* sql, std::string& err) {
  char* msg = nullptr;
  const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &msg);
  if (rc != SQLITE_OK) {
    err = msg != nullptr ? msg : sqlite3_errmsg(db);
    if (msg != nullptr) {
      sqlite3_free(msg);
    }
    return false;
  }
  return true;
}

} // namespace

// --- WorldDb ----------------------------------------------------------------

WorldDb::~WorldDb() { Close(); }

void WorldDb::Close() {
  if (db_ != nullptr) {
    sqlite3_close(db_);
    db_ = nullptr;
  }
  content_hash_.clear();
  factions_.clear();
  districts_.clear();
  sub_territories_.clear();
  control_centers_.clear();
  faction_hqs_.clear();
  road_chunks_.clear();
  road_nodes_.clear();
  road_adj_offset_.clear();
  road_adj_edges_.clear();
  road_rev_offset_.clear();
  road_rev_edges_.clear();
  faction_index_.clear();
  district_index_.clear();
  sub_territory_index_.clear();
  cc_by_st_index_.clear();
  road_chunk_index_.clear();
  road_node_index_.clear();
  road_nodes_by_xy_cell_.clear();
  garrison_nodes_.clear();
  garrison_node_index_.clear();
  garrison_node_by_code_.clear();
  hustle_sites_.clear();
  hustle_site_index_.clear();
  faction_tech_start_.clear();
  territory_node_links_.clear();
  revenue_streams_.clear();
  market_ticker_seeds_.clear();
  pillar_tunables_json_.clear();
  special_tech_defs_.tracks.clear();
  comms_presets_.clear();
  cell_grid_.clear();
  roads_loaded_ = false;
  garrisons_loaded_ = false;
  hustles_loaded_ = false;
  sim_v3_loaded_ = false;
  comms_loaded_ = false;
  road_chunk_xy_m_ = 200.0;
  road_max_speed_mps_ = 17.0;
}

uint32_t WorldDb::ParseHexColorRgba(const std::string& hex) {
  auto nibble = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
  };
  size_t off = (!hex.empty() && hex[0] == '#') ? 1U : 0U;
  const size_t rem = hex.size() - off;
  if (rem != 6U && rem != 8U) {
    return 0xCCCCCCFFU;
  }
  uint32_t out = 0;
  for (size_t i = 0; i < rem; ++i) {
    const int v = nibble(hex[off + i]);
    if (v < 0) return 0xCCCCCCFFU;
    out = (out << 4U) | static_cast<uint32_t>(v);
  }
  if (rem == 6U) {
    out = (out << 8U) | 0xFFU;
  }
  return out;
}

uint64_t WorldDb::PackCellKey(int32_t cx, int32_t cy) {
  return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32U) |
         static_cast<uint64_t>(static_cast<uint32_t>(cy));
}

bool WorldDb::Open(const std::string& path, bool immutable, std::string& err) {
  Close();
  std::string uri = "file:" + path;
  if (immutable) {
    uri += "?immutable=1";
  }
  const int flags = SQLITE_OPEN_READONLY | SQLITE_OPEN_URI;
  if (sqlite3_open_v2(uri.c_str(), &db_, flags, nullptr) != SQLITE_OK) {
    err = db_ != nullptr ? sqlite3_errmsg(db_) : "failed to allocate sqlite3 handle";
    Close();
    return false;
  }
  if (!ExecSql(db_, "PRAGMA query_only = ON;", err)) {
    Close();
    return false;
  }

  // Load meta
  {
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "SELECT key, value FROM meta", -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      Close();
      return false;
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
      const std::string k = ColText(g.stmt, 0);
      const std::string v = ColText(g.stmt, 1);
      if (k == "content_hash") {
        content_hash_ = v;
      } else if (k == "cell_size_m") {
        cell_size_m_ = std::stod(v);
      } else if (k == "road_chunk_xy_m") {
        const double parsed = std::stod(v);
        if (parsed > 0.0) {
          road_chunk_xy_m_ = parsed;
        }
      }
    }
  }

  // Load factions
  {
    StmtGuard g;
    const char* sql =
        "SELECT faction_id, code, display_name, category, color_rgba "
        "FROM factions ORDER BY faction_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      Close();
      return false;
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
      WorldFaction f;
      f.faction_id = sqlite3_column_int(g.stmt, 0);
      f.code = ColText(g.stmt, 1);
      f.display_name = ColText(g.stmt, 2);
      f.category = ColText(g.stmt, 3);
      f.color_rgba_packed = ParseHexColorRgba(ColText(g.stmt, 4));
      faction_index_[f.faction_id] = factions_.size();
      factions_.push_back(std::move(f));
    }
  }

  // Load districts
  {
    StmtGuard g;
    const char* sql =
        "SELECT district_id, code, display_name, kind, "
        "COALESCE(bbox_min_x, 0.0), COALESCE(bbox_min_y, 0.0), "
        "COALESCE(bbox_max_x, 0.0), COALESCE(bbox_max_y, 0.0) "
        "FROM districts ORDER BY district_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      Close();
      return false;
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
      WorldDistrict d;
      d.district_id = sqlite3_column_int(g.stmt, 0);
      d.code = ColText(g.stmt, 1);
      d.display_name = ColText(g.stmt, 2);
      d.kind = ColText(g.stmt, 3);
      d.bbox_min_x = sqlite3_column_double(g.stmt, 4);
      d.bbox_min_y = sqlite3_column_double(g.stmt, 5);
      d.bbox_max_x = sqlite3_column_double(g.stmt, 6);
      d.bbox_max_y = sqlite3_column_double(g.stmt, 7);
      district_index_[d.district_id] = districts_.size();
      districts_.push_back(std::move(d));
    }
  }

  // Load sub_territories
  {
    StmtGuard g;
    const char* sql =
        "SELECT sub_territory_id, district_id, code, display_name, COALESCE(gamedata_subdistrict, ''), "
        "owner_kind, COALESCE(initial_owner_faction_id, 0), base_income_per_cycle, defense_rating, "
        "centroid_x, centroid_y, centroid_z "
        "FROM sub_territories ORDER BY sub_territory_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      Close();
      return false;
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
      WorldSubTerritory st;
      st.sub_territory_id = sqlite3_column_int(g.stmt, 0);
      st.district_id = sqlite3_column_int(g.stmt, 1);
      st.code = ColText(g.stmt, 2);
      st.display_name = ColText(g.stmt, 3);
      st.gamedata_subdistrict = ColText(g.stmt, 4);
      st.owner_kind = ColText(g.stmt, 5);
      st.initial_owner_faction_id = sqlite3_column_int(g.stmt, 6);
      st.base_income_per_cycle = sqlite3_column_int(g.stmt, 7);
      st.defense_rating = sqlite3_column_int(g.stmt, 8);
      st.centroid_x = sqlite3_column_double(g.stmt, 9);
      st.centroid_y = sqlite3_column_double(g.stmt, 10);
      st.centroid_z = sqlite3_column_double(g.stmt, 11);
      sub_territory_index_[st.sub_territory_id] = sub_territories_.size();
      sub_territories_.push_back(std::move(st));
    }
  }

  // Load control_centers
  {
    StmtGuard g;
    const char* sql =
        "SELECT control_center_id, sub_territory_id, code, display_name, x, y, z, capture_radius_m "
        "FROM control_centers WHERE is_active = 1 ORDER BY control_center_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      Close();
      return false;
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
      WorldControlCenter cc;
      cc.control_center_id = sqlite3_column_int(g.stmt, 0);
      cc.sub_territory_id = sqlite3_column_int(g.stmt, 1);
      cc.code = ColText(g.stmt, 2);
      cc.display_name = ColText(g.stmt, 3);
      cc.x = sqlite3_column_double(g.stmt, 4);
      cc.y = sqlite3_column_double(g.stmt, 5);
      cc.z = sqlite3_column_double(g.stmt, 6);
      cc.capture_radius_m = sqlite3_column_double(g.stmt, 7);
      cc_by_st_index_[cc.sub_territory_id] = control_centers_.size();
      control_centers_.push_back(std::move(cc));
    }
  }

  // Load faction headquarters (map markers only).
  {
    StmtGuard g;
    const char* sql =
        "SELECT faction_id, code, display_name, x, y, z "
        "FROM faction_headquarters ORDER BY faction_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      Close();
      return false;
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
      WorldFactionHq hq;
      hq.faction_id = sqlite3_column_int(g.stmt, 0);
      hq.code = ColText(g.stmt, 1);
      hq.display_name = ColText(g.stmt, 2);
      hq.x = sqlite3_column_double(g.stmt, 3);
      hq.y = sqlite3_column_double(g.stmt, 4);
      hq.z = sqlite3_column_double(g.stmt, 5);
      faction_hqs_.push_back(std::move(hq));
    }
  }

  // Boot-load level-0 ownership grid into RAM for O(1) lookup.
  {
    StmtGuard g;
    if (sqlite3_prepare_v2(
            db_, "SELECT cell_x, cell_y, sub_territory_id FROM territory_cells WHERE level = 0",
            -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      Close();
      return false;
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
      const int32_t cx = sqlite3_column_int(g.stmt, 0);
      const int32_t cy = sqlite3_column_int(g.stmt, 1);
      const int32_t stid = sqlite3_column_int(g.stmt, 2);
      if (!cc_by_st_index_.contains(stid)) {
        continue;  // dormant sub-territory: invisible to runtime lookups
      }
      cell_grid_[PackCellKey(cx, cy)] = stid;
    }
  }

  if (control_centers_.empty()) {
    err = "world.db has no active control centers";
    Close();
    return false;
  }
  return true;
}

void WorldDb::EnsureRoadsLoaded() const {
  std::lock_guard<std::mutex> lock(road_load_mu_);
  if (roads_loaded_ || db_ == nullptr) {
    return;
  }
  roads_loaded_ = true;

  {
    StmtGuard g;
    const char* sql =
        "SELECT chunk_id, COALESCE(district_id, 0), grid_x, grid_y, grid_z, "
        "lane_count, navmesh_ready FROM road_chunks ORDER BY chunk_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      return;
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
      WorldRoadChunk c;
      c.chunk_id = sqlite3_column_int(g.stmt, 0);
      c.district_id = sqlite3_column_int(g.stmt, 1);
      c.grid_x = sqlite3_column_int(g.stmt, 2);
      c.grid_y = sqlite3_column_int(g.stmt, 3);
      c.grid_z = sqlite3_column_int(g.stmt, 4);
      c.lane_count = sqlite3_column_int(g.stmt, 5);
      c.navmesh_ready = sqlite3_column_int(g.stmt, 6) != 0;
      road_chunk_index_[c.chunk_id] = road_chunks_.size();
      road_chunks_.push_back(c);
    }
  }

  {
    StmtGuard g;
    const char* sql =
        "SELECT node_id, chunk_id, x, y, z, lane FROM road_nodes ORDER BY node_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      return;
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
      WorldRoadNode n;
      n.node_id = sqlite3_column_int(g.stmt, 0);
      n.chunk_id = sqlite3_column_int(g.stmt, 1);
      n.x = sqlite3_column_double(g.stmt, 2);
      n.y = sqlite3_column_double(g.stmt, 3);
      n.z = sqlite3_column_double(g.stmt, 4);
      n.lane = sqlite3_column_int(g.stmt, 5);
      const uint32_t idx = static_cast<uint32_t>(road_nodes_.size());
      road_node_index_[n.node_id] = idx;
      const int32_t gx = static_cast<int32_t>(std::floor(n.x / road_chunk_xy_m_));
      const int32_t gy = static_cast<int32_t>(std::floor(n.y / road_chunk_xy_m_));
      road_nodes_by_xy_cell_[PackCellKey(gx, gy)].push_back(idx);
      road_nodes_.push_back(n);
    }
  }

  if (!road_nodes_.empty()) {
    struct RawEdgeRow {
      uint32_t from_idx;
      CompactRoadEdge edge;
    };
    std::vector<RawEdgeRow> raw_edges;
    std::vector<uint32_t> out_degree(road_nodes_.size(), 0U);
    std::vector<uint32_t> in_degree(road_nodes_.size(), 0U);
    double max_speed_mps = 1.0;

    StmtGuard g;
    const char* sql =
        "SELECT from_node_id, to_node_id, length_m, COALESCE(speed_kph, 54.0), is_tunnel "
        "FROM road_edges ORDER BY from_node_id, to_node_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      return;
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
      const int32_t from_id = sqlite3_column_int(g.stmt, 0);
      const int32_t to_id = sqlite3_column_int(g.stmt, 1);
      const auto it_from = road_node_index_.find(from_id);
      const auto it_to = road_node_index_.find(to_id);
      if (it_from == road_node_index_.end() || it_to == road_node_index_.end()) {
        continue;
      }
      const double len_m = std::max(0.05, sqlite3_column_double(g.stmt, 2));
      const double sp_kph = std::max(5.0, sqlite3_column_double(g.stmt, 3));
      const double sp_mps = sp_kph / 3.6;
      if (sp_mps > max_speed_mps) {
        max_speed_mps = sp_mps;
      }
      CompactRoadEdge e;
      e.to_idx = it_to->second;
      e.length_m = static_cast<float>(len_m);
      e.speed_kph = static_cast<float>(sp_kph);
      e.travel_sec = static_cast<float>(len_m / sp_mps);
      e.is_tunnel = static_cast<uint8_t>(sqlite3_column_int(g.stmt, 4) != 0 ? 1 : 0);
      ++out_degree[it_from->second];
      ++in_degree[it_to->second];
      raw_edges.push_back(RawEdgeRow{it_from->second, e});
    }

    road_max_speed_mps_ = max_speed_mps;
    road_adj_offset_.assign(road_nodes_.size() + 1U, 0U);
    road_rev_offset_.assign(road_nodes_.size() + 1U, 0U);
    for (size_t i = 0; i < road_nodes_.size(); ++i) {
      road_adj_offset_[i + 1U] = road_adj_offset_[i] + out_degree[i];
      road_rev_offset_[i + 1U] = road_rev_offset_[i] + in_degree[i];
    }
    road_adj_edges_.resize(raw_edges.size());
    road_rev_edges_.resize(raw_edges.size());
    std::vector<uint32_t> write_pos = road_adj_offset_;
    std::vector<uint32_t> rev_write_pos = road_rev_offset_;
    for (const auto& r : raw_edges) {
      road_adj_edges_[write_pos[r.from_idx]++] = r.edge;
      CompactRoadEdge rev_e = r.edge;
      rev_e.to_idx = r.from_idx;
      road_rev_edges_[rev_write_pos[r.edge.to_idx]++] = rev_e;
    }
  }
}

void WorldDb::EnsureGarrisonsLoaded() const {
  std::lock_guard<std::mutex> lock(garrison_load_mu_);
  if (garrisons_loaded_ || db_ == nullptr) {
    return;
  }
  garrisons_loaded_ = true;

  {
    StmtGuard g;
    const char* sql =
        "SELECT faction_id, category, tier FROM faction_tech_start ORDER BY faction_id, category";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        const int32_t fid = sqlite3_column_int(g.stmt, 0);
        const std::string cat = ColText(g.stmt, 1);
        const int32_t tier = sqlite3_column_int(g.stmt, 2);
        auto& t = faction_tech_start_[fid];
        if (cat == "weapons") {
          t.weapons_tier = tier;
        } else if (cat == "cyberware") {
          t.cyberware_tier = tier;
        } else if (cat == "vehicles") {
          t.vehicles_tier = tier;
        } else if (cat == "drugs") {
          t.drugs_tier = tier;
        } else if (cat == "robotics") {
          t.robotics_tier = tier;
        }
      }
    }
  }

  {
    StmtGuard g;
    const char* sql =
        "SELECT node_id, code, display_name, size, node_type, "
        "is_hq, is_logistics, is_meeting_spot, "
        "initial_faction_id, "
        "area_x, area_y, area_z, area_radius_m, "
        "boss_x, boss_y, boss_z, "
        "boss_spot_ref, lore_boss_name, lore_boss_record_id, lore_boss_record_kind, "
        "staging_x, staging_y, staging_z, "
        "is_pilot_enabled "
        "FROM garrison_nodes ORDER BY node_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      return;
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
      sim::GarrisonNodeAnchors n;
      n.node_id = sqlite3_column_int(g.stmt, 0);
      n.code = ColText(g.stmt, 1);
      n.display_name = ColText(g.stmt, 2);
      n.size = sim::ParseNodeSize(ColText(g.stmt, 3));
      n.type = sim::ParseNodeType(ColText(g.stmt, 4));
      n.is_hq = sqlite3_column_int(g.stmt, 5) != 0;
      n.is_logistics = sqlite3_column_int(g.stmt, 6) != 0;
      n.is_meeting_spot = sqlite3_column_int(g.stmt, 7) != 0;
      n.initial_faction_id = sqlite3_column_int(g.stmt, 8);
      n.area_pos = {
          sqlite3_column_double(g.stmt, 9),
          sqlite3_column_double(g.stmt, 10),
          sqlite3_column_double(g.stmt, 11),
      };
      n.area_radius_m = sqlite3_column_double(g.stmt, 12);
      n.boss_seat = {
          sqlite3_column_double(g.stmt, 13),
          sqlite3_column_double(g.stmt, 14),
          sqlite3_column_double(g.stmt, 15),
      };
      n.boss_spot_ref = ColText(g.stmt, 16);
      n.lore_boss_name = ColText(g.stmt, 17);
      n.lore_boss_record_id = ColText(g.stmt, 18);
      n.lore_boss_record_kind = ColText(g.stmt, 19);
      n.staging_pos = {
          sqlite3_column_double(g.stmt, 20),
          sqlite3_column_double(g.stmt, 21),
          sqlite3_column_double(g.stmt, 22),
      };
      n.is_pilot_enabled = sqlite3_column_int(g.stmt, 23) != 0;
      const size_t idx = garrison_nodes_.size();
      garrison_node_index_[n.node_id] = idx;
      garrison_node_by_code_[n.code] = idx;
      garrison_nodes_.push_back(std::move(n));
    }
  }

  {
    StmtGuard g;
    const char* sql =
        "SELECT node_id, x, y, z, confidence, duty, spot_ref, spot_kind "
        "FROM garrison_node_posts ORDER BY node_id, seq";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        const auto it = garrison_node_index_.find(sqlite3_column_int(g.stmt, 0));
        if (it != garrison_node_index_.end()) {
          auto& gn = garrison_nodes_[it->second];
          gn.guard_posts.push_back(sim::GarrisonPoint{
              sqlite3_column_double(g.stmt, 1),
              sqlite3_column_double(g.stmt, 2),
              sqlite3_column_double(g.stmt, 3),
          });
          const std::string conf = ColText(g.stmt, 4);
          uint8_t rank = 2;
          if (conf == "vanilla") {
            rank = 0;
          } else if (conf == "derived") {
            rank = 1;
          }
          gn.guard_post_confidence.push_back(rank);
          gn.guard_post_off_duty.push_back(ColText(g.stmt, 5) == "off" ? 1U : 0U);
          gn.guard_post_spot_refs.push_back(ColText(g.stmt, 6));
          gn.guard_post_spot_kinds.push_back(ColText(g.stmt, 7));
        }
      }
    }
  }

  {
    StmtGuard g;
    const char* sql =
        "SELECT node_id, patrol_seq, route_id, kind, mode, confidence "
        "FROM garrison_node_patrol_routes ORDER BY node_id, patrol_seq";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        const auto it = garrison_node_index_.find(sqlite3_column_int(g.stmt, 0));
        if (it != garrison_node_index_.end()) {
          const int32_t sp = sqlite3_column_int(g.stmt, 1);
          auto& routes = garrison_nodes_[it->second].patrol_routes;
          if (sp >= 0 && static_cast<size_t>(sp) >= routes.size()) {
            routes.resize(static_cast<size_t>(sp) + 1U);
          }
          if (sp >= 0) {
            auto& r = routes[static_cast<size_t>(sp)];
            r.route_id = ColText(g.stmt, 2);
            r.kind = ColText(g.stmt, 3);
            r.pingpong = ColText(g.stmt, 4) == "pingpong";
            const std::string conf = ColText(g.stmt, 5);
            r.confidence_rank = (conf == "vanilla") ? 0 : (conf == "authored" ? 1 : 2);
          }
        }
      }
    }
  }

  {
    StmtGuard g;
    const char* sql =
        "SELECT node_id, patrol_seq, x, y, z "
        "FROM garrison_node_patrols ORDER BY node_id, patrol_seq, point_seq";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        const auto it = garrison_node_index_.find(sqlite3_column_int(g.stmt, 0));
        if (it != garrison_node_index_.end()) {
          const int32_t sp = sqlite3_column_int(g.stmt, 1);
          const sim::GarrisonPoint pt{
              sqlite3_column_double(g.stmt, 2),
              sqlite3_column_double(g.stmt, 3),
              sqlite3_column_double(g.stmt, 4),
          };
          auto& splines = garrison_nodes_[it->second].patrol_splines;
          if (sp >= 0 && static_cast<size_t>(sp) >= splines.size()) {
            splines.resize(static_cast<size_t>(sp) + 1U);
          }
          if (sp >= 0) {
            splines[static_cast<size_t>(sp)].push_back(pt);
          }
          auto& routes = garrison_nodes_[it->second].patrol_routes;
          if (sp >= 0 && static_cast<size_t>(sp) >= routes.size()) {
            routes.resize(static_cast<size_t>(sp) + 1U);
          }
          if (sp >= 0) {
            routes[static_cast<size_t>(sp)].points.push_back(pt);
          }
        }
      }
    }
  }

  {
    StmtGuard g;
    const char* sql = "SELECT node_id, x, y, z FROM garrison_node_breaches ORDER BY node_id, seq";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        const auto it = garrison_node_index_.find(sqlite3_column_int(g.stmt, 0));
        if (it != garrison_node_index_.end()) {
          garrison_nodes_[it->second].breach_points.push_back(sim::GarrisonPoint{
              sqlite3_column_double(g.stmt, 1),
              sqlite3_column_double(g.stmt, 2),
              sqlite3_column_double(g.stmt, 3),
          });
        }
      }
    }
  }

  {
    StmtGuard g;
    const char* sql = "SELECT node_id, x, y, z FROM garrison_node_waypoints ORDER BY node_id, seq";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        const auto it = garrison_node_index_.find(sqlite3_column_int(g.stmt, 0));
        if (it != garrison_node_index_.end()) {
          garrison_nodes_[it->second].interior_waypoints.push_back(sim::GarrisonPoint{
              sqlite3_column_double(g.stmt, 1),
              sqlite3_column_double(g.stmt, 2),
              sqlite3_column_double(g.stmt, 3),
          });
        }
      }
    }
  }

  {
    StmtGuard g;
    const char* sql =
        "SELECT node_id, lift_node_hash, ground_floor_idx, target_floor_idx, "
        "ground_floor_z, target_floor_z, cab_capacity "
        "FROM garrison_node_lifts ORDER BY node_id, seq";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        const auto it = garrison_node_index_.find(sqlite3_column_int(g.stmt, 0));
        if (it != garrison_node_index_.end()) {
          garrison_nodes_[it->second].lift_links.push_back(sim::GarrisonLiftLink{
              ColText(g.stmt, 1),
              sqlite3_column_int(g.stmt, 2),
              sqlite3_column_int(g.stmt, 3),
              sqlite3_column_double(g.stmt, 4),
              sqlite3_column_double(g.stmt, 5),
              sqlite3_column_int(g.stmt, 6),
          });
        }
      }
    }
  }

  {
    StmtGuard g;
    const char* sql =
        "SELECT rs.node_id, rs.road_node_id, rn.x, rn.y, rn.z, "
        "rs.approach_yaw_deg, rs.dismount_x, rs.dismount_y, rs.dismount_z, "
        "rs.convoy_capacity, rs.confidence "
        "FROM garrison_node_road_stops rs "
        "JOIN road_nodes rn ON rn.node_id = rs.road_node_id "
        "ORDER BY rs.node_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        const auto it = garrison_node_index_.find(sqlite3_column_int(g.stmt, 0));
        if (it != garrison_node_index_.end()) {
          auto& rs = garrison_nodes_[it->second].road_stop;
          rs.valid = true;
          rs.road_node_id = sqlite3_column_int(g.stmt, 1);
          rs.road_pos = {
              sqlite3_column_double(g.stmt, 2),
              sqlite3_column_double(g.stmt, 3),
              sqlite3_column_double(g.stmt, 4),
          };
          rs.approach_yaw_deg = sqlite3_column_double(g.stmt, 5);
          rs.dismount_walk_pos = {
              sqlite3_column_double(g.stmt, 6),
              sqlite3_column_double(g.stmt, 7),
              sqlite3_column_double(g.stmt, 8),
          };
          rs.convoy_capacity = sqlite3_column_int(g.stmt, 9);
          rs.is_curated = ColText(g.stmt, 10) == "curated";
        }
      }
    }
  }

  // Contract runner anchors: terminal spots (uploads, wipes) and the informant's post.
  std::vector<sim::GarrisonPoint> terminal_devices;
  {
    StmtGuard g;
    const char* sql =
        "SELECT x, y, z FROM site_devices "
        "WHERE device_kind IN ('terminal', 'computer', 'security_system') ORDER BY device_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        terminal_devices.push_back(sim::GarrisonPoint{
            sqlite3_column_double(g.stmt, 0),
            sqlite3_column_double(g.stmt, 1),
            sqlite3_column_double(g.stmt, 2),
        });
      }
    }
  }
  std::vector<sim::GarrisonPoint> work_spots;
  {
    StmtGuard g;
    const char* sql =
        "SELECT x, y, z FROM site_spots "
        "WHERE spot_role = 'work' "
        "OR lower(coalesce(debug_name, '') || ' ' || coalesce(workspot_resource, '')) "
        "GLOB '*netrunner*' "
        "OR lower(coalesce(debug_name, '') || ' ' || coalesce(workspot_resource, '')) GLOB '*console*' "
        "OR lower(coalesce(debug_name, '') || ' ' || coalesce(workspot_resource, '')) GLOB '*tablet*' "
        "ORDER BY spot_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        work_spots.push_back(sim::GarrisonPoint{
            sqlite3_column_double(g.stmt, 0),
            sqlite3_column_double(g.stmt, 1),
            sqlite3_column_double(g.stmt, 2),
        });
      }
    }
  }
  for (auto& gn : garrison_nodes_) {
    gn.terminal_spots = sim::ComputeTerminalSpots(gn, terminal_devices, work_spots);
    gn.informant_post = sim::ComputeInformantPost(gn);
  }
}

const std::vector<sim::GarrisonNodeAnchors>& WorldDb::GarrisonNodes() const {
  EnsureGarrisonsLoaded();
  return garrison_nodes_;
}

const sim::GarrisonNodeAnchors* WorldDb::FindGarrisonNode(int32_t node_id) const {
  EnsureGarrisonsLoaded();
  const auto it = garrison_node_index_.find(node_id);
  return it != garrison_node_index_.end() ? &garrison_nodes_[it->second] : nullptr;
}

const sim::GarrisonNodeAnchors* WorldDb::FindGarrisonNodeByCode(const std::string& code) const {
  EnsureGarrisonsLoaded();
  const auto it = garrison_node_by_code_.find(code);
  return it != garrison_node_by_code_.end() ? &garrison_nodes_[it->second] : nullptr;
}

sim::FactionTechTiers WorldDb::GetFactionStartingTech(int32_t faction_id) const {
  EnsureGarrisonsLoaded();
  const auto it = faction_tech_start_.find(faction_id);
  return it != faction_tech_start_.end() ? it->second : sim::FactionTechTiers{};
}

// --- P-06 Read-Only Non-Node Hustle Loader ----------------------------------
void WorldDb::EnsureHustlesLoaded() const {
  // Load garrison nodes before taking hustle_load_mu_ so lock order stays clean.
  EnsureGarrisonsLoaded();
  std::lock_guard<std::mutex> lock(hustle_load_mu_);
  if (hustles_loaded_ || db_ == nullptr) {
    return;
  }
  hustles_loaded_ = true;

  std::vector<sim::HustleSiteDef> candidates;
  std::unordered_map<int32_t, size_t> cand_idx;

  {
    StmtGuard g;
    const char* sql =
        "SELECT s.site_id, s.code, s.district_id, COALESCE(d.display_name, ''), "
        "COALESCE(s.sub_territory_id, 0), COALESCE(st.display_name, ''), "
        "s.anchor_x, s.anchor_y, s.anchor_z, s.radius_m, "
        "COALESCE(s.default_faction_id, 0), COALESCE(s.initial_owner_faction_id, 0) "
        "FROM world_sites s "
        "LEFT JOIN districts d ON d.district_id = s.district_id "
        "LEFT JOIN sub_territories st ON st.sub_territory_id = s.sub_territory_id "
        "WHERE s.site_kind = 'scanner_hustle' AND s.spot_count >= 4 "
        "ORDER BY s.site_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      return;
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
      sim::HustleSiteDef site;
      site.site_id = sqlite3_column_int(g.stmt, 0);
      site.code = ColText(g.stmt, 1);
      site.district_id = sqlite3_column_int(g.stmt, 2);
      site.district_name = ColText(g.stmt, 3);
      site.sub_territory_id = sqlite3_column_int(g.stmt, 4);
      site.sub_territory_name = ColText(g.stmt, 5);
      site.anchor_x = sqlite3_column_double(g.stmt, 6);
      site.anchor_y = sqlite3_column_double(g.stmt, 7);
      site.anchor_z = sqlite3_column_double(g.stmt, 8);
      site.radius_m = sqlite3_column_double(g.stmt, 9);
      site.default_faction_id = sqlite3_column_int(g.stmt, 10);
      site.initial_owner_faction_id = sqlite3_column_int(g.stmt, 11);
      cand_idx[site.site_id] = candidates.size();
      candidates.push_back(std::move(site));
    }
  }

  if (candidates.empty()) {
    return;
  }

  // Load spots for candidate scanner_hustle sites.
  {
    StmtGuard g;
    const char* sql =
        "SELECT sp.site_id, sp.spot_id, sp.node_ref, COALESCE(sp.spot_role, 'unknown'), "
        "sp.x, sp.y, sp.z, COALESCE(sp.yaw, 0.0) "
        "FROM site_spots sp "
        "JOIN world_sites s ON s.site_id = sp.site_id "
        "WHERE s.site_kind = 'scanner_hustle' AND s.spot_count >= 4 "
        "ORDER BY sp.site_id, sp.spot_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        const auto it = cand_idx.find(sqlite3_column_int(g.stmt, 0));
        if (it == cand_idx.end()) continue;
        sim::HustleSpotDef sp;
        sp.spot_id = sqlite3_column_int(g.stmt, 1);
        sp.node_ref = ColText(g.stmt, 2);
        sp.spot_role = ColText(g.stmt, 3);
        sp.x = sqlite3_column_double(g.stmt, 4);
        sp.y = sqlite3_column_double(g.stmt, 5);
        sp.z = sqlite3_column_double(g.stmt, 6);
        sp.yaw = sqlite3_column_double(g.stmt, 7);
        candidates[it->second].spots.push_back(std::move(sp));
      }
    }
  }

  // Filter strictly by P-06 eligibility (>= 120m perimeter clearance from every garrison node,
  // not tied to any hustle_* node by code or < 50m proximity, >= 4 spots).
  hustle_sites_.reserve(candidates.size());
  for (auto& site : candidates) {
    if (!sim::IsEligibleBountyHustleSite(site, garrison_nodes_, sim::kBountyMinNodeClearanceM)) {
      continue;
    }
    hustle_site_index_[site.site_id] = hustle_sites_.size();
    hustle_sites_.push_back(std::move(site));
  }

  if (hustle_sites_.empty()) {
    return;
  }

  // Load patrols + patrol points for surviving eligible sites.
  std::unordered_map<int32_t, std::pair<size_t, size_t>> patrol_lookup;  // patrol_id -> (site_idx, patrol_idx)
  {
    StmtGuard g;
    const char* sql =
        "SELECT p.patrol_id, p.site_id, p.node_ref "
        "FROM site_patrols p "
        "JOIN world_sites s ON s.site_id = p.site_id "
        "WHERE s.site_kind = 'scanner_hustle' AND s.spot_count >= 4 "
        "ORDER BY p.site_id, p.patrol_id";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        const int32_t patrol_id = sqlite3_column_int(g.stmt, 0);
        const auto it = hustle_site_index_.find(sqlite3_column_int(g.stmt, 1));
        if (it == hustle_site_index_.end()) continue;
        auto& site = hustle_sites_[it->second];
        sim::HustlePatrolDef pat;
        pat.patrol_id = patrol_id;
        pat.node_ref = ColText(g.stmt, 2);
        patrol_lookup[patrol_id] = {it->second, site.patrols.size()};
        site.patrols.push_back(std::move(pat));
      }
    }
  }
  if (!patrol_lookup.empty()) {
    StmtGuard g;
    const char* sql =
        "SELECT pp.patrol_id, COALESCE(pp.x, sp.x), COALESCE(pp.y, sp.y), COALESCE(pp.z, sp.z) "
        "FROM site_patrol_points pp "
        "JOIN site_patrols p ON p.patrol_id = pp.patrol_id "
        "JOIN world_sites s ON s.site_id = p.site_id "
        "LEFT JOIN site_spots sp ON sp.spot_id = pp.spot_id "
        "WHERE s.site_kind = 'scanner_hustle' AND s.spot_count >= 4 "
        "ORDER BY pp.patrol_id, pp.point_index";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        if (sqlite3_column_type(g.stmt, 1) == SQLITE_NULL ||
            sqlite3_column_type(g.stmt, 2) == SQLITE_NULL ||
            sqlite3_column_type(g.stmt, 3) == SQLITE_NULL) {
          continue;
        }
        const auto it = patrol_lookup.find(sqlite3_column_int(g.stmt, 0));
        if (it == patrol_lookup.end()) continue;
        hustle_sites_[it->second.first]
            .patrols[it->second.second]
            .points.push_back(sim::GarrisonPoint{
                sqlite3_column_double(g.stmt, 1),
                sqlite3_column_double(g.stmt, 2),
                sqlite3_column_double(g.stmt, 3),
            });
      }
    }
  }

  // Load suitabilities for surviving eligible sites.
  {
    StmtGuard g;
    const char* sql =
        "SELECT su.site_id, su.suitability, su.score "
        "FROM site_suitabilities su "
        "JOIN world_sites s ON s.site_id = su.site_id "
        "WHERE s.site_kind = 'scanner_hustle' AND s.spot_count >= 4 "
        "ORDER BY su.site_id, su.score DESC, su.suitability";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        const auto it = hustle_site_index_.find(sqlite3_column_int(g.stmt, 0));
        if (it == hustle_site_index_.end()) continue;
        hustle_sites_[it->second].suitabilities.push_back(sim::HustleSuitabilityDef{
            ColText(g.stmt, 1),
            sqlite3_column_int(g.stmt, 2),
        });
      }
    }
  }
}

const std::vector<sim::HustleSiteDef>& WorldDb::EligibleHustleSites() const {
  EnsureHustlesLoaded();
  return hustle_sites_;
}

const sim::HustleSiteDef* WorldDb::FindHustleSite(int32_t site_id) const {
  EnsureHustlesLoaded();
  const auto it = hustle_site_index_.find(site_id);
  return it != hustle_site_index_.end() ? &hustle_sites_[it->second] : nullptr;
}

void WorldDb::EnsureSimV3Loaded() const {
  std::lock_guard<std::mutex> lock(sim_v3_load_mu_);
  if (sim_v3_loaded_ || db_ == nullptr) {
    return;
  }
  sim_v3_loaded_ = true;

  auto parse_pillar = [](const std::string& s) -> std::optional<sim::Pillar> {
    if (s == "economy") return sim::Pillar::Economy;
    if (s == "military") return sim::Pillar::Military;
    if (s == "politics") return sim::Pillar::Politics;
    if (s == "espionage") return sim::Pillar::Espionage;
    if (s == "tech") return sim::Pillar::Technology;
    if (s == "culture") return sim::Pillar::Culture;
    return std::nullopt;
  };
  auto parse_tech_cat = [](const std::string& s) -> std::optional<sim::TechCategory> {
    if (s == "weapons") return sim::TechCategory::Weapons;
    if (s == "cyberware") return sim::TechCategory::Cyberware;
    if (s == "vehicles") return sim::TechCategory::Vehicles;
    if (s == "drugs") return sim::TechCategory::Drugs;
    if (s == "robotics") return sim::TechCategory::Robotics;
    return std::nullopt;
  };
  auto parse_ticker_kind = [](const std::string& s) -> sim::TickerKind {
    if (s == "megacorp") return sim::TickerKind::Megacorp;
    if (s == "gang_front") return sim::TickerKind::GangFront;
    if (s == "secondary_city") return sim::TickerKind::SecondaryCity;
    if (s == "external_global") return sim::TickerKind::ExternalGlobal;
    if (s == "player_corp") return sim::TickerKind::PlayerCorp;
    return sim::TickerKind::ExternalGlobal;
  };

  // 1. territory_node_links (212 links across 123 nodes).
  {
    StmtGuard g;
    if (sqlite3_prepare_v2(
            db_,
            "SELECT node_a_id, node_b_id, distance_m, crosses_sub_district FROM territory_node_links "
            "ORDER BY node_a_id, node_b_id",
            -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        sim::NodeLinkDef lnk;
        lnk.node_a = sqlite3_column_int(g.stmt, 0);
        lnk.node_b = sqlite3_column_int(g.stmt, 1);
        lnk.distance_m = sqlite3_column_double(g.stmt, 2);
        lnk.crosses_sub_district = (sqlite3_column_int(g.stmt, 3) != 0);
        territory_node_links_.push_back(lnk);
      }
    }
  }

  // 2. economy_revenue_streams (27 canonical streams).
  {
    StmtGuard g;
    if (sqlite3_prepare_v2(
            db_,
            "SELECT code, base_eddies_per_day, pillar_bonus, pillar_points, discount_category "
            "FROM economy_revenue_streams ORDER BY code",
            -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        sim::RevenueStreamDef rs;
        rs.code = ColText(g.stmt, 0);
        rs.base_eddies_per_day = sqlite3_column_int64(g.stmt, 1);
        if (sqlite3_column_type(g.stmt, 2) != SQLITE_NULL) {
          rs.pillar_bonus = parse_pillar(ColText(g.stmt, 2));
        }
        rs.pillar_points = sqlite3_column_double(g.stmt, 3);
        if (sqlite3_column_type(g.stmt, 4) != SQLITE_NULL) {
          rs.discount_category = parse_tech_cat(ColText(g.stmt, 4));
        }
        revenue_streams_.push_back(std::move(rs));
      }
    }
  }

  // 3. market_tickers_seed (24 NCSE tickers).
  {
    StmtGuard g;
    if (sqlite3_prepare_v2(
            db_,
            "SELECT symbol, display_name, linked_faction_id, kind, initial_price, "
            "volatility, weekly_dividend_yield FROM market_tickers_seed ORDER BY symbol",
            -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        sim::MarketTicker tk;
        tk.symbol = ColText(g.stmt, 0);
        tk.display_name = ColText(g.stmt, 1);
        tk.linked_faction_id = sqlite3_column_int(g.stmt, 2);
        tk.kind = parse_ticker_kind(ColText(g.stmt, 3));
        tk.price = sqlite3_column_double(g.stmt, 4);
        tk.open_price = tk.price;
        tk.prev_close = tk.price;
        tk.fundamental_value = tk.price;
        tk.volatility = sqlite3_column_double(g.stmt, 5);
        tk.weekly_dividend_yield = sqlite3_column_double(g.stmt, 6);
        market_ticker_seeds_.push_back(std::move(tk));
      }
    }
  }

  // 4. pillar_tunables (7 pillars).
  {
    StmtGuard g;
    if (sqlite3_prepare_v2(
            db_, "SELECT pillar, json_blob FROM pillar_tunables ORDER BY pillar",
            -1, &g.stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        pillar_tunables_json_[ColText(g.stmt, 0)] = ColText(g.stmt, 1);
      }
    }
  }

  // 5. C6 Faction-Exclusive Special Tech Trees (tracks, tiers, modifiers).
  {
    std::unordered_map<std::string, size_t> track_idx;
    {
      StmtGuard g;
      if (sqlite3_prepare_v2(
              db_,
              "SELECT track_code, display_name, owner_faction_id, player_selectable "
              "FROM special_tech_tracks ORDER BY track_code",
              -1, &g.stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(g.stmt) == SQLITE_ROW) {
          sim::SpecialTechTrackDef tr;
          tr.track_code = ColText(g.stmt, 0);
          tr.display_name = ColText(g.stmt, 1);
          tr.owner_faction_id = sqlite3_column_int(g.stmt, 2);
          tr.player_selectable = sqlite3_column_int(g.stmt, 3) != 0;
          track_idx[tr.track_code] = special_tech_defs_.tracks.size();
          special_tech_defs_.tracks.push_back(std::move(tr));
        }
      }
    }
    if (!special_tech_defs_.tracks.empty()) {
      StmtGuard g;
      if (sqlite3_prepare_v2(
              db_,
              "SELECT track_code, tier, code, display_name, description, prereq_category, "
              "prereq_tier, research_cost, eddies_cost, capability_tag "
              "FROM special_tech_tiers ORDER BY track_code, tier",
              -1, &g.stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(g.stmt) == SQLITE_ROW) {
          const std::string tcode = ColText(g.stmt, 0);
          const int32_t tier = sqlite3_column_int(g.stmt, 1);
          const auto it = track_idx.find(tcode);
          if (it == track_idx.end() || tier < 1 || tier > sim::kMaxSpecialTechTier) {
            continue;
          }
          auto& td = special_tech_defs_.tracks[it->second].tiers[static_cast<size_t>(tier - 1)];
          td.tier = tier;
          td.code = ColText(g.stmt, 2);
          td.display_name = ColText(g.stmt, 3);
          td.description = ColText(g.stmt, 4);
          const auto cat = sim::ParseTechCategoryName(ColText(g.stmt, 5));
          td.prereq_category = cat.value_or(sim::TechCategory::Weapons);
          td.prereq_tier = sqlite3_column_int(g.stmt, 6);
          td.research_cost = sqlite3_column_double(g.stmt, 7);
          td.eddies_cost = sqlite3_column_int64(g.stmt, 8);
          td.capability_tag = ColText(g.stmt, 9);
        }
      }
    }
    if (!special_tech_defs_.tracks.empty()) {
      StmtGuard g;
      if (sqlite3_prepare_v2(
              db_,
              "SELECT track_code, tier, target, op, value "
              "FROM special_tech_tier_modifiers ORDER BY track_code, tier, mod_index",
              -1, &g.stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(g.stmt) == SQLITE_ROW) {
          const std::string tcode = ColText(g.stmt, 0);
          const int32_t tier = sqlite3_column_int(g.stmt, 1);
          const auto it = track_idx.find(tcode);
          if (it == track_idx.end() || tier < 1 || tier > sim::kMaxSpecialTechTier) {
            continue;
          }
          const auto target = sim::ParseModifierTarget(ColText(g.stmt, 2));
          if (!target.has_value()) continue;
          const std::string op_str = ColText(g.stmt, 3);
          sim::ModifierEntry me;
          me.target = *target;
          me.op = (op_str == "add") ? sim::ModifierOp::Add : sim::ModifierOp::Mul;
          me.value = sqlite3_column_double(g.stmt, 4);
          special_tech_defs_.tracks[it->second]
              .tiers[static_cast<size_t>(tier - 1)]
              .modifiers.push_back(me);
        }
      }
    }
  }
}

const std::vector<sim::NodeLinkDef>& WorldDb::TerritoryNodeLinks() const {
  EnsureSimV3Loaded();
  return territory_node_links_;
}

const std::vector<sim::RevenueStreamDef>& WorldDb::RevenueStreams() const {
  EnsureSimV3Loaded();
  return revenue_streams_;
}

const std::vector<sim::MarketTicker>& WorldDb::MarketTickerSeeds() const {
  EnsureSimV3Loaded();
  return market_ticker_seeds_;
}

std::string WorldDb::PillarTunablesJson(const std::string& pillar) const {
  EnsureSimV3Loaded();
  const auto it = pillar_tunables_json_.find(pillar);
  return it != pillar_tunables_json_.end() ? it->second : std::string();
}

const sim::SpecialTechDefs& WorldDb::SpecialTechDefs() const {
  EnsureSimV3Loaded();
  return special_tech_defs_;
}

void WorldDb::EnsureCommsLoaded() const {
  std::lock_guard<std::mutex> lock(comms_load_mu_);
  if (comms_loaded_ || db_ == nullptr) {
    return;
  }
  comms_loaded_ = true;
  comms_presets_.clear();
  StmtGuard g;
  const char* sql =
      "SELECT preset_id, flair, category, subject, body, signoff "
      "FROM comms_presets ORDER BY flair, category, preset_id";
  if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
    return;
  }
  while (sqlite3_step(g.stmt) == SQLITE_ROW) {
    sim::CommsPreset p;
    p.id = ColText(g.stmt, 0);
    p.flair = ColText(g.stmt, 1);
    p.category = ColText(g.stmt, 2);
    p.subject = ColText(g.stmt, 3);
    p.body = ColText(g.stmt, 4);
    p.signoff = ColText(g.stmt, 5);
    comms_presets_.push_back(std::move(p));
  }
}

const std::vector<sim::CommsPreset>& WorldDb::CommsPresets() const {
  EnsureCommsLoaded();
  return comms_presets_;
}

sim::WorldSimDefs WorldDb::BuildWorldSimDefs() const {
  EnsureGarrisonsLoaded();
  EnsureHustlesLoaded();
  EnsureSimV3Loaded();

  sim::WorldSimDefs defs;
  defs.hustle_sites = hustle_sites_;
  for (const auto& faction : factions_) {
    defs.highest_world_faction_id = std::max(defs.highest_world_faction_id, faction.faction_id);
  }
  defs.territory.links = territory_node_links_;

  if (!revenue_streams_.empty()) {
    defs.economy.revenue_streams = revenue_streams_;
  }
  if (!special_tech_defs_.tracks.empty()) {
    defs.economy.special_tech = special_tech_defs_;
  }
  defs.politics.policy_options = sim::DefaultFactionPolicyOptions();
  defs.politics.city_policies = sim::DefaultCityPolicyDefs();

  // Build sub-district definitions from world.db sub_territories.
  for (const auto& st : sub_territories_) {
    sim::SubDistrictDef sd;
    sd.sub_district_id = st.sub_territory_id;
    sd.code = st.code;
    sd.district_id = st.district_id;
    sd.min_hold_influence = 0;
    defs.territory.sub_districts.push_back(sd);
  }

  // Build adjacency map from baked territory_node_links.
  std::unordered_map<int32_t, std::vector<int32_t>> adj_map;
  for (const auto& lnk : territory_node_links_) {
    adj_map[lnk.node_a].push_back(lnk.node_b);
    adj_map[lnk.node_b].push_back(lnk.node_a);
  }

  defs.territory.nodes.reserve(garrison_nodes_.size());
  defs.economy.nodes.reserve(garrison_nodes_.size());
  for (const auto& gn : garrison_nodes_) {
    const int32_t sd_id = std::max(1, FindNearestSubTerritory(gn.area_pos.x, gn.area_pos.y));
    const int32_t inf = sim::ComputeNodeInfluence(gn.size, gn.is_hq);

    sim::TerritoryNodeDef tnd;
    tnd.node_id = gn.node_id;
    tnd.code = gn.code;
    tnd.size = gn.size;
    tnd.type = gn.type;
    tnd.is_hq = gn.is_hq;
    tnd.is_logistics = gn.is_logistics;
    tnd.is_meeting_spot = gn.is_meeting_spot;
    tnd.sub_district_id = sd_id;
    tnd.influence = inf;
    tnd.x = gn.area_pos.x;
    tnd.y = gn.area_pos.y;
    tnd.z = gn.area_pos.z;
    tnd.initial_controller_faction_id = gn.initial_faction_id;
    tnd.initial_title_faction_id =
        (gn.initial_faction_id == sim::kTerritoryScavFactionId) ? 0 : gn.initial_faction_id;
    defs.territory.nodes.push_back(std::move(tnd));

    sim::EconomyNodeDef end;
    end.node_id = gn.node_id;
    end.size = gn.size;
    end.type = gn.type;
    end.is_hq = gn.is_hq;
    end.is_logistics = gn.is_logistics;
    end.sub_district_id = sd_id;
    if (const auto ait = adj_map.find(gn.node_id); ait != adj_map.end()) {
      end.adjacent_node_ids = ait->second;
    }
    defs.economy.nodes.push_back(std::move(end));
  }

  return defs;
}

namespace {

struct CanonicalBlocSeed {
  const char* display_name = "";
  double demand = 40.0;
  double severity = 1.0;
  double base_daily_influence = 1.0;
  double satisfaction = 75.0;
  double target_weight = 1.0;
  std::vector<const char*> traits;
  std::vector<const char*> preferred_node_codes;
};

// Canonical Day-0 internal blocs grounded in docs/research/factions/politics/*.md.
// Index 0 is always the leading bloc (holds HQ/primary stronghold and >= 50% influence).
std::vector<CanonicalBlocSeed> CanonicalBlocsForFaction(int32_t faction_id) {
  switch (faction_id) {
    case 1: // Maelstrom
      return {
          {"Royce's Chrome Loyalists", 45.0, 1.10, 2.0, 80.0, 0.56, {}, {}},
          {"Brick's Old Guard", 22.0, 1.25, 1.0, 58.0, 0.25, {}, {"loc_q003_meat_factory"}},
          {"Totentanz Borgs", 15.0, 1.10, 1.0, 72.0, 0.19, {}, {"loc_sts_wat_nid_04_netrunner_hideout"}},
      };
    case 2: // Tyger Claws
      return {
          {"Hiromi's Enforcers", 45.0, 1.00, 2.0, 80.0, 0.56, {}, {}},
          {"Wakako's Parlor Syndicate", 18.0, 1.05, 1.0, 74.0, 0.24, {},
           {"loc_sq017_pachinko_lounge", "loc_q112_market_area", "loc_sts_wbr_hil_07"}},
          {"Clouds & Street Crews", 16.0, 1.15, 1.0, 66.0, 0.20, {},
           {"loc_q105_dollhouse", "loc_q105_jigjig_street"}},
      };
    case 3: // Valentinos
      return {
          {"El Coyote Old Guard", 48.0, 1.00, 2.0, 80.0, 0.60, {}, {}},
          {"Glen Street Crews", 28.0, 1.10, 1.0, 70.0, 0.40, {}, {"loc_sts_hey_gle_04"}},
      };
    case 4: // 6th Street
      return {
          {"Gunner's Veterans", 48.0, 1.10, 2.0, 79.0, 0.60, {}, {}},
          {"Rancho Patrol Militia", 28.0, 1.15, 1.0, 67.0, 0.40, {},
           {"loc_sts_std_rcr_04", "hustle_std_rcr_08"}},
      };
    case 5: // Voodoo Boys
      return {
          {"Brigitte's Netrunners", 48.0, 1.15, 2.0, 78.0, 0.60, {}, {}},
          {"Placide's Coastview Watch", 28.0, 1.20, 1.0, 68.0, 0.40, {},
           {"loc_q110_surroundings", "loc_sts_ep1_12"}},
      };
    case 6: // Animals
      return {
          {"Sasquatch's Alpha Pack", 48.0, 1.05, 2.0, 80.0, 0.60, {}, {}},
          {"GIM Muscle Crews", 28.0, 1.10, 1.0, 71.0, 0.40, {}, {"loc_sts_pac_wwd_05_paint_factory"}},
      };
    case 7: // Scavengers (loose cells; Special archetype never enters civil war)
      return {
          {"Night City Scav Cells", 20.0, 0.80, 1.0, 75.0, 0.60, {}, {}},
          {"Outskirt Scraper Packs", 15.0, 0.80, 1.0, 72.0, 0.40, {},
           {"loc_sts_bls_ina_11", "loc_sts_ep1_03"}},
      };
    case 8: // Wraiths
      return {
          {"Shiv Raiders", 45.0, 1.15, 2.0, 77.0, 0.60, {}, {}},
          {"Rocky Ridge Outriders", 28.0, 1.20, 1.0, 66.0, 0.40, {},
           {"loc_q103_mine_ambush", "loc_q103_ghost_town"}},
      };
    case 9: // Aldecaldos
      return {
          {"Saul's Council", 48.0, 1.00, 2.0, 78.0, 0.58, {}, {}},
          {"Panam's Outriders", 28.0, 1.20, 1.0, 63.0, 0.42, {}, {"loc_q103_roadhouse"}},
      };
    case 10: // Barghest
      return {
          {"Hansen's Black Sapphire Command", 48.0, 1.10, 2.0, 81.0, 0.60, {}, {}},
          {"Stadium Quartermasters", 28.0, 1.15, 1.0, 69.0, 0.40, {},
           {"loc_pr_stadium", "loc_sts_ep1_10"}},
      };
    case 11: // The Mox
      return {
          {"Susie Q's Lizzie's Core", 50.0, 1.00, 2.0, 79.0, 0.65, {}, {}},
          {"Street Protectors", 25.0, 1.15, 1.0, 66.0, 0.35, {}, {"loc_sts_wat_nid_01"}},
      };
    case 20: // Arasaka
      return {
          {"Yorinobu's Corporate Guard", 45.0, 1.10, 2.0, 79.0, 0.58, {}, {}},
          {"Counter-Intelligence", 16.0, 1.30, 1.0, 64.0, 0.22, {}, {"loc_q113_arasaka_estate"}},
          {"Arasaka Industrial & SpecOps", 16.0, 1.15, 1.0, 72.0, 0.20, {},
           {"loc_q112_arasaka_industrial_park_warehouse"}},
      };
    case 21: // Militech
      return {
          {"Regional Operations", 48.0, 1.05, 2.0, 80.0, 0.58, {}, {}},
          {"Badlands Border Command", 28.0, 1.15, 1.0, 71.0, 0.42, {},
           {"loc_sts_bls_ina_05", "loc_sts_bla_ina_04", "loc_q114_tunnel_site",
            "hustle_bls_ina_se1_05"}},
      };
    case 22: // Kang Tao (single-node core)
      return {
          {"Kang Tao Directorate", 40.0, 1.00, 2.0, 80.0, 1.00, {}, {}},
      };
    case 23: // Biotechnica (single-node core)
      return {
          {"Biotechnica Core", 40.0, 1.00, 2.0, 80.0, 1.00, {}, {}},
      };
    case 50: // NCPD
      return {
          {"Precinct Patrols", 45.0, 1.00, 2.0, 76.0, 0.54, {}, {}},
          {"MaxTac", 25.0, 2.00, 1.0, 78.0, 0.29, {"elite_response"},
           {"loc_mq062", "loc_sts_std_rcr_02", "loc_q000_roadhouse_town"}},
          {"NCPD Detectives", 14.0, 1.15, 1.0, 68.0, 0.17, {}, {"loc_sq021_police_lab"}},
      };
    default:
      return {};
  }
}

struct SeededBlocPlan {
  int32_t bloc_id = 0;
  int32_t base_influence = 1;
  double target_weight = 1.0;
  std::vector<std::string> preferred_node_codes;
};

// Deterministically distributes each faction's starting territory nodes across its seeded blocs
// and recomputes per-bloc reserve manpower + Economy active_manpower.
// Guarantees:
// - HQ (or highest-influence non-claimed stronghold) goes to the leading bloc (index 0).
// - Leading bloc holds >= 50% of total faction influence (nodes + base_daily_influence).
// - Every bloc holds >= 1 node whenever faction node_count >= bloc_count.
void DistributeInitialNodesAndManpower(
    const sim::WorldSimEngine& engine,
    sim::WorldSimState& state,
    const std::unordered_map<int32_t, std::vector<SeededBlocPlan>>& plans_by_faction) {
  constexpr int32_t kMinimumInitialBlocReserve = 12;

  struct NodeSlot {
    size_t runtime_idx = 0;
    int32_t node_id = 0;
    int32_t influence = 1;
    bool is_hq = false;
    std::string code;
  };

  std::unordered_map<int32_t, std::vector<NodeSlot>> nodes_by_faction;
  for (size_t i = 0; i < state.territory.nodes.size(); ++i) {
    const auto& tn = state.territory.nodes[i];
    if (tn.controller_faction_id <= 0) {
      continue;
    }
    const auto* ndef = engine.Territory().FindNodeDef(tn.node_id);
    NodeSlot slot;
    slot.runtime_idx = i;
    slot.node_id = tn.node_id;
    slot.influence = (ndef != nullptr) ? std::max(1, ndef->influence) : 1;
    slot.is_hq = (ndef != nullptr) && ndef->is_hq;
    slot.code = (ndef != nullptr) ? ndef->code : std::string{};
    nodes_by_faction[tn.controller_faction_id].push_back(std::move(slot));
  }

  for (auto& [fid, slots] : nodes_by_faction) {
    const auto pit = plans_by_faction.find(fid);
    if (pit == plans_by_faction.end() || pit->second.size() <= 1U || slots.empty()) {
      continue;
    }
    const auto& plans = pit->second;
    const size_t bloc_count = plans.size();

    std::sort(slots.begin(), slots.end(), [](const NodeSlot& a, const NodeSlot& b) {
      if (a.is_hq != b.is_hq) return a.is_hq > b.is_hq;
      if (a.influence != b.influence) return a.influence > b.influence;
      return a.node_id < b.node_id;
    });

    int32_t total_inf = 0;
    double total_weight = 0.0;
    for (const auto& p : plans) {
      total_inf += p.base_influence;
      total_weight += p.target_weight;
    }
    for (const auto& s : slots) {
      total_inf += s.influence;
    }
    const int32_t min_leading_inf = (total_inf + 1) / 2;
    const int32_t max_non_leading_inf = total_inf - min_leading_inf;

    std::vector<int32_t> assigned(slots.size(), -1);
    std::vector<int32_t> bloc_node_inf(bloc_count, 0);
    std::vector<size_t> bloc_node_cnt(bloc_count, 0);
    int32_t non_leading_inf = 0;
    for (size_t b = 1; b < bloc_count; ++b) {
      non_leading_inf += plans[b].base_influence;
    }

    std::unordered_set<std::string> non_leading_prefs;
    for (size_t b = 1; b < bloc_count; ++b) {
      for (const auto& code : plans[b].preferred_node_codes) {
        non_leading_prefs.insert(code);
      }
    }

    // Step 1: Anchor HQ (or highest-influence non-claimed stronghold) onto the leading bloc.
    size_t primary_idx = 0;
    if (!slots[0].is_hq) {
      const int32_t max_inf = slots[0].influence;
      for (size_t i = 0; i < slots.size() && slots[i].influence == max_inf; ++i) {
        if (!non_leading_prefs.contains(slots[i].code)) {
          primary_idx = i;
          break;
        }
      }
    }
    assigned[primary_idx] = 0;
    bloc_node_inf[0] += slots[primary_idx].influence;
    bloc_node_cnt[0] += 1;

    // Helper: minimum node influence needed to guarantee >= 1 node for each other empty non-leading bloc.
    auto min_reserve_for_other_empty = [&](size_t target_bloc, size_t candidate_idx) -> int32_t {
      if (slots.size() < bloc_count) {
        return 0;
      }
      size_t other_empty = 0;
      for (size_t ob = 1; ob < bloc_count; ++ob) {
        if (ob != target_bloc && bloc_node_cnt[ob] == 0) {
          ++other_empty;
        }
      }
      if (other_empty == 0) {
        return 0;
      }
      std::vector<int32_t> avail;
      avail.reserve(slots.size());
      for (size_t i = 0; i < slots.size(); ++i) {
        if (assigned[i] == -1 && i != candidate_idx) {
          avail.push_back(slots[i].influence);
        }
      }
      if (avail.size() < other_empty) {
        return std::numeric_limits<int32_t>::max() / 4;
      }
      std::sort(avail.begin(), avail.end());
      int32_t sum = 0;
      for (size_t k = 0; k < other_empty; ++k) {
        sum += avail[k];
      }
      return sum;
    };

    // Step 2: Pre-assign lore-preferred nodes to non-leading blocs without breaking leading majority.
    for (size_t b = 1; b < bloc_count; ++b) {
      for (const auto& pref_code : plans[b].preferred_node_codes) {
        for (size_t i = 0; i < slots.size(); ++i) {
          if (assigned[i] != -1 || slots[i].code != pref_code) {
            continue;
          }
          const int32_t reserve = min_reserve_for_other_empty(b, i);
          if (non_leading_inf + slots[i].influence + reserve <= max_non_leading_inf) {
            assigned[i] = static_cast<int32_t>(b);
            bloc_node_inf[b] += slots[i].influence;
            bloc_node_cnt[b] += 1;
            non_leading_inf += slots[i].influence;
          }
          break;
        }
      }
    }

    std::vector<double> target_inf(bloc_count, 1.0);
    for (size_t b = 0; b < bloc_count; ++b) {
      target_inf[b] = static_cast<double>(total_inf) *
                      (plans[b].target_weight / std::max(1e-6, total_weight));
    }
    target_inf[0] = std::max(target_inf[0], static_cast<double>(min_leading_inf));

    // Step 3: Ensure every non-leading bloc receives >= 1 node when node_count >= bloc_count.
    if (slots.size() >= bloc_count) {
      for (size_t b = 1; b < bloc_count; ++b) {
        if (bloc_node_cnt[b] > 0) {
          continue;
        }
        size_t best_idx = slots.size();
        double best_err = std::numeric_limits<double>::infinity();
        for (size_t i = 0; i < slots.size(); ++i) {
          if (assigned[i] != -1) {
            continue;
          }
          const int32_t reserve = min_reserve_for_other_empty(b, i);
          if (non_leading_inf + slots[i].influence + reserve > max_non_leading_inf) {
            continue;
          }
          const double after =
              static_cast<double>(plans[b].base_influence + bloc_node_inf[b] + slots[i].influence);
          const double err = std::abs(after - target_inf[b]);
          if (err + 1e-9 < best_err) {
            best_err = err;
            best_idx = i;
          }
        }
        if (best_idx < slots.size()) {
          assigned[best_idx] = static_cast<int32_t>(b);
          bloc_node_inf[b] += slots[best_idx].influence;
          bloc_node_cnt[b] += 1;
          non_leading_inf += slots[best_idx].influence;
        }
      }
    }

    // Step 4: Distribute remaining nodes proportionally by target influence deficit.
    for (size_t i = 0; i < slots.size(); ++i) {
      if (assigned[i] != -1) {
        continue;
      }
      size_t best_b = 0;
      double best_deficit = -std::numeric_limits<double>::infinity();
      for (size_t b = 0; b < bloc_count; ++b) {
        if (b > 0 && non_leading_inf + slots[i].influence > max_non_leading_inf) {
          continue;
        }
        const double cur = static_cast<double>(plans[b].base_influence + bloc_node_inf[b]);
        const double deficit = (target_inf[b] - cur) / std::max(1.0, target_inf[b]);
        if (deficit > best_deficit + 1e-9) {
          best_deficit = deficit;
          best_b = b;
        }
      }
      assigned[i] = static_cast<int32_t>(best_b);
      bloc_node_inf[best_b] += slots[i].influence;
      bloc_node_cnt[best_b] += 1;
      if (best_b > 0) {
        non_leading_inf += slots[i].influence;
      }
    }

    for (size_t i = 0; i < slots.size(); ++i) {
      const size_t b = (assigned[i] >= 0) ? static_cast<size_t>(assigned[i]) : 0U;
      state.territory.nodes[slots[i].runtime_idx].bloc_id = plans[b].bloc_id;
    }
  }

  // Recompute per-bloc reserve manpower from distributed node influence and sync Economy.
  for (auto& bm : state.military.blocs) {
    const int32_t bloc_inf =
        engine.Territory().ComputeBlocInfluence(state.territory, bm.faction_id, bm.bloc_id);
    bm.reserve_manpower = std::max(kMinimumInitialBlocReserve, bloc_inf * 4);
  }
  const auto mctx = engine.BuildMilitaryContext(state);
  for (auto& ef : state.economy.factions) {
    ef.active_manpower =
        engine.Military().ComputeFactionActiveHumanManpower(state.military, ef.faction_id, mctx);
  }
}

} // namespace

sim::WorldSimState WorldDb::BuildInitialWorldSimState(
    const sim::WorldSimEngine& engine,
    uint64_t rng_seed,
    int32_t start_game_seconds) const {
  EnsureGarrisonsLoaded();
  EnsureSimV3Loaded();

  std::unordered_set<int32_t> fid_set;
  std::unordered_map<int32_t, int32_t> node_count_by_faction;
  for (const auto& gn : garrison_nodes_) {
    if (gn.initial_faction_id > 0) {
      fid_set.insert(gn.initial_faction_id);
      node_count_by_faction[gn.initial_faction_id] += 1;
    }
  }
  std::vector<int32_t> sorted_fids(fid_set.begin(), fid_set.end());
  std::sort(sorted_fids.begin(), sorted_fids.end());

  std::vector<sim::FactionPolitics> factions;
  std::vector<sim::BlocRuntime> blocs;
  std::unordered_map<int32_t, std::vector<SeededBlocPlan>> bloc_plans_by_faction;
  std::unordered_map<int32_t, sim::FactionTechTiers> start_tech;
  int32_t next_bloc_id = 1;

  for (int32_t fid : sorted_fids) {
    const auto prof = sim::GetFactionPillarProfile(fid);
    const auto* wf = FindFaction(fid);
    sim::FactionPolitics fp;
    fp.faction_id = fid;
    fp.archetype = prof.archetype;
    fp.original_display_name =
        (wf != nullptr) ? wf->display_name : ("Faction " + std::to_string(fid));
    fp.display_name = fp.original_display_name;
    fp.government = sim::DefaultGovernmentForArchetype(prof.archetype);
    fp.leader_person_id = fid * 10;
    fp.leading_bloc_id = next_bloc_id;
    fp.political_influence = 50.0;
    factions.push_back(fp);

    const auto canonical = CanonicalBlocsForFaction(fid);
    const int32_t node_count = node_count_by_faction[fid];
    if (!canonical.empty()) {
      const size_t seed_count =
          (node_count >= 2) ? std::min(canonical.size(), static_cast<size_t>(node_count)) : 1U;
      auto& plans = bloc_plans_by_faction[fid];
      plans.reserve(seed_count);
      for (size_t idx = 0; idx < seed_count; ++idx) {
        const auto& spec = canonical[idx];
        sim::BlocRuntime br;
        br.bloc_id = next_bloc_id++;
        br.faction_id = fid;
        br.display_name = spec.display_name;
        br.leader_person_id = fid * 10 + static_cast<int32_t>(idx);
        br.demand = spec.demand;
        br.severity = spec.severity;
        br.base_daily_influence = spec.base_daily_influence;
        br.satisfaction = spec.satisfaction;
        for (const char* trait : spec.traits) {
          br.traits.emplace_back(trait);
        }
        if (fid == 50 && seed_count == 1U &&
            std::find(br.traits.begin(), br.traits.end(), "elite_response") == br.traits.end()) {
          br.traits.emplace_back("elite_response");
        }
        blocs.push_back(std::move(br));

        SeededBlocPlan plan;
        plan.bloc_id = blocs.back().bloc_id;
        plan.base_influence = std::max(1, static_cast<int32_t>(std::llround(spec.base_daily_influence)));
        plan.target_weight = spec.target_weight;
        for (const char* code : spec.preferred_node_codes) {
          plan.preferred_node_codes.emplace_back(code);
        }
        plans.push_back(std::move(plan));
      }
    } else {
      sim::BlocRuntime br;
      br.bloc_id = next_bloc_id++;
      br.faction_id = fid;
      br.display_name = fp.original_display_name + " Core";
      br.leader_person_id = fp.leader_person_id;
      br.demand = 40.0;
      br.severity = 1.0;
      br.base_daily_influence = 2.0;
      br.satisfaction = 80.0;
      if (fid == 50) {
        br.traits.emplace_back("elite_response");
      }
      blocs.push_back(std::move(br));
    }

    start_tech[fid] = GetFactionStartingTech(fid);
  }

  // Canonical Day-0 lore rivalries: these pairs start Hostile so campaigns open on real flashpoints.
  constexpr std::array<std::pair<int32_t, int32_t>, 6> kDay0Rivalries = {{
      {20, 21},  // Arasaka vs Militech
      {2, 11},   // Tyger Claws vs The Mox
      {3, 4},    // Valentinos vs 6th Street
      {8, 9},    // Wraiths vs Aldecaldos
      {5, 10},   // Voodoo Boys vs Barghest
      {1, 2},    // Maelstrom vs Tyger Claws
  }};
  std::vector<sim::PairRelationState> relations;
  for (const auto& [a, b] : kDay0Rivalries) {
    if (fid_set.contains(a) && fid_set.contains(b)) {
      sim::PairRelationState rel;
      rel.faction_a = std::min(a, b);
      rel.faction_b = std::max(a, b);
      rel.level = sim::RelationLevel::Hostile;
      rel.rivalry = true;
      relations.push_back(rel);
    }
  }

  auto state = engine.CreateInitialState(
      rng_seed, start_game_seconds, std::move(factions), std::move(blocs), std::move(relations),
      start_tech, garrison_nodes_);
  DistributeInitialNodesAndManpower(engine, state, bloc_plans_by_faction);
  if (!market_ticker_seeds_.empty()) {
    state.market.tickers = market_ticker_seeds_;
  }
  return state;
}

std::vector<sim::TerritoryDef> WorldDb::BuildTerritoryDefs() const {
  std::vector<sim::TerritoryDef> out;
  out.reserve(control_centers_.size());
  for (const auto& st : sub_territories_) {
    if (!cc_by_st_index_.contains(st.sub_territory_id)) {
      continue;
    }
    out.push_back(sim::TerritoryDef{
        st.sub_territory_id,
        st.district_id,
        st.initial_owner_faction_id,
        st.base_income_per_cycle,
        st.defense_rating,
    });
  }
  return out;
}

const WorldFaction* WorldDb::FindFaction(int32_t faction_id) const {
  const auto it = faction_index_.find(faction_id);
  return it != faction_index_.end() ? &factions_[it->second] : nullptr;
}

const WorldDistrict* WorldDb::FindDistrict(int32_t district_id) const {
  const auto it = district_index_.find(district_id);
  return it != district_index_.end() ? &districts_[it->second] : nullptr;
}

const WorldSubTerritory* WorldDb::FindSubTerritory(int32_t sub_territory_id) const {
  const auto it = sub_territory_index_.find(sub_territory_id);
  return it != sub_territory_index_.end() ? &sub_territories_[it->second] : nullptr;
}

const WorldControlCenter* WorldDb::FindControlCenterBySubTerritory(int32_t sub_territory_id) const {
  const auto it = cc_by_st_index_.find(sub_territory_id);
  return it != cc_by_st_index_.end() ? &control_centers_[it->second] : nullptr;
}

int32_t WorldDb::LookupSubTerritoryAt(double x, double y) const {
  if (cell_size_m_ <= 0.0) {
    return 0;
  }
  const int32_t cx = static_cast<int32_t>(std::floor(x / cell_size_m_));
  const int32_t cy = static_cast<int32_t>(std::floor(y / cell_size_m_));
  const auto it = cell_grid_.find(PackCellKey(cx, cy));
  return it != cell_grid_.end() ? it->second : 0;
}

int32_t WorldDb::FindNearestSubTerritory(double x, double y) const {
  int32_t best_id = 0;
  double best_d2 = 0.0;
  for (const auto& cc : control_centers_) {
    const double dx = cc.x - x;
    const double dy = cc.y - y;
    const double d2 = dx * dx + dy * dy;
    if (best_id == 0 || d2 < best_d2) {
      best_id = cc.sub_territory_id;
      best_d2 = d2;
    }
  }
  return best_id;
}

int32_t WorldDb::FindNearestRivalSubTerritory(
    double x,
    double y,
    int32_t exclude_faction_id,
    const std::vector<sim::TerritoryRuntime>& territories) const {
  int32_t best_id = 0;
  double best_d2 = 0.0;
  for (const auto& t : territories) {
    if (t.owner_faction_id == exclude_faction_id) {
      continue;
    }
    const auto* cc = FindControlCenterBySubTerritory(t.sub_territory_id);
    if (cc == nullptr) {
      continue;
    }
    const double dx = cc->x - x;
    const double dy = cc->y - y;
    const double d2 = dx * dx + dy * dy;
    if (best_id == 0 || d2 < best_d2) {
      best_id = t.sub_territory_id;
      best_d2 = d2;
    }
  }
  return best_id;
}

std::vector<int32_t> WorldDb::QuerySpawnPointsNear(
    double x, double y, double z, double radius_m) const {
  std::vector<int32_t> out;
  if (db_ == nullptr || radius_m <= 0.0) {
    return out;
  }
  StmtGuard g;
  const char* sql =
      "SELECT sp.spawn_point_id, sp.x, sp.y, sp.z "
      "FROM spawn_point_rtree rt "
      "JOIN spawn_points sp ON sp.spawn_point_id = rt.id "
      "WHERE rt.min_x <= ?1 AND rt.max_x >= ?2 AND rt.min_y <= ?3 AND rt.max_y >= ?4";
  if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
    return out;
  }
  sqlite3_bind_double(g.stmt, 1, x + radius_m);
  sqlite3_bind_double(g.stmt, 2, x - radius_m);
  sqlite3_bind_double(g.stmt, 3, y + radius_m);
  sqlite3_bind_double(g.stmt, 4, y - radius_m);
  const double r2 = radius_m * radius_m;
  while (sqlite3_step(g.stmt) == SQLITE_ROW) {
    const double dx = sqlite3_column_double(g.stmt, 1) - x;
    const double dy = sqlite3_column_double(g.stmt, 2) - y;
    const double dz = sqlite3_column_double(g.stmt, 3) - z;
    if ((dx * dx + dy * dy + dz * dz) <= r2) {
      out.push_back(sqlite3_column_int(g.stmt, 0));
    }
  }
  return out;
}

const std::vector<WorldRoadChunk>& WorldDb::RoadChunks() const {
  EnsureRoadsLoaded();
  return road_chunks_;
}

const std::vector<WorldRoadNode>& WorldDb::RoadNodes() const {
  EnsureRoadsLoaded();
  return road_nodes_;
}

size_t WorldDb::RoadEdgeCount() const {
  EnsureRoadsLoaded();
  return road_adj_edges_.size();
}

const WorldRoadChunk* WorldDb::FindRoadChunk(int32_t chunk_id) const {
  EnsureRoadsLoaded();
  const auto it = road_chunk_index_.find(chunk_id);
  return it != road_chunk_index_.end() ? &road_chunks_[it->second] : nullptr;
}

const WorldRoadNode* WorldDb::FindRoadNode(int32_t node_id) const {
  EnsureRoadsLoaded();
  const auto it = road_node_index_.find(node_id);
  return it != road_node_index_.end() ? &road_nodes_[it->second] : nullptr;
}

std::vector<int32_t> WorldDb::QueryRoadChunksNear(
    double x, double y, double radius_m) const {
  std::vector<int32_t> out;
  if (db_ == nullptr || radius_m <= 0.0) {
    return out;
  }
  StmtGuard g;
  const char* sql =
      "SELECT id FROM road_chunk_rtree "
      "WHERE min_x <= ?1 AND max_x >= ?2 AND min_y <= ?3 AND max_y >= ?4 "
      "ORDER BY id";
  if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
    return out;
  }
  sqlite3_bind_double(g.stmt, 1, x + radius_m);
  sqlite3_bind_double(g.stmt, 2, x - radius_m);
  sqlite3_bind_double(g.stmt, 3, y + radius_m);
  sqlite3_bind_double(g.stmt, 4, y - radius_m);
  while (sqlite3_step(g.stmt) == SQLITE_ROW) {
    out.push_back(sqlite3_column_int(g.stmt, 0));
  }
  return out;
}

int32_t WorldDb::FindNearestRoadNode(
    double x, double y, double z, double max_radius_m) const {
  EnsureRoadsLoaded();
  if (road_nodes_.empty() || max_radius_m <= 0.0 || road_chunk_xy_m_ <= 0.0) {
    return 0;
  }
  const int32_t cx = static_cast<int32_t>(std::floor(x / road_chunk_xy_m_));
  const int32_t cy = static_cast<int32_t>(std::floor(y / road_chunk_xy_m_));
  const int32_t max_ring = static_cast<int32_t>(std::ceil(max_radius_m / road_chunk_xy_m_));
  const double max_r2 = max_radius_m * max_radius_m;

  int32_t best_node_id = 0;
  double best_d2 = max_r2;

  for (int32_t ring = 0; ring <= max_ring; ++ring) {
    // Lower bound on XY distance to any cell at this Chebyshev ring.
    if (ring >= 2) {
      const double min_ring_dist = static_cast<double>(ring - 1) * road_chunk_xy_m_;
      if (best_node_id != 0 && (min_ring_dist * min_ring_dist) > best_d2) {
        break;
      }
    }
    for (int32_t dx_c = -ring; dx_c <= ring; ++dx_c) {
      for (int32_t dy_c = -ring; dy_c <= ring; ++dy_c) {
        if (ring > 0 && std::abs(dx_c) != ring && std::abs(dy_c) != ring) {
          continue;
        }
        const auto it = road_nodes_by_xy_cell_.find(PackCellKey(cx + dx_c, cy + dy_c));
        if (it == road_nodes_by_xy_cell_.end()) {
          continue;
        }
        for (const uint32_t idx : it->second) {
          const auto& n = road_nodes_[idx];
          const double dx = n.x - x;
          const double dy = n.y - y;
          const double dz = n.z - z;
          const double d2 = dx * dx + dy * dy + dz * dz;
          if (d2 <= max_r2 &&
              (best_node_id == 0 || d2 < best_d2 ||
               (d2 == best_d2 && n.node_id < best_node_id))) {
            best_d2 = d2;
            best_node_id = n.node_id;
          }
        }
      }
    }
  }
  return best_node_id;
}

RoadPathResult WorldDb::FindRoadPath(int32_t start_node_id, int32_t goal_node_id) const {
  EnsureRoadsLoaded();
  RoadPathResult res;
  const auto it_start = road_node_index_.find(start_node_id);
  const auto it_goal = road_node_index_.find(goal_node_id);
  if (it_start == road_node_index_.end() || it_goal == road_node_index_.end() ||
      road_adj_offset_.size() != road_nodes_.size() + 1U) {
    return res;
  }
  const uint32_t s_idx = it_start->second;
  const uint32_t g_idx = it_goal->second;
  if (s_idx == g_idx) {
    const auto& n = road_nodes_[s_idx];
    res.found = true;
    res.waypoints.push_back(RoadPathWaypoint{n.node_id, n.chunk_id, n.x, n.y, n.z, 54.0f, false});
    return res;
  }

  const size_t n_count = road_nodes_.size();
  const auto& goal_n = road_nodes_[g_idx];
  const double inv_max_speed = 1.0 / std::max(road_max_speed_mps_, 1.0);
  auto heuristic = [&](uint32_t idx) -> double {
    const auto& n = road_nodes_[idx];
    const double dx = goal_n.x - n.x;
    const double dy = goal_n.y - n.y;
    const double dz = goal_n.z - n.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz) * inv_max_speed;
  };

  constexpr uint32_t kInvalidIdx = std::numeric_limits<uint32_t>::max();
  constexpr double kInf = std::numeric_limits<double>::infinity();
  std::vector<double> g_cost(n_count, kInf);
  std::vector<uint32_t> prev_node(n_count, kInvalidIdx);
  std::vector<uint32_t> prev_edge(n_count, kInvalidIdx);

  struct QueueEntry {
    double f;
    double g;
    uint32_t idx;
    bool operator>(const QueueEntry& other) const {
      return f > other.f || (f == other.f && idx > other.idx);
    }
  };
  std::priority_queue<QueueEntry, std::vector<QueueEntry>, std::greater<QueueEntry>> open;

  g_cost[s_idx] = 0.0;
  open.push(QueueEntry{heuristic(s_idx), 0.0, s_idx});

  while (!open.empty()) {
    const QueueEntry cur = open.top();
    open.pop();
    if (cur.g > g_cost[cur.idx]) {
      continue;
    }
    if (cur.idx == g_idx) {
      break;
    }
    const uint32_t edge_begin = road_adj_offset_[cur.idx];
    const uint32_t edge_end = road_adj_offset_[cur.idx + 1U];
    for (uint32_t ei = edge_begin; ei < edge_end; ++ei) {
      const auto& e = road_adj_edges_[ei];
      const double ng = cur.g + static_cast<double>(e.travel_sec);
      if (ng < g_cost[e.to_idx]) {
        g_cost[e.to_idx] = ng;
        prev_node[e.to_idx] = cur.idx;
        prev_edge[e.to_idx] = ei;
        open.push(QueueEntry{ng + heuristic(e.to_idx), ng, e.to_idx});
      }
    }
  }

  if (!std::isfinite(g_cost[g_idx])) {
    return res;
  }

  std::vector<uint32_t> rev_nodes;
  std::vector<uint32_t> rev_edges;
  for (uint32_t cur = g_idx; cur != kInvalidIdx; cur = prev_node[cur]) {
    rev_nodes.push_back(cur);
    if (prev_edge[cur] != kInvalidIdx) {
      rev_edges.push_back(prev_edge[cur]);
    }
    if (cur == s_idx) {
      break;
    }
  }
  if (rev_nodes.empty() || rev_nodes.back() != s_idx) {
    return res;
  }

  res.found = true;
  res.estimated_seconds = g_cost[g_idx];
  res.waypoints.reserve(rev_nodes.size());
  double total_len = 0.0;
  for (size_t k = rev_nodes.size(); k-- > 0;) {
    const uint32_t ni = rev_nodes[k];
    const auto& n = road_nodes_[ni];
    float sp = 54.0f;
    bool tunnel = false;
    if (k < rev_edges.size()) {
      const auto& e = road_adj_edges_[rev_edges[k]];
      sp = e.speed_kph;
      tunnel = e.is_tunnel != 0;
      total_len += static_cast<double>(e.length_m);
    } else if (!rev_edges.empty()) {
      const auto& first_e = road_adj_edges_[rev_edges.back()];
      sp = first_e.speed_kph;
      tunnel = first_e.is_tunnel != 0;
    }
    res.waypoints.push_back(RoadPathWaypoint{
        n.node_id, n.chunk_id, n.x, n.y, n.z, sp, tunnel});
  }
  res.total_length_m = total_len;
  return res;
}

RoadPathResult WorldDb::FindRoadPathBetween(
    double from_x, double from_y, double from_z,
    double to_x, double to_y, double to_z,
    double snap_radius_m) const {
  const int32_t s_id = FindNearestRoadNode(from_x, from_y, from_z, snap_radius_m);
  const int32_t g_id = FindNearestRoadNode(to_x, to_y, to_z, snap_radius_m);
  if (s_id == 0 || g_id == 0) {
    return RoadPathResult{};
  }
  return FindRoadPath(s_id, g_id);
}

sim::GarrisonRoadStop WorldDb::ResolveNodeRoadStop(int32_t node_id) const {
  EnsureGarrisonsLoaded();
  EnsureRoadsLoaded();
  const auto* gn = FindGarrisonNode(node_id);
  if (gn == nullptr) {
    return sim::GarrisonRoadStop{};
  }
  if (gn->road_stop.valid && road_node_index_.find(gn->road_stop.road_node_id) != road_node_index_.end()) {
    return gn->road_stop;
  }

  // Fallback for nodes not yet curated in node_road_stops.json: prefer the
  // nearest non-tunnel surface road node near staging_pos's elevation grade.
  const double sx = gn->staging_pos.x;
  const double sy = gn->staging_pos.y;
  const double sz = gn->staging_pos.z;
  int32_t best_id = 0;
  double best_score = std::numeric_limits<double>::max();
  for (size_t i = 0; i < road_nodes_.size(); ++i) {
    const auto& rn = road_nodes_[i];
    const double dz = std::abs(rn.z - sz);
    const double dxy = std::hypot(rn.x - sx, rn.y - sy);
    if (dxy > 250.0) {
      continue;
    }
    const uint32_t out_b = road_adj_offset_[i];
    const uint32_t out_e = road_adj_offset_[i + 1U];
    const uint32_t in_b = road_rev_offset_[i];
    const uint32_t in_e = road_rev_offset_[i + 1U];
    if (out_b == out_e || in_b == in_e) {
      continue;
    }
    bool tunnel = false;
    for (uint32_t e = out_b; e < out_e; ++e) {
      if (road_adj_edges_[e].is_tunnel != 0) tunnel = true;
    }
    for (uint32_t e = in_b; e < in_e; ++e) {
      if (road_rev_edges_[e].is_tunnel != 0) tunnel = true;
    }
    if (tunnel) {
      continue;
    }
    const double score = dxy + dz * 12.0;
    if (score < best_score) {
      best_score = score;
      best_id = rn.node_id;
    }
  }
  if (best_id == 0) {
    best_id = FindNearestRoadNode(sx, sy, sz, 750.0);
  }
  if (best_id == 0) {
    return sim::GarrisonRoadStop{};
  }
  const auto* rn = FindRoadNode(best_id);
  if (rn == nullptr) {
    return sim::GarrisonRoadStop{};
  }

  sim::GarrisonRoadStop stop;
  stop.valid = true;
  stop.road_node_id = best_id;
  stop.road_pos = {rn->x, rn->y, rn->z};
  stop.dismount_walk_pos = gn->staging_pos;
  stop.convoy_capacity = 4;
  stop.is_curated = false;

  const auto it_idx = road_node_index_.find(best_id);
  if (it_idx != road_node_index_.end()) {
    const uint32_t idx = it_idx->second;
    const uint32_t out_b = road_adj_offset_[idx];
    const uint32_t out_e = road_adj_offset_[idx + 1U];
    if (out_b < out_e) {
      const auto& nxt = road_nodes_[road_adj_edges_[out_b].to_idx];
      const double dx = nxt.x - rn->x;
      const double dy = nxt.y - rn->y;
      if (dx * dx + dy * dy > 1e-6) {
        constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
        stop.approach_yaw_deg = std::atan2(-dx, dy) * kRadToDeg;
      }
    }
  }
  return stop;
}

RoadPathResult WorldDb::FindRoadPathBetweenNodes(
    int32_t origin_node_id, int32_t dest_node_id) const {
  const auto orig = ResolveNodeRoadStop(origin_node_id);
  const auto dest = ResolveNodeRoadStop(dest_node_id);
  if (!orig.valid || !dest.valid) {
    return RoadPathResult{};
  }
  return FindRoadPath(orig.road_node_id, dest.road_node_id);
}

std::vector<UpstreamRoadAnchor> WorldDb::FindUpstreamRoadAnchors(
    int32_t goal_road_node_id,
    double min_road_dist_m,
    double max_road_dist_m,
    double min_crow_dist_m,
    int32_t max_results) const {
  EnsureRoadsLoaded();
  std::vector<UpstreamRoadAnchor> clean_out;
  std::vector<UpstreamRoadAnchor> fallback_out;
  const auto it_goal = road_node_index_.find(goal_road_node_id);
  if (it_goal == road_node_index_.end() ||
      road_rev_offset_.size() != road_nodes_.size() + 1U ||
      max_results <= 0 || max_road_dist_m <= 0.0) {
    return clean_out;
  }

  const uint32_t g_idx = it_goal->second;
  const auto& goal_n = road_nodes_[g_idx];
  constexpr double kInf = std::numeric_limits<double>::infinity();
  constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
  std::vector<double> dist(road_nodes_.size(), kInf);
  std::vector<uint32_t> next_toward_goal(road_nodes_.size(), std::numeric_limits<uint32_t>::max());

  struct QEntry {
    double d;
    uint32_t idx;
    bool operator>(const QEntry& other) const {
      return d > other.d || (d == other.d && idx > other.idx);
    }
  };
  std::priority_queue<QEntry, std::vector<QEntry>, std::greater<QEntry>> pq;
  dist[g_idx] = 0.0;
  pq.push(QEntry{0.0, g_idx});

  while (!pq.empty()) {
    const QEntry cur = pq.top();
    pq.pop();
    if (cur.d > dist[cur.idx] || cur.d > max_road_dist_m) {
      continue;
    }

    if (cur.idx != g_idx && cur.d >= min_road_dist_m) {
      const auto& n = road_nodes_[cur.idx];
      const double crow = std::hypot(n.x - goal_n.x, n.y - goal_n.y);
      const uint32_t out_begin = road_adj_offset_[cur.idx];
      const uint32_t out_end = road_adj_offset_[cur.idx + 1U];
      const uint32_t out_deg = out_end - out_begin;
      const bool has_in = road_rev_offset_[cur.idx] < road_rev_offset_[cur.idx + 1U];
      const bool has_out = out_deg > 0U;
      if (crow >= min_crow_dist_m && has_in && has_out) {
        double yaw = 0.0;
        if (next_toward_goal[cur.idx] < road_nodes_.size()) {
          const auto& nxt = road_nodes_[next_toward_goal[cur.idx]];
          const double dx = nxt.x - n.x;
          const double dy = nxt.y - n.y;
          if (dx * dx + dy * dy > 1e-6) {
            yaw = std::atan2(-dx, dy) * kRadToDeg;
          }
        }
        // Prefer clean mid-block straight lanes (single outgoing edge >= 20 m)
        // over short intersection stubs/stop-lines where autonomous vehicle AI stalls.
        const bool clean_straight =
            out_deg == 1U &&
            static_cast<double>(road_adj_edges_[out_begin].length_m) >= 20.0;
        const UpstreamRoadAnchor anchor{
            n.node_id,
            n.chunk_id,
            sim::GarrisonPoint{n.x, n.y, n.z},
            yaw,
            cur.d,
            crow,
            clean_straight,
        };
        if (clean_straight) {
          clean_out.push_back(anchor);
          if (static_cast<int32_t>(clean_out.size()) >= max_results) {
            break;
          }
        } else if (static_cast<int32_t>(fallback_out.size()) < max_results) {
          fallback_out.push_back(anchor);
        }
      }
    }

    const uint32_t rb = road_rev_offset_[cur.idx];
    const uint32_t re = road_rev_offset_[cur.idx + 1U];
    for (uint32_t ei = rb; ei < re; ++ei) {
      const auto& e = road_rev_edges_[ei];
      if (e.is_tunnel != 0) {
        continue;
      }
      const double nd = cur.d + static_cast<double>(e.length_m);
      if (nd <= max_road_dist_m && nd < dist[e.to_idx]) {
        dist[e.to_idx] = nd;
        next_toward_goal[e.to_idx] = cur.idx;
        pq.push(QEntry{nd, e.to_idx});
      }
    }
  }
  for (const auto& fb : fallback_out) {
    if (static_cast<int32_t>(clean_out.size()) >= max_results) {
      break;
    }
    clean_out.push_back(fb);
  }
  return clean_out;
}

std::vector<RoadLanePose> WorldDb::SampleUpstreamRoadPositions(
    int32_t anchor_road_node_id,
    int32_t count,
    double spacing_m) const {
  EnsureRoadsLoaded();
  std::vector<RoadLanePose> out;
  const auto it_anchor = road_node_index_.find(anchor_road_node_id);
  if (it_anchor == road_node_index_.end() || count <= 0 ||
      road_rev_offset_.size() != road_nodes_.size() + 1U) {
    return out;
  }

  constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
  const double step_m = std::max(4.0, spacing_m);

  // Build an upstream polyline walking backward along the straightest non-tunnel
  // incoming edges from anchor_road_node_id.
  std::vector<uint32_t> chain;
  chain.push_back(it_anchor->second);
  const double needed_m = step_m * static_cast<double>(count) + 10.0;
  double walked_m = 0.0;
  double prev_dx = 0.0;
  double prev_dy = 0.0;
  bool has_prev_dir = false;

  // Seed initial travel direction from an outgoing edge if available.
  {
    const uint32_t aidx = it_anchor->second;
    const uint32_t ob = road_adj_offset_[aidx];
    const uint32_t oe = road_adj_offset_[aidx + 1U];
    if (ob < oe) {
      const auto& a = road_nodes_[aidx];
      const auto& nxt = road_nodes_[road_adj_edges_[ob].to_idx];
      const double dx = nxt.x - a.x;
      const double dy = nxt.y - a.y;
      const double l = std::hypot(dx, dy);
      if (l > 1e-4) {
        prev_dx = dx / l;
        prev_dy = dy / l;
        has_prev_dir = true;
      }
    }
  }

  uint32_t cur = it_anchor->second;
  while (walked_m < needed_m && chain.size() < 64U) {
    const uint32_t rb = road_rev_offset_[cur];
    const uint32_t re = road_rev_offset_[cur + 1U];
    uint32_t best_prev = std::numeric_limits<uint32_t>::max();
    double best_dot = -2.0;
    double best_len = 0.0;
    double best_dx = 0.0;
    double best_dy = 0.0;
    const auto& cn = road_nodes_[cur];
    for (uint32_t ei = rb; ei < re; ++ei) {
      const auto& e = road_rev_edges_[ei];
      if (e.is_tunnel != 0) continue;
      if (std::find(chain.begin(), chain.end(), e.to_idx) != chain.end()) continue;
      const auto& pn = road_nodes_[e.to_idx];
      const double dx = cn.x - pn.x;
      const double dy = cn.y - pn.y;
      const double l = std::hypot(dx, dy);
      if (l < 1e-4) continue;
      const double ux = dx / l;
      const double uy = dy / l;
      const double dot = has_prev_dir ? (ux * prev_dx + uy * prev_dy) : 1.0;
      if (dot > best_dot) {
        best_dot = dot;
        best_prev = e.to_idx;
        best_len = static_cast<double>(e.length_m);
        best_dx = ux;
        best_dy = uy;
      }
    }
    if (best_prev == std::numeric_limits<uint32_t>::max()) {
      break;
    }
    chain.push_back(best_prev);
    walked_m += best_len;
    prev_dx = best_dx;
    prev_dy = best_dy;
    has_prev_dir = true;
    cur = best_prev;
  }

  // Compute cumulative arc distances backward from anchor (chain[0]).
  std::vector<double> cum(chain.size(), 0.0);
  for (size_t i = 1; i < chain.size(); ++i) {
    const auto& a = road_nodes_[chain[i - 1U]];
    const auto& b = road_nodes_[chain[i]];
    cum[i] = cum[i - 1U] + std::sqrt(
        (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
  }

  out.reserve(static_cast<size_t>(count));
  for (int32_t k = 0; k < count; ++k) {
    const double target_back = step_m * static_cast<double>(k);
    if (chain.size() == 1U) {
      const auto& n0 = road_nodes_[chain[0]];
      const double yaw = has_prev_dir ? std::atan2(-prev_dx, prev_dy) * kRadToDeg : 0.0;
      const double px = has_prev_dir ? (n0.x - prev_dx * target_back) : n0.x;
      const double py = has_prev_dir ? (n0.y - prev_dy * target_back) : n0.y;
      out.push_back(RoadLanePose{n0.node_id, sim::GarrisonPoint{px, py, n0.z}, yaw});
      continue;
    }

    size_t seg = 0;
    while (seg + 1U < chain.size() && cum[seg + 1U] < target_back) {
      ++seg;
    }
    if (seg + 1U >= chain.size()) {
      // Extrapolate smoothly along the tail segment if chain ended short.
      const auto& p_front = road_nodes_[chain[chain.size() - 2U]];
      const auto& p_back = road_nodes_[chain.back()];
      const double dx = p_front.x - p_back.x;
      const double dy = p_front.y - p_back.y;
      const double dz = p_front.z - p_back.z;
      const double l = std::max(1e-4, std::hypot(dx, dy));
      const double extra = std::max(0.0, target_back - cum.back());
      out.push_back(RoadLanePose{
          p_back.node_id,
          sim::GarrisonPoint{
              p_back.x - (dx / l) * extra,
              p_back.y - (dy / l) * extra,
              p_back.z - (dz / l) * extra,
          },
          std::atan2(-dx, dy) * kRadToDeg,
      });
    } else {
      const auto& p_front = road_nodes_[chain[seg]];
      const auto& p_back = road_nodes_[chain[seg + 1U]];
      const double seg_len = std::max(1e-4, cum[seg + 1U] - cum[seg]);
      const double t = std::clamp((target_back - cum[seg]) / seg_len, 0.0, 1.0);
      const double dx = p_front.x - p_back.x;
      const double dy = p_front.y - p_back.y;
      out.push_back(RoadLanePose{
          t < 0.5 ? p_front.node_id : p_back.node_id,
          sim::GarrisonPoint{
              p_front.x + (p_back.x - p_front.x) * t,
              p_front.y + (p_back.y - p_front.y) * t,
              p_front.z + (p_back.z - p_front.z) * t,
          },
          std::atan2(-dx, dy) * kRadToDeg,
      });
    }
  }
  return out;
}

// --- PlaythroughDb ----------------------------------------------------------

PlaythroughDb::~PlaythroughDb() { Close(true); }

bool PlaythroughDb::Close(bool truncate_wal) {
  if (db_ == nullptr) {
    return true;
  }
  if (truncate_wal && !read_only_fallback_) {
    sqlite3_wal_checkpoint_v2(db_, nullptr, SQLITE_CHECKPOINT_TRUNCATE, nullptr, nullptr);
  }
  const int rc = sqlite3_close(db_);
  db_ = nullptr;
  return rc == SQLITE_OK;
}

std::vector<uint8_t> PlaythroughDb::EncodeFullSnapshot(const sim::SimState& state) {
  BinaryWriter w;
  w.PutU16(kPayloadMagic);
  w.PutU16(kPayloadFormatVersion);
  const uint32_t total_rows = static_cast<uint32_t>(
      1 + state.territories.size() + state.orgs.size() + state.missions.size());
  w.PutU32(total_rows);

  // Clock
  w.PutI32(state.clock.revision);
  w.PutI32(state.clock.last_cycle_seconds);
  w.PutI32(state.clock.cycle_index);
  w.PutU64(state.clock.rng_seed);
  w.PutU64(state.clock.rng_counter);

  // Territories
  w.PutU32(static_cast<uint32_t>(state.territories.size()));
  for (const auto& t : state.territories) {
    w.PutI32(t.sub_territory_id);
    w.PutI32(t.owner_faction_id);
    w.PutI32(t.holder_faction_id);
    w.PutI32(t.contested_by_faction_id);
    w.PutF32(t.control_level);
    w.PutF32(t.heat);
    w.PutI32(t.last_flip_revision);
    w.PutI32(t.last_flip_seconds);
  }

  // Orgs
  w.PutU32(static_cast<uint32_t>(state.orgs.size()));
  for (const auto& o : state.orgs) {
    w.PutI32(o.org_id);
    w.PutU8(static_cast<uint8_t>(o.kind));
    w.PutString(o.display_name);
    w.PutI32(o.faction_id);
    w.PutI64(o.treasury_eddies);
    w.PutF32(o.notoriety);
    w.PutF32(o.heat);
    w.PutI32(o.upkeep_per_cycle);
    w.PutI32(o.founded_revision);
    w.PutI32(o.founded_seconds);
  }

  // Missions
  w.PutU32(static_cast<uint32_t>(state.missions.size()));
  for (const auto& m : state.missions) {
    w.PutI32(m.mission_id);
    w.PutU8(static_cast<uint8_t>(m.kind));
    w.PutU8(static_cast<uint8_t>(m.state));
    w.PutI32(m.issuer_faction_id);
    w.PutI32(m.target_faction_id);
    w.PutI32(m.sub_territory_id);
    w.PutI32(m.control_center_id);
    w.PutU64(m.seed);
    w.PutF32(m.difficulty);
    w.PutI32(m.reward_eddies);
    w.PutI32(m.created_seconds);
    w.PutI32(m.deadline_seconds);
    w.PutI32(m.resolved_seconds);
    w.PutI32(m.resolved_revision);
    w.PutI32(m.kills_required);
    w.PutI32(m.kills_done);
  }

  w.AppendFooterCrc();
  return w.Take();
}

bool PlaythroughDb::DecodeFullSnapshot(const std::vector<uint8_t>& blob, sim::SimState& out_state) {
  if (blob.size() < 12) {
    return false;
  }
  const size_t body_len = blob.size() - 4;
  uint32_t expected_crc = 0;
  {
    BinaryReader crc_reader(blob.data() + body_len, 4);
    if (!crc_reader.GetU32(expected_crc)) {
      return false;
    }
  }
  if (ComputeCrc32(blob.data(), body_len) != expected_crc) {
    return false;
  }

  BinaryReader r(blob.data(), body_len);
  uint16_t magic = 0;
  uint16_t ver = 0;
  uint32_t total_rows = 0;
  if (!r.GetU16(magic) || !r.GetU16(ver) || !r.GetU32(total_rows)) {
    return false;
  }
  if (magic != kPayloadMagic || (ver != 1U && ver != kPayloadFormatVersion)) {
    return false;
  }

  sim::SimState st;
  if (!r.GetI32(st.clock.revision) || !r.GetI32(st.clock.last_cycle_seconds) ||
      !r.GetI32(st.clock.cycle_index) || !r.GetU64(st.clock.rng_seed) ||
      !r.GetU64(st.clock.rng_counter)) {
    return false;
  }

  uint32_t n_terr = 0;
  if (!r.GetU32(n_terr)) return false;
  st.territories.resize(n_terr);
  for (uint32_t i = 0; i < n_terr; ++i) {
    auto& t = st.territories[i];
    if (!r.GetI32(t.sub_territory_id) || !r.GetI32(t.owner_faction_id) ||
        !r.GetI32(t.holder_faction_id) || !r.GetI32(t.contested_by_faction_id) ||
        !r.GetF32(t.control_level) || !r.GetF32(t.heat) ||
        !r.GetI32(t.last_flip_revision) || !r.GetI32(t.last_flip_seconds)) {
      return false;
    }
  }

  uint32_t n_orgs = 0;
  if (!r.GetU32(n_orgs)) return false;
  st.orgs.resize(n_orgs);
  for (uint32_t i = 0; i < n_orgs; ++i) {
    auto& o = st.orgs[i];
    uint8_t kind = 0;
    if (!r.GetI32(o.org_id) || !r.GetU8(kind) || !r.GetString(o.display_name) ||
        !r.GetI32(o.faction_id) || !r.GetI64(o.treasury_eddies) || !r.GetF32(o.notoriety) ||
        !r.GetF32(o.heat) || !r.GetI32(o.upkeep_per_cycle) ||
        !r.GetI32(o.founded_revision) || !r.GetI32(o.founded_seconds)) {
      return false;
    }
    o.kind = static_cast<sim::OrgKind>(kind);
  }

  uint32_t n_missions = 0;
  if (!r.GetU32(n_missions)) return false;
  st.missions.resize(n_missions);
  for (uint32_t i = 0; i < n_missions; ++i) {
    auto& m = st.missions[i];
    uint8_t kind = 0;
    uint8_t mstate = 0;
    if (!r.GetI32(m.mission_id) || !r.GetU8(kind) || !r.GetU8(mstate) ||
        !r.GetI32(m.issuer_faction_id) || !r.GetI32(m.target_faction_id) ||
        !r.GetI32(m.sub_territory_id) || !r.GetI32(m.control_center_id) ||
        !r.GetU64(m.seed) || !r.GetF32(m.difficulty) || !r.GetI32(m.reward_eddies) ||
        !r.GetI32(m.created_seconds) || !r.GetI32(m.deadline_seconds) ||
        !r.GetI32(m.resolved_seconds) || !r.GetI32(m.resolved_revision)) {
      return false;
    }
    if (ver >= 2U) {
      if (!r.GetI32(m.kills_required) || !r.GetI32(m.kills_done)) {
        return false;
      }
    } else {
      m.kills_required = sim::kDefaultCombatKillsRequired;
      m.kills_done = 0;
    }
    m.kind = static_cast<sim::MissionKind>(kind);
    m.state = static_cast<sim::MissionState>(mstate);
  }

  out_state = std::move(st);
  return true;
}

int32_t PlaythroughDb::MaxCheckpointRevision() const {
  if (db_ == nullptr) return -1;
  StmtGuard g;
  if (sqlite3_prepare_v2(db_, "SELECT COALESCE(MAX(revision), -1) FROM checkpoints", -1, &g.stmt, nullptr) != SQLITE_OK) {
    return -1;
  }
  return sqlite3_step(g.stmt) == SQLITE_ROW ? sqlite3_column_int(g.stmt, 0) : -1;
}

bool PlaythroughDb::ApplyLiveTables(const sim::SimState& state, std::string& err) {
  if (!ExecSql(db_, "DELETE FROM territory_state; DELETE FROM org_state; DELETE FROM missions;", err)) {
    return false;
  }
  {
    StmtGuard g;
    const char* sql =
        "UPDATE sim_clock SET revision = ?1, last_cycle_seconds = ?2, cycle_index = ?3, "
        "rng_seed = ?4, rng_counter = ?5 WHERE singleton = 1";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      return false;
    }
    sqlite3_bind_int(g.stmt, 1, state.clock.revision);
    sqlite3_bind_int(g.stmt, 2, state.clock.last_cycle_seconds);
    sqlite3_bind_int(g.stmt, 3, state.clock.cycle_index);
    sqlite3_bind_int64(g.stmt, 4, static_cast<sqlite3_int64>(state.clock.rng_seed));
    sqlite3_bind_int64(g.stmt, 5, static_cast<sqlite3_int64>(state.clock.rng_counter));
    if (sqlite3_step(g.stmt) != SQLITE_DONE) {
      err = sqlite3_errmsg(db_);
      return false;
    }
  }
  {
    StmtGuard g;
    const char* sql =
        "INSERT INTO territory_state(sub_territory_id, owner_faction_id, holder_faction_id, "
        "contested_by_faction_id, control_level, heat, last_flip_revision, last_flip_seconds) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8)";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      return false;
    }
    for (const auto& t : state.territories) {
      sqlite3_reset(g.stmt);
      sqlite3_bind_int(g.stmt, 1, t.sub_territory_id);
      sqlite3_bind_int(g.stmt, 2, t.owner_faction_id);
      if (t.holder_faction_id != 0) sqlite3_bind_int(g.stmt, 3, t.holder_faction_id);
      else sqlite3_bind_null(g.stmt, 3);
      if (t.contested_by_faction_id != 0) sqlite3_bind_int(g.stmt, 4, t.contested_by_faction_id);
      else sqlite3_bind_null(g.stmt, 4);
      sqlite3_bind_double(g.stmt, 5, t.control_level);
      sqlite3_bind_double(g.stmt, 6, t.heat);
      sqlite3_bind_int(g.stmt, 7, t.last_flip_revision);
      sqlite3_bind_int(g.stmt, 8, t.last_flip_seconds);
      if (sqlite3_step(g.stmt) != SQLITE_DONE) {
        err = sqlite3_errmsg(db_);
        return false;
      }
    }
  }
  {
    StmtGuard g;
    const char* sql =
        "INSERT INTO org_state(org_id, kind, display_name, faction_id, treasury_eddies, "
        "notoriety, heat, upkeep_per_cycle, founded_revision, founded_seconds) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10)";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      return false;
    }
    for (const auto& o : state.orgs) {
      sqlite3_reset(g.stmt);
      sqlite3_bind_int(g.stmt, 1, o.org_id);
      sqlite3_bind_text(g.stmt, 2, OrgKindStr(o.kind), -1, SQLITE_STATIC);
      sqlite3_bind_text(g.stmt, 3, o.display_name.c_str(), -1, SQLITE_TRANSIENT);
      sqlite3_bind_int(g.stmt, 4, o.faction_id);
      sqlite3_bind_int64(g.stmt, 5, o.treasury_eddies);
      sqlite3_bind_double(g.stmt, 6, o.notoriety);
      sqlite3_bind_double(g.stmt, 7, o.heat);
      sqlite3_bind_int(g.stmt, 8, o.upkeep_per_cycle);
      sqlite3_bind_int(g.stmt, 9, o.founded_revision);
      sqlite3_bind_int(g.stmt, 10, o.founded_seconds);
      if (sqlite3_step(g.stmt) != SQLITE_DONE) {
        err = sqlite3_errmsg(db_);
        return false;
      }
    }
  }
  {
    StmtGuard g;
    const char* sql =
        "INSERT INTO missions(mission_id, kind, state, issuer_faction_id, target_faction_id, "
        "sub_territory_id, control_center_id, seed, difficulty, reward_eddies, "
        "created_seconds, deadline_seconds, resolved_seconds, resolved_revision) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14)";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      return false;
    }
    for (const auto& m : state.missions) {
      sqlite3_reset(g.stmt);
      sqlite3_bind_int(g.stmt, 1, m.mission_id);
      sqlite3_bind_text(g.stmt, 2, MissionKindStr(m.kind), -1, SQLITE_STATIC);
      sqlite3_bind_text(g.stmt, 3, MissionStateStr(m.state), -1, SQLITE_STATIC);
      sqlite3_bind_int(g.stmt, 4, m.issuer_faction_id);
      sqlite3_bind_int(g.stmt, 5, m.target_faction_id);
      sqlite3_bind_int(g.stmt, 6, m.sub_territory_id);
      sqlite3_bind_int(g.stmt, 7, m.control_center_id);
      sqlite3_bind_int64(g.stmt, 8, static_cast<sqlite3_int64>(m.seed));
      sqlite3_bind_double(g.stmt, 9, m.difficulty);
      sqlite3_bind_int(g.stmt, 10, m.reward_eddies);
      sqlite3_bind_int(g.stmt, 11, m.created_seconds);
      if (m.deadline_seconds != 0) sqlite3_bind_int(g.stmt, 12, m.deadline_seconds);
      else sqlite3_bind_null(g.stmt, 12);
      if (m.resolved_seconds != 0) sqlite3_bind_int(g.stmt, 13, m.resolved_seconds);
      else sqlite3_bind_null(g.stmt, 13);
      if (m.resolved_revision != 0) sqlite3_bind_int(g.stmt, 14, m.resolved_revision);
      else sqlite3_bind_null(g.stmt, 14);
      if (sqlite3_step(g.stmt) != SQLITE_DONE) {
        err = sqlite3_errmsg(db_);
        return false;
      }
    }
  }
  return true;
}

bool PlaythroughDb::WriteCheckpointRow(
    int32_t revision,
    const char* kind,
    std::optional<int32_t> base_revision,
    const std::vector<uint8_t>& payload,
    int32_t row_count,
    bool pinned,
    std::string& err) {
  StmtGuard g;
  const char* sql =
      "INSERT INTO checkpoints(revision, kind, base_revision, format_version, row_count, "
      "payload, byte_size, created_utc, pinned) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9)";
  if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
    err = sqlite3_errmsg(db_);
    return false;
  }
  sqlite3_bind_int(g.stmt, 1, revision);
  sqlite3_bind_text(g.stmt, 2, kind, -1, SQLITE_STATIC);
  if (base_revision.has_value()) sqlite3_bind_int(g.stmt, 3, *base_revision);
  else sqlite3_bind_null(g.stmt, 3);
  sqlite3_bind_int(g.stmt, 4, kPayloadFormatVersion);
  sqlite3_bind_int(g.stmt, 5, row_count);
  sqlite3_bind_blob(g.stmt, 6, payload.data(), static_cast<int>(payload.size()), SQLITE_TRANSIENT);
  sqlite3_bind_int(g.stmt, 7, static_cast<int>(payload.size()));
  sqlite3_bind_int64(g.stmt, 8, static_cast<sqlite3_int64>(std::time(nullptr)));
  sqlite3_bind_int(g.stmt, 9, pinned ? 1 : 0);
  if (sqlite3_step(g.stmt) != SQLITE_DONE) {
    err = sqlite3_errmsg(db_);
    return false;
  }
  return true;
}

bool PlaythroughDb::RestoreAtRevision(int32_t target_rev, sim::SimState& out_state, std::string& err) {
  // Find exact checkpoint at target_rev (or newest <= target_rev if pruned).
  StmtGuard g;
  const char* sql =
      "SELECT revision, payload FROM checkpoints "
      "WHERE revision <= ?1 ORDER BY revision DESC LIMIT 1";
  if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
    err = sqlite3_errmsg(db_);
    return false;
  }
  sqlite3_bind_int(g.stmt, 1, target_rev);
  if (sqlite3_step(g.stmt) != SQLITE_ROW) {
    err = "no checkpoint found at or before target revision";
    return false;
  }
  const auto* ptr = static_cast<const uint8_t*>(sqlite3_column_blob(g.stmt, 1));
  const int n = sqlite3_column_bytes(g.stmt, 1);
  if (ptr == nullptr || n <= 0) {
    err = "empty checkpoint blob";
    return false;
  }
  std::vector<uint8_t> blob(ptr, ptr + n);
  if (!DecodeFullSnapshot(blob, out_state)) {
    err = "checkpoint payload failed CRC32 or format decode";
    return false;
  }
  return true;
}

SessionBeginResult PlaythroughDb::SessionBegin(
    const std::string& db_path,
    const WorldDb& world,
    int32_t anchor_schema_version,
    uint32_t id_hi,
    uint32_t id_lo,
    int32_t anchor_revision,
    int32_t start_game_seconds,
    sim::SimState& out_state) {
  Close(true);
  SessionBeginResult res;
  read_only_fallback_ = false;

  if (anchor_schema_version > kSchemaVersion) {
    res.status = SessionStatus::ReadOnlyFutureSchema;
    res.warning_or_error = "save schema version is newer than this mod build; read-only fallback";
    read_only_fallback_ = true;
    return res;
  }

  if (sqlite3_open_v2(
          db_path.c_str(), &db_,
          SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) != SQLITE_OK) {
    res.warning_or_error = db_ != nullptr ? sqlite3_errmsg(db_) : "sqlite3_open_v2 failed";
    Close(false);
    return res;
  }
  sqlite3_busy_timeout(db_, 2000);

  std::string err;
  // Check whether schema already exists.
  bool has_clock = false;
  {
    StmtGuard g;
    if (sqlite3_prepare_v2(
            db_, "SELECT 1 FROM sqlite_master WHERE type='table' AND name='sim_clock'",
            -1, &g.stmt, nullptr) == SQLITE_OK) {
      has_clock = (sqlite3_step(g.stmt) == SQLITE_ROW);
    }
  }

  if (!has_clock) {
    if (!ExecSql(db_, schema::kPlaythroughV1Sql, err) ||
        !ExecSql(db_, schema::kPlaythroughV2Sql, err)) {
      res.warning_or_error = err;
      Close(false);
      return res;
    }

    if (id_hi == 0 && id_lo == 0) {
      std::random_device rd;
      id_hi = rd();
      id_lo = rd();
      if (id_hi == 0 && id_lo == 0) {
        id_lo = 1;
      }
    }
    id_hi_ = id_hi;
    id_lo_ = id_lo;

    sim::SimEngine engine(world.BuildTerritoryDefs());
    const uint64_t seed = (static_cast<uint64_t>(id_hi_) << 32U) | static_cast<uint64_t>(id_lo_);
    out_state = engine.CreateInitialState(seed, start_game_seconds);
    const int32_t init_rev = (anchor_revision > 0) ? (anchor_revision + 1) : 0;
    out_state.clock.revision = init_rev;

    if (!ExecSql(db_, "BEGIN IMMEDIATE;", err)) {
      res.warning_or_error = err;
      Close(false);
      return res;
    }
    {
      StmtGuard g;
      const char* sql =
          "INSERT INTO sim_clock(singleton, playthrough_id_hi, playthrough_id_lo, revision, "
          "last_cycle_seconds, cycle_index, rng_seed, rng_counter, world_content_hash) "
          "VALUES(1, ?1, ?2, ?3, ?4, 0, ?5, 0, ?6)";
      if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
        ExecSql(db_, "ROLLBACK;", err);
        res.warning_or_error = sqlite3_errmsg(db_);
        Close(false);
        return res;
      }
      sqlite3_bind_int64(g.stmt, 1, static_cast<sqlite3_int64>(id_hi_));
      sqlite3_bind_int64(g.stmt, 2, static_cast<sqlite3_int64>(id_lo_));
      sqlite3_bind_int(g.stmt, 3, init_rev);
      sqlite3_bind_int(g.stmt, 4, start_game_seconds);
      sqlite3_bind_int64(g.stmt, 5, static_cast<sqlite3_int64>(seed));
      sqlite3_bind_text(g.stmt, 6, world.ContentHash().c_str(), -1, SQLITE_TRANSIENT);
      if (sqlite3_step(g.stmt) != SQLITE_DONE) {
        ExecSql(db_, "ROLLBACK;", err);
        res.warning_or_error = sqlite3_errmsg(db_);
        Close(false);
        return res;
      }
    }
    const auto payload = EncodeFullSnapshot(out_state);
    const int32_t row_count = static_cast<int32_t>(out_state.territories.size());
    if (!ApplyLiveTables(out_state, err) ||
        !WriteCheckpointRow(init_rev, "full", std::nullopt, payload, row_count, true, err) ||
        !ExecSql(db_, "COMMIT;", err)) {
      std::string rb_err;
      ExecSql(db_, "ROLLBACK;", rb_err);
      res.warning_or_error = err;
      Close(false);
      return res;
    }

    durable_revision_ = init_rev;
    last_full_revision_ = init_rev;
    res.status = SessionStatus::Created;
    res.playthrough_id_hi = id_hi_;
    res.playthrough_id_lo = id_lo_;
    res.durable_revision = durable_revision_;
    if (anchor_revision > 0) {
      res.warning_or_error = "external DB missing for save; rebuilt from world defaults";
    }
    return res;
  }

  // Existing DB: verify playthrough ID, ensure v2 tables exist, restore at anchor_revision, pin R, and fork at max+1.
  if (!ExecSql(db_, "PRAGMA foreign_keys = ON;", err) ||
      !ExecSql(db_, schema::kPlaythroughV2Sql, err)) {
    res.warning_or_error = err;
    Close(false);
    return res;
  }
  uint32_t db_hi = 0;
  uint32_t db_lo = 0;
  {
    StmtGuard g;
    if (sqlite3_prepare_v2(
            db_, "SELECT playthrough_id_hi, playthrough_id_lo FROM sim_clock WHERE singleton = 1",
            -1, &g.stmt, nullptr) != SQLITE_OK ||
        sqlite3_step(g.stmt) != SQLITE_ROW) {
      res.warning_or_error = "corrupt sim_clock table";
      Close(false);
      return res;
    }
    db_hi = static_cast<uint32_t>(sqlite3_column_int64(g.stmt, 0));
    db_lo = static_cast<uint32_t>(sqlite3_column_int64(g.stmt, 1));
  }
  if ((id_hi != 0 || id_lo != 0) && (db_hi != id_hi || db_lo != id_lo)) {
    res.warning_or_error = "playthrough_id mismatch between save anchor and DB";
    Close(false);
    return res;
  }
  id_hi_ = db_hi;
  id_lo_ = db_lo;

  const int32_t max_rev = MaxCheckpointRevision();
  // Checkpoint 0 is always written and pinned at playthrough creation, so an older
  // save with anchor_revision == 0 must restore rev 0 (not fast-forward to max_rev).
  const int32_t restore_target = anchor_revision;
  if (!RestoreAtRevision(restore_target, out_state, err)) {
    res.warning_or_error = err;
    Close(false);
    return res;
  }

  // Reconcile restored territories if static world.db topology was upgraded
  // (e.g. expanding 41 -> 96 sub-territories across subdistricts).
  {
    std::string db_world_hash;
    {
      StmtGuard g;
      if (sqlite3_prepare_v2(db_, "SELECT world_content_hash FROM sim_clock WHERE singleton = 1", -1, &g.stmt, nullptr) == SQLITE_OK &&
          sqlite3_step(g.stmt) == SQLITE_ROW) {
        db_world_hash = ColText(g.stmt, 0);
      }
    }
    const auto world_defs = world.BuildTerritoryDefs();
    if (db_world_hash != world.ContentHash() || out_state.territories.size() != world_defs.size()) {
      std::vector<sim::TerritoryRuntime> reconciled;
      reconciled.reserve(world_defs.size());
      for (const auto& d : world_defs) {
        sim::TerritoryRuntime tr;
        tr.sub_territory_id = d.sub_territory_id;
        tr.owner_faction_id = d.initial_owner_faction_id;
        tr.control_level = 1.0F;
        if (db_world_hash == world.ContentHash()) {
          if (const auto* prev = sim::SimEngine::FindTerritoryConst(out_state, d.sub_territory_id);
              prev != nullptr) {
            tr = *prev;
          }
        }
        reconciled.push_back(tr);
      }
      out_state.territories = std::move(reconciled);
      if (db_world_hash != world.ContentHash()) {
        // Drop active missions whose old control-center IDs belong to a previous world.db topology.
        out_state.missions.erase(
            std::remove_if(
                out_state.missions.begin(),
                out_state.missions.end(),
                [](const sim::MissionRuntime& m) {
                  return m.state == sim::MissionState::Active || m.state == sim::MissionState::Offered;
                }),
            out_state.missions.end());
      }
    }
  }

  const int32_t fork_rev = std::max(max_rev, restore_target) + 1;
  out_state.clock.revision = fork_rev;
  const auto fork_payload = EncodeFullSnapshot(out_state);
  const int32_t row_count = static_cast<int32_t>(
      out_state.territories.size() + out_state.orgs.size() + out_state.missions.size());

  if (!ExecSql(db_, "BEGIN IMMEDIATE;", err)) {
    res.warning_or_error = err;
    Close(false);
    return res;
  }
  // Pin restored revision R so retention never drops a known save anchor.
  {
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "UPDATE checkpoints SET pinned = 1 WHERE revision = ?1", -1, &g.stmt, nullptr) == SQLITE_OK) {
      sqlite3_bind_int(g.stmt, 1, restore_target);
      sqlite3_step(g.stmt);
    }
  }
  {
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "UPDATE sim_clock SET world_content_hash = ?1 WHERE singleton = 1", -1, &g.stmt, nullptr) == SQLITE_OK) {
      sqlite3_bind_text(g.stmt, 1, world.ContentHash().c_str(), -1, SQLITE_TRANSIENT);
      sqlite3_step(g.stmt);
    }
  }
  if (!ApplyLiveTables(out_state, err) ||
      !WriteCheckpointRow(fork_rev, "full", std::nullopt, fork_payload, row_count, false, err) ||
      !ExecSql(db_, "COMMIT;", err)) {
    std::string rb_err;
    ExecSql(db_, "ROLLBACK;", rb_err);
    res.warning_or_error = err;
    Close(false);
    return res;
  }

  durable_revision_ = fork_rev;
  last_full_revision_ = fork_rev;
  res.status = SessionStatus::Restored;
  res.playthrough_id_hi = id_hi_;
  res.playthrough_id_lo = id_lo_;
  res.durable_revision = durable_revision_;
  return res;
}

int32_t PlaythroughDb::CommitState(
    const sim::SimState& state,
    const std::vector<sim::SimEvent>& events,
    bool force_full_checkpoint,
    std::string& err) {
  return CommitRevision(state, events, force_full_checkpoint, nullptr, err);
}

int32_t PlaythroughDb::CommitRevision(
    const sim::SimState& state,
    const std::vector<sim::SimEvent>& events,
    bool force_full_checkpoint,
    const sim::WorldSimState* world_state,
    std::string& err) {
  if (db_ == nullptr || read_only_fallback_) {
    err = "playthrough DB is not writable";
    return 0;
  }

  const int32_t next_rev = std::max(durable_revision_, MaxCheckpointRevision()) + 1;
  sim::SimState committed = state;
  committed.clock.revision = next_rev;

  const bool is_full = force_full_checkpoint || ((next_rev - last_full_revision_) >= kCheckpointInterval);
  const auto payload = EncodeFullSnapshot(committed);
  const int32_t row_count = static_cast<int32_t>(
      committed.territories.size() + committed.orgs.size() + committed.missions.size());

  if (!ExecSql(db_, "BEGIN IMMEDIATE;", err)) {
    return 0;
  }
  if (!ApplyLiveTables(committed, err) ||
      !WriteCheckpointRow(
          next_rev,
          is_full ? "full" : "delta",
          is_full ? std::nullopt : std::optional<int32_t>(last_full_revision_),
          payload,
          row_count,
          false,
          err)) {
    std::string rb_err;
    ExecSql(db_, "ROLLBACK;", rb_err);
    return 0;
  }

  // Append domain events to event_log inside the same atomic transaction.
  if (!events.empty()) {
    StmtGuard g;
    const char* sql =
        "INSERT INTO event_log(revision, seq, event_type, game_seconds, payload) "
        "VALUES(?1, ?2, ?3, ?4, NULL)";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      std::string rb_err;
      ExecSql(db_, "ROLLBACK;", rb_err);
      return 0;
    }
    int32_t seq = 0;
    for (const auto& e : events) {
      sqlite3_reset(g.stmt);
      sqlite3_bind_int(g.stmt, 1, next_rev);
      sqlite3_bind_int(g.stmt, 2, seq++);
      sqlite3_bind_text(g.stmt, 3, EventTypeStr(e.type), -1, SQLITE_STATIC);
      sqlite3_bind_int(g.stmt, 4, e.game_seconds);
      if (sqlite3_step(g.stmt) != SQLITE_DONE) {
        err = sqlite3_errmsg(db_);
        std::string rb_err;
        ExecSql(db_, "ROLLBACK;", rb_err);
        return 0;
      }
    }
  }

  if ((world_state != nullptr && !WriteWorldSimCheckpoint(*world_state, next_rev, false, err)) ||
      !ExecSql(db_, "COMMIT;", err)) {
    std::string rb_err;
    ExecSql(db_, "ROLLBACK;", rb_err);
    return 0;
  }

  // Advance durable watermark ONLY after COMMIT returns.
  durable_revision_ = next_rev;
  if (is_full) {
    last_full_revision_ = next_rev;
  }
  return durable_revision_;
}

bool PlaythroughDb::PruneCheckpoints(int64_t max_bytes, std::string& err) {
  if (db_ == nullptr || read_only_fallback_) {
    return false;
  }
  int64_t total_bytes = 0;
  {
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "SELECT COALESCE(SUM(byte_size), 0) FROM checkpoints", -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      return false;
    }
    if (sqlite3_step(g.stmt) == SQLITE_ROW) {
      total_bytes = sqlite3_column_int64(g.stmt, 0);
    }
  }
  if (total_bytes <= max_bytes) {
    return true;
  }

  // Delete oldest unpinned checkpoints strictly older than durable_revision_ & last_full_revision_.
  if (!ExecSql(db_, "BEGIN IMMEDIATE;", err)) {
    return false;
  }
  std::vector<std::pair<int32_t, int64_t>> candidates;
  {
    StmtGuard g;
    const char* sql =
        "SELECT revision, byte_size FROM checkpoints "
        "WHERE pinned = 0 AND revision < ?1 AND revision < ?2 "
        "ORDER BY revision ASC";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      std::string rb;
      ExecSql(db_, "ROLLBACK;", rb);
      return false;
    }
    sqlite3_bind_int(g.stmt, 1, durable_revision_);
    sqlite3_bind_int(g.stmt, 2, last_full_revision_);
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
      candidates.emplace_back(sqlite3_column_int(g.stmt, 0), sqlite3_column_int64(g.stmt, 1));
    }
  }

  {
    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "DELETE FROM checkpoints WHERE revision = ?1", -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      std::string rb;
      ExecSql(db_, "ROLLBACK;", rb);
      return false;
    }
    for (const auto& [rev, sz] : candidates) {
      if (total_bytes <= max_bytes) break;
      sqlite3_reset(g.stmt);
      sqlite3_bind_int(g.stmt, 1, rev);
      if (sqlite3_step(g.stmt) != SQLITE_DONE) {
        err = sqlite3_errmsg(db_);
        std::string rb;
        ExecSql(db_, "ROLLBACK;", rb);
        return false;
      }
      total_bytes -= sz;
    }
  }
  return ExecSql(db_, "COMMIT;", err);
}

bool PlaythroughDb::ApplyWorldSimLiveViews(const sim::WorldSimState& state, std::string& err) {
  if (!ExecSql(db_, "DELETE FROM world_sim_factions; DELETE FROM world_sim_tickers; DELETE FROM world_sim_contracts;", err)) {
    return false;
  }

  {
    StmtGuard g;
    const char* sql =
        "INSERT INTO world_sim_factions(faction_id, display_name, eddies, influence, intel, "
        "research, active_manpower, leadership_state, civil_war_active) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9)";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      return false;
    }
    for (const auto& ef : state.economy.factions) {
      const auto* pf = sim::PoliticsEngine::FindFactionConst(state.politics, ef.faction_id);
      const std::string name = (pf != nullptr) ? pf->display_name : ("Faction " + std::to_string(ef.faction_id));
      sqlite3_reset(g.stmt);
      sqlite3_bind_int(g.stmt, 1, ef.faction_id);
      sqlite3_bind_text(g.stmt, 2, name.c_str(), -1, SQLITE_TRANSIENT);
      sqlite3_bind_int64(g.stmt, 3, static_cast<sqlite3_int64>(ef.eddies));
      sqlite3_bind_double(g.stmt, 4, ef.influence);
      sqlite3_bind_double(g.stmt, 5, ef.intel);
      sqlite3_bind_double(g.stmt, 6, ef.research);
      sqlite3_bind_int(g.stmt, 7, ef.active_manpower);
      sqlite3_bind_int(g.stmt, 8, pf != nullptr ? static_cast<int>(pf->leadership_state) : 0);
      sqlite3_bind_int(g.stmt, 9, (pf != nullptr && pf->civil_war_active) ? 1 : 0);
      if (sqlite3_step(g.stmt) != SQLITE_DONE) {
        err = sqlite3_errmsg(db_);
        return false;
      }
    }
  }

  {
    StmtGuard g;
    const char* sql =
        "INSERT INTO world_sim_tickers(symbol, display_name, linked_faction_id, price, "
        "open_price, prev_close, fundamental_value) VALUES(?1,?2,?3,?4,?5,?6,?7)";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      return false;
    }
    for (const auto& tk : state.market.tickers) {
      sqlite3_reset(g.stmt);
      sqlite3_bind_text(g.stmt, 1, tk.symbol.c_str(), -1, SQLITE_TRANSIENT);
      sqlite3_bind_text(g.stmt, 2, tk.display_name.c_str(), -1, SQLITE_TRANSIENT);
      sqlite3_bind_int(g.stmt, 3, tk.linked_faction_id);
      sqlite3_bind_double(g.stmt, 4, tk.price);
      sqlite3_bind_double(g.stmt, 5, tk.open_price);
      sqlite3_bind_double(g.stmt, 6, tk.prev_close);
      sqlite3_bind_double(g.stmt, 7, tk.fundamental_value);
      if (sqlite3_step(g.stmt) != SQLITE_DONE) {
        err = sqlite3_errmsg(db_);
        return false;
      }
    }
  }

  {
    StmtGuard g;
    const char* sql =
        "INSERT INTO world_sim_contracts(contract_id, channel, kind, status, "
        "sponsor_faction_id, target_node_id, reward_eddies, title) "
        "VALUES(?1,?2,?3,?4,?5,?6,?7,?8)";
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
      err = sqlite3_errmsg(db_);
      return false;
    }
    for (const auto& c : state.ai.contracts) {
      sqlite3_reset(g.stmt);
      sqlite3_bind_int(g.stmt, 1, c.contract_id);
      sqlite3_bind_int(g.stmt, 2, static_cast<int>(c.channel));
      sqlite3_bind_int(g.stmt, 3, static_cast<int>(c.kind));
      sqlite3_bind_int(g.stmt, 4, static_cast<int>(c.status));
      sqlite3_bind_int(g.stmt, 5, c.sponsor_faction_id);
      sqlite3_bind_int(g.stmt, 6, c.target_node_id);
      sqlite3_bind_int64(g.stmt, 7, static_cast<sqlite3_int64>(c.reward_eddies));
      sqlite3_bind_text(g.stmt, 8, c.title.c_str(), -1, SQLITE_TRANSIENT);
      if (sqlite3_step(g.stmt) != SQLITE_DONE) {
        err = sqlite3_errmsg(db_);
        return false;
      }
    }
  }
  return true;
}

bool PlaythroughDb::CommitWorldSimState(
    const sim::WorldSimState& state,
    int32_t revision,
    bool pinned,
    std::string& err) {
  if (db_ == nullptr || read_only_fallback_) {
    err = "playthrough DB is not writable";
    return false;
  }

  if (!ExecSql(db_, "BEGIN IMMEDIATE;", err)) return false;
  if (!WriteWorldSimCheckpoint(state, revision, pinned, err) || !ExecSql(db_, "COMMIT;", err)) {
    std::string rb;
    ExecSql(db_, "ROLLBACK;", rb);
    return false;
  }
  return true;
}

bool PlaythroughDb::WriteWorldSimCheckpoint(
    const sim::WorldSimState& state, int32_t revision, bool pinned, std::string& err) {
  const auto payload = EncodeWorldSimSnapshot(state);
  StmtGuard g;
  const char* sql =
      "INSERT OR REPLACE INTO world_sim_checkpoints(revision, format_version, payload, "
      "byte_size, created_utc, pinned) VALUES(?1,?2,?3,?4,?5,?6)";
  if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
    err = sqlite3_errmsg(db_);
    return false;
  }
  sqlite3_bind_int(g.stmt, 1, revision);
  sqlite3_bind_int(g.stmt, 2, kWorldSimPayloadFormatVersion);
  sqlite3_bind_blob(g.stmt, 3, payload.data(), static_cast<int>(payload.size()), SQLITE_TRANSIENT);
  sqlite3_bind_int(g.stmt, 4, static_cast<int>(payload.size()));
  sqlite3_bind_int64(g.stmt, 5, static_cast<sqlite3_int64>(std::time(nullptr)));
  sqlite3_bind_int(g.stmt, 6, pinned ? 1 : 0);
  if (sqlite3_step(g.stmt) != SQLITE_DONE) {
    err = sqlite3_errmsg(db_);
    return false;
  }
  return ApplyWorldSimLiveViews(state, err);
}

bool PlaythroughDb::RestoreWorldSimAtRevision(
    int32_t target_rev,
    sim::WorldSimState& out_state,
    std::string& err) {
  if (db_ == nullptr) {
    err = "playthrough DB is not open";
    return false;
  }
  StmtGuard g;
  const char* sql =
      "SELECT revision, payload FROM world_sim_checkpoints "
      "WHERE revision <= ?1 ORDER BY revision DESC LIMIT 1";
  if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
    err = sqlite3_errmsg(db_);
    return false;
  }
  sqlite3_bind_int(g.stmt, 1, target_rev);
  if (sqlite3_step(g.stmt) != SQLITE_ROW) {
    err = "no world_sim checkpoint found at or before target revision";
    return false;
  }
  const auto* ptr = static_cast<const uint8_t*>(sqlite3_column_blob(g.stmt, 1));
  const int n = sqlite3_column_bytes(g.stmt, 1);
  if (ptr == nullptr || n <= 0) {
    err = "empty world_sim checkpoint blob";
    return false;
  }
  std::vector<uint8_t> blob(ptr, ptr + n);
  if (!DecodeWorldSimSnapshot(blob, out_state)) {
    err = "world_sim checkpoint payload failed CRC32 or format decode";
    return false;
  }
  return true;
}

bool PlaythroughDb::RestoreOrInitWorldSim(
    const WorldDb& world,
    const sim::WorldSimEngine& engine,
    int32_t anchor_revision,
    int32_t fork_revision,
    int32_t start_game_seconds,
    sim::WorldSimState& out_state,
    std::string& err) {
  if (db_ == nullptr) {
    err = "playthrough DB is not open";
    return false;
  }

  std::string restore_err;
  if (RestoreWorldSimAtRevision(anchor_revision, out_state, restore_err)) {
    // Pin restored anchor revision so retention never drops a known save anchor.
    StmtGuard g;
    if (sqlite3_prepare_v2(
            db_, "UPDATE world_sim_checkpoints SET pinned = 1 WHERE revision = ?1",
            -1, &g.stmt, nullptr) == SQLITE_OK) {
      sqlite3_bind_int(g.stmt, 1, anchor_revision);
      sqlite3_step(g.stmt);
    }
    return CommitWorldSimState(out_state, fork_revision, false, err);
  }

  // Fresh playthrough (or upgrading a v1 playthrough DB with no world_sim snapshot yet).
  const uint64_t seed = (static_cast<uint64_t>(id_hi_) << 32U) | static_cast<uint64_t>(id_lo_);
  out_state = world.BuildInitialWorldSimState(engine, seed, start_game_seconds);
  return CommitWorldSimState(out_state, fork_revision, true, err);
}

int32_t PlaythroughDb::CommitWorldSimAdvance(
    const sim::SimState& sim_state,
    const sim::WorldSimState& world_state,
    std::string& err,
    const std::vector<sim::SimEvent>& events) {
  return CommitRevision(sim_state, events, false, &world_state, err);
}

} // namespace neon::store
