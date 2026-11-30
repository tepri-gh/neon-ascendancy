# Faction AI & Dynamic Mission Generator Data Model (spec)

Status: **agreed design spec** (owner, 2026-11-29). Implements the two-cadence
deterministic **Faction AI** and simulation-driven **Dynamic Mission Generator**
in `native/lib/sim/faction_ai.{hpp,cpp}` with tunables in `data/ai/tunables.json`.

Principles:
- **Zero cheating, zero omniscience:** AI factions execute through the exact
  same `WorldSimEngine` commands, budgets, manpower reserves, intel costs,
  non-aggression pacts, and 72-hour civil-war anti-steamroll rules as the player.
- **Pure C++20 intent planner:** `FactionAiEngine` reads snapshots and emits
  typed `AiActionIntent` records; `WorldSimEngine` executes those intents
  through its existing public commands so every side-effect routes cleanly
  through the causal event bus.
- **No filler quests:** Every mission on V's contract board is backed by a real
  faction need, covert operation, border assault, defense crisis, or loyalty
  instability.

---

## 1. Two-Cadence Faction AI

### A. Weekly Strategic Pass (`09:30` Weekly)
Each AI territorial faction evaluates its territory count, treasury cash, active
wars, internal stability, and archetype (`Corporation`, `Syndicate`,
`IdeologicalCollective`, `Nomad`, `Civic`, `Special`) to choose one
`StrategicPosture`:
- **`Consolidate`** — core untitled occupied nodes, fund loyalty spending,
  rebuild depleted garrisons and manpower reserves.
- **`Expand`** — target adjacent rival/Scav border nodes, run preparatory
  espionage (wiretap / sabotage), and launch assaults when reserve margin holds.
- **`Defend`** — faction is under attack, in active `InternalWar`, or cash-poor;
  prioritize garrison defense, bloc appeasement, and defensive contracts.
- **`TechPush`** — Megacorps / high-tech factions prioritize research focus and
  industrial espionage (`StealResearch`) against higher-tier rivals.
- **`Opportunist`** — raid weakened neighbors (respecting the 72h civil-war
  mobilization delay and vulture coalition heat).
- **`SwarmRaid`** *(Scavs only)* — purely opportunistic small/medium border
  raids; Scavs never file City Hall claims, never launch espionage/politics ops,
  and have no stock ticker.

### B. Daily Operational Pass (`09:30` Daily)
Each AI faction emits up to `max_daily_actions_per_faction` (`2`) concrete
`AiActionIntent`s, ordered by priority:
1. **Economy / Stability:** Set weekly loyalty spending on low-loyalty nodes
   (`loyalty < 55`) and pick tech focus category.
2. **Politics / Coring:** File a City Hall claim on an untitled controlled node
   (if Political Influence meets cost and Mayor is seated; skipped for Scavs).
3. **Espionage:** If not Scav and not in `InternalWar`, launch a `Wiretap`,
   `SabotageNode` (on planned assault target), `StealResearch` (if rival has
   higher tier), or `LeakScandal` (ahead of elections) using available Intel +
   Eddies.
4. **Military Assault:** If a bloc has spare `reserve_manpower` above the
   required safety ratio (`>= 1.35x` target fixed garrison headcount) and passes
   `CanAttackNode` (adjacency, pact, 72h civil-war delay), launch an assault
   against the highest-value eligible border node.
5. **Peace Settlement:** If an external war has dragged on and losing bloc war
   support has collapsed, settle peace via `SettleWarPeace`.

---

## 2. Dynamic Mission Generator (Sim-Driven Contracts for V)

### Contract Channels
- **`FreelanceBoard`** — Posted via Fixers / Net by any non-hostile faction
  (`RelationLevel != Hostile` to player faction, if any). Pays directly into V's
  pocket wallet (`pending_wallet_payout`) + personal standing.
- **`FactionOrder`** — Posted by V's own employer faction (`player.faction_id`).
  Completion boosts V's **Weekly Performance Score** (`SetPlayerWeeklyPerformance`
  delta) and awards a mission stipend.

### Mission Kinds (all simulation-backed)
1. **`AssaultSupport`** — Backed by an active battle or planned AI assault on a
   rival node (`target_node_id`, `linked_battle_id`). Completing in-world
   resolves the battle in the sponsor's favor.
2. **`NodeDefense`** — Backed by a contested node (`contested_by_faction_id > 0`)
   owned by a non-hostile/employer faction. Completing clears the assault for the
   defender.
3. **`CovertWiretap`** / **`CovertSabotage`** / **`CovertDataHeist`** /
   **`CovertScandalLeak`** / **`CovertAssassination`** — Backed by a real
   `CovertOpRecord` with `in_world_player_contract = true` (`linked_op_id`).
   Completing calls `ResolveInWorldCovertOp(op_id, succeeded, discovered)`.
4. **`LoyaltyStabilize`** — Backed by a low-loyalty (`< 60`) node needing
   local intimidation/security sweep; completing restores node loyalty (`+20`).
5. **`SupplyRun`** — Backed by a disrupted or chokepoint-affected faction;
   completing clears disruption hours and injects materiel/eddies.

### Caps, 48h Hold Window & Expiry (Owner-Confirmed)
- **Visible board cap:** Up to **`12`** open `Offered` contracts across Night
  City at once (refreshed daily at `09:30`).
- **Active accepted cap:** V may hold at most **`3`** `Accepted` contracts
  concurrently.
- **48-hour hold window:** Once V accepts a contract, its expiry resets to
  **`48` in-game hours** (`172,800 s`), holding any linked `in_world_player_contract`
  covert op or battle slot for V. If V does not complete it within `48h`, the
  contract expires cleanly (`Expired`) and any linked `in_world_player_contract`
  op falls back to off-screen resolution (`in_world_player_contract = false`)
  so the sponsoring faction is never deadlocked.
- **State-driven pruning:** Every hour, contracts whose underlying world target
  is no longer valid (e.g., node already captured by sponsor, battle already
  over, linked covert op already resolved) are automatically marked `Cancelled`.
