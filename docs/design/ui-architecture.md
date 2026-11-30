# Neon Ascendancy UI Architecture (proposal)

Status: **draft proposal** (2026-11-29; awaiting owner sign-off after hang/crash diagnosis).

Principles:
- **Codeware-free redscript 1.x:** Built strictly on vanilla `inkWidget` / `inkMenuScenario` / `WorldMapMenuGameController` / `MappinSystem` APIs.
- **No cramped terminal-only gameplay:** All empire management, trading, espionage, and contracts live in V's **World Map** + a **Full-Screen Ascendancy Hub** rather than forcing everything into Cyberpunk's small in-world PC browser viewport.
- **Paper-thin Redscript adapters:** Every calculation, validation, and state transition stays in C++ (`WorldSimEngine` via `NeonAscendancy.Core.*` RTTI globals in `native/plugin/Main.cpp`).

---

## 1. World Map (`WorldMapMenuGameController`) — Strategic Map & Node Inspector

Upgrade the existing `M` World Map ([TerritoryMapSystem.reds](../../src/r6/scripts/NeonAscendancy/Map/TerritoryMapSystem.reds)) into the territorial & tactical command surface:

- **123-Node Pins & Faction Coloring:** Render all 123 territory nodes colored by controller faction, with distinct cues for HQ/Very Large nodes, Logistics hubs, Espionage hubs, Contested/Active Battles, and Untitled vs. Titled (cored) ownership.
- **Map Mode Filters:** Toggle between *Territory*, *Loyalty*, and *Contracts & Ops* directly in the map filter bar.
- **Selected-Node Inspector Drawer:** Clicking any node pin opens a docked side panel displaying Controller, Legal Title, Size/Type/Influence, Garrison Strength, Loyalty %, Disruption, Adjacency, and contextual action buttons:
  - *Launch Assault* / *Join Active Battle*
  - *File City Hall Claim* (displays pass % & Political Influence cost)
  - *Launch Covert Op* (Wiretap / Sabotage / Foment Unrest)
  - *Adjust Loyalty Spending* (when player-controlled)
- **Filled Territory Polygons (Pass 2):** Render `territory_cell_polygons` via `inkShape` overlays as a follow-up visual polish pass after pins + inspector are playable.

---

## 2. Full-Screen Ascendancy Hub (5 Tabs)

A full-screen 5-tab command hub using a **hybrid entry point (owner decision C, 2026-11-29)**: accessible both via a **World Map header toggle** and via a **Player Hub menu entry** (repurposing the disabled vanilla Journal slot or adding a dedicated Hub tab):

1. **Overview & Economy:** Player rank/employer (or Freelance / Founded Org), faction treasury, 12-week rolling ledger, 5-category tech research focus, materiel stockpiles, active deals, and pending wallet payout drain.
2. **Politics & City Hall:** Internal blocs (satisfaction, demands, escalation, MaxTac status), civil war status (`Loyalists` vs. `Dissenters`), relations/pacts/wars, 3-way City Hall parties (`ProCorp` / `Federalist` / `ProGang`), Mayor & days to next election, lobbying, and policy slots.
3. **Espionage:** Spy network penetration tiers (`None` / `Operational` / `Full`), active & detected wiretaps (purge hook), active covert ops & timers, and launch controls across `Street` / `Pro` / `Legend` contractor tiers or V's in-world contract.
4. **NCSE Stock Market & N54 Wire:** Two-column full-screen screen:
   - Left: NYSE trading clock (`09:30–16:00` Mon–Fri), filterable 24-ticker table (`Megacorps`, `Gang Fronts`, `External`), price, daily % change, V's long/short shares, and `Buy / Sell / Short / Cover` (`1 / 10 / 50` steppers).
   - Right: Live reverse-chronological **N54 News Feed** (category tags, linked ticker shock %, headline, summary).
5. **Contracts (Fixer Net & Faction Orders):** Up to 12 open board offers + V's up to 3 active accepted contracts with 48-hour hold countdowns, reward eddies, Faction Order performance bonus, `Accept`, and `Track on Map`.

---

## 3. Diegetic Flavor (Optional / Deferred)

- **In-World PC Browser (`NETdir://ncity.pub`):** Deferred as an optional read-only N54 News + NCSE ticker screen on apartment computers for immersion; 100% of active gameplay stays accessible from the Map + Ascendancy Hub.
- **HUD Notices:** Concise toast alerts for major world shifts (elections, civil wars, contract expiry, weekly payday).

---

## Open Decisions for Next UI Discussion

1. **Map Pass 1 Scope:** Start with 123-node colored pins + side inspector drawer + actions first, or include filled `territory_cell_polygons` overlays in Pass 1?
2. **Input Support:** Mouse + keyboard first, or full simultaneous gamepad navigation from Pass 1?
3. **PC Browser Deferral:** Keep `NETdir://ncity.pub` deferred until after Map + Hub are playable?
