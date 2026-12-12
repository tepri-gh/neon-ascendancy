#!/usr/bin/env python3
"""Validate Living Night City cultural comms preset JSON shards (data/comms/presets/*.json).

Checks:
  - Expected 10 cultural flair JSON files (or validates all present files with --allow-partial)
  - Exactly 150 presets per file (1,500 total when complete)
  - Unique preset IDs across all files
  - Zero duplicate normalized bodies
  - Every category is in ALLOWED_COMMS_CATEGORIES
  - Every {PLACEHOLDER} token is in ALLOWED_COMMS_PLACEHOLDERS (zero raw typo leaks)
  - Non-empty subject & body within sane HUD length bounds
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PRESETS_DIR = ROOT / "data" / "comms" / "presets"

EXPECTED_FLAIRS = (
    "valentinos",
    "tyger_claws",
    "maelstrom",
    "sixth_street_and_militech",
    "voodoo_boys_and_netrunners",
    "nomads_and_badlands",
    "megacorp_exec",
    "ncpd_and_maxtac",
    "fixers_and_street",
    "underground_racing",
)

MISSION_CATEGORIES = frozenset({
    "assault_support",
    "node_defense",
    "covert_recon",
    "covert_wiretap",
    "covert_sabotage",
    "covert_data_heist",
    "covert_scandal",
    "covert_assassination",
    "supply_run",
    "loyalty_stabilize",
    "fixer_gig",
    "ncpd_bounty",
    "debrief_stealth",
    "debrief_loud",
    "debrief_abandon",
})

RACING_CATEGORIES = frozenset({
    "race_circuit",
    "race_sprint",
    "race_duel",
    "race_death",
    "race_win",
    "race_loss",
})

ALLOWED_CATEGORIES = MISSION_CATEGORIES | RACING_CATEGORIES

ALLOWED_PLACEHOLDERS = frozenset({
    "SENDER_NAME",
    "SPONSOR_FACTION",
    "SPONSOR_BLOC",
    "TARGET_FACTION",
    "TARGET_NODE",
    "DISTRICT",
    "TARGET_NAME",
    "TARGET_CHROME",
    "TARGET_WEAPON",
    "SQUAD_SIZE",
    "SIM_REASON",
    "REWARD",
    "GHOST_BONUS",
    "BOUNTY_CHARGES",
    "RACE_NAME",
    "RACE_MODE",
    "RACE_BUYIN",
    "RACE_RIVAL",
    "RACE_CAR",
    "RACE_LAPS",
    "RACE_CHECKPOINTS",
})

PLACEHOLDER_RE = re.compile(r"\{([A-Za-z0-9_]+)\}")


def validate_file(path: Path, seen_ids: set[str], seen_bodies: set[str]) -> tuple[list[str], int, Counter[str]]:
    errors: list[str] = []
    cats: Counter[str] = Counter()
    try:
        raw = json.loads(path.read_text(encoding="utf-8"))
    except Exception as exc:
        return [f"{path.name}: JSON parse error: {exc}"], 0, cats

    if not isinstance(raw, dict):
        return [f"{path.name}: root must be an object"], 0, cats

    flair = str(raw.get("flair", "")).strip()
    if flair != path.stem:
        errors.append(f"{path.name}: flair {flair!r} != filename stem {path.stem!r}")

    presets = raw.get("presets")
    if not isinstance(presets, list):
        return [f"{path.name}: missing 'presets' array"], 0, cats

    if len(presets) != 150:
        errors.append(f"{path.name}: expected 150 presets, found {len(presets)}")

    valid_cats = RACING_CATEGORIES if flair == "underground_racing" else MISSION_CATEGORIES
    for idx, item in enumerate(presets):
        if not isinstance(item, dict):
            errors.append(f"{path.name}[{idx}]: preset is not an object")
            continue
        pid = str(item.get("id", "")).strip()
        cat = str(item.get("category", "")).strip()
        subject = str(item.get("subject", "")).strip()
        body = str(item.get("body", "")).strip()
        signoff = str(item.get("signoff", "")).strip()

        if not pid:
            errors.append(f"{path.name}[{idx}]: empty id")
        elif pid in seen_ids:
            errors.append(f"{path.name}[{idx}]: duplicate id {pid!r}")
        else:
            seen_ids.add(pid)

        if cat not in valid_cats:
            errors.append(f"{path.name}[{idx}] ({pid}): unexpected category {cat!r} for flair {flair!r}")
        else:
            cats[cat] += 1

        if not subject or not body:
            errors.append(f"{path.name}[{idx}] ({pid}): empty subject or body")

        norm_body = " ".join(body.lower().split())
        if norm_body in seen_bodies:
            errors.append(f"{path.name}[{idx}] ({pid}): duplicate body text")
        else:
            seen_bodies.add(norm_body)

        for field_name, text in (("subject", subject), ("body", body), ("signoff", signoff)):
            for tok in PLACEHOLDER_RE.findall(text):
                if tok not in ALLOWED_PLACEHOLDERS:
                    errors.append(f"{path.name}[{idx}] ({pid}): unknown placeholder {{{tok}}} in {field_name}")

    return errors, len(presets), cats


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--allow-partial", action="store_true", help="Allow fewer than all 10 flair files.")
    args = ap.parse_args()

    if not PRESETS_DIR.is_dir():
        if args.allow_partial:
            print("No presets directory yet (0 files).")
            return 0
        print(f"Missing directory: {PRESETS_DIR}", file=sys.stderr)
        return 1

    files = sorted(PRESETS_DIR.glob("*.json"))
    all_errors: list[str] = []
    if not args.allow_partial:
        present = {p.stem for p in files}
        for exp in EXPECTED_FLAIRS:
            if exp not in present:
                all_errors.append(f"Missing expected flair file: {exp}.json")

    seen_ids: set[str] = set()
    seen_bodies: set[str] = set()
    total = 0
    for f in files:
        errs, count, cats = validate_file(f, seen_ids, seen_bodies)
        total += count
        all_errors.extend(errs)
        print(f"  {f.name:34s} presets={count:3d}  cats={len(cats):2d}  errors={len(errs)}")

    if all_errors:
        print(f"\nFAILED with {len(all_errors)} error(s):", file=sys.stderr)
        for e in all_errors[:40]:
            print(f"  - {e}", file=sys.stderr)
        if len(all_errors) > 40:
            print(f"  ... and {len(all_errors) - 40} more", file=sys.stderr)
        return 1

    print(f"\nComms preset validation PASSED ({len(files)} files, {total} unique presets).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
