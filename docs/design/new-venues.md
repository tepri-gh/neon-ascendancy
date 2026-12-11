# New Venues

Status: built and statically verified on 2026-12-11. Not yet deployed and not
yet checked in game (see [Lead handoffs](#lead-handoffs) and the
[in-game checklist](#in-game-checklist)).

These are places that vanilla only shows as memories or ruins. The owner wants
them as working 2077 venues. They are new content, not restores. The venue
research pipeline (`docs/venue-playbook.md`) excluded both, because vanilla has
no present-day state to re-activate. Each venue reuses a state that vanilla
authored for a memory (variants, prefabs, community spots) and gives it a
2077 cast.

| Venue | Where | Affiliation | How the player gets in |
|---|---|---|---|
| Club Atlantis | Japantown, Westbrook (not Watson) | independent | street frontage, then the vanilla lifts |
| The Hammer | Downtown street door, set in the off-map se2 backlot | independent | doorway transfer (teleport) |

Neither club is a territory node. A later node classification can claim
either one without changing these specs.

## Files

| Path | What it is |
|---|---|
| `data/clean-slate/new_venues/new_venues.json` | Shared settings: gate fact, keep-alive, forbidden phases, controllers and records, the Hammer doorway transfer |
| `data/clean-slate/new_venues/venues/nv_*.json` | One venue each, in the clean-slate venue schema (`prefabs`, `variant_toggles`, `doors`, `communities`, `proximity_wait`, `debug_fact_prefix`) plus `affiliation` |
| `data/clean-slate/new_venues/neon_ascendancy_new_venues.archive.xl` | Attaches the gate phase to `mod\neon_ascendancy\ascendancy.quest` |
| `tools/build-new-venues.py` | Validates, builds, checks. Imports `tools/build-clean-slate.py` read-only, so the topology and checks match every other venue phase |
| `src/r6/scripts/NeonAscendancy/World/NewVenues.reds` | Hammer doorway transfer and breadcrumb logging. Its constant block is generated from `new_venues.json` |

### Archive layout

`dist/neon_ascendancy_new_venues.archive` holds three resources and no JSON:

```
mod\neon_ascendancy\new_venues.questphase          In1 -> pause(na_dev_venue_probe > 0) -> phase nodes (parallel)
mod\neon_ascendancy\venue_nv_atlantis.questphase   Club Atlantis
mod\neon_ascendancy\venue_nv_hammer.questphase     The Hammer
```

The `.xl` ships next to it as
`archive/pc/mod/neon_ascendancy_new_venues.archive.xl`. ArchiveXL attaches the
gate phase to the clean-slate quest root and starts it once on save restore,
which is the same mechanism playbook rule 16b uses for `combat_zone_gate`.
Neither `ascendancy.questphase` nor the clean-slate archive changes.

Each venue phase has the standard clean-slate venue topology:

1. In1 leads to a hub, which sets the `_branch` fact.
2. At boot it activates the communities and applies the variant toggles on
   parallel leaves.
3. It pauses on the proximity ref (`_prewait`, then `_prox`).
4. It re-issues the communities and toggles and runs the device actions.
5. A keep-alive pause holds the phase open. The pause is on
   `na_new_venues_shutdown`, which is never set.

The gate is the same DevDebug fact every clean-slate venue phase uses
(`na_dev_venue_probe`). New venues therefore appear only once the DevDebug
venue probe is enabled, and they ship and retire together with the other venue
phases.

### Commands

```
python3 tools/build-new-venues.py --validate   # spec checks only, no game files needed
python3 tools/build-new-venues.py              # build dist/neon_ascendancy_new_venues.archive and its .manifest.json
python3 tools/build-new-venues.py --check      # extract, re-serialize and verify the archive against the spec
python3 tools/build-new-venues.py --write-reds # regenerate the NewVenues.reds constant block after editing a transfer
python3 tools/build-new-venues.py --emit-json DIR
```

Every mode runs these spec checks:

- the clean-slate venue validator;
- non-node venues only;
- each prefab has a single owner across `data/clean-slate/*.json`,
  `data/venues/approved/*.json` and the new venues;
- every community entry and phase exists in the mined catalogue
  (`communities.json`);
- no forbidden record: `Character.q108_arasaka_`,
  `Character.q101_samurai_band_`, `Character.q108_junkie`;
- the transfer geometry is sane: the trigger sits on the door, and neither
  arrival point is inside the opposite trigger;
- the `.xl` attaches the right phase;
- `NewVenues.reds` matches the spec.

`--check` regenerates the resources from the spec and compares them with the
build manifest (sha256 per generated resource). It then checks, per venue
phase:

- the resource list and the gate wiring;
- phase prefabs, variant toggles and device triples;
- proximity waits, community activations and leaf topology;
- the keep-alive pause;
- that the gate fact is never set.

Mutating a venue spec makes `--check` fail with a stale archive and a
community mismatch. Two builds produce byte-identical CR2W resources. The
`.archive` container itself differs between builds, because the WolvenKit pack
metadata changes.

## Club Atlantis

**Location.** Japantown, Westbrook, at about x -830..-680, y 1008..1181.
Vanilla files it under
`$/03_night_city/c_westbrook/japan_town/loc_q108_atlantis_club_prefabEDWM7TQ/`.
The design backlog said "Watson"; the data says Japantown.

**What keeps it closed in 2077.** None of it is geometry. The shell, both club
floors (dancefloor z ≈ 61, bar and backroom z ≈ 67) and both lifts are
always-streamed vanilla Interior sectors:

- `interior_-24_33_1_0`
- `interior_-24_34_0_0`
- `interior_-24_34_1_0`
- `interior_-12_16_0_1`

Three variant groups close the club. The venue flips the same groups that
vanilla `q108_04_atlantis` flips for the memory:

| Prefab | Variant | Default | Venue | What it is |
|---|---|---|---|---|
| `#loc_108_atlantis_club_exterior_env` | `var_deco_present` | on | **off** | boarded frontage, junk, vending machines, grill stall (-788..-766, 1061..1118, z 28-31) |
| `#loc_108_atlantis_club_exterior_env` | `var_deco_memory` | off | **on** | open-club frontage, same strip |
| `#loc_q108_atlantis_club_navigation` | `var_navigation` | on | **off** | two meshes and a collision blocking the lift shaft (-749, 1106, z 29 and 61) |
| `#loc_q108_atlantis_club_audio` | `music_default` | off | **on** | club music emitters, z 63-71 |

`var_2020_deco` and the city-wide `#q108_pr_env_2020_off_*` groups are not
touched, because they are the 2020s city look.

**Prefab.** The venue uses `#q108_pr_atlantis_memory`, quest sector
`quest_b9763cb00dae0fc5`. The sector has 180 AI spots, 21 instanced dancers
and triggers, and no meshes, so it dresses the floor without adding 2013
geometry. `#dancefloor_atlantis` is already owned by the kept dancefloors
phase and is not declared again.

**Access.** The lifts run from the street to the club floor:

- right car at (-751.0, 1107.0); left car at (-751.6, 1111.0);
- floor terminals at z 30.5 and 62.4.

DoorScope keeps the cars, terminals and lift doors vanilla, because the venue
is triaged `excluded`. The venue phase therefore drives the cars itself with
four `LiftControllerPS` actions per car: `ForceEnabled`, `ForcePower`,
`ForceON` and `AuthorizationDisable`. The backroom door
`#q108_dvc_door_atlantis_backroom_entrance` stays vanilla. The proximity wait
is on `#q108_dvc_lift_atlantis_right` within 60 m.

**People.** There are 35 activations across two vanilla communities.

From `#q108_com_atlantis_memory`:

- the entrance bouncer;
- three bartenders: one on the bar, one on the dancefloor, one female;
- dancefloor crowd, including the vending-machine and drug spots;
- merc deal tables;
- argument groups;
- one merc drinking at the bar.

From `#q108_com_atlantis_memory_background`, all with phase `None` as vanilla
does:

- the DJ;
- slackers and stoops on both floors;
- the junkie crowd.

People excluded:

- the Arasaka agents (`crowd_m_01/02_bar`);
- the wounded junkie scene;
- `mercenary_m_05_argument` (scene posture);
- every combat or dead phase;
- the 2013 raid communities;
- the q108 spawn sets: Johnny, Rogue, Santiago, Thompson.

**Affiliation.** Independent merc and fixer club, as in the lore.

## The Hammer

**Where the set is.** The club exists only as the Samurai concert set, built
off-map in the se2 backlot:

| Area | Location |
|---|---|
| Club floor | z ≈ 212.7 |
| Stage | (5664-5676, -1531..-1535, 213.7) |
| Crowd floor | y -1539..-1555 |
| Pre-stage | (5655, -1532) |
| Back corridor | x ≈ 5653, y -1510..-1530 |
| Crew room | (5687, -1520) |
| Store room | (5684, -1531) |

- **Sectors:** the Interior sectors `interior_171..178_-47..-49_6_0` are
  always streamed. They include the signage mesh
  `unique_signage_the_hammer.mesh` in `interior_177_-48_6_0`.
- **Quest sectors:** `quest_eced2bff5aeb7024` (`#q101_pr_concert`) and
  `quest_e99b55329a7cbfd1` (`#q108_pr_small_club`).
- **Why it is visible:** the hide/show phase `q101_hide_show_hammer` belongs
  to `persistent_content`, which the clean slate drops, so the set stays
  shown.
- **District:** `Downtown_TheHammer = 64` is a POI sub-district, like
  `CorpoPlaza_q201Cyberspace`.

**Why the set is not relocated.** Moving it into Downtown would mean
re-placing every Interior and quest sector node. The cooked navmesh,
collision, occluders and community spot positions are baked per position
and cannot be re-cooked from this repo. Even a partial move could not be
verified without the game. A doorway transfer reuses the set exactly where
vanilla cooked it.

**Doorway transfer** (`new_venues.json` → `transfers`, run by
`NewVenues.reds`):

| | Position | Source |
|---|---|---|
| Street door | (-1763.85, 314.0, 7.6), yaw ≈ -4.07° | `exterior_-28_4_0_0`, `double_door_decorative.ent`, globalNodeId 4042686934889240725 (decorative, no device) |
| Enter trigger | (-1763.81, 314.6, 7.6), r 1.3 m | 0.6 m in front of the door |
| Arrive inside | (5654.34, -1515.4, 212.72), facing -Y | `#q101_tr_parasite`, back corridor floor, facing the pre-stage |
| Exit trigger | (5635.28, -1511.94, 212.82), r 1.3 m | `#q101_ws_johnny_replacer_concert`, where vanilla walks Johnny in from the street |
| Arrive outside | (-1763.62, 317.19, 7.6), facing +Y | 3.2 m out on the road side of the door |

The transfer arms only once `na_nv_hammer_branch > 0`, which means the gate
is open and the Hammer phase has entered its hub. It skips while V is in a
vehicle and has a 4 s cooldown after each jump and after each load.

**Prefabs.** The venue declares `#q108_pr_small_club` (dressing and the
backstage cast) and `#q101_pr_concert` (door security and the corridor
devices). It uses the lighting variant
`#loc_q101_concert_lighting {q101_stage_light: 0, q108_stage_light: 1}`,
which is the same pair vanilla `q108_01_concert` sets.

**Doors.** There are none. The doors vanilla seals are in no catalogued
sector:

- `#q101_corridor_door`
- `#q101_tt_stage_door`
- `#q101_tt_backstage_door` and `_02`

Only `#q101_tt_roof_door` exists, in the back alley set (`exterior_88/89_-24_3_0`,
z ≈ 219), and the runtime door policy owns it. The proximity wait is on the
corridor smart mirror, `#q101_dvc_smart_mirror_corridor` at
(5655.05, -1523.48, 214.18), within 40 m.

**People.** There are 12 activations.

From `#q108_com_small_club_background`:

- concert fans, female and male, with phase `None`;
- the backstage stoop pair.

From `#q108_com_small_club_backstage`:

- three bodyguards (`hammer_bdg_01..03`);
- three backstage fans.

From `#q101_com_concert`:

- the door security;
- `parasite_girl`.

People excluded:

- Samurai, Alt and Thompson (owner decision 47 also drops Nancy, Denny and
  Henry);
- the parasite;
- Samurai's road crew (`Character.q101_samurai_band_staff_*`);
- `fan_backstage_m_*`, which has no spot in the set sector;
- the q101 audience entries, which have no spots in the set sectors.

**Affiliation.** Independent rock club. Territory research lists the
sub-district as corp-held, with no verified operator.

## Lead handoffs

These need files outside this feature's ownership.

1. **Deploy.** `tools/deploy.sh` copies only the world archive and its `.xl`.
   To deploy the new venues it also has to copy:
   - `dist/neon_ascendancy_new_venues.archive` to `archive/pc/mod/`;
   - `data/clean-slate/new_venues/neon_ascendancy_new_venues.archive.xl` to
     `archive/pc/mod/`.

   `NewVenues.reds` already compiles with the rest of the scripts.
2. **Triage.** `data/venues/triage_overrides.json` marks `loc_q108_atlantis_club`
   (and `loc_q101_concert`) as excluded. That keeps the Atlantis lift cars,
   terminals, lift doors and backroom door vanilla in the generated DoorScope.
   The venue phase drives the lifts anyway. If the tour shows them still
   locked, reclassify the venue so DoorScope opens them.
3. **Owner decision 47** includes the q101 back alley and roof
   (`#q101_tt_roof_door`, z ≈ 219). This feature does not cover them. They
   are a follow-up for the venue wave that owns `loc_q101_concert`.
4. **Playbook lessons.** These belong in `docs/venue-playbook.md`:
   - A memory-only club can often be reopened with the vanilla variant pair
     its memory quest flips (`var_deco_present` → `var_deco_memory`,
     `var_navigation` off), without new geometry. Check the memory quest's
     variant nodes before assuming rubble is baked.
   - A set built off-map is better reached by a doorway transfer than by
     relocation: its navmesh, collision and spot positions are baked per
     position.
   - A door ref named by a vanilla quest graph may exist in no sector (q101's
     stage and corridor doors). Look each one up in the sector index before
     specifying device actions on it.
   - `--check` builds are deterministic per CR2W resource, not per `.archive`
     container. Compare a manifest of resources, not archive hashes.

## In-game checklist

Enable the venue probe from DevDebug first, which sets `na_dev_venue_probe`.
The log lines are `NewVenues: <fact> = <value>` and `NewVenues.Transfer: …`.

**Atlantis**

1. Japantown frontage, Atlantis front at about (-775, 1090): the boards and
   junk are gone and the open-club frontage shows. Check for floating or
   missing pieces at the seam with the rest of the street.
2. Breadcrumbs: `na_nv_atlantis_branch`, `_prewait` and `_prox` reach 1 when
   you approach.
3. Call the right lift and then the left lift from the street. Each must
   arrive, open and carry you to z ≈ 62. Nothing may block the shaft
   (`var_navigation`).
4. Club floor: music plays; the bouncer, bartenders, dancers, merc tables
   and DJ are in place. Nobody stands in a T-pose, floats or wears 2013
   Arasaka gear, and nobody shows a combat or dead pose.
5. Ride back down and confirm the street is unchanged.

**Hammer**

1. Downtown: walk into the double doors at (-1763.85, 314.0). V lands in the
   back corridor facing the stage.
2. The set streams in and the floor holds. Watch for falling through, a
   world-boundary warning, or the "leaving the area" prompt.
3. Check the HUD district label: "The Hammer" or Downtown.
4. `na_nv_hammer_branch` and `_prox` reach 1. The stage uses the q108 small
   club lighting. The door security, bodyguards, backstage fans and floor
   crowd are present, and there are no Samurai, Alt or parasite.
5. Watch whether the `None`-phase concert fans cheer at an empty stage. Keep
   or cut them on the tour.
6. Walk to the west end of the corridor at (5635.3, -1511.9). V returns to
   the street on the road side of the door, facing the road, and does not
   bounce back in.
7. Check that the se1 border patrols `#bls_ina_se1_border_patrols` (toggled
   by vanilla's hammer hide/show phase) do not engage V in the set.
8. Save inside the set and reload. V stays in the club and the transfer
   still works after the 4 s cooldown.
