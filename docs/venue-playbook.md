# Venue Playbook

How to make a quest-only venue accessible and populated in the clean-slate
world, and the rules we learned the hard way. Read this before changing
`data/clean-slate/venue_phases.json`, `data/clean-slate/cast_and_hubs.json`,
or the venue code in `tools/build-clean-slate.py`.

Background research: [`research/world-access.md`](research/world-access.md)
(lock mechanisms, options). This playbook supersedes its §5 open probes where
they overlap.

## 1. What a venue needs

Every venue fix so far came down to four ingredients. Vanilla quest phases
already define all four; we copy them, never invent them.

| Ingredient | Vanilla source | Spec key |
| --- | --- | --- |
| Building sections (interiors, props) | a phase's `phasePrefabs` | `prefabs` |
| People: crowds, staff, guards | `questCommunityTemplate_NodeType` (spawner ref + entry + phase) | `communities` |
| Named NPCs (Woodman, Hansen, Dexter) | `questSpawnSet_NodeType` (reference + entry + phase), sometimes a community | `spawn_sets` |
| Door and device state | `questDeviceManager_NodeType` (controller class + action) | `doors` |
| Baked geometry states (shutters, barricades, dataterms) | `questTogglePrefabVariant_NodeType` | `variant_toggles` |

## 2. How the builder wires a venue

- **One quest phase per venue**: `mod\neon_ascendancy\venue_<code>.questphase`.
  All venue phases fan out from one gate pause (`gate` in the spec). A broken
  venue can then only empty itself.
- **Parallel branches, never serial chains.** Per venue:
  hub → branch fact →
  1. every community and spawn-set activation as its own leaf, at boot;
  2. variant toggles at boot, with no proximity wait;
  3. `_prewait` → proximity wait on a device → `_prox` → communities and spawn
     sets re-issued as leaves, plus the device actions as a leaf.
- **Debug breadcrumbs.** `debug_fact_prefix` makes the builder set
  `<prefix>_branch`, `_prewait`, `_prox`, `_reached` and `_done`. Add the
  prefix to `VenueProbe.reds`, and the probe logs them once a minute to
  `red4ext/logs/neonascendancy-*.log` as `VariantToggle[<prefix>]: ...`. That
  shows exactly where a branch stops.
- `--check` enforces the topology: one owner per prefab, leaves with exactly
  one incoming edge, and re-issue counts.

### 2.1 Node layers: `node`, `static` and `garrison` (L2/L3)

A venue spec that is one of the classification's 123 nodes names its node with
`"node": "<classification id>"`. `tools/build-clean-slate.py` validates it
against `data/venues/classification.json` and refuses an unknown or non-node id.

Every community entry and spawn set at a node carries `"layer"`:

- `"garrison"` — the node's security as the dynamic garrison owns it: guards,
  bouncers, armed gang members (on duty or loitering), snipers, heavies,
  netrunners, officers, NCPD units, the node's boss, and (L8) robots, drones
  and mechs.
- `"static"` — everything else: staff, vendors, bartenders, DJs, dancers,
  patrons, residents, workers, office employees, technicians, scientists,
  doctors, civilians, companions and fixers. A gang-affiliated non-combat
  person (a Tyger Claws croupier, a Valentinos bartender) stays static.

The record is the test (`docs/design/lead-decisions.md` L2); L4 makes a lore
boss garrison and L8 makes robots, drones and mechs garrison. When the record
does not settle it, the tagger writes its best guess **and**
`"layer_review": true` for the review batch. A non-node venue carries no
`layer`, and a node entry with no `layer` fails the build.

`tools/garrison-layer.py` owns the tags:

- `propose` adds `node` and the missing `layer` fields (never changes an
  existing layer);
- `report` writes the per-node table to
  `~/.cache/neon-ascendancy/extracts/venues/research/garrison-layer/layer-proposals.md`;
- `check` fails on a missing or invalid layer, a layer on a non-node venue, or
  a `node` that is not a node. `tools/verify.sh` has no data-check hook, so run
  it by hand with the other venue checks.

A node's garrison layer is what `tools/build-clean-slate.py` leaves out when
`data/garrison/pilot_nodes.json` enables the node (`mode: all`, or the id in
`enabled_nodes`). A dropped entry that vanilla starts active becomes an
explicit `Deactivate`, so a vanilla-active guard does not stay. The build logs
one `Garrison layer: nodes_enabled=... garrison_entries=... left_out=...
deactivated=... cast_entries=... cast_left_out=... cast_deactivated=...` line.
After changing venue people or layers, run `python3 tools/garrison-layer.py
check` and `python3 tools/build-clean-slate.py --check`.

The cast layer follows the same rule (L10/L12). A person in
`data/clean-slate/cast_and_hubs.json` (`world_hubs` or `overhaul_actors`)
whose place is a node carries `node` and `layer` exactly like a venue entry,
and the build validates both; an off-node cast person carries neither. At an
enabled node a `garrison` cast person is left out, or deactivated when vanilla
starts them active, so a lore boss is never spawned twice. Fixers, companions,
hub residents and vendors stay static and off-node. Today's node cast entries
are Kurt Hansen (Black Sapphire) and the Totentanz bouncer.
`tools/garrison-layer.py check` validates the cast entries too, and
`--pilot-nodes` (or `NA_PILOT_NODES`) points the build at a different switch
file for testing without editing `pilot_nodes.json`.

## 3. Rules, each learned from a real failure

**Phases and prefabs**

1. **A phase that fails to instantiate runs nothing, silently.** Symptom:
   `branch=0`. Usually one of rules 2–3.
2. **A prefab declared twice breaks the phase**, whether in one phase, across
   venue phases, or against a kept vanilla phase or `cast_and_hubs`. Each
   prefab gets one owner. If another phase already owns it, give the venue no
   `prefabs` and set `deferred_prefab_owner` to the owner.
   Declaring a prefab a *kept vanilla phase* already loads is redundant
   rather than fatal: hand-built Totentanz declares `#loc_pre_quest_totentanz`,
   which `wat_nid_phase` also loads, and it works. Omit such prefabs; activate
   only the people. Which vanilla loads are live in the clean slate is decided
   by `tools/mine-venues.py` gate analysis: traversal from a phase's inputs
   stops at pause nodes, and at a condition node's True branch, whose fact
   condition needs a fact the clean slate never sets: forbidden facts, and
   any fact nothing can set (not an initial fact, not set by game or mod
   scripts by name, not set by a reachable fact node in a kept phase). Erring
   towards "gated" is the safe direction: it costs at most a redundant
   activation, while wrongly "open" leaves a venue empty. Note that a phase node's `phaseInstancePrefabs`
   load when the node itself is reached. A `q000_done` pause *inside* the
   node gates only its contents: the border crossing's open-world section
   loads, while its guards inside wait on `q000_done`.

3. **`#` short refs only resolve for authored (tagged) node names.** Untagged
   nodes (`..._prefabXXXXXXX`) need the full `$/03_night_city/...` path. Take
   it from the streaming block (`all.streamingblock`, a descriptor's
   `questPrefabNodeRef` or a variant's `nodeRef`). The builder rejects untagged
   `#` refs.
4. **A serial chain stalls if any spawn or device node never completes.** Use
   parallel leaves (§2).

**Timing and streaming**

5. **Variant toggles work at boot, without proximity** (the Watson barricades
   proved it).
6. **Communities need activating twice: at boot, and again after
   proximity.** On a fresh start, a one-shot boot activation misses venues
   that haven't streamed in yet.
7. **Device actions need the entity streamed in**, so they run after the
   proximity wait.
8. **Proximity anchors must be device entities** (a door, an alarm, a
   dataterm), not workspots. A workspot anchor never fired at Clouds.

**People**

9. **Pick community phases by their workspot, not by their name.** A phase is
   a set of spots, and each spot plays a workspot animation.
   - `start`, `bar`, `end` and similar phases usually use `routine\...`
     workspots (sit, lean, use a tablet).
   - `hostile`, `after_*` and lockdown phases use
     `generic__stand_ground_gun__nervous__*` or `patrolling\..._agitated_shuffle`.
     NPCs on those look alert, crouched or "sheltering", even when not hostile.

   At Clouds, `after_woodman` looked harmless by name but is the
   post-interrogation lockdown. See §4.2 for how to check.
9a. **Entry `None` with phase `None` and `Activate` switches on a whole
    community**, every entry in its initial phase (`entriesInitialState`).
    It is not a reset. The Totentanz DJ and crowd run this way
    (`#com_totentanz`). The catalogue marks these `whole_community: true` and
    lists each entry's initial phase, so check their postures there.
10. **Drop combat, hostile, scene, cutscene and interrogation phases** unless
    one is chosen on purpose and its workspot is checked. Example: Woodman's
    `q105_interrogation_friendly_start` spawn set is idle behind his desk.
11. **Named NPCs often come from spawn sets, not communities.** Woodman is
    `#woodman`, Hansen is `#kurtz` / `q303_restaurant_host`. Copy vanilla's
    exact reference, entry and phase. The cast layer (`cast_and_hubs.json`)
    holds city-wide named NPCs; venue phases hold venue staff.

11a. **Population priority (owner rule).** When an area has to cap how many
    groups are active (spawn budget, performance, overlapping venues),
    keep combat groups first: netrunners above all, then other fighting
    groups (guards, security, gangers, soldiers, police), then civilians
    (staff, patrons, crowds). Combat groups still use relaxed, non-hostile
    phases. The catalogue tags each entry with `role` (`netrunner`,
    `combat`, `civilian`, `vehicle`) from its character record name.

**Doors and devices**

12. **Door policy** (updated 2026-12-02, global blacklist-only rule in
    `World/DoorPolicy.reds`, gated by fact `na_door_policy`):
    - **Every real `Door` in Night City that is not behind an active skill
      check, not a purchasable/excluded apartment door, and not in the lore
      exclusion blacklist is made closed-but-openable.** Never `ForceOpen`.
    - **Exclusions left strictly vanilla** (`NeonAscendancy_DoorExclusionHashes`
      in `World/DoorScope.reds`, generated by `tools/venue-proposals.py
      door-scope`):
      - Lore-sealed proposal `door_exclusions` and `excluded`/`deferred`
        venues (Cynosure, Space Force One, Hanako's suite, Judy's flat, etc.).
      - V's apartment doors: the 4 `dlc6_apart_*` purchasable apartments
        (Corpo Plaza, The Glen, Northside, Japantown) stay locked until
        bought, and V's H10 front door (`#q001_door_v_flat`) stays on vanilla
        `mq000` so its interior lock toggle keeps working. At runtime,
        `CanPayToUnlock()` and `ApartmentScreenControllerPS` parents are
        also skipped automatically.
      - Non-interactive doors: `EDoorType.PHYSICAL`, `MovableWallScreen`,
        and doors with neither side `INTERACTIVE`/`AUTOMATIC` (`NONE` or
        `REMOTELY_CONTROLLED` on both sides — never unsealed or touched).
    - **Lift doors** outside lift exclusions are only enabled, powered, and
      switched `ON` — never unlocked or unsealed.
    - **Active skill-check doors (`HasAnySkillCheckActive()` — Body, Tech,
      Hacking)** keep their lock and skill check intact. If they ship dead
      (`DISABLED`/`UNPOWERED`/`OFF`), Pass 1 wakes them into `ON` and waits
      0.5 s so vanilla registers the skill check before Pass 2 runs.
    - **Two hard lessons baked into `DoorPolicy.reds`:**
      1. **`ActionQuestForceEnabled()` and `PowerDevice()` can leave a door
         in `EDeviceStatus.OFF`**, where `DoorControllerPS.GetActions()`
         returns `false` (zero prompts). Always pair `ActionQuestForceON()`
         when waking any disabled/unpowered/OFF door (matching lifts in
         `DeviceOverrides.reds`).
      2. **Body force-open (`ActionDemolition`) calls `ForceDisableDevice()`
         on completion** (`doorController.swift:966`) so the pried door stays
         permanently open, and `Door.OnGameAttached()` re-fires 7–11x on
         nearby doors. Track processed entities strictly on the main gameplay
         thread (`m_processed`, never mutated on streaming worker threads)
         and skip any door that is `IsOpen()`, `IsBusy()`, or has
         `DemolitionPerformed()`/`EngineeringPerformed()`/`HackingPerformed()`
         or resolved skill checks so re-attaches never re-enable or glitch
         a Body-forced door.
    - Every non-trivial decision logs `DoorPolicy: ...` in
      `red4ext/logs/neonascendancy-*.log`. Venue specs list only
      `door_exclusions` (rooms that must stay shut) and `door_notes`.
13. **Lifts work everywhere** (owner decision 58, 2026-11-27): no area is
    out of reach unless it has strict lore implications we cannot remove
    (the Space Force One crash site, the Cynosure bunker). At runtime every
    lift car and floor terminal is enabled, powered, switched ON (a car
    only moves when ON, and `ForceEnabled` leaves a disabled car OFF) and
    has its authorization turned off, and every lift door is enabled and
    powered
    (`DeviceOverrides.reds`, `DoorPolicy.reds`). Never write a lift, floor
    terminal or lift door as "kept vanilla" in a venue entry. Floor access
    comes from the floor terminals (`liftController.swift`,
    `GetFloorAuthorizationFromSlaves`), so a keycard-only floor opens too.
    The exceptions are lift groups of excluded and deferred venues, plus
    `data/venues/lift_exclusions.json` for any other lore-sealed lift;
    `door-scope` grows each to its whole group (car, terminals, lift doors)
    from the world device registry. A single floor stays vanilla when
    vanilla never makes it usable (owner, 2026-11-27: if no vanilla state
    or quest, base game or Phantom Liberty, ever enables a lift entry, it
    leads somewhere never designed to be entered): a `floors` entry in the same file, grown only to that
    floor's lift doors. The policy never shows a hidden floor or activates
    an inactive one, so those stay as vanilla leaves them.
    **A raid enters by lift when the defended floor is cut off from the
    street** (E-SYS-10, lead, 2026-11-30). Server room: guards at z -25,
    street 44 m above, only the venue's own lift from the plaza (z 27.3) to
    the basement lobby (z -21). Lift floor z is the floor terminal's z less
    ~1.5 m: the terminal is a wall panel, and the car rests 1.5 m below it
    (median over 122 audited lifts). A lift link's ground floor is the floor
    nearest the staging road and its target the floor nearest the guards. A
    link chosen by the breach door and the boss, both in the basement, had
    ground == target, so the raid never used the lift. An attacker the car
    carried is past the entrance waypoint, so the raid sends it on from the
    lift exit, not back to an entrance it can only reach by lift. An unpowered
    car at attach is normal: the lift policy switches it on about a second
    later, and the LiftPolicy recheck stays silent once it is on.
    An NPC standing in the car is not carried; one attached to the car's
    moving platform is (`gameMovingPlatformAttachEntity` / `DetachEntity`,
    native only, queued on the LiftDevice; vanilla quests do the same with
    `questElevator_ManageNPCAttachment_NodeType`, e.g. q303_07b's lobby
    reinforcement waves). The raid attaches the boarded wave on departure and
    detaches it on arrival; a rider still at the old floor is placed in the
    car instead. Vanilla opens a floor's lift doors only for an authorized
    user nearby (the player) and enables the off-mesh links into the car
    (it has no navmesh) for the player only, so the raid opens the doors
    where a wave boards or leaves and turns the links on for NPCs while it
    uses the lift. The car waits until no rider stands in it, at most 15 s;
    one still inside then lands in the lobby. Riders walk out to a point the
    raid probes on the navmesh (nearest walkable point to the car, on its
    floor, with a path to a defender). Never hand-pick an exit direction: a
    target off the walkable floor makes the game teleport the NPC to the
    nearest walkable spot, and the raid line's `relocated=` counts that. The
    QC grader fails the raid step on any lift-check counter (lead-decisions
    L30.7). Every move on the lift route (walk to the lift,
    rally, board, walk out) holds through combat. `ignoreInCombat = true`
    makes vanilla *drop* a move while the NPC is in combat, and the raid's
    squad shares threats: once the first wave met the guards, the waiting
    waves upstairs went to combat and stopped boarding (2026-11-30).
14. **Baked shutters are mesh (`worldCookedStaticMeshNode`), not devices.**
    Only a variant toggle opens them (Black Sapphire tower gate).
15. **Never touch journal, map pin, phone or holocall controllers.** The
    spec's `forbidden_*` lists enforce this, and `allowed_device_controllers`
    lists the non-door devices we may drive.
    A projector or other plain device that vanilla switches with
    `GenericDeviceControllerPS` is driven by a venue `doors` action
    (`controller`, `action`, `why`), like the fusebox actions at the ghost
    town. Check whether the device is a variant member first: the chapel's
    wall projectors were separate devices, so the FX variant left them on by
    day (tour 2026-11-27).

**Phantom Liberty (Dogtown)**

16a. **Check which quest roots the save actually runs.** Clean Slate redirects
    `ep1.gamedef` to its own game definition. Recent Clean Slate saves had
    `ep1_side_content = 1` and recorded `ascendancy.quest` as a quest root,
    with no `ep1.quest` root. The miner's assumption that the EP1 root is
    always available needs runtime confirmation for any venue that relies on it.
    Dogtown's street dynamic events are explicitly wired as a kept phase.
    The 2026-11-26 playtest confirmed populated streets and dynamic events,
    with no PL story, gigs, fixer calls or protest at the gate.

16b. **The Dogtown checkpoint needs its open-world phase and clearance fact.**
    Vanilla sets `ep1_side_content = 1` in `q302_04_squot.scene`.
    The fact releases node 8 of `combat_zone_gate.questphase`, which starts
    the two vehicle loops and the pedestrian loops. Clean Slate attaches that
    phase to `ascendancy.quest` with ArchiveXL, which also starts the
    attachment once on restore for older saves. The Clean Slate bootstrap
    supplies the clearance fact on older saves with Phantom Liberty installed.
    The vanilla phase owns the four vehicle barriers and the combat variant.
    The 2026-11-26 playtest confirmed vehicle scans in both directions.
    ArchiveXL's runtime log confirmed the phase attached, and the playtest
    autosave recorded one vehicle crossing into Dogtown.
    To verify in game, drive a civilian car through the western checkpoint in
    both directions and check that the scans play and the barriers cycle.
    The game increments `by_car_dogtown_crossed` and `by_car_night_city_crossed`
    on the respective crossings.

**Content that lives elsewhere**

16. The Dogtown vendors are in `ep1_vendors.questphase`, gated by facts; see
    the spec's `notes` entry `dogtown_vendors`.

**New venues from memory-only and off-map sets** (Club Atlantis and The
Hammer, 2026-12-11; details in `docs/design/new-venues.md`):

- *A memory-only club can often reopen through the variant pair its memory
  quest flips* (`var_deco_present` → `var_deco_memory`, `var_navigation`
  off), with no new geometry. Read the memory quest's variant nodes before
  assuming the rubble is baked.
- *Reach a set built off-map through a doorway transfer; don't relocate
  it.* Its navmesh, collision and spot positions are baked to where it
  stands.
- *A door ref named in a vanilla quest graph may exist in no sector* (q101's
  stage and corridor doors). Look each one up in the sector index before
  specifying device actions on it.
- *`--check` builds are deterministic per CR2W resource, not per `.archive`
  container* (WolvenKit pack metadata changes). Compare a resource manifest,
  not archive hashes.

## 4. Finding the data

Extracting game data uses the pinned WolvenKit CLI
(`~/.cache/neon-ascendancy/wolvenkit-10.0.0-beta.1/WolvenKit.CLI`, run with
`DOTNET_ROLL_FORWARD=Major`). Never commit extracted files. Local extract
locations are listed in `AGENTS-LOCAL.md`.

### 4.1 Quest phases

Extract the `.questphase` files from the base and EP1 archives, then
`convert serialize` them to JSON. For a venue:
- collect the prefabs it instantiates. A phase declares them in two places:
  its own `phasePrefabs`, and `phaseInstancePrefabs` on each
  `questPhaseNodeDefinition` in a parent graph (instantiated while that node
  runs). Open-world sections such as `#loc_q000_border_crossing_openworld`
  load the second way, often behind `q000_done`, which the clean slate never
  sets. The catalogue marks each prefab's `kinds` (`phase`, `instance`);
- collect every `questCommunityTemplate_NodeType`
  (`spawnerReference`, `communityEntryName`, `communityEntryPhaseName`,
  `action`);
- collect every spawn set, device action (`deviceControllerClass`,
  `deviceAction`, `objectRef`) and variant toggle;
- note which phase owns each item. That phase's name says what it's for
  (setup, mood, combat, leave).

### 4.2 Community definitions and their workspots

1. **Entries and records.** Community templates live in
   `always_loaded_1.streamingsector` as `worldCommunityRegistryItem` (entries,
   `characterRecordId`, phases, `entriesInitialState`). Find the right one by
   searching for an entry name.
2. **Spots.** The matching `worldCompiledCommunityAreaNode` (same sector,
   same `communityId` hash) maps each entry and phase to `spotNodeIds`
   (`worldGlobalNodeID` hashes).
3. **Workspots.** Convert the venue's sectors and match the
   `nodeData[*].globalNodeId.hash` values. `nodes[nodeIdx]` is a
   `worldAISpotNode` whose `spot` names the `.workspot` file. That path
   decides rule 9.

Sector buffers are compressed, so byte-grepping `.streamingsector` files for
hashes or names finds nothing. Convert them first.

If a scan over the extracted sectors hangs at 100% CPU (mostly kernel time),
suspect one damaged copy, not the tool. On 2026-11-25 one file's reads ended
at 36 KB of its 194 KB, and every reader (grep, ripgrep, Python) spun on it
forever. Find such files with a per-file timeout:
`find . -name '*.streamingsector' -print0 | xargs -0 -P8 -n1 sh -c 'n=$(timeout 5 cat "$1" | wc -c); [ "$n" = "$(stat -c %s "$1")" ] || echo "$1"' _`.
Move the bad file aside and re-extract it from the game archive.

### 4.3 Which sectors belong to a venue

`all.streamingblock` (base and EP1) lists every sector with its category,
`questPrefabNodeRef` and variants. Filter by the venue's prefab path.

### 4.4 Mapping an in-game object to a ref

The look-at logger prints an entity's 64-bit id. Static entity ids are the
FNV-1a 64 hash of the node's full ref path with the `#` characters removed
(`NcHashNodeRefPath` in `native/plugin/Main.cpp`). Hash the `nodeRefs` of the venue's sectors and match the id. The
Afterlife back-room door was found this way.

### 4.5 In-game evidence

- `lookat.log` (in the CET probe folder): class, id, appearance, position,
  PS state, door open/locked/sealed, `skillCheck`, `quickhack`, `authValid`,
  and NPC record and affiliation.
- `red4ext/logs/neonascendancy-*.log`: `VariantToggle[...]` breadcrumbs,
  `VenueProbe[...]` and `Dataterm[...]` lines.

### 4.6 Patrol routes

A node's guard patrols come from three sources, merged by
`tools/extract-node-anchors.py` into `node_anchors.json` `patrol_splines` in
this order (lead decision L9): `vanilla` spline routes, `authored` routes from
`data/territory/patrol_routes.json`, then `generated` nearest-neighbour chains
through the node's posts while it is under its route target. Vanilla splines
are first name-filtered to ground guard walks (a patrol or guard-role word, no
exclusion word); the drops stay in `vanilla_patrols.json` under `dropped` with
a reason. Each node keeps at most its route target: authored first, then the
longer patrol-named vanilla routes that do not duplicate a kept route, then
generated. A vanilla route the node does not keep stays in
`vanilla_patrols.json`, never lost. A lore boss's `boss_seat` likewise comes
from the person's vanilla community entry and phase, not from this file.

Under L18.4 a generated route chains **inside on-duty** posts only, a vanilla
spline counts only when its ref path is under the venue's own prefab tree, and
a `perimeter` route stays within 12 m of a breach point (a deeper vanilla walk
is relabelled `interior`). Authored routes are kept as written, so an author
can still put a guard on a yard or roof walk with a reason.

To author a route:

1. **Pick a node and walk it.** Read the node's `guard_posts`, `boss_seat`,
   `breach_points` and `interior_waypoints` in
   `data/territory/node_anchors.json`. Choose 2–8 points a guard would
   actually walk: door → stairs → boss approach, a casino floor loop, or a
   perimeter loop outside the breach.
2. **Stand every point on something vanilla.** Each point is
   `{"pos": [x, y, z], "stands_on": "<what it is>"}`. `stands_on` names the
   vanilla spot, guard post or device the point sits on — copy the post's
   `source` (`sector:…streamingsector#<globalNodeId>` or `community:…`) or the
   device ref. A free position is allowed only with `"stands_on":
   "recorded"`, for a walk the CET probe recorded in play.
3. **Give it a `kind`, `mode` and `why`.** `kind` is `perimeter` (outside,
   past the breach), `interior` (rooms and corridors on one floor) or
   `approach` (towards `boss_seat`). `mode` is `loop` (the last point is within
   15 m of the first) or `pingpong`. `why` says what the guard is doing and
   why the walk is sane.
4. **Set the node's patrol budget if the default is wrong.** The default
   route target is `ceil(patrol_units / 3)`, where `patrol_units` is the
   middle of the size's headcount range times its patrol share (L9); a
   `very_large` node also gets one route per guard floor. Override it per node
   in `patrol_routes.json`:

   ```json
   "nodes": {
     "loc_arasaka_tower": {"routes_target": 6, "why": "one route per guard floor"}
   }
   ```

   The extractor only generates routes up to the target (above or below the
   default), and generates none where vanilla routes already cover most posts
   within 10 m. Routes are never hand-edited in `node_anchors.json`.
5. **Validate.** `python3 tools/extract-node-anchors.py` must accept the file
   and `--check` must pass. An unknown node, a route under 2 points, a leg
   over 40 m, a bad `routes_target` or a missing `why` fails the build.

**Lesson (scav den QC, 2026-11-29): never post a guard on a homeless
workspot.** The garrison seats units on a post's `spot_ref` workspot, so a
post on `crowd_ws_homeless_pee` or `..._trash_container__search` has a scav
guard peeing or digging in a bin. The extractor reads the spot's world-path
leaf and treats `homeless`, `beggar` and `junkie` spots as crowd only
(`CROWD_ONLY_PATH_WORDS`); 187 posts in 63 nodes moved off them with no
capacity deficit. Wrecked cars and other set dressing are baked static mesh:
the probe's look-at logs them as `LOOKAT nothing`, so mark them with a
playtest note (it stamps the position) instead.

## 5. Checklist for a new venue

1. Find the vanilla phases that own the venue (§4.1). List prefabs,
   communities, spawn sets, devices and toggles.
2. Check prefab ownership against kept vanilla phases, `cast_and_hubs` and
   other venues (rule 2).
3. Resolve every ref; use full `$/` paths for untagged nodes (rule 3).
4. Choose community phases by workspot (rules 9–10).
5. Classify each door against the door policy (rules 12–13).
6. Pick a device as the proximity anchor (rule 8).
7. Set `debug_fact_prefix` and add it to `VenueProbe.reds`.
8. Author the node's patrol routes if vanilla splines do not cover it
   (§4.6), and set `routes_target` when the default budget is wrong.
9. Build, run `--check` and `tools/verify.sh`, deploy, then read the
   breadcrumbs and the look-at log in game.

## 6. Venue catalogue and walkthroughs

Two local tools feed venue research. Their output is never committed;
`AGENTS-LOCAL.md` records where it lives.

- **`tools/fetch-wiki-walkthroughs.py`** downloads the Cyberpunk wiki's quest
  and location pages (main jobs, side jobs, gigs, minor jobs, minor
  activities, district locations, stores, vendors, apartments) as raw
  wikitext, plus `index.json`. GameFAQs guides are from 2021 and refuse
  automated downloads, so the wiki is the walkthrough source. Quest pages
  carry `baseid` (e.g. `q105_02_jigjig`), which joins them to quest phases.
- **`tools/mine-venues.py`** builds `catalog.json` from the extracted quest
  phases, the community registry, the streaming blocks and (after the
  `sectors` stage) every converted sector. One record per venue (top-level
  location prefab, sibling sub-prefabs merged):
  - owning quests and phases, and matching wiki pages;
  - prefabs, community activations (with character record, spot count,
    workspots and posture), spawn sets, device actions and variant toggles,
    each with the phases that own it;
  - `community_options`: every phase each used community entry defines, with
    its posture and workspots and whether vanilla activates it. Pick ambient
    phases here (rule 9). The relaxed choice is often a phase no quest
    activates, such as Clouds' `guard_vipentrance_01/start`;
  - `posture: unknown` means no spot map was found. About 1,700
    communities, mostly Phantom Liberty, have no community area node in any
    converted sector (where their spots live is still open), and some
    vanilla quests activate phases that do not exist. Check those on the dev
    tour;
  - `venue_inferred: true` on items whose ref is not yet resolved to a path
    and was attached to the venues its phase touches. Treat those as
    unverified until the `sectors` stage has run;
  - `anchor_candidates`: up to five named devices within 150 m of the venue's
    spots, nearest first, as full paths, for venues vanilla drives no
    device at. The builder accepts `$/` anchors;
  - `tier`: `individual` (one research agent each: an authored location used
    by a main job, side job, minor job or gig, with people, devices or
    sections to restore) or `batch` (open-world areas, hustles, apartments,
    small sites; several per agent). Owner decisions in
    `data/venues/triage_overrides.json` replace the tier with `excluded`
    (no research) or `deferred` (a later dedicated pass).

  Stages: `phases`, `communities`, `sectors` (slow: converts every sector
  holding spots, devices or community areas; resumable), `catalog`.

  Four sectors refuse WolvenKit 10.0.0-beta.1 conversion. Three hold device
  data cooked with older class names (`APChallangeContainer`,
  `DemolitionContainer`) where the current game classes declare
  `HackingContainer` and `EngDemoContainer`. The game tolerates the
  mismatch; WolvenKit's strict RTTI check refuses the file. The fourth (EP1
  `exterior_-40_-38_0_0`) fails inside WolvenKit's own JSON step. None of
  the four holds community areas; they cost a few devices and spots.

- **Empty venues get no entry.** A venue that is intact and empty in
  vanilla, or already filled by kept phases, has nothing to restore. The
  builder rejects an entry that declares nothing, so `approve` skips it and
  `check` warns (lesson from Dry Creek, wave 11). An access question about
  it goes in `data/venues/access_checks.json`; `tour_checks.json` is parked.
- **Legacy community actions.** Vanilla writes some community actions as
  `questLegacy_NodeType` (same fields as `questCommunityTemplate_NodeType`).
  The miner reads both; any new tool that scans community actions must too
  (lesson from 7th Hell, wave 11).

- **Tag aliases in sector refs.** A sector `nodeRefs` entry can read
  `<path>;#tag`. The node's id is FNV-1a 64 of `<path>` alone, `#` removed
  (checked against `globalNodeId`, 324 of 324 refs in one sector), and
  `#tag` is its name. The miner used to index only paths ending in `#tag`,
  so 150 quest-driven doors (Jacked and Coke's front door, the q112 safe
  house entrances, the H6 lift) never reached the door scope (wave 12).

- **Name collisions drag in other venues' cast.** q003 tags generic TV
  prefabs `#tv_1_q003`, so any venue with the same TV prefab inherits All
  Foods' spawn sets (DumDum, Jackie, Royce) as `venue_inferred`. Treat those
  as noise: check every `venue_inferred` spawn set's own quest before
  keeping it (waves 11-13: Cytech, the Kenmore Diner, Dry Creek).

- **An anchor inside an off-by-default variant never resolves.** If a
  venue's only device sits in a quest variant that stays off (the Kabuki
  container yard's GPS trackers in `during_sts`, the Kenmore Diner's camera
  in its DLC range), the proximity wait never fires and only the boot
  activation runs. Anchor on the nearest ungated device instead, even a
  building away, and widen `proximity_anchor.within` to cover the venue
  (`approve` honours it). If none exists, add a fresh-start tour check
  (wave 15).

- **A kept vanilla phase can undo a venue's variant toggles.** Boot order
  between phases is not defined. `cct_dtn_phase` hides the North Oak
  yacht's whole party layout at boot, and the venue showed it at boot too,
  so there was sometimes no yacht at all. The builder now re-issues every
  venue's toggles after its proximity wait, so ours land last. When
  proposing a toggle, check the catalogue `toggles` owners for a kept phase
  that sets the opposite value (leg 1 tour).

- **An empty authorization module is not a way in.** The policy counted
  any authorization module as "another way in" and kept the lock, but many
  quest doors ship a module with no keycard or password (Shank's, the
  Nighthawks safehouse). It now asks `IsAuthorizationValid()` (leg 1 tour).

- **Lift doors only get enable and power.** Their lift and floor
  terminals open them; unlocking one can leave it open on a floor the car
  has left. An owner override still unlocks one (the Wellsprings lobby).
  Every lift door outside a lore-sealed group is in the policy's scope,
  catalogued or not (rule 13).
  A lift that looks doubled is usually two door entities in one shaft, one
  of them still quest-locked, not a second prefab.

- **One-sided doors.** A door typed interactive on one side and remote or
  none on the other opens only from inside (the Berkeley Ave junk shop).
  For an owner override the policy gives both sides the usable type; never
  for shutters or lift doors.

- **Vendors need their scenes.** A stall's trade interaction runs through
  its vendor scene; the spawn set alone gives a vendor you cannot trade
  with. `dogtown_vendors.json` `scenes` starts each stadium stall's scene.

- **Dead quest marks.** Some devices bake `markAsQuest` and a forced
  personal link for a gig step we never run (yellow icon, V freezes on
  jack-in). List them in `data/venues/device_quest_marks.json`;
  `DeviceOverrides.reds` clears both when the device attaches.

- **Hustle set pieces leak into neighbouring venues.** NCPD hustle
  dressing (bodies, clue props, armed mines) is often on by default, with
  only an unkept cleanup phase hiding it. Toggle the hustle's own loot and
  devices variants to vanilla's post-hustle values (the pump station).

- **Tour stop radius.** A `tour_stop` pins the scan to 40 m unless it
  sets `radius`; a spread-out venue needs a larger one (Pacifica mall).

- **Lifts are not doors** (sweep 2026-11-27). The door policy only touched
  `Door` entities, so lift cars (`LiftDevice`) and floor terminals
  (`ElevatorFloorTerminal`) a skipped phase would enable or power stayed
  dead, and their doors with them: H10's apartment lift, the netrunners'
  den, the Haven clinic, the braindance studio. Rule 13 now covers every
  lift; `LiftPolicy:` lines in the native log show what it changed.
- **Windows are doors, scope is not.** `Window` extends `Door`, so the
  policy and owner overrides reach a `WindowControllerPS`; but `door-scope`
  keeps only `DoorControllerPS` rows, so a window a street story powered
  needs an override (the Little China dojo's roof windows).
- **Most blocked devices are fine.** Of the 193 the first full sweep
  flagged, about 30 needed a fix: the rest were vanilla-locked rooms,
  display doors and shutters, or close pairs of floor terminals. Triage
  each against its sector node and the phase that drives it before
  opening anything.
- **A lift can carry several controller states.** Its node's instance
  data overrides each controller component of its `.ent` template (two or
  three on the common, industrial and megabuilding lifts, keyed by cruid
  in `CruidDict`), and they can disagree. Only the component the template
  names is live; reading the first chunk got four lifts wrong. The lift
  audit (2026-11-27, `research/lifts/` in the extract cache) has the
  per-template choice and scripts that index every phase device action
  and read each lift device's live state.
- **A plain world node with no variant needs a world deletion.** Some objects
  the owner's rules remove (the stripped Colby at the Wellsprings auto shop)
  are ordinary `worldEntityNode`s in a base sector, outside any variant
  group. List them in `data/venues/world_deletions.json` by sector, global
  node id, type and template, never by index. The owner logs a look-at on an
  object to remove, or the tour probe logs `quest_objects`; the lead runs
  `tools/world-deletions.py add <entity-id> --venue loc_<code> --why "<reason>"`
  or `tools/world-deletions.py add --from-tour <tour.log>`. The tool resolves the index from a fresh conversion
  and writes ArchiveXL `nodeDeletions` into the world archive's `.xl`.
  ArchiveXL refuses the sector patch if the node count or type changed (a
  game patch): rerun the tool then. Use it only when no variant, prefab or
  device action can do the job (owner, 2026-11-27). **The count and the index
  are both in the node-setup array, not the chunk array** (S19, 2026-11-30):
  ArchiveXL patches `compiled.buffer.nodeSetups`, so `expectedNodes` is that
  array's length and a deletion's `index` is a position in it
  (`App::WorldStreamingExtension::PatchSector`). WolvenKit serialises the
  array as `nodeData`: its length is the count (usually ~2.5x the length of
  `nodes`, because instances share chunks) and each entry's `nodeIdx` is the
  shared chunk in `nodes`. An index taken from `nodeIdx`, or a count taken
  from `len(nodes)`, refuses every sector ("The target sector has N node(s),
  but the mod expects M") and nothing is deleted. Deleting one instance is
  safe even when its chunk is shared; only that node setup is zeroed.
- **The catalogue's tiers are as old as the last mining run.**
  `load_catalog` applies `triage_overrides.json` on top, so a venue the
  owner excluded since then drops out of the door scope and keeps its lifts
  vanilla without a re-mine (the crash site, the bunker, the Spidertank
  hall had stayed in scope).
- **Catalogue paths can carry a `;#tag` suffix.** The entity id hashes the
  path without it; `door-scope` strips it (it hid the braindance studio's
  two doors). The miner can also record a stale prefab name (the shrine's
  `prefab2FYTMBQ` rows, real `prefab62JAV6Q`), which makes a phantom id:
  check the id against the sweep or look-at log before trusting the scope.

## 7. Dev tour, sweep and playtest notes

**Current workflow (owner, 2026-11-28).**
Run the CET probe's **Sweep all stops** in a dev session. It visits every
positioned stop, waits for streaming and logs NPCs, devices, quest objects and
arrival measurements to `tour.log`. Missing fields in older logs cannot establish that a
light or lift is on, or that a player fell.

Run `tools/sweep-check.py` to write `sweep-violations.md` and
`sweep-violations.json` under `~/.cache/neon-ascendancy/extracts/venues/`.
Use `--log` and `--out-dir` for a copied log and scratch output, and `--since`
to limit a run. The report contains violations and their evidence and routes:
world deletions for quest objects and corpse containers (review corpses), door
override candidates, lift checks, venue data, or a look during play. An
unfinished sweep visit is a hang candidate; a failed arrival invalidates that
scan. The optional garrison check is disabled until dynamic garrisons exist.
Rules and allowlists live in `data/venues/sweep_rules.json`; lift exceptions
remain in `data/venues/lift_exclusions.json`.

The per-area node tour is retired. The owner checks appearance and notes
issues during normal play using the look-at and playtest note hotkeys. The
**access tour** remains for door, lift and route checks; save its checklist
and use `tools/venue-tour-report.py` for those results. Stops come from
`tools/venue-proposals.py tour-stops`; regenerate after approval changes.
A venue without a position cannot be swept until it has a `tour_stop`.

The detail below is how the tools work.


Dev-only tooling in the CET probe (`tools/probes/neon_probe.lua`). Deploy with
`tools/deploy-probe.sh` after `tools/install-dev-cet.sh` has installed CET.

- **Stops** come from `tools/venue-proposals.py tour-stops`. It writes
  `tools/probes/tour_stops.json` and `.lua` with every hand-built and approved
  venue with a known position, plus the scan radius and expected characters.
  Approved entries use the catalogue key from their filename because short
  refs can recur at unrelated venues. The generator uses the people's spots
  or the anchor device. To use a safer arrival point or fill a missing
  position, set `tour_stop.position` and record its vanilla node and sector in
  `tour_stop.source`. Approval copies this field from the proposal into the
  venue entry. Regenerate after every approval wave.
- **Tour** (hotkeys "Neon: tour start/resume", "Neon: tour skip stop",
  "Neon: tour stop"; console `p.tour_start("code")`). It teleports to each
  stop, waits 20 s for streaming, then writes one JSON line per stop to
  `tour.log`: every NPC in the radius with record, affiliation, high-level
  state, stance, workspot, attitude and dead flag, plus the expected records
  it did not find. Node, hub and sweep scans also log quest-marked loot and
  vehicles, and corpse containers, as `quest_objects`. The owner can log a
  look-at on a wreck or other object to remove; the lead uses its entity id
  with `tools/world-deletions.py add` (or imports quest objects with
  `add --from-tour <tour.log>`). Review corpse candidates individually. Run it in a dev session (dev debug arms the venue gate and
  the door policy).
- **Three tours** (owner, 2026-11-27). The rules in
  `docs/design/venue-node-policy.md` settle lighting, quest dressing,
  attitude and the cast, so a venue needs one look:
  - **Node tour**: retired on 2026-11-28 (the owner QCs in play; the sweep
    checker covers the rules). It stays in the panel for a single venue.
  - **Hub tour**: the neutral hubs, the same checkbox.
  - **Access tour**: `tools/probes/access_stops.lua`, one checkbox per door
    override (`door_overrides.json`) and per lift, floor or route check
    (`data/venues/access_checks.json`), grouped by place, no NPC scan.
  - Civilian venues get no tour; the sweep still visits every stop.
  Start each from the probe panel ("Node tour", "Hub tour", "Access tour").
  A tour never moves on by itself: if a teleport misses a stop, it waits
  there with the checklist open. Starting a tour again resumes it, skipping
  stops already saved on that tour (read from `tour.log`).
  Tick what works, then "Save + next stop"; anything left unticked goes to
  `tour.log` as a problem and the tour report lists it (access problems in
  their own section). "Checklist here" opens the nearest venue's checkbox
  anytime. A check worth asking again goes in `access_checks.json` (access)
  or stays a venue's single look; agent open questions no longer reach the
  tour.
- **Sweep first, tour second** (owner, 2026-11-26: 28 hand-toured stops
  took hours, mostly on doors and lifts). "Neon: sweep start/resume" or the
  panel's "Sweep all stops" visits every stop unattended, including toured
  ones, with god mode and invisibility on, and no checklists. On top of the
  NPC scan it logs every door, lift and lift terminal in the radius with
  its raw state (power, lock, seal, valid authorization, skill check,
  quickhack, lift door, side types). The report then flags `STUCK` (doors
  the policy or an override covers that still stop the player),
  `BLOCKED-UNSCOPED` and `DUPLICATE` (two devices of one kind within
  0.75 m), and ends with one table of devices to fix. Fix those in a batch,
  then hand-tour only the flagged stops and the things a script cannot
  judge (lore, lighting, a pose, whether it reads as normal business).
  Toured stops are listed in `data/venues/tour_done.json`; the tour skips
  them and the sweep does not. Venues without a known position (28) are
  not swept; give them a `tour_stop`.
  One place gets one stop. `tour-stops` drops a hand-built stop that lands
  inside an approved stop's radius for the same venue: Totentanz was toured
  twice on 2026-11-27. A hand-built entry the catalogue matches under
  another venue's key names its venue in `classification_id` (Black
  Sapphire matched the q304 tower).
- **CET events in the probe:** CET keeps one callback per event per mod, so
  a second `registerForEvent` for the same event silently replaces the
  first (the tour's `onUpdate` broke noclip). Register handlers through the
  probe's `on(event, fn)`, which fans one CET registration out to all of
  them.
- **Notes** ("Neon: playtest note"). The hotkey stamps the position and the
  nearest stop; open the CET overlay, type the note and press Save. Notes go
  to `notes.log`.
- **Report**: `tools/venue-tour-report.py` combines `tour.log`, `notes.log`
  and the native log's `DoorPolicy:` lines (which carry door positions) into
  `~/.cache/neon-ascendancy/extracts/venues/tour-report.md`. One section per
  stop; flags EMPTY, ALERT, HOSTILE, NO-WORKSPOT, DEAD, QUEST, MISSING, DOORS, NOTES,
  PROBLEMS and UNCHECKED (checklist items marked Problem or left unmarked).
  Fix what it flags, record the lesson here, and subtract what the owner
  marks as wrong.
- **2026-11-29 garrison & anchor lessons (L22 / `venue-garrison-pass-decisions.md`):**
  - *Standing on chairs (`workspots=0/7`, `1/9`, `2/7`):* Any `worldAISpotNode`
    in a `quest_*.streamingsector` whose prefab is neither in mod `phasePrefabs`
    nor unconditionally instantiated by `kept_depot_phases` fails
    `ResolveNodeRef` at runtime, leaving the spawned NPC standing on top of the
    chair. Never emit `spot_ref`s for unloaded quest prefabs, never double-book
    an active `layer: "static"` workspot, and exclude `hobo`, stall vendors
    (`fluff_vendor`, `market_stall`, `kiosk`, `stall`, `dj`, `bartender`),
    `prostitute`/`joytoy`, foreign-venue prefabs, and `*_reinfo_*` street
    reinforcements in `tools/extract-node-anchors.py`.
  - *Multi-level breach/teleport hijacking:* Registry doors selected by radius
    alone picked No-Tell Motel doors 15 m above Kabuki Container Yard; filter
    breach doors to the venue prefab tree / `|z - area.z| <= 6` and guard
    `tools/qc-plan.py::entrance()` with `|z - area.z| <= 4`.
  - *Disabled elevator floor terminals:* When `LiftDevice` attaches ON while its
    slave `ElevatorFloorTerminalControllerPS` instances are baked `DISABLED`
    (All Foods `#q003_maelstrom_elevator`), check `IsDisabled() || IsUnpowered()`
    and schedule a 1.0 s `DelayCallback` (`NeonAscendancy_LiftPolicyRecheck`,
    matching `DoorPolicyRecheck`) to recheck the device and wake slave floor
    terminals via `GetImmediateSlaves()` on the main gameplay thread. **Never**
    call `GetImmediateSlaves()` synchronously inside `Device.OnGameAttached()`:
    `OnGameAttached` runs on a streaming worker thread (even vanilla
    `LiftControllerPS.GameAttached()` defers via `RefreshFloorDataEvent`).
  - *`OnGameAttached()` runs concurrently across streaming worker threads
    (2026-11-29 H10 entry crash):* Never lazily initialize or mutate shared
    `ScriptableSystem` arrays (`array<String>`, `array<Uint32>`), `PlayerPuppet`
    fields, or call `DeviceSystem` graph queries (`GetImmediateParents()`,
    `GetImmediateSlaves()`) synchronously inside `Device.OnGameAttached()` or
    `Door.OnGameAttached()`. Concurrent lazy assignment of `m_questMarks` on
    `NeonAscendancy_DeviceOverrideSystem` raced `CArray<CString>::Copy` against
    `red::DynamicBuffer::ResizeBuffer`, crashing 3-for-3 ~350 ms after entering
    H10 (`av=WRITE 0x14303ff60/78`). Always populate lookup arrays once on the
    main thread in `ScriptableSystem.OnAttach()` / `OnRestored()`, keep
    worker-thread lookups strictly read-only, and hop mutations/graph queries to
    the main gameplay thread with `DelaySystem.DelayCallbackNextFrame()`.
  - *Quest prefab ownership collisions deadlock teleport streaming:* Adding a
    prefab already instantiated transitively by a kept vanilla phase or as a
    child of another venue's `phasePrefabs` (2026-11-29: `#loc_quest_totentanz`
    added to `loc_sq011_totentanz.json` collided with both its parent
    `#loc_sq011_totentanz_openworld` in `venue_phases.json` and kept vanilla
    `open_world_global_commuinity_phase` → `wat_nid_phase.questphase`) causes
    severe new-game lag in H10 and deadlocks Cyberpunk's teleport streaming
    barrier (`tdil=true`, `sim_t` frozen on a solid black screen before the
    loading bar). Check both transitive kept phases and ancestor/descendant
    prefab paths before adding any new entry to `prefabs`.
- **2026-11-30 S12 lessons (door scan coverage, boss seats, un-convertible sectors):**
  - *A new sweep's `LOCKED_DOOR` list can be scan coverage, not a regression.*
    The 2026-11-30 auto-sweep surfaced four Watson doors that no earlier run's
    targeting scan returned; the native log has no `DoorPolicy:` line for any of
    them and none is in `DoorScope.reds`, so nothing new streamed in and no state
    changed. Triage by the entity template and the earlier sweep reports before
    opening anything: a `single_door` on an abandoned motel's first-floor walkway
    beside an empty room (S2-north-west: DRESSING), a `shutter_window_w250`
    roller/window shutter in its closed resting state (S2-north-west: DRESSING),
    a `double_door_freight_e` container-shed door that is not the yard gate
    (S1-watson: DRESSING), and a sealed `gate_1` garage vehicle gate beside the
    powered plaza entrance door (S1-watson: VANILLA). All four are in
    `sweep_rules.json` `ignored_doors` with those reasons. A door-registry hit
    near the venue floor is a heuristic, not proof of a passage: the container
    yard's two freight doors are picked as `breach_points` and are still dressing.
  - *A generated boss's seat can be a street decoration below the venue.*
    `hustle_wat_nid_02` has no sit spot on its yard floor; the generated-boss
    fallback took the "deepest sit spot" — a
    `master_generic__sit_chair__sit_around` seat on a `decoset_sofa` in the base
    `wnid_03_c_env` subdistrict prefab at z 18.15, 7.85 m below the yard
    (z 26.0) and outside the venue's own tree. The boss is spawned there and
    never enters it: `Garrison.WorkspotFail: reason=not_seated`, with no
    `unresolved spotRef`, so `ResolveNodeRef` succeeds and the engine leaves the
    actor standing. `not_seated` without an `unresolved spotRef` means the seat
    exists but the actor never enters it; check the seat's prefab, floor and
    workspot kind, not just resolution. E-SYS-6.1 (an open-world
    crowd/decoration seat outside the venue tree is never a garrison seat) covers
    the case, but `is_ambient_crowd_workspot` does not recognise
    `*_c_env_*`/`decoset_*` furniture. Fixed generically (E-SYS-9.1): a
    generated boss takes a seat outside the venue tree only within 6 m of its
    posts' median floor.
  - *A quest-marked shard case in an un-convertible sector cannot be deleted.*
    Ho-Oh's `shard_case_container_entropy_c` at (-1033.68, 1357.06, 6.51) falls in
    `exterior_-17_21_0_0.streamingsector`, one of the four sectors pinned
    WolvenKit 10.0.0-beta.1 refuses (`APChallangeContainer` vs
    `HackingContainer`); the refs index marks the sector `unconverted` and it has
    no prop-census rows. `tools/world-deletions.py add` therefore refuses it
    ("not found in census"), and ArchiveXL needs the node index from a fresh
    conversion. It stays until the sector converts or a variant toggle can hide
    it; it is not a dynamic spawn.
  - *Grade a named run with `--native-log`.* A later boot-only log with no
    sweep made the runtime gates read clean (2026-11-30: a 02:25 main-menu log
    turned 33/35 into a false 34/35). `tools/qc-sweep-report.py` now picks the
    newest log in which a node streamed in (E-SYS-9.5); still pass the log named
    in a batch brief when grading an older run.
- **2026-11-30 S16 lessons (step-to-step scan coverage, foreign-prefab doors,
  grader attribution):**
  - *Two QC steps at the same centre, radius and player position can scan
    different devices.* On the 11:06 run the boss-seat-test's `TSQ_ALL` scan
    returned 36 devices at 11:13:36, and Lizzie's own node step at 11:20:59
    returned 0, both with player (-1167.17, 1577.61, 26.92), centre
    (-1177.35, 1566.18, 22.92) and radius 56.1. A door that appears in one
    step's snapshot and not another's is scan coverage, not a world change:
    triage by the door's prefab tree before opening or ignoring anything.
  - *A door inside the node's area radius but under a foreign location prefab is
    set dressing.* Lizzie's six `LOCKED_DOOR`s are in the Little China cell
    `wlc_05`'s `decoset_trash_hobo_spot_t` decoration set (five glass shopfront
    doors 3 m apart at z 22.92 plus a double door 8.4 m above the venue floor),
    not under `loc_q004_lizzys_nightclub_prefabMARLNHA`. L18.1's prefab test
    decides, not the radius; they carry empty authorization modules and no
    phase. They are `ignored_doors` with that reason.
  - *The sweep grader attributes a node step to the latest `StreamIn` for that
    node in the whole native log.* `loc_sts_wat_lch_01_server_room` passed
    `WORKSPOT_FAIL` on its own 11:14 visit (four units in its four workspots;
    the step failed only `stacked_pairs=1`), but a later manual press of the
    "Live raid from a sim battle" step teleported to the same node at
    11:41:59 and 12:10:46 and wrote `workspots=3/4`, then `0/4`; the report
    graded the node step against those. Read the native `StreamIn` timestamps
    against the qc.log step time before blaming anchors, and do not use the
    workspots count from a raid/combat step (units leave seats to fight).
    Exact fix, for the lead: store each native line's timestamp in
    `parse_native_log` and choose `latest_si` as the last `StreamIn` at or
    before the QC row's `time`, not `si_list[-1]`.
  - *The boss seat is also emitted as a guard post on 79 nodes and that is
    safe.* `PlanGarrisonPlacement` drops posts within `kMinSpacingSq` of the
    boss seat, so the duplicate is filtered at placement and never
    double-booked. Do not "fix" it in the extractor.
- **2026-11-30 S19 lessons (a refused deletion is silent; wider scan coverage
  reveals it):**
  - *A world deletion that never applies is invisible until the scan covers
    the object.* `tools/world-deletions.py` wrote `expectedNodes` from the
    chunk array and the deletion index from `nodeIdx`, so ArchiveXL refused
    every sector ("target sector has 2510, the mod expects 956") on every run;
    nothing was deleted. The sweep still passed the nodes whose corpses fell
    outside the snapshot, and failed the moment a snapshot returned one. Check
    the ArchiveXL plugin log (`red4ext/plugins/ArchiveXL/ArchiveXL-*.log`) for
    `No patches have been applied` before blaming the data. See §3's world
    deletion rule for the correct `nodeData` count-and-index semantics.
  - *A widened node radius changes what the targeting scan returns.* The
    anchor regeneration moved `loc_sts_wat_kab_07`'s radius from 40 m to
    53.6 m; at the same player position the 40 m step returned one quest
    object, the 53.6 m step returned three (plus a device). The two extra
    shard cases sit under 20 m from the centre, so this is scan coverage, not
    a world change: a quest object can be present and unflagged at one radius
    and returned at another. Triage by the entity id and its sector, not by
    "it was not there last run". Add every quest-marked shard case in a
    convertible sector to `world_deletions.json`; one in a sector
    WolvenKit 10.0.0-beta.1 cannot convert (`APChallangeContainer` vs
    `HackingContainer`) stays a known failure.
  - *One patroller on a short vanilla spline can be caught at rest.*
    `loc_sts_wat_kab_02_ripperdoc_lab`'s kept `{kab_02_spl_gang_walk}` has
    three points 1.9/1.8 m apart; the runtime prunes legs under 2.5 m to a
    2-point, 3.42 m pingpong. The sweep samples the unit at 7 s and 15 s, and
    if both land in the turnaround pause the step reports `STUCK_PATROL` with
    the unit at one end, while the native garrison reports `stuck=0`. Three
    runs gave 0.88 m, 2.75 m and 0.12 m. This is sampling variance, not a
    stuck guard; short vanilla splines stay (E-SYS-6.3), so re-check on the
    next sweep rather than replacing the route. A real fix is to sample
    movement over the whole visit, which belongs to the QC grader.
- **2026-11-30 garrison attitude groups (raid attackers never fought):**
  - *A `baseAttitudeGroup` that names no attitude group makes an NPC that
    never fights.* Our Scavengers records carried `scavengers`; the vanilla
    group is `scavenger` (record `Attitudes.Group_Scavenger`). Such an NPC
    keeps the name on its attitude agent, but `AttitudeSystem.GetAttitudeGroup`
    returns `None` for it. Per-agent `SetAttitudeTowards` and group
    `SetAttitudeRelation` don't take, and the target tracker drops every
    threat you add. In the desert arena the Scavengers went `Alerted` with no
    hostile threat while the Tyger Claws shot them dead. `sixthStreet`
    (`6thStreet`) and `kang_tao` (`kangtao`) were wrong the same way, and the
    Mox, Biotechnica and Petrochem have no vanilla group at all; they now get
    TweakXL copies (`Attitudes.Group_NA_*`). Take group names from the
    `Attitudes.Group_*` records' `name` flats in `tweakdb_ep1.bin`, never from
    the faction's display name. `tools/generate-garrison-tweaks.py` refuses an
    unknown group, and `tools/verify.sh` runs its `--check`.

**Clean-slate venue lessons (2026-12-11, ISS-08 / ISS-10 / ISS-12)**

- **A scene starts on the input its vanilla branch names.** The
  `dogtown_vendors` builder copied the stadium scenes' `Start 0` input, but the
  container-zone scenes expose an input named `cz_con_gunsmith_01`,
  `cz_con_clothingshop_01`, `cz_con_ripdoc_01`, `cz_con_medicstore_01`,
  `cz_con_junkshop_01`, and only the food shop uses `Start 0`. A scene node
  built with a socket the scene does not expose fails CR2W import. Read the
  scene node's `HandleRefId` in the vanilla phase and use that socket name.
  The container-zone vendors also need their six `cz_con_*_default_on` facts;
  without them the spawn sets exist but the stall scenes never start.
- **A full nodeRef may come back from CR2W with a `;#tag` suffix.** WolvenKit
  writes `...#loc_ma_wat_nid_15_loot;#loc_ma_wat_nid_15_loot` even when the
  builder wrote the clean path. The suffix is the authored node name, not
  identity (the same rule as catalogue refs), so round-trip checks must
  compare the path before `;`, never the raw string.
- **The Dogtown main checkpoint's pedestrian door is not in the gate phase.**
  `#q303_dvc_combat_tower_main_door` lives under the combat tower prefab. The
  `q303_paradise` venue must enable, power, unlock and **unseal** it; the
  attached `q303_combat_zone_gate` phase only owns the west gate. Keep the door
  closed (not `ForceOpen`) unless the owner asks otherwise.
- **Club music is a fact switch, not a scene start.** The kept
  `dancefloors.questphase` per-club branch turns on when
  `<club>_dancefloor_on` is 1 (`totentanz_dancefloor_on`,
  `riot_dancefloor_on`, `7th_hell_dancefloor_on`). Set the fact in
  `clean_slate_spec.json initial_facts`; starting the dancefloor scene directly
  is not the vanilla path. Keep the audio variant in sync too: Totentanz
  `music_default=1/music_sq011=0`, Riot `var_impulse_music=0` (the Phantom
  Liberty one-off show is not in our timeline).
- **Default-on hustle dressing needs a variant hide, not a phase.** The
  cyberpsycho scanner hustles' cleanup phase is never kept, so their `bodies`,
  `body`, `clues`, `blockade` and `barriers` sector variants stay visible.
  Hide them at boot from the always-on `barricade_cleanup` phase, using the
  hustle phase's own post-hustle values. A corpse set that is already 0 still
  belongs in the list: a later sector default must not bring it back.
- **Off-duty guards are static people.** At the Westbrook shrine, Enemy8/12/13
  smoke or sit on the back couch; they are the gang's ambient presence, not the
  security layer. Tag them `static` so enabling the node's dynamic garrison
  does not delete the lived-in detail. The same rule retags the Santo Domingo
  prison visitors, ward patients, factory workers, motel cleaner and tenants,
  and the BD studio's production crew and arena spectators.
