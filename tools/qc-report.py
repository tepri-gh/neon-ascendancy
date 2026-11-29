#!/usr/bin/env python3
"""Turn a guided QC session into a short report for the lead (L17).

Reads `qc.log` from the deployed NeonAscendancyQC mod folder (one JSON line per
verdict) and the newest native log, then writes
`~/.cache/neon-ascendancy/extracts/venues/qc-report.md`: verdicts and notes per
step, the garrison summary lines and `tools/sweep-check.py`'s garrison classes
for node steps, and the counts plus the problem list at the top.

Usage:
  tools/qc-report.py
  tools/qc-report.py --log path/to/qc.log --native-log path/to/neonascendancy-*.log
"""
from __future__ import annotations

import argparse
import importlib.util
import json
import re
import sys
from collections import Counter, OrderedDict
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CET = Path.home() / "Games" / "Cyberpunk 2077" / "bin/x64/plugins/cyber_engine_tweaks"
QC_DIR = CET / "mods" / "NeonAscendancyQC"
NATIVE_LOGS = Path.home() / "Games" / "Cyberpunk 2077" / "red4ext" / "logs"
CACHE = Path.home() / ".cache" / "neon-ascendancy/extracts/venues"
PLANS = ROOT / "tools/probes/qc/plans"
SWEEP_RULES = ROOT / "data/venues/sweep_rules.json"
# Loose on purpose: any summary line the runtime writes for a node, not only
# the StreamIn shape sweep-check parses.
GARRISON_TAG = re.compile(r"Garrison: node=(?P<node>\S+)")


def load_module(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def newest_native_log() -> Path | None:
    logs = sorted(NATIVE_LOGS.glob("neonascendancy-*.log"))
    return logs[-1] if logs else None


def read_verdicts(path: Path) -> list[dict]:
    entries = []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        try:
            row = json.loads(line)
        except json.JSONDecodeError:
            continue
        if isinstance(row, dict) and row.get("verdict") in ("ok", "problem", "skip"):
            entries.append(row)
    return entries


def latest_by_step(entries: list[dict]) -> "OrderedDict[tuple[str, str], dict]":
    latest: OrderedDict[tuple[str, str], dict] = OrderedDict()
    for row in entries:
        key = (str(row.get("plan", "")), str(row.get("step", "")))
        latest.pop(key, None)      # keep the newest verdict and its position
        latest[key] = row
    return latest


def plan_files(plans_dir: Path) -> "OrderedDict[str, dict]":
    index_path = plans_dir / "index.json"
    order: list[str] = []
    if index_path.exists():
        index = json.loads(index_path.read_text(encoding="utf-8"))
        order = [p["id"] for p in index.get("plans", []) if isinstance(p, dict) and p.get("id")]
    if not order:
        order = sorted(p.stem for p in plans_dir.glob("*.json") if p.name != "index.json")
    plans: OrderedDict[str, dict] = OrderedDict()
    for plan_id in order:
        path = plans_dir / f"{plan_id}.json"
        if path.exists():
            plans[plan_id] = json.loads(path.read_text(encoding="utf-8"))
    return plans


def garrison_lines(native_path: Path | None) -> dict[str, list[str]]:
    by_node: dict[str, list[str]] = {}
    if not native_path:
        return by_node
    text = native_path.read_text(encoding="utf-8", errors="replace")
    for line in text.splitlines():
        match = GARRISON_TAG.search(line)
        if match:
            by_node.setdefault(match["node"], []).append(line.strip())
    return by_node


def pool_stress_lines(native_path: Path | None) -> list[str]:
    """`Garrison.PoolStress:` lines from the L21 / C12 budget test."""
    if not native_path:
        return []
    text = native_path.read_text(encoding="utf-8", errors="replace")
    return [line.strip() for line in text.splitlines() if "Garrison.PoolStress:" in line]


def frame_text(frame: dict) -> str:
    parts = [f"avg {frame.get('avg_ms')} ms", f"max {frame.get('max_ms')} ms",
             f"{frame.get('slow_frames', 0)} frames under 30 fps", f"over {frame.get('seconds')} s"]
    if frame.get("live_max") is not None:
        parts.append(f"peak {frame['live_max']} garrison units")
    return ", ".join(parts)


def garrison_classes(native_path: Path | None) -> dict[str, list[tuple[str, dict]]]:
    by_node: dict[str, list[tuple[str, dict]]] = {}
    if not native_path:
        return by_node
    sweep = load_module("sweep_check", ROOT / "tools/sweep-check.py")
    runtime = json.loads(SWEEP_RULES.read_text(encoding="utf-8"))["garrison_runtime"]
    for kind, node, evidence, _route in sweep.garrison_violations(
            [native_path], runtime["min_spawn_share"], runtime["min_workspot_share"]):
        by_node.setdefault(node, []).append((kind, evidence))
    return by_node


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--log", type=Path, default=QC_DIR / "qc.log")
    ap.add_argument("--native-log", type=Path, action="append",
                    help="native plugin log(s) to read garrison summaries from (default: the newest)")
    ap.add_argument("--plans-dir", type=Path, default=PLANS)
    ap.add_argument("--out", type=Path, default=CACHE / "qc-report.md")
    args = ap.parse_args()

    if not args.log.exists():
        print(f"no qc.log at {args.log}; play a QC session first", file=sys.stderr)
        return 1
    native_path = args.native_log[0] if args.native_log else newest_native_log()
    entries = read_verdicts(args.log)
    latest = latest_by_step(entries)
    plans = plan_files(args.plans_dir)
    lines_by_node = garrison_lines(native_path)
    classes_by_node = garrison_classes(native_path)

    counts = Counter(row["verdict"] for row in latest.values())
    judged = len(latest)
    problems = [row for row in latest.values() if row["verdict"] == "problem"]

    out = ["# QC report", ""]
    out += [f"- Generated: {datetime.now():%Y-%m-%d %H:%M}"]
    out += [f"- Log: `{args.log}`"]
    out += [f"- Native log: `{native_path}`" if native_path else "- Native log: none found"]
    out += [f"- Verdicts: {judged} (ok {counts['ok']}, problem {counts['problem']}, skip {counts['skip']})"]
    known_steps = {pid: [s.get("id") for s in p.get("steps", [])] for pid, p in plans.items()}
    total_steps = sum(len(v) for v in known_steps.values())
    out += [f"- Steps judged: {judged} of {total_steps} across {len(plans)} plans"]
    out += [""]

    stress = pool_stress_lines(native_path)
    framed = [row for row in latest.values() if isinstance(row.get("frame"), dict)]
    if stress or framed:
        out += ["## Unit budget and frame time (L21)", ""]
        for line in stress[-4:]:
            out.append(f"- `{line}`")
        if framed:
            worst = sorted(framed, key=lambda r: r["frame"].get("max_ms") or 0, reverse=True)[:5]
            out.append("- slowest steps by max frame time:")
            for row in worst:
                out.append(f"  - `{row.get('step')}`: {frame_text(row['frame'])}")
        out += [""]

    out += ["## Problems", ""]
    if problems:
        for row in problems:
            note = row.get("note") or "(no note)"
            out.append(f"- **{row.get('plan')} / {row.get('step')}** — {note}")
    else:
        out.append("- none")
    out += [""]

    out += ["## Plans", ""]
    seen_keys: set[tuple[str, str]] = set()
    for plan_id, plan_spec in plans.items():
        rows = [(key, row) for key, row in latest.items() if key[0] == plan_id]
        if not rows:
            continue
        step_ids = known_steps.get(plan_id, [])
        out += [f"### {plan_id} — {plan_spec.get('title', plan_id)} ({len(rows)} of {len(step_ids)} judged)", ""]
        by_step = {key[1]: row for key, row in rows}
        for position, step in enumerate(plan_spec.get("steps", []), 1):
            step_id = step.get("id")
            row = by_step.get(step_id)
            if not row:
                continue
            seen_keys.add((plan_id, step_id))
            out += [f"**{position}. {step.get('title', step_id)}** (`{step_id}`) — {row['verdict']}"]
            if row.get("time"):
                out.append(f"- time: {row['time']}")
            if row.get("note"):
                out.append(f"- note: {row['note']}")
            result = row.get("result")
            if isinstance(result, dict) and result.get("status"):
                out.append(f"- status: {result['status']}")
            if isinstance(row.get("frame"), dict):
                out.append(f"- frame: {frame_text(row['frame'])}")
            node = row.get("node")
            if node:
                node_lines = lines_by_node.get(str(node), [])
                if node_lines:
                    out.append("- garrison:")
                    for line in node_lines[-6:]:
                        out.append(f"  - `{line}`")
                for kind, evidence in classes_by_node.get(str(node), []):
                    out.append(f"- class `{kind}`: `{json.dumps(evidence, ensure_ascii=False)}`")
            out += [""]
        missing = [sid for sid in step_ids if sid not in by_step]
        if missing:
            shown = ", ".join(f"`{sid}`" for sid in missing[:12])
            more = f" (+{len(missing) - 12} more)" if len(missing) > 12 else ""
            out += [f"No verdict: {shown}{more}", ""]

    other = [(key, row) for key, row in latest.items() if key not in seen_keys]
    if other:
        out += ["## Other verdicts", ""]
        for key, row in other:
            out.append(f"- `{key[0]}` / `{key[1]}` — {row['verdict']}"
                       + (f": {row.get('note')}" if row.get("note") else ""))
        out += [""]

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text("\n".join(out).rstrip() + "\n", encoding="utf-8")
    print(f"{judged} verdict(s), {counts['problem']} problem(s) -> {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
