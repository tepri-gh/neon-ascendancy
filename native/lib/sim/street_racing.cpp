#include "street_racing.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <variant>

#include "embedded_racing_tracks.hpp"

namespace neon::sim {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kCheckpointMaxDzM = 5.0;
constexpr double kMaxSampleSpeedMps = 110.0;
constexpr double kRivalLookaheadDistM = 55.0;
constexpr double kPlayerLookaheadDistM = 40.0;
constexpr double kRivalCornerScanDistM = 65.0;


// Minimal zero-dependency recursive-descent JSON parser for data/racing/tracks.json.
struct JsonValue {
  using Array = std::vector<JsonValue>;
  using Object = std::map<std::string, JsonValue>;
  std::variant<std::nullptr_t, bool, double, std::string, Array, Object> data;

  [[nodiscard]] bool IsObject() const { return std::holds_alternative<Object>(data); }
  [[nodiscard]] bool IsArray() const { return std::holds_alternative<Array>(data); }
  [[nodiscard]] bool IsString() const { return std::holds_alternative<std::string>(data); }
  [[nodiscard]] bool IsNumber() const { return std::holds_alternative<double>(data); }
  [[nodiscard]] bool IsBool() const { return std::holds_alternative<bool>(data); }

  [[nodiscard]] const Object* AsObject() const { return std::get_if<Object>(&data); }
  [[nodiscard]] const Array* AsArray() const { return std::get_if<Array>(&data); }
  [[nodiscard]] const std::string* AsString() const { return std::get_if<std::string>(&data); }
  [[nodiscard]] const double* AsNumber() const { return std::get_if<double>(&data); }
  [[nodiscard]] const bool* AsBool() const { return std::get_if<bool>(&data); }

  [[nodiscard]] const JsonValue* Field(const std::string& key) const {
    const auto* obj = AsObject();
    if (obj == nullptr) return nullptr;
    const auto it = obj->find(key);
    return it != obj->end() ? &it->second : nullptr;
  }

  [[nodiscard]] std::string GetString(const std::string& key, std::string_view def = {}) const {
    const auto* f = Field(key);
    if (f != nullptr && f->IsString()) return *f->AsString();
    return std::string(def);
  }

  [[nodiscard]] double GetDouble(const std::string& key, double def = 0.0) const {
    const auto* f = Field(key);
    if (f != nullptr && f->IsNumber()) return *f->AsNumber();
    return def;
  }

  [[nodiscard]] int32_t GetInt(const std::string& key, int32_t def = 0) const {
    const auto* f = Field(key);
    if (f != nullptr && f->IsNumber()) {
      const double value = *f->AsNumber();
      if (value >= std::numeric_limits<int32_t>::min() &&
          value <= std::numeric_limits<int32_t>::max() && std::trunc(value) == value) {
        return static_cast<int32_t>(value);
      }
    }
    return def;
  }

  [[nodiscard]] bool GetBool(const std::string& key, bool def = false) const {
    const auto* f = Field(key);
    if (f != nullptr && f->IsBool()) return *f->AsBool();
    return def;
  }
};

class JsonParser {
 public:
  explicit JsonParser(std::string_view text) : text_(text) {}

  bool Parse(JsonValue& out, std::string& err) {
    SkipWs();
    if (!ParseValue(out, err)) return false;
    SkipWs();
    if (pos_ != text_.size()) {
      err = "Unexpected trailing characters in JSON";
      return false;
    }
    return true;
  }

 private:
  void SkipWs() {
    while (pos_ < text_.size() &&
           std::isspace(static_cast<unsigned char>(text_[pos_])) != 0) {
      ++pos_;
    }
  }

  bool ParseValue(JsonValue& out, std::string& err) {
    SkipWs();
    if (pos_ >= text_.size()) {
      err = "Unexpected end of JSON";
      return false;
    }
    const char c = text_[pos_];
    if (c == '{') return ParseObject(out, err);
    if (c == '[') return ParseArray(out, err);
    if (c == '"') {
      std::string s;
      if (!ParseString(s, err)) return false;
      out.data = std::move(s);
      return true;
    }
    if (c == 't' && text_.substr(pos_, 4) == "true") {
      pos_ += 4;
      out.data = true;
      return true;
    }
    if (c == 'f' && text_.substr(pos_, 5) == "false") {
      pos_ += 5;
      out.data = false;
      return true;
    }
    if (c == 'n' && text_.substr(pos_, 4) == "null") {
      pos_ += 4;
      out.data = nullptr;
      return true;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
      return ParseNumber(out, err);
    }
    err = "Invalid JSON token";
    return false;
  }

  bool ParseObject(JsonValue& out, std::string& err) {
    ++pos_;  // '{'
    JsonValue::Object obj;
    SkipWs();
    if (pos_ < text_.size() && text_[pos_] == '}') {
      ++pos_;
      out.data = std::move(obj);
      return true;
    }
    while (pos_ < text_.size()) {
      SkipWs();
      if (pos_ >= text_.size() || text_[pos_] != '"') {
        err = "Expected string key in JSON object";
        return false;
      }
      std::string key;
      if (!ParseString(key, err)) return false;
      SkipWs();
      if (pos_ >= text_.size() || text_[pos_] != ':') {
        err = "Expected ':' in JSON object";
        return false;
      }
      ++pos_;
      JsonValue val;
      if (!ParseValue(val, err)) return false;
      obj.emplace(std::move(key), std::move(val));
      SkipWs();
      if (pos_ < text_.size() && text_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (pos_ < text_.size() && text_[pos_] == '}') {
        ++pos_;
        out.data = std::move(obj);
        return true;
      }
      err = "Expected ',' or '}' in JSON object";
      return false;
    }
    err = "Unterminated JSON object";
    return false;
  }

  bool ParseArray(JsonValue& out, std::string& err) {
    ++pos_;  // '['
    JsonValue::Array arr;
    SkipWs();
    if (pos_ < text_.size() && text_[pos_] == ']') {
      ++pos_;
      out.data = std::move(arr);
      return true;
    }
    while (pos_ < text_.size()) {
      JsonValue val;
      if (!ParseValue(val, err)) return false;
      arr.push_back(std::move(val));
      SkipWs();
      if (pos_ < text_.size() && text_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (pos_ < text_.size() && text_[pos_] == ']') {
        ++pos_;
        out.data = std::move(arr);
        return true;
      }
      err = "Expected ',' or ']' in JSON array";
      return false;
    }
    err = "Unterminated JSON array";
    return false;
  }

  bool ParseString(std::string& out, std::string& err) {
    ++pos_;  // '"'
    out.clear();
    while (pos_ < text_.size()) {
      const char c = text_[pos_++];
      if (c == '"') return true;
      if (c == '\\') {
        if (pos_ >= text_.size()) {
          err = "Unterminated escape in JSON string";
          return false;
        }
        const char esc = text_[pos_++];
        switch (esc) {
          case '"': out.push_back('"'); break;
          case '\\': out.push_back('\\'); break;
          case '/': out.push_back('/'); break;
          case 'b': out.push_back('\b'); break;
          case 'f': out.push_back('\f'); break;
          case 'n': out.push_back('\n'); break;
          case 'r': out.push_back('\r'); break;
          case 't': out.push_back('\t'); break;
          case 'u': {
            if (pos_ + 4 > text_.size()) {
              err = "Truncated \\u escape in JSON string";
              return false;
            }
            unsigned int cp = 0;
            for (int k = 0; k < 4; ++k) {
              const char hc = text_[pos_++];
              cp <<= 4;
              if (hc >= '0' && hc <= '9') cp |= static_cast<unsigned int>(hc - '0');
              else if (hc >= 'a' && hc <= 'f') cp |= static_cast<unsigned int>(hc - 'a' + 10);
              else if (hc >= 'A' && hc <= 'F') cp |= static_cast<unsigned int>(hc - 'A' + 10);
              else {
                err = "Invalid hex in \\u escape";
                return false;
              }
            }
            if (cp < 0x80U) {
              out.push_back(static_cast<char>(cp));
            } else if (cp < 0x800U) {
              out.push_back(static_cast<char>(0xC0U | (cp >> 6)));
              out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
            } else {
              out.push_back(static_cast<char>(0xE0U | (cp >> 12)));
              out.push_back(static_cast<char>(0x80U | ((cp >> 6) & 0x3FU)));
              out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
            }
            break;
          }
          default:
            err = "Unsupported escape in JSON string";
            return false;
        }
      } else {
        out.push_back(c);
      }
    }
    err = "Unterminated JSON string";
    return false;
  }

  bool ParseNumber(JsonValue& out, std::string& err) {
    const size_t start = pos_;
    if (text_[pos_] == '-') ++pos_;
    while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
    if (pos_ < text_.size() && text_[pos_] == '.') {
      ++pos_;
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
    }
    if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
    }
    const std::string num_str(text_.substr(start, pos_ - start));
    char* end_ptr = nullptr;
    const double v = std::strtod(num_str.c_str(), &end_ptr);
    if (end_ptr == num_str.c_str() || !std::isfinite(v)) {
      err = "Invalid JSON number";
      return false;
    }
    out.data = v;
    return true;
  }

  std::string_view text_;
  size_t pos_ = 0;
};

double HeadingYawDeg(const RacePoint& from, const RacePoint& to) {
  const double dx = to.x - from.x;
  const double dy = to.y - from.y;
  if (dx * dx + dy * dy < 1e-6) return 0.0;
  // Cyberpunk 2077 yaw: 0 deg = +Y (North), -90 deg = +X (East), matching atan2(-dx, dy).
  return std::atan2(-dx, dy) * (180.0 / kPi);
}

// Signed curvature from the real road segments; positive cross product is left.
double BendDegrees(const std::vector<RaceRouteNode>& nodes, size_t i) {
  if (i == 0 || i + 1U >= nodes.size()) return 0.0;
  const auto& a = nodes[i - 1U].pos;
  const auto& b = nodes[i].pos;
  const auto& c = nodes[i + 1U].pos;
  const double ux = b.x - a.x, uy = b.y - a.y;
  const double vx = c.x - b.x, vy = c.y - b.y;
  return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy) * 180.0 / kPi;
}

// Do not send a navigation target through a sharp bend before reaching it.
double RoadLookahead(
    const std::vector<RaceRouteNode>& nodes,
    size_t segment,
    size_t gate,
    double distance,
    double lookahead) {
  const double limit = std::min(nodes[gate].dist_m, distance + lookahead);
  for (size_t i = segment + 1U; i < gate && nodes[i].dist_m < limit; ++i) {
    const double yaw_change = BendDegrees(nodes, i);
    if (nodes[i].dist_m > distance + 6.0 && std::abs(yaw_change) >= 30.0) {
      return nodes[i].dist_m;
    }
  }
  return limit;
}

struct SegmentProjection {
  double fraction;
  double distance;
};

SegmentProjection ProjectOntoSegment(const RacePoint& position, const RacePoint& a, const RacePoint& b) {
  const double dx = b.x - a.x;
  const double dy = b.y - a.y;
  const double dz = b.z - a.z;
  const double length_sq = dx * dx + dy * dy + dz * dz;
  if (length_sq <= 1e-6) {
    return {0.0, std::hypot(position.x - a.x, position.y - a.y, position.z - a.z)};
  }
  const double alpha = std::clamp(((position.x - a.x) * dx +
      (position.y - a.y) * dy + (position.z - a.z) * dz) / length_sq, 0.0, 1.0);
  return {alpha, std::hypot(position.x - a.x - alpha * dx,
                           position.y - a.y - alpha * dy, position.z - a.z - alpha * dz)};
}

}  // namespace

const char* RaceModeName(RaceMode mode) {
  switch (mode) {
    case RaceMode::Circuit: return "CIRCUIT";
    case RaceMode::Sprint: return "SPRINT";
    case RaceMode::Duel: return "1v1 DUEL";
    case RaceMode::DeathRace: return "DEATH RACE";
  }
  return "";
}

const char* RaceTurnName(RaceTurn turn) {
  switch (turn) {
    case RaceTurn::Straight: return "STRAIGHT";
    case RaceTurn::Left: return "LEFT";
    case RaceTurn::Right: return "RIGHT";
    case RaceTurn::HardLeft: return "HARD LEFT";
    case RaceTurn::HardRight: return "HARD RIGHT";
    case RaceTurn::Hairpin: return "HAIRPIN";
  }
  return "";
}

const char* RacePhaseName(RacePhase phase) {
  switch (phase) {
    case RacePhase::Idle: return "Idle";
    case RacePhase::Staging: return "Staging";
    case RacePhase::Countdown: return "Countdown";
    case RacePhase::Racing: return "Racing";
    case RacePhase::Finished: return "Finished";
    case RacePhase::Aborted: return "Aborted";
  }
  return "Idle";
}

int32_t ComputeRacePayout(int32_t entry_fee, int32_t finish_place) {
  if (entry_fee <= 0) return 0;
  switch (finish_place) {
    case 1: return static_cast<int32_t>(std::llround(static_cast<double>(entry_fee) * 3.5));
    case 2: return static_cast<int32_t>(std::llround(static_cast<double>(entry_fee) * 1.5));
    case 3: return entry_fee;  // 3rd place refunds entry fee.
    default: return 0;
  }
}

int32_t ComputeRacePayout(const RaceTrackDef& track, int32_t finish_place) {
  if (finish_place > 1 + static_cast<int32_t>(track.rivals.size()) ||
      (track.mode == RaceMode::Duel && finish_place != 1)) return 0;
  return ComputeRacePayout(track.entry_fee, finish_place);
}

int32_t ComputeRaceStreetCred(const RaceTrackDef& track, int32_t finish_place) {
  switch (finish_place) {
    case 1: return track.street_cred_first;
    case 2: return track.street_cred_second;
    case 3: return track.street_cred_third;
    default: return finish_place > 3 ? 50 : 0;
  }
}

std::string FormatRaceTime(float elapsed_sec) {
  const float clamped = std::max(0.0f, elapsed_sec);
  const int32_t total_tenths = static_cast<int32_t>(std::floor(clamped * 10.0f + 1e-4f));
  const int32_t tenths = total_tenths % 10;
  const int32_t total_secs = total_tenths / 10;
  const int32_t secs = total_secs % 60;
  const int32_t mins = total_secs / 60;
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%02d:%02d.%d", mins, secs, tenths);
  return std::string(buf);
}

std::string FormatOrdinalPlace(int32_t place) {
  switch (place) {
    case 1: return "1ST";
    case 2: return "2ND";
    case 3: return "3RD";
    default:
      if (place <= 0) return "--";
      return std::to_string(place) + "TH";
  }
}

bool StreetRacingEngine::LoadEmbeddedTracks(std::string* out_err) {
  return LoadTracksFromJson(kEmbeddedRacingTracksJson, out_err);
}

bool StreetRacingEngine::LoadTracksFromJson(std::string_view json_text, std::string* out_err) {
  JsonValue root;
  std::string err;
  JsonParser parser(json_text);
  if (!parser.Parse(root, err)) {
    if (out_err != nullptr) *out_err = err;
    return false;
  }

  const auto* tracks_val = root.Field("tracks");
  if (root.GetInt("schema_version") != 2 || tracks_val == nullptr || !tracks_val->IsArray()) {
    if (out_err != nullptr) *out_err = "Unsupported racing catalog schema";
    return false;
  }

  std::vector<RaceTrackDef> loaded;
  for (const auto& tval : *tracks_val->AsArray()) {
    RaceTrackDef t;
    t.id = tval.GetString("id");
    t.name = tval.GetString("name");
    t.district = tval.GetString("district");
    t.description = tval.GetString("description");
    t.is_loop = tval.GetBool("is_loop");
    const auto mode = tval.GetString("mode");
    if (mode == "Circuit") t.mode = RaceMode::Circuit;
    else if (mode == "Sprint") t.mode = RaceMode::Sprint;
    else if (mode == "Duel") t.mode = RaceMode::Duel;
    else if (mode == "DeathRace") t.mode = RaceMode::DeathRace;
    else {
      if (out_err != nullptr) *out_err = "Unknown racing mode";
      return false;
    }
    t.laps = tval.GetInt("laps", 1);
    t.entry_fee = tval.GetInt("entry_fee");
    const auto invalid_track = [&](const char* reason) {
      if (out_err != nullptr) *out_err = "Track '" + t.id + "': " + reason;
      return false;
    };
    if (t.id.empty() || t.name.empty() || t.district.empty() ||
        t.entry_fee < 2500 || t.entry_fee > 50000 ||
        std::any_of(loaded.begin(), loaded.end(), [&](const auto& track) { return track.id == t.id; })) {
      return invalid_track("invalid identity or fee");
    }

    if (const auto* sc = tval.Field("street_cred"); sc != nullptr && sc->IsObject()) {
      t.street_cred_first = std::max(0, sc->GetInt("first", 500));
      t.street_cred_second = std::max(0, sc->GetInt("second", 250));
      t.street_cred_third = std::max(0, sc->GetInt("third", 125));
    }

    const auto* rivals = tval.Field("rivals");
    if (rivals == nullptr || !rivals->IsArray() ||
        (t.mode == RaceMode::Duel ? rivals->AsArray()->size() != 1U :
         rivals->AsArray()->size() < 3U || rivals->AsArray()->size() > kRaceMaxRivals)) {
      return invalid_track("invalid rival count for mode");
    }
    for (const auto& value : *rivals->AsArray()) {
      RivalProfile profile;
      profile.name = value.GetString("name");
      profile.faction = value.GetString("faction");
      profile.vehicle_record = value.GetString("vehicle_record");
      profile.driver_record = value.GetString("driver_record");
      profile.gunner_record = value.GetString("gunner_record");
      profile.car_name = value.GetString("car_name");
      const bool duel = t.mode == RaceMode::Duel;
      profile.base_speed_mps = static_cast<float>(std::clamp(value.GetDouble("base_speed_mps", 60.0),
          duel ? 60.0 : 48.0, duel ? 78.0 : 74.0));
      profile.corner_skill = static_cast<float>(std::clamp(value.GetDouble("corner_skill", 0.90), 0.65, 1.05));
      if (profile.name.empty() || profile.faction.empty() || profile.car_name.empty() ||
          !profile.vehicle_record.starts_with("Vehicle.") ||
          !profile.driver_record.starts_with("Character.") ||
          (t.mode == RaceMode::DeathRace && !profile.gunner_record.starts_with("Character.")) ||
          (t.mode != RaceMode::DeathRace && !profile.gunner_record.empty())) {
        return invalid_track("invalid rival profile");
      }
      t.rivals.push_back(std::move(profile));
    }

    const auto* route = tval.Field("route_nodes");
    if (route == nullptr || !route->IsArray() || route->AsArray()->size() < 2U) {
      return invalid_track("missing road route");
    }
    for (const auto& value : *route->AsArray()) {
      constexpr double missing = std::numeric_limits<double>::quiet_NaN();
      RaceRouteNode node;
      node.node_id = value.GetInt("node_id");
      node.pos = {value.GetDouble("x", missing), value.GetDouble("y", missing), value.GetDouble("z", missing)};
      node.speed_mps = static_cast<float>(std::clamp(value.GetDouble("speed_mps", 74.0), 15.0, 78.0));
      if (node.node_id <= 0 || !std::isfinite(node.pos.x) || !std::isfinite(node.pos.y) ||
          !std::isfinite(node.pos.z)) {
        return invalid_track("invalid road node");
      }
      if (!t.route_nodes.empty()) {
        auto& previous = t.route_nodes.back();
        const double length = Dist3D(previous.pos, node.pos);
        if (length < 0.01) return invalid_track("zero-length road segment");
        node.dist_m = previous.dist_m + length;
        previous.yaw_deg = HeadingYawDeg(previous.pos, node.pos);
        node.yaw_deg = previous.yaw_deg;
      }
      t.route_nodes.push_back(node);
    }
    t.total_length_m = t.route_nodes.back().dist_m;
    if (t.is_loop != (t.route_nodes.front().node_id == t.route_nodes.back().node_id)) {
      return invalid_track("loop flag does not match endpoints");
    }

    const auto* gates = tval.Field("checkpoints");
    if (gates == nullptr || !gates->IsArray() ||
        gates->AsArray()->size() < 20U || gates->AsArray()->size() > 35U) {
      return invalid_track("expected 20–35 ordered checkpoints");
    }
    size_t previous_gate = 0;
    for (const auto& value : *gates->AsArray()) {
      const size_t index = static_cast<size_t>(value.GetInt("route_idx"));
      const double radius = value.GetDouble("radius_m");
      if (index <= previous_gate || index >= t.route_nodes.size() || radius < 8.0 || radius > 25.0) {
        return invalid_track("invalid checkpoint");
      }
      t.checkpoints.push_back(RaceCheckpoint{index, t.route_nodes[index].pos, static_cast<float>(radius)});
      previous_gate = index;
    }
    if (previous_gate + 1U != t.route_nodes.size()) {
      return invalid_track("finish must be the final road node");
    }
    if ((t.mode == RaceMode::Circuit && (!t.is_loop || t.laps < 2 || t.laps > 3)) ||
        (t.mode != RaceMode::Circuit && (t.laps != 1 || t.is_loop))) {
      return invalid_track("mode requires a closed 2–3 lap circuit or a one-way single lap event");
    }
    t.checkpoints_per_lap = static_cast<int32_t>(t.checkpoints.size());
    // Expand the closed road loop once at the boundary. The existing swept-gate,
    // recovery, ranking and AI logic then share one monotonic race distance.
    const auto lap_nodes = t.route_nodes;
    const auto lap_gates = t.checkpoints;
    const double lap_length = t.total_length_m;
    for (int32_t lap = 1; lap < t.laps; ++lap) {
      const size_t offset = t.route_nodes.size() - 1U;
      t.route_nodes.back().yaw_deg = lap_nodes.front().yaw_deg;
      for (size_t i = 1; i < lap_nodes.size(); ++i) {
        auto node = lap_nodes[i];
        node.dist_m += lap_length * lap;
        t.route_nodes.push_back(node);
      }
      for (auto gate : lap_gates) {
        gate.route_idx += offset;
        t.checkpoints.push_back(gate);
      }
    }
    t.total_length_m = lap_length * t.laps;
    loaded.push_back(std::move(t));
  }

  if (loaded.empty()) {
    if (out_err != nullptr) *out_err = "No valid racing tracks found in JSON";
    return false;
  }

  ResetToIdle();
  tracks_ = std::move(loaded);
  return true;
}

void StreetRacingEngine::SetTracks(std::vector<RaceTrackDef> tracks) {
  ResetToIdle();
  tracks_ = std::move(tracks);
}

const RaceTrackDef* StreetRacingEngine::FindTrack(int32_t track_index) const {
  if (track_index < 0 || static_cast<size_t>(track_index) >= tracks_.size()) {
    return nullptr;
  }
  return &tracks_[static_cast<size_t>(track_index)];
}

int32_t StreetRacingEngine::FindTrackIndexById(std::string_view track_id) const {
  for (size_t i = 0; i < tracks_.size(); ++i) {
    if (tracks_[i].id == track_id) {
      return static_cast<int32_t>(i);
    }
  }
  return -1;
}

int32_t StreetRacingEngine::FindNearestStartTrack(
    double x,
    double y,
    double z,
    double max_radius_m) const {
  const RacePoint p{x, y, z};
  int32_t best_idx = -1;
  double best_dist = max_radius_m;
  for (size_t i = 0; i < tracks_.size(); ++i) {
    const auto& t = tracks_[i];
    if (t.route_nodes.empty()) continue;
    const auto& start = t.route_nodes.front().pos;
    if (std::abs(p.z - start.z) > kCheckpointMaxDzM) continue;
    const double d = Dist3D(p, start);
    if (d <= best_dist) {
      best_dist = d;
      best_idx = static_cast<int32_t>(i);
    }
  }
  return best_idx;
}

double StreetRacingEngine::Dist2D(const RacePoint& a, const RacePoint& b) {
  return std::hypot(a.x - b.x, a.y - b.y);
}

double StreetRacingEngine::Dist3D(const RacePoint& a, const RacePoint& b) {
  const double dx = a.x - b.x;
  const double dy = a.y - b.y;
  const double dz = a.z - b.z;
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

RacePose StreetRacingEngine::SampleRoutePose(const std::vector<RaceRouteNode>& nodes, double dist_m) {
  RacePose pose;
  if (nodes.empty()) return pose;
  if (nodes.size() == 1U || dist_m <= 0.0) {
    pose.pos = nodes.front().pos;
    pose.yaw_deg = nodes.size() >= 2U ? HeadingYawDeg(nodes[0].pos, nodes[1].pos) : nodes.front().yaw_deg;
    return pose;
  }
  for (size_t i = 0; i + 1U < nodes.size(); ++i) {
    const double d0 = nodes[i].dist_m;
    const double d1 = nodes[i + 1U].dist_m;
    if (dist_m <= d1 || i + 2U == nodes.size()) {
      const double seg = std::max(0.01, d1 - d0);
      const double alpha = std::clamp((dist_m - d0) / seg, 0.0, 1.0);
      const auto& a = nodes[i].pos;
      const auto& b = nodes[i + 1U].pos;
      pose.pos = RacePoint{
          a.x + (b.x - a.x) * alpha,
          a.y + (b.y - a.y) * alpha,
          a.z + (b.z - a.z) * alpha,
      };
      pose.yaw_deg = HeadingYawDeg(a, b);
      return pose;
    }
  }
  pose.pos = nodes.back().pos;
  pose.yaw_deg = HeadingYawDeg(nodes[nodes.size() - 2U].pos, nodes.back().pos);
  return pose;
}

RacePose StreetRacingEngine::ComputeStaggeredGridPose(
    const std::vector<RaceRouteNode>& nodes,
    int32_t rival_index) {
  // Staggered 2-column rolling start grid ahead of the start line along the road tangent:
  // The first row leaves room for V to enter within the start prompt radius.
  const double dist_ahead =
      kRaceGridFirstAheadM + static_cast<double>(rival_index) * kRaceGridRowSpacingM;
  RacePose pose = SampleRoutePose(nodes, dist_ahead);
  const double yaw_rad = pose.yaw_deg * (kPi / 180.0);
  // Forward in CP2077 is (-sin(yaw), cos(yaw)); Right vector is (cos(yaw), sin(yaw)).
  const double rx = std::cos(yaw_rad);
  const double ry = std::sin(yaw_rad);
  const double side = (rival_index % 2 == 0) ? -kRaceGridLateralOffsetM : kRaceGridLateralOffsetM;
  pose.pos.x += rx * side;
  pose.pos.y += ry * side;
  return pose;
}

std::optional<double> StreetRacingEngine::CheckpointHit(
    const RacePoint& prev,
    const RacePoint& cur,
    bool has_prev,
    const RaceCheckpoint& cp,
    float dt) {
  const bool inside = Dist2D(cur, cp.pos) <= cp.radius_m &&
                      std::abs(cur.z - cp.pos.z) <= kCheckpointMaxDzM;
  const double dx = cur.x - prev.x;
  const double dy = cur.y - prev.y;
  const double dz = cur.z - prev.z;
  const double length_sq = dx * dx + dy * dy;
  if (has_prev && length_sq > 1e-6 &&
      Dist3D(prev, cur) <= kMaxSampleSpeedMps * dt) {
    // Intersect the swept sample with the planar gate, then the height band.
    const double x = prev.x - cp.pos.x;
    const double y = prev.y - cp.pos.y;
    const double projection = -(x * dx + y * dy) / length_sq;
    const double closest_x = x + projection * dx;
    const double closest_y = y + projection * dy;
    const double span_sq = cp.radius_m * cp.radius_m -
                           closest_x * closest_x - closest_y * closest_y;
    if (span_sq >= 0.0) {
      const double span = std::sqrt(span_sq / length_sq);
      double enter = std::max(0.0, projection - span);
      double exit = std::min(1.0, projection + span);
      if (std::abs(dz) > 1e-6) {
        const double lower = (cp.pos.z - kCheckpointMaxDzM - prev.z) / dz;
        const double upper = (cp.pos.z + kCheckpointMaxDzM - prev.z) / dz;
        enter = std::max(enter, std::min(lower, upper));
        exit = std::min(exit, std::max(lower, upper));
      } else if (std::abs(prev.z - cp.pos.z) > kCheckpointMaxDzM) {
        return std::nullopt;
      }
      if (enter <= exit) return enter;
    }
  }
  if (inside) return 1.0;
  return std::nullopt;
}

int32_t StreetRacingEngine::StartRace(
    int32_t track_index,
    int64_t player_wallet_eddies,
    std::string* out_reason) {
  if (phase_ != RacePhase::Idle) {
    if (out_reason != nullptr) *out_reason = "A street race is already active.";
    return 0;
  }
  const auto* track = FindTrack(track_index);
  if (track == nullptr || track->route_nodes.size() < 2U || track->checkpoints.empty()) {
    if (out_reason != nullptr) *out_reason = "Invalid racing track.";
    return 0;
  }
  if (player_wallet_eddies < static_cast<int64_t>(track->entry_fee)) {
    if (out_reason != nullptr) {
      *out_reason = "Insufficient eddies for entry fee (need E$ " +
                    std::to_string(track->entry_fee) + ").";
    }
    return 0;
  }

  active_track_idx_ = track_index;
  phase_ = RacePhase::Staging;
  staging_sec_ = 0.0f;
  countdown_sec_ = kRaceCountdownDurationSec;
  last_countdown_int_ = 0;
  go_banner_sec_ = 0.0f;
  elapsed_sec_ = 0.0f;

  player_pos_ = track->route_nodes.front().pos;
  player_prev_pos_ = player_pos_;
  has_player_pos_ = false;
  player_cp_idx_ = 0;
  player_route_idx_ = 0;
  player_route_dist_m_ = 0.0;
  player_dist_to_next_cp_m_ = Dist2D(player_pos_, track->checkpoints.front().pos);
  player_finished_ = false;
  player_finish_time_sec_ = 0.0f;

  wrong_way_sec_ = 0.0f;
  wrong_way_ = false;
  off_track_dist_m_ = 0.0;
  off_track_sec_ = 0.0f;
  off_track_warning_ = false;
  out_of_vehicle_sec_ = 0.0f;

  finish_summary_ = RaceFinishSummary{};

  rivals_.clear();
  rivals_.reserve(track->rivals.size());
  for (size_t i = 0; i < track->rivals.size(); ++i) {
    RaceRivalState r;
    r.index = static_cast<int32_t>(i);
    r.profile = track->rivals[i];
    r.grid_pose = ComputeStaggeredGridPose(track->route_nodes, r.index);
    r.live_pos = r.grid_pose.pos;
    r.prev_pos = r.grid_pose.pos;
    r.has_live_pos = false;
    r.vehicle_ready = false;
    r.retired = false;
    r.checkpoint_index = 0;
    r.route_idx = 0;
    r.route_dist_m = kRaceGridFirstAheadM + static_cast<double>(r.index) * kRaceGridRowSpacingM;
    r.dist_to_next_cp_m = Dist2D(r.live_pos, track->checkpoints.front().pos);
    r.finished = false;
    r.finish_time_sec = 0.0f;
    UpdateRivalLookahead(*track, r);
    rivals_.push_back(std::move(r));
  }

  RecomputeRankings();
  return track->entry_fee;
}

void StreetRacingEngine::UpdateRivalTelemetry(
    int32_t rival_index,
    double x,
    double y,
    double z,
    bool vehicle_ready,
    bool alive) {
  if (rival_index < 0 || static_cast<size_t>(rival_index) >= rivals_.size()) {
    return;
  }
  auto& r = rivals_[static_cast<size_t>(rival_index)];
  r.vehicle_ready = vehicle_ready && alive;
  if (!alive && phase_ == RacePhase::Racing) r.retired = true;
  r.has_previous_sample = r.has_live_pos && r.vehicle_ready;
  r.has_live_pos = r.vehicle_ready;
  if (r.vehicle_ready) {
    r.prev_pos = r.live_pos;
    r.live_pos = RacePoint{x, y, z};
  }
}

void StreetRacingEngine::UpdateRivalLookahead(const RaceTrackDef& track, RaceRivalState& r) {
  const auto& nodes = track.route_nodes;
  if (nodes.size() < 2U) return;

  const size_t gate = track.checkpoints[static_cast<size_t>(r.checkpoint_index)].route_idx;
  const size_t scan_end = std::min(gate, r.route_idx + 8U);
  size_t best_idx = r.route_idx;
  double best_distance = std::numeric_limits<double>::max();
  double route_distance = r.route_dist_m;
  for (size_t i = r.route_idx; i < scan_end; ++i) {
    const auto projection = ProjectOntoSegment(r.live_pos, nodes[i].pos, nodes[i + 1U].pos);
    if (projection.distance < best_distance) {
      best_distance = projection.distance;
      best_idx = i;
      route_distance = std::lerp(nodes[i].dist_m, nodes[i + 1U].dist_m, projection.fraction);
    }
  }
  r.route_idx = best_idx;
  r.route_dist_m = std::max(r.route_dist_m, route_distance);
  const double target = RoadLookahead(nodes, best_idx, gate, r.route_dist_m, kRivalLookaheadDistM);
  r.lookahead_pos = SampleRoutePose(nodes, target).pos;

  const bool duel = track.mode == RaceMode::Duel;
  const double gap = r.route_dist_m - player_route_dist_m_;
  const float rubber_band = static_cast<float>(std::clamp(1.0 - gap / 600.0,
      duel ? 1.00 : 0.94, duel ? 1.30 : 1.25));
  const float straight = std::clamp(r.profile.base_speed_mps * rubber_band,
      duel ? 60.0f : 48.0f, duel ? 78.0f : 74.0f);
  float target_speed = straight;
  bool sharp_turn = false;
  const float braking = duel ? 10.0f : 8.0f;
  // Steering stays on a compact 55 m target. Braking must see farther at
  // motorway pace: 74 -> 22 m/s cannot safely happen inside that target window.
  const double brake_scan = std::max(kRivalCornerScanDistM,
      static_cast<double>(straight * straight / (2.0f * braking) + 8.0f));
  for (size_t i = best_idx; i + 1U < nodes.size(); ++i) {
    const double distance = nodes[i].dist_m - r.route_dist_m;
    if (distance > brake_scan) break;
    const double bend = std::abs(BendDegrees(nodes, i));
    const float corner_skill = std::min(1.0f, r.profile.corner_skill);
    float corner_speed = straight;
    if (bend > 85.0) corner_speed = 15.0f + 7.0f * corner_skill;
    else if (bend > 45.0) corner_speed = 22.0f + 10.0f * corner_skill;
    else if (bend >= 3.0) corner_speed = 38.0f + 17.0f * corner_skill;
    // Brake over the actual remaining distance, rather than crawling for an
    // entire lookahead window. Native steering still owns the apex.
    const float brake_cap = std::sqrt(corner_speed * corner_speed +
        2.0f * braking * static_cast<float>(std::max(0.0, distance - 8.0)));
    target_speed = std::min(target_speed, brake_cap);
    sharp_turn = sharp_turn || (bend > 45.0 && distance <= kRivalCornerScanDistM);
  }
  r.lookahead_speed_mps = target_speed;
  r.lookahead_min_speed_mps = sharp_turn ? 0.0f : target_speed * 0.88f;
  r.clear_traffic = true;
}

void StreetRacingEngine::RecomputeRankings() {
  struct Entry {
    int32_t id;  // -1 = player, 0..N-1 = rival index
    bool finished;
    bool retired;
    float finish_time;
    int32_t cp_idx;
    double dist_to_next;
  };

  std::vector<Entry> entries;
  entries.reserve(1U + rivals_.size());
  entries.push_back(Entry{
      -1,
      player_finished_,
      false,
      player_finish_time_sec_,
      player_cp_idx_,
      player_dist_to_next_cp_m_,
  });
  for (const auto& r : rivals_) {
    entries.push_back(Entry{
        r.index,
        r.finished,
        r.retired,
        r.finish_time_sec,
        r.checkpoint_index,
        r.dist_to_next_cp_m,
    });
  }

  std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
    if (a.finished != b.finished) return a.finished;
    if (a.finished && b.finished) {
      if (a.finish_time != b.finish_time) {
        return a.finish_time < b.finish_time;
      }
      return a.id < b.id;
    }
    if (a.retired != b.retired) return !a.retired;
    if (a.cp_idx != b.cp_idx) return a.cp_idx > b.cp_idx;
    if (a.dist_to_next != b.dist_to_next) {
      return a.dist_to_next < b.dist_to_next;
    }
    return a.id < b.id;
  });

  for (size_t i = 0; i < entries.size(); ++i) {
    const int32_t rank = static_cast<int32_t>(i) + 1;
    if (entries[i].id < 0) {
      player_position_ = rank;
    } else {
      rivals_[static_cast<size_t>(entries[i].id)].live_position = rank;
    }
  }
}

void StreetRacingEngine::FinishPlayerRace(const RaceTrackDef& track, float finish_time) {
  player_finished_ = true;
  player_finish_time_sec_ = finish_time;
  elapsed_sec_ = finish_time;
  RecomputeRankings();

  phase_ = RacePhase::Finished;
  last_completed_event_ = track.id;
  ++completed_event_sequence_;
  const int32_t place = player_position_;
  const int32_t payout = ComputeRacePayout(track, place) + Takedowns() * 2500;
  const int32_t sc_xp = ComputeRaceStreetCred(track, place);

  auto& pb = personal_bests_[track.id];
  const bool new_pb = pb.best_time_sec <= 0.0f || elapsed_sec_ < pb.best_time_sec;
  if (new_pb) {
    pb.best_time_sec = elapsed_sec_;
  }
  if (pb.best_place == 0 || place < pb.best_place) {
    pb.best_place = place;
  }
  if (place == 1) {
    pb.wins += 1;
  }
  pb.races_completed += 1;

  finish_summary_ = RaceFinishSummary{};
  finish_summary_.valid = true;
  finish_summary_.finished = true;
  finish_summary_.aborted = false;
  finish_summary_.track_index = active_track_idx_;
  finish_summary_.finish_place = place;
  finish_summary_.total_racers = TotalRacers();
  finish_summary_.elapsed_sec = elapsed_sec_;
  finish_summary_.entry_fee = track.entry_fee;
  finish_summary_.payout_eddies = payout;
  finish_summary_.takedowns = Takedowns();
  finish_summary_.street_cred_xp = sc_xp;
  finish_summary_.new_personal_best = new_pb;
  finish_summary_.personal_best_sec = pb.best_time_sec;
}

RaceStepEvents StreetRacingEngine::Step(
    float dt_sec,
    double player_x,
    double player_y,
    double player_z,
    bool player_in_vehicle) {
  RaceStepEvents ev;
  const auto* track = FindTrack(active_track_idx_);
  if (track == nullptr || !IsActive()) {
    return ev;
  }
  if (!std::isfinite(dt_sec) || dt_sec <= 0.0f) return ev;
  const float dt = dt_sec;

  const RacePoint cur_p{player_x, player_y, player_z};
  const bool sweep = has_player_pos_ && player_in_vehicle;
  player_prev_pos_ = sweep ? player_pos_ : cur_p;
  player_pos_ = cur_p;
  has_player_pos_ = player_in_vehicle;

  if (!player_in_vehicle) {
    out_of_vehicle_sec_ += dt;
    if (out_of_vehicle_sec_ > kRaceMaxOutOfVehicleSec) {
      AbortRace("Left vehicle for over 15 seconds.");
      ev.race_aborted = true;
      return ev;
    }
  } else {
    out_of_vehicle_sec_ = 0.0f;
  }

  // Phase 1: Staging (rivals materialize on staggered grid & mount drivers).
  if (phase_ == RacePhase::Staging) {
    staging_sec_ += dt;
    bool all_ready = true;
    for (const auto& r : rivals_) {
      if (!r.vehicle_ready) {
        all_ready = false;
        break;
      }
    }
    if (!all_ready && staging_sec_ >= kRaceStagingMaxSec) {
      AbortRace("The rival grid could not assemble.");
      ev.grid_failed = true;
      ev.race_aborted = true;
      return ev;
    }
    if (all_ready && staging_sec_ >= kRaceStagingMinSec) {
      phase_ = RacePhase::Countdown;
      countdown_sec_ = kRaceCountdownDurationSec;
      last_countdown_int_ = 3;
      ev.entered_countdown = true;
      ev.countdown_beep = true;
      ev.countdown_number = 3;
    }
    RecomputeRankings();
    return ev;
  }

  // Phase 2: Countdown (3..2..1..GO!).
  if (phase_ == RacePhase::Countdown) {
    countdown_sec_ -= dt;
    if (countdown_sec_ <= 0.0f) {
      countdown_sec_ = 0.0f;
      phase_ = RacePhase::Racing;
      go_banner_sec_ = kRaceGoBannerDurationSec;
      elapsed_sec_ = 0.0f;
      ev.race_started = true;
    } else {
      const int32_t ceil_num = static_cast<int32_t>(std::ceil(countdown_sec_));
      if (ceil_num < last_countdown_int_ && ceil_num >= 1) {
        last_countdown_int_ = ceil_num;
        ev.countdown_beep = true;
        ev.countdown_number = ceil_num;
      }
    }
    RecomputeRankings();
    return ev;
  }

  // Phase 3: Racing.
  elapsed_sec_ += dt;
  if (go_banner_sec_ > 0.0f) {
    go_banner_sec_ = std::max(0.0f, go_banner_sec_ - dt);
  }


  const int32_t cp_count = static_cast<int32_t>(track->checkpoints.size());

  std::optional<float> player_finish;
  if (player_in_vehicle) {
    const auto& nodes = track->route_nodes;
    const auto& gate = track->checkpoints[static_cast<size_t>(player_cp_idx_)];
    const size_t last_gate = player_cp_idx_ == 0 ? 0U :
        static_cast<size_t>(track->checkpoints[static_cast<size_t>(player_cp_idx_ - 1)].route_idx);
    const size_t next_gate = static_cast<size_t>(gate.route_idx);
    // Keep projection between the current pair of gates so an overpass, the
    // other side of a loop, or a shortcut cannot move the recovery point ahead.
    double best_distance = std::numeric_limits<double>::max();
    double heading_x = 0.0;
    double heading_y = 0.0;
    for (size_t i = last_gate; i < next_gate; ++i) {
      const auto& a = nodes[i];
      const auto& b = nodes[i + 1U];
      const auto projection = ProjectOntoSegment(player_pos_, a.pos, b.pos);
      if (projection.distance < best_distance) {
        best_distance = projection.distance;
        player_route_idx_ = i;
        player_route_dist_m_ = std::lerp(a.dist_m, b.dist_m, projection.fraction);
        heading_x = b.pos.x - a.pos.x;
        heading_y = b.pos.y - a.pos.y;
      }
    }

    off_track_dist_m_ = best_distance;
    off_track_warning_ = best_distance > kRaceOffTrackWarnDistM;
    off_track_sec_ = off_track_warning_ ? off_track_sec_ + dt : 0.0f;
    if (off_track_sec_ >= kRaceOffTrackRecoverSec) {
      ev.recovery_requested = true;
      off_track_sec_ = 0.0f;
    }

    const double dx = player_pos_.x - player_prev_pos_.x;
    const double dy = player_pos_.y - player_prev_pos_.y;
    const double speed = std::hypot(dx, dy) / dt;
    if (!off_track_warning_ && speed > 2.5 && speed <= kMaxSampleSpeedMps) {
      wrong_way_sec_ = dx * heading_x + dy * heading_y < 0.0 ? wrong_way_sec_ + dt : 0.0f;
    } else {
      wrong_way_sec_ = 0.0f;
    }
    wrong_way_ = wrong_way_sec_ >= kRaceWrongWayTriggerSec;

    if (const auto hit = CheckpointHit(player_prev_pos_, player_pos_, sweep, gate, dt)) {
      ev.player_passed_checkpoint = true;
      ev.checkpoint_just_passed = player_cp_idx_++;
      player_route_idx_ = next_gate;
      player_route_dist_m_ = nodes[next_gate].dist_m;
      wrong_way_sec_ = 0.0f;
      wrong_way_ = false;
      if (player_cp_idx_ == cp_count) {
        player_dist_to_next_cp_m_ = 0.0;
        player_finish = elapsed_sec_ - dt + static_cast<float>(*hit) * dt;
      }
    }
    if (!player_finish) {
      player_dist_to_next_cp_m_ =
          Dist3D(player_pos_, track->checkpoints[static_cast<size_t>(player_cp_idx_)].pos);
    }
  } else {
    off_track_warning_ = false;
    off_track_sec_ = 0.0f;
    wrong_way_ = false;
    wrong_way_sec_ = 0.0f;
  }

  for (auto& r : rivals_) {
    if (r.finished || r.retired || !r.vehicle_ready) continue;
    const auto& gate = track->checkpoints[static_cast<size_t>(r.checkpoint_index)];
    if (const auto hit = CheckpointHit(r.prev_pos, r.live_pos, r.has_previous_sample, gate, dt)) {
      ++r.checkpoint_index;
      r.route_idx = std::max(r.route_idx, static_cast<size_t>(gate.route_idx));
      if (r.checkpoint_index == cp_count) {
        r.finished = true;
        r.finish_time_sec = elapsed_sec_ - dt + static_cast<float>(*hit) * dt;
        r.dist_to_next_cp_m = 0.0;
        continue;
      }
    }
    r.dist_to_next_cp_m =
        Dist3D(r.live_pos, track->checkpoints[static_cast<size_t>(r.checkpoint_index)].pos);
    UpdateRivalLookahead(*track, r);
  }

  if (player_finish) {
    ev.player_finished = true;
    FinishPlayerRace(*track, *player_finish);
    return ev;
  }
  RecomputeRankings();
  return ev;
}

void StreetRacingEngine::ResetPlayerSample() {
  has_player_pos_ = false;
}

void StreetRacingEngine::RestoreBestTime(int32_t track_index, float seconds) {
  const auto* track = FindTrack(track_index);
  if (track != nullptr && std::isfinite(seconds) && seconds > 0.0f) {
    personal_bests_[track->id].best_time_sec = seconds;
  }
}

bool StreetRacingEngine::AbortRace(std::string_view reason) {
  if (!IsActive()) {
    return false;
  }
  const auto* track = FindTrack(active_track_idx_);
  phase_ = RacePhase::Aborted;
  finish_summary_ = RaceFinishSummary{};
  finish_summary_.valid = true;
  finish_summary_.finished = false;
  finish_summary_.aborted = true;
  finish_summary_.track_index = active_track_idx_;
  finish_summary_.finish_place = 0;
  finish_summary_.total_racers = TotalRacers();
  finish_summary_.elapsed_sec = elapsed_sec_;
  finish_summary_.entry_fee = (track != nullptr) ? track->entry_fee : 0;
  finish_summary_.payout_eddies = 0;
  finish_summary_.street_cred_xp = 0;
  finish_summary_.abort_reason = std::string(reason);
  return true;
}

void StreetRacingEngine::ResetToIdle() {
  phase_ = RacePhase::Idle;
  active_track_idx_ = -1;
  staging_sec_ = 0.0f;
  countdown_sec_ = 0.0f;
  last_countdown_int_ = 0;
  go_banner_sec_ = 0.0f;
  elapsed_sec_ = 0.0f;
  has_player_pos_ = false;
  player_cp_idx_ = 0;
  player_dist_to_next_cp_m_ = 0.0;
  player_route_idx_ = 0;
  player_route_dist_m_ = 0.0;
  player_position_ = 1;
  player_finished_ = false;
  player_finish_time_sec_ = 0.0f;
  wrong_way_sec_ = 0.0f;
  wrong_way_ = false;
  off_track_dist_m_ = 0.0;
  off_track_sec_ = 0.0f;
  off_track_warning_ = false;
  out_of_vehicle_sec_ = 0.0f;
  rivals_.clear();
}

void StreetRacingEngine::ClearSessionState() {
  ResetToIdle();
  finish_summary_ = RaceFinishSummary{};
  personal_bests_.clear();
  last_completed_event_.clear();
  completed_event_sequence_ = 0;
}

int32_t StreetRacingEngine::TotalCheckpoints() const {
  const auto* track = FindTrack(active_track_idx_);
  return track != nullptr ? static_cast<int32_t>(track->checkpoints.size()) : 0;
}

float StreetRacingEngine::OutOfVehicleRemainingSec() const {
  if (phase_ != RacePhase::Racing || out_of_vehicle_sec_ <= 0.0f) {
    return kRaceMaxOutOfVehicleSec;
  }
  return std::max(0.0f, kRaceMaxOutOfVehicleSec - out_of_vehicle_sec_);
}

RacePose StreetRacingEngine::GetPlayerRecoveryPose() const {
  RacePose pose;
  const auto* track = FindTrack(active_track_idx_);
  if (track == nullptr || track->route_nodes.empty()) return pose;
  const size_t idx = std::min(player_route_idx_, track->route_nodes.size() - 1U);
  pose.pos = track->route_nodes[idx].pos;
  pose.yaw_deg = track->route_nodes[idx].yaw_deg;
  return pose;
}

RacePoint StreetRacingEngine::PlayerGuidePoint() const {
  const auto* track = ActiveTrack();
  if (track == nullptr || player_cp_idx_ >= TotalCheckpoints()) return {};
  const auto& gate = track->checkpoints[static_cast<size_t>(player_cp_idx_)];
  const double target = RoadLookahead(
      track->route_nodes, player_route_idx_, gate.route_idx, player_route_dist_m_, kPlayerLookaheadDistM);
  return SampleRoutePose(track->route_nodes, target).pos;
}

RacePoint StreetRacingEngine::CheckpointPoint(int32_t offset) const {
  const auto* track = ActiveTrack();
  const int32_t index = player_cp_idx_ + offset;
  if (track == nullptr || index < 0 || index >= TotalCheckpoints()) return {};
  return track->checkpoints[static_cast<size_t>(index)].pos;
}

int32_t StreetRacingEngine::PlayerLap() const {
  const auto* track = ActiveTrack();
  if (track == nullptr) return 0;
  const int32_t per_lap = track->checkpoints_per_lap > 0 ? track->checkpoints_per_lap : TotalCheckpoints();
  return per_lap > 0 ? std::min(track->laps, 1 + player_cp_idx_ / per_lap) : 1;
}

RaceTurnGuidance StreetRacingEngine::TurnGuidance() const {
  const auto* track = ActiveTrack();
  if (track == nullptr || player_cp_idx_ >= TotalCheckpoints()) return {};
  const size_t gate = track->checkpoints[static_cast<size_t>(player_cp_idx_)].route_idx;
  // The ribbon's distance belongs to the same bend as its severity, rather
  // than borrowing the distance to a checkpoint beyond that bend.
  double signed_bend = 0.0;
  size_t bend_index = gate;
  for (size_t i = player_route_idx_ + 1U; i <= gate && i + 1U < track->route_nodes.size(); ++i) {
    const double bend = BendDegrees(track->route_nodes, i);
    if (std::abs(bend) > std::abs(signed_bend)) {
      signed_bend = bend;
      bend_index = i;
    }
  }
  const double angle = std::abs(signed_bend);
  RaceTurn turn = RaceTurn::Straight;
  if (angle > 85.0) turn = RaceTurn::Hairpin;
  else if (angle > 45.0) turn = signed_bend > 0.0 ? RaceTurn::HardLeft : RaceTurn::HardRight;
  else if (angle >= 10.0) turn = signed_bend > 0.0 ? RaceTurn::Left : RaceTurn::Right;
  return {turn, std::max(0.0, track->route_nodes[bend_index].dist_m - player_route_dist_m_)};
}

void StreetRacingEngine::RecordRivalWreck(int32_t rival_index) {
  const auto* track = ActiveTrack();
  if (phase_ != RacePhase::Racing || track == nullptr || track->mode != RaceMode::DeathRace ||
      rival_index < 0 || static_cast<size_t>(rival_index) >= rivals_.size()) return;
  auto& rival = rivals_[static_cast<size_t>(rival_index)];
  if (!rival.finished) {
    rival.wrecked = true;
    rival.retired = true;
  }
}

int32_t StreetRacingEngine::Takedowns() const {
  return static_cast<int32_t>(std::count_if(rivals_.begin(), rivals_.end(),
      [](const auto& rival) { return rival.wrecked; }));
}

const RaceRivalState* StreetRacingEngine::FindRival(int32_t rival_index) const {
  if (rival_index < 0 || static_cast<size_t>(rival_index) >= rivals_.size()) {
    return nullptr;
  }
  return &rivals_[static_cast<size_t>(rival_index)];
}

PersonalBestRecord StreetRacingEngine::GetPersonalBest(std::string_view track_id) const {
  const auto it = personal_bests_.find(std::string(track_id));
  if (it == personal_bests_.end()) return PersonalBestRecord{};
  return it->second;
}

}  // namespace neon::sim
