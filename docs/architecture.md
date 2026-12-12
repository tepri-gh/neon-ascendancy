# Neon Ascendancy Architecture

This document defines the system boundaries, data flow, persistence model, and
performance rules for Neon Ascendancy. It describes the architecture that is
implemented in this repository today; the linked design specs own the detailed
gameplay rules.

---

## 1. Guiding Constraints

1. **Causal simulation without coupling:** Economy, Territory, Politics,
   Military, Espionage, Market/News, and Faction AI/Contracts all affect one
   another, but never through direct cross-pillar mutation. Every cross-pillar
   effect flows through typed events on a bounded, deterministic queue.
2. **Performance-first:** Cyberpunk 2077 is already heavy on CPU, GPU, and
   physics. Neon Ascendancy must add near-zero per-frame overhead:
   - **Never** run SQLite queries or full-world scans on per-frame ticks.
   - Cache hot state (active node, neighbouring chunks, active contracts) in
     memory; refresh only on discrete events (zone crossing, kill, ownership
     flip, `GameTime` cycle).
   - Batch database writes on save/checkpoint boundaries rather than every
     micro-mutation.
   - Pre-partitioned map overlays and 123-node pins update only when ownership
     or the active map mode changes.
3. **Human-readable data in Git:** Static world definitions live as declarative
   seed files under `data/` and compile reproducibly into `world.db`. Never
   hand-edit binary `.db` files in Git.
4. **Thick C++20 core + paper-thin redscript adapters:** Keep **90%+ of the mod
   in C++20 (`native/`)** — all simulation, economy, politics, espionage,
   market, mission generation, kill tracking, territory ownership, world-era
   classification, sanitizer policy, tooltip/HUD text formatting, contextual
   menu state machines, road routing, and SQLite storage. Keep redscript
   (`src/r6/scripts/`) strictly as dumb, thin plumbing (`@wrapMethod` hooks on
   scripted gameplay/UI methods, the small `ScriptableSystem` save watermark,
   and compile-time-checked calls to `MappinSystem`, `TransactionSystem`,
   `JournalManager`, and `inkWidget` APIs).
5. **Codeware-free baseline:** Redscript targets the pinned redscript 1.x stack
   in `tools/lib/versions.sh` without Codeware until an upstream release
   supports 1.x. The native RED4ext plugin remains the primary performance and
   storage layer.

---

## 2. Layered System Diagram

```text
┌───────────────────────────────────────────────────────────────────────┐
│  Declarative Seeds (data/*.json, data/schema/*.sql, Git-tracked)       │
│  ├── tools/build-world-db.py  -> dist/world.db v3 (read-only)          │
│  ├── tools/build-clean-slate.py -> dist/neon_ascendancy_world.archive  │
│  │      └── mod\neon_ascendancy\ascendancy.gamedef                        │
│  └── tools/build-ui-icons.py -> mod/neon_ascendancy/ui/map_icons.*     │
└───────────────────────────────────────────────────────────────────────┘
                                  │
                                  ▼
┌───────────────────────────────────────────────────────────────────────┐
│  Thin Redscript 1.x Adapters (src/r6/scripts/NeonAscendancy/)          │
│  - Entry: New Sandbox menu, .gamedef arm/disarm, sanitizer bootstrap   │
│  - UI: Ascendancy Hub (Journal), World Map pins/polygons/inspector     │
│  - World: garrison/assault/transit ticks, doors, devices, HUD notices  │
│  - Save Anchor: persistent ScriptableSystem revision watermark         │
└───────────────────────────────────────────────────────────────────────┘
                   │ SimCommand                    ▲ View / World Diff
                   ▼                               │
┌───────────────────────────────────────────────────────────────────────┐
│  Native Core Plugin (RED4ext + RedLib + embedded SQLite3)              │
│  - WorldSimEngine: 7 pillars + PersonLedger + typed event routing      │
│  - Static world.db v3 loader + per-playthrough playthrough.db v2       │
│  - WorldSim snapshot codec v8 (CRC-verified, save-branch-safe)         │
│  - Road graph A* routing, garrison/assault planners, transit ledger    │
│  - Offline C++20 unit tests (run on Linux in milliseconds)             │
└───────────────────────────────────────────────────────────────────────┘
```

---

## 3. Core Subsystems

### 3.1 Entry, Clean-Slate Bootstrap & Sandbox Sanitizer (`Sandbox`)

Neon Ascendancy starts from a dedicated **New Sandbox** entry and does not
depend on a browser page or a specific vanilla story state.

- **Main-menu entry:** `UI/MainMenuEntry.reds` inserts `New Sandbox` directly
  below `New Game`, runs the vanilla character-creation chain, and arms the
  native redirect in `characterCreationSummaryMenu.OnOutroComplete()` via
  `NcArmAscendancyStart()`. Returning to the singleplayer menu disarms it.
- **Custom `.gamedef` redirect:** `tools/build-clean-slate.py` compiles
  `data/clean-slate/` into
  `mod\neon_ascendancy\ascendancy.gamedef`, its `.quest`/`.questphase`, the
  cast/hubs phase, venue phases, Dogtown vendors, tower population, and
  barricade cleanup. The engine loads that definition only for the Ascendancy
  flow; vanilla New Game is untouched. See
  [`research/option-a-clean-slate-start.md`](research/option-a-clean-slate-start.md).
- **Clean-Slate bootstrap:** the root phase sets `na_clean_slate` and the
  initial access facts (`watson_prolog_lock = 0`, `watson_prolog_unlock = 1`,
  `map_blocked = 0`, tutorials/dpad facts, apartment flags, and the narrow
  Dogtown checkpoint fact). V starts in H10. The campaign, gigs, and Johnny
  stay dormant.
- **Era detection:** `Sandbox/WorldEra.reds` and the native era classifier
  inspect canonical `QuestsSystem` facts (`ep1_standalone`, `q005_done`,
  `q101_done`, `watson_prolog_lock`, `watson_prolog_unlock`,
  `q101_enable_activities_flat`, `q101_enable_side_content`,
  `q115_point_of_no_return`, `q301_00_done`) with `> 0` checks, never `== 1`.
- **Idempotent sanitization:** the sanitizer applies era-appropriate unlocks
  and suppression layers safely on every load:
  1. Keep city traversal, vendors, ripperdocs, stashes, and fast travel
     operational.
  2. Suppress and untrack vanilla `MainQuest`, `SideQuest`, `MinorQuest`, and
     `Contract` journal entries, and filter quest/gig pins.
  3. Drop incoming non-player quest/fixer/Songbird calls while always passing
     `EndCall`.
  4. Filter `QuestImportant` dialogue choices while preserving vendor,
     ripperdoc, and device services.
  5. Remove `JohnnySickness` status effects in post-Heist saves.
- **Vanilla save isolation:** every gameplay/UI injection is gated on an active
  Ascendancy run (`NcIsSanitizerActive()` or `na_clean_slate > 0`), so vanilla
  campaign saves keep the normal Journal and map.
- The Phase 0 in-world PC browser (`NETdir://ncity.pub`) was **dropped**. All
  gameplay and information live in V's World Map and Ascendancy Hub.

Full sanitizer evidence and edge cases:
[`research/campaign-sanitizer.md`](research/campaign-sanitizer.md).

### 3.2 Pure Causal Simulation Core (`WorldSim`)

`native/lib/sim/world_sim.{hpp,cpp}` owns the authoritative simulation. It
coordinates seven pillars plus the person ledger through typed events, with no
direct cross-pillar mutation.

| Pillar | Owns |
| --- | --- |
| **Economy** | Treasury, node income/upkeep, loyalty spending, materiel, research, special tech, deals, payroll, salaries, weekly ledger, deficits. |
| **Territory** | Node ownership, title, bloc assignment, strength, heat, disruption, capture/contest state, sub-district holders. |
| **Politics** | Internal blocs, demand/severity, satisfaction/escalation, civil war, relations, pacts, wars, peace, claims/coring, City Hall, elections, policies. |
| **Military** | Per-bloc manpower, drafting, off-screen battles, QRF waves, casualties, MaxTac response, in-world battle handoff. |
| **Espionage** | Spy networks, wiretaps, covert operations, intelligence yield, discovery risk, compromised nodes. |
| **Market/News** | 24 NCSE tickers, order book, positions, escrow, settlements, dividends, N54 news and market shocks. |
| **Faction AI / Contracts** | Weekly posture, intel-first campaigns, dynamic contract board, fixer gigs, NCPD bounties, player standing. |
| **PersonLedger** | Named leaders, lore bosses, generated successors, alive/dead/node state, replacement costs. |

- **Deterministic clock:** simulation time advances strictly from in-game
  `GameTime` seconds. The hierarchy is Hourly (`:00`), City Hall Open (`06:00`
  daily), Daily settlement (`09:30`, aligned with the market open), and Weekly
  (every seventh `09:30`). Catch-up is capped at 720 in-game hours per call.
  Sleep, time-skip, reload, and branching saves therefore settle
  deterministically.
- **Bounded propagation:** `WorldSimEngine::AdvanceTime` processes each cadence
  in order (Hourly -> City Hall -> Daily -> Weekly) and routes typed per-pillar
  events through the coordinator.
- **Faction AI:** a weekly strategic pass selects `Consolidate`, `Expand`,
  `Defend`, `TechPush`, `Opportunist`, or Scav-only `SwarmRaid`; a daily
  operational pass files claims, runs espionage, launches assaults, settles
  peace, and manages loyalty/research. The AI uses the same budgets, manpower,
  pacts, intel, and anti-steamroll rules as the player.
- **Dynamic contracts:** every offered contract is backed by a real faction
  need, campaign, covert op, battle, fixer network, or NCPD bounty. The board
  holds up to 16 offers (11 faction + 4-5 fixer), 3 active accepted contracts,
  and a 48-hour hold window.
- **Rules:** [`design/economy-data-model.md`](design/economy-data-model.md),
  [`design/politics-data-model.md`](design/politics-data-model.md),
  [`design/espionage-data-model.md`](design/espionage-data-model.md),
  [`design/market-data-model.md`](design/market-data-model.md),
  [`design/faction-ai-and-missions.md`](design/faction-ai-and-missions.md),
  and [`design/node-garrison-and-assault.md`](design/node-garrison-and-assault.md).

### 3.3 Static World Database (`world.db` v3)

`world.db` is the read-only, deterministic shippable artifact built from
Git-tracked seeds by `tools/build-world-db.py`. It is opened `immutable=1`,
content-hashed at boot, and never written at runtime. Schemas are additive:
`data/schema/world_v1.sql` -> `world_v2.sql` -> `world_v3.sql`.

- **v1 base:** factions, districts, sub-territories, control centers,
  landmarks, faction headquarters, spawn points, territory ownership cells and
  polygons, 2D R-Tree prefilters, and the road chunk/node/edge scaffolding.
- **v2 living-site model:** `world_sites`, bindings, communities and rosters,
  spots, patrols, guard areas, devices, doors, triggers, variants, and site
  links. It also carries the **123 `garrison_nodes`** with posts, patrol
  routes/points, breaches, waypoints, lifts, and `faction_tech_start`.
- **v3 simulation layer:** the `territory_node_links` adjacency graph, 27
  canonical `economy_revenue_streams`, 24 `market_tickers_seed` rows, all
  `pillar_tunables` JSON blobs, the 20 special-tech tracks/tiers/modifiers, and
  curated `garrison_node_road_stops` for every node.

The 123-node garrison graph is the authoritative territory model. The older
v1 sub-territory/control-center tables remain for spatial indexing and legacy
compatibility. Road data is lazy-loaded on the first road query, so world attach
stays fast; routing uses an in-memory A* over the drivable graph.

Data extraction and seed provenance:
[`research/game-data-extraction.md`](research/game-data-extraction.md) and
[`venue-playbook.md`](venue-playbook.md).

### 3.4 Playthrough Persistence (`playthrough.db` v2 + codec v8)

Each playthrough gets a mutable SQLite database (`WAL`,
`synchronous=NORMAL`) separate from `world.db`.

- **Save branching without a save hook:** Cyberpunk 2077 has no universal
  script-level save event (autosaves bypass `OnSavingComplete`). A small
  persistent redscript `ScriptableSystem` stores
  `(m_schemaVersion, m_playthroughIdHi, m_playthroughIdLo, m_saveGeneration,
  m_flags)`. `m_saveGeneration` is a **durable revision watermark** advanced
  only after the native SQLite `COMMIT` returns.
- Any save (manual, quick, or autosave) therefore captures a guaranteed-durable
  revision `R`. On restore, the native core opens `playthrough.db`, restores the
  checkpoint at `R`, pins it against retention, and forks the next revision
  with a full snapshot. Reloads and branching saves stay exact without a native
  save hook.
- **v2 schema:** `world_sim_checkpoints` stores CRC-verified snapshot blobs;
  `world_sim_factions`, `world_sim_tickers`, and `world_sim_contracts` expose
  inspectable live summaries. The v1 `sim_clock`, `checkpoints`,
  `transit_ledger`, and event tables remain valid.
- **Snapshot codec v8:** the current `kWorldSimPayloadFormatVersion` is 8. The
  encoder writes formats 5-8 for compatibility; the decoder accepts v1-v8. A
  snapshot covers the full 7-pillar `WorldSimState`, PersonLedger, blocs,
  campaigns, contracts, bounties, standing, market escrow/settlements, and
  player-founded org identity. CRC32 guards corruption, and round trips are
  deterministic.
- Schema changes follow [`versioning.md`](versioning.md). The architecture
  reference is
  [`research/native-db-architecture.md`](research/native-db-architecture.md).

### 3.5 Native Build & Cross-Compilation Constraint

- RED4ext / REDengine 4 uses the **MSVC x64 C++ ABI**
  (`x86_64-pc-windows-msvc`).
- Cross-compiling from Linux uses `clang-cl` + `lld-link` + `xwin` (MSVC
  CRT/SDK), **not** MinGW/GNU ABI, and **must link `/MT` (static CRT), not
  `/MD`**: Proton 11's builtin `msvcp140.dll` exports zero `__std_*` symbols,
  so `/MD` fails at plugin load on RedLib's `std::format` calls. Use Win32 path
  APIs instead of `<filesystem>`.
- Exact `RED4ext.SDK` and `cp2077-red-lib` commits compatible with 2.5 are
  pinned in `tools/lib/versions.sh` rather than outdated tags.
- Pure C++20 simulation, store, and SQLite logic compiles natively on Linux
  (`clang++`/`g++`) for fast offline unit tests without launching Cyberpunk
  2077. `tools/verify-native.sh` runs the deterministic `world.db` check, the
  Linux `ctest` suite, and the Windows `/MT` DLL PE gates.

### 3.6 Public Add-on API (planned)

- The add-on API is a **first-class deliverable**, not a by-product of internal
  modules. Other mods call the API; they never call `NeonAscendancy` internals.
- The native core owns all state. The redscript API facade is thin and
  Codeware-free: it marshals validated commands, queries, and event
  subscriptions only.
- **Version gating:** redscript can only guard a call at compile time with
  `@if(ModuleExists(...))`, which sees module names alone. Each API level ships
  an empty marker module (`NeonAscendancy.Api1`, `NeonAscendancy.Api2`, ...) so
  an add-on built for a newer level compiles to nothing on an older build
  instead of breaking every script mod. Contracts are **additive-only**: an API
  function is never renamed or removed; a retired one stays as a no-op.
- **Surface:** read queries (territory ownership/contest, faction standing and
  power, org tier/treasury, district heat, market prices, active missions);
  validated commands (register content such as factions, mission templates,
  market tickers, and Hub cards; request simulation actions); typed event
  subscriptions (`TerritoryOwnerChanged`, `MissionCompleted`, `OrgFounded`,
  `MarketShock`) delivered on a settled tick, never inside an engine callback.
- Add-ons own their own `ScriptableSystem`, localization prefix, and settings
  page. They never write Neon Ascendancy tables directly.
- The API version is tracked separately from `SCHEMA_VERSION`; the compatibility
  matrix lands with the first released API level.

### 3.7 UI: Ascendancy Hub & World Map

- **Ascendancy Hub:** the Player Hub opens through the vanilla Journal menu
  (`quest_log`) and replaces the Journal content only in Ascendancy runs. It has
  five tabs: Overview & Economy, Politics & City Hall, Espionage, Stock Market,
  and Contracts. The Hub uses the Codeware-free `NeonAscendancy.UI` toolkit
  (`UiPrimitives.reds`, `UiNavigation.reds`) and native `NcHub*` queries for
  finance, politics, espionage, market, and contract data.
- **World Map:** `M` opens the strategic command surface. All 123 nodes render
  as faction-tinted `MappinSystem` pins above the vanilla map, with filled
  bounded-Voronoi polygons in a `NeonAscendancy_PolyOverlay` canvas, a strategic
  header bar (Territory / Loyalty / Contracts & Ops / Zones), and a docked node
  inspector with contextual actions.
- **Projection:** the polygon layer is mounted under `EntityPreview` and
  projected through a 4-anchor mappin homography (`SolveHomography4Pt`), updated
  on attach, zoom changes, zoom-transition completion, and a 50 ms Ink animation.
  Stale polygons hide and retry rather than drawing through a bad solution.
- **Icon atlas:** map pins, node-type icons, player org crests, and the ten
  monochrome emblems come from
  `mod/neon_ascendancy/ui/map_icons.inkatlas` (with 4K/1080p/720p XBM sheets).
  `tools/build-ui-icons.py` builds it from `data/ui/map_icons/` and validates the
  encoded crops against the source art. See [`ui-icons.md`](ui-icons.md).
- **Gating:** every injection is gated on an active Ascendancy run, so vanilla
  saves keep the normal Journal, map pins, and tooltips.
- Full UI contracts and controller routing:
  [`design/ui-architecture.md`](design/ui-architecture.md).

### 3.8 Garrison, Assault & Road Transit Runtime

- The **123-node** graph drives dynamic garrisons rather than static faction
  spawns. Node sizes are `small` 8, `medium` 16, `large` 24, and `very_large`
  32 security, with a 64-combat-unit engagement budget and a 96 live-entity
  ceiling when neighbouring nodes overlap.
- Garrison posts, patrol routes, and boss seats are compiled into `world.db`
  from the venue pass. `GarrisonSystem` streams in the controller's faction
  template, aligns security devices, and reports deaths through
  `RecordGarrisonCasualty`; `PersonLedger` owns named/lore bosses and generated
  successors.
- Assaults are planned natively (`assault.{hpp,cpp}`) with guard-ring
  adjacency, QRF waves, intel modifiers, sabotage/cover effects, and 32-vs-32
  caps. A live player assault hands off to `AssaultSystem`; an off-screen battle
  resolves through `MilitaryEngine`.
- **Road-stop graph:** `territory_node_links` supplies the node adjacency graph;
  curated `garrison_node_road_stops` and the `road_chunks`/`road_nodes`/
  `road_edges` tables supply drivable approach and staging points. The
  **Road-Chunk Vehicle Transit Ledger** (`transit.{hpp,cpp}`) is implemented,
  not deferred: it drives abstract -> materialized -> arrived/intercepted
  transits for supply convoys, patrols, QRF, and raid convoys, materializing
  only near V.
- **Live raid convoys:** `TransitSystem.reds` spawns multi-car convoys on
  upstream road edges, reserves V's front-passenger seat, stages curbside,
  dismounts the squad, and hands the crew to `AssaultSystem` with no pop.

---

### 3.9 Player Needs

Sleep, Hunger, and Thirst are player-local gameplay state. A versioned
`ScriptableSystem` saves their small fixed-size record alongside V, separate
from the WorldSim checkpoint. See the [player needs design](design/player-needs.md)
for recovery rules, the HUD contract, and game verification.

## 4. Deferred / Compatibility Notes

- **Codeware 1.x:** still gated on an upstream release that supports redscript
  1.x. The current build stays Codeware-free; see
  [`versioning.md`](versioning.md).
- **Tier 2 engine-level campaign excision:** an optional WolvenKit + ArchiveXL
  custom New Game `.questphase` if runtime sanitization ever leaves stubborn
  vanilla triggers. The shipped `.gamedef` bootstrap and sanitizer are the
  Tier 1 path.
- **Public Add-on API levels:** v1 is the next platform deliverable; higher
  levels (`Api2`, ...) are additive and gated by marker modules as described in
  §3.6.

---

## 5. Verification Boundaries

- `tools/verify.sh` is the redscript source of truth: format check, lint, and
  compile against the pinned 2.5 cache.
- `tools/verify-native.sh` is the native source of truth: deterministic
  `world.db` build/check, Linux C++20 `ctest`, and Windows `/MT` DLL PE gates.
- In-game verification reads `r6/logs/redscript_rCURRENT.log` (compile),
  `red4ext/logs/` (loader/plugin), and the runtime behavior or debug logger.
  Static checks are reported separately from in-game checks.
