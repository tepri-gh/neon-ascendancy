#!/usr/bin/env python3
"""Prepare, check and list venue research proposals.

Venue research agents (docs/venue-playbook.md section 6) each write a
proposal.json for one catalogue venue. This tool keeps that loop honest:

  prepare VENUE...   write research/<venue>/input.json (the venue's catalogue
                     record, its vanilla phase JSONs and wiki pages)
  check [VENUE...]   validate proposals against the catalogue and the mod's
                     own layers; exit 1 on any error. With no venues, checks
                     every proposal under research/.
  wave N             print the next N untried individual-tier venues, skipping
                     ones with a research folder or a hand-built venue entry
  approve VENUE...   turn checked proposals into venue entries under
                     data/venues/approved/ (the builder loads them)
  tour-stops         regenerate tools/probes/tour_stops.json, the dev tour's
                     stops (every hand-built and approved venue; toured ones
                     from data/venues/tour_done.json are marked done)
  door-scope         regenerate src/.../World/DoorScope.reds, the quest-driven
                     doors the runtime door policy may act on

Everything a proposal names must exist in vanilla data for that venue. The
checker also rejects choices that break the playbook's rules: alert, dead or
scene phases, untagged '#' refs, prefabs that are not quest prefabs of the
venue, prefabs and people another layer already owns, and workspot anchors.

Research data lives outside the repo (default
~/.cache/neon-ascendancy/extracts/venues); AGENTS-LOCAL.md records where.
"""

from __future__ import annotations

import argparse
import json
import math
import re
import sys
from collections import Counter
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
HOME = Path.home()
DEFAULT_VENUES = HOME / ".cache" / "neon-ascendancy" / "extracts" / "venues"
DEFAULT_PHASES = HOME / ".cache" / "neon-ascendancy" / "extracts" / "questphases" / "raw"
DEFAULT_WIKI = HOME / "Work" / "Cyberpunk" / "Walkthroughs" / "cyberpunk-fandom"
CLEAN = ROOT / "data" / "clean-slate"

UNTAGGED_SHORT = re.compile(r"^#.*_prefab[A-Z0-9]{7}$")
REF = re.compile(r"(?:#|\$/)[A-Za-z0-9_{}#/$.-]+")
BAD_POSTURES = {"alert", "dead", "scene"}
BAD_PHASE_WORDS = re.compile(r"(hostile|combat|^scene|_scene|cin_|interrogat|after_|ambush|chase|dead|death|wounded|_cover|cover_)", re.I)


TRIAGE = ROOT / "data" / "venues" / "triage_overrides.json"


def load_catalog(venues_dir: Path) -> dict[str, dict]:
    """The mined venue catalogue, with the owner's triage decisions applied:
    the miner bakes them into each venue's tier only when it runs, so a
    venue excluded or deferred since then would still read as live."""
    cat = {v["venue"]: v for v in json.loads((venues_dir / "catalog.json").read_text(encoding="utf-8"))}
    for t in json.loads(TRIAGE.read_text(encoding="utf-8"))["venues"]:
        if t["venue"] in cat:
            cat[t["venue"]]["tier"] = t["decision"]
    return cat


def hand_built_venues(catalog: dict[str, dict]) -> set[str]:
    """Catalogue venues that share a prefab, device or community ref with a
    hand-built venue_phases.json entry."""
    refs = set(REF.findall((CLEAN / "venue_phases.json").read_text(encoding="utf-8")))
    out = set()
    for vn, v in catalog.items():
        items = v["prefabs"] + v["communities"]  # shared devices alone (e.g. a dataterm) do not make a venue hand-built
        if any(it.get("ref") in refs or it.get("path") in refs for it in items):
            out.add(vn)
    return out


def layer_refs() -> dict[str, str]:
    """Every ref another mod layer already uses -> the file that uses it."""
    out: dict[str, str] = {}
    files = [CLEAN / "cast_and_hubs.json", CLEAN / "venue_phases.json"]
    cast = json.loads((CLEAN / "cast_and_hubs.json").read_text(encoding="utf-8"))
    for key in ("tower_population_spec", "dogtown_vendors_spec"):
        p = cast.get(key)
        if isinstance(p, str):
            files.append(ROOT / p)
    for f in files:
        data = _without_prose(json.loads(f.read_text(encoding="utf-8")))
        for r in REF.findall(json.dumps(data)):
            out.setdefault(r, f.name)
    return out


# Free-text fields mention refs without using them (a note naming #farida
# used to reserve her for a layer that never places her).
PROSE_KEYS = {"why", "summary", "description", "notes", "note", "open_questions", "owner_decisions", "source"}


def _without_prose(o: Any) -> Any:
    if isinstance(o, dict):
        return {k: _without_prose(v) for k, v in o.items() if k not in PROSE_KEYS}
    if isinstance(o, list):
        return [_without_prose(v) for v in o]
    return o


def layer_activations() -> dict[tuple[str, str, str], str]:
    """(spawner, entry, phase) activations other mod layers already make."""
    out: dict[tuple[str, str, str], str] = {}
    cast = json.loads((CLEAN / "cast_and_hubs.json").read_text(encoding="utf-8"))
    for h in cast.get("world_hubs") or []:
        out[(h["spawner_reference"], h["community_entry_name"], h["community_entry_phase_name"])] = "cast_and_hubs.json"
    spec = json.loads((CLEAN / "venue_phases.json").read_text(encoding="utf-8"))
    for v in spec["venues"]:
        for c in v.get("communities") or []:
            out[(c["spawner"], c["entry_name"], c["phase_name"])] = "venue_phases.json:" + v["code"]
    return out


def kept_phase_set(venues_dir: Path) -> set[str]:
    """Kept vanilla phases plus every child phase they run (phase nodes'
    phaseResource), transitively."""
    spec = json.loads((CLEAN / "clean_slate_spec.json").read_text(encoding="utf-8"))
    children: dict[str, list[str]] = {}
    for line in (venues_dir / "phases.jsonl").read_text(encoding="utf-8").splitlines():
        r = json.loads(line)
        children[r["phase"]] = r.get("open_child_phases") or []
    todo = [d["depot_path"].replace("\\", "/") for d in spec["questphase"]["kept_depot_phases"]]
    todo += [p.replace("\\", "/") for p in spec["questphase"].get("inline_phase_depot_refs") or []]
    todo += ["ep1/quest/ep1.questphase"]  # auto-merged by the engine (ep1.gamedef)
    kept: set[str] = set()
    while todo:
        ph = todo.pop()
        if ph in kept:
            continue
        kept.add(ph)
        # The PL campaign stays dormant (q005_done / ep1_active never set).
        todo += [c for c in children.get(ph, []) if not c.startswith("ep1/quest/main_quests/")]
    return kept


def kept_vanilla_activations(venues_dir: Path) -> dict[tuple[str, str, str], str]:
    """(ref, entry, phase) spawn-set and community activations kept vanilla phases make."""
    kept = kept_phase_set(venues_dir)
    out: dict[tuple[str, str, str], str] = {}
    for line in (venues_dir / "phases.jsonl").read_text(encoding="utf-8").splitlines():
        r = json.loads(line)
        if r["phase"] in kept:
            for it in (r.get("spawn_sets") or []) + (r.get("communities") or []):
                if it.get("action") == "Activate" and not it.get("gated"):
                    out[(it.get("ref"), it.get("entry"), it.get("phase"))] = r["phase"]
    return out


def kept_vanilla_prefabs(venues_dir: Path) -> dict[str, str]:
    kept = kept_phase_set(venues_dir)
    out: dict[str, str] = {}
    for line in (venues_dir / "phases.jsonl").read_text(encoding="utf-8").splitlines():
        r = json.loads(line)
        if r["phase"] in kept:
            for p in r.get("prefabs") or []:
                out[p] = r["phase"]
            for p in r.get("instance_prefabs") or []:
                out.setdefault(p, "instance:" + r["phase"])
    return out


def ref_matches(ref: str, item: dict) -> bool:
    if not ref:
        return False
    full = item.get("path") or ""
    short = item.get("ref") or ""
    return ref == short or ref == full or (ref.startswith("#") and full.endswith("/" + ref))


# ---------------------------------------------------------------- prepare

def cmd_prepare(a: argparse.Namespace) -> int:
    cat = load_catalog(a.venues)
    for vn in a.names:
        if vn not in cat:
            print(f"unknown venue {vn}", file=sys.stderr)
            return 1
        v = cat[vn]
        d = a.venues / "research" / vn
        d.mkdir(parents=True, exist_ok=True)
        phases = []
        for ph in v["phases"]:
            p = a.phases / ph.split("/")[0] / (ph + ".json")
            phases.append({"phase": ph, "json": str(p), "exists": p.exists()})
        wiki = [{"title": w["title"], "path": str(a.wiki / w["file"])} for w in v["wiki"]]
        (d / "input.json").write_text(json.dumps({**v, "phase_files": phases, "wiki_files": wiki},
                                                 indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
        print(f"{vn}: {len(phases)} phase files, {len(wiki)} wiki pages")
    return 0


# ---------------------------------------------------------------- check

def check_one(vn: str, prop: dict, v: dict, layers: dict[str, str], kept: dict[str, str],
              acts: dict[tuple[str, str, str], str],
              kept_acts: dict[tuple[str, str, str], str] | None = None) -> tuple[list[str], list[str]]:
    kept_acts = kept_acts or {}
    errs: list[str] = []
    warns: list[str] = []

    def short_ok(ref: str, where: str) -> None:
        if ref and UNTAGGED_SHORT.match(ref):
            errs.append(f"{where}: untagged '#' ref {ref} needs its full $/ path (rule 3)")

    if prop.get("venue") != vn:
        errs.append(f"venue field {prop.get('venue')!r} != {vn}")

    if "tour_stop" in prop:
        stop = prop["tour_stop"]
        pos = stop.get("position") if isinstance(stop, dict) else None
        source = stop.get("source") if isinstance(stop, dict) else None
        if not isinstance(pos, list) or len(pos) != 3 or not all(
            type(axis) is int or (type(axis) is float and math.isfinite(axis)) for axis in pos
        ):
            errs.append("tour_stop.position must contain three finite coordinates")
        if not isinstance(source, str) or not source.strip():
            errs.append("tour_stop.source must identify the vanilla node and sector")

    for p in prop.get("prefabs") or []:
        ref = p.get("ref", "")
        short_ok(ref, "prefab")
        if not any(ref == q["path"] or q["path"].endswith("/" + ref) for q in v["prefabs"]):
            errs.append(f"prefab {ref}: not a quest prefab of this venue (use input.json 'prefabs')")
        for k, owner in kept.items():
            if ref == k or k.endswith("/" + ref) or ref.endswith("/" + k):
                # instance_prefabs only lists phase nodes the clean slate can
                # reach; gated ones (behind q000_done etc.) never instantiate.
                errs.append(f"prefab {ref}: kept vanilla phase {owner.removeprefix('instance:')} already "
                            f"instantiates it in the clean slate (rule 2)")
        if ref in layers:
            errs.append(f"prefab {ref}: already used by {layers[ref]} (rule 2)")

    opts = v.get("community_options") or []
    for c in prop.get("communities") or []:
        sp, en, ph = c.get("spawner", ""), c.get("entry_name", ""), c.get("phase_name", "")
        short_ok(sp, "community")
        if c.get("action", "Activate") == "Deactivate":
            # Removing an entry (a post-quest crowd, an alert squad) is what
            # rule 9 wants, so only the entry itself must exist.
            known = (en == "None" and ph == "None" and any(ref_matches(sp, e) for e in v["communities"])) or any(
                o["entry"] == en and o["phase"] == ph and ref_matches(sp, o) for o in opts)
            if not known:
                errs.append(f"community {sp} {en}/{ph}: Deactivate of an entry phase the catalogue does not know")
            continue
        if en == "None" and ph == "None":
            hits = [e for e in v["communities"] if e.get("whole_community") and ref_matches(sp, e)]
            if not hits:
                errs.append(f"community {sp} whole-community: vanilla never activates it whole")
            elif any(e.get("posture") in BAD_POSTURES for e in hits):
                errs.append(f"community {sp} whole-community: posture {hits[0].get('posture')}")
        else:
            hits = [o for o in opts if o["entry"] == en and o["phase"] == ph and ref_matches(sp, o)]
            vanilla_act = any("Activate" in (e.get("actions") or []) and not e.get("venue_inferred") and e.get("entry") == en and e.get("phase") == ph
                              and ref_matches(sp, e) for e in v["communities"])
            if not hits and vanilla_act:
                # The spawner's registry did not resolve (no options), but a
                # vanilla phase activates exactly this entry phase here.
                if not c.get("needs_tour_check"):
                    errs.append(f"community {sp} {en}/{ph}: vanilla activates it but the catalogue has no posture for "
                                f"it; set needs_tour_check")
                else:
                    warns.append(f"community {sp} {en}/{ph}: posture unknown (no catalogue options); vanilla "
                                 f"activates this entry phase here")
            elif not hits:
                errs.append(f"community {sp} {en}/{ph}: no such entry phase in the catalogue")
            else:
                pos = hits[0]["posture"]
                if pos in BAD_POSTURES or pos.startswith("mixed") and "relaxed" not in pos:
                    errs.append(f"community {sp} {en}/{ph}: posture {pos} (rule 9)")
                if pos == "unknown" and not c.get("needs_tour_check"):
                    warns.append(f"community {sp} {en}/{ph}: posture unknown; set needs_tour_check")
            if BAD_PHASE_WORDS.search(ph):
                warns.append(f"community {sp} {en}/{ph}: phase name looks like a quest scene (rule 10)")
        if (sp, en, ph) in kept_acts:
            warns.append(f"community {sp} {en}/{ph}: kept vanilla phase {kept_acts[(sp, en, ph)]} already activates it "
                         f"in the clean slate (re-activation is harmless but redundant)")
        elif en != "None" and (sp, "None", "None") in kept_acts:
            warns.append(f"community {sp} {en}/{ph}: kept vanilla phase {kept_acts[(sp, 'None', 'None')]} already "
                         f"activates the whole community; this entry only matters if {ph} is not its initial phase")
        owner = acts.get((sp, en, ph)) or acts.get((sp, "None", "None"))
        if owner:
            errs.append(f"community {sp} {en}/{ph}: already activated by {owner}")

    for s in prop.get("spawn_sets") or []:
        ref, en, ph = s.get("reference", ""), s.get("entry_name", ""), s.get("phase_name", "")
        short_ok(ref, "spawn set")
        same = [x for x in v["spawn_sets"] if ref_matches(ref, x) and x.get("entry") == en and x.get("phase") == ph]
        if not same:
            errs.append(f"spawn set {ref} {en}/{ph}: vanilla never uses this")
        elif not any(x.get("action") == "Activate" for x in same) and not s.get("needs_tour_check"):
            warns.append(f"spawn set {ref} {en}/{ph}: vanilla only deactivates it; set needs_tour_check")
        if ref in layers:
            errs.append(f"spawn set {ref}: already placed by {layers[ref]}")
        if (ref, en, ph) in kept_acts:
            errs.append(f"spawn set {ref} {en}/{ph}: kept vanilla phase {kept_acts[(ref, en, ph)]} already activates it")
        if BAD_PHASE_WORDS.search(ph) and "friendly" not in ph:
            warns.append(f"spawn set {ref} {en}/{ph}: phase name looks like a quest scene")

    for t in prop.get("variant_toggles") or []:
        ref = t.get("prefab", "")
        short_ok(ref, "toggle")
        seen = [x for x in v["toggles"] if ref_matches(ref, x)]
        if not seen:
            errs.append(f"toggle {ref}: vanilla never toggles this prefab")
            continue
        names = {n for x in seen for n in (x.get("states") or {})}
        for n in t.get("states") or {}:
            if n not in names:
                errs.append(f"toggle {ref}: unknown variant {n} (known: {sorted(names)})")

    devs = v.get("devices") or []
    for d in prop.get("door_exclusions") or []:
        if not any(ref_matches(d.get("ref", ""), x) for x in devs):
            warns.append(f"door exclusion {d.get('ref')}: not a device vanilla drives at this venue")
    if prop.get("doors"):
        errs.append("doors: door actions are decided by the runtime door policy; use door_exclusions/door_notes")
    if prop.get("timeline_verdict") != "exclude" and is_empty(prop):
        warns.append("nothing to restore: approve will skip it (the builder rejects an empty venue); the lead agent "
                     "turns its open questions into data/venues/tour_checks.json entries")

    anc = (prop.get("proximity_anchor") or {}).get("ref", "")
    short_ok(anc, "anchor")
    if not anc:
        errs.append("proximity_anchor missing")
    elif "_ws_" in anc or anc.startswith("#ws_"):
        errs.append(f"proximity anchor {anc} looks like a workspot (rule 8)")
    elif not any(ref_matches(anc, x) for x in devs) and not any(anc == c["path"] for c in v.get("anchor_candidates") or []):
        warns.append(f"proximity anchor {anc}: not a device vanilla drives here; confirm it is a device")

    return errs, warns


def cmd_check(a: argparse.Namespace) -> int:
    cat = load_catalog(a.venues)
    layers = layer_refs()
    kept = kept_vanilla_prefabs(a.venues)
    acts = layer_activations()
    kept_acts = kept_vanilla_activations(a.venues)
    names = a.names or sorted(p.parent.name for p in (a.venues / "research").glob("*/proposal.json"))
    bad = 0
    for vn in names:
        pp = a.venues / "research" / vn / "proposal.json"
        if not pp.exists():
            print(f"{vn}: MISSING proposal.json")
            bad += 1
            continue
        try:
            prop = json.loads(pp.read_text(encoding="utf-8"))
        except json.JSONDecodeError as exc:
            print(f"{vn}: INVALID JSON {exc}")
            bad += 1
            continue
        errs, warns = check_one(vn, prop, cat[vn], layers, kept, acts, kept_acts)
        status = "FAIL" if errs else "ok"
        print(f"{vn}: {status} ({len(errs)} errors, {len(warns)} warnings)")
        for e in errs:
            print(f"  ERROR {e}")
        for w in warns:
            print(f"  warn  {w}")
        bad += bool(errs)
    return 1 if bad else 0


# ---------------------------------------------------------------- wave

def cmd_wave(a: argparse.Namespace) -> int:
    cat = load_catalog(a.venues)
    done = {p.name for p in (a.venues / "research").iterdir() if p.is_dir()}
    hand = hand_built_venues(cat)
    pool = [v for v in cat.values() if v["tier"] == "individual" and v["venue"] not in done | hand]
    pool.sort(key=lambda v: (not v["wiki"], -(v["counts"]["communities"] + v["counts"]["spawn_sets"]), v["venue"]))
    for v in pool[: a.n]:
        print(v["venue"])
    return 0


# ---------------------------------------------------------------- approve

APPROVED = ROOT / "data" / "venues" / "approved"


def to_venue_entry(vn: str, prop: dict, within: float) -> dict:
    """A checked proposal as a venue_phases.json venue entry (builder schema)."""
    code = vn[4:] if vn.startswith("loc_") else vn
    entry: dict[str, Any] = {
        "code": code,
        "display_name": prop.get("display_name") or vn,
        "why": prop.get("summary", ""),
        "source": {"proposal": f"research/{vn}/proposal.json", "confidence": prop.get("confidence"),
                   "open_questions": prop.get("open_questions") or []},
        "prefabs": [p["ref"] for p in prop.get("prefabs") or []],
        "communities": [{"spawner": c["spawner"], "entry_name": c["entry_name"], "phase_name": c["phase_name"],
                         "action": c.get("action", "Activate"), "why": c.get("why", ""),
                         **({"needs_tour_check": True} if c.get("needs_tour_check") else {})}
                        for c in prop.get("communities") or []],
        "spawn_sets": [{"action": s.get("action", "Activate"), "reference": s["reference"],
                        "entry_name": s["entry_name"], "phase_name": s["phase_name"], "why": s.get("why", ""),
                        **({"needs_tour_check": True} if s.get("needs_tour_check") else {})}
                       for s in prop.get("spawn_sets") or []],
        "variant_toggles": [{"prefab": t["prefab"], "states": t["states"], "why": t.get("why", "")}
                            for t in prop.get("variant_toggles") or []],
        "doors": [],
        "door_exclusions": prop.get("door_exclusions") or [],
    }
    if not entry["prefabs"]:
        entry["deferred_prefab_owner"] = "world streaming (the chosen people need no quest prefab)"
    if "tour_stop" in prop:
        entry["tour_stop"] = prop["tour_stop"]
    anchor = (prop.get("proximity_anchor") or {}).get("ref")
    if anchor:
        # A proposal may widen the radius when its only ungated device is
        # farther away (wave 15: the Kabuki container yard's lift, 214 m).
        entry["proximity_wait"] = {"ref": anchor, "within": float((prop.get("proximity_anchor") or {}).get("within") or within),
                                   "why": (prop.get("proximity_anchor") or {}).get("why", "")}
    return entry


def hand_built_codes() -> set[str]:
    spec = json.loads((CLEAN / "venue_phases.json").read_text(encoding="utf-8"))
    return {v["code"] for v in spec["venues"]}


def strip_failing(vn: str, prop: dict, v: dict, layers: dict[str, str], kept: dict[str, str],
                  acts: dict[tuple[str, str, str], str],
                  kept_acts: dict[tuple[str, str, str], str]) -> tuple[dict, list[str]]:
    """Drop each item the checker rejects on its own (overlaps with hand-built
    venues or other layers, invented entries) and the door actions the runtime
    policy now owns. Keeps every addition that passes. For merging research
    into venues that already have a hand-built entry."""
    out = {**prop, "doors": []}
    dropped = [f"door action {d.get('ref')} {d.get('action')}" for d in prop.get("doors") or []]
    # Pilot agents wrote '*' for "the whole community". Use the real
    # whole-community form when vanilla activates it that way; otherwise
    # expand to each entry's relaxed phase (vanilla-activated phases first).
    comms = []
    for c in prop.get("communities") or []:
        if "*" not in (c.get("entry_name"), c.get("phase_name")):
            comms.append(c)
            continue
        sp = c.get("spawner", "")
        if any(e.get("whole_community") and ref_matches(sp, e) for e in v["communities"]):
            comms.append({**c, "entry_name": "None", "phase_name": "None"})
            continue
        best: dict[str, dict] = {}
        for o in v.get("community_options") or []:
            if not ref_matches(sp, o) or o["posture"] != "relaxed":
                continue
            cur = best.get(o["entry"])
            if cur is None or (o["activated"] and not cur["activated"]):
                best[o["entry"]] = o
        comms += [{**c, "entry_name": o["entry"], "phase_name": o["phase"],
                   "why": (c.get("why") or "") + " (expanded from '*' to a relaxed phase)"} for o in best.values()]
    prop = {**prop, "communities": comms}
    base = {"venue": vn, "proximity_anchor": prop.get("proximity_anchor")}
    for key in ("prefabs", "communities", "spawn_sets", "variant_toggles"):
        keep = []
        for it in prop.get(key) or []:
            errs, _w = check_one(vn, {**base, key: [it]}, v, layers, kept, acts, kept_acts)
            errs = [e for e in errs if not e.startswith(("proximity", "venue field"))]
            if errs:
                dropped.append(f"{key}: {errs[0]}")
            else:
                keep.append(it)
        out[key] = keep
    out.pop("doors")
    return out, dropped


def is_empty(prop: dict) -> bool:
    return not any(prop.get(k) for k in ("prefabs", "communities", "spawn_sets", "variant_toggles"))


def cmd_approve(a: argparse.Namespace) -> int:
    cat = load_catalog(a.venues)
    layers, kept, acts = layer_refs(), kept_vanilla_prefabs(a.venues), layer_activations()
    kept_acts = kept_vanilla_activations(a.venues)
    APPROVED.mkdir(parents=True, exist_ok=True)
    bad = 0
    for vn in a.names:
        prop = json.loads((a.venues / "research" / vn / "proposal.json").read_text(encoding="utf-8"))
        if prop.get("timeline_verdict") == "exclude":
            print(f"{vn}: timeline_verdict exclude; add it to data/venues/triage_overrides.json instead")
            bad += 1
            continue
        if is_empty(prop):
            print(f"{vn}: nothing to restore; not approved (add a data/venues/tour_checks.json entry for its open questions)")
            bad += 1
            continue
        dropped: list[str] = []
        if a.strip:
            prop, dropped = strip_failing(vn, prop, cat[vn], layers, kept, acts, kept_acts)
        errs, _w = check_one(vn, prop, cat[vn], layers, kept, acts, kept_acts)
        if errs:
            print(f"{vn}: not approved, {len(errs)} checker errors (run check)")
            for e in errs:
                print(f"  ERROR {e}")
            bad += 1
            continue
        entry = to_venue_entry(vn, prop, a.within)
        if entry["code"] in hand_built_codes():
            # Additions to a hand-built venue run as their own phase beside it.
            entry["code"] += "_additions"
        if dropped:
            entry["source"]["stripped"] = dropped
        out = APPROVED / f"{vn}.json"
        out.write_text(json.dumps(entry, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(f"{vn}: approved -> {out.relative_to(ROOT)}" + (f" ({len(dropped)} items stripped)" if dropped else ""))
    return 1 if bad else 0


# ---------------------------------------------------------------- door scope

SCOPE_OUT = ROOT / "src" / "r6" / "scripts" / "NeonAscendancy" / "World" / "DoorScope.reds"


def fnv1a64(path: str) -> int:
    h = 0xCBF29CE484222325
    for b in path.replace("#", "").encode():
        h ^= b
        h = (h * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def _string_array_func(comment: list[str], name: str, values: list[str]) -> list[str]:
    """A generated redscript function returning a string array, laid out the
    way the formatter keeps it (a short array on one line, a long one wrapped)."""
    out = comment + [f"public func {name}() -> array<String> {{"]
    one_line = "  return [" + ", ".join(f'"{h}"' for h in values) + "];"
    if len(one_line) <= 100:
        out += [one_line]
    else:
        out += ["  return ["]
        out += [f'    "{h}"{"," if i + 1 < len(values) else ""}' for i, h in enumerate(values)]
        out += ["  ];"]
    return out + ["}"]


DEVICE_REGISTRY = Path.home() / "na-prop-scratch/world_res/base/worlds/03_night_city/_compiled/default/03_night_city.devices.json"
LIFT_CLASSES = ("LiftControllerPS", "ElevatorFloorTerminalControllerPS")
LIFT_EXCLUSIONS = ROOT / "data" / "venues" / "lift_exclusions.json"


def lift_exclusions(cat: dict[str, dict], registry: Path) -> list[str]:
    """Entity ids of lift devices that stay vanilla (owner decision 58: lifts
    work unless the place is sealed for lore or was never meant to be
    entered). Whole groups: the lifts and floor terminals of excluded and
    deferred venues plus lift_exclusions.json "lifts", each grown through
    the world device registry to the car, its floor terminals and the lift
    doors those terminals drive. Single floors: lift_exclusions.json
    "floors" (a floor terminal vanilla never makes usable), grown only to
    that floor's lift doors."""
    if not registry.exists():
        sys.exit(f"device registry not found: {registry} (extract 03_night_city.devices, see docs/venue-playbook.md section 4)")
    rows = json.loads(registry.read_text(encoding="utf-8"))["Data"]["RootChunk"]["data"]["Data"]["unk1"]
    cls = {r["hash"]: r["className"]["$value"] for r in rows}
    links: dict[str, set[str]] = {}
    for r in rows:
        for parent in r["parents"]:
            # car <-> terminal, terminal <-> its lift doors.
            if cls.get(parent) == "ElevatorFloorTerminalControllerPS" or (
                    cls.get(parent) == "LiftControllerPS" and r["className"]["$value"] in LIFT_CLASSES):
                links.setdefault(parent, set()).add(r["hash"])
                links.setdefault(r["hash"], set()).add(parent)
    seeds: set[str] = set()
    for v in cat.values():
        if v["tier"] not in ("excluded", "deferred"):
            continue
        for d in v["devices"]:
            if d.get("controller") in LIFT_CLASSES and d.get("path"):
                seeds.add(str(fnv1a64(d["path"].split(";", 1)[0])))
    spec = json.loads(LIFT_EXCLUSIONS.read_text(encoding="utf-8")) if LIFT_EXCLUSIONS.exists() else {}
    seeds |= {str(x["id"]) for x in spec.get("lifts", [])}
    floors = {str(x["id"]) for x in spec.get("floors", [])}
    bad = sorted(h for h in floors if cls.get(h) != "ElevatorFloorTerminalControllerPS")
    if bad:
        sys.exit(f"lift_exclusions.json floors must be floor terminals: {', '.join(bad)}")
    unknown = sorted(h for h in seeds if h not in cls)
    if unknown:
        sys.exit(f"lift exclusion ids not in the device registry: {', '.join(unknown)}")
    group, todo = set(), list(seeds)
    while todo:
        h = todo.pop()
        if h not in group:
            group.add(h)
            todo += links.get(h, ())
    for t in floors:
        group.add(t)
        group |= {c for c in links.get(t, ()) if cls.get(c) == "DoorControllerPS"}
    return sorted(group)


# V's apartment entrance doors stay untouched by the runtime door policy:
# - V's 4 purchasable apartments (dlc6_apart_*) stay locked behind their
#   vanilla EZEstates / pay-to-rent flow.
# - V's H10 apartment front door (#q001_door_v_flat) stays on vanilla mq000
#   so its open-by-default state and interior Lock Door toggle keep working.
V_APARTMENT_DOOR_EXCLUSIONS = (
    # H10 apartment front door (mq000)
    "$/03_night_city/c_watson/little_china/loc_megabuilding_a_prefab4KCU2IQ/loc_megabuilding_a_gameplay_prefab2GWVWSA/#loc_megabuilding_a_devices/{q001_door_v_flat}_prefab4EOA7RA/#q001_door_v_flat",
    # Corpo Plaza purchasable apartment (dlc6_apart_cct_dtn)
    "$/03_night_city/#c_city_center/downtown/loc_dlc6_apart_cct_dtn_prefabPPFRIJQ/loc_dlc6_apart_cct_dtn_gameplay_prefabK5H7HSQ/#loc_dlc6_apart_cct_dtn_devices/single_door_2t_prefabEARRKSI/{single_door}_prefabHKUWE3A",
    "$/03_night_city/#c_city_center/downtown/loc_dlc6_apart_cct_dtn_prefabPPFRIJQ/loc_dlc6_apart_cct_dtn_gameplay_prefabK5H7HSQ/#loc_dlc6_apart_cct_dtn_devices/{dlc6_apart_cct_dtn_pr_door_main_entrance}_prefabWQCQIJY/#dlc6_apart_cct_dtn_dvc_door_main_entrance",
    # The Glen purchasable apartment (dlc6_apart_hey_gle)
    "$/03_night_city/#c_heywood/glen/loc_dlc6_apart_hey_gle_prefabNE2OSJQ/loc_dlc6_apart_hey_gle_gameplay_prefab65UL2QQ/#loc_dlc6_apart_hey_gle_devices/double_door_prefabICQFKPA/{double_door}_prefabTFBKWWY",
    # Northside Motel purchasable apartment (dlc6_apart_wat_nid)
    "$/03_night_city/c_watson/northside/loc_dlc6_apart_wat_nid_prefabGGXQIJI/loc_dlc6_apart_wat_nid_gameplay_prefab7LQTKCI/#loc_dlc6_apart_wat_nid_devices/{dlc6_apart_wat_nid_pr_door}_prefabUO7RFGY/#dlc6_apart_wat_nid_dvc_door",
    # Japantown purchasable apartment (dlc6_apart_wbr_jpn)
    "$/03_night_city/c_westbrook/japan_town/loc_dlc6_apart_wbr_jpn_prefab7DGW3BI/loc_dlc6_apart_wbr_jpn_gameplay_prefabOC46BLA/#loc_dlc6_apart_wbr_jpn_devices/single_door_2t_prefabCZ4YERA/{single_door}_prefabHKUWE3A",
    "$/03_night_city/c_westbrook/japan_town/loc_dlc6_apart_wbr_jpn_prefab7DGW3BI/loc_dlc6_apart_wbr_jpn_gameplay_prefabOC46BLA/#loc_dlc6_apart_wbr_jpn_devices/single_door_1t_prefabUNRP2JI/{single_door}_prefab3X26MCI",
)


def cmd_door_scope(a: argparse.Namespace) -> int:
    """Doors the runtime door policy must leave strictly vanilla: every
    DoorControllerPS in excluded/deferred venues, proposal door_exclusions,
    and V's apartment doors (so purchasable dlc6_apart apartments stay locked
    until bought and H10 keeps its vanilla lock toggle). Every other real
    Door outside active skill checks is made usable by DoorPolicy.reds."""
    cat = load_catalog(a.venues)
    excluded_refs: dict[str, str] = {}
    for ap in sorted(APPROVED.glob("*.json")):
        for d in json.loads(ap.read_text(encoding="utf-8")).get("door_exclusions") or []:
            excluded_refs[d.get("ref", "")] = ap.stem
    for pp in sorted((a.venues / "research").glob("*/proposal.json")):
        try:
            prop = json.loads(pp.read_text(encoding="utf-8"))
        except json.JSONDecodeError:
            continue
        for d in prop.get("door_exclusions") or []:
            excluded_refs.setdefault(d.get("ref", ""), pp.parent.name)

    ref_to_paths: dict[str, set[str]] = {}
    excluded_paths: set[str] = set(V_APARTMENT_DOOR_EXCLUSIONS)
    for v in cat.values():
        is_excluded_venue = v["tier"] in ("excluded", "deferred")
        for d in v["devices"]:
            if not d.get("path") or d.get("venue_inferred"):
                continue
            # A few catalogue paths end in ";#tag" (the node's tag); the
            # entity id hashes the path without it.
            clean_path = d["path"].split(";", 1)[0]
            ref_to_paths.setdefault(d.get("ref", ""), set()).add(clean_path)
            if is_excluded_venue and d.get("controller") == "DoorControllerPS":
                excluded_paths.add(clean_path)

    for ref in excluded_refs:
        if ref.startswith("$/"):
            excluded_paths.add(ref.split(";", 1)[0])
        else:
            excluded_paths |= ref_to_paths.get(ref, set())

    hashes = sorted({fnv1a64(p) for p in excluded_paths})
    # Laid out exactly as tools/format-redscript.sh leaves it, so regenerating
    # never makes the format check fail.
    lines = [
        "module NeonAscendancy.World",
        "",
        "// GENERATED by tools/venue-proposals.py door-scope. Do not edit.",
        "// Doors the runtime door policy leaves strictly vanilla:",
        f"// {len(hashes)} DoorControllerPS nodes from excluded/deferred venues,",
        "// proposal door_exclusions, and V's apartment doors (as FNV-1a 64",
        "// hashes of their full node paths).",
        "public func NeonAscendancy_DoorExclusionHashes() -> array<Uint64> {",
        "  return [",
    ]
    lines += [f"    {h}ul{',' if i + 1 < len(hashes) else ''}" for i, h in enumerate(hashes)]
    lines += ["  ];", "}", ""]
    # Devices that keep a dead quest marking (data/venues/device_quest_marks.json).
    qm_path = ROOT / "data" / "venues" / "device_quest_marks.json"
    quest_marks = sorted({str(d["id"]) for d in json.loads(qm_path.read_text(encoding="utf-8"))["devices"]}) if qm_path.exists() else []
    lines += _string_array_func(
        ["// Devices whose baked quest marking and forced personal link belong to a quest",
         "// the clean slate does not run (data/venues/device_quest_marks.json)."],
        "NeonAscendancy_DeviceQuestMarkClears", quest_marks)
    lift_excl = lift_exclusions(cat, a.devices)
    lines += [""]
    lines += _string_array_func(
        ["// Lift devices that stay vanilla: groups (car, floor terminals, lift doors)",
         "// in lore-sealed places (excluded and deferred venues) or never usable in",
         "// vanilla, and single floors vanilla never opens (lift_exclusions.json).",
         "// Every other lift is made to work."],
        "NeonAscendancy_LiftExclusions", lift_excl)
    lines += ["", ""]
    SCOPE_OUT.parent.mkdir(parents=True, exist_ok=True)
    SCOPE_OUT.write_text("\n".join(lines), encoding="utf-8")
    print(f"door exclusions: {len(hashes)} doors ({len(excluded_refs)} proposal refs + excluded venues + {len(V_APARTMENT_DOOR_EXCLUSIONS)} V apartment doors), {len(quest_marks)} quest-mark clears, {len(lift_excl)} vanilla-kept lift devices -> {SCOPE_OUT.relative_to(ROOT)}")
    return 0


# ---------------------------------------------------------------- tour stops

TOUR_OUT = ROOT / "tools" / "probes" / "tour_stops.json"
ACCESS_OUT = ROOT / "tools" / "probes" / "access_stops.json"
# Stops the owner has already toured, by date; the tour leaves them out.
TOUR_DONE = ROOT / "data" / "venues" / "tour_done.json"
# The venue buckets of docs/design/venue-node-policy.md; they pick the tour.
CLASSIFICATION = ROOT / "data" / "venues" / "classification.json"
# Owner, 2026-11-27: one tour of simulation nodes, one of neutral hubs, and a
# separate access tour; civilian venues get no tour (the sweep still visits
# every stop). Lighting, quest dressing, attitude and the cast are settled
# by rule (venue-node-policy.md section 5), so a venue needs one look.
TOUR_OF_BUCKET = {"node": "nodes", "neutral_hub": "hubs"}
VENUE_CHECK = [{"label": "Looks right",
                "detail": "An ordinary day: lights on, staff and security calm at their posts (neutral until "
                          "provoked), and no quest dressing (bodies, blood, mines, hostages, wreckage).",
                "source": "base"}]
# Door, lift and stairs checks for the access tour: every door override plus
# data/venues/access_checks.json, grouped into stops of items within this range.
ACCESS_CHECKS = ROOT / "data" / "venues" / "access_checks.json"
ACCESS_GROUP_M = 40.0


def venue_buckets() -> dict[str, str]:
    """Classification id -> bucket."""
    return {x["id"]: x["bucket"] for x in json.loads(CLASSIFICATION.read_text(encoding="utf-8"))["items"]}


def stop_bucket(buckets: dict[str, str], code: str, venue: str) -> str | None:
    """A stop's bucket: approved stops carry their classification id as the
    venue key, hand-built ones as loc_<code>; a hand-built venue's second
    stop (q303_paradise_sneak_in) takes its venue's (loc_q303_paradise)."""
    for key in (f"loc_{code}", venue):
        if key in buckets:
            return buckets[key]
    owners = [k for k in buckets if f"loc_{code}".startswith(k + "_")]
    return buckets[max(owners, key=len)] if owners else None


def access_stops(names: dict[str, str]) -> list[dict]:
    """The access tour: one checkbox per door override and access check,
    grouped by place. A stop is named after the venue of its first item."""
    items = []
    for d in json.loads((ROOT / "data" / "venues" / "door_overrides.json").read_text(encoding="utf-8"))["doors"]:
        items.append({"label": f"Door {d['id']} opens", "detail": d["why"], "pos": d["pos"],
                      "venue": d.get("venue"), "source": "door override"})
    for x in json.loads(ACCESS_CHECKS.read_text(encoding="utf-8"))["items"] if ACCESS_CHECKS.exists() else []:
        items.append({"label": x["check"], "detail": f"{x['kind']} {x['id']}: {x['why']}", "pos": x["pos"],
                      "venue": x.get("venue"), "source": x["kind"]})
    stops: list[dict] = []
    for it in items:
        st = next((s for s in stops if dist3(s["pos"], it["pos"]) <= ACCESS_GROUP_M), None)
        if st is None:
            v = (it.get("venue") or "").removeprefix("loc_")
            st = {"code": f"access_{len(stops) + 1:02d}_{v or 'site'}", "name": names.get(v) or v or "Access check",
                  "kind": "access", "venue": it.get("venue"), "pos": it["pos"], "radius": ACCESS_GROUP_M,
                  "expected_records": [], "spawn_sets": [], "checklist": []}
            stops.append(st)
        st["checklist"].append({k: it[k] for k in ("label", "detail", "source")}
                               | {"pos": it["pos"]})
    stops.sort(key=lambda s: (s["pos"][0] // 1000, s["pos"][1] // 1000, s["pos"][0], s["pos"][1]))
    for i, st in enumerate(stops, 1):
        st["code"] = f"access_{i:02d}_" + st["code"].split("_", 2)[2]
    return stops


def dist3(a: list[float], b: list[float]) -> float:
    return math.dist(a[:3], b[:3])


def _median(vals: list[float]) -> float:
    v = sorted(vals)
    return v[len(v) // 2]


def cmd_tour_stops(a: argparse.Namespace) -> int:
    """Write the dev tour's stop list (tools/probes/tour_stops.json): every
    hand-built and approved venue with a position (median of its people's
    spots), a scan radius and the character records the tour should find."""
    cat = load_catalog(a.venues)
    spec = json.loads((CLEAN / "venue_phases.json").read_text(encoding="utf-8"))
    entries = [("hand-built", None, v) for v in spec["venues"]]
    entries += [("approved", p.stem, json.loads(p.read_text(encoding="utf-8")))
                for p in sorted(APPROVED.glob("*.json"))]
    stops = []
    for kind, best, e in entries:
        if best not in cat:
            # Hand-built entries have no catalogue key. Match their refs.
            refs = set(REF.findall(json.dumps(e)))
            best, score = None, 0
            for vn, v in cat.items():
                items = v["prefabs"] + v["communities"] + v["spawn_sets"] + v["devices"]
                n = sum(1 for it in items if it.get("ref") in refs or it.get("path") in refs)
                if n > score:
                    best, score = vn, n
        if not best:
            continue
        v = cat[best]
        want = {(c.get("spawner"), c.get("entry_name"), c.get("phase_name")) for c in e.get("communities") or []}
        pts, records = [], set()
        for o in v.get("community_options") or []:
            hit = any(ref_matches(sp, o) and (en in ("None", o["entry"])) and (ph in ("None", o["phase"]))
                      for sp, en, ph in want)
            if hit and o.get("spot_pos"):
                pts.append(o["spot_pos"])
            if hit and o.get("record") and o["role"] != "vehicle":
                records.add(o["record"])
        tour_stop = e.get("tour_stop")
        if tour_stop:
            pts = [tour_stop["position"]]
        if not pts:
            pts = [c["spot_pos"] for c in v["communities"] if c.get("spot_pos")]
        if not pts:
            # No mapped spots: the anchor device, else any device vanilla drives here.
            anc = (e.get("proximity_wait") or {}).get("ref")
            devs = [d for d in v["devices"] if d.get("pos")]
            pts = [d["pos"] for d in devs if ref_matches(anc, d)] or [d["pos"] for d in devs if not d.get("venue_inferred")]
        if not pts:
            print(f"  no position for {e['code']} ({best})")
            continue
        # Arrive on a real spot (the one nearest the per-axis median), not on
        # the median itself: in H10 the median of three floors' spots was the
        # open atrium, and the sweep dropped V to the bottom (2026-11-27).
        mid = [_median([p[i] for p in pts]) for i in range(3)]
        pos = [round(v, 2) for v in min(pts, key=lambda p: sum((p[i] - mid[i]) ** 2 for i in range(3)))]
        spread = max(((p[0] - pos[0]) ** 2 + (p[1] - pos[1]) ** 2) ** 0.5 for p in pts)
        # A hand-built entry the catalogue matches under another venue's key
        # names its classification id (Black Sapphire matched q304's tower).
        stops.append({"code": e["code"], "name": e.get("display_name") or e["code"], "kind": kind,
                      "venue": e.get("classification_id") or best, "pos": pos,
                      "radius": float((tour_stop or {}).get("radius") or round(min(max(spread + 15.0, 40.0), 120.0), 1)),
                      "expected_records": sorted(records),
                      "spawn_sets": sorted({s["reference"] for s in e.get("spawn_sets") or []}),
                      "checklist": VENUE_CHECK})
    # One place, one stop: drop a hand-built stop that lands within an
    # approved stop's radius for the same venue (Totentanz was toured twice,
    # 2026-11-27). Stops on other floors of the venue stay (Arasaka Tower).
    approved = [s for s in stops if s["kind"] == "approved"]
    dupes = {id(h) for h in stops if h["kind"] == "hand-built"
             for s in approved if s["venue"] == h["venue"] and math.dist(s["pos"], h["pos"]) < s["radius"]}
    for st in stops:
        if id(st) in dupes:
            print(f"  {st['code']}: same place as the approved stop for {st['venue']}, dropped")
    stops = [s for s in stops if id(s) not in dupes]
    buckets = venue_buckets()
    for st in stops:
        st["bucket"] = stop_bucket(buckets, st["code"], st["venue"])
        st["tour"] = TOUR_OF_BUCKET.get(st["bucket"])
        if st["bucket"] is None:
            print(f"  {st['code']}: not in classification.json, so in no tour")
    by_code = {st["code"]: st for st in stops}
    done = {c for codes in (json.loads(TOUR_DONE.read_text(encoding="utf-8"))["done"].values()
                            if TOUR_DONE.exists() else []) for c in codes}
    # Toured stops stay in the list for the unattended sweep; the tour skips
    # them (the probe reads `done`).
    for st in stops:
        if st["code"] in done:
            st["done"] = True
    if done:
        print(f"  {len(done & set(by_code))} stops already toured (the tour skips them)")
    stops.sort(key=lambda s: (s["pos"][0] // 1000, s["pos"][1] // 1000, s["code"]))
    TOUR_OUT.write_text(json.dumps({"generated_by": "tools/venue-proposals.py tour-stops", "stops": stops},
                                   indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
    # The CET probe reads the same list as a Lua table (no JSON library needed).
    def lua(v: Any) -> str:
        if isinstance(v, str):
            return json.dumps(v, ensure_ascii=False)
        if isinstance(v, bool):
            return "true" if v else "false"
        if isinstance(v, (int, float)):
            return repr(v)
        if isinstance(v, list):
            return "{" + ", ".join(lua(x) for x in v) + "}"
        if isinstance(v, dict):
            return "{" + ", ".join(f"{k} = {lua(x)}" for k, x in v.items()) + "}"
        return "nil"
    def write_lua(path: Path, rows: list[dict]) -> None:
        path.write_text("-- GENERATED by tools/venue-proposals.py tour-stops. Do not edit.\nreturn {\n"
                        + "".join(f"  {lua(st)},\n" for st in rows) + "}\n", encoding="utf-8")
    write_lua(TOUR_OUT.with_suffix(".lua"), stops)
    access = access_stops({st["code"]: st["name"] for st in stops})
    ACCESS_OUT.write_text(json.dumps({"generated_by": "tools/venue-proposals.py tour-stops", "stops": access},
                                     indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
    write_lua(ACCESS_OUT.with_suffix(".lua"), access)
    per_tour = Counter(st["tour"] for st in stops if st["tour"] and not st.get("done"))
    print(f"tour stops: {len(stops)} of {len(entries)} venues -> {TOUR_OUT.relative_to(ROOT)} "
          f"(to tour: {per_tour.get('nodes', 0)} nodes, {per_tour.get('hubs', 0)} hubs)")
    print(f"access stops: {len(access)} stops, {sum(len(s['checklist']) for s in access)} checks -> {ACCESS_OUT.relative_to(ROOT)}")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--venues", type=Path, default=DEFAULT_VENUES)
    ap.add_argument("--phases", type=Path, default=DEFAULT_PHASES)
    ap.add_argument("--wiki", type=Path, default=DEFAULT_WIKI)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("prepare"); p.add_argument("names", nargs="+")
    p = sub.add_parser("check"); p.add_argument("names", nargs="*")
    p = sub.add_parser("wave"); p.add_argument("n", type=int)
    p = sub.add_parser("door-scope")
    p.add_argument("--devices", type=Path, default=DEVICE_REGISTRY,
                   help="the world device registry, 03_night_city.devices as WolvenKit JSON")
    sub.add_parser("tour-stops")
    p = sub.add_parser("approve"); p.add_argument("names", nargs="+")
    p.add_argument("--within", type=float, default=80.0, help="proximity wait radius in metres")
    p.add_argument("--strip", action="store_true",
                   help="drop individually failing items instead of refusing (merging into hand-built venues)")
    a = ap.parse_args()
    return {"prepare": cmd_prepare, "check": cmd_check, "wave": cmd_wave, "door-scope": cmd_door_scope, "approve": cmd_approve,
            "tour-stops": cmd_tour_stops}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
