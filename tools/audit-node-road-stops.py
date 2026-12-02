#!/usr/bin/env python3
"""Audit and score candidate curbside road stops for garrison nodes in dist/world.db.

Subagents use this tool per district or node batch to inspect candidate road_nodes
next to each garrison node and author curated entries into
data/garrison/node_road_stops.json.

Examples:
  python3 tools/audit-node-road-stops.py --nodes loc_sq011_totentanz loc_sts_wat_nid_03_abandoned_motel
  python3 tools/audit-node-road-stops.py --pilot-only --top 3
  python3 tools/audit-node-road-stops.py --unassigned --pilot-only --json
"""

from __future__ import annotations

import argparse
import json
import math
import sqlite3
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_DB = ROOT / "dist" / "world.db"
ROAD_STOPS_PATH = ROOT / "data" / "garrison" / "node_road_stops.json"


def walk_upstream(
    start_rn: int,
    rnodes: dict[int, tuple[int, int, float, float, float, int]],
    rev: dict[int, list[tuple[int, float, float, int]]],
    target_m: float = 65.0,
) -> tuple[float, int, list[int]]:
    cur = start_rn
    total = 0.0
    turns = 0
    prev_dir: tuple[float, float] | None = None
    chain = [start_rn]
    seen = {start_rn}
    while total < target_m:
        inc = [e for e in rev.get(cur, []) if e[3] == 0 and e[0] not in seen]
        if not inc:
            break
        cx, cy = rnodes[cur][2], rnodes[cur][3]
        best: tuple[float, int, float, tuple[float, float]] | None = None
        for fn, lm, _sk, _tun in inc:
            fx, fy = rnodes[fn][2], rnodes[fn][3]
            dx, dy = cx - fx, cy - fy
            length = math.hypot(dx, dy)
            if length < 1e-4:
                continue
            dvec = (dx / length, dy / length)
            dot = 1.0 if prev_dir is None else (dvec[0] * prev_dir[0] + dvec[1] * prev_dir[1])
            if best is None or dot > best[0]:
                best = (dot, fn, lm, dvec)
        if best is None:
            break
        dot, fn, lm, dvec = best
        if prev_dir is not None and dot < 0.85:
            turns += 1
        prev_dir = dvec
        total += lm
        cur = fn
        seen.add(fn)
        chain.append(fn)
    return total, turns, chain


def audit_node(
    con: sqlite3.Connection,
    row: tuple[Any, ...],
    rnodes: dict[int, tuple[int, int, float, float, float, int]],
    adj: dict[int, list[tuple[int, float, float, int]]],
    rev: dict[int, list[tuple[int, float, float, int]]],
    top_k: int,
    max_radius_m: float,
) -> dict[str, Any]:
    nid, code, name, size, fac, sx, sy, sz, ax, ay, az, pilot = row
    breaches = con.execute(
        "SELECT seq, x, y, z FROM garrison_node_breaches WHERE node_id=? ORDER BY seq",
        (nid,),
    ).fetchall()
    # Prefer street-grade ground entrances (|b.z - sz| <= 2.5 m) over elevated
    # balconies/upper-floor breaches that sit behind perimeter walls.
    ground_breaches = [b for b in breaches if abs(b[3] - sz) <= 2.5]
    active_breaches = ground_breaches if ground_breaches else breaches
    if not active_breaches:
        active_breaches = [(0, ax, ay, az)]

    candidates: list[tuple[float, dict[str, Any]]] = []
    for rn, (_id, _cid, rx, ry, rz, lane) in rnodes.items():
        if abs(rz - sz) > 3.5:
            continue
        d_stg = math.hypot(rx - sx, ry - sy)
        best_br = min(active_breaches, key=lambda b: math.hypot(rx - b[1], ry - b[2]))
        bseq, bx, by, bz = best_br
        d_br = math.hypot(rx - bx, ry - by)
        if min(d_stg, d_br) > max_radius_m:
            continue
        inc = rev.get(rn, [])
        out = adj.get(rn, [])
        if not inc or not out:
            continue
        if any(e[3] for e in inc) or any(e[3] for e in out):
            continue

        up_m, turns, _chain = walk_upstream(rn, rnodes, rev, 65.0)
        is_junction = len(inc) > 1 or len(out) > 1

        in_n = rnodes[inc[0][0]]
        out_n = rnodes[out[0][0]]
        in_dx, in_dy = rx - in_n[2], ry - in_n[3]
        in_len = math.hypot(in_dx, in_dy)
        if in_len < 1e-4:
            continue
        in_ux, in_uy = in_dx / in_len, in_dy / in_len

        # Detect dead-end alleys / cul-de-sacs whose immediate outgoing chain makes a
        # ~180 deg U-turn back along the incoming street (e.g. Totentanz alley rn=7712).
        cul_de_sac = False
        if len(out) == 1:
            nxt_id = out[0][0]
            nxt_n = rnodes[nxt_id]
            o1_dx, o1_dy = nxt_n[2] - rx, nxt_n[3] - ry
            o1_l = math.hypot(o1_dx, o1_dy)
            if o1_l > 1e-4 and (in_ux * o1_dx + in_uy * o1_dy) / o1_l < -0.5:
                cul_de_sac = True
            else:
                out2 = adj.get(nxt_id, [])
                if len(out2) == 1:
                    n2 = rnodes[out2[0][0]]
                    o2_dx, o2_dy = n2[2] - nxt_n[2], n2[3] - nxt_n[3]
                    o2_l = math.hypot(o2_dx, o2_dy)
                    if o2_l > 1e-4 and (in_ux * o2_dx + in_uy * o2_dy) / o2_l < -0.5:
                        cul_de_sac = True

        fx, fy = in_ux, in_uy
        yaw = round(math.degrees(math.atan2(-fx, fy)), 1)

        right_x, right_y = fy, -fx
        to_b_x, to_b_y = bx - rx, by - ry
        to_b_l = max(math.hypot(to_b_x, to_b_y), 1e-4)
        curb_dot = (right_x * to_b_x + right_y * to_b_y) / to_b_l

        # Prefer open through-street curbside lanes whose front-right door faces the node.
        score = (
            d_br
            + (120.0 if cul_de_sac else 0.0)
            + (18.0 if is_junction else 0.0)
            + turns * 14.0
            + max(0.0, 50.0 - up_m) * 1.8
            + (18.0 if curb_dot < 0.0 else 0.0)
            + abs(rz - sz) * 4.0
        )
        # Estimate sidewalk point 4 m toward the node curb (right side if facing node, else toward breach).
        if curb_dot >= 0.0:
            sw_x, sw_y = rx + right_x * 4.0, ry + right_y * 4.0
        else:
            sw_x, sw_y = rx + (to_b_x / to_b_l) * 4.0, ry + (to_b_y / to_b_l) * 4.0

        candidates.append(
            (
                score,
                {
                    "road_node_id": rn,
                    "road_pos": [round(rx, 2), round(ry, 2), round(rz, 2)],
                    "approach_yaw_deg": yaw,
                    "dismount_walk_pos": [round(sw_x, 1), round(sw_y, 1), round(rz, 1)],
                    "convoy_capacity": 4 if up_m >= 48.0 else max(1, int(up_m // 12.0)),
                    "upstream_straight_m": round(up_m, 1),
                    "curb_side_dot": round(curb_dot, 2),
                    "cul_de_sac": cul_de_sac,
                    "deg_in": len(inc),
                    "deg_out": len(out),
                    "turns": turns,
                    "dist_to_staging_m": round(d_stg, 1),
                    "dist_to_breach_m": round(d_br, 1),
                    "nearest_breach_seq": bseq,
                    "lane": lane,
                    "score": round(score, 1),
                },
            )
        )

    candidates.sort(key=lambda item: (item[0], item[1]["road_node_id"]))
    return {
        "node_id": nid,
        "code": code,
        "display_name": name,
        "size": size,
        "initial_faction_id": fac,
        "is_pilot_enabled": bool(pilot),
        "staging_pos": [round(sx, 2), round(sy, 2), round(sz, 2)],
        "breaches": [
            {
                "seq": seq,
                "pos": [round(x, 2), round(y, 2), round(z, 2)],
                "ground_grade": abs(z - sz) <= 2.5,
            }
            for seq, x, y, z in breaches
        ],
        "candidates": [c for _s, c in candidates[:top_k]],
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Score candidate road stops per garrison node.")
    ap.add_argument("--db", type=Path, default=DEFAULT_DB)
    ap.add_argument("--nodes", nargs="*", default=[], help="Specific garrison node codes to audit.")
    ap.add_argument("--pilot-only", action="store_true")
    ap.add_argument("--unassigned", action="store_true", help="Skip nodes already curated in node_road_stops.json.")
    ap.add_argument("--top", type=int, default=5)
    ap.add_argument("--max-radius", type=float, default=90.0)
    ap.add_argument("--json", action="store_true", dest="as_json")
    args = ap.parse_args()

    curated: set[str] = set()
    if ROAD_STOPS_PATH.is_file():
        doc = json.loads(ROAD_STOPS_PATH.read_text(encoding="utf-8"))
        curated = set(doc.get("stops", {}).keys())

    con = sqlite3.connect(str(args.db))
    rnodes = {
        r[0]: r
        for r in con.execute("SELECT node_id, chunk_id, x, y, z, lane FROM road_nodes")
    }
    adj: dict[int, list[tuple[int, float, float, int]]] = {}
    rev: dict[int, list[tuple[int, float, float, int]]] = {}
    for fn, tn, lm, sk, tun in con.execute(
        "SELECT from_node_id, to_node_id, length_m, speed_kph, is_tunnel FROM road_edges"
    ):
        adj.setdefault(fn, []).append((tn, lm, sk, tun))
        rev.setdefault(tn, []).append((fn, lm, sk, tun))

    sql = """
      SELECT node_id, code, display_name, size, initial_faction_id,
             staging_x, staging_y, staging_z, area_x, area_y, area_z, is_pilot_enabled
      FROM garrison_nodes
      ORDER BY code
    """
    rows = con.execute(sql).fetchall()
    selected = []
    wanted = set(args.nodes)
    for r in rows:
        code = r[1]
        if wanted and code not in wanted:
            continue
        if args.pilot_only and not r[11]:
            continue
        if args.unassigned and code in curated:
            continue
        selected.append(audit_node(con, r, rnodes, adj, rev, args.top, args.max_radius))

    if args.as_json:
        print(json.dumps(selected, indent=2))
        return 0

    for item in selected:
        tag = " [CURATED]" if item["code"] in curated else ""
        print(
            f"\n=== {item['code']} (id={item['node_id']}, {item['display_name']}, fac={item['initial_faction_id']}){tag} ==="
        )
        br_str = ", ".join(
            f"b{b['seq']}={b['pos']}{'' if b['ground_grade'] else ' [ELEVATED]'}"
            for b in item["breaches"]
        )
        print(f"  staging={item['staging_pos']} breaches=[{br_str}]")
        if not item["candidates"]:
            print("  (no surface candidates within radius — increase --max-radius or inspect manually)")
            continue
        for c in item["candidates"]:
            print(
                f"  rn={c['road_node_id']} pos={c['road_pos']} yaw={c['approach_yaw_deg']} "
                f"curb_dot={c['curb_side_dot']:+.2f} deg=({c['deg_in']},{c['deg_out']}) "
                f"up={c['upstream_straight_m']}m turns={c['turns']} "
                f"d_stg={c['dist_to_staging_m']}m d_b{c['nearest_breach_seq']}={c['dist_to_breach_m']}m "
                f"walk={c['dismount_walk_pos']} score={c['score']}"
            )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
