# Phase 0 Dev-Only In-Game Probes

`neon_probe.lua` is a small, **dev-only** Cyber Engine Tweaks (CET) helper for
running the Step 0.1 campaign-sanitizer and Step 0.2/0.5 empirical checks
documented in [`docs/research/campaign-sanitizer.md`](../../docs/research/campaign-sanitizer.md).

It is **not** part of the shipping mod.

## Setup

```bash
tools/install-dev-cet.sh
```

This installs pinned CET (`tools/lib/versions.sh`) and copies `neon_probe.lua`
to `<game>/bin/x64/plugins/cyber_engine_tweaks/mods/NeonAscendancyProbe/init.lua`.

## Usage in-game (always test on a save copy)

Open the CET overlay console and run:

```lua
p = GetMod("NeonAscendancyProbe")
p.help()
```

Follow the 10-minute verification matrix in
[`docs/research/campaign-sanitizer.md`](../../docs/research/campaign-sanitizer.md) (§6.11):
`p.snapshot()`, `p.classify()`, `p.unlock_minimal()`, `p.unlock_act2()`,
`p.audit_quests()`, `p.suppress_quests()`, `p.audit_mappins()`,
`p.audit_johnny()`, `p.test_johnny_off()`, `p.audit_dialog()`, `p.watch_calls()`.

## Look-at logger (on-site identification)

Bind **Neon: log look-at** (and optionally **Neon: log player position**) in the
CET overlay → Bindings. Look at a door, device, NPC or object and press the key.
The line (`LOOKAT class=… id=… app=… pos=… player=… ps=… open=/locked=/…`, plus
`record=`/`affiliation=` for NPCs) goes to the CET console and
`…/mods/NeonAscendancyProbe/lookat.log` (flushed per line). `LOOKAT nothing` means the
target is static world geometry (a baked mesh), not an entity. After editing this
file, reinstall with `tools/install-dev-cet.sh` or copy it to the mod's
`init.lua`, then use CET's "Reload All Mods".

## Noclip

Bind **Neon: noclip toggle** in CET Bindings. While noclip is on, your normal
movement keys drive it: forward/back/strafe follow the camera, Jump goes up,
Crouch goes down, hold Sprint (Shift) for fast. Collision and gravity are
ignored (the player is teleported each frame). Toggle off to land.

## Dev tour and playtest notes

See `docs/venue-playbook.md` section 7. Deploy the probe and its generated
stop list with `tools/deploy-probe.sh`. Bind "Neon: tour start/resume",
"Neon: tour skip stop", "Neon: tour stop" and "Neon: playtest note" in the
CET overlay's Bindings. Output: `tour.log` and `notes.log` in this mod's
folder; `tools/venue-tour-report.py` turns them into a report.

## Guided QC window (L17)

`tools/deploy-probe.sh` also installs the **NeonAscendancyQC** mod (`qc/`) and
its generated plans (`qc/plans/`). It draws one window, "Neon QC": a step title,
one short explanation, one big primary button, then `Looks right` / `Problem` /
`Skip`. A verdict appends one JSON line to `qc.log` and advances; `Problem`
asks for a one-line note first. `< Back`, the plan picker and the `Dev tools`
checkbox sit at the bottom.

- `tools/qc-plan.py` writes the plans (`watson-garrison` = the C8 boss seat test
  plus the enabled Watson nodes in walking order; `access` = the access tour).
  `--check` compares without writing. Rerun it after changing the node switch,
  `node_anchors.json` or `access_stops.json`.
- The other dev windows (tour, checklist, playtest note, spike, garrison pilot,
  faction lineup) stay hidden until `Dev tools` is ticked. The playtest-note
  hotkey still stamps a note while hidden.
- `qc_state.json` (in the mod folder) resumes the current plan and step after a
  crash or restart and keeps each plan's own progress. `qc.log` holds the
  verdicts; `tools/qc-report.py` turns it plus the newest native log into
  `~/.cache/neon-ascendancy/extracts/venues/qc-report.md`.
- The probe's `p.snapshot(radius, center)` returns a tour stop's NPC, device and
  quest-object data without writing it; the QC window records it under a node
  step's verdict (radius = the node area's radius). `p.snapshot()` with no
  arguments still prints the era facts.
- Every verdict also logs `frame`: frame time (average, worst, frames under
  30 fps) and the peak live garrison count, sampled from the step's button
  press (L21 profiling). A `system_call` action with `poll` shows that status
  method's answer every second (the 96-NPC pool test uses `GetStressTestStatus`,
  the 96-NPC plugin-spawner test uses `GetStubStressStatus`, the kill test uses
  `GetKillTestStatus` and the save/load check uses `GetReloadCheckStatus`; the
  sweep report lists the `Garrison.PoolStress`, `Garrison.StubStress`,
  `Garrison.KillTest` and `Garrison.ReloadCheck` lines).
- **Kill test:** kills one live guard, forces a node restream, and reports
  whether the same entity id stayed dead (`same_id_alive=false`) and how the
  live count changed. **Save/load check:** save, load that save, then press the
  button; it reports live plugin entities, each streamed node's spawned count
  and any duplicate slot or entity (L25.2).
- **Unattended Auto-Sweep:** click **`Auto-Sweep (from step 1)`** or
  **`Auto-Sweep (from here)`** in Neon QC (or bind `Neon: QC auto-sweep start/stop`)
  and close the CET overlay. The runner enables god mode + invisibility, teleports
  through every step automatically (~12 s settle per node, capturing 5 s mid-settle
  and 12 s final snapshots), pauses automatically whenever the overlay is opened,
  and logs results to `qc.log`. Run `python3 tools/qc-sweep-report.py` afterward
  for a 10-gate automated pass/fail report (`~/.cache/neon-ascendancy/extracts/venues/qc-sweep-report.md`).
