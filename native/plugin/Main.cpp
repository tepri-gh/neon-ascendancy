#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <RED4ext/CNamePool.hpp>
#include <RED4ext/Containers/StaticArray.hpp>
#include <RED4ext/Handle.hpp>
#include <RED4ext/RED4ext.hpp>
#include <RED4ext/ResourceDepot.hpp>
#include <RED4ext/ResourceLoader.hpp>
#include <RED4ext/Scripting/Natives/gameIDynamicEntityIDSystem.hpp>
#include <RED4ext/Scripting/Natives/gameIEntityStubSystem.hpp>
#include <RED4ext/Scripting/Natives/gameIPopulationSystem.hpp>
#include <RED4ext/Scripting/Natives/Generated/ent/Entity.hpp>
#include <RED4ext/Scripting/Natives/Generated/game/MovingPlatformAttachEntity.hpp>
#include <RED4ext/Scripting/Natives/Generated/game/MovingPlatformDetachEntity.hpp>
#include <RED4ext/TweakDB.hpp>
#include <RedLib.hpp>

#include "assault.hpp"
#include "bounty_plan.hpp"
#include "comms.hpp"
#include "contract_runner.hpp"
#include "era.hpp"
#include "garrison.hpp"
#include "map_overlay.hpp"
#include "people.hpp"
#include "sim.hpp"
#include "store.hpp"
#include "transit.hpp"
#include "transit_dispatch.hpp"
#include "world_sim.hpp"

namespace {

constexpr double kCombatMissionRadiusXY = 160.0;
constexpr double kCombatMissionRadiusZ = 60.0;

// Ascendancy clean-slate .gamedef redirect. On EP1 installs, native
// StartNewGame loads ep1\quest\ep1.gamedef (when !IsExpansionStandalone); on
// non-EP1 installs it loads base\quest\cyberpunk2077.gamedef. Redirecting both
// covers every install while keeping ep1_standalone.gamedef and vanilla New
// Game completely untouched.
constexpr const char* kVanillaBaseGamedefPath = "base\\quest\\cyberpunk2077.gamedef";
constexpr const char* kVanillaEp1GamedefPath = "ep1\\quest\\ep1.gamedef";
constexpr const char* kAscendancyGamedefPath = "mod\\neon_ascendancy\\ascendancy.gamedef";
constexpr const char* kAscendancyQuestPath = "mod\\neon_ascendancy\\ascendancy.quest";
constexpr const char* kAscendancyQuestPhasePath = "mod\\neon_ascendancy\\ascendancy.questphase";

// H10 apartment player spawn marker (worldStaticMarkerNode in
// always_loaded_1.streamingsector at (-1383.64, 1271.17, 123.06), literal tag
// "mq000_spwn_player" matching vanilla mq000.gamedef and
// data/clean-slate/clean_slate_spec.json). Native StartNewGame overrides
// gamedef.spawnPointTags with LifePath_Record.NewGameSpawnTag(), so
// NcArmAscendancyStart temporarily swaps the three unique
// LifePaths.*.newGameSpawnTag flats in-place and NcDisarmAscendancyStart
// restores their exact original CNames so vanilla New Game is untouched.
constexpr const char* kAscendancySpawnTag = "mq000_spwn_player";
constexpr std::array<const char*, 3> kLifePathSpawnTagFlats = {
    "LifePaths.Nomad.newGameSpawnTag",
    "LifePaths.Corporate.newGameSpawnTag",
    "LifePaths.StreetKid.newGameSpawnTag",
};

RED4ext::v1::PluginHandle g_plugin_handle = nullptr;
const RED4ext::v1::Sdk* g_sdk = nullptr;
HMODULE g_module_handle = nullptr;
PVOID g_veh_handle = nullptr;
char g_crash_log_path[1024] = {};
std::atomic<int> g_crash_log_count{0};

void FormatModuleAddr(uintptr_t addr, char* out, size_t out_size) {
  HMODULE mod = nullptr;
  if (addr != 0 &&
      GetModuleHandleExA(
          GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
          reinterpret_cast<LPCSTR>(addr),
          &mod) &&
      mod != nullptr) {
    char mod_path[512] = {};
    DWORD len = GetModuleFileNameA(mod, mod_path, static_cast<DWORD>(sizeof(mod_path) - 1));
    const char* base = mod_path;
    for (DWORD i = 0; i < len; ++i) {
      if (mod_path[i] == '\\' || mod_path[i] == '/') {
        base = mod_path + i + 1;
      }
    }
    const uintptr_t rva = addr - reinterpret_cast<uintptr_t>(mod);
    std::snprintf(out, out_size, "%s+0x%llx", base, static_cast<unsigned long long>(rva));
    return;
  }
  std::snprintf(out, out_size, "0x%llx", static_cast<unsigned long long>(addr));
}

LONG CALLBACK NeonCrashVeh(EXCEPTION_POINTERS* ep) {
  static thread_local bool s_in_veh = false;
  if (s_in_veh || ep == nullptr || ep->ExceptionRecord == nullptr || ep->ContextRecord == nullptr) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  const DWORD code = ep->ExceptionRecord->ExceptionCode;
  const bool fatal =
      code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR ||
      code == EXCEPTION_ILLEGAL_INSTRUCTION || code == EXCEPTION_PRIV_INSTRUCTION ||
      code == EXCEPTION_INT_DIVIDE_BY_ZERO || code == EXCEPTION_STACK_OVERFLOW ||
      code == EXCEPTION_ARRAY_BOUNDS_EXCEEDED || code == 0xC0000374u ||
      code == 0xC0000409u;
  if (!fatal || g_crash_log_path[0] == '\0') {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  const int idx = g_crash_log_count.fetch_add(1, std::memory_order_relaxed);
  if (idx >= 8) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  s_in_veh = true;

  char buf[8192];
  int pos = 0;
  auto append = [&](const char* fmt, auto... args) {
    if (pos < static_cast<int>(sizeof(buf)) - 1) {
      int n = std::snprintf(buf + pos, sizeof(buf) - static_cast<size_t>(pos), fmt, args...);
      if (n > 0) {
        pos += (n < static_cast<int>(sizeof(buf)) - pos) ? n : (static_cast<int>(sizeof(buf)) - 1 - pos);
      }
    }
  };

  SYSTEMTIME st{};
  GetLocalTime(&st);
  char addr_str[256];
  FormatModuleAddr(
      reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress),
      addr_str,
      sizeof(addr_str));
  append(
      "\n=== EXCEPTION #%d [%04u-%02u-%02u %02u:%02u:%02u.%03u] TID=%lu ===\n"
      "code=0x%08lx addr=%s",
      idx + 1,
      st.wYear,
      st.wMonth,
      st.wDay,
      st.wHour,
      st.wMinute,
      st.wSecond,
      st.wMilliseconds,
      static_cast<unsigned long>(GetCurrentThreadId()),
      static_cast<unsigned long>(code),
      addr_str);
  if ((code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR) &&
      ep->ExceptionRecord->NumberParameters >= 2) {
    const ULONG_PTR op = ep->ExceptionRecord->ExceptionInformation[0];
    const ULONG_PTR fault = ep->ExceptionRecord->ExceptionInformation[1];
    const char* op_name = (op == 0) ? "READ" : (op == 1) ? "WRITE" : (op == 8) ? "EXEC" : "OTHER";
    append(" av=%s fault=0x%llx", op_name, static_cast<unsigned long long>(fault));
  }
  const CONTEXT& c = *ep->ContextRecord;
  append(
      "\nRIP=0x%llx RSP=0x%llx RBP=0x%llx\n"
      "RAX=0x%llx RCX=0x%llx RDX=0x%llx RBX=0x%llx\n"
      "RSI=0x%llx RDI=0x%llx R8=0x%llx R9=0x%llx\n"
      "R10=0x%llx R11=0x%llx R12=0x%llx R13=0x%llx R14=0x%llx R15=0x%llx\n"
      "Unwind stack:\n",
      static_cast<unsigned long long>(c.Rip),
      static_cast<unsigned long long>(c.Rsp),
      static_cast<unsigned long long>(c.Rbp),
      static_cast<unsigned long long>(c.Rax),
      static_cast<unsigned long long>(c.Rcx),
      static_cast<unsigned long long>(c.Rdx),
      static_cast<unsigned long long>(c.Rbx),
      static_cast<unsigned long long>(c.Rsi),
      static_cast<unsigned long long>(c.Rdi),
      static_cast<unsigned long long>(c.R8),
      static_cast<unsigned long long>(c.R9),
      static_cast<unsigned long long>(c.R10),
      static_cast<unsigned long long>(c.R11),
      static_cast<unsigned long long>(c.R12),
      static_cast<unsigned long long>(c.R13),
      static_cast<unsigned long long>(c.R14),
      static_cast<unsigned long long>(c.R15));

  CONTEXT uc = c;
  for (int frame = 0; frame < 32 && uc.Rip != 0; ++frame) {
    char fstr[256];
    FormatModuleAddr(static_cast<uintptr_t>(uc.Rip), fstr, sizeof(fstr));
    append("  #%02d %s (0x%llx)\n", frame, fstr, static_cast<unsigned long long>(uc.Rip));
    DWORD64 img_base = 0;
    PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(uc.Rip, &img_base, nullptr);
    if (rf != nullptr) {
      PVOID handler_data = nullptr;
      DWORD64 establisher_frame = 0;
      RtlVirtualUnwind(
          UNW_FLAG_NHANDLER,
          img_base,
          uc.Rip,
          rf,
          &uc,
          &handler_data,
          &establisher_frame,
          nullptr);
    } else {
      // Leaf function: return address sits at [RSP]
      if (uc.Rsp < 0x10000) {
        break;
      }
      uc.Rip = *reinterpret_cast<const DWORD64*>(uc.Rsp);
      uc.Rsp += 8;
    }
  }

  HANDLE h = CreateFileA(
      g_crash_log_path,
      FILE_APPEND_DATA,
      FILE_SHARE_READ | FILE_SHARE_WRITE,
      nullptr,
      OPEN_ALWAYS,
      FILE_ATTRIBUTE_NORMAL,
      nullptr);
  if (h != INVALID_HANDLE_VALUE) {
    DWORD written = 0;
    WriteFile(h, buf, static_cast<DWORD>(pos), &written, nullptr);
    FlushFileBuffers(h);
    CloseHandle(h);
  }
  s_in_veh = false;
  return EXCEPTION_CONTINUE_SEARCH;
}

struct GarrisonNodeOverride {
  int32_t faction_id = 0;        // 0 = use world.db initial_faction_id
  float strength_ratio = 1.0f;
  uint64_t boss_generation = 0;
  int8_t enabled_override = -1;  // -1 = use world.db is_pilot_enabled, 0 = off, 1 = on
  uint64_t informant_generation = 0;  // Rises each time the node's marked informant goes down.
};

struct ActiveGarrisonPlan {
  int32_t node_id = 0;
  int32_t faction_id = 0;
  int32_t weapons_tier = 1;
  int32_t cyberware_tier = 1;
  std::vector<neon::sim::GarrisonSpawnSlot> slots;
  int32_t informant_slot = -1;  // The non-boss slot carrying the node's informant (EliminateInformant).
};

struct BoundGarrisonEntity {
  int32_t node_id = 0;
  int32_t slot_index = 0;
  int32_t faction_id = 0;
  bool is_boss = false;
  std::string boss_display_name;
  bool is_informant = false;
};

// P-06: Live bound entity belonging to an active NCPD Criminal Bounty encounter.
struct BoundBountyEntity {
  int32_t contract_id = 0;
  int32_t slot_index = 0;
  bool is_target = false;
  std::string target_display_name;
};

// Milestone #3: a player raid order waiting for the transit adapter to summon
// its convoy (set by a map assault or an accepted AssaultSupport contract).
struct PendingPlayerRaid {
  int32_t battle_id = 0;
  int32_t attacker_faction_id = 0;
  int32_t target_node_id = 0;
  int32_t origin_node_id = 0;  // 0 = no routed friendly node; V is picked up where V stands.
  int32_t squad_size = 8;
};

struct CoreRuntime {
  std::mutex mu;
  std::string plugin_dir_utf8;
  neon::store::WorldDb world;
  neon::store::PlaythroughDb playthrough;
  std::unique_ptr<neon::sim::SimEngine> engine;
  neon::sim::SimState state;
  std::unique_ptr<neon::sim::WorldSimEngine> world_sim;
  neon::sim::WorldSimState world_sim_state;
  neon::sim::CommsEngine comms;
  bool world_sim_ready = false;
  std::unordered_set<uint64_t> counted_kill_entities;
  std::vector<neon::sim::SafeSanctuaryZone> safe_sanctuaries;
  std::unordered_map<uint64_t, int32_t> control_center_pins;
  std::unordered_map<uint64_t, int32_t> faction_hq_pins;  // mappin id -> faction id
  std::unordered_map<uint64_t, int32_t> map_node_pins;    // mappin id -> 123-node id
  std::unordered_map<uint64_t, int32_t> map_anchor_pins;  // mappin id -> anchor index [0..3]
  std::vector<neon::sim::MapNodePolygon> map_node_polygons;
  std::unordered_map<int32_t, size_t> map_poly_index;
  std::array<neon::sim::Vec2d, 4> map_anchor_screen{};
  std::array<bool, 4> map_anchor_valid{};
  neon::sim::Homography2D map_homography;
  std::unordered_map<int32_t, std::vector<neon::sim::Vec2d>> map_projected_polys;
  int32_t map_visual_mode = 0;
  std::unordered_map<int32_t, neon::sim::FactionTechTiers> faction_tech_overrides;
  std::unordered_map<int32_t, GarrisonNodeOverride> garrison_overrides;
  std::unordered_map<int32_t, ActiveGarrisonPlan> active_garrison_plans;
  std::unordered_map<uint64_t, BoundGarrisonEntity> bound_garrison_entities;
  // P-06: Active streamed NCPD Criminal Bounty encounter plans & bound entities.
  std::unordered_map<int32_t, neon::sim::BountyEncounterPlan> active_bounty_plans;
  std::unordered_map<uint64_t, BoundBountyEntity> bound_bounty_entities;
  std::vector<int32_t> last_range_query_nodes;
  neon::sim::PersonLedger people_ledger;
  bool people_seeded = false;
  neon::sim::AssaultState active_assault;
  std::vector<neon::sim::DefenderSnapshot> assault_defender_frame;
  std::unordered_map<uint64_t, int32_t> assault_entity_to_slot;
  bool assault_defenders_streamed = false;  // S14: the garrison slice is loaded this tick.
  neon::sim::TransitLedger transit_ledger;
  std::unordered_map<uint64_t, std::string> transit_vip_names;
  std::vector<neon::store::UpstreamRoadAnchor> cached_upstream_anchors;
  std::vector<int32_t> cached_stream_candidates;
  std::vector<neon::sim::RouteSpawnCandidate> cached_route_slides;
  PendingPlayerRaid pending_player_raid;
  std::unordered_set<int32_t> raid_dispatched_battles;  // One contract pickup per battle.
  std::array<RED4ext::CName, kLifePathSpawnTagFlats.size()> saved_lifepath_spawn_tags{};
  std::array<bool, kLifePathSpawnTagFlats.size()> saved_lifepath_spawn_tag_valid{};
  uint32_t playthrough_id_hi = 0;
  uint32_t playthrough_id_lo = 0;
  bool world_loaded = false;
  bool session_active = false;
  bool sanitizer_active = false;
  bool ascendancy_start_pending = false;
  bool lifepath_spawn_tags_overridden = false;
};

CoreRuntime g_rt;

void LogInfo(const char* msg) {
  if (g_sdk != nullptr && g_sdk->logger != nullptr && g_plugin_handle != nullptr) {
    g_sdk->logger->Info(g_plugin_handle, msg);
  }
}

void LogWarn(const char* msg) {
  if (g_sdk != nullptr && g_sdk->logger != nullptr && g_plugin_handle != nullptr) {
    g_sdk->logger->Warn(g_plugin_handle, msg);
  }
}

void LogError(const char* msg) {
  if (g_sdk != nullptr && g_sdk->logger != nullptr && g_plugin_handle != nullptr) {
    g_sdk->logger->Error(g_plugin_handle, msg);
  }
}

void PushHudNoticeLocked(
    std::string msg, neon::sim::HudPriority priority = neon::sim::HudPriority::High) {
  g_rt.world_sim_state.hud_notices.Push({std::move(msg), priority});
}

std::string WideToUtf8(const std::wstring& ws) {
  if (ws.empty()) return {};
  const int needed = WideCharToMultiByte(
      CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
  if (needed <= 0) return {};
  std::string out(static_cast<size_t>(needed), '\0');
  WideCharToMultiByte(
      CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), needed, nullptr, nullptr);
  return out;
}

std::wstring Utf8ToWide(const std::string& s) {
  if (s.empty()) return {};
  const int needed = MultiByteToWideChar(
      CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (needed <= 0) return {};
  std::wstring out(static_cast<size_t>(needed), L'\0');
  MultiByteToWideChar(
      CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
  return out;
}

std::string ResolvePluginDirUtf8() {
  wchar_t buf[MAX_PATH] = {};
  const DWORD len = GetModuleFileNameW(g_module_handle, buf, MAX_PATH);
  if (len == 0 || len >= MAX_PATH) {
    return ".";
  }
  std::wstring path(buf, len);
  const size_t slash = path.find_last_of(L"\\/");
  if (slash != std::wstring::npos) {
    path.resize(slash);
  }
  return WideToUtf8(path);
}

void EnsureDirExists(const std::string& dir_utf8) {
  const std::wstring wdir = Utf8ToWide(dir_utf8);
  if (!wdir.empty()) {
    CreateDirectoryW(wdir.c_str(), nullptr);
  }
}

std::string FormatPlaythroughDbPath(
    const std::string& plugin_dir, uint32_t id_hi, uint32_t id_lo) {
  const std::string dir = plugin_dir + "\\playthroughs";
  EnsureDirExists(dir);
  char name[64] = {};
  std::snprintf(name, sizeof(name), "\\pt_%08x%08x.db", id_hi, id_lo);
  return dir + name;
}

bool EnsureWorldLoadedLocked() {
  if (g_rt.world_loaded) {
    return true;
  }
  const std::string world_path = g_rt.plugin_dir_utf8 + "\\world.db";
  std::string err;
  if (!g_rt.world.Open(world_path, true, err)) {
    LogWarn(("world.db immutable open failed (" + err + "); retrying standard read-only").c_str());
    err.clear();
    if (!g_rt.world.Open(world_path, false, err)) {
      LogError(("Failed to open world.db at " + world_path + ": " + err).c_str());
      return false;
    }
  }
  g_rt.engine = std::make_unique<neon::sim::SimEngine>(g_rt.world.BuildTerritoryDefs());
  g_rt.world_sim = std::make_unique<neon::sim::WorldSimEngine>(g_rt.world.BuildWorldSimDefs());
  g_rt.comms.LoadPresets(g_rt.world.CommsPresets());
  {
    const auto& gnodes = g_rt.world.GarrisonNodes();
    std::vector<neon::sim::MapNodeSeed> seeds;
    seeds.reserve(gnodes.size());
    for (const auto& g : gnodes) {
      seeds.push_back(neon::sim::MapNodeSeed{
          g.node_id,
          g.area_pos.x,
          g.area_pos.y,
          neon::sim::DefaultMapNodeRadiusCap(g.area_pos.x, g.area_pos.y),
      });
    }
    g_rt.map_node_polygons = neon::sim::BuildBoundedVoronoiPolygons(seeds);
    g_rt.map_poly_index.clear();
    for (size_t i = 0; i < g_rt.map_node_polygons.size(); ++i) {
      g_rt.map_poly_index[g_rt.map_node_polygons[i].node_id] = i;
    }
  }
  g_rt.world_loaded = true;
  LogInfo(("Loaded world.db hash=" + g_rt.world.ContentHash().substr(0, 12)).c_str());
  return true;
}

std::string ResolveFactionNameLocked(int32_t faction_id) {
  if (g_rt.world_sim_ready) {
    const auto* faction = neon::sim::PoliticsEngine::FindFactionConst(
        g_rt.world_sim_state.politics, faction_id);
    if (faction != nullptr) return faction->display_name;
  }
  if (faction_id >= neon::sim::kPlayerFactionIdBase) {
    const auto* org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
    if (org != nullptr && org->faction_id == faction_id) {
      return org->display_name;
    }
    return "Player Gang";
  }
  const auto* fac = g_rt.world.FindFaction(faction_id);
  return fac != nullptr ? fac->display_name : "Unclaimed";
}

uint32_t ResolveFactionColorLocked(int32_t faction_id) {
  if (g_rt.world_sim_ready) {
    if (const auto* pf = neon::sim::PoliticsEngine::FindFactionConst(
            g_rt.world_sim_state.politics, faction_id);
        pf != nullptr && pf->custom_color_rgba != 0U) {
      return pf->custom_color_rgba;
    }
  }
  if (faction_id >= neon::sim::kPlayerFactionIdBase) {
    return neon::sim::kPlayerOrgColorRgba;
  }
  const auto* fac = g_rt.world.FindFaction(faction_id);
  return fac != nullptr ? fac->color_rgba_packed : 0xAAAAAAFFU;
}

std::string ResolveFactionVisualStyleLocked(int32_t faction_id) {
  if (g_rt.world_sim_ready) {
    if (const auto* pf = neon::sim::PoliticsEngine::FindFactionConst(
            g_rt.world_sim_state.politics, faction_id);
        pf != nullptr && !pf->visual_style_key.empty()) {
      return pf->visual_style_key;
    }
  }
  return {};
}

int32_t ResolveOwnerFactionIdLocked(int32_t sub_territory_id) {
  if (g_rt.session_active) {
    const auto* tr = neon::sim::SimEngine::FindTerritoryConst(g_rt.state, sub_territory_id);
    if (tr != nullptr) {
      return tr->owner_faction_id;
    }
  }
  const auto* st = g_rt.world.FindSubTerritory(sub_territory_id);
  return st != nullptr ? st->initial_owner_faction_id : 0;
}

// --- Native functions exposed to redscript 1.x via RedLib -------------------

Red::CString NcCoreVersion() {
  return Red::CString("0.0.0-dev");
}

void NcLogInfo(Red::CString msg) {
  LogInfo(msg.c_str());
}

// Build a GlobalNodeRef from an already-hashed NodeRef id.
//
// redscript 1.x cannot construct a NodeRef from a Uint64 (no NodeRef literal
// syntax and no integer->NodeRef cast in the surface), so any script that needs
// to address an authored world node must call this helper. The hash is the
// engine's own: FNV-1a 64-bit over the authored path with '#' removed, which is
// exactly what tools/extract-sites.py reproduces from nodeData[].globalNodeId.hash
// and what RED4ext::NodeRef::Hash() computes for a "#name" string.
//
// Returning RED4ext::NodeRef here is safe: RedLib maps NodeRef to the RTTI type
// "NodeRef" and GlobalNodeRef to "worldGlobalNodeRef", and both are 8-byte
// trivially-copyable structs assigned directly by the RTTI return buffer.
Red::GlobalNodeRef NcResolveNodeRefByHash(uint64_t node_ref_hash) {
  return Red::GlobalNodeRef(node_ref_hash);
}

// Hash an authored NodeRef path with the engine's own RED4ext::NodeRef::Hash()
// (FNV-1a 64-bit, '#' skipped, ';'-to-'/' handled). redscript has no character
// code primitive, so it cannot compute this itself; this companion exists so a
// script can turn an extracted "#global/path/#name" string into the Uint64 that
// NcResolveNodeRefByHash expects.
uint64_t NcHashNodeRefPath(Red::CString path) {
  return RED4ext::NodeRef::Hash(path.c_str());
}

// Build a local NodeRef from a hash so redscript can feed it to the engine's
// ResolveNodeRef(local, root). Vanilla resolves short "#name" community
// spawners and prefab-relative door refs exactly this way
// (NPCReference.GetSpawnerEntityID). Returns NodeRef (RTTI "NodeRef"), not
// GlobalNodeRef, because ResolveNodeRef's first argument is a NodeRef.
Red::NodeRef NcNodeRefFromHash(uint64_t node_ref_hash) {
  return Red::NodeRef(node_ref_hash);
}


void NcSetSanitizerActive(bool active) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.sanitizer_active = active;
}

bool NcIsSanitizerActive() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.sanitizer_active;
}

void NcSetAscendancyStartPending(bool pending) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.ascendancy_start_pending = pending;
}

bool NcIsAscendancyStartPending() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.ascendancy_start_pending;
}

// In-place flat swap for LifePaths.*.newGameSpawnTag. Safe because the three
// vanilla tag CNames (#q000_nomad_wp_garage_start,
// #q000_corpo_spwn_player_toilet_female, #q000_kid_spawn_start) are unique
// across the entire TweakDB, so their FlatValue slots in flatDataBuffer are
// never pooled with any other record. LifePath_Record::NewGameSpawnTag() reads
// *(CName*)(staticFlatDataBuffer + offset) directly via GetValueOffset_CName.
// NOTE: Never call TweakDB::GetFlatValue() while holding tdb->mutex00 because
// GetFlatValue() acquires a shared_lock on mutex00 itself.
int OverrideLifePathSpawnTagsLocked(const RED4ext::CName target_tag) {
  RED4ext::TweakDB* tdb = RED4ext::TweakDB::Get();
  if (tdb == nullptr) {
    LogWarn("NcArmAscendancyStart: TweakDB::Get() unavailable");
    return 0;
  }

  int swapped = 0;
  std::lock_guard<RED4ext::SharedSpinLock> tdb_guard(tdb->mutex00);
  const uintptr_t buf =
      tdb->flatDataBuffer != 0 ? tdb->flatDataBuffer : tdb->staticFlatDataBuffer;
  if (buf == 0) {
    LogWarn("NcArmAscendancyStart: TweakDB flatDataBuffer unavailable");
    return 0;
  }

  for (size_t i = 0; i < kLifePathSpawnTagFlats.size(); ++i) {
    const RED4ext::TweakDBID flat_id(kLifePathSpawnTagFlats[i]);
    const auto it = tdb->flats.Find(flat_id);
    if (it == tdb->flats.end()) {
      continue;
    }
    auto* fv = reinterpret_cast<RED4ext::TweakDB::FlatValue*>(buf + it->ToTDBOffset());
    if (fv == nullptr) {
      continue;
    }
    RED4ext::TweakDBID value_ref;
    if (!fv->GetValueOffset_CName(&value_ref) || !value_ref.HasTDBOffset()) {
      continue;
    }
    auto* cname_ptr = reinterpret_cast<RED4ext::CName*>(buf + value_ref.ToTDBOffset());
    if (!g_rt.saved_lifepath_spawn_tag_valid[i]) {
      g_rt.saved_lifepath_spawn_tags[i] = *cname_ptr;
      g_rt.saved_lifepath_spawn_tag_valid[i] = true;
    }
    *cname_ptr = target_tag;
    ++swapped;
  }

  if (swapped > 0) {
    g_rt.lifepath_spawn_tags_overridden = true;
  }
  return swapped;
}

int RestoreLifePathSpawnTagsLocked() {
  if (!g_rt.lifepath_spawn_tags_overridden) {
    return 0;
  }
  RED4ext::TweakDB* tdb = RED4ext::TweakDB::Get();
  if (tdb == nullptr) {
    return 0;
  }

  int restored = 0;
  std::lock_guard<RED4ext::SharedSpinLock> tdb_guard(tdb->mutex00);
  const uintptr_t buf =
      tdb->flatDataBuffer != 0 ? tdb->flatDataBuffer : tdb->staticFlatDataBuffer;
  if (buf == 0) {
    return 0;
  }

  for (size_t i = 0; i < kLifePathSpawnTagFlats.size(); ++i) {
    if (!g_rt.saved_lifepath_spawn_tag_valid[i]) {
      continue;
    }
    const RED4ext::TweakDBID flat_id(kLifePathSpawnTagFlats[i]);
    const auto it = tdb->flats.Find(flat_id);
    if (it == tdb->flats.end()) {
      continue;
    }
    auto* fv = reinterpret_cast<RED4ext::TweakDB::FlatValue*>(buf + it->ToTDBOffset());
    if (fv == nullptr) {
      continue;
    }
    RED4ext::TweakDBID value_ref;
    if (!fv->GetValueOffset_CName(&value_ref) || !value_ref.HasTDBOffset()) {
      continue;
    }
    auto* cname_ptr = reinterpret_cast<RED4ext::CName*>(buf + value_ref.ToTDBOffset());
    *cname_ptr = g_rt.saved_lifepath_spawn_tags[i];
    g_rt.saved_lifepath_spawn_tag_valid[i] = false;
    g_rt.saved_lifepath_spawn_tags[i] = RED4ext::CName{};
    ++restored;
  }

  g_rt.lifepath_spawn_tags_overridden = false;
  return restored;
}

// Redirect both base\quest\cyberpunk2077.gamedef (non-EP1) and
// ep1\quest\ep1.gamedef (EP1) -> mod\neon_ascendancy\ascendancy.gamedef in
// ResourceBank::resolvedPathMap, and temporarily redirect the three
// LifePaths.*.newGameSpawnTag flats to kAscendancySpawnTag so StartNewGame
// spawns directly into V's H10 apartment with full world streaming.
bool NcArmAscendancyStart() {
  RED4ext::ResourceLoader* loader = RED4ext::ResourceLoader::Get();
  if (loader == nullptr || loader->bank == nullptr) {
    LogWarn("NcArmAscendancyStart: ResourceLoader/ResourceBank unavailable");
    return false;
  }

  const RED4ext::ResourcePath base_src(kVanillaBaseGamedefPath);
  const RED4ext::ResourcePath ep1_src(kVanillaEp1GamedefPath);
  const RED4ext::ResourcePath dst(kAscendancyGamedefPath);

  bool depot_has_gamedef = false;
  bool depot_has_quest = false;
  bool depot_has_phase = false;
  if (RED4ext::ResourceDepot* depot = RED4ext::ResourceDepot::Get(); depot != nullptr) {
    depot_has_gamedef = depot->ResourceExists(dst);
    depot_has_quest = depot->ResourceExists(RED4ext::ResourcePath(kAscendancyQuestPath));
    depot_has_phase = depot->ResourceExists(RED4ext::ResourcePath(kAscendancyQuestPhasePath));
  }

  bool base_token_cached = false;
  bool ep1_token_cached = false;
  {
    std::shared_lock<RED4ext::SharedSpinLock> token_guard(loader->tokenLock);
    base_token_cached = loader->tokens.Contains(base_src);
    ep1_token_cached = loader->tokens.Contains(ep1_src);
  }

  uint32_t size_before = 0;
  uint32_t size_after = 0;
  bool base_existed = false;
  bool ep1_existed = false;
  {
    std::lock_guard<RED4ext::SharedSpinLock> map_guard(loader->bank->resolvedPathMapLock);
    auto& map = loader->bank->resolvedPathMap;
    size_before = map.size;
    base_existed = map.Get(base_src) != nullptr;
    ep1_existed = map.Get(ep1_src) != nullptr;
    map.InsertOrAssign(base_src, dst);
    map.InsertOrAssign(ep1_src, dst);
    size_after = map.size;
  }

  // Register CName before taking g_rt.mu / tdb->mutex00.
  const RED4ext::CName target_tag = RED4ext::CNamePool::Add(kAscendancySpawnTag);
  int swapped_tags = 0;
  {
    std::lock_guard<std::mutex> lock(g_rt.mu);
    swapped_tags = OverrideLifePathSpawnTagsLocked(target_tag);
  }

  char msg[448] = {};
  std::snprintf(
      msg, sizeof(msg),
      "NcArmAscendancyStart: {base,ep1}.gamedef -> %s; depotExists(gd=%d,q=%d,qp=%d); "
      "existed(base=%d,ep1=%d); tokens(base=%d,ep1=%d); map %u -> %u; "
      "lifepathSpawnTags=%d (%s)",
      kAscendancyGamedefPath,
      depot_has_gamedef ? 1 : 0, depot_has_quest ? 1 : 0, depot_has_phase ? 1 : 0,
      base_existed ? 1 : 0, ep1_existed ? 1 : 0,
      base_token_cached ? 1 : 0, ep1_token_cached ? 1 : 0,
      size_before, size_after, swapped_tags, kAscendancySpawnTag);
  LogInfo(msg);
  if (!depot_has_gamedef || !depot_has_quest || !depot_has_phase) {
    LogWarn("NcArmAscendancyStart: one or more mod\\neon_ascendancy\\* resources missing in ResourceDepot");
  }
  if (swapped_tags != static_cast<int>(kLifePathSpawnTagFlats.size())) {
    LogWarn("NcArmAscendancyStart: did not swap all 3 LifePaths.*.newGameSpawnTag flats");
  }
  return true;
}

// Remove Ascendancy gamedef mappings and restore LifePaths.*.newGameSpawnTag
// flats idempotently. Only removes resolvedPathMap entries that currently point
// to mod\neon_ascendancy\ascendancy.gamedef so vanilla cache entries are never
// disturbed when not armed.
bool NcDisarmAscendancyStart() {
  int restored_tags = 0;
  {
    std::lock_guard<std::mutex> lock(g_rt.mu);
    restored_tags = RestoreLifePathSpawnTagsLocked();
  }

  RED4ext::ResourceLoader* loader = RED4ext::ResourceLoader::Get();
  if (loader == nullptr || loader->bank == nullptr) {
    LogWarn("NcDisarmAscendancyStart: ResourceLoader/ResourceBank unavailable");
    return false;
  }

  const RED4ext::ResourcePath base_src(kVanillaBaseGamedefPath);
  const RED4ext::ResourcePath ep1_src(kVanillaEp1GamedefPath);
  const RED4ext::ResourcePath dst(kAscendancyGamedefPath);
  uint32_t size_before = 0;
  uint32_t size_after = 0;
  int removed = 0;
  {
    std::lock_guard<RED4ext::SharedSpinLock> map_guard(loader->bank->resolvedPathMapLock);
    auto& map = loader->bank->resolvedPathMap;
    size_before = map.size;
    if (const RED4ext::ResourcePath* cur = map.Get(base_src); cur != nullptr && *cur == dst) {
      if (map.Remove(base_src)) {
        ++removed;
      }
    }
    if (const RED4ext::ResourcePath* cur = map.Get(ep1_src); cur != nullptr && *cur == dst) {
      if (map.Remove(ep1_src)) {
        ++removed;
      }
    }
    size_after = map.size;
  }

  char msg[192] = {};
  std::snprintf(
      msg, sizeof(msg),
      "NcDisarmAscendancyStart: removed=%d; restoredTags=%d; resolvedPathMap size %u -> %u",
      removed, restored_tags, size_before, size_after);
  LogInfo(msg);
  return true;
}

bool NcIsSuppressedVanillaMappinVariant(int32_t mappin_variant_enum) {
  return neon::sim::IsSuppressedVanillaMappinVariant(mappin_variant_enum);
}

void NcClearControlCenterPins() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.control_center_pins.clear();
}

void NcBindControlCenterPin(uint64_t mappin_id, int32_t sub_territory_id) {
  if (mappin_id == 0U || sub_territory_id <= 0) {
    return;
  }
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.control_center_pins[mappin_id] = sub_territory_id;
}

int32_t NcLookupControlCenterPin(uint64_t mappin_id) {
  if (mappin_id == 0U) {
    return 0;
  }
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto it = g_rt.control_center_pins.find(mappin_id);
  return it != g_rt.control_center_pins.end() ? it->second : 0;
}

int32_t NcGetBoundControlCenterPinCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<int32_t>(g_rt.control_center_pins.size());
}

void NcClearFactionHqPins() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.faction_hq_pins.clear();
}

void NcBindFactionHqPin(uint64_t mappin_id, int32_t faction_id) {
  if (mappin_id == 0U || faction_id <= 0) {
    return;
  }
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.faction_hq_pins[mappin_id] = faction_id;
}

int32_t NcLookupFactionHqPin(uint64_t mappin_id) {
  if (mappin_id == 0U) {
    return 0;
  }
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto it = g_rt.faction_hq_pins.find(mappin_id);
  return it != g_rt.faction_hq_pins.end() ? it->second : 0;
}

int32_t NcGetSafeSanctuaryCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<int32_t>(g_rt.safe_sanctuaries.size());
}

Red::CString NcPollHudNotice() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active) {
    return "";
  }
  auto notice = g_rt.world_sim_state.hud_notices.Poll(std::chrono::steady_clock::now());
  if (!notice) {
    return "";
  }
  if (notice->node_id > 0) {
    const auto* node = g_rt.world.FindGarrisonNode(notice->node_id);
    notice->text += " — " + (node != nullptr ? node->display_name
                                            : "Node " + std::to_string(notice->node_id));
  }
  // The first character selects the vanilla HUD channel in redscript.
  return ((notice->warning ? "W" : "I") + notice->text).c_str();
}

uint32_t NcEvaluateSanitizer(uint32_t fact_bits, bool enabled) {
  const auto facts = neon::sim::UnpackEraFactsMask(fact_bits);
  const auto policy = neon::sim::ComputeSanitizerPolicy(facts, enabled);
  return neon::sim::PackSanitizerPolicyMask(policy);
}

Red::CString NcGetEraName(int32_t era_code) {
  const auto era = static_cast<neon::sim::WorldEra>(era_code);
  return Red::CString(neon::sim::WorldEraName(era));
}

void NcClearSafeSanctuaries() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.safe_sanctuaries.clear();
}

bool NcRegisterSafeSanctuaryPin(int32_t mappin_variant_enum, float x, float y, float z) {
  const auto kind = neon::sim::ClassifySafeSanctuaryVariant(mappin_variant_enum);
  if (kind == neon::sim::SafeSanctuaryKind::None) {
    return false;
  }
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.safe_sanctuaries.push_back(neon::sim::SafeSanctuaryZone{
      kind,
      static_cast<double>(x),
      static_cast<double>(y),
      static_cast<double>(z),
  });
  return true;
}

bool NcIsAllowedSafeZone(float x, float y, float z) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return neon::sim::IsAllowedSafeZone(
      static_cast<double>(x),
      static_cast<double>(y),
      static_cast<double>(z),
      g_rt.safe_sanctuaries);
}

int32_t NcSessionBegin(
    int32_t schema_version,
    uint32_t id_hi,
    uint32_t id_lo,
    int32_t anchor_revision,
    int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return -1;
  }

  uint32_t req_hi = id_hi;
  uint32_t req_lo = id_lo;
  if (req_hi == 0 && req_lo == 0) {
    LARGE_INTEGER qpc{};
    QueryPerformanceCounter(&qpc);
    req_hi = static_cast<uint32_t>((static_cast<uint64_t>(qpc.QuadPart) >> 32U) ^ GetCurrentProcessId());
    req_lo = static_cast<uint32_t>(qpc.QuadPart ^ GetTickCount());
    if (req_hi == 0 && req_lo == 0) {
      req_lo = 1;
    }
  }

  const std::string db_path = FormatPlaythroughDbPath(g_rt.plugin_dir_utf8, req_hi, req_lo);
  const auto res = g_rt.playthrough.SessionBegin(
      db_path, g_rt.world, schema_version, req_hi, req_lo, anchor_revision, game_seconds, g_rt.state);
  if (res.status == neon::store::SessionStatus::Error) {
    LogError(("NcSessionBegin failed: " + res.warning_or_error).c_str());
    g_rt.session_active = false;
    return -1;
  }
  if (res.status == neon::store::SessionStatus::ReadOnlyFutureSchema) {
    LogError(("NcSessionBegin future schema: " + res.warning_or_error).c_str());
    g_rt.session_active = false;
    return -2;
  }
  if (!res.warning_or_error.empty()) {
    LogWarn(("NcSessionBegin warning: " + res.warning_or_error).c_str());
  }

  g_rt.playthrough_id_hi = res.playthrough_id_hi;
  g_rt.playthrough_id_lo = res.playthrough_id_lo;
  g_rt.counted_kill_entities.clear();
  g_rt.world_sim_state.hud_notices = {};
  g_rt.faction_tech_overrides.clear();
  g_rt.garrison_overrides.clear();
  g_rt.active_garrison_plans.clear();
  g_rt.bound_garrison_entities.clear();
  g_rt.active_bounty_plans.clear();
  g_rt.bound_bounty_entities.clear();
  g_rt.active_assault = neon::sim::AssaultState{};
  g_rt.assault_defender_frame.clear();
  g_rt.assault_entity_to_slot.clear();
  g_rt.assault_defenders_streamed = false;
  g_rt.transit_ledger.Clear();
  g_rt.transit_vip_names.clear();
  g_rt.pending_player_raid = PendingPlayerRaid{};
  g_rt.raid_dispatched_battles.clear();
  g_rt.comms.ResetSession();
  g_rt.world_sim_ready = false;
  if (g_rt.world_sim != nullptr) {
    std::string werr;
    if (g_rt.playthrough.RestoreOrInitWorldSim(
            g_rt.world, *g_rt.world_sim, anchor_revision, res.durable_revision, game_seconds,
            g_rt.world_sim_state, werr)) {
      g_rt.world_sim_ready = true;
    } else {
      LogWarn(("WorldSim restore/init warning: " + werr).c_str());
    }
  }
  g_rt.session_active = true;

  char msg[160] = {};
  std::snprintf(
      msg, sizeof(msg),
      "NcSessionBegin succeeded: pt=%08x%08x status=%u anchor_rev=%d -> rev=%d",
      res.playthrough_id_hi, res.playthrough_id_lo,
      static_cast<unsigned>(res.status), anchor_revision, res.durable_revision);
  LogInfo(msg);
  return res.durable_revision;
}

uint32_t NcSessionGetPlaythroughIdHi() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.playthrough_id_hi;
}

uint32_t NcSessionGetPlaythroughIdLo() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.playthrough_id_lo;
}

int32_t NcSessionCurrentRevision() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.session_active ? g_rt.playthrough.DurableRevision() : 0;
}

bool NcSessionEnd() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.session_active = false;
  g_rt.sanitizer_active = false;
  g_rt.counted_kill_entities.clear();
  g_rt.world_sim_state.hud_notices = {};
  g_rt.safe_sanctuaries.clear();
  g_rt.control_center_pins.clear();
  return g_rt.playthrough.Close(true);
}

// --- World & Map O(1) RAM Queries -------------------------------------------

int32_t NcGetControlCenterCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return 0;
  }
  return static_cast<int32_t>(g_rt.world.ControlCenters().size());
}

int32_t NcGetControlCenterSubTerritoryId(int32_t index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || index < 0 ||
      static_cast<size_t>(index) >= g_rt.world.ControlCenters().size()) {
    return 0;
  }
  return g_rt.world.ControlCenters()[static_cast<size_t>(index)].sub_territory_id;
}

int32_t NcGetControlCenterId(int32_t index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || index < 0 ||
      static_cast<size_t>(index) >= g_rt.world.ControlCenters().size()) {
    return 0;
  }
  return g_rt.world.ControlCenters()[static_cast<size_t>(index)].control_center_id;
}

float NcGetControlCenterX(int32_t index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || index < 0 ||
      static_cast<size_t>(index) >= g_rt.world.ControlCenters().size()) {
    return 0.0F;
  }
  return static_cast<float>(g_rt.world.ControlCenters()[static_cast<size_t>(index)].x);
}

float NcGetControlCenterY(int32_t index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || index < 0 ||
      static_cast<size_t>(index) >= g_rt.world.ControlCenters().size()) {
    return 0.0F;
  }
  return static_cast<float>(g_rt.world.ControlCenters()[static_cast<size_t>(index)].y);
}

float NcGetControlCenterZ(int32_t index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || index < 0 ||
      static_cast<size_t>(index) >= g_rt.world.ControlCenters().size()) {
    return 0.0F;
  }
  return static_cast<float>(g_rt.world.ControlCenters()[static_cast<size_t>(index)].z);
}

const neon::store::WorldFactionHq* FactionHqAtLocked(int32_t index) {
  if (!EnsureWorldLoadedLocked() || index < 0 ||
      static_cast<size_t>(index) >= g_rt.world.FactionHeadquarters().size()) {
    return nullptr;
  }
  return &g_rt.world.FactionHeadquarters()[static_cast<size_t>(index)];
}

const neon::store::WorldFactionHq* FindFactionHqLocked(int32_t faction_id) {
  if (!EnsureWorldLoadedLocked()) {
    return nullptr;
  }
  for (const auto& hq : g_rt.world.FactionHeadquarters()) {
    if (hq.faction_id == faction_id) {
      return &hq;
    }
  }
  return nullptr;
}

int32_t NcGetFactionHqCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return 0;
  }
  return static_cast<int32_t>(g_rt.world.FactionHeadquarters().size());
}

int32_t NcGetFactionHqFactionId(int32_t index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* hq = FactionHqAtLocked(index);
  return hq != nullptr ? hq->faction_id : 0;
}

float NcGetFactionHqX(int32_t index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* hq = FactionHqAtLocked(index);
  return hq != nullptr ? static_cast<float>(hq->x) : 0.0F;
}

float NcGetFactionHqY(int32_t index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* hq = FactionHqAtLocked(index);
  return hq != nullptr ? static_cast<float>(hq->y) : 0.0F;
}

float NcGetFactionHqZ(int32_t index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* hq = FactionHqAtLocked(index);
  return hq != nullptr ? static_cast<float>(hq->z) : 0.0F;
}

Red::CString NcGetFactionHqTooltipTitle(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* hq = FindFactionHqLocked(faction_id);
  return Red::CString(hq != nullptr ? hq->display_name.c_str() : "Headquarters");
}

Red::CString NcGetFactionHqTooltipDesc(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return Red::CString("");
  }
  const std::string desc = ResolveFactionNameLocked(faction_id) + " Headquarters";
  return Red::CString(desc.c_str());
}

int32_t NcGetSubTerritoryOwner(int32_t sub_territory_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return 0;
  }
  return ResolveOwnerFactionIdLocked(sub_territory_id);
}

uint32_t NcGetFactionColorRgba(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return 0xAAAAAAFFU;
  }
  return ResolveFactionColorLocked(faction_id);
}

Red::CString NcGetControlCenterTooltipTitle(int32_t sub_territory_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return Red::CString("Control Center");
  }
  const auto* st = g_rt.world.FindSubTerritory(sub_territory_id);
  return Red::CString(st != nullptr ? st->display_name.c_str() : "Control Center");
}

std::string FormatSubdistrictDisplay(const std::string& district_name, const std::string& gamedata_sub) {
  if (gamedata_sub.empty()) return district_name;
  if (gamedata_sub == "LittleChina") return district_name + " - Little China";
  if (gamedata_sub == "Kabuki") return district_name + " - Kabuki";
  if (gamedata_sub == "Northside") return district_name + " - Northside";
  if (gamedata_sub == "ArasakaWaterfront") return district_name + " - Arasaka Waterfront";
  if (gamedata_sub == "JapanTown") return district_name + " - Japantown";
  if (gamedata_sub == "CharterHill") return district_name + " - Charter Hill";
  if (gamedata_sub == "NorthOaks") return district_name + " - North Oak";
  if (gamedata_sub == "VistaDelRey") return district_name + " - Vista Del Rey";
  if (gamedata_sub == "Glen") return district_name + " - The Glen";
  if (gamedata_sub == "Wellsprings") return district_name + " - Wellsprings";
  if (gamedata_sub == "Arroyo") return district_name + " - Arroyo";
  if (gamedata_sub == "RanchoCoronado") return district_name + " - Rancho Coronado";
  if (gamedata_sub == "Coastview") return district_name + " - Coastview";
  if (gamedata_sub == "WestWindEstate") return district_name + " - West Wind Estate";
  if (gamedata_sub == "Downtown") return district_name + " - Downtown";
  if (gamedata_sub == "CorpoPlaza") return district_name + " - Corpo Plaza";
  return district_name;
}

Red::CString NcGetControlCenterTooltipDesc(int32_t sub_territory_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return Red::CString("");
  }
  const auto* st = g_rt.world.FindSubTerritory(sub_territory_id);
  if (st == nullptr) {
    return Red::CString("");
  }
  const auto* dist = g_rt.world.FindDistrict(st->district_id);
  const std::string base_dist = dist != nullptr ? dist->display_name : "Night City";
  const std::string dist_name = FormatSubdistrictDisplay(base_dist, st->gamedata_subdistrict);
  const int32_t owner_id = ResolveOwnerFactionIdLocked(sub_territory_id);
  const std::string owner_name = ResolveFactionNameLocked(owner_id);
  const auto* org = g_rt.session_active
                        ? neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state)
                        : nullptr;
  const bool is_player = (org != nullptr && owner_id == org->faction_id);
  const auto* active = g_rt.session_active
                           ? neon::sim::SimEngine::FindActiveCombatMissionConst(g_rt.state)
                           : nullptr;
  const bool is_raid = (active != nullptr && active->sub_territory_id == sub_territory_id);
  const std::string desc = neon::sim::SimEngine::FormatTerritoryTooltipDesc(
      dist_name,
      owner_name,
      st->base_income_per_cycle,
      is_player,
      is_raid,
      is_raid ? active->kills_done : 0,
      is_raid ? active->kills_required : 0);
  return Red::CString(desc.c_str());
}

int32_t NcLookupSubTerritoryAt(float x, float y) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return 0;
  }
  return g_rt.world.LookupSubTerritoryAt(static_cast<double>(x), static_cast<double>(y));
}

int32_t NcFindBestSubTerritoryAt(float x, float y) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return 0;
  }
  const int32_t exact = g_rt.world.LookupSubTerritoryAt(static_cast<double>(x), static_cast<double>(y));
  if (exact > 0) {
    return exact;
  }
  return g_rt.world.FindNearestSubTerritory(static_cast<double>(x), static_cast<double>(y));
}

// --- Org, Economy & Combat Mission Commands / Queries -----------------------

bool NcHasPlayerOrg() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.session_active && neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state) != nullptr;
}

Red::CString NcGetPlayerOrgName() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active) {
    return Red::CString("");
  }
  const auto* org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
  return Red::CString(org != nullptr ? org->display_name.c_str() : "");
}

int32_t NcGetPlayerOwnedCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active) {
    return 0;
  }
  const auto* org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
  if (org == nullptr) {
    return 0;
  }
  return neon::sim::SimEngine::CountOwnedTerritories(g_rt.state, org->faction_id);
}

int64_t NcGetPlayerCycleIncome() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || g_rt.engine == nullptr) {
    return 0;
  }
  const auto* org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
  if (org == nullptr) {
    return 0;
  }
  return g_rt.engine->ComputeCycleIncome(g_rt.state, org->faction_id);
}

int64_t NcGetPlayerTreasury() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active) {
    return 0;
  }
  const auto* org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
  return org != nullptr ? org->treasury_eddies : 0;
}

int32_t NcOfferCombatMission(
    int32_t sub_territory_id, int32_t control_center_id, int32_t reward_eddies, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || g_rt.engine == nullptr) {
    return -1;
  }
  auto res = g_rt.engine->OfferCombatMission(
      g_rt.state, sub_territory_id, control_center_id, reward_eddies, game_seconds);
  if (!res.ok) {
    LogWarn(("NcOfferCombatMission rejected: " + res.error).c_str());
    return -1;
  }
  std::string err;
  if (g_rt.playthrough.CommitState(g_rt.state, res.emitted, false, err) <= 0) {
    LogError(("NcOfferCombatMission commit failed: " + err).c_str());
    return -1;
  }
  g_rt.counted_kill_entities.clear();
  return g_rt.state.missions.empty() ? -1 : g_rt.state.missions.back().mission_id;
}

int32_t NcOfferNearestRivalMission(float x, float y, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || g_rt.engine == nullptr) {
    return -1;
  }
  const auto* org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
  if (org == nullptr) {
    return -1;
  }
  if (const auto* existing = neon::sim::SimEngine::FindActiveCombatMissionConst(g_rt.state);
      existing != nullptr) {
    return existing->mission_id;
  }

  const int32_t rival_st = g_rt.world.FindNearestRivalSubTerritory(
      static_cast<double>(x), static_cast<double>(y), org->faction_id, g_rt.state.territories);
  if (rival_st <= 0) {
    PushHudNoticeLocked("No rival territories remaining in Night City.");
    return -1;
  }
  const auto* st = g_rt.world.FindSubTerritory(rival_st);
  const auto* cc = g_rt.world.FindControlCenterBySubTerritory(rival_st);
  if (st == nullptr || cc == nullptr) {
    return -1;
  }

  const int32_t reward = 1500 + std::max(0, st->defense_rating) * 250;
  auto res = g_rt.engine->OfferCombatMission(
      g_rt.state, rival_st, cc->control_center_id, reward, game_seconds,
      neon::sim::kDefaultCombatKillsRequired);
  if (!res.ok) {
    LogWarn(("NcOfferNearestRivalMission rejected: " + res.error).c_str());
    return -1;
  }
  std::string err;
  if (g_rt.playthrough.CommitState(g_rt.state, res.emitted, false, err) <= 0) {
    LogError(("NcOfferNearestRivalMission commit failed: " + err).c_str());
    return -1;
  }
  g_rt.counted_kill_entities.clear();

  const auto* m = neon::sim::SimEngine::FindActiveCombatMissionConst(g_rt.state);
  const std::string rival_name = m != nullptr ? ResolveFactionNameLocked(m->target_faction_id) : "Rival";
  PushHudNoticeLocked(
      "RIVAL RAID: Clear " + st->display_name + " (" + rival_name + ") — " +
      std::to_string(neon::sim::kDefaultCombatKillsRequired) + " hostiles | +" +
      std::to_string(reward) + " eb");
  return m != nullptr ? m->mission_id : -1;
}

int64_t NcCompleteMission(int32_t mission_id, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || g_rt.engine == nullptr) {
    return -1;
  }
  auto res = g_rt.engine->CompleteMission(g_rt.state, mission_id, game_seconds);
  if (!res.ok) {
    LogWarn(("NcCompleteMission rejected: " + res.error).c_str());
    return -1;
  }
  std::string err;
  if (g_rt.playthrough.CommitState(g_rt.state, res.emitted, false, err) <= 0) {
    LogError(("NcCompleteMission commit failed: " + err).c_str());
    return -1;
  }
  g_rt.counted_kill_entities.clear();
  return res.payout_eddies;
}

int64_t NcOnNpcIncapacitated(
    uint64_t entity_hash,
    int32_t affiliation_enum,
    bool is_crowd,
    bool is_civilian,
    bool is_vendor,
    bool is_hostile,
    float x,
    float y,
    float z,
    int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || g_rt.engine == nullptr || entity_hash == 0U) {
    return 0;
  }
  if (!neon::sim::SimEngine::IsValidRaidCombatant(
          is_crowd, is_civilian, is_vendor, is_hostile, affiliation_enum)) {
    return 0;
  }
  const auto* active = neon::sim::SimEngine::FindActiveCombatMissionConst(g_rt.state);
  if (active == nullptr) {
    return 0;
  }
  if (g_rt.counted_kill_entities.contains(entity_hash)) {
    return 0;
  }
  const auto* cc = g_rt.world.FindControlCenterBySubTerritory(active->sub_territory_id);
  if (cc == nullptr) {
    return 0;
  }

  const double dx = static_cast<double>(x) - cc->x;
  const double dy = static_cast<double>(y) - cc->y;
  const double dz = std::abs(static_cast<double>(z) - cc->z);
  if ((dx * dx + dy * dy) > (kCombatMissionRadiusXY * kCombatMissionRadiusXY) ||
      dz > kCombatMissionRadiusZ) {
    return 0;
  }

  const int32_t mission_id = active->mission_id;
  const int32_t target_st = active->sub_territory_id;
  g_rt.counted_kill_entities.insert(entity_hash);

  auto res = g_rt.engine->RecordMissionKill(g_rt.state, mission_id, game_seconds);
  if (!res.ok) {
    return 0;
  }

  std::string err;
  if (g_rt.playthrough.CommitState(g_rt.state, res.emitted, false, err) <= 0) {
    LogError(("NcOnNpcIncapacitated commit failed: " + err).c_str());
    return -1;
  }

  const auto* st = g_rt.world.FindSubTerritory(target_st);
  const std::string st_name = st != nullptr ? st->display_name : "Control Center";

  if (res.payout_eddies > 0) {
    g_rt.counted_kill_entities.clear();
    const auto* org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
    const int64_t daily = org != nullptr
                              ? g_rt.engine->ComputeCycleIncome(g_rt.state, org->faction_id)
                              : 0;
    PushHudNoticeLocked(
        "TERRITORY CAPTURED: " + st_name + " | +" + std::to_string(res.payout_eddies) +
        " eb | Income: " + std::to_string(daily) + " eb/day");
    return res.payout_eddies;
  }

  const auto* updated = neon::sim::SimEngine::FindActiveCombatMissionConst(g_rt.state);
  if (updated != nullptr) {
    PushHudNoticeLocked(
        "Raid Progress (" + st_name + "): " + std::to_string(updated->kills_done) + "/" +
        std::to_string(updated->kills_required) + " hostiles", neon::sim::HudPriority::Ambient);
  }
  return 0;
}

void ScheduleAmbientTrafficLocked(const neon::sim::WorldSimStepResult& res, int32_t game_seconds);

int64_t NcAdvanceTime(int32_t current_game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || g_rt.engine == nullptr) {
    return 0;
  }
  auto res = g_rt.engine->AdvanceTime(g_rt.state, current_game_seconds);
  const bool legacy_changed = res.ok && !res.emitted.empty();

  bool world_sim_changed = false;
  if (g_rt.world_sim_ready && g_rt.world_sim != nullptr) {
    const auto ws_res = g_rt.world_sim->AdvanceTime(g_rt.world_sim_state, current_game_seconds);
    world_sim_changed =
        (ws_res.hours_settled > 0 || ws_res.city_hall_opens_settled > 0 ||
         ws_res.days_settled > 0 || ws_res.weeks_settled > 0);
    ScheduleAmbientTrafficLocked(ws_res, current_game_seconds);
  }

  if (!legacy_changed && !world_sim_changed) {
    return 0;
  }

  std::string err;
  int32_t new_rev = 0;
  if (legacy_changed) {
    new_rev = g_rt.playthrough.CommitState(g_rt.state, res.emitted, false, err);
    if (new_rev <= 0) {
      LogError(("NcAdvanceTime commit failed: " + err).c_str());
      return -1;
    }
    if (g_rt.world_sim_ready) {
      if (!g_rt.playthrough.CommitWorldSimState(g_rt.world_sim_state, new_rev, false, err)) {
        LogError(("NcAdvanceTime world_sim commit failed: " + err).c_str());
      }
    }
  } else if (world_sim_changed && g_rt.world_sim_ready) {
    new_rev = g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err);
    if (new_rev <= 0) {
      LogError(("NcAdvanceTime world_sim advance commit failed: " + err).c_str());
      return -1;
    }
  }

  if (legacy_changed && res.payout_eddies > 0) {
    const auto* org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
    const int32_t owned = org != nullptr
                              ? neon::sim::SimEngine::CountOwnedTerritories(g_rt.state, org->faction_id)
                              : 0;
    PushHudNoticeLocked(
        "TERRITORY INCOME: +" + std::to_string(res.payout_eddies) +
        " eb (" + std::to_string(owned) + " zones)");
  }
  return legacy_changed ? res.payout_eddies : 0;
}

int32_t NcGetActiveMissionId() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active) return 0;
  const auto* m = neon::sim::SimEngine::FindActiveCombatMissionConst(g_rt.state);
  return m != nullptr ? m->mission_id : 0;
}

int32_t NcGetActiveMissionSubTerritoryId() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active) return 0;
  const auto* m = neon::sim::SimEngine::FindActiveCombatMissionConst(g_rt.state);
  return m != nullptr ? m->sub_territory_id : 0;
}

float NcGetActiveMissionTargetX() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active) return 0.0F;
  const auto* m = neon::sim::SimEngine::FindActiveCombatMissionConst(g_rt.state);
  const auto* cc = m != nullptr ? g_rt.world.FindControlCenterBySubTerritory(m->sub_territory_id) : nullptr;
  return cc != nullptr ? static_cast<float>(cc->x) : 0.0F;
}

float NcGetActiveMissionTargetY() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active) return 0.0F;
  const auto* m = neon::sim::SimEngine::FindActiveCombatMissionConst(g_rt.state);
  const auto* cc = m != nullptr ? g_rt.world.FindControlCenterBySubTerritory(m->sub_territory_id) : nullptr;
  return cc != nullptr ? static_cast<float>(cc->y) : 0.0F;
}

float NcGetActiveMissionTargetZ() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active) return 0.0F;
  const auto* m = neon::sim::SimEngine::FindActiveCombatMissionConst(g_rt.state);
  const auto* cc = m != nullptr ? g_rt.world.FindControlCenterBySubTerritory(m->sub_territory_id) : nullptr;
  return cc != nullptr ? static_cast<float>(cc->z) : 0.0F;
}

Red::CString NcFormatStatusSummary() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || g_rt.engine == nullptr) {
    return Red::CString("Neon Ascendancy session not initialized.");
  }
  std::string target_name;
  if (const auto* m = neon::sim::SimEngine::FindActiveCombatMissionConst(g_rt.state);
      m != nullptr) {
    if (const auto* st = g_rt.world.FindSubTerritory(m->sub_territory_id); st != nullptr) {
      target_name = st->display_name;
    }
  }
  const std::string summary = g_rt.engine->FormatStatusSummary(g_rt.state, target_name);
  return Red::CString(summary.c_str());
}

// ---------------------------------------------------------------------------
// Dynamic Garrison Runtime RTTI bindings
// ---------------------------------------------------------------------------

bool IsGarrisonNodeEnabledLocked(const neon::sim::GarrisonNodeAnchors& n) {
  const auto it = g_rt.garrison_overrides.find(n.node_id);
  if (it != g_rt.garrison_overrides.end() && it->second.enabled_override >= 0) {
    return it->second.enabled_override != 0;
  }
  return n.is_pilot_enabled;
}

int32_t ResolveNodeFactionLocked(const neon::sim::GarrisonNodeAnchors& n) {
  const auto it = g_rt.garrison_overrides.find(n.node_id);
  if (it != g_rt.garrison_overrides.end() && it->second.faction_id > 0) {
    return it->second.faction_id;
  }
  return n.initial_faction_id;
}

neon::sim::FactionTechTiers ResolveFactionTechLocked(int32_t faction_id) {
  const auto it = g_rt.faction_tech_overrides.find(faction_id);
  if (it != g_rt.faction_tech_overrides.end()) {
    return it->second;
  }
  return g_rt.world.GetFactionStartingTech(faction_id);
}

bool NcFactionSetTechTiers(int32_t faction_id, int32_t weapons_tier, int32_t cyberware_tier) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || faction_id <= 0) {
    return false;
  }
  auto tiers = ResolveFactionTechLocked(faction_id);
  if (weapons_tier >= neon::sim::kMinFactionFieldedTier &&
      weapons_tier <= neon::sim::kMaxFactionFieldedTier) {
    tiers.weapons_tier = weapons_tier;
  }
  if (cyberware_tier >= neon::sim::kMinFactionFieldedTier &&
      cyberware_tier <= neon::sim::kMaxFactionFieldedTier) {
    tiers.cyberware_tier = cyberware_tier;
  }
  g_rt.faction_tech_overrides[faction_id] = tiers;
  // Invalidate any cached plans controlled by this faction so next build picks up new tiers.
  for (auto it = g_rt.active_garrison_plans.begin(); it != g_rt.active_garrison_plans.end();) {
    if (it->second.faction_id == faction_id) {
      it = g_rt.active_garrison_plans.erase(it);
    } else {
      ++it;
    }
  }
  return true;
}

int32_t NcFactionGetWeaponsTier(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || faction_id <= 0) return 1;
  return ResolveFactionTechLocked(faction_id).weapons_tier;
}

int32_t NcFactionGetCyberwareTier(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || faction_id <= 0) return 1;
  return ResolveFactionTechLocked(faction_id).cyberware_tier;
}

bool NcFactionSetVehiclesTier(int32_t faction_id, int32_t vehicles_tier) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || faction_id <= 0) return false;
  auto tiers = ResolveFactionTechLocked(faction_id);
  if (vehicles_tier >= neon::sim::kMinFactionFieldedTier &&
      vehicles_tier <= neon::sim::kMaxFactionFieldedTier) {
    tiers.vehicles_tier = vehicles_tier;
  }
  g_rt.faction_tech_overrides[faction_id] = tiers;
  return true;
}

int32_t NcFactionGetVehiclesTier(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || faction_id <= 0) return 1;
  return ResolveFactionTechLocked(faction_id).vehicles_tier;
}

bool NcFactionSetRoboticsTier(int32_t faction_id, int32_t robotics_tier) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || faction_id <= 0) return false;
  auto tiers = ResolveFactionTechLocked(faction_id);
  if (robotics_tier >= neon::sim::kMinFactionFieldedTier &&
      robotics_tier <= neon::sim::kMaxFactionFieldedTier) {
    tiers.robotics_tier = robotics_tier;
  }
  g_rt.faction_tech_overrides[faction_id] = tiers;
  for (auto it = g_rt.active_garrison_plans.begin(); it != g_rt.active_garrison_plans.end();) {
    if (it->second.faction_id == faction_id) {
      it = g_rt.active_garrison_plans.erase(it);
    } else {
      ++it;
    }
  }
  return true;
}

int32_t NcFactionGetRoboticsTier(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || faction_id <= 0) return 1;
  return ResolveFactionTechLocked(faction_id).robotics_tier;
}

void EnsurePeopleSeededLocked() {
  if (g_rt.people_seeded) return;
  if (!EnsureWorldLoadedLocked()) return;
  g_rt.people_ledger.SeedFromGarrisonNodes(g_rt.world.GarrisonNodes());
  g_rt.people_seeded = true;
}

const neon::sim::GarrisonSpawnSlot* FindPlanSlotLocked(int32_t node_id, int32_t slot_index) {
  const auto it = g_rt.active_garrison_plans.find(node_id);
  if (it == g_rt.active_garrison_plans.end()) {
    return nullptr;
  }
  if (slot_index < 0 || static_cast<size_t>(slot_index) >= it->second.slots.size()) {
    return nullptr;
  }
  return &it->second.slots[static_cast<size_t>(slot_index)];
}

int32_t NcGarrisonGetNodeCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return 0;
  }
  return static_cast<int32_t>(g_rt.world.GarrisonNodes().size());
}

int32_t NcGarrisonGetEnabledCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return 0;
  }
  int32_t count = 0;
  for (const auto& n : g_rt.world.GarrisonNodes()) {
    if (IsGarrisonNodeEnabledLocked(n)) {
      ++count;
    }
  }
  return count;
}

int32_t NcGarrisonFindNearestEnabledNode(float x, float y, float z, float max_radius_m) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || max_radius_m <= 0.0f) {
    return 0;
  }
  const double max_d2 = static_cast<double>(max_radius_m) * static_cast<double>(max_radius_m);
  double best_d2 = max_d2;
  int32_t best_id = 0;
  for (const auto& n : g_rt.world.GarrisonNodes()) {
    if (!IsGarrisonNodeEnabledLocked(n)) {
      continue;
    }
    const double dx = n.area_pos.x - static_cast<double>(x);
    const double dy = n.area_pos.y - static_cast<double>(y);
    const double dz = n.area_pos.z - static_cast<double>(z);
    const double d2 = dx * dx + dy * dy + dz * dz;
    if (d2 <= best_d2) {
      best_d2 = d2;
      best_id = n.node_id;
    }
  }
  return best_id;
}

// C10: Query ALL enabled nodes within max_radius_m, sorted nearest-first.
int32_t NcGarrisonQueryEnabledNodesInRange(float x, float y, float z, float max_radius_m) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.last_range_query_nodes.clear();
  if (!EnsureWorldLoadedLocked() || max_radius_m <= 0.0f) {
    return 0;
  }
  const double max_d2 = static_cast<double>(max_radius_m) * static_cast<double>(max_radius_m);
  struct NodeDist {
    int32_t node_id;
    double d2;
  };
  std::vector<NodeDist> hits;
  for (const auto& n : g_rt.world.GarrisonNodes()) {
    if (!IsGarrisonNodeEnabledLocked(n)) {
      continue;
    }
    const double dx = n.area_pos.x - static_cast<double>(x);
    const double dy = n.area_pos.y - static_cast<double>(y);
    const double dz = n.area_pos.z - static_cast<double>(z);
    const double d2 = dx * dx + dy * dy + dz * dz;
    if (d2 <= max_d2) {
      hits.push_back(NodeDist{n.node_id, d2});
    }
  }
  std::sort(hits.begin(), hits.end(), [](const NodeDist& a, const NodeDist& b) {
    if (a.d2 != b.d2) return a.d2 < b.d2;
    return a.node_id < b.node_id;
  });
  g_rt.last_range_query_nodes.reserve(hits.size());
  for (const auto& h : hits) {
    g_rt.last_range_query_nodes.push_back(h.node_id);
  }
  return static_cast<int32_t>(g_rt.last_range_query_nodes.size());
}

int32_t NcGarrisonGetRangeQueryNodeId(int32_t index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (index < 0 || static_cast<size_t>(index) >= g_rt.last_range_query_nodes.size()) {
    return 0;
  }
  return g_rt.last_range_query_nodes[static_cast<size_t>(index)];
}

float NcGarrisonGetNodeAreaRadius(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 40.0f;
  const auto* n = g_rt.world.FindGarrisonNode(node_id);
  return n != nullptr ? static_cast<float>(n->area_radius_m) : 40.0f;
}

Red::CString NcGarrisonGetNodeBossSpotRef(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return Red::CString("");
  const auto* n = g_rt.world.FindGarrisonNode(node_id);
  return n != nullptr ? Red::CString(n->boss_spot_ref.c_str()) : Red::CString("");
}

int32_t NcGarrisonFindNodeByCode(const Red::CString& code) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return 0;
  }
  const auto* n = g_rt.world.FindGarrisonNodeByCode(code.c_str());
  return n != nullptr ? n->node_id : 0;
}

Red::CString NcGarrisonGetNodeCode(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return Red::CString("");
  }
  const auto* n = g_rt.world.FindGarrisonNode(node_id);
  return n != nullptr ? Red::CString(n->code.c_str()) : Red::CString("");
}

Red::CString NcGarrisonGetNodeDisplayName(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return Red::CString("");
  }
  const auto* n = g_rt.world.FindGarrisonNode(node_id);
  return n != nullptr ? Red::CString(n->display_name.c_str()) : Red::CString("");
}

float NcGarrisonGetNodeAreaX(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0.0f;
  const auto* n = g_rt.world.FindGarrisonNode(node_id);
  return n != nullptr ? static_cast<float>(n->area_pos.x) : 0.0f;
}

float NcGarrisonGetNodeAreaY(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0.0f;
  const auto* n = g_rt.world.FindGarrisonNode(node_id);
  return n != nullptr ? static_cast<float>(n->area_pos.y) : 0.0f;
}

float NcGarrisonGetNodeAreaZ(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0.0f;
  const auto* n = g_rt.world.FindGarrisonNode(node_id);
  return n != nullptr ? static_cast<float>(n->area_pos.z) : 0.0f;
}

int32_t NcGarrisonGetNodeFactionId(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0;
  const auto* n = g_rt.world.FindGarrisonNode(node_id);
  return n != nullptr ? ResolveNodeFactionLocked(*n) : 0;
}

bool NcGarrisonSetNodeController(int32_t node_id, int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return false;
  EnsurePeopleSeededLocked();
  const auto* n = g_rt.world.FindGarrisonNode(node_id);
  if (n == nullptr || faction_id <= 0) {
    return false;
  }
  const int32_t old_faction_id = ResolveNodeFactionLocked(*n);
  if (old_faction_id != faction_id) {
    g_rt.people_ledger.OnNodeCaptured(node_id, old_faction_id, faction_id);
  }
  auto& ov = g_rt.garrison_overrides[node_id];
  ov.faction_id = faction_id;
  ov.strength_ratio = 1.0f;
  g_rt.active_garrison_plans.erase(node_id);
  return true;
}

bool NcGarrisonSetNodeEnabled(int32_t node_id, bool enabled) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return false;
  if (g_rt.world.FindGarrisonNode(node_id) == nullptr) {
    return false;
  }
  g_rt.garrison_overrides[node_id].enabled_override = enabled ? 1 : 0;
  if (!enabled) {
    g_rt.active_garrison_plans.erase(node_id);
  }
  return true;
}

// Marks the node's informant: the non-boss human slot nearest the informant post, preferring a
// specialist (netrunner / sniper). With no such slot, one extra guard is added at the post.
int32_t PickInformantSlot(
    std::vector<neon::sim::GarrisonSpawnSlot>& slots,
    const neon::sim::GarrisonNodeAnchors& node,
    int32_t faction_id,
    const neon::sim::FactionTechTiers& tech) {
  using Role = neon::sim::GarrisonRole;
  const auto& post = node.informant_post;
  int32_t best = -1;
  double best_score = 0.0;
  for (size_t i = 0; i < slots.size(); ++i) {
    const auto& s = slots[i];
    if (s.is_boss || s.role == Role::DroneRecon || s.role == Role::DroneCombat ||
        s.role == Role::DroneGunship || s.role == Role::Mech || s.role == Role::Android) {
      continue;
    }
    const double dx = s.spawn_pos.x - post.x;
    const double dy = s.spawn_pos.y - post.y;
    const double dz = s.spawn_pos.z - post.z;
    const bool specialist = s.role == Role::Netrunner || s.role == Role::Sniper;
    const double score = std::sqrt(dx * dx + dy * dy + dz * dz) - (specialist ? 10.0 : 0.0);
    if (best < 0 || score < best_score) {
      best = static_cast<int32_t>(i);
      best_score = score;
    }
  }
  if (best >= 0) {
    return best;
  }
  neon::sim::GarrisonSpawnSlot extra;
  for (const auto& s : slots) {
    if (!s.is_boss) continue;
    extra.record_id = s.record_id;
    break;
  }
  if (extra.record_id.empty()) {
    return -1;
  }
  extra.slot_index = static_cast<int32_t>(slots.size());
  extra.role = Role::GuardRanged;
  extra.rarity = neon::sim::UnitRarity::Normal;
  extra.weapons_tier = tech.weapons_tier;
  extra.cyberware_tier = tech.cyberware_tier;
  extra.power_level = neon::sim::ComputePowerLevel(
      tech.weapons_tier, tech.cyberware_tier, neon::sim::UnitRarity::Normal, node.size);
  extra.assignment = neon::sim::AssignmentKind::Post;
  extra.spawn_pos = post;
  extra.is_off_duty = true;
  extra.faction_id = faction_id;
  slots.push_back(std::move(extra));
  return static_cast<int32_t>(slots.size()) - 1;
}

int32_t NcGarrisonBuildPlan(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0;
  EnsurePeopleSeededLocked();
  const auto* n = g_rt.world.FindGarrisonNode(node_id);
  if (n == nullptr) return 0;

  const auto it_ov = g_rt.garrison_overrides.find(node_id);
  const int32_t faction_id = ResolveNodeFactionLocked(*n);
  const auto tech = ResolveFactionTechLocked(faction_id);
  const float strength = (it_ov != g_rt.garrison_overrides.end()) ? it_ov->second.strength_ratio : 1.0f;
  const uint64_t boss_gen = (it_ov != g_rt.garrison_overrides.end()) ? it_ov->second.boss_generation : 0ULL;

  // C2 + C8 (L12/L14): Resolve primary lore/named boss and any co-seated principals.
  const auto resolved_bosses = g_rt.people_ledger.ResolveNodeBosses(node_id, faction_id);
  const int32_t acting_hq = g_rt.people_ledger.ResolveActingHqNode(faction_id);
  const bool is_effective_hq = n->is_hq || (acting_hq == node_id);

  neon::sim::GarrisonSpec spec;
  spec.faction_id = faction_id;
  spec.weapons_tier = tech.weapons_tier;
  spec.cyberware_tier = tech.cyberware_tier;
  spec.robotics_tier = tech.robotics_tier;
  spec.size = n->size;
  spec.type = n->type;
  spec.is_hq = is_effective_hq;
  spec.node_seed = static_cast<uint64_t>(n->node_id) * 0x9E3779B97F4A7C15ULL;
  spec.strength_ratio = strength;
  const auto* player_org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
  spec.player_org_kind = player_org != nullptr ? player_org->kind : neon::sim::OrgKind::Gang;
  spec.faction_visual_style = ResolveFactionVisualStyleLocked(faction_id);

  std::string lore_boss_name_override;
  if (resolved_bosses.primary != nullptr) {
    spec.lore_boss_record_id = resolved_bosses.primary->record_id;
    lore_boss_name_override = resolved_bosses.primary->display_name;
  }

  const auto roster = neon::sim::BuildGarrisonRoster(spec);
  auto slots = neon::sim::PlanGarrisonPlacement(
      roster, *n, faction_id, boss_gen, lore_boss_name_override);

  // L14.2: Append any co-seated extra principals when a faction has fewer nodes than principals.
  for (size_t i = 0; i < resolved_bosses.extra_principals.size(); ++i) {
    const auto* extra = resolved_bosses.extra_principals[i];
    neon::sim::GarrisonSpawnSlot s;
    s.slot_index = static_cast<int32_t>(slots.size());
    s.record_id = !extra->record_id.empty()
                      ? extra->record_id
                      : neon::sim::FormatBossRecordId(
                            roster.faction_template_key,
                            neon::sim::BossArchetype::Vanguard,
                            neon::sim::UnitRarity::Boss);
    s.role = neon::sim::GarrisonRole::Elite;
    s.rarity = neon::sim::UnitRarity::Boss;
    s.weapons_tier = tech.weapons_tier;
    s.cyberware_tier = tech.cyberware_tier;
    s.power_level = neon::sim::ComputePowerLevel(
        tech.weapons_tier, tech.cyberware_tier, neon::sim::UnitRarity::Boss, n->size);
    s.assignment = neon::sim::AssignmentKind::BossSeat;
    const double angle = static_cast<double>(i + 1U) * 2.0943951;
    s.spawn_pos = {
        n->boss_seat.x + std::cos(angle) * 1.8,
        n->boss_seat.y + std::sin(angle) * 1.8,
        n->boss_seat.z,
    };
    s.faction_id = faction_id;
    s.is_boss = true;
    s.is_sub_lt = false;
    s.boss_display_name = extra->display_name;
    slots.push_back(std::move(s));
  }

  // P-01 City Policy hook: MaxTac Pacification Decree raises NCPD (faction 50) power levels.
  if (faction_id == 50 && g_rt.session_active && g_rt.world_sim_ready && g_rt.world_sim != nullptr) {
    const int32_t bonus =
        g_rt.world_sim->Politics().ComputeNcpdGarrisonPowerBonus(g_rt.world_sim_state.politics);
    for (auto& slot : slots) {
      slot.power_level = std::min(neon::sim::kMaxPowerLevel, slot.power_level + bonus);
    }
  }

  const int32_t informant_slot = PickInformantSlot(slots, *n, faction_id, tech);
  const int32_t count = static_cast<int32_t>(slots.size());

  ActiveGarrisonPlan plan;
  plan.node_id = node_id;
  plan.faction_id = faction_id;
  plan.weapons_tier = tech.weapons_tier;
  plan.cyberware_tier = tech.cyberware_tier;
  plan.slots = std::move(slots);
  plan.informant_slot = informant_slot;
  g_rt.active_garrison_plans[node_id] = std::move(plan);
  return count;
}

void NcGarrisonClearPlan(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.active_garrison_plans.erase(node_id);
  for (auto it = g_rt.bound_garrison_entities.begin(); it != g_rt.bound_garrison_entities.end();) {
    if (it->second.node_id == node_id) {
      it = g_rt.bound_garrison_entities.erase(it);
    } else {
      ++it;
    }
  }
}

Red::CString NcGarrisonGetSlotRecordId(int32_t node_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  return s != nullptr ? Red::CString(s->record_id.c_str()) : Red::CString("");
}

int32_t NcGarrisonGetSlotPowerLevel(int32_t node_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  return s != nullptr ? s->power_level : 0;
}

int32_t NcGarrisonGetSlotAssignment(int32_t node_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  return s != nullptr ? static_cast<int32_t>(s->assignment) : 1;
}

bool NcGarrisonGetSlotIsBoss(int32_t node_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  return s != nullptr && s->is_boss;
}

float NcGarrisonGetSlotX(int32_t node_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  return s != nullptr ? static_cast<float>(s->spawn_pos.x) : 0.0f;
}

float NcGarrisonGetSlotY(int32_t node_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  return s != nullptr ? static_cast<float>(s->spawn_pos.y) : 0.0f;
}

float NcGarrisonGetSlotZ(int32_t node_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  return s != nullptr ? static_cast<float>(s->spawn_pos.z) : 0.0f;
}

int32_t NcGarrisonGetSlotPatrolCount(int32_t node_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  return s != nullptr ? static_cast<int32_t>(s->patrol_points.size()) : 0;
}

float NcGarrisonGetSlotPatrolX(int32_t node_id, int32_t slot_index, int32_t point_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  if (s == nullptr || point_index < 0 || static_cast<size_t>(point_index) >= s->patrol_points.size()) {
    return 0.0f;
  }
  return static_cast<float>(s->patrol_points[static_cast<size_t>(point_index)].x);
}

float NcGarrisonGetSlotPatrolY(int32_t node_id, int32_t slot_index, int32_t point_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  if (s == nullptr || point_index < 0 || static_cast<size_t>(point_index) >= s->patrol_points.size()) {
    return 0.0f;
  }
  return static_cast<float>(s->patrol_points[static_cast<size_t>(point_index)].y);
}

float NcGarrisonGetSlotPatrolZ(int32_t node_id, int32_t slot_index, int32_t point_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  if (s == nullptr || point_index < 0 || static_cast<size_t>(point_index) >= s->patrol_points.size()) {
    return 0.0f;
  }
  return static_cast<float>(s->patrol_points[static_cast<size_t>(point_index)].z);
}

Red::CString NcGarrisonGetSlotPatrolRouteId(int32_t node_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  return s != nullptr ? Red::CString(s->patrol_route_id.c_str()) : Red::CString("");
}

bool NcGarrisonGetSlotPatrolPingPong(int32_t node_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  return s != nullptr && s->patrol_pingpong;
}

int32_t NcGarrisonGetSlotRole(int32_t node_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  return s != nullptr ? static_cast<int32_t>(s->role) : 0;
}

Red::CString NcGarrisonGetSlotSpotRef(int32_t node_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  return s != nullptr ? Red::CString(s->spot_ref.c_str()) : Red::CString("");
}

bool NcGarrisonGetSlotIsOffDuty(int32_t node_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  return s != nullptr && s->is_off_duty;
}

void NcGarrisonNotifyBossDied(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return;
  EnsurePeopleSeededLocked();
  const auto* n = g_rt.world.FindGarrisonNode(node_id);
  if (n == nullptr) return;
  const int32_t fid = ResolveNodeFactionLocked(*n);
  const auto resolved = g_rt.people_ledger.ResolveNodeBosses(node_id, fid);
  if (resolved.primary != nullptr) {
    g_rt.people_ledger.MarkDead(resolved.primary->person_id);
  }
  ++g_rt.garrison_overrides[node_id].boss_generation;
}

int32_t NcGarrisonGetPersonCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  EnsurePeopleSeededLocked();
  return static_cast<int32_t>(g_rt.people_ledger.All().size());
}

void NcGarrisonBindEntity(uint64_t entity_hash, int32_t node_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (entity_hash == 0ULL) return;
  const auto* s = FindPlanSlotLocked(node_id, slot_index);
  if (s == nullptr) return;
  const auto plan_it = g_rt.active_garrison_plans.find(node_id);
  const bool is_informant =
      plan_it != g_rt.active_garrison_plans.end() && plan_it->second.informant_slot == slot_index;
  g_rt.bound_garrison_entities[entity_hash] = BoundGarrisonEntity{
      node_id,
      slot_index,
      s->faction_id,
      s->is_boss,
      s->boss_display_name,
      is_informant,
  };
}

void NcGarrisonUnbindEntity(uint64_t entity_hash) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.bound_garrison_entities.erase(entity_hash);
}

Red::CString NcGarrisonGetEntityBossName(uint64_t entity_hash) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto it = g_rt.bound_garrison_entities.find(entity_hash);
  if (it != g_rt.bound_garrison_entities.end() && it->second.is_boss) {
    return Red::CString(it->second.boss_display_name.c_str());
  }
  const auto ait = g_rt.assault_entity_to_slot.find(entity_hash);
  if (ait != g_rt.assault_entity_to_slot.end()) {
    const int32_t slot = ait->second;
    if (slot >= 0 && static_cast<size_t>(slot) < g_rt.active_assault.attackers.size()) {
      const auto& u = g_rt.active_assault.attackers[static_cast<size_t>(slot)];
      if (u.is_captain && !u.captain_display_name.empty()) {
        return Red::CString(u.captain_display_name.c_str());
      }
    }
  }
  const auto vit = g_rt.transit_vip_names.find(entity_hash);
  if (vit != g_rt.transit_vip_names.end() && !vit->second.empty()) {
    return Red::CString(vit->second.c_str());
  }
  // P-06: Named NCPD Criminal Bounty target displays warrant name on Kiroshi scan.
  const auto bit = g_rt.bound_bounty_entities.find(entity_hash);
  if (bit != g_rt.bound_bounty_entities.end() && bit->second.is_target &&
      !bit->second.target_display_name.empty()) {
    return Red::CString(bit->second.target_display_name.c_str());
  }
  return Red::CString("");
}

int32_t NcGarrisonGetEntityAssignment(uint64_t entity_hash) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto it = g_rt.bound_garrison_entities.find(entity_hash);
  if (it == g_rt.bound_garrison_entities.end()) {
    return -1;
  }
  const auto* s = FindPlanSlotLocked(it->second.node_id, it->second.slot_index);
  return s != nullptr ? static_cast<int32_t>(s->assignment) : -1;
}

bool NcGarrisonOnEntityDown(uint64_t entity_hash) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto it = g_rt.bound_garrison_entities.find(entity_hash);
  if (it == g_rt.bound_garrison_entities.end()) {
    return false;
  }
  const int32_t node_id = it->second.node_id;
  const bool was_boss = it->second.is_boss;
  const bool was_informant = it->second.is_informant;
  g_rt.bound_garrison_entities.erase(it);

  auto& ov = g_rt.garrison_overrides[node_id];
  if (was_boss) {
    ++ov.boss_generation;
  }
  if (was_informant) {
    ++ov.informant_generation;
  }
  const auto plan_it = g_rt.active_garrison_plans.find(node_id);
  if (plan_it != g_rt.active_garrison_plans.end() && !plan_it->second.slots.empty()) {
    const float step = 1.0f / static_cast<float>(plan_it->second.slots.size());
    ov.strength_ratio = std::max(0.0f, ov.strength_ratio - step);
  }
  return true;
}

// ---------------------------------------------------------------------------
// Generic 4-Phase Assault & Elevator Boarding RTTI bindings
// ---------------------------------------------------------------------------

bool NcAssaultStart(int32_t node_id, int32_t attacker_faction_id, int32_t squad_size_override) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || attacker_faction_id <= 0) {
    return false;
  }
  const auto* node = g_rt.world.FindGarrisonNode(node_id);
  if (node == nullptr) {
    return false;
  }
  const int32_t defender_faction_id = ResolveNodeFactionLocked(*node);
  if (defender_faction_id == attacker_faction_id) {
    return false;
  }
  const auto tech = ResolveFactionTechLocked(attacker_faction_id);
  const auto* player_org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
  const auto org_kind = player_org != nullptr ? player_org->kind : neon::sim::OrgKind::Gang;
  const uint64_t seed =
      static_cast<uint64_t>(node_id) * 0x9E3779B97F4A7C15ULL ^
      static_cast<uint64_t>(attacker_faction_id) * 0xBF58476D1CE4E5B9ULL;

  const auto stop = g_rt.world.ResolveNodeRoadStop(node_id);
  const neon::sim::GarrisonPoint* entry_ref =
      stop.valid ? &stop.dismount_walk_pos : nullptr;
  g_rt.active_assault = neon::sim::CreateAssaultPlan(
      *node,
      attacker_faction_id,
      defender_faction_id,
      tech,
      seed,
      squad_size_override,
      org_kind,
      0,
      entry_ref,
      ResolveFactionVisualStyleLocked(attacker_faction_id));
  g_rt.assault_defender_frame.clear();
  g_rt.assault_entity_to_slot.clear();
  g_rt.assault_defenders_streamed = false;
  return true;
}

// S15 / L30.1: find the sim battle the requested id names (active only).
const neon::sim::OffscreenBattle* FindSimBattleByIdLocked(int32_t battle_id) {
  if (!g_rt.world_sim_ready || battle_id <= 0) {
    return nullptr;
  }
  for (const auto& b : g_rt.world_sim_state.military.battles) {
    if (b.battle_id == battle_id) {
      return &b;
    }
  }
  return nullptr;
}

// S15 / L30.1: a live raid is a view of an existing sim battle. The battle owns
// who attacks and how many troops remain; the slice fields
// min(remaining troops, 32) of them and carries the battle id so it never
// decides the fight's outcome. Marks the battle in-world so the hourly sim step
// pauses it while V is physically there (R3 2.1/2.6).
bool NcAssaultStartForBattle(int32_t battle_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) {
    return false;
  }
  const auto* battle = FindSimBattleByIdLocked(battle_id);
  if (battle == nullptr || battle->status != neon::sim::BattleStatus::Active ||
      battle->attacker_faction_id <= 0 || battle->attacker_troops <= 0) {
    return false;
  }
  const auto* node = g_rt.world.FindGarrisonNode(battle->target_node_id);
  if (node == nullptr) {
    return false;
  }
  const int32_t defender_faction_id = ResolveNodeFactionLocked(*node);
  if (defender_faction_id == battle->attacker_faction_id) {
    return false;
  }
  if (g_rt.active_assault.phase != neon::sim::AssaultPhase::Idle) {
    return false;
  }
  const auto tech = ResolveFactionTechLocked(battle->attacker_faction_id);
  const auto* player_org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
  const auto org_kind = player_org != nullptr ? player_org->kind : neon::sim::OrgKind::Gang;
  const uint64_t seed =
      static_cast<uint64_t>(node->node_id) * 0x9E3779B97F4A7C15ULL ^
      static_cast<uint64_t>(battle->attacker_faction_id) * 0xBF58476D1CE4E5B9ULL ^
      static_cast<uint64_t>(battle_id);

  const auto stop = g_rt.world.ResolveNodeRoadStop(node->node_id);
  const neon::sim::GarrisonPoint* entry_ref =
      stop.valid ? &stop.dismount_walk_pos : nullptr;
  g_rt.active_assault = neon::sim::CreateAssaultPlan(
      *node,
      battle->attacker_faction_id,
      defender_faction_id,
      tech,
      seed,
      neon::sim::AssaultSquadSizeForBattle(battle->attacker_troops),
      org_kind,
      battle_id,
      entry_ref,
      ResolveFactionVisualStyleLocked(battle->attacker_faction_id));
  g_rt.assault_defender_frame.clear();
  g_rt.assault_entity_to_slot.clear();
  g_rt.assault_defenders_streamed = false;

  g_rt.world_sim->Military().SetBattleInWorldOverride(
      g_rt.world_sim_state.military, battle_id, true);
  std::string err;
  (void)g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err);
  return true;
}

int32_t NcAssaultGetBattleId() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.active_assault.battle_id;
}

// ---------------------------------------------------------------------------
// S15 / L30.1: sim-battle reads the raid adapter uses to find and bind a live
// slice. These only read WorldSimState; the sim owns the battles.
// ---------------------------------------------------------------------------

bool IsBattleActive(const neon::sim::OffscreenBattle& b) {
  return b.status == neon::sim::BattleStatus::Active && b.battle_id > 0;
}

int32_t NcSimAssaultGetActiveBattleIdForNode(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.world_sim_ready || node_id <= 0) {
    return 0;
  }
  for (const auto& b : g_rt.world_sim_state.military.battles) {
    if (b.target_node_id == node_id && IsBattleActive(b)) {
      return b.battle_id;
    }
  }
  return 0;
}

// S15 / R3 2.6.4 + ISS-01: an in-world override normally only means something
// while a live slice runs, except while a battle is linked to an Accepted
// player contract or targeted by a pending/active player raid convoy. A save
// mid-raid persists the flag but not the transient entities, so unprotected
// overrides are cleared so hourly sim steps resume off screen.
bool NcSimAssaultClearStaleInWorldOverrides() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.world_sim_ready || g_rt.world_sim == nullptr) {
    return false;
  }
  const bool changed = neon::sim::ClearStaleBattleInWorldOverrides(
      g_rt.world_sim_state,
      g_rt.pending_player_raid.battle_id,
      &g_rt.transit_ledger);
  if (changed && g_rt.session_active) {
    std::string err;
    (void)g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err);
  }
  return changed;
}

// Returns the battle id of the nearest active battle whose target node is
// inside the garrison's stream-in radius of (x, y, z): the same
// MaxF(95, areaRadius + 30) rule GarrisonSystem uses to stream a node. The
// adapter starts the live slice from it; 0 means no battle is close enough.
int32_t NcSimAssaultFindActiveBattleNear(float x, float y, float z) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.world_sim_ready || !EnsureWorldLoadedLocked()) {
    return 0;
  }
  int32_t best_id = 0;
  double best_dist = std::numeric_limits<double>::max();
  for (const auto& b : g_rt.world_sim_state.military.battles) {
    if (!IsBattleActive(b)) {
      continue;
    }
    const auto* node = g_rt.world.FindGarrisonNode(b.target_node_id);
    if (node == nullptr) {
      continue;
    }
    const double dx = static_cast<double>(x) - node->area_pos.x;
    const double dy = static_cast<double>(y) - node->area_pos.y;
    const double dz = static_cast<double>(z) - node->area_pos.z;
    const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    const double stream_radius = std::max(95.0, node->area_radius_m + 30.0);
    if (dist <= stream_radius && dist < best_dist) {
      best_dist = dist;
      best_id = b.battle_id;
    }
  }
  return best_id;
}

int32_t NcSimAssaultGetBattleTargetNodeId(int32_t battle_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* battle = FindSimBattleByIdLocked(battle_id);
  return battle != nullptr ? battle->target_node_id : 0;
}

int32_t NcSimAssaultGetBattleAttackerTroops(int32_t battle_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* battle = FindSimBattleByIdLocked(battle_id);
  return battle != nullptr ? battle->attacker_troops : 0;
}

void NcAssaultAbort() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  // S15 / L30.1 + R3 2.6: the slice is only a view. Ending it (stream-out,
  // capture handoff, repel, QC teardown, world detach) returns the battle to the
  // off-screen hourly resolution; a stale in-world override would pause it
  // forever (R3 2.6.4).
  const int32_t battle_id = g_rt.active_assault.battle_id;
  g_rt.active_assault = neon::sim::AssaultState{};
  g_rt.assault_defender_frame.clear();
  g_rt.assault_entity_to_slot.clear();
  g_rt.assault_defenders_streamed = false;
  // Milestone #3: the ledger now also carries citywide ambient traffic, so an
  // ended slice leaves it alone. Clear() reset ids under live transits; the
  // handed-off raid convoy is terminal and AdvanceAbstract retires it.
  if (battle_id > 0 && g_rt.session_active && g_rt.world_sim_ready &&
      g_rt.world_sim != nullptr) {
    if (g_rt.world_sim->Military().SetBattleInWorldOverride(
            g_rt.world_sim_state.military, battle_id, false)) {
      std::string err;
      (void)g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err);
    }
  }
}

bool NcAssaultIsActive() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.active_assault.phase != neon::sim::AssaultPhase::Idle &&
         g_rt.active_assault.phase != neon::sim::AssaultPhase::CaptureHandover &&
         g_rt.active_assault.phase != neon::sim::AssaultPhase::Repelled;
}

int32_t NcAssaultGetPhase() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<int32_t>(g_rt.active_assault.phase);
}

Red::CString NcAssaultGetPhaseName() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return Red::CString(neon::sim::AssaultPhaseName(g_rt.active_assault.phase));
}

Red::CString NcAssaultGetLiftStateName() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return Red::CString(neon::sim::LiftWaveStateName(g_rt.active_assault.lift_state));
}

// S17: whether the plan put a lift on the path, and how many attackers ever
// boarded a cab / reached the target floor through it. All three stay 0 when
// the anchors supplied no usable lift link.
int32_t NcAssaultGetRequiresLift() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.active_assault.requires_lift ? 1 : 0;
}

int32_t NcAssaultGetLiftBoardedCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return neon::sim::CountLiftBoardedAttackers(g_rt.active_assault);
}

int32_t NcAssaultGetLiftArrivedCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return neon::sim::CountLiftArrivedAttackers(g_rt.active_assault);
}

// An attacker still on the street side of a lift route or still stepping out
// of the cab doorway: held out of combat so it boards, rides, and clears the
// doors calmly instead of taking cover in the doorframe.
bool NcAssaultGetAttackerWaitingForLift(int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto& st = g_rt.active_assault;
  if (!st.requires_lift || slot_index < 0 || static_cast<size_t>(slot_index) >= st.attackers.size()) {
    return false;
  }
  const auto& u = st.attackers[static_cast<size_t>(slot_index)];
  return u.spawned && u.alive && (!u.reached_target_floor || u.in_lift_wave);
}

int32_t NcAssaultGetLiftRidersCarried() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.active_assault.lift_riders_carried;
}

int32_t NcAssaultGetLiftExitTeleports() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.active_assault.lift_exit_teleports;
}

int32_t NcAssaultGetLiftRidersPlaced() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.active_assault.lift_riders_placed;
}

// Attaches (or detaches) an entity to the moving platform of `platform` (a
// LiftDevice: its car is the gameMovingPlatform component). The platform
// carries what is attached to it; an NPC that only stands in the car stays in
// the shaft. The events are native only (no script class), so they are made
// here and queued on the platform's entity, as lift.swift queues MoveTo.
bool NcMovingPlatformAttach(Red::Handle<RED4ext::ent::Entity> platform,
                            Red::Handle<RED4ext::ent::Entity> rider,
                            bool attach) {
  if (!platform || !rider) {
    return false;
  }
  Red::Handle<RED4ext::red::Event> evt;
  if (attach) {
    auto e = Red::MakeHandle<RED4ext::game::MovingPlatformAttachEntity>();
    if (!e) return false;
    e->entity = rider;
    evt = e;
  } else {
    auto e = Red::MakeHandle<RED4ext::game::MovingPlatformDetachEntity>();
    if (!e) return false;
    e->entity = rider;
    evt = e;
  }
  return Red::CallVirtual(platform.instance, "QueueEvent", evt);
}

int32_t NcAssaultGetTargetNodeId() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.active_assault.target_node_id;
}

int32_t NcAssaultGetAttackerFactionId() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.active_assault.attacker_faction_id;
}

int32_t NcAssaultGetSquadCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<int32_t>(g_rt.active_assault.attackers.size());
}

int32_t NcAssaultGetAliveAttackers() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return neon::sim::CountAliveAttackers(g_rt.active_assault);
}

int32_t NcAssaultGetAliveDefenders() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  int32_t n = 0;
  for (const auto& d : g_rt.assault_defender_frame) {
    if (d.alive && d.entity_hash != 0ULL) ++n;
  }
  return n;
}

Red::CString NcAssaultGetSlotRecordId(int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (slot_index < 0 || static_cast<size_t>(slot_index) >= g_rt.active_assault.attackers.size()) {
    return Red::CString("");
  }
  return Red::CString(g_rt.active_assault.attackers[static_cast<size_t>(slot_index)].record_id.c_str());
}

int32_t NcAssaultGetSlotPowerLevel(int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (slot_index < 0 || static_cast<size_t>(slot_index) >= g_rt.active_assault.attackers.size()) {
    return 0;
  }
  return g_rt.active_assault.attackers[static_cast<size_t>(slot_index)].power_level;
}

float NcAssaultGetSlotSpawnX(int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (slot_index < 0 || static_cast<size_t>(slot_index) >= g_rt.active_assault.attackers.size()) return 0.0f;
  return static_cast<float>(g_rt.active_assault.attackers[static_cast<size_t>(slot_index)].spawn_pos.x);
}

float NcAssaultGetSlotSpawnY(int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (slot_index < 0 || static_cast<size_t>(slot_index) >= g_rt.active_assault.attackers.size()) return 0.0f;
  return static_cast<float>(g_rt.active_assault.attackers[static_cast<size_t>(slot_index)].spawn_pos.y);
}

float NcAssaultGetSlotSpawnZ(int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (slot_index < 0 || static_cast<size_t>(slot_index) >= g_rt.active_assault.attackers.size()) return 0.0f;
  return static_cast<float>(g_rt.active_assault.attackers[static_cast<size_t>(slot_index)].spawn_pos.z);
}

void NcAssaultBindAttacker(uint64_t entity_hash, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (entity_hash == 0ULL || slot_index < 0 ||
      static_cast<size_t>(slot_index) >= g_rt.active_assault.attackers.size()) {
    return;
  }
  auto& u = g_rt.active_assault.attackers[static_cast<size_t>(slot_index)];
  u.entity_hash = entity_hash;
  u.spawned = true;
  u.alive = true;
  g_rt.assault_entity_to_slot[entity_hash] = slot_index;
}

bool NcAssaultOnEntityDown(uint64_t entity_hash) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto it = g_rt.assault_entity_to_slot.find(entity_hash);
  if (it == g_rt.assault_entity_to_slot.end()) {
    return false;
  }
  const int32_t slot = it->second;
  if (slot >= 0 && static_cast<size_t>(slot) < g_rt.active_assault.attackers.size()) {
    g_rt.active_assault.attackers[static_cast<size_t>(slot)].alive = false;
  }
  return true;
}

void NcAssaultSetSquadCommand(int32_t mode) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (mode >= 0 && mode <= 3) {
    g_rt.active_assault.squad_command = static_cast<neon::sim::SquadCommandMode>(mode);
  }
}

int32_t NcAssaultGetSquadCommand() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<int32_t>(g_rt.active_assault.squad_command);
}

void NcAssaultUpdateAttackerState(int32_t slot_index, float x, float y, float z, bool alive) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (slot_index < 0 || static_cast<size_t>(slot_index) >= g_rt.active_assault.attackers.size()) {
    return;
  }
  auto& u = g_rt.active_assault.attackers[static_cast<size_t>(slot_index)];
  u.pos = {static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)};
  u.alive = alive;
}

void NcAssaultBeginDefenderFrame() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.assault_defender_frame.clear();
}

// S14 / L30: the adapter reports whether the target node's garrison slice is
// streamed in this tick. StepAssault will not capture on zero living defenders
// while it is false, so a streamed-out node cannot be won by an empty fight.
void NcAssaultSetDefendersStreamed(bool streamed) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.assault_defenders_streamed = streamed;
}

void NcAssaultPushDefender(uint64_t entity_hash, float x, float y, float z, bool alive) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (entity_hash == 0ULL) return;
  g_rt.assault_defender_frame.push_back(neon::sim::DefenderSnapshot{
      entity_hash,
      {static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)},
      alive,
  });
}

int32_t NcAssaultTick(
    float dt_sec,
    bool lift_valid,
    bool cab_moving,
    bool player_in_cab,
    float cab_x,
    float cab_y,
    float cab_z,
    int32_t active_floor,
    float exit_dx,
    float exit_dy,
    bool exit_point_valid,
    float exit_x,
    float exit_y,
    float exit_z) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  neon::sim::LiftTelemetry lt;
  lt.exit_dx = exit_dx;
  lt.exit_dy = exit_dy;
  lt.exit_point_valid = exit_point_valid;
  lt.exit_point = {static_cast<double>(exit_x), static_cast<double>(exit_y), static_cast<double>(exit_z)};
  lt.valid = lift_valid;
  lt.is_moving = cab_moving;
  lt.player_inside = player_in_cab;
  lt.cab_pos = {static_cast<double>(cab_x), static_cast<double>(cab_y), static_cast<double>(cab_z)};
  lt.active_floor = active_floor;
  neon::sim::StepAssault(
      g_rt.active_assault, dt_sec, g_rt.assault_defender_frame, lt, g_rt.assault_defenders_streamed);
  return static_cast<int32_t>(g_rt.active_assault.phase);
}

int32_t NcAssaultGetPendingLiftFloor() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.active_assault.pending_lift_floor;
}

uint64_t NcAssaultGetLiftNodeHash() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.active_assault.requires_lift || g_rt.active_assault.lift_link.lift_node_hash.empty()) {
    return 0ULL;
  }
  return std::strtoull(g_rt.active_assault.lift_link.lift_node_hash.c_str(), nullptr, 10);
}

int32_t NcAssaultGetDirectiveKind(int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (slot_index < 0 || static_cast<size_t>(slot_index) >= g_rt.active_assault.attackers.size()) return 0;
  return static_cast<int32_t>(g_rt.active_assault.attackers[static_cast<size_t>(slot_index)].directive.kind);
}

float NcAssaultGetDirectiveX(int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (slot_index < 0 || static_cast<size_t>(slot_index) >= g_rt.active_assault.attackers.size()) return 0.0f;
  return static_cast<float>(g_rt.active_assault.attackers[static_cast<size_t>(slot_index)].directive.target_pos.x);
}

float NcAssaultGetDirectiveY(int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (slot_index < 0 || static_cast<size_t>(slot_index) >= g_rt.active_assault.attackers.size()) return 0.0f;
  return static_cast<float>(g_rt.active_assault.attackers[static_cast<size_t>(slot_index)].directive.target_pos.y);
}

float NcAssaultGetDirectiveZ(int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (slot_index < 0 || static_cast<size_t>(slot_index) >= g_rt.active_assault.attackers.size()) return 0.0f;
  return static_cast<float>(g_rt.active_assault.attackers[static_cast<size_t>(slot_index)].directive.target_pos.z);
}

bool NcAssaultGetDirectiveKeepsInCombat(int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (slot_index < 0 || static_cast<size_t>(slot_index) >= g_rt.active_assault.attackers.size()) return false;
  return g_rt.active_assault.attackers[static_cast<size_t>(slot_index)].directive.keep_in_combat;
}

uint64_t NcAssaultGetDirectiveEntityHash(int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (slot_index < 0 || static_cast<size_t>(slot_index) >= g_rt.active_assault.attackers.size()) return 0ULL;
  return g_rt.active_assault.attackers[static_cast<size_t>(slot_index)].directive.target_entity_hash;
}

// ---------------------------------------------------------------------------
// Road-Chunk Vehicle Transit Ledger RTTI bindings (single cars, VIPs, convoys)
// ---------------------------------------------------------------------------

std::vector<neon::sim::TransitWaypoint> ConvertRoadPathToWaypoints(
    const neon::store::RoadPathResult& path) {
  std::vector<neon::sim::TransitWaypoint> out;
  if (!path.found || path.waypoints.size() < 2U) {
    return out;
  }
  out.reserve(path.waypoints.size());
  for (const auto& rwp : path.waypoints) {
    neon::sim::TransitWaypoint wp;
    wp.road_node_id = rwp.node_id;
    wp.chunk_id = rwp.chunk_id;
    wp.pos = {rwp.x, rwp.y, rwp.z};
    wp.speed_mps = rwp.speed_kph > 1.0f ? (rwp.speed_kph / 3.6f) : 14.0f;
    wp.is_tunnel = rwp.is_tunnel;
    out.push_back(wp);
  }
  return out;
}

std::vector<neon::sim::TransitPose> ConvertRoadPosesToTransitPoses(
    const std::vector<neon::store::RoadLanePose>& poses) {
  std::vector<neon::sim::TransitPose> out;
  out.reserve(poses.size());
  for (const auto& p : poses) {
    out.push_back(neon::sim::TransitPose{p.pos, p.yaw_deg});
  }
  return out;
}

int32_t NcTransitScheduleFromPointToNode(
    int32_t kind_int,
    int32_t faction_id,
    float start_x,
    float start_y,
    float start_z,
    int32_t dest_node_id,
    int32_t vehicle_count,
    int32_t payload_amount) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || faction_id <= 0) return 0;
  const auto stop_dest = g_rt.world.ResolveNodeRoadStop(dest_node_id);
  if (!stop_dest.valid) return 0;
  const int32_t start_rn = g_rt.world.FindNearestRoadNode(
      static_cast<double>(start_x), static_cast<double>(start_y), static_cast<double>(start_z), 750.0);
  if (start_rn <= 0) return 0;
  auto route = ConvertRoadPathToWaypoints(g_rt.world.FindRoadPath(start_rn, stop_dest.road_node_id));
  if (route.size() < 2U) return 0;

  const auto kind = static_cast<neon::sim::TransitKind>(std::clamp(kind_int, 0, 4));
  const auto tech = ResolveFactionTechLocked(faction_id);
  const auto* player_org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
  const auto org_kind = player_org != nullptr ? player_org->kind : neon::sim::OrgKind::Gang;
  return g_rt.transit_ledger.ScheduleTransit(
      kind, faction_id, tech, 0, dest_node_id, std::move(route), vehicle_count, payload_amount,
      org_kind, ResolveFactionVisualStyleLocked(faction_id));
}

int32_t NcTransitScheduleBetweenNodes(
    int32_t kind_int,
    int32_t faction_id,
    int32_t origin_node_id,
    int32_t dest_node_id,
    int32_t vehicle_count,
    int32_t payload_amount) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || faction_id <= 0 || origin_node_id == dest_node_id) return 0;
  auto route = ConvertRoadPathToWaypoints(
      g_rt.world.FindRoadPathBetweenNodes(origin_node_id, dest_node_id));
  if (route.size() < 2U) return 0;

  const auto kind = static_cast<neon::sim::TransitKind>(std::clamp(kind_int, 0, 4));
  const auto tech = ResolveFactionTechLocked(faction_id);
  const auto* player_org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
  const auto org_kind = player_org != nullptr ? player_org->kind : neon::sim::OrgKind::Gang;
  return g_rt.transit_ledger.ScheduleTransit(
      kind, faction_id, tech, origin_node_id, dest_node_id, std::move(route), vehicle_count,
      payload_amount, org_kind, ResolveFactionVisualStyleLocked(faction_id));
}

void NcTransitCancel(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (const auto* t = g_rt.transit_ledger.Find(transit_id); t != nullptr) {
    for (const auto& v : t->vehicles) {
      if (v.escort_entity_hash != 0ULL) {
        g_rt.transit_vip_names.erase(v.escort_entity_hash);
      }
    }
  }
  g_rt.transit_ledger.CancelTransit(transit_id);
}

int32_t NcTransitTickAbstract(float dt_sec) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.transit_ledger.AdvanceAbstract(dt_sec);
}

int32_t NcTransitFindNearestAbstract(float x, float y, float z, float max_radius_m) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.transit_ledger.FindNearestAbstractToStream(
      static_cast<double>(x), static_cast<double>(y), static_cast<double>(z), static_cast<double>(max_radius_m));
}

bool NcTransitMarkMaterialized(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.transit_ledger.MarkMaterialized(transit_id);
}

void NcTransitDematerialize(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (const auto* t = g_rt.transit_ledger.Find(transit_id); t != nullptr) {
    for (const auto& v : t->vehicles) {
      if (v.escort_entity_hash != 0ULL) {
        g_rt.transit_vip_names.erase(v.escort_entity_hash);
      }
    }
  }
  g_rt.transit_ledger.Dematerialize(transit_id);
}

int32_t NcTransitGetStatus(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  return t != nullptr ? static_cast<int32_t>(t->status) : 4;
}

Red::CString NcTransitGetStatusName(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  return Red::CString(t != nullptr ? neon::sim::TransitStatusName(t->status) : "None");
}

Red::CString NcTransitGetKindName(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  return Red::CString(t != nullptr ? neon::sim::TransitKindName(t->kind) : "None");
}

int32_t NcTransitGetVehicleCount(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  return t != nullptr ? static_cast<int32_t>(t->vehicles.size()) : 0;
}

int32_t NcTransitGetProgressPct(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || t->total_length_m <= 0.0) return 0;
  return std::clamp(static_cast<int32_t>((t->distance_traveled_m / t->total_length_m) * 100.0), 0, 100);
}

float NcTransitGetVehicleSpawnX(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<float>(g_rt.transit_ledger.ComputeVehicleSpawnPos(transit_id, veh_index).x);
}

float NcTransitGetVehicleSpawnY(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<float>(g_rt.transit_ledger.ComputeVehicleSpawnPos(transit_id, veh_index).y);
}

float NcTransitGetVehicleSpawnZ(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<float>(g_rt.transit_ledger.ComputeVehicleSpawnPos(transit_id, veh_index).z);
}

float NcTransitGetCurrentYaw(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  return t != nullptr ? static_cast<float>(t->current_yaw_deg) : 0.0f;
}

Red::CString NcTransitGetVehicleRecordId(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) {
    return Red::CString("");
  }
  return Red::CString(t->vehicles[static_cast<size_t>(veh_index)].vehicle_record_id.c_str());
}

Red::CString NcTransitGetDriverRecordId(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) {
    return Red::CString("");
  }
  return Red::CString(t->vehicles[static_cast<size_t>(veh_index)].driver_record_id.c_str());
}

Red::CString NcTransitGetEscortRecordId(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) {
    return Red::CString("");
  }
  return Red::CString(t->vehicles[static_cast<size_t>(veh_index)].escort_record_id.c_str());
}

int32_t NcTransitGetOccupantPowerLevel(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) return 14;
  return t->vehicles[static_cast<size_t>(veh_index)].occupant_power_level;
}

void NcTransitBindVehicleEntities(
    int32_t transit_id,
    int32_t veh_index,
    uint64_t veh_hash,
    uint64_t driver_hash,
    uint64_t escort_hash) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  auto* t = g_rt.transit_ledger.FindMutable(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) return;
  auto& v = t->vehicles[static_cast<size_t>(veh_index)];
  v.vehicle_entity_hash = veh_hash;
  v.driver_entity_hash = driver_hash;
  v.escort_entity_hash = escort_hash;
  if (escort_hash != 0ULL && !v.vip_display_name.empty()) {
    g_rt.transit_vip_names[escort_hash] = v.vip_display_name;
  }
}

int32_t NcTransitSyncMaterialized(
    int32_t transit_id,
    float x,
    float y,
    float z,
    bool veh_alive,
    bool driver_alive,
    bool escort_alive,
    bool player_riding) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<int32_t>(g_rt.transit_ledger.SyncMaterializedLead(
      transit_id,
      static_cast<double>(x),
      static_cast<double>(y),
      static_cast<double>(z),
      veh_alive,
      driver_alive,
      escort_alive,
      player_riding));
}

float NcTransitGetLookaheadX(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  return t != nullptr ? static_cast<float>(t->lookahead_pos.x) : 0.0f;
}

float NcTransitGetLookaheadY(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  return t != nullptr ? static_cast<float>(t->lookahead_pos.y) : 0.0f;
}

float NcTransitGetLookaheadZ(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  return t != nullptr ? static_cast<float>(t->lookahead_pos.z) : 0.0f;
}

float NcTransitGetLookaheadSpeedMps(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  return t != nullptr ? t->lookahead_speed_mps : 14.0f;
}

bool NcWorldSimSetPlayerFaction(int32_t faction_id, int32_t rank_int) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) {
    return false;
  }
  const auto rank = static_cast<neon::sim::PlayerRank>(std::clamp(rank_int, 0, 4));
  g_rt.world_sim->Economy().SetPlayerEmployment(g_rt.world_sim_state.economy, faction_id, rank);
  return true;
}

int32_t NcGarrisonGetRoadStopNodeId(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0;
  return g_rt.world.ResolveNodeRoadStop(node_id).road_node_id;
}

float NcGarrisonGetRoadStopX(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0.0f;
  return static_cast<float>(g_rt.world.ResolveNodeRoadStop(node_id).road_pos.x);
}

float NcGarrisonGetRoadStopY(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0.0f;
  return static_cast<float>(g_rt.world.ResolveNodeRoadStop(node_id).road_pos.y);
}

float NcGarrisonGetRoadStopZ(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0.0f;
  return static_cast<float>(g_rt.world.ResolveNodeRoadStop(node_id).road_pos.z);
}

float NcGarrisonGetRoadStopYaw(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0.0f;
  return static_cast<float>(g_rt.world.ResolveNodeRoadStop(node_id).approach_yaw_deg);
}

float NcGarrisonGetRoadStopWalkX(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0.0f;
  return static_cast<float>(g_rt.world.ResolveNodeRoadStop(node_id).dismount_walk_pos.x);
}

float NcGarrisonGetRoadStopWalkY(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0.0f;
  return static_cast<float>(g_rt.world.ResolveNodeRoadStop(node_id).dismount_walk_pos.y);
}

float NcGarrisonGetRoadStopWalkZ(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0.0f;
  return static_cast<float>(g_rt.world.ResolveNodeRoadStop(node_id).dismount_walk_pos.z);
}

int32_t NcRoadQueryUpstreamSpawnCandidates(
    int32_t goal_road_node_id,
    float min_road_dist_m,
    float max_road_dist_m,
    float min_crow_dist_m) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0;
  g_rt.cached_upstream_anchors = g_rt.world.FindUpstreamRoadAnchors(
      goal_road_node_id,
      static_cast<double>(min_road_dist_m),
      static_cast<double>(max_road_dist_m),
      static_cast<double>(min_crow_dist_m),
      24);
  return static_cast<int32_t>(g_rt.cached_upstream_anchors.size());
}

int32_t NcRoadGetUpstreamCandidateNodeId(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (idx < 0 || static_cast<size_t>(idx) >= g_rt.cached_upstream_anchors.size()) return 0;
  return g_rt.cached_upstream_anchors[static_cast<size_t>(idx)].road_node_id;
}

float NcRoadGetUpstreamCandidateX(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (idx < 0 || static_cast<size_t>(idx) >= g_rt.cached_upstream_anchors.size()) return 0.0f;
  return static_cast<float>(g_rt.cached_upstream_anchors[static_cast<size_t>(idx)].pos.x);
}

float NcRoadGetUpstreamCandidateY(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (idx < 0 || static_cast<size_t>(idx) >= g_rt.cached_upstream_anchors.size()) return 0.0f;
  return static_cast<float>(g_rt.cached_upstream_anchors[static_cast<size_t>(idx)].pos.y);
}

float NcRoadGetUpstreamCandidateZ(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (idx < 0 || static_cast<size_t>(idx) >= g_rt.cached_upstream_anchors.size()) return 0.0f;
  return static_cast<float>(g_rt.cached_upstream_anchors[static_cast<size_t>(idx)].pos.z);
}

float NcRoadGetUpstreamCandidateYaw(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (idx < 0 || static_cast<size_t>(idx) >= g_rt.cached_upstream_anchors.size()) return 0.0f;
  return static_cast<float>(g_rt.cached_upstream_anchors[static_cast<size_t>(idx)].yaw_deg);
}

bool NcRoadGetUpstreamCandidateClean(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (idx < 0 || static_cast<size_t>(idx) >= g_rt.cached_upstream_anchors.size()) return false;
  return g_rt.cached_upstream_anchors[static_cast<size_t>(idx)].clean_lane;
}

// Schedules a raid convoy that picks V up at stage_road_node_id (an origin
// node's curated road stop, or a clean road near V) and drives to dest_node_id.
int32_t ScheduleRaidConvoyLocked(
    int32_t attacker_faction_id,
    int32_t origin_node_id,
    int32_t stage_road_node_id,
    const neon::sim::GarrisonPoint& stage_walk_pos,
    int32_t dest_node_id,
    int32_t spawn_road_node_id,
    int32_t squad_size,
    bool player_in_squad,
    int32_t battle_id) {
  if (!EnsureWorldLoadedLocked() || attacker_faction_id <= 0 || stage_road_node_id <= 0) {
    return 0;
  }
  const auto stop_dest = g_rt.world.ResolveNodeRoadStop(dest_node_id);
  const auto* dest_node = g_rt.world.FindGarrisonNode(dest_node_id);
  if (!stop_dest.valid || dest_node == nullptr || stage_road_node_id == stop_dest.road_node_id) {
    return 0;
  }
  const auto main_path = g_rt.world.FindRoadPath(stage_road_node_id, stop_dest.road_node_id);
  if (!main_path.found || main_path.waypoints.size() < 2U) {
    return 0;
  }

  int32_t chosen_spawn_rn = spawn_road_node_id;
  if (chosen_spawn_rn <= 0) {
    const auto anchors = g_rt.world.FindUpstreamRoadAnchors(
        stage_road_node_id, 95.0, 205.0, 85.0, 16);
    if (!anchors.empty()) {
      chosen_spawn_rn = anchors.front().road_node_id;
    }
  }

  const int32_t vcount = std::clamp(
      (std::clamp(squad_size, 4, neon::sim::kMaxConvoyVehicles * neon::sim::kVehicleSeatCount) +
       neon::sim::kVehicleSeatCount - 1) /
          neon::sim::kVehicleSeatCount,
      1, neon::sim::kMaxConvoyVehicles);

  neon::sim::RaidConvoyRequest req;
  req.attacker_faction_id = attacker_faction_id;
  req.defender_faction_id = ResolveNodeFactionLocked(*dest_node);
  req.origin_node_id = origin_node_id;
  req.dest_node_id = dest_node_id;
  req.battle_id = battle_id;
  req.squad_size = squad_size;
  req.player_in_squad = player_in_squad;
  req.tech = ResolveFactionTechLocked(attacker_faction_id);
  const auto* player_org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
  req.player_org_kind = player_org != nullptr ? player_org->kind : neon::sim::OrgKind::Gang;
  req.custom_visual_style = ResolveFactionVisualStyleLocked(attacker_faction_id);
  req.seed = static_cast<uint64_t>(origin_node_id) * 1315423911ULL ^
             static_cast<uint64_t>(dest_node_id) * 2654435761ULL ^
             static_cast<uint64_t>(attacker_faction_id);

  if (chosen_spawn_rn > 0 && chosen_spawn_rn != stage_road_node_id) {
    const auto app_path = g_rt.world.FindRoadPath(chosen_spawn_rn, stage_road_node_id);
    if (app_path.found && app_path.waypoints.size() >= 2U) {
      req.approach_route = ConvertRoadPathToWaypoints(app_path);
      // When the approach lane has enough forward room, leave spawn_poses empty so
      // ScheduleRaidConvoy lines all cars forward along the clean lane instead of
      // backing trailing vehicles into an upstream intersection.
      const double needed_forward = 60.0 + 12.0 * static_cast<double>(std::max(0, vcount - 1));
      if (app_path.total_length_m < needed_forward) {
        req.spawn_poses = ConvertRoadPosesToTransitPoses(
            g_rt.world.SampleUpstreamRoadPositions(chosen_spawn_rn, vcount, 12.0));
      }
    }
  }
  req.main_route = ConvertRoadPathToWaypoints(main_path);
  req.stage_stop_poses = ConvertRoadPosesToTransitPoses(
      g_rt.world.SampleUpstreamRoadPositions(stage_road_node_id, vcount, 12.0));
  req.target_stop_poses = ConvertRoadPosesToTransitPoses(
      g_rt.world.SampleUpstreamRoadPositions(stop_dest.road_node_id, vcount, 12.0));
  req.stage_walk_pos = stage_walk_pos;
  req.target_walk_pos = stop_dest.dismount_walk_pos;

  return g_rt.transit_ledger.ScheduleRaidConvoy(req);
}

int32_t NcTransitScheduleRaidConvoy(
    int32_t attacker_faction_id,
    int32_t origin_node_id,
    int32_t dest_node_id,
    int32_t spawn_road_node_id,
    int32_t squad_size,
    bool player_in_squad,
    int32_t battle_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || attacker_faction_id <= 0 || origin_node_id == dest_node_id) {
    return 0;
  }
  const auto stop_orig = g_rt.world.ResolveNodeRoadStop(origin_node_id);
  if (!stop_orig.valid) {
    return 0;
  }
  return ScheduleRaidConvoyLocked(
      attacker_faction_id,
      origin_node_id,
      stop_orig.road_node_id,
      stop_orig.dismount_walk_pos,
      dest_node_id,
      spawn_road_node_id,
      squad_size,
      player_in_squad,
      battle_id);
}

int32_t NcTransitQueryStreamCandidates(
    float x, float y, float z, float vx, float vy, float max_radius_m, int32_t max_results) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.cached_stream_candidates = g_rt.transit_ledger.FindAbstractTransitsToStream(
      static_cast<double>(x), static_cast<double>(y), static_cast<double>(z),
      static_cast<double>(vx), static_cast<double>(vy),
      static_cast<double>(max_radius_m), max_results);
  return static_cast<int32_t>(g_rt.cached_stream_candidates.size());
}

int32_t NcTransitGetStreamCandidateId(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (idx < 0 || static_cast<size_t>(idx) >= g_rt.cached_stream_candidates.size()) return 0;
  return g_rt.cached_stream_candidates[static_cast<size_t>(idx)];
}

int32_t NcTransitQueryRouteSlides(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.cached_route_slides = g_rt.transit_ledger.ComputeRouteSpawnCandidates(transit_id, 7);
  return static_cast<int32_t>(g_rt.cached_route_slides.size());
}

float NcTransitGetRouteSlideX(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (idx < 0 || static_cast<size_t>(idx) >= g_rt.cached_route_slides.size()) return 0.0f;
  return static_cast<float>(g_rt.cached_route_slides[static_cast<size_t>(idx)].pos.x);
}

float NcTransitGetRouteSlideY(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (idx < 0 || static_cast<size_t>(idx) >= g_rt.cached_route_slides.size()) return 0.0f;
  return static_cast<float>(g_rt.cached_route_slides[static_cast<size_t>(idx)].pos.y);
}

float NcTransitGetRouteSlideZ(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (idx < 0 || static_cast<size_t>(idx) >= g_rt.cached_route_slides.size()) return 0.0f;
  return static_cast<float>(g_rt.cached_route_slides[static_cast<size_t>(idx)].pos.z);
}

float NcTransitGetRouteSlideDist(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (idx < 0 || static_cast<size_t>(idx) >= g_rt.cached_route_slides.size()) return -1.0f;
  return static_cast<float>(g_rt.cached_route_slides[static_cast<size_t>(idx)].distance_traveled_m);
}

bool NcTransitMarkMaterializedAt(int32_t transit_id, float dist_m) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.transit_ledger.MarkMaterialized(transit_id, static_cast<double>(dist_m));
}

float NcTransitGetVehicleSpawnYaw(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<float>(g_rt.transit_ledger.ComputeVehicleSpawnPose(transit_id, veh_index).yaw_deg);
}

float NcTransitGetVehicleLookaheadX(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) return 0.0f;
  return static_cast<float>(t->vehicles[static_cast<size_t>(veh_index)].lookahead_pos.x);
}

float NcTransitGetVehicleLookaheadY(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) return 0.0f;
  return static_cast<float>(t->vehicles[static_cast<size_t>(veh_index)].lookahead_pos.y);
}

float NcTransitGetVehicleLookaheadZ(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) return 0.0f;
  return static_cast<float>(t->vehicles[static_cast<size_t>(veh_index)].lookahead_pos.z);
}

float NcTransitGetVehicleLookaheadSpeed(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) return 14.0f;
  return t->vehicles[static_cast<size_t>(veh_index)].lookahead_speed_mps;
}

float NcTransitGetVehicleLookaheadMinSpeed(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) return 0.0f;
  return t->vehicles[static_cast<size_t>(veh_index)].lookahead_min_speed_mps;
}

bool NcTransitGetVehicleClearTraffic(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) return false;
  return t->vehicles[static_cast<size_t>(veh_index)].clear_traffic_on_path;
}

bool NcTransitGetVehicleHoldingForHeadway(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) return false;
  return t->vehicles[static_cast<size_t>(veh_index)].holding_for_headway;
}

float NcTransitGetVehicleSignedGap(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) return 0.0f;
  return static_cast<float>(t->vehicles[static_cast<size_t>(veh_index)].signed_gap_m);
}

bool NcTransitSetPace(int32_t transit_id, int32_t pace_tier) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const int32_t clamped = std::clamp(pace_tier, 0, 1);
  return g_rt.transit_ledger.SetConvoyPace(transit_id, static_cast<neon::sim::ConvoyPace>(clamped));
}

int32_t NcTransitGetPace(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<int32_t>(g_rt.transit_ledger.GetConvoyPace(transit_id));
}

float NcTransitGetVehicleStopX(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<float>(g_rt.transit_ledger.GetActiveStopPose(transit_id, veh_index).pos.x);
}

float NcTransitGetVehicleStopY(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<float>(g_rt.transit_ledger.GetActiveStopPose(transit_id, veh_index).pos.y);
}

float NcTransitGetVehicleStopZ(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<float>(g_rt.transit_ledger.GetActiveStopPose(transit_id, veh_index).pos.z);
}

bool NcTransitGetVehicleReachedStop(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) return false;
  return t->vehicles[static_cast<size_t>(veh_index)].reached_stop;
}

bool NcTransitGetVehicleDismountReleased(int32_t transit_id, int32_t veh_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size()) return false;
  return t->vehicles[static_cast<size_t>(veh_index)].dismount_released;
}

bool NcTransitGetSeatOccupied(int32_t transit_id, int32_t veh_index, int32_t seat_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size() ||
      seat_index < 0 || seat_index >= neon::sim::kVehicleSeatCount) {
    return false;
  }
  return t->vehicles[static_cast<size_t>(veh_index)].occupants[static_cast<size_t>(seat_index)].occupied;
}

bool NcTransitGetSeatReservedForPlayer(int32_t transit_id, int32_t veh_index, int32_t seat_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size() ||
      seat_index < 0 || seat_index >= neon::sim::kVehicleSeatCount) {
    return false;
  }
  return t->vehicles[static_cast<size_t>(veh_index)].occupants[static_cast<size_t>(seat_index)].reserved_for_player;
}

Red::CString NcTransitGetSeatRecordId(int32_t transit_id, int32_t veh_index, int32_t seat_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size() ||
      seat_index < 0 || seat_index >= neon::sim::kVehicleSeatCount) {
    return Red::CString("");
  }
  return Red::CString(
      t->vehicles[static_cast<size_t>(veh_index)].occupants[static_cast<size_t>(seat_index)].record_id.c_str());
}

int32_t NcTransitGetSeatPowerLevel(int32_t transit_id, int32_t veh_index, int32_t seat_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size() ||
      seat_index < 0 || seat_index >= neon::sim::kVehicleSeatCount) {
    return 14;
  }
  return t->vehicles[static_cast<size_t>(veh_index)].occupants[static_cast<size_t>(seat_index)].power_level;
}

int32_t NcTransitGetSeatSquadSlot(int32_t transit_id, int32_t veh_index, int32_t seat_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  if (t == nullptr || veh_index < 0 || static_cast<size_t>(veh_index) >= t->vehicles.size() ||
      seat_index < 0 || seat_index >= neon::sim::kVehicleSeatCount) {
    return -1;
  }
  return t->vehicles[static_cast<size_t>(veh_index)].occupants[static_cast<size_t>(seat_index)].squad_slot_index;
}

int32_t NcTransitGetOriginNodeId(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  return t != nullptr ? t->origin_node_id : 0;
}

int32_t NcTransitGetDestNodeId(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  return t != nullptr ? t->dest_node_id : 0;
}

int32_t NcTransitGetFactionId(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  return t != nullptr ? t->faction_id : 0;
}

int32_t NcTransitGetBattleId(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  return t != nullptr ? t->battle_id : 0;
}

bool NcTransitGetPlayerInSquad(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* t = g_rt.transit_ledger.Find(transit_id);
  return t != nullptr && t->player_in_squad;
}

void NcTransitUpdateVehicleTelemetry(
    int32_t transit_id,
    int32_t veh_index,
    float x,
    float y,
    float z,
    bool veh_alive,
    bool driver_alive,
    int32_t alive_occupants,
    int32_t mounted_occupants) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.transit_ledger.UpdateVehicleTelemetry(
      transit_id,
      veh_index,
      static_cast<double>(x),
      static_cast<double>(y),
      static_cast<double>(z),
      veh_alive,
      driver_alive,
      alive_occupants,
      mounted_occupants);
}

int32_t NcTransitStepConvoy(int32_t transit_id, float dt_sec, bool player_in_lead_car) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<int32_t>(
      g_rt.transit_ledger.StepMaterializedConvoy(transit_id, dt_sec, player_in_lead_car));
}

bool NcTransitMarkHandedOff(int32_t transit_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.transit_ledger.MarkHandedOff(transit_id);
}

// ---------------------------------------------------------------------------
// Milestone #3: live world-sim battles and logistics -> road transits.
// The sim owns battles (L30.1); this block only schedules road traffic for
// them: player raid pickup orders, AI battle convoys, supply runs, patrols.
// ---------------------------------------------------------------------------

int32_t ResolvePlayerFactionIdLocked();

std::vector<neon::sim::DispatchNode> BuildDispatchNodesLocked() {
  std::vector<neon::sim::DispatchNode> out;
  if (!g_rt.world_sim_ready || g_rt.world_sim == nullptr) {
    return out;
  }
  const auto& defs = g_rt.world_sim->Territory().Defs();
  out.reserve(defs.nodes.size());
  for (const auto& d : defs.nodes) {
    neon::sim::DispatchNode n;
    n.node_id = d.node_id;
    n.pos = {d.x, d.y, d.z};
    n.is_logistics = d.is_logistics;
    const auto* rt =
        neon::sim::TerritoryEngine::FindNodeConst(g_rt.world_sim_state.territory, d.node_id);
    n.controller_faction_id = rt != nullptr ? rt->controller_faction_id : d.initial_controller_faction_id;
    out.push_back(n);
  }
  return out;
}

std::vector<neon::sim::DispatchLink> BuildDispatchLinksLocked() {
  std::vector<neon::sim::DispatchLink> out;
  if (!g_rt.world_sim_ready || g_rt.world_sim == nullptr) {
    return out;
  }
  const auto& links = g_rt.world_sim->Territory().Defs().links;
  out.reserve(links.size());
  for (const auto& l : links) {
    out.push_back(neon::sim::DispatchLink{l.node_a, l.node_b});
  }
  return out;
}

int32_t SelectPlayerRaidOriginLocked(int32_t faction_id, int32_t target_node_id) {
  if (!EnsureWorldLoadedLocked()) {
    return 0;
  }
  const auto stop_dest = g_rt.world.ResolveNodeRoadStop(target_node_id);
  if (!stop_dest.valid) {
    return 0;
  }
  return neon::sim::SelectRaidStagingOrigin(
      BuildDispatchNodesLocked(), faction_id, target_node_id, [&](int32_t origin_node_id) {
        const auto stop = g_rt.world.ResolveNodeRoadStop(origin_node_id);
        return stop.valid && stop.road_node_id != stop_dest.road_node_id &&
               g_rt.world.FindRoadPath(stop.road_node_id, stop_dest.road_node_id).found;
      });
}

// Records the pickup order for an active battle; the transit adapter summons
// the convoy (TransitSystem.TryLaunchPendingPlayerRaid).
bool QueuePlayerRaidLocked(int32_t battle_id) {
  const auto* b = FindSimBattleByIdLocked(battle_id);
  if (b == nullptr || b->status != neon::sim::BattleStatus::Active ||
      b->attacker_faction_id <= 0 || g_rt.transit_ledger.FindActivePlayerRaid(battle_id) > 0) {
    return false;
  }
  PendingPlayerRaid p;
  p.battle_id = battle_id;
  p.attacker_faction_id = b->attacker_faction_id;
  p.target_node_id = b->target_node_id;
  p.origin_node_id = SelectPlayerRaidOriginLocked(b->attacker_faction_id, b->target_node_id);
  // Seats for V plus the battle's lead fireteams; two cars keep the verified
  // formation. Later waves come from the battle's remaining troops (L30.2).
  p.squad_size = std::clamp(b->attacker_troops + 1, 4, 8);
  g_rt.pending_player_raid = p;
  g_rt.raid_dispatched_battles.insert(battle_id);
  return true;
}

void ScheduleAmbientTrafficLocked(const neon::sim::WorldSimStepResult& res, int32_t game_seconds) {
  if (!g_rt.world_sim_ready || g_rt.world_sim == nullptr) {
    return;
  }
  neon::sim::AmbientTrafficInput in;
  for (const auto& me : res.military_events) {
    if (me.type == neon::sim::MilitaryEventType::AssaultLaunched ||
        me.type == neon::sim::MilitaryEventType::QrfDispatched) {
      in.events.push_back(neon::sim::AmbientSimEvent{
          me.type == neon::sim::MilitaryEventType::AssaultLaunched
              ? neon::sim::AmbientSimEventKind::BattleLaunched
              : neon::sim::AmbientSimEventKind::BattleReinforced,
          me.primary_id,
          me.tertiary_id,
          me.secondary_id,
          static_cast<int32_t>(std::clamp<int64_t>(me.amount, 0, 1000)),
      });
    }
  }
  in.hours_settled = res.hours_settled;
  if ((in.events.empty() && in.hours_settled <= 0) || !EnsureWorldLoadedLocked()) {
    return;
  }
  in.nodes = BuildDispatchNodesLocked();
  in.links = BuildDispatchLinksLocked();
  in.player_faction_id = ResolvePlayerFactionIdLocked();
  in.seed = static_cast<uint64_t>(std::max(0, game_seconds) / 3600);
  const auto orders = neon::sim::PlanAmbientTraffic(in);
  if (orders.empty()) {
    return;
  }
  const auto* player_org = neon::sim::SimEngine::FindPlayerOrgConst(g_rt.state);
  const auto org_kind = player_org != nullptr ? player_org->kind : neon::sim::OrgKind::Gang;
  const auto out = neon::sim::DispatchAmbientOrders(
      g_rt.transit_ledger,
      orders,
      [](int32_t o, int32_t d) {
        return ConvertRoadPathToWaypoints(g_rt.world.FindRoadPathBetweenNodes(o, d));
      },
      [](int32_t f) { return ResolveFactionTechLocked(f); },
      neon::sim::kMaxCitywideAmbientTransits,
      org_kind);
  const std::string line = "Transit.AmbientDispatch: orders=" + std::to_string(orders.size()) +
                           " scheduled=" + std::to_string(out.scheduled) +
                           " no_route=" + std::to_string(out.skipped_no_route) +
                           " cap=" + std::to_string(out.skipped_cap) +
                           " dup=" + std::to_string(out.skipped_duplicate) +
                           " active=" + std::to_string(g_rt.transit_ledger.CountActiveAmbient());
  LogInfo(line.c_str());
}

// Returns the battle id of the player raid waiting for a convoy, or 0. An
// accepted AssaultSupport contract queues one pickup for its battle (L30.4: V
// rides with the sponsor's squad); a battle that ended drops its order.
int32_t NcTransitPeekPendingPlayerRaid() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) {
    return 0;
  }
  if (const int32_t bid = g_rt.pending_player_raid.battle_id; bid > 0) {
    const auto* b = FindSimBattleByIdLocked(bid);
    if (b != nullptr && b->status == neon::sim::BattleStatus::Active) {
      return bid;
    }
    g_rt.pending_player_raid = PendingPlayerRaid{};
  }
  for (const auto& c : g_rt.world_sim_state.ai.contracts) {
    if (c.kind == neon::sim::ContractKind::AssaultSupport &&
        c.status == neon::sim::ContractStatus::Accepted && c.linked_battle_id > 0 &&
        !g_rt.raid_dispatched_battles.contains(c.linked_battle_id) &&
        QueuePlayerRaidLocked(c.linked_battle_id)) {
      return c.linked_battle_id;
    }
  }
  return 0;
}

int32_t NcTransitGetPendingRaidAttackerFactionId() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.pending_player_raid.attacker_faction_id;
}

int32_t NcTransitGetPendingRaidTargetNodeId() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.pending_player_raid.target_node_id;
}

int32_t NcTransitGetPendingRaidOriginNodeId() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.pending_player_raid.origin_node_id;
}

int32_t NcTransitGetPendingRaidSquadSize() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.pending_player_raid.squad_size;
}

void NcTransitClearPendingPlayerRaid() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.pending_player_raid = PendingPlayerRaid{};
}

// True while a player raid convoy for battle_id is queued or on the road, so
// the garrison does not start a second slice of that battle before it arrives.
bool NcTransitIsPlayerRaidInbound(int32_t battle_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return battle_id > 0 && (g_rt.pending_player_raid.battle_id == battle_id ||
                           g_rt.transit_ledger.FindActivePlayerRaid(battle_id) > 0);
}

int32_t NcTransitGetActiveAmbientCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.transit_ledger.CountActiveAmbient();
}

// Picks a pickup road node near V on V's road route toward target_node_id:
// the first route waypoint 25-60 m from V, else V's nearest road node. Returns
// 0 when there is no road near V or no route to the target.
int32_t NcRoadFindRaidPickupNode(float x, float y, float z, int32_t target_node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return 0;
  }
  const auto stop_dest = g_rt.world.ResolveNodeRoadStop(target_node_id);
  if (!stop_dest.valid) {
    return 0;
  }
  const int32_t start_rn = g_rt.world.FindNearestRoadNode(
      static_cast<double>(x), static_cast<double>(y), static_cast<double>(z), 120.0);
  if (start_rn <= 0 || start_rn == stop_dest.road_node_id) {
    return 0;
  }
  const auto path = g_rt.world.FindRoadPath(start_rn, stop_dest.road_node_id);
  if (!path.found || path.waypoints.size() < 2U) {
    return 0;
  }
  for (const auto& wp : path.waypoints) {
    if (wp.node_id == stop_dest.road_node_id) {
      break;
    }
    const double d = std::hypot(wp.x - static_cast<double>(x), wp.y - static_cast<double>(y));
    if (d >= 25.0 && d <= 60.0) {
      return wp.node_id;
    }
    if (d > 60.0) {
      break;
    }
  }
  return start_rn;
}

// Like NcTransitScheduleRaidConvoy, but the convoy picks V up at a road node
// near V (NcRoadFindRaidPickupNode) instead of origin_node_id's road stop.
int32_t NcTransitScheduleRaidConvoyAtRoad(
    int32_t attacker_faction_id,
    int32_t origin_node_id,
    int32_t stage_road_node_id,
    int32_t dest_node_id,
    int32_t spawn_road_node_id,
    int32_t squad_size,
    bool player_in_squad,
    int32_t battle_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) {
    return 0;
  }
  const auto* rn = g_rt.world.FindRoadNode(stage_road_node_id);
  if (rn == nullptr) {
    return 0;
  }
  return ScheduleRaidConvoyLocked(
      attacker_faction_id,
      origin_node_id,
      stage_road_node_id,
      neon::sim::GarrisonPoint{rn->x, rn->y, rn->z},
      dest_node_id,
      spawn_road_node_id,
      squad_size,
      player_in_squad,
      battle_id);
}

// ---------------------------------------------------------------------------
// S6: plugin-side NPC spawner (the engine stub/population path).
//
// This is the engine's own population path, reimplemented from Codeware's
// technique (read-only reference:
// ~/Projects/cp2077-codeware/src/App/World/DynamicEntitySystem.cpp:240-271).
// Every type below is declared in the pinned RED4ext SDK, so nothing here scans
// signatures or uses raw addresses. The one place a bug crashes the game is the
// CreateStub completion callback; see the ownership notes under CompleteStubSpawn.
//
// SDK references (include/RED4ext/Scripting/Natives/):
//   gameIDynamicEntityIDSystem.hpp:16  GetNextTransientID()        vtable 0x1A8
//   gameIDynamicEntityIDSystem.hpp:17  GetNextPersistableID()      vtable 0x1B0
//   gameIEntityStubSystem.hpp:28       enum EntityStubStatus
//   gameIEntityStubSystem.hpp:37       struct EntityStub (GMPL_PSAllocator)
//   gameIEntityStubSystem.hpp:50       struct EntityStubToken (GMPL_SpawnAllocator)
//   gameIEntityStubSystem.hpp:67-68    EntityStubTokenPtr (SharedPtr) + callback type
//   gameIEntityStubSystem.hpp:70       EntityStubCreateRequest
//   gameIEntityStubSystem.hpp:129      CreateStub()                vtable 0x1B0
//   gameIEntityStubSystem.hpp:133      CancelStub()                vtable 0x1C0
//   gameIEntityStubSystem.hpp:134      DeleteStub()                vtable 0x1C8
//   gameIPopulationSystem.hpp:17       PopulationEntityRegisterRequest
//   gameIPopulationSystem.hpp:51       RegisterEntity()            vtable 0x1E8
//   gameIPopulationSystem.hpp:52       RemoveEntity()              vtable 0x1F0
//
// Ownership / threading:
//  * EntityStubTokenPtr is the SDK SharedPtr<EntityStubToken>; it owns an
//    EntityStub allocated with GMPL_SpawnAllocator and a RefCnt from the engine's
//    refcount pool. Only copy it through the SDK type and only free the stub via
//    DeleteStub(ExtractStub()) -- never delete/free either manually.
//  * The callback moves the stub out of the token (ExtractStub) before the token
//    is dropped, so the stub outlives it; the record then owns it until despawn.
//  * CreateStub's callback (gameIEntityStubSystem.hpp:68) is stored inline in a
//    128-byte Callback buffer and may run on the stub system's completion thread.
//    It must never touch redscript objects, g_rt.mu (the main thread can hold it
//    across an engine call), or anything but the engine population call and the
//    dedicated g_stub_mu below. The capture is one raw pointer (8 bytes), copied
//    by the Callback, never a reference.
//  * RegisterEntity is called from that completion thread, exactly as Codeware
//    does it (DynamicEntitySystem.cpp:256-268) and as vanilla's community/quest
//    spawning does.

// Lifecycle of one spawn (lead review, 2026-11-30): ownership follows Codeware's
// DynamicEntityState exactly. The completion callback takes the stub out of the
// token (ExtractStub, as AcquireStub does, DynamicEntityState.hpp:18-22) and the
// record owns it from then on; the engine drops its token as usual. No engine call
// is ever made while g_stub_mu is held, and the callback never frees anything:
// work the main thread must do (unregister + DeleteStub for a spawn despawned
// before it finished) is queued in g_stub_orphans and drained by the next
// main-thread call into this spawner.
enum class StubSpawnState : uint8_t {
  Requested = 0,    // CreateStub issued, callback not yet run
  Registering = 1,  // callback owns the stub and is calling RegisterEntity
  Created = 2,      // registered with the population system
};

struct StubSpawnRecord {
  RED4ext::EntityID entity_id{};
  std::string record_id;
  bool is_vehicle = false;
  StubSpawnState state = StubSpawnState::Requested;
  bool despawn_requested = false;            // despawn arrived before Created
  RED4ext::UniquePtr<RED4ext::EntityStub> stub;  // owned after the callback
};

struct StubOrphan {
  RED4ext::EntityID entity_id{};
  RED4ext::UniquePtr<RED4ext::EntityStub> stub;
  bool registered = false;  // needs RemoveEntity before DeleteStub
};

std::mutex g_stub_mu;
std::unordered_map<uint64_t, StubSpawnRecord> g_stub_records;
std::vector<StubOrphan> g_stub_orphans;
int32_t g_stub_failures = 0;

// Runs on whichever thread the stub system completes on. Never frees a stub and
// never calls the engine with g_stub_mu held.
void CompleteStubSpawn(RED4ext::EntityStubTokenPtr& token, RED4ext::IPopulationSystem* population) {
  if (!token) {
    std::lock_guard<std::mutex> lock(g_stub_mu);
    ++g_stub_failures;
    return;
  }
  const RED4ext::EntityID entity_id = token->entityID;
  const uint64_t id_hash = entity_id.hash;

  if (token->status != RED4ext::EntityStubStatus::Created) {
    char msg[256] = {};
    {
      std::lock_guard<std::mutex> lock(g_stub_mu);
      const auto it = g_stub_records.find(id_hash);
      if (it == g_stub_records.end()) {
        ++g_stub_failures;
        return;
      }
      if (!it->second.is_vehicle) {
        ++g_stub_failures;
      }
      std::snprintf(
          msg, sizeof(msg), "%s.StubSpawnFail: rec=%s id=%llu status=%u",
          it->second.is_vehicle ? "Transit" : "Garrison",
          it->second.record_id.c_str(), static_cast<unsigned long long>(id_hash),
          static_cast<unsigned>(token->status));
      g_stub_records.erase(it);
    }
    LogWarn(msg);
    return;
  }

  {
    std::lock_guard<std::mutex> lock(g_stub_mu);
    const auto it = g_stub_records.find(id_hash);
    if (it == g_stub_records.end()) {
      // No record: the world detached (NcForgetAllCharacters) while this spawn
      // was in flight. Its stub belongs to the old session, so it is released,
      // never registered or deleted through the new one.
      (void)token->ExtractStub().Release();
      return;
    }
    if (it->second.despawn_requested) {
      // Despawned before it finished: never register it; the main thread
      // deletes the stub.
      g_stub_orphans.push_back(StubOrphan{entity_id, token->ExtractStub(), false});
      g_stub_records.erase(it);
      return;
    }
    it->second.stub = token->ExtractStub();
    it->second.state = StubSpawnState::Registering;
  }

  if (population != nullptr) {
    RED4ext::PopulationEntityRegisterRequest request{};
    request.entityID = entity_id;
    // L26: always spawned. With alwaysSpawned=false the population system decides
    // when to materialise each entity: the 96-unit stub test resolved 22 of 96
    // (it resolved 96/96 with true), and garrison nodes came up late. Script owns
    // the whole lifecycle instead: every unit is despawned explicitly on
    // stream-out (deferred off screen), at once when dead, and forgotten at world
    // detach. Codeware's default is false (DynamicEntitySpec.hpp:16-17); its
    // callers that need a guaranteed spawn set it.
    request.spawnInView = true;
    request.alwaysSpawned = true;
    population->RegisterEntity(request);
  }

  std::lock_guard<std::mutex> lock(g_stub_mu);
  const auto it = g_stub_records.find(id_hash);
  if (it == g_stub_records.end()) {
    return;  // only the world-detach clear can do this
  }
  if (it->second.despawn_requested) {
    g_stub_orphans.push_back(StubOrphan{entity_id, std::move(it->second.stub), population != nullptr});
    g_stub_records.erase(it);
    return;
  }
  it->second.state = StubSpawnState::Created;
}

// Main thread only: finishes despawns that arrived while a spawn was in flight.
void DrainStubOrphans() {
  std::vector<StubOrphan> orphans;
  {
    std::lock_guard<std::mutex> lock(g_stub_mu);
    orphans.swap(g_stub_orphans);
  }
  if (orphans.empty()) {
    return;
  }
  auto* population = Red::GetGameSystem<RED4ext::IPopulationSystem>();
  auto* stub_system = Red::GetGameSystem<RED4ext::IEntityStubSystem>();
  for (auto& orphan : orphans) {
    if (orphan.registered && population != nullptr) {
      population->RemoveEntity(static_cast<uint32_t>(orphan.entity_id.hash), 0);
    }
    if (orphan.stub && stub_system != nullptr) {
      stub_system->DeleteStub(std::move(orphan.stub));
    }
  }
}

// Spawns one dynamic entity record (Character.* or Vehicle.*) at world
// position/yaw via IEntityStubSystem + IPopulationSystem (Quest priority,
// alwaysSpawned=true) — never subject to PreventionSpawnSystem's Heat-0 purge
// or 35-unit cap. Returns the typed EntityID (hash 0 on failure).
RED4ext::EntityID SpawnStubEntity(
    const char* rec,
    float x,
    float y,
    float z,
    float yaw,
    bool is_vehicle) {
  DrainStubOrphans();
  if (rec == nullptr || rec[0] == '\0') {
    return {};
  }
  auto* id_system = Red::GetGameSystem<RED4ext::IDynamicEntityIDSystem>();
  auto* stub_system = Red::GetGameSystem<RED4ext::IEntityStubSystem>();
  auto* population = Red::GetGameSystem<RED4ext::IPopulationSystem>();
  if (id_system == nullptr || stub_system == nullptr || population == nullptr) {
    if (!is_vehicle) {
      std::lock_guard<std::mutex> lock(g_stub_mu);
      ++g_stub_failures;
    } else {
      LogWarn("Transit.StubSpawnFail: missing game system for vehicle spawn");
    }
    return {};
  }

  const RED4ext::EntityID entity_id = id_system->GetNextTransientID();
  if (!entity_id.IsDefined()) {
    if (!is_vehicle) {
      std::lock_guard<std::mutex> lock(g_stub_mu);
      ++g_stub_failures;
    } else {
      LogWarn("Transit.StubSpawnFail: GetNextTransientID returned empty id for vehicle spawn");
    }
    return {};
  }

  {
    // Pre-register the id before CreateStub: the completion callback can run
    // before CreateStub returns, and it must find this entry. Never hold
    // g_stub_mu across CreateStub (the callback takes it).
    std::lock_guard<std::mutex> lock(g_stub_mu);
    StubSpawnRecord& record_state = g_stub_records[entity_id.hash];
    record_state.entity_id = entity_id;
    record_state.record_id.assign(rec);
    record_state.is_vehicle = is_vehicle;
  }

  // Yaw about +Z (world up): Quaternion(i, j, k, r) -> (0, 0, sin(yaw/2), cos(yaw/2)).
  constexpr double kPi = 3.14159265358979323846;
  const float half_yaw = static_cast<float>(yaw * 0.5 * kPi / 180.0);
  const RED4ext::TweakDBID record_id(rec);
  RED4ext::EntityStubCreateRequest request(
      entity_id,
      RED4ext::Vector4{x, y, z, 1.0f},
      RED4ext::Quaternion(0.0f, 0.0f, std::sin(half_yaw), std::cos(half_yaw)),
      record_id);

  // The returned token is dropped, as Codeware does (DynamicEntitySystem.cpp:247):
  // the callback receives its own reference and extracts the stub.
  stub_system->CreateStub(
      request,
      [population](RED4ext::EntityStubTokenPtr& token) { CompleteStubSpawn(token, population); });

  return entity_id;
}

RED4ext::EntityID NcSpawnCharacter(Red::CString record, float x, float y, float z, float yaw) {
  return SpawnStubEntity(record.c_str(), x, y, z, yaw, false);
}

RED4ext::EntityID NcSpawnVehicle(Red::CString record, float x, float y, float z, float yaw) {
  return SpawnStubEntity(record.c_str(), x, y, z, yaw, true);
}

// Removes one entity this spawner created: population unregister, then DeleteStub
// (Codeware's DespawnFromEntityState order, DynamicEntitySystem.cpp:273-284). A
// spawn still in flight is flagged and finished by DrainStubOrphans.
bool NcDespawnCharacter(RED4ext::EntityID entity_id) {
  DrainStubOrphans();
  if (!entity_id.IsDefined()) {
    return false;
  }
  RED4ext::UniquePtr<RED4ext::EntityStub> stub;
  {
    std::lock_guard<std::mutex> lock(g_stub_mu);
    const auto it = g_stub_records.find(entity_id.hash);
    if (it == g_stub_records.end()) {
      return false;
    }
    if (it->second.state != StubSpawnState::Created) {
      it->second.despawn_requested = true;
      return true;
    }
    stub = std::move(it->second.stub);
    g_stub_records.erase(it);
  }
  if (auto* population = Red::GetGameSystem<RED4ext::IPopulationSystem>(); population != nullptr) {
    population->RemoveEntity(static_cast<uint32_t>(entity_id.hash), 0);
  }
  if (auto* stub_system = Red::GetGameSystem<RED4ext::IEntityStubSystem>(); stub_system != nullptr && stub) {
    stub_system->DeleteStub(std::move(stub));
  }
  return true;
}

bool NcDespawnVehicle(RED4ext::EntityID entity_id) {
  return NcDespawnCharacter(entity_id);
}

// World detach (ScriptableSystem OnDetach, a load or quit to menu): forget every
// spawn without calling the engine. The ids are transient, so the world being
// torn down takes the entities with it and a load never re-creates them; calling
// RemoveEntity/DeleteStub while the session tears down is what Codeware avoids
// (DynamicEntitySystem::OnAfterWorldDetach only drops its own state). Stubs are
// released, not freed, for the same reason as at plugin unload. In-flight
// callbacks then find no record and queue their stub as an orphan; DrainStubOrphans
// on the next session's first call deletes those through the live stub system.
int32_t NcForgetAllCharacters() {
  std::lock_guard<std::mutex> lock(g_stub_mu);
  const int32_t count = static_cast<int32_t>(g_stub_records.size());
  for (auto& entry : g_stub_records) {
    (void)entry.second.stub.Release();
  }
  for (auto& orphan : g_stub_orphans) {
    (void)orphan.stub.Release();
  }
  g_stub_records.clear();
  g_stub_orphans.clear();
  return count;
}

int32_t NcSpawnedCharacterCount() {
  DrainStubOrphans();
  std::lock_guard<std::mutex> lock(g_stub_mu);
  int32_t count = 0;
  for (const auto& entry : g_stub_records) {
    if (!entry.second.is_vehicle &&
        entry.second.state == StubSpawnState::Created &&
        !entry.second.despawn_requested) {
      ++count;
    }
  }
  return count;
}

int32_t NcSpawnCharacterFailureCount() {
  std::lock_guard<std::mutex> lock(g_stub_mu);
  return g_stub_failures;
}

// --- 7-Pillar WorldSim, Stock Market (NCSE), News Feed & Contract Board RTTI Globals ---

int32_t NcSimGetDayIndex() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return (g_rt.session_active && g_rt.world_sim_ready) ? g_rt.world_sim_state.clock.day_index : 0;
}

int32_t NcSimGetWeekIndex() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return (g_rt.session_active && g_rt.world_sim_ready) ? g_rt.world_sim_state.clock.week_index : 0;
}

bool NcMarketIsOpen(int32_t game_seconds) {
  return neon::sim::IsStockMarketOpen(game_seconds);
}

Red::CString NcMarketGetSessionPhaseName(int32_t game_seconds) {
  return Red::CString(
      neon::sim::MarketSessionPhaseName(neon::sim::GetMarketSessionPhase(game_seconds)));
}

int32_t NcMarketGetTickerCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  return static_cast<int32_t>(g_rt.world_sim_state.market.tickers.size());
}

Red::CString NcMarketGetTickerSymbol(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || idx < 0 ||
      static_cast<size_t>(idx) >= g_rt.world_sim_state.market.tickers.size()) {
    return Red::CString("");
  }
  return Red::CString(g_rt.world_sim_state.market.tickers[static_cast<size_t>(idx)].symbol.c_str());
}

Red::CString NcMarketGetTickerName(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || idx < 0 ||
      static_cast<size_t>(idx) >= g_rt.world_sim_state.market.tickers.size()) {
    return Red::CString("");
  }
  return Red::CString(
      g_rt.world_sim_state.market.tickers[static_cast<size_t>(idx)].display_name.c_str());
}

Red::CString NcMarketGetTickerKind(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || idx < 0 ||
      static_cast<size_t>(idx) >= g_rt.world_sim_state.market.tickers.size()) {
    return Red::CString("");
  }
  return Red::CString(neon::sim::TickerKindName(
      g_rt.world_sim_state.market.tickers[static_cast<size_t>(idx)].kind));
}

float NcMarketGetTickerPrice(const Red::CString& symbol) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0.0f;
  const auto* t = neon::sim::MarketEngine::FindTickerConst(
      g_rt.world_sim_state.market, std::string(symbol.c_str()));
  return t != nullptr ? static_cast<float>(t->price) : 0.0f;
}

float NcMarketGetTickerOpenPrice(const Red::CString& symbol) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0.0f;
  const auto* t = neon::sim::MarketEngine::FindTickerConst(
      g_rt.world_sim_state.market, std::string(symbol.c_str()));
  return t != nullptr ? static_cast<float>(t->open_price) : 0.0f;
}

float NcMarketGetTickerPrevClose(const Red::CString& symbol) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0.0f;
  const auto* t = neon::sim::MarketEngine::FindTickerConst(
      g_rt.world_sim_state.market, std::string(symbol.c_str()));
  return t != nullptr ? static_cast<float>(t->prev_close) : 0.0f;
}

int32_t NcMarketGetPlayerShares(const Red::CString& symbol) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const auto* p = neon::sim::MarketEngine::FindPositionConst(
      g_rt.world_sim_state.market, neon::sim::kPlayerTraderId, std::string(symbol.c_str()));
  return p != nullptr ? p->shares : 0;
}

float NcMarketGetPlayerPortfolioValue() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) return 0.0f;
  return static_cast<float>(g_rt.world_sim->Market().ComputeTraderPortfolioValue(
      g_rt.world_sim_state.market, neon::sim::kPlayerTraderId));
}

int32_t NcNewsGetCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  return static_cast<int32_t>(g_rt.world_sim_state.market.news_feed.size());
}

// News index 0 = newest article so the PC browser website renders top-down cleanly.
const neon::sim::NewsItem* FindNewsByReverseIndexLocked(int32_t idx) {
  const auto& feed = g_rt.world_sim_state.market.news_feed;
  if (idx < 0 || static_cast<size_t>(idx) >= feed.size()) return nullptr;
  return &feed[feed.size() - 1U - static_cast<size_t>(idx)];
}

Red::CString NcNewsGetHeadline(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return Red::CString("");
  const auto* n = FindNewsByReverseIndexLocked(idx);
  return Red::CString(n != nullptr ? n->headline.c_str() : "");
}

Red::CString NcNewsGetSummary(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return Red::CString("");
  const auto* n = FindNewsByReverseIndexLocked(idx);
  return Red::CString(n != nullptr ? n->summary.c_str() : "");
}

Red::CString NcNewsGetSymbol(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return Red::CString("");
  const auto* n = FindNewsByReverseIndexLocked(idx);
  return Red::CString(n != nullptr ? n->linked_symbol.c_str() : "");
}

Red::CString NcNewsGetCategory(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return Red::CString("");
  const auto* n = FindNewsByReverseIndexLocked(idx);
  return Red::CString(n != nullptr ? neon::sim::NewsCategoryName(n->category) : "");
}

int32_t NcNewsGetShockBp(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const auto* n = FindNewsByReverseIndexLocked(idx);
  return n != nullptr ? n->shock_bp : 0;
}

int32_t NcContractGetCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  return static_cast<int32_t>(g_rt.world_sim_state.ai.contracts.size());
}

int32_t NcContractGetId(int32_t idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || idx < 0 ||
      static_cast<size_t>(idx) >= g_rt.world_sim_state.ai.contracts.size()) {
    return 0;
  }
  return g_rt.world_sim_state.ai.contracts[static_cast<size_t>(idx)].contract_id;
}

int32_t NcContractGetStatus(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return -1;
  const auto* c = neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  return c != nullptr ? static_cast<int32_t>(c->status) : -1;
}

int32_t NcContractGetChannel(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return -1;
  const auto* c = neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  return c != nullptr ? static_cast<int32_t>(c->channel) : -1;
}

Red::CString NcContractGetKind(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return Red::CString("");
  const auto* c = neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  return Red::CString(c != nullptr ? neon::sim::ContractKindName(c->kind) : "");
}

// Independent fixer behind a sponsorless gig ("" for faction contracts).
Red::CString NcContractGetFixerName(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return Red::CString("");
  const auto* c = neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  return Red::CString(c != nullptr && c->fixer_id > 0 ? neon::sim::FixerDisplayNameById(c->fixer_id) : "");
}

// Fixer gig boards identify a fixer by its board display name (the native
// FixerDisplayNameById table), so V's personal standing and abandonment
// lockout are looked up by that name.
int32_t FixerIdByDisplayNameLocked(const Red::CString& name) {
  const char* wanted = name.c_str();
  if (wanted == nullptr || wanted[0] == '\0') return 0;
  for (int32_t id = 1; id <= 8; ++id) {
    if (std::strcmp(neon::sim::FixerDisplayNameById(id), wanted) == 0) return id;
  }
  return 0;
}

int32_t NcFixerStandingByName(Red::CString name) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const int32_t id = FixerIdByDisplayNameLocked(name);
  return id > 0 ? g_rt.world_sim_state.economy.player.GetFixerStanding(id) : 0;
}

Red::CString NcFixerStandingTierByName(Red::CString name) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return Red::CString("Neutral");
  const int32_t id = FixerIdByDisplayNameLocked(name);
  return Red::CString(neon::sim::PersonalStandingTierName(
      id > 0 ? g_rt.world_sim_state.economy.player.GetFixerStanding(id) : 0));
}

// Game seconds until which the fixer refuses V after an abandoned gig (0 = none).
int32_t NcFixerLockoutUntilByName(Red::CString name) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const int32_t id = FixerIdByDisplayNameLocked(name);
  return id > 0 ? g_rt.world_sim_state.economy.player.GetFixerLockoutUntil(id) : 0;
}

Red::CString NcGetFactionCode(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return "";
  const auto* faction = g_rt.world.FindFaction(faction_id);
  return faction != nullptr ? faction->code.c_str() : "";
}

int32_t NcContractGetSponsorFactionId(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const auto* c = neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  return c != nullptr ? c->sponsor_faction_id : 0;
}

int32_t NcContractGetSponsorBlocId(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const auto* c = neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  return c != nullptr ? c->sponsor_bloc_id : 0;
}

Red::CString NcContractGetSponsorBlocName(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return Red::CString("");
  const auto* c = neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  if (c == nullptr || c->sponsor_bloc_id <= 0) return Red::CString("");
  const auto* bloc =
      neon::sim::PoliticsEngine::FindBlocConst(g_rt.world_sim_state.politics, c->sponsor_bloc_id);
  return Red::CString(bloc != nullptr ? bloc->display_name.c_str() : "");
}

int32_t NcContractGetTargetNodeId(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const auto* c = neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  return c != nullptr ? c->target_node_id : 0;
}

int64_t NcContractGetRewardEddies(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const auto* c = neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  return c != nullptr ? c->reward_eddies : 0;
}

int32_t NcContractGetDifficulty(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) return 0;
  const auto* c = neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  if (c == nullptr) return 0;
  const auto* node = g_rt.world_sim->Territory().FindNodeDef(c->target_node_id);
  return neon::sim::ContractDifficulty(*c, node != nullptr ? node->size : neon::sim::NodeSize::Small);
}

Red::CString NcContractGetTitle(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return Red::CString("");
  const auto* c = neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  if (c == nullptr) return "";
  if (c->kind == neon::sim::ContractKind::NcpdBounty) {
    return (std::string("NCPD Warrant: ") + c->bounty_target_name).c_str();
  }
  return c->title.c_str();
}

// P-06: V is enlisted in the gang an NCPD warrant targets.
bool IsOwnFactionBountyLocked(const neon::sim::DynamicContract& c) {
  return c.target_faction_id > 0 && ResolvePlayerFactionIdLocked() == c.target_faction_id;
}

Red::CString NcContractGetBriefing(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return Red::CString("");
  const auto* c = neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  if (c == nullptr) return Red::CString("");
  if (c->kind == neon::sim::ContractKind::NcpdBounty) {
    return (std::string("Neutralize ") + c->bounty_target_name +
            ". Clear the remaining crew for the bonus, or leave the area to collect the base payout.").c_str();
  }
  return Red::CString(c->briefing.c_str());
}

std::string ResolveDistrictNameForContractLocked(
    const neon::sim::DynamicContract& c,
    const neon::sim::GarrisonNodeAnchors* node,
    const neon::sim::HustleSiteDef* site) {
  if (site != nullptr && !site->district_name.empty()) {
    return site->district_name;
  }
  if (node != nullptr) {
    const int32_t st_id = g_rt.world.LookupSubTerritoryAt(node->area_pos.x, node->area_pos.y);
    const auto* st = g_rt.world.FindSubTerritory(st_id);
    if (st != nullptr) {
      const auto* dist = g_rt.world.FindDistrict(st->district_id);
      if (dist != nullptr && !dist->display_name.empty()) {
        return dist->display_name;
      }
    }
  }
  if (c.target_node_id > 0 && g_rt.world_sim != nullptr) {
    for (const auto& nd : g_rt.world_sim->Territory().Defs().nodes) {
      if (nd.node_id == c.target_node_id) {
        for (const auto& sd : g_rt.world_sim->Territory().Defs().sub_districts) {
          if (sd.sub_district_id == nd.sub_district_id) {
            const auto* dist = g_rt.world.FindDistrict(sd.district_id);
            if (dist != nullptr && !dist->display_name.empty()) {
              return dist->display_name;
            }
          }
        }
      }
    }
  }
  return "Night City";
}

neon::sim::CommsContractInput BuildCommsContractInputLocked(
    const neon::sim::DynamicContract& c, int32_t game_seconds) {
  neon::sim::CommsContractInput in;
  in.contract = &c;
  in.sim_state = &g_rt.world_sim_state;
  in.sim_defs = nullptr;
  in.target_node = c.target_node_id > 0 ? g_rt.world.FindGarrisonNode(c.target_node_id) : nullptr;
  in.bounty_site = c.target_site_id > 0 ? g_rt.world.FindHustleSite(c.target_site_id) : nullptr;
  const auto bpit = g_rt.active_bounty_plans.find(c.contract_id);
  in.bounty_plan = (bpit != g_rt.active_bounty_plans.end()) ? &bpit->second : nullptr;
  if (c.sponsor_faction_id > 0) {
    in.sponsor_faction_name = ResolveFactionNameLocked(c.sponsor_faction_id);
    in.sender_accent_rgba = ResolveFactionColorLocked(c.sponsor_faction_id);
  }
  if (c.sponsor_bloc_id > 0) {
    if (const auto* bloc = neon::sim::PoliticsEngine::FindBlocConst(
            g_rt.world_sim_state.politics, c.sponsor_bloc_id);
        bloc != nullptr) {
      in.sponsor_bloc_name = bloc->display_name;
    }
  }
  if (c.target_faction_id > 0) {
    in.target_faction_name = ResolveFactionNameLocked(c.target_faction_id);
  }
  in.district_name = ResolveDistrictNameForContractLocked(c, in.target_node, in.bounty_site);
  if (const auto* pf = neon::sim::PoliticsEngine::FindFactionConst(
          g_rt.world_sim_state.politics, c.sponsor_faction_id);
      pf != nullptr) {
    in.sponsor_is_player_corp = (pf->archetype == neon::sim::FactionArchetype::Corporation);
  }
  in.game_seconds = game_seconds;
  return in;
}

void EmitContractAcceptedCommsLocked(int32_t contract_id, int32_t game_seconds) {
  const auto* c = neon::sim::FactionAiEngine::FindContractConst(
      g_rt.world_sim_state.ai, contract_id);
  if (c == nullptr) return;
  const auto in = BuildCommsContractInputLocked(*c, game_seconds);
  (void)g_rt.comms.EmitContractAccepted(in);
}

void EmitContractOutcomeCommsLocked(
    const neon::sim::DynamicContract& c,
    bool success,
    bool discovered,
    bool abandoned,
    int64_t paid_eddies,
    int32_t game_seconds) {
  const auto in = BuildCommsContractInputLocked(c, game_seconds);
  (void)g_rt.comms.EmitContractOutcome(in, success, discovered, abandoned, paid_eddies);
}

bool NcContractAccept(int32_t contract_id, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) return false;
  neon::sim::WorldSimStepResult step_out;
  const auto res = g_rt.world_sim->AcceptContract(
      g_rt.world_sim_state, contract_id, game_seconds, step_out);
  if (!res.ok) {
    LogWarn(("NcContractAccept rejected: " + res.error).c_str());
    return false;
  }
  std::string err;
  if (g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err) <= 0) {
    LogError(("NcContractAccept commit failed: " + err).c_str());
    return false;
  }
  EmitContractAcceptedCommsLocked(contract_id, game_seconds);
  return true;
}

// Contract runner: V finished an accepted contract in the world. Returns the eddies the
// caller credits to V's wallet (0 for a failed objective, -1 if rejected); the sim keeps no pending copy, and
// a contract that is no longer Accepted is rejected, so a repeat call never pays twice. The
// change applies only once it is saved.
int64_t NcContractComplete(
    int32_t contract_id, bool succeeded, bool discovered, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) return -1;
  const auto* pre =
      neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  const std::optional<neon::sim::DynamicContract> pre_copy =
      pre != nullptr ? std::optional<neon::sim::DynamicContract>(*pre) : std::nullopt;
  auto next = g_rt.world_sim_state;
  neon::sim::WorldSimStepResult step_out;
  const auto res = neon::sim::CompleteContractInWorld(
      *g_rt.world_sim, next, contract_id, succeeded, discovered, game_seconds, step_out);
  if (!res.ok) {
    LogWarn(("NcContractComplete rejected: " + res.error).c_str());
    return -1;
  }
  std::string err;
  if (g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, next, err) <= 0) {
    LogError(("NcContractComplete commit failed: " + err).c_str());
    return -1;
  }
  g_rt.world_sim_state = std::move(next);
  if (pre_copy.has_value()) {
    EmitContractOutcomeCommsLocked(*pre_copy, succeeded, discovered, false, res.wallet_eddies, game_seconds);
  }
  return res.wallet_eddies;
}

Red::CString NcContractAbandon(int32_t contract_id, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) {
    return Red::CString("The contract board is unavailable.");
  }
  const auto* pre =
      neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  const int32_t linked_battle_id = pre != nullptr ? pre->linked_battle_id : 0;
  const std::optional<neon::sim::DynamicContract> pre_copy =
      pre != nullptr ? std::optional<neon::sim::DynamicContract>(*pre) : std::nullopt;

  auto next = g_rt.world_sim_state;
  const auto res = g_rt.world_sim->AbandonContract(next, contract_id, game_seconds);
  if (!res.ok) {
    LogWarn(("NcContractAbandon rejected: " + res.error).c_str());
    return Red::CString(res.error.c_str());
  }
  std::string err;
  if (g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, next, err) <= 0) {
    LogError(("NcContractAbandon commit failed: " + err).c_str());
    return Red::CString("Contract abandonment could not be saved.");
  }
  g_rt.world_sim_state = std::move(next);
  if (linked_battle_id > 0 && g_rt.pending_player_raid.battle_id == linked_battle_id) {
    g_rt.pending_player_raid = PendingPlayerRaid{};
  }
  if (pre_copy.has_value()) {
    EmitContractOutcomeCommsLocked(*pre_copy, false, false, true, 0, game_seconds);
  }
  return Red::CString(res.message.c_str());
}

int64_t NcSimGetFactionEddies(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const auto* ef = neon::sim::EconomyEngine::FindFactionConst(g_rt.world_sim_state.economy, faction_id);
  return ef != nullptr ? ef->eddies : 0;
}

float NcSimGetFactionInfluence(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0.0f;
  const auto* pf = neon::sim::PoliticsEngine::FindFactionConst(g_rt.world_sim_state.politics, faction_id);
  return pf != nullptr ? static_cast<float>(pf->political_influence) : 0.0f;
}

float NcSimGetFactionIntel(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0.0f;
  const auto* ef = neon::sim::EconomyEngine::FindFactionConst(g_rt.world_sim_state.economy, faction_id);
  return ef != nullptr ? static_cast<float>(ef->intel) : 0.0f;
}

int32_t NcSimGetFactionManpower(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const auto* ef = neon::sim::EconomyEngine::FindFactionConst(g_rt.world_sim_state.economy, faction_id);
  return ef != nullptr ? ef->active_manpower : 0;
}

int32_t NcSimGetNodeController(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const auto* tn = neon::sim::TerritoryEngine::FindNodeConst(g_rt.world_sim_state.territory, node_id);
  return tn != nullptr ? tn->controller_faction_id : 0;
}

int32_t NcSimGetNodeTitle(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const auto* tn = neon::sim::TerritoryEngine::FindNodeConst(g_rt.world_sim_state.territory, node_id);
  return tn != nullptr ? tn->title_faction_id : 0;
}

float NcSimGetNodeLoyalty(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0.0f;
  const auto* en = neon::sim::EconomyEngine::FindNodeConst(g_rt.world_sim_state.economy, node_id);
  return en != nullptr ? static_cast<float>(en->loyalty) : 0.0f;
}

Red::CString NcSimGetCityMayorParty() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return Red::CString("");
  if (g_rt.world_sim_state.politics.city_hall.mayor_vacant) return Red::CString("vacant");
  return Red::CString(
      neon::sim::CityPartyName(g_rt.world_sim_state.politics.city_hall.seated_party));
}

int32_t NcSimGetDaysUntilElection() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  return g_rt.world_sim_state.politics.city_hall.days_until_next_election;
}

int64_t NcSimGetPlayerPendingPayout() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  return g_rt.world_sim_state.economy.player.pending_wallet_payout;
}

int64_t NcSimDrainPlayerPendingPayout() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const int64_t payout = g_rt.world_sim_state.economy.player.pending_wallet_payout;
  if (payout <= 0) return 0;
  g_rt.world_sim_state.economy.player.pending_wallet_payout = 0;
  std::string err;
  if (g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err) <= 0) {
    g_rt.world_sim_state.economy.player.pending_wallet_payout = payout;
    LogError(("NcSimDrainPlayerPendingPayout commit failed: " + err).c_str());
    return 0;
  }
  return payout;
}

bool NcSimSetPlayerEmployment(int32_t faction_id, int32_t rank) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) return false;
  if (rank < 0 || rank > 4) return false;
  g_rt.world_sim->Economy().SetPlayerEmployment(
      g_rt.world_sim_state.economy, faction_id, static_cast<neon::sim::PlayerRank>(rank));
  std::string err;
  return g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err) > 0;
}

int32_t NcSimFileNodeClaim(int32_t faction_id, int32_t node_id, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) return -1;
  const auto res = g_rt.world_sim->FileNodeClaim(
      g_rt.world_sim_state, faction_id, node_id, game_seconds);
  if (!res.ok) return -1;
  std::string err;
  (void)g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err);
  return res.approved ? 1 : 0;
}

int32_t NcSimLaunchNodeAssault(
    int32_t attacker_faction_id, int32_t target_node_id, int32_t requested_troops, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) return 0;
  const auto* pf = neon::sim::PoliticsEngine::FindFactionConst(
      g_rt.world_sim_state.politics, attacker_faction_id);
  if (pf == nullptr || pf->leading_bloc_id <= 0) return 0;
  neon::sim::WorldSimStepResult step_out;
  const auto res = g_rt.world_sim->LaunchNodeAssault(
      g_rt.world_sim_state, attacker_faction_id, pf->leading_bloc_id, target_node_id,
      requested_troops, game_seconds, step_out);
  if (!res.ok) return 0;
  std::string err;
  (void)g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err);
  return res.battle_id;
}

// QC raid test (lead): launch a sim battle at a node from the first faction the
// sim allows to attack it, so the test never hard-codes an attacker the
// territory rules refuse (adjacency, pacts, landless size). Skips the node's
// controller and the player's faction. A refused try changes no state (both
// checks run before troops are committed). Each refusal and the pick are logged.
int32_t ResolvePlayerFactionIdLocked();

int32_t NcSimLaunchQcNodeAssault(int32_t target_node_id, int32_t requested_troops, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) {
    LogInfo("Assault.QcLaunch: failed reason=world_sim_not_ready");
    return 0;
  }
  const int32_t player_faction = ResolvePlayerFactionIdLocked();
  int32_t controller = 0;
  for (const auto& n : g_rt.world_sim_state.territory.nodes) {
    if (n.node_id == target_node_id) controller = n.controller_faction_id;
  }
  std::string refused;
  for (const auto& f : g_rt.world_sim_state.politics.factions) {
    if (f.faction_id <= 0 || f.faction_id == controller || f.faction_id == player_faction) continue;
    if (f.leading_bloc_id <= 0) continue;
    neon::sim::WorldSimStepResult step_out;
    const auto res = g_rt.world_sim->LaunchNodeAssault(
        g_rt.world_sim_state, f.faction_id, f.leading_bloc_id, target_node_id, requested_troops,
        game_seconds, step_out);
    if (!res.ok) {
      refused += " " + std::to_string(f.faction_id) + ":" + res.error;
      continue;
    }
    std::string err;
    (void)g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err);
    const std::string line = "Assault.QcLaunch: node=" + std::to_string(target_node_id) +
                             " controller=" + std::to_string(controller) +
                             " attacker=" + std::to_string(f.faction_id) +
                             " battle=" + std::to_string(res.battle_id) + " refused=[" + refused + " ]";
    LogInfo(line.c_str());
    return res.battle_id;
  }
  const std::string line = "Assault.QcLaunch: failed node=" + std::to_string(target_node_id) +
                           " controller=" + std::to_string(controller) + " refused=[" + refused + " ]";
  LogInfo(line.c_str());
  return 0;
}

// Map/sim bridge: 123-Node Pins, Bounded Voronoi Polygons, Homography & Inspector

constexpr std::array<neon::sim::Vec2d, 4> kMapAnchorWorldCoords = {{
    {-2200.0, -2000.0},
    {1800.0, -2000.0},
    {1800.0, 2200.0},
    {-2200.0, 2200.0},
}};

int32_t ResolvePlayerFactionIdLocked() {
  return g_rt.world_sim_ready ? g_rt.world_sim_state.economy.player.faction_id : 0;
}

const neon::sim::GarrisonNodeAnchors* FindGarrisonNodeLocked(int32_t node_id) {
  for (const auto& g : g_rt.world.GarrisonNodes()) {
    if (g.node_id == node_id) return &g;
  }
  return nullptr;
}

const neon::sim::OffscreenBattle* FindActiveBattleForNodeLocked(int32_t node_id) {
  if (!g_rt.world_sim_ready) return nullptr;
  for (const auto& b : g_rt.world_sim_state.military.battles) {
    if (b.target_node_id == node_id && b.status == neon::sim::BattleStatus::Active) {
      return &b;
    }
  }
  return nullptr;
}

int32_t CountActiveContractsForNodeLocked(int32_t node_id) {
  if (!g_rt.world_sim_ready) return 0;
  int32_t n = 0;
  for (const auto& c : g_rt.world_sim_state.ai.contracts) {
    if (c.target_node_id == node_id &&
        (c.status == neon::sim::ContractStatus::Offered ||
         c.status == neon::sim::ContractStatus::Accepted)) {
      ++n;
    }
  }
  return n;
}

int32_t CountActiveCovertOpsForNodeLocked(int32_t node_id) {
  if (!g_rt.world_sim_ready) return 0;
  int32_t n = 0;
  for (const auto& op : g_rt.world_sim_state.espionage.ops) {
    if (op.target_node_id == node_id && op.status == neon::sim::CovertOpStatus::Active) {
      ++n;
    }
  }
  for (const auto& wt : g_rt.world_sim_state.espionage.wiretaps) {
    if (wt.node_id == node_id && wt.active) {
      ++n;
    }
  }
  return n;
}

int32_t ResolveNodeControllerLocked(int32_t node_id) {
  if (g_rt.world_sim_ready) {
    if (const auto* tn = neon::sim::TerritoryEngine::FindNodeConst(g_rt.world_sim_state.territory, node_id);
        tn != nullptr) {
      return tn->controller_faction_id;
    }
  }
  if (const auto* g = FindGarrisonNodeLocked(node_id); g != nullptr) {
    return g->initial_faction_id;
  }
  return 0;
}

const char* NodeSizeLabel(neon::sim::NodeSize s) {
  switch (s) {
    case neon::sim::NodeSize::Small: return "Small";
    case neon::sim::NodeSize::Medium: return "Medium";
    case neon::sim::NodeSize::Large: return "Large";
    case neon::sim::NodeSize::VeryLarge: return "Very Large";
  }
  return "Small";
}

const char* NodeTypeLabel(neon::sim::NodeType t) {
  switch (t) {
    case neon::sim::NodeType::Economy: return "Economy";
    case neon::sim::NodeType::Military: return "Military";
    case neon::sim::NodeType::Tech: return "Tech";
    case neon::sim::NodeType::Espionage: return "Espionage";
  }
  return "Economy";
}

void NcMapClearNodePins() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.map_node_pins.clear();
  g_rt.map_anchor_pins.clear();
  g_rt.map_anchor_valid.fill(false);
  g_rt.map_homography.valid = false;
  g_rt.map_projected_polys.clear();
}

void NcMapBindNodePin(uint64_t mappin_id, int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (mappin_id != 0 && node_id > 0) {
    g_rt.map_node_pins[mappin_id] = node_id;
  }
}

int32_t NcMapLookupNodePin(uint64_t mappin_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto it = g_rt.map_node_pins.find(mappin_id);
  return it != g_rt.map_node_pins.end() ? it->second : 0;
}

void NcMapBindAnchorPin(uint64_t mappin_id, int32_t anchor_idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (mappin_id != 0 && anchor_idx >= 0 && anchor_idx < 4) {
    g_rt.map_anchor_pins[mappin_id] = anchor_idx;
  }
}

int32_t NcMapLookupAnchorPin(uint64_t mappin_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto it = g_rt.map_anchor_pins.find(mappin_id);
  return it != g_rt.map_anchor_pins.end() ? it->second : -1;
}

float NcMapGetAnchorWorldX(int32_t anchor_idx) {
  if (anchor_idx < 0 || anchor_idx >= 4) return 0.0f;
  return static_cast<float>(kMapAnchorWorldCoords[static_cast<size_t>(anchor_idx)].x);
}

float NcMapGetAnchorWorldY(int32_t anchor_idx) {
  if (anchor_idx < 0 || anchor_idx >= 4) return 0.0f;
  return static_cast<float>(kMapAnchorWorldCoords[static_cast<size_t>(anchor_idx)].y);
}

int32_t NcMapGetNodeCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0;
  return static_cast<int32_t>(g_rt.world.GarrisonNodes().size());
}

int32_t NcMapGetNodeIdByIndex(int32_t index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0;
  const auto& gnodes = g_rt.world.GarrisonNodes();
  if (index < 0 || static_cast<size_t>(index) >= gnodes.size()) return 0;
  return gnodes[static_cast<size_t>(index)].node_id;
}

void NcMapSetAnchorScreen(int32_t anchor_idx, float sx, float sy) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (anchor_idx < 0 || anchor_idx >= 4) return;
  if (!std::isfinite(sx) || !std::isfinite(sy)) return;
  g_rt.map_anchor_screen[static_cast<size_t>(anchor_idx)] = neon::sim::Vec2d{sx, sy};
  g_rt.map_anchor_valid[static_cast<size_t>(anchor_idx)] = true;
}

bool NcMapUpdateHomography() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return false;
  for (int i = 0; i < 4; ++i) {
    if (!g_rt.map_anchor_valid[static_cast<size_t>(i)]) {
      g_rt.map_homography.valid = false;
      return false;
    }
  }
  g_rt.map_homography = neon::sim::SolveHomography4Pt(kMapAnchorWorldCoords, g_rt.map_anchor_screen);
  if (!g_rt.map_homography.valid) {
    return false;
  }
  for (const auto& poly : g_rt.map_node_polygons) {
    auto& dst = g_rt.map_projected_polys[poly.node_id];
    dst.clear();
    dst.reserve(poly.world_verts.size());
    bool ok = true;
    for (const auto& wv : poly.world_verts) {
      double sx = 0.0, sy = 0.0;
      if (!g_rt.map_homography.Project(wv.x, wv.y, sx, sy)) {
        ok = false;
        break;
      }
      dst.push_back(neon::sim::Vec2d{sx, sy});
    }
    if (!ok) {
      dst.clear();
    }
  }
  return true;
}

int32_t NcMapGetNodePolyVertCount(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.map_homography.valid) return 0;
  const auto it = g_rt.map_projected_polys.find(node_id);
  return it != g_rt.map_projected_polys.end() ? static_cast<int32_t>(it->second.size()) : 0;
}

float NcMapGetNodePolyVertX(int32_t node_id, int32_t vert_idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto it = g_rt.map_projected_polys.find(node_id);
  if (it == g_rt.map_projected_polys.end() || vert_idx < 0 ||
      static_cast<size_t>(vert_idx) >= it->second.size()) {
    return 0.0f;
  }
  return static_cast<float>(it->second[static_cast<size_t>(vert_idx)].x);
}

float NcMapGetNodePolyVertY(int32_t node_id, int32_t vert_idx) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto it = g_rt.map_projected_polys.find(node_id);
  if (it == g_rt.map_projected_polys.end() || vert_idx < 0 ||
      static_cast<size_t>(vert_idx) >= it->second.size()) {
    return 0.0f;
  }
  return static_cast<float>(it->second[static_cast<size_t>(vert_idx)].y);
}

// Map/sim bridge: stable node identity, independent of battle/contract flags.
RED4ext::CString NcMapGetNodeIconPart(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return "na_node_economy";
  const auto* node = FindGarrisonNodeLocked(node_id);
  if (node == nullptr) return "na_node_economy";
  if (node->is_logistics) return "na_node_logistics";
  switch (node->type) {
    case neon::sim::NodeType::Military: return "na_node_military";
    case neon::sim::NodeType::Espionage: return "na_node_espionage";
    case neon::sim::NodeType::Tech: return "na_node_tech";
    default: return "na_node_economy";
  }
}

uint32_t NcMapGetNodeFlags(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0;
  const auto* g = FindGarrisonNodeLocked(node_id);
  if (g == nullptr) return 0;

  uint32_t flags = 0;
  if (g->is_hq) flags |= (1U << 0U);
  if (g->is_logistics) flags |= (1U << 1U);
  if (g->is_meeting_spot || g->type == neon::sim::NodeType::Espionage) flags |= (1U << 2U);
  if (FindActiveBattleForNodeLocked(node_id) != nullptr) flags |= (1U << 3U);

  const int32_t controller = ResolveNodeControllerLocked(node_id);
  int32_t title = controller;
  if (g_rt.world_sim_ready) {
    if (const auto* tn = neon::sim::TerritoryEngine::FindNodeConst(g_rt.world_sim_state.territory, node_id);
        tn != nullptr) {
      title = tn->title_faction_id;
    }
  }
  if (title != controller || title <= 0) flags |= (1U << 4U);
  if (CountActiveContractsForNodeLocked(node_id) > 0) flags |= (1U << 5U);
  if (CountActiveCovertOpsForNodeLocked(node_id) > 0) flags |= (1U << 6U);
  const int32_t player_fac = ResolvePlayerFactionIdLocked();
  if (player_fac > 0 && controller == player_fac) flags |= (1U << 7U);
  return flags;
}

void NcMapSetVisualMode(int32_t mode) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.map_visual_mode = (mode >= 0 && mode <= 2) ? mode : 0;
}

int32_t NcMapGetVisualMode() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.map_visual_mode;
}

uint32_t NcMapGetNodeModeColorRgba(int32_t node_id, int32_t mode) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0xAAAAAAFFU;
  const int32_t effective_mode = (mode < 0) ? g_rt.map_visual_mode : mode;
  const int32_t controller = ResolveNodeControllerLocked(node_id);
  const uint32_t fac_rgba = ResolveFactionColorLocked(controller);
  double loyalty = 80.0;
  bool is_untitled = false;
  if (g_rt.world_sim_ready) {
    if (const auto* en = neon::sim::EconomyEngine::FindNodeConst(g_rt.world_sim_state.economy, node_id);
        en != nullptr) {
      loyalty = en->loyalty;
    }
    if (const auto* tn = neon::sim::TerritoryEngine::FindNodeConst(g_rt.world_sim_state.territory, node_id);
        tn != nullptr) {
      is_untitled = (tn->title_faction_id != tn->controller_faction_id);
    }
  }
  const bool has_battle = FindActiveBattleForNodeLocked(node_id) != nullptr;
  const bool has_contract = CountActiveContractsForNodeLocked(node_id) > 0;
  const bool has_op = CountActiveCovertOpsForNodeLocked(node_id) > 0;
  const auto visual_mode = (effective_mode >= 0 && effective_mode <= 2)
      ? static_cast<neon::sim::MapVisualMode>(effective_mode)
      : neon::sim::MapVisualMode::Territory;
  return neon::sim::ComputeMapModeColorRgba(
      visual_mode, fac_rgba, loyalty, has_contract, has_op, has_battle, is_untitled);
}

Red::CString NcMapGetNodeTooltipTitle(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return Red::CString("");
  const auto* g = FindGarrisonNodeLocked(node_id);
  if (g == nullptr) return Red::CString("");
  std::string title = g->display_name;
  if (g->is_hq) title += " [HQ]";
  return Red::CString(title.c_str());
}

Red::CString NcMapGetNodeTooltipDesc(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return Red::CString("");
  const auto* g = FindGarrisonNodeLocked(node_id);
  if (g == nullptr) return Red::CString("");
  const int32_t controller = ResolveNodeControllerLocked(node_id);
  std::string out = "Controller: " + ResolveFactionNameLocked(controller);
  out += " | ";
  out += NodeSizeLabel(g->size);
  out += " ";
  out += NodeTypeLabel(g->type);
  if (g_rt.world_sim_ready) {
    if (const auto* en = neon::sim::EconomyEngine::FindNodeConst(g_rt.world_sim_state.economy, node_id);
        en != nullptr) {
      char buf[96];
      std::snprintf(
          buf, sizeof(buf), "\nLoyalty: %.0f%% | Garrison: %.0f%%",
          en->loyalty, en->garrison_strength * 100.0);
      out += buf;
    }
  }
  if (FindActiveBattleForNodeLocked(node_id) != nullptr) {
    out += "\n[ACTIVE BATTLE — Click to inspect]";
  } else {
    out += "\nClick pin to open Tactical Inspector";
  }
  return Red::CString(out.c_str());
}

Red::CString NcMapGetNodeInspectorBody(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return Red::CString("World not loaded.");
  const auto* g = FindGarrisonNodeLocked(node_id);
  if (g == nullptr) return Red::CString("Unknown territory node.");

  const int32_t controller = ResolveNodeControllerLocked(node_id);
  int32_t title_fac = 0;
  double strength = 1.0;
  double heat = 0.0;
  double loyalty = 80.0;
  int64_t loyalty_spend = 0;
  int32_t disruption_h = 0;
  int32_t revolt_h = 0;
  int32_t neighbor_count = 0;

  if (g_rt.world_sim_ready && g_rt.world_sim != nullptr) {
    if (const auto* tn = neon::sim::TerritoryEngine::FindNodeConst(g_rt.world_sim_state.territory, node_id);
        tn != nullptr) {
      title_fac = tn->title_faction_id;
      strength = tn->strength;
      heat = tn->heat;
      revolt_h = tn->revolt_hours_remaining;
    }
    if (const auto* en = neon::sim::EconomyEngine::FindNodeConst(g_rt.world_sim_state.economy, node_id);
        en != nullptr) {
      loyalty = en->loyalty;
      loyalty_spend = en->loyalty_spending_eddies;
      disruption_h = en->disruption_hours;
    }
    neighbor_count = static_cast<int32_t>(g_rt.world_sim->Territory().Neighbors(node_id).size());
  }

  std::string tags;
  if (g->is_hq) tags += "HQ ";
  if (g->is_logistics) tags += "LOGISTICS ";
  if (g->is_meeting_spot) tags += "MEETING ";
  if (tags.empty()) tags = "Standard";

  const int32_t influence = neon::sim::ComputeNodeInfluence(g->size, g->is_hq);
  const int32_t contracts = CountActiveContractsForNodeLocked(node_id);
  const int32_t ops = CountActiveCovertOpsForNodeLocked(node_id);
  const auto* battle = FindActiveBattleForNodeLocked(node_id);

  std::string out;
  out.reserve(512);
  out += "CONTROLLER: " + ResolveFactionNameLocked(controller) + "\n";
  out += "LEGAL TITLE: " + (title_fac > 0 ? ResolveFactionNameLocked(title_fac) : std::string("Untitled")) + "\n";
  char buf[256];
  std::snprintf(
      buf, sizeof(buf),
      "CLASS: %s %s (Influence %d)\n"
      "TAGS: %s\n"
      "GARRISON: %.0f%% | HEAT: %.0f | LINKS: %d\n"
      "LOYALTY: %.0f%% (Spend: %lld E$/day)\n",
      NodeSizeLabel(g->size), NodeTypeLabel(g->type), influence,
      tags.c_str(),
      strength * 100.0, heat, neighbor_count,
      loyalty, static_cast<long long>(loyalty_spend));
  out += buf;

  if (disruption_h > 0 || revolt_h > 0) {
    std::snprintf(buf, sizeof(buf), "ALERT: Disruption %dh | Revolt %dh\n", disruption_h, revolt_h);
    out += buf;
  }
  if (battle != nullptr) {
    std::snprintf(
        buf, sizeof(buf),
        "ACTIVE BATTLE #%d: %s (%d) vs %s (%d)\n",
        battle->battle_id,
        ResolveFactionNameLocked(battle->attacker_faction_id).c_str(), battle->attacker_troops,
        ResolveFactionNameLocked(battle->defender_faction_id).c_str(), battle->defender_troops);
    out += buf;
  }
  if (contracts > 0 || ops > 0) {
    std::snprintf(buf, sizeof(buf), "ACTIVITY: %d Contract(s) | %d Covert Op(s)\n", contracts, ops);
    out += buf;
  }

  // Show City Hall Claim cost/odds when player controls an untitled node.
  const int32_t pfac = ResolvePlayerFactionIdLocked();
  if (pfac > 0 && g_rt.world_sim_ready && g_rt.world_sim != nullptr) {
    const int size_idx = std::clamp(static_cast<int>(g->size), 0, 3);
    const double pi_cost = g_rt.world_sim->Politics().Defs().tunables.filing_influence_cost[static_cast<size_t>(size_idx)];
    double pi_have = 0.0;
    if (const auto* pf = neon::sim::PoliticsEngine::FindFactionConst(g_rt.world_sim_state.politics, pfac);
        pf != nullptr) {
      pi_have = pf->political_influence;
    }
    if (controller == pfac && title_fac != pfac && pfac != neon::sim::kTerritoryScavFactionId) {
      std::snprintf(
          buf, sizeof(buf), "CITY HALL CLAIM: Cost %.0f PI (Have %.0f PI)\n", pi_cost, pi_have);
      out += buf;
    }
  } else {
    out += "PLAYER STATUS: Freelance (Join or found a faction to issue orders)\n";
  }

  return Red::CString(out.c_str());
}

uint32_t NcMapGetNodeActionMask(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) return 0;
  const auto* g = FindGarrisonNodeLocked(node_id);
  if (g == nullptr) return 0;
  const int32_t pfac = ResolvePlayerFactionIdLocked();
  if (pfac <= 0) return 0;

  const int32_t controller = ResolveNodeControllerLocked(node_id);
  int32_t title_fac = 0;
  if (const auto* tn = neon::sim::TerritoryEngine::FindNodeConst(g_rt.world_sim_state.territory, node_id);
      tn != nullptr) {
    title_fac = tn->title_faction_id;
  }
  const auto* battle = FindActiveBattleForNodeLocked(node_id);

  uint32_t mask = 0;
  if (battle != nullptr &&
      (battle->attacker_faction_id == pfac || battle->defender_faction_id == pfac)) {
    mask |= (1U << 1U); // CanJoinBattle
  } else if (controller != pfac) {
    const auto tctx = g_rt.world_sim->BuildTerritoryContext(g_rt.world_sim_state);
    const auto chk = g_rt.world_sim->Territory().CanAttackNode(
        g_rt.world_sim_state.territory, pfac, node_id, tctx);
    if (chk.Allowed()) {
      mask |= (1U << 0U); // CanLaunchAssault
    }
  }
  if (controller == pfac && title_fac != pfac && pfac != neon::sim::kTerritoryScavFactionId) {
    mask |= (1U << 2U); // CanFileClaim
  }
  if (controller != pfac && controller > 0) {
    if (g->is_meeting_spot || g->type == neon::sim::NodeType::Espionage) {
      mask |= (1U << 3U); // CanCovertWiretap
    }
    mask |= (1U << 4U);   // CanCovertSabotage
    mask |= (1U << 5U);   // CanCovertUnrest
  }
  if (controller == pfac) {
    mask |= (1U << 6U);   // CanAdjustLoyalty
  }
  return mask;
}

int32_t NcMapGetPlayerFactionId() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return ResolvePlayerFactionIdLocked();
}

Red::CString NcMapActionAssault(int32_t node_id, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) {
    return Red::CString("WorldSim not active.");
  }
  const int32_t pfac = ResolvePlayerFactionIdLocked();
  if (pfac <= 0) return Red::CString("Join or found a faction first.");
  if (const auto* b = FindActiveBattleForNodeLocked(node_id); b != nullptr) {
    // Milestone #3: joining the player's own assault summons its raid convoy.
    if (b->attacker_faction_id == pfac && QueuePlayerRaidLocked(b->battle_id)) {
      return Red::CString("Raid convoy dispatched — close the map to meet your squad.");
    }
    return Red::CString("Battle already active — travel to node to join!");
  }
  const auto* pf = neon::sim::PoliticsEngine::FindFactionConst(g_rt.world_sim_state.politics, pfac);
  const int32_t bloc_id = (pf != nullptr && pf->leading_bloc_id > 0) ? pf->leading_bloc_id : 1;
  neon::sim::WorldSimStepResult step_out;
  const auto res = g_rt.world_sim->LaunchNodeAssault(
      g_rt.world_sim_state, pfac, bloc_id, node_id, 12, game_seconds, step_out, true);
  if (!res.ok) {
    return Red::CString(("Assault blocked: " + res.error).c_str());
  }
  std::string err;
  (void)g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err);
  char buf[160];
  if (QueuePlayerRaidLocked(res.battle_id)) {
    std::snprintf(
        buf, sizeof(buf),
        "Assault launched! Battle #%d active. Raid convoy inbound — close the map to ride.",
        res.battle_id);
  } else {
    std::snprintf(buf, sizeof(buf), "Assault launched! Battle #%d active.", res.battle_id);
  }
  return Red::CString(buf);
}

Red::CString NcMapActionFileClaim(int32_t node_id, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) {
    return Red::CString("WorldSim not active.");
  }
  const int32_t pfac = ResolvePlayerFactionIdLocked();
  if (pfac <= 0) return Red::CString("Join or found a faction first.");
  const auto res = g_rt.world_sim->FileNodeClaim(g_rt.world_sim_state, pfac, node_id, game_seconds);
  if (!res.ok) {
    return Red::CString(("Claim blocked: " + res.error).c_str());
  }
  std::string err;
  (void)g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err);
  return Red::CString(
      res.approved ? "City Hall APPROVED claim! Coring underway."
                   : "City Hall REJECTED claim — retry after 06:00 tomorrow.");
}

// Covert op tiers 0..2 hire a contractor; tier 3 is SELF (V): V runs the op in Night City for
// intel only, with no contractor fee (PreviewOpOdds charges in-world ops 0 E$).
constexpr int32_t kHubSelfOpTier = 3;

Red::CString NcMapActionCovertOp(
    int32_t node_id, int32_t op_kind, int32_t tier, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) {
    return Red::CString("WorldSim not active.");
  }
  const int32_t pfac = ResolvePlayerFactionIdLocked();
  if (pfac <= 0) return Red::CString("Join or found a faction first.");
  const int32_t target_fac = ResolveNodeControllerLocked(node_id);
  if (target_fac <= 0 || target_fac == pfac) {
    return Red::CString("Covert ops require a rival-controlled node.");
  }
  using Kind = neon::sim::CovertOpKind;
  const auto kind = static_cast<Kind>(op_kind);
  if (kind != Kind::Wiretap && kind != Kind::SabotageNode && kind != Kind::FomentUnrest &&
      kind != Kind::ReconSweep && kind != Kind::EliminateInformant) {
    return Red::CString("Unsupported covert operation kind.");
  }
  neon::sim::CovertOpRequest req;
  req.kind = kind;
  req.sponsor_faction_id = pfac;
  req.target_faction_id = target_fac;
  req.target_node_id = node_id;
  req.in_world_player_contract = tier == kHubSelfOpTier;
  req.contractor_tier = req.in_world_player_contract
                            ? neon::sim::ContractorTier::Street
                            : static_cast<neon::sim::ContractorTier>(std::clamp(tier, 0, 2));
  neon::sim::WorldSimStepResult step_out;
  const auto res = g_rt.world_sim->LaunchCovertOp(g_rt.world_sim_state, req, game_seconds, step_out);
  if (!res.ok) {
    return Red::CString(("Op blocked: " + res.error).c_str());
  }
  std::string err;
  (void)g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err);
  char buf[128];
  std::snprintf(buf, sizeof(buf), "Covert op #%d launched (cost %.0f Intel, %lld E$).",
                res.op_id, res.intel_cost, static_cast<long long>(res.eddies_cost));
  return Red::CString(buf);
}

Red::CString NcMapActionAdjustLoyalty(int32_t node_id, int32_t delta_eddies) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) {
    return Red::CString("WorldSim not active.");
  }
  const int32_t pfac = ResolvePlayerFactionIdLocked();
  if (pfac <= 0 || ResolveNodeControllerLocked(node_id) != pfac) {
    return Red::CString("Only controllable on player-owned nodes.");
  }
  const auto* en = neon::sim::EconomyEngine::FindNodeConst(g_rt.world_sim_state.economy, node_id);
  const int64_t cur = en != nullptr ? en->loyalty_spending_eddies : 0;
  const int64_t next = std::max<int64_t>(0, cur + static_cast<int64_t>(delta_eddies));
  if (!g_rt.world_sim->Economy().SetNodeLoyaltySpending(g_rt.world_sim_state.economy, node_id, next)) {
    return Red::CString("Failed to update loyalty spending.");
  }
  std::string err;
  (void)g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err);
  char buf[96];
  std::snprintf(buf, sizeof(buf), "Loyalty budget set to %lld E$/day.", static_cast<long long>(next));
  return Red::CString(buf);
}

// Map/sim bridge: C6 Faction-Exclusive 3-Tier Special Tech Tree RTTI bindings
const neon::sim::SpecialTechDefs& ResolveSpecialTechDefsLocked() {
  if (g_rt.world_sim != nullptr) {
    return g_rt.world_sim->Economy().SpecialTech();
  }
  return g_rt.world.SpecialTechDefs();
}

Red::CString NcSpecialTechGetTrackCode(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return Red::CString("");
  if (g_rt.session_active && g_rt.world_sim_ready) {
    if (const auto* ef = neon::sim::EconomyEngine::FindFactionConst(
            g_rt.world_sim_state.economy, faction_id);
        ef != nullptr) {
      return Red::CString(ef->special_track_code.c_str());
    }
  }
  const auto* tr = neon::sim::FindSpecialTrackForFaction(ResolveSpecialTechDefsLocked(), faction_id);
  return Red::CString(tr != nullptr ? tr->track_code.c_str() : "");
}

Red::CString NcSpecialTechGetTrackName(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return Red::CString("");
  const auto& defs = ResolveSpecialTechDefsLocked();
  const neon::sim::SpecialTechTrackDef* tr = nullptr;
  if (g_rt.session_active && g_rt.world_sim_ready) {
    if (const auto* ef = neon::sim::EconomyEngine::FindFactionConst(
            g_rt.world_sim_state.economy, faction_id);
        ef != nullptr && !ef->special_track_code.empty()) {
      tr = neon::sim::FindSpecialTrackByCode(defs, ef->special_track_code);
    }
  }
  if (tr == nullptr) {
    tr = neon::sim::FindSpecialTrackForFaction(defs, faction_id);
  }
  return Red::CString(tr != nullptr ? tr->display_name.c_str() : "");
}

int32_t NcSpecialTechGetUnlockedTier(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const auto* ef = neon::sim::EconomyEngine::FindFactionConst(g_rt.world_sim_state.economy, faction_id);
  return ef != nullptr ? ef->special_tech_tier : 0;
}

int32_t NcSpecialTechGetFundedTier(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0;
  const auto* ef = neon::sim::EconomyEngine::FindFactionConst(g_rt.world_sim_state.economy, faction_id);
  return ef != nullptr ? ef->special_funded_tier : 0;
}

float NcSpecialTechGetProgress(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return 0.0f;
  const auto* ef = neon::sim::EconomyEngine::FindFactionConst(g_rt.world_sim_state.economy, faction_id);
  return ef != nullptr ? static_cast<float>(ef->special_research_progress) : 0.0f;
}

bool NcSpecialTechIsFocused(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready) return false;
  const auto* ef = neon::sim::EconomyEngine::FindFactionConst(g_rt.world_sim_state.economy, faction_id);
  return ef != nullptr && ef->research_focus_special;
}

Red::CString NcSpecialTechGetTierName(const Red::CString& track_code, int32_t tier) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return Red::CString("");
  const auto* tr = neon::sim::FindSpecialTrackByCode(ResolveSpecialTechDefsLocked(), track_code.c_str());
  const auto* td = (tr != nullptr) ? neon::sim::FindSpecialTier(*tr, tier) : nullptr;
  return Red::CString(td != nullptr ? td->display_name.c_str() : "");
}

Red::CString NcSpecialTechGetTierDesc(const Red::CString& track_code, int32_t tier) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return Red::CString("");
  const auto* tr = neon::sim::FindSpecialTrackByCode(ResolveSpecialTechDefsLocked(), track_code.c_str());
  const auto* td = (tr != nullptr) ? neon::sim::FindSpecialTier(*tr, tier) : nullptr;
  return Red::CString(td != nullptr ? td->description.c_str() : "");
}

float NcSpecialTechGetTierResearchCost(const Red::CString& track_code, int32_t tier) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0.0f;
  const auto* tr = neon::sim::FindSpecialTrackByCode(ResolveSpecialTechDefsLocked(), track_code.c_str());
  const auto* td = (tr != nullptr) ? neon::sim::FindSpecialTier(*tr, tier) : nullptr;
  return td != nullptr ? static_cast<float>(td->research_cost) : 0.0f;
}

int64_t NcSpecialTechGetTierEddiesCost(const Red::CString& track_code, int32_t tier) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0;
  const auto* tr = neon::sim::FindSpecialTrackByCode(ResolveSpecialTechDefsLocked(), track_code.c_str());
  const auto* td = (tr != nullptr) ? neon::sim::FindSpecialTier(*tr, tier) : nullptr;
  return td != nullptr ? td->eddies_cost : 0;
}

Red::CString NcSpecialTechGetTierPrereqSummary(const Red::CString& track_code, int32_t tier) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return Red::CString("");
  const auto* tr = neon::sim::FindSpecialTrackByCode(ResolveSpecialTechDefsLocked(), track_code.c_str());
  const auto* td = (tr != nullptr) ? neon::sim::FindSpecialTier(*tr, tier) : nullptr;
  if (td == nullptr) return Red::CString("");
  char buf[96];
  std::snprintf(
      buf, sizeof(buf), "%s Tier %d + %lld E$",
      neon::sim::TechCategoryDisplayName(td->prereq_category),
      td->prereq_tier,
      static_cast<long long>(td->eddies_cost));
  return Red::CString(buf);
}

Red::CString NcSpecialTechGetTierCapabilityTag(const Red::CString& track_code, int32_t tier) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return Red::CString("");
  const auto* tr = neon::sim::FindSpecialTrackByCode(ResolveSpecialTechDefsLocked(), track_code.c_str());
  const auto* td = (tr != nullptr) ? neon::sim::FindSpecialTier(*tr, tier) : nullptr;
  return Red::CString(td != nullptr ? td->capability_tag.c_str() : "");
}

bool NcSpecialTechHasCapability(int32_t faction_id, const Red::CString& capability_tag) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) return false;
  return g_rt.world_sim->Economy().HasSpecialCapability(
      g_rt.world_sim_state.economy, faction_id, capability_tag.c_str());
}

int32_t NcSpecialTechGetPlayerTrackCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked()) return 0;
  return static_cast<int32_t>(
      neon::sim::ListPlayerSelectableSpecialTracks(ResolveSpecialTechDefsLocked()).size());
}

Red::CString NcSpecialTechGetPlayerTrackCode(int32_t index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || index < 0) return Red::CString("");
  const auto list = neon::sim::ListPlayerSelectableSpecialTracks(ResolveSpecialTechDefsLocked());
  if (static_cast<size_t>(index) >= list.size()) return Red::CString("");
  return Red::CString(list[static_cast<size_t>(index)]->track_code.c_str());
}

Red::CString NcSpecialTechGetPlayerTrackName(int32_t index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!EnsureWorldLoadedLocked() || index < 0) return Red::CString("");
  const auto list = neon::sim::ListPlayerSelectableSpecialTracks(ResolveSpecialTechDefsLocked());
  if (static_cast<size_t>(index) >= list.size()) return Red::CString("");
  return Red::CString(list[static_cast<size_t>(index)]->display_name.c_str());
}

bool NcSpecialTechAssignPlayerTrack(int32_t faction_id, const Red::CString& track_code) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) return false;
  const auto res = g_rt.world_sim->AssignPlayerSpecialTechTrack(
      g_rt.world_sim_state, faction_id, track_code.c_str());
  if (!res.ok) return false;
  std::string err;
  return g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err) > 0;
}

Red::CString NcSpecialTechFundNextTier(int32_t faction_id, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) {
    return Red::CString("WorldSim not active.");
  }
  neon::sim::WorldSimStepResult step_out;
  const auto res = g_rt.world_sim->FundNextSpecialTechTier(
      g_rt.world_sim_state, faction_id, game_seconds, step_out);
  if (!res.ok) {
    return Red::CString(("Special R&D blocked: " + res.error).c_str());
  }
  std::string err;
  (void)g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err);
  char buf[128];
  std::snprintf(
      buf, sizeof(buf), "Special Tech Tier %d funded (%lld E$) — R&D focus active.",
      res.tier, static_cast<long long>(res.eddies_spent));
  return Red::CString(buf);
}

bool NcSpecialTechSetFocus(int32_t faction_id, bool focus_special) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!g_rt.session_active || !g_rt.world_sim_ready || g_rt.world_sim == nullptr) return false;
  if (!g_rt.world_sim->SetResearchFocusSpecial(g_rt.world_sim_state, faction_id, focus_special)) {
    return false;
  }
  std::string err;
  return g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, g_rt.world_sim_state, err) > 0;
}

// Map/sim bridge: Ascendancy Hub market and contract board.
bool HubReadyLocked() {
  return g_rt.session_active && g_rt.world_sim_ready && g_rt.world_sim != nullptr;
}

bool SaveHubChangeLocked(
    neon::sim::WorldSimState&& next, const std::vector<neon::sim::SimEvent>& events = {}) {
  std::string err;
  if (g_rt.playthrough.CommitWorldSimAdvance(g_rt.state, next, err, events) <= 0) {
    LogError(("Ascendancy Hub save failed: " + err).c_str());
    return false;
  }
  g_rt.world_sim_state = std::move(next);
  return true;
}

// Ascendancy Hub: player affiliation and organization founding.
// An empty result is success. Failures return a message suitable for the Hub receipt.
Red::CString SavePlayerAffiliationLocked(
    neon::sim::WorldSimState&& next, const neon::sim::PlayerAffiliationResult& result) {
  if (!result.Ok()) return result.error.c_str();
  return SaveHubChangeLocked(std::move(next), {result.event}) ? "" : "Affiliation could not be saved.";
}

bool NcWorldSimCanJoinFaction(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return HubReadyLocked() && ResolvePlayerFactionIdLocked() == 0 &&
         neon::sim::WorldSimEngine::IsFactionJoinable(g_rt.world_sim_state, faction_id);
}

bool NcWorldSimIsPlayerFounder() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked() || g_rt.world_sim_state.economy.player.rank != neon::sim::PlayerRank::Leader) {
    return false;
  }
  const auto* faction = neon::sim::PoliticsEngine::FindFactionConst(
      g_rt.world_sim_state.politics, ResolvePlayerFactionIdLocked());
  return faction != nullptr && faction->player_founded;
}

int32_t NcWorldSimGetFoundingFee(bool is_corporation) {
  return neon::sim::WorldSimEngine::PlayerOrgFoundingFee(is_corporation);
}

Red::CString NcWorldSimJoinFaction(int32_t faction_id, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "The faction roster is unavailable.";
  auto next = g_rt.world_sim_state;
  const auto result = g_rt.world_sim->JoinFaction(next, faction_id, game_seconds);
  return SavePlayerAffiliationLocked(std::move(next), result);
}

Red::CString NcWorldSimLeaveFaction(int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "Affiliation is unavailable.";
  auto next = g_rt.world_sim_state;
  const auto result = g_rt.world_sim->LeaveFaction(next, game_seconds);
  return SavePlayerAffiliationLocked(std::move(next), result);
}

Red::CString NcWorldSimFoundOrg(
    const Red::CString& display_name, bool is_corporation, int32_t home_node_id,
    const Red::CString& tech_track, int32_t game_seconds, int64_t player_eddies) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "Organization founding is unavailable.";
  auto next = g_rt.world_sim_state;
  const auto result = g_rt.world_sim->FoundPlayerOrg(
      next, display_name.c_str(), is_corporation, home_node_id, tech_track.c_str(),
      game_seconds, player_eddies);
  return SavePlayerAffiliationLocked(std::move(next), result);
}

int32_t NcWorldSimGetFoundingMinStreetCred(bool is_corporation) {
  return neon::sim::WorldSimEngine::PlayerOrgMinStreetCred(is_corporation);
}

int32_t NcWorldSimGetCorpBuyoutFee() {
  return static_cast<int32_t>(neon::sim::kCorpHqBuyoutFee);
}

float NcWorldSimGetPersonalCityHallFavor() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return 0.0F;
  const size_t mp = std::min<size_t>(
      2U, static_cast<size_t>(g_rt.world_sim_state.politics.city_hall.seated_party));
  return static_cast<float>(g_rt.world_sim_state.economy.player.personal_party_favor[mp]);
}

float NcWorldSimGetPersonalCityHallMinCharterFavor() {
  return static_cast<float>(neon::sim::kMinCorpCharterCityHallFavor);
}

float NcWorldSimGetPersonalLobbyRemainingToday(int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return 0.0F;
  const int32_t day = std::max(0, game_seconds / neon::sim::kSecondsPerDay);
  const auto& p = g_rt.world_sim_state.economy.player;
  const double used = (p.personal_lobby_day == day) ? p.personal_lobby_daily_gain : 0.0;
  return static_cast<float>(std::max(0.0, neon::sim::kPersonalLobbyDailyCap - used));
}

Red::CString NcWorldSimPersonalLobbyCityHall(
    int64_t eddies_amount, int64_t player_eddies, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "0|City Hall is unavailable.";
  auto next = g_rt.world_sim_state;
  const auto party = next.politics.city_hall.seated_party;
  const auto res = g_rt.world_sim->PersonalLobbyCityHall(
      next, party, eddies_amount, player_eddies, game_seconds);
  if (!res.ok) return Red::CString(("0|" + res.error).c_str());
  if (!SaveHubChangeLocked(std::move(next))) return "0|Could not save City Hall donation.";
  char buf[192];
  std::snprintf(buf, sizeof(buf), "%lld|+%.1f City Hall favor (now %.0f/100)",
                static_cast<long long>(res.eddies_spent), res.favor_gained, res.total_party_favor);
  return Red::CString(buf);
}

int32_t NcWorldSimGetVisualStyleCount() {
  return static_cast<int32_t>(neon::sim::ListPlayerVisualStyles().size());
}

Red::CString NcWorldSimGetVisualStyleKey(int32_t index) {
  const auto& styles = neon::sim::ListPlayerVisualStyles();
  if (index < 0 || static_cast<size_t>(index) >= styles.size()) return "Afterlife";
  return Red::CString(styles[static_cast<size_t>(index)].key);
}

Red::CString NcWorldSimGetVisualStyleName(int32_t index) {
  const auto& styles = neon::sim::ListPlayerVisualStyles();
  if (index < 0 || static_cast<size_t>(index) >= styles.size()) return "Afterlife Mercs";
  return Red::CString(styles[static_cast<size_t>(index)].display_name);
}

Red::DynArray<int32_t> NcWorldSimGetFoundingCandidateNodes() {
  Red::DynArray<int32_t> out;
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return out;
  struct Cand {
    int32_t node_id = 0;
    int32_t priority = 0;
  };
  std::vector<Cand> cands;
  for (const auto& tn : g_rt.world_sim_state.territory.nodes) {
    if (tn.contested_by_faction_id > 0) continue;
    const auto* nd = g_rt.world_sim->Territory().FindNodeDef(tn.node_id);
    if (nd == nullptr || nd->is_hq) continue;
    if (nd->size != neon::sim::NodeSize::Small && nd->size != neon::sim::NodeSize::Medium) continue;
    int32_t prio = (nd->size == neon::sim::NodeSize::Small ? 0 : 100);
    if (tn.controller_faction_id == 7) prio -= 50; // Scav dens are prime gang takeover targets
    cands.push_back({tn.node_id, prio});
  }
  std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
    return a.priority != b.priority ? a.priority < b.priority : a.node_id < b.node_id;
  });
  const size_t limit = std::min<size_t>(cands.size(), 24U);
  for (size_t i = 0; i < limit; ++i) out.EmplaceBack(cands[i].node_id);
  return out;
}

Red::CString NcWorldSimGetFactionEmblemKey(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "";
  const auto* pf = neon::sim::PoliticsEngine::FindFactionConst(
      g_rt.world_sim_state.politics, faction_id);
  return pf != nullptr ? Red::CString(pf->emblem_key.c_str()) : Red::CString("");
}

Red::CString NcWorldSimGetFactionVisualStyleKey(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "";
  return Red::CString(ResolveFactionVisualStyleLocked(faction_id).c_str());
}

Red::CString NcWorldSimGetFactionDoctrineKey(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "";
  const auto* pf = neon::sim::PoliticsEngine::FindFactionConst(
      g_rt.world_sim_state.politics, faction_id);
  return pf != nullptr ? Red::CString(pf->doctrine_key.c_str()) : Red::CString("");
}

int32_t NcWorldSimGetFactionGraceDaysRemaining(int32_t faction_id, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return 0;
  const auto* pf = neon::sim::PoliticsEngine::FindFactionConst(
      g_rt.world_sim_state.politics, faction_id);
  if (pf == nullptr || pf->founding_grace_until_seconds <= game_seconds) return 0;
  const int32_t rem = pf->founding_grace_until_seconds - game_seconds;
  return (rem + neon::sim::kSecondsPerDay - 1) / neon::sim::kSecondsPerDay;
}

Red::CString NcWorldSimFoundOrgFull(
    const Red::CString& display_name,
    const Red::CString& ticker,
    bool is_corporation,
    int32_t target_node_id,
    bool corp_hq_buyout,
    const Red::CString& tech_track,
    const Red::CString& visual_style,
    uint32_t color_rgba,
    const Red::CString& emblem_key,
    const Red::CString& doctrine_key,
    int32_t street_cred,
    int64_t player_eddies,
    int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "0|Organization founding is unavailable.";
  auto next = g_rt.world_sim_state;
  neon::sim::PlayerOrgFoundingOptions opts;
  opts.display_name = display_name.c_str();
  opts.ticker_override = ticker.c_str();
  opts.is_corporation = is_corporation;
  opts.target_node_id = target_node_id;
  opts.corp_hq_buyout = corp_hq_buyout;
  opts.tech_track_code = tech_track.c_str();
  opts.visual_style_key = visual_style.c_str();
  opts.custom_color_rgba = color_rgba;
  opts.emblem_key = emblem_key.c_str();
  opts.doctrine_key = doctrine_key.c_str();
  opts.player_street_cred = street_cred;
  opts.player_real_eddies = player_eddies;

  neon::sim::WorldSimStepResult events;
  const auto res = g_rt.world_sim->FoundPlayerOrgWithOptions(next, opts, game_seconds, &events);
  if (!res.Ok()) return Red::CString(("0|" + res.error).c_str());
  if (!SaveHubChangeLocked(std::move(next), {res.event})) {
    return "0|Organization founding could not be saved.";
  }
  if (res.battle_id > 0) {
    (void)QueuePlayerRaidLocked(res.battle_id);
  }
  return Red::CString((std::to_string(res.eddies_spent) + "|").c_str());
}

Red::CString NcWorldSimCustomizeOrgIdentity(
    const Red::CString& visual_style, uint32_t color_rgba, const Red::CString& emblem_key) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "Organization identity unavailable.";
  auto next = g_rt.world_sim_state;
  std::string err;
  if (!g_rt.world_sim->CustomizePlayerOrgIdentity(
          next, visual_style.c_str(), color_rgba, emblem_key.c_str(), err)) {
    return Red::CString(err.c_str());
  }
  return SaveHubChangeLocked(std::move(next)) ? "" : "Could not save organization identity.";
}

bool NcWorldSimCanInjectCapital() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return false;
  const auto& p = g_rt.world_sim_state.economy.player;
  return p.faction_id > 0 &&
         (p.rank == neon::sim::PlayerRank::Leader || p.rank == neon::sim::PlayerRank::SubLeader);
}

Red::CString NcWorldSimInjectPersonalCapital(
    int64_t eddies_amount, int64_t player_eddies, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "0|Treasury unavailable.";
  auto next = g_rt.world_sim_state;
  neon::sim::WorldSimStepResult events;
  const auto res = g_rt.world_sim->InjectPersonalCapital(
      next, eddies_amount, player_eddies, game_seconds, &events);
  if (!res.ok) return Red::CString(("0|" + res.error).c_str());
  if (!SaveHubChangeLocked(std::move(next))) return "0|Could not save capital injection.";
  return Red::CString((std::to_string(res.eddies_injected) + "|" + res.message).c_str());
}

bool NcWorldSimCanSecede() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return false;
  const auto& p = g_rt.world_sim_state.economy.player;
  if (p.faction_id <= 0 || p.rank != neon::sim::PlayerRank::SubLeader) return false;
  const auto* pf = neon::sim::PoliticsEngine::FindFactionConst(
      g_rt.world_sim_state.politics, p.faction_id);
  if (pf == nullptr || pf->player_founded) return false;
  for (const auto& tn : g_rt.world_sim_state.territory.nodes) {
    if (tn.controller_faction_id != p.faction_id) continue;
    const auto* nd = g_rt.world_sim->Territory().FindNodeDef(tn.node_id);
    if (nd != nullptr && !nd->is_hq) return true;
  }
  return false;
}

Red::CString NcWorldSimGetPlayerLedBlocName() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "";
  const int32_t bid = neon::sim::WorldSimEngine::ResolvePlayerLedBlocId(g_rt.world_sim_state);
  if (bid <= 0) return "";
  const auto* b = neon::sim::PoliticsEngine::FindBlocConst(g_rt.world_sim_state.politics, bid);
  return b != nullptr ? Red::CString(b->display_name.c_str()) : Red::CString("");
}

Red::CString NcWorldSimSecedeBloc(
    const Red::CString& display_name,
    const Red::CString& ticker,
    bool is_corporation,
    const Red::CString& tech_track,
    const Red::CString& visual_style,
    uint32_t color_rgba,
    const Red::CString& emblem_key,
    const Red::CString& doctrine_key,
    int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "Secession is unavailable.";
  auto next = g_rt.world_sim_state;
  neon::sim::PlayerOrgFoundingOptions opts;
  opts.display_name = display_name.c_str();
  opts.ticker_override = ticker.c_str();
  opts.is_corporation = is_corporation;
  opts.tech_track_code = tech_track.c_str();
  opts.visual_style_key = visual_style.c_str();
  opts.custom_color_rgba = color_rgba;
  opts.emblem_key = emblem_key.c_str();
  opts.doctrine_key = doctrine_key.c_str();
  neon::sim::WorldSimStepResult events;
  const auto res = g_rt.world_sim->SecedePlayerBloc(next, opts, game_seconds, &events);
  return SavePlayerAffiliationLocked(std::move(next), res);
}

Red::CString NcHubMarketSession(int32_t game_seconds) {
  return NcMarketGetSessionPhaseName(game_seconds);
}

Red::CString NcHubTickerKind(int32_t index) {
  return NcMarketGetTickerKind(index);
}

// Player order against V's real inventory wallet (real_eddies, read by the caller just before).
// Returns "<cash_delta>|<message>": the caller must apply cash_delta (< 0 debit, > 0 credit) to
// the real wallet. Rejected orders return "0|<reason>" and change nothing.
Red::CString NcHubPlaceOrder(
    const Red::CString& symbol, int32_t side, int32_t shares, int32_t game_seconds,
    int64_t real_eddies) {
  const auto reply = [](int64_t cash_delta, const std::string& message) {
    return Red::CString((std::to_string(cash_delta) + "|" + message).c_str());
  };
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return reply(0, "The exchange is unavailable.");
  if (side < 0 || side > 3 || shares <= 0 || real_eddies < 0) return reply(0, "Invalid order.");

  auto next = g_rt.world_sim_state;
  neon::sim::WorldSimStepResult events;
  const auto result = g_rt.world_sim->PlaceMarketOrder(
      next, neon::sim::kPlayerTraderId, symbol.c_str(), static_cast<neon::sim::OrderSide>(side),
      shares, game_seconds, events, real_eddies);
  if (!result.ok) return reply(0, "Order rejected: " + result.error + ".");
  // The game wallet moves eddies as Int32; never commit a change it cannot apply in one call.
  if (result.cash_delta > std::numeric_limits<int32_t>::max() ||
      result.cash_delta < -static_cast<int64_t>(std::numeric_limits<int32_t>::max())) {
    return reply(0, "Order too large for one transaction.");
  }
  if (!SaveHubChangeLocked(std::move(next))) return reply(0, "Order could not be saved.");
  const std::string amount = std::to_string(result.cash_delta < 0 ? -result.cash_delta
                                                                  : result.cash_delta);
  if (result.queued_for_open) {
    return reply(result.cash_delta, "Queued for the next open. E$ " + amount + " held in escrow.");
  }
  return reply(
      result.cash_delta,
      std::string("Order filled. ") + (result.cash_delta < 0 ? "Paid E$ " : "Received E$ ") +
          amount + ".");
}

int64_t NcHubMarketEscrow() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return 0;
  return neon::sim::MarketEngine::ComputeTraderEscrow(
      g_rt.world_sim_state.market, neon::sim::kPlayerTraderId);
}

// Drains asynchronous market credits (market-open fills, escrow refunds, dividends, margin-call
// refunds) for transfer into V's real wallet. The cleared ledger is committed before the amount is
// returned, so a second call returns 0.
int64_t NcWorldSimDrainCashSettlement() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked() || g_rt.world_sim_state.market.player_pending_cash_settlement <= 0) {
    return 0;
  }
  auto next = g_rt.world_sim_state;
  const int64_t amount = g_rt.world_sim->DrainPlayerMarketSettlement(next);
  if (!SaveHubChangeLocked(std::move(next))) return 0;
  return amount;
}

Red::CString NcHubFactionName(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return ResolveFactionNameLocked(faction_id).c_str();
}

int32_t NcContractGetExpiresInSec(int32_t contract_id, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return 0;
  const auto* contract =
      neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  return contract != nullptr && contract->status == neon::sim::ContractStatus::Accepted
      ? std::max(0, contract->expires_at_seconds - std::max(0, game_seconds)) : 0;
}

float NcHubContractPerformanceBonus(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return 0.0f;
  const auto* contract =
      neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  return contract != nullptr ? static_cast<float>(contract->performance_bonus) : 0.0f;
}

Red::CString NcHubContractObjective(int32_t id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "";
  const auto& state = g_rt.world_sim_state;
  const auto* contract = neon::sim::FactionAiEngine::FindContractConst(state.ai, id);
  if (contract == nullptr || contract->status != neon::sim::ContractStatus::Accepted) return "";
  if (contract->linked_battle_id > 0) {
    const auto battle = std::find_if(state.military.battles.begin(), state.military.battles.end(),
        [contract](const auto& b) { return b.battle_id == contract->linked_battle_id; });
    if (battle != state.military.battles.end()) {
      switch (battle->status) {
        case neon::sim::BattleStatus::Active: return "Battle underway";
        case neon::sim::BattleStatus::AttackerWon: return "Battle resolved: attacker won";
        case neon::sim::BattleStatus::DefenderWon: return "Battle resolved: defender held";
        case neon::sim::BattleStatus::Aborted: return "Battle aborted";
      }
    }
  }
  if (contract->linked_op_id > 0) {
    const auto* op = neon::sim::EspionageEngine::FindOpConst(state.espionage, contract->linked_op_id);
    if (op != nullptr) {
      switch (op->status) {
        case neon::sim::CovertOpStatus::Active: return "In-world operation pending";
        case neon::sim::CovertOpStatus::Succeeded: return "Operation succeeded";
        case neon::sim::CovertOpStatus::Failed: return "Operation failed";
        case neon::sim::CovertOpStatus::Cancelled: return "Operation cancelled";
      }
    }
  }
  if (contract->kind == neon::sim::ContractKind::NcpdBounty) {
    return (std::string("Neutralize ") + contract->bounty_target_name).c_str();
  }
  return "Objective pending";
}

Red::CString NcHubAcceptContract(int32_t contract_id, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "The contract board is unavailable.";
  auto next = g_rt.world_sim_state;
  neon::sim::WorldSimStepResult events;
  const auto result = g_rt.world_sim->AcceptContract(next, contract_id, game_seconds, events);
  if (!result.ok) return result.error.c_str();
  if (!SaveHubChangeLocked(std::move(next))) {
    return "Contract could not be saved.";
  }
  EmitContractAcceptedCommsLocked(contract_id, game_seconds);
  return "Contract accepted.";
}

// Map/sim bridge: Ascendancy Hub economy, politics and espionage.
using HubStrings = Red::DynArray<Red::CString>;
using HubIds = Red::DynArray<int32_t>;

const neon::sim::FactionEconomy* HubEconomyLocked() {
  return HubReadyLocked() ? neon::sim::EconomyEngine::FindFactionConst(
      g_rt.world_sim_state.economy, ResolvePlayerFactionIdLocked()) : nullptr;
}

bool HubCanLeadLocked() {
  if (!HubReadyLocked() || ResolvePlayerFactionIdLocked() <= 0) return false;
  return g_rt.world_sim_state.economy.player.rank == neon::sim::PlayerRank::Leader;
}

bool NcHubCanLead() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return HubCanLeadLocked();
}

int32_t NcHubRank() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return HubReadyLocked() ? static_cast<int32_t>(g_rt.world_sim_state.economy.player.rank) : 0;
}

Red::CString NcHubRankSummary() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "";
  const auto& player = g_rt.world_sim_state.economy.player;
  const auto required = neon::sim::NextPlayerRankReputation(player.rank);
  const auto* title = neon::sim::PlayerRankTitle(player.rank);
  if (required == 0) return title;
  const auto next = player.rank < neon::sim::PlayerRank::Lieutenant
      ? neon::sim::PlayerRank::Lieutenant : neon::sim::PlayerRank::SubLeader;
  return (std::string(title) + " (" + std::to_string(player.faction_reputation) + "/" +
      std::to_string(required) + " rep to " + neon::sim::PlayerRankTitle(next) + ")").c_str();
}

int32_t NcHubControlledNodes() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto faction = ResolvePlayerFactionIdLocked();
  if (!HubReadyLocked() || faction <= 0) return 0;
  const auto& nodes = g_rt.world_sim_state.territory.nodes;
  return static_cast<int32_t>(std::count_if(nodes.begin(), nodes.end(), [faction](const auto& node) {
    return node.controller_faction_id == faction;
  }));
}

HubStrings NcHubLedger() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubStrings rows;
  const auto* faction = HubEconomyLocked();
  if (faction == nullptr) return rows;
  for (auto week = faction->weekly_ledger.rbegin(); week != faction->weekly_ledger.rend(); ++week) {
    rows.EmplaceBack(std::to_string(week->week_index).c_str());
    rows.EmplaceBack(std::to_string(week->gross_income).c_str());
    rows.EmplaceBack(std::to_string(week->upkeep_paid).c_str());
    rows.EmplaceBack(std::to_string(
        week->gross_income - week->upkeep_paid + week->trade_net + week->subsidy_paid).c_str());
  }
  return rows;
}

HubIds NcHubDealIds() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubIds ids;
  const auto* faction = HubEconomyLocked();
  if (faction == nullptr) return ids;
  for (const auto& deal : g_rt.world_sim_state.economy.deals) {
    if ((deal.buyer_faction_id == faction->faction_id || deal.seller_faction_id == faction->faction_id) &&
        (deal.state == neon::sim::DealState::Active || deal.state == neon::sim::DealState::SuspendedNonpayment)) {
      ids.PushBack(deal.deal_id);
    }
  }
  return ids;
}

const neon::sim::DealRecord* FindHubDealLocked(int32_t id) {
  const auto* faction = HubEconomyLocked();
  if (faction == nullptr) return nullptr;
  const auto& deals = g_rt.world_sim_state.economy.deals;
  auto it = std::find_if(deals.begin(), deals.end(), [id, faction](const auto& deal) {
    return deal.deal_id == id &&
        (deal.buyer_faction_id == faction->faction_id || deal.seller_faction_id == faction->faction_id);
  });
  return it != deals.end() ? &*it : nullptr;
}

Red::CString NcHubDealDescription(int32_t id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* deal = FindHubDealLocked(id);
  if (deal == nullptr) return "";
  constexpr std::array kinds = {"Materiel", "Intel", "Manpower", "Protection", "Logistics",
                               "Node transfer", "Title transfer"};
  const auto other = deal->buyer_faction_id == ResolvePlayerFactionIdLocked()
      ? deal->seller_faction_id : deal->buyer_faction_id;
  const auto label = other == 0 ? "Black market" : ResolveFactionNameLocked(other);
  const auto cadence = deal->cadence == neon::sim::DealCadence::Weekly ? " / week" : " / once";
  const auto status = deal->state == neon::sim::DealState::Active ? "   ACTIVE" : "   SUSPENDED";
  return (label + "  /  " + kinds.at(static_cast<size_t>(deal->good_kind)) + "  /  E$ " +
          std::to_string(deal->price_per_settlement) + cadence + status).c_str();
}

bool NcHubCancelDeal(int32_t id, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubCanLeadLocked() || FindHubDealLocked(id) == nullptr) return false;
  auto next = g_rt.world_sim_state;
  std::vector<neon::sim::EconomyEvent> events;
  return g_rt.world_sim->Economy().CancelDeal(next.economy, id, game_seconds, events) &&
      SaveHubChangeLocked(std::move(next));
}

RED4ext::Vector4 NcHubResearch(int32_t category) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* faction = HubEconomyLocked();
  if (faction == nullptr || category < 0 || category >= static_cast<int32_t>(neon::sim::kTechCategoryCount)) {
    return {};
  }
  const auto i = static_cast<size_t>(category);
  const auto tier = faction->tech_tier[i];
  const auto& thresholds = g_rt.world_sim->Economy().Defs().tunables.research_tier_costs;
  const auto ready = static_cast<size_t>(tier) >= thresholds.size();
  const auto threshold = ready ? 0.0 : thresholds[static_cast<size_t>(tier)];
  const auto progress = ready ? 1.0 : (threshold > 0.0 ? faction->research_progress[i] / threshold : 0.0);
  int32_t available = 0;
  for (size_t j = 0; j < faction->materiel_stock[i].size(); ++j) {
    available += std::max(0, faction->materiel_stock[i][j] - faction->materiel_reserved[i][j]);
  }
  return RED4ext::Vector4{static_cast<float>(tier), static_cast<float>(progress),
      !faction->research_focus_special && faction->research_focus == static_cast<neon::sim::TechCategory>(category)
          ? 1.0f : 0.0f, static_cast<float>(available)};
}

bool NcHubSetResearch(int32_t category) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubCanLeadLocked() || category < 0 || category >= static_cast<int32_t>(neon::sim::kTechCategoryCount)) {
    return false;
  }
  auto next = g_rt.world_sim_state;
  return g_rt.world_sim->Economy().SetResearchFocus(
      next.economy, ResolvePlayerFactionIdLocked(), static_cast<neon::sim::TechCategory>(category)) &&
      SaveHubChangeLocked(std::move(next));
}

Red::CString NcHubSupply() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* faction = HubEconomyLocked();
  if (faction == nullptr) return "";
  std::array<int32_t, 3> nodes{};
  for (const auto& node : g_rt.world_sim_state.economy.nodes) {
    if (node.controller_faction_id == faction->faction_id) {
      ++nodes.at(static_cast<size_t>(node.supply_status));
    }
  }
  return (std::to_string(nodes[0]) + " supplied  /  " + std::to_string(nodes[1]) +
      " delayed  /  " + std::to_string(nodes[2]) + " at chokepoints").c_str();
}

RED4ext::Vector3 NcHubCityShares() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return {};
  const auto& state = g_rt.world_sim_state;
  const auto poll = g_rt.world_sim->Politics().ComputeElectionPollShares(
      state.politics, g_rt.world_sim->BuildPoliticsContext(state));
  return RED4ext::Vector3{static_cast<float>(poll.shares[0]), static_cast<float>(poll.shares[1]),
      static_cast<float>(poll.shares[2])};
}

constexpr int32_t kHubLobbyCashCost = 5000;
constexpr int32_t kHubLobbyInfluenceCost = 25;

int32_t NcHubLobbyCost(bool use_influence) {
  return use_influence ? kHubLobbyInfluenceCost : kHubLobbyCashCost;
}

Red::CString SaveHubPoliticsResultLocked(
    neon::sim::WorldSimState&& next, const neon::sim::PoliticsActionResult& result, const char* ok_message) {
  if (!result.ok) return result.error.c_str();
  return SaveHubChangeLocked(std::move(next)) ? ok_message : "City Hall action could not be saved.";
}

Red::CString NcHubLobby(int32_t party, bool use_influence) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubCanLeadLocked() || party < 0 || party >= 3) return "Faction leadership required.";
  auto next = g_rt.world_sim_state;
  neon::sim::WorldSimStepResult events;
  const auto result = g_rt.world_sim->DonateToCampaign(next, ResolvePlayerFactionIdLocked(),
      static_cast<neon::sim::CityParty>(party), use_influence ? 0 : kHubLobbyCashCost,
      use_influence ? kHubLobbyInfluenceCost : 0.0, 0, events);
  return SaveHubPoliticsResultLocked(std::move(next), result, "Campaign donation recorded.");
}

// City Hall office card: mayor, party, deputy, top backers, aura, claim approval tier.
HubStrings NcHubCityOffice() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubStrings rows;
  if (!HubReadyLocked()) return rows;
  const auto& politics = g_rt.world_sim->Politics();
  const auto& state = g_rt.world_sim_state.politics;
  const auto& ch = state.city_hall;
  std::string backers;
  for (const auto fid : ch.mayor_top_backers) {
    backers += (backers.empty() ? "" : ", ") + ResolveFactionNameLocked(fid);
  }
  std::string claim_tier = "Suspended while the mayoralty is vacant";
  const auto player = ResolvePlayerFactionIdLocked();
  if (!ch.mayor_vacant) {
    const auto mul = player > 0 ? politics.ComputeCityClaimCostMul(state, player) : 1.0;
    const auto pct = std::to_string(std::lround(mul * 100.0)) + "% claim cost";
    claim_tier = player <= 0 ? "Freelance: no claims" : mul < 0.999 ? "FAVORED  /  " + pct
        : mul > 1.001 ? "OBSTRUCTED  /  " + pct : "STANDARD  /  " + pct;
  }
  rows.EmplaceBack(ch.mayor_vacant ? "VACANT" : ch.mayor_display_name.c_str());
  rows.EmplaceBack(ch.mayor_vacant ? "Special election" : neon::sim::CityPartyDisplayName(ch.seated_party));
  rows.EmplaceBack(ch.deputy_mayor_display_name.empty() ? "None" : ch.deputy_mayor_display_name.c_str());
  rows.EmplaceBack(backers.empty() ? "None" : backers.c_str());
  rows.EmplaceBack(politics.FormatMayorAuraSummary(state).c_str());
  rows.EmplaceBack(claim_tier.c_str());
  return rows;
}

// Next Election card: [countdown, cycle, then name / party / backers for each of the 3 parties].
HubStrings NcHubCityElection() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubStrings rows;
  if (!HubReadyLocked()) return rows;
  const auto& politics = g_rt.world_sim->Politics();
  const auto& state = g_rt.world_sim_state.politics;
  const auto& ch = state.city_hall;
  const auto days = std::to_string(std::max(0, ch.days_until_next_election));
  rows.EmplaceBack((ch.is_special_election ? days + "D SPECIAL" : days + " DAYS").c_str());
  rows.EmplaceBack(("CYCLE " + std::to_string(ch.elections_held + 1) +
      (politics.IsCampaignSeason(state) ? "  /  CAMPAIGN SEASON" : "  /  Endorsements open")).c_str());
  for (size_t i = 0; i < ch.party_candidates.size(); ++i) {
    const auto party = static_cast<neon::sim::CityParty>(i);
    std::vector<std::pair<double, int32_t>> backers;
    for (const auto& faction : state.factions) {
      const auto endorsed = ch.election_endorsers.find(faction.faction_id);
      const auto backed = ch.backer_party.find(faction.faction_id);
      const bool is_backer = (endorsed != ch.election_endorsers.end() && endorsed->second == party) ||
          (backed != ch.backer_party.end() && backed->second == party);
      if (!is_backer) continue;
      const auto contrib = ch.backer_contributions.find(faction.faction_id);
      backers.emplace_back(contrib != ch.backer_contributions.end() ? contrib->second : 0.0, faction.faction_id);
    }
    std::sort(backers.begin(), backers.end(), [](const auto& a, const auto& b) {
      return a.first != b.first ? a.first > b.first : a.second < b.second;
    });
    std::string chips;
    for (size_t b = 0; b < std::min<size_t>(3U, backers.size()); ++b) {
      chips += (chips.empty() ? "" : "  ") + std::string("[") + ResolveFactionNameLocked(backers[b].second) + "]";
    }
    if (backers.size() > 3U) chips += "  +" + std::to_string(backers.size() - 3U);
    rows.EmplaceBack(ch.party_candidates[i].c_str());
    rows.EmplaceBack(neon::sim::CityPartyDisplayName(party));
    rows.EmplaceBack(chips.empty() ? "No faction backers" : chips.c_str());
  }
  return rows;
}

int32_t NcHubCityPlayerEndorsement() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return -1;
  const auto& endorsers = g_rt.world_sim_state.politics.city_hall.election_endorsers;
  const auto it = endorsers.find(ResolvePlayerFactionIdLocked());
  return it != endorsers.end() ? static_cast<int32_t>(it->second) : -1;
}

Red::CString NcHubCityEndorse(int32_t party, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubCanLeadLocked() || party < 0 || party >= 3) return "Faction leadership required.";
  auto next = g_rt.world_sim_state;
  neon::sim::WorldSimStepResult events;
  const auto result = g_rt.world_sim->SetElectionEndorsement(next, ResolvePlayerFactionIdLocked(),
      static_cast<neon::sim::CityParty>(party), game_seconds, events);
  return SaveHubPoliticsResultLocked(std::move(next), result, "Endorsement filed: your turnout now backs this candidate.");
}

// First held (>= 50%) sub-district the player has not yet mobilized this cycle, or 0.
int32_t HubMobilizableSubDistrictLocked() {
  const auto faction = ResolvePlayerFactionIdLocked();
  const auto& state = g_rt.world_sim_state;
  if (faction <= 0 || !g_rt.world_sim->Politics().IsCampaignSeason(state.politics)) return 0;
  const auto holders = g_rt.world_sim->Territory().ComputeAllSubDistrictHolders(state.territory);
  int32_t best = 0;
  for (const auto& [sub_district, holder] : holders) {
    if (holder == faction && !state.politics.city_hall.mobilized_sub_districts.contains(sub_district) &&
        (best == 0 || sub_district < best)) {
      best = sub_district;
    }
  }
  return best;
}

bool NcHubCityCanMobilize() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return HubCanLeadLocked() && HubMobilizableSubDistrictLocked() > 0;
}

Red::CString NcHubCityMobilize(int32_t party, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubCanLeadLocked() || party < 0 || party >= 3) return "Faction leadership required.";
  const auto sub_district = HubMobilizableSubDistrictLocked();
  if (sub_district <= 0) return "Mobilization needs campaign season and a held sub-district not yet mobilized.";
  auto next = g_rt.world_sim_state;
  neon::sim::WorldSimStepResult events;
  const auto result = g_rt.world_sim->MobilizeDistrictVoters(next, ResolvePlayerFactionIdLocked(),
      sub_district, static_cast<neon::sim::CityParty>(party), game_seconds, events);
  return SaveHubPoliticsResultLocked(std::move(next), result, "District voters mobilized.");
}

// Active City Policies: [code, name, sponsor, days left, summary] per active policy.
HubStrings NcHubCityActivePolicies() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubStrings rows;
  if (!HubReadyLocked()) return rows;
  const auto& state = g_rt.world_sim_state.politics;
  for (const auto& active : state.city_hall.active_city_policies) {
    const auto* def = g_rt.world_sim->Politics().FindCityPolicyDef(active.policy_code);
    if (def == nullptr) continue;
    rows.EmplaceBack(def->policy_code.c_str());
    rows.EmplaceBack(def->display_name.c_str());
    rows.EmplaceBack(active.sponsor_faction_id > 0
        ? ResolveFactionNameLocked(active.sponsor_faction_id).c_str() : "Mayor's Office");
    rows.EmplaceBack((std::to_string(std::max(0, active.expires_day - state.current_day_index)) + "d left").c_str());
    rows.EmplaceBack(def->summary.c_str());
  }
  return rows;
}

// City Policy picker: [code, name, category, favored parties, terms, summary, status] per policy.
// An empty status means the policy can be lobbied now.
HubStrings NcHubCityPolicyCatalogue() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubStrings rows;
  if (!HubReadyLocked()) return rows;
  const auto& politics = g_rt.world_sim->Politics();
  const auto& state = g_rt.world_sim_state.politics;
  for (const auto& def : politics.Defs().city_policies) {
    std::string favored;
    for (const auto party : def.favored_parties) {
      favored += (favored.empty() ? "" : " / ") + std::string(neon::sim::CityPartyDisplayName(party));
    }
    const char* status = state.city_hall.mayor_vacant ? "DEADLOCK"
        : politics.IsCityPolicyActive(state, def.policy_code) ? "ACTIVE"
        : politics.IsCityPolicyCategoryOccupied(state, def.category) ? "CATEGORY TAKEN"
        : state.city_hall.active_city_policies.size() >= neon::sim::kMaxActiveCityPolicies ? "SLOTS FULL" : "";
    rows.EmplaceBack(def.policy_code.c_str());
    rows.EmplaceBack(def.display_name.c_str());
    rows.EmplaceBack(neon::sim::CityPolicyCategoryName(def.category));
    rows.EmplaceBack(favored.c_str());
    rows.EmplaceBack((std::to_string(def.duration_days) + "d  /  E$ " + std::to_string(def.lobby_eddies_cost) +
        " + " + std::to_string(std::lround(def.lobby_influence_cost)) + " PI").c_str());
    rows.EmplaceBack(def.summary.c_str());
    rows.EmplaceBack(status);
  }
  return rows;
}

Red::CString NcHubCityEnactPolicy(const Red::CString& code, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubCanLeadLocked()) return "Faction leadership required.";
  auto next = g_rt.world_sim_state;
  neon::sim::WorldSimStepResult events;
  const auto result = g_rt.world_sim->EnactCityPolicyByLobby(
      next, ResolvePlayerFactionIdLocked(), code.c_str(), game_seconds, events);
  return SaveHubPoliticsResultLocked(std::move(next), result, "City policy enacted.");
}

Red::CString NcHubCityRepealPolicy(const Red::CString& code, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubCanLeadLocked()) return "Faction leadership required.";
  auto next = g_rt.world_sim_state;
  neon::sim::WorldSimStepResult events;
  const auto result = g_rt.world_sim->RepealCityPolicyByLobby(
      next, ResolvePlayerFactionIdLocked(), code.c_str(), game_seconds, events);
  return SaveHubPoliticsResultLocked(std::move(next), result, "City policy repealed.");
}

HubIds NcHubBlocIds() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubIds ids;
  const auto faction = ResolvePlayerFactionIdLocked();
  if (!HubReadyLocked() || faction <= 0) return ids;
  for (const auto& bloc : g_rt.world_sim_state.politics.blocs) {
    if (bloc.faction_id == faction) ids.PushBack(bloc.bloc_id);
  }
  return ids;
}

Red::CString NcHubBlocDescription(int32_t id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "";
  const auto* bloc = neon::sim::PoliticsEngine::FindBlocConst(g_rt.world_sim_state.politics, id);
  if (bloc == nullptr || bloc->faction_id != ResolvePlayerFactionIdLocked()) return "";
  const auto elite = std::find(bloc->traits.begin(), bloc->traits.end(), "elite_response") != bloc->traits.end();
  return (bloc->display_name + "   /   " + neon::sim::BlocEscalationName(bloc->escalation) +
      (elite ? (bloc->IsWithholdingSupport() ? "   /   MAXTAC WITHHELD" : "   /   MAXTAC AVAILABLE") : "") +
      "   /   Demand " + std::to_string(std::lround(bloc->demand)) + "% influence").c_str();
}

float NcHubBlocSatisfaction(int32_t id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return 0.0f;
  const auto* bloc = neon::sim::PoliticsEngine::FindBlocConst(g_rt.world_sim_state.politics, id);
  return bloc != nullptr && bloc->faction_id == ResolvePlayerFactionIdLocked()
      ? static_cast<float>(bloc->satisfaction) : 0.0f;
}

int32_t NcHubBlocStanding(int32_t id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return 0;
  return g_rt.world_sim_state.economy.player.GetBlocStanding(id);
}

int32_t NcHubFactionStanding(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return 0;
  return g_rt.world_sim_state.economy.player.GetFactionStanding(faction_id);
}

Red::CString NcHubFactionStandingTier(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return Red::CString("Neutral");
  return Red::CString(neon::sim::PersonalStandingTierName(
      g_rt.world_sim_state.economy.player.GetFactionStanding(faction_id)));
}

int32_t NcHubMinEnlistStanding() {
  return neon::sim::kMinEnlistStanding;
}

Red::CString NcHubCivilWar() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "";
  const auto& state = g_rt.world_sim_state;
  const auto id = ResolvePlayerFactionIdLocked();
  const auto* faction = neon::sim::PoliticsEngine::FindFactionConst(state.politics, id);
  if (faction == nullptr || !faction->civil_war_active) return "";
  int32_t loyalists = 0;
  int32_t dissenters = 0;
  int32_t loyalist_reserve = 0;
  int32_t dissenter_reserve = 0;
  for (const auto& manpower : state.military.blocs) {
    if (manpower.faction_id != id) continue;
    const auto* bloc = neon::sim::PoliticsEngine::FindBlocConst(state.politics, manpower.bloc_id);
    if (bloc == nullptr) continue;
    if (bloc->civil_war_side == neon::sim::CivilWarSide::Dissenters) {
      dissenter_reserve += manpower.reserve_manpower;
    } else if (bloc->civil_war_side == neon::sim::CivilWarSide::Loyalists) {
      loyalist_reserve += manpower.reserve_manpower;
    }
  }
  for (const auto& node : state.territory.nodes) {
    if (node.controller_faction_id != id) continue;
    const auto* bloc = neon::sim::PoliticsEngine::FindBlocConst(state.politics, node.bloc_id);
    if (bloc == nullptr) continue;
    if (bloc->civil_war_side == neon::sim::CivilWarSide::Dissenters) {
      ++dissenters;
    } else if (bloc->civil_war_side == neon::sim::CivilWarSide::Loyalists) {
      ++loyalists;
    }
  }
  return ("CIVIL WAR  /  Loyalists " + std::to_string(loyalists) + " nodes, " +
      std::to_string(loyalist_reserve) + " reserve  /  Dissenters " + std::to_string(dissenters) +
      " nodes, " + std::to_string(dissenter_reserve) + " reserve").c_str();
}

HubStrings NcHubPolicies() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubStrings entries;
  if (!HubReadyLocked()) return entries;
  const auto* faction = neon::sim::PoliticsEngine::FindFactionConst(
      g_rt.world_sim_state.politics, ResolvePlayerFactionIdLocked());
  if (faction == nullptr) return entries;
  for (const auto& opt : g_rt.world_sim->Politics().Defs().policy_options) {
    if (!opt.allowed_archetypes.empty() && std::find(opt.allowed_archetypes.begin(),
        opt.allowed_archetypes.end(), faction->archetype) == opt.allowed_archetypes.end()) continue;
    const auto active = faction->active_policies.find(opt.slot_code);
    entries.EmplaceBack(opt.option_code.c_str());
    entries.EmplaceBack(opt.slot_code.c_str());
    entries.EmplaceBack(opt.display_name.c_str());
    entries.EmplaceBack(active != faction->active_policies.end() && active->second == opt.option_code
        ? "ACTIVE" : ("ADOPT  /  " + std::to_string(std::lround(opt.adoption_cost)) + " PI").c_str());
  }
  return entries;
}

Red::CString NcHubAdoptPolicy(const Red::CString& code, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubCanLeadLocked()) return "Faction leadership required.";
  auto next = g_rt.world_sim_state;
  const auto result = g_rt.world_sim->Politics().AdoptPolicy(
      next.politics, ResolvePlayerFactionIdLocked(), code.c_str(), game_seconds);
  if (!result.ok) return result.error.c_str();
  return SaveHubChangeLocked(std::move(next)) ? "Policy adopted." : "Policy could not be saved.";
}

HubIds NcHubRivalFactions() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubIds ids;
  if (!HubReadyLocked()) return ids;
  const auto player = ResolvePlayerFactionIdLocked();
  for (const auto& faction : g_rt.world_sim_state.politics.factions) {
    if (faction.faction_id != player) ids.PushBack(faction.faction_id);
  }
  return ids;
}

Red::CString NcHubRelation(int32_t other) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto faction = ResolvePlayerFactionIdLocked();
  if (!HubReadyLocked() || faction <= 0) return "";
  const auto& politics = g_rt.world_sim->Politics();
  const auto& state = g_rt.world_sim_state.politics;
  if (politics.AreAtWar(state, faction, other)) return "AT WAR";
  if (politics.GetRelation(state, faction, other) == neon::sim::RelationLevel::Allied) {
    return "ALLIED";
  }
  if (politics.HasActivePact(state, faction, other)) return "NON-AGGRESSION PACT";
  constexpr std::array labels = {"HOSTILE", "NEUTRAL", "FRIENDLY", "ALLIED"};
  return labels.at(static_cast<size_t>(politics.GetRelation(state, faction, other)));
}

Red::CString NcHubDiplomacy(int32_t other, bool break_pact, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubCanLeadLocked()) return "Faction leadership required.";
  auto next = g_rt.world_sim_state;
  const auto faction = ResolvePlayerFactionIdLocked();
  const auto& politics = g_rt.world_sim->Politics();
  const auto result = break_pact
      ? politics.BreakNonAggressionPact(next.politics, faction, other, game_seconds)
      : politics.DeclareWar(next.politics, faction, other, {}, false,
            g_rt.world_sim->BuildPoliticsContext(next), game_seconds);
  if (!result.ok) return result.error.c_str();
  for (const auto& event : result.events) {
    neon::sim::WorldSimEngine::QueuePoliticsNotice(next, event);
  }
  if (!SaveHubChangeLocked(std::move(next))) return "Diplomatic action could not be saved.";
  return break_pact ? "Non-aggression pact broken." : "War declared.";
}

// Diplomacy actions bridge (ISS-14): non-aggression pacts, peace, and alliances.
bool NcHubHasPact(int32_t other) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return false;
  const auto faction = ResolvePlayerFactionIdLocked();
  if (faction <= 0 || other <= 0 || other == faction) return false;
  return g_rt.world_sim->Politics().HasActivePact(
      g_rt.world_sim_state.politics, faction, other);
}

Red::CString NcHubProposePact(int32_t other, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubCanLeadLocked()) return "Faction leadership required.";
  auto next = g_rt.world_sim_state;
  const auto faction = ResolvePlayerFactionIdLocked();
  const auto target_name = ResolveFactionNameLocked(other);
  neon::sim::WorldSimStepResult events;
  const auto result = g_rt.world_sim->ProposeNonAggressionPact(
      next, faction, other, game_seconds, events);
  if (!result.ok) return result.error.c_str();
  if (!result.accepted) {
    return (target_name + " refused the non-aggression pact: " + result.refusal + ".").c_str();
  }
  std::string receipt = target_name + " signed a " + std::to_string(result.duration_days) +
      "-day non-aggression pact.";
  if (result.influence_cost > 0.0 || result.eddies_cost > 0) {
    receipt += " Goodwill offer:";
    if (result.influence_cost > 0.0) {
      receipt += " " + std::to_string(std::lround(result.influence_cost)) + " influence";
    }
    if (result.eddies_cost > 0) {
      if (result.influence_cost > 0.0) receipt += " and";
      receipt += " E$ " + std::to_string(result.eddies_cost);
    }
    receipt += ".";
  }
  if (!SaveHubChangeLocked(std::move(next))) return "Diplomatic action could not be saved.";
  return receipt.c_str();
}

Red::CString NcHubProposePeace(int32_t other, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubCanLeadLocked()) return "Faction leadership required.";
  auto next = g_rt.world_sim_state;
  const auto faction = ResolvePlayerFactionIdLocked();
  const auto target_name = ResolveFactionNameLocked(other);
  neon::sim::WorldSimStepResult events;
  const auto result = g_rt.world_sim->ProposePeace(next, faction, other, game_seconds, events);
  if (!result.ok) return result.error.c_str();
  if (!result.accepted) {
    return (target_name + " refused peace: " + result.refusal + ".").c_str();
  }
  std::string receipt = "Peace signed with " + target_name + ". A " +
      std::to_string(result.duration_days) + "-day truce is in effect.";
  if (result.eddies_cost > 0) {
    receipt += " Reparations: E$ " + std::to_string(result.eddies_cost) + ".";
  }
  if (!SaveHubChangeLocked(std::move(next))) return "Diplomatic action could not be saved.";
  return receipt.c_str();
}

Red::CString NcHubProposeAlliance(int32_t other, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubCanLeadLocked()) return "Faction leadership required.";
  auto next = g_rt.world_sim_state;
  const auto faction = ResolvePlayerFactionIdLocked();
  const auto target_name = ResolveFactionNameLocked(other);
  neon::sim::WorldSimStepResult events;
  const auto result =
      g_rt.world_sim->ProposeAlliance(next, faction, other, game_seconds, events);
  if (!result.ok) return result.error.c_str();
  if (!result.accepted) {
    return (target_name + " refused the alliance: " + result.refusal + ".").c_str();
  }
  std::string receipt = "Alliance formed with " + target_name + ". A " +
      std::to_string(result.duration_days) + "-day pact is in effect.";
  if (!SaveHubChangeLocked(std::move(next))) return "Diplomatic action could not be saved.";
  return receipt.c_str();
}

float NcHubPenetration(int32_t target) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return 0.0f;
  return static_cast<float>(g_rt.world_sim->Espionage().GetNetworkPenetration(
      g_rt.world_sim_state.espionage, ResolvePlayerFactionIdLocked(), target));
}

int32_t NcHubVisibility(int32_t target) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return 0;
  return static_cast<int32_t>(g_rt.world_sim->Espionage().GetVisibilityTier(
      g_rt.world_sim_state.espionage, ResolvePlayerFactionIdLocked(), target));
}

Red::CString HubNodeNameLocked(int32_t id) {
  const auto* node = FindGarrisonNodeLocked(id);
  return node != nullptr ? node->display_name.c_str() : "Unknown location";
}

HubIds NcHubWiretapIds() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubIds ids;
  const auto faction = ResolvePlayerFactionIdLocked();
  if (!HubReadyLocked() || faction <= 0) return ids;
  for (const auto& tap : g_rt.world_sim_state.espionage.wiretaps) {
    if (!tap.active) continue;
    if (tap.owner_faction_id == faction) {
      ids.PushBack(tap.wiretap_id);
    } else if (tap.target_faction_id == faction && tap.detected_by_target) {
      ids.PushBack(-tap.wiretap_id);
    }
  }
  return ids;
}

Red::CString NcHubWiretapDescription(int32_t id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "";
  const auto* tap = neon::sim::EspionageEngine::FindWiretapConst(g_rt.world_sim_state.espionage, id);
  if (tap == nullptr || !tap->active) return "";
  const auto faction = ResolvePlayerFactionIdLocked();
  const auto name = HubNodeNameLocked(tap->node_id);
  if (tap->owner_faction_id == faction) {
    const auto daily = g_rt.world_sim->Espionage().Tunables().wiretap_daily_network_gain;
    return (std::string(name.c_str()) + "   /   +" + std::to_string(std::lround(daily)) + " penetration / day").c_str();
  }
  if (tap->target_faction_id != faction || !tap->detected_by_target) return "";
  return (std::string(name.c_str()) + "   /   HOSTILE TAP DETECTED").c_str();
}

bool NcHubPurgeWiretap(int32_t id, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return false;
  auto next = g_rt.world_sim_state;
  const auto* tap = neon::sim::EspionageEngine::FindWiretapConst(next.espionage, id);
  if (tap == nullptr || tap->target_faction_id != ResolvePlayerFactionIdLocked() || !tap->detected_by_target) return false;
  std::vector<neon::sim::EspionageEvent> events;
  return g_rt.world_sim->Espionage().PurgeWiretap(next.espionage, id, game_seconds, events) &&
      SaveHubChangeLocked(std::move(next));
}

HubStrings NcHubActiveOps() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubStrings rows;
  if (!HubReadyLocked()) return rows;
  const auto faction = ResolvePlayerFactionIdLocked();
  const auto& state = g_rt.world_sim_state;
  const auto context = g_rt.world_sim->BuildEspionageContext(state);
  for (const auto& op : state.espionage.ops) {
    if (op.status != neon::sim::CovertOpStatus::Active || op.sponsor_faction_id != faction) continue;
    const auto time = op.in_world_player_contract ? "assigned to V" : std::to_string(op.hours_remaining) + "h remaining";
    const auto node = HubNodeNameLocked(op.target_node_id);
    const neon::sim::CovertOpRequest request{op.kind, op.sponsor_faction_id, op.target_faction_id,
        op.target_node_id, op.target_bloc_id, op.target_tech_category, op.target_party,
        op.contractor_tier, op.in_world_player_contract};
    const auto odds = g_rt.world_sim->Espionage().PreviewOpOdds(state.espionage, request, context);
    rows.EmplaceBack((std::string(neon::sim::CovertOpKindName(op.kind)) + "   /   " +
        node.c_str() + "   /   " + neon::sim::ContractorTierName(op.contractor_tier) + "   /   " +
        time + "   /   " + std::to_string(std::lround(odds.discovery_chance * 100.0)) + "% risk").c_str());
  }
  return rows;
}

HubIds NcHubTargetNodes(int32_t target) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubIds ids;
  if (!HubReadyLocked() || target <= 0 || target == ResolvePlayerFactionIdLocked()) return ids;
  for (const auto& node : g_rt.world_sim_state.territory.nodes) {
    if (node.controller_faction_id == target) ids.PushBack(node.node_id);
  }
  return ids;
}

// Hub op form: operation indexes the form's kind buttons.
std::optional<neon::sim::CovertOpRequest> HubCovertRequestLocked(
    int32_t node, int32_t operation, int32_t tier) {
  using Kind = neon::sim::CovertOpKind;
  constexpr std::array kinds = {Kind::Wiretap, Kind::SabotageNode, Kind::StealResearch,
                                Kind::FomentUnrest, Kind::AssassinateLieutenant,
                                Kind::ReconSweep, Kind::EliminateInformant};
  if (!HubReadyLocked() || operation < 0 || static_cast<size_t>(operation) >= kinds.size() ||
      tier < 0 || tier > kHubSelfOpTier) return std::nullopt;
  const auto faction = ResolvePlayerFactionIdLocked();
  const auto* target = neon::sim::TerritoryEngine::FindNodeConst(g_rt.world_sim_state.territory, node);
  if (faction <= 0 || target == nullptr || target->controller_faction_id <= 0 ||
      target->controller_faction_id == faction) return std::nullopt;
  neon::sim::CovertOpRequest req;
  req.kind = kinds[static_cast<size_t>(operation)];
  req.sponsor_faction_id = faction;
  req.target_faction_id = target->controller_faction_id;
  req.target_node_id = node;
  req.target_bloc_id = target->bloc_id;
  req.in_world_player_contract = tier == kHubSelfOpTier;
  req.contractor_tier = req.in_world_player_contract ? neon::sim::ContractorTier::Street
                                                     : static_cast<neon::sim::ContractorTier>(tier);
  return req;
}

Red::CString NcHubOpPreview(int32_t node, int32_t kind, int32_t tier) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto request = HubCovertRequestLocked(node, kind, tier);
  if (!request) return "Select a rival-controlled node.";
  const auto& state = g_rt.world_sim_state;
  const auto odds = g_rt.world_sim->Espionage().PreviewOpOdds(
      state.espionage, *request, g_rt.world_sim->BuildEspionageContext(state));
  char label[150];
  if (request->in_world_player_contract) {
    std::snprintf(label, sizeof(label), "You run it in Night City: a waypoint marks the job.\nCost  %.0f intel  +  E$ 0",
        odds.intel_cost);
    return label;
  }
  std::snprintf(label, sizeof(label), "%.0f%% success   /   %.0f%% discovery\nCost  %.0f intel  +  E$ %lld",
      odds.success_chance * 100.0, odds.discovery_chance * 100.0, odds.intel_cost,
      static_cast<long long>(odds.eddies_cost));
  return label;
}

Red::CString NcHubLaunchOp(int32_t node, int32_t kind, int32_t tier, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto request = HubCovertRequestLocked(node, kind, tier);
  if (!request) return "Select a rival-controlled node.";
  auto next = g_rt.world_sim_state;
  neon::sim::WorldSimStepResult events;
  const auto result = g_rt.world_sim->LaunchCovertOp(next, *request, game_seconds, events);
  if (!result.ok) return result.error.c_str();
  if (!SaveHubChangeLocked(std::move(next))) return "Operation could not be saved.";
  return request->in_world_player_contract ? "Operation assigned to V. Follow the waypoint."
                                           : "Covert operation launched.";
}

// Map/sim bridge: the world roster plus factions created during the playthrough.
HubIds NcHubOverviewFactions() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubIds ids;
  if (!HubReadyLocked()) return ids;
  for (const auto& faction : g_rt.world.Factions()) {
    if (faction.faction_id > 0 && faction.faction_id != neon::sim::kPoliticsScavFactionId) {
      ids.PushBack(faction.faction_id);
    }
  }
  for (const auto& faction : g_rt.world_sim_state.politics.factions) {
    if (faction.faction_id > 0 && faction.faction_id != neon::sim::kPoliticsScavFactionId &&
        g_rt.world.FindFaction(faction.faction_id) == nullptr) {
      ids.PushBack(faction.faction_id);
    }
  }
  return ids;
}

// Map/sim bridge: public technology levels and intelligence-gated rival research.
HubIds NcHubFactionTechTiers(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubIds tiers;
  if (!HubReadyLocked()) return tiers;
  const auto* faction =
      neon::sim::EconomyEngine::FindFactionConst(g_rt.world_sim_state.economy, faction_id);
  if (faction == nullptr) return tiers;
  for (const auto tier : faction->tech_tier) {
    tiers.PushBack(tier);
  }
  return tiers;
}

int32_t NcHubFactionResearchTarget(int32_t faction_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return -1;
  const auto viewer = ResolvePlayerFactionIdLocked();
  const auto& state = g_rt.world_sim_state;
  const auto& espionage = g_rt.world_sim->Espionage();
  if (viewer <= 0 ||
      espionage.GetVisibilityTier(state.espionage, viewer, faction_id) !=
          neon::sim::SpyVisibilityTier::Full) {
    return -1;
  }
  const auto* faction = neon::sim::EconomyEngine::FindFactionConst(state.economy, faction_id);
  if (faction == nullptr) return -1;

  // Core categories use their TechCategory index. Special follows the last core category.
  if (faction->research_focus_special) {
    return static_cast<int32_t>(faction->tech_tier.size());
  }
  const auto category = static_cast<size_t>(faction->research_focus);
  if (category >= faction->tech_tier.size() ||
      faction->tech_tier[category] >= neon::sim::kMaxFactionFieldedTier) {
    return -1;
  }
  return static_cast<int32_t>(category);
}

// Contract runner bridge (Milestone 2): reads and outcomes for ContractRunnerSystem.reds.
// Objectives come from neon::sim::CollectPlayerObjectives; geometry from the garrison anchors.
std::vector<neon::sim::PlayerObjective> RunnerObjectivesLocked() {
  if (!HubReadyLocked()) return {};
  return neon::sim::CollectPlayerObjectives(
      *g_rt.world_sim, g_rt.world_sim_state, ResolvePlayerFactionIdLocked());
}

const neon::sim::PlayerObjective* FindRunnerObjective(
    const std::vector<neon::sim::PlayerObjective>& objectives, int32_t contract_id, int32_t op_id) {
  for (const auto& o : objectives) {
    if (contract_id > 0 ? o.contract_id == contract_id : (o.contract_id == 0 && o.op_id == op_id)) {
      return &o;
    }
  }
  return nullptr;
}

HubIds NcRunnerContractIds() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubIds ids;
  for (const auto& o : RunnerObjectivesLocked()) {
    if (o.contract_id > 0) ids.PushBack(o.contract_id);
  }
  return ids;
}

HubIds NcRunnerInWorldOpIds() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubIds ids;
  for (const auto& o : RunnerObjectivesLocked()) {
    if (o.contract_id == 0) ids.PushBack(o.op_id);
  }
  return ids;
}

// ObjectiveMode, or -1 when the objective is gone.
int32_t NcRunnerObjectiveMode(int32_t contract_id, int32_t op_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto objectives = RunnerObjectivesLocked();
  const auto* o = FindRunnerObjective(objectives, contract_id, op_id);
  return o != nullptr ? static_cast<int32_t>(o->mode) : -1;
}

int32_t NcRunnerObjectiveNode(int32_t contract_id, int32_t op_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto objectives = RunnerObjectivesLocked();
  const auto* o = FindRunnerObjective(objectives, contract_id, op_id);
  return o != nullptr ? o->node_id : 0;
}

// BattleVerdict of the contract's linked sim battle.
int32_t NcRunnerContractVerdict(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return 0;
  return static_cast<int32_t>(neon::sim::JudgeContractBattle(g_rt.world_sim_state, contract_id));
}

Red::CString NcRunnerOpTitle(int32_t op_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "";
  const auto* op = neon::sim::EspionageEngine::FindOpConst(g_rt.world_sim_state.espionage, op_id);
  if (op == nullptr) return "";
  return (std::string(neon::sim::CovertOpKindName(op->kind)) + ": " +
          HubNodeNameLocked(op->target_node_id).c_str()).c_str();
}

// The objective waypoint (the anchor the sim picked for it, or the area centre when the node
// lacks that anchor). W carries the node's area radius; all zero means no place in the world.
RED4ext::Vector4 NcRunnerObjectivePoint(int32_t contract_id, int32_t op_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto objectives = RunnerObjectivesLocked();
  const auto* o = FindRunnerObjective(objectives, contract_id, op_id);
  if (o == nullptr || !EnsureWorldLoadedLocked()) return {};
  if (o->anchor == neon::sim::ObjectiveAnchor::HustleSite && o->site_id > 0) {
    const auto* site = g_rt.world.FindHustleSite(o->site_id);
    if (site == nullptr) return {};
    return {static_cast<float>(site->anchor_x), static_cast<float>(site->anchor_y),
            static_cast<float>(site->anchor_z), static_cast<float>(site->radius_m)};
  }
  const auto* n = g_rt.world.FindGarrisonNode(o->node_id);
  if (n == nullptr) return {};
  const auto point =
      neon::sim::ResolveObjectivePoint(*n, o->anchor, o->contract_id > 0 ? o->contract_id : o->op_id);
  return {static_cast<float>(point.x), static_cast<float>(point.y), static_cast<float>(point.z),
          static_cast<float>(n->area_radius_m)};
}

// ContractKind of the objective (standalone ops report the kind they map to), or -1 when gone.
// ContractRunnerSystem.reds picks its subtype HUD copy from this.
int32_t NcRunnerObjectiveSubtype(int32_t contract_id, int32_t op_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto objectives = RunnerObjectivesLocked();
  const auto* o = FindRunnerObjective(objectives, contract_id, op_id);
  return o != nullptr ? static_cast<int32_t>(o->subtype) : -1;
}

// Rises by one each time the node's marked informant dies (see NcGarrisonOnEntityDown).
int32_t NcRunnerNodeInformantGeneration(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto it = g_rt.garrison_overrides.find(node_id);
  return it != g_rt.garrison_overrides.end() ? static_cast<int32_t>(it->second.informant_generation)
                                             : 0;
}

// Rises by one each time the node's garrison boss dies (see NcGarrisonOnEntityDown).
int32_t NcRunnerNodeBossGeneration(int32_t node_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto it = g_rt.garrison_overrides.find(node_id);
  return it != g_rt.garrison_overrides.end() ? static_cast<int32_t>(it->second.boss_generation) : 0;
}

// Resolves a standalone in-world covert op with V's outcome. Empty string on success,
// otherwise the reason it was refused.
Red::CString NcEspionageResolveInWorldOp(
    int32_t op_id, bool success, bool discovered, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return "The world sim is unavailable.";
  auto next = g_rt.world_sim_state;
  neon::sim::WorldSimStepResult events;
  const auto res = neon::sim::ResolvePlayerCovertOp(
      *g_rt.world_sim, next, op_id, success, discovered, game_seconds, events);
  if (!res.ok) return res.error.c_str();
  return SaveHubChangeLocked(std::move(next)) ? "" : "The operation could not be saved.";
}

// Map/sim bridge: P-06 NCPD criminal bounty encounters (Gameplay/BountyEncounterSystem.reds).
// The sim owns the warrant; the script owns the live slice and reads the plan built here.
const neon::sim::DynamicContract* BountyContractLocked(int32_t contract_id) {
  if (!HubReadyLocked()) return nullptr;
  const auto* c = neon::sim::FactionAiEngine::FindContractConst(g_rt.world_sim_state.ai, contract_id);
  return (c != nullptr && c->kind == neon::sim::ContractKind::NcpdBounty) ? c : nullptr;
}

const neon::sim::GarrisonSpawnSlot* FindBountySlotLocked(int32_t contract_id, int32_t slot_index) {
  const auto it = g_rt.active_bounty_plans.find(contract_id);
  if (it == g_rt.active_bounty_plans.end() || slot_index < 0 ||
      static_cast<size_t>(slot_index) >= it->second.slots.size()) {
    return nullptr;
  }
  return &it->second.slots[static_cast<size_t>(slot_index)];
}

// Accepted NCPD warrants V is working.
HubIds NcBountyActiveIds() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubIds ids;
  if (!HubReadyLocked()) return ids;
  for (const auto& c : g_rt.world_sim_state.ai.contracts) {
    if (c.kind == neon::sim::ContractKind::NcpdBounty &&
        c.status == neon::sim::ContractStatus::Accepted) {
      ids.PushBack(c.contract_id);
    }
  }
  return ids;
}

bool NcContractIsBounty(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return BountyContractLocked(contract_id) != nullptr;
}

// Site anchor in XYZ and the site radius in W; W == 0 when the warrant has no loaded site.
RED4ext::Vector4 NcBountyGetSitePoint(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* c = BountyContractLocked(contract_id);
  if (c == nullptr || !EnsureWorldLoadedLocked()) return {};
  const auto* site = g_rt.world.FindHustleSite(c->target_site_id);
  if (site == nullptr) return {};
  return {static_cast<float>(site->anchor_x), static_cast<float>(site->anchor_y),
          static_cast<float>(site->anchor_z), static_cast<float>(site->radius_m)};
}

// Builds (or rebuilds, deterministically) the live encounter plan. Returns its slot count.
int32_t NcBountyBuildPlan(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* c = BountyContractLocked(contract_id);
  if (c == nullptr || c->status != neon::sim::ContractStatus::Accepted ||
      !EnsureWorldLoadedLocked()) {
    return 0;
  }
  const auto* site = g_rt.world.FindHustleSite(c->target_site_id);
  if (site == nullptr) return 0;
  const uint64_t seed = g_rt.world_sim_state.ai.rng_seed ^
                        (static_cast<uint64_t>(static_cast<uint32_t>(contract_id)) << 20U);
  auto plan = neon::sim::BuildBountyEncounterPlan(
      *site, contract_id, neon::sim::SanitizeBountyTier(c->bounty_tier), c->target_faction_id,
      c->bounty_target_name, seed);
  const auto count = static_cast<int32_t>(plan.slots.size());
  g_rt.active_bounty_plans[contract_id] = std::move(plan);
  return count;
}

// Drops the plan and every entity bound to it (after the script despawned them).
void NcBountyClearPlan(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.active_bounty_plans.erase(contract_id);
  std::erase_if(g_rt.bound_bounty_entities,
                [contract_id](const auto& kv) { return kv.second.contract_id == contract_id; });
}

// Save/load teardown: entity ids are transient, so the records go with the world.
void NcBountyForgetAll() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.active_bounty_plans.clear();
  g_rt.bound_bounty_entities.clear();
}

Red::CString NcBountyGetSlotRecordId(int32_t contract_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindBountySlotLocked(contract_id, slot_index);
  return s != nullptr ? Red::CString(s->record_id.c_str()) : Red::CString("");
}

int32_t NcBountyGetSlotPowerLevel(int32_t contract_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindBountySlotLocked(contract_id, slot_index);
  return s != nullptr ? s->power_level : 0;
}

// AssignmentKind: 0 boss seat (the target), 1 post, 2 patrol.
int32_t NcBountyGetSlotAssignment(int32_t contract_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindBountySlotLocked(contract_id, slot_index);
  return s != nullptr ? static_cast<int32_t>(s->assignment) : 1;
}

RED4ext::Vector4 NcBountyGetSlotPos(int32_t contract_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindBountySlotLocked(contract_id, slot_index);
  if (s == nullptr) return {};
  return {static_cast<float>(s->spawn_pos.x), static_cast<float>(s->spawn_pos.y),
          static_cast<float>(s->spawn_pos.z), 1.0f};
}

Red::CString NcBountyGetSlotSpotRef(int32_t contract_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindBountySlotLocked(contract_id, slot_index);
  return s != nullptr ? Red::CString(s->spot_ref.c_str()) : Red::CString("");
}

int32_t NcBountyGetSlotPatrolCount(int32_t contract_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindBountySlotLocked(contract_id, slot_index);
  return s != nullptr ? static_cast<int32_t>(s->patrol_points.size()) : 0;
}

RED4ext::Vector4 NcBountyGetSlotPatrolPoint(int32_t contract_id, int32_t slot_index, int32_t point_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* s = FindBountySlotLocked(contract_id, slot_index);
  if (s == nullptr || point_index < 0 ||
      static_cast<size_t>(point_index) >= s->patrol_points.size()) {
    return {};
  }
  const auto& p = s->patrol_points[static_cast<size_t>(point_index)];
  return {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z), 1.0f};
}

// Binds a live entity to its plan slot so scans show the warrant name (NcGarrisonGetEntityBossName)
// and the prevention hooks recognise it (NcBountyIsEntity).
void NcBountyBindEntity(uint64_t entity_hash, int32_t contract_id, int32_t slot_index) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (entity_hash == 0ULL) return;
  const auto* s = FindBountySlotLocked(contract_id, slot_index);
  if (s == nullptr) return;
  g_rt.bound_bounty_entities[entity_hash] =
      BoundBountyEntity{contract_id, slot_index, s->is_boss, s->boss_display_name};
}

void NcBountyUnbindEntity(uint64_t entity_hash) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.bound_bounty_entities.erase(entity_hash);
}

bool NcBountyIsEntity(uint64_t entity_hash) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.bound_bounty_entities.contains(entity_hash);
}

// Live and in-flight bounty units (bound at spawn), for the garrison's shared live-unit ceiling.
int32_t NcBountyBoundUnitCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return static_cast<int32_t>(g_rt.bound_bounty_entities.size());
}

// Closes an accepted warrant (Option B). Returns the eddies to credit to V's wallet (base plus
// the clear bonus when full_site_clear), 0 when refused. A closed warrant is no longer Accepted,
// so a repeat call never pays twice. The change applies only once it is saved.
int64_t NcBountyComplete(int32_t contract_id, bool full_site_clear, int32_t kills, int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return 0;
  const auto* pre = BountyContractLocked(contract_id);
  const std::optional<neon::sim::DynamicContract> pre_copy =
      pre != nullptr ? std::optional<neon::sim::DynamicContract>(*pre) : std::nullopt;
  auto next = g_rt.world_sim_state;
  neon::sim::WorldSimStepResult step_out;
  const auto res = neon::sim::CompleteBountyInWorld(
      *g_rt.world_sim, next, contract_id, /*succeeded=*/true, full_site_clear, kills, game_seconds,
      step_out);
  if (!res.ok) {
    LogWarn(("NcBountyComplete rejected: " + res.error).c_str());
    return 0;
  }
  if (!SaveHubChangeLocked(std::move(next))) return 0;
  if (pre_copy.has_value()) {
    EmitContractOutcomeCommsLocked(*pre_copy, true, !full_site_clear, false, res.total_eddies, game_seconds);
  }
  return res.total_eddies;
}

int32_t NcBountyGetStreetCred(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* c = BountyContractLocked(contract_id);
  return c != nullptr ? c->bounty_street_cred : 0;
}

int64_t NcBountyGetClearBonus(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* c = BountyContractLocked(contract_id);
  return c != nullptr ? c->bounty_clear_bonus : 0;
}

Red::CString NcBountyGetTargetName(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* c = BountyContractLocked(contract_id);
  return c != nullptr ? Red::CString(c->bounty_target_name.c_str()) : Red::CString("");
}

// "District — Sub-territory" of the warrant's hustle site.
Red::CString NcBountyGetLocation(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* c = BountyContractLocked(contract_id);
  if (c == nullptr || !EnsureWorldLoadedLocked()) return "";
  const auto* site = g_rt.world.FindHustleSite(c->target_site_id);
  if (site == nullptr) return "Unknown location";
  if (site->sub_territory_name.empty()) return site->district_name.c_str();
  return (site->district_name + " \xE2\x80\x94 " + site->sub_territory_name).c_str();
}

// Warrant classification and any standing penalty. Rewards are rendered separately.
Red::CString NcBountyGetBoardLine(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* c = BountyContractLocked(contract_id);
  if (c == nullptr) return "";
  const auto spec = neon::sim::GetBountyTierSpec(neon::sim::SanitizeBountyTier(c->bounty_tier));
  std::string line = spec.warrant_class;
  if (IsOwnFactionBountyLocked(*c)) {
    line += " \xC2\xB7 [OWN FACTION \xE2\x80\x94 STANDING PENALTY]";
  }
  return line.c_str();
}

// Last known V position, used to weight one bounty offer near V on the next board refresh.
void NcBountySetPlayerPos(float x, float y, float z) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  if (!HubReadyLocked()) return;
  auto& st = g_rt.world_sim_state;
  st.has_player_pos = true;
  st.player_x = x;
  st.player_y = y;
  st.player_z = z;
}

// NCPD Kiroshi Scanner Bounty Sync helpers.
int32_t NcBountyGetTargetContractByEntity(uint64_t entity_hash) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto it = g_rt.bound_bounty_entities.find(entity_hash);
  if (it == g_rt.bound_bounty_entities.end() || !it->second.is_target) {
    return 0;
  }
  return it->second.contract_id;
}

int32_t NcBountyGetTier(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* c = BountyContractLocked(contract_id);
  return c != nullptr ? static_cast<int32_t>(neon::sim::SanitizeBountyTier(c->bounty_tier)) : 0;
}

int32_t NcBountyGetRewardEddies(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* c = BountyContractLocked(contract_id);
  if (c == nullptr) return 0;
  const int64_t clamped = std::clamp<int64_t>(c->reward_eddies, 0, 2147483647LL);
  return static_cast<int32_t>(clamped);
}

HubStrings NcBountyGetCharges(int32_t contract_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubStrings out;
  const auto* c = BountyContractLocked(contract_id);
  if (c == nullptr) return out;
  int32_t crim_faction = c->target_faction_id;
  const auto pit = g_rt.active_bounty_plans.find(contract_id);
  if (pit != g_rt.active_bounty_plans.end() && pit->second.criminal_faction_id > 0) {
    crim_faction = pit->second.criminal_faction_id;
  }
  if (crim_faction <= 0) crim_faction = 7;
  const auto charges = neon::sim::BuildDeterministicBountyCharges(
      contract_id, crim_faction, neon::sim::SanitizeBountyTier(c->bounty_tier));
  for (const auto& ch : charges) {
    out.PushBack(Red::CString(ch.c_str()));
  }
  return out;
}

// Living Night City Phone SMS & Cultural Comms bridge.
int32_t NcCommsPopPendingToast() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.comms.PopPendingToastMessageId();
}

int32_t NcCommsGetUnreadCount() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.comms.UnreadCount();
}

HubIds NcCommsGetThreadIds() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubIds out;
  for (const auto& t : g_rt.comms.ListThreads()) {
    out.PushBack(t.thread_id);
  }
  return out;
}

HubStrings NcCommsGetThreadMeta(int32_t thread_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubStrings out;
  for (const auto& t : g_rt.comms.ListThreads()) {
    if (t.thread_id == thread_id) {
      out.PushBack(Red::CString(t.sender_name.c_str()));
      out.PushBack(Red::CString(t.sender_tag.c_str()));
      out.PushBack(Red::CString(t.portrait_key.c_str()));
      out.PushBack(Red::CString(t.subject.c_str()));
      out.PushBack(Red::CString(t.preview.c_str()));
      out.PushBack(Red::CString(t.flair.c_str()));
      out.PushBack(Red::CString(std::to_string(t.unread_count).c_str()));
      out.PushBack(Red::CString(std::to_string(t.contract_id).c_str()));
      out.PushBack(Red::CString(std::to_string(t.race_id).c_str()));
      out.PushBack(Red::CString(std::to_string(static_cast<int32_t>(t.latest_kind)).c_str()));
      break;
    }
  }
  return out;
}

uint32_t NcCommsGetThreadAccentRgba(int32_t thread_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  for (const auto& t : g_rt.comms.ListThreads()) {
    if (t.thread_id == thread_id) return t.accent_rgba;
  }
  return 0x38D9E8FFU;
}

HubIds NcCommsGetThreadMessageIds(int32_t thread_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubIds out;
  for (const auto* m : g_rt.comms.GetThreadMessages(thread_id)) {
    out.PushBack(m->message_id);
  }
  return out;
}

HubStrings NcCommsGetMessageFields(int32_t message_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  HubStrings out;
  const auto* m = g_rt.comms.FindMessage(message_id);
  if (m == nullptr) return out;
  out.PushBack(Red::CString(m->sender_name.c_str()));
  out.PushBack(Red::CString(m->sender_tag.c_str()));
  out.PushBack(Red::CString(m->portrait_key.c_str()));
  out.PushBack(Red::CString(m->subject.c_str()));
  out.PushBack(Red::CString(m->body.c_str()));
  out.PushBack(Red::CString(m->signoff.c_str()));
  out.PushBack(Red::CString(m->attachment_title.c_str()));
  out.PushBack(Red::CString(m->attachment_body.c_str()));
  out.PushBack(Red::CString(std::to_string(static_cast<int32_t>(m->kind)).c_str()));
  out.PushBack(Red::CString(std::to_string(m->delay_seconds).c_str()));
  out.PushBack(Red::CString(std::to_string(m->thread_id).c_str()));
  return out;
}

uint32_t NcCommsGetMessageAccentRgba(int32_t message_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* m = g_rt.comms.FindMessage(message_id);
  return m != nullptr ? m->accent_rgba : 0x38D9E8FFU;
}

int32_t NcCommsGetMessageGameSeconds(int32_t message_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  const auto* m = g_rt.comms.FindMessage(message_id);
  return m != nullptr ? m->game_seconds : 0;
}

bool NcCommsMarkThreadRead(int32_t thread_id) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  return g_rt.comms.MarkThreadRead(thread_id);
}

void NcCommsMarkAllRead() {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  g_rt.comms.MarkAllRead();
}

int32_t NcCommsEmitRaceBriefing(
    int32_t race_id,
    Red::CString race_name,
    Red::CString race_mode,
    Red::CString category,
    Red::CString district,
    Red::CString rival_name,
    Red::CString rival_car,
    int64_t buy_in,
    int64_t reward,
    int32_t laps,
    int32_t checkpoints,
    int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  neon::sim::CommsRaceInput in;
  in.race_id = race_id;
  in.race_name = race_name.c_str();
  in.race_mode = race_mode.c_str();
  in.category = category.c_str();
  in.district_name = district.c_str();
  in.rival_name = rival_name.c_str();
  in.rival_car = rival_car.c_str();
  in.buy_in_eddies = buy_in;
  in.reward_eddies = reward;
  in.laps = laps;
  in.checkpoints = checkpoints;
  in.game_seconds = game_seconds;
  return g_rt.comms.EmitRaceBriefing(in);
}

int32_t NcCommsEmitRaceOutcome(
    int32_t race_id,
    Red::CString race_name,
    Red::CString race_mode,
    Red::CString district,
    Red::CString rival_name,
    Red::CString rival_car,
    int64_t buy_in,
    int64_t reward,
    bool won,
    int32_t place,
    int64_t payout,
    int32_t takedowns,
    int32_t game_seconds) {
  std::lock_guard<std::mutex> lock(g_rt.mu);
  neon::sim::CommsRaceInput in;
  in.race_id = race_id;
  in.race_name = race_name.c_str();
  in.race_mode = race_mode.c_str();
  in.district_name = district.c_str();
  in.rival_name = rival_name.c_str();
  in.rival_car = rival_car.c_str();
  in.buy_in_eddies = buy_in;
  in.reward_eddies = reward;
  in.game_seconds = game_seconds;
  return g_rt.comms.EmitRaceOutcome(in, won, place, payout, takedowns);
}

} // namespace

#include "street_racing.hpp"

namespace {

// Street Racing bridge
struct StreetRacingBridgeState {
  std::mutex mu;
  neon::sim::StreetRacingEngine engine;
  std::string last_start_error;
  bool initialized = false;
};

StreetRacingBridgeState g_race;

void EnsureStreetRacingInitializedLocked() {
  if (!g_race.initialized) {
    g_race.initialized = true;
    std::string error;
    if (!g_race.engine.LoadEmbeddedTracks(&error)) {
      LogError(("Street racing catalog: " + error).c_str());
    }
  }
}

int32_t NcRaceGetTrackMode(int32_t track_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  EnsureStreetRacingInitializedLocked();
  const auto* t = g_race.engine.FindTrack(track_idx);
  return t ? static_cast<int32_t>(t->mode) : -1;
}

int32_t NcRaceGetTrackLaps(int32_t track_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  EnsureStreetRacingInitializedLocked();
  const auto* t = g_race.engine.FindTrack(track_idx);
  return t ? t->laps : 0;
}

Red::CString NcRaceGetTrackModeBadge(int32_t track_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  EnsureStreetRacingInitializedLocked();
  const auto* t = g_race.engine.FindTrack(track_idx);
  if (!t) return "";
  std::string badge = neon::sim::RaceModeName(t->mode);
  if (t->laps > 1) badge += " (" + std::to_string(t->laps) + " LAPS)";
  return Red::CString(badge.c_str());
}

std::string RaceRivalSummary(const neon::sim::RaceTrackDef* t) {
  std::string result;
  if (t) for (const auto& rival : t->rivals) {
    if (!result.empty()) result += "  /  ";
    result += rival.name + " — " + rival.car_name;
  }
  return result;
}

Red::CString NcRaceGetTrackRivalSummary(int32_t track_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  EnsureStreetRacingInitializedLocked();
  return Red::CString(RaceRivalSummary(g_race.engine.FindTrack(track_idx)).c_str());
}

Red::CString NcRaceGetActiveModeName() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto* t = g_race.engine.ActiveTrack();
  return t ? neon::sim::RaceModeName(t->mode) : "";
}

Red::CString NcRaceGetActiveRivalSummary() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return Red::CString(RaceRivalSummary(g_race.engine.ActiveTrack()).c_str());
}

Red::CString NcRaceGetLastCompletedEvent() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return Red::CString(g_race.engine.LastCompletedEvent().c_str());
}

uint32_t NcRaceGetCompletedEventSequence() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.CompletedEventSequence();
}

float NcRaceGetUpcomingTurnDistanceM() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return static_cast<float>(g_race.engine.UpcomingTurnDistanceM());
}

int32_t NcRaceGetPlayerLap() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.PlayerLap();
}

Red::CString NcRaceGetUpcomingTurnName() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return neon::sim::RaceTurnName(g_race.engine.UpcomingTurn());
}

int32_t NcRaceGetUpcomingTurn() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return static_cast<int32_t>(g_race.engine.UpcomingTurn());
}

RED4ext::Vector4 NcRaceGetNextCheckpointPos() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  if (g_race.engine.PlayerCheckpointIndex() + 1 >= g_race.engine.TotalCheckpoints()) return {};
  const auto p = g_race.engine.CheckpointPoint(1);
  return {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z), 1.0f};
}

Red::CString NcRaceGetRivalGunnerRecord(int32_t rival_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto* rival = g_race.engine.FindRival(rival_idx);
  return rival ? Red::CString(rival->profile.gunner_record.c_str()) : Red::CString("");
}

void NcRaceRecordRivalWreck(int32_t rival_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  g_race.engine.RecordRivalWreck(rival_idx);
}

int32_t NcRaceGetTakedowns() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.Takedowns();
}

int32_t NcRaceGetTrackPrize(int32_t track_idx, int32_t place) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  EnsureStreetRacingInitializedLocked();
  const auto* t = g_race.engine.FindTrack(track_idx);
  return t ? neon::sim::ComputeRacePayout(*t, place) : 0;
}

int32_t NcRaceGetTrackCount() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  EnsureStreetRacingInitializedLocked();
  return g_race.engine.TrackCount();
}

Red::CString NcRaceGetTrackId(int32_t track_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  EnsureStreetRacingInitializedLocked();
  const auto* t = g_race.engine.FindTrack(track_idx);
  return t != nullptr ? Red::CString(t->id.c_str()) : Red::CString("");
}

Red::CString NcRaceGetTrackName(int32_t track_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  EnsureStreetRacingInitializedLocked();
  const auto* t = g_race.engine.FindTrack(track_idx);
  return t != nullptr ? Red::CString(t->name.c_str()) : Red::CString("");
}

Red::CString NcRaceGetTrackDistrict(int32_t track_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  EnsureStreetRacingInitializedLocked();
  const auto* t = g_race.engine.FindTrack(track_idx);
  return t != nullptr ? Red::CString(t->district.c_str()) : Red::CString("");
}

int32_t NcRaceGetTrackEntryFee(int32_t track_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  EnsureStreetRacingInitializedLocked();
  const auto* t = g_race.engine.FindTrack(track_idx);
  return t != nullptr ? t->entry_fee : 0;
}

float NcRaceGetTrackLengthM(int32_t track_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  EnsureStreetRacingInitializedLocked();
  const auto* t = g_race.engine.FindTrack(track_idx);
  return t != nullptr ? static_cast<float>(t->total_length_m) : 0.0f;
}

RED4ext::Vector4 NcRaceGetTrackStartPos(int32_t track_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  EnsureStreetRacingInitializedLocked();
  const auto* t = g_race.engine.FindTrack(track_idx);
  if (t == nullptr || t->route_nodes.empty()) return RED4ext::Vector4{0.0f, 0.0f, 0.0f, 0.0f};
  const auto& p = t->route_nodes.front().pos;
  return RED4ext::Vector4{static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z), 1.0f};
}

int32_t NcRaceFindNearestStart(float x, float y, float z) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  EnsureStreetRacingInitializedLocked();
  return g_race.engine.FindNearestStartTrack(x, y, z);
}

int32_t NcRaceStart(int32_t track_idx, int64_t player_wallet_eddies) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  EnsureStreetRacingInitializedLocked();
  g_race.last_start_error.clear();
  return g_race.engine.StartRace(track_idx, player_wallet_eddies, &g_race.last_start_error);
}

Red::CString NcRaceGetStartError() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return Red::CString(g_race.last_start_error.c_str());
}

bool NcRaceAbort(const Red::CString& reason) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const char* msg = reason.c_str() != nullptr ? reason.c_str() : "Race aborted";
  return g_race.engine.AbortRace(msg);
}

void NcRaceResetToIdle() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  g_race.engine.ResetToIdle();
}

void NcRaceClearSession() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  g_race.engine.ClearSessionState();
}

void NcRaceUpdateRival(
    int32_t rival_idx,
    float x,
    float y,
    float z,
    bool ready,
    bool alive) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  g_race.engine.UpdateRivalTelemetry(rival_idx, x, y, z, ready, alive);
}

uint32_t NcRaceStep(
    float dt_sec,
    float px,
    float py,
    float pz,
    bool in_vehicle) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto ev = g_race.engine.Step(dt_sec, px, py, pz, in_vehicle);
  uint32_t mask = 0U;
  if (ev.entered_countdown) mask |= (1U << 0U);
  if (ev.countdown_beep) mask |= (1U << 1U);
  if (ev.race_started) mask |= (1U << 2U);
  if (ev.player_passed_checkpoint) mask |= (1U << 3U);
  if (ev.player_finished) mask |= (1U << 4U);
  if (ev.race_aborted) mask |= (1U << 5U);
  if (ev.recovery_requested) mask |= (1U << 6U);
  if (ev.grid_failed) mask |= (1U << 7U);
  return mask;
}

int32_t NcRaceGetPhase() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return static_cast<int32_t>(g_race.engine.Phase());
}

int32_t NcRaceGetActiveTrackIndex() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.ActiveTrackIndex();
}

Red::CString NcRaceGetActiveTrackName() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto* t = g_race.engine.ActiveTrack();
  return t != nullptr ? Red::CString(t->name.c_str()) : Red::CString("");
}

float NcRaceGetCountdownSec() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.CountdownSec();
}

float NcRaceGetGoBannerSec() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.GoBannerRemainingSec();
}

float NcRaceGetElapsedSec() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.ElapsedSec();
}

Red::CString NcRaceGetFormattedTime() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const std::string s = neon::sim::FormatRaceTime(g_race.engine.ElapsedSec());
  return Red::CString(s.c_str());
}

int32_t NcRaceGetPlayerPosition() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.PlayerPosition();
}

int32_t NcRaceGetTotalRacers() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.TotalRacers();
}

int32_t NcRaceGetPlayerCheckpoint() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.PlayerCheckpointIndex();
}

int32_t NcRaceGetTotalCheckpoints() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.TotalCheckpoints();
}

RED4ext::Vector4 NcRaceGetActiveCheckpointPos() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  if (g_race.engine.PlayerCheckpointIndex() >= g_race.engine.TotalCheckpoints()) return {};
  const auto p = g_race.engine.CheckpointPoint();
  return {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z), 1.0f};
}

float NcRaceGetPlayerDistToNextCp() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return static_cast<float>(g_race.engine.PlayerDistanceToNextCp());
}

bool NcRaceIsWrongWay() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.IsWrongWay();
}

bool NcRaceIsOffTrack() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.IsOffTrack();
}

float NcRaceGetOutOfVehicleRemSec() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.OutOfVehicleRemainingSec();
}

RED4ext::Vector4 NcRaceGetRecoveryPos() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto pose = g_race.engine.GetPlayerRecoveryPose();
  return RED4ext::Vector4{
      static_cast<float>(pose.pos.x),
      static_cast<float>(pose.pos.y),
      static_cast<float>(pose.pos.z),
      1.0f};
}

float NcRaceGetRecoveryYaw() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return static_cast<float>(g_race.engine.GetPlayerRecoveryPose().yaw_deg);
}

int32_t NcRaceGetRivalCount() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return static_cast<int32_t>(g_race.engine.Rivals().size());
}

Red::CString NcRaceGetRivalVehicleRecord(int32_t rival_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto* r = g_race.engine.FindRival(rival_idx);
  return r != nullptr ? Red::CString(r->profile.vehicle_record.c_str()) : Red::CString("");
}

Red::CString NcRaceGetRivalDriverRecord(int32_t rival_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto* r = g_race.engine.FindRival(rival_idx);
  return r != nullptr ? Red::CString(r->profile.driver_record.c_str()) : Red::CString("");
}

RED4ext::Vector4 NcRaceGetRivalGridPos(int32_t rival_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto* r = g_race.engine.FindRival(rival_idx);
  if (r == nullptr) return RED4ext::Vector4{0.0f, 0.0f, 0.0f, 0.0f};
  return RED4ext::Vector4{
      static_cast<float>(r->grid_pose.pos.x),
      static_cast<float>(r->grid_pose.pos.y),
      static_cast<float>(r->grid_pose.pos.z),
      1.0f};
}

float NcRaceGetRivalGridYaw(int32_t rival_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto* r = g_race.engine.FindRival(rival_idx);
  return r != nullptr ? static_cast<float>(r->grid_pose.yaw_deg) : 0.0f;
}

RED4ext::Vector4 NcRaceGetRivalLookaheadPos(int32_t rival_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto* r = g_race.engine.FindRival(rival_idx);
  if (r == nullptr) return RED4ext::Vector4{0.0f, 0.0f, 0.0f, 0.0f};
  return RED4ext::Vector4{
      static_cast<float>(r->lookahead_pos.x),
      static_cast<float>(r->lookahead_pos.y),
      static_cast<float>(r->lookahead_pos.z),
      1.0f};
}

float NcRaceGetRivalLookaheadSpeed(int32_t rival_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto* r = g_race.engine.FindRival(rival_idx);
  return r != nullptr ? r->lookahead_speed_mps : 0.0f;
}

float NcRaceGetRivalLookaheadMinSpeed(int32_t rival_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto* r = g_race.engine.FindRival(rival_idx);
  return r != nullptr ? r->lookahead_min_speed_mps : 0.0f;
}

bool NcRaceGetRivalClearTraffic(int32_t rival_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto* r = g_race.engine.FindRival(rival_idx);
  return r != nullptr && r->clear_traffic;
}

bool NcRaceGetRivalFinished(int32_t rival_idx) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto* r = g_race.engine.FindRival(rival_idx);
  return r != nullptr && r->finished;
}

int32_t NcRaceGetFinishPlace() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.LastFinishSummary().finish_place;
}

int32_t NcRaceGetFinishPayout() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.LastFinishSummary().payout_eddies;
}

int32_t NcRaceGetFinishStreetCred() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.LastFinishSummary().street_cred_xp;
}

bool NcRaceGetFinishIsNewBest() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return g_race.engine.LastFinishSummary().new_personal_best;
}

Red::CString NcRaceGetFinishTimeFormatted() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const std::string s = neon::sim::FormatRaceTime(g_race.engine.LastFinishSummary().elapsed_sec);
  return Red::CString(s.c_str());
}

Red::CString NcRaceGetFinishBestFormatted() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const float best = g_race.engine.LastFinishSummary().personal_best_sec;
  if (best <= 0.0f) return Red::CString("--:--.-");
  const std::string s = neon::sim::FormatRaceTime(best);
  return Red::CString(s.c_str());
}

Red::CString NcRaceGetAbortReason() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  return Red::CString(g_race.engine.LastFinishSummary().abort_reason.c_str());
}

RED4ext::Vector4 NcRaceGetGuidePosition() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  const auto p = g_race.engine.PlayerGuidePoint();
  return RED4ext::Vector4{static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z), 1.0f};
}

void NcRaceResetPlayerSample() {
  std::lock_guard<std::mutex> lock(g_race.mu);
  g_race.engine.ResetPlayerSample();
}

void NcRaceRestoreBestTime(int32_t track_idx, float seconds) {
  std::lock_guard<std::mutex> lock(g_race.mu);
  g_race.engine.RestoreBestTime(track_idx, seconds);
}

Red::CString NcRaceFormatTime(float seconds) {
  return Red::CString(neon::sim::FormatRaceTime(seconds).c_str());
}

int32_t NcRaceGetTrackTopPrize(int32_t track_idx) {
  return NcRaceGetTrackPrize(track_idx, 1);
}

} // namespace

RTTI_DEFINE_GLOBALS({
  RTTI_FUNCTION(NcCoreVersion, "NeonAscendancy.Core.NcCoreVersion");
  RTTI_FUNCTION(NcLogInfo, "NeonAscendancy.Core.NcLogInfo");
  RTTI_FUNCTION(NcResolveNodeRefByHash, "NeonAscendancy.Core.NcResolveNodeRefByHash");
  RTTI_FUNCTION(NcHashNodeRefPath, "NeonAscendancy.Core.NcHashNodeRefPath");
  RTTI_FUNCTION(NcNodeRefFromHash, "NeonAscendancy.Core.NcNodeRefFromHash");
  RTTI_FUNCTION(NcSetSanitizerActive, "NeonAscendancy.Core.NcSetSanitizerActive");
  RTTI_FUNCTION(NcIsSanitizerActive, "NeonAscendancy.Core.NcIsSanitizerActive");
  RTTI_FUNCTION(NcSetAscendancyStartPending, "NeonAscendancy.Core.NcSetAscendancyStartPending");
  RTTI_FUNCTION(NcIsAscendancyStartPending, "NeonAscendancy.Core.NcIsAscendancyStartPending");
  RTTI_FUNCTION(NcArmAscendancyStart, "NeonAscendancy.Core.NcArmAscendancyStart");
  RTTI_FUNCTION(NcDisarmAscendancyStart, "NeonAscendancy.Core.NcDisarmAscendancyStart");
  RTTI_FUNCTION(NcIsSuppressedVanillaMappinVariant, "NeonAscendancy.Core.NcIsSuppressedVanillaMappinVariant");
  RTTI_FUNCTION(NcClearControlCenterPins, "NeonAscendancy.Core.NcClearControlCenterPins");
  RTTI_FUNCTION(NcBindControlCenterPin, "NeonAscendancy.Core.NcBindControlCenterPin");
  RTTI_FUNCTION(NcLookupControlCenterPin, "NeonAscendancy.Core.NcLookupControlCenterPin");
  RTTI_FUNCTION(NcGetBoundControlCenterPinCount, "NeonAscendancy.Core.NcGetBoundControlCenterPinCount");
  RTTI_FUNCTION(NcGetSafeSanctuaryCount, "NeonAscendancy.Core.NcGetSafeSanctuaryCount");
  RTTI_FUNCTION(NcPollHudNotice, "NeonAscendancy.Core.NcPollHudNotice");
  RTTI_FUNCTION(NcEvaluateSanitizer, "NeonAscendancy.Core.NcEvaluateSanitizer");
  RTTI_FUNCTION(NcGetEraName, "NeonAscendancy.Core.NcGetEraName");
  RTTI_FUNCTION(NcClearSafeSanctuaries, "NeonAscendancy.Core.NcClearSafeSanctuaries");
  RTTI_FUNCTION(NcRegisterSafeSanctuaryPin, "NeonAscendancy.Core.NcRegisterSafeSanctuaryPin");
  RTTI_FUNCTION(NcIsAllowedSafeZone, "NeonAscendancy.Core.NcIsAllowedSafeZone");
  RTTI_FUNCTION(NcSessionBegin, "NeonAscendancy.Core.NcSessionBegin");
  RTTI_FUNCTION(NcSessionGetPlaythroughIdHi, "NeonAscendancy.Core.NcSessionGetPlaythroughIdHi");
  RTTI_FUNCTION(NcSessionGetPlaythroughIdLo, "NeonAscendancy.Core.NcSessionGetPlaythroughIdLo");
  RTTI_FUNCTION(NcSessionCurrentRevision, "NeonAscendancy.Core.NcSessionCurrentRevision");
  RTTI_FUNCTION(NcSessionEnd, "NeonAscendancy.Core.NcSessionEnd");
  RTTI_FUNCTION(NcGetControlCenterCount, "NeonAscendancy.Core.NcGetControlCenterCount");
  RTTI_FUNCTION(NcGetControlCenterSubTerritoryId, "NeonAscendancy.Core.NcGetControlCenterSubTerritoryId");
  RTTI_FUNCTION(NcGetControlCenterId, "NeonAscendancy.Core.NcGetControlCenterId");
  RTTI_FUNCTION(NcGetControlCenterX, "NeonAscendancy.Core.NcGetControlCenterX");
  RTTI_FUNCTION(NcGetControlCenterY, "NeonAscendancy.Core.NcGetControlCenterY");
  RTTI_FUNCTION(NcGetControlCenterZ, "NeonAscendancy.Core.NcGetControlCenterZ");
  RTTI_FUNCTION(NcClearFactionHqPins, "NeonAscendancy.Core.NcClearFactionHqPins");
  RTTI_FUNCTION(NcBindFactionHqPin, "NeonAscendancy.Core.NcBindFactionHqPin");
  RTTI_FUNCTION(NcLookupFactionHqPin, "NeonAscendancy.Core.NcLookupFactionHqPin");
  RTTI_FUNCTION(NcGetFactionHqCount, "NeonAscendancy.Core.NcGetFactionHqCount");
  RTTI_FUNCTION(NcGetFactionHqFactionId, "NeonAscendancy.Core.NcGetFactionHqFactionId");
  RTTI_FUNCTION(NcGetFactionHqX, "NeonAscendancy.Core.NcGetFactionHqX");
  RTTI_FUNCTION(NcGetFactionHqY, "NeonAscendancy.Core.NcGetFactionHqY");
  RTTI_FUNCTION(NcGetFactionHqZ, "NeonAscendancy.Core.NcGetFactionHqZ");
  RTTI_FUNCTION(NcGetFactionHqTooltipTitle, "NeonAscendancy.Core.NcGetFactionHqTooltipTitle");
  RTTI_FUNCTION(NcGetFactionHqTooltipDesc, "NeonAscendancy.Core.NcGetFactionHqTooltipDesc");
  RTTI_FUNCTION(NcGetSubTerritoryOwner, "NeonAscendancy.Core.NcGetSubTerritoryOwner");
  RTTI_FUNCTION(NcGetFactionColorRgba, "NeonAscendancy.Core.NcGetFactionColorRgba");
  RTTI_FUNCTION(NcGetControlCenterTooltipTitle, "NeonAscendancy.Core.NcGetControlCenterTooltipTitle");
  RTTI_FUNCTION(NcGetControlCenterTooltipDesc, "NeonAscendancy.Core.NcGetControlCenterTooltipDesc");
  RTTI_FUNCTION(NcLookupSubTerritoryAt, "NeonAscendancy.Core.NcLookupSubTerritoryAt");
  RTTI_FUNCTION(NcFindBestSubTerritoryAt, "NeonAscendancy.Core.NcFindBestSubTerritoryAt");
  RTTI_FUNCTION(NcHasPlayerOrg, "NeonAscendancy.Core.NcHasPlayerOrg");
  RTTI_FUNCTION(NcGetPlayerOrgName, "NeonAscendancy.Core.NcGetPlayerOrgName");
  RTTI_FUNCTION(NcGetPlayerOwnedCount, "NeonAscendancy.Core.NcGetPlayerOwnedCount");
  RTTI_FUNCTION(NcGetPlayerCycleIncome, "NeonAscendancy.Core.NcGetPlayerCycleIncome");
  RTTI_FUNCTION(NcGetPlayerTreasury, "NeonAscendancy.Core.NcGetPlayerTreasury");
  RTTI_FUNCTION(NcOfferCombatMission, "NeonAscendancy.Core.NcOfferCombatMission");
  RTTI_FUNCTION(NcOfferNearestRivalMission, "NeonAscendancy.Core.NcOfferNearestRivalMission");
  RTTI_FUNCTION(NcCompleteMission, "NeonAscendancy.Core.NcCompleteMission");
  RTTI_FUNCTION(NcOnNpcIncapacitated, "NeonAscendancy.Core.NcOnNpcIncapacitated");
  RTTI_FUNCTION(NcAdvanceTime, "NeonAscendancy.Core.NcAdvanceTime");
  RTTI_FUNCTION(NcGetActiveMissionId, "NeonAscendancy.Core.NcGetActiveMissionId");
  RTTI_FUNCTION(NcGetActiveMissionSubTerritoryId, "NeonAscendancy.Core.NcGetActiveMissionSubTerritoryId");
  RTTI_FUNCTION(NcGetActiveMissionTargetX, "NeonAscendancy.Core.NcGetActiveMissionTargetX");
  RTTI_FUNCTION(NcGetActiveMissionTargetY, "NeonAscendancy.Core.NcGetActiveMissionTargetY");
  RTTI_FUNCTION(NcGetActiveMissionTargetZ, "NeonAscendancy.Core.NcGetActiveMissionTargetZ");
  RTTI_FUNCTION(NcFormatStatusSummary, "NeonAscendancy.Core.NcFormatStatusSummary");
  RTTI_FUNCTION(NcFactionSetTechTiers, "NeonAscendancy.Core.NcFactionSetTechTiers");
  RTTI_FUNCTION(NcFactionGetWeaponsTier, "NeonAscendancy.Core.NcFactionGetWeaponsTier");
  RTTI_FUNCTION(NcFactionGetCyberwareTier, "NeonAscendancy.Core.NcFactionGetCyberwareTier");
  RTTI_FUNCTION(NcFactionSetVehiclesTier, "NeonAscendancy.Core.NcFactionSetVehiclesTier");
  RTTI_FUNCTION(NcFactionGetVehiclesTier, "NeonAscendancy.Core.NcFactionGetVehiclesTier");
  RTTI_FUNCTION(NcFactionSetRoboticsTier, "NeonAscendancy.Core.NcFactionSetRoboticsTier");
  RTTI_FUNCTION(NcFactionGetRoboticsTier, "NeonAscendancy.Core.NcFactionGetRoboticsTier");
  RTTI_FUNCTION(NcGarrisonGetNodeCount, "NeonAscendancy.Core.NcGarrisonGetNodeCount");
  RTTI_FUNCTION(NcGarrisonGetEnabledCount, "NeonAscendancy.Core.NcGarrisonGetEnabledCount");
  RTTI_FUNCTION(NcGarrisonFindNearestEnabledNode, "NeonAscendancy.Core.NcGarrisonFindNearestEnabledNode");
  RTTI_FUNCTION(NcGarrisonQueryEnabledNodesInRange, "NeonAscendancy.Core.NcGarrisonQueryEnabledNodesInRange");
  RTTI_FUNCTION(NcGarrisonGetRangeQueryNodeId, "NeonAscendancy.Core.NcGarrisonGetRangeQueryNodeId");
  RTTI_FUNCTION(NcGarrisonGetNodeAreaRadius, "NeonAscendancy.Core.NcGarrisonGetNodeAreaRadius");
  RTTI_FUNCTION(NcGarrisonGetNodeBossSpotRef, "NeonAscendancy.Core.NcGarrisonGetNodeBossSpotRef");
  RTTI_FUNCTION(NcGarrisonFindNodeByCode, "NeonAscendancy.Core.NcGarrisonFindNodeByCode");
  RTTI_FUNCTION(NcGarrisonGetNodeCode, "NeonAscendancy.Core.NcGarrisonGetNodeCode");
  RTTI_FUNCTION(NcGarrisonGetNodeDisplayName, "NeonAscendancy.Core.NcGarrisonGetNodeDisplayName");
  RTTI_FUNCTION(NcGarrisonGetNodeAreaX, "NeonAscendancy.Core.NcGarrisonGetNodeAreaX");
  RTTI_FUNCTION(NcGarrisonGetNodeAreaY, "NeonAscendancy.Core.NcGarrisonGetNodeAreaY");
  RTTI_FUNCTION(NcGarrisonGetNodeAreaZ, "NeonAscendancy.Core.NcGarrisonGetNodeAreaZ");
  RTTI_FUNCTION(NcGarrisonGetNodeFactionId, "NeonAscendancy.Core.NcGarrisonGetNodeFactionId");
  RTTI_FUNCTION(NcGarrisonSetNodeController, "NeonAscendancy.Core.NcGarrisonSetNodeController");
  RTTI_FUNCTION(NcGarrisonSetNodeEnabled, "NeonAscendancy.Core.NcGarrisonSetNodeEnabled");
  RTTI_FUNCTION(NcGarrisonBuildPlan, "NeonAscendancy.Core.NcGarrisonBuildPlan");
  RTTI_FUNCTION(NcGarrisonClearPlan, "NeonAscendancy.Core.NcGarrisonClearPlan");
  RTTI_FUNCTION(NcGarrisonGetSlotRecordId, "NeonAscendancy.Core.NcGarrisonGetSlotRecordId");
  RTTI_FUNCTION(NcGarrisonGetSlotPowerLevel, "NeonAscendancy.Core.NcGarrisonGetSlotPowerLevel");
  RTTI_FUNCTION(NcGarrisonGetSlotAssignment, "NeonAscendancy.Core.NcGarrisonGetSlotAssignment");
  RTTI_FUNCTION(NcGarrisonGetSlotIsBoss, "NeonAscendancy.Core.NcGarrisonGetSlotIsBoss");
  RTTI_FUNCTION(NcGarrisonGetSlotX, "NeonAscendancy.Core.NcGarrisonGetSlotX");
  RTTI_FUNCTION(NcGarrisonGetSlotY, "NeonAscendancy.Core.NcGarrisonGetSlotY");
  RTTI_FUNCTION(NcGarrisonGetSlotZ, "NeonAscendancy.Core.NcGarrisonGetSlotZ");
  RTTI_FUNCTION(NcGarrisonGetSlotPatrolCount, "NeonAscendancy.Core.NcGarrisonGetSlotPatrolCount");
  RTTI_FUNCTION(NcGarrisonGetSlotPatrolX, "NeonAscendancy.Core.NcGarrisonGetSlotPatrolX");
  RTTI_FUNCTION(NcGarrisonGetSlotPatrolY, "NeonAscendancy.Core.NcGarrisonGetSlotPatrolY");
  RTTI_FUNCTION(NcGarrisonGetSlotPatrolZ, "NeonAscendancy.Core.NcGarrisonGetSlotPatrolZ");
  RTTI_FUNCTION(NcGarrisonGetSlotPatrolRouteId, "NeonAscendancy.Core.NcGarrisonGetSlotPatrolRouteId");
  RTTI_FUNCTION(NcGarrisonGetSlotPatrolPingPong, "NeonAscendancy.Core.NcGarrisonGetSlotPatrolPingPong");
  RTTI_FUNCTION(NcGarrisonGetSlotRole, "NeonAscendancy.Core.NcGarrisonGetSlotRole");
  RTTI_FUNCTION(NcGarrisonGetSlotSpotRef, "NeonAscendancy.Core.NcGarrisonGetSlotSpotRef");
  RTTI_FUNCTION(NcGarrisonGetSlotIsOffDuty, "NeonAscendancy.Core.NcGarrisonGetSlotIsOffDuty");
  RTTI_FUNCTION(NcGarrisonNotifyBossDied, "NeonAscendancy.Core.NcGarrisonNotifyBossDied");
  RTTI_FUNCTION(NcGarrisonGetPersonCount, "NeonAscendancy.Core.NcGarrisonGetPersonCount");
  RTTI_FUNCTION(NcGarrisonBindEntity, "NeonAscendancy.Core.NcGarrisonBindEntity");
  RTTI_FUNCTION(NcGarrisonUnbindEntity, "NeonAscendancy.Core.NcGarrisonUnbindEntity");
  RTTI_FUNCTION(NcGarrisonGetEntityBossName, "NeonAscendancy.Core.NcGarrisonGetEntityBossName");
  RTTI_FUNCTION(NcGarrisonGetEntityAssignment, "NeonAscendancy.Core.NcGarrisonGetEntityAssignment");
  RTTI_FUNCTION(NcGarrisonOnEntityDown, "NeonAscendancy.Core.NcGarrisonOnEntityDown");
  RTTI_FUNCTION(NcAssaultStart, "NeonAscendancy.Core.NcAssaultStart");
  RTTI_FUNCTION(NcAssaultStartForBattle, "NeonAscendancy.Core.NcAssaultStartForBattle");
  RTTI_FUNCTION(NcAssaultGetBattleId, "NeonAscendancy.Core.NcAssaultGetBattleId");
  RTTI_FUNCTION(NcAssaultAbort, "NeonAscendancy.Core.NcAssaultAbort");
  RTTI_FUNCTION(NcAssaultIsActive, "NeonAscendancy.Core.NcAssaultIsActive");
  RTTI_FUNCTION(NcAssaultGetPhase, "NeonAscendancy.Core.NcAssaultGetPhase");
  RTTI_FUNCTION(NcAssaultGetPhaseName, "NeonAscendancy.Core.NcAssaultGetPhaseName");
  RTTI_FUNCTION(NcAssaultGetLiftStateName, "NeonAscendancy.Core.NcAssaultGetLiftStateName");
  RTTI_FUNCTION(NcAssaultGetRequiresLift, "NeonAscendancy.Core.NcAssaultGetRequiresLift");
  RTTI_FUNCTION(NcAssaultGetLiftBoardedCount, "NeonAscendancy.Core.NcAssaultGetLiftBoardedCount");
  RTTI_FUNCTION(NcAssaultGetLiftArrivedCount, "NeonAscendancy.Core.NcAssaultGetLiftArrivedCount");
  RTTI_FUNCTION(NcAssaultGetLiftRidersCarried, "NeonAscendancy.Core.NcAssaultGetLiftRidersCarried");
  RTTI_FUNCTION(NcAssaultGetAttackerWaitingForLift, "NeonAscendancy.Core.NcAssaultGetAttackerWaitingForLift");
  RTTI_FUNCTION(NcAssaultGetLiftRidersPlaced, "NeonAscendancy.Core.NcAssaultGetLiftRidersPlaced");
  RTTI_FUNCTION(NcAssaultGetLiftExitTeleports, "NeonAscendancy.Core.NcAssaultGetLiftExitTeleports");
  RTTI_FUNCTION(NcMovingPlatformAttach, "NeonAscendancy.Core.NcMovingPlatformAttach");
  RTTI_FUNCTION(NcAssaultGetTargetNodeId, "NeonAscendancy.Core.NcAssaultGetTargetNodeId");
  RTTI_FUNCTION(NcAssaultGetAttackerFactionId, "NeonAscendancy.Core.NcAssaultGetAttackerFactionId");
  RTTI_FUNCTION(NcAssaultGetSquadCount, "NeonAscendancy.Core.NcAssaultGetSquadCount");
  RTTI_FUNCTION(NcAssaultGetAliveAttackers, "NeonAscendancy.Core.NcAssaultGetAliveAttackers");
  RTTI_FUNCTION(NcAssaultGetAliveDefenders, "NeonAscendancy.Core.NcAssaultGetAliveDefenders");
  RTTI_FUNCTION(NcAssaultGetSlotRecordId, "NeonAscendancy.Core.NcAssaultGetSlotRecordId");
  RTTI_FUNCTION(NcAssaultGetSlotPowerLevel, "NeonAscendancy.Core.NcAssaultGetSlotPowerLevel");
  RTTI_FUNCTION(NcAssaultGetSlotSpawnX, "NeonAscendancy.Core.NcAssaultGetSlotSpawnX");
  RTTI_FUNCTION(NcAssaultGetSlotSpawnY, "NeonAscendancy.Core.NcAssaultGetSlotSpawnY");
  RTTI_FUNCTION(NcAssaultGetSlotSpawnZ, "NeonAscendancy.Core.NcAssaultGetSlotSpawnZ");
  RTTI_FUNCTION(NcAssaultBindAttacker, "NeonAscendancy.Core.NcAssaultBindAttacker");
  RTTI_FUNCTION(NcAssaultOnEntityDown, "NeonAscendancy.Core.NcAssaultOnEntityDown");
  RTTI_FUNCTION(NcAssaultSetSquadCommand, "NeonAscendancy.Core.NcAssaultSetSquadCommand");
  RTTI_FUNCTION(NcAssaultGetSquadCommand, "NeonAscendancy.Core.NcAssaultGetSquadCommand");
  RTTI_FUNCTION(NcAssaultUpdateAttackerState, "NeonAscendancy.Core.NcAssaultUpdateAttackerState");
  RTTI_FUNCTION(NcAssaultBeginDefenderFrame, "NeonAscendancy.Core.NcAssaultBeginDefenderFrame");
  RTTI_FUNCTION(NcAssaultSetDefendersStreamed, "NeonAscendancy.Core.NcAssaultSetDefendersStreamed");
  RTTI_FUNCTION(NcAssaultPushDefender, "NeonAscendancy.Core.NcAssaultPushDefender");
  RTTI_FUNCTION(NcAssaultTick, "NeonAscendancy.Core.NcAssaultTick");
  RTTI_FUNCTION(NcAssaultGetPendingLiftFloor, "NeonAscendancy.Core.NcAssaultGetPendingLiftFloor");
  RTTI_FUNCTION(NcAssaultGetLiftNodeHash, "NeonAscendancy.Core.NcAssaultGetLiftNodeHash");
  RTTI_FUNCTION(NcAssaultGetDirectiveKind, "NeonAscendancy.Core.NcAssaultGetDirectiveKind");
  RTTI_FUNCTION(NcAssaultGetDirectiveX, "NeonAscendancy.Core.NcAssaultGetDirectiveX");
  RTTI_FUNCTION(NcAssaultGetDirectiveY, "NeonAscendancy.Core.NcAssaultGetDirectiveY");
  RTTI_FUNCTION(NcAssaultGetDirectiveZ, "NeonAscendancy.Core.NcAssaultGetDirectiveZ");
  RTTI_FUNCTION(NcAssaultGetDirectiveEntityHash, "NeonAscendancy.Core.NcAssaultGetDirectiveEntityHash");
  RTTI_FUNCTION(NcAssaultGetDirectiveKeepsInCombat, "NeonAscendancy.Core.NcAssaultGetDirectiveKeepsInCombat");
  RTTI_FUNCTION(NcSimAssaultGetActiveBattleIdForNode, "NeonAscendancy.Core.NcSimAssaultGetActiveBattleIdForNode");
  RTTI_FUNCTION(NcSimAssaultClearStaleInWorldOverrides, "NeonAscendancy.Core.NcSimAssaultClearStaleInWorldOverrides");
  RTTI_FUNCTION(NcSimAssaultFindActiveBattleNear, "NeonAscendancy.Core.NcSimAssaultFindActiveBattleNear");
  RTTI_FUNCTION(NcSimAssaultGetBattleTargetNodeId, "NeonAscendancy.Core.NcSimAssaultGetBattleTargetNodeId");
  RTTI_FUNCTION(NcSimAssaultGetBattleAttackerTroops, "NeonAscendancy.Core.NcSimAssaultGetBattleAttackerTroops");
  RTTI_FUNCTION(NcTransitScheduleFromPointToNode, "NeonAscendancy.Core.NcTransitScheduleFromPointToNode");
  RTTI_FUNCTION(NcTransitScheduleBetweenNodes, "NeonAscendancy.Core.NcTransitScheduleBetweenNodes");
  RTTI_FUNCTION(NcTransitCancel, "NeonAscendancy.Core.NcTransitCancel");
  RTTI_FUNCTION(NcTransitTickAbstract, "NeonAscendancy.Core.NcTransitTickAbstract");
  RTTI_FUNCTION(NcTransitFindNearestAbstract, "NeonAscendancy.Core.NcTransitFindNearestAbstract");
  RTTI_FUNCTION(NcTransitMarkMaterialized, "NeonAscendancy.Core.NcTransitMarkMaterialized");
  RTTI_FUNCTION(NcTransitDematerialize, "NeonAscendancy.Core.NcTransitDematerialize");
  RTTI_FUNCTION(NcTransitGetStatus, "NeonAscendancy.Core.NcTransitGetStatus");
  RTTI_FUNCTION(NcTransitGetStatusName, "NeonAscendancy.Core.NcTransitGetStatusName");
  RTTI_FUNCTION(NcTransitGetKindName, "NeonAscendancy.Core.NcTransitGetKindName");
  RTTI_FUNCTION(NcTransitGetVehicleCount, "NeonAscendancy.Core.NcTransitGetVehicleCount");
  RTTI_FUNCTION(NcTransitGetProgressPct, "NeonAscendancy.Core.NcTransitGetProgressPct");
  RTTI_FUNCTION(NcTransitGetVehicleSpawnX, "NeonAscendancy.Core.NcTransitGetVehicleSpawnX");
  RTTI_FUNCTION(NcTransitGetVehicleSpawnY, "NeonAscendancy.Core.NcTransitGetVehicleSpawnY");
  RTTI_FUNCTION(NcTransitGetVehicleSpawnZ, "NeonAscendancy.Core.NcTransitGetVehicleSpawnZ");
  RTTI_FUNCTION(NcTransitGetCurrentYaw, "NeonAscendancy.Core.NcTransitGetCurrentYaw");
  RTTI_FUNCTION(NcTransitGetVehicleRecordId, "NeonAscendancy.Core.NcTransitGetVehicleRecordId");
  RTTI_FUNCTION(NcTransitGetDriverRecordId, "NeonAscendancy.Core.NcTransitGetDriverRecordId");
  RTTI_FUNCTION(NcTransitGetEscortRecordId, "NeonAscendancy.Core.NcTransitGetEscortRecordId");
  RTTI_FUNCTION(NcTransitGetOccupantPowerLevel, "NeonAscendancy.Core.NcTransitGetOccupantPowerLevel");
  RTTI_FUNCTION(NcTransitBindVehicleEntities, "NeonAscendancy.Core.NcTransitBindVehicleEntities");
  RTTI_FUNCTION(NcTransitSyncMaterialized, "NeonAscendancy.Core.NcTransitSyncMaterialized");
  RTTI_FUNCTION(NcTransitGetLookaheadX, "NeonAscendancy.Core.NcTransitGetLookaheadX");
  RTTI_FUNCTION(NcTransitGetLookaheadY, "NeonAscendancy.Core.NcTransitGetLookaheadY");
  RTTI_FUNCTION(NcTransitGetLookaheadZ, "NeonAscendancy.Core.NcTransitGetLookaheadZ");
  RTTI_FUNCTION(NcTransitGetLookaheadSpeedMps, "NeonAscendancy.Core.NcTransitGetLookaheadSpeedMps");
  // WorldSim player affiliation and organization founding.
  RTTI_FUNCTION(NcWorldSimCanJoinFaction, "NeonAscendancy.Core.NcWorldSimCanJoinFaction");
  RTTI_FUNCTION(NcWorldSimIsPlayerFounder, "NeonAscendancy.Core.NcWorldSimIsPlayerFounder");
  RTTI_FUNCTION(NcWorldSimGetFoundingFee, "NeonAscendancy.Core.NcWorldSimGetFoundingFee");
  RTTI_FUNCTION(NcWorldSimJoinFaction, "NeonAscendancy.Core.NcWorldSimJoinFaction");
  RTTI_FUNCTION(NcWorldSimLeaveFaction, "NeonAscendancy.Core.NcWorldSimLeaveFaction");
  RTTI_FUNCTION(NcWorldSimFoundOrg, "NeonAscendancy.Core.NcWorldSimFoundOrg");
  RTTI_FUNCTION(NcWorldSimSetPlayerFaction, "NeonAscendancy.Core.NcWorldSimSetPlayerFaction");
  RTTI_FUNCTION(NcGarrisonGetRoadStopNodeId, "NeonAscendancy.Core.NcGarrisonGetRoadStopNodeId");
  RTTI_FUNCTION(NcGarrisonGetRoadStopX, "NeonAscendancy.Core.NcGarrisonGetRoadStopX");
  RTTI_FUNCTION(NcGarrisonGetRoadStopY, "NeonAscendancy.Core.NcGarrisonGetRoadStopY");
  RTTI_FUNCTION(NcGarrisonGetRoadStopZ, "NeonAscendancy.Core.NcGarrisonGetRoadStopZ");
  RTTI_FUNCTION(NcGarrisonGetRoadStopYaw, "NeonAscendancy.Core.NcGarrisonGetRoadStopYaw");
  RTTI_FUNCTION(NcGarrisonGetRoadStopWalkX, "NeonAscendancy.Core.NcGarrisonGetRoadStopWalkX");
  RTTI_FUNCTION(NcGarrisonGetRoadStopWalkY, "NeonAscendancy.Core.NcGarrisonGetRoadStopWalkY");
  RTTI_FUNCTION(NcGarrisonGetRoadStopWalkZ, "NeonAscendancy.Core.NcGarrisonGetRoadStopWalkZ");
  RTTI_FUNCTION(NcRoadQueryUpstreamSpawnCandidates, "NeonAscendancy.Core.NcRoadQueryUpstreamSpawnCandidates");
  RTTI_FUNCTION(NcRoadGetUpstreamCandidateNodeId, "NeonAscendancy.Core.NcRoadGetUpstreamCandidateNodeId");
  RTTI_FUNCTION(NcRoadGetUpstreamCandidateX, "NeonAscendancy.Core.NcRoadGetUpstreamCandidateX");
  RTTI_FUNCTION(NcRoadGetUpstreamCandidateY, "NeonAscendancy.Core.NcRoadGetUpstreamCandidateY");
  RTTI_FUNCTION(NcRoadGetUpstreamCandidateZ, "NeonAscendancy.Core.NcRoadGetUpstreamCandidateZ");
  RTTI_FUNCTION(NcRoadGetUpstreamCandidateYaw, "NeonAscendancy.Core.NcRoadGetUpstreamCandidateYaw");
  RTTI_FUNCTION(NcRoadGetUpstreamCandidateClean, "NeonAscendancy.Core.NcRoadGetUpstreamCandidateClean");
  RTTI_FUNCTION(NcTransitScheduleRaidConvoy, "NeonAscendancy.Core.NcTransitScheduleRaidConvoy");
  RTTI_FUNCTION(NcTransitQueryStreamCandidates, "NeonAscendancy.Core.NcTransitQueryStreamCandidates");
  RTTI_FUNCTION(NcTransitGetStreamCandidateId, "NeonAscendancy.Core.NcTransitGetStreamCandidateId");
  RTTI_FUNCTION(NcTransitQueryRouteSlides, "NeonAscendancy.Core.NcTransitQueryRouteSlides");
  RTTI_FUNCTION(NcTransitGetRouteSlideX, "NeonAscendancy.Core.NcTransitGetRouteSlideX");
  RTTI_FUNCTION(NcTransitGetRouteSlideY, "NeonAscendancy.Core.NcTransitGetRouteSlideY");
  RTTI_FUNCTION(NcTransitGetRouteSlideZ, "NeonAscendancy.Core.NcTransitGetRouteSlideZ");
  RTTI_FUNCTION(NcTransitGetRouteSlideDist, "NeonAscendancy.Core.NcTransitGetRouteSlideDist");
  RTTI_FUNCTION(NcTransitMarkMaterializedAt, "NeonAscendancy.Core.NcTransitMarkMaterializedAt");
  RTTI_FUNCTION(NcTransitGetVehicleSpawnYaw, "NeonAscendancy.Core.NcTransitGetVehicleSpawnYaw");
  RTTI_FUNCTION(NcTransitGetVehicleLookaheadX, "NeonAscendancy.Core.NcTransitGetVehicleLookaheadX");
  RTTI_FUNCTION(NcTransitGetVehicleLookaheadY, "NeonAscendancy.Core.NcTransitGetVehicleLookaheadY");
  RTTI_FUNCTION(NcTransitGetVehicleLookaheadZ, "NeonAscendancy.Core.NcTransitGetVehicleLookaheadZ");
  RTTI_FUNCTION(NcTransitGetVehicleLookaheadSpeed, "NeonAscendancy.Core.NcTransitGetVehicleLookaheadSpeed");
  RTTI_FUNCTION(NcTransitGetVehicleLookaheadMinSpeed, "NeonAscendancy.Core.NcTransitGetVehicleLookaheadMinSpeed");
  RTTI_FUNCTION(NcTransitGetVehicleClearTraffic, "NeonAscendancy.Core.NcTransitGetVehicleClearTraffic");
  RTTI_FUNCTION(NcTransitGetVehicleHoldingForHeadway, "NeonAscendancy.Core.NcTransitGetVehicleHoldingForHeadway");
  RTTI_FUNCTION(NcTransitGetVehicleSignedGap, "NeonAscendancy.Core.NcTransitGetVehicleSignedGap");
  RTTI_FUNCTION(NcTransitSetPace, "NeonAscendancy.Core.NcTransitSetPace");
  RTTI_FUNCTION(NcTransitGetPace, "NeonAscendancy.Core.NcTransitGetPace");
  RTTI_FUNCTION(NcTransitGetVehicleStopX, "NeonAscendancy.Core.NcTransitGetVehicleStopX");
  RTTI_FUNCTION(NcTransitGetVehicleStopY, "NeonAscendancy.Core.NcTransitGetVehicleStopY");
  RTTI_FUNCTION(NcTransitGetVehicleStopZ, "NeonAscendancy.Core.NcTransitGetVehicleStopZ");
  RTTI_FUNCTION(NcTransitGetVehicleReachedStop, "NeonAscendancy.Core.NcTransitGetVehicleReachedStop");
  RTTI_FUNCTION(NcTransitGetVehicleDismountReleased, "NeonAscendancy.Core.NcTransitGetVehicleDismountReleased");
  RTTI_FUNCTION(NcTransitGetSeatOccupied, "NeonAscendancy.Core.NcTransitGetSeatOccupied");
  RTTI_FUNCTION(NcTransitGetSeatReservedForPlayer, "NeonAscendancy.Core.NcTransitGetSeatReservedForPlayer");
  RTTI_FUNCTION(NcTransitGetSeatRecordId, "NeonAscendancy.Core.NcTransitGetSeatRecordId");
  RTTI_FUNCTION(NcTransitGetSeatPowerLevel, "NeonAscendancy.Core.NcTransitGetSeatPowerLevel");
  RTTI_FUNCTION(NcTransitGetSeatSquadSlot, "NeonAscendancy.Core.NcTransitGetSeatSquadSlot");
  RTTI_FUNCTION(NcTransitGetOriginNodeId, "NeonAscendancy.Core.NcTransitGetOriginNodeId");
  RTTI_FUNCTION(NcTransitGetDestNodeId, "NeonAscendancy.Core.NcTransitGetDestNodeId");
  RTTI_FUNCTION(NcTransitGetFactionId, "NeonAscendancy.Core.NcTransitGetFactionId");
  RTTI_FUNCTION(NcTransitGetBattleId, "NeonAscendancy.Core.NcTransitGetBattleId");
  RTTI_FUNCTION(NcTransitGetPlayerInSquad, "NeonAscendancy.Core.NcTransitGetPlayerInSquad");
  RTTI_FUNCTION(NcTransitUpdateVehicleTelemetry, "NeonAscendancy.Core.NcTransitUpdateVehicleTelemetry");
  RTTI_FUNCTION(NcTransitStepConvoy, "NeonAscendancy.Core.NcTransitStepConvoy");
  RTTI_FUNCTION(NcTransitMarkHandedOff, "NeonAscendancy.Core.NcTransitMarkHandedOff");
  RTTI_FUNCTION(NcTransitPeekPendingPlayerRaid, "NeonAscendancy.Core.NcTransitPeekPendingPlayerRaid");
  RTTI_FUNCTION(NcTransitGetPendingRaidAttackerFactionId, "NeonAscendancy.Core.NcTransitGetPendingRaidAttackerFactionId");
  RTTI_FUNCTION(NcTransitGetPendingRaidTargetNodeId, "NeonAscendancy.Core.NcTransitGetPendingRaidTargetNodeId");
  RTTI_FUNCTION(NcTransitGetPendingRaidOriginNodeId, "NeonAscendancy.Core.NcTransitGetPendingRaidOriginNodeId");
  RTTI_FUNCTION(NcTransitGetPendingRaidSquadSize, "NeonAscendancy.Core.NcTransitGetPendingRaidSquadSize");
  RTTI_FUNCTION(NcTransitClearPendingPlayerRaid, "NeonAscendancy.Core.NcTransitClearPendingPlayerRaid");
  RTTI_FUNCTION(NcTransitIsPlayerRaidInbound, "NeonAscendancy.Core.NcTransitIsPlayerRaidInbound");
  RTTI_FUNCTION(NcTransitGetActiveAmbientCount, "NeonAscendancy.Core.NcTransitGetActiveAmbientCount");
  RTTI_FUNCTION(NcRoadFindRaidPickupNode, "NeonAscendancy.Core.NcRoadFindRaidPickupNode");
  RTTI_FUNCTION(NcTransitScheduleRaidConvoyAtRoad, "NeonAscendancy.Core.NcTransitScheduleRaidConvoyAtRoad");
  RTTI_FUNCTION(NcSpawnCharacter, "NeonAscendancy.Core.NcSpawnCharacter");
  RTTI_FUNCTION(NcDespawnCharacter, "NeonAscendancy.Core.NcDespawnCharacter");
  RTTI_FUNCTION(NcSpawnVehicle, "NeonAscendancy.Core.NcSpawnVehicle");
  RTTI_FUNCTION(NcDespawnVehicle, "NeonAscendancy.Core.NcDespawnVehicle");
  RTTI_FUNCTION(NcForgetAllCharacters, "NeonAscendancy.Core.NcForgetAllCharacters");
  RTTI_FUNCTION(NcSpawnedCharacterCount, "NeonAscendancy.Core.NcSpawnedCharacterCount");
  RTTI_FUNCTION(NcSpawnCharacterFailureCount, "NeonAscendancy.Core.NcSpawnCharacterFailureCount");
  RTTI_FUNCTION(NcSimGetDayIndex, "NeonAscendancy.Core.NcSimGetDayIndex");
  RTTI_FUNCTION(NcSimGetWeekIndex, "NeonAscendancy.Core.NcSimGetWeekIndex");
  RTTI_FUNCTION(NcMarketIsOpen, "NeonAscendancy.Core.NcMarketIsOpen");
  RTTI_FUNCTION(NcMarketGetSessionPhaseName, "NeonAscendancy.Core.NcMarketGetSessionPhaseName");
  RTTI_FUNCTION(NcMarketGetTickerCount, "NeonAscendancy.Core.NcMarketGetTickerCount");
  RTTI_FUNCTION(NcMarketGetTickerSymbol, "NeonAscendancy.Core.NcMarketGetTickerSymbol");
  RTTI_FUNCTION(NcMarketGetTickerName, "NeonAscendancy.Core.NcMarketGetTickerName");
  RTTI_FUNCTION(NcMarketGetTickerKind, "NeonAscendancy.Core.NcMarketGetTickerKind");
  RTTI_FUNCTION(NcMarketGetTickerPrice, "NeonAscendancy.Core.NcMarketGetTickerPrice");
  RTTI_FUNCTION(NcMarketGetTickerOpenPrice, "NeonAscendancy.Core.NcMarketGetTickerOpenPrice");
  RTTI_FUNCTION(NcMarketGetTickerPrevClose, "NeonAscendancy.Core.NcMarketGetTickerPrevClose");
  RTTI_FUNCTION(NcMarketGetPlayerShares, "NeonAscendancy.Core.NcMarketGetPlayerShares");
  RTTI_FUNCTION(NcMarketGetPlayerPortfolioValue, "NeonAscendancy.Core.NcMarketGetPlayerPortfolioValue");
  RTTI_FUNCTION(NcNewsGetCount, "NeonAscendancy.Core.NcNewsGetCount");
  RTTI_FUNCTION(NcNewsGetHeadline, "NeonAscendancy.Core.NcNewsGetHeadline");
  RTTI_FUNCTION(NcNewsGetSummary, "NeonAscendancy.Core.NcNewsGetSummary");
  RTTI_FUNCTION(NcNewsGetSymbol, "NeonAscendancy.Core.NcNewsGetSymbol");
  RTTI_FUNCTION(NcNewsGetCategory, "NeonAscendancy.Core.NcNewsGetCategory");
  RTTI_FUNCTION(NcNewsGetShockBp, "NeonAscendancy.Core.NcNewsGetShockBp");
  RTTI_FUNCTION(NcContractGetCount, "NeonAscendancy.Core.NcContractGetCount");
  RTTI_FUNCTION(NcContractGetId, "NeonAscendancy.Core.NcContractGetId");
  RTTI_FUNCTION(NcContractGetStatus, "NeonAscendancy.Core.NcContractGetStatus");
  RTTI_FUNCTION(NcContractGetChannel, "NeonAscendancy.Core.NcContractGetChannel");
  RTTI_FUNCTION(NcContractGetKind, "NeonAscendancy.Core.NcContractGetKind");
  RTTI_FUNCTION(NcGetFactionCode, "NeonAscendancy.Core.NcGetFactionCode");
  RTTI_FUNCTION(NcContractGetSponsorFactionId, "NeonAscendancy.Core.NcContractGetSponsorFactionId");
  RTTI_FUNCTION(NcContractGetSponsorBlocId, "NeonAscendancy.Core.NcContractGetSponsorBlocId");
  RTTI_FUNCTION(NcContractGetSponsorBlocName, "NeonAscendancy.Core.NcContractGetSponsorBlocName");
  RTTI_FUNCTION(NcContractGetFixerName, "NeonAscendancy.Core.NcContractGetFixerName");
  RTTI_FUNCTION(NcFixerStandingByName, "NeonAscendancy.Core.NcFixerStandingByName");
  RTTI_FUNCTION(NcFixerStandingTierByName, "NeonAscendancy.Core.NcFixerStandingTierByName");
  RTTI_FUNCTION(NcFixerLockoutUntilByName, "NeonAscendancy.Core.NcFixerLockoutUntilByName");
  RTTI_FUNCTION(NcContractGetTargetNodeId, "NeonAscendancy.Core.NcContractGetTargetNodeId");
  RTTI_FUNCTION(NcContractGetRewardEddies, "NeonAscendancy.Core.NcContractGetRewardEddies");
  RTTI_FUNCTION(NcContractGetDifficulty, "NeonAscendancy.Core.NcContractGetDifficulty");
  RTTI_FUNCTION(NcContractGetTitle, "NeonAscendancy.Core.NcContractGetTitle");
  RTTI_FUNCTION(NcContractGetBriefing, "NeonAscendancy.Core.NcContractGetBriefing");
  RTTI_FUNCTION(NcContractAccept, "NeonAscendancy.Core.NcContractAccept");
  RTTI_FUNCTION(NcContractComplete, "NeonAscendancy.Core.NcContractComplete");
  RTTI_FUNCTION(NcContractAbandon, "NeonAscendancy.Core.NcContractAbandon");
  // Contract runner bridge (Milestone 2)
  RTTI_FUNCTION(NcRunnerContractIds, "NeonAscendancy.Core.NcRunnerContractIds");
  RTTI_FUNCTION(NcRunnerInWorldOpIds, "NeonAscendancy.Core.NcRunnerInWorldOpIds");
  RTTI_FUNCTION(NcRunnerObjectiveMode, "NeonAscendancy.Core.NcRunnerObjectiveMode");
  RTTI_FUNCTION(NcRunnerObjectiveNode, "NeonAscendancy.Core.NcRunnerObjectiveNode");
  RTTI_FUNCTION(NcRunnerContractVerdict, "NeonAscendancy.Core.NcRunnerContractVerdict");
  RTTI_FUNCTION(NcRunnerOpTitle, "NeonAscendancy.Core.NcRunnerOpTitle");
  RTTI_FUNCTION(NcRunnerObjectivePoint, "NeonAscendancy.Core.NcRunnerObjectivePoint");
  RTTI_FUNCTION(NcRunnerNodeBossGeneration, "NeonAscendancy.Core.NcRunnerNodeBossGeneration");
  RTTI_FUNCTION(NcRunnerNodeInformantGeneration, "NeonAscendancy.Core.NcRunnerNodeInformantGeneration");
  RTTI_FUNCTION(NcRunnerObjectiveSubtype, "NeonAscendancy.Core.NcRunnerObjectiveSubtype");
  RTTI_FUNCTION(NcEspionageResolveInWorldOp, "NeonAscendancy.Core.NcEspionageResolveInWorldOp");
  // Map/sim bridge: P-06 NCPD criminal bounty encounters
  RTTI_FUNCTION(NcBountyActiveIds, "NeonAscendancy.Core.NcBountyActiveIds");
  RTTI_FUNCTION(NcContractIsBounty, "NeonAscendancy.Core.NcContractIsBounty");
  RTTI_FUNCTION(NcBountyGetSitePoint, "NeonAscendancy.Core.NcBountyGetSitePoint");
  RTTI_FUNCTION(NcBountyBuildPlan, "NeonAscendancy.Core.NcBountyBuildPlan");
  RTTI_FUNCTION(NcBountyClearPlan, "NeonAscendancy.Core.NcBountyClearPlan");
  RTTI_FUNCTION(NcBountyForgetAll, "NeonAscendancy.Core.NcBountyForgetAll");
  RTTI_FUNCTION(NcBountyGetSlotRecordId, "NeonAscendancy.Core.NcBountyGetSlotRecordId");
  RTTI_FUNCTION(NcBountyGetSlotPowerLevel, "NeonAscendancy.Core.NcBountyGetSlotPowerLevel");
  RTTI_FUNCTION(NcBountyGetSlotAssignment, "NeonAscendancy.Core.NcBountyGetSlotAssignment");
  RTTI_FUNCTION(NcBountyGetSlotPos, "NeonAscendancy.Core.NcBountyGetSlotPos");
  RTTI_FUNCTION(NcBountyGetSlotSpotRef, "NeonAscendancy.Core.NcBountyGetSlotSpotRef");
  RTTI_FUNCTION(NcBountyGetSlotPatrolCount, "NeonAscendancy.Core.NcBountyGetSlotPatrolCount");
  RTTI_FUNCTION(NcBountyGetSlotPatrolPoint, "NeonAscendancy.Core.NcBountyGetSlotPatrolPoint");
  RTTI_FUNCTION(NcBountyBindEntity, "NeonAscendancy.Core.NcBountyBindEntity");
  RTTI_FUNCTION(NcBountyUnbindEntity, "NeonAscendancy.Core.NcBountyUnbindEntity");
  RTTI_FUNCTION(NcBountyIsEntity, "NeonAscendancy.Core.NcBountyIsEntity");
  RTTI_FUNCTION(NcBountyBoundUnitCount, "NeonAscendancy.Core.NcBountyBoundUnitCount");
  RTTI_FUNCTION(NcBountyComplete, "NeonAscendancy.Core.NcBountyComplete");
  RTTI_FUNCTION(NcBountyGetStreetCred, "NeonAscendancy.Core.NcBountyGetStreetCred");
  RTTI_FUNCTION(NcBountyGetClearBonus, "NeonAscendancy.Core.NcBountyGetClearBonus");
  RTTI_FUNCTION(NcBountyGetTargetName, "NeonAscendancy.Core.NcBountyGetTargetName");
  RTTI_FUNCTION(NcBountyGetLocation, "NeonAscendancy.Core.NcBountyGetLocation");
  RTTI_FUNCTION(NcBountyGetBoardLine, "NeonAscendancy.Core.NcBountyGetBoardLine");
  RTTI_FUNCTION(NcBountySetPlayerPos, "NeonAscendancy.Core.NcBountySetPlayerPos");
  RTTI_FUNCTION(NcSimGetFactionEddies, "NeonAscendancy.Core.NcSimGetFactionEddies");
  RTTI_FUNCTION(NcSimGetFactionInfluence, "NeonAscendancy.Core.NcSimGetFactionInfluence");
  RTTI_FUNCTION(NcSimGetFactionIntel, "NeonAscendancy.Core.NcSimGetFactionIntel");
  RTTI_FUNCTION(NcSimGetFactionManpower, "NeonAscendancy.Core.NcSimGetFactionManpower");
  RTTI_FUNCTION(NcSimGetNodeController, "NeonAscendancy.Core.NcSimGetNodeController");
  RTTI_FUNCTION(NcSimGetNodeTitle, "NeonAscendancy.Core.NcSimGetNodeTitle");
  RTTI_FUNCTION(NcSimGetNodeLoyalty, "NeonAscendancy.Core.NcSimGetNodeLoyalty");
  RTTI_FUNCTION(NcSimGetCityMayorParty, "NeonAscendancy.Core.NcSimGetCityMayorParty");
  RTTI_FUNCTION(NcSimGetDaysUntilElection, "NeonAscendancy.Core.NcSimGetDaysUntilElection");
  RTTI_FUNCTION(NcSimGetPlayerPendingPayout, "NeonAscendancy.Core.NcSimGetPlayerPendingPayout");
  RTTI_FUNCTION(NcSimDrainPlayerPendingPayout, "NeonAscendancy.Core.NcSimDrainPlayerPendingPayout");
  RTTI_FUNCTION(NcSimSetPlayerEmployment, "NeonAscendancy.Core.NcSimSetPlayerEmployment");
  RTTI_FUNCTION(NcSimFileNodeClaim, "NeonAscendancy.Core.NcSimFileNodeClaim");
  RTTI_FUNCTION(NcSimLaunchNodeAssault, "NeonAscendancy.Core.NcSimLaunchNodeAssault");
  RTTI_FUNCTION(NcSimLaunchQcNodeAssault, "NeonAscendancy.Core.NcSimLaunchQcNodeAssault");
  RTTI_FUNCTION(NcMapClearNodePins, "NeonAscendancy.Core.NcMapClearNodePins");
  RTTI_FUNCTION(NcMapBindNodePin, "NeonAscendancy.Core.NcMapBindNodePin");
  RTTI_FUNCTION(NcMapLookupNodePin, "NeonAscendancy.Core.NcMapLookupNodePin");
  RTTI_FUNCTION(NcMapBindAnchorPin, "NeonAscendancy.Core.NcMapBindAnchorPin");
  RTTI_FUNCTION(NcMapLookupAnchorPin, "NeonAscendancy.Core.NcMapLookupAnchorPin");
  RTTI_FUNCTION(NcMapGetAnchorWorldX, "NeonAscendancy.Core.NcMapGetAnchorWorldX");
  RTTI_FUNCTION(NcMapGetAnchorWorldY, "NeonAscendancy.Core.NcMapGetAnchorWorldY");
  RTTI_FUNCTION(NcMapGetNodeCount, "NeonAscendancy.Core.NcMapGetNodeCount");
  RTTI_FUNCTION(NcMapGetNodeIdByIndex, "NeonAscendancy.Core.NcMapGetNodeIdByIndex");
  RTTI_FUNCTION(NcMapSetAnchorScreen, "NeonAscendancy.Core.NcMapSetAnchorScreen");
  RTTI_FUNCTION(NcMapUpdateHomography, "NeonAscendancy.Core.NcMapUpdateHomography");
  RTTI_FUNCTION(NcMapGetNodePolyVertCount, "NeonAscendancy.Core.NcMapGetNodePolyVertCount");
  RTTI_FUNCTION(NcMapGetNodePolyVertX, "NeonAscendancy.Core.NcMapGetNodePolyVertX");
  RTTI_FUNCTION(NcMapGetNodePolyVertY, "NeonAscendancy.Core.NcMapGetNodePolyVertY");
  RTTI_FUNCTION(NcMapGetNodeFlags, "NeonAscendancy.Core.NcMapGetNodeFlags");
  RTTI_FUNCTION(NcMapGetNodeIconPart, "NeonAscendancy.Core.NcMapGetNodeIconPart");
  RTTI_FUNCTION(NcMapSetVisualMode, "NeonAscendancy.Core.NcMapSetVisualMode");
  RTTI_FUNCTION(NcMapGetVisualMode, "NeonAscendancy.Core.NcMapGetVisualMode");
  RTTI_FUNCTION(NcMapGetNodeModeColorRgba, "NeonAscendancy.Core.NcMapGetNodeModeColorRgba");
  RTTI_FUNCTION(NcMapGetNodeTooltipTitle, "NeonAscendancy.Core.NcMapGetNodeTooltipTitle");
  RTTI_FUNCTION(NcMapGetNodeTooltipDesc, "NeonAscendancy.Core.NcMapGetNodeTooltipDesc");
  RTTI_FUNCTION(NcMapGetNodeInspectorBody, "NeonAscendancy.Core.NcMapGetNodeInspectorBody");
  RTTI_FUNCTION(NcMapGetNodeActionMask, "NeonAscendancy.Core.NcMapGetNodeActionMask");
  RTTI_FUNCTION(NcMapGetPlayerFactionId, "NeonAscendancy.Core.NcMapGetPlayerFactionId");
  RTTI_FUNCTION(NcMapActionAssault, "NeonAscendancy.Core.NcMapActionAssault");
  RTTI_FUNCTION(NcMapActionFileClaim, "NeonAscendancy.Core.NcMapActionFileClaim");
  RTTI_FUNCTION(NcMapActionCovertOp, "NeonAscendancy.Core.NcMapActionCovertOp");
  RTTI_FUNCTION(NcMapActionAdjustLoyalty, "NeonAscendancy.Core.NcMapActionAdjustLoyalty");
  RTTI_FUNCTION(NcSpecialTechGetTrackCode, "NeonAscendancy.Core.NcSpecialTechGetTrackCode");
  RTTI_FUNCTION(NcSpecialTechGetTrackName, "NeonAscendancy.Core.NcSpecialTechGetTrackName");
  RTTI_FUNCTION(NcSpecialTechGetUnlockedTier, "NeonAscendancy.Core.NcSpecialTechGetUnlockedTier");
  RTTI_FUNCTION(NcSpecialTechGetFundedTier, "NeonAscendancy.Core.NcSpecialTechGetFundedTier");
  RTTI_FUNCTION(NcSpecialTechGetProgress, "NeonAscendancy.Core.NcSpecialTechGetProgress");
  RTTI_FUNCTION(NcSpecialTechIsFocused, "NeonAscendancy.Core.NcSpecialTechIsFocused");
  RTTI_FUNCTION(NcSpecialTechGetTierName, "NeonAscendancy.Core.NcSpecialTechGetTierName");
  RTTI_FUNCTION(NcSpecialTechGetTierDesc, "NeonAscendancy.Core.NcSpecialTechGetTierDesc");
  RTTI_FUNCTION(NcSpecialTechGetTierResearchCost, "NeonAscendancy.Core.NcSpecialTechGetTierResearchCost");
  RTTI_FUNCTION(NcSpecialTechGetTierEddiesCost, "NeonAscendancy.Core.NcSpecialTechGetTierEddiesCost");
  RTTI_FUNCTION(NcSpecialTechGetTierPrereqSummary, "NeonAscendancy.Core.NcSpecialTechGetTierPrereqSummary");
  RTTI_FUNCTION(NcSpecialTechGetTierCapabilityTag, "NeonAscendancy.Core.NcSpecialTechGetTierCapabilityTag");
  RTTI_FUNCTION(NcSpecialTechHasCapability, "NeonAscendancy.Core.NcSpecialTechHasCapability");
  RTTI_FUNCTION(NcSpecialTechGetPlayerTrackCount, "NeonAscendancy.Core.NcSpecialTechGetPlayerTrackCount");
  RTTI_FUNCTION(NcSpecialTechGetPlayerTrackCode, "NeonAscendancy.Core.NcSpecialTechGetPlayerTrackCode");
  RTTI_FUNCTION(NcSpecialTechGetPlayerTrackName, "NeonAscendancy.Core.NcSpecialTechGetPlayerTrackName");
  RTTI_FUNCTION(NcSpecialTechAssignPlayerTrack, "NeonAscendancy.Core.NcSpecialTechAssignPlayerTrack");
  RTTI_FUNCTION(NcSpecialTechFundNextTier, "NeonAscendancy.Core.NcSpecialTechFundNextTier");
  RTTI_FUNCTION(NcSpecialTechSetFocus, "NeonAscendancy.Core.NcSpecialTechSetFocus");
  LogInfo("Registered 279 NeonAscendancy.Core native RTTI globals");
  RTTI_FUNCTION(NcHubMarketSession, "NeonAscendancy.Core.NcHubMarketSession");
  RTTI_FUNCTION(NcHubTickerKind, "NeonAscendancy.Core.NcHubTickerKind");
  RTTI_FUNCTION(NcHubPlaceOrder, "NeonAscendancy.Core.NcHubPlaceOrder");
  RTTI_FUNCTION(NcHubMarketEscrow, "NeonAscendancy.Core.NcHubMarketEscrow");
  RTTI_FUNCTION(NcWorldSimDrainCashSettlement, "NeonAscendancy.Core.NcWorldSimDrainCashSettlement");
  RTTI_FUNCTION(NcHubFactionName, "NeonAscendancy.Core.NcHubFactionName");
  RTTI_FUNCTION(NcContractGetExpiresInSec, "NeonAscendancy.Core.NcContractGetExpiresInSec");
  RTTI_FUNCTION(NcHubContractPerformanceBonus, "NeonAscendancy.Core.NcHubContractPerformanceBonus");
  RTTI_FUNCTION(NcHubContractObjective, "NeonAscendancy.Core.NcHubContractObjective");
  RTTI_FUNCTION(NcHubAcceptContract, "NeonAscendancy.Core.NcHubAcceptContract");
  RTTI_FUNCTION(NcHubCanLead, "NeonAscendancy.Core.NcHubCanLead");
  RTTI_FUNCTION(NcHubRank, "NeonAscendancy.Core.NcHubRank");
  RTTI_FUNCTION(NcHubRankSummary, "NeonAscendancy.Core.NcHubRankSummary");
  RTTI_FUNCTION(NcHubControlledNodes, "NeonAscendancy.Core.NcHubControlledNodes");
  RTTI_FUNCTION(NcHubLedger, "NeonAscendancy.Core.NcHubLedger");
  RTTI_FUNCTION(NcHubDealIds, "NeonAscendancy.Core.NcHubDealIds");
  RTTI_FUNCTION(NcHubDealDescription, "NeonAscendancy.Core.NcHubDealDescription");
  RTTI_FUNCTION(NcHubCancelDeal, "NeonAscendancy.Core.NcHubCancelDeal");
  RTTI_FUNCTION(NcHubResearch, "NeonAscendancy.Core.NcHubResearch");
  RTTI_FUNCTION(NcHubSetResearch, "NeonAscendancy.Core.NcHubSetResearch");
  RTTI_FUNCTION(NcHubSupply, "NeonAscendancy.Core.NcHubSupply");
  RTTI_FUNCTION(NcHubCityShares, "NeonAscendancy.Core.NcHubCityShares");
  RTTI_FUNCTION(NcHubLobbyCost, "NeonAscendancy.Core.NcHubLobbyCost");
  RTTI_FUNCTION(NcHubLobby, "NeonAscendancy.Core.NcHubLobby");
  RTTI_FUNCTION(NcHubCityOffice, "NeonAscendancy.Core.NcHubCityOffice");
  RTTI_FUNCTION(NcHubCityElection, "NeonAscendancy.Core.NcHubCityElection");
  RTTI_FUNCTION(NcHubCityPlayerEndorsement, "NeonAscendancy.Core.NcHubCityPlayerEndorsement");
  RTTI_FUNCTION(NcHubCityEndorse, "NeonAscendancy.Core.NcHubCityEndorse");
  RTTI_FUNCTION(NcHubCityCanMobilize, "NeonAscendancy.Core.NcHubCityCanMobilize");
  RTTI_FUNCTION(NcHubCityMobilize, "NeonAscendancy.Core.NcHubCityMobilize");
  RTTI_FUNCTION(NcHubCityActivePolicies, "NeonAscendancy.Core.NcHubCityActivePolicies");
  RTTI_FUNCTION(NcHubCityPolicyCatalogue, "NeonAscendancy.Core.NcHubCityPolicyCatalogue");
  RTTI_FUNCTION(NcHubCityEnactPolicy, "NeonAscendancy.Core.NcHubCityEnactPolicy");
  RTTI_FUNCTION(NcHubCityRepealPolicy, "NeonAscendancy.Core.NcHubCityRepealPolicy");
  RTTI_FUNCTION(NcHubBlocIds, "NeonAscendancy.Core.NcHubBlocIds");
  RTTI_FUNCTION(NcHubBlocDescription, "NeonAscendancy.Core.NcHubBlocDescription");
  RTTI_FUNCTION(NcHubBlocSatisfaction, "NeonAscendancy.Core.NcHubBlocSatisfaction");
  RTTI_FUNCTION(NcHubBlocStanding, "NeonAscendancy.Core.NcHubBlocStanding");
  RTTI_FUNCTION(NcHubFactionStanding, "NeonAscendancy.Core.NcHubFactionStanding");
  RTTI_FUNCTION(NcHubFactionStandingTier, "NeonAscendancy.Core.NcHubFactionStandingTier");
  RTTI_FUNCTION(NcHubMinEnlistStanding, "NeonAscendancy.Core.NcHubMinEnlistStanding");
  RTTI_FUNCTION(NcHubCivilWar, "NeonAscendancy.Core.NcHubCivilWar");
  RTTI_FUNCTION(NcHubPolicies, "NeonAscendancy.Core.NcHubPolicies");
  RTTI_FUNCTION(NcHubAdoptPolicy, "NeonAscendancy.Core.NcHubAdoptPolicy");
  RTTI_FUNCTION(NcHubRivalFactions, "NeonAscendancy.Core.NcHubRivalFactions");
  RTTI_FUNCTION(NcHubRelation, "NeonAscendancy.Core.NcHubRelation");
  RTTI_FUNCTION(NcHubDiplomacy, "NeonAscendancy.Core.NcHubDiplomacy");
  // Diplomacy actions bridge (ISS-14): non-aggression pacts, peace, and alliances.
  RTTI_FUNCTION(NcHubHasPact, "NeonAscendancy.Core.NcHubHasPact");
  RTTI_FUNCTION(NcHubProposePact, "NeonAscendancy.Core.NcHubProposePact");
  RTTI_FUNCTION(NcHubProposePeace, "NeonAscendancy.Core.NcHubProposePeace");
  RTTI_FUNCTION(NcHubProposeAlliance, "NeonAscendancy.Core.NcHubProposeAlliance");
  RTTI_FUNCTION(NcHubPenetration, "NeonAscendancy.Core.NcHubPenetration");
  RTTI_FUNCTION(NcHubVisibility, "NeonAscendancy.Core.NcHubVisibility");
  RTTI_FUNCTION(NcHubWiretapIds, "NeonAscendancy.Core.NcHubWiretapIds");
  RTTI_FUNCTION(NcHubWiretapDescription, "NeonAscendancy.Core.NcHubWiretapDescription");
  RTTI_FUNCTION(NcHubPurgeWiretap, "NeonAscendancy.Core.NcHubPurgeWiretap");
  RTTI_FUNCTION(NcHubActiveOps, "NeonAscendancy.Core.NcHubActiveOps");
  RTTI_FUNCTION(NcHubTargetNodes, "NeonAscendancy.Core.NcHubTargetNodes");
  RTTI_FUNCTION(NcHubOpPreview, "NeonAscendancy.Core.NcHubOpPreview");
  RTTI_FUNCTION(NcHubLaunchOp, "NeonAscendancy.Core.NcHubLaunchOp");
  RTTI_FUNCTION(NcHubOverviewFactions, "NeonAscendancy.Core.NcHubOverviewFactions");
  RTTI_FUNCTION(NcHubFactionTechTiers, "NeonAscendancy.Core.NcHubFactionTechTiers");
  RTTI_FUNCTION(NcHubFactionResearchTarget, "NeonAscendancy.Core.NcHubFactionResearchTarget");
  // Founding Overhaul, City Hall Personal Favor, Capital Injection & Secession
  RTTI_FUNCTION(NcWorldSimGetFoundingMinStreetCred, "NeonAscendancy.Core.NcWorldSimGetFoundingMinStreetCred");
  RTTI_FUNCTION(NcWorldSimGetCorpBuyoutFee, "NeonAscendancy.Core.NcWorldSimGetCorpBuyoutFee");
  RTTI_FUNCTION(NcWorldSimGetPersonalCityHallFavor, "NeonAscendancy.Core.NcWorldSimGetPersonalCityHallFavor");
  RTTI_FUNCTION(NcWorldSimGetPersonalCityHallMinCharterFavor, "NeonAscendancy.Core.NcWorldSimGetPersonalCityHallMinCharterFavor");
  RTTI_FUNCTION(NcWorldSimGetPersonalLobbyRemainingToday, "NeonAscendancy.Core.NcWorldSimGetPersonalLobbyRemainingToday");
  RTTI_FUNCTION(NcWorldSimPersonalLobbyCityHall, "NeonAscendancy.Core.NcWorldSimPersonalLobbyCityHall");
  RTTI_FUNCTION(NcWorldSimGetVisualStyleCount, "NeonAscendancy.Core.NcWorldSimGetVisualStyleCount");
  RTTI_FUNCTION(NcWorldSimGetVisualStyleKey, "NeonAscendancy.Core.NcWorldSimGetVisualStyleKey");
  RTTI_FUNCTION(NcWorldSimGetVisualStyleName, "NeonAscendancy.Core.NcWorldSimGetVisualStyleName");
  RTTI_FUNCTION(NcWorldSimGetFoundingCandidateNodes, "NeonAscendancy.Core.NcWorldSimGetFoundingCandidateNodes");
  RTTI_FUNCTION(NcWorldSimGetFactionEmblemKey, "NeonAscendancy.Core.NcWorldSimGetFactionEmblemKey");
  RTTI_FUNCTION(NcWorldSimGetFactionVisualStyleKey, "NeonAscendancy.Core.NcWorldSimGetFactionVisualStyleKey");
  RTTI_FUNCTION(NcWorldSimGetFactionDoctrineKey, "NeonAscendancy.Core.NcWorldSimGetFactionDoctrineKey");
  RTTI_FUNCTION(NcWorldSimGetFactionGraceDaysRemaining, "NeonAscendancy.Core.NcWorldSimGetFactionGraceDaysRemaining");
  RTTI_FUNCTION(NcWorldSimFoundOrgFull, "NeonAscendancy.Core.NcWorldSimFoundOrgFull");
  RTTI_FUNCTION(NcWorldSimCustomizeOrgIdentity, "NeonAscendancy.Core.NcWorldSimCustomizeOrgIdentity");
  RTTI_FUNCTION(NcWorldSimCanInjectCapital, "NeonAscendancy.Core.NcWorldSimCanInjectCapital");
  RTTI_FUNCTION(NcWorldSimInjectPersonalCapital, "NeonAscendancy.Core.NcWorldSimInjectPersonalCapital");
  RTTI_FUNCTION(NcWorldSimCanSecede, "NeonAscendancy.Core.NcWorldSimCanSecede");
  RTTI_FUNCTION(NcWorldSimGetPlayerLedBlocName, "NeonAscendancy.Core.NcWorldSimGetPlayerLedBlocName");
  RTTI_FUNCTION(NcWorldSimSecedeBloc, "NeonAscendancy.Core.NcWorldSimSecedeBloc");
  // Living Night City Comms & NCPD Bounty Scanner Sync bridge
  RTTI_FUNCTION(NcBountyGetTargetContractByEntity, "NeonAscendancy.Core.NcBountyGetTargetContractByEntity");
  RTTI_FUNCTION(NcBountyGetTier, "NeonAscendancy.Core.NcBountyGetTier");
  RTTI_FUNCTION(NcBountyGetRewardEddies, "NeonAscendancy.Core.NcBountyGetRewardEddies");
  RTTI_FUNCTION(NcBountyGetCharges, "NeonAscendancy.Core.NcBountyGetCharges");
  RTTI_FUNCTION(NcCommsPopPendingToast, "NeonAscendancy.Core.NcCommsPopPendingToast");
  RTTI_FUNCTION(NcCommsGetUnreadCount, "NeonAscendancy.Core.NcCommsGetUnreadCount");
  RTTI_FUNCTION(NcCommsGetThreadIds, "NeonAscendancy.Core.NcCommsGetThreadIds");
  RTTI_FUNCTION(NcCommsGetThreadMeta, "NeonAscendancy.Core.NcCommsGetThreadMeta");
  RTTI_FUNCTION(NcCommsGetThreadAccentRgba, "NeonAscendancy.Core.NcCommsGetThreadAccentRgba");
  RTTI_FUNCTION(NcCommsGetThreadMessageIds, "NeonAscendancy.Core.NcCommsGetThreadMessageIds");
  RTTI_FUNCTION(NcCommsGetMessageFields, "NeonAscendancy.Core.NcCommsGetMessageFields");
  RTTI_FUNCTION(NcCommsGetMessageAccentRgba, "NeonAscendancy.Core.NcCommsGetMessageAccentRgba");
  RTTI_FUNCTION(NcCommsGetMessageGameSeconds, "NeonAscendancy.Core.NcCommsGetMessageGameSeconds");
  RTTI_FUNCTION(NcCommsMarkThreadRead, "NeonAscendancy.Core.NcCommsMarkThreadRead");
  RTTI_FUNCTION(NcCommsMarkAllRead, "NeonAscendancy.Core.NcCommsMarkAllRead");
  RTTI_FUNCTION(NcCommsEmitRaceBriefing, "NeonAscendancy.Core.NcCommsEmitRaceBriefing");
  RTTI_FUNCTION(NcCommsEmitRaceOutcome, "NeonAscendancy.Core.NcCommsEmitRaceOutcome");
  // Street Racing bridge
  RTTI_FUNCTION(NcRaceGetTrackMode, "NeonAscendancy.Core.NcRaceGetTrackMode");
  RTTI_FUNCTION(NcRaceGetTrackLaps, "NeonAscendancy.Core.NcRaceGetTrackLaps");
  RTTI_FUNCTION(NcRaceGetTrackModeBadge, "NeonAscendancy.Core.NcRaceGetTrackModeBadge");
  RTTI_FUNCTION(NcRaceGetTrackRivalSummary, "NeonAscendancy.Core.NcRaceGetTrackRivalSummary");
  RTTI_FUNCTION(NcRaceGetActiveModeName, "NeonAscendancy.Core.NcRaceGetActiveModeName");
  RTTI_FUNCTION(NcRaceGetActiveRivalSummary, "NeonAscendancy.Core.NcRaceGetActiveRivalSummary");
  RTTI_FUNCTION(NcRaceGetLastCompletedEvent, "NeonAscendancy.Core.NcRaceGetLastCompletedEvent");
  RTTI_FUNCTION(NcRaceGetPlayerLap, "NeonAscendancy.Core.NcRaceGetPlayerLap");
  RTTI_FUNCTION(NcRaceGetUpcomingTurnName, "NeonAscendancy.Core.NcRaceGetUpcomingTurnName");
  RTTI_FUNCTION(NcRaceGetUpcomingTurn, "NeonAscendancy.Core.NcRaceGetUpcomingTurn");
  RTTI_FUNCTION(NcRaceGetNextCheckpointPos, "NeonAscendancy.Core.NcRaceGetNextCheckpointPos");
  RTTI_FUNCTION(NcRaceGetRivalGunnerRecord, "NeonAscendancy.Core.NcRaceGetRivalGunnerRecord");
  RTTI_FUNCTION(NcRaceRecordRivalWreck, "NeonAscendancy.Core.NcRaceRecordRivalWreck");
  RTTI_FUNCTION(NcRaceGetTakedowns, "NeonAscendancy.Core.NcRaceGetTakedowns");
  RTTI_FUNCTION(NcRaceGetTrackPrize, "NeonAscendancy.Core.NcRaceGetTrackPrize");
  RTTI_FUNCTION(NcRaceGetCompletedEventSequence, "NeonAscendancy.Core.NcRaceGetCompletedEventSequence");
  RTTI_FUNCTION(NcRaceGetUpcomingTurnDistanceM, "NeonAscendancy.Core.NcRaceGetUpcomingTurnDistanceM");
  RTTI_FUNCTION(NcRaceGetTrackCount, "NeonAscendancy.Core.NcRaceGetTrackCount");
  RTTI_FUNCTION(NcRaceGetTrackId, "NeonAscendancy.Core.NcRaceGetTrackId");
  RTTI_FUNCTION(NcRaceGetTrackName, "NeonAscendancy.Core.NcRaceGetTrackName");
  RTTI_FUNCTION(NcRaceGetTrackDistrict, "NeonAscendancy.Core.NcRaceGetTrackDistrict");
  RTTI_FUNCTION(NcRaceGetTrackEntryFee, "NeonAscendancy.Core.NcRaceGetTrackEntryFee");
  RTTI_FUNCTION(NcRaceGetTrackLengthM, "NeonAscendancy.Core.NcRaceGetTrackLengthM");
  RTTI_FUNCTION(NcRaceGetTrackStartPos, "NeonAscendancy.Core.NcRaceGetTrackStartPos");
  RTTI_FUNCTION(NcRaceFindNearestStart, "NeonAscendancy.Core.NcRaceFindNearestStart");
  RTTI_FUNCTION(NcRaceStart, "NeonAscendancy.Core.NcRaceStart");
  RTTI_FUNCTION(NcRaceGetStartError, "NeonAscendancy.Core.NcRaceGetStartError");
  RTTI_FUNCTION(NcRaceAbort, "NeonAscendancy.Core.NcRaceAbort");
  RTTI_FUNCTION(NcRaceResetToIdle, "NeonAscendancy.Core.NcRaceResetToIdle");
  RTTI_FUNCTION(NcRaceClearSession, "NeonAscendancy.Core.NcRaceClearSession");
  RTTI_FUNCTION(NcRaceUpdateRival, "NeonAscendancy.Core.NcRaceUpdateRival");
  RTTI_FUNCTION(NcRaceStep, "NeonAscendancy.Core.NcRaceStep");
  RTTI_FUNCTION(NcRaceGetPhase, "NeonAscendancy.Core.NcRaceGetPhase");
  RTTI_FUNCTION(NcRaceGetActiveTrackIndex, "NeonAscendancy.Core.NcRaceGetActiveTrackIndex");
  RTTI_FUNCTION(NcRaceGetActiveTrackName, "NeonAscendancy.Core.NcRaceGetActiveTrackName");
  RTTI_FUNCTION(NcRaceGetCountdownSec, "NeonAscendancy.Core.NcRaceGetCountdownSec");
  RTTI_FUNCTION(NcRaceGetGoBannerSec, "NeonAscendancy.Core.NcRaceGetGoBannerSec");
  RTTI_FUNCTION(NcRaceGetElapsedSec, "NeonAscendancy.Core.NcRaceGetElapsedSec");
  RTTI_FUNCTION(NcRaceGetFormattedTime, "NeonAscendancy.Core.NcRaceGetFormattedTime");
  RTTI_FUNCTION(NcRaceGetPlayerPosition, "NeonAscendancy.Core.NcRaceGetPlayerPosition");
  RTTI_FUNCTION(NcRaceGetTotalRacers, "NeonAscendancy.Core.NcRaceGetTotalRacers");
  RTTI_FUNCTION(NcRaceGetPlayerCheckpoint, "NeonAscendancy.Core.NcRaceGetPlayerCheckpoint");
  RTTI_FUNCTION(NcRaceGetTotalCheckpoints, "NeonAscendancy.Core.NcRaceGetTotalCheckpoints");
  RTTI_FUNCTION(NcRaceGetActiveCheckpointPos, "NeonAscendancy.Core.NcRaceGetActiveCheckpointPos");
  RTTI_FUNCTION(NcRaceGetPlayerDistToNextCp, "NeonAscendancy.Core.NcRaceGetPlayerDistToNextCp");
  RTTI_FUNCTION(NcRaceIsWrongWay, "NeonAscendancy.Core.NcRaceIsWrongWay");
  RTTI_FUNCTION(NcRaceIsOffTrack, "NeonAscendancy.Core.NcRaceIsOffTrack");
  RTTI_FUNCTION(NcRaceGetOutOfVehicleRemSec, "NeonAscendancy.Core.NcRaceGetOutOfVehicleRemSec");
  RTTI_FUNCTION(NcRaceGetRecoveryPos, "NeonAscendancy.Core.NcRaceGetRecoveryPos");
  RTTI_FUNCTION(NcRaceGetRecoveryYaw, "NeonAscendancy.Core.NcRaceGetRecoveryYaw");
  RTTI_FUNCTION(NcRaceGetRivalCount, "NeonAscendancy.Core.NcRaceGetRivalCount");
  RTTI_FUNCTION(NcRaceGetRivalVehicleRecord, "NeonAscendancy.Core.NcRaceGetRivalVehicleRecord");
  RTTI_FUNCTION(NcRaceGetRivalDriverRecord, "NeonAscendancy.Core.NcRaceGetRivalDriverRecord");
  RTTI_FUNCTION(NcRaceGetRivalGridPos, "NeonAscendancy.Core.NcRaceGetRivalGridPos");
  RTTI_FUNCTION(NcRaceGetRivalGridYaw, "NeonAscendancy.Core.NcRaceGetRivalGridYaw");
  RTTI_FUNCTION(NcRaceGetRivalLookaheadPos, "NeonAscendancy.Core.NcRaceGetRivalLookaheadPos");
  RTTI_FUNCTION(NcRaceGetRivalLookaheadSpeed, "NeonAscendancy.Core.NcRaceGetRivalLookaheadSpeed");
  RTTI_FUNCTION(NcRaceGetRivalLookaheadMinSpeed, "NeonAscendancy.Core.NcRaceGetRivalLookaheadMinSpeed");
  RTTI_FUNCTION(NcRaceGetRivalClearTraffic, "NeonAscendancy.Core.NcRaceGetRivalClearTraffic");
  RTTI_FUNCTION(NcRaceGetRivalFinished, "NeonAscendancy.Core.NcRaceGetRivalFinished");
  RTTI_FUNCTION(NcRaceGetFinishPlace, "NeonAscendancy.Core.NcRaceGetFinishPlace");
  RTTI_FUNCTION(NcRaceGetFinishPayout, "NeonAscendancy.Core.NcRaceGetFinishPayout");
  RTTI_FUNCTION(NcRaceGetFinishStreetCred, "NeonAscendancy.Core.NcRaceGetFinishStreetCred");
  RTTI_FUNCTION(NcRaceGetFinishIsNewBest, "NeonAscendancy.Core.NcRaceGetFinishIsNewBest");
  RTTI_FUNCTION(NcRaceGetFinishTimeFormatted, "NeonAscendancy.Core.NcRaceGetFinishTimeFormatted");
  RTTI_FUNCTION(NcRaceGetFinishBestFormatted, "NeonAscendancy.Core.NcRaceGetFinishBestFormatted");
  RTTI_FUNCTION(NcRaceGetAbortReason, "NeonAscendancy.Core.NcRaceGetAbortReason");
  RTTI_FUNCTION(NcRaceFormatTime, "NeonAscendancy.Core.NcRaceFormatTime");
  RTTI_FUNCTION(NcRaceGetTrackTopPrize, "NeonAscendancy.Core.NcRaceGetTrackTopPrize");
  RTTI_FUNCTION(NcRaceResetPlayerSample, "NeonAscendancy.Core.NcRaceResetPlayerSample");
  RTTI_FUNCTION(NcRaceRestoreBestTime, "NeonAscendancy.Core.NcRaceRestoreBestTime");
  RTTI_FUNCTION(NcRaceGetGuidePosition, "NeonAscendancy.Core.NcRaceGetGuidePosition");
});

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_module_handle = hinst;
    DisableThreadLibraryCalls(hinst);
  }
  return TRUE;
}

RED4EXT_C_EXPORT bool RED4EXT_CALL Main(
    RED4ext::v1::PluginHandle aHandle,
    RED4ext::v1::EMainReason aReason,
    const RED4ext::v1::Sdk* aSdk) {
  switch (aReason) {
    case RED4ext::v1::EMainReason::Load: {
      g_plugin_handle = aHandle;
      g_sdk = aSdk;
      g_rt.plugin_dir_utf8 = ResolvePluginDirUtf8();
      std::snprintf(
          g_crash_log_path,
          sizeof(g_crash_log_path),
          "%s\\neonascendancy-crash.log",
          g_rt.plugin_dir_utf8.c_str());
      g_veh_handle = AddVectoredExceptionHandler(1, NeonCrashVeh);
      Red::TypeInfoRegistrar::RegisterDiscovered();
      LogInfo("NeonAscendancy native core loaded");
      break;
    }
    case RED4ext::v1::EMainReason::Unload: {
      if (g_veh_handle != nullptr) {
        RemoveVectoredExceptionHandler(g_veh_handle);
        g_veh_handle = nullptr;
      }
      NcDisarmAscendancyStart();
      std::lock_guard<std::mutex> lock(g_rt.mu);
      g_rt.session_active = false;
      g_rt.world_sim_ready = false;
      g_rt.counted_kill_entities.clear();
      g_rt.world_sim_state.hud_notices = {};
      g_rt.garrison_overrides.clear();
      g_rt.active_garrison_plans.clear();
      g_rt.bound_garrison_entities.clear();
      g_rt.last_range_query_nodes.clear();
      g_rt.people_ledger.Clear();
      g_rt.people_seeded = false;
      g_rt.comms.ResetSession();
      // S6: at plugin unload the engine's allocators may already be gone, so
      // stubs this spawner still owns are released (leaked to the exiting
      // process), never freed here.
      {
        std::lock_guard<std::mutex> stub_lock(g_stub_mu);
        for (auto& entry : g_stub_records) {
          (void)entry.second.stub.Release();
        }
        for (auto& orphan : g_stub_orphans) {
          (void)orphan.stub.Release();
        }
        g_stub_records.clear();
        g_stub_orphans.clear();
        g_stub_failures = 0;
      }
      g_rt.playthrough.Close(true);
      g_rt.world.Close();
      LogInfo("NeonAscendancy native core unloaded");
      break;
    }
  }
  return true;
}

RED4EXT_C_EXPORT void RED4EXT_CALL Query(RED4ext::v1::PluginInfo* aInfo) {
  aInfo->name = L"NeonAscendancy";
  aInfo->author = L"Neon Ascendancy";
  aInfo->version = RED4EXT_V1_SEMVER(0, 0, 0);
  aInfo->runtime = RED4EXT_V1_RUNTIME_VERSION_LATEST;
  aInfo->sdk = RED4EXT_V1_SDK_VERSION_CURRENT;
}

RED4EXT_C_EXPORT uint32_t RED4EXT_CALL Supports() {
  return RED4EXT_API_VERSION_1;
}
