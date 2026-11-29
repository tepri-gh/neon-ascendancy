#!/usr/bin/env python3
"""Tag the static/garrison layer of every node venue and verify the tags.

L2 of docs/design/lead-decisions.md splits each node's people into two layers:

  - ``garrison``: the node's security as the dynamic garrison will own it -
    guards, bouncers, armed gang members, snipers, heavies, netrunners,
    officers, NCPD units and the node's boss. The test is the character record:
    a combat record of any faction is garrison. L8 adds robots, drones and
    mechs. A lore boss (L4) is garrison even when its record carries no
    archetype word.
  - ``static``: everything else - staff, vendors, bartenders, DJs, dancers,
    patrons, residents, workers, office employees, technicians, scientists,
    doctors, civilians, companions and fixers. A gang-affiliated non-combat
    record (a Tyger Claws croupier, a Valentinos bartender) is static.

The tool writes two fields and changes nothing else:

  - ``node`` on every venue spec (approved file or inline venue) that belongs
    to one of the classification's 123 nodes;
  - ``layer`` on every community entry and spawn set in that spec, plus
    ``layer_review: true`` when the record rule is unsure.

Commands:

  propose   add ``node`` and the missing ``layer`` fields
  report    write a per-node Markdown table of the rule's choices
  check     exit non-zero when a node entry is untagged, a layer value is bad,
            a non-node venue carries a layer, or ``node`` is not a node id;
            the same rules apply to the cast layer's people lists
            (``world_hubs`` and ``overhaul_actors`` in cast_and_hubs.json)

The record word lists live in one place below (``GARRISON_WORDS`` and
``STATIC_WORDS``); they implement L2, with L8's robots/drones/mechs.

Data sources: ``data/venues/classification.json``, ``data/territory/
node_anchors.json``, ``data/venues/approved/*.json``, ``data/clean-slate/
venue_phases.json`` and the mined community catalogue at
``~/.cache/neon-ascendancy/extracts/venues/communities.json`` (override with
``--communities``). No third-party dependencies.
"""

from __future__ import annotations

import argparse
import json
import re
from collections import Counter, defaultdict
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parent.parent
VENUES_DIR = ROOT / "data" / "venues"
APPROVED_DIR = VENUES_DIR / "approved"
CLASSIFICATION_PATH = VENUES_DIR / "classification.json"
NODE_ANCHORS_PATH = ROOT / "data" / "territory" / "node_anchors.json"
CLEAN_SLATE_PATH = ROOT / "data" / "clean-slate" / "venue_phases.json"
CAST_PATH = ROOT / "data" / "clean-slate" / "cast_and_hubs.json"
DEFAULT_COMMUNITIES = (
    Path.home() / ".cache" / "neon-ascendancy" / "extracts" / "venues" / "communities.json"
)
REPORT_PATH = (
    Path.home()
    / ".cache"
    / "neon-ascendancy"
    / "extracts"
    / "venues"
    / "research"
    / "garrison-layer"
    / "layer-proposals.md"
)

# Inline venue codes that do not simply add a "loc_" prefix. The code is the
# venue_phases.json `code`; the value is the classification node id. Every other
# inline code is checked against classification.json in resolve_inline_node().
INLINE_NODE_MAP: dict[str, str] = {
    "sts_wat_kab_07": "loc_sts_wat_kab_07",          # Ho-Oh Casino
    "q105_dollhouse": "loc_q105_dollhouse",           # Clouds
    "q105_dollhouse_staff": "loc_q105_dollhouse",     # Clouds manager/staff
    "q003_meat_factory": "loc_q003_meat_factory",     # All Foods
    "q004_q005_arasaka_hotel": "loc_q004_q005_arasaka_hotel",  # Konpeki Plaza
    "q303_paradise": "loc_q303_paradise",             # Black Sapphire
    "q303_paradise_sneak_in": "loc_q303_paradise",    # Black Sapphire sneak-in
    "loc_q115_fancy_restaurant": "loc_q115_fancy_restaurant",  # Embers
    "loc_sq011_totentanz": "loc_sq011_totentanz",     # Totentanz
    "loc_arasaka_tower": "loc_arasaka_tower",         # Arasaka Tower
}

# L2: "The test is the record: a combat record of any faction (archetype words
# such as ranged, melee, grunt, guard, security, netrunner, sniper, shotgun,
# heavy, elite, officer, patrol, rifle, handgun, fists) is garrison." L8 adds
# robots, drones and mechs. The extra entries are spellings and near-synonyms
# found in vanilla record names (hadgun/oficer, smg/hmg, gangster/ganger).
GARRISON_WORDS: tuple[str, ...] = (
    # L2 archetype words.
    "ranged", "range", "melee", "grunt", "guard", "security", "netrunner",
    "sniper", "shotgun", "heavy", "elite", "officer", "patrol", "rifle",
    "handgun", "fists",
    # L8 robots, drones and mechs.
    "robot", "drone", "mech", "droid", "minotaur", "exo",
    # Vanilla spellings and combat synonyms.
    "hadgun", "oficer", "smg", "lmg", "hmg", "gunner", "marksman", "soldier",
    "trooper", "militia", "mercenary", "merc", "bodyguard", "bouncer",
    "enforcer", "thug", "gangster", "ganger", "gang_", "sentry", "swat",
    "police", "cop", "ncpd", "assault", "grenadier", "goon", "sec_", "boss",
    "enemy", "enemies", "hostile", "miniboss", "captain", "lieutenant", "sergeant", "veteran",
    "hooligan", "menace", "strongarm", "defender", "response", "prevention",
    "prevnetion", "hmelee", "fmelee", "rifleman",
    "handgunner", "shotgunner", "ranger", "demolition", "wrench", "machete",
    "kanabo", "knife", "pipewrench", "baton",
)

# L2: "static is everything else: staff, vendors, bartenders, DJs, dancers,
# patrons, residents, workers, office employees, technicians, scientists,
# doctors, civilians, companions and fixers." Nearby vanilla population words
# are included so generic crowd records resolve without a review flag.
STATIC_WORDS: tuple[str, ...] = (
    "staff", "vendor", "bartender", "barkeep", "dj", "dancer", "patron",
    "resident", "worker", "employee", "technician", "scientist", "doctor",
    "civilian", "companion", "fixer", "croupier", "krupier", "clerk",
    "reception", "manager", "cook", "chef", "waiter", "waitress", "merchant",
    "dealer", "shopkeeper", "barista", "nurse", "guest", "crowd", "pedestrian",
    "corporate", "corpo", "techie", "assistant", "inmate", "prisoner",
    "visitor", "surgeon", "ripperdoc", "prostitute", "sexworker", "doll",
    "actor", "artist", "musician", "singer", "stripper", "citizen",
    "hologram", "stoop", "nightlife", "lowlife", "hottie", "customer",
    "client", "homeless", "beggar", "urchin", "speaker", "municipal",
    "municipial", "fan", "maid", "lighting", "doorman", "performer", "bar_",
    "owner", "shop", "dining", "service", "child", "kid", "monk", "slacker",
    "freak", "fatty", "chubby", "youngster", "asian", "junkie", "peralez",
    "girlfriend", "weightlifter", "trainer", "boxer", "office", "intern",
    "petent", "recepcion", "concierge", "consierge", "non_reaction", "static",
    "attendant", "mechanic", "engineer", "janitor", "cleaner", "greeter",
    "patient", "practitioner", "courier", "guitar", "guitarist", "junk",
    "junkshop", "butcher", "gunrunner", "protest", "protesters", "elder",
    "receptionist", "foodshop", "corpoman", "corpowoman", "stoopking",
    "stoopqueen",
)

# Checked before GARRISON_WORDS (lead decision L13): vanilla's
# `civilianguard` archetype is a worker or bystander who fights back if
# attacked (`arr_civilianguard_service_worker_ranged1`, the stadium's
# `civilianguard_non_reaction` cage crew), so the record is staff even though
# it also carries `ranged` or `melee`.
# R1 adds `non_combat` (the stadium's service droids) and `citizen`
# (`combat_zone_citizen_*`, Dogtown residents who fight back).
STAFF_OVERRIDE_WORDS: tuple[str, ...] = ("civilianguard", "non_combat", "citizen")

# Whole-community activations and unresolved entries fall back to the spawner
# tag and entry name. "combat" is only useful there: it names an area
# (`ep1_combat_zone_*` records are civilians), so it is not a record word.
TAG_GARRISON_WORDS: tuple[str, ...] = GARRISON_WORDS + ("combat",)
TAG_STATIC_WORDS: tuple[str, ...] = STATIC_WORDS + ("civilians", "people")

# Faction words only act as a fallback signal ("a gang record with no archetype
# word" is unsure, per the batch brief); a static or garrison word always wins.
FACTION_WORDS: tuple[str, ...] = (
    "arasaka", "militech", "kang_tao", "kangtao", "biotechnica", "petrochem",
    "tyger", "tygerclaw", "valentino", "scav", "maelstrom", "voodoo", "vdb",
    "6th_street", "sixth_street", "sixthstreet", "6thstreet", "6th_st",
    "animals", "wraith", "mox", "nomad", "aldecaldo", "ncpd", "trauma",
    "max_tac", "maxtac", "netwatch", "barghest", "redchrome", "lizzie",
    "totentanz", "raffen", "mafia", "yakuza", "triad", "creole", "claw",
)

# A boss name token that is itself an archetype word ("gunner") or a common
# given name ("will") must not turn every rank-and-file record into the boss.
GENERIC_BOSS_TOKENS = {"will", "sheriff", "gunner", "bright", "garcia"}


# --------------------------------------------------------------------------
# loading
# --------------------------------------------------------------------------

def load_json(path: Path) -> Any:
    with path.open("r", encoding="utf-8") as fh:
        return json.load(fh)


def write_json(path: Path, data: Any) -> None:
    path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def load_classification() -> dict[str, dict[str, Any]]:
    items = load_json(CLASSIFICATION_PATH)["items"]
    return {item["id"]: item for item in items if item.get("bucket") == "node"}


def load_anchor_map() -> dict[str, str]:
    """catalogue_venue -> classification node id."""
    return {
        node["catalogue_venue"]: node["id"]
        for node in load_json(NODE_ANCHORS_PATH)["nodes"]
        if node.get("catalogue_venue")
    }


def normalize_ref(ref: str | None) -> str:
    """A spawner/reference may be a full '$/...' path; its last segment is the tag."""
    if not ref:
        return ""
    return ref.split("/")[-1]


def resolve_approved_node(
    stem: str, anchors: dict[str, str], nodes: dict[str, dict[str, Any]]
) -> str | None:
    """An approved file is named for its catalogue venue; anchors map that to a node."""
    node = anchors.get(stem)
    if node in nodes:
        return node
    if stem in nodes:
        return stem
    return None


def resolve_inline_node(
    code: str, venue: dict[str, Any], nodes: dict[str, dict[str, Any]]
) -> str | None:
    classification_id = venue.get("classification_id")
    if classification_id in nodes:
        return classification_id
    mapped = INLINE_NODE_MAP.get(code)
    if mapped in nodes:
        return mapped
    if f"loc_{code}" in nodes:
        return f"loc_{code}"
    if code in nodes:
        return code
    return None


def load_venue_specs() -> tuple[list[dict[str, Any]], dict[str, Any]]:
    """Every venue spec, approved and inline, with its node id (or None)."""
    nodes = load_classification()
    anchors = load_anchor_map()
    specs: list[dict[str, Any]] = []
    for path in sorted(APPROVED_DIR.glob("*.json")):
        stem = path.stem
        specs.append(
            {
                "source": "approved",
                "path": path,
                "code": stem,
                "data": load_json(path),
                "node": resolve_approved_node(stem, anchors, nodes),
            }
        )
    clean_slate = load_json(CLEAN_SLATE_PATH)
    for venue in clean_slate["venues"]:
        specs.append(
            {
                "source": "inline",
                "path": CLEAN_SLATE_PATH,
                "code": venue["code"],
                "data": venue,
                "node": resolve_inline_node(venue["code"], venue, nodes),
            }
        )
    return specs, clean_slate


class Catalogue:
    """The mined community catalogue, indexed by spawner tag and spawn-set ref."""

    def __init__(self, path: Path):
        self.by_spawner: dict[str, list[dict[str, Any]]] = defaultdict(list)
        self.by_spawn_set: dict[str, list[dict[str, Any]]] = defaultdict(list)
        if not path.is_file():
            return
        for record in load_json(path).values():
            if record.get("path"):
                self.by_spawner[normalize_ref(record["path"])].append(record)
            spawn_set = record.get("spawn_set")
            if spawn_set and spawn_set != "None":
                self.by_spawn_set[normalize_ref(spawn_set)].append(record)

    def records(self, kind: str, ref: str | None) -> list[dict[str, Any]]:
        key = normalize_ref(ref)
        if kind == "community":
            return self.by_spawner.get(key, [])
        return self.by_spawn_set.get(key, [])


# --------------------------------------------------------------------------
# the record rule (L2 + L4 + L8)
# --------------------------------------------------------------------------

def tokenize(text: str) -> set[str]:
    """Split a record name on separators and camel-case, keeping digit stems.

    ``grunt2`` and ``ranged2`` must match ``grunt``/``ranged``, while
    ``gunrunner`` must not match ``gunner`` and ``ep1_combat_zone`` must not
    match a role word. Tokens are lower-cased; a trailing run of digits is
    also kept as a stem (``hmelee3`` -> ``hmelee3`` and ``hmelee``).
    """
    split = re.sub(r"(?<=[a-z0-9])(?=[A-Z])", "_", text)
    split = re.sub(r"(?<=[A-Za-z])(?=[0-9])", "_", split).lower()
    tokens: set[str] = set()
    for token in re.split(r"[^a-z0-9]+", split):
        if not token:
            continue
        tokens.add(token)
        stem = re.sub(r"[0-9]+$", "", token)
        if stem:
            tokens.add(stem)
        # Singular stems so "guards", "dolls" and "enemies" match their word.
        if stem.endswith("ies") and len(stem) > 4:
            tokens.add(stem[:-3] + "y")
        elif stem.endswith("es") and len(stem) > 4:
            tokens.add(stem[:-2])
        elif stem.endswith("s") and len(stem) > 3:
            tokens.add(stem[:-1])
    return tokens


def _word_tokens(word: str) -> set[str]:
    return {token for token in re.split(r"[^a-z0-9]+", word.lower()) if token}


def first_word(text: str, words: tuple[str, ...]) -> str | None:
    """The first list word whose tokens all appear in `text` (L2 word rule)."""
    tokens = tokenize(text)
    for word in words:
        needed = _word_tokens(word)
        if needed and needed <= tokens:
            return word
    return None


def first_faction(text: str) -> str | None:
    """Faction names are distinctive enough for a substring test (plural forms)."""
    lowered = text.lower()
    for word in FACTION_WORDS:
        if word in lowered:
            return word
    return None


def boss_token(node: dict[str, Any] | None, *texts: str) -> str | None:
    """The node's lore-boss name token that appears in the record/entry (L4)."""
    if not node:
        return None
    boss = node.get("boss") or {}
    if boss.get("kind") != "lore":
        return None
    haystack = " ".join(t for t in texts if t).lower()
    tokens = [
        token
        for token in re.findall(r"[a-z]{4,}", (boss.get("name") or "").lower())
        if token not in GENERIC_BOSS_TOKENS
        and not first_word(token, GARRISON_WORDS)
        and not first_word(token, STATIC_WORDS)
        and not first_faction(token)
    ]
    for token in tokens:
        if token in haystack:
            return token
    return None


def fallback_layer(
    entry: dict[str, Any], ref: str | None, reason: str, include_tag: bool = False
) -> tuple[str, str, bool]:
    """Best guess from the entry name, always flagged for review.

    A specific entry is more specific than its community name: the spawner tag
    is only consulted for a whole-community activation, where the community is
    the unit and its tag ("_enemies", "_crowd") is the best evidence left.
    """
    parts = [entry.get("entry_name"), entry.get("phase_name")]
    if include_tag:
        parts.insert(0, normalize_ref(ref))
    text = " ".join(part for part in parts if part and part != "None")
    garrison = first_word(text, TAG_GARRISON_WORDS)
    static = first_word(text, TAG_STATIC_WORDS)
    if garrison:
        return (
            "garrison",
            f"{reason}; entry/spawner '{text}' has combat word '{garrison}'",
            True,
        )
    if static:
        return (
            "static",
            f"{reason}; entry/spawner '{text}' has static word '{static}'",
            True,
        )
    return "static", f"{reason}; no record or name word settles it, default static", True


def classify_record(
    record: str,
    entry: dict[str, Any],
    ref: str | None,
    node: dict[str, Any] | None,
) -> tuple[str, str, bool]:
    """Return (layer, why, review) for one resolved character record."""
    boss = boss_token(node, record, entry.get("entry_name") or "")
    if boss:
        return (
            "garrison",
            f"record '{record}' is the node's lore boss '{boss}' (L4)",
            False,
        )

    if not record.startswith(("Character.", "Vehicle.")):
        return (
            "static",
            f"record '{record}' is not a character or vehicle record, so it is scenery",
            True,
        )

    staff = first_word(record, STAFF_OVERRIDE_WORDS)
    if staff:
        return "static", f"record '{record}' is vanilla's '{staff}' archetype, an armed worker (L13)", False

    garrison = first_word(record, GARRISON_WORDS)
    if garrison:
        rule = "L8 robot/drone/mech" if garrison in {
            "robot", "drone", "mech", "droid", "minotaur", "exo"
        } else "L2 combat"
        return "garrison", f"record '{record}' matches {rule} word '{garrison}'", False

    if record.startswith("Vehicle."):
        return "static", f"record '{record}' is a vehicle, not a person", False

    static = first_word(record, STATIC_WORDS)
    if static:
        return "static", f"record '{record}' matches L2 static word '{static}'", False

    faction = first_faction(record)
    if faction:
        return fallback_layer(
            entry, ref, f"record '{record}' is a gang/faction record ('{faction}') with no archetype word (L2)"
        )
    return fallback_layer(entry, ref, f"record '{record}' has no combat or civilian word")


def classify_whole(
    entries: list[dict[str, Any]],
    entry: dict[str, Any],
    ref: str | None,
    node: dict[str, Any] | None,
) -> tuple[str, str, bool]:
    """Classify a whole-community (entry None) activation from its entries.

    Weapons of a whole community cannot be split by layer in the venue spec, so
    the vote is over Character records only (vehicles are scenery). Unknown and
    faction-only records do not vote; when both layers vote the majority wins
    and the entry is flagged for review so the review batch can split it.
    """
    garrison = static = unknown = 0
    for record_entry in entries:
        record = record_entry.get("record") or ""
        if not record.startswith("Character."):
            continue
        if boss_token(node, record, record_entry.get("name") or ""):
            garrison += 1
            continue
        if first_word(record, GARRISON_WORDS):
            garrison += 1
        elif first_word(record, STATIC_WORDS):
            static += 1
        else:
            unknown += 1

    total = garrison + static
    if total == 0:
        return fallback_layer(
            entry,
            ref,
            "whole community has no character record that matches a word list",
            include_tag=True,
        )
    if garrison and not static:
        return (
            "garrison",
            f"whole community: {garrison} garrison records, 0 static",
            False,
        )
    if static and not garrison:
        return (
            "static",
            f"whole community: {static} static records, 0 garrison",
            False,
        )
    if garrison != static:
        layer = "garrison" if garrison > static else "static"
    else:
        layer = "garrison" if first_word(normalize_ref(ref), GARRISON_WORDS) else "static"
    return (
        layer,
        f"whole community is mixed: {garrison} garrison / {static} static records; majority {layer}",
        True,
    )


def classify_entry(
    venue: dict[str, Any],
    kind: str,
    entry: dict[str, Any],
    catalogue: Catalogue,
    node: dict[str, Any] | None,
) -> tuple[str, str, bool, str]:
    """Return (layer, why, review, record summary)."""
    ref = entry.get("spawner") if kind == "community" else entry.get("reference")
    entry_name = entry.get("entry_name")
    records = catalogue.records(kind, ref)

    if entry_name not in (None, "None"):
        for record in records:
            for candidate in record.get("entries", []):
                if candidate.get("name") == entry_name:
                    layer, why, review = classify_record(
                        candidate.get("record") or "", entry, ref, node
                    )
                    return layer, why, review, candidate.get("record") or ""
        layer, why, review = fallback_layer(
            entry,
            ref,
            f"record unresolved for spawner '{normalize_ref(ref)}' entry '{entry_name}'",
        )
        return layer, why, review, ""

    entries = [candidate for record in records for candidate in record.get("entries", [])]
    if entries:
        layer, why, review = classify_whole(entries, entry, ref, node)
        shown = ", ".join(
            sorted(_short_record(candidate.get("record") or "") for candidate in entries)[:3]
        )
        summary = f"{len(entries)} entries: {shown}" + (" ..." if len(entries) > 3 else "")
        return layer, why, review, summary
    layer, why, review = fallback_layer(
        entry,
        ref,
        f"whole community '{normalize_ref(ref)}' has no resolvable records",
        include_tag=True,
    )
    return layer, why, review, ""


def _short_record(record: str) -> str:
    return record.split(".", 1)[-1] if "." in record else record


def insert_after(data: dict[str, Any], after: str, key: str, value: Any) -> dict[str, Any]:
    """Rebuild a mapping with one key inserted after `after` (keeps all other order)."""
    out: dict[str, Any] = {}
    inserted = False
    for existing_key, existing_value in data.items():
        out[existing_key] = existing_value
        if existing_key == after:
            out[key] = value
            inserted = True
    if not inserted:
        out[key] = value
    return out


# --------------------------------------------------------------------------
# commands
# --------------------------------------------------------------------------

def cmd_propose(args: argparse.Namespace) -> int:
    nodes = load_classification()
    catalogue = Catalogue(args.communities)
    specs, clean_slate = load_venue_specs()

    tagged_specs = 0
    added_layers = 0
    review_flags = 0
    inline_changed = False

    for spec in specs:
        venue = spec["data"]
        node_id = spec["node"]
        if not node_id:
            continue
        tagged_specs += 1
        node = nodes[node_id]
        had_node = venue.get("node") == node_id
        spec_layers = 0
        spec_review = 0
        venue = insert_after(venue, "code", "node", node_id)
        for kind, key in (("community", "communities"), ("spawn_set", "spawn_sets")):
            for entry in venue.get(key) or []:
                if "layer" in entry:
                    continue
                layer, _why, review, _record = classify_entry(
                    venue, kind, entry, catalogue, node
                )
                entry["layer"] = layer
                spec_layers += 1
                if review:
                    entry["layer_review"] = True
                    spec_review += 1
        if had_node and spec_layers == 0:
            continue
        added_layers += spec_layers
        review_flags += spec_review
        spec["data"] = venue
        if spec["source"] == "approved":
            write_json(spec["path"], venue)
        else:
            for index, inline in enumerate(clean_slate["venues"]):
                if inline["code"] == spec["code"]:
                    clean_slate["venues"][index] = venue
                    inline_changed = True
                    break

    if inline_changed:
        write_json(CLEAN_SLATE_PATH, clean_slate)

    print(
        f"propose: node specs={tagged_specs} layers_added={added_layers} "
        f"layer_review={review_flags} (catalogue: {args.communities})"
    )
    return 0


def cmd_report(args: argparse.Namespace) -> int:
    nodes = load_classification()
    catalogue = Catalogue(args.communities)
    specs, _clean_slate = load_venue_specs()

    by_node: dict[str, list[dict[str, Any]]] = defaultdict(list)
    totals = Counter()
    for spec in specs:
        node_id = spec["node"]
        if not node_id:
            continue
        venue = spec["data"]
        node = nodes[node_id]
        for kind, key in (("community", "communities"), ("spawn_set", "spawn_sets")):
            for entry in venue.get(key) or []:
                rule_layer, rule_why, rule_review, record = classify_entry(
                    venue, kind, entry, catalogue, node
                )
                if "layer" in entry:
                    layer = entry["layer"]
                    review = bool(entry.get("layer_review")) or rule_review
                    why = rule_why if layer == rule_layer else (
                        f"existing layer '{layer}' (rule says '{rule_layer}')"
                    )
                else:
                    layer, why, review = rule_layer, rule_why, rule_review
                if layer not in ("garrison", "static"):
                    layer = f"INVALID:{layer}"
                totals[layer] += 1
                if review:
                    totals["review"] += 1
                by_node[node_id].append(
                    {
                        "venue": spec["code"],
                        "spawner": entry.get("spawner") or entry.get("reference") or "",
                        "entry": entry.get("entry_name") or "None",
                        "record": record,
                        "layer": layer,
                        "why": why,
                        "review": "yes" if review else "",
                    }
                )

    report_path = args.report
    report_path.parent.mkdir(parents=True, exist_ok=True)
    lines: list[str] = [
        "# Garrison layer proposals",
        "",
        "Generated by `tools/garrison-layer.py report`. The rule is L2 of",
        "`docs/design/lead-decisions.md`; L8 adds robots, drones and mechs and L4",
        "adds lore bosses. Rows with a review flag are the review batches' work.",
        "",
        "## Totals",
        "",
        f"- nodes with a venue spec: {len(by_node)}",
        f"- garrison: {totals['garrison']}",
        f"- static: {totals['static']}",
        f"- review: {totals['review']}",
        "",
    ]
    for node_id in sorted(by_node, key=lambda nid: (nodes[nid].get("display_name") or nid)):
        node = nodes[node_id]
        rows = by_node[node_id]
        n_garrison = sum(1 for row in rows if row["layer"] == "garrison")
        n_static = sum(1 for row in rows if row["layer"] == "static")
        n_review = sum(1 for row in rows if row["review"])
        lines.append(f"## {node_id} — {node.get('display_name') or node_id}")
        lines.append("")
        lines.append(
            f"garrison {n_garrison} / static {n_static} / review {n_review}"
        )
        lines.append("")
        lines.append("| venue | spawner | entry | record | layer | why | review |")
        lines.append("| --- | --- | --- | --- | --- | --- | --- |")
        for row in rows:
            lines.append(
                "| {venue} | {spawner} | {entry} | {record} | {layer} | {why} | {review} |".format(
                    **{key: _md(value) for key, value in row.items()}
                )
            )
        lines.append("")
    report_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(
        f"report: {report_path} (nodes={len(by_node)} garrison={totals['garrison']} "
        f"static={totals['static']} review={totals['review']})"
    )
    return 0


def _md(value: Any) -> str:
    text = str(value)
    return text.replace("|", "\\|").replace("\n", " ")


def check_cast_people(
    nodes: dict[str, dict[str, Any]],
    errors: list[str],
    layers: Counter[str],
) -> tuple[int, int]:
    """Check the cast layer's node/layer tags (L10/L12).

    The same rules as a venue: a person at a node carries `node` and an
    explicit `layer`; a person off-node carries neither. Returns
    (entries, node_entries)."""
    cast = load_json(CAST_PATH)
    entries = 0
    node_entries = 0
    for group in ("world_hubs", "overhaul_actors"):
        for entry in cast.get(group) or []:
            entries += 1
            ident = entry.get("id")
            node = entry.get("node")
            layer = entry.get("layer")
            if node is not None and node not in nodes:
                errors.append(
                    f"cast {group} '{ident}': node '{node}' is not a node in classification.json"
                )
            if layer is not None and layer not in ("garrison", "static"):
                errors.append(f"cast {group} '{ident}': bad layer '{layer}'")
            if node is not None:
                node_entries += 1
                if layer is None:
                    errors.append(f"cast {group} '{ident}' at node '{node}' has no layer")
                elif layer in ("garrison", "static"):
                    layers[layer] += 1
            elif layer is not None:
                errors.append(
                    f"cast {group} '{ident}': non-node cast entry carries layer '{layer}'"
                )
    return entries, node_entries


def cmd_check(args: argparse.Namespace) -> int:
    nodes = load_classification()
    specs, _clean_slate = load_venue_specs()
    errors: list[str] = []
    node_specs = 0
    node_entries = 0
    other_entries = 0
    layers: Counter[str] = Counter()

    for spec in specs:
        code = spec["code"]
        venue = spec["data"]
        mapped_node = spec["node"]
        declared_node = venue.get("node")
        if declared_node is not None and declared_node not in nodes:
            errors.append(f"{code}: node '{declared_node}' is not a node in classification.json")
        if mapped_node and not declared_node:
            errors.append(f"{code}: belongs to node '{mapped_node}' but has no node field")
        if mapped_node and declared_node and declared_node != mapped_node:
            errors.append(
                f"{code}: node '{declared_node}' does not match its venue node '{mapped_node}'"
            )
        if declared_node:
            node_specs += 1
        for kind, key in (("community", "communities"), ("spawn_set", "spawn_sets")):
            for entry in venue.get(key) or []:
                if venue.get("node"):
                    node_entries += 1
                else:
                    other_entries += 1
                layer = entry.get("layer")
                if layer is not None and layer not in ("garrison", "static"):
                    errors.append(
                        f"{code}: {kind} '{entry.get('spawner') or entry.get('reference')}' "
                        f"entry '{entry.get('entry_name')}' has bad layer '{layer}'"
                    )
                if layer is not None:
                    layers[layer] += 1
                if venue.get("node"):
                    if layer is None:
                        errors.append(
                            f"{code}: {kind} '{entry.get('spawner') or entry.get('reference')}' "
                            f"entry '{entry.get('entry_name')}' at node has no layer"
                        )
                elif layer is not None:
                    errors.append(
                        f"{code}: non-node venue {kind} entry "
                        f"'{entry.get('spawner') or entry.get('reference')}' carries layer '{layer}'"
                    )

    cast_entries, cast_node_entries = check_cast_people(nodes, errors, layers)

    if errors:
        for error in errors:
            print(f"check: {error}")
        print(f"check FAILED: {len(errors)} problem(s)")
        return 1
    print(
        f"check passed: node specs={node_specs} node_entries={node_entries} "
        f"non_node_entries={other_entries} garrison={layers['garrison']} "
        f"static={layers['static']} cast_entries={cast_entries} "
        f"cast_node_entries={cast_node_entries}"
    )
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)

    propose = sub.add_parser("propose", help="add node and missing layer fields")
    propose.add_argument("--communities", type=Path, default=DEFAULT_COMMUNITIES)
    propose.set_defaults(func=cmd_propose)

    report = sub.add_parser("report", help="write the per-node proposal table")
    report.add_argument("--communities", type=Path, default=DEFAULT_COMMUNITIES)
    report.add_argument("--report", type=Path, default=REPORT_PATH)
    report.set_defaults(func=cmd_report)

    check = sub.add_parser("check", help="verify every node entry carries a valid layer")
    check.add_argument("--communities", type=Path, default=DEFAULT_COMMUNITIES)
    check.set_defaults(func=cmd_check)

    args = parser.parse_args()
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
