# Espionage Data Model — Intel, Spy Networks, Wiretaps, Covert Ops (spec)

Status: **agreed design spec** (owner, 2026-11-29). Implements the Espionage
pillar of [`gameplay-systems.md`](gameplay-systems.md) on the **Hourly / Daily /
Weekly** clock. Companion to [`economy-data-model.md`](economy-data-model.md),
[`territory-data-model.md`](territory-data-model.md), and
[`politics-data-model.md`](politics-data-model.md).

Principles: static tunables in `data/espionage/tunables.json`; pure C++20 logic
in `native/lib/sim/espionage.{hpp,cpp}`; shared `ModifierRegistry`
(`PillarEspionageOutput`); cross-pillar effects routed strictly through typed
events in `WorldSimEngine`.

---

## 1. Core Concepts

| Term | Meaning |
| --- | --- |
| **Intel** | Earned daily from `espionage` nodes, per-netrunner bonuses on every node, espionage revenue streams, and `Intel` deals. Spent to build/maintain Spy Networks and launch Covert Operations. |
| **Spy Network** | Per `(owner, target)` penetration score (`0..100`). Gates fog-of-war visibility: `None` (`0–24`), `Operational` (`25–59`: treasury, reserves, convoy schedules), `Full` (`60–100`: active research targets, bloc morale, war/claim plans, politician venues, Stock Market insider leaks). |
| **Counter-Intel** | Derived defensive score per faction from owned `espionage` nodes, total netrunners, `Modifier(PillarEspionageOutput)`, and active post-discovery alert spikes. |
| **Persistent Wiretap** | Planted on a target's `is_meeting_spot` or `espionage` node. Stays active indefinitely, generating daily passive Spy Network growth and convoy/venue intel until detected by the owner's daily Counter-Intel sweep (at which point the owner can purge it or generate a counter-espionage mission to eliminate the tap/netrunner). |
| **Covert Operations** | Multi-hour ops (`12–72` hours) paid in Intel + Eddies: `Wiretap`, `SabotageNode`, `StealResearch`, `FomentUnrest`, `LeakScandal`, `AssassinatePolitician`, `AssassinateLieutenant`, and `AssassinateLeader` (requires Spy Network `≥ 75`). |
| **Contractor Tiers** | Off-screen AI ops hire freelancers across 3 tiers: `Street` (cheap, low success, high discovery), `Pro` (balanced), `Legend` (expensive, high success, low discovery), OR hand off as an `in_world_player_contract` for V to execute directly. |
| **Concurrent Op Cap** | `min(5, 1 + owned_espionage_nodes)` simultaneous active operations per faction. |

---

## 2. Tick Cadence

- **Hourly (`:00`):** Advance active covert operation timers (`hours_remaining`),
  resolve completed off-screen operations via deterministic seeded RNG
  (independent Success and Discovery rolls), and decay heightened counter-intel
  `alert_hours_remaining`.
- **Daily (`09:30`):** Tick persistent wiretap passive penetration gains, run
  Counter-Intel sweeps against undetected wiretaps, and gently decay idle Spy
  Networks.
- **Weekly (`09:30`):** Emit `WeeklyEspionageSummary` for AI planning and
  Stock Market volatility tracking.

---

## 3. Deferred Runtime Hooks

- **In-World Merc Materialization (planned):** When an AI faction hires an
  off-screen freelancer (`Street` / `Pro` / `Legend`) for an assassination or
  sabotage op and V happens to be at or near the target node during the op's
  execution window, the hired merc can materialize physically in-world so V can
  witness or intercept the hit.
- **Detected Wiretap Counter-Missions:** Detecting a persistent wiretap emits
  `WiretapDetected`, providing a hook for dynamic counter-espionage missions
  (destroy the hardware tap or track down the rival netrunner).
