#!/usr/bin/env python3
"""Deterministic adjacency graph builder for the 123 Neon Ascendancy territory nodes.

Builds a planar-style Gabriel graph (edge (A,B) iff no third node C sits strictly
inside the XY diameter circle of AB), capped by city vs. Badlands max distances,
followed by a Minimum Spanning Tree (MST) bridge pass so all 123 nodes form one
guaranteed-connected graph.

Reads:
  - data/territory/node_anchors.json
  - data/venues/classification.json
  - data/sub_territories.json
  - data/territory/tunables.json

Writes:
  - data/territory/node_links.json

Use --check to verify the checked-in JSON matches the deterministic output.
"""

from __future__ import annotations

import argparse
import json
import math
import sys
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ANCHORS_PATH = ROOT / "data" / "territory" / "node_anchors.json"
CLASSIFICATION_PATH = ROOT / "data" / "venues" / "classification.json"
SUB_TERRITORIES_PATH = ROOT / "data" / "sub_territories.json"
TUNABLES_PATH = ROOT / "data" / "territory" / "tunables.json"
OUT_PATH = ROOT / "data" / "territory" / "node_links.json"


def _dist2_xy(a: tuple[float, float], b: tuple[float, float]) -> float:
    dx = a[0] - b[0]
    dy = a[1] - b[1]
    return dx * dx + dy * dy


def _load_nodes() -> tuple[list[dict], dict[str, float]]:
    anchors = json.loads(ANCHORS_PATH.read_text(encoding="utf-8"))
    cls_doc = json.loads(CLASSIFICATION_PATH.read_text(encoding="utf-8"))
    sub_terrs = json.loads(SUB_TERRITORIES_PATH.read_text(encoding="utf-8"))
    tunables = json.loads(TUNABLES_PATH.read_text(encoding="utf-8"))

    cls_by_id = {
        item["id"]: item
        for item in cls_doc["items"]
        if item.get("bucket") == "node"
    }

    st_pts = [
        (
            float(st["centroid_x"]),
            float(st["centroid_y"]),
            st.get("gamedata_subdistrict") or st["code"],
            int(st["district_id"]),
        )
        for st in sub_terrs
    ]

    nodes = []
    for raw in anchors["nodes"]:
        nid = raw["id"]
        if nid not in cls_by_id:
            continue
        pos = raw["area"]["pos"]
        x, y, z = float(pos[0]), float(pos[1]), float(pos[2])
        # Attribute nearest sub-district centroid (matches world.db spatial mapping).
        best_st = min(st_pts, key=lambda s: _dist2_xy((x, y), (s[0], s[1])))
        nodes.append(
            {
                "id": nid,
                "x": x,
                "y": y,
                "z": z,
                "sub_district": best_st[2],
                "district_id": best_st[3],
                "size": cls_by_id[nid]["size"],
                "is_hq": bool(cls_by_id[nid].get("is_hq", False)),
            }
        )

    nodes.sort(key=lambda n: n["id"])
    return nodes, tunables["adjacency_graph"]


def build_graph() -> dict:
    nodes, cfg = _load_nodes()
    city_max_m = float(cfg.get("gabriel_city_max_m", 650.0))
    badlands_max_m = float(cfg.get("gabriel_badlands_max_m", 2200.0))

    n = len(nodes)
    coords = [(nd["x"], nd["y"]) for nd in nodes]

    # 1. Gabriel graph with distance caps.
    edges: dict[tuple[int, int], tuple[float, str]] = {}
    for i in range(n):
        for j in range(i + 1, n):
            d2 = _dist2_xy(coords[i], coords[j])
            dist = math.sqrt(d2)
            is_badlands = (
                nodes[i]["sub_district"] == "Badlands"
                or nodes[j]["sub_district"] == "Badlands"
            )
            limit = badlands_max_m if is_badlands else city_max_m
            if dist > limit:
                continue

            # Gabriel test: midpoint M, radius^2 = d2 / 4.
            mx = 0.5 * (coords[i][0] + coords[j][0])
            my = 0.5 * (coords[i][1] + coords[j][1])
            r2 = 0.25 * d2 - 1e-6
            blocked = False
            for k in range(n):
                if k == i or k == j:
                    continue
                if _dist2_xy((mx, my), coords[k]) < r2:
                    blocked = True
                    break
            if not blocked:
                edges[(i, j)] = (dist, "gabriel")

    # 2. Union-Find + Kruskal MST bridge so the entire 123-node map is 1 component.
    parent = list(range(n))

    def find(u: int) -> int:
        while parent[u] != u:
            parent[u] = parent[parent[u]]
            u = parent[u]
        return u

    def union(u: int, v: int) -> bool:
        ru, rv = find(u), find(v)
        if ru == rv:
            return False
        if ru < rv:
            parent[rv] = ru
        else:
            parent[ru] = rv
        return True

    for i, j in sorted(edges):
        union(i, j)

    # Candidate pairs sorted deterministically by (distance, node_a_id, node_b_id).
    all_pairs = []
    for i in range(n):
        for j in range(i + 1, n):
            if find(i) != find(j):
                dist = math.sqrt(_dist2_xy(coords[i], coords[j]))
                all_pairs.append((dist, i, j))
    all_pairs.sort(key=lambda t: (round(t[0], 4), nodes[t[1]]["id"], nodes[t[2]]["id"]))

    bridges_added = 0
    for dist, i, j in all_pairs:
        if union(i, j):
            edges[(i, j)] = (dist, "mst_bridge")
            bridges_added += 1

    # Sanity check: 1 connected component.
    roots = {find(i) for i in range(n)}
    assert len(roots) == 1, f"Graph is not connected: {len(roots)} components"

    links_out = []
    degrees: Counter[str] = Counter()
    for (i, j), (dist, kind) in sorted(
        edges.items(), key=lambda kv: (nodes[kv[0][0]]["id"], nodes[kv[0][1]]["id"])
    ):
        a = nodes[i]
        b = nodes[j]
        degrees[a["id"]] += 1
        degrees[b["id"]] += 1
        links_out.append(
            {
                "node_a": a["id"],
                "node_b": b["id"],
                "distance_m": round(dist, 1),
                "crosses_sub_district": a["sub_district"] != b["sub_district"],
                "kind": kind,
            }
        )

    sub_districts_out = {
        nd["id"]: {
            "sub_district": nd["sub_district"],
            "district_id": nd["district_id"],
        }
        for nd in nodes
    }

    deg_values = sorted(degrees.values())
    return {
        "generated_by": "tools/build-territory-links.py",
        "algorithm": {
            "base": "gabriel_xy",
            "gabriel_city_max_m": city_max_m,
            "gabriel_badlands_max_m": badlands_max_m,
            "connectivity": "mst_bridge",
        },
        "summary": {
            "node_count": n,
            "link_count": len(links_out),
            "gabriel_links": len(links_out) - bridges_added,
            "mst_bridge_links": bridges_added,
            "connected_components": len(roots),
            "min_degree": deg_values[0] if deg_values else 0,
            "median_degree": deg_values[len(deg_values) // 2] if deg_values else 0,
            "max_degree": deg_values[-1] if deg_values else 0,
        },
        "node_sub_districts": sub_districts_out,
        "links": links_out,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check",
        action="store_true",
        help="Fail if data/territory/node_links.json differs from generated output.",
    )
    args = parser.parse_args()

    payload = build_graph()
    rendered = json.dumps(payload, indent=2, sort_keys=False) + "\n"

    if args.check:
        if not OUT_PATH.exists():
            print(f"Missing {OUT_PATH}", file=sys.stderr)
            return 1
        current = OUT_PATH.read_text(encoding="utf-8")
        if current != rendered:
            print(f"Drift detected in {OUT_PATH}; re-run tools/build-territory-links.py", file=sys.stderr)
            return 1
        print(
            f"node_links.json OK: {payload['summary']['node_count']} nodes, "
            f"{payload['summary']['link_count']} links, 1 component"
        )
        return 0

    OUT_PATH.write_text(rendered, encoding="utf-8")
    print(json.dumps(payload["summary"], indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
