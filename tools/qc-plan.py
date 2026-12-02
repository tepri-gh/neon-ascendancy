#!/usr/bin/env python3
"""Generate the guided QC plans the Neon QC CET window walks (lead decision L17).

Usage:
  tools/qc-plan.py                 # regenerate every plan and the index
  tools/qc-plan.py watson-garrison # regenerate one plan (and the index)
  tools/qc-plan.py --check         # compare without writing (exit 1 on drift)

A plan is `{id, title, steps[]}`; a step is `{id, title, text, action?, node?}`
with an action of `{"kind": "teleport" | "system_call" | "probe" | "none", ...}`.
The window knows exactly these kinds; `probe` calls the probe mod's function
`fn` with no arguments. `system_call` may carry a `pos` and `settle`
seconds: press the button, the window teleports there, waits for streaming, then
calls the method. A `poll` names a no-argument status method the
window calls every second and shows until the verdict. `$node` in `args` resolves the step's `node` through the
system's `FindNodeByCode`.

Plans written here: `watson-garrison` (the enabled Watson nodes plus the C8 boss
seat test) and `access` (the old access tour, one step per stop).
"""
from __future__ import annotations

import argparse
import json
import math
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "tools" / "probes" / "qc" / "plans"
CLASSIFICATION = ROOT / "data" / "venues" / "classification.json"
ANCHORS = ROOT / "data" / "territory" / "node_anchors.json"
PILOT_NODES = ROOT / "data" / "garrison" / "pilot_nodes.json"
ROAD_STOPS = ROOT / "data" / "garrison" / "node_road_stops.json"
FACTIONS = ROOT / "data" / "factions.json"
ACCESS_STOPS = ROOT / "tools" / "probes" / "access_stops.json"

GARRISON_SYSTEM = "NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem"
TRANSIT_SYSTEM = "NeonAscendancy.World.NeonAscendancy_TransitSystem"
CONVOY_ORIGIN_NODE = "loc_sq011_totentanz"
CONVOY_TARGET_NODE = "loc_sts_wat_nid_03_abandoned_motel"
# Mid-route Martin St sidewalk just south of rn=9722 (-1580.59, 2243.71, 18.0),
# looking north toward the corner at rn=9718 where an off-screen patrol rounds onto Martin St.
AMBIENT_ROAD_POS = [-1585.0, 2242.9, 19.0]
AMBIENT_ROAD_FALLBACK = [-1580.6, 2243.7, 19.5]
AMBIENT_ROAD_YAW = 10.0
GENERATED_BY = "tools/qc-plan.py"
SIZE_LABEL = {"small": "small", "medium": "medium", "large": "large", "very_large": "very large"}
# The C8 workspot test streams this node and seats its lore boss (Susie Q).
BOSS_SEAT_NODE = "loc_q004_lizzys_nightclub"
BOSS_SEAT_SETTLE_S = 4.0
# S7 / L25.2: the death-persistence kill test streams this enabled Watson node.
KILL_TEST_NODE = "hustle_wat_lch_01"
KILL_TEST_SETTLE_S = 12.0
# S15 / L30.1: a small enabled Watson node; the live slice is started from a
# real sim battle launched there (R3 batch 2). S17 (owner): keep the basement
# server room as the first raid node. Its staging road is 44 m above the room,
# so this step is the one that proves the attackers path down (stairs or lift);
# the window below is sized for that walk, and the Assault.Wave/Assault.Battle
# floor, lift and min-dist lines say whether they made it.
RAID_NODE = "loc_sts_wat_lch_01_server_room"
# Owner (2026-11-30): spawner and combat tests run off-road in the Badlands, not
# on the North Oil Fields road (traffic). Vanilla standing spots at
# (1547.4, -1978.6, 73.6), 576 m from the nearest road node; V lands on one.
DESERT_TEST_POS = [1549.5, -1977.9, 74.9]
DESERT_TEST_FALLBACK = [1547.4, -1978.6, 75.6]
ARENA_SYSTEM = "NeonAscendancy.Garrison.NeonAscendancy_QcArenaSystem"
ARENA_VARIANTS = [
    ("scav_vs_tyger", "Scavengers vs Tyger Claws",
     "the raid's own pairing; the Scavengers carried a group name the game lacks"),
    ("mox_vs_scav", "Mox vs Scavengers",
     "the Mox use our own attitude group record; the game has none for them"),
]


def load(path: Path):
    return json.loads(path.read_text(encoding="utf-8"))


def factions() -> dict[str, str]:
    names = {f["code"]: f["display_name"] for f in load(FACTIONS)}
    # The classification's controller code for the Scavengers is "scavs".
    names.setdefault("scavs", "Scavengers")
    return names


def nodes() -> dict[str, dict]:
    return {x["id"]: x for x in load(CLASSIFICATION)["items"] if x.get("bucket") == "node"}


def anchors() -> dict[str, dict]:
    return {n["id"]: n for n in load(ANCHORS)["nodes"]}


def dist3(a, b) -> float:
    return math.dist(a[:3], b[:3])


def z_above(pos, lift: float = 1.5) -> list[float]:
    """Standing point above a ground-level anchor (the probe's usual +1.5 m)."""
    return [round(pos[0], 2), round(pos[1], 2), round(pos[2] + lift, 2)]


def entrance(anchor: dict) -> tuple[list[float], float]:
    """Where a node step lands, and the yaw that faces the venue.

    The landing must stand on ground. A point computed off the entrance fell
    through the world at Lizzie's (owner, 2026-11-28), and the staging road
    node reads as "some random street". So land on the vanilla guard post
    nearest the main entrance: a spot a vanilla NPC stands on, so it is on the
    navmesh, at the door. Without one, the area centre (the sweep's tour stop,
    whose arrivals the sweep checks), then the staging point.
    """
    cx, cy, cz = anchor["area"]["pos"]
    breaches = anchor.get("breach_points") or []
    door = breaches[0]["pos"] if breaches else anchor["area"]["pos"]
    all_posts = anchor.get("guard_posts") or []
    # Prefer Tier 1 (vanilla) then Tier 2 (derived) posts near the venue's floor
    # elevation so multi-level neighbors (e.g., No-Tell Motel 15 m above Kabuki
    # Container Yard) cannot hijack the landing spot.
    posts = [p for p in all_posts if p.get("confidence") == "vanilla" and abs(p["pos"][2] - cz) <= 4.0]
    if not posts:
        posts = [p for p in all_posts if p.get("confidence") == "derived" and abs(p["pos"][2] - cz) <= 4.0]
    if not posts:
        posts = [p for p in all_posts if p.get("confidence") == "vanilla"]
    if posts:
        pos = min(posts, key=lambda p: (dist3(p["pos"], door), p["pos"]))["pos"]
    else:
        pos = anchor["area"]["pos"]
    return z_above(pos, 1.0), facing(pos, (cx, cy))


def fallback(anchor: dict) -> list[float]:
    """Where the window puts V back if a landing drops through the floor."""
    return z_above(anchor["area"]["pos"], 2.0)


def facing(pos, target) -> float:
    """Game yaw (degrees) that looks from pos towards target: yaw 0 faces +Y."""
    return round(math.degrees(math.atan2(-(target[0] - pos[0]), target[1] - pos[1])), 1)


def enabled_nodes(nodes_by_id: dict[str, dict]) -> list[str]:
    switch = load(PILOT_NODES)
    if switch.get("mode") == "all":
        return sorted(nodes_by_id)
    return list(switch.get("enabled_nodes") or [])


def walking_order(ids: list[str], anchors_by_id: dict[str, dict]) -> list[str]:
    """Greedy nearest-neighbour through staging points, from the first id."""
    remaining = list(ids)
    if not remaining:
        return []
    order = [remaining.pop(0)]
    while remaining:
        cur = anchors_by_id[order[-1]]["area"]["pos"]
        nxt = min(remaining, key=lambda n: dist3(anchors_by_id[n]["area"]["pos"], cur))
        remaining.remove(nxt)
        order.append(nxt)
    return order


def node_text(cls: dict) -> list[str]:
    """Three short lines: how to arrive, what right looks like, the boss."""
    business = cls["node_type"] == "economy"
    lines = ["You land at the main entrance, facing in. Walk in."]
    if business:
        lines.append("Right: guards at posts or on routes, staff and a calm crowd, the boss seated, "
                     "nobody floating, fallen or stuck, nobody hostile to V unless provoked.")
    else:
        lines.append("Right: guards at posts or on routes, the boss seated, nobody floating, "
                     "fallen or stuck, nobody hostile to V unless provoked.")
    boss = cls.get("boss") or {}
    name = boss.get("name") or "the controller's lieutenant"
    if boss.get("kind") == "lore":
        lines.append(f"Boss: {name} (lore).")
    else:
        lines.append(f"Boss: {name}.")
    return lines


def watson_plan() -> dict:
    cls = nodes()
    anc = anchors()
    fac = factions()
    ids = enabled_nodes(cls)
    missing = [i for i in ids if i not in cls or i not in anc]
    if missing:
        print(f"  enabled nodes without classification or anchors: {', '.join(missing)}", file=sys.stderr)
    ids = [i for i in ids if i in cls and i in anc]

    steps = [{
        "id": "load-save",
        "title": "Load your Clean Slate save in Watson",
        "text": "Anywhere is fine, your apartment too. Each next step teleports you.\nPress the button once you are in game.",
        "action": {"kind": "none", "label": "I'm in game: go to step 2"},
    }]

    boss_cls = cls[BOSS_SEAT_NODE]
    boss_anc = anc[BOSS_SEAT_NODE]
    boss_name = (boss_cls.get("boss") or {}).get("name") or "the lore boss"
    steps.append({
        "id": "boss-seat-test",
        "title": "Boss seat test: Lizzie's Bar",
        "text": "This streams Lizzie's and asks the garrison to seat the boss with "
                "AIUseWorkspotCommand (C8).\n"
                f"You land at the entrance. Right: the status says seated: true; walk in and {boss_name} is sitting in her seat.\n"
                "If it says false, mark Problem: the L12 fact-gated spawn is the fallback.",
        "action": {
            "kind": "system_call",
            "system": GARRISON_SYSTEM,
            "method": "SeatBossAtWorkspot",
            "args": ["$node"],
            "label": "Stream Lizzie's and seat the boss",
            "pos": entrance(boss_anc)[0],
            "yaw": entrance(boss_anc)[1],
            "fallback": fallback(boss_anc),
            "settle": BOSS_SEAT_SETTLE_S,
        },
        "node": BOSS_SEAT_NODE,
        "radius": boss_anc["area"]["radius"],
        "center": [round(v, 2) for v in boss_anc["area"]["pos"]],
    })

    for nid in walking_order(ids, anc):
        c, a = cls[nid], anc[nid]
        size = SIZE_LABEL.get(c["size"], c["size"])
        controller = fac.get(c["initial_controller"], c["initial_controller"])
        steps.append({
            "id": nid,
            "title": f"{c['display_name']} ({size}, {controller})",
            "text": "\n".join(node_text(c)),
            "action": {"kind": "teleport", "pos": entrance(a)[0], "yaw": entrance(a)[1],
                       "fallback": fallback(a),
                       "label": f"Teleport to {c['display_name']}'s entrance"},
            "node": nid,
            "radius": a["area"]["radius"],
            "center": [round(v, 2) for v in a["area"]["pos"]],
        })

    # S6 / L24: prove the plugin spawner past PreventionSpawnSystem's 35-unit wall.
    # Spawns the same 96 neutral records through NcSpawnCharacter (the RED4ext
    # stub/population path), gives resolved units one move command, then despawns.
    steps.append({
        "id": "stub-stress",
        "title": "Our own spawner: 96 NPCs via the plugin (Badlands test ground)",
        "text": "Teleports to the off-road Badlands test ground and spawns 96 neutral Scavenger guards through the "
                "plugin's own RED4ext spawner (not the police/prevention spawner), in batches of 8, "
                "then gives each one a short move and removes them (~1 minute).\n"
                "Look behind V. Wait until the status says Done, then give your verdict.\n"
                "Right: 96 NPCs appear, some walk, no crash and no long freeze. Problem: crash, freeze or fewer appear.",
        "action": {
            "kind": "system_call",
            "system": GARRISON_SYSTEM,
            "method": "StartStubSpawnStressTest",
            "args": [],
            "poll": "GetStubStressStatus",
            "pos": DESERT_TEST_POS,
            "yaw": 180.0,
            "fallback": DESERT_TEST_FALLBACK,
            "settle": 8.0,
            "poll_timeout": 120.0,
            "label": "Teleport to the test ground & run 96-NPC plugin spawner test",
        },
    })

    # S14 / L30: attackers on the plugin spawner. Streams a node with its
    # garrison, runs a QC-only 32-attacker assault, then ends it (no capture).
    assault_anc = anc[KILL_TEST_NODE]
    steps.append({
        "id": "assault-spawn",
        "title": "Raid spawn: 32 attackers through the plugin spawner",
        "text": "Teleports to a Watson node, streams its garrison, then spawns 32 Maelstrom "
                "attackers through the plugin spawner at the node's staging point and lets them "
                "run for about 40 s before ending the test.\n"
                "Wait until the status says Done (about a minute), then give your verdict.\n"
                "Right: 32 attackers appear and move, no crash and no long freeze, the plugin "
                "count returns to 0 afterwards. Problem: crash, freeze or fewer attackers than "
                "the status reports.",
        "action": {
            "kind": "system_call",
            "system": GARRISON_SYSTEM,
            "method": "StartQcAssaultSpawnTest",
            "args": [KILL_TEST_NODE],
            "poll": "GetQcAssaultSpawnStatus",
            "pos": entrance(assault_anc)[0],
            "yaw": entrance(assault_anc)[1],
            "fallback": fallback(assault_anc),
            "settle": KILL_TEST_SETTLE_S,
            "poll_timeout": 180.0,
            "label": "Stream the node & run the 32-attacker raid spawn test",
        },
    })

    # S7 / L25.2: kill one live guard, force a restream, and prove the same
    # entity id stays dead. Uses an enabled Watson node near the pad above.
    kill_anc = anc[KILL_TEST_NODE]
    steps.append({
        "id": "kill-test",
        "title": "Kill test: a killed guard stays dead",
        "text": "Teleports to the node, waits for its garrison, kills one live guard, then forces a "
                "node restream (~30-40 s).\n"
                "Right: the status says Done with same_id_alive=false (the killed entity did not come "
                "back); the node's count was one lower before the restream. Problem: the status says "
                "same_id_alive=true or it never says Done.",
        "action": {
            "kind": "system_call",
            "system": GARRISON_SYSTEM,
            "method": "RunKillTest",
            "args": ["$node"],
            "poll": "GetKillTestStatus",
            "pos": entrance(kill_anc)[0],
            "yaw": entrance(kill_anc)[1],
            "fallback": fallback(kill_anc),
            "settle": KILL_TEST_SETTLE_S,
            "poll_timeout": 150.0,
            "label": "Kill a guard & force a restream",
        },
        "node": KILL_TEST_NODE,
        "radius": kill_anc["area"]["radius"],
        "center": [round(v, 2) for v in kill_anc["area"]["pos"]],
    })

    # S7 / L25.2: save/load orphan & duplicate check. `reload-test` is the
    # owner's; this manual step follows it (a system_call, not `none`, because
    # the primary button must call the status method).
    steps.append({
        "id": "reload-check",
        "title": "Save/load check: no orphans or duplicates",
        "text": "Save the game now, load that save, wait until you are back in game, then press the "
                "button.\n"
                "Right: the status says Done with pluginLive matching the streamed nodes' spawned "
                "counts and duplicates=0. Problem: leftover units, duplicates>0, or counts disagree.",
        "action": {
            "kind": "system_call",
            "system": GARRISON_SYSTEM,
            "method": "RunReloadCheck",
            "args": [],
            "poll": "GetReloadCheckStatus",
            "poll_timeout": 15.0,
            # Auto-Sweep stops here: only the owner can save and load.
            "owner": True,
            "label": "Check for orphans and duplicate slots",
        },
    })

    # S15 / L30.1: a live raid starts from a real sim battle. Launches (or
    # reuses) a small battle at the node, starts the live slice from it, and
    # reports the battle id, the attacker waves, both sides' downs and that the
    # live slice did not capture. Lead: it runs after the save/load check so its
    # battle (which stays active off screen; the sim has no abort that returns
    # the troops yet) is never written into the QC save.
    raid_anc = anc[RAID_NODE]
    steps.append({
        "id": "raid-from-battle",
        "title": "Live raid from a sim battle (small node)",
        "text": "Teleports to the basement server room, streams its garrison, launches a sim battle at it "
                "(16 attackers), then starts the live raid from that battle and runs it for up to 2 minutes "
                "(it ends early once both sides have a down).\n"
                "Wait until the status says Done, then give your verdict. Don't save after this step: its "
                "test battle must not reach your QC save.\n"
                "Right: the status shows the attackers got down to the guards (min_dist under 30, "
                "within30 above 0), both sides have at least one down (fought=both), and captured=false. "
                "Problem: min_dist stays large, one side never fought, captured=true, or a crash/freeze. "
                "Press Problem with a short note so it is in the QC log.",
        "action": {
            "kind": "system_call",
            "system": GARRISON_SYSTEM,
            "method": "StartQcRaidFromBattle",
            "args": [RAID_NODE],
            "poll": "GetQcRaidFromBattleStatus",
            "pos": entrance(raid_anc)[0],
            "yaw": entrance(raid_anc)[1],
            "fallback": fallback(raid_anc),
            "settle": KILL_TEST_SETTLE_S,
            "poll_timeout": 400.0,
            "label": "Stream the node & run a live raid from a sim battle",
        },
    })

    # S18: a controlled two-squad fight on the test ground, no lift, basement or
    # garrison: does the raid's hostility setup make these NPCs fight?
    for variant, label, why in ARENA_VARIANTS:
        steps.append({
            "id": f"arena-{variant.replace('_', '-')}",
            "title": f"Combat arena: {label}",
            "text": f"Teleports to the Badlands test ground and spawns two squads of 4 ({label}, {why}) "
                    "15 m apart, with the raid's hostility setup and no orders, then watches for 60 s.\n"
                    "Wait until the status says Done. Watch whether BOTH squads shoot.\n"
                    "Right: fought=both (both squads in combat, someone went down). Problem: one squad never fights back "
                    "(press Problem and say which).",
            "action": {
                "kind": "system_call",
                "system": ARENA_SYSTEM,
                "method": "StartQcCombatArena",
                "args": [variant],
                "poll": "GetQcCombatArenaStatus",
                "pos": DESERT_TEST_POS,
                "yaw": 0.0,
                "fallback": DESERT_TEST_FALLBACK,
                "settle": 6.0,
                "poll_timeout": 120.0,
                "label": f"Teleport & run the {label} arena",
            },
        })

    steps.append({
        "id": "done",
        "title": "Done: tell the lead 'QC done'.",
        "text": "If you saw problems, name the steps; every verdict and note is in qc.log.\n"
                "Back still works, and switching plans keeps each plan's own progress.",
        "action": {"kind": "none", "label": "Done"},
    })
    return {"id": "watson-garrison", "title": "Watson garrison", "steps": steps}


def short_name(name: str) -> str:
    return name.split(" — ")[0][:48]


def access_plan() -> dict:
    stops = load(ACCESS_STOPS)["stops"]
    steps = []
    for stop in stops:
        checks = stop.get("checklist") or []
        lines = ["Press the button to stand at the stop, then check each item."]
        for c in checks[:8]:
            lines.append("• " + c["label"])
        if len(checks) > 8:
            lines.append(f"• …and {len(checks) - 8} more checks (see access_stops.json).")
        if checks:
            lines.append("Mark Problem with a one-line note if one fails.")
        steps.append({
            "id": stop["code"],
            "title": f"{stop['name']} — {len(checks)} check{'s' if len(checks) != 1 else ''}",
            "text": "\n".join(lines),
            "action": {"kind": "teleport", "pos": z_above(stop["pos"]),
                       "label": f"Teleport to {short_name(stop['name'])}"},
        })
    return {"id": "access", "title": "Access checks", "steps": steps}


def convoy_e2e_plan() -> dict:
    stops = load(ROAD_STOPS)["stops"]
    orig_stop = stops[CONVOY_ORIGIN_NODE]
    orig_walk = orig_stop["dismount_walk_pos"]
    orig_road = orig_stop["road_pos"]
    orig_yaw = facing(orig_walk, orig_road)

    steps = [
        {
            "id": "load-save",
            "title": "Load your Clean Slate save in Watson",
            "text": "Anywhere is fine. Step 2 teleports V to the Totentanz curb and runs the full Maelstrom 2-car raid convoy end-to-end test.\n"
                    "Press the button once you are in game.",
            "action": {"kind": "none", "label": "I'm in game: go to step 2"},
        },
        {
            "id": "maelstrom-convoy-raid",
            "title": "Maelstrom 2-car Raid Convoy E2E (Totentanz -> Abandoned Motel)",
            "text": "Assigns V to Maelstrom, teleports V to the Totentanz sidewalk, and spawns a 2-car Maelstrom raid squad (7 NPCs + V) out of sight 95-165 m upstream.\n"
                    "1. Wait at the curb as both cars roll up in single file (neither should pop into view or drive inside Totentanz).\n"
                    "2. Walk to Car 0's FRONT PASSENGER door and press [F] to ride shotgun (driver and rear doors stay locked).\n"
                    "3. Ride along Martin St to the Abandoned Motel (if you bail out early, the convoy keeps driving). Cars park curbside, dismount in staggered fireteams, and hand off live to the raid without respawning.\n"
                    "Right: offscreen=true spawn, smooth curb stop, passenger-only entry, clean ride & dismount, all 7 Maelstrom raiders fight the Scavenger motel garrison alongside V. Problem: visible pop-in, hijacking driver, car entering node, stuck dismount, or raiders despawning on handoff.",
            "action": {
                "kind": "system_call",
                "system": TRANSIT_SYSTEM,
                "method": "StartQcMaelstromConvoyRaid",
                "args": [],
                "poll": "GetQcConvoyStatus",
                "pos": z_above(orig_walk, 1.0),
                "yaw": orig_yaw,
                "fallback": z_above(orig_road, 1.5),
                "settle": 4.0,
                "poll_timeout": 360.0,
                "owner": True,
                "label": "Teleport to Totentanz & summon Maelstrom raid convoy",
            },
            "node": CONVOY_ORIGIN_NODE,
        },
        {
            "id": "ambient-road-encounter",
            "title": "Ambient Road-Graph Encounter (out-of-sight stream-in)",
            "text": "Teleports V to the Martin St sidewalk looking north toward the corner, and dispatches an off-screen Abstract Tyger Claws patrol along Totentanz -> Abandoned Motel.\n"
                    "Stand still and watch the street ahead.\n"
                    "Right: the patrol materializes invisibly around the Northside corner (zero pop-in), rounds onto Martin St, and drives smoothly past V toward the Abandoned Motel until status says Done. Problem: car pops in on screen, stalls, or never arrives.",
            "action": {
                "kind": "system_call",
                "system": TRANSIT_SYSTEM,
                "method": "StartQcAmbientRoadEncounter",
                "args": [],
                "poll": "GetQcAmbientStatus",
                "pos": AMBIENT_ROAD_POS,
                "yaw": AMBIENT_ROAD_YAW,
                "fallback": AMBIENT_ROAD_FALLBACK,
                "settle": 4.0,
                "poll_timeout": 120.0,
                "label": "Teleport to Martin St & dispatch off-screen patrol",
            },
        },
        {
            "id": "done",
            "title": "Done: convoy E2E checks complete",
            "text": "Every verdict and note is in qc.log. Remember not to overwrite your clean QC save after the Maelstrom faction assignment test.",
            "action": {"kind": "none", "label": "Done"},
        },
    ]
    return {"id": "convoy-e2e", "title": "Convoy & road spawning E2E", "steps": steps}


BUILDERS = {
    "watson-garrison": watson_plan,
    "convoy-e2e": convoy_e2e_plan,
    "access": access_plan,
}
ORDER = ["watson-garrison", "convoy-e2e", "access"]


def serialized(plan: dict) -> str:
    return json.dumps(plan, indent=1, ensure_ascii=False) + "\n"


def index_plan(plans: list[dict]) -> dict:
    return {"generated_by": GENERATED_BY,
            "plans": [{"id": p["id"], "title": p["title"], "steps": len(p["steps"])} for p in plans]}


def display(path: Path) -> str:
    try:
        return str(path.relative_to(ROOT))
    except ValueError:
        return str(path)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("plans", nargs="*", choices=ORDER, metavar="plan",
                    help=f"plan(s) to write; default all ({', '.join(ORDER)})")
    ap.add_argument("--check", action="store_true", help="regenerate in memory and compare (exit 1 on drift)")
    ap.add_argument("--out-dir", type=Path, default=OUT)
    args = ap.parse_args()

    names = args.plans or ORDER
    built = {}
    for name in names:
        built[name] = BUILDERS[name]()
    # The index always describes every plan shipped in the folder.
    all_plans = [BUILDERS[n]() for n in ORDER] if names != ORDER else [built[n] for n in ORDER]

    outputs: dict[Path, str] = {}
    for name in names:
        outputs[args.out_dir / f"{name}.json"] = serialized(built[name])
    outputs[args.out_dir / "index.json"] = serialized(index_plan(all_plans))

    drift = []
    for path, text in outputs.items():
        if args.check:
            current = path.read_text(encoding="utf-8") if path.exists() else None
            if current != text:
                drift.append(path)
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8")
            print(f"wrote {display(path)}")

    if args.check:
        for path in drift:
            print(f"drift: {display(path)}", file=sys.stderr)
        if drift:
            print(f"{len(drift)} generated QC plan file(s) out of date; run tools/qc-plan.py", file=sys.stderr)
            return 1
        print("QC plans are up to date")
    else:
        for name in names:
            print(f"  {name}: {len(built[name]['steps'])} steps")
    return 0


if __name__ == "__main__":
    sys.exit(main())
