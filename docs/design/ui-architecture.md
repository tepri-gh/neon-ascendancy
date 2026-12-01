# Neon Ascendancy UI Architecture

Status: **approved** (2026-11-29; owner decisions locked; expanded with Pass 1 implementation reference & Pass 2 Ascendancy Hub spec on 2026-11-30).

Companion docs:
- [`docs/ui-icons.md`](../ui-icons.md) — custom UI & World Map icon authoring, Linux `WolvenKit.CLI` `.xbm`/`.inkatlas` pipeline, and Codeware-free Redscript binding.
- [`docs/research/world-map-visualization.md`](../research/world-map-visualization.md) — CP2077 2.5 3D World Map layer stack, `EntityPreview` rendering, and homography research.
- [`docs/design/lead-decisions.md`](lead-decisions.md) — settled gameplay contracts (including C6 `robotics` 5th tech category + faction-exclusive `"special"` tech tree).
- Domain data models: [`economy-data-model.md`](economy-data-model.md), [`politics-data-model.md`](politics-data-model.md), [`espionage-data-model.md`](espionage-data-model.md), [`market-data-model.md`](market-data-model.md), [`territory-data-model.md`](territory-data-model.md).

---

## Locked Design Decisions

1. **Hub Entry Point (C — Hybrid):** Accessible both via a **World Map header toggle** and via a **Player Hub menu entry** (repurposing the disabled vanilla Journal slot in Ascendancy runs).
2. **World Map Pass 1 Scope:** Include **filled territory polygon overlays** alongside the 123-node colored pins, map mode filters, docked node inspector drawer, and contextual actions from Pass 1.
3. **Implementation Order:** Build and verify **World Map Pass 1 first** (implemented), then build the **5-tab Full-Screen Ascendancy Hub** (+ Player Hub menu entry).
4. **Input Support:** **Mouse + keyboard first**; full simultaneous gamepad focus navigation deferred to a later polish pass.
5. **In-World PC Browser (`NETdir://ncity.pub`):** **Dropped.** All gameplay and information live in V's World Map + Ascendancy Hub.

---

## Core Principles & Codeware-Free Ink Patterns

- **Codeware-free redscript 1.x:** Built strictly on vanilla `inkWidget`, `inkCanvas`, `inkRectangle`, `inkShape`, `inkText`, `inkHorizontalPanel`, `inkVerticalPanel`, `inkMenuScenario`, `WorldMapMenuGameController`, and `MappinSystem` APIs.
- **Paper-thin Redscript adapters:** All polygon generation, 4-anchor homography math, color mode resolution, action validation, and simulation state transitions run in C++20 (`native/lib/sim/` + `native/plugin/Main.cpp`) and are called through `Nc*` functions in [`NativeBridge.reds`](../../src/r6/scripts/NeonAscendancy/Core/NativeBridge.reds).
- **Unified 123-Node Model:** Both map pins and filled territory polygons are driven directly by the 123 `garrison_nodes` owned by `WorldSimEngine`.
- **Vanilla Save Isolation:** Every gameplay UI injection (Pause Menu action, World Map vanilla-pin suppression, Hub Journal repurposing) is gated on an active Ascendancy run (`NcIsSanitizerActive()` or `na_clean_slate > 0`), leaving vanilla campaign saves completely untouched.

### Reusable Codeware-Free Widget Conventions

Proven in [`WorldMapStrategicUI.reds`](../../src/r6/scripts/NeonAscendancy/Map/WorldMapStrategicUI.reds) and to be shared with Pass 2 via a small helper module (`src/r6/scripts/NeonAscendancy/UI/UiPrimitives.reds`):

- **Coordinate space & safe zones:**
  - Vanilla fullscreen menus lay out in logical `1920x1080` coordinates and scale dynamically to 1080p, 1440p, 4K, and ultrawide.
  - **Top Hub Menu Bar clearance:** The vanilla top navigation tabs (`CYBERWARE / INVENTORY / MAP / CHARACTER / JOURNAL`) and their active underline bars occupy `y = 0..176 px`. Any custom top bar inside a fullscreen hub menu MUST start at **`y >= 184.0`** (verified in `WorldMapStrategicUI.reds` `NeonAscendancy_HeaderBar`).
  - For overlay layers tied to projected widgets (such as `EntityPreview`), derive the local-to-global scale dynamically via `WidgetUtils.LocalToGlobal(widget)` and `WidgetUtils.LocalToGlobal(widget, Vector2(1000.0, 1000.0))` — never hardcode viewport pixel dimensions.
- **Typography:**
  - `inkText` with `SetFontFamily("base\\gameplay\\gui\\fonts\\blender\\blender.inkfontfamily", n"Bold")`.
  - Standard sizes: `30` panel titles, `22` buttons & body copy, `20` status/metadata, `18` compact table cells. Always pass `SetWrapping(true, wrapWidth, textWrappingPolicy.Default)` for multi-line text.
- **Color palette (`HDRColor`):**
  - Panel background: `(0.03, 0.05, 0.08, 0.94)`
  - Button idle background: `(0.05, 0.07, 0.11, 0.90)`
  - Primary cyan accent: `(0.18, 0.88, 0.96, 1.0)`
  - Warning / espionage amber: `(0.98, 0.72, 0.16, 1.0)`
  - Claims / contracts gold: `(1.0, 0.84, 0.30, 1.0)`
  - Combat / Hub crimson: `(0.95, 0.26, 0.36, 1.0)`
  - Body text: `(0.88, 0.94, 0.98, 1.0)`
  - Active button fill: `accent * 0.35` at `0.95` alpha with a `3.0 px` top accent bar (`inkEAnchor.TopFillHorizontaly`).
- **Button anatomy & input wiring:**
  - `inkCanvas` (`SetInteractive(true)`) containing `bg` (`inkRectangle`, `Fill`), `bar` (`inkRectangle`, `TopFillHorizontaly`, height `3.0`), and centered `label` (`inkText`).
  - Register `OnRelease`, `OnEnter`, `OnLeave` callbacks on the button (`RegisterToCallback`). Inside `OnRelease`, verify `evt.IsAction(n"click")`, call `evt.Handle()`, and play `this.PlaySound(n"Button", n"OnPress")`.
  - On `WorldMapMenuGameController`, set `this.m_isHoveringOverFilters = true` on `OnEnter` and `false` on `OnLeave` for all custom interactive panels/bars so clicks never bleed through to the map canvas or mappins.
- **Periodic UI polling without Codeware:**
  - Use a zero-visual-change `inkAnimDef` + `inkAnimTransparency` (`1.0 -> 1.0`, `0.05 s`) on a mounted widget with `inkanimEventType.OnFinish`, gated on a dirty hash so idle frames do near-zero work. Always `.Stop()` and clear the `inkAnimProxy` in teardown.
- **Clean lifecycle teardown:**
  - Every dynamically added widget must be explicitly removed via `parent.RemoveChild(...)` and every `wref`/array cleared in `OnEntityDetached` / `OnUninitialize` to avoid dangling widgets across menu re-entries.
- **Custom icons:**
  - Follow [`docs/ui-icons.md`](../ui-icons.md) (white tintable PNG silhouettes packed into `mod\neon_ascendancy\ui\map_icons.{xbm,inkatlas}` via headless Linux `WolvenKit.CLI` JSON pipeline, bound via `inkImageRef.SetAtlasResource` + `SetTexturePart` or TweakXL `UIIcon.*`).

---

## UI Surface Inventory

| Surface | Redscript Adapter | C++ Backing | Status |
| --- | --- | --- | --- |
| Main Menu (`Start Ascendancy`) | [`UI/MainMenuEntry.reds`](../../src/r6/scripts/NeonAscendancy/UI/MainMenuEntry.reds) | `native/plugin/Main.cpp` (`NcArmAscendancyStart`) | **Implemented** |
| Pause Menu (Ascendancy status/action) | [`UI/PauseMenuEntry.reds`](../../src/r6/scripts/NeonAscendancy/UI/PauseMenuEntry.reds) | `native/plugin/Main.cpp` (`NcGetPauseMenuLabel`) | **Implemented** |
| HUD Toasts | [`Core/HudNotify.reds`](../../src/r6/scripts/NeonAscendancy/Core/HudNotify.reds) | `native/plugin/Main.cpp` (`NcPopHudNotice`) | **Implemented** |
| World Map Pins, Tooltips & Pin Filter | [`Map/TerritoryMapSystem.reds`](../../src/r6/scripts/NeonAscendancy/Map/TerritoryMapSystem.reds) | `native/lib/sim/map_overlay.{hpp,cpp}`, `world_sim.{hpp,cpp}` | **Implemented** |
| World Map Polygons, Header Bar & Inspector | [`Map/WorldMapStrategicUI.reds`](../../src/r6/scripts/NeonAscendancy/Map/WorldMapStrategicUI.reds) | `native/lib/sim/map_overlay.{hpp,cpp}`, `Main.cpp` | **Implemented** (`y=184` header fix deployed) |
| Custom Map & Hub Icons | `TerritoryMapSystem.reds` + `tools/build-ui-icons.py` | VFS `.archive` (`map_icons.{xbm,inkatlas}`) | **Implemented; in-game QC pending** ([`docs/ui-icons.md`](../ui-icons.md)) |
| Full-Screen Ascendancy Hub (5 Tabs) | `UI/AscendancyHubUI.reds` + `UI/UiPrimitives.reds` *(planned)* | `native/lib/sim/{economy,politics,espionage,market,world_sim}` | **Pass 2 (Placeholder button only)** |

---

## 1. Entry Points, System Menus & HUD Notices (Implemented)

### Main Menu (`UI/MainMenuEntry.reds`)
- Wraps `SingleplayerMenuGameController.PopulateMenuItemList()` to append `"Start Ascendancy"` (`n"OnStartAscendancy"`) using vanilla `AddMenuItem` / `PauseMenuListItemData` so keyboard, mouse, and gamepad behavior match vanilla entries.
- `MenuScenario_SingleplayerMenu.OnStartAscendancy()` sets `NcSetAscendancyStartPending(true)` and enters `MenuScenario_Difficulty`, skipping the EP1 standalone picker while keeping the full character creation chain (`Difficulty -> LifePath -> BodyType -> CharacterCustomization -> Stats -> Summary`).
- Mirrors non-EP1 `CharacterCustomizationSystem.InitializeState()`/`ClearState()` lifecycle inside `CharacterCreationBackstorySelectionMenu` when EP1 is installed.
- Arms the native `.gamedef` + LifePath spawn-tag redirect in `characterCreationSummaryMenu.OnOutroComplete()` via `NcArmAscendancyStart()`, and disarms it on any return to `MenuScenario_SingleplayerMenu.OnEnterScenario()`.

### Pause Menu (`UI/PauseMenuEntry.reds`)
- Wraps `PauseMenuGameController.PopulateMenuItemList()` and `OnMenuItemActivated()`.
- Only adds the item when `na_clean_slate > 0` or `NeonAscendancy_IsSanitizerEnabled(...)` is true.
- Label text is supplied by C++ (`NcGetPauseMenuLabel(true)`), and activation delegates to `NeonAscendancy_AscendancySystem.HandlePauseMenuAction()` before closing the pause menu.

### HUD Notices (`Core/HudNotify.reds`)
- `NeonAscendancy_DrainHudNotices(game)` drains queued C++ notices via `NcPopHudNotice()` and publishes the newest message as a 5-second `SimpleScreenMessage` on `UI_Notifications.OnscreenMessage` for major world shifts (elections, civil wars, contract expiry, weekly payday, territory flips).

---

## 2. World Map (`WorldMapMenuGameController`) — Pass 1 (Implemented)

Upgrades the `M` World Map into the territorial & tactical command surface across [`TerritoryMapSystem.reds`](../../src/r6/scripts/NeonAscendancy/Map/TerritoryMapSystem.reds) and [`WorldMapStrategicUI.reds`](../../src/r6/scripts/NeonAscendancy/Map/WorldMapStrategicUI.reds).

### 2.1 Render Layer Stack

```text
WorldMapRoot -> Content
  ├─ EntityPreviewContainer -> EntityPreview -> RootWidget
  │    ├─ MapImage (3D hologram dynamic texture)
  │    └─ NeonAscendancy_PolyOverlay (inkCanvas, 123 inkShape children)  <-- above map, below GPS/labels/pins
  ├─ GPSPathContainer (native GPS routes)
  ├─ DistrictsRoot (vanilla district/subdistrict labels)
  ├─ SpawnContainer (123 node pins + 4 invisible homography anchors + mission pin)
  └─ WorldMapMenuGameController RootCompoundWidget
       ├─ NeonAscendancy_HeaderBar (inkHorizontalPanel, TopCenter, y = 184.0)
       └─ NeonAscendancy_NodeInspector (inkCanvas, CenterRight, 510x760, right margin 48.0)
```

### 2.2 Filled Bounded-Voronoi Territory Overlays (`native/lib/sim/map_overlay.{hpp,cpp}`)
- **Polygon generation (`BuildBoundedVoronoiPolygons`):** Starts from a 12-gon of `DefaultMapNodeRadiusCap(wx, wy)` (tighter in dense Night City core, wider in outer Badlands) around each of the 123 nodes and clips against every neighbor's perpendicular bisector. Guarantees deterministic, strictly convex, non-overlapping polygons with shared edges.
- **4-anchor projective homography (`SolveHomography4Pt`):**
  - `TerritoryMapSystem` registers 4 invisible `NA_ANCHOR_0..3` mappins (`z = 25.0`, `opacity = 0.0`, `interactive = false`, `isVisibleInFilterAndZoom = true`).
  - `WorldMapStrategicUI` reads their native screen positions via `WidgetUtils.LocalToGlobal`, converts into `m_naPolyOverlay` local space, feeds `NcMapSetAnchorScreen(0..3, lx, ly)`, and calls `NcMapUpdateHomography()` (Hartley-normalized 3x3 DLT solved by Gaussian elimination with partial pivoting).
  - Reprojection triggers on `OnEntityAttached`, `OnZoomLevelChanged`, `OnZoomTransitionFinished`, and a 50 ms `inkAnimTransparency` ticker guarded by a `0.5 px` anchor-hash delta check (`m_naLastAnchorHash`).
- **Styling:** One `inkShape` (`inkEShapeVariant.FillAndBorder`, `inkEJointStyle.MITER`) per node. Normal state: `fillOpacity = 0.20`, `borderOpacity = 0.80`, `lineThickness = 1.75`. Selected node: `fillOpacity = 0.36`, cream-gold border `(1.0, 0.96, 0.72, 1.0)`, `borderOpacity = 1.0`, `lineThickness = 3.5`.

### 2.3 123-Node Pins, Coloring & Tooltips (`TerritoryMapSystem.reds`)
- Registers all 123 nodes as `Mappins.DropPointStaticMappin` (`ServicePointDropPointVariant`), storing `mappinId -> nodeId` in C++ (`NcMapBindNodePin`).
- Suppresses vanilla campaign pins while sanitizer is active via `NcIsSuppressedVanillaMappinVariant` inside `BaseWorldMapMappinController` (`GetDesiredOpacityAndInteractivity`, `UpdateVisibility`, `UpdateIcon`).
- **Current vanilla atlas icon mapping** (by `NcMapGetNodeFlags(nodeId)` bitmask; ready to migrate to custom silhouettes per [`docs/ui-icons.md`](../ui-icons.md)):
  - `bit 3 (8)`: Active battle -> `n"map_bounty"`, scale `1.45`
  - `bit 0 (1)`: Faction HQ -> `n"fixer"`, scale `1.45`
  - `bit 5 (32)`: Active contract / op -> `n"gigs"`, scale `1.30`
  - `bit 1 (2)`: Logistics hub -> `n"dropbox"`, scale `1.25`
  - `bit 2 (4)`: Espionage asset -> `n"netservice"`, scale `1.25`
  - `bit 4 (16)`: Untitled (uncored) -> `n"minor_quest"`, scale `1.00`
  - Default node -> `n"minor_quest"`, scale `1.15`
- **Tinting:** `UnbindProperty(n"tintColor")` + `SetTintColor` from `NcMapGetNodeModeColorRgba(nodeId, -1)` (computed by `ComputeMapModeColorRgba` for the active map mode).
- **Tooltips:** Wraps `WorldMapTooltipController.SetData()` to populate `m_titleText` / `m_descText` from `NcMapGetNodeTooltipTitle` / `NcMapGetNodeTooltipDesc` and hide vanilla threat/fixer/fast-travel chrome.

### 2.4 Strategic Header Bar (`NeonAscendancy_HeaderBar`)
- Anchored `TopCenter` (`anchorPoint = (0.5, 0.0)`, `margin = (0, 184, 0, 0)`).
- Five buttons:
  1. `TERRITORY` (`n"na_mode_territory"`, mode `0`, cyan) — Faction ownership colors.
  2. `LOYALTY` (`n"na_mode_loyalty"`, mode `1`, amber) — Loyalty heat gradient.
  3. `CONTRACTS & OPS` (`n"na_mode_ops"`, mode `2`, gold) — Active battles, contracts, and covert ops highlight.
  4. `ZONES: ON / OFF` (`n"na_toggle_polys"`, cyan) — Toggles `m_naPolyOverlay` visibility.
  5. `ASCENDANCY HUB` (`n"na_open_hub"`, crimson) — Hybrid entry point to the Pass 2 Ascendancy Hub (currently shows a Pass 2 placeholder message in the inspector drawer).

### 2.5 Docked Node Inspector Drawer (`NeonAscendancy_NodeInspector`)
- Anchored `CenterRight` (`510x760`, right margin `48.0`, hidden until a node pin is clicked via `HandlePressInput` or `TryTrackQuestOrSetWaypoint`).
- Displays title (`NcMapGetNodeTooltipTitle`), telemetry body (`NcMapGetNodeInspectorBody`: controller, legal title, size/type/tags, garrison strength, loyalty %, disruption, adjacency, active ops/contracts), contextual action buttons gated by `NcMapGetNodeActionMask(nodeId)`, and a live result status line:

| Action Mask Bit | Button Name | Label | Native Call |
| --- | --- | --- | --- |
| `bit 0 (1)` / `bit 1 (2)` | `na_act_assault` | `LAUNCH ASSAULT` / `JOIN ACTIVE BATTLE` | `NcMapActionAssault(nodeId, nowSec)` |
| `bit 2 (4)` | `na_act_claim` | `FILE CITY HALL CLAIM` | `NcMapActionFileClaim(nodeId, nowSec)` |
| `bit 3 (8)` | `na_act_wiretap` | `WIRETAP` | `NcMapActionCovertOp(nodeId, 0, 1, nowSec)` |
| `bit 4 (16)` | `na_act_sabotage` | `SABOTAGE` | `NcMapActionCovertOp(nodeId, 1, 1, nowSec)` |
| `bit 5 (32)` | `na_act_unrest` | `UNREST` | `NcMapActionCovertOp(nodeId, 3, 1, nowSec)` |
| `bit 6 (64)` | `na_act_loy_up` / `na_act_loy_down` | `LOYALTY +2500 E$` / `-2500 E$` | `NcMapActionAdjustLoyalty(nodeId, ±2500)` |
| *(always shown)* | `na_act_track` | `TRACK WAYPOINT` | `UntrackCustomPositionMappin()` + `TrackMappin(m_naInspectorMappin)` |

---

## 3. Full-Screen Ascendancy Hub (5 Tabs) — Pass 2 (Spec)

### 3.1 Hybrid Entry Point C Integration

Both entry points open the **same** full-screen `NeonAscendancy_HubRoot` shell so state, hotkeys, and `Esc` back-out behave identically:

1. **Player Hub Menu — Journal Slot Repurpose (Primary):**
   - In Ascendancy runs (`NcIsSanitizerActive()`), the vanilla campaign quest log (`HubMenuItems.Journal` -> fullscreen `n"quest_log"` -> `questLogV2GameController` in `refs/cyberpunk/cyberpunk/UI/fullscreen/quest_log/questLogv2.swift`) has no campaign quests.
   - Wrap `MenuHubGameController` / `RadialMenuHubGameController` menu label setup (`MenuDataBuilder`) so the Journal tab displays `"ASCENDANCY"` in Ascendancy runs while retaining vanilla hotkey `J` (`OnHotkeySwitchToJournal` -> `ToggleMenu(n"quest_log")`) and top-bar cycling (`1` / `3`).
   - Wrap `questLogV2GameController.OnInitialize()` and `OnUninitialize()`: when `NcIsSanitizerActive()` is true, hide the vanilla quest-log child containers (`m_QuestListRef`, `m_QuestDetailsRef`, `m_QuestDetailsHeader`, `m_OptinalObjectivesGroupRef`, `m_CompletedObjectivesGroupRef`) and mount `NeonAscendancy_HubRoot` directly onto `GetRootCompoundWidget()`.
   - When `NcIsSanitizerActive()` is false (vanilla campaign saves), all wrappers pass through untouched.
2. **World Map Header Toggle (Secondary):**
   - Clicking `ASCENDANCY HUB` (`n"na_open_hub"`) in `WorldMapStrategicUI.reds` spawns the standard hub menu switch event to `n"quest_log"` (or invokes `MenuScenario_HubMenu` submenu switch), landing directly in the mounted Ascendancy Hub with top-bar highlighting kept in sync.
   - Optional context handoff: store a pending target tab index (e.g., `Contracts` or `Espionage`) in C++ before switching menus so deep-links from the World Map (or back to World Map from `Track on Map`) open directly to the right view.

### 3.2 Shell Layout (`1920x1080` Logical Space)

```text
┌─────────────────────────────────────────────────────────────────────────┐ y = 0
│  [Vanilla Top Hub Menu Bar: 1 CYBERWARE  INVENTORY  MAP  CHAR  ASCEND 3]│
├─────────────────────────────────────────────────────────────────────────┤ y = 184
│ [OVERVIEW] [POLITICS] [ESPIONAGE] [NCSE & N54] [CONTRACTS]  | ORG · E$  │ y = 234
├─────────────────────────────────────────────────────────────────────────┤ y = 248
│                                                                         │
│                     Active Tab Content Container                        │
│              (Left/Right 2-column or 3-column inkCanvas,                │
│               64 px side margins, 1792 x 742 px usable area)            │
│                                                                         │
├─────────────────────────────────────────────────────────────────────────┤ y = 990
│  [Q/E] Switch Tab   [Click] Select / Execute   [M] World Map   [Esc]    │ y = 1044
└─────────────────────────────────────────────────────────────────────────┘ y = 1080
```

- **Shared UI primitives (`UI/UiPrimitives.reds`):** Extract button builder, panel card (`bg` + top accent `bar` + header), horizontal progress bar (filled `inkRectangle` inside track), paged list controller (`Prev / Page X of Y / Next` buttons to avoid complex custom scrollbars in Pass 2), and currency/percent formatters.
- **Refresh model:** Event-driven on tab switch and after every player action button press; optional 1 Hz `inkAnimTransparency` ticker only while on Tab 4 (NCSE live trading clock/prices) or Tab 5 (contract hold timers).

### 3.3 Tab-by-Tab Specification

#### Tab 1 — Overview & Economy
- **Left Column (~48%): Organization, Treasury & Ledger**
  - **Identity & Employment Card:** Player status (`Freelance`, Employer + `PlayerRank`, or Founded Org name), controlled node count, pending wallet payout (`NcSimGetPlayerPendingPayout()`) with `CLAIM PAYOUT` button (`NcSimDrainPlayerPendingPayout()`).
  - **Treasury & 12-Week Rolling Ledger:** Current eddies (`NcSimGetFactionEddies()`), Political Influence (`NcSimGetFactionInfluence()`), Intel (`NcSimGetFactionIntel()`), Manpower (`NcSimGetFactionManpower()`), and a compact 12-week ledger table (week index, gross revenue, upkeep/payroll, net delta).
  - **Active Deals:** List of bilateral trade/supply deals (`DealRecord`: counterparty, good kind, cadence, eddies/tick, state) with cancel/inspect controls when the player has org authority.
- **Right Column (~52%): Tech Research, Special Tech & Stockpiles**
  - **5-Category Tech Research Focus:** Tier progress (`T1`–`T5`) and active research focus selector across all 5 categories locked in [`lead-decisions.md`](lead-decisions.md) C6:
    1. `Weapons` (`T1–T5`)
    2. `Cyberware` (`T1–T5`)
    3. `Vehicles` (`T1–T5`)
    4. `Drugs` (`T1–T5`)
    5. `Robotics` (`T1–T5`: T1 none, T2 recon drones, T3 combat drones, T4 mechs, T5 elite mechs/gunships/androids)
  - **Faction Special Tech Tree:** Separate unlock card for the faction's signature special tech tree (e.g., faction power armor / exoskeletons or equivalent faction-specific high-tier unlock, plus player-founded org special tech). Every special starts unresearched and displays prerequisite, cost/progress, and unlocked state.
  - **Materiel Stockpiles:** Compact inventory bars for branch stockpiles and supply status across controlled nodes.

#### Tab 2 — Politics & City Hall
- **Left Column (~50%): Internal Politics & Policy**
  - **Internal Blocs:** List of faction blocs (`BlocRuntime`: name, satisfaction bar `0–100%`, active demand, escalation state `BlocEscalation`, MaxTac intervention indicator).
  - **Civil War Banner (conditional):** Shown when a civil war is active (`Loyalists` vs. `Dissenters` strength & node split).
  - **Policy Slots:** Active faction/org policy slots (`PolicyOptionDef`) with swap buttons when authorized.
- **Right Column (~50%): City Hall & Diplomacy**
  - **City Hall Chamber:** 3-way party seat/influence bars (`ProCorp`, `Federalist`, `ProGang`), sitting Mayor party (`NcSimGetCityMayorParty()`), countdown to next election (`NcSimGetDaysUntilElection()`), and Lobbying action buttons (spend Eddies / Political Influence to back a party or bill).
  - **Diplomacy Matrix:** Paged list of factions showing `RelationLevel`, active pacts (`PactRecord`), wars, and diplomatic actions (propose pact / declare war when player leads a faction).

#### Tab 3 — Espionage
- **Left Column (~46%): Spy Networks & Counter-Intel**
  - **Faction Intel Selector:** Target faction list with current penetration tier badge (`None` / `Operational` / `Full`), network progress bar, and faction intel pool (`NcSimGetFactionIntel()`).
  - **Active & Detected Wiretaps:** Outgoing wiretaps (source node, intel yield/day) and detected hostile wiretaps on friendly nodes with a `PURGE` action button.
- **Right Column (~54%): Covert Operations**
  - **Active Ops Queue:** Running operations (op kind, target node/faction, contractor tier, remaining hours, discovery risk).
  - **Launch Covert Op Form:** Selector for Target Faction/Node, Operation Kind (`Wiretap`, `Sabotage`, `Intel Theft`, `Foment Unrest`, `Assassination`), and Execution Tier (`Street` / `Pro` / `Legend` contractor or `Assign to V` for an in-world contract), with live cost & success/detection odds readout.

#### Tab 4 — NCSE Stock Market & N54 Wire
- **Left Column (~58%): Night City Stock Exchange (NCSE)**
  - **Market Clock Header:** Live NYSE-modeled trading status (`NcMarketIsOpen()`, `NcMarketGetSessionPhaseName()`, `09:30–16:00` Mon–Fri) + V's total portfolio value (`NcMarketGetPlayerPortfolioValue()`).
  - **Category Filter Pills:** `ALL`, `MEGACORPS`, `GANG FRONTS`, `EXTERNAL` (matching `NcMarketGetTickerKind()`).
  - **24-Ticker Table (Paged):** Symbol, company name, current price (`NcMarketGetTickerPrice`), daily `%` delta vs. previous close (`NcMarketGetTickerPrevClose`), and V's long/short share count (`NcMarketGetPlayerShares`). Clicking a row selects it in the Order Ticket.
  - **Order Ticket Footer:** Selected ticker summary + quantity stepper (`1` / `10` / `50`) + `BUY`, `SELL`, `SHORT`, `COVER` buttons wired to `NcMarketPlacePlayerOrder(symbol, side, shares, nowSec)` with inline confirmation/error text.
- **Right Column (~42%): N54 Wire**
  - Reverse-chronological live feed from `NcNewsGetCount()` (`NcNewsGetCategory`, `NcNewsGetSymbol`, `NcNewsGetShockBp`, `NcNewsGetHeadline`, `NcNewsGetSummary`).
  - Each item displays a color-coded category tag, linked ticker + shock `%` badge (clicking jumps the left table selection to that ticker), headline, and 2-line summary.

#### Tab 5 — Contracts (Fixer Net & Faction Orders)
- **Left Column (~54%): Open Contract Board**
  - Channel filter pills (`ALL`, `FIXER NET`, `FACTION ORDERS`) over up to 12 open board offers (`NcContractGetCount()`, `NcContractGetChannel()`).
  - Each row shows title, sponsor faction, contract kind, target node name, reward eddies, and Faction Order performance bonus badge.
- **Right Column (~46%): Briefing & Active Contracts**
  - **Selected Offer Detail:** Full briefing (`NcContractGetBriefing()`), target node location, reward breakdown, `ACCEPT CONTRACT` (`NcContractAccept()`), and `TRACK ON MAP` (switches to World Map and locks GPS/inspector on `NcContractGetTargetNodeId()`).
  - **V's Active Contracts (up to 3 slots):** Accepted contracts with 48-hour hold countdown, current objective state, and `TRACK ON MAP` button.

### 3.4 Native Bridge Readiness for Pass 2

| Hub Tab | Already Exported in `NativeBridge.reds` | New `Nc*` Exports Needed in `Main.cpp` + `NativeBridge.reds` |
| --- | --- | --- |
| **Tab 1: Overview & Economy** | `NcHasPlayerOrg`, `NcGetPlayerOrgName`, `NcGetPlayerOwnedCount`, `NcGetPlayerTreasury`, `NcSimGetFactionEddies/Influence/Intel/Manpower`, `NcSimGetPlayerPendingPayout/Drain`, `NcFactionGetWeapons/Cyberware/Vehicles/RoboticsTier`, `NcSimGetDayIndex/WeekIndex` | Player employment/rank getter, 12-week ledger rows, Drugs tier + research focus get/set, Special Tech tree list/status/start-research, materiel stockpile counts, active deals list/cancel. |
| **Tab 2: Politics & City Hall** | `NcSimGetCityMayorParty`, `NcSimGetDaysUntilElection` | City Hall 3-party shares + lobby action, internal blocs list/status, civil war state, active policy slots get/set, inter-faction relations & pacts list/actions. |
| **Tab 3: Espionage** | `NcSimGetFactionIntel`, `NcMapActionCovertOp` | Spy network penetration tier per faction, active & detected wiretaps list + purge action, active covert ops list (with timers), launch-op odds/cost preview. |
| **Tab 4: NCSE & N54 Wire** | **Complete:** `NcMarketIsOpen`, `NcMarketGetSessionPhaseName`, `NcMarketGetTickerCount/Symbol/Name/Kind/Price/OpenPrice/PrevClose`, `NcMarketGetPlayerShares`, `NcMarketGetPlayerPortfolioValue`, `NcMarketPlacePlayerOrder`, `NcNewsGetCount/Headline/Summary/Symbol/Category/ShockBp`. | Optional: ticker intraday/history sparkline points if desired later. |
| **Tab 5: Contracts** | **Mostly complete:** `NcContractGetCount/Id/Status/Channel/Kind/SponsorFactionId/TargetNodeId/RewardEddies/Title/Briefing`, `NcContractAccept`, `NcContractComplete`. | Hold-expiry remaining seconds (`NcContractGetExpiresInSec`), Faction Order bonus readout, optional pending-map-focus node handoff. |

---

## 4. Verification Checklist

### Static Checks (Required Before Any UI Commit)
1. `tools/verify.sh` passes (redscript compile + lint + format).
2. `tools/verify-native.sh` passes whenever `native/` bindings or `map_overlay` geometry change.

### In-Game Checks (When Deployed with `tools/deploy.sh`)
- **Logs:** Zero script/plugin errors in `r6/logs/redscript_rCURRENT.log` and `red4ext/logs/`.
- **Layout clearance:** Custom top bars sit cleanly below the vanilla hub menu underline (`y = 184.0`) at 1080p, 1440p, and 4K.
- **Input isolation:** Clicking buttons or dragging over `NeonAscendancy_HeaderBar`, `NeonAscendancy_NodeInspector`, or `NeonAscendancy_HubRoot` never pans the map or activates pins underneath.
- **Projection stability:** Territory polygons track all 123 pins smoothly across pan and zoom transitions (`WorldMapOverlay: homography=ok` logged once per open).
- **Teardown & re-entry:** Opening and closing World Map / Ascendancy Hub repeatedly leaves zero duplicated widgets or lingering `inkAnimProxy` tickers.
- **Vanilla save safety:** Loading a vanilla campaign save shows no Pause Menu Ascendancy entry, no suppressed vanilla map pins, and the normal vanilla Journal.
