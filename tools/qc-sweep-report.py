#!/usr/bin/env python3
"""Automated pass/fail grader for unattended NeonAscendancyQC Auto-Sweep runs.

Reads `qc.log` from the deployed NeonAscendancyQC folder plus the newest native
log (`red4ext/logs/neonascendancy-*.log`) and grades every swept node against
10 mechanical gates without requiring manual tour notes:

  1. ARRIVAL_FAIL / FELL_FLOOR  - bad teleport landing, rescued fall, or |z-area.z| > 6 m
  2. SPAWN_SHORT / SPAWN_FAIL   - spawned < 90% of planned, failed > 0, or fell > 0
  3. WORKSPOT_FAIL              - Garrison.WorkspotFail lines or workspots < 80% of assigned
  4. STACKING                   - any two live NA_* garrison units < 1.1 m apart
  5. STUCK_PATROL               - native stuck > 0, or 0 NA_* units moved > 0.5 m between
                                  5 s mid-settle and 12 s final snapshot on a patrolled node
  6. BROKEN_LIFT                - non-excluded LiftDevice or ElevatorFloorTerminal that is
                                  disabled, unpowered, off, or has authorization on
  7. LOCKED_DOOR                - non-excluded static/disabled/unpowered Door in snapshot
  8. HOSTILE_OR_DEAD            - dead or unprovoked Alerted/Combat/Hostile NPC in snapshot
  9. QUEST_OR_CORPSE            - quest-marked container/vehicle or corpse left in snapshot
 10. REGRESSION / LIVE_CAP      - deleted world_deletions IDs still present, expected DJs
                                  missing, or peak live units > 96 ceiling

Writes `~/.cache/neon-ascendancy/extracts/venues/qc-sweep-report.md` and exits
0 when every graded step passes, 1 when any failure is found.

Usage:
  tools/qc-sweep-report.py
  tools/qc-sweep-report.py --auto-only
  tools/qc-sweep-report.py --log path/to/qc.log --native-log path/to/log
"""
from __future__ import annotations

import argparse
import json
import math
import re
import shlex
import sys
from collections import Counter, OrderedDict
from datetime import datetime, timedelta
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CET = Path.home() / "Games" / "Cyberpunk 2077" / "bin/x64/plugins/cyber_engine_tweaks"
QC_DIR = CET / "mods" / "NeonAscendancyQC"
NATIVE_LOGS = Path.home() / "Games" / "Cyberpunk 2077" / "red4ext" / "logs"
CACHE = Path.home() / ".cache" / "neon-ascendancy/extracts/venues"

ANCHORS_PATH = ROOT / "data/territory/node_anchors.json"
CLASSIFICATION_PATH = ROOT / "data/venues/classification.json"
LIFT_EXCLUSIONS_PATH = ROOT / "data/venues/lift_exclusions.json"
WORLD_DELETIONS_PATH = ROOT / "data/venues/world_deletions.json"
SWEEP_RULES_PATH = ROOT / "data/venues/sweep_rules.json"

LIVE_CEILING = 96
STACKING_MIN_M = 1.1
DUPLICATE_MIN_M = 0.25  # below this a pair is a duplicate spawn, never transit
PATROL_MOVE_MIN_M = 0.5
ELEVATION_MAX_DZ = 6.0

GARRISON_RE = re.compile(
    r"Garrison: node=(?P<node>\S+) event=(?P<event>\S+) "
    r"spawned=(?P<spawned>\d+)/(?P<planned>\d+) failed=(?P<failed>\d+) "
    r"fell=(?P<fell>\d+) stuck=(?P<stuck>\d+) stuck_routes=(?P<routes>\S+)"
    r"(?: workspots=(?P<ws_in>\d+)/(?P<ws_assigned>\d+))?"
)
LINE_TIME_RE = re.compile(r"\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)")
# A node visit's summaries print from stream-in (12 s settle before the QC row)
# up to 32 s later, or at stream-out after V leaves. Lines outside this window
# around the row belong to another visit (a later raid or kill step at the node).
VISIT_BEFORE_S = 60
VISIT_AFTER_S = 90
WORKSPOT_FAIL_RE = re.compile(
    r"Garrison\.WorkspotFail: node=(?P<node>\S+) unresolved spotRef=(?P<spot>\S+)"
)
STUB_STRESS_RE = re.compile(r"Garrison\.StubStress:.*")
KILL_TEST_RE = re.compile(r"Garrison\.KillTest:.*")
RELOAD_CHECK_RE = re.compile(r"Garrison\.ReloadCheck:.*")
ASSAULT_SPAWN_RE = re.compile(r"Assault\.Spawn:.*")
# QC steps that kill guards or run a raid on purpose; gate 8 does not apply.
COMBAT_TEST_STEPS = {"kill-test", "assault-spawn", "raid-from-battle"}
# S17: waves and lift transitions join the raid's battle line in the report, so
# a run shows whether the squad spawned on the target floor and rode the lift.
ASSAULT_BATTLE_RE = re.compile(r"(?:Assault\.(?:Battle|QcLaunch|Wave|Lift|Combat)|Arena\.(?:Relation|Done)):.*")

# Regression assertions for previously fixed venue cast issues.
EXPECTED_VENUE_RECORDS: dict[str, list[tuple[str, str]]] = {}


def load_json(path: Path):
    return json.loads(path.read_text(encoding="utf-8"))


def native_log_for(rows: list[dict]) -> Path | None:
    """The native log of the game session the graded rows came from: the newest
    log that started before the latest row and has a garrison stream-in. A
    later session (a new game, a boot to the menu) holds none of the run's
    summary lines and would grade every runtime gate clean."""
    times = []
    for r in rows:
        try:
            times.append(datetime.strptime(str(r.get("time")), "%Y-%m-%d %H:%M:%S"))
        except ValueError:
            pass
    last = max(times) if times else None
    for log in sorted(NATIVE_LOGS.glob("neonascendancy-*.log"), reverse=True):
        try:
            started = datetime.strptime(log.stem.removeprefix("neonascendancy-"), "%Y-%m-%d-%H-%M-%S")
        except ValueError:
            started = None
        if last is not None and started is not None and started > last:
            continue
        if "Garrison.StreamIn" in log.read_text(encoding="utf-8", errors="replace"):
            return log
    return None


def read_entries(path: Path, auto_only: bool, run_id: str | None) -> list[dict]:
    out = []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        try:
            row = json.loads(line)
        except json.JSONDecodeError:
            continue
        if not isinstance(row, dict) or row.get("verdict") not in ("ok", "problem", "skip"):
            continue
        if auto_only and not row.get("auto"):
            continue
        if run_id and row.get("auto_run") != run_id:
            continue
        out.append(row)
    return out


def latest_by_step(entries: list[dict]) -> "OrderedDict[tuple[str, str], dict]":
    latest: OrderedDict[tuple[str, str], dict] = OrderedDict()
    for row in entries:
        key = (str(row.get("plan", "")), str(row.get("step", "")))
        latest.pop(key, None)
        latest[key] = row
    return latest


def parse_native_log(path: Path | None):
    stream_in: dict[str, list[dict]] = {}
    stream_out: dict[str, list[dict]] = {}
    ws_fails: dict[str, list[str]] = {}
    stub_stress: list[str] = []
    kill_test: list[str] = []
    reload_check: list[str] = []
    assault_spawn: list[str] = []
    assault_battle: list[str] = []
    if not path or not path.exists():
        return (stream_in, stream_out, ws_fails, stub_stress, kill_test, reload_check,
                assault_spawn, assault_battle)
    for line_no, line in enumerate(
        path.read_text(encoding="utf-8", errors="replace").splitlines(), 1
    ):
        m = GARRISON_RE.search(line)
        if m:
            tm = LINE_TIME_RE.match(line)
            rec = {
                "line": line_no,
                "time": datetime.strptime(tm[1], "%Y-%m-%d %H:%M:%S") if tm else None,
                "spawned": int(m["spawned"]),
                "planned": int(m["planned"]),
                "failed": int(m["failed"]),
                "fell": int(m["fell"]),
                "stuck": int(m["stuck"]),
                "routes": [] if m["routes"] == "none" else m["routes"].split(","),
                "ws_in": int(m["ws_in"]) if m["ws_in"] is not None else None,
                "ws_assigned": int(m["ws_assigned"]) if m["ws_assigned"] is not None else None,
                "raw": line.strip(),
            }
            if m["event"] == "StreamIn":
                stream_in.setdefault(m["node"], []).append(rec)
            elif m["event"] == "StreamOut":
                stream_out.setdefault(m["node"], []).append(rec)
            continue
        wm = WORKSPOT_FAIL_RE.search(line)
        if wm:
            ws_fails.setdefault(wm["node"], []).append(wm["spot"])
            continue
        if STUB_STRESS_RE.search(line):
            stub_stress.append(line.strip())
            continue
        if KILL_TEST_RE.search(line):
            kill_test.append(line.strip())
            continue
        if RELOAD_CHECK_RE.search(line):
            reload_check.append(line.strip())
            continue
        if ASSAULT_SPAWN_RE.search(line):
            assault_spawn.append(line.strip())
            continue
        if ASSAULT_BATTLE_RE.search(line):
            assault_battle.append(line.strip())
    return (stream_in, stream_out, ws_fails, stub_stress, kill_test, reload_check,
            assault_spawn, assault_battle)


def visit_records(records: list[dict], row: dict) -> list[dict]:
    """The node's summary lines that belong to this QC row's visit."""
    try:
        at = datetime.strptime(str(row.get("time")), "%Y-%m-%d %H:%M:%S")
    except ValueError:
        return records
    lo, hi = at - timedelta(seconds=VISIT_BEFORE_S), at + timedelta(seconds=VISIT_AFTER_S)
    return [r for r in records if r.get("time") is not None and lo <= r["time"] <= hi]


def dist3(a: list[float], b: list[float]) -> float:
    return math.sqrt((a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2 + (a[2] - b[2]) ** 2)


def clean_id(val) -> str:
    return str(val or "").removesuffix("ULL").strip()


RAID_FIELD_RE = re.compile(r"\b([a-z_]+)=([^\s]+)")


def grade_raid_line(row: dict, fail) -> None:
    """The raid step's own pass/fail: it fought, and on a lift route every
    rider rode the car, walked out at a probed walkable exit, and none was
    moved by the game. Each failure names the exact counter, so an agent
    reads what broke from the report instead of a playtest."""
    result = row.get("result") if isinstance(row.get("result"), dict) else {}
    status = str(result.get("status") or "")
    if not status.startswith("Done: battle="):
        return
    f = dict(RAID_FIELD_RE.findall(status))

    def num(key: str) -> int:
        try:
            return int(f.get(key, "0"))
        except ValueError:
            return 0

    if f.get("fought") == "none":
        fail("RAID_NO_FIGHT", "nobody went down on either side (fought=none)",
             "Assault.Combat lines: atk_top_none / attitude groups")
    if f.get("requires_lift") != "1":
        return
    if "exit_probe" not in f:
        fail("RAID_LIFT_UNCHECKED", "the raid line has no lift check (old build?)", "Redeploy")
        return
    if f["exit_probe"] != "ok":
        fail("RAID_EXIT_PROBE", f"exit_probe={f['exit_probe']}: no walkable exit with a path to the defenders "
             "was found at the floor riders left (or none left yet)",
             "Assault.LiftExit line: walkable/pathed counts; car at the floor?")
    if num("lift_placed") > 0:
        fail("RAID_LIFT_PLACED", f"lift_placed={num('lift_placed')}: riders the car did not carry "
             f"(carried={num('lift_carried')})", "Assault.Lift atk_z: riders off the car floor")
    if num("exit_teleports") > 0:
        fail("RAID_EXIT_TELEPORT", f"exit_teleports={num('exit_teleports')}: riders still in the car "
             "after 15 s (walk-out failed)", "Assault.LiftExit point; doors at that floor")
    if num("relocated") > 0:
        fail("RAID_RELOCATED", f"relocated={num('relocated')}: attackers the game moved by itself "
             "(a move target off the walkable floor)", "Assault.Relocated lines: from/to")


def grade_step(
    row: dict,
    anchors_by_id: dict[str, dict],
    excluded_lifts: set[str],
    deleted_ids: set[str],
    rules: dict,
    stream_in: dict[str, list[dict]],
    stream_out: dict[str, list[dict]],
    ws_fails: dict[str, list[str]],
) -> tuple[list[dict], dict]:
    """Return (failures[], metrics_dict) for one QC log row."""
    failures: list[dict] = []
    metrics: dict = {}
    node_id = row.get("node")
    snap = row.get("snapshot") if isinstance(row.get("snapshot"), dict) else None

    def fail(code: str, detail: str, fix_hint: str = ""):
        failures.append({"code": code, "detail": detail, "fix": fix_hint})

    # Manual/system-call failure recorded directly by the runner
    for issue in row.get("auto_issues") or []:
        s = str(issue)
        if any(k in s for k in ("arrival", "Fell through", "fell_through", "Did not arrive")):
            fail("ARRIVAL_FAIL", s, "Check breach_points / qc-plan.py::entrance() z-guard")
        elif "_returned_false" in s or "failed" in s.lower():
            fail("SYSTEM_CALL_FAIL", s, "Inspect system call target in GarrisonSystem.reds")

    if row.get("rescued"):
        fail("FELL_FLOOR", "Player fell through floor and was rescued to fallback", "Adjust landing pos in tools/qc-plan.py")

    if row.get("step") == "raid-from-battle":
        grade_raid_line(row, fail)

    if not node_id:
        return failures, metrics

    anchor = anchors_by_id.get(node_id)
    area_pos = anchor["area"]["pos"] if anchor else None
    player = row.get("player")

    # 1. Arrival elevation / horizontal sanity
    if area_pos and player and len(player) >= 3:
        horiz = math.hypot(player[0] - area_pos[0], player[1] - area_pos[1])
        dz = player[2] - area_pos[2]
        metrics["player_dz"] = round(dz, 2)
        if abs(dz) > ELEVATION_MAX_DZ and anchor and anchor["area"]["radius"] < 90:
            fail(
                "ARRIVAL_FAIL",
                f"Player landed at z={player[2]:.2f} vs area z={area_pos[2]:.2f} (dz={dz:+.2f}m, horiz={horiz:.1f}m)",
                "Check breach_points / entrance() elevation filter",
            )

    # 2. Native Garrison log checks (latest StreamIn + StreamOut for this node)
    rt_rules = rules.get("garrison_runtime", {})
    min_spawn_share = float(rt_rules.get("min_spawn_share", 0.9))
    min_ws_share = float(rt_rules.get("min_workspot_share", 0.8))

    si_list = visit_records(stream_in.get(node_id) or [], row)
    so_list = visit_records(stream_out.get(node_id) or [], row)
    latest_si = si_list[-1] if si_list else None
    latest_so = so_list[-1] if so_list else None

    # Spawn totals only come from the settled StreamIn summary (32 s). The
    # StreamOut line's `spawned` is the live count at stream-out, after budget
    # shedding and deferred despawns, so it is not a spawn-success measure.
    spawn_rec = latest_si
    if spawn_rec is not None:
        metrics["spawned"] = f"{spawn_rec['spawned']}/{spawn_rec['planned']}"
        if spawn_rec["planned"] > 0 and spawn_rec["spawned"] < min_spawn_share * spawn_rec["planned"]:
            fail(
                "SPAWN_SHORT",
                f"spawned {spawn_rec['spawned']}/{spawn_rec['planned']} (failed={spawn_rec['failed']})",
                "Check GarrisonSystem.reds stream-in radius & navmesh spots",
            )
        if spawn_rec["failed"] > 0:
            fail("SPAWN_FAIL", f"failed={spawn_rec['failed']}", "Check spawn positions / entity templates")

    # Fell/stuck are cumulative, so the last summary of the visit is the truth.
    # The StreamIn summary needs 32 s to print; reading it alone hid `fell` on
    # short visits (loc_sts_wat_nid_06 fell=2 read clean).
    event_rec = latest_si
    if latest_so is not None and (
        event_rec is None or latest_so.get("line", 0) > event_rec.get("line", 0)
    ):
        event_rec = latest_so
    if event_rec is not None:
        if event_rec["fell"] > 0:
            fail(
                "SPAWN_FAIL",
                f"fell={event_rec['fell']} (unit dropped >4 m below its post within 10 s)",
                "Move/drop the generated anchor in tools/extract-node-anchors.py (L6)",
            )
        # A fight step stops patrollers by design (they turn to fight).
        if event_rec["stuck"] > 0 and row.get("step") not in COMBAT_TEST_STEPS:
            fail("STUCK_PATROL", f"stuck={event_rec['stuck']} routes={event_rec['routes']}", "Fix patrol route waypoints")
    # Workspot counts only print on the settled StreamIn summary. A step that
    # starts a fight at the node knocks guards off their seats by design.
    if row.get("step") not in COMBAT_TEST_STEPS and latest_si and latest_si["ws_assigned"] and latest_si["ws_in"] is not None:
        metrics["workspots"] = f"{latest_si['ws_in']}/{latest_si['ws_assigned']}"
        if latest_si["ws_in"] < min_ws_share * latest_si["ws_assigned"]:
            fail(
                "WORKSPOT_FAIL",
                f"Only {latest_si['ws_in']}/{latest_si['ws_assigned']} units entered assigned workspots",
                "Check unloaded quest prefabs / Garrison.WorkspotFail lines",
            )

    # 3. Unresolved workspot refs from native log (note: logged by integer node_id or code)
    if ws_fails.get(node_id):
        uniq = sorted(set(ws_fails[node_id]))
        fail("WORKSPOT_FAIL", f"{len(uniq)} unresolved spotRef(s): {', '.join(uniq[:4])}", "Drop unloaded-prefab spot_ref in extract-node-anchors.py")

    # 4-10. Snapshot checks
    if not snap:
        if not latest_si:
            fail("NO_TELEMETRY", "No snapshot and no native StreamIn line found for node", "Verify NeonAscendancyProbe is deployed")
        return failures, metrics

    npcs = snap.get("npcs") or []
    devices = snap.get("devices") or []
    quest_objects = snap.get("quest_objects") or []

    na_npcs = [n for n in npcs if "Character.NA_" in str(n.get("record") or "")]
    metrics["snap_na_npcs"] = len(na_npcs)
    metrics["snap_total_npcs"] = len(npcs)
    if len(na_npcs) == 0:
        fail("SPAWN_SHORT", "0 NA_* garrison NPCs visible in area snapshot", "Check stream-in radius & garrison spawn")

    # Build mid-snapshot lookup once for both transit-filtered stacking (Gate 4)
    # and patrol movement checks (Gate 5).
    mid_npcs = row.get("mid_npcs")
    mid_by_id: dict[str, dict] = {}
    if isinstance(mid_npcs, list):
        for m in mid_npcs:
            if m.get("pos"):
                mid_by_id[clean_id(m.get("id"))] = m

    def moved_since_mid(npc: dict) -> bool:
        nid_s = clean_id(npc.get("id"))
        m = mid_by_id.get(nid_s)
        return bool(m and npc.get("pos") and dist3(m["pos"], npc["pos"]) >= PATROL_MOVE_MIN_M)

    def in_transit_patrol(npc: dict) -> bool:
        if moved_since_mid(npc):
            return True
        # A patroller spawned after mid_npcs has no mid sample yet; treat its
        # passing encounter near a seated unit as transit rather than a static stack.
        return npc.get("assignment") == 2 and clean_id(npc.get("id")) not in mid_by_id

    # 4. Stacking (< 1.1 m between stationary live NA_* garrison units;
    #    ignore pairs where either unit is moving or a post-mid patroller in transit)
    stacked_pairs = []
    for i in range(len(na_npcs)):
        pi = na_npcs[i].get("pos")
        if not pi:
            continue
        for j in range(i + 1, len(na_npcs)):
            pj = na_npcs[j].get("pos")
            if not pj:
                continue
            d = dist3(pi, pj)
            if d < STACKING_MIN_M:
                # A sub-0.25 m pair is never transit (two patrollers cannot
                # occupy the same point), so the transit exemption must not hide
                # an exact duplicate spawn (nid_06's 0.0 m pair, no mid sample).
                if d >= DUPLICATE_MIN_M and (in_transit_patrol(na_npcs[i]) or in_transit_patrol(na_npcs[j])):
                    continue
                stacked_pairs.append((round(d, 2), na_npcs[i].get("record"), pi))
    if stacked_pairs:
        worst = min(stacked_pairs, key=lambda x: x[0])
        fail(
            "STACKING",
            f"{len(stacked_pairs)} stacked NA_* pair(s) (<{STACKING_MIN_M}m); closest={worst[0]}m at {worst[2]}",
            "Check patrol start staggering / fallback spacing / duplicate posts",
        )

    # 5. Patrol movement delta (mid_npcs at 7 s vs final snapshot at 15 s = 8 s window).
    #    Skip seated workspot units; when entity assignment is present, grade patrollers
    #    (assignment == 2) only so static guard posts never produce false STUCK_PATROL flags.
    has_patrols = bool(anchor and (anchor.get("patrol_splines") or []))
    if mid_by_id and na_npcs and has_patrols:
        has_assignment = any(
            isinstance(n.get("assignment"), int) or isinstance(mid_by_id.get(clean_id(n.get("id")), {}).get("assignment"), int)
            for n in na_npcs
        )
        moved = 0
        compared = 0
        for n in na_npcs:
            nid_s = clean_id(n.get("id"))
            m = mid_by_id.get(nid_s)
            if not m or not n.get("pos"):
                continue
            if n.get("workspot") is True or m.get("workspot") is True:
                continue
            assign = n.get("assignment") if isinstance(n.get("assignment"), int) else m.get("assignment")
            if has_assignment and assign != 2:
                continue
            compared += 1
            if dist3(m["pos"], n["pos"]) >= PATROL_MOVE_MIN_M:
                moved += 1
        metrics["patrol_moved"] = f"{moved}/{compared}"
        min_compared = 1 if has_assignment else 4
        if compared >= min_compared and moved == 0:
            fail(
                "STUCK_PATROL",
                f"0/{compared} tracked patrol units moved >= {PATROL_MOVE_MIN_M}m over 8s settle on a patrolled node",
                "Verify patrol navmesh / SendMoveToPatrolPoint",
            )

    # 6. Broken lifts / floor terminals
    for d in devices:
        kind = d.get("kind")
        did = clean_id(d.get("id"))
        if kind in ("LiftDevice", "ElevatorFloorTerminal"):
            if did in excluded_lifts:
                continue
            probs = []
            if d.get("disabled") is True:
                probs.append("disabled")
            if d.get("powered") is False:
                probs.append("unpowered")
            if d.get("on") is False:
                probs.append("off")
            if d.get("auth_on") is True:
                probs.append("auth_on")
            if probs:
                fail(
                    "BROKEN_LIFT",
                    f"{kind} id={did} pos={d.get('pos')} state={','.join(probs)}",
                    "Check DeviceOverrides.reds LiftPolicy & lift_exclusions.json",
                )

    # 7. Locked / disabled impassable doors
    ignored_doors = {clean_id(x.get("id")) for x in rules.get("ignored_doors", []) if x.get("id")}
    for d in devices:
        if d.get("kind") != "Door":
            continue
        if d.get("lift"):
            continue
        did = clean_id(d.get("id"))
        if did in ignored_doors:
            continue
        # Skip invisible lockdown/blocker doors (appearance=none, e.g. #nid_06_dvc_door_lockdown):
        # powering them creates an invisible wall in an open doorway.
        if str(d.get("app") or "").strip().lower() in ("", "none"):
            continue
        if d.get("disabled") is True or d.get("powered") is False:
            fail(
                "LOCKED_DOOR",
                f"Door id={did} pos={d.get('pos')} disabled={d.get('disabled')} powered={d.get('powered')}",
                "Check DoorPolicy.reds / door_overrides.json",
            )
        elif d.get("static") is True and (d.get("locked") or d.get("sealed")) and not d.get("auth_valid") and not d.get("skill") and not d.get("hack") and not d.get("terminal"):
            fail(
                "LOCKED_DOOR",
                f"Impassable static door id={did} pos={d.get('pos')} locked={d.get('locked')} sealed={d.get('sealed')}",
                "Check DoorPolicy.reds / door_overrides.json",
            )

    # 8. Hostile / alert / dead NPCs (while V is invisible). Steps that start a
    # fight on purpose (a kill, a raid) leave guards alerted or dead by design.
    alert_states = set(rules.get("alert_states", ["Alerted", "Combat"]))
    for n in ([] if row.get("step") in COMBAT_TEST_STEPS else npcs):
        rec = str(n.get("record") or "?")
        if n.get("dead") is True:
            fail("HOSTILE_OR_DEAD", f"Dead NPC {rec} at {n.get('pos')}", "Check fall/spawn/crossfire")
        elif n.get("state") in alert_states or "Hostile" in str(n.get("attitude") or ""):
            fail("HOSTILE_OR_DEAD", f"Alert/Hostile NPC {rec} state={n.get('state')} attitude={n.get('attitude')}", "Check faction attitude / turrets")

    # 9. Quest objects & corpses left in venue
    for obj in quest_objects:
        oid = clean_id(obj.get("id"))
        if oid in deleted_ids:
            fail("DELETED_PROP_PRESENT", f"Deleted entity {oid} ({obj.get('app')}) still spawned!", "Rebuild & deploy neon_ascendancy_world.archive.xl")
        else:
            kind = "quest_object" if obj.get("quest") else "corpse"
            cmd = shlex.join(["python3", "tools/world-deletions.py", "add", oid, "--venue", str(node_id), "--why", f"Auto-sweep detected {kind}"])
            fail("QUEST_OR_CORPSE", f"{kind} id={oid} app={obj.get('app')} pos={obj.get('pos')}", cmd)

    # 10. Regression assertions (expected DJs/cast + live ceiling)
    for substr, label in EXPECTED_VENUE_RECORDS.get(node_id, []):
        if not any(substr.lower() in str(n.get("record") or "").lower() for n in npcs):
            fail("EXPECTED_CAST_MISSING", f"Expected {label} (record matching '{substr}') not present in snapshot", "Check venue prefab & community activation")

    frame = row.get("frame")
    if isinstance(frame, dict):
        metrics["avg_ms"] = frame.get("avg_ms")
        metrics["max_ms"] = frame.get("max_ms")
        metrics["live_max"] = frame.get("live_max")
        if isinstance(frame.get("live_max"), (int, float)) and frame["live_max"] > LIVE_CEILING:
            fail("LIVE_CAP_EXCEEDED", f"Peak live units {frame['live_max']} > ceiling {LIVE_CEILING}", "Check GarrisonSystem.reds shedding logic")

    return failures, metrics


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--log", type=Path, default=QC_DIR / "qc.log")
    ap.add_argument("--native-log", type=Path, default=None)
    ap.add_argument("--auto-only", action="store_true", help="Only grade entries with auto=true")
    ap.add_argument("--run", type=str, default=None, help="Only grade one specific auto_run id")
    ap.add_argument("--out", type=Path, default=CACHE / "qc-sweep-report.md")
    args = ap.parse_args()

    if not args.log.exists():
        print(f"No qc.log at {args.log}; run Auto-Sweep in Neon QC first.", file=sys.stderr)
        return 1

    entries = read_entries(args.log, args.auto_only, args.run)
    if not entries:
        print("No matching verdicts in qc.log.", file=sys.stderr)
        return 1

    latest = latest_by_step(entries)
    native_path = args.native_log or native_log_for(list(latest.values()))
    anchors_by_id = {n["id"]: n for n in load_json(ANCHORS_PATH)["nodes"]}
    lift_ex = load_json(LIFT_EXCLUSIONS_PATH)
    excluded_lifts = {clean_id(x["id"]) for k in ("lifts", "floors") for x in lift_ex.get(k, [])}
    deleted_ids = {clean_id(x.get("global_node_id")) for x in load_json(WORLD_DELETIONS_PATH).get("nodes", [])}
    rules = load_json(SWEEP_RULES_PATH)
    stream_in, stream_out, ws_fails, stub_stress, kill_test, reload_check, assault_spawn, assault_battle = (
        parse_native_log(native_path)
    )

    passed_steps: list[tuple[str, dict]] = []
    failed_steps: list[tuple[str, dict, list[dict], dict]] = []
    code_counts: Counter[str] = Counter()

    for (plan_id, step_id), row in latest.items():
        if row.get("verdict") == "skip":
            continue
        # Ignore pure non-node intro/outro steps unless they failed
        fails, metrics = grade_step(row, anchors_by_id, excluded_lifts, deleted_ids, rules, stream_in, stream_out, ws_fails)
        label = f"{plan_id}/{step_id}"
        if fails:
            failed_steps.append((label, row, fails, metrics))
            for f in fails:
                code_counts[f["code"]] += 1
        else:
            passed_steps.append((label, metrics))

    total = len(passed_steps) + len(failed_steps)
    lines = [
        "# Automated QC Sweep Report",
        "",
        f"- Generated: {datetime.now():%Y-%m-%d %H:%M}",
        f"- QC log: `{args.log}`",
        f"- Native log: `{native_path}`" if native_path else "- Native log: none",
        f"- **Scoreboard:** **{len(passed_steps)} / {total} PASS**, **{len(failed_steps)} FAIL**",
        "",
    ]

    if code_counts:
        lines += ["## Failure Breakdown", "", "| Gate | Count |", "| --- | ---: |"]
        for code, cnt in code_counts.most_common():
            lines.append(f"| `{code}` | {cnt} |")
        lines.append("")

    if stub_stress or kill_test or reload_check or assault_spawn or assault_battle:
        lines += ["## Runtime Checks", ""]
        for s in stub_stress[-4:]:
            lines.append(f"- `{s}`")
        for s in kill_test[-4:]:
            lines.append(f"- `{s}`")
        for s in reload_check[-4:]:
            lines.append(f"- `{s}`")
        for s in assault_spawn[-4:]:
            lines.append(f"- `{s}`")
        for s in assault_battle[-6:]:
            lines.append(f"- `{s}`")
        lines.append("")

    lines += ["## Actionable Failures", ""]
    if not failed_steps:
        lines += ["- **None! Every swept node passed all 10 mechanical gates.**", ""]
    else:
        for label, row, fails, metrics in failed_steps:
            node = row.get("node") or row.get("step")
            meta = ", ".join(f"{k}={v}" for k, v in metrics.items() if v is not None)
            lines.append(f"### `{node}` ({label})")
            if meta:
                lines.append(f"- Metrics: `{meta}`")
            for f in fails:
                hint = f" → _{f['fix']}_" if f.get("fix") else ""
                lines.append(f"- **`{f['code']}`**: {f['detail']}{hint}")
            lines.append("")

    lines += [f"## Clean Steps ({len(passed_steps)})", ""]
    if passed_steps:
        lines.append(", ".join(f"`{lbl.split('/', 1)[-1]}`" for lbl, _ in passed_steps))
    else:
        lines.append("(none)")
    lines.append("")

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text("\n".join(lines), encoding="utf-8")

    print(f"Auto-Sweep grade: {len(passed_steps)}/{total} PASS, {len(failed_steps)} FAIL -> {args.out}")
    for code, cnt in code_counts.most_common():
        print(f"  {code:22s}: {cnt}")
    return 1 if failed_steps else 0


if __name__ == "__main__":
    sys.exit(main())
