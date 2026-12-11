# Neon Ascendancy Add-on API, level 1

This page is the contract for other mods ("add-ons") that read Neon Ascendancy
state, react to its events, or add cards to the Ascendancy Hub. Design
background is in [`architecture.md`](architecture.md) §3.6.

- **Module:** `NeonAscendancy.Api1` (sources in `src/r6/scripts/NeonAscendancy/Api/`).
- **Dependencies:** Codeware isn't needed. Add-ons need only redscript 1.x.
- **Rule:** add-ons call this API and nothing else in `NeonAscendancy.*`.
  Internal modules (`Core`, `Gameplay`, `Map`, ...) and the `Nc*` native
  functions change without notice.

| Facade | File | Purpose |
| --- | --- | --- |
| `NeonAscendancyApi1` | `Api1Queries.reds` | Read-only queries |
| `NeonAscendancyApi1Commands` | `Api1Commands.reds` | Validated commands, Hub card registry |
| `NeonAscendancyApi1Events` / `NeonApi1Listener` | `Api1Events.reds` | Typed event subscriptions |
| `NeonApi1*` structs and enums | `Api1Types.reds` | Value types |
| (marker) | `Api1Marker.reds` | Holds the `NeonAscendancy.Api1` module name |

Every facade function is `static`: call it as
`NeonAscendancyApi1.GetTerritory(game, nodeId)`.

---

## 1. Quick start

An add-on must compile and run whether or not Neon Ascendancy is installed. Use
redscript's compile-time `@if(ModuleExists(...))` to guard the import, every
declaration that names an API type, and a fallback for code that always
exists.

```swift
module HeatAddon

@if(ModuleExists("NeonAscendancy.Api1"))
import NeonAscendancy.Api1.*

// Receives events. Only declared when the API exists.
@if(ModuleExists("NeonAscendancy.Api1"))
public class HeatAddon_Listener extends NeonApi1Listener {
  public func OnTerritoryOwnerChanged(game: GameInstance, evt: NeonApi1TerritoryOwnerChanged) -> Void {
    let node = NeonAscendancyApi1.GetTerritory(game, evt.nodeId);
    if node.valid {
      FTLog(s"[HeatAddon] \(node.displayName): \(evt.previousFactionId) -> \(evt.newFactionId)");
    }
  }
}

// Rebuilds a Hub card's text whenever the Hub reads it.
@if(ModuleExists("NeonAscendancy.Api1"))
public class HeatAddon_Provider extends NeonApi1HubCardProvider {
  public func BuildCard(game: GameInstance, card: NeonApi1HubCard) -> NeonApi1HubCard {
    let contested = 0;
    for id in NeonAscendancyApi1.GetTerritoryNodeIds(game) {
      if NeonAscendancyApi1.IsNodeContested(game, id) {
        contested += 1;
      }
    }
    card.body = s"\(contested) nodes under attack.";
    return card;
  }
}

// Always declared; it calls a hook that has two compile-time variants.
public class HeatAddon_System extends ScriptableSystem {
  private let m_hooked: Bool;

  public func OnAttach() -> Void {
    this.m_hooked = HeatAddon_Hook(this.GetGameInstance());
  }
}

@if(ModuleExists("NeonAscendancy.Api1"))
public func HeatAddon_Hook(game: GameInstance) -> Bool {
  NeonAscendancyApi1Events.Subscribe(game, new HeatAddon_Listener());
  let card: NeonApi1HubCard;
  card.id = n"HeatAddon.Contested";
  card.owner = n"HeatAddon";
  card.section = NeonApi1HubSection.Territory;
  card.title = "Contested nodes";
  let result = NeonAscendancyApi1Commands.RegisterHubCardProvider(game, card, new HeatAddon_Provider());
  return result.ok;
}

@if(!ModuleExists("NeonAscendancy.Api1"))
public func HeatAddon_Hook(game: GameInstance) -> Bool {
  return false;
}
```

This add-on was compiled with the pinned redscript CLI next to Neon Ascendancy
(API branch selected) and on its own (fallback selected), with 0 warnings and
0 errors both times.

### Gating rules

- `@if` works on `import`, classes, structs, enums, functions, and fields of
  an ungated class. Put it on each declaration that mentions an API type; any
  one left unguarded breaks the build when Neon Ascendancy is absent.
- Gate on the **lowest level you use**. An add-on that needs a level-2 function
  checks `ModuleExists("NeonAscendancy.Api2")`. On an older Neon build that
  module is missing, so the add-on compiles to its fallback instead of breaking
  every script mod in the game.
- A guard on a higher level doesn't replace the `Api1` import: level-1 types
  stay in `NeonAscendancy.Api1` forever.

---

## 2. Runtime rules

- **Session gate.** `NeonAscendancyApi1.IsSessionActive(game)` is true while a
  Neon Ascendancy playthrough is running and its save session is ready. Every
  query checks it. With no session, an invalid `GameInstance`, or an unknown id,
  a query returns its default: `0`, `false`, `""`, an empty array, or a
  snapshot whose `valid` is `false`. Queries never throw and never change state.
- **Snapshots are values.** They're copied out of the native core when you call
  the query and never update afterwards. Query again for fresh data.
- **No persistence.** Subscriptions and Hub cards last for one game session.
  Register them from your own `ScriptableSystem.OnAttach`, which runs again for
  every loaded save.
- **Your own state.** Store add-on data in your own `ScriptableSystem`, under
  your own localization prefix and settings. Never write Neon Ascendancy
  systems, facts, or tables directly.
- **Cost.** Queries cross into the native core once per field. Fine for a Hub
  card or an event handler; avoid running `GetFactions` or `GetQuotes` every
  frame.

---

## 3. Types (`Api1Types.reds`)

Enums use this API's own numbering, not the native core's. `Unknown = 0` (or
`None = 0`) is the default for an empty snapshot.

### Enums

| Enum | Members |
| --- | --- |
| `NeonApi1ContractStatus` | `Unknown`, `Offered`, `Accepted`, `Completed`, `Failed`, `Expired`, `Cancelled` |
| `NeonApi1ContractChannel` | `Unknown`, `FreelanceBoard` (fixer or net gig, pays V's wallet and standing), `FactionOrder` (from V's employer, feeds performance and stipend) |
| `NeonApi1PlayerRank` | `None`, `Grunt`, `Enforcer`, `Lieutenant`, `SubLeader`, `Leader` |
| `NeonApi1MarketPhase` | `Unknown`, `Closed`, `PreMarket`, `RegularOpen`, `AfterHours` |
| `NeonApi1TickerKind` | `Unknown`, `Megacorp`, `GangFront`, `SecondaryCity`, `ExternalGlobal`, `PlayerCorp` |
| `NeonApi1HubSection` | `Overview`, `Territory`, `Market`, `Contracts`, `CityHall` |
| `NeonApi1CommandError` | `None`, `SessionInactive`, `InvalidArgument`, `NotFound`, `Duplicate`, `LimitReached`, `Refused`, `RateLimited` |

### `NeonApi1TerritorySnapshot`

One territory node: a garrisonable venue on the strategic map.

| Field | Type | Meaning |
| --- | --- | --- |
| `valid` | `Bool` | False for an unknown node or no session |
| `nodeId` | `Int32` | Node id |
| `code` | `String` | Stable data code, good for config keys |
| `displayName` | `String` | Player-facing name |
| `controllerFactionId` | `Int32` | Faction holding the node on the ground; 0 = nobody |
| `titleFactionId` | `Int32` | Faction holding the City Hall legal title; 0 = nobody |
| `loyalty` | `Float` | Local loyalty to the controller |
| `contested` | `Bool` | A sim battle is running at the node |
| `titleDisputed` | `Bool` | Controller and title differ, or the title is vacant |
| `isHq`, `isLogistics` | `Bool` | Node role flags |
| `x`, `y`, `z` | `Float` | World position of the node area |

### `NeonApi1FactionSnapshot`

| Field | Type | Meaning |
| --- | --- | --- |
| `valid` | `Bool` | |
| `factionId` | `Int32` | |
| `code` | `String` | Data code; empty for player-founded organizations |
| `displayName` | `String` | |
| `isPlayerFaction` | `Bool` | V belongs to this faction |
| `isPlayerFounded` | `Bool` | V belongs to it and founded it |
| `treasuryEddies` | `Int64` | Faction treasury |
| `politicalInfluence` | `Float` | Political influence |
| `intel` | `Float` | Intelligence stock |
| `manpower` | `Int32` | Active manpower |
| `controlledNodes` | `Int32` | Nodes it controls on the ground |
| `weaponsTier`, `cyberwareTier`, `vehiclesTier`, `drugsTier`, `roboticsTier` | `Int32` | Public technology levels |
| `playerStanding` | `Int32` | V's personal standing, -100..100 |
| `playerStandingTier` | `String` | `Hostile`, `Cold`, `Neutral`, `Friendly`, or `Trusted` |
| `colorRgba` | `Uint32` | Map tint, `0xRRGGBBAA` |

Use `manpower`, `controlledNodes`, `treasuryEddies`, and the tech tiers to
compare faction power. Level 1 has no single combined power score.

### `NeonApi1BlocSnapshot`

A political bloc inside V's own faction.

| Field | Type | Meaning |
| --- | --- | --- |
| `valid` | `Bool` | |
| `blocId` | `Int32` | |
| `description` | `String` | Display line: name, escalation, demand |
| `satisfaction` | `Float` | Bloc satisfaction |
| `playerStanding` | `Int32` | V's personal standing with the bloc, -100..100 |

### `NeonApi1PlayerSnapshot`

| Field | Type | Meaning |
| --- | --- | --- |
| `valid` | `Bool` | |
| `factionId` | `Int32` | V's faction; 0 = freelance |
| `factionName` | `String` | |
| `rank` | `NeonApi1PlayerRank` | |
| `rankSummary` | `String` | Title and reputation progress, as the Hub shows it |
| `isFounder` | `Bool` | V leads a faction V founded |
| `canLead` | `Bool` | V may give leader orders |
| `controlledNodes` | `Int32` | Nodes V's faction controls |
| `cityHallFavor` | `Float` | V's personal favor with the party holding the mayoralty |
| `cityHallMinCharterFavor` | `Float` | Favor needed for a corporation charter |
| `pendingPayoutEddies` | `Int64` | Payout waiting for the next wallet settlement |
| `portfolioValue` | `Float` | Market value of V's stock positions |

### `NeonApi1OrgSnapshot`

The organization V founded. `valid` is false while V isn't a founder.

| Field | Type | Meaning |
| --- | --- | --- |
| `valid`, `factionId`, `displayName` | | |
| `treasuryEddies` | `Int64` | |
| `manpower` | `Int32` | |
| `politicalInfluence` | `Float` | |
| `controlledNodes` | `Int32` | |
| `emblemKey`, `visualStyleKey`, `doctrineKey` | `String` | Identity choices from the Founding Studio |
| `colorRgba` | `Uint32` | `0xRRGGBBAA` |
| `graceDaysRemaining` | `Int32` | Days left of the new-organization grace period |

### `NeonApi1MarketSession` and `NeonApi1MarketQuote`

| `NeonApi1MarketSession` field | Type | Meaning |
| --- | --- | --- |
| `valid` | `Bool` | |
| `phase` | `NeonApi1MarketPhase` | |
| `isOpen` | `Bool` | True only in `RegularOpen`, when orders fill |
| `tickerCount` | `Int32` | |

| `NeonApi1MarketQuote` field | Type | Meaning |
| --- | --- | --- |
| `valid` | `Bool` | False for an unlisted symbol |
| `symbol`, `displayName` | `String` | |
| `kind` | `NeonApi1TickerKind` | |
| `price`, `openPrice`, `previousClose` | `Float` | |
| `changePct` | `Float` | Percent change against the previous close |
| `playerShares` | `Int32` | V's net position; negative when short |

### `NeonApi1ContractSnapshot`

| Field | Type | Meaning |
| --- | --- | --- |
| `valid`, `contractId` | | |
| `status` | `NeonApi1ContractStatus` | |
| `channel` | `NeonApi1ContractChannel` | |
| `kindCode` | `String` | Native kind code, e.g. `assault_support`, `covert_wiretap`, `ncpd_bounty` |
| `isBounty` | `Bool` | NCPD bounty |
| `title`, `briefing` | `String` | |
| `sponsorFactionId`, `sponsorBlocId` | `Int32` | 0 for sponsorless gigs |
| `sponsorBlocName` | `String` | |
| `fixerName` | `String` | Fixer behind a sponsorless gig; empty for faction contracts |
| `targetNodeId` | `Int32` | 0 when the objective isn't a node |
| `rewardEddies` | `Int64` | |
| `difficulty` | `Int32` | |
| `expiresInSeconds` | `Int32` | Game seconds left on an accepted contract; 0 otherwise |

### `NeonApi1CityHallSnapshot` and `NeonApi1CityPolicy`

| `NeonApi1CityHallSnapshot` field | Type | Meaning |
| --- | --- | --- |
| `valid` | `Bool` | |
| `mayorVacant` | `Bool` | |
| `mayorName` | `String` | `VACANT` while the seat is empty |
| `mayorPartyCode` | `String` | `pro_corp`, `federalist`, `pro_gang`, or `vacant` |
| `mayorPartyName` | `String` | Display name |
| `deputyMayorName`, `topBackers` | `String` | `None` when empty |
| `daysUntilElection` | `Int32` | |
| `pollShares` | `array<Float>` | Poll shares for the three parties, in party-code order above |
| `activePolicyCount` | `Int32` | |

| `NeonApi1CityPolicy` field | Type | Meaning |
| --- | --- | --- |
| `valid`, `code`, `displayName` | | |
| `sponsor` | `String` | Sponsoring faction name, or `Mayor's Office` |
| `daysLeft` | `Int32` | |
| `summary` | `String` | |

### `NeonApi1HubCard` and `NeonApi1CommandResult`

| `NeonApi1HubCard` field | Type | Rule |
| --- | --- | --- |
| `id` | `CName` | Required, unique. Namespace it: `n"MyMod.Heat"` |
| `owner` | `CName` | Required. Your mod's name; must match on update and removal |
| `section` | `NeonApi1HubSection` | Where the card asks to appear |
| `order` | `Int32` | Lower sorts first; ties sort by id |
| `title` | `String` | 1..48 characters |
| `subtitle` | `String` | 0..64 characters |
| `body` | `String` | 0..600 characters |

`NeonApi1CommandResult` has `ok: Bool`, `error: NeonApi1CommandError`, and
`message: String` (a short reason when `ok` is false).

---

## 4. Queries (`NeonAscendancyApi1`)

### Identity and session

| Function | Returns |
| --- | --- |
| `ApiLevel()` | `Int32`: highest level this build implements (`1`) |
| `ModVersion()` | `String`: Neon Ascendancy release version |
| `IsSessionActive(game)` | `Bool` |
| `GameSeconds(game)` | `Int32`: current game time in seconds |

### Territory

| Function | Returns |
| --- | --- |
| `GetTerritoryNodeIds(game)` | `array<Int32>` in map order |
| `GetTerritory(game, nodeId)` | `NeonApi1TerritorySnapshot` |
| `GetNodeController(game, nodeId)` | `Int32` faction id, 0 = nobody |
| `IsNodeContested(game, nodeId)` | `Bool` |
| `GetFactionNodeIds(game, factionId)` | `array<Int32>` the faction controls |

### Factions

| Function | Returns |
| --- | --- |
| `GetFactionIds(game)` | `array<Int32>` of live factions |
| `GetFaction(game, factionId)` | `NeonApi1FactionSnapshot` |
| `GetFactions(game)` | `array<NeonApi1FactionSnapshot>`, sharing one territory pass |
| `GetFactionStanding(game, factionId)` | `Int32`, -100..100 |
| `GetFactionStandingTier(game, factionId)` | `String` |
| `GetPlayerFactionBlocs(game)` | `array<NeonApi1BlocSnapshot>`; empty while V is freelance |

### Player and organization

| Function | Returns |
| --- | --- |
| `GetPlayer(game)` | `NeonApi1PlayerSnapshot` |
| `GetOrg(game)` | `NeonApi1OrgSnapshot` |

### Market

| Function | Returns |
| --- | --- |
| `GetMarketSession(game)` | `NeonApi1MarketSession` |
| `GetTickerSymbols(game)` | `array<String>` in exchange order |
| `GetQuote(game, symbol)` | `NeonApi1MarketQuote`; the symbol is exact and case-sensitive |
| `GetQuotes(game)` | `array<NeonApi1MarketQuote>` |

### Contracts and bounties

| Function | Returns |
| --- | --- |
| `GetContract(game, contractId)` | `NeonApi1ContractSnapshot` |
| `GetActiveContracts(game)` | Accepted contracts and bounties |
| `GetOfferedContracts(game)` | Contracts on offer now |
| `GetActiveBounties(game)` | Accepted NCPD bounties |

### City Hall

| Function | Returns |
| --- | --- |
| `GetCityHall(game)` | `NeonApi1CityHallSnapshot` |
| `GetActiveCityPolicies(game)` | `array<NeonApi1CityPolicy>` |

---

## 5. Commands (`NeonAscendancyApi1Commands`)

Commands validate every argument and return a `NeonApi1CommandResult`. They
never write simulation state directly. Anything that touches the game goes
through the same path the Hub uses.

| Function | Needs a session | Effect |
| --- | --- | --- |
| `RegisterHubCard(game, card)` | No | Registers a static card, or replaces one you own with the same id |
| `RegisterHubCardProvider(game, card, provider)` | No | Same, with a `NeonApi1HubCardProvider` that rebuilds the text on each read |
| `UnregisterHubCard(game, owner, id)` | No | Removes one of your cards |
| `UnregisterAllHubCards(game, owner)` | No | Removes all your cards; returns the count (`Int32`) |
| `GetHubCards(game)` | No | All cards with live provider text, sorted by `order`, then `id` |
| `GetHubCardsForSection(game, section)` | No | Same, for one section |
| `Validate(card)` | No | Checks a card against the rules without registering it |
| `TrackContract(game, contractId)` | Yes | Sets GPS and objective pins on an accepted contract, like the Hub's Track button |
| `PostHudNotice(game, owner, text, opt warning)` | Yes | Shows a Neon Ascendancy HUD notice of 1..160 characters |
| `Ok()` / `Fail(error, message)` | No | Result builders, for add-ons that wrap the API |

Limits, also exposed as functions:

| Limit | Value | Function |
| --- | --- | --- |
| Hub cards in total | 32 | `MaxHubCards()` |
| Hub cards per owner | 8 | `MaxHubCardsPerOwner()` |
| HUD notice length | 160 | `MaxNoticeLength()` |
| Interval between HUD notices (all add-ons) | 4 s | `NoticeIntervalSeconds()` |

Errors:

| Error | When |
| --- | --- |
| `SessionInactive` | No Neon session, or no running game for a registry call |
| `InvalidArgument` | Missing id, owner, or provider; text outside its length limit; contract id ≤ 0 |
| `NotFound` | Unknown contract or card id |
| `Duplicate` | Another owner already holds the card id |
| `LimitReached` | Registry full, or your owner already holds 8 cards |
| `Refused` | Contract isn't accepted, V isn't in the world, or the card belongs to another owner |
| `RateLimited` | Another HUD notice was shown less than 4 s ago |

### Hub card providers

Subclass `NeonApi1HubCardProvider` and override
`BuildCard(game, card) -> NeonApi1HubCard`. The registry passes in the card as
registered and keeps its `id`, `owner`, `section`, and `order` whatever the
provider returns. If the returned card fails `Validate`, the registered card is
used unchanged. Keep `BuildCard` cheap: it runs on every Hub read.

> **Status:** the card registry, providers, and `GetHubCards` are live. The Hub
> UI (`UI/AscendancyHubUI.reds`) doesn't draw add-on cards yet. When it does,
> it will read `GetHubCards`, so cards registered now will appear without any
> change to your add-on.

---

## 6. Events (`NeonAscendancyApi1Events`, `NeonApi1Listener`)

Subclass `NeonApi1Listener`, override the handlers you need (the rest are
no-ops), and subscribe:

| Function | Returns |
| --- | --- |
| `NeonAscendancyApi1Events.Subscribe(game, listener)` | `Bool`; subscribing the same object twice keeps one subscription |
| `NeonAscendancyApi1Events.Unsubscribe(game, listener)` | `Bool`; false if it wasn't subscribed |
| `NeonAscendancyApi1Events.PollIntervalSeconds()` | `Float` (`2.0`) |

The bus holds a strong reference to each listener until you unsubscribe or
the game session ends.

### Delivery

- **Settled tick.** The bus system `NeonAscendancy_Api1EventBus` runs on its
  own DelaySystem timer every 2 seconds of simulation time (the timer pauses
  with the game, and runs at that rate however fast the in-game clock moves).
  It reads all state first and
  only then calls listeners. Handlers never run inside an engine callback, a
  native hook, or a Neon Ascendancy system's own update.
- **Order.** Within a tick, each listener receives every territory event, then
  contracts, organizations, market shocks, and mayor changes. Listeners are
  called in subscription order.
- **Baseline, not history.** The first tick of a session, the first tick after
  a load or playthrough switch, and the first tick after the first subscriber
  arrives only record a baseline. Loading a save never replays old changes.
  Subscribe from `OnAttach` so you're listening before anything happens.
- **Polled, not pushed.** Changes are found by comparing snapshots. A change
  undone inside one 2 s tick (for example, a node lost and retaken) isn't
  reported.
- **Idle cost.** With no subscribers the bus reads nothing.

### Handlers and payloads

| Handler | Payload | Fires when |
| --- | --- | --- |
| `OnTerritoryOwnerChanged(game, evt)` | `NeonApi1TerritoryOwnerChanged`: `nodeId`, `previousFactionId`, `newFactionId`, `gameSeconds` | A node's ground controller changes |
| `OnContractCompleted(game, evt)` | `NeonApi1ContractCompleted`: `contract` (snapshot), `succeeded`, `gameSeconds` | A contract that was offered or accepted becomes `Completed` (`succeeded = true`) or `Failed` (`false`). Expired and cancelled contracts don't fire it |
| `OnOrgFounded(game, evt)` | `NeonApi1OrgFounded`: `org` (snapshot), `gameSeconds` | V becomes founder of a new organization, by founding or by secession |
| `OnMarketShock(game, evt)` | `NeonApi1MarketShock`: `symbol` (empty for market-wide), `headline`, `category`, `shockBp`, `gameSeconds` | A new news item moves prices (`shockBp != 0`, 100 bp = 1%). Delivered oldest first; up to 16 per tick |
| `OnMayorChanged(game, evt)` | `NeonApi1MayorChanged`: `previousPartyCode`, `newPartyCode`, `previousMayorName`, `newMayorName`, `gameSeconds` | The seated mayor or the mayor's party changes, including the seat falling vacant |

`gameSeconds` is the game time of the tick that saw the change, not the exact
moment it happened.

News items are matched by headline, symbol, and shock. Two consecutive items
with identical text count as one.

---

## 7. Versioning policy

- **API level.** An integer, tracked apart from the mod's `VERSION` and the
  save `SCHEMA_VERSION` (see [`versioning.md`](versioning.md)). Each level
  ships an empty marker module: `NeonAscendancy.Api1`, `NeonAscendancy.Api2`, ...
  `NeonAscendancyApi1.ApiLevel()` returns the highest level present.
- **Additive only.** Nothing public in a released level is renamed, retyped,
  reordered, or removed: types, fields, enum members and values, functions,
  parameters, or listener handlers.
  - New struct fields are appended. New enum members get new values.
  - New functions, types, and handlers may join an existing facade, or arrive
    with a new level when add-ons need to gate on them.
  - A function the core can no longer back stays as a no-op that returns its
    documented default. A command returns `Refused`.
- **Marker modules are permanent.** Level `N` keeps every marker
  `Api1`..`ApiN`, so a gate written for any released level keeps compiling.
- **Behavior.** Defaults, limits, and event semantics documented here are part
  of the contract. Raising a limit is allowed; lowering one needs a new level.
- **Internals.** Anything not on this page, including members marked
  "Internals (not part of the contract)" in the sources, can change at any
  time.

## 8. Compatibility matrix

| API level | Marker module | Neon Ascendancy | Status |
| --- | --- | --- | --- |
| 1 | `NeonAscendancy.Api1` | `0.0.0-dev` and later (first tagged release: `0.1.0`) | Preview: unreleased, frozen at the `0.1.0` tag |

Neon Ascendancy pins Cyberpunk 2077, redscript, and framework versions in
`tools/lib/versions.sh`. Add-ons inherit those pins and need no framework of
their own beyond redscript 1.x. Add a row here, and a `CHANGELOG.md` entry,
whenever a release adds an API level or changes a level's status.
