# Garrison spike runbook

This is a development experiment, not a gameplay feature. Save first. The lead
installs the scripts and tweak with `tools/deploy.sh` and the CET panel with
`tools/deploy-probe.sh`, with the game closed. Start the game normally; open
CET's overlay and the Neon Ascendancy Garrison Spike window.

Outside the H10 lobby, stand in open space and press **Q1 Spawn** once. Wait
15 seconds for both requests. Press **Q2 PowerLevel** and wait one second.
Press **Q5 Name**, scan the first spawned unit and record whether its scanner
shows `NA Spike Boss (Lieutenant)`. Press **Q3 AI** and watch the three-point
patrol, then the fight (up to 60 seconds after the patrol ends). Workspot is
reported UNKNOWN because no reference was selected. Attitudes are logged as
numeric EAIAttitude values. Avoid repeating a test before it finishes.

At the working H10 lobby lift, stand by the door, press **Q4 Lift capture**,
and read the logged lift, active floor and floor count. Set **Call cab to
floor** to the floor you stand on (the panel defaults it to the active floor)
and **Ride to floor** to another one (default active + 1), then press **Lift
board & ride**. The spike spawns four units 2 m behind you, calls the cab and
waits (up to 30 s) until it has stopped at your floor, sends the units into
the cab, logs how many are inside after 8 s (`boarded=`), rides to the target
floor, waits until the cab stops there, and logs each unit's height change.
PASS needs three of the four to have moved more than 2.5 m. A `cab not at
floor` FAIL means the floor index is wrong for this lift or the cab never
answered. The four lift units are tracked separately from Q1's units. Allow
about a minute for the result.

Press **Cleanup** after all checks. The count is despawn requests, not proof
that the entities disappeared. Inspect them in game. Do not start another test
until the previous one finishes; cleanup does not cancel scheduled callbacks.

Lines beginning `GarrisonSpike: Q<n>` use PASS for a measured condition, FAIL
for a measured failure or missing spawn completion, and UNKNOWN for observations
or unavailable evidence. Q5 is always UNKNOWN until visually checked. The last
10 lines appear in the panel and are appended to `spike.log` in the
`NeonAscendancySpike` CET mod folder. Send that file and the scanner
observation back to the lead. The native plugin log also receives the lines.

## Verification results (2026-11-28)

Verified in-game on Clean Slate at H10 (`spike.log` + live visual inspection):

- **Q1 — Spawn (`PreventionSpawnSystem.RequestUnitSpawn`):** **PASS.** Both a
  custom TweakXL record (`NeonAscendancy.GarrisonSpikeGuard`) and a vanilla gang
  record (`Character.maelstrom_fast_franged2_pulsar_ma_rare`) spawned cleanly
  with `wanted=0` and `crowd=true`.
  - **Despawn caveat:** `PreventionSpawnSystem.RequestDespawn(entityID)` did
    **not** visually despawn units while standing in front of the player (it
    uses deferred off-screen/distance despawn). Garrison unstreaming must
    account for deferred despawn (or use an explicit native/off-screen despawn
    path when immediate cleanup is required).
- **Q2 — De-scaling (`StatsSystem` `PowerLevel`):** **PASS.** Overrode spawned
  unit `PowerLevel` cleanly from `1.0` to `14.0`.
- **Q3 — AI Patrol & Combat:** **PASS.** Spawned units held neutral attitude to
  V (`attitudes to V=1,1`), pathed the three-point triangle (`Q3 PASS patrol
  reached three points`), and fought each other with live damage
  (`health 163.0 -> 79.1`, `156.0 -> 30.7`).
- **Q4 — Lift Boarding & Ride:** **PASS visually, with two implementation
  requirements.** Using 0-based floor indices (`0 -> 1` on the 2-floor H10
  atrium lift), `boarded=3 of 4` walked into the cab and rode up between floors.
  1. **Boarding gate required:** a fixed 8 s boarding timer closed the doors
     while stragglers were still entering around existing NPCs in the cab. Real
     assault lift dispatch must poll until all assigned squad members are inside
     the cab (with cab-capacity batching / wave splitting + straggler retry).
  2. **Z-height arrival check required:** `LiftDevicePS.GetActiveFloor()`
     flipped to the target floor before the doors closed and the cab finished
     traveling, causing the spike's `CabAt()` check to measure height early
     (`dz=0.32m`). Real code must wait for actual cab/unit Z arrival.
- **Q5 — Boss Scanner Name (`CompileScannerChunks`):** **PASS.** `hookFired=true`
  logged and the Kiroshi scanner visually displayed `NA Spike Boss (Lieutenant)`.
