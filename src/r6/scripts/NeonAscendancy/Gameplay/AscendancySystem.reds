module NeonAscendancy.Gameplay

import NeonAscendancy.Core.*
import NeonAscendancy.Garrison.*
import NeonAscendancy.Map.*
import NeonAscendancy.Persistence.*
import NeonAscendancy.Sandbox.*
import NeonAscendancy.World.*

private class NeonAscendancy_IncomeTickCallback extends DelayCallback {
  public let m_system: wref<NeonAscendancy_AscendancySystem>;

  public func Call() -> Void {
    if IsDefined(this.m_system) {
      this.m_system.OnIncomeTick();
    }
  }
}

private class NeonAscendancy_HudTickCallback extends DelayCallback {
  public let m_system: wref<NeonAscendancy_AscendancySystem>;

  public func Call() -> Void {
    if IsDefined(this.m_system) {
      this.m_system.OnHudTick();
    }
  }
}

// Paper-thin coordinator wiring low-frequency GameTime ticks, NPC takedown
// events, and TransactionSystem eddie payouts into the C++20 core.
public class NeonAscendancy_AscendancySystem extends ScriptableSystem {
  private let m_tickerRunning: Bool;
  private let m_hudTickerRunning: Bool;
  private let m_playerAttachedCallbackId: Uint32;

  public func OnAttach() -> Void {
    if this.m_playerAttachedCallbackId == 0u {
      const game = this.GetGameInstance();
      if GameInstance.IsValid(game) {
        this.m_playerAttachedCallbackId = GameInstance
          .GetPlayerSystem(game)
          .RegisterPlayerPuppetAttachedCallback(this, n"OnPlayerAttachedCallback");
      }
    }
  }

  public func OnRestored(saveVersion: Int32, gameVersion: Int32) -> Void {
    if this.IsAscendancyActive() {
      this.SyncMapAndStartTicker();
    }
  }

  public func OnDetach() -> Void {
    this.m_tickerRunning = false;
    this.m_hudTickerRunning = false;
    const game = this.GetGameInstance();
    if this.m_playerAttachedCallbackId > 0u && GameInstance.IsValid(game) {
      GameInstance
        .GetPlayerSystem(game)
        .UnregisterPlayerPuppetAttachedCallback(this.m_playerAttachedCallbackId);
      this.m_playerAttachedCallbackId = 0u;
    }
  }

  private final func OnPlayerAttachedCallback(playerPuppet: ref<GameObject>) -> Void {
    if IsDefined(playerPuppet) && this.IsAscendancyActive() {
      this.SyncMapAndStartTicker();
    }
  }

  public const final func IsAscendancyActive() -> Bool {
    return NeonAscendancy_IsSanitizerEnabled(this.GetGameInstance());
  }

  // Auto-boot for clean-slate runs (called by SanitizerSystem once the
  // na_clean_slate world has attached): initialize the durable session if
  // needed, sync territory pins, and start the income and HUD tickers.
  public final func BootCleanSlateSession() -> Void {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    let anchor = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
    if IsDefined(anchor) {
      anchor.EnsureSessionInitialized();
    }
    this.SyncMapAndStartTicker();
  }

  public final func ActivateAscendancy() -> Void {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    let anchor = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
    if IsDefined(anchor) {
      anchor.EnsureSessionInitialized();
    }
    let sanitizer = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Sandbox.NeonAscendancy_SanitizerSystem") as NeonAscendancy_SanitizerSystem;
    let eraName = "Unknown";
    if IsDefined(sanitizer) {
      eraName = sanitizer.EnableAndApply();
    }
    this.SyncMapAndStartTicker();
    NeonAscendancy_ShowHudNotice(game, s"NEON ASCENDANCY ACTIVE (\(eraName)) | Open the Ascendancy Hub");
  }

  public final func LaunchNearestRivalRaid() -> Void {
    const game = this.GetGameInstance();
    const player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    if !IsDefined(player) {
      return;
    }
    const pos = player.GetWorldPosition();
    const gameSeconds = GameTime.GetSeconds(GameInstance.GetTimeSystem(game).GetGameTime());
    const missionId = NcOfferNearestRivalMission(pos.X, pos.Y, gameSeconds);
    if missionId > 0 {
      let anchor = GameInstance
        .GetScriptableSystemsContainer(game)
        .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
      if IsDefined(anchor) {
        anchor.SyncPublishedRevision();
      }
      this.SyncMapAndStartTicker();
    }
  }

  public final func OnNpcIncapacitated(puppet: wref<ScriptedPuppet>) -> Void {
    if !IsDefined(puppet) || puppet.IsPlayer() || !this.IsAscendancyActive() {
      return;
    }
    const isCrowd = puppet.IsCrowd();
    const isCivilian = puppet.IsCivilian() || puppet.IsCharacterCivilian();
    const isVendor = puppet.IsVendor();
    if isCrowd || isCivilian || isVendor {
      return;
    }
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    const isHostile = IsDefined(player)
      && Equals(GameObject.GetAttitudeTowards(puppet, player), EAIAttitude.AIA_Hostile);
    let affEnum = -1;
    let rec = puppet.GetRecord();
    if IsDefined(rec) {
      let aff = rec.Affiliation();
      if IsDefined(aff) {
        affEnum = EnumInt(aff.Type());
      }
    }
    const pos = puppet.GetWorldPosition();
    const entityHash = Cast<Uint64>(EntityID.GetHash(puppet.GetEntityID()));
    NcGarrisonOnEntityDown(entityHash);
    NcAssaultOnEntityDown(entityHash);
    // P-06: lethal or non-lethal takedown of an NCPD bounty unit.
    let bounties = NeonAscendancy_BountyEncounters(game);
    if IsDefined(bounties) {
      bounties.OnEntityDown(entityHash);
    }
    const gameSeconds = GameTime.GetSeconds(GameInstance.GetTimeSystem(game).GetGameTime());
    const payout = NcOnNpcIncapacitated(
      entityHash,
      affEnum,
      isCrowd,
      isCivilian,
      isVendor,
      isHostile,
      pos.X,
      pos.Y,
      pos.Z,
      gameSeconds
    );
    if payout > 0l {
      this.GrantPlayerEddies(game, payout);
      let anchor = GameInstance
        .GetScriptableSystemsContainer(game)
        .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
      if IsDefined(anchor) {
        anchor.SyncPublishedRevision();
      }
      this.SyncMapAndStartTicker();
    }
  }

  public final func OnIncomeTick() -> Void {
    this.m_tickerRunning = false;
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || !this.IsAscendancyActive() {
      return;
    }
    const gameSeconds = GameTime.GetSeconds(GameInstance.GetTimeSystem(game).GetGameTime());
    const payout = NcAdvanceTime(gameSeconds);
    NeonAscendancy_SettleMarketCash(game);
    if payout > 0l {
      this.GrantPlayerEddies(game, payout);
    }
    let anchor = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
    if IsDefined(anchor) {
      anchor.SyncPublishedRevision();
    }
    this.ScheduleNextIncomeTick();
  }

  public final func OnHudTick() -> Void {
    if !this.m_hudTickerRunning {
      return;
    }
    this.m_hudTickerRunning = false;
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || !this.IsAscendancyActive() {
      return;
    }
    QueuePlayerNeeds(game, PlayerNeedsChange.Tick);
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    let ui = GameInstance.GetBlackboardSystem(game).Get(GetAllBlackboardDefs().UI_System);
    if !IsDefined(player)
      || !IsDefined(ui)
      || ui.GetBool(GetAllBlackboardDefs().UI_System.IsInMenu) {
      this.ScheduleHudTick(1.0);
      return;
    }

    let anchor = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
    let quests = GameInstance.GetQuestsSystem(game);
    if IsDefined(anchor)
      && anchor.IsSessionReady()
      && IsDefined(quests)
      && quests.GetFact(n"na_clean_slate") > 0
      && quests.GetFact(n"na_welcome_shown") == 0 {
      NeonAscendancy_ShowHudNotice(
        game,
        "WELCOME TO NIGHT CITY, V. Open the Ascendancy Hub (Journal) to enlist, take contracts, or found a faction. Open Map for territory."
      );
      quests.SetFact(n"na_welcome_shown", 1);
      let autosave = GameInstance.GetAutoSaveSystem(game);
      if IsDefined(autosave) {
        autosave.RequestCheckpoint();
      }
      this.ScheduleHudTick(5.5);
      return;
    }

    let notice = NcPollHudNotice();
    if NotEquals(notice, "") {
      NeonAscendancy_ShowHudNotice(game, StrMid(notice, 1), StrBeginsWith(notice, "W"));
      this.ScheduleHudTick(5.5);
      return;
    }
    this.ScheduleHudTick(1.0);
  }

  private final func ScheduleHudTick(delay: Float) -> Void {
    let ds = GameInstance.GetDelaySystem(this.GetGameInstance());
    if IsDefined(ds) {
      let cb = new NeonAscendancy_HudTickCallback();
      cb.m_system = this;
      ds.DelayCallback(cb, delay, false);
      this.m_hudTickerRunning = true;
    }
  }

  private final func SyncMapAndStartTicker() -> Void {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    let mapSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Map.NeonAscendancy_TerritoryMapSystem") as NeonAscendancy_TerritoryMapSystem;
    if IsDefined(mapSys) {
      mapSys.SyncAllPins();
    }
    let garrisonSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem") as NeonAscendancy_GarrisonSystem;
    if IsDefined(garrisonSys) {
      garrisonSys.EnsureTickerRunning();
    }
    let transitSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.World.NeonAscendancy_TransitSystem") as NeonAscendancy_TransitSystem;
    if IsDefined(transitSys) {
      transitSys.EnsureTickerRunning();
    }
    let runner = NeonAscendancy_ContractRunner(game);
    if IsDefined(runner) {
      runner.Wake();
    }
    // P-06: NCPD bounty encounters stream around V on their own ticker.
    let bounties = NeonAscendancy_BountyEncounters(game);
    if IsDefined(bounties) {
      bounties.EnsureTickerRunning();
    }
    // Living Night City Phone SMS ticker (Beat 1/2/3 briefings & dossiers).
    let phoneSms = NeonAscendancy_PhoneSms(game);
    if IsDefined(phoneSms) {
      phoneSms.EnsureTickerRunning();
    }
    if !this.m_tickerRunning {
      this.ScheduleNextIncomeTick();
    }
    if !this.m_hudTickerRunning {
      this.ScheduleHudTick(1.0);
    }
  }

  private final func ScheduleNextIncomeTick() -> Void {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    let ds = GameInstance.GetDelaySystem(game);
    if IsDefined(ds) {
      let cb = new NeonAscendancy_IncomeTickCallback();
      cb.m_system = this;
      ds.DelayCallback(cb, 10.0, false);
      this.m_tickerRunning = true;
    }
  }

  private final func GrantPlayerEddies(game: GameInstance, amount: Int64) -> Void {
    if amount <= 0l {
      return;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    if !IsDefined(player) {
      return;
    }
    let ts = GameInstance.GetTransactionSystem(game);
    if IsDefined(ts) {
      ts.GiveItem(player, MarketSystem.Money(), Cast<Int32>(amount));
    }
  }
}

@wrapMethod(ScriptedPuppet)
protected func OnDied() -> Void {
  wrappedMethod();
  let sys = GameInstance
    .GetScriptableSystemsContainer(this.GetGame())
    .Get(n"NeonAscendancy.Gameplay.NeonAscendancy_AscendancySystem") as NeonAscendancy_AscendancySystem;
  if IsDefined(sys) {
    sys.OnNpcIncapacitated(this);
  }
}

@wrapMethod(ScriptedPuppet)
protected cb func OnDefeated(evt: ref<DefeatedEvent>) -> Bool {
  const res = wrappedMethod(evt);
  let sys = GameInstance
    .GetScriptableSystemsContainer(this.GetGame())
    .Get(n"NeonAscendancy.Gameplay.NeonAscendancy_AscendancySystem") as NeonAscendancy_AscendancySystem;
  if IsDefined(sys) {
    sys.OnNpcIncapacitated(this);
  }
  return res;
}

