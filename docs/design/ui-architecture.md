# Neon Ascendancy UI Architecture

Status: **approved** (2026-11-29; owner decisions locked).

## Locked Design Decisions

1. **Hub Entry Point (C — Hybrid):** Accessible both via a **World Map header toggle** and via a **Player Hub menu entry** (repurposing the disabled vanilla Journal slot or adding a dedicated Hub tab).
2. **World Map Pass 1 Scope:** Include **filled territory polygon overlays** alongside the 123-node colored pins, map mode filters, docked node inspector drawer, and contextual actions from Pass 1.
3. **Implementation Order:** Build and verify **World Map Pass 1 first**, then build the **5-tab Full-Screen Ascendancy Hub** (+ Player Hub menu entry).
4. **Input Support:** **Mouse + keyboard first**; full simultaneous gamepad focus navigation deferred to a later polish pass.
5. **In-World PC Browser (`NETdir://ncity.pub`):** **Dropped.** All gameplay and information live in V's World Map + Ascendancy Hub.

## Core Principles

- **Codeware-free redscript 1.x:** Built strictly on vanilla `inkWidget` / `inkShape` / `inkMenuScenario` / `WorldMapMenuGameController` / `MappinSystem` APIs.
- **Paper-thin Redscript adapters:** All polygon generation, 4-anchor homography math, screen-space vertex projection, action validation, and state transitions run in C++20 (`native/core/` + `native/plugin/Main.cpp`).
- **Unified 123-Node Model:** Both map pins and filled territory polygons are driven directly by the 123 `garrison_nodes` owned by `WorldSimEngine`, eliminating any split between legacy 96-cell control centers and the live 7-pillar simulation.

---

## 1. World Map (`WorldMapMenuGameController`) — Pass 1

Upgrade the `M` World Map ([TerritoryMapSystem.reds](../../src/r6/scripts/NeonAscendancy/Map/TerritoryMapSystem.reds)) into the territorial & tactical command surface:

- **Filled Territory Polygon Overlays (`inkShape`):**
  - Deterministically generate bounded, strictly convex Voronoi cell polygons in C++20 for all 123 territory nodes (shared edges, zero overlap, clipped per city/Badlands radius).
  - Render one `inkShape` (`FillAndBorder`) per node inside `GetEntityPreview().GetRootWidget()` (above `MapImage`, below GPS routes, district labels, and mappins).
  - Project world XY -> screen XY via a C++20 3x3 homography solved from 4 native-projected calibration anchor mappins (`WidgetUtils.LocalToGlobal`), updated event-driven on map open, pan, and zoom transitions.
- **123-Node Pins & Faction Coloring:**
  - Pin all 123 `WorldSimEngine` territory nodes tinted by active map mode, with distinct cues for HQ, Logistics, Espionage, Contested/Active Battles, and Untitled vs. Titled (cored) ownership.
- **Map Mode Filters & Header Bar:**
  - Compact header strip inside World Map with mode toggles: **Territory**, **Loyalty**, and **Contracts & Ops**, plus the **Ascendancy Hub** toggle button.
- **Docked Selected-Node Inspector Drawer:**
  - Clicking any of the 123 node pins opens a docked right-hand panel displaying Controller, Legal Title, Size/Type/Tags, Garrison Strength, Loyalty %, Disruption, Adjacency, Active Contracts/Ops, and contextual actions:
    - *Launch Assault* / *Join Active Battle*
    - *File City Hall Claim* (pass % & Political Influence cost)
    - *Launch Covert Op* (Wiretap / Sabotage / Foment Unrest)
    - *Adjust Loyalty Spending* (when player-controlled)
    - *Track Waypoint*

---

## 2. Full-Screen Ascendancy Hub (5 Tabs) — Pass 2

Opened via either the World Map header toggle or the Player Hub menu entry:

1. **Overview & Economy:** Player rank/employer (or Freelance / Founded Org), faction treasury, 12-week rolling ledger, 5-category tech research focus, materiel stockpiles, active deals, and pending wallet payout drain.
2. **Politics & City Hall:** Internal blocs (satisfaction, demands, escalation, MaxTac status), civil war status (`Loyalists` vs. `Dissenters`), relations/pacts/wars, 3-way City Hall parties (`ProCorp` / `Federalist` / `ProGang`), Mayor & days to next election, lobbying, and policy slots.
3. **Espionage:** Spy network penetration tiers (`None` / `Operational` / `Full`), active & detected wiretaps (purge hook), active covert ops & timers, and launch controls across `Street` / `Pro` / `Legend` contractor tiers or V's in-world contract.
4. **NCSE Stock Market & N54 Wire:** Two-column full-screen screen:
   - Left: NYSE trading clock (`09:30–16:00` Mon–Fri), filterable 24-ticker table (`Megacorps`, `Gang Fronts`, `External`), price, daily % change, V's long/short shares, and `Buy / Sell / Short / Cover` (`1 / 10 / 50` steppers).
   - Right: Live reverse-chronological **N54 News Feed** (category tags, linked ticker shock %, headline, summary).
5. **Contracts (Fixer Net & Faction Orders):** Up to 12 open board offers + V's up to 3 active accepted contracts with 48-hour hold countdowns, reward eddies, Faction Order performance bonus, `Accept`, and `Track on Map`.

---

## 3. HUD Notices

- Concise HUD toast alerts via `NcPopHudNotice()` for major world shifts (elections, civil wars, contract expiry, weekly payday, territory flips).
