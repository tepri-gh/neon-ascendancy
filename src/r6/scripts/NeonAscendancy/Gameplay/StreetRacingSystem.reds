module NeonAscendancy.Gameplay

import NeonAscendancy.Core.*
import NeonAscendancy.Sandbox.*

private func StreetRaceSaveVersion() -> Int32 {
  return 1;
}

private class StreetRaceTickRequest extends ScriptableSystemRequest {
  public let generation: Int32;
}

private class StreetRaceInputRequest extends ScriptableSystemRequest {
  public let abort: Bool;
  public let generation: Int32;
}

private struct StreetRaceBest {
  public persistent let track: CName;
  public persistent let time: Float;
}

private class NeonAscendancy_StreetRaceTick extends DelayCallback {
  public let m_system: wref<NeonAscendancy_StreetRacingSystem>;
  public let m_generation: Int32;

  public func Call() -> Void {
    if IsDefined(this.m_system) {
      let request = new StreetRaceTickRequest();
      request.generation = this.m_generation;
      this.m_system.QueueRequest(request);
    }
  }
}

private class NeonAscendancy_RaceRivalEntity {
  public let m_rivalIndex: Int32;
  public let m_vehRecord: String;
  public let m_drvRecord: String;
  public let m_spawnPos: Vector4;
  public let m_spawnYaw: Float;
  public let m_vehEntityId: EntityID;
  public let m_drvEntityId: EntityID;
  public let m_vehicle: wref<VehicleObject>;
  public let m_driver: wref<GameObject>;
  public let m_doorsLocked: Bool;
  public let m_driverConfigured: Bool;
  public let m_mountRetrySec: Float;
  public let m_ready: Bool;
  public let m_retired: Bool;
  public let m_driveStarted: Bool;
  public let m_driveStopped: Bool;
  public let m_activeDriveCmd: ref<AIVehicleDriveToPointAutonomousCommand>;
  public let m_hasDriveTarget: Bool;
  public let m_lastDriveTarget: Vector4;
  public let m_lastDriveSpeed: Float;
  public let m_lastDriveMinSpeed: Float;
  public let m_lastClearTraffic: Bool;
  public let m_stallSec: Float;
  public let m_stallAnchorPos: Vector4;
  public let m_hasStallAnchor: Bool;
  public let m_retryCooldownSec: Float;
}

// Mod-owned, Codeware-free road-graph street racing coordinator.
// Drives the pure C++20 StreetRacingEngine (native/lib/sim/street_racing.{hpp,cpp}):
//   - Diegetic start-line discovery & [F] race entry prompt (20 m radius in vehicle, out of combat)
//   - Real wallet entry fee deduction & tiered prize payout + Street Cred XP
//   - Staggered start-grid rival spawning, brake-hold countdown (3..2..1..GO!), and corner-safe driving
//   - Active checkpoint GPS mappin + audio cues + off-track road recovery + clean despawn/reset
public class NeonAscendancy_StreetRacingSystem extends ScriptableSystem {
  private let m_playerAttachedCallbackId: Uint32;
  private let m_tickerRunning: Bool;
  private let m_lastTickSec: Float;
  private let m_inputPlayer: wref<PlayerPuppet>;
  private let m_raceVehicle: wref<WheeledObject>;
  private persistent let m_schemaVersion: Int32;
  private persistent let m_personalBests: array<StreetRaceBest>;
  private let m_generation: Int32;
  // Diegetic start-line state (Idle)
  private let m_promptTrackIdx: Int32;
  private let m_abortHintVisible: Bool;
  private let m_startPins: array<NewMappinID>;
  private let m_startPinsVisible: Bool;
  // Active race runtime entities & mappin
  private let m_rivals: array<ref<NeonAscendancy_RaceRivalEntity>>;
  private let m_hasCheckpointPin: Bool;
  private let m_checkpointPinId: NewMappinID;
  private let m_checkpointPinIdx: Int32;
  // Post-race banner & input debounce
  private let m_bannerRemainingSec: Float;
  private let m_bannerIsFinish: Bool;
  private let m_bannerTrackName: String;
  private let m_bannerPlace: Int32;
  private let m_bannerTotalRacers: Int32;
  private let m_bannerPayout: Int32;
  private let m_bannerStreetCred: Int32;
  private let m_bannerNewBest: Bool;
  private let m_bannerTimeStr: String;
  private let m_bannerBestStr: String;
  private let m_bannerAbortReason: String;
  private let m_despawnDelaySec: Float;

  public func OnAttach() -> Void {
    this.m_promptTrackIdx = -1;
    this.m_checkpointPinIdx = -1;
    const game = this.GetGameInstance();
    if this.m_playerAttachedCallbackId == 0u && GameInstance.IsValid(game) {
      this.m_playerAttachedCallbackId = GameInstance
        .GetPlayerSystem(game)
        .RegisterPlayerPuppetAttachedCallback(this, n"OnPlayerAttachedCallback");
    }
  }

  public func OnRestored(saveVersion: Int32, gameVersion: Int32) -> Void {
    if this.m_schemaVersion == 0 {
      this.m_schemaVersion = StreetRaceSaveVersion();
    }
    this.ResetRuntime();
    const game = this.GetGameInstance();
    if GameInstance.IsValid(game) {
      this
        .OnPlayerAttachedCallback(GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject());
    }
  }

  public func OnDetach() -> Void {
    this.ResetRuntime();
    this.UnregisterPlayerInput();
    const game = this.GetGameInstance();
    if this.m_playerAttachedCallbackId > 0u && GameInstance.IsValid(game) {
      GameInstance
        .GetPlayerSystem(game)
        .UnregisterPlayerPuppetAttachedCallback(this.m_playerAttachedCallbackId);
      this.m_playerAttachedCallbackId = 0u;
    }
  }

  private final func ResetRuntime() -> Void {
    this.m_generation += 1;
    this.m_tickerRunning = false;
    const game = this.GetGameInstance();
    this.ClearAbortHint(game);
    this.ClearCheckpointMappin(game);
    this.ClearStartPins(game);
    this.ReleasePlayerBrakes();
    this.DespawnAllRivals(game);
    this.m_promptTrackIdx = -1;
    this.m_bannerRemainingSec = 0.0;
    this.m_despawnDelaySec = 0.0;
    NcRaceClearSession();
  }

  private final func UnregisterPlayerInput() -> Void {
    if IsDefined(this.m_inputPlayer) {
      this.m_inputPlayer.UnregisterInputListener(this, n"Exit");
      this.m_inputPlayer.UnregisterInputListener(this, n"QuestExit");
    }
    this.m_inputPlayer = null;
  }

  private final func OnPlayerAttachedCallback(playerPuppet: ref<GameObject>) -> Void {
    let player = playerPuppet as PlayerPuppet;
    if !IsDefined(player) {
      return;
    }
    if this.m_inputPlayer != player {
      this.UnregisterPlayerInput();
      this.m_inputPlayer = player;
      player.RegisterInputListener(this, n"Exit");
      player.RegisterInputListener(this, n"QuestExit");
    }
    this.EnsureTickerRunning();
  }

  public final func EnsureTickerRunning() -> Void {
    if this.m_tickerRunning {
      return;
    }
    const game = this.GetGameInstance();
    if GameInstance.IsValid(game) {
      this.m_lastTickSec = EngineTime.ToFloat(GameInstance.GetSimTime(game));
      this.ScheduleTick(0.5);
    }
  }

  private final func ScheduleTick(delaySec: Float) -> Void {
    if this.m_tickerRunning {
      return;
    }
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    let ds = GameInstance.GetDelaySystem(game);
    if !IsDefined(ds) {
      return;
    }
    let cb = new NeonAscendancy_StreetRaceTick();
    cb.m_system = this;
    cb.m_generation = this.m_generation;
    ds.DelayCallback(cb, delaySec, false);
    this.m_tickerRunning = true;
  }

  // =========================================================================
  // HUD State Accessors (consumed by UI/StreetRacingHud.reds)
  // =========================================================================
  public const final func HasStartPrompt() -> Bool {
    return this.m_promptTrackIdx >= 0 && NcRaceGetPhase() == 0;
  }

  public const final func GetPromptTrackIndex() -> Int32 {
    return this.m_promptTrackIdx;
  }

  public const final func IsRaceActive() -> Bool {
    const phase = NcRaceGetPhase();
    return phase == 1 || phase == 2 || phase == 3;
  }

  public const final func IsHoldingStart(const player: ref<GameObject>, const vehicle: ref<GameObject>) -> Bool {
    const phase = NcRaceGetPhase();
    return (phase == 1 || phase == 2)
      && IsDefined(this.m_raceVehicle)
      && vehicle == this.m_raceVehicle
      && player == this.m_inputPlayer;
  }

  public const final func HasBannerVisible() -> Bool {
    return this.m_bannerRemainingSec > 0.0;
  }

  public const final func IsBannerFinish() -> Bool {
    return this.m_bannerIsFinish;
  }

  public const final func GetBannerTrackName() -> String {
    return this.m_bannerTrackName;
  }

  public const final func GetBannerPlace() -> Int32 {
    return this.m_bannerPlace;
  }

  public const final func GetBannerTotalRacers() -> Int32 {
    return this.m_bannerTotalRacers;
  }

  public const final func GetBannerPayout() -> Int32 {
    return this.m_bannerPayout;
  }

  public const final func GetBannerStreetCred() -> Int32 {
    return this.m_bannerStreetCred;
  }

  public const final func GetBannerNewBest() -> Bool {
    return this.m_bannerNewBest;
  }

  public const final func GetBannerTimeStr() -> String {
    return this.m_bannerTimeStr;
  }

  public const final func GetBannerBestStr() -> String {
    return this.m_bannerBestStr;
  }

  public const final func GetBannerAbortReason() -> String {
    return this.m_bannerAbortReason;
  }

  public const final func GetSavedBestTime(trackIdx: Int32) -> Float {
    const id = StringToName(NcRaceGetTrackId(trackIdx));
    for best in this.m_personalBests {
      if best.track == id {
        return best.time;
      }
    }
    return 0.0;
  }

  private final func SaveBestTime(trackIdx: Int32, seconds: Float) -> Void {
    if this.m_schemaVersion > StreetRaceSaveVersion() {
      return;
    }
    this.m_schemaVersion = StreetRaceSaveVersion();
    const id = StringToName(NcRaceGetTrackId(trackIdx));
    let i = 0;
    while i < ArraySize(this.m_personalBests) {
      if this.m_personalBests[i].track == id {
        this.m_personalBests[i] = StreetRaceBest(id, seconds);
        return;
      }
      i += 1;
    }
    ArrayPush(this.m_personalBests, StreetRaceBest(id, seconds));
  }

  protected cb func OnAction(action: ListenerAction, consumer: ListenerActionConsumer) -> Bool {
    const name = ListenerAction.GetName(action);
    const abort = name == n"QuestExit" && this.IsRaceActive();
    const game = this.GetGameInstance();
    if !ListenerAction.IsButtonJustPressed(action)
      || !GameInstance.IsValid(game)
      || !IsDefined(this.m_inputPlayer)
      || this.IsInMenu(game)
      || !abort
        && (name
          != n"Exit"
          || !this.HasStartPrompt()
          || this.FindStartTrack(game, this.m_inputPlayer) != this.m_promptTrackIdx) {
      return false;
    }
    ListenerActionConsumer.Consume(consumer);
    ListenerActionConsumer.DontSendReleaseEvent(consumer);
    let request = new StreetRaceInputRequest();
    request.abort = abort;
    request.generation = this.m_generation;
    this.QueueRequest(request);
    return true;
  }

  private final func OnStreetRaceInputRequest(request: ref<StreetRaceInputRequest>) -> Void {
    if request.generation != this.m_generation || !IsDefined(this.m_inputPlayer) {
      return;
    }
    const game = this.GetGameInstance();
    let player = this.m_inputPlayer;
    if request.abort {
      if NcRaceAbort("Aborted by driver.") {
        this.HandleRaceAborted(game, player, false);
      }
      return;
    }
    const trackIdx = this.FindStartTrack(game, player);
    let vehicle: wref<VehicleObject>;
    if trackIdx
      >= 0
      && trackIdx == this.m_promptTrackIdx
      && VehicleComponent.GetVehicle(game, player, vehicle) {
      let wheeled = vehicle as WheeledObject;
      if IsDefined(wheeled) {
        this.StartRaceOnTrack(game, player, wheeled, trackIdx);
      }
    }
  }

  private const final func IsInMenu(game: GameInstance) -> Bool {
    let ui = GameInstance.GetBlackboardSystem(game).Get(GetAllBlackboardDefs().UI_System);
    return IsDefined(ui) && ui.GetBool(GetAllBlackboardDefs().UI_System.IsInMenu);
  }

  private const final func FindStartTrack(game: GameInstance, player: ref<PlayerPuppet>) -> Int32 {
    if NcRaceGetPhase()
      != 0
      || this.HasBannerVisible()
      || !NeonAscendancy_IsSanitizerEnabled(game)
      || player.IsInCombat()
      || this.IsInMenu(game)
      || !VehicleComponent.IsDriver(game, player) {
      return -1;
    }
    let vehicle: wref<VehicleObject>;
    if !VehicleComponent.GetVehicle(game, player, vehicle)
      || !IsDefined((vehicle as WheeledObject)) {
      return -1;
    }
    const position = vehicle.GetWorldPosition();
    return NcRaceFindNearestStart(position.X, position.Y, position.Z);
  }

  private final func StartRaceOnTrack(
    game: GameInstance,
    player: ref<PlayerPuppet>,
    playerVeh: ref<WheeledObject>,
    trackIdx: Int32
  ) -> Bool {
    let transactions = GameInstance.GetTransactionSystem(game);
    if !IsDefined(transactions) {
      return false;
    }
    const wallet = NeonAscendancy_PlayerEddies(player);
    const fee = NcRaceStart(trackIdx, wallet);
    if fee <= 0 {
      const err = NcRaceGetStartError();
      NeonAscendancy_ShowHudNotice(game, StrLen(err) > 0 ? err : "Cannot enter street race.", true);
      GameInstance.GetAudioSystem(game).Play(n"ui_hacking_access_denied");
      return false;
    }

    this.DespawnAllRivals(game);
    this.m_despawnDelaySec = 0.0;
    this.m_bannerRemainingSec = 0.0;
    NcRaceRestoreBestTime(trackIdx, this.GetSavedBestTime(trackIdx));
    transactions.RemoveItem(player, MarketSystem.Money(), fee);
    NeonAscendancy_AnchorWalletChange(game);

    this.m_promptTrackIdx = -1;
    this.ClearStartPins(game);
    this.ShowAbortHint(game);
    this.m_raceVehicle = playerVeh;
    playerVeh.ForceBrakesUntilStoppedOrFor(0.35);

    GameObject.PlaySoundEvent(player, n"ui_menu_onpress");
    this.SpawnRivalGrid(game);
    this.SyncCheckpointMappin(game);
    NcLogInfo(
      s"StreetRacing.Start: track=\(NcRaceGetActiveTrackName()) fee=\(fee) rivals=\(NcRaceGetRivalCount())"
    );

    // Switch immediately to high-frequency race tick.
    this.m_generation += 1;
    this.m_tickerRunning = false;
    this.m_lastTickSec = EngineTime.ToFloat(GameInstance.GetSimTime(game));
    this.ScheduleTick(0.1);
    return true;
  }

  // =========================================================================
  // Main Tick Loop
  // =========================================================================
  private final func OnStreetRaceTickRequest(request: ref<StreetRaceTickRequest>) -> Void {
    if request.generation != this.m_generation {
      return;
    }
    this.m_tickerRunning = false;
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject() as PlayerPuppet;
    if !IsDefined(player) {
      this.ScheduleTick(0.5);
      return;
    }

    const now = EngineTime.ToFloat(GameInstance.GetSimTime(game));
    const dt = MaxF(0.0, now - this.m_lastTickSec);
    this.m_lastTickSec = now;

    // Tick post-race banner & deferred rival cleanup timer.
    if this.m_bannerRemainingSec > 0.0 {
      this.m_bannerRemainingSec = MaxF(0.0, this.m_bannerRemainingSec - dt);
    }
    if this.m_despawnDelaySec > 0.0 {
      this.m_despawnDelaySec -= dt;
      if this.m_despawnDelaySec <= 0.0 {
        this.m_despawnDelaySec = 0.0;
        this.DespawnAllRivals(game);
      }
    }

    const phase = NcRaceGetPhase();
    if phase == 0 {
      this.TickIdle(game, player);
      this
        .ScheduleTick(
          this.m_bannerRemainingSec > 0.0 || this.m_despawnDelaySec > 0.0 ? 0.2 : 0.5
        );
      return;
    }

    if phase == 1 || phase == 2 || phase == 3 {
      if player.IsDead() && NcRaceAbort("Driver incapacitated.") {
        this.HandleRaceAborted(game, player, false);
      } else if dt > 0.0 {
        this.TickActiveRace(game, player, phase, dt);
      }
      this.ScheduleTick(0.1);
      return;
    }

    // Finished (4) or Aborted (5): reset native phase to Idle once handled.
    NcRaceResetToIdle();
    this.ScheduleTick(0.25);
  }

  private final func TickIdle(game: GameInstance, player: ref<PlayerPuppet>) -> Void {
    if NeonAscendancy_IsSanitizerEnabled(game) {
      this.EnsureStartPins(game);
    } else {
      this.ClearStartPins(game);
    }
    this.m_promptTrackIdx = this.FindStartTrack(game, player);
  }

  private final func TickActiveRace(game: GameInstance, player: ref<PlayerPuppet>, phase: Int32, dt: Float) -> Void {
    this.ResolveAndSyncRivals(game, player, phase, dt);

    let vehicle: wref<VehicleObject>;
    const inVehicle = IsDefined(this.m_raceVehicle)
      && VehicleComponent.GetVehicle(game, player, vehicle)
      && vehicle == this.m_raceVehicle
      && VehicleComponent.IsDriver(game, player);
    if phase != 3 && inVehicle {
      this.m_raceVehicle.ForceBrakesUntilStoppedOrFor(0.35);
    }

    const position = inVehicle ? this.m_raceVehicle.GetWorldPosition() : player.GetWorldPosition();
    const events = NcRaceStep(dt, position.X, position.Y, position.Z, inVehicle);

    // bit 1 (2u): countdown_beep (3..2..1)
    if (events & 2u) != 0u {
      GameObject.PlaySoundEvent(player, n"sq024_race_countdown");
    }

    // bit 2 (4u): race_started (GO!)
    if (events & 4u) != 0u {
      if IsDefined(this.m_raceVehicle) {
        this.m_raceVehicle.ForceBrakesUntilStoppedOrFor(0.0);
        this.m_raceVehicle.PhysicsWakeUp();
      }
      GameObject.PlaySoundEvent(player, n"ui_hacking_access_granted");
      this.SyncCheckpointMappin(game);
      NcLogInfo(s"StreetRacing.Go: track=\(NcRaceGetActiveTrackName())");
    }

    // bit 3 (8u): player_passed_checkpoint
    if (events & 8u) != 0u {
      GameObject.PlaySoundEvent(player, n"sq024_race_countdown");
      this.SyncCheckpointMappin(game);
    }

    // bit 6 (64u): recovery_requested (off-track > 55 m for 5 s)
    if (events & 64u) != 0u && inVehicle {
      this.RecoverPlayerVehicleToRoute(game, this.m_raceVehicle);
    }

    // bit 4 (16u): player_finished
    if (events & 16u) != 0u {
      this.HandleRaceFinished(game, player);
      return;
    }

    // bit 5 (32u): race_aborted (e.g. out of vehicle > 15 s)
    if (events & 32u) != 0u {
      this.HandleRaceAborted(game, player, (events & 128u) != 0u);
      return;
    }

    // 4. Drive or hold rival vehicles according to current phase.
    const newPhase = NcRaceGetPhase();
    if newPhase == 1 || newPhase == 2 {
      this.HoldAllRivalsAtGrid();
    } else if newPhase == 3 {
      this.DriveAllRivals(dt);
    }
  }

  // =========================================================================
  // Rival Spawning, Mounting, Grid Hold & Corner-Safe Autonomous Driving
  // =========================================================================
  private final func SpawnRivalGrid(game: GameInstance) -> Void {
    ArrayClear(this.m_rivals);
    const count = NcRaceGetRivalCount();
    let ri = 0;
    while ri < count {
      let rs = new NeonAscendancy_RaceRivalEntity();
      rs.m_rivalIndex = ri;
      rs.m_vehRecord = NcRaceGetRivalVehicleRecord(ri);
      rs.m_drvRecord = NcRaceGetRivalDriverRecord(ri);
      const rawPos = NcRaceGetRivalGridPos(ri);
      rs.m_spawnYaw = NcRaceGetRivalGridYaw(ri);
      rs.m_spawnPos = this.SnapPointToStaticGround(game, rawPos);
      if StrLen(rs.m_vehRecord) > 0 {
        rs.m_vehEntityId = NcSpawnVehicle(
          rs.m_vehRecord,
          rs.m_spawnPos.X,
          rs.m_spawnPos.Y,
          rs.m_spawnPos.Z + 0.3,
          rs.m_spawnYaw
        );
      }
      if StrLen(rs.m_drvRecord) > 0 {
        rs.m_drvEntityId = NcSpawnCharacter(
          rs.m_drvRecord,
          rs.m_spawnPos.X - 2.0,
          rs.m_spawnPos.Y,
          rs.m_spawnPos.Z + 0.15,
          rs.m_spawnYaw
        );
      }
      ArrayPush(this.m_rivals, rs);
      ri += 1;
    }
  }

  private final func ResolveAndSyncRivals(game: GameInstance, player: ref<PlayerPuppet>, phase: Int32, dt: Float) -> Void {
    let paa = player.GetAttitudeAgent();
    for rs in this.m_rivals {
      if !IsDefined(rs) {
        continue;
      }
      if !IsDefined(rs.m_vehicle) && EntityID.IsDefined(rs.m_vehEntityId) {
        let veh = GameInstance.FindEntityByID(game, rs.m_vehEntityId) as VehicleObject;
        if IsDefined(veh) {
          rs.m_vehicle = veh;
          veh.TurnVehicleOn(true);
          veh.TurnEngineOn(true);
          veh.PhysicsWakeUp();
          this.LockRivalDoors(game, rs);
        }
      }
      if !IsDefined(rs.m_driver) && EntityID.IsDefined(rs.m_drvEntityId) {
        let drv = GameInstance.FindEntityByID(game, rs.m_drvEntityId) as GameObject;
        if IsDefined(drv) {
          rs.m_driver = drv;
        }
      }
      if IsDefined(rs.m_driver) && !rs.m_driverConfigured {
        rs.m_driverConfigured = true;
        if IsDefined(paa) {
          let aa = rs.m_driver.GetAttitudeAgent();
          if IsDefined(aa) {
            aa.SetAttitudeTowards(paa, EAIAttitude.AIA_Neutral);
          }
        }
      }
      let puppet = rs.m_driver as ScriptedPuppet;
      const destroyed = IsDefined(rs.m_vehicle) && rs.m_vehicle.IsDestroyed();
      const driverLost = IsDefined(puppet) && (puppet.IsDead() || puppet.IsIncapacitated());
      rs.m_ready = false;
      if IsDefined(rs.m_vehicle) && IsDefined(puppet) && !destroyed && !driverLost {
        rs.m_ready = VehicleComponent
          .IsMountedToProvidedVehicle(game, puppet.GetEntityID(), rs.m_vehicle)
          && VehicleComponent.IsDriver(game, puppet);
        rs.m_mountRetrySec -= dt;
        if !rs.m_ready && phase != 3 && rs.m_mountRetrySec <= 0.0 {
          this
            .MountActorToVehicle(game, rs.m_vehicle, puppet, n"seat_front_left", true);
          rs.m_mountRetrySec = 0.5;
        }
      }
      if phase == 3 && !rs.m_ready {
        rs.m_retired = true;
      }
      const pos = IsDefined(rs.m_vehicle) ? rs.m_vehicle.GetWorldPosition() : rs.m_spawnPos;
      NcRaceUpdateRival(
        rs.m_rivalIndex,
        pos.X,
        pos.Y,
        pos.Z,
        rs.m_ready,
        !destroyed && !driverLost && !rs.m_retired
      );
    }
  }

  private final func HoldAllRivalsAtGrid() -> Void {
    for rs in this.m_rivals {
      if !IsDefined(rs) || !IsDefined(rs.m_vehicle) {
        continue;
      }
      let wheeled = rs.m_vehicle as WheeledObject;
      if IsDefined(wheeled) {
        wheeled.ForceBrakesUntilStoppedOrFor(0.5);
        wheeled.TurnEngineOn(true);
      }
    }
  }

  private final func DriveAllRivals(dt: Float) -> Void {
    for rs in this.m_rivals {
      if !IsDefined(rs) || !IsDefined(rs.m_vehicle) {
        continue;
      }
      if rs.m_retired || !rs.m_ready || NcRaceGetRivalFinished(rs.m_rivalIndex) {
        this.StopRivalVehicle(rs, false);
        continue;
      }
      this.DriveRivalAlongLookahead(rs, dt);
    }
  }

  private final func DriveRivalAlongLookahead(rs: ref<NeonAscendancy_RaceRivalEntity>, dt: Float) -> Void {
    let wheeled = rs.m_vehicle as WheeledObject;
    if !IsDefined(wheeled) {
      return;
    }
    let ai = wheeled.GetAIComponent();
    if rs.m_retryCooldownSec > 0.0 {
      rs.m_retryCooldownSec = MaxF(0.0, rs.m_retryCooldownSec - dt);
    }

    const ri = rs.m_rivalIndex;
    const targetVec = NcRaceGetRivalLookaheadPos(ri);
    const maxSpd = NcRaceGetRivalLookaheadSpeed(ri);
    const minSpd = MaxF(0.0, NcRaceGetRivalLookaheadMinSpeed(ri));
    const clearTraffic = NcRaceGetRivalClearTraffic(ri);

    // Re-issue cleanly if previous autonomous command completed or stopped early.
    if rs.m_driveStarted && IsDefined(ai) && IsDefined(rs.m_activeDriveCmd) {
      const cmdState = ai.GetCommandState(rs.m_activeDriveCmd);
      if NotEquals(cmdState, AICommandState.Enqueued)
        && NotEquals(cmdState, AICommandState.Executing) {
        if Equals(cmdState, AICommandState.Success) || rs.m_retryCooldownSec <= 0.0 {
          rs.m_driveStarted = false;
          rs.m_activeDriveCmd = null;
          rs.m_retryCooldownSec = 1.5;
        } else {
          return;
        }
      }
    }

    // Gentle anti-stall nudge if a rival wedges on traffic or a curb for > 3.0 s.
    let forcedStart = -1.0;
    if rs.m_driveStarted {
      const curPos = wheeled.GetWorldPosition();
      const curSpd = AbsF(wheeled.GetCurrentSpeed());
      if !rs.m_hasStallAnchor {
        rs.m_stallAnchorPos = curPos;
        rs.m_hasStallAnchor = true;
      }
      if curSpd >= 2.5 || Vector4.Distance2D(curPos, rs.m_stallAnchorPos) >= 3.5 {
        rs.m_stallSec = 0.0;
        rs.m_stallAnchorPos = curPos;
      } else {
        rs.m_stallSec += dt;
        if rs.m_stallSec >= 3.0 {
          rs.m_stallSec = 0.0;
          if IsDefined(ai) {
            ai
              .CancelOrInterruptCommand(n"AIVehicleDriveToPointAutonomousCommand", false, true);
          }
          rs.m_driveStarted = false;
          rs.m_activeDriveCmd = null;
          forcedStart = 3.0;
        }
      }
    }

    if !rs.m_driveStarted {
      wheeled.ForceBrakesUntilStoppedOrFor(0.0);
      wheeled.TurnVehicleOn(true);
      wheeled.TurnEngineOn(true);
      wheeled.PhysicsWakeUp();
      let drvReady = new AIEvent();
      drvReady.name = n"DriverReady";
      wheeled.QueueEvent(drvReady);

      let cmd = new AIVehicleDriveToPointAutonomousCommand();
      cmd.needDriver = false;
      cmd.useKinematic = false;
      cmd.targetPosition = Vector3(targetVec.X, targetVec.Y, targetVec.Z);
      cmd.maxSpeed = maxSpd;
      cmd.minSpeed = minSpd;
      cmd.minimumDistanceToTarget = 2.0;
      cmd.clearTrafficOnPath = clearTraffic;
      cmd.forcedStartSpeed = MaxF(0.0, forcedStart);
      cmd.driveDownTheRoadIndefinitely = false;

      let sent = false;
      if IsDefined(ai) {
        sent = ai.SendCommand(cmd);
        ai.ForceTickNextFrame();
      }
      if !sent {
        let evt = new AICommandEvent();
        evt.command = cmd;
        wheeled.QueueEvent(evt);
      }
      rs.m_activeDriveCmd = cmd;
      rs.m_driveStarted = true;
      rs.m_driveStopped = false;
      rs.m_hasDriveTarget = true;
      rs.m_lastDriveTarget = targetVec;
      rs.m_lastDriveSpeed = maxSpd;
      rs.m_lastDriveMinSpeed = minSpd;
      rs.m_lastClearTraffic = clearTraffic;
      rs.m_stallAnchorPos = wheeled.GetWorldPosition();
      rs.m_hasStallAnchor = true;
      return;
    }

    if !rs.m_hasDriveTarget
      || Vector4.Distance(targetVec, rs.m_lastDriveTarget) > 5.0
      || AbsF(maxSpd - rs.m_lastDriveSpeed) > 1.5
      || AbsF(minSpd - rs.m_lastDriveMinSpeed) > 1.5
      || NotEquals(clearTraffic, rs.m_lastClearTraffic) {
      if IsDefined(ai) {
        let upd = new DriveToPointAutonomousUpdate();
        upd.targetPosition = targetVec;
        upd.maxSpeed = maxSpd;
        upd.minSpeed = (minSpd > 0.0 ? minSpd : rs.m_lastDriveMinSpeed > 0.5 ? 0.1 : 0.0);
        upd.minimumDistanceToTarget = 2.0;
        upd.clearTrafficOnPath = clearTraffic;
        upd.driveDownTheRoadIndefinitely = false;
        ai.SetDriveToPointAutonomousUpdate(upd);
      }
      rs.m_hasDriveTarget = true;
      rs.m_lastDriveTarget = targetVec;
      rs.m_lastDriveSpeed = maxSpd;
      rs.m_lastDriveMinSpeed = minSpd;
      rs.m_lastClearTraffic = clearTraffic;
    }
  }

  private final func StopRivalVehicle(rs: ref<NeonAscendancy_RaceRivalEntity>, turnOffEngine: Bool) -> Void {
    if !IsDefined(rs) || !IsDefined(rs.m_vehicle) {
      return;
    }
    if !rs.m_driveStopped {
      let wheeled = rs.m_vehicle as WheeledObject;
      if IsDefined(wheeled) {
        let ai = wheeled.GetAIComponent();
        if IsDefined(ai) {
          ai
            .CancelOrInterruptCommand(n"AIVehicleDriveToPointAutonomousCommand", false, true);
        }
        wheeled.ForceBrakesUntilStoppedOrFor(3.0);
      }
      rs.m_driveStopped = true;
      rs.m_driveStarted = false;
      rs.m_activeDriveCmd = null;
    }
    if turnOffEngine {
      rs.m_vehicle.TurnEngineOn(false);
    }
  }

  private final func DespawnAllRivals(game: GameInstance) -> Void {
    for rs in this.m_rivals {
      if !IsDefined(rs) {
        continue;
      }
      if EntityID.IsDefined(rs.m_drvEntityId) {
        if GameInstance.IsValid(game) && IsDefined(rs.m_driver) {
          this.ForceInstantUnmount(game, rs.m_driver);
        }
        NcDespawnCharacter(rs.m_drvEntityId);
      }
      if EntityID.IsDefined(rs.m_vehEntityId) {
        NcDespawnVehicle(rs.m_vehEntityId);
      }
    }
    ArrayClear(this.m_rivals);
  }

  // =========================================================================
  // Finish / Abort Settlement & Off-Track Recovery
  // =========================================================================
  private final func HandleRaceFinished(game: GameInstance, player: ref<PlayerPuppet>) -> Void {
    this.ReleasePlayerBrakes();
    this.ClearAbortHint(game);
    this.ClearCheckpointMappin(game);

    const place = NcRaceGetFinishPlace();
    const total = NcRaceGetTotalRacers();
    let payout = 0;
    let sc = 0;
    const trackName = NcRaceGetActiveTrackName();

    // Credit tiered prize eddies directly to V's real wallet & anchor save.
    payout = this.CreditWallet(game, player, NcRaceGetFinishPayout());

    // Credit Street Cred XP directly via PlayerDevelopmentSystem.
    if NcRaceGetFinishStreetCred() > 0 {
      let dev = PlayerDevelopmentSystem.GetData(player);
      if IsDefined(dev) {
        sc = NcRaceGetFinishStreetCred();
        dev
          .AddExperience(
            sc,
            gamedataProficiencyType.StreetCred,
            telemetryLevelGainReason.Gameplay
          );
      }
    }

    GameObject
      .PlaySoundEvent(player, place <= 3 ? n"ui_hacking_access_granted" : n"ui_menu_onpress");

    this.m_bannerIsFinish = true;
    this.m_bannerTrackName = trackName;
    this.m_bannerPlace = place;
    this.m_bannerTotalRacers = total;
    this.m_bannerPayout = payout;
    this.m_bannerStreetCred = sc;
    this.m_bannerNewBest = NcRaceGetFinishIsNewBest();
    if this.m_bannerNewBest {
      this.SaveBestTime(NcRaceGetActiveTrackIndex(), NcRaceGetElapsedSec());
    }
    this.m_bannerTimeStr = NcRaceGetFinishTimeFormatted();
    this.m_bannerBestStr = NcRaceGetFinishBestFormatted();
    this.m_bannerAbortReason = "";
    this.m_bannerRemainingSec = 8.0;

    for rs in this.m_rivals {
      this.StopRivalVehicle(rs, true);
    }
    this.m_despawnDelaySec = 6.0;

    NcLogInfo(
      s"StreetRacing.Finish: track=\(trackName) place=\(place)/\(total) time=\(this.m_bannerTimeStr) payout=\(payout) sc=\(sc) newPB=\(this.m_bannerNewBest)"
    );
    NcRaceResetToIdle();
  }

  private final func HandleRaceAborted(game: GameInstance, player: ref<PlayerPuppet>, gridFailed: Bool) -> Void {
    this.ReleasePlayerBrakes();
    this.ClearAbortHint(game);
    this.ClearCheckpointMappin(game);
    if IsDefined(player) {
      GameObject.PlaySoundEvent(player, n"ui_hacking_access_denied");
    }

    this.m_bannerIsFinish = false;
    this.m_bannerTrackName = NcRaceGetActiveTrackName();
    this.m_bannerPlace = 0;
    this.m_bannerTotalRacers = NcRaceGetTotalRacers();
    this.m_bannerPayout = (gridFailed ? this
      .CreditWallet(game, player, NcRaceGetTrackEntryFee(NcRaceGetActiveTrackIndex())) : 0);
    this.m_bannerStreetCred = 0;
    this.m_bannerNewBest = false;
    this.m_bannerTimeStr = NcRaceGetFinishTimeFormatted();
    this.m_bannerBestStr = "";
    this.m_bannerAbortReason = NcRaceGetAbortReason();
    this.m_bannerRemainingSec = 6.0;

    this.DespawnAllRivals(game);
    this.m_despawnDelaySec = 0.0;
    NcLogInfo(s"StreetRacing.Abort: reason=\(this.m_bannerAbortReason)");
    NcRaceResetToIdle();
  }

  private final func CreditWallet(game: GameInstance, player: ref<PlayerPuppet>, amount: Int32) -> Int32 {
    let transactions = GameInstance.GetTransactionSystem(game);
    if amount <= 0 || !IsDefined(player) || !IsDefined(transactions) {
      return 0;
    }
    transactions.GiveItem(player, MarketSystem.Money(), amount);
    NeonAscendancy_AnchorWalletChange(game);
    return amount;
  }

  private final func RecoverPlayerVehicleToRoute(game: GameInstance, veh: ref<VehicleObject>) -> Void {
    const rawPos = NcRaceGetRecoveryPos();
    if rawPos.W <= 0.0 {
      return;
    }
    const groundPos = this.SnapPointToStaticGround(game, rawPos);
    let rotation: EulerAngles;
    rotation.Yaw = NcRaceGetRecoveryYaw();
    const targetPos = Vector4(groundPos.X, groundPos.Y, groundPos.Z + 0.45, 1.0);
    GameInstance
      .GetTeleportationFacility(game)
      .Teleport(veh, targetPos, rotation);
    NcRaceResetPlayerSample();
    veh.PhysicsWakeUp();
    NeonAscendancy_ShowHudNotice(game, "RECOVERED TO RACE ROUTE");
  }

  // =========================================================================
  // Mappins, Input Hints, Restrictions & Vehicle Helpers
  // =========================================================================
  private final func EnsureStartPins(game: GameInstance) -> Void {
    if this.m_startPinsVisible {
      return;
    }
    let ms = GameInstance.GetMappinSystem(game);
    if !IsDefined(ms) {
      return;
    }
    const count = NcRaceGetTrackCount();
    let i = 0;
    while i < count {
      const pos = NcRaceGetTrackStartPos(i);
      if pos.W > 0.0 {
        let data: MappinData;
        data.mappinType = t"Mappins.QuestStaticMappinDefinition";
        data.variant = gamedataMappinVariant.CustomPositionVariant;
        data.active = true;
        data.visibleThroughWalls = false;
        data.debugCaption = s"STREET RACE: \(NcRaceGetTrackName(i))";
        const id = ms.RegisterMappin(data, pos);
        if id.value != 0ul {
          ms.SetMappinActive(id, true);
          ArrayPush(this.m_startPins, id);
        }
      }
      i += 1;
    }
    this.m_startPinsVisible = ArraySize(this.m_startPins) > 0;
  }

  private final func ClearStartPins(game: GameInstance) -> Void {
    if !this.m_startPinsVisible && ArraySize(this.m_startPins) == 0 {
      return;
    }
    if GameInstance.IsValid(game) {
      let ms = GameInstance.GetMappinSystem(game);
      if IsDefined(ms) {
        for id in this.m_startPins {
          if id.value != 0ul {
            ms.UnregisterMappin(id);
          }
        }
      }
    }
    ArrayClear(this.m_startPins);
    this.m_startPinsVisible = false;
  }

  private final func SyncCheckpointMappin(game: GameInstance) -> Void {
    let ms = GameInstance.GetMappinSystem(game);
    if !IsDefined(ms) {
      return;
    }
    const cpIdx = NcRaceGetPlayerCheckpoint();
    const total = NcRaceGetTotalCheckpoints();
    if cpIdx < 0 || cpIdx >= total {
      this.ClearCheckpointMappin(game);
      return;
    }
    if this.m_hasCheckpointPin && this.m_checkpointPinIdx == cpIdx {
      return;
    }
    const cpPos = NcRaceGetActiveCheckpointPos();
    const pos = Vector4(cpPos.X, cpPos.Y, cpPos.Z + 1.5, 1.0);
    const isFinish = cpIdx == total - 1;
    if this.m_hasCheckpointPin {
      ms.SetMappinPosition(this.m_checkpointPinId, pos);
      ms
        .SetMappinDebugCaption(
          this.m_checkpointPinId,
          isFinish ? "RACE FINISH" : s"CHECKPOINT \(cpIdx + 1)/\(total)"
        );
      ms.SetMappinActive(this.m_checkpointPinId, true);
    } else {
      let data: MappinData;
      data.mappinType = t"Mappins.QuestStaticMappinDefinition";
      data.variant = gamedataMappinVariant.CustomPositionVariant;
      data.active = true;
      data.visibleThroughWalls = true;
      data.debugCaption = (isFinish ? "RACE FINISH" : s"CHECKPOINT \(cpIdx + 1)/\(total)");
      this.m_checkpointPinId = ms.RegisterMappin(data, pos);
      ms.SetMappinActive(this.m_checkpointPinId, true);
      this.m_hasCheckpointPin = this.m_checkpointPinId.value != 0ul;
    }
    this.m_checkpointPinIdx = cpIdx;
  }

  private final func ClearCheckpointMappin(game: GameInstance) -> Void {
    if !this.m_hasCheckpointPin {
      return;
    }
    if GameInstance.IsValid(game) {
      let ms = GameInstance.GetMappinSystem(game);
      if IsDefined(ms) {
        ms.UnregisterMappin(this.m_checkpointPinId);
      }
    }
    this.m_hasCheckpointPin = false;
    this.m_checkpointPinIdx = -1;
  }

  private final func ShowAbortHint(game: GameInstance) -> Void {
    if !GameInstance.IsValid(game) {
      return;
    }
    let data: InputHintData;
    data.action = n"QuestExit";
    data.source = n"NA_StreetRaceAbort";
    data.sortingPriority = 2;
    data.holdIndicationType = inkInputHintHoldIndicationType.Press;
    data.localizedLabel = "Abort Street Race";
    let evt = new UpdateInputHintEvent();
    evt.data = data;
    evt.show = true;
    evt.targetHintContainer = n"GameplayInputHelper";
    GameInstance.GetUISystem(game).QueueEvent(evt);
    this.m_abortHintVisible = true;
  }

  private final func ClearAbortHint(game: GameInstance) -> Void {
    if !this.m_abortHintVisible {
      return;
    }
    if GameInstance.IsValid(game) {
      let evt = new DeleteInputHintBySourceEvent();
      evt.source = n"NA_StreetRaceAbort";
      evt.targetHintContainer = n"GameplayInputHelper";
      GameInstance.GetUISystem(game).QueueEvent(evt);
    }
    this.m_abortHintVisible = false;
  }

  private final func ReleasePlayerBrakes() -> Void {
    if IsDefined(this.m_raceVehicle) {
      this.m_raceVehicle.ForceBrakesUntilStoppedOrFor(0.0);
    }
    this.m_raceVehicle = null;
  }

  private final func SnapPointToStaticGround(game: GameInstance, pt: Vector4) -> Vector4 {
    let sq = GameInstance.GetSpatialQueriesSystem(game);
    if !IsDefined(sq) {
      return pt;
    }
    let hit: TraceResult;
    const gStart = Vector4(pt.X, pt.Y, pt.Z + 3.5, 1.0);
    const gEnd = Vector4(pt.X, pt.Y, pt.Z - 6.0, 1.0);
    if sq.SyncRaycastByCollisionGroup(gStart, gEnd, n"Static", hit, true, false) {
      const hp = hit.position;
      return Vector4(pt.X, pt.Y, hp.Z, 1.0);
    }
    return pt;
  }

  private final func LockRivalDoors(game: GameInstance, rs: ref<NeonAscendancy_RaceRivalEntity>) -> Void {
    if rs.m_doorsLocked || !IsDefined(rs.m_vehicle) {
      return;
    }
    let vps = rs.m_vehicle.GetVehiclePS();
    if !IsDefined(vps) {
      return;
    }
    this.DisableDoor(game, vps, EVehicleDoor.seat_front_left);
    this.DisableDoor(game, vps, EVehicleDoor.seat_front_right);
    this.DisableDoor(game, vps, EVehicleDoor.seat_back_left);
    this.DisableDoor(game, vps, EVehicleDoor.seat_back_right);
    rs.m_doorsLocked = true;
  }

  private final func DisableDoor(game: GameInstance, vps: ref<VehicleComponentPS>, door: EVehicleDoor) -> Void {
    vps
      .SetDoorInteractionState(door, VehicleDoorInteractionState.Disabled, "NA_Race");
    let qEvt = new VehicleQuestChangeDoorStateEvent();
    qEvt.door = door;
    qEvt.newState = EQuestVehicleDoorState.DisableInteraction;
    GameInstance
      .GetPersistencySystem(game)
      .QueuePSEvent(vps.GetID(), vps.GetClassName(), qEvt);
  }

  private final func MountActorToVehicle(
    game: GameInstance,
    vehicle: ref<VehicleObject>,
    actor: ref<GameObject>,
    slotName: CName,
    instant: Bool
  ) -> Void {
    let req = new MountingRequest();
    let info: MountingInfo;
    info.parentId = vehicle.GetEntityID();
    info.childId = actor.GetEntityID();
    info.slotId.id = slotName;
    let data = new MountEventData();
    data.slotName = slotName;
    data.mountParentEntityId = vehicle.GetEntityID();
    data.isInstant = instant;
    data.ignoreHLS = true;
    let opts = new MountEventOptions();
    opts.alive = true;
    opts.occupiedByNonFriendly = false;
    data.mountEventOptions = opts;
    req.lowLevelMountingInfo = info;
    req.preservePositionAfterMounting = false;
    req.mountData = data;
    GameInstance.GetMountingFacility(game).Mount(req);
  }

  private final func ForceInstantUnmount(game: GameInstance, actor: ref<GameObject>) -> Void {
    if !IsDefined(actor) || !VehicleComponent.IsMountedToVehicle(game, actor) {
      return;
    }
    let mf = GameInstance.GetMountingFacility(game);
    if !IsDefined(mf) {
      return;
    }
    let emptySlot: MountingSlotId;
    const info = mf.GetMountingInfoSingleWithObjects(actor, null, emptySlot);
    let req = new UnmountingRequest();
    req.lowLevelMountingInfo = info;
    let data = new MountEventData();
    data.isInstant = true;
    data.ignoreHLS = true;
    req.mountData = data;
    mf.Unmount(req);
  }
}

public func NeonAscendancy_StreetRacing(game: GameInstance) -> ref<NeonAscendancy_StreetRacingSystem> {
  if !GameInstance.IsValid(game) {
    return null;
  }
  return GameInstance
    .GetScriptableSystemsContainer(game)
    .Get(n"NeonAscendancy.Gameplay.NeonAscendancy_StreetRacingSystem") as NeonAscendancy_StreetRacingSystem;
}

// The entry action shares the vehicle exit key. Keep a held press from
// triggering the vanilla exit transition while the grid is being staged.
@wrapMethod(DefaultTransition)
protected const final func IsExitVehicleBlocked(const scriptInterface: ref<StateGameScriptInterface>) -> Bool {
  if wrappedMethod(scriptInterface) {
    return true;
  }
  let racing = NeonAscendancy_StreetRacing(scriptInterface.GetGame());
  return IsDefined(racing)
    && racing
      .IsHoldingStart(scriptInterface.executionOwner, scriptInterface.owner);
}
