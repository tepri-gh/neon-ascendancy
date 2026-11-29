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
- **C2. Lore bosses.** `classification.json` gains `boss.record` (a `Character.*`
  record) for each lore boss (L4). Please compile it into `garrison_nodes` as the
  `lore_boss_record_id` that `GarrisonSpec` already has, and use the lore name
  as the scanner name when `boss.record` is absent.
- **C3. A per-node spawn summary line for the sweep.** So the owner can QC in
  play rather than by tour, please log one grep-able line per node stream-in
  and per stream-out, e.g.
  `Garrison: node=<id> spawned=<n>/<planned> failed=<n> fell=<n> stuck=<n>`,
  where `fell` is a unit whose z dropped more than 4 m below its post within
  10 s of spawning and `stuck` is a patrol unit that has not reached its next
  point in 30 s. `tools/sweep-check.py` will read it (L6).
- **C4. Deferred despawn.** The spike found that `RequestDespawn` waits until
  the unit is off screen. Does a node that streams back in before the old units
  are gone spawn a second garrison? If the runtime already guards this, say how
  and the lead will add a sweep check for it.
- **C5. Anchor confidence.** Do you place `generated` posts last, after
  `vanilla` and `derived` ones? The deficit fill (L5) adds `generated` posts.
- **C6. Robots in faction rosters.** Corp nodes lose their vanilla drones and
  mechs once enabled (L8). Do the faction templates have, or plan, drone and
  mech roles for the corps that field them (Arasaka, Militech, Kang Tao)?

- **C7. Several patrol routes per node.** L9 gives a node one route per three
  patrol units, each with an id. Please assign patrol units across a node's
  routes and put the route id in the C3 `stuck` count, so the sweep can name
  the route that fails.

- **C8. Node people (L12).** Please build the person model L12 describes:
  seed one row per lore person from `classification.json` `boss` objects (and
  later faction cast); keep `alive` and `node` per playthrough; resolve each
  node's boss with the L12 rule as a pure function in `native/lib/sim`; apply
  the death and capture rules; seat the boss on `boss_seat`, using its
  `spot_ref` workspot when present. The spike never tested
  `AIUseWorkspotCommand` on a spawned unit (Q3's workspot step was optional),
  so please verify it first. If it fails, tell the lead: the fallback is L12's
  fact-gated vanilla spawn, which the venue pipeline would build.

- **C9. Security devices on capture.** Nodes keep vanilla turrets and cameras
  as devices (the q104 power plant, the q103 mine, the Wraith landfill, the
  Badlands `sts_bls_ina_02` front turrets). After a capture they still belong
  to the old owner's security system and would fire on the new garrison. Does
  the garrison set their attitude, or their security system's, to the
  controller on spawn and on a flip? If not, the venue pipeline can power
  them off at nodes; say which you prefer.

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
  `Character.q105_*`), the agent decides from the entry name, phase and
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
3. A district is enabled when its nodes are tagged and `tools/verify.sh` passes.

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
5. **Capture.** A capture V fights needs the boss neutralized (spec §5, phase
   4). An off-screen capture, resolved by the sim, rolls killed or escaped.
   An escaped person moves to their faction's largest remaining node with no
   living lore boss. A faction leader goes to the faction's best remaining
   node even if a lore lieutenant holds it; the lieutenant steps down and is
   not spawned while the leader is there. With no node left the person is in
   hiding (not spawned) and returns when the faction takes a node.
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
- **Anchor aliases stay.** `catalogue_venue` is the catalogue's key by design;
  `node` fields and the anchor `id` carry the node id.
