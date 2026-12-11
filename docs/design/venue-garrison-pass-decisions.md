# Venue & Garrison Pass Decisions (2026-11-29)

Status: **live decisions log** for the full 123-node venue & garrison pass
(supplements [`lead-decisions.md`](lead-decisions.md) L1–L21 and updates
[`node-garrison-and-assault.md`](node-garrison-and-assault.md) §1).

---

## 1. Owner-Approved Rules (2026-11-29)

### D1. New Fixed Node Sizes, Raid Cap & Live Entity Ceiling
- **Fixed garrison headcounts:**
  - `small` = **8**
  - `medium` = **16**
  - `large` = **24**
  - `very_large` = **32**
- **Max raid / assault size:** **32 vs 32** (64 engagement budget).
- **Max live entity ceiling around V:** **96** (replaces L21's 64 ceiling).

### D2. Strict 3-Tier Spawn & Patrol Placement Priority
Every node fills its target headcount strictly in this order:
1. **Tier 1 (`vanilla` / rank 0) — Vanilla combat entity spawns & patrols FIRST.**
   - Uses the venue's vanilla combat community entries (`layer: "garrison"` / combat records) and their exact workspots, preserving whatever relaxed/neutral animation state they have (receptionist sitting at desk, smoking, leaning, guard at gate, etc.), plus the venue's vanilla combat patrol splines.
2. **Tier 2 (`derived` / rank 1) — Non-vendor vanilla civilian spots & animations SECOND.**
   - Used ONLY after Tier 1 is exhausted.
   - **Never replaces a vendor** — including non-shop stall vendors (`fluff_vendor_ws`, `market_stall`, `kiosk`, bartenders, ripperdocs, gunsmiths, food/junk/clothing stalls, DJs).
   - **Never uses homeless/beggar/junkie/hobo workspots** (`homeless`, `hobo`, `beggar`, `junkie`, `toilet`, `shower`, `sex`, `stripper`, `kid`, `child`).
   - **Static civilian conversion (Owner call A3):** Any non-vendor active `layer: "static"` civilian entry at the node may be converted to `layer: "garrison"` when Tier 1 falls short so the garrison member occupies that chair/spot cleanly without double-booking an active static NPC on the same furniture.
3. **Tier 3 (`generated` / rank 2) — Custom patrols & spawns LAST.**
   - Used ONLY when Tier 1 + Tier 2 are both exhausted and the node still needs more slots to reach its target headcount.

### D3. Size Rounding & Low-Combat Visit List (Owner calls A1 & A2)
- **Midpoint upward rounding, NEVER round down:**
  - `small` (8) → `medium` (16) if Tier 1 vanilla combat count **≥ 12**
  - `medium` (16) → `large` (24) if Tier 1 vanilla combat count **≥ 20**
  - `large` (24) → `very_large` (32) if Tier 1 vanilla combat count **≥ 28**
  - `very_large` (32) caps at **32** (keep the best 32 Tier 1 spots/patrols).
  - Never downgrade a node's size below its current classification.
  - A node whose Tier 1 count exceeds its size by 1–3 (e.g., `medium` 16 with 17–19 vanilla combat spawns) stays at its current size and selects the best spots up to target headcount.
- **Owner Visit List (`docs/design/low-combat-nodes-visit-list.md`):**
  - Any node whose **Tier 1 vanilla combat count < 50% of its final target size** (`< 4` small, `< 8` medium, `< 12` large, `< 16` very_large) is added to the visit list for owner inspection.

---

## 2. Systemic Root-Cause Decisions (From 2026-11-29 Watson QC Notes)

### D4. Eliminate "Standing on Chairs / Desks" (`workspots=0/7`, `1/9`, `2/7`)
Root causes identified from `qc-report.md` and `lookat.log`:
1. **Unloaded quest prefabs:** `extract-node-anchors.py` previously accepted `worldAISpotNode`s inside quest prefabs not loaded by the venue in clean-slate (e.g. Autowerks `loc_sts_wat_nid_01` had `prefabs: []`, yet assigned `#sts_wat_nid_01_streetstory/.../#nid_01_ws_lizzie_001`). `TryIssueSlotSpawn` spawned the NPC at the chair's `(x, y, z)`, `ResolveNodeRef` returned invalid, and the NPC stood on the chair.
   - **Rule:** Every Tier 1 / Tier 2 anchor with a `spot_ref` MUST live in an **open-world sector** OR inside a **prefab actually loaded** by the venue (declared in `prefabs` or `deferred_prefab_owner` or kept vanilla phase). If a venue needs its quest prefab loaded for its Tier 1 workspots, add the prefab cleanly (checking single-owner rules) OR drop unloaded-prefab spots.
2. **Double-booked static workspots:** At Deravaja Dojo (`loc_sts_wat_lch_03_dojo`), static `Owner` already occupied `#lch_03_ws_dojo_owner_office` while `guard_posts` also emitted it.
   - **Rule:** Exclude every workspot occupied by an active `layer: "static"` entry unless that static entry is explicitly converted to `layer: "garrison"` under D2.
3. **Missed path exclusions:** Add `hobo`, `vendor`, `fluff_vendor`, `market_stall`, `kiosk`, `stall`, `shopkeeper`, `cashier`, `merchant`, `dj` to the non-post exclusion rules in `extract-node-anchors.py`.
4. **Workspot re-seating & diagnostics in `GarrisonSystem.reds`:** Log `Garrison.WorkspotFail` when `ResolveNodeRef` fails; re-attempt workspot seating once the player closes within `65 m` in case a `proximity_wait` prefab just streamed in.

### D5. Eliminate 5-Man Patrol Conga Lines & Tight Custom Stacking
Root causes identified from `garrison.cpp` and QC notes (`loc_mq032_maelstrom_warehouse`, `hustle_wat_nid_02`, `loc_sts_wat_nid_01`):
1. **Pingpong start-index stacking (`garrison.cpp:1074`):** `pingpong` routes previously hardcoded `start_idx = 0`, spawning all patrol units on waypoint 0 simultaneously in lockstep.
   - **Rule:** Spread patrol units evenly across every route's waypoints for BOTH `loop` and `pingpong` routes (`start_idx = (ord_on_route * npts) / units_on_route`), alternating initial walk direction (`+1` / `-1`) on `pingpong` routes.
2. **Overcrowded single patrol routes:** Cap patrol units assigned to any single route by route length (`max 1 unit per ~15 m of route, clamped to [1, 3]`; minimum 1 unit per route). Excess patrol budget spills cleanly onto Tier 1/2 static posts instead of crowding 5 guards onto one short corridor.
3. **Strict Tier 0 → 1 → 2 placement order in `garrison.cpp`:** Outer loop over `confidence_rank` (`0=vanilla` → `1=derived` → `2=generated`), inner loop over `duty` (`want_off` → `!want_off`), so Tier 1 combat spots are ALWAYS completely filled before touching Tier 2 civilian spots or Tier 3 custom spots.
4. **Fallback spacing:** Widen `claim_spread_post` overflow fallback spacing to ≥ `2.5 m` (up from `1.6 m`) and prefer non-stair flat posts.

### D6. Fix Premature 140 m Stream-In ("Nobody Spawned Here")
Root cause from native log timestamps (`loc_sts_wat_kab_02_ripperdoc_lab`, `loc_q003_meat_factory`, `loc_sts_wat_nid_05`, `loc_sts_wat_nid_12`):
- At `140 m`, neighboring nodes streamed in up to 10 minutes before the player arrived, before their interior sectors and `proximity_wait` prefabs loaded (`workspots=0/7`, `0/4`, `1/9`; `loc_sts_wat_nid_12` failed 10/12 spawns while V was still at Totentanz).
- **Rule:** Tighten normal stream-in radius to **`95.0 m`** and stream-out hysteresis to **`150.0 m`** (keeping `140 m` only if a node's own `area_radius > 75 m`, via `MaxF(95.0, sn.m_areaRadius + 30.0)`), so interior sectors and `proximity_wait` prefabs are loaded when units spawn and seat.

---

## 3. Escalated Subagent Decisions (Full 123-Node Pass + Watson QC)

All 8 district audit subagents (covering 123/123 unique territory nodes) plus the
Watson QC specifics researcher were instructed to defer any ambiguity unresolved
after 2–3 reasoning chains to the lead agent. Below are the lead rulings resolving
every escalation (**61 shard escalations E01–E61 + 3 Watson QC escalations QC1–QC3**).

### 3.1 Systemic Lead Rulings

#### E-SYS-1 — Ground-Truth Quest-Sector Prefab Load Enforcement & Prose `deferred_prefab_owner` Cleanup
*Resolves: E03, E07, E08, E11, E25, E26, E27, E31, E34, E42, E43, E44–E47, E49, E54, E55, E57.*
- **Ground truth verified via BFS over `phases.jsonl` from `clean_slate_spec.json::kept_depot_phases` (47 root → 570 open-reachable phases) + mod `phasePrefabs` (`venue_phases.json`, `data/venues/approved/*.json`, `cast_and_hubs.json`):**
  - Spots in `exterior_*`, `interior_*`, or `always_loaded_*` streaming sectors are **always loaded** by world streaming.
  - Spots in `quest_*` streaming sectors are **loaded ONLY IF** a prefab segment in their path is declared in mod `phasePrefabs` **OR** in `kept_open_prefabs` (e.g. `#sts_wat_lch_01_streetstory` via `wat_lch_phase`, `#sts_hey_rey_06_streetstory` via `vista_del_rey_chats`, `#pr_lizzies_q004` via `wat_kab_lizzies_bar_phase`) **AND** belongs to the venue's own prefab tree.
  - Any `quest_*` workspot whose prefab is NOT loaded MUST NOT emit a `spot_ref` (which otherwise fails `ResolveNodeRef` and causes NPCs to stand on top of chairs/desks).
  - For **hustle nodes** (`hustle_*` / `loc_ma_*` — E44–E47, E49) whose `loc_ma_*_openworld` quest prefab is NOT instantiated by any kept phase: drop the unloaded `spot_ref` on seated/work spots and keep standing vanilla combat coordinates `(x, y, z)` as Tier 1 `spot_kind: "guard"`, `duty: "on"`, `spot_ref: null` so guards stand cleanly on the ground at their exact vanilla hustle positions with zero unresolved `spot_ref`s.
- **Venue prefabs explicitly added (single-owner verified via `build-clean-slate.py --check`):**
  - `loc_sts_wat_kab_102_cargo` (E07): add `#sts_wat_kab_102_streetstory` (restores 8 standing guards + 5 workers; clears prose deferral).
  - `loc_sts_wat_nid_03_abandoned_motel` (E11): add `#sts_wat_nid_03_streetstory` (restores 6 standing guards; keeps off-site Nomads out).
  - `loc_sts_cct_cpz_01` (E25): add `#sts_cct_cpz_01_streetstory` (restores 9 standing guards).
  - `loc_sts_cct_dtn_03` (E26): add `#sts_cct_dtn_03_streetstory` (restores 10 standing guards).
  - `loc_sts_ep1_12` (E43): add `#sts_ep1_12_streetstory_quest_prefab` (restores 12 standing guards).
- **Quest prefabs kept UNLOADED by policy (unloaded spots dropped from `node_anchors.json`):**
  - `loc_sts_wat_nid_01` (Autowerks): keep `prefabs: []` (gig psycho/dead Lizzie staging stays off); drop the 8 unloaded `quest_9f79e440c4e5a13e` spots so the Mox netrunner stops standing on Lizzie's chair.
  - `loc_q104_power_plant` (E34) & `loc_q104_gas_station` (E55): keep `#q104_pr_power_plant` and `#q104_pr_gas_station` unloaded (owner policy strips quest staging/mines/turrets); drop unloaded quest posts; keep both on owner visit list (`0/16`, `0/8`).
  - `loc_sq021_farm_wrong` (E27): keep `sq021_pr_farm_wrong_combat` unloaded (quest combat staging); drop unloaded quest posts; keep on visit list (`0/16`).
  - `loc_sts_ep1_10` (E42): `loc_sts_ep1_10_combat_prefabXLPA5BQ` has no `#` authored phasePrefab ref; drop the 4 unloaded combat spots and keep on visit list (`3/16` loaded).
  - `loc_q103_roadhouse` (E54) & `loc_sq004_mobile_camp` (E57): purge all foreign/unloaded quest-scene posts (`sq032_pr_motel`, `q112_pr_apartment`, `q104_pr_roadhouse_haru_scene`, 9 undeclared nomad quest prefabs).
  - `loc_q004_lizzys_nightclub` (E03), `loc_sts_wat_lch_01_server_room` (E08), `loc_sts_hey_rey_06` (E31): verified loaded via `kept_open_prefabs` (`wat_kab_lizzies_bar_phase`, `wat_lch_phase`, `vista_del_rey_chats`); keep kept-phase ownership (do not duplicate in `venue_prefabs`) and monitor with `Garrison.WorkspotFail`.

#### E-SYS-2 — Strict Single-Timeline Standing Garrison Rule (No Raid/Escape/QRF/Robot Inflation)
*Resolves: E02, E04, E14, E20, E21, E23, E24, E30, E32, E33, E37, E38, E39, E41, E50, E56, E58, E60.*
- Count **only the controlling faction's standing, non-overlapping single-timeline human garrison**. Exclude enemy raid waves, quest escape kill-squads, QRF/reinforcement waves, raw numeric record IDs, and security droid recharge pods (`guard__droid_disable__01` cannot seat human faction garrisons).
- **Per-node timeline rulings:**
  - `loc_q003_meat_factory` (E02): **32 Maelstrom standing posts → `very_large` (32)** (exclude Militech raid timeline).
  - `loc_q004_q005_arasaka_hotel` (E04): **15 fixed-post Arasaka hotel guards → stay `large` (24)** (exclude 34 escape kill-squad units; clears visit list since `15 >= 12`).
  - `loc_q105_braindance_studio` (E14): **28 standing setup guards → `very_large` (32)** (exclude 4 reinforce waves; `28 >= 28` midpoint still promotes; remaining 4 slots from Tier 2/3).
  - `loc_sts_wbr_jpn_03_shrine` (E20): **Use all 17 loaded standing `#jpn_03_com_enemies` guard posts as Tier 1 → stay `medium` (16)** (`17 < 20`, pick best 16; dynamic garrison replaces the static combat layer anyway, so using all 17 real vanilla guard spots clears the visit list and avoids converting shrine civilians).
  - `loc_arasaka_tower` (E21): **8 ambient standing guards → stay `very_large` (32), keep on visit list (`8 < 16`)** (exclude q113 finale atrium combat).
  - `loc_q110_elders_lair` (E23): **5 always-active standing guards → stay `large` (24), keep on visit list (`5 < 12`)** (exclude q110 escape squad).
  - `loc_q110_pacifica_mall` (E24): **34 standing default Animals (40 minus 6 hall reinforcements) → `very_large` (32)**, pick best 32 Tier 1 posts.
  - `loc_mq062` (E33): **12 standing baseline guards → stay `large` (24)** (exclude escape cordon; `12 == 12`, exactly 50%, not `< 50%`).
  - `loc_q305_netwatch_ambush` (E41): **Keep owner-curated 11 standing guards → stay `medium` (16)** (respects prior curation; `11 >= 8`, clears visit list).
  - `loc_q000_border_crossing` (E50): **Verified `#q000_nomad_pr_border_crossing` IS declared in `approved/loc_q000_border_crossing.json` (35 communities)** → 27 standing Militech guards load → **promote `medium` → `large` (24)** (`27 >= 20`, `< 28`).
  - `loc_sq004_raffen_shiv_camp` (E58): **26 standing guards (main 9 + wall 12 + favela 5; excluding chase waves & QRF) → stay `large` (24)** (`26 < 28`, pick best 24).
  - `loc_sts_hey_gle_06` (E30), `loc_sts_hey_spr_03` (E32), `loc_sts_std_arr_03` (E37), `loc_sts_std_arr_06` (E38), `loc_sts_std_arr_11` (E39): exclude QRF reinforcement spawners, raw numeric IDs (`137389109653`/`143693218045`), and inactive droid waves (`gle_06`=8, `spr_03`=8, `arr_03`=9, `arr_06`=7 visit-list, `arr_11`=11 visit-list).
  - `loc_q114_tunnel_site` (E56) & `loc_sts_bla_ina_04` (E60): exclude robot/droid pods from human Tier 1 (`q114_tunnel_site`=2 visit-list, `ina_04`=7 visit-list).

#### E-SYS-3 — Foreign-Venue, Reinforcement, Vendor & Active-Static Filtering in `extract-node-anchors.py`
*Resolves: E05, E09, E12, E61, Watson QC #3 & #7.*
- **Reinforcement exclusion:** Drop any spot or community whose path/name contains `reinfo` / `reinforcement` / `reinforcemet` (fixes `loc_sts_wat_nid_04_netrunner_hideout` 2 street NPCs `#nid_04_ws_ganger_reinfo_00{1,2,3}` and prevents street-spawn leakage across all 123 nodes).
- **Foreign-venue prefab rejection:** Never accept a spot (or door) whose `#sts_*` / `#loc_*` / `#q*` / `#sq*` / `#mq*` / `#ce_*` prefab names a DIFFERENT venue (fixes `loc_sts_bls_ina_05` pulling `#sts_bls_ina_101_streetstory`, `loc_q103_roadhouse` pulling `sq032`/`q112`/`q104`, and `loc_sts_wat_kab_102_cargo` pulling No-Tell Motel doors).
- **Vendor/hobo/adult exclusion:** Expand `CROWD_ONLY_PATH_WORDS` to exclude `hobo`, `vendor`, `fluff_vendor`, `market_stall`, `kiosk`, `stall`, `shopkeeper`, `cashier`, `merchant`, `bartender`, `ripperdoc`, `croupier`, `dj`, `prostitute`, `joytoy`, `stripper`, `corpse`, `dead`, `jotaro`.
- **Active static-workspot protection:** Collect every workspot GID/pos occupied by an active `layer: "static"` entry across `approved/*.json` and `venue_phases.json` and exclude it from `guard_posts` unless explicitly converted to `layer: "garrison"` under A3 (fixes `loc_sts_wat_lch_03_dojo` double-booked Owner chair E09).
- **Strict 3-Tier `confidence` output:**
  - `confidence: "vanilla"` (rank 0) = **Tier 1** loaded vanilla combat community spots (+ standing hustle combat coords without unloaded `spot_ref`).
  - `confidence: "derived"` (rank 1) = **Tier 2** loaded non-vendor, non-hobo, non-static-occupied civilian spots inside the venue.
  - `confidence: "generated"` (rank 2) = **Tier 3** custom deficit-fill posts/rings ONLY when `Tier 1 + Tier 2 < target`.

#### E-SYS-4 — Static Civilian Conversions (A3) & Quiet/Low-Combat Venues
*Resolves: E01, E06, E10, E13, E15, E16, E17, E18, E19, E22, E28, E29, E35, E36, E40, E48, E51, E57, E59.*
- **No silent downgrades (D3):** Quiet/private/empty nodes (`loc_sq006_jefferson_residence`, `loc_sq017_pachinko_lounge`, `loc_sq021_police_lab`, `loc_sq027_rail_junction`, `loc_sts_wat_nid_12`, `hustle_bls_ina_se5_09`, `loc_q110_chapel_of_the_black_madonna`, `loc_q000_roadhouse_town`, `loc_sts_std_arr_12_gas_station`) keep their fixed target headcounts (`8/16/24/32`), fill via Tier 2 non-vendor spots → Tier 3 generated posts (spaced ≥ 2.5 m inside the venue), and are **all listed in [`low-combat-nodes-visit-list.md`](low-combat-nodes-visit-list.md)** for owner in-game review.
- **Named/identity static NPCs protected:** Keep venue owners, DJs, bartenders, vendors, kids, and signature story scenes static (`loc_sts_wat_lch_03_dojo` Owner E09, `loc_sts_wat_kab_07` Jotaro chair excluded E05, `loc_q105_jigjig_street` pimp kept static while non-sex clients convert E15, `loc_sq004_mobile_camp` bonfire/guitar/kids kept static while 6 perimeter adult seats convert E57, `loc_q000_roadhouse_town` cart vendor & kids untouched while 3 diner/gym patrons convert E51).
- **Base-world non-vendor spots (`loc_sts_wat_nid_01` E10, `loc_q112_market_area` E16):** Automatically surfaced as Tier 2 (`derived`) posts by `extract-node-anchors.py` from loaded `exterior_*`/`interior_*` sectors inside the venue tree (excluding vendors/stalls/occupied statics), without altering district questphases.
- **Specific count calls:**
  - `loc_mq032_maelstrom_warehouse` (E01): fill 4 Tier 3 overflow posts inside the container yard with D5 spacing (`medium` 16, visit list `5/16`).
  - `loc_sts_wat_kab_08_cop_hotel` (E06): count 8 proven standing guards (exclude inactive `#kab_08_com_bouncer`; `8 >= 8` clears visit list).
  - `loc_sts_wat_nid_12` (E13): generated-only 16 (`medium`, visit list `0/16`); D6 fixes the earlier 140 m premature stream-in failures.
  - `loc_sq023_braindance_studio` (E19): count 2 confirmed security guards (exclude 6 protest/riot police per `strip_from_static`; visit list `2/16`).
  - `loc_q110_chapel_of_the_black_madonna` (E22): 0 vanilla guards (the 5 chapel guards live in `#q110_pr_elders_lair`, owned by Elders' Lair); drop 19 unloaded posts, fill via Tier 2 sermon seats + Tier 3, keep on visit list (`0/16`).
  - `loc_sq022_el_coyote_cojo_bar` (E29): count 6 loaded ambient/regular combat candidates (bouncer + 2 Kirk-booth mercs + 3 street-friends gangers; `< 8` so stays on visit list `6/16`).
  - `loc_q112_arasaka_industrial_park_warehouse` (E35): use all 4 vanilla patrol splines for Tier 1 patrols while keeping entity count = 9 (`< 12`, stays on visit list `9/24`).
  - `loc_sts_pac_wwd_05_paint_factory` (E36): count 9 reliable default-phase enemies (exclude uncertain `mq025_rhino_01_pre_fight`; `9 >= 8` clears visit list).
  - `hustle_bls_ina_se5_09` (E48): 16 generated posts inside the compound (`0/16`, visit list; verify automated turrets don't engage our garrison on owner visit).

#### E-SYS-5 — Watson QC Non-Anchor & Environmental Rulings
*Resolves: QC1–QC3, E52, E53, and 2026-11-29 Watson QC notes.*
1. **All Foods Elevator (QC1 — `loc_q003_meat_factory`):** Root cause confirmed: lift car `14155318316846825940` ran `LiftPolicy`, while both floor terminals (`1191344591384976338` and `1191343491873348127`) are baked `DISABLED` and never ran `NeonAscendancy_QueueLiftAccess`. Fix in `DeviceOverrides.reds`: expand the guard to check `ps.IsDisabled() || ps.IsUnpowered()` in addition to `!ps.IsON() || ps.IsAuthorizationModuleOn()`, AND whenever any non-excluded `LiftDevice` attaches, iterate `liftPS.GetImmediateSlaves()` and queue `NeonAscendancy_QueueLiftAccess()` on every `ElevatorFloorTerminalControllerPS` slave that is disabled, unpowered, off, or authorized.
2. **Totentanz DJ & Music (QC2 — `loc_sq011_totentanz`):** Add `#loc_quest_totentanz` to `data/venues/approved/loc_sq011_totentanz.json`'s `prefabs` so `#com_quest_totentanz` (`sq011_tinitus_ma/_mb/_wa` DJ trio) instantiates. Verified `totentanz_dancefloor_on = 1` is ALREADY set in `clean_slate_spec.json::initial_facts` and `dancefloors.questphase` is already kept — no fact-policy change needed.
3. **Riot DJ (QC3 — `loc_sq017_nightclub`):** `#nightclub_com/dj_on_scene` (`Character.NonBinaryFemaleBodyNightlife`, `initial.active=0`) currently activates BEFORE 9 other `#nightclub_com` entries in `approved/loc_sq017_nightclub.json`. Move `dj_on_scene` to the end of `#nightclub_com` activations so no sibling activation resets it, and flag for in-game tour verification (if `#nightclub_com` still suppresses it, follow up with a direct spawn_set at `{wat_lch_nightclub_ws_dj}`).
4. **Kabuki Container Yard Teleport (`loc_sts_wat_kab_102_cargo`):** Fix `extract-node-anchors.py` door selection to prefer doors inside the venue's prefab tree and reject doors with `|z - center.z| > 6.0`, plus add `|z - area.z| <= 4.0` guard in `tools/qc-plan.py::entrance()` so No-Tell Motel (15 m above the yard) can never hijack the yard's breach/teleport point.
5. **World Deletions (Watson QC):** Add via `tools/world-deletions.py add`:
   - `12610874394876271306` (`ma_corpse`, `loc_sts_wat_nid_05`)
   - `14481292153166491611` (`#nid_06_dvc_objective` shard case, `loc_sts_wat_nid_06`)
   - `1222166938791046778` (`ma_wbr_jpn_13_destroy_wreck_car`, `loc_sts_wat_kab_05_client_signal`)
   *(Corpse `13544734259313041988` at `kab_05` already present — verified.)*
6. **Classification Updates (11 D3/QC Size Bumps + Watson Tags):**
   - **Size bumps (11 total):** `hustle_wat_lch_01` (`small`→`medium`, T1=12), `hustle_wat_nid_02` (`small`→`medium`, T1=13 + QC), `loc_q003_meat_factory` (`large`→`very_large`, T1=32), `loc_sts_wat_nid_04_netrunner_hideout` (`medium`→`large`, QC), `loc_q000_scavengers` (`small`→`medium`, T1=16), `loc_q105_braindance_studio` (`large`→`very_large`, T1=28), `loc_q110_pacifica_mall` (`large`→`very_large`, T1=34), `hustle_std_rcr_08` (`small`→`medium`, T1=13), `loc_pr_stadium` (`large`→`very_large`, T1=33), `loc_q303_combat_zone_gate` (`medium`→`very_large`, T1=30), `loc_q000_border_crossing` (`medium`→`large`, T1=27).
   - **Watson QC tags/types:** `loc_sts_wat_nid_04_netrunner_hideout` (`is_logistics: true`), `loc_sq031_ruinedship` (`is_logistics: true`), `loc_sts_wat_nid_06` (`is_logistics: true`), `loc_sts_wat_nid_05` (`node_type: "tech"`), `loc_sts_wat_lch_06_neon_basement` (`node_type: "tech"`). (`loc_sts_wat_kab_05_client_signal` is already `large`.)
7. **Badlands Environmental Fixes:**
   - `loc_q103_ghost_town` (E52): fix stale `why` prose in `approved/loc_q103_ghost_town.json` to match `power_on: 1` (owner decision 179).
   - `loc_q103_mine_ambush` (E53): note baked `ON/DANGEROUS` security area + turrets `001/002` for in-game verification on the Badlands tour (do not alter `build-clean-slate.py` security-area device schema blindly without live turret-attitude verification).


#### E-SYS-6 — Crowd-owned workspots and stuck patrol ends (S5, lead rulings 2026-11-30)

From the 28/31 Watson auto-sweep on `0bf3dc5` (`S5-report.md`):

1. **Open-world crowd workspots outside the venue tree are never a garrison
   seat** (applied). The ambient crowd keeps using them, so a guard sent
   there is double-booked (`kab_102_cargo`, 5 of 17 failed) or jumps onto a
   seat beside a neighbour (`nid_12`, 0.61 m). `extract-node-anchors.py`'s
   `is_ambient_crowd_workspot`: a standing spot keeps its position as a post
   without `spot_ref`; **a seat or work spot is dropped** (lead amendment: a
   seat without its workspot would stand a guard on the chair, D4). 4,049
   posts, no node short.
2. **A patroller that can't reach a waypoint moves on** (applied, runtime):
   after 6 s with no progress it walks to the next point; a move that has
   finished is no longer cancelled before the next one (`lch_01` froze at
   a 2-point spline end).
3. **Short vanilla splines stay** (proposal declined). D2 puts vanilla
   patrols first, and a guard pacing 6 m by a door is a real vanilla
   patrol. Item 2 fixes the freeze; the native plan already drops legs under
   2.5 m.
4. **Pending-spawn watchdog: deferred to the spawner move (L24).** A
   request that never reports back is cleared at stream-out today. The new
   spawner changes the request model, so the watchdog is written against
   it, not `PreventionSpawnSystem`.
5. **The 35-unit pool:** settled by L23/L24.

### E-SYS-7. First sweep on the plugin spawner (S9, 2026-11-29)

1. **Retiring plugin units are released before their record is dropped**
   (lead, 79e0ba6). The population system streams an object out while its
   entity stays registered; dropping the record without
   `NcDespawnCharacter` leaked every unit and the engine re-created them on a
   revisit (Lizzy's duplicate pair).
2. **The generated (`:synth`) patrol stays on one floor** (applied, generic,
   L9.3): posts in 3 m floor bands, the floor nearest the node's own first,
   nearest-neighbour legs of 4-15 m, at most 6 points. nid_06's old route
   joined a ground post to rooftop ring points and stacked two patrollers.
3. **The grader reads `fell`/`stuck` from the visit's last summary** and never
   lets the patrol-transit exemption hide a pair under 0.25 m (applied). Short
   visits graded clean before because only the StreamIn line was read.
4. **Ring posts take a floor height only from a nearby real spot** (accepted,
   S10 implements): a deficit-fill ring point uses the z of a vanilla spot
   within 8 m horizontally, otherwise the area centre's floor. nid_06's ring
   took roof height over its yard (`fell=2`), and `hustle_wat_lch_01 fell=1` is
   likely the same.
5. **`lch_01`'s server-room patroller stalls 3 m short of its second point**
   on a 2-point vanilla spline across an obstruction. Fix the route, not the
   runtime cadence (S10): author a replacement in the venue data, with every
   waypoint on a spot an NPC already stands on.
6. **Short QC visits under the plugin spawner** (open): 3 of 16 nid_06 units
   had resolved by the 15 s snapshot. Re-measure on the next sweep with the
   leak fixed before changing the settle time.
7. **S10 result:** item 4 changed 171 ring points on 19 nodes. A venue whose
   centre is not on its own ground (15 multi-floor nodes) keeps the old
   nearest-spot heights rather than moving every point. Item 5 is the
   authored `server-room-west-north-pingpong` route through the room's west
   gap.
8. **`hustle_wat_lch_01 fell=1` is a ring XY problem, not height** (open): its
   street-level centre puts most of the 20 m ring over the drop to the yard.
   Restricting generated ring XY to the venue's own floor is a generic change
   to `fill_ring`; it waits for the next sweep's `fell` list across nodes.

### E-SYS-8. Second sweep on the plugin spawner (S11, 2026-11-30)

1. **The third patroller on a pingpong route walks a real path** (lead,
   generic): it starts at the midpoint and walks to one end, then the other,
   heading first for a waypoint the other two don't target. The old rotation
   added a leg across the route and, on six points, shared unit 1's first
   waypoint (`hustle_wat_lch_01`'s 0.0 m pair).
2. **`hustle_wat_lch_01` gets an authored yard loop** (`lch-01-yard-loop`):
   six real yard spots on the 18.18 m floor replace the `:synth` route over
   the off-yard ring.
3. **The neon basement's two lift-shaft doors are rightly shut**
   (`ignored_doors`): decorative `megabuilding_elevator_double_door`s with no
   lift behind them (playbook rule 13). They entered the snapshot through scan
   coverage, not a world change.
4. **The container yard's 2/11 seats was late creation** (L26): ten of the
   eleven seats are the dock workers' own spots, and the last 8 of 24 units
   were created after the sweep had moved on. No data change; the next sweep
   on `alwaysSpawned=true` re-measures it.

### E-SYS-9. Third sweep on the plugin spawner (S12, 2026-11-30)

1. **A generated boss takes a seat outside the venue's own tree only within
   6 m of its posts' floor** (lead, generic; the median post height, not the
   area centre). `hustle_wat_nid_02`'s boss was put on a street sofa 7.85 m
   below its yard and never sat. Five boss seats moved, the No-Tell Motel's
   among them. The venue's own seats keep any floor.
2. **Four doors are scan coverage of set dressing** (`ignored_doors`): the
   probe's scan returned far more devices this run, and none of the four is a
   passage or in `DoorScope`.
3. **Ho-Oh's second shard case stays for now:** its sector is one of the four
   WolvenKit 10.0.0-beta.1 can't convert, so no deletion index exists. It
   stays a known failure until that sector converts.
4. **Registry-derived breach points can be set dressing** (open, for the raid
   batches): the container yard's two freight doors are breach points but not
   passages. Raids choose entry points from them, so L30's batches review them.
5. **The sweep report grades the newest native log in which a node streamed
   in** (lead, tooling): a later main-menu boot read every runtime gate clean.

### E-SYS-10. Raids enter cut-off floors by lift (lead, 2026-11-30)

Owner (L30.6): the raid QC stays on the basement server room to prove the
attackers can get down to it. S17 found they could not: the anchors routed
them from a street 37 m above the basement door, and the lift link had
ground == target. The lead took the anchor work over from batch S18.

1. **Lift floor z is the cab floor:** the terminal's z less that lift's
   panel offset (the terminal nearest the car's rest height, if 0.8-2.0 m),
   else 1.5 m.
2. **A link's ground floor is the one nearest the staging road; its target
   is the one nearest the median guard post.** A node uses a lift (target !=
   ground) only when the defended floor is more than 6 m from the staging, the
   ground floor is within 10 m of the staging and the target within 4.5 m of
   the guards. The breach door's height is not a test: Paradise's door is at
   street level (z 336) and all 23 guards are at z 445. Any other link keeps
   target == ground and is never ridden. One lift per node: the best fit.
3. **A lift node's raid path is:** the ground-floor terminal (the new first
   breach point), the target-floor terminal (the first interior waypoint),
   then the room's waypoints. Its staging is a road 35-60 m from the entrance,
   in 3D, within 6 m of its height where one exists. Guard posts, seats and
   rings are unchanged; the old breach points stay after the lift entrance.
4. **Twelve nodes enter by lift:** wat_lch_01_server_room, q000_scavengers
   (guards at z 132, street at 23), q105_dollhouse (switched to the lift that
   reaches its guards), q115_fancy_restaurant, sq006_jefferson_residence,
   sq011_totentanz (guards at z 86-90, street at 18), cct_dtn_02_metal_club,
   ep1_13, hey_gle_03, wbr_jpn_12b, plus q005_notell_motel and q303_paradise,
   which kept their lift. Seven that rode one before no longer do. Six have
   their guards within 6 m of the staging road: q003_meat_factory,
   q110_netrunners_den, rosebud, ep1_10, hey_rey_06, std_arr_06.
   mq306_tech_expo's lift starts 40 m above its road, so it never qualifies.
   Watch item: a node whose derived breach door is far below
   the street (rosebud: door at z -4.4, road at 6.1) still walks to that door;
   if no stairs reach it, its raid stalls there.
5. **Raid code:** an attacker the lift carried advances to the waypoint after
   the entrance (native test covers it).
6. **Unproven until the next raid QC run:** that NPCs ride the car and that
   the lobby connects to the room. `Assault.Lift` and `Assault.Battle`
   (`lift_boarded`, `lift_arrived`, `min_dist`) show it.

**E-SYS-10 addendum (lead, 2026-12-11): staging grade.** ISS-03 found 41
stagings on freeways, decks and cliff roads 10-256 m off the entrance's
grade: the old search fell back to any road when none was in the band. A
staging road must now be within 6 m of the entrance's height, or the raid
stages at the breach itself. It is 35-60 m out by preference (45 m ideal)
and at most 120 m. A first ISS-03 fix used a 2.5 m band and a 200 m reach.
That rejected ordinary streets beside raised plazas (the server room's lift
plaza is 4.5 m above its street) and pushed 34 stagings 80-190 m out. Result
after the fix: 0 stagings more than 6 m off grade (was 27), median 46 m, 16
nodes 80-120 m out where nothing nearer is on grade.
