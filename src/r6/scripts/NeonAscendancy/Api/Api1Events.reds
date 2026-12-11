module NeonAscendancy.Api1

import NeonAscendancy.Core.*

// Typed add-on listener, API level 1 (docs/api-v1.md). Subclass it, override
// the handlers you need, and pass it to NeonAscendancyApi1Events.Subscribe.
// Handlers run on the bus's settled tick: after every change in that tick has
// been read from the native core, never inside an engine callback.
public abstract class NeonApi1Listener extends IScriptable {
  public func OnTerritoryOwnerChanged(game: GameInstance, evt: NeonApi1TerritoryOwnerChanged) -> Void {
  }

  public func OnContractCompleted(game: GameInstance, evt: NeonApi1ContractCompleted) -> Void {
  }

  public func OnOrgFounded(game: GameInstance, evt: NeonApi1OrgFounded) -> Void {
  }

  public func OnMarketShock(game: GameInstance, evt: NeonApi1MarketShock) -> Void {
  }

  public func OnMayorChanged(game: GameInstance, evt: NeonApi1MayorChanged) -> Void {
  }
}

// Subscription facade.
public abstract class NeonAscendancyApi1Events {
  // Seconds between settled ticks.
  public final static func PollIntervalSeconds() -> Float {
    return 2.0;
  }

  // Adds a listener; subscribing the same object twice keeps one subscription.
  // The bus holds a strong reference until Unsubscribe or the game session ends.
  public final static func Subscribe(game: GameInstance, listener: ref<NeonApi1Listener>) -> Bool {
    let bus = NeonAscendancyApi1Events.Bus(game);
    return IsDefined(bus) && bus.AddListener(listener);
  }

  public final static func Unsubscribe(game: GameInstance, listener: ref<NeonApi1Listener>) -> Bool {
    let bus = NeonAscendancyApi1Events.Bus(game);
    return IsDefined(bus) && bus.RemoveListener(listener);
  }

  private final static func Bus(game: GameInstance) -> ref<NeonAscendancy_Api1EventBus> {
    if !GameInstance.IsValid(game) {
      return null;
    }
    return GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Api1.NeonAscendancy_Api1EventBus") as NeonAscendancy_Api1EventBus;
  }
}

private class NeonAscendancy_Api1EventTick extends DelayCallback {
  public let m_bus: wref<NeonAscendancy_Api1EventBus>;
  public let m_generation: Int32;

  public func Call() -> Void {
    if IsDefined(this.m_bus) {
      this.m_bus.OnTick(this.m_generation);
    }
  }
}

// Polls settled native state on its own DelaySystem tick and turns transitions
// into typed events. The first tick of a session only records a baseline, so
// loading a save never replays history as events.
public class NeonAscendancy_Api1EventBus extends ScriptableSystem {
  private let m_listeners: array<ref<NeonApi1Listener>>;
  // Bumped on every (re)start; ticks from an older chain stop themselves.
  private let m_generation: Int32;
  private let m_playerAttachedCallbackId: Uint32;
  private let m_baselineReady: Bool;
  private let m_playthroughHi: Uint32;
  private let m_playthroughLo: Uint32;
  private let m_nodeIds: array<Int32>;
  private let m_nodeOwners: array<Int32>;
  private let m_contractIds: array<Int32>;
  private let m_contractStatuses: array<Int32>;
  private let m_founderFactionId: Int32;
  private let m_newsSignature: String;
  private let m_mayorParty: String;
  private let m_mayorName: String;

  public func OnAttach() -> Void {
    const game = this.GetGameInstance();
    if this.m_playerAttachedCallbackId == 0u && GameInstance.IsValid(game) {
      this.m_playerAttachedCallbackId = GameInstance
        .GetPlayerSystem(game)
        .RegisterPlayerPuppetAttachedCallback(this, n"OnPlayerAttachedCallback");
    }
    this.Restart();
  }

  public func OnRestored(saveVersion: Int32, gameVersion: Int32) -> Void {
    this.Restart();
  }

  // Add-ons subscribe again from their own OnAttach in the next session.
  public func OnDetach() -> Void {
    this.m_generation += 1;
    this.m_baselineReady = false;
    ArrayClear(this.m_listeners);
    const game = this.GetGameInstance();
    if this.m_playerAttachedCallbackId > 0u && GameInstance.IsValid(game) {
      GameInstance
        .GetPlayerSystem(game)
        .UnregisterPlayerPuppetAttachedCallback(this.m_playerAttachedCallbackId);
    }
    this.m_playerAttachedCallbackId = 0u;
  }

  private final func OnPlayerAttachedCallback(playerPuppet: ref<GameObject>) -> Void {
    if IsDefined(playerPuppet) {
      this.Restart();
    }
  }

  public final func AddListener(listener: ref<NeonApi1Listener>) -> Bool {
    if !IsDefined(listener) {
      return false;
    }
    if !ArrayContains(this.m_listeners, listener) {
      ArrayPush(this.m_listeners, listener);
    }
    return true;
  }

  public final func RemoveListener(listener: ref<NeonApi1Listener>) -> Bool {
    return IsDefined(listener) && ArrayRemove(this.m_listeners, listener);
  }

  public final func OnTick(generation: Int32) -> Void {
    if generation != this.m_generation {
      return;
    }
    this.Poll();
    this.Schedule();
  }

  private final func Restart() -> Void {
    this.m_generation += 1;
    this.m_baselineReady = false;
    this.Schedule();
  }

  private final func Schedule() -> Void {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    let ds = GameInstance.GetDelaySystem(game);
    if IsDefined(ds) {
      let tick = new NeonAscendancy_Api1EventTick();
      tick.m_bus = this;
      tick.m_generation = this.m_generation;
      ds
        .DelayCallback(tick, NeonAscendancyApi1Events.PollIntervalSeconds(), false);
    }
  }

  private final func Poll() -> Void {
    const game = this.GetGameInstance();
    // With nobody listening there is nothing to compare against; the first
    // tick after a Subscribe takes a fresh baseline.
    if ArraySize(this.m_listeners)
      == 0
      || !NeonAscendancyApi1.IsSessionActive(game) {
      this.m_baselineReady = false;
      return;
    }
    const hi = NcSessionGetPlaythroughIdHi();
    const lo = NcSessionGetPlaythroughIdLo();
    if hi != this.m_playthroughHi || lo != this.m_playthroughLo {
      this.m_playthroughHi = hi;
      this.m_playthroughLo = lo;
      this.m_baselineReady = false;
    }
    const emit = this.m_baselineReady;
    const now = NeonAscendancyApi1.GameSeconds(game);

    // Read everything first; listeners run only once the tick has settled.
    let owners: array<NeonApi1TerritoryOwnerChanged>;
    let contracts: array<NeonApi1ContractCompleted>;
    let founded: array<NeonApi1OrgFounded>;
    let shocks: array<NeonApi1MarketShock>;
    let mayors: array<NeonApi1MayorChanged>;
    this.ReadTerritory(emit, now, owners);
    this.ReadContracts(game, emit, now, contracts);
    this.ReadOrg(game, emit, now, founded);
    this.ReadNews(emit, now, shocks);
    this.ReadMayor(emit, now, mayors);
    this.m_baselineReady = true;

    const listeners = this.m_listeners;
    for listener in listeners {
      if !IsDefined(listener) {
        continue;
      }
      for evt in owners {
        listener.OnTerritoryOwnerChanged(game, evt);
      }
      for evt in contracts {
        listener.OnContractCompleted(game, evt);
      }
      for evt in founded {
        listener.OnOrgFounded(game, evt);
      }
      for evt in shocks {
        listener.OnMarketShock(game, evt);
      }
      for evt in mayors {
        listener.OnMayorChanged(game, evt);
      }
    }
  }

  private final func ReadTerritory(emit: Bool, now: Int32, out: script_ref<array<NeonApi1TerritoryOwnerChanged>>) -> Void {
    let ids: array<Int32>;
    let owners: array<Int32>;
    const count = NcMapGetNodeCount();
    let i = 0;
    while i < count {
      const id = NcMapGetNodeIdByIndex(i);
      if id > 0 {
        const owner = NcSimGetNodeController(id);
        ArrayPush(ids, id);
        ArrayPush(owners, owner);
        if emit {
          const before = NeonAscendancy_Api1EventBus
            .Lookup(this.m_nodeIds, this.m_nodeOwners, id, i);
          if before != owner && before != -1 {
            let evt: NeonApi1TerritoryOwnerChanged;
            evt.nodeId = id;
            evt.previousFactionId = before;
            evt.newFactionId = owner;
            evt.gameSeconds = now;
            ArrayPush(Deref(out), evt);
          }
        }
      }
      i += 1;
    }
    this.m_nodeIds = ids;
    this.m_nodeOwners = owners;
  }

  private final func ReadContracts(
    game: GameInstance,
    emit: Bool,
    now: Int32,
    out: script_ref<array<NeonApi1ContractCompleted>>
  ) -> Void {
    let ids: array<Int32>;
    let statuses: array<Int32>;
    const count = NcContractGetCount();
    let i = 0;
    while i < count {
      const id = NcContractGetId(i);
      if id > 0 {
        const status = NcContractGetStatus(id);
        ArrayPush(ids, id);
        ArrayPush(statuses, status);
        if emit {
          // neon::sim::ContractStatus: 0 Offered, 1 Accepted, 2 Completed, 3 Failed.
          const before = NeonAscendancy_Api1EventBus
            .Lookup(this.m_contractIds, this.m_contractStatuses, id, i);
          if (before == 0 || before == 1) && (status == 2 || status == 3) {
            let evt: NeonApi1ContractCompleted;
            evt.contract = NeonAscendancyApi1.GetContract(game, id);
            evt.succeeded = status == 2;
            evt.gameSeconds = now;
            ArrayPush(Deref(out), evt);
          }
        }
      }
      i += 1;
    }
    this.m_contractIds = ids;
    this.m_contractStatuses = statuses;
  }

  private final func ReadOrg(
    game: GameInstance,
    emit: Bool,
    now: Int32,
    out: script_ref<array<NeonApi1OrgFounded>>
  ) -> Void {
    const founder = NcWorldSimIsPlayerFounder() ? Max(NcMapGetPlayerFactionId(), 0) : 0;
    if emit && founder > 0 && founder != this.m_founderFactionId {
      let evt: NeonApi1OrgFounded;
      evt.org = NeonAscendancyApi1.GetOrg(game);
      evt.gameSeconds = now;
      ArrayPush(Deref(out), evt);
    }
    this.m_founderFactionId = founder;
  }

  private final func ReadNews(emit: Bool, now: Int32, out: script_ref<array<NeonApi1MarketShock>>) -> Void {
    // Index 0 is the newest item; the feed is capped, so items are matched by
    // content rather than by count.
    const count = Min(NcNewsGetCount(), 16);
    if count == 0 {
      this.m_newsSignature = "";
      return;
    }
    const newest = NeonAscendancy_Api1EventBus.NewsSignature(0);
    if emit && NotEquals(newest, this.m_newsSignature) {
      let fresh = 0;
      while fresh
        < count
        && NotEquals(NeonAscendancy_Api1EventBus.NewsSignature(fresh), this.m_newsSignature) {
        fresh += 1;
      }
      // Oldest first, so listeners see shocks in the order they happened.
      let i = fresh - 1;
      while i >= 0 {
        const shockBp = NcNewsGetShockBp(i);
        if shockBp != 0 {
          let evt: NeonApi1MarketShock;
          evt.symbol = NcNewsGetSymbol(i);
          evt.headline = NcNewsGetHeadline(i);
          evt.category = NcNewsGetCategory(i);
          evt.shockBp = shockBp;
          evt.gameSeconds = now;
          ArrayPush(Deref(out), evt);
        }
        i -= 1;
      }
    }
    this.m_newsSignature = newest;
  }

  private final func ReadMayor(emit: Bool, now: Int32, out: script_ref<array<NeonApi1MayorChanged>>) -> Void {
    const party = NcSimGetCityMayorParty();
    const office = NcHubCityOffice();
    const name = ArraySize(office) > 0 ? office[0] : "";
    if StrLen(party) == 0 {
      return;
    }
    if emit
      && (NotEquals(party, this.m_mayorParty) || NotEquals(name, this.m_mayorName)) {
      let evt: NeonApi1MayorChanged;
      evt.previousPartyCode = this.m_mayorParty;
      evt.newPartyCode = party;
      evt.previousMayorName = this.m_mayorName;
      evt.newMayorName = name;
      evt.gameSeconds = now;
      ArrayPush(Deref(out), evt);
    }
    this.m_mayorParty = party;
    this.m_mayorName = name;
  }

  // Value stored for id in the parallel baseline arrays, or -1 when id is new.
  // hint is the index the id usually keeps between ticks.
  private final static func Lookup(ids: array<Int32>, values: array<Int32>, id: Int32, hint: Int32) -> Int32 {
    if hint >= 0 && hint < ArraySize(ids) && ids[hint] == id {
      return values[hint];
    }
    const index = ArrayFindFirst(ids, id);
    return index >= 0 ? values[index] : -1;
  }

  private final static func NewsSignature(index: Int32) -> String {
    return s"\(NcNewsGetHeadline(index))|\(NcNewsGetSymbol(index))|\(NcNewsGetShockBp(index))";
  }
}

