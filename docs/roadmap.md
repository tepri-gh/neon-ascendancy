# Neon Ascendancy Roadmap

This roadmap tracks Neon Ascendancy from its foundational engine/data proofs to
the full causal sandbox simulation. Phase 0 and Phase 1 are complete. The mod is
now in the Phase 2+ causal-sandbox stage and ships on `main` as `0.0.0-dev`
until the first release tag.

Status labels used below: **Shipped** (in the current build), **In progress**
(active work), **Planned** (designed, not started), and **Deferred** (waiting on
an external dependency or a later milestone).

---

## Status at a Glance

| Track | Status |
| --- | --- |
| Phase 0 — foundations, world data, visual proof | **Complete** |
| Phase 1 — first playable slice | **Complete** |
| Phase 2+ — causal sandbox pillars | **Shipped and expanding** |
| Active backlog | New Venues, Public Add-on API v1, Diegetic In-World Fixers, Street Racing, equipment rework |
| Deferred | Codeware 1.x, optional Tier 2 engine-level campaign excision |

---

## Phase 0 — Foundations, World Data & Visual Proof (Complete)

The Phase 0 proof is finished and remains the base every shipped system uses.

### Step 0.1 — Any-Entry-Point Campaign Disable & World Probe
- **Shipped:** the era detector and idempotent Sandbox Sanitizer support fresh
  Act 1, post-Heist/Act 2+, Phantom Liberty skip-ahead, and third-party
  intro/Watson-skip saves. City traversal, vendors, ripperdocs, stashes, and
  fast travel stay operational while vanilla quests, gigs, fixer calls, and
  quest dialogue are suppressed.
- **Shipped:** Clean-Slate saves start with the campaign disabled and Johnny
  suppressed through the custom `.gamedef` bootstrap.
- Design and verification record:
  [`research/campaign-sanitizer.md`](research/campaign-sanitizer.md).

### Step 0.2 — Parallel World, Faction & Spawn Mapping
- **Shipped:** all powers in Night City, the Badlands, and Dogtown are mapped
  from Cyberpunk 2077 2.5 data, including gangs, megacorps, fixers, civic
  organizations, and independents.
- **Shipped:** the mapping was consolidated into the **123-node** territory
  graph (`data/territory/node_anchors.json`) with real coordinates, venue
  anchors, garrison posts, patrol routes, and road stops.
- Reference: [`design/territory-data-model.md`](design/territory-data-model.md)
  and [`design/venue-classification.md`](design/venue-classification.md).

### Step 0.3 — Database & Native Core Architecture
- **Shipped:** a native C++20 **RED4ext + RedLib** plugin embeds **SQLite3**
  and owns simulation, persistence, road routing, and offline tests.
- **Shipped:** Linux-to-Windows MSVC-ABI cross-compilation (`clang-cl` +
  `lld-link` + `xwin`) with `/MT` static CRT.
- **Shipped:** save-branch-safe checkpointing keyed by
  `(playthroughId, saveGeneration)` so external SQLite never drifts on reload,
  quicksave, or branching saves.
- Reference: [`research/native-db-architecture.md`](research/native-db-architecture.md).

### Step 0.4 — Build the World Database & Assignments
- **Shipped:** deterministic generators compile Git-tracked seeds under `data/`
  into the read-only static `world.db` (current schema **v3**) with schema,
  coordinate, and referential-integrity validation.
- Reference: [`venue-playbook.md`](venue-playbook.md) and
  [`design/territory-data-model.md`](design/territory-data-model.md).

### Step 0.5 — In-Game Map Territory Visualization
- **Shipped:** the World Map renders all **123 nodes** as faction-tinted pins
  and filled bounded-Voronoi territory polygons, with map-mode filters, a
  strategic header bar, and a docked node inspector.
- Reference: [`design/ui-architecture.md`](design/ui-architecture.md) and
  [`research/world-map-visualization.md`](research/world-map-visualization.md).

---

## Phase 1 — First Playable Slice (Complete)

The original `v0.1.0` loop is shipped end to end:

1. **Codeware-free start entry:** **New Sandbox** on the main menu starts the
   custom `ascendancy.gamedef` session, activates the sanitizer, and drops V
   into the Clean-Slate city.
2. **Found a named organization:** V can start a gang or corporation, take a
   starting HQ through a live takeover or buyout, and begin holding territory.
3. **Periodic territory income:** owned nodes pay on deterministic in-game
   `GameTime` cycles with HUD notifications.
4. **Rival territory and combat:** adjacent rival and Scav nodes can be
   assaulted; garrisons, QRF waves, and live raid convoys make the fight
   physical in Night City.
5. **Causal ownership flip:** clearing or winning a node flips ownership,
   updates the map, recalculates income through the event bus, and persists
   across save/reload through the native checkpoint system.

The Phase 1 loop still runs on the current Phase 2+ simulation rather than a
separate code path.

---

## Phase 2+ — Causal Sandbox Pillars (Shipped)

Every shipped pillar participates in one `WorldSimEngine` through typed domain
events, so player and faction actions ripple across territory, economy,
politics, espionage, the market, and contracts.

### Territory, Garrisons & Road Stops
- **Shipped:** a **123-node** Night City, Badlands, and Dogtown graph across
  Watson, Westbrook, City Center, Heywood, Santo Domingo, Pacifica, Dogtown,
  and the Badlands, with an adjacency graph, guard rings, titles, and bloc
  ownership.
- **Shipped:** four node sizes (`small` 8, `medium` 16, `large` 24,
  `very_large` 32 security) with type-biased role mixes, lore bosses, generated
  lieutenants, posts, patrols, and dynamic replacement.
- **Shipped:** curated curbside **road stops** for all 123 nodes, a drivable
  road graph with A* routing, and a transit ledger that materializes supply
  convoys, patrols, QRF reinforcements, and multi-car raid convoys only near V.
- **Shipped:** live player raid convoys, including V's dedicated passenger
  seat, curbside staging, dismount, and a zero-pop handoff into the live
  assault.
- Reference: [`design/node-garrison-and-assault.md`](design/node-garrison-and-assault.md)
  and [`design/territory-data-model.md`](design/territory-data-model.md).

### Clean-Slate New Sandbox
- **Shipped:** **New Sandbox** is a custom `.gamedef` redirect built into
  `dist/neon_ascendancy_world.archive` as `mod\neon_ascendancy\ascendancy.gamedef`
  plus its quest and quest phase resources. Vanilla New Game is untouched.
- **Shipped:** the archive carries the Clean-Slate cast and hubs, venue phases,
  Dogtown vendors, Black Sapphire tower population, and barricade cleanup.
- **Shipped:** the Clean-Slate bootstrap sets `na_clean_slate` and the initial
  city/access facts, starts V in H10, and keeps the World Map, shops,
  ripperdocs, and fast travel live while the campaign stays off.
- Reference: [`research/option-a-clean-slate-start.md`](research/option-a-clean-slate-start.md).

### Factions, Blocs & Internal Politics
- **Shipped:** **35 canonical faction actors** (11 gangs, 14 megacorps, 8 fixers,
  and 2 independents) plus NCPD, City Council, and NUSA civic actors.
- **Shipped:** canonical Day-0 internal blocs for the 16 territorial factions
  (2-3 blocs for major multi-node factions, MaxTac inside NCPD, loose Scav
  cells, and single-core blocs for Kang Tao and Biotechnica), with deterministic
  node and manpower distribution, HQ ownership, and a leading bloc holding at
  least 50% influence.
- **Shipped:** bloc demand/severity, satisfaction, escalation, war support,
  Loyalists-vs-Dissenters civil war, peace settlements, pacts, wars, and
  anti-steamroll protections.
- **Shipped:** player-founded org sub-blocs emerge organically at **2, 4, and
  8 controlled nodes**; Captains can splinter or secede with part of the
  treasury, manpower, and territory.
- Reference: [`design/gameplay-systems.md`](design/gameplay-systems.md) and
  [`design/politics-data-model.md`](design/politics-data-model.md).

### City Hall, Elections & 10 Policies
- **Shipped:** a three-party City Hall with **Lucius Rhyne** (Pro-Corp) as the
  Day-0 Mayor, **Weldon Holt** as Deputy and successor, **Jefferson Peralez**
  (Federalist), and **Mateo "Slick" Vargas** (Pro-Gang) as challengers.
- **Shipped:** 90-day regular mayoral elections, a 14-day campaign season, and
  a 7-day special election when the Mayor dies. Factions and freelance V back
  candidates through **four levers**: formal endorsement, campaign donations
  (2x in the final 14 days), district voter mobilization, and Leak Scandal
  smears (1.5x in season, with backlash if discovered).
- **Shipped:** **10 City Policies** across policing, corporate tax/subsidies,
  district investment, black-market enforcement, and tech/cyberware regulation.
  Three are active at a time (one per category), enacted weekly by the Mayor or
  lobbied/repealed by factions; **Corporate Tax Holiday** is in force on Day 0.
- **Shipped:** City Hall claims and coring rolls, personal party favor, daily
  personal lobbying, and a Mayor's Office state that suspends policies while
  vacant.
- Reference: [`design/politics-data-model.md`](design/politics-data-model.md).

### Economy, Founding Studio & NCMX Stock Exchange
- **Shipped:** treasury, income/upkeep, 12-week ledger, five-category tech
  research plus faction-exclusive special tech, materiel stockpiles, trade
  deals, payroll, salaries, and deficits.
- **Shipped:** the **Founding Studio** in the Ascendancy Hub:
  - Gang: **E$100,000** and Street Cred **> 10**.
  - Corporation: **E$250,000**, Street Cred **> 20**, and **City Hall personal
    favor >= 30** with the seated Mayor's party; optional **+E$50,000** peaceful
    HQ buyout.
  - **15 crew visual styles**, **18 color swatches**, **10 tintable monochrome
    emblems**, **4 doctrines**, and a special-tech picker.
  - HQ takeover (live assault and raid convoy) or corporate buyout, a **7-day
    under-the-radar grace** window, and identity customization for a Boss.
  - **Boss/Captain capital injection** (+E$10K / +E$50K controls) and Captain
    splinter/secession.
- **Shipped:** the Night City Stock Exchange (**NCSE**), settled through the
  **NCMX** real-wallet bridge: **24 tickers**, a real inventory wallet, order
  ticket, queued-order escrow, market-on-open fills, short selling and margin
  calls, dividends, and the N54 news wire.
- Reference: [`design/economy-data-model.md`](design/economy-data-model.md),
  [`design/special-tech-data-model.md`](design/special-tech-data-model.md), and
  [`design/market-data-model.md`](design/market-data-model.md).

### Contracts, Fixers, NCPD Bounties & Standing
- **Shipped:** a dynamic contract board with faction orders and independent
  fixer gigs, a **16-offer cap** (11 faction + 4-5 fixer), **3 active accepted
  contracts**, and a **48-hour hold** window.
- **Shipped:** **8 fixers** posting independent gigs: the seven district fixers
  (Regina Jones, Wakako Okada, Padre Ibarra, Muamar "El Capitan" Reyes, Mr.
  Hands, Dino Dinovic, Dakota Smith) plus **Dexter DeShawn**. Undetected covert
  gigs pay a **25% Ghost Bonus**.
- **Shipped:** **NCPD criminal bounties** on **81 non-node hustle sites**:
  4-6 rotating warrants, four threat tiers, a named target and gang crew,
  real-wallet payouts, vanilla Street Cred XP, no wanted stars, and a 72-hour
  site cooldown.
- **Shipped:** hybrid personal standing for factions, blocs, and fixers; a
  **Friendly (>= 25)** enlistment gate; capital-gated org founding; and
  contract abandonment with standing, bloc, fixer-lockout, and performance
  consequences.
- Reference: [`design/faction-ai-and-missions.md`](design/faction-ai-and-missions.md)
  and [`design/hustle-sites.md`](design/hustle-sites.md).

### Intel-First AI Campaigns
- **Shipped:** AI factions run a weekly strategic posture and a daily
  intel-first campaign pipeline: select a target, recon it, prep it with covert
  ops (sabotage, informant hits, wiretaps), then strike.
- **Shipped:** preparation has real combat effects: spy networks raise attacker
  strength and delay reinforcements, sabotage stops reinforcements, and a dead
  informant strips defender cover.
- **Shipped:** Night City is active from minute one. Rivalries such as Arasaka
  vs. Militech start hostile, campaigns and covert ops are already running, and
  the board opens with 10-12 offers alongside the NCPD warrants.
- Reference: [`design/faction-ai-and-missions.md`](design/faction-ai-and-missions.md).

### Simulation Platform & Persistence
- **Shipped:** **`world.db` v3** (read-only, deterministic, content-hashed) and
  **`playthrough.db` v2** (save-branch-safe checkpoints plus inspectable
  faction, market, and contract summaries).
- **Shipped:** WorldSim snapshot codec **v8**, with backward-compatible decode
  for v5-v7 and deterministic CRC-verified round trips.
- **Shipped:** native unit coverage for the 123-node world, canonical blocs,
  City Hall, founding, secession, bounties, fixers, campaigns, market escrow,
  save branching, and codec compatibility.
- Reference: [`architecture.md`](architecture.md) and
  [`versioning.md`](versioning.md).

### UI: Ascendancy Hub & World Map
- **Shipped:** the **Ascendancy Hub** opens from the Journal slot in Ascendancy
  runs, with five tabs: Overview & Economy, Politics & City Hall, Espionage,
  Stock Market, and Contracts.
- **Shipped:** the **World Map** is the territory command surface, with 123
  node pins, filled polygon overlays, map modes, a header bar, and a docked
  node inspector with assault, claim, wiretap, sabotage, unrest, loyalty, and
  waypoint actions.
- **Shipped:** the custom icon atlas
  `mod/neon_ascendancy/ui/map_icons.inkatlas`, built from
  `data/ui/map_icons/` by `tools/build-ui-icons.py`, supplies map pins, org
  emblems, and contract markers.
- **Dropped:** the Phase 0 in-world PC browser (`NETdir://ncity.pub`) is no
  longer the entry path. Gameplay and information live in the World Map and
  Ascendancy Hub.
- Reference: [`design/ui-architecture.md`](design/ui-architecture.md) and
  [`ui-icons.md`](ui-icons.md).

---

## Active Backlog / In Flight

### New Venues (planned)
Club Atlantis and The Hammer exist in vanilla only as memory sets. The backlog
item is to make both working 2077 venues with present-day geometry, occupants,
and owners. See [`design/new-venues.md`](design/new-venues.md).

### Public Add-on API v1 (in design)
A versioned Codeware-free facade over the native core so other mods can read
simulation state, register content, and subscribe to typed events without
touching internals. `NeonAscendancy.Api1` is the compile-time marker module;
contracts are additive-only. See
[`architecture.md`](architecture.md#36-public-add-on-api-planned).

### Diegetic In-World Fixers (in progress)
The fixer cast, standing, cooldowns, and gig board are shipped. The remaining
work is the diegetic interaction layer: meet each fixer at their venue, accept
and resolve gigs in person, and retire the board-only path for those
interactions. The clean-slate cast layer already keeps every fixer physically
present at their canonical hub.

### Street Racing System (planned)
A mod-owned street racing system to replace vanilla's scripted *Beast in Me*
races, with ambient AI races later using the same road graph as the transit
ledger. Research on vanilla tracks, checkpoints, racer AI, and spawning:
[`research/street-racing.md`](research/street-racing.md). Not before the core
simulation (owner, 2026-11-26).

### Iconic Weapons / Mod Removal / Transmog Rework (planned)
A dedicated equipment pass to sweep vanilla iconic weapons (including
vendor-stocked iconics such as Wilson's Dying Night) into Neon Ascendancy
acquisition and rewards, add weapon-mod removal, and build a transmog system.
Not started.

---

## Deferred / Later

- **Codeware 1.x Integration:** adopt once an upstream release supports
  redscript 1.x. It would unlock richer custom Ink dashboards, native text
  input, and `DynamicEntitySystem` if needed. The current stack remains
  Codeware-free.
- **Tier 2 Engine-Level Campaign Excision:** optional WolvenKit + ArchiveXL
  custom New Game `.questphase` work if Tier 1 runtime sanitization ever leaves
  stubborn vanilla world triggers. The shipped Clean-Slate bootstrap already
  covers the current runtime path.
