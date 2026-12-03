# Neon Ascendancy UI Architecture

Status: **approved**. This guide includes the Ascendancy Hub and World Map toolkit and their controller routing.

Companion docs:
- [`docs/ui-icons.md`](../ui-icons.md) — custom UI & World Map icon authoring, Linux `WolvenKit.CLI` `.xbm`/`.inkatlas` pipeline, and Codeware-free Redscript binding.
- [`docs/research/world-map-visualization.md`](../research/world-map-visualization.md) — CP2077 2.5 3D World Map layer stack, `EntityPreview` rendering, and homography research.
- [`docs/design/lead-decisions.md`](lead-decisions.md) — settled gameplay contracts (including C6 `robotics` 5th tech category + faction-exclusive `"special"` tech tree).
- Domain data models: [`economy-data-model.md`](economy-data-model.md), [`politics-data-model.md`](politics-data-model.md), [`espionage-data-model.md`](espionage-data-model.md), [`market-data-model.md`](market-data-model.md), [`territory-data-model.md`](territory-data-model.md).

---

## Locked Design Decisions

1. **Hub Entry Point:** The Player Hub uses the Journal slot as **Ascendancy** in Ascendancy runs.
2. **World Map Pass 1 Scope:** Include **filled territory polygon overlays** alongside the 123-node colored pins, map mode filters, docked node inspector drawer, and contextual actions from Pass 1.
3. **Implementation Order:** Build and verify **World Map Pass 1 first** (implemented), then build the **5-tab Full-Screen Ascendancy Hub** (+ Player Hub menu entry).
4. **Input Support.** Build mouse and controller access together. Keep the host menu’s input actions, then scope custom focus to the relevant view.
5. **In-World PC Browser (`NETdir://ncity.pub`):** **Dropped.** All gameplay and information live in V's World Map + Ascendancy Hub.

---

## Core Principles & Codeware-Free Ink Patterns

- **Codeware-free redscript 1.x:** Built strictly on vanilla `inkWidget`, `inkCanvas`, `inkRectangle`, `inkShape`, `inkText`, `inkHorizontalPanel`, `inkVerticalPanel`, `inkMenuScenario`, `WorldMapMenuGameController`, and `MappinSystem` APIs.
- **Paper-thin Redscript adapters:** All polygon generation, 4-anchor homography math, color mode resolution, action validation, and simulation state transitions run in C++20 (`native/lib/sim/` + `native/plugin/Main.cpp`) and are called through `Nc*` functions in [`NativeBridge.reds`](../../src/r6/scripts/NeonAscendancy/Core/NativeBridge.reds).
- **Unified 123-Node Model:** Both map pins and filled territory polygons are driven directly by the 123 `garrison_nodes` owned by `WorldSimEngine`.
- **Vanilla Save Isolation:** Every gameplay UI injection (Pause Menu action, World Map vanilla-pin suppression, Hub Journal repurposing) is gated on an active Ascendancy run (`NcIsSanitizerActive()` or `na_clean_slate > 0`), leaving vanilla campaign saves completely untouched.

### Building UI with the Ink toolkit

Use the `NeonAscendancy.UI` module. [UiPrimitives.reds](../../src/r6/scripts/NeonAscendancy/UI/UiPrimitives.reds) owns the visual system and [UiNavigation.reds](../../src/r6/scripts/NeonAscendancy/UI/UiNavigation.reds) owns shared focus and input helpers.

| Need | Toolkit | Use |
| --- | --- | --- |
| Content grouping | `UiCanvas`, `UiCard`, `UiHeaderBand`, `UiSectionTitle`, `UiRule` | Use a filled header for a pane title or a persistent detail strip. Use open space around the main groups. |
| Background surfaces | `UiPlate` | Use `Panel` for grouped content, `Inset` for rows and tickets, `Readout` for high-priority values, and `Overlay` for a busy backdrop such as the World Map. Fills and outlines use `inkRectangle` with explicit widget opacity. |
| Text and data | `UiText`, `UiConstrainText`, `UiLabel`, `UiTextBox`, `UiMetric`, `UiProgress` | Use the shipped Rajdhani Medium for body copy and Semi-Bold for controls and emphasis. Set the width of each metric and right-align numeric columns. Use bounded text when a dynamic title shares a row with a control. Keep type sizes fixed across pages and use wrapping or an ellipsis for overflow. |
| Actions | `UiButton` | Use `Command` for an operation, `Tab` for switching views, and `Row` for a selectable list entry. Each has a dark idle fill and a red frame. Use a left-aligned name for a simple row and passive labels for table cells. |
| Interaction states | `UiHighlight`, `UiSetControlHover`, `UiSetControlFocus` | Teal fill and a cyan marker indicate selection. Use a full-height rail flush with the left edge on commands and rows, and an underline inset from the frame on tabs. A light outline indicates pointer hover. A stronger outline indicates controller focus and can move independently of selection. |
| Motion | `UiReveal`, `UiRevealTabMarker` | Fade in a newly opened pane over 160 ms. On a tab change, sweep the selected underline over 140 ms. Keep text, frames, and hit targets stationary. Both effects respect the game’s accessibility option for fewer HUD decorations (`FluffReduction`). |
| Controller and hints | `UiFocusGroup`, `UiIsGamepad`, `UiDirection`, `UiConsume`, `UiSpawnButtonHints` | Give the active surface a focus group and route all activation through the same command handler. |

**Layout and text.** Design fullscreen content in the Hub’s 1920×1080 reference space. Measure the host canvas and scale proportionally. Leave space for native tabs, HUD hints, and the player’s longest plausible data values. Give generated copy a width and height with `UiTextBox`. Budget about 26 design pixels per line at 20-point Rajdhani. Check long place names with their HQ suffix and leave a separate column for the row action. Use red for structure and combat, cyan for interactive states and positive changes, amber for risk, and gold for currency and payouts. If membership gates a view, show the reason and a useful route forward. Show any public data that is already available.

**Wiring a control.** Create its `UiButton`, add it to the surface’s `UiFocusGroup`, and keep a binding to a stable command key. A list row key should include its underlying record ID. Register `OnEnter` and `OnLeave` for hover. In pointer `OnRelease`, check that the event is free and matches the control’s action before calling `UiConsume` and dispatching the command. Controller press captures the focused command. Release executes it only if that command still has focus. After a rebuild, restore list focus by record ID and pager focus by direction. A page with an order ticket, briefing, or diplomatic action must select a visible record. Opening the faction roster focuses the current faction and closing it returns focus to Browse.

**Using the host.** Gate Ascendancy mounting and hook overrides on the active run. Only consume actions the active custom surface owns. Let the host handle bumper navigation and its dispatcher’s Back path. A custom view can handle Back while it has a local layer to dismiss. Unregister callbacks and blackboard listeners, stop animation proxies, clear focus, and remove mounted widgets during teardown. Widget builders return strong `ref<T>` handles to avoid the redscript 1.x VM weak-return crash when a caller discards their result.

**Reusing game assets.** The shipped Journal declares `base\gameplay\gui\common\buttonhints.inkwidget` as an external library. `UiSpawnButtonHints` uses its `Root` item. Pass action names to `AddButtonHint` so the game supplies glyphs for the current device. Check the host resource’s local items and external libraries before choosing a template. For maps, use the native input hint container and follow the [map icon pipeline](../ui-icons.md) for atlas-backed pins. [RedModding Ink widget guide](https://wiki.redmodding.org/scripting-cyberpunk/scripting/game-systems/ui-scripting/guide-to-ui-basics/ui-basics-part-3-adding-ink-widgets)

**Projection.** For a map layer mounted under `EntityPreview`, derive the local-to-global transform from `WidgetUtils.LocalToGlobal` at two positions. The World Map’s existing animation callback updates projection while the entity is attached. Stop the callback’s proxy on detach.

---

## UI Surface Inventory

| Surface | Redscript Adapter | C++ Backing | Status |
| --- | --- | --- | --- |
| Main Menu (`Start Ascendancy`) | [`UI/MainMenuEntry.reds`](../../src/r6/scripts/NeonAscendancy/UI/MainMenuEntry.reds) | `native/plugin/Main.cpp` (`NcArmAscendancyStart`) | **Implemented** |
| Pause Menu (Ascendancy status/action) | [`UI/PauseMenuEntry.reds`](../../src/r6/scripts/NeonAscendancy/UI/PauseMenuEntry.reds) | `native/plugin/Main.cpp` (`NcGetPauseMenuLabel`) | **Implemented** |
| HUD Toasts | [`Core/HudNotify.reds`](../../src/r6/scripts/NeonAscendancy/Core/HudNotify.reds) | `native/plugin/Main.cpp` (`NcPopHudNotice`) | **Implemented** |
| World Map Pins, Tooltips & Pin Filter | [`Map/TerritoryMapSystem.reds`](../../src/r6/scripts/NeonAscendancy/Map/TerritoryMapSystem.reds) | `native/lib/sim/map_overlay.{hpp,cpp}`, `world_sim.{hpp,cpp}` | **Implemented** |
| World Map Polygons, Header Bar & Inspector | [`Map/WorldMapStrategicUI.reds`](../../src/r6/scripts/NeonAscendancy/Map/WorldMapStrategicUI.reds) | `native/lib/sim/map_overlay.{hpp,cpp}`, `Main.cpp` | **Implemented** with shared Ink styling and a scoped controller focus group |
| Custom Map & Hub Icons | `TerritoryMapSystem.reds` + `tools/build-ui-icons.py` | VFS `.archive` (`map_icons.{xbm,inkatlas}`) | **Implemented; in-game QC pending** ([`docs/ui-icons.md`](../ui-icons.md)) |
| Full-Screen Ascendancy Hub (5 Tabs) | `UI/AscendancyHubUI.reds` + `UI/UiPrimitives.reds` | `native/lib/sim/{economy,politics,espionage,market,world_sim}` | **Implemented** with native input hints and controller focus |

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
- The gameplay system polls `NcPollHudNotice()` during play and spaces five-second vanilla HUD messages. Wars, raids on your territory, and territory losses use the warning channel. Promotions, payouts, and N54 headlines use the onscreen channel.
- The native queue holds eight notices and keeps one citywide update pending. It presents player-faction alerts first and limits citywide updates to one every 90 seconds. The HUD skips polling while a menu is open.
- Clean Slate shows a welcome message that points to the Hub and Strategic Map. The `na_welcome_shown` quest fact records it in the save.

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
       └─ NeonAscendancy_NodeInspector (inkCanvas, CenterRight, 510x790, right margin 48.0)
```

### 2.2 Filled Bounded-Voronoi Territory Overlays (`native/lib/sim/map_overlay.{hpp,cpp}`)
- **Polygon generation (`BuildBoundedVoronoiPolygons`):** Starts from a 12-gon of `DefaultMapNodeRadiusCap(wx, wy)` (tighter in dense Night City core, wider in outer Badlands) around each of the 123 nodes and clips against every neighbor's perpendicular bisector. Guarantees deterministic, strictly convex, non-overlapping polygons with shared edges.
- **4-anchor projective homography (`SolveHomography4Pt`):**
  - `TerritoryMapSystem` registers 4 invisible `NA_ANCHOR_0..3` mappins (`z = 25.0`, `opacity = 0.0`, `interactive = false`, `isVisibleInFilterAndZoom = true`).
  - `WorldMapStrategicUI` reads their native screen positions via `WidgetUtils.LocalToGlobal`, converts into `m_naPolyOverlay` local space, feeds `NcMapSetAnchorScreen(0..3, lx, ly)`, and calls `NcMapUpdateHomography()` (Hartley-normalized 3x3 DLT solved by Gaussian elimination with partial pivoting).
  - Reprojection triggers on `OnEntityAttached`, `OnZoomLevelChanged`, `OnZoomTransitionFinished`, and a single looping 50 ms Ink animation. Check each anchor against its last successful projection. A movement of 0.25 local pixels in either axis triggers a solve. Hide stale polygons when an anchor or solution is unavailable and retry on the next tick.
- **Styling:** One `inkShape` (`inkEShapeVariant.FillAndBorder`, `inkEJointStyle.MITER`) per node. Normal state: `fillOpacity = 0.20`, `borderOpacity = 0.80`, `lineThickness = 1.75`. Selected node: `fillOpacity = 0.36`, cream-gold border `(1.0, 0.96, 0.72, 1.0)`, `borderOpacity = 1.0`, `lineThickness = 3.5`.

### 2.3 123-Node Pins, Coloring & Tooltips (`TerritoryMapSystem.reds`)
- Registers all 123 nodes as `Mappins.DropPointStaticMappin` (`ServicePointDropPointVariant`), storing `mappinId -> nodeId` in C++ (`NcMapBindNodePin`).
- Suppresses vanilla campaign pins while sanitizer is active via `NcIsSuppressedVanillaMappinVariant` inside `BaseWorldMapMappinController` (`GetDesiredOpacityAndInteractivity`, `UpdateVisibility`, `UpdateIcon`).
- **Map icons.** `NcMapGetNodeIconPart` selects the atlas part for military, logistics, economy, espionage, or technology. Logistics takes precedence. The [map icon guide](../ui-icons.md) describes native texture slots, packing, and runtime sizing.
- **Tinting:** `UnbindProperty(n"tintColor")` + `SetTintColor` from `NcMapGetNodeModeColorRgba(nodeId, -1)` (computed by `ComputeMapModeColorRgba` for the active map mode).
- **Tooltips:** Wraps `WorldMapTooltipController.SetData()` to populate `m_titleText` / `m_descText` from `NcMapGetNodeTooltipTitle` / `NcMapGetNodeTooltipDesc` and hide vanilla threat/fixer/fast-travel chrome.

### 2.4 Strategic Header Bar (`NeonAscendancy_HeaderBar`)
- Anchored `TopCenter` (`anchorPoint = (0.5, 0.0)`, `margin = (0, 184, 0, 0)`).
- Four buttons:
  1. `TERRITORY` (`n"na_mode_territory"`, mode `0`) — Faction ownership colors.
  2. `LOYALTY` (`n"na_mode_loyalty"`, mode `1`) — Loyalty heat gradient.
  3. `CONTRACTS & OPS` (`n"na_mode_ops"`, mode `2`) — Active battles, contracts, and covert ops highlight.
  4. `ZONES: ON / OFF` (`n"na_toggle_polys"`) — Toggles `m_naPolyOverlay` visibility.

- On controller, D-pad Up opens the strategy controls while the vanilla custom filter list is closed. D-pad moves focus and A/Cross uses the focused control. B/Circle returns to the map. The native map still handles pan and zoom.

### 2.5 Docked Node Inspector Drawer (`NeonAscendancy_NodeInspector`)
- Anchored `CenterRight` (`510x790`, right margin `48.0`, hidden until a node pin is clicked via `HandlePressInput` or `TryTrackQuestOrSetWaypoint`).
- A/Cross on a territory pin opens the inspector with Track Waypoint focused. D-pad navigation reaches the contextual commands and Close. B/Circle or Escape returns to the map. Fast-travel and Delamain destination selection use the game’s own controls. While the inspector is open, its tactical data refreshes when the in-game minute changes.
- Displays title (`NcMapGetNodeTooltipTitle`), telemetry body (`NcMapGetNodeInspectorBody`: controller, legal title, size/type/tags, garrison strength, loyalty %, disruption, adjacency, active ops/contracts), contextual action buttons gated by `NcMapGetNodeActionMask(nodeId)`, and a live result status line:

| Action Mask Bit | Button Name | Label | Native Call |
| --- | --- | --- | --- |
| `bit 0 (1)` / `bit 1 (2)` | `na_act_assault` | `LAUNCH ASSAULT` / `JOIN ACTIVE BATTLE` | `NcMapActionAssault(nodeId, nowSec)` |
| `bit 2 (4)` | `na_act_claim` | `FILE CITY HALL CLAIM` | `NcMapActionFileClaim(nodeId, nowSec)` |
| `bit 3 (8)` | `na_act_wiretap` | `WIRETAP` | `NcMapActionCovertOp(nodeId, 0, 1, nowSec)` |
| `bit 4 (16)` | `na_act_sabotage` | `SABOTAGE` | `NcMapActionCovertOp(nodeId, 1, 1, nowSec)` |
| `bit 5 (32)` | `na_act_unrest` | `UNREST` | `NcMapActionCovertOp(nodeId, 3, 1, nowSec)` |
| `bit 6 (64)` | `na_act_loy_up` / `na_act_loy_down` | `LOYALTY +2500 E$` / `-2500 E$` | `NcMapActionAdjustLoyalty(nodeId, ±2500)` |
| *(always shown)* | `na_act_track` | `TRACK WAYPOINT` | Resolve the live pin by node ID, then call `UntrackCustomPositionMappin()` and `TrackMappin(pin)`. |

---

## 3. Full-Screen Ascendancy Hub (5 Tabs) — Pass 2

### 3.1 Player Hub Entry

The Player Hub opens `NeonAscendancy_HubRoot` through the vanilla Journal
menu (`n"quest_log"`). In Ascendancy runs, `MenuDataBuilder` labels that slot
**Ascendancy**. The `J` shortcut and the vanilla `1` / `3` tab cycling both
reach it. The shipped `quest_log` menu uses `questLogGameController`.
Its Ascendancy path mounts the Hub in place of the Journal content and keeps
the vanilla Back handler. The Hub scales its 1920×1080 design to the Journal
root's native canvas. Campaign saves run the normal Journal lifecycle.

**Track on Map** passes a node ID and world position from the contract board
to the World Map. Faction territory rows use the same handoff. The map opens the node inspector at the requested position and attempts to track the matching pin. If the pin is unavailable, the inspector explains how to retry.

### 3.2 Hub shell and input

The native Hub frame surrounds an inset content area. The tab strip and the Overview’s faction selector sit on dark filled surfaces with cyan selection markers. Content panes use red header bands, with more opaque inset rows for selectable records and muted red readouts for key values. The footer shows native action glyphs. Each tab owns its geometry within the 1792×732 inner content canvas.

- **Controller.** Use the D-pad to move focus, A/Cross to select, and LT/RT for the previous or next Ascendancy tab. LB/RB still cycle the outer game menus. B/Circle dismisses the faction roster before closing the Hub.
- **Mouse and keyboard.** Click a tab, row, or command. Q/E switches Ascendancy tabs with the game’s menu bindings. M opens the World Map. Escape uses the native Back dispatcher.
- **Rendering.** Tab or command changes rebuild the page content and retain the focused command when possible. A tab changed with LT/RT or Q/E starts on its tab control. The main tabs, feedback surface and hints stay mounted. Animate only an incoming view or its selected tab marker. Paging a list, changing quantity, and refreshing telemetry update in place without replaying the entrance.

### 3.3 Tab-by-Tab Specification

#### Tab 1 — Overview & Economy

Use **Browse** or **Prev / Next** to inspect the world roster and factions
created during play. The Scavs are excluded. **My Overview** returns to V's
finances and management controls. Other factions' views show controlled
territory, legal titles, and available relations with V's faction.
Operational or Full intelligence reveals treasury and active manpower.
View Network opens Espionage with that rival selected. Current tech tiers are visible wherever the faction has technology data.
Full intelligence also reveals the active research target and its next tier,
including funded special-tech research.

- **Left Column (~48%): Organization, Treasury & Ledger**
  - **Identity & Employment Card:** Player status (`Freelance`, Employer + `PlayerRank`, or Founded Org name), controlled node count, pending wallet payout (`NcSimGetPlayerPendingPayout()`) with `CLAIM PAYOUT` button (`NcSimDrainPlayerPendingPayout()`).
  - **Treasury & 12-Week Rolling Ledger:** Current eddies (`NcSimGetFactionEddies()`), Political Influence (`NcSimGetFactionInfluence()`), Intel (`NcSimGetFactionIntel()`), Manpower (`NcSimGetFactionManpower()`), and a compact 12-week ledger table with six rows per page. Gross revenue, upkeep/payroll and net are right-aligned. Net bars share a zero line and a scale across both pages.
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

#### Tab 4 — Stock Market
- **Left Column (~58%): Night City Stock Exchange (NCSE)**
  - **Market Clock Header:** Live NYSE-modeled trading status (`NcHubMarketSession()`, `09:30–16:00` Mon–Fri) + V's total portfolio value (`NcMarketGetPlayerPortfolioValue()`) + V's real inventory wallet, with cash held for queued orders (`NcHubMarketEscrow()`).
  - **Category Filter Pills:** `ALL`, `MEGACORPS`, `GANG FRONTS`, `EXTERNAL` (matching `NcHubTickerKind()`).
  - **24-Ticker Table (Paged):** Symbol, company name, current price (`NcMarketGetTickerPrice`), daily `%` delta vs. previous close (`NcMarketGetTickerPrevClose`), and V's long/short share count (`NcMarketGetPlayerShares`). Clicking a row selects it in the Order Ticket.
  - **Order Ticket Footer:** Selected ticker, estimated trade value, and market versus next-open execution + quantity stepper (`1` / `10` / `50`) + `BUY`, `SELL`, `SHORT`, `COVER` buttons wired through `NeonAscendancy_PlaceMarketOrder` (`Gameplay/MarketWallet.reds`) to `NcHubPlaceOrder(symbol, side, shares, nowSec, realEddies)`, which returns `"<cashDelta>|<message>"`; the cash change is applied to V's inventory at once and the message shown inline.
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

### 3.4 Implemented Bridge

The Hub uses the existing `NcSpecialTech*`, ticker, news, and contract queries.
The additive `NcHub*` bindings cover the economy, politics, and espionage
views and save player commands through WorldSim. New market bindings match
the native clock and ticker-category types. The exchange trades against V's
real inventory eddies; asynchronous NCMX settlements are paid into the
inventory by `NcWorldSimDrainCashSettlement()` with a HUD toast. **Claim
Payout** moves salary and contract rewards only. Clock and hold values refresh when opening a tab or
using a control.

Existing pact status, pact breaking, and war declarations are available.
Creating a new pact needs a simulation rule for proposing and accepting a
pact. The covert planner supports Street, Pro, and Legend contractors.
Direct assignment to V needs a gameplay hook that starts the objective and
reports its outcome. The contract board can accept existing faction orders.

| Hub tab | Bridge |
| --- | --- |
| Overview & Economy | `NcHubRank`, `NcHubControlledNodes`, `NcHubLedger`, `NcHubDeal*`, `NcHubResearch`, `NcHubSetResearch`, `NcHubSupply`, `NcSpecialTech*` |
| Politics & City Hall | `NcHubCityShares`, `NcHubLobby*`, `NcHubBloc*`, `NcHubCivilWar`, `NcHubPolicies`, `NcHubAdoptPolicy`, `NcHubRelation`, `NcHubDiplomacy` |
| Espionage | `NcHubVisibility`, `NcHubPenetration`, `NcHubWiretap*`, `NcHubPurgeWiretap`, `NcHubActiveOps`, `NcHubTargetNodes`, `NcHubOpPreview`, `NcHubLaunchOp` |
| NCSE & N54 Wire | `NcMarketGetTicker*`, `NcMarketGetPlayer*`, `NcHubMarketSession`, `NcHubTickerKind`, `NcHubPlaceOrder`, `NcNewsGet*` |
| Contracts | `NcContractGet*`, `NcHubAcceptContract`, `NcHubContractPerformanceBonus`, `NcHubContractObjective` |

---

## 4. Verification Checklist

### Static Checks (Required Before Any UI Commit)
1. `tools/verify.sh` passes (redscript compile + lint + format).
2. `tools/verify-native.sh` passes whenever `native/` bindings or `map_overlay` geometry change.

### In-Game Checks (When Deployed with `tools/deploy.sh`)
- **Logs:** Zero script/plugin errors in `r6/logs/redscript_rCURRENT.log` and `red4ext/logs/`.
- **Layout clearance.** Check the native tab bar and footer at 1080p, 1440p, 4K, and ultrawide. Use both a Freelance save and a faction save with populated data. Confirm long faction names, contracts, and news copy fit their sections.
- **Motion and focus.** Switch tabs rapidly with a controller, reverse direction, and open and dismiss the roster or inspector mid-fade. The underline should stay inside its frame and text should keep its size. Repeat with `FluffReduction` enabled. Page through the ledger, exchange, diplomacy list, and contract board and compare each detail or action with the visible selection.
- **Surface contrast.** Check filled controls, tab markers, and fine outlines against both the Hub background and a brightly colored map. Move focus away from a selected row and confirm that both states are visible. Page through short and long faction names and values and check that font sizes stay fixed.
- **Controller access.** Use the Hub without a mouse. Change tabs and pages, select a faction and ticker, adjust quantity, and open a contract location. Verify that focus survives a page refresh, an action fires once, and LB/RB still reach the native game menus.
- **Map focus.** Open strategy controls with D-pad Up and navigate modes and zones. Open a territory pin with A/Cross, set a waypoint, dismiss the inspector with B/Circle, and verify native quick filters and zoom still work. Repeat after switching from a controller to a mouse.
- **Input isolation:** Clicking buttons or dragging over `NeonAscendancy_HeaderBar`, `NeonAscendancy_NodeInspector`, or `NeonAscendancy_HubRoot` never pans the map or activates pins underneath.
- **Projection stability:** Territory polygons track all 123 pins smoothly across pan and zoom transitions (`WorldMapOverlay: homography=ok` logged once per open).
- **Teardown & re-entry:** Opening and closing World Map / Ascendancy Hub repeatedly leaves zero duplicated widgets or lingering `inkAnimProxy` tickers.
- **Vanilla save safety:** Loading a vanilla campaign save shows no Pause Menu Ascendancy entry, no suppressed vanilla map pins, and the normal vanilla Journal.
