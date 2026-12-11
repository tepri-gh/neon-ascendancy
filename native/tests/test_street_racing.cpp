#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "sqlite3.h"
#include "store.hpp"
#include "street_racing.hpp"

namespace {

int g_racing_failures = 0;

#define SR_CHECK(expr)                                                               \
  do {                                                                               \
    if (!(expr)) {                                                                   \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";  \
      ++g_racing_failures;                                                           \
      return;                                                                        \
    }                                                                                \
  } while (0)

using namespace neon::sim;

RaceTrackDef MakeSyntheticStraightTrack() {
  RaceTrackDef t;
  t.id = "test_strip";
  t.name = "Test Drag Circuit";
  t.district = "Watson";
  t.is_loop = false;
  t.entry_fee = 4000;
  t.street_cred_first = 600;
  t.street_cred_second = 300;
  t.street_cred_third = 150;

  // 4 rivals
  for (int i = 0; i < 4; ++i) {
    RivalProfile rp;
    rp.name = "Rival_" + std::to_string(i + 1);
    rp.faction = "Street";
    rp.vehicle_record = "Vehicle.v_sport1_quadra_turbo";
    rp.driver_record = "Character.NA_TygerClaws_GuardRanged_Mid";
    rp.base_speed_mps = 30.0f - static_cast<float>(i) * 1.0f;
    rp.corner_skill = 0.92f;
    t.rivals.push_back(std::move(rp));
  }

  // Straight route along +Y from y=0 to y=1000 every 25 m (41 nodes), with a sharp corner tag at y=500.
  for (int i = 0; i <= 40; ++i) {
    RaceRouteNode n;
    n.node_id = 1000 + i;
    n.pos = RacePoint{0.0, static_cast<double>(i) * 25.0, 10.0};
    n.yaw_deg = 0.0;
    n.dist_m = static_cast<double>(i) * 25.0;
    n.speed_mps = (i >= 18 && i <= 22) ? 14.0f : 30.0f;
    t.route_nodes.push_back(n);
  }
  t.total_length_m = 1000.0;

  // 4 ordered checkpoints at y = 250, 500, 750, 1000.
  for (int c = 0; c < 4; ++c) {
    const int ridx = (c + 1) * 10;
    RaceCheckpoint cp;
    cp.route_idx = static_cast<size_t>(ridx);
    cp.pos = t.route_nodes[cp.route_idx].pos;
    cp.radius_m = (c == 3) ? 20.0f : 18.0f;
    t.checkpoints.push_back(cp);
  }
  return t;
}

void AdvanceThroughStagingAndCountdown(StreetRacingEngine& eng, double px, double py, double pz) {
  for (int i = 0; i < 4; ++i) {
    const auto* r = eng.FindRival(i);
    if (r != nullptr) {
      eng.UpdateRivalTelemetry(i, r->grid_pose.pos.x, r->grid_pose.pos.y, r->grid_pose.pos.z, true, true);
    }
  }
  // Finish staging (>= 1.5s with all rivals ready).
  auto ev = eng.Step(1.6f, px, py, pz, true);
  SR_CHECK(ev.entered_countdown);
  SR_CHECK(ev.countdown_beep && ev.countdown_number == 3);
  SR_CHECK(eng.Phase() == RacePhase::Countdown);

  // 3 -> 2 -> 1 -> GO!
  auto ev2 = eng.Step(1.0f, px, py, pz, true);
  SR_CHECK(ev2.countdown_beep && ev2.countdown_number == 2);
  auto ev1 = eng.Step(1.0f, px, py, pz, true);
  SR_CHECK(ev1.countdown_beep && ev1.countdown_number == 1);
  auto ev0 = eng.Step(1.0f, px, py, pz, true);
  SR_CHECK(ev0.race_started);
  SR_CHECK(eng.Phase() == RacePhase::Racing);
}

void TestCuratedTracksAgainstWorldDb(const std::string& world_db_path) {
  // 1. Load data/racing/tracks.json from disk and verify it matches the embedded catalog.
  const auto repo_root = std::filesystem::path(world_db_path).parent_path().parent_path();
  const auto tracks_json_path = repo_root / "data" / "racing" / "tracks.json";
  std::ifstream in(tracks_json_path);
  SR_CHECK(in.is_open());
  std::ostringstream ss;
  ss << in.rdbuf();
  const std::string disk_json = ss.str();
  SR_CHECK(!disk_json.empty());

  StreetRacingEngine disk_eng;
  std::string err;
  SR_CHECK(disk_eng.LoadTracksFromJson(disk_json, &err));
  SR_CHECK(disk_eng.TrackCount() == 4);

  StreetRacingEngine emb_eng;
  SR_CHECK(emb_eng.LoadEmbeddedTracks(&err));
  SR_CHECK(emb_eng.TrackCount() == disk_eng.TrackCount());

  const std::vector<std::string> expected_ids = {
      "city_center_circuit",
      "santo_domingo_industrial",
      "badlands_dust_bowl",
      "watson_westbrook_sprint",
  };
  for (size_t i = 0; i < expected_ids.size(); ++i) {
    const auto* dt = disk_eng.FindTrack(static_cast<int32_t>(i));
    const auto* et = emb_eng.FindTrack(static_cast<int32_t>(i));
    SR_CHECK(dt != nullptr && et != nullptr);
    SR_CHECK(dt->id == expected_ids[i]);
    SR_CHECK(et->id == dt->id);
    SR_CHECK(et->route_nodes.size() == dt->route_nodes.size());
    SR_CHECK(et->checkpoints.size() == dt->checkpoints.size());
    SR_CHECK(dt->entry_fee >= 2500 && dt->entry_fee <= 10000);
    SR_CHECK(dt->checkpoints.size() >= 20U && dt->checkpoints.size() <= 35U);
    SR_CHECK(dt->rivals.size() >= 3U && dt->rivals.size() <= 4U);
  }

  // 2. Load GarrisonTemplates.yaml to verify every rival driver record exists.
  const auto yaml_path = repo_root / "src" / "r6" / "tweaks" / "NeonAscendancy" / "GarrisonTemplates.yaml";
  std::unordered_set<std::string> driver_records;
  {
    std::ifstream yin(yaml_path);
    SR_CHECK(yin.is_open());
    std::string line;
    while (std::getline(yin, line)) {
      if (!line.empty() && line[0] != '#' && line[0] != ' ' && line.back() == ':') {
        driver_records.insert(line.substr(0, line.size() - 1));
      }
    }
  }
  SR_CHECK(!driver_records.empty());

  // 3. Open world.db directly to verify EVERY route node & EVERY consecutive edge is surface-only!
  sqlite3* db = nullptr;
  SR_CHECK(sqlite3_open_v2(world_db_path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK);

  struct DbNode {
    double x;
    double y;
    double z;
  };
  std::unordered_map<int32_t, DbNode> db_nodes;
  {
    sqlite3_stmt* st = nullptr;
    SR_CHECK(sqlite3_prepare_v2(db, "SELECT node_id, x, y, z FROM road_nodes", -1, &st, nullptr) == SQLITE_OK);
    while (sqlite3_step(st) == SQLITE_ROW) {
      db_nodes[sqlite3_column_int(st, 0)] = DbNode{
          sqlite3_column_double(st, 1),
          sqlite3_column_double(st, 2),
          sqlite3_column_double(st, 3),
      };
    }
    sqlite3_finalize(st);
  }

  std::unordered_map<int32_t, int32_t> out_deg;
  std::unordered_set<uint64_t> surface_edges;
  {
    sqlite3_stmt* st = nullptr;
    SR_CHECK(sqlite3_prepare_v2(
                 db, "SELECT from_node_id, to_node_id, is_tunnel FROM road_edges", -1, &st, nullptr) ==
             SQLITE_OK);
    while (sqlite3_step(st) == SQLITE_ROW) {
      const int32_t u = sqlite3_column_int(st, 0);
      const int32_t v = sqlite3_column_int(st, 1);
      const int32_t tun = sqlite3_column_int(st, 2);
      out_deg[u] += 1;
      if (tun == 0) {
        const uint64_t key =
            (static_cast<uint64_t>(static_cast<uint32_t>(u)) << 32) |
            static_cast<uint64_t>(static_cast<uint32_t>(v));
        surface_edges.insert(key);
      }
    }
    sqlite3_finalize(st);
  }
  sqlite3_close(db);

  // Also open via WorldDb to verify continuous road-graph reachability.
  neon::store::WorldDb world;
  std::string werr;
  SR_CHECK(world.Open(world_db_path, true, werr));

  for (const auto& t : disk_eng.Tracks()) {
    SR_CHECK(t.route_nodes.size() >= 30U);
    SR_CHECK(t.total_length_m >= 2500.0 && t.total_length_m <= 10000.0);

    // Verify all rival vehicle & driver records.
    for (const auto& r : t.rivals) {
      SR_CHECK(r.vehicle_record.rfind("Vehicle.", 0) == 0);
      SR_CHECK(driver_records.contains(r.driver_record));
    }

    // Verify every route node exists in world.db, has out_deg > 0, and every consecutive edge is surface-only.
    for (size_t i = 0; i < t.route_nodes.size(); ++i) {
      const auto& rn = t.route_nodes[i];
      const auto it = db_nodes.find(rn.node_id);
      SR_CHECK(it != db_nodes.end());
      SR_CHECK(std::hypot(it->second.x - rn.pos.x, it->second.y - rn.pos.y) <= 0.05);
      SR_CHECK(std::abs(it->second.z - rn.pos.z) <= 0.05);
      SR_CHECK(out_deg[rn.node_id] > 0);
      if (i + 1U < t.route_nodes.size()) {
        const uint64_t key =
            (static_cast<uint64_t>(static_cast<uint32_t>(rn.node_id)) << 32) |
            static_cast<uint64_t>(static_cast<uint32_t>(t.route_nodes[i + 1U].node_id));
        SR_CHECK(surface_edges.contains(key));
        SR_CHECK(t.route_nodes[i + 1U].dist_m > rn.dist_m);
      }
    }

    // Verify ordered checkpoints match their route_idx and WorldDb road path reaches finish.
    size_t previous_gate = 0;
    for (const auto& gate : t.checkpoints) {
      SR_CHECK(gate.route_idx > previous_gate);
      SR_CHECK(gate.route_idx < t.route_nodes.size());
      const auto& node = t.route_nodes[gate.route_idx];
      SR_CHECK(gate.pos.x == node.pos.x && gate.pos.y == node.pos.y && gate.pos.z == node.pos.z);
      SR_CHECK(node.dist_m - t.route_nodes[previous_gate].dist_m > 2.0 * gate.radius_m);
      previous_gate = gate.route_idx;
    }
    SR_CHECK(previous_gate == t.route_nodes.size() - 1U);

    const auto& mid_gate = t.checkpoints[t.checkpoints.size() / 2U];
    const auto mid_path = world.FindRoadPath(
        t.route_nodes.front().node_id,
        t.route_nodes[mid_gate.route_idx].node_id);
    SR_CHECK(mid_path.found);

    // Verify start proximity lookup hits this track within 20 m and rejects > 20 m.
    const auto& s = t.route_nodes.front().pos;
    SR_CHECK(disk_eng.FindNearestStartTrack(s.x + 5.0, s.y - 5.0, s.z, 20.0) ==
             disk_eng.FindTrackIndexById(t.id));
    SR_CHECK(disk_eng.FindNearestStartTrack(s.x + 40.0, s.y + 40.0, s.z, 20.0) == -1);
  }
}

void TestPayoutTiersAndFormatting() {
  // 1st = 3.5x, 2nd = 1.5x, 3rd = 1.0x refund, 4th+ = 0.
  SR_CHECK(ComputeRacePayout(10000, 1) == 35000);
  SR_CHECK(ComputeRacePayout(10000, 2) == 15000);
  SR_CHECK(ComputeRacePayout(10000, 3) == 10000);
  SR_CHECK(ComputeRacePayout(10000, 4) == 0);
  SR_CHECK(ComputeRacePayout(10000, 5) == 0);
  SR_CHECK(ComputeRacePayout(10000, 0) == 0);

  SR_CHECK(ComputeRacePayout(2500, 1) == 8750);
  SR_CHECK(ComputeRacePayout(2500, 2) == 3750);
  SR_CHECK(ComputeRacePayout(2500, 3) == 2500);
  SR_CHECK(ComputeRacePayout(4000, 1) == 14000);
  SR_CHECK(ComputeRacePayout(6000, 1) == 21000);

  SR_CHECK(FormatRaceTime(0.0f) == "00:00.0");
  SR_CHECK(FormatRaceTime(102.34f) == "01:42.3");
  SR_CHECK(FormatOrdinalPlace(1) == "1ST");
  SR_CHECK(FormatOrdinalPlace(2) == "2ND");
  SR_CHECK(FormatOrdinalPlace(3) == "3RD");
  SR_CHECK(FormatOrdinalPlace(4) == "4TH");
  SR_CHECK(FormatOrdinalPlace(5) == "5TH");
}

void TestStateMachineCheckpointSequencingAndLiveRanking() {
  StreetRacingEngine eng;
  eng.SetTracks({MakeSyntheticStraightTrack()});

  // Insufficient wallet refuses entry.
  std::string reason;
  SR_CHECK(eng.StartRace(0, 3999, &reason) == 0);
  SR_CHECK(!reason.empty());
  SR_CHECK(eng.Phase() == RacePhase::Idle);

  // Valid entry deducts 4000 and enters Staging.
  SR_CHECK(eng.StartRace(0, 10000, &reason) == 4000);
  SR_CHECK(eng.Phase() == RacePhase::Staging);
  SR_CHECK(eng.TotalRacers() == 5);
  SR_CHECK(eng.TotalCheckpoints() == 4);
  // Cannot double-start while active.
  SR_CHECK(eng.StartRace(0, 10000, &reason) == 0);

  // Verify staggered grid spacing ahead of start line.
  for (int i = 0; i < 4; ++i) {
    const auto* r = eng.FindRival(i);
    SR_CHECK(r != nullptr);
    const double expected_y = kRaceGridFirstAheadM + static_cast<double>(i) * kRaceGridRowSpacingM;
    SR_CHECK(std::abs(r->grid_pose.pos.y - expected_y) < 0.05);
    const double expected_x = (i % 2 == 0) ? -kRaceGridLateralOffsetM : kRaceGridLateralOffsetM;
    SR_CHECK(std::abs(r->grid_pose.pos.x - expected_x) < 0.05);
  }

  AdvanceThroughStagingAndCountdown(eng, 0.0, 0.0, 10.0);

  // Out-of-order checkpoint visit (jumping near CP 2 before CP 0) must NOT advance checkpoint!
  eng.Step(0.1f, 0.0, 750.0, 10.0, true);
  SR_CHECK(eng.PlayerCheckpointIndex() == 0);

  // Wrong Z elevation at CP 0 (25 m above road) must NOT trigger CP 0!
  eng.Step(0.1f, 0.0, 250.0, 35.0, true);
  SR_CHECK(eng.PlayerCheckpointIndex() == 0);

  // Swept-segment crossing: move from y=220 to y=280 in one step (passing right over CP 0 at y=250).
  eng.Step(0.1f, 0.0, 220.0, 10.0, true);
  SR_CHECK(eng.PlayerCheckpointIndex() == 0);
  auto ev_cp0 = eng.Step(0.6f, 0.0, 280.0, 10.0, true);
  SR_CHECK(ev_cp0.player_passed_checkpoint && ev_cp0.checkpoint_just_passed == 0);
  SR_CHECK(eng.PlayerCheckpointIndex() == 1);

  // Live position ranking test:
  // Player is at CP 1, y=310 (190 m from CP 1 at y=500).
  // Rival 0 passes CP 0 & CP 1 -> at CP 2, y=510 (ahead -> 1st).
  // Rival 1 passes CP 0 -> at CP 1, y=350 (150 m from CP 1 -> 2nd).
  // Player at CP 1, y=310 (190 m from CP 1 -> 3rd).
  // Rival 2 still at CP 0, y=200 (-> 4th).
  // Rival 3 destroyed/retired at CP 1, y=450 (-> 5th, behind active racers!).
  eng.UpdateRivalTelemetry(0, 0.0, 250.0, 10.0, true, true);
  eng.UpdateRivalTelemetry(1, 0.0, 250.0, 10.0, true, true);
  eng.UpdateRivalTelemetry(2, 0.0, 200.0, 10.0, true, true);
  eng.UpdateRivalTelemetry(3, 0.0, 250.0, 10.0, true, true);
  eng.Step(0.1f, 0.0, 295.0, 10.0, true);

  eng.UpdateRivalTelemetry(0, 0.0, 510.0, 10.0, true, true);  // Passes CP 1 (at y=500) -> cp_idx=2
  eng.UpdateRivalTelemetry(1, 0.0, 350.0, 10.0, true, true);  // Still cp_idx=1, closer than player
  eng.UpdateRivalTelemetry(2, 0.0, 210.0, 10.0, true, true);  // Still cp_idx=0
  eng.UpdateRivalTelemetry(3, 0.0, 450.0, 10.0, true, false); // Destroyed -> retired!
  eng.Step(0.1f, 0.0, 310.0, 10.0, true);

  SR_CHECK(eng.FindRival(0)->live_position == 1);
  SR_CHECK(eng.FindRival(1)->live_position == 2);
  SR_CHECK(eng.PlayerPosition() == 3);
  SR_CHECK(eng.FindRival(2)->live_position == 4);
  SR_CHECK(eng.FindRival(3)->retired);
  SR_CHECK(eng.FindRival(3)->live_position == 5);

  // Corner speed check: Rival 1 at y=430 approaching sharp corner at y=450..550 (speed_mps=14)
  // must drop min_speed to 0 and cap lookahead_speed_mps cleanly.
  eng.UpdateRivalTelemetry(1, 0.0, 430.0, 10.0, true, true);
  eng.Step(0.1f, 0.0, 320.0, 10.0, true);
  SR_CHECK(eng.FindRival(1)->lookahead_min_speed_mps == 0.0f);
  SR_CHECK(!eng.FindRival(1)->clear_traffic);
  SR_CHECK(eng.FindRival(1)->lookahead_speed_mps <= 14.0f);

  // Now Rival 0 finishes FIRST before player!
  eng.UpdateRivalTelemetry(0, 0.0, 750.0, 10.0, true, true);
  eng.Step(0.1f, 0.0, 500.0, 10.0, true);  // Player passes CP 1 -> cp_idx=2
  eng.UpdateRivalTelemetry(0, 0.0, 1000.0, 10.0, true, true);
  eng.Step(0.1f, 0.0, 750.0, 10.0, true);  // Player passes CP 2 -> cp_idx=3; Rival 0 finishes!
  SR_CHECK(eng.FindRival(0)->finished);
  SR_CHECK(eng.FindRival(0)->live_position == 1);

  // Player crosses finish line -> finishes 2ND -> 1.5x payout (6000) + 2nd SC (300) + first PB!
  auto ev_fin = eng.Step(0.5f, 0.0, 1000.0, 10.0, true);
  SR_CHECK(ev_fin.player_finished);
  SR_CHECK(eng.Phase() == RacePhase::Finished);
  const auto& sum = eng.LastFinishSummary();
  SR_CHECK(sum.valid && sum.finished && !sum.aborted);
  SR_CHECK(sum.finish_place == 2);
  SR_CHECK(sum.payout_eddies == 6000);
  SR_CHECK(sum.street_cred_xp == 300);
  SR_CHECK(sum.new_personal_best);
  const float first_time = sum.elapsed_sec;

  const auto pb1 = eng.GetPersonalBest("test_strip");
  SR_CHECK(pb1.races_completed == 1 && pb1.wins == 0 && pb1.best_place == 2);
  SR_CHECK(std::abs(pb1.best_time_sec - first_time) < 0.01f);

  // Reset and run a faster 1st-place race -> new PB, 3.5x payout (14000), wins == 1!
  eng.ResetToIdle();
  SR_CHECK(eng.Phase() == RacePhase::Idle);
  SR_CHECK(eng.StartRace(0, 10000) == 4000);
  AdvanceThroughStagingAndCountdown(eng, 0.0, 0.0, 10.0);
  eng.Step(0.2f, 0.0, 250.0, 10.0, true);
  eng.Step(0.2f, 0.0, 500.0, 10.0, true);
  eng.Step(0.2f, 0.0, 750.0, 10.0, true);
  auto ev_win = eng.Step(0.2f, 0.0, 1000.0, 10.0, true);
  SR_CHECK(ev_win.player_finished);
  SR_CHECK(eng.LastFinishSummary().finish_place == 1);
  SR_CHECK(eng.LastFinishSummary().payout_eddies == 14000);
  SR_CHECK(eng.LastFinishSummary().street_cred_xp == 600);
  SR_CHECK(eng.LastFinishSummary().new_personal_best);
  const auto pb2 = eng.GetPersonalBest("test_strip");
  SR_CHECK(pb2.races_completed == 2 && pb2.wins == 1 && pb2.best_place == 1);
  SR_CHECK(pb2.best_time_sec < first_time);
}

void TestWrongWayOffTrackRecoveryAndAbortCleanup() {
  StreetRacingEngine eng;
  eng.SetTracks({MakeSyntheticStraightTrack()});
  SR_CHECK(eng.StartRace(0, 5000) == 4000);
  AdvanceThroughStagingAndCountdown(eng, 0.0, 100.0, 10.0);

  // 1. Wrong-way detection: drive South (-Y) away from CP 0 (y=250) for > 1.5 s.
  eng.Step(0.5f, 0.0, 90.0, 10.0, true);
  eng.Step(0.5f, 0.0, 80.0, 10.0, true);
  eng.Step(0.6f, 0.0, 68.0, 10.0, true);
  SR_CHECK(eng.IsWrongWay());
  // Turning back North clears wrong-way immediately.
  eng.Step(0.5f, 0.0, 85.0, 10.0, true);
  SR_CHECK(!eng.IsWrongWay());

  // 2. Off-track warning (> 55 m lateral) and recovery request after 5.0 s.
  eng.Step(1.0f, 80.0, 85.0, 10.0, true);
  SR_CHECK(eng.IsOffTrack());
  SR_CHECK(eng.OffTrackDistanceM() > 75.0);
  bool recovered = false;
  for (int i = 0; i < 6; ++i) {
    auto ev = eng.Step(1.0f, 80.0, 85.0, 10.0, true);
    if (ev.recovery_requested) {
      recovered = true;
      break;
    }
  }
  SR_CHECK(recovered);
  const auto rec_pose = eng.GetPlayerRecoveryPose();
  SR_CHECK(std::abs(rec_pose.pos.x) < 1.0);  // Snaps back to road centerline!

  // Returning on track clears off-track warning.
  eng.Step(0.5f, 0.0, 100.0, 10.0, true);
  SR_CHECK(!eng.IsOffTrack());

  // 3. Leaving vehicle for 10 s does NOT abort; returning resets timer.
  for (int i = 0; i < 10; ++i) {
    auto ev = eng.Step(1.0f, 0.0, 100.0, 10.0, false);
    SR_CHECK(!ev.race_aborted);
  }
  SR_CHECK(eng.Phase() == RacePhase::Racing);
  SR_CHECK(eng.OutOfVehicleRemainingSec() < 6.0f);
  eng.Step(0.5f, 0.0, 100.0, 10.0, true);
  SR_CHECK(eng.OutOfVehicleRemainingSec() >= 14.9f);

  // 4. Leaving vehicle for > 15 s aborts cleanly with 0 payout & 0 Street Cred.
  bool aborted = false;
  for (int i = 0; i < 17; ++i) {
    auto ev = eng.Step(1.0f, 0.0, 100.0, 10.0, false);
    if (ev.race_aborted) {
      aborted = true;
      break;
    }
  }
  SR_CHECK(aborted);
  SR_CHECK(eng.Phase() == RacePhase::Aborted);
  SR_CHECK(eng.LastFinishSummary().aborted);
  SR_CHECK(eng.LastFinishSummary().payout_eddies == 0);
  SR_CHECK(eng.LastFinishSummary().street_cred_xp == 0);

  // 5. ResetToIdle restores clean state & allows manual abort test.
  eng.ResetToIdle();
  SR_CHECK(eng.Phase() == RacePhase::Idle);
  SR_CHECK(eng.Rivals().empty());
  SR_CHECK(eng.StartRace(0, 5000) == 4000);
  SR_CHECK(eng.AbortRace("Player cancelled"));
  SR_CHECK(eng.Phase() == RacePhase::Aborted);
  SR_CHECK(eng.LastFinishSummary().abort_reason == "Player cancelled");
  eng.ResetToIdle();
  SR_CHECK(eng.Phase() == RacePhase::Idle);
}

void TestFinishOrderWithinOneSampleAndPersistedBest() {
  StreetRacingEngine eng;
  eng.SetTracks({MakeSyntheticStraightTrack()});
  eng.RestoreBestTime(0, 0.5f);
  SR_CHECK(eng.StartRace(0, 5000) == 4000);
  AdvanceThroughStagingAndCountdown(eng, 0.0, 0.0, 10.0);

  // Only mounted drivers can clear gates. Both cars approach the finish.
  eng.Step(0.1f, 0.0, 250.0, 10.0, false);
  SR_CHECK(eng.PlayerCheckpointIndex() == 0);
  for (double y : {250.0, 500.0, 750.0, 970.0}) {
    eng.UpdateRivalTelemetry(0, 0.0, y + 5.0, 10.0, true, true);
    eng.Step(0.1f, 0.0, y, 10.0, true);
  }

  // Both cross within the next sample. The rival started closer to the gate.
  eng.UpdateRivalTelemetry(0, 0.0, 1005.0, 10.0, true, true);
  const auto ev = eng.Step(0.4f, 0.0, 1000.0, 10.0, true);
  SR_CHECK(ev.player_finished);
  SR_CHECK(eng.LastFinishSummary().finish_place == 2);
  SR_CHECK(!eng.LastFinishSummary().new_personal_best);
  SR_CHECK(eng.LastFinishSummary().personal_best_sec == 0.5f);
}

void TestGridTimeoutAndMissingRival() {
  StreetRacingEngine eng;
  eng.SetTracks({MakeSyntheticStraightTrack()});
  SR_CHECK(eng.StartRace(0, 5000) == 4000);
  eng.Step(1.0f, 0.0, 0.0, 10.0, true);
  SR_CHECK(eng.Phase() == RacePhase::Staging);
  const auto timeout = eng.Step(kRaceStagingMaxSec, 0.0, 0.0, 10.0, true);
  SR_CHECK(timeout.race_aborted && timeout.grid_failed);
  SR_CHECK(eng.LastFinishSummary().aborted);
  eng.ResetToIdle();

  SR_CHECK(eng.StartRace(0, 5000) == 4000);
  AdvanceThroughStagingAndCountdown(eng, 0.0, 0.0, 10.0);
  eng.UpdateRivalTelemetry(0, 0.0, 0.0, 10.0, false, false);
  eng.Step(1.0f, 0.0, 0.0, 10.0, true);
  SR_CHECK(eng.FindRival(0)->retired);
  SR_CHECK(eng.FindRival(0)->checkpoint_index == 0);
  SR_CHECK(!eng.FindRival(0)->finished);
}

}  // namespace

int RunStreetRacingTests(const std::string& world_db_path) {
  g_racing_failures = 0;
  TestCuratedTracksAgainstWorldDb(world_db_path);
  TestPayoutTiersAndFormatting();
  TestStateMachineCheckpointSequencingAndLiveRanking();
  TestWrongWayOffTrackRecoveryAndAbortCleanup();
  TestFinishOrderWithinOneSampleAndPersistedBest();
  TestGridTimeoutAndMissingRival();
  return g_racing_failures;
}
