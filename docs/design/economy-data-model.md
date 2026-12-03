# Economy Data Model — Resources, Income, Upkeep, Deals (spec)

Status: **agreed design spec** (owner, 2026-11-29). Implements the economy
parts of [`gameplay-systems.md`](gameplay-systems.md) §8b on top of the
**Hourly / Daily / Weekly** simulation tick hierarchy. Companion to
[`territory-data-model.md`](territory-data-model.md) (nodes) and
[`politics-data-model.md`](politics-data-model.md) (blocs, relations,
policies, modifiers).

Principles: static facts in `world.db` and declarative JSON under
`data/economy/`; mutable state in the playthrough DB; rules are pure C++20
functions in `native/lib/sim/`; every number is a tunable in one data file
(`data/economy/tunables.json`); effects flow through the shared modifier
registry (`native/lib/sim/modifiers.{hpp,cpp}`); cross-pillar effects travel
exclusively via typed `SimEvent`s.

---

## 1. Multi-Cadence Clock (Hourly / Daily / Weekly)

All simulation time advances strictly from in-game `GameTime` seconds
(`3600 s` = 1 hour, `24 h` = 1 day, `7 d` = 1 week), making sleep, time-skip,
and save/reload completely deterministic.

| Cadence | Interval | Economy Responsibilities |
| --- | --- | --- |
| **Hourly** | `3,600 s` (1 in-game hr) | • **Manpower / Muscle upkeep accrual:** accrues hourly against each faction's active muscle headcount into `accrued_weekly_manpower_upkeep` (paid out in a weekly lump sum; lore: if someone dies mid-week, their accrued pay still goes out to families/spouses).<br>• **Node disruption decay:** decrements post-raid / sabotage `disruption_hours`.<br>• **Supply convoy dispatch & settlement:** triggers supply convoys from `is_logistics` nodes into `TransitLedger` and settles arrivals/interceptions. |
| **Daily** | `86,400 s` (24 in-game hrs) | • **Supply Chokepoint check** (`0` active `is_logistics` nodes without a `Friendly`/`Allied` `logistics_access` deal).<br>• **Node income & pillar output** (Eddies, Influence, Intel + per-netrunner Intel bonus, Research, Culture projection).<br>• **Daily node upkeep & loyalty spending** (titled vs. untitled occupation multiplier).<br>• **Daily deficit evaluation** → drains node loyalty & emits `UpkeepDeficit` for bloc satisfaction.<br>• **Cultural pressure & node loyalty drift** → emits low-loyalty warning / collapse events.<br>• **Materiel access & fielded tier recomputation** (`min(tech_tier, access_tier)`).<br>• **Research progress** advancement toward next tech tier. |
| **Weekly** | `604,800 s` (7 in-game days) | • **Corporate Branch Budgets:** global HQ reviews 7-day branch performance (territory delta, net profit, convoy losses, later Stock Market) and pays out the weekly lump-sum subsidy.<br>• **Manpower payroll lump-sum settlement:** pays out the week's hourly-accrued manpower upkeep (including family payouts for mid-week casualties).<br>• **Weekly recurring deals:** settles standing contracts (`protection`, `logistics_access`, recurring `materiel`/`intel`/`manpower`) and expires finished deals.<br>• **Player weekly salary:** pays V's weekly salary from her faction/org treasury based on rank/position and weekly performance (freelancers earn via mission board contracts instead; V never withdraws directly from faction treasury).<br>• **Weekly deficit evaluation** & **Weekly Economy Ledger** snapshot (feeds UI trends and future Stock Market earnings). |

---

## 2. Core Concepts

| Term | Meaning |
| --- | --- |
| **Resources** | Per faction: **Influence** (Politics), **Eddies** (Economy, base currency), **Intel** (Espionage), **Research** (Technology; UI R&D). Manpower (UI Muscle) is per bloc (politics spec). Culture has no currency; it acts as cultural pressure across adjacent nodes. |
| **Separate Treasury & Player Salary** | Every faction — including a player-founded gang or corporation — holds its own **Treasury**. The player **never withdraws directly** from a faction treasury. Instead, a player belonging to a gang or corporation receives a **weekly salary** paid from the treasury based on position/rank and weekly performance; independent players earn eddies through mission board contracts. |
| **Materiel** | Per-faction stockpile by category (`weapons`, `cyberware`, `vehicles`, `drugs`, `robotics`) and tier (1–5). Bought with eddies; **consumed on unit losses and replacements** (connecting Economy ↔ Convoys ↔ Military attrition). Clothing/cosmetic `"equipment"` is omitted (no combat stats in CP2077 2.5; survivability and chrome live under `cyberware`). Robotics tracks autonomous security units (T1 none, T2 recon drones, T3 combat drones, T4 mechs, T5 elite mechs / Octant gunships / autonomous androids). Power armor and faction-signature unlocks live in a separate faction-exclusive `"special"` tech track (always starts unresearched). There is no manufacturing/production simulation. |
| **Fielded tier** | The highest materiel tier a faction can field in a category: `min(tech_tier, access_tier)` (further constrained when higher-tier stockpiles are exhausted and cannot equip replacements). |
| **Access tier** | The highest tier a faction can buy in a category, determined by its own tier, relations, alliances, and active trade deals (an alliance lifts the ceiling to the ally's tier). |
| **Branch budget** | A corporation's **weekly lump-sum subsidy** from its global head office (and NCPD's civic budget allocation). Adjusted weekly from branch performance. Corps' global industry stays off-map. |
| **Deal** | A one-off or **weekly recurring** contract between two factions exchanging eddies for `materiel`, `intel`, `manpower`, `protection`, `logistics_access`, **`node`**, or **`title`**. Hostile factions (including Scavs) can trade at a penalized price; only `logistics_access` requires `Friendly` or `Allied` standing. |
| **Upkeep** | Node upkeep + discretionary loyalty spending settle **daily**. Manpower/Muscle upkeep **accrues hourly** and settles as a **weekly lump sum** (with mid-week casualties still paid out to families/spouses). Untitled occupations pay a higher node upkeep multiplier. |
| **Deficit & Cash Floor** | Treasury cash **floors at 0** today (`shortfall = required - available`, `severity = shortfall / required`). Deficit severity drains both bloc satisfaction and node loyalty along a steepening nonlinear curve. *(Deferred loan system: see §6.)* |

---

## 3. Static Seeds (`data/economy/` → `world.db`)

- `data/economy/tunables.json`: single source of truth for all economy rates,
  size/HQ/occupation multipliers, culture weights, upkeep rates, deficit curve,
  chokepoint penalty, production discount cap, hostile trade curve, loyalty
  drift rates, research tier costs, and salary bands.
- `data/economy/revenue_streams.json`: the 27-code vocabulary from
  `docs/research/factions/METHOD.md` §7 (`base_eddies`, optional pillar bonus,
  optional `discount_category`: `arms`/`manufacturing` → `weapons`,
  `cyberware` → `cyberware`, `vehicles_chop` → `vehicles`, `drugs` → `drugs`,
  `rnd`/`netrunning` → `robotics`). Production streams only give a minor
  purchase discount; there is no manufacturing.
- `data/economy/faction_tech_start.json`: `(faction_id, category, tier)` for
  the 5 categories.
- `faction_branch_budgets`: `(faction_id, base_weekly_subsidy, min_subsidy,
  max_subsidy, performance_sensitivity)` for corporations (absent for gangs).
- `materiel_prices`: `(category, tier) → base_unit_price`.

---

## 4. Playthrough State (Mutable)

| State | Key | Fields |
| --- | --- | --- |
| Treasury | `faction_id` | `eddies` (≥ 0), `influence`, `intel`, `research`, `accrued_weekly_manpower_upkeep`, `last_daily_income`, `last_daily_upkeep`, `last_deficit_severity`, `consecutive_deficit_days`, `has_supply_chokepoint` |
| Materiel | `(faction_id, category, tier)` | `quantity`, `reserved` |
| Tech | `(faction_id, category)` | `tech_tier` (1–5), `research_progress`, `special_unlocked` |
| Branch budget | `faction_id` | `current_subsidy`, `performance_score`, weekly counters (`nodes_gained`, `nodes_lost`, `convoy_losses`, `net_profit`) |
| Deals | `deal_id` | `seller`, `buyer`, `good_kind` (`materiel`, `intel`, `manpower`, `protection`, `logistics_access`, `node`, `title`), `good_category`, `good_tier`, `good_ref_id`, `quantity`, `price`, `cadence` (`one_off`, `weekly`), `weeks_left`, `missed_payments`, `state` |
| Node economy | `node_id` | `loyalty` (0–100), `loyalty_spending_eddies`, `disruption_hours`, `supply_status` |
| Player employment | singleton | `faction_id` (`0` = freelance), `rank` (`none`, `grunt`, `enforcer`, `lieutenant`, `sub_leader`, `leader`), `faction_reputation`, `weekly_performance_score` (0–100), `last_salary_paid`, `pending_wallet_payout` |
| Weekly ledger | `(faction_id, week_index)` | Compact ring-buffer (12 weeks) of `gross_income`, `upkeep_paid`, `trade_net`, `subsidy_paid`, `deficit_events`, `end_eddies` |

Derived, not stored: `access_tier`, `fielded_tier`, `production_discount`,
`logistics_node_count`, `effective_node_income`.

As a Member, V earns 10 reputation for a successful employer contract or
personal covert op, and 15 for a battle order or a victory V commanded from the
map or joined in person. Rank advances immediately at 20 reputation
(Lieutenant) and 50 (Captain). The next weekly payout uses the new salary band.
Changing employers resets reputation. Boss is reserved for faction leadership.

---

## 5. Rules (Pure Functions in `native/lib/sim/economy.{hpp,cpp}`)

### Hourly (`StepEconomyHour`)
1. **Manpower upkeep accrual:** For each faction with active manpower `M`, add
   `M * hourly_manpower_upkeep * Modifier(EconomyUpkeepMul)` to
   `accrued_weekly_manpower_upkeep`. (Note for Military pillar: dying mid-week
   only reduces *future* hours' headcount; already-accrued hours still pay out
   at week's end as family/spouse compensation.)
2. **Disruption decay:** Decrement `disruption_hours` by 1 on disrupted nodes.
3. **Convoy scheduling:** On configured convoy intervals, emit
   `SupplyConvoyRequested` from an owned `is_logistics` node (or `logistics_access`
   partner hub) toward non-hub nodes.

### Daily (`StepEconomyDay`)
1. **Supply Chokepoint:** Check owned non-disrupted `is_logistics` nodes +
   active `logistics_access` deals with `Friendly`/`Allied` partners. Emit
   `SupplyChokepointChanged` when toggled.
2. **Income & Pillar Output:** Per node: `sum(stream.base_eddies)` × size ×
   multi-type × title efficiency × loyalty factor × garrison strength factor ×
   disruption factor × sub-district bonus × `Modifier(PillarEconomyOutput)`.
   Credit Influence (`1 / 2 / 3 / 5`, HQ `= 5`), primary pillar output,
   per-netrunner Intel bonus (`+netrunners * intel_per_netrunner`), and compute
   Culture projection (`economy > espionage > tech > military`).
3. **Daily Node Upkeep:** Deduct daily node upkeep (with untitled occupation
   multiplier) + discretionary `loyalty_spending_eddies`.
4. **Daily Deficit Check:** If `eddies < required`, pay what is available (floor
   at `0`), compute `severity = shortfall / required`, drain node loyalty along
   the nonlinear curve `base * severity^exp`, and emit `UpkeepDeficit`.
5. **Cultural Pressure & Loyalty Drift:** Compare strongest adjacent rival
   cultural pressure against own cultural pressure + garrison/spending/policy
   resistance; drift `loyalty` accordingly; emit `NodeLoyaltyLow` /
   `NodeLoyaltyCollapsed`.
6. **Materiel & Fielded Tier:** Recompute `access_tier` and
   `fielded_tier = min(tech_tier, access_tier)` per category; emit
   `FactionFieldedTierChanged` on changes.
7. **Research Progress:** Advance `research_progress` on active focus category
   using daily `research` × `Modifier(PillarTechSpeed)`; unlock next tier and
   emit `TechTierUnlocked` when threshold is met.

### Weekly (`StepEconomyWeek`)
1. **Corporate Branch Budgets:** Evaluate 7-day branch performance, update
   `performance_score` and `current_subsidy`, credit lump-sum subsidy to corp
   treasury, and emit `BranchBudgetReviewed`.
2. **Weekly Recurring Deals:** Settle all active `weekly` deals in `deal_id`
   order (price = base × production discount × chokepoint × relation curve ×
   hostile penalty). Track missed payments and emit `DealBreached` /
   `DealExpired` as appropriate.
3. **Manpower Payroll Settlement:** Deduct `accrued_weekly_manpower_upkeep`
   lump sum from treasury (resetting accumulator to `0`).
4. **Player Weekly Salary:** If V belongs to a faction/org, compute weekly
   salary from `rank` base + `weekly_performance_score` bonus, deduct from that
   faction's treasury, queue payout for V's wallet, and emit `PlayerSalaryPaid`
   (or include in weekly shortfall if treasury cannot cover it).
5. **Weekly Deficit Check:** Any unpaid weekly payroll/salary shortfall triggers
   `UpkeepDeficit` with the nonlinear severity drain (and will hook the
   deferred Emergency Loan system).
6. **Weekly Ledger Rollup:** Append weekly summary to `economy_weekly_ledger`
   and emit `WeeklyEconomySettled`.

### Event-Driven Consumption
- **Materiel consumption on losses/replacements:** When units die or are
  replaced, call `ConsumeMaterielForReplacement(faction, category, count)`. It
  draws from the faction's highest stocked tier `<= fielded_tier`, falling back
  to lower tiers if exhausted (and emitting `MaterielDepleted` when a tier runs
  dry).
- **Lieutenant replacement cost:** On boss/lieutenant death, deduct replacement
  eddies from treasury (emitting `UpkeepDeficit` if treasury cannot cover it).

---

## 6. Deferred Mechanics & Future Hooks

1. **Emergency Loan System (planned, post-v1):** When a faction hits a cash
   shortfall instead of flooring cleanly at `0`, allow negative debt by forcing
   the faction to take out an **Emergency Loan** sized to cover its current
   hourly/daily/weekly expenses for **1 week**. If the principal + interest is
   not repaid at the end of that week, apply severe penalties (steep bloc
   satisfaction / loyalty collapse, forced asset/node seizure or hostile creditor
   leverage, corporate HQ intervention).
2. **Shared Tech Tree structure** beyond tier-per-category + faction-exclusive
   `"special"` tech unlocks.
3. **Intel's active uses** (Espionage pillar design).
4. **Stock Market tie-in:** subscribes to `WeeklyEconomySettled`,
   `BranchBudgetReviewed`, `ConvoyIntercepted`, and `TerritoryOwnerChanged`.
5. **Manpower / Muscle pillar integration:** feeds live per-bloc headcount into
   `StepEconomyHour` for hourly manpower upkeep accrual (with the family/spouse
   payout rule for mid-week casualties already built into the accumulator).
