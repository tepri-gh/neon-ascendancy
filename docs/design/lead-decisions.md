# Lead decisions log

Status: **live log** (lead agent, from 2026-11-28). The owner handed the venue
and garrison-integration process to the lead agent. The lead makes the calls,
records each one here with its reason, and keeps working. The owner reads this
log when convenient and overrides any entry by editing it. An override wins and
the lead applies it.

Companion specs: [`venue-node-policy.md`](venue-node-policy.md) (the rules),
[`node-garrison-and-assault.md`](node-garrison-and-assault.md) (the garrison
spec), [`owner-decisions.md`](owner-decisions.md) (earlier owner calls).

## How decisions are made

- **Generic rules** (anything that applies to more than one venue, or changes a
  data format, a tool or a policy) are the lead's call. They go in section 2.
- **Venue-specific calls** are made by the agent working that venue, within the
  policy. The agent records the call in the entry's `why` field and in its
  batch report. The lead does not re-log them here.
- **A subagent that wants a new generic rule** does not apply it. It writes the
  proposal under "Generic rule proposals" in its batch report. The lead
  decides, logs the decision here, and applies it everywhere.
- **The design docs stay the source of truth.** A decision here that changes a
  rule is also written into the doc that owns the rule, with a link back.

## 1. Open items for others

### Contracts and questions for the garrison agent

The garrison agent owns `native/`, `src/r6/scripts/NeonAscendancy/Garrison/`,
`data/garrison/`, `data/schema/`, `tools/build-world-db.py` and
`tools/generate-garrison-tweaks.py`. The venue pipeline owns the venue data and
`tools/build-clean-slate.py`.

- **C1. `pilot_nodes.json` is the venue pipeline's (owner, 2026-11-28).** The
  four pilot nodes were test picks. The lead owns which nodes are enabled and
  the `mode`; the garrison agent owns the file's format and the runtime that
  reads it.
  - **Settled (owner + garrison, 2026-11-28):** Accepted.
- **C2. Lore bosses.** `classification.json` gains `boss.record` (a `Character.*`
  record) for each lore boss (L4). Please compile it into `garrison_nodes` as the
  `lore_boss_record_id` that `GarrisonSpec` already has, and use the lore name
  as the scanner name when `boss.record` is absent.
  - **Settled (owner + garrison, 2026-11-28):** Accepted. Lore bosses — including
    the non-combat records (Yorinobu, Brick, Sheriff Jones, Susie Q, Brigitte,
    Slider) — must retain their vanilla lore visual appearance while receiving
    leader-grade combat capabilities/stats via TweakXL combat wrappers. Once a
    lore boss dies, dynamic generation takes over for their successor.
- **C3. A per-node spawn summary line for the sweep.** So the owner can QC in
  play rather than by tour, please log one grep-able line per node stream-in
  and per stream-out, e.g.
  `Garrison: node=<id> spawned=<n>/<planned> failed=<n> fell=<n> stuck=<n>`,
  where `fell` is a unit whose z dropped more than 4 m below its post within
  10 s of spawning and `stuck` is a patrol unit that has not reached its next
  point in 30 s. `tools/sweep-check.py` will read it (L6).
  - **Settled (owner + garrison, 2026-11-28):** Accepted. Emit one grep-able
    summary line per node stream-in (after the 10 s fall / 30 s patrol check
    window) and on stream-out, including `stuck_routes=<csv>` (C7).
- **C4. Deferred despawn.** The spike found that `RequestDespawn` waits until
  the unit is off screen. Does a node that streams back in before the old units
  are gone spawn a second garrison? If the runtime already guards this, say how
  and the lead will add a sweep check for it.
  - **Settled (owner + garrison, 2026-11-28):** Add an explicit per-node
    `retiringUnits` guard in `GarrisonSystem` so a node re-entering range while
    old `RequestDespawn` entities still exist either reclaims live retiring
    units or skips re-spawning that slot until `FindEntityByID` returns null.
- **C5. Anchor confidence.** Do you place `generated` posts last, after
  `vanilla` and `derived` ones? The deficit fill (L5) adds `generated` posts.
  - **Settled (owner + garrison, 2026-11-28):** Yes — sort posts by confidence
    (`vanilla` -> `derived` -> `generated`) in `build-world-db.py` / `garrison.cpp`
    so deficit-fill generated posts are used last.
- **C6. Robots in faction rosters.** Corp nodes lose their vanilla drones and
  mechs once enabled (L8). Do the faction templates have, or plan, drone and
  mech roles for the corps that field them (Arasaka, Militech, Kang Tao)?
  - **Settled (owner + garrison, 2026-11-28):** Split robotics into a dedicated
    **5th faction tech category (`robotics`)** alongside `weapons`, `cyberware`,
    `vehicles`, and `drugs`:
    - **Tier 1:** No drones/mechs (default for most factions)
    - **Tier 2:** Non-combat / recon drones (`Bombus` / surveillance)
    - **Tier 3:** Combat drones (`Wyvern` / `Griffin`)
    - **Tier 4:** Standard Mechs (`Minotaur`) + heavy combat drones
    - **Tier 5:** Elite/Prototype Mechs + Heavy `Octant` Gunships + Autonomous
      Combat Androids (zero manpower cost, hardened ICE/quickhack resistance)
    - **Faction-exclusive `"special"` tech tree:** Power armor / exoskeletons
      and other faction-signature unlocks live in a separate faction-exclusive
      `"special"` tech tree where every special starts unresearched. Every
      faction gets equivalently powerful special tech, and the player's own
      founded corp/gang also gets access to its own special tech.
- **C7. Several patrol routes per node.** L9 gives a node one route per three
  patrol units, each with an id. Please assign patrol units across a node's
  routes and put the route id in the C3 `stuck` count, so the sweep can name
  the route that fails.
  - **Settled (owner + garrison, 2026-11-28):** Accepted. Compile `route_id`,
    `kind`, `mode`, and `confidence` into `world.db`, assign patrol units
    round-robin across routes (`vanilla` -> `authored` -> `generated`), and
    include failing `route_id`s in C3's `stuck_routes=<csv>`.
- **C8. Node people (L12, L14).** Please build the person model L12 and L14
  describe, with L14's states and seat rule:
  seed one row per lore person from `classification.json` `boss` objects (and
  later faction cast); keep `alive` and `node` per playthrough; resolve each
  node's boss with the L12 rule as a pure function in `native/lib/sim`; apply
  the death and capture rules; seat the boss on `boss_seat`, using its
  `spot_ref` workspot when present. The spike never tested
  `AIUseWorkspotCommand` on a spawned unit (Q3's workspot step was optional),
  so please verify it first. If it fails, tell the lead: the fallback is L12's
  fact-gated vanilla spawn, which the venue pipeline would build.
  - **Settled (owner + garrison, 2026-11-28):** Accepted. Build the pure C++20
    `PersonLedger` (L12 + L14 state machine) and verify `AIUseWorkspotCommand` on
    a `PreventionSpawnSystem`-spawned boss in-game before deciding workspots vs.
    the L12 fact-gated fallback.
- **C9. Security devices on capture.** Nodes keep vanilla turrets and cameras
  as devices (the q104 power plant, the q103 mine, the Wraith landfill, the
  Badlands `sts_bls_ina_02` front turrets). After a capture they still belong
  to the old owner's security system and would fire on the new garrison. Does
  the garrison set their attitude, or their security system's, to the
  controller on spawn and on a flip? If not, the venue pipeline can power
  them off at nodes; say which you prefer.
  - **Settled (owner + garrison, 2026-11-28):** Garrison runtime re-aligns
    nearby security devices (`SensorDevice` turrets/cameras and owning
    `SecuritySystemControllerPS`) via `AttitudeAgent` on stream-in and capture
    flip so they stay active, hackable, and loyal to the new owner (do not
    power them off statically).
- **C10. More than one node streamed at once.** `GarrisonSystem` streams one
  active node (in at 140 m, out at 200 m). Once a district is enabled, a node's
  static security is gone, so a second node within range of the first would
  stand empty until V is 200 m from the first. Kabuki and Northside have
  nodes 100-300 m apart. Please stream every enabled node within range, with
  a unit budget (furthest node's patrols first to go when over budget). The
  Watson rollout waits for this (L7).
  - **Settled (owner + garrison, 2026-11-28):** Accepted and prioritized first
    to unblock Watson rollout (stream all enabled nodes within `140 m`, stream
    out past `200 m`, global soft cap ~48 units shedding furthest node's patrols
    -> guards first while keeping bosses/core posts).

- **C11. First Watson QC findings for the runtime (2026-11-28).**
  - **Scavengers spawn nothing.** `hustle_wat_lch_01` (faction 7) logged
    `spawned=0/8 failed=8` on stream-in; every unit failed. Lizzie's first
    stream-in failed 7 of 32 (`spawned=25/32 failed=7`); later stream-ins got
    32/32. Please find which records or roles fail.
  - **Units should use their spot, not stand on it** (owner: "NPCs just
    standing around... near a seat... it shouldn't feel this static"). L18
    gives each post the vanilla workspot's NodeRef (`spot_ref`) and a
    `spot_kind`, plus `off_duty` posts (sit, lean, bar, smoke, terminal).
    Please put a unit on a post with a `spot_ref` into that workspot
    (`AIUseWorkspotCommand`, as C8 seats the boss), and fill a share of each
    node's non-patrol units onto `off_duty` posts. A post with no `spot_ref`
    stays a standing post.
  - Lizzie's route `r3` reported stuck units; L18 regenerates the routes.
  - **Resolved (garrison, 2026-11-28):**
    - **Spawn failures root cause & fix:** Scavenger TweakXL records are valid
      (`hustle_wat_lch_01` spawned `8/8` cleanly in the earlier `18:12` run).
      The `0/8` failure at `20:32:17` happened because V teleported directly
      out of Lizzie's (`32/32` live `PreventionSpawnSystem` units still
      draining deferred despawns into the ~32-unit engine pool) and the
      spawner immediately fired all 8 requests without checking pool headroom
      or retrying transient post-teleport failures (same cause as Lizzie's
      initial `25/32`). Fixed in `GarrisonSystem.reds`: checks
      `GetNumberOfSpawnedPreventionUnits() + pending < 32` before issuing
      batches, adds an automatic retry queue (up to 5 attempts, 4 s backoff),
      and logs exact `Garrison.SpawnFail` diagnostics (`rec`, `slot`,
      `prevUnits`, `freeArea`) on every failure.
    - **L18 workspots & `off_duty` posts:** Compiled `duty` (`on`/`off`) and
      `spot_ref` into `world.db` (`garrison_node_posts`). `PlanGarrisonPlacement`
      now fills a node-type-scaled share of non-patrol rank-and-file posts onto
      `off_duty` posts (55% economy/meeting, 40% tech/espionage, 25% military)
      while keeping specialists/boss-guards on `on_duty` posts and honoring C5
      confidence order. `GarrisonSystem.reds` seats every boss and post unit
      with a resolved `spot_ref` via `AIUseWorkspotCommand` (with 1-tick retry
      if `!IsActorInWorkspot`) and appends `workspots=<in>/<assigned>` to the
      C3 summary line.

- **C12. One unit budget, matching the engine's pool (2026-11-28).** C11 found
  a ~32-unit `PreventionSpawnSystem` pool and gates spawns on it, while C10's
  global budget sheds only past 48. The effective cap is then 32, and a
  `very_large` node (Lizzie's plans 32) takes the whole pool, so a nearby node
  (Jig-Jig Street, the No-Tell) gets nothing while V is there. Please:
  apply L19's budget (32 normal, 40 in an assault, 60 hard ceiling per
  area) as the one number C10 sheds against. Measuring is still useful but
  no longer blocks: the 32 in `HasEngineSpawnHeadroom()` is a
  hard-coded guess: `GetNumberOfSpawnedPreventionUnits()` is native and the
  scripts show no limit. Measure it with a stress method the QC window can
  call as one plan step (spawn in batches of 4 at one spot until a request
  fails or 80 are live; log the live count at the first failure), then use
  that number; make it the one budget C10 sheds against; and stream a
  `very_large` node by zone (spec §1: "zones its garrison by floor/wing"):
  the floor or wing V is on, and its neighbours, at full strength, the rest
  as posts only or not at all, so two nodes can be live at once.
  - **Resolved (garrison, 2026-11-29; superseded in part by C13 / L20-L21):**
    - Unified both `HasEngineSpawnHeadroom()` and `EnforceGlobalUnitBudget()`
      onto a single source of truth `GetLiveUnitCeiling() -> 64` (L21).
    - Added QC-callable pool stress methods on `NeonAscendancy_GarrisonSystem`:
      `StartSpawnPoolStressTest()`, `StopSpawnPoolStressTest()`, and
      `GetStressTestStatus()` (spawns batches of 4 near V up to 80 or first
      failure, logs `Garrison.PoolStress: done live=<n> prevUnits=<m> firstFailAt=<n|none> target=80`,
      and cleans up automatically).
    - Zoned streaming of `very_large` nodes dropped per C13 (unneeded at 24).

- **C13. Fixed garrison sizes and the 48 budget (owner, 2026-11-29; L20).**
  Please change the size table in `native/lib/sim/garrison.cpp` to the fixed
  headcounts (`small` 6, `medium` 12, `large` 18, `very_large` 24, with the
  role mix in spec §1), set the live budget per L21: 48 for one engagement,
  64 in all around V when neighbouring nodes overlap (raise the 32 in
  `HasEngineSpawnHeadroom()` and C10's 48 to 64), and cap an
  assault force at 24 so a full assault on a `very_large` node fits (24
  against 24). Zoned streaming of `very_large` nodes (C12) is no longer needed
  for the budget; drop it unless you want it for performance.
  - **Resolved (garrison, 2026-11-29):**
    - Updated `BoundsForSize()` and `ResolveBossTier()` in
      `native/lib/sim/garrison.cpp` to exact fixed headcounts (`small` 6,
      `medium` 12, `large` 18, `very_large` 24 with 1 HQ Boss + 1 Sub-Lt) and
      spec §1 role-mix ranges.
    - Updated `DefaultAssaultSquadSize()` (6 / 12 / 18 / 24) and
      `kMaxAssaultSquadSize = 24` in `native/lib/sim/assault.{hpp,cpp}` so a
      full assault on a `very_large` node fits `24 vs 24 = 48`.
    - Set the single live-unit ceiling in `GarrisonSystem.reds`
      (`GetLiveUnitCeiling()`) to `64` and protected the active assaulted node
      (`NcAssaultGetTargetNodeId()`) from budget shedding (L21).

### Questions for the owner

None blocking. The lead proceeds on the decisions below.

## 2. Decisions

### L1. The node tour stays retired; QC is in play (2026-11-28)

The owner QCs visuals while playing a normal session with the simulation
running. The lead's automated checks (`tools/sweep-check.py`, the probe's
`quest_objects`, the garrison summary line of C3) find the faults, and agents
fix them by the playbook's fix routes. The access tour stays.

### L2. Each node splits into a static layer and a garrison layer (2026-11-28)

Spec §4 says a node's static gang communities are a placeholder that drops
once the dynamic garrison runs there. To do that per node without rewriting
venue files, every community entry and spawn set at a node carries a layer:

- **`"layer": "garrison"`** is the node's security as the sim will own it:
  guards, bouncers, armed gang members (on duty or loitering), snipers,
  heavies, netrunners, officers, NCPD units at an NCPD-held node, and the
  node's boss. The test is the record: a combat record of any faction
  (archetype words such as `ranged`, `melee`, `grunt`, `guard`, `security`,
  `netrunner`, `sniper`, `shotgun`, `heavy`, `elite`, `officer`, `patrol`,
  `rifle`, `handgun`, `fists`) is garrison.
- **`"layer": "static"`** is everything else: staff, vendors, bartenders,
  DJs, dancers, patrons, residents, workers, office employees, technicians,
  scientists, doctors, civilians, companions and fixers.
- **Gang-affiliated non-combat records** (a Tyger Claws croupier, a Valentinos
  bartender) stay static. They work there whoever holds the node.
- **When the record alone does not settle it** (quest records such as
  `Character.q105_*`), **or the activated phase gives a combat record a
  civilian role** (L13), the agent decides from the entry name, phase and
  posture and writes the reason in `why`.

Both values are explicit at a node, so a missing tag is an untagged entry
and the build's check fails on it. Entries at non-node venues carry no
`layer`.

Rationale: the garrison scales by node size and swaps faction on capture; a
static guard would double up and keep the old faction's colours after a flip.
Static staff keep the place alive and stay through a flip.

### L3. One switch per node: `pilot_nodes.json` (2026-11-28)

`tools/build-clean-slate.py` reads `data/garrison/pilot_nodes.json` (read only).
For a node the garrison enables (`mode: all`, or listed in `enabled_nodes`), it
leaves out that node's garrison-layer entries. An entry that vanilla starts
active becomes an explicit `Deactivate`. For every other node the entries build
as today. Each venue spec that belongs to a node names it with a `"node":
"<classification id>"` field, which the build validates against
`classification.json`. There is no second list of migrated nodes.

### L4. Lore bosses join the garrison layer (2026-11-28)

A faction leader or lore boss is the node's boss, so the sim owns them: they
sit at `boss_seat`, flip with the node, and stay dead when killed. Each lore
boss gets a `boss.record` in `classification.json`. A static vanilla entry for
the same person is tagged garrison, so the person is never spawned twice. A
lore boss with no usable vanilla record keeps the lore name and spawns from the
faction's generated boss template (C2). The scanner shows the lore name.

### L5. Anchor capacity deficits are filled with generated posts (2026-11-28)

Ten nodes have fewer post and patrol slots than their size's minimum headcount.
The extractor adds `generated` posts until each node reaches its minimum: a
ring at half the area's radius around the area centre, at the floor heights of
the node's vanilla spots, kept at least 2 m from other posts. The in-game sweep
(C3) flags any generated post that drops a unit.

### L6. The sweep checks the garrison too (2026-11-28)

Once C3's line exists, `tools/sweep-check.py` reports a node whose garrison
spawned fewer than 90% of its planned units, or has any `fell` or `stuck`
unit, with the fix route: move or drop that anchor in
`tools/extract-node-anchors.py` (a rule, never a hand edit of the JSON).

### L7. Rollout order (2026-11-28)

1. Tag every node's layers now (L2). Tagging alone changes nothing in game
   while the node is not enabled.
2. Enable nodes district by district as each district's tagging lands:
   Watson first, then Westbrook and City Center, Heywood and Santo Domingo,
   Pacifica and Dogtown, the Badlands last. The owner QCs each district in
   normal play (L1). The four test pilots stay enabled until Watson replaces
   them.
3. A district is enabled when its nodes are tagged, `tools/verify.sh` passes,
   and the runtime streams every enabled node in range (C10). Tagging is
   complete for all 123 nodes as of 2026-11-28.

### L8. Robots at nodes are garrison layer (2026-11-28)

Policy §5 keeps the robots vanilla's open world shows at a node as ambient
security. Under L2 security is the sim's, so those robots are tagged
`garrison`: they stay until the node is enabled, then go with the rest of the
static security. Quest-only robots stay off now, as before. Otherwise a
captured node keeps the old owner's drones, hostile to its new garrison.

### L9. Patrol routes: vanilla, then authored, then generated (2026-11-28)

Today every node has one generated loop: the first four guard posts at a
similar height, with no check that the walk between them is sane. The
replacement, merged by `tools/extract-node-anchors.py` into
`patrol_splines` with a route `id`, `kind` and `confidence`:

1. **Vanilla routes** (`vanilla`): patrol splines and the routes vanilla's
   patrol community entries walk, inside the node's area.
2. **Authored routes** (`authored`): `data/territory/patrol_routes.json`, written
   by venue agents and by imports of walks the probe records in play. Each
   waypoint names the vanilla spot or post it stands on, so every point is a
   place an NPC already stands (on the navmesh). A route has a `kind`:
   `perimeter` (outside, past the breach points), `interior` (rooms and
   corridors on one floor) or `approach` (towards the boss seat), and a
   `loop` or `pingpong` mode. Agents write the reason for each route.
3. **Generated routes** (`generated`) fill only what is still missing: a
   nearest-neighbour chain through the posts of one floor (z within 3 m),
   points 4 to 15 m apart, at most 40 m a leg, at most 6 points.

**How much a node patrols is a venue call** (owner, 2026-11-28). The venue
agent decides, from the place itself, how many routes the node has and how
many guards stand at posts instead (a door, a desk, a lookout, the boss's
room), and records the number with its reason as the node's `routes_target`
in `patrol_routes.json`. It may be above or below the default. Without one,
the extractor's default applies: one route per three patrol units from the
size table's patrol share, at least one per zone or floor on a `very_large`
node, and no generated routes where vanilla routes already cover the area.
The sweep's
`stuck` count (C3, C7) flags a failing route; the fix is a vanilla or authored
replacement, never a hand edit of `node_anchors.json`.

### L10. The L4 duplicate rule covers the cast layer (2026-11-28; widened by L12)

From A2: Kurt Hansen is placed by `data/clean-slate/cast_and_hubs.json`, not a
venue spec, so tagging venue entries alone would let him spawn twice once the
garrison seats him. A cast entry for a node's lore boss is skipped by the same
switch (L3) when that node is enabled. The cast entry names its node with a
`node` field, as venue specs do.

### L11. Lore boss records (2026-11-28)

A2 resolved 16 of the 18 lore bosses (`boss.record` in `classification.json`).
Where a person has a story record and a fight record, the fight record wins
(Royce `q003_royce_boss`, Kurt `q304_kurt_miniboss`). Five records are
noncombat and need the garrison's combat wrapper (Yorinobu, Brick, Susie Q,
Sheriff Jones, Brigitte). Will Gunner and Slider have no record and take the
generated template with their lore name (L4). Shinobu Imai's record is the
Willow Street OCCA miniboss, whose scanner name is already hers.

Tooling note, accepted: the localisation file's `secondaryKey` encodes record
paths for named base-game NPCs. Research tooling should use it to resolve a
person's record, rather than guessing from names. Not urgent; first time a
batch needs it.

### L12. People at nodes belong to the sim; the static cast is off-node only (owner, 2026-11-28)

The owner: Kurt Hansen should be Black Sapphire's first boss when the system
runs and Barghest holds it, and he can be killed. So no person whose place is
a node is a fixed spawn.

1. **Static cast is off-node only.** `cast_and_hubs.json` and the venue specs
   keep people at non-nodes: fixers, companions, hub residents (Afterlife, El
   Coyote, Delamain), vendors and civilians. Every person whose place is a
   node (faction leaders, lore lieutenants, bouncers, guards) is the sim's.
   Their static entries are tagged `garrison` with a `node` field and drop by
   the L3 switch; once the rollout reaches `all`, no static node people are
   left. Today's node cast entries: Kurt Hansen (Black Sapphire) and the
   Totentanz bouncer.
2. **The mapped presentation stays, as anchor data.** A lore person's vanilla
   spot (the workspot NodeRef, the entry and the phase that give the pose)
   becomes the node's `boss_seat`, with `confidence: vanilla` and a `spot_ref`.
   Whoever is boss sits there, lore or generated.
3. **Who sits there.** A node's boss is its lore person while that person is
   alive, assigned to the node, and of the controller's faction; otherwise the
   controller's generated lieutenant. Kurt sits at Black Sapphire while
   Barghest holds it and he lives.
4. **Death.** A killed lore person stays dead for the playthrough. The faction
   pays the replacement cost and a generated successor takes the seat
   (spec §4).
5. **Capture.** A boss who is at the node when it is taken dies, whether V
   fights it or the sim resolves it off screen. A boss who is away when it
   is taken follows L14.
6. **State.** People are seeded in `world.db` from the `boss` objects; `alive`
   and `node` are playthrough state. The garrison agent builds it (C8).
7. **Fallback**, only if a spawned unit can't take a vanilla workspot: the
   clean slate spawns the person from the vanilla entry, gated on a fact the
   sim sets while rule 3 says they are present, and clears when they die or
   leave.

### L13. Calls on A1's proposals (2026-11-28)

- **Service robots are staff.** A robot whose record says it is non-combat
  (the stadium's `non_combat_droid` vendors) is `static`. Security robots stay
  `garrison` (L8). Policy §5 already keeps staff robots at hubs; this extends
  it to nodes.
- **Mixed whole-community entries are split.** A whole-community entry
  (`None`/`None`) that holds both guards and staff becomes one entry per
  member in the venue spec, each with its own layer. The review batches do
  this; the format stays as it is.
- **`tools/verify.sh` runs `garrison-layer.py check`.** A node entry without a
  valid layer fails verify.
- **No in-repo copy of vanilla initial state.** The builder already needs the
  game and the mined extracts, and it fails loudly when the catalogue is
  missing. A second copy would drift.
- **From B2:** a mixed whole-community entry whose action is `Deactivate`
  stays whole; splitting it changes nothing in game. Split members keep the
  parent's `needs_tour_check`. Records named `civilianguard_non_reaction`
  (the stadium's cage crew) are staff, `static`. Slider's record is
  `Character.baron` (noncombat; he sits in a wheelchair at the spa).
- **From B3:** splitting a whole-community entry that names a phase
  (`None` with phase `default`): each member takes that phase when it has
  one, else its own initial phase. A record that resolved to a bare number is
  a TweakDB id; research tooling should decode it (with the localisation
  lookup of L11), not urgent. A venue entry whose record no longer ships
  (Clouds' `q105_yakuza_dolls_fem_01` dolls) stays, with a tour check; in-play
  QC shows whether it spawns. An `economy` node left with no static crowd
  (Rosebud, the Red Queen's Race) goes on the list for the crowd pass (spec
  §1: crowds scale with size).
- **From B1:** when a combat record plays a plainly civilian role in the
  phase the venue activates (Yucca's `male_defender` bodies shooting hoops and
  sitting at the counter), the entry's role in that phase wins over the
  record name: `static`. The record is the default test, not the last word.
- **From B4:**
  - **Hustle nodes need no venue spec for the switch.** Their armed crews come
    from the minor-activity phases, and the clean slate does not run those
    (`hustle-sites.md`), so there is no static security to drop. In-play QC on
    the pilot `hustle_wat_lch_01` confirms it; if a crew does appear, the
    node gets a minimal venue spec that deactivates it.
  - **`miniboss` is a garrison word.** Added to the record rule. So is the
    reverse case: vanilla's `civilianguard` archetype (a worker who fights
    back if attacked) is staff, `static`, checked before the combat words.
    Neither change moves an existing tag.
  - **A named person who runs a node's operation as its on-site boss** (Vic
    Vega at C-Team's office) is the sim's (L12), `garrison`; the node's
    generated or lore boss takes the seat. A named civilian who only works
    there stays `static`.
  - **Costumed extras and production crew** (the braindance studio's
    `sq023_soldier_*` actors) are staff, `static`, whatever the record says.
  - **A whole spawn set that names a phase cannot be split** in the venue
    format. Not worth a format change for one case (the braindance set's
    policewoman); she stays `static` with a tour check.
- **Anchor aliases stay.** `catalogue_venue` is the catalogue's key by design;
  `node` fields and the anchor `id` carry the node id.

### L14. People who are away when their node falls (owner, 2026-11-28)

Supersedes L12 item 5's escape roll. A boss at the node when it falls dies
(owner). The case to settle is a person who is away: a lieutenant leading a
raid, a leader on a mission, a politician at an event. Left alone, they would
come back to a node their faction no longer holds.

**Person states**, one at a time: `seated(node)`, `away(action)`, `unseated`,
`hiding`, `dead`. The action that sent a person away returns them when it
ends; only then is their seat rechecked.

**Who counts as a principal.** The faction's government (politics spec)
decides: the leader in an autocracy, every council member in a council (the
chair is the leader), each pack leader in packs. Everyone else seated at a
node is a lieutenant. Politicians are their own case (below).

1. **Lieutenants** (generated or lore) whose node fell while they were away
   become `unseated` when their action ends. The faction keeps them in a
   pool. When a node needs a boss (one taken back, one whose boss died), the
   faction seats a pooled lieutenant before it generates a new one, which
   saves the replacement cost. A pooled lieutenant is not spawned.
2. **Principals** whose node fell while they were away take a new seat when
   their action ends: the faction's most valuable held node with no principal
   of the faction already seated there. Value is one pure function, in this
   order: the faction's original HQ; then influence (size); then node type
   (`military` first for gangs, `economy` first for corps); then distance to
   the lost seat. The node's lieutenant steps down into the pool.
   **When there aren't enough nodes** (owner, 2026-11-28): if every held node
   already has a principal, the principal joins the most valuable node anyway.
   The senior one there (the leader, then council members by rank) is the
   node's boss; the others are seated with them and spawn as extra bosses.
   All of them are present, so all of them die if that node falls.
3. **The HQ follows the leader.** While a faction's leader sits somewhere
   other than its original HQ, that node is the faction's acting HQ: it takes
   the HQ guard-ring rule and the internal reserve waves (spec §3). Influence
   stays with the place: the captured original HQ still gives its captor 5.
4. **No node left.** Only a faction that holds no node at all leaves its
   principals and lieutenants with nowhere to sit; they are in `hiding` (not
   spawned). The faction's leadership still acts in the sim.
   When the faction takes a node, hiding principals are seated first by rule
   2, then pooled lieutenants by rule 1.
5. **Politicians** are not node bosses. Each has a ranked list of venues
   (residence, office, `is_meeting_spot` nodes; the politics spec owns the
   list). A politician appears at the highest-ranked venue whose controller
   is not hostile to them. One at a node when it falls dies, as an
   assassination by the captor, with the politics spec's discovery and
   influence consequences, and a generated replacement as usual. One who is
   away moves to their next acceptable venue when their action ends. With
   none acceptable they are in `hiding`: their political effects continue,
   but they can be met or targeted only through a mission that finds them.
6. **Death while away.** A person killed on a raid or mission dies by the
   normal rules (spec §4, L12 item 4).

### L15. The economy crowd pass (C1, 2026-11-28)

C1 audited the 56 `economy` nodes against spec §1's crowd ranges and added
107 static crowd entries (now 24 ok, 20 thin, 12 empty). Calls on its
proposals:

- **Crowd audits count spots, not entries.** One vanilla entry can fill 7 to
  28 spots. Later audits use the catalogue's spot count where it has one and
  report both.
- **Hustle nodes get no crowd.** They are gang outposts and hideouts; a crowd
  would read wrong. They leave the crowd audit.
- **The eight empty gang or closed sites stay empty** (the ghost town,
  Rosebud, the poppy farm, the rail junction, the Wraith camp, the Maelstrom
  warehouse den, Wired Head, Ebunike): agent's call, accepted.
- **Tooling, accepted, not urgent:** a `check` mode in `venue-proposals.py` for
  approved files and inline venues; the miner should also list the open-world
  community areas in a venue's own prefabs; the audit should mark crowds a
  kept district phase already runs, so a pass doesn't duplicate them.

### L16. Watson is enabled (2026-11-28)

C10 landed (ce7bdb8), so the rollout gate (L7) is met. The 27 Watson nodes
(24 venues and three hustle sites, including the three Watson test pilots)
are enabled in `pilot_nodes.json`. The build leaves out 78 static garrison
entries there and Totentanz's cast bouncer. The sweep checker reads the
garrison's C3 summary from the newest native log (`garrison_spawn` under 90%
of plan, `garrison_fell`, `garrison_stuck` with route ids; L6).

Known, not blocking: every faction still starts at tech tier 1 in all five
categories (`faction_tech_start.json` placeholder), so Arasaka's Konpeki and
industrial-park guards field tier-1 kits and no drones until the starting
tech pass sets day-0 tiers.

### L17. One guided QC window (owner, 2026-11-28)

The owner wants to act as a proxy: click a button, and the next one is
obvious. In-game testing runs through one CET window, "Neon QC"
(`tools/probes/qc/`):

- It shows one plan step at a time: a title, at most three short lines on what
  right looks like, **one** primary action button (teleport, run a test, or
  start), then a verdict row: `Looks right`, `Problem` (with a one-line note)
  and `Skip`. A verdict advances to the next step.
- Plans are generated data (`tools/qc-plan.py`), not hand-built UI: a
  `watson-garrison` plan (a boss-seat test, then every enabled Watson node in
  walking order, teleporting to its street-side staging point) and an `access`
  plan for the old access tour. Progress survives a restart.
- Every verdict goes to `qc.log` with a probe snapshot; `tools/qc-report.py`
  merges it with the native log's garrison summaries and the sweep checker
  for the lead.
- The other dev windows (probe tour, checklist, spike, garrison pilot,
  faction lineup) hide behind a "Dev tools" checkbox in the QC window.
- New in-game checks are added as plan steps, not as new windows.

### L18. Garrisons live inside the venue, at real spots (owner, 2026-11-28)

First Watson QC run: at Lizzie's, many garrison units stood or walked in the
street outside the bar, and inside they stood still next to seats. The owner:
some at the entrance or on the roof is fine, but most should be inside, and it
must not feel static.

Cause: a node's area is a circle (56 m at Lizzie's) around its tour stop, so
posts and generated routes came from any spot in it, street crowd spots
included; and units stand at a post's position instead of using its workspot.

1. **Inside means the venue's own prefabs.** A spot is inside a node when its
   world path lies under the venue's own location prefab (vanilla names them
   `loc_<venue>_prefab...`, matching the catalogue key) or one of the venue
   spec's `prefabs`. Spots outside that tree are outside, whatever the radius.
2. **Most posts inside.** At least 75% of a node's posts are inside. Outside
   posts are allowed only within 12 m of a breach point (the door, the gate)
   or on a roof of the venue's own prefab. A venue whose prefab tree has too
   few spots falls back to the radius rule, listed in the extractor's report.
3. **Posts carry their workspot.** Each vanilla post records `spot_ref` (the
   workspot NodeRef) and `spot_kind`. Seat, lean, bar, smoke and terminal
   spots inside become `off_duty` posts, so part of the garrison sits,
   drinks and works instead of standing guard (C11).
4. **Routes stay inside too.** Generated routes chain inside posts only;
   vanilla splines count only when they lie under the venue's prefab tree; a
   `perimeter` route stays within 12 m of a breach point.
5. Venue agents can still author an outside route (a yard patrol, a roof
   walk) in `patrol_routes.json` with a reason.
6. **From A7:** no geometric roof test. A roof that belongs to the venue's
   prefab tree already passes the path test; a height-and-footprint proxy let
   in 215 street and neighbouring-venue crowd spots. Hustle sites and six
   sparse venues have too few spots in their own tree and keep the radius
   rule (listed by `extract-node-anchors.py --report`). Result: 96.6% of
   posts inside at the other nodes, 3,086 off-duty posts.

### L19. Live-unit budget: 32 around V, node sizes unchanged (2026-11-28; superseded by L20)

R1 measured vanilla's own peaks (research report `R1-report.md`): the
densest authored fight is Black Sapphire's lobby at about 61 combat units at
once; most big set pieces run 22 to 47 (All Foods 30, the Arasaka Tower lobby
30, the mall 24). No engine or config file caps NPCs; `RequestUnitSpawn` has
no script-side limit (the police's `MaxUnitCount` budgets the police alone).
The 32 in `GarrisonSystem.reds` was the runtime's own number.

- **Budget, one number in one place:** 32 live garrison units around V in
  normal play; up to 40 during an assault V takes part in; never more than 60
  in one 100 m area. That is inside vanilla's proven range, with headroom for
  the static crowd and police.
- **Node sizes stay** (`small` 6–10 to `very_large` 31–40). Size is the
  node's strength in the sim (headcount, losses, reinforcements). What is
  live is a slice: the zone V is in at full strength (C12), the rest thinner.
- **Population research counts distinct entry names, not spots** (R1: one
  entry spans many spots and time-of-day bands); the C1 spots rule (L15)
  applies only where the spots are concurrent.
- **Record rule:** `non_combat` and `citizen` records are staff, checked
  before the combat words, like `civilianguard` (L13). No existing tag moves.

### L20. Fixed garrison sizes, 48 live units (owner, 2026-11-29)

The owner's call after R1: **up to 48 combat units live around V. Garrisons are
`small` 6, `medium` 12, `large` 18, `very_large` 24**, so an assault force of
up to 24 can fight the largest garrison (24 against 24) inside the budget.

- Each size has one headcount; node type shifts the role mix inside it
  (spec §1's table). `very_large` no longer needs zoned streaming to fit.
- Written into `node-garrison-and-assault.md` §1, `venue-node-policy.md`,
  `gameplay-systems.md`, `territory-data-model.md`, the anchor extractor's
  minimums and the sweep rules. The runtime's table is C13.
- Anchor capacity is checked against the new minimums, and posts stay capped
  at three times the headcount, so placement still has a choice: 4,192 posts
  (was 5,965), 2,103 off duty, every node at capacity.

### L21. Ceiling 64 when nodes overlap; profile later (owner, 2026-11-29)

48 is the budget for one engagement (a 24 garrison against a 24 assault).
The ceiling for everything live around V, when neighbouring nodes overlap
(Kabuki, Jig-Jig Street), is **64**: liberal now, profiled later. It stays
within vanilla's own peaks (R1: Black Sapphire's lobby about 61, the Dogtown
concourse 65–78). Over 64, the runtime sheds the furthest node's patrols,
then its posts, never the engaged node's. A profiling step (frame time and
live count, logged by the QC window) comes with the first assault test; the
number moves down only if that shows a cost.

Built (lead, 2026-11-29): every QC verdict now logs `frame` (average and
worst frame time, frames under 30 fps, peak live garrison units) from the
step's button press, so each node visit is a profile sample. The Watson plan
gained a "unit budget test" step that runs the garrison's C12 pool stress
(`StartSpawnPoolStressTest`, up to 80 neutral units around V) and polls its
status; `tools/qc-report.py` lists the `Garrison.PoolStress` line and the five
slowest steps. The assault test, when it exists, gets the same sampling for
free.

### L22. Sizes 8/16/24/32, cap 96, strict 3-tier placement & 123-node pass (owner + lead, 2026-11-29)

Supersedes L20/L21 headcount and ceiling numbers (full rules and all 64
subagent escalation rulings recorded in
[`venue-garrison-pass-decisions.md`](venue-garrison-pass-decisions.md)):

- **Fixed garrison sizes:** `small` = **8**, `medium` = **16**, `large` = **24**,
  `very_large` = **32**; max assault/raid = **32 vs 32** (64 engagement budget);
  live entity ceiling around V = **96**.
- **Strict 3-tier placement priority:** Tier 1 (`vanilla` / rank 0) vanilla
  combat spots & patrols first (preserving neutral/relaxed animations) → Tier 2
  (`derived` / rank 1) non-vendor, non-hobo vanilla civilian spots second (never
  replacing any vendor or stall vendor; converting non-vendor active static
  civilians to `layer: "garrison"` allowed when Tier 1 falls short) → Tier 3
  (`generated` / rank 2) custom spawns/patrols last.
- **Size rounding & owner visit list:** Midpoint upward rounding (`small >= 12`,
  `medium >= 20`, `large >= 28`, cap 32; never round down). Any node with
  `tier1_combat_count < final_target / 2` is listed in
  [`low-combat-nodes-visit-list.md`](low-combat-nodes-visit-list.md).
- **Root-cause fixes from 2026-11-29 Watson QC:** Drop `spot_ref`s inside
  unloaded `quest_*.streamingsector` prefabs and occupied static workspots;
  exclude `hobo`, stall vendors, DJs, foreign-venue prefabs, and `*_reinfo_*`
  street reinforcements; stagger `pingpong` patrol spawns and cap units per
  route; tighten stream-in radius to `MaxF(95, areaRadius + 30)` with a late
  `<= 65 m` workspot re-seat; power on disabled elevator floor terminals via
  `LiftControllerPS.GetImmediateSlaves()` in `DeviceOverrides.reds`.

### L23. The spawner holds 35; one lead for all garrison work (lead, 2026-11-30)

**Fact:** the in-game pool stress test (2026-11-29) spawned 35 units through
`PreventionSpawnSystem.RequestUnitSpawn`, then had 8 requests in a row
rejected (`Garrison.PoolStress: done live=35 ... firstFailAt=35`). The 96
ceiling and 32v32 raids (L22) stay the target, but this spawner can't reach
them: one garrison (up to 32) fits, a raid or overlapping nodes do not.

- **Until a second spawn path is proven, the live budget is what fits in
  35.** The runtime keeps shedding the furthest node's patrols, then its
  posts, never the engaged node's (L21); a rejected spawn retries when room
  frees, as today. No design number changes: sizes stay 8/16/24/32.
- **R2 finds the path past 35**, cheapest first: whether 35 is a TweakDB or
  config value we can raise; a spawner of our own in the RED4ext plugin,
  learning from Codeware's `DynamicEntitySystem` (its source is cloned at
  `~/Projects/cp2077-codeware` for reading, with the owner's OK; writing our
  own code is not a Codeware dependency); then authored community spawners.
  The lead picks one from R2's report, and a spike proves it in play before
  raids are built on it.
- **Ownership:** the owner handed the garrison runtime to the lead on
  2026-11-30. `native/`, `src/r6/scripts/NeonAscendancy/Garrison/` and the
  rest of the garrison agent's files above are now the lead's, and the
  lead's batches may edit them when their brief says so.

### L24. Spawn garrisons from our own plugin; retest 35 on a drained pool (lead, 2026-11-30)

R2 (`R2-report.md`) found that the RED4ext SDK we already pin declares the
engine's own spawning path: `IDynamicEntityIDSystem::GetNextTransientID`,
`IEntityStubSystem::CreateStub` and `IPopulationSystem::RegisterEntity`.
That is the population path vanilla's 60–78-unit scenes use, and Codeware's
`DynamicEntitySystem` is built on it. For a character (a `GameObject`) it
needs no raw address. It also found the 35 may be an artifact: both stress
runs started seconds after Lizzie's (21) and the Arasaka hotel (23)
streamed out, and their despawns are deferred.

- **Decision: build our own spawner in the plugin (S6 spike), not authored
  community spawners.** 96 is beyond even a 64-unit pool, so the second path
  is needed either way. Community spawners need a `.questphase` per node
  and a community per faction per node; that's too costly given faction swaps.
- **The spike proves it before anything depends on it:** one plugin call
  spawns a character record at a transform. A QC step spawns 96 around V,
  and they must take our move, workspot and attitude commands, with no
  crash. `PreventionSpawnSystem` stays as the fallback, and the garrison
  moves to the new spawner only after the spike passes in play.
- **The stress test waits for a drained pool** (no retiring units, zero
  prevention units) before it starts, so the next run measures the
  spawner, not the nodes you just left. The prevention-limits probe (R2)
  runs in the same session.
- The callback ownership is the crash risk (R2): it must follow the SDK's
  `SharedPtr` token and the engine allocator exactly. The lead reviews that
  code before deploy.

### L25. The plugin spawner passed; the garrison moves to it (lead, 2026-11-30)

The owner's QC run on `1cd0a66`:

- **The old spawner's 35 is real:** a drained pool (`pending=0`) still
  stopped at 35 (`Garrison.PoolStress: done live=35 ... firstFailAt=35`).
  The limits probe couldn't read the heat-table fields (record names came
  back as `userdata`), and it no longer matters.
- **The plugin spawner passed:** `Garrison.StubStress: done requested=96
  live=96 resolved=96 moved=96 failed=0 nativeCreated=96 nativeFailed=0`.
  Frame time over the 35 s run: 11.2 ms average, 20.9 ms worst, no frame
  under 30 fps.

Decisions:

1. **Garrison units spawn through the plugin spawner (S7).**
   `PreventionSpawnSystem` stays behind one switch as the fallback. The L22
   numbers (8/16/24/32, 32v32, 96 live) are now reachable.
2. **What the move must prove in play before raids build on it:** a
   killed unit stays dead (no repopulation when the node restreams). A save
   and load leaves no duplicates or leftover entities. Units still enter
   workspots, walk routes and keep their faction's attitude. The
   PersonLedger still hears deaths.
3. **Deferred despawn stays:** units are removed off screen, as C4 does
   today.

### L26. Plugin units are always spawned; the script owns their lifecycle (lead, 2026-11-30)

Two QC runs on the plugin spawner (`0c21df4`, then `c5801f9`):

- **Leak, fixed (`79e0ba6`):** units that streamed out were dropped without a
  despawn, and the engine re-created them on a revisit. With the fix, the
  plugin count follows the retiring count back to 0 after every node.
- **`alwaysSpawned=false` let the engine choose what to create:** the 96-unit
  stub test resolved 22 of 96 (96 of 96 with `true` on `1cd0a66`), and the kill
  test fired with 8 of 16 up.
- **Kill test:** the killed entity stayed dead (`sameIdAlive=false`). The
  restream refilled its slot.
- **Save/load:** not yet tested. Auto-Sweep pressed the step without a save
  and load in between.

Decisions:

1. **Register plugin units with `alwaysSpawned=true`.** The script already
   removes every unit itself: deferred off screen on stream-out, at once when
   dead, and forgotten at world detach. `Garrison.Tick plugin=` is the leak
   gate: it must return to 0 after a node streams out.
2. **The kill test waits for the node to finish spawning** before it kills,
   and Auto-Sweep stops at the save/load step so the owner runs it.
3. **Open, for the sim:** rank-and-file deaths don't reach the node's
   headcount, so a restream refills a killed slot. Only boss deaths reach the
   sim (`NcGarrisonNotifyBossDied`). Casualties must persist in the sim before
   raids (32v32) are fair. That belongs to the military/territory sim, and the
   garrison will report each death to it through one call.

### L27. File ownership between the garrison runtime and the sim/map work (lead, 2026-11-30)

A second agent builds the sim pillars (economy, territory, politics, military,
espionage, market, faction AI) and the strategic world map in the same
checkout. Its uncommitted edits reached `native/plugin/Main.cpp` (the spawner's
file) and were nearly deployed into a QC build. The owner asked the lead to set
the boundary.

1. **The lead owns the garrison runtime.** Others don't edit these:
   - `native/lib/sim/garrison*` and `assault*`, `native/plugin/Main.cpp`'s
     spawner, garrison and assault sections (`NcSpawnCharacter` and its stub
     state, every `NcGarrison*`/`NcAssault*`/`NcSim*Assault*` global);
   - `src/r6/scripts/NeonAscendancy/Garrison/`;
   - `tools/extract-node-anchors.py`, `data/territory/node_anchors.json` and
     `patrol_routes.json`;
   - the QC window, plans and sweep tools (`tools/probes/`, `tools/qc-*.py`,
     `tools/sweep-check.py`), `data/venues/sweep_rules.json`;
   - this file and `venue-garrison-pass-decisions.md`.
2. **The sim/map agent owns** the sim pillar sources and tests
   (`native/lib/sim/{clock,economy,modifiers,territory,politics,military,
   espionage,market,faction_ai,world_sim}.*`, `native/tests/test_<pillar>.cpp`),
   their data (`data/{economy,politics,military,espionage,market,ai}/`,
   `data/territory/{node_links,tunables}.json`), `tools/build-territory-links.py`,
   `src/r6/scripts/NeonAscendancy/Map/`, and its design docs.
3. **Shared files take additive edits only:** `native/plugin/Main.cpp`
   (new functions in one block marked `// Map/sim bridge`, new `RTTI_FUNCTION`
   lines, new `CoreRuntime` fields), `native/CMakeLists.txt`,
   `native/tests/test_main.cpp`, `tools/build-world-db.py` (new tables, no change
   to garrison tables), `Core/NativeBridge.reds`, `docs/architecture.md`,
   `docs/roadmap.md`. Changing an existing function, lock or table there needs
   the lead's OK first.
4. **The live world is a slice of the sim.** The sim never spawns, despawns or
   commands entities; it changes headcounts, ownership and plans, and the
   garrison reads them through `NcGarrison*`. The garrison reports what happens
   in the slice (deaths, captures) back through one call per event. The first
   one is L26.3's casualty call, which the sim agent defines and the lead wires.
5. **Commit your own work promptly**, in small commits, with explicit paths and
   `tools/verify.sh` passing. Never commit another agent's files. QC builds are
   deployed from a clean worktree at `HEAD`, so uncommitted work is never in
   them.
6. **Persisted save fields** follow `docs/versioning.md`; a new save field or
   schema bump is noted in the commit.

### L28. The Eisenhower St. scav den's wrecked cars stay (lead, 2026-11-30)

The two cars at (-1127, 2156) and (-1131, 2153) in
`loc_sts_wat_kab_05_client_signal` are static mesh: no device, loot or quest
behind them (look-at hit "nothing"). They are cover in the vanilla street
story's combat prefab; vanilla guard spot `#kab_05_ws_enemy_004a` stands 1.6 m
from one, and the garrison reuses it. Removing them would be a world edit that
neither function nor the sim needs, so they stay.

### L29. The plugin spawner is proven; raids build on it (lead, 2026-11-30)

The owner's QC run on `70bd88f` (`alwaysSpawned=true`) passed every L25.2 check:

- `Garrison.StubStress: done requested=96 live=96 resolved=96 moved=96
  failed=0`.
- `Garrison.KillTest: sameIdAlive=false countOneLower=true
  beforeRestream=15/16`: the killed entity stayed dead.
- **Save and load:** the owner saved and loaded. The plugin held 0 units
  right after the load, then `Garrison.ReloadCheck: pluginLive=16 tracked=16
  duplicates=0`.
- The leak gate held: `Garrison.Tick plugin=` returned to 0 between nodes.
- Garrison failures left are venue data only (doors, one seat, one shard
  case): 29/35.

Decisions:

1. **Raids (32v32, L22) are built on the plugin spawner** (R3 plans them).
2. **The fallback's pool test and the limits probe leave the sweep** (S13).
   They measured `PreventionSpawnSystem`'s 35-unit cap, which L23/L24
   settled. The switch and fallback path stay.
3. **The casualty call (L26.3) is a raid prerequisite.** A raid's losses
   must persist, so R3 specifies the interface with the sim agent's military
   pillar (L27.4).

### L30. Raids are a live view of a sim battle (lead, 2026-11-30)

R3 (`R3-report.md`, garrison-layer research) traced both halves:

- **Not connected.** The sim's off-screen battle (`LaunchNodeAssault`,
  `OffscreenBattle`, QRF waves, `ResolveCapture`) and the live 4-phase assault
  (`AssaultSystem.reds`, `assault.cpp`) both exist, but nothing joins them.
- **Live assault code.** It still spawns through `PreventionSpawnSystem` and
  has no caller.
- **Capture.** A live capture changes only the runtime controller override,
  not the sim's territory.
- **Leaving mid-raid.** If V leaves, the node streams out and the live machine
  captures it with zero defenders left (`assault.cpp:497`).

Decisions:

1. **Every live raid follows a sim battle.** The battle decides troops,
   casualties and capture; the live slice is a view of it. A live fight
   never flips ownership itself: the sim's `BattleResolved` /
   `ResolveCapture` is the only authority. When V leaves, the fight goes back
   to off-screen resolution.
2. **Both sides spawn through the plugin spawner**, within the 96 ceiling (64
   per engagement). Attackers arrive in waves of 8, one wave per garrison tick.
3. **Every garrison death is one sim casualty report** (generalises L26.3):
   `node, faction, slot, rank, is_robot, killer_side`, with `killer_side` one
   of player / attacker / defender / environment / unknown. The sim owns the
   persisted headcount and a restream reads it.
   - **The sim agent provides** the sim side (in `military` / `world_sim`)
     and its tests: a call that takes one report and lowers that node's
     persisted strength. Robot deaths don't lower the human headcount; the
     0.35 capture floor holds.
   - **The lead wires** the garrison and assault sides and the `Main.cpp`
     global.
   - **The sim agent also provides an abort** (`AbortBattle(battle_id)`): it
     sets `BattleStatus::Aborted` and returns the committed troops to their
     bloc. Nothing sets `Aborted` today. Until it exists, the
     `raid-from-battle` QC step runs after the save and load, so its test
     battle never reaches the QC save.
4. **Defaults the owner can override:**
   - V can raid without a faction of their own, through an assault-support or
     node-defense contract, fighting beside the sponsor's squad.
   - A boss's death is not an instant win; capture waits for the sim's troop
     count.
   - V joins the defenders only when friendly or employed. Otherwise the
     defenders stay neutral to V, and the raid is a fight V can watch or join.
   - A save and load mid-raid respawns the slice from the sim's remaining
     troops; live entity state is never saved.
5. **Order:**
   - **S14 (lead's files, now):** attackers on the plugin spawner, plus the
     fix that stops an empty node from being captured when V leaves.
   - **Next:** start the live slice from a sim battle; the two sides' attitudes
     and the attacker waves; capture through the sim.
   - **Sim agent:** the casualty call, in parallel.
   - **Last:** the raid QC steps and one `Garrison.Raid:` telemetry line.
6. **QC node (owner, 2026-11-30):** the `raid-from-battle` step stays on
   `loc_sts_wat_lch_01_server_room`, an underground room, even though an open
   yard would pass more easily. It is the test that attackers can path down
   into a basement, by lift where the path needs one. The test's window must
   fit that walk, and it reports lift boarding and how close attackers got
   (batch S17).
7. **Raids check their own lift route; no hand-tuned exits (owner,
   2026-11-30: "we absolutely need a way to verify and ensure agents are able
   to figure this out correctly, and get them to path correctly").** Five
   rounds of guessing the car's door side (call panel, room direction, the
   template's door mesh, its opposite) each cost a playtest. The rule now:
   - **Riders are attached to the car** (`NcMovingPlatformAttach`, vanilla's
     `questElevator_ManageNPCAttachment`). Waves waiting for the lift are
     neutral towards the defenders until they reach the floor, so they ride
     calm. A rider in combat isn't carried right.
   - **The walk-out point is probed on the navmesh**, once per floor, when the
     car stands there (`AssaultSystem.EnsureLiftExitProbed`). It is the
     nearest walkable point to the car, on its floor, with a walking path to
     a defender. The car's facing is only a fallback. Never pick an exit
     direction by hand: a move target off the walkable floor makes the game
     drop the NPC on the nearest walkable spot.
   - **The raid line carries the lift check**: `lift_carried`, `lift_placed`,
     `exit_teleports`, `relocated` (the game moved an attacker more than 8 m
     in one tick by itself), and `exit_probe`. `tools/qc-sweep-report.py`
     fails the raid step on any of them (`RAID_LIFT_PLACED`,
     `RAID_EXIT_TELEPORT`, `RAID_RELOCATED`, `RAID_EXIT_PROBE`,
     `RAID_NO_FIGHT`). A lift change is done when the raid step grades
     clean, not when it looks right in one playtest.
