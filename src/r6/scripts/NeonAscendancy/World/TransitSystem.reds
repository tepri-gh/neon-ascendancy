module NeonAscendancy.World

import NeonAscendancy.Core.*
import NeonAscendancy.Garrison.*
import NeonAscendancy.Sandbox.*

private class NeonAscendancy_TransitTickCallback extends DelayCallback {
  public let m_system: wref<NeonAscendancy_TransitSystem>;

  public func Call() -> Void {
    if IsDefined(this.m_system) {
      this.m_system.OnTransitTick();
    }
  }
}

private class NeonAscendancy_TransitVehicleState {
  public let m_vehIndex: Int32;
  public let m_vehEntityId: EntityID;
  public let m_vehicle: wref<VehicleObject>;
  // 4-seat crew state (0=FL driver, 1=FR passenger/V, 2=BL, 3=BR).
  public let m_seatOccupied: array<Bool>;
  public let m_seatReservedForPlayer: array<Bool>;
  public let m_seatSquadSlots: array<Int32>;
  public let m_seatPowerLevels: array<Int32>;
  public let m_seatEntityIds: array<EntityID>;
  public let m_seatObjs: array<wref<GameObject>>;
  public let m_seatConfigured: array<Bool>;
  public let m_seatMountSent: array<Bool>;
  public let m_seatUnmountSent: array<Bool>;
  public let m_seatUnmountAgeSec: array<Float>;
  public let m_spawnAgeSec: Float;
  public let m_vehRecId: String;
  public let m_spawnPos: Vector4;
  public let m_spawnYaw: Float;
  public let m_vehSpawnLogged: Bool;
  public let m_vehRetryCount: Int32;
  public let m_carReadyToDrive: Bool;
  // 0=unset, 1=all_disabled, 2=front_right_available, 3=unlocked
  public let m_doorsMode: Int32;
  public let m_driveStarted: Bool;
  public let m_driveStopped: Bool;
  public let m_hasDriveTarget: Bool;
  public let m_activeDriveCmd: ref<AIVehicleDriveToPointAutonomousCommand>;
  public let m_driveReissueCount: Int32;
  public let m_driveReissueCooldownSec: Float;
  public let m_driveStallAgeSec: Float;
  public let m_driveEscStage: Int32;
  public let m_joinTrafficWaitSec: Float;
  public let m_driveProgressPos: Vector4;
  public let m_hasDriveProgressPos: Bool;
  public let m_driveCleanTravelSec: Float;
  public let m_driveCleanAnchorPos: Vector4;
  public let m_lastDriveTarget: Vector4;
  public let m_lastDriveSpeed: Float;
  public let m_lastDriveMinSpeed: Float;
  public let m_lastClearTraffic: Bool;
  public let m_lastKnownPos: Vector4;
  public let m_hasLastKnownPos: Bool;
}

private class NeonAscendancy_ActiveTransit {
  public let m_transitId: Int32;
  public let m_kind: Int32;
  public let m_factionId: Int32;
  public let m_originNodeId: Int32;
  public let m_destNodeId: Int32;
  public let m_battleId: Int32;
  public let m_playerInSquad: Bool;
  public let m_qcOnly: Bool;
  // True when a player raid picks V up on a road near V instead of at origin's stop.
  public let m_pickupAtRoad: Bool;
  public let m_pendingAutoMountPlayer: Bool;
  public let m_lastStatus: Int32;
  public let m_initialStartSpeed: Float;
  public let m_vehicles: array<ref<NeonAscendancy_TransitVehicleState>>;
  public let m_hasPickupPin: Bool;
  public let m_pickupPinId: NewMappinID;
  public let m_waitHudShown: Bool;
  public let m_enRouteHudShown: Bool;
  public let m_dismountHudShown: Bool;
  public let m_destStreamed: Bool;
  public let m_diagTimerSec: Float;
}

// Empty vehicles parked curbside after handing off a raid squad to AssaultSystem.
// Kept visible as realistic raid props until the fight ends and V moves off-screen.
private class NeonAscendancy_ParkedConvoyVehicle {
  public let m_entityId: EntityID;
  public let m_vehicle: wref<VehicleObject>;
  public let m_nodeId: Int32;
  public let m_ageSec: Float;
}

// Multi-transit redscript coordinator for the pure C++20 Road-Graph Vehicle
// Transit Ledger & Convoy Director (native/lib/sim/transit.{hpp,cpp}).
// Handles:
//   - Out-of-sight, static-ground-verified spawning along upstream road edges
//   - Ambient abstract road-graph encounter materialization (slid off-screen)
//   - 4-per-car raid convoys with V's dedicated front passenger seat (Car 0 FR)
//   - Smooth per-vehicle road driving (DriveToPointAutonomousUpdate) & curb stops
//   - Staggered animated dismount (AIUnmountCommand) + zero-pop handoff to AssaultSystem
public class NeonAscendancy_TransitSystem extends ScriptableSystem {
  private let m_tickerRunning: Bool;
  private let m_tickDt: Float;
  private let m_transits: array<ref<NeonAscendancy_ActiveTransit>>;
  private let m_parkedProps: array<ref<NeonAscendancy_ParkedConvoyVehicle>>;
  // Player velocity tracking across ticks for forward-biased ambient stream-in.
  private let m_hasLastPlayerPos: Bool;
  private let m_lastPlayerPos: Vector4;
  // E2E QC tracking: Maelstrom 2-car convoy raid (Totentanz -> Abandoned Motel).
  private let m_qcConvoyTransitId: Int32;
  private let m_qcConvoyHandedOff: Bool;
  private let m_qcConvoyFinished: Bool;
  private let m_qcConvoySpawnDistM: Float;
  private let m_qcConvoySpawnHidden: Bool;
  private let m_qcConvoySummary: String;
  // E2E QC tracking: ambient off-screen road encounter.
  private let m_qcAmbientTransitId: Int32;
  private let m_qcAmbientMaterialized: Bool;
  private let m_qcAmbientFinished: Bool;
  private let m_qcAmbientSpawnDistM: Float;
  private let m_qcAmbientMinDistM: Float;
  private let m_qcAmbientSummary: String;
  // Passenger convoy pace HUD prompt tracking & keypress debounce.
  private let m_paceHintVisible: Bool;
  private let m_paceHintTier: Int32;
  private let m_hasPaceChangeTime: Bool;
  private let m_lastPaceChangeSec: Float;
  // Live player raid orders (map assault / AssaultSupport contract) awaiting a convoy.
  private let m_pendingRaidAttempts: Int32;
  private let m_pendingRaidCooldownSec: Float;

  public func OnDetach() -> Void {
    this.m_tickerRunning = false;
    const game = this.GetGameInstance();
    if GameInstance.IsValid(game) {
      this.ClearPaceInputHint(game);
    } else {
      this.m_paceHintVisible = false;
    }
    // World is tearing down; GarrisonSystem.OnDetach calls NcForgetAllCharacters,
    // which releases every dynamic stub (characters and vehicles) without engine
    // calls. Cancel active transits in the C++ ledger only and drop local state.
    for at in this.m_transits {
      if IsDefined(at) && at.m_transitId > 0 {
        NcTransitCancel(at.m_transitId);
      }
    }
    ArrayClear(this.m_transits);
    ArrayClear(this.m_parkedProps);
    this.ResetQcState();
  }

  public final func EnsureTickerRunning() -> Void {
    if this.m_tickerRunning {
      return;
    }
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || !NeonAscendancy_IsSanitizerEnabled(game) {
      return;
    }
    this.ScheduleNextTick();
  }

  // Backward-compatible accessors reporting the primary (first) active transit.
  public const final func GetActiveTransitId() -> Int32 {
    if ArraySize(this.m_transits) == 0 || !IsDefined(this.m_transits[0]) {
      return 0;
    }
    return this.m_transits[0].m_transitId;
  }

  public const final func GetActiveStatusName() -> String {
    const tid = this.GetActiveTransitId();
    if tid <= 0 {
      return "None";
    }
    return NcTransitGetStatusName(tid);
  }

  public const final func GetActiveKindName() -> String {
    const tid = this.GetActiveTransitId();
    if tid <= 0 {
      return "None";
    }
    return NcTransitGetKindName(tid);
  }

  public const final func GetActiveProgressPct() -> Int32 {
    const tid = this.GetActiveTransitId();
    if tid <= 0 {
      return 0;
    }
    return NcTransitGetProgressPct(tid);
  }

  public const final func GetActiveVehicleCount() -> Int32 {
    const tid = this.GetActiveTransitId();
    if tid <= 0 {
      return 0;
    }
    return NcTransitGetVehicleCount(tid);
  }

  // Schedules a transit starting from the road nearest V to destNodeId,
  // materializes it immediately, and optionally mounts V as front passenger.
  public final func LaunchFromPlayerToNode(
    kind: Int32,
    factionId: Int32,
    vehiclesTier: Int32,
    destNodeId: Int32,
    vehicleCount: Int32,
    mountPlayerAsPassenger: Bool
  ) -> Int32 {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return 0;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    if !IsDefined(player) {
      return 0;
    }
    NcFactionSetVehiclesTier(factionId, vehiclesTier);
    const pPos = player.GetWorldPosition();
    const tid = NcTransitScheduleFromPointToNode(kind, factionId, pPos.X, pPos.Y, pPos.Z, destNodeId, vehicleCount, 50);
    if tid <= 0 {
      return 0;
    }
    if !this
      .MaterializeTransit(game, tid, false, -1.0, mountPlayerAsPassenger, false, false) {
      NcTransitCancel(tid);
      return 0;
    }
    this.EnsureTickerRunning();
    return tid;
  }

  // Schedules an offscreen abstract transit between two territory nodes.
  // Travels cheaply along the road graph and materializes out of sight when V approaches.
  public final func ScheduleOffscreenBetweenNodes(
    kind: Int32,
    factionId: Int32,
    vehiclesTier: Int32,
    originNodeId: Int32,
    destNodeId: Int32,
    vehicleCount: Int32
  ) -> Int32 {
    NcFactionSetVehiclesTier(factionId, vehiclesTier);
    const tid = NcTransitScheduleBetweenNodes(kind, factionId, originNodeId, destNodeId, vehicleCount, 50);
    if tid > 0 {
      NcLogInfo(
        s"Transit.ScheduledOffscreen: id=\(tid) kind=\(NcTransitGetKindName(tid)) vehicles=\(NcTransitGetVehicleCount(tid))"
      );
      this.EnsureTickerRunning();
    }
    return tid;
  }

  // Spawns a multi-car 4-per-car raid convoy out of V's sight upstream of
  // originNodeId's curated road stop. Cars roll up curbside to originNodeId,
  // wait for V in Car 0's front passenger seat (when playerInSquad == true),
  // drive along the road graph to destNodeId's road stop, dismount in staggered
  // fireteam order, and hand the live crew directly to AssaultSystem.
  public final func LaunchRaidConvoy(
    attackerFactionId: Int32,
    originNodeId: Int32,
    destNodeId: Int32,
    squadSize: Int32,
    playerInSquad: Bool,
    battleId: Int32,
    qcOnly: Bool
  ) -> Int32 {
    return this
      .LaunchRaidConvoyAt(
        attackerFactionId,
        originNodeId,
        0,
        destNodeId,
        squadSize,
        playerInSquad,
        battleId,
        qcOnly
      );
  }

  // pickupRoadNode > 0 stages the convoy at that road node (near V) instead of
  // originNodeId's curated road stop; everything else is the same raid convoy.
  private final func LaunchRaidConvoyAt(
    attackerFactionId: Int32,
    originNodeId: Int32,
    pickupRoadNode: Int32,
    destNodeId: Int32,
    squadSize: Int32,
    playerInSquad: Bool,
    battleId: Int32,
    qcOnly: Bool
  ) -> Int32 {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game)
      || attackerFactionId <= 0
      || originNodeId <= 0 && pickupRoadNode <= 0
      || destNodeId <= 0 {
      return 0;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    if !IsDefined(player) {
      return 0;
    }
    const stageRoadNode = pickupRoadNode > 0 ? pickupRoadNode : NcGarrisonGetRoadStopNodeId(originNodeId);
    if stageRoadNode <= 0 {
      NcLogInfo(s"Transit.RaidConvoyFail: origin=\(originNodeId) has no road stop");
      return 0;
    }

    let spawnDistM = 0.0;
    let spawnHidden = false;
    // Query up to 205 m along roads (while PickHiddenUpstreamRoadNode enforces
    // <= 155 m crow distance from V) so clean straight lanes around a corner are
    // preferred over nearby 5-way intersection stop-lines while staying inside
    // Cyberpunk's ~150 m vehicle/NPC stub streaming bubble.
    const spawnRoadNode = this
      .PickHiddenUpstreamRoadNode(game, player, stageRoadNode, 95.0, 205.0, 85.0, spawnDistM, spawnHidden);
    if spawnRoadNode <= 0 {
      NcLogInfo(
        s"Transit.RaidConvoyFail: no upstream spawn anchor for stage_rn=\(stageRoadNode)"
      );
      return 0;
    }

    let tid = 0;
    if pickupRoadNode > 0 {
      tid = NcTransitScheduleRaidConvoyAtRoad(
        attackerFactionId,
        originNodeId,
        pickupRoadNode,
        destNodeId,
        spawnRoadNode,
        squadSize,
        playerInSquad,
        battleId
      );
    } else {
      tid = NcTransitScheduleRaidConvoy(
        attackerFactionId,
        originNodeId,
        destNodeId,
        spawnRoadNode,
        squadSize,
        playerInSquad,
        battleId
      );
    }
    if tid <= 0 {
      NcLogInfo(
        s"Transit.RaidConvoyFail: schedule returned 0 origin=\(originNodeId) dest=\(destNodeId) stage_rn=\(stageRoadNode) spawn_rn=\(spawnRoadNode)"
      );
      return 0;
    }

    if !this.MaterializeTransit(game, tid, true, -1.0, false, qcOnly, false) {
      NcTransitCancel(tid);
      return 0;
    }
    let at = this.FindActiveTransit(tid);
    if IsDefined(at) {
      at.m_pickupAtRoad = pickupRoadNode > 0;
    }

    if qcOnly {
      this.m_qcConvoySpawnDistM = spawnDistM;
      this.m_qcConvoySpawnHidden = spawnHidden;
    }
    NcLogInfo(
      s"Transit.RaidConvoyLaunched: id=\(tid) fac=\(attackerFactionId) battle=\(battleId) origin=\(NcGarrisonGetNodeCode(originNodeId)) dest=\(NcGarrisonGetNodeCode(destNodeId)) stage_rn=\(stageRoadNode) roadPickup=\(pickupRoadNode > 0) spawn_rn=\(spawnRoadNode) dist=\(FloatToStringPrec(spawnDistM, 1))m offscreen=\(spawnHidden) cars=\(NcTransitGetVehicleCount(tid)) squad=\(squadSize) playerInSquad=\(playerInSquad) qc=\(qcOnly)"
    );
    this.EnsureTickerRunning();
    return tid;
  }

  // Summons the convoy for a live player raid order (NcMapActionAssault or an
  // accepted AssaultSupport contract). Runs on the transit tick, so an order
  // given on the world map launches once the map closes. V boards at the
  // staging node's curb when V is near it, else on a road 25-60 m from V on V's
  // route to the battle.
  private final func TryLaunchPendingPlayerRaid(game: GameInstance, pPos: Vector4, dt: Float) -> Void {
    const battleId = NcTransitPeekPendingPlayerRaid();
    if battleId <= 0 {
      this.m_pendingRaidAttempts = 0;
      this.m_pendingRaidCooldownSec = 0.0;
      return;
    }
    if this.m_pendingRaidCooldownSec > 0.0 {
      this.m_pendingRaidCooldownSec -= dt;
      return;
    }
    // One player raid convoy at a time; the order waits until V's current ride ends.
    for live in this.m_transits {
      if IsDefined(live) && live.m_kind == 3 && live.m_playerInSquad {
        return;
      }
    }
    const factionId = NcTransitGetPendingRaidAttackerFactionId();
    const targetId = NcTransitGetPendingRaidTargetNodeId();
    const originId = NcTransitGetPendingRaidOriginNodeId();
    const squadSize = NcTransitGetPendingRaidSquadSize();
    const targetName = NcGarrisonGetNodeDisplayName(targetId);

    // Already at the battle: no ride needed, the garrison starts the live slice.
    const targetStop = Vector4(
      NcGarrisonGetRoadStopX(targetId),
      NcGarrisonGetRoadStopY(targetId),
      NcGarrisonGetRoadStopZ(targetId),
      1.0
    );
    if NcGarrisonGetRoadStopNodeId(targetId)
      > 0
      && Vector4.Distance2D(pPos, targetStop) <= 200.0 {
      NcTransitClearPendingPlayerRaid();
      NcLogInfo(s"Transit.PlayerRaidSkipped: battle=\(battleId) reason=already_at_target");
      NeonAscendancy_ShowHudNotice(game, s"You are at \(targetName) \u{2014} join the fight!");
      return;
    }

    let tid = 0;
    if originId > 0 && NcGarrisonGetRoadStopNodeId(originId) > 0 {
      const originStop = Vector4(
        NcGarrisonGetRoadStopX(originId),
        NcGarrisonGetRoadStopY(originId),
        NcGarrisonGetRoadStopZ(originId),
        1.0
      );
      if Vector4.Distance2D(pPos, originStop) <= 150.0 {
        tid = this
          .LaunchRaidConvoyAt(factionId, originId, 0, targetId, squadSize, true, battleId, false);
      }
    }
    if tid <= 0 {
      const pickupRn = NcRoadFindRaidPickupNode(pPos.X, pPos.Y, pPos.Z, targetId);
      if pickupRn > 0 {
        tid = this
          .LaunchRaidConvoyAt(
            factionId,
            originId,
            pickupRn,
            targetId,
            squadSize,
            true,
            battleId,
            false
          );
      }
    }

    if tid > 0 {
      NcTransitClearPendingPlayerRaid();
      this.m_pendingRaidAttempts = 0;
      let launched = this.FindActiveTransit(tid);
      const atOrigin = IsDefined(launched) && !launched.m_pickupAtRoad;
      const pickupName = atOrigin ? NcGarrisonGetNodeDisplayName(originId) : "your position";
      NeonAscendancy_ShowHudNotice(
        game,
        s"Raid convoy to \(targetName) inbound to \(pickupName) \u{2014} wait at the curb, then take the front passenger seat."
      );
      return;
    }

    // Spawns can fail while V is indoors or the road is not streamed; retry briefly.
    this.m_pendingRaidAttempts += 1;
    this.m_pendingRaidCooldownSec = 3.0;
    if this.m_pendingRaidAttempts >= 5 {
      NcTransitClearPendingPlayerRaid();
      this.m_pendingRaidAttempts = 0;
      NcLogInfo(
        s"Transit.PlayerRaidFail: battle=\(battleId) target=\(NcGarrisonGetNodeCode(targetId)) origin=\(originId)"
      );
      NeonAscendancy_ShowHudNotice(
        game,
        s"No road pickup near you \u{2014} travel to \(targetName) to join the raid."
      );
    }
  }

  // Mounts V directly into the front passenger seat (seat_front_right) of the primary active lead car.
  public final func MountPlayerInActiveLead() -> Bool {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || ArraySize(this.m_transits) == 0 {
      return false;
    }
    let at = this.m_transits[0];
    if !IsDefined(at) || ArraySize(at.m_vehicles) == 0 {
      return false;
    }
    let lead = at.m_vehicles[0];
    if !IsDefined(lead) || !IsDefined(lead.m_vehicle) {
      at.m_pendingAutoMountPlayer = true;
      return false;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    if !IsDefined(player) {
      return false;
    }
    this
      .MountActorToVehicle(game, lead.m_vehicle, player, n"seat_front_right", true);
    at.m_pendingAutoMountPlayer = false;
    return true;
  }

  public final func CancelActiveTransit() -> Void {
    this.DespawnAllTransits(true);
  }

  // =========================================================================
  // E2E QC Entry Points (tools/qc-plan.py convoy-e2e plan)
  // =========================================================================
  // Step 1: Assigns V to Maelstrom, summons a 2-car Maelstrom raid convoy
  // (7 NPCs + V) off-screen upstream of Totentanz, rolls up curbside, waits
  // for V in Car 0 seat_front_right, drives to Abandoned Motel, dismounts, and
  // hands the live squad directly into AssaultSystem without respawning.
  public final func StartQcMaelstromConvoyRaid() -> Bool {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      this.m_qcConvoyFinished = true;
      this.m_qcConvoySummary = "Failed: invalid game instance";
      return false;
    }
    this.AbortQcConvoy();

    let assaultSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
    if IsDefined(assaultSys) && assaultSys.IsAssaultActive() {
      assaultSys.AbortQcAssault();
    }

    // Assign V to Maelstrom (faction 1, Lieutenant rank 2) and give Tier 2 4-seat sedans.
    NcWorldSimSetPlayerFaction(1, 2);
    NcFactionSetVehiclesTier(1, 2);

    const origId = NcGarrisonFindNodeByCode("loc_sq011_totentanz");
    const destId = NcGarrisonFindNodeByCode("loc_sts_wat_nid_03_abandoned_motel");
    if origId <= 0 || destId <= 0 {
      this.m_qcConvoyFinished = true;
      this.m_qcConvoySummary = s"Failed: missing E2E nodes (orig=\(origId) dest=\(destId))";
      return false;
    }

    const tid = this.LaunchRaidConvoy(1, origId, destId, 8, true, 0, true);
    if tid <= 0 {
      this.m_qcConvoyFinished = true;
      this.m_qcConvoySummary = "Failed: LaunchRaidConvoy returned 0";
      return false;
    }

    this.m_qcConvoyTransitId = tid;
    this.m_qcConvoyHandedOff = false;
    this.m_qcConvoyFinished = false;
    this.m_qcConvoySummary = "";
    NeonAscendancy_ShowHudNotice(game, "Maelstrom raid squad inbound to Totentanz \u{2014} wait at the curb.");
    return true;
  }

  public final func GetQcConvoyStatus() -> String {
    if this.m_qcConvoyFinished {
      return this.m_qcConvoySummary;
    }
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return "Failed: invalid game";
    }
    if this.m_qcConvoyHandedOff {
      let assaultSys = GameInstance
        .GetScriptableSystemsContainer(game)
        .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
      if !IsDefined(assaultSys) || !assaultSys.IsAssaultActive() {
        this.m_qcConvoyFinished = true;
        this.m_qcConvoySummary = s"Done: convoy spawned offscreen=\(this.m_qcConvoySpawnHidden) at \(FloatToStringPrec(this.m_qcConvoySpawnDistM, 0))m, handed off cleanly, assault concluded";
        return this.m_qcConvoySummary;
      }
      const phase = assaultSys.GetPhaseName();
      const atk = assaultSys.GetAliveAttackers();
      const def = assaultSys.GetAliveDefenders();
      const downs = assaultSys.GetBattleAttackerDowns();
      return s"Assault: \(phase) | atk=\(atk) def=\(def) atk_downs=\(downs)";
    }
    if this.m_qcConvoyTransitId <= 0 {
      return "Failed: no convoy active";
    }
    let at = this.FindActiveTransit(this.m_qcConvoyTransitId);
    if !IsDefined(at) {
      this.m_qcConvoyFinished = true;
      this.m_qcConvoySummary = s"Failed: convoy ended early (status=\(NcTransitGetStatusName(this.m_qcConvoyTransitId)))";
      return this.m_qcConvoySummary;
    }
    const statusName = NcTransitGetStatusName(at.m_transitId);
    const pct = NcTransitGetProgressPct(at.m_transitId);
    let carsReady = 0;
    let crewAlive = 0;
    for vs in at.m_vehicles {
      if !IsDefined(vs) {
        continue;
      }
      if IsDefined(vs.m_vehicle) && !vs.m_vehicle.IsDestroyed() {
        carsReady += 1;
      }
      let s = 0;
      while s < 4 {
        if vs.m_seatOccupied[s] && IsDefined(vs.m_seatObjs[s]) {
          let p = vs.m_seatObjs[s] as ScriptedPuppet;
          if !IsDefined(p) || !p.IsDead() && !p.IsIncapacitated() {
            crewAlive += 1;
          }
        }
        s += 1;
      }
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    let riding = false;
    if IsDefined(player)
      && ArraySize(at.m_vehicles) > 0
      && IsDefined(at.m_vehicles[0])
      && IsDefined(at.m_vehicles[0].m_vehicle) {
      riding = this.IsPlayerInVehicle(game, player, at.m_vehicles[0].m_vehicle);
    }
    return s"Running: \(statusName) | progress=\(pct)% cars=\(carsReady)/\(ArraySize(at.m_vehicles)) crew=\(crewAlive)/7 riding=\(riding) spawn=\(FloatToStringPrec(this.m_qcConvoySpawnDistM, 0))m offscreen=\(this.m_qcConvoySpawnHidden)";
  }

  public final func AbortQcConvoy() -> Void {
    if this.m_qcConvoyTransitId > 0 {
      this.DespawnTransitById(this.m_qcConvoyTransitId, true);
    }
    this.ClearParkedProps(true);
    this.m_qcConvoyTransitId = 0;
    this.m_qcConvoyHandedOff = false;
    this.m_qcConvoyFinished = false;
    this.m_qcConvoySummary = "";
  }

  // Step 2: Schedules an off-screen Abstract Tyger Claws patrol along
  // Totentanz -> Abandoned Motel (415 m through Northside -> Martin St) and
  // verifies that the out-of-sight road-graph streamer materializes it around
  // the corner and drives it smoothly past V without pop-in.
  public final func StartQcAmbientRoadEncounter() -> Bool {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      this.m_qcAmbientFinished = true;
      this.m_qcAmbientSummary = "Failed: invalid game instance";
      return false;
    }
    if this.m_qcAmbientTransitId > 0 {
      this.DespawnTransitById(this.m_qcAmbientTransitId, true);
    }
    this.m_qcAmbientTransitId = 0;
    this.m_qcAmbientMaterialized = false;
    this.m_qcAmbientFinished = false;
    this.m_qcAmbientSpawnDistM = 0.0;
    this.m_qcAmbientMinDistM = 9999.0;
    this.m_qcAmbientSummary = "";

    const origId = NcGarrisonFindNodeByCode("loc_sq011_totentanz");
    const destId = NcGarrisonFindNodeByCode("loc_sts_wat_nid_03_abandoned_motel");
    if origId <= 0 || destId <= 0 {
      this.m_qcAmbientFinished = true;
      this.m_qcAmbientSummary = "Failed: missing E2E nodes";
      return false;
    }

    // Kind 4 = Patrol, Faction 2 = Tyger Claws, Vehicles Tier 2, 1 car.
    const tid = this.ScheduleOffscreenBetweenNodes(4, 2, 2, origId, destId, 1);
    if tid <= 0 {
      this.m_qcAmbientFinished = true;
      this.m_qcAmbientSummary = "Failed: ScheduleOffscreenBetweenNodes returned 0";
      return false;
    }
    this.m_qcAmbientTransitId = tid;
    NeonAscendancy_ShowHudNotice(
      game,
      "Tyger Claws patrol dispatched off-screen \u{2014} watch the road ahead."
    );
    return true;
  }

  public final func GetQcAmbientStatus() -> String {
    if this.m_qcAmbientFinished {
      return this.m_qcAmbientSummary;
    }
    if this.m_qcAmbientTransitId <= 0 {
      return "Failed: no ambient patrol active";
    }
    const statusName = NcTransitGetStatusName(this.m_qcAmbientTransitId);
    const pct = NcTransitGetProgressPct(this.m_qcAmbientTransitId);
    if !this.m_qcAmbientMaterialized {
      return s"Running: off-screen \(statusName) progress=\(pct)% (awaiting hidden road materialization)";
    }
    return s"Running: materialized off-screen at \(FloatToStringPrec(this.m_qcAmbientSpawnDistM, 0))m, min_dist=\(FloatToStringPrec(this.m_qcAmbientMinDistM, 1))m progress=\(pct)%";
  }

  // =========================================================================
  // Core Tick Loop
  // =========================================================================
  public final func OnTransitTick() -> Void {
    this.m_tickerRunning = false;
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || !NeonAscendancy_IsSanitizerEnabled(game) {
      return;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    if !IsDefined(player) {
      this.ScheduleNextTick();
      return;
    }

    const dt = this.m_tickDt > 0.0 ? this.m_tickDt : 1.0;
    const pPos = player.GetWorldPosition();
    let pVel = Vector4(0.0, 0.0, 0.0, 0.0);
    if this.m_hasLastPlayerPos && dt > 0.05 {
      pVel = Vector4(
        (pPos.X - this.m_lastPlayerPos.X) / dt,
        (pPos.Y - this.m_lastPlayerPos.Y) / dt,
        (pPos.Z - this.m_lastPlayerPos.Z) / dt,
        0.0
      );
    }
    this.m_lastPlayerPos = pPos;
    this.m_hasLastPlayerPos = true;

    // 1. Advance all off-screen abstract road transits across Night City.
    NcTransitTickAbstract(dt);

    // 1b. Summon the convoy for a live player raid order (map assault / contract).
    this.TryLaunchPendingPlayerRaid(game, pPos, dt);

    // 2. Materialize passing abstract transits strictly out of sight along their road polyline.
    this.TryMaterializeAmbientTransits(game, player, pPos, pVel);

    // 3. Tick every active materialized transit / convoy.
    let i = ArraySize(this.m_transits) - 1;
    while i >= 0 {
      let at = this.m_transits[i];
      if !IsDefined(at) {
        ArrayErase(this.m_transits, i);
        i -= 1;
        continue;
      }
      this.TickActiveTransit(game, player, pPos, at, dt, i);
      i -= 1;
    }

    // 3b. Keep the passenger pace HUD input hint synchronized with whether V is
    //     seated in Car 0 of an active convoy ready to drive or en route.
    this.SyncPaceInputHint(game, player);

    // 4. Prune parked post-handoff raid vehicles once the fight finishes and V looks away.
    this.PruneParkedProps(game, pPos, dt);

    // 5. Update ambient QC tracking if an abstract patrol arrived without entering range.
    if this.m_qcAmbientTransitId > 0 && !this.m_qcAmbientFinished {
      const ambStatus = NcTransitGetStatusName(this.m_qcAmbientTransitId);
      if Equals(ambStatus, "Arrived") || Equals(ambStatus, "Cancelled") {
        this.m_qcAmbientFinished = true;
        if this.m_qcAmbientMaterialized {
          this.m_qcAmbientSummary = s"Done: patrol materialized off-screen at \(FloatToStringPrec(this.m_qcAmbientSpawnDistM, 0))m and passed within \(FloatToStringPrec(this.m_qcAmbientMinDistM, 1))m";
        } else {
          this.m_qcAmbientSummary = s"Failed: ambient patrol ended (\(ambStatus)) without materializing";
        }
      }
    }

    this.ScheduleNextTick();
  }

  private final func ScheduleNextTick() -> Void {
    if this.m_tickerRunning {
      return;
    }
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    let ds = GameInstance.GetDelaySystem(game);
    if IsDefined(ds) {
      // Responsive 0.25 s tick while a convoy is actively driving (tight single-file
      // headway & immediate pace changes), 0.5 s while parked/staging, 1.5 s when idle.
      let anyDriving = false;
      for at in this.m_transits {
        if IsDefined(at) && (at.m_lastStatus == 1 || at.m_lastStatus == 5) {
          anyDriving = true;
          break;
        }
      }
      const dt = anyDriving ? 0.25 : ArraySize(this.m_transits) > 0 ? 0.5 : 1.5;
      let cb = new NeonAscendancy_TransitTickCallback();
      cb.m_system = this;
      this.m_tickDt = dt;
      ds.DelayCallback(cb, dt, false);
      this.m_tickerRunning = true;
    }
  }

  // =========================================================================
  // Out-of-Sight & Streamed-Road Spawning
  // =========================================================================
  private final func GetCameraBasis(
    game: GameInstance,
    player: ref<GameObject>,
    out camPos: Vector4,
    out camFwd: Vector4
  ) -> Void {
    camPos = player.GetWorldPosition();
    camPos.Z += 1.65;
    camFwd = player.GetWorldForward();
    let camSys = GameInstance.GetCameraSystem(game);
    if IsDefined(camSys) {
      let camTf: Transform;
      if camSys.GetActiveCameraWorldTransform(camTf) {
        camPos = Transform.GetPosition(camTf);
      }
      const fwd = camSys.GetActiveCameraForward();
      if Vector4.Length(fwd) > 0.01 {
        camFwd = Vector4.Normalize(fwd);
      }
    }
  }

  // Checks whether `pt` has streamed static road collision underneath it and
  // (when `requireHidden` is true) lies outside V's unobstructed view cone.
  private final func EvaluateSpawnPoint(
    game: GameInstance,
    camPos: Vector4,
    camFwd: Vector4,
    pt: Vector4,
    minDistM: Float,
    requireHidden: Bool,
    out groundedPos: Vector4,
    out isHidden: Bool
  ) -> Bool {
    groundedPos = pt;
    isHidden = false;
    const dist = Vector4.Distance(camPos, pt);
    if dist < minDistM {
      return false;
    }

    let sq = GameInstance.GetSpatialQueriesSystem(game);
    if !IsDefined(sq) {
      return !requireHidden;
    }

    // 1. Static ground raycast: verify road surface is streamed at this distance.
    let groundHit: TraceResult;
    const gStart = Vector4(pt.X, pt.Y, pt.Z + 3.5, 1.0);
    const gEnd = Vector4(pt.X, pt.Y, pt.Z - 6.0, 1.0);
    if !sq
      .SyncRaycastByCollisionGroup(gStart, gEnd, n"Static", groundHit, true, false) {
      return false;
    }
    const hitPos = groundHit.position;
    groundedPos = Vector4(pt.X, pt.Y, hitPos.Z, 1.0);

    // 2. Frustum cone + static LOS occlusion test.
    const toPt = Vector4(
      groundedPos.X - camPos.X,
      groundedPos.Y - camPos.Y,
      groundedPos.Z + 1.5 - camPos.Z,
      0.0
    );
    const len = Vector4.Length(toPt);
    const dir = len > 0.01 ? Vector4.Normalize(toPt) : Vector4(0.0, 1.0, 0.0, 0.0);
    const dot = Vector4.Dot(dir, camFwd);
    if dot < 0.35 {
      // Behind or outside a generous ~70 deg half-angle around camera forward.
      isHidden = true;
    } else {
      let losHit: TraceResult;
      const losStart = Vector4(
        camPos.X + camFwd.X * 0.6,
        camPos.Y + camFwd.Y * 0.6,
        camPos.Z + camFwd.Z * 0.6,
        1.0
      );
      const losEnd = Vector4(groundedPos.X, groundedPos.Y, groundedPos.Z + 1.6, 1.0);
      if sq
        .SyncRaycastByCollisionGroup(losStart, losEnd, n"Static", losHit, true, false) {
        const blockPos = losHit.position;
        const blockVec = Vector4(blockPos.X, blockPos.Y, blockPos.Z, 1.0);
        if Vector4.Distance(camPos, blockVec) < dist - 3.0 {
          isHidden = true;
        }
      }
    }

    if requireHidden && !isHidden {
      return false;
    }
    return true;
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

  // Chooses an upstream road node for a raid convoy using a 3-tier preference:
  //   Pass 1: Grounded on streamed static road AND strictly out of V's sight
  //   Pass 2: Grounded on streamed static road (farthest / most off-axis)
  //   Pass 3: Farthest candidate road node (open-Badlands safety fallback)
  private final func PickHiddenUpstreamRoadNode(
    game: GameInstance,
    player: ref<GameObject>,
    stageRoadNode: Int32,
    minRoadDistM: Float,
    maxRoadDistM: Float,
    minCrowDistM: Float,
    out chosenDistM: Float,
    out chosenHidden: Bool
  ) -> Int32 {
    chosenDistM = 0.0;
    chosenHidden = false;
    const count = NcRoadQueryUpstreamSpawnCandidates(stageRoadNode, minRoadDistM, maxRoadDistM, minCrowDistM);
    if count <= 0 {
      return 0;
    }

    let camPos = Vector4(0.0, 0.0, 0.0, 1.0);
    let camFwd = Vector4(0.0, 1.0, 0.0, 0.0);
    this.GetCameraBasis(game, player, camPos, camFwd);

    let bestStrictRn = 0;
    let bestStrictScore = -1.0e9;
    let bestStrictDist = 0.0;

    let bestGroundedRn = 0;
    let bestGroundedScore = -1.0e9;
    let bestGroundedDist = 0.0;

    let farthestRn = 0;
    let farthestDist = -1.0;

    let i = 0;
    while i < count {
      const rn = NcRoadGetUpstreamCandidateNodeId(i);
      const pt = Vector4(
        NcRoadGetUpstreamCandidateX(i),
        NcRoadGetUpstreamCandidateY(i),
        NcRoadGetUpstreamCandidateZ(i),
        1.0
      );
      const dist = Vector4.Distance(camPos, pt);
      if dist > farthestDist {
        farthestDist = dist;
        farthestRn = rn;
      }

      let grounded = pt;
      let hidden = false;
      if dist
        <= 155.0
        && this
          .EvaluateSpawnPoint(game, camPos, camFwd, pt, 80.0, false, grounded, hidden) {
        // Strongly prefer clean mid-block straight lanes (+200 bonus over intersection
        // stop-lines like 5-way junctions) inside ~115-140 m so every convoy car
        // spawns inside Cyberpunk's streaming bubble and accelerates smoothly.
        const toPt = Vector4.Normalize(Vector4(pt.X - camPos.X, pt.Y - camPos.Y, 0.0, 0.0));
        const dot = Vector4.Dot(toPt, Vector4(camFwd.X, camFwd.Y, 0.0, 0.0));
        const distPenalty = AbsF(dist - 122.0) + (dist > 140.0 ? (dist - 140.0) * 4.0 : 0.0);
        const cleanBonus = NcRoadGetUpstreamCandidateClean(i) ? 200.0 : 0.0;
        const score = cleanBonus - distPenalty - dot * 60.0;
        if hidden && score > bestStrictScore {
          bestStrictScore = score;
          bestStrictRn = rn;
          bestStrictDist = dist;
        }
        if score > bestGroundedScore {
          bestGroundedScore = score;
          bestGroundedRn = rn;
          bestGroundedDist = dist;
        }
      }
      i += 1;
    }

    if bestStrictRn > 0 {
      chosenDistM = bestStrictDist;
      chosenHidden = true;
      return bestStrictRn;
    }
    if bestGroundedRn > 0 {
      chosenDistM = bestGroundedDist;
      chosenHidden = false;
      return bestGroundedRn;
    }
    chosenDistM = farthestDist;
    chosenHidden = false;
    return farthestRn;
  }

  private final func CountActiveVehicles() -> Int32 {
    let total = 0;
    for at in this.m_transits {
      if IsDefined(at) {
        total += ArraySize(at.m_vehicles);
      }
    }
    return total;
  }

  private final func CountAmbientTransits() -> Int32 {
    let total = 0;
    for at in this.m_transits {
      if IsDefined(at) && at.m_kind != 3 {
        total += 1;
      }
    }
    return total;
  }

  // Streams live sim road traffic in near V during normal play. At most 3
  // ambient transits are materialized at once and 8 vehicles overall (a player
  // raid convoy's cars count) to protect framerate.
  private final func TryMaterializeAmbientTransits(game: GameInstance, player: ref<GameObject>, pPos: Vector4, pVel: Vector4) -> Void {
    if this.CountAmbientTransits() >= 3 || this.CountActiveVehicles() >= 8 {
      return;
    }
    const candCount = NcTransitQueryStreamCandidates(pPos.X, pPos.Y, pPos.Z, pVel.X, pVel.Y, 210.0, 3);
    if candCount <= 0 {
      return;
    }

    let camPos = Vector4(0.0, 0.0, 0.0, 1.0);
    let camFwd = Vector4(0.0, 1.0, 0.0, 0.0);
    this.GetCameraBasis(game, player, camPos, camFwd);

    let ci = 0;
    while ci < candCount {
      if this.CountAmbientTransits() >= 3 || this.CountActiveVehicles() >= 8 {
        break;
      }
      const tid = NcTransitGetStreamCandidateId(ci);
      if tid <= 0 || IsDefined(this.FindActiveTransit(tid)) {
        ci += 1;
        continue;
      }
      const vNeed = NcTransitGetVehicleCount(tid);
      if this.CountActiveVehicles() + vNeed > 8 {
        ci += 1;
        continue;
      }

      // Slide along this transit's road polyline to find a strictly out-of-sight,
      // static-ground-verified spawn point so vehicles never pop into view.
      const slideCount = NcTransitQueryRouteSlides(tid);
      let chosenSlideIdx = -1;
      let chosenSlideDist = 0.0;
      let chosenDistFromCam = 0.0;
      let si = 0;
      while si < slideCount {
        const sPt = Vector4(
          NcTransitGetRouteSlideX(si),
          NcTransitGetRouteSlideY(si),
          NcTransitGetRouteSlideZ(si),
          1.0
        );
        let grounded = sPt;
        let hidden = false;
        if this
          .EvaluateSpawnPoint(game, camPos, camFwd, sPt, 110.0, true, grounded, hidden) {
          chosenSlideIdx = si;
          chosenSlideDist = NcTransitGetRouteSlideDist(si);
          chosenDistFromCam = Vector4.Distance(camPos, grounded);
          break;
        }
        si += 1;
      }

      if chosenSlideIdx >= 0 {
        if NcTransitMarkMaterializedAt(tid, chosenSlideDist) {
          const rollSpeed = NcTransitGetVehicleLookaheadSpeed(tid, 0);
          if this
            .MaterializeTransit(game, tid, true, MaxF(8.0, rollSpeed), false, false, true) {
            NcLogInfo(
              s"Transit.AmbientStreamIn: id=\(tid) kind=\(NcTransitGetKindName(tid)) slideIdx=\(chosenSlideIdx) camDist=\(FloatToStringPrec(chosenDistFromCam, 1))m"
            );
            if tid == this.m_qcAmbientTransitId {
              this.m_qcAmbientMaterialized = true;
              this.m_qcAmbientSpawnDistM = chosenDistFromCam;
            }
          } else {
            NcTransitDematerialize(tid);
          }
        }
      }
      ci += 1;
    }
  }

  // =========================================================================
  // Materialization & Entity Spawning (Vehicles & Crew via Native Stub Spawner)
  // =========================================================================
  private final func MaterializeTransit(
    game: GameInstance,
    transitId: Int32,
    alreadyMarkedInLedger: Bool,
    initialStartSpeed: Float,
    autoMountPlayer: Bool,
    qcOnly: Bool,
    ambient: Bool
  ) -> Bool {
    if !alreadyMarkedInLedger {
      if !NcTransitMarkMaterialized(transitId) {
        return false;
      }
    }

    let at = new NeonAscendancy_ActiveTransit();
    at.m_transitId = transitId;
    at.m_factionId = NcTransitGetFactionId(transitId);
    at.m_originNodeId = NcTransitGetOriginNodeId(transitId);
    at.m_destNodeId = NcTransitGetDestNodeId(transitId);
    at.m_battleId = NcTransitGetBattleId(transitId);
    at.m_playerInSquad = NcTransitGetPlayerInSquad(transitId);
    at.m_qcOnly = qcOnly;
    at.m_pendingAutoMountPlayer = autoMountPlayer;
    at.m_initialStartSpeed = initialStartSpeed;
    at.m_lastStatus = -1;
    // Ambient AI battle convoys are road traffic: they stream out and retire on
    // arrival like patrols. Only player/QC raid convoys dismount and hand off.
    at.m_kind = (!ambient && Equals(NcTransitGetKindName(transitId), "Assault Convoy") ? 3 : 0);

    const vCount = NcTransitGetVehicleCount(transitId);
    let vi = 0;
    while vi < vCount {
      let vs = new NeonAscendancy_TransitVehicleState();
      vs.m_vehIndex = vi;

      const rawX = NcTransitGetVehicleSpawnX(transitId, vi);
      const rawY = NcTransitGetVehicleSpawnY(transitId, vi);
      const rawZ = NcTransitGetVehicleSpawnZ(transitId, vi);
      const yaw = NcTransitGetVehicleSpawnYaw(transitId, vi);
      const groundPos = this.SnapPointToStaticGround(game, Vector4(rawX, rawY, rawZ, 1.0));
      const vehRec = NcTransitGetVehicleRecordId(transitId, vi);

      vs.m_vehRecId = vehRec;
      vs.m_spawnPos = groundPos;
      vs.m_spawnYaw = yaw;
      this.RequestVehicleSpawn(vs);

      // Populate all 4 seat specs and spawn NPC crew via NcSpawnCharacter so
      // AssaultSystem adoption + cleanup uses one consistent spawner lifecycle.
      let s = 0;
      while s < 4 {
        const occ = NcTransitGetSeatOccupied(transitId, vi, s);
        const resPlayer = NcTransitGetSeatReservedForPlayer(transitId, vi, s);
        const slotIdx = NcTransitGetSeatSquadSlot(transitId, vi, s);
        const pwr = NcTransitGetSeatPowerLevel(transitId, vi, s);
        ArrayPush(vs.m_seatOccupied, occ);
        ArrayPush(vs.m_seatReservedForPlayer, resPlayer);
        ArrayPush(vs.m_seatSquadSlots, slotIdx);
        ArrayPush(vs.m_seatPowerLevels, pwr);
        ArrayPush(vs.m_seatConfigured, false);
        ArrayPush(vs.m_seatMountSent, false);
        ArrayPush(vs.m_seatUnmountSent, false);
        ArrayPush(vs.m_seatUnmountAgeSec, 0.0);
        ArrayPush(vs.m_seatObjs, null);

        let eid: EntityID;
        if occ {
          const recStr = NcTransitGetSeatRecordId(transitId, vi, s);
          if StrLen(recStr) > 0 {
            const sideSign = s == 0 || s == 2 ? -2.2 : 2.2;
            const foreSign = s == 0 || s == 1 ? 0.8 : -0.8;
            eid = NcSpawnCharacter(
              recStr,
              groundPos.X + sideSign,
              groundPos.Y + foreSign,
              groundPos.Z + 0.15,
              yaw
            );
          }
        }
        ArrayPush(vs.m_seatEntityIds, eid);
        s += 1;
      }

      ArrayPush(at.m_vehicles, vs);
      vi += 1;
    }

    ArrayPush(this.m_transits, at);
    NcLogInfo(
      s"Transit.Materialized: id=\(transitId) kind=\(NcTransitGetKindName(transitId)) vehicles=\(vCount) playerInSquad=\(at.m_playerInSquad)"
    );
    return true;
  }

  private final func RequestVehicleSpawn(vs: ref<NeonAscendancy_TransitVehicleState>) -> Void {
    if !IsDefined(vs) || StrLen(vs.m_vehRecId) == 0 {
      return;
    }
    if EntityID.IsDefined(vs.m_vehEntityId) {
      NcDespawnVehicle(vs.m_vehEntityId);
      vs.m_vehEntityId = EMPTY_ENTITY_ID();
    }
    vs.m_vehicle = null;
    vs.m_vehSpawnLogged = false;
    vs.m_carReadyToDrive = false;
    vs.m_doorsMode = 0;
    vs.m_driveStarted = false;
    vs.m_driveStopped = false;
    vs.m_hasDriveTarget = false;
    vs.m_activeDriveCmd = null;
    vs.m_driveReissueCount = 0;
    vs.m_driveReissueCooldownSec = 0.0;
    vs.m_driveStallAgeSec = 0.0;
    vs.m_driveEscStage = 0;
    vs.m_joinTrafficWaitSec = 0.0;
    vs.m_lastDriveSpeed = 0.0;
    vs.m_lastDriveMinSpeed = 0.0;
    vs.m_lastClearTraffic = false;
    vs.m_vehEntityId = NcSpawnVehicle(
      vs.m_vehRecId,
      vs.m_spawnPos.X,
      vs.m_spawnPos.Y,
      vs.m_spawnPos.Z + 0.3,
      vs.m_spawnYaw
    );
    if !EntityID.IsDefined(vs.m_vehEntityId) {
      NcLogInfo(
        s"Transit.VehSpawnFailed: vi=\(vs.m_vehIndex) rec=\(vs.m_vehRecId) retry=\(vs.m_vehRetryCount)"
      );
    }
  }

  private final func ResolveVehicles(
    game: GameInstance,
    player: ref<GameObject>,
    at: ref<NeonAscendancy_ActiveTransit>
  ) -> Void {
    const tid = at.m_transitId;
    for vs in at.m_vehicles {
      if !IsDefined(vs)
        || IsDefined(vs.m_vehicle)
        || !EntityID.IsDefined(vs.m_vehEntityId) {
        continue;
      }
      let veh = GameInstance.FindEntityByID(game, vs.m_vehEntityId) as VehicleObject;
      if !IsDefined(veh) {
        continue;
      }
      vs.m_vehicle = veh;
      // Native entity stubs spawn cold/parked; wake power, engine, and physics immediately.
      veh.TurnVehicleOn(true);
      veh.TurnEngineOn(true);
      veh.PhysicsWakeUp();
      if !vs.m_vehSpawnLogged {
        vs.m_vehSpawnLogged = true;
        const vPos = veh.GetWorldPosition();
        const distP = IsDefined(player) ? Vector4.Distance(player.GetWorldPosition(), vPos) : -1.0;
        NcLogInfo(
          s"Transit.VehSpawned: id=\(tid) vi=\(vs.m_vehIndex) rec=\(vs.m_vehRecId) dist=\(FloatToStringPrec(distP, 1))m pos=(\(FloatToStringPrec(vPos.X, 1)),\(FloatToStringPrec(vPos.Y, 1)),\(FloatToStringPrec(vPos.Z, 1)))"
        );
      }
      // Car 0 with V in squad opens seat_front_right immediately (driver/rear stay disabled);
      // trailing escort cars disable all doors.
      const initialDoorMode = vs.m_vehIndex == 0 && at.m_playerInSquad ? 2 : 1;
      this.ApplyVehicleDoorPolicy(game, vs, initialDoorMode, true);
    }
  }

  // =========================================================================
  // Active Transit / Convoy State Machine Tick
  // =========================================================================
  private final func TickActiveTransit(
    game: GameInstance,
    player: ref<GameObject>,
    pPos: Vector4,
    at: ref<NeonAscendancy_ActiveTransit>,
    dt: Float,
    listIdx: Int32
  ) -> Void {
    const tid = at.m_transitId;

    // 1. Resolve plugin-spawned vehicles first so crew mounting runs on the same tick.
    this.ResolveVehicles(game, player, at);

    // 2. Resolve plugin-spawned crew, configure PowerLevel/attitude, and mount
    //    into seats (only while NOT yet in Dismounting/HandedOff).
    this.ResolveAndMountCrew(game, player, at, dt);

    // 3. Push per-vehicle live telemetry into C++ TransitLedger (independent per-car readiness).
    let minDistToPlayer = 9999.0;
    let leadMountedByPlayer = false;

    for vs in at.m_vehicles {
      if !IsDefined(vs) {
        continue;
      }
      vs.m_spawnAgeSec += dt;
      if !IsDefined(vs.m_vehicle) {
        vs.m_carReadyToDrive = false;
        // Wait 10 s before retrying a vehicle stub so healthy async spawns aren't
        // aborted mid-stream. NEVER copy Car 0's spawn spot unless Car 0 has
        // actually spawned and driven >= 14 m clear (otherwise Car 1 stacks on Car 0!).
        if vs.m_vehRetryCount < 2 && vs.m_spawnAgeSec >= 10.0 {
          vs.m_vehRetryCount += 1;
          vs.m_spawnAgeSec = 0.0;
          if vs.m_vehIndex
            > 0
            && ArraySize(at.m_vehicles) > 0
            && IsDefined(at.m_vehicles[0]) {
            let leadRef = at.m_vehicles[0];
            if IsDefined(leadRef.m_vehicle)
              && Vector4
                .Distance(leadRef.m_vehicle.GetWorldPosition(), leadRef.m_spawnPos)
                >= 14.0 {
              vs.m_spawnPos = leadRef.m_spawnPos;
              vs.m_spawnYaw = leadRef.m_spawnYaw;
            }
          }
          NcLogInfo(
            s"Transit.VehSpawnRetry: id=\(tid) vi=\(vs.m_vehIndex) attempt=\(vs.m_vehRetryCount) pos=(\(FloatToStringPrec(vs.m_spawnPos.X, 1)),\(FloatToStringPrec(vs.m_spawnPos.Y, 1)),\(FloatToStringPrec(vs.m_spawnPos.Z, 1)))"
          );
          this.RequestVehicleSpawn(vs);
          // Re-spawn any crew stubs that failed to resolve at the earlier position.
          let rs = 0;
          while rs < 4 {
            if vs.m_seatOccupied[rs] && !IsDefined(vs.m_seatObjs[rs]) {
              if EntityID.IsDefined(vs.m_seatEntityIds[rs]) {
                NcDespawnCharacter(vs.m_seatEntityIds[rs]);
              }
              const recStr = NcTransitGetSeatRecordId(tid, vs.m_vehIndex, rs);
              if StrLen(recStr) > 0 {
                const sideSign = rs == 0 || rs == 2 ? -2.2 : 2.2;
                const foreSign = rs == 0 || rs == 1 ? 0.8 : -0.8;
                vs.m_seatEntityIds[rs] = NcSpawnCharacter(
                  recStr,
                  vs.m_spawnPos.X + sideSign,
                  vs.m_spawnPos.Y + foreSign,
                  vs.m_spawnPos.Z + 0.15,
                  vs.m_spawnYaw
                );
              }
            }
            rs += 1;
          }
        }
        continue;
      }

      const vPos = vs.m_vehicle.GetWorldPosition();
      vs.m_lastKnownPos = vPos;
      vs.m_hasLastKnownPos = true;
      const dPlayer = Vector4.Distance(pPos, vPos);
      if dPlayer < minDistToPlayer {
        minDistToPlayer = dPlayer;
      }
      if vs.m_vehIndex == 0 {
        leadMountedByPlayer = this.IsPlayerInVehicle(game, player, vs.m_vehicle);
      }

      const vehAlive = !vs.m_vehicle.IsDestroyed();
      let driverAlive = true;
      let driverMounted = false;
      let aliveOcc = 0;
      let mountedOcc = 0;
      let carReady = true;

      let s = 0;
      while s < 4 {
        if vs.m_seatOccupied[s] {
          let obj = vs.m_seatObjs[s];
          if IsDefined(obj) {
            let puppet = obj as ScriptedPuppet;
            const alive = !IsDefined(puppet) || !puppet.IsDead() && !puppet.IsIncapacitated();
            if s == 0 {
              driverAlive = alive;
            }
            if alive {
              aliveOcc += 1;
              if VehicleComponent.IsMountedToVehicle(game, obj) {
                mountedOcc += 1;
                if s == 0 {
                  driverMounted = true;
                }
              } else {
                carReady = false;
              }
            }
          } else {
            // Still waiting on plugin stub entity resolution.
            if vs.m_spawnAgeSec < 6.0 {
              aliveOcc += 1;
              carReady = false;
            } else if s == 0 {
              driverAlive = false;
            }
          }
        }
        s += 1;
      }

      // A car is ready to drive once its full crew is mounted OR its driver is
      // mounted and 3.5 s spawn grace has passed.
      vs.m_carReadyToDrive = carReady || driverMounted && vs.m_spawnAgeSec >= 3.5;

      NcTransitUpdateVehicleTelemetry(
        tid,
        vs.m_vehIndex,
        vPos.X,
        vPos.Y,
        vPos.Z,
        vehAlive,
        driverAlive,
        aliveOcc,
        mountedOcc
      );

      // Keep legacy binding hashes updated for diagnostics.
      NcTransitBindVehicleEntities(
        tid,
        vs.m_vehIndex,
        EntityID.IsDefined(vs.m_vehEntityId) ? Cast<Uint64>(EntityID.GetHash(vs.m_vehEntityId)) : 0ul,
        EntityID.IsDefined(vs.m_seatEntityIds[0]) ? Cast<Uint64>(EntityID.GetHash(vs.m_seatEntityIds[0])) : 0ul,
        EntityID.IsDefined(vs.m_seatEntityIds[2]) ? Cast<Uint64>(EntityID.GetHash(vs.m_seatEntityIds[2])) : 0ul
      );
    }

    // Track ambient QC pass-by distance.
    if tid
      == this.m_qcAmbientTransitId
      && minDistToPlayer < this.m_qcAmbientMinDistM {
      this.m_qcAmbientMinDistM = minDistToPlayer;
      if this.m_qcAmbientMaterialized
        && minDistToPlayer <= 45.0
        && !this.m_qcAmbientFinished {
        this.m_qcAmbientFinished = true;
        this.m_qcAmbientSummary = s"Done: ambient patrol materialized off-screen at \(FloatToStringPrec(this.m_qcAmbientSpawnDistM, 0))m and drove past within \(FloatToStringPrec(this.m_qcAmbientMinDistM, 1))m";
        NcLogInfo(s"Transit.QcAmbientPass: id=\(tid) \(this.m_qcAmbientSummary)");
      }
    }

    // 3. Stream-out hysteresis (265 m) for ambient non-raid transits when V is not riding.
    if at.m_kind
      != 3
      && !leadMountedByPlayer
      && minDistToPlayer < 9000.0
      && minDistToPlayer > 265.0 {
      NcLogInfo(
        s"Transit.StreamOut: id=\(tid) dist=\(FloatToStringPrec(minDistToPlayer, 1))m"
      );
      this.DespawnTransitAtIndex(listIdx, false);
      return;
    }

    // 4. Step the pure C++ convoy state machine.
    const status = NcTransitStepConvoy(tid, dt, leadMountedByPlayer);
    const statusChanged = status != at.m_lastStatus;
    const prevStatus = at.m_lastStatus;
    at.m_lastStatus = status;

    if statusChanged {
      NcLogInfo(
        s"Transit.StateChange: id=\(tid) \(prevStatus)->\(status) (\(NcTransitGetStatusName(tid))) playerInLead=\(leadMountedByPlayer)"
      );
    }

    // Handle terminal / transition states first. An ambient AI battle convoy
    // reaching its battle (Dismounting/HandedOff) ends like other traffic: the
    // live fight there is the battle's own slice (L30.1).
    if status == 2 || at.m_kind != 3 && (status == 7 || status == 8) {
      // Arrived (non-assault transit).
      const kindName = NcTransitGetKindName(tid);
      NcLogInfo(s"Transit.Arrived: id=\(tid) kind=\(kindName)");
      if tid == this.m_qcAmbientTransitId && !this.m_qcAmbientFinished {
        this.m_qcAmbientFinished = true;
        this.m_qcAmbientSummary = s"Done: patrol arrived after materializing off-screen at \(FloatToStringPrec(this.m_qcAmbientSpawnDistM, 0))m (min_dist=\(FloatToStringPrec(this.m_qcAmbientMinDistM, 1))m)";
      }
      if !leadMountedByPlayer {
        this.DespawnTransitAtIndex(listIdx, true);
      } else {
        this.StopAllVehicles(at, true);
        this.DetachTransitWithoutDespawn(game, listIdx, true);
      }
      return;
    }

    if status == 3 {
      // Intercepted (all cars or drivers lost).
      const kindName = NcTransitGetKindName(tid);
      NcLogInfo(s"Transit.Intercepted: id=\(tid) kind=\(kindName)");
      NeonAscendancy_ShowHudNotice(game, s"\(kindName) intercepted!");
      if tid == this.m_qcConvoyTransitId {
        this.m_qcConvoyFinished = true;
        this.m_qcConvoySummary = "Failed: raid convoy intercepted before reaching target";
      }
      this.DetachTransitWithoutDespawn(game, listIdx, true);
      return;
    }

    if status == 4 {
      // Cancelled.
      this.DespawnTransitAtIndex(listIdx, true);
      return;
    }

    // Periodic diagnostic telemetry during approach / pickup / en-route so stalled cars or door states are visible.
    if status == 5 || status == 6 || status == 1 {
      at.m_diagTimerSec += dt;
      if at.m_diagTimerSec >= 4.0 {
        at.m_diagTimerSec = 0.0;
        let summary = "";
        for dvs in at.m_vehicles {
          if !IsDefined(dvs) {
            continue;
          }
          let stopDist = -1.0;
          let spdKph = -1.0;
          let frState = -1;
          let frNpc = false;
          let cmdSt = -1;
          let execCmd = false;
          let vehOn = false;
          let engOn = false;
          let prk = false;
          let tphys = false;
          let tslot = false;
          let vx = 0.0;
          let vy = 0.0;
          if IsDefined(dvs.m_vehicle) {
            const vp = dvs.m_vehicle.GetWorldPosition();
            vx = vp.X;
            vy = vp.Y;
            const sp = Vector4(
              NcTransitGetVehicleStopX(tid, dvs.m_vehIndex),
              NcTransitGetVehicleStopY(tid, dvs.m_vehIndex),
              NcTransitGetVehicleStopZ(tid, dvs.m_vehIndex),
              1.0
            );
            stopDist = Vector4.Distance2D(vp, sp);
            spdKph = dvs.m_vehicle.GetCurrentSpeed();
            execCmd = dvs.m_vehicle.IsExecutingAnyCommand();
            vehOn = dvs.m_vehicle.IsVehicleTurnedOn();
            engOn = dvs.m_vehicle.IsEngineTurnedOn();
            prk = dvs.m_vehicle.IsVehicleParked();
            tphys = dvs.m_vehicle.IsInTrafficPhysicsState();
            tslot = dvs.m_vehicle.HasTrafficSlot();
            let dai = dvs.m_vehicle.GetAIComponent();
            if IsDefined(dai) && IsDefined(dvs.m_activeDriveCmd) {
              cmdSt = EnumInt(dai.GetCommandState(dvs.m_activeDriveCmd));
            }
            let dvps = dvs.m_vehicle.GetVehiclePS();
            if IsDefined(dvps) {
              frState = EnumInt(dvps.GetDoorInteractionState(EVehicleDoor.seat_front_right));
              frNpc = dvps.IsSlotOccupiedByNPC(n"seat_front_right");
            }
          }
          let mnt = 0;
          let occTot = 0;
          let ds = 0;
          while ds < 4 {
            if dvs.m_seatOccupied[ds] {
              occTot += 1;
              if IsDefined(dvs.m_seatObjs[ds])
                && VehicleComponent.IsMountedToVehicle(game, dvs.m_seatObjs[ds]) {
                mnt += 1;
              }
            }
            ds += 1;
          }
          summary
            += (StrLen(summary) > 0 ? " | " : "")
              + s"v\(dvs.m_vehIndex):veh=\(IsDefined(dvs.m_vehicle)) ready=\(dvs.m_carReadyToDrive) drv=\(dvs.m_driveStarted) esc=\(dvs.m_driveEscStage) cmdSt=\(cmdSt) exec=\(execCmd) on=\(vehOn) eng=\(engOn) prk=\(prk) tphys=\(tphys) tslot=\(tslot) stopD=\(FloatToStringPrec(stopDist, 1))m spd=\(FloatToStringPrec(spdKph, 1)) cmdSpd=\(FloatToStringPrec(NcTransitGetVehicleLookaheadSpeed(tid, dvs.m_vehIndex), 1)) gap=\(FloatToStringPrec(NcTransitGetVehicleSignedGap(tid, dvs.m_vehIndex), 1))m hold=\(NcTransitGetVehicleHoldingForHeadway(tid, dvs.m_vehIndex)) pos=(\(FloatToStringPrec(vx, 1)),\(FloatToStringPrec(vy, 1))) mnt=\(mnt)/\(occTot) reach=\(NcTransitGetVehicleReachedStop(tid, dvs.m_vehIndex)) frDoor=\(frState) frNpc=\(frNpc)";
        }
        NcLogInfo(
          s"Transit.ApproachDiag: id=\(tid) st=\(status) pace=\(NcTransitGetPace(tid)) [\(summary)]"
        );
      }
    }

    // 5. WaitingForPlayer (status == 6): brake cars curbside, unlock ONLY Car 0 FR, pin Car 0.
    if status == 6 {
      for vs in at.m_vehicles {
        if !IsDefined(vs) || !IsDefined(vs.m_vehicle) {
          continue;
        }
        const reached = NcTransitGetVehicleReachedStop(tid, vs.m_vehIndex);
        if vs.m_vehIndex == 0 || reached {
          this.StopVehicleSmoothly(vs, false, true);
          vs.m_vehicle.TurnEngineOn(true);
        } else if vs.m_carReadyToDrive {
          this.DriveVehicleAlongLookahead(at, vs, dt);
        }
        if vs.m_vehIndex == 0 {
          // Verify InitialVehcileSetup()'s async LockAll did not overwrite seat_front_right.
          let vps0 = vs.m_vehicle.GetVehiclePS();
          const needReapply = IsDefined(vps0)
            && NotEquals(
              vps0.GetDoorInteractionState(EVehicleDoor.seat_front_right),
              VehicleDoorInteractionState.Available
            );
          this.ApplyVehicleDoorPolicy(game, vs, 2, needReapply);
          this.EnsurePickupMappin(game, at, vs.m_vehicle);
        } else {
          this.ApplyVehicleDoorPolicy(game, vs, 1, false);
        }
      }
      if !at.m_waitHudShown {
        at.m_waitHudShown = true;
        NeonAscendancy_ShowHudNotice(
          game,
          at.m_pickupAtRoad || at.m_originNodeId <= 0 ? "Raid squad pulled up nearby \u{2014} get in the front passenger seat." : s"Raid squad arrived at \(NcGarrisonGetNodeDisplayName(at.m_originNodeId)) \u{2014} get in the front passenger seat."
        );
      }
      return;
    }

    // Leaving WaitingForPlayer -> Materialized (en route to target): remove pin & reset drives.
    if prevStatus == 6 && status == 1 {
      this.ClearPickupMappin(game, at);
      for vs in at.m_vehicles {
        if IsDefined(vs) {
          vs.m_driveStarted = false;
          vs.m_driveStopped = false;
          vs.m_hasDriveTarget = false;
          vs.m_activeDriveCmd = null;
          vs.m_driveReissueCount = 0;
          vs.m_driveReissueCooldownSec = 0.0;
          vs.m_driveStallAgeSec = 0.0;
          vs.m_driveEscStage = 0;
          vs.m_joinTrafficWaitSec = 0.0;
          vs.m_hasDriveProgressPos = false;
          vs.m_driveCleanTravelSec = 0.0;
          vs.m_lastDriveSpeed = 0.0;
          vs.m_lastDriveMinSpeed = 0.0;
          vs.m_lastClearTraffic = false;
        }
      }
      if !at.m_enRouteHudShown {
        at.m_enRouteHudShown = true;
        NeonAscendancy_ShowHudNotice(
          game,
          leadMountedByPlayer ? s"Rolling out to \(NcGarrisonGetNodeDisplayName(at.m_destNodeId))! Press [V] to speed up." : s"Rolling out to \(NcGarrisonGetNodeDisplayName(at.m_destNodeId))!"
        );
      }
    }

    // 6. StagingApproach (5) or Materialized (1): drive along per-vehicle road-graph lookaheads.
    if status == 5 || status == 1 {
      // Pre-stream target node garrison as an assault convoy nears its destination.
      if at.m_kind == 3 && status == 1 && !at.m_destStreamed && at.m_destNodeId > 0 {
        if ArraySize(at.m_vehicles)
          > 0
          && IsDefined(at.m_vehicles[0])
          && at.m_vehicles[0].m_hasLastKnownPos {
          const stopPos = Vector4(
            NcTransitGetVehicleStopX(tid, 0),
            NcTransitGetVehicleStopY(tid, 0),
            NcTransitGetVehicleStopZ(tid, 0),
            1.0
          );
          if Vector4.Distance(at.m_vehicles[0].m_lastKnownPos, stopPos) <= 155.0 {
            at.m_destStreamed = true;
            this.EnsureGarrisonStreamed(game, at.m_destNodeId);
          }
        }
      }

      for vs in at.m_vehicles {
        if !IsDefined(vs)
          || !IsDefined(vs.m_vehicle)
          || vs.m_vehicle.IsDestroyed()
          || !vs.m_carReadyToDrive {
          continue;
        }
        if NcTransitGetVehicleReachedStop(tid, vs.m_vehIndex) {
          const isAssaultEnRoute = status == 1 && at.m_kind == 3;
          this.StopVehicleSmoothly(vs, isAssaultEnRoute, true);
          if isAssaultEnRoute {
            if vs.m_vehIndex == 0 && at.m_playerInSquad {
              this.ApplyVehicleDoorPolicy(game, vs, 2, false);
            }
            if NcTransitGetVehicleDismountReleased(tid, vs.m_vehIndex) {
              if !at.m_dismountHudShown {
                at.m_dismountHudShown = true;
                NeonAscendancy_ShowHudNotice(
                  game,
                  s"Arrived at \(NcGarrisonGetNodeDisplayName(at.m_destNodeId)) \u{2014} squad dismounting!"
                );
              }
              this.CommandVehicleCrewDismount(game, vs, dt);
            }
          }
        } else {
          this.DriveVehicleAlongLookahead(at, vs, dt);
        }
      }
      return;
    }

    // 7. Dismounting (7): park arrived cars and stagger animated dismounts; any
    //    unarrived car keeps driving until it reaches the disembark location.
    if status == 7 {
      this.ClearPickupMappin(game, at);
      if !at.m_destStreamed && at.m_destNodeId > 0 {
        at.m_destStreamed = true;
        this.EnsureGarrisonStreamed(game, at.m_destNodeId);
      }
      if !at.m_dismountHudShown {
        at.m_dismountHudShown = true;
        NeonAscendancy_ShowHudNotice(
          game,
          s"Arrived at \(NcGarrisonGetNodeDisplayName(at.m_destNodeId)) \u{2014} squad dismounting!"
        );
      }
      for vs in at.m_vehicles {
        if !IsDefined(vs) || !IsDefined(vs.m_vehicle) {
          continue;
        }
        const reached = NcTransitGetVehicleReachedStop(tid, vs.m_vehIndex);
        const released = NcTransitGetVehicleDismountReleased(tid, vs.m_vehIndex);
        if !reached
          && !released
          && !vs.m_vehicle.IsDestroyed()
          && vs.m_carReadyToDrive {
          this.DriveVehicleAlongLookahead(at, vs, dt);
          continue;
        }
        this.StopVehicleSmoothly(vs, true, true);
        if vs.m_vehIndex == 0 && at.m_playerInSquad {
          this.ApplyVehicleDoorPolicy(game, vs, 2, false);
        }
        if released {
          this.CommandVehicleCrewDismount(game, vs, dt);
        }
      }
      return;
    }

    // 8. HandedOff (8): adopt all live dismounted NPC EntityIDs into AssaultSystem!
    if status == 8 {
      this.ExecuteRaidHandoff(game, at, listIdx);
      return;
    }
  }

  // =========================================================================
  // Crew Resolution, Mounting, Driving, Doors, Dismounting, and Raid Handoff
  // =========================================================================
  private final func ResolveAndMountCrew(
    game: GameInstance,
    player: ref<GameObject>,
    at: ref<NeonAscendancy_ActiveTransit>,
    dt: Float
  ) -> Void {
    const canMount = at.m_lastStatus != 7 && at.m_lastStatus != 8;
    let stats = GameInstance.GetStatsSystem(game);
    const playerFac = NcMapGetPlayerFactionId();
    const friendlyToV = at.m_playerInSquad || playerFac > 0 && playerFac == at.m_factionId;
    let paa = IsDefined(player) ? player.GetAttitudeAgent() : null;

    for vs in at.m_vehicles {
      if !IsDefined(vs) {
        continue;
      }
      const carCanMount = canMount
        && !NcTransitGetVehicleDismountReleased(at.m_transitId, vs.m_vehIndex);
      let s = 0;
      while s < 4 {
        if !vs.m_seatOccupied[s] {
          s += 1;
          continue;
        }
        let obj = vs.m_seatObjs[s];
        if !IsDefined(obj) && EntityID.IsDefined(vs.m_seatEntityIds[s]) {
          obj = GameInstance.FindEntityByID(game, vs.m_seatEntityIds[s]) as GameObject;
          if IsDefined(obj) {
            vs.m_seatObjs[s] = obj;
          }
        }
        if IsDefined(obj) && !vs.m_seatConfigured[s] {
          vs.m_seatConfigured[s] = true;
          const pwr = vs.m_seatPowerLevels[s];
          if IsDefined(stats) && pwr > 0 {
            const sid = Cast<StatsObjectID>(obj.GetEntityID());
            stats.RemoveAllModifiers(sid, gamedataStatType.PowerLevel);
            stats
              .AddModifier(
                sid,
                RPGManager
                  .CreateStatModifier(
                    gamedataStatType.PowerLevel,
                    gameStatModifierType.Additive,
                    Cast<Float>(pwr)
                  )
              );
          }
          if IsDefined(paa) {
            let aa = obj.GetAttitudeAgent();
            if IsDefined(aa) {
              aa
                .SetAttitudeTowards(
                  paa,
                  friendlyToV ? EAIAttitude.AIA_Friendly : EAIAttitude.AIA_Neutral
                );
            }
          }
        }
        if carCanMount
          && IsDefined(obj)
          && IsDefined(vs.m_vehicle)
          && !vs.m_vehicle.IsDestroyed() {
          let puppet = obj as ScriptedPuppet;
          const alive = !IsDefined(puppet) || !puppet.IsDead() && !puppet.IsIncapacitated();
          if alive && !VehicleComponent.IsMountedToVehicle(game, obj) {
            // Issue instant mount (and retry if the vehicle wasn't ready on the first frame).
            this
              .MountActorToVehicle(game, vs.m_vehicle, obj, this.SeatNameForIndex(s), true);
            vs.m_seatMountSent[s] = true;
          }
        }
        s += 1;
      }

      if canMount
        && vs.m_vehIndex == 0
        && at.m_pendingAutoMountPlayer
        && IsDefined(vs.m_vehicle)
        && vs.m_seatMountSent[0] {
        this
          .MountActorToVehicle(game, vs.m_vehicle, player, n"seat_front_right", true);
        at.m_pendingAutoMountPlayer = false;
      }
    }
  }

  private final func DriveVehicleAlongLookahead(
    at: ref<NeonAscendancy_ActiveTransit>,
    vs: ref<NeonAscendancy_TransitVehicleState>,
    dt: Float
  ) -> Void {
    let wheeled = vs.m_vehicle as WheeledObject;
    if !IsDefined(wheeled) {
      return;
    }
    const tid = at.m_transitId;
    const lx = NcTransitGetVehicleLookaheadX(tid, vs.m_vehIndex);
    const ly = NcTransitGetVehicleLookaheadY(tid, vs.m_vehIndex);
    const lz = NcTransitGetVehicleLookaheadZ(tid, vs.m_vehIndex);
    const spd = NcTransitGetVehicleLookaheadSpeed(tid, vs.m_vehIndex);
    const minSpd = NcTransitGetVehicleLookaheadMinSpeed(tid, vs.m_vehIndex);
    const clearTraffic = NcTransitGetVehicleClearTraffic(tid, vs.m_vehIndex);
    const holding = NcTransitGetVehicleHoldingForHeadway(tid, vs.m_vehIndex);
    const signedGap = NcTransitGetVehicleSignedGap(tid, vs.m_vehIndex);
    const targetVec = Vector4(lx, ly, lz, 1.0);
    let ai = wheeled.GetAIComponent();

    if vs.m_driveReissueCooldownSec > 0.0 {
      vs.m_driveReissueCooldownSec = MaxF(0.0, vs.m_driveReissueCooldownSec - dt);
    }

    // Hard headway hold (trailing car is waiting behind a stopped/slow predecessor
    // or accidentally pulled alongside/ahead): cancel active drive cleanly, tap
    // brakes briefly if moving fast so it doesn't coast 30 m in neutral past Car 0,
    // and keep engine on for immediate smooth resume.
    if holding && spd < 1.0 {
      vs.m_driveStallAgeSec = 0.0;
      vs.m_hasDriveProgressPos = false;
      vs.m_driveCleanTravelSec = 0.0;
      if vs.m_driveStarted {
        const holdEntrySpd = AbsF(wheeled.GetCurrentSpeed());
        this.StopVehicleSmoothly(vs, false, false);
        if holdEntrySpd > 3.5 {
          wheeled.ForceBrakesUntilStoppedOrFor(1.2);
        }
        wheeled.TurnEngineOn(true);
      }
      return;
    }

    // If stage 1 sent AIVehicleJoinTrafficCommand to bind a TrafficSlot, wait up to
    // 1.0 s (exits on first tick once HasTrafficSlot() flips true — typically 0.25 s),
    // then hand cleanly back to DriveToPointAutonomous with zero physics jolt.
    if vs.m_joinTrafficWaitSec > 0.0 {
      vs.m_joinTrafficWaitSec = MaxF(0.0, vs.m_joinTrafficWaitSec - dt);
      if !wheeled.HasTrafficSlot() && vs.m_joinTrafficWaitSec > 0.0 {
        return;
      }
      NcLogInfo(
        s"Transit.DriveJoinTrafficDone: id=\(tid) vi=\(vs.m_vehIndex) tslot=\(wheeled.HasTrafficSlot()) tphys=\(wheeled.IsInTrafficPhysicsState()) exec=\(wheeled.IsExecutingAnyCommand()) spd=\(FloatToStringPrec(wheeled.GetCurrentSpeed(), 1))"
      );
      if IsDefined(ai) {
        ai
          .CancelOrInterruptCommand(n"AIVehicleJoinTrafficCommand", false, true);
      }
      vs.m_joinTrafficWaitSec = 0.0;
      vs.m_driveStarted = false;
      vs.m_activeDriveCmd = null;
    }

    // If a previously sent command ended before reaching the stop, re-issue cleanly.
    // Normal Success (waypoint reached) re-issues immediately without burning failure retries.
    if vs.m_driveStarted && IsDefined(ai) && IsDefined(vs.m_activeDriveCmd) {
      const cmdState = ai.GetCommandState(vs.m_activeDriveCmd);
      if NotEquals(cmdState, AICommandState.Enqueued)
        && NotEquals(cmdState, AICommandState.Executing) {
        if Equals(cmdState, AICommandState.Success) {
          vs.m_driveStarted = false;
          vs.m_activeDriveCmd = null;
        } else if vs.m_driveReissueCount < 4 && vs.m_driveReissueCooldownSec <= 0.0 {
          vs.m_driveReissueCount += 1;
          vs.m_driveReissueCooldownSec = 2.0;
          NcLogInfo(
            s"Transit.DriveCmdRetry: id=\(tid) vi=\(vs.m_vehIndex) prevState=\(EnumInt(cmdState)) retry=\(vs.m_driveReissueCount)"
          );
          vs.m_driveStarted = false;
          vs.m_activeDriveCmd = null;
        } else {
          return;
        }
      }
    }

    // Trailing cars never escalate with aggressive traffic-clearing while close
    // behind their predecessor — only when genuinely stalled far back in traffic.
    const allowEscBoost = vs.m_vehIndex == 0 || signedGap > 22.0;

    // Monitor active drive commands by actual road progress (< 3 m over 3.5 s while
    // below 2.0 m/s catches both 0-speed dead-stops and 0.5 m/s intersection wedges).
    // Stage 1 binds a real TrafficSlot via JoinTraffic (smooth, zero physics slam)
    // + gentle 2.5 m/s anti-stall creep; Stage 2 adds a mild 5 m/s nudge only if
    // still stuck; escalation resets ONLY after sustained smooth travel (6 s & 25 m).
    if vs.m_driveStarted {
      const curPos = wheeled.GetWorldPosition();
      const curSpd = AbsF(wheeled.GetCurrentSpeed());
      if !vs.m_hasDriveProgressPos {
        vs.m_driveProgressPos = curPos;
        vs.m_hasDriveProgressPos = true;
      }

      if vs.m_driveEscStage > 0 {
        if curSpd >= 4.0 && !holding {
          if vs.m_driveCleanTravelSec <= 0.0 {
            vs.m_driveCleanAnchorPos = curPos;
          }
          vs.m_driveCleanTravelSec += dt;
          if vs.m_driveCleanTravelSec
            >= 6.0
            && Vector4.Distance2D(curPos, vs.m_driveCleanAnchorPos) >= 25.0 {
            vs.m_driveEscStage = 0;
            vs.m_driveCleanTravelSec = 0.0;
          }
        } else {
          vs.m_driveCleanTravelSec = 0.0;
        }
      }

      if holding || !allowEscBoost || spd < 2.5 {
        vs.m_driveStallAgeSec = 0.0;
        vs.m_driveProgressPos = curPos;
      } else if curSpd >= 2.0 || Vector4.Distance2D(curPos, vs.m_driveProgressPos) >= 3.0 {
        vs.m_driveStallAgeSec = 0.0;
        vs.m_driveProgressPos = curPos;
      } else {
        vs.m_driveStallAgeSec += dt;
        if vs.m_driveStallAgeSec >= 3.5 {
          if vs.m_driveEscStage == 0 {
            vs.m_driveEscStage = 1;
            vs.m_driveStallAgeSec = 0.0;
            vs.m_driveCleanTravelSec = 0.0;
            NcLogInfo(
              s"Transit.DriveEscalate: id=\(tid) vi=\(vs.m_vehIndex) stage=1 (JoinTraffic + minSpeed=2.5 clearTraffic=true)"
            );
            if IsDefined(ai) {
              ai
                .CancelOrInterruptCommand(n"AIVehicleDriveToPointAutonomousCommand", false, true);
              let joinCmd = new AIVehicleJoinTrafficCommand();
              joinCmd.needDriver = false;
              joinCmd.useKinematic = true;
              ai.SendCommand(joinCmd);
              ai.ForceTickNextFrame();
            }
            vs.m_driveStarted = false;
            vs.m_activeDriveCmd = null;
            vs.m_joinTrafficWaitSec = 1.0;
            return;
          } else if vs.m_driveEscStage == 1 {
            vs.m_driveEscStage = 2;
            vs.m_driveStallAgeSec = 0.0;
            vs.m_driveCleanTravelSec = 0.0;
            NcLogInfo(
              s"Transit.DriveEscalate: id=\(tid) vi=\(vs.m_vehIndex) stage=2 (forcedStartSpeed=5 minSpeed=3 clearTraffic=true)"
            );
            if IsDefined(ai) {
              ai
                .CancelOrInterruptCommand(n"AIVehicleDriveToPointAutonomousCommand", false, true);
            }
            vs.m_driveStarted = false;
            vs.m_activeDriveCmd = null;
          } else if vs.m_driveEscStage == 2 {
            vs.m_driveEscStage = 3;
            vs.m_driveStallAgeSec = 0.0;
            const game = this.GetGameInstance();
            NcLogInfo(
              s"Transit.DriveStuckDiag: id=\(tid) vi=\(vs.m_vehIndex) qphys=\(wheeled.IsInQuestOrScenePhysicsState()) cmdDrv=\(wheeled.CommandsFromDriverEnabled()) canDrv=\(VehicleComponent.CanBeDriven(game, wheeled)) actDrv=\(VehicleComponent
                .HasActiveDriverMounted(game, wheeled.GetEntityID())) locked=\(wheeled.IsVehicleOnStateLocked()) crowd=\(wheeled.IsCrowdVehicle()) tphys=\(wheeled.IsInTrafficPhysicsState()) tslot=\(wheeled.HasTrafficSlot()) exec=\(wheeled.IsExecutingAnyCommand()) on=\(wheeled.IsVehicleTurnedOn()) eng=\(wheeled.IsEngineTurnedOn()) prk=\(wheeled.IsVehicleParked())"
            );
          }
        }
      }
    }

    // If headway spacing asks a trailing car to hold (spd near 0) before it has
    // started moving, wait a tick instead of jerking forward.
    if !vs.m_driveStarted && spd < 1.5 {
      return;
    }

    // Combine C++ pace/headway minSpeed (0 in Normal/curb/hold, ~8.5 m/s in Fast
    // open-road corners) with gentle 2.5-3.0 m/s anti-stall creep on Stage 1+.
    const escActive = vs.m_driveEscStage >= 1 && allowEscBoost;
    const nearCurb = spd <= 7.0;
    const effMaxSpd = MaxF(spd, 1.5);
    const escMinSpd = escActive && !nearCurb ? vs.m_driveEscStage >= 2 ? MinF(3.0, MaxF(spd, 2.0)) : MinF(2.5, MaxF(spd, 2.0)) : 0.0;
    const effMinSpd = nearCurb ? 0.0 : MinF(effMaxSpd, MaxF(minSpd, escMinSpd));
    const effClearTraffic = clearTraffic || escActive && !nearCurb;

    if !vs.m_driveStarted {
      // Ensure stub-spawned vehicle has power, engine, physics, brakes released, and DriverReady signal
      // (instant MountingFacility.Mount skips EnterVehicle and OnVehicleFinishedMountingEvent).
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
      cmd.targetPosition = Vector3(lx, ly, lz);
      cmd.maxSpeed = MaxF(spd, 2.0);
      cmd.minSpeed = effMinSpd;
      cmd.minimumDistanceToTarget = 1.5;
      cmd.clearTrafficOnPath = effClearTraffic;
      cmd.forcedStartSpeed = (vs.m_driveEscStage >= 2 && allowEscBoost ? 5.0 : vs.m_driveStopped || vs.m_driveEscStage == 1 ? -1.0 : at.m_initialStartSpeed);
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
      vs.m_activeDriveCmd = cmd;
      vs.m_driveStarted = true;
      vs.m_driveStopped = false;
      vs.m_hasDriveTarget = true;
      vs.m_driveProgressPos = wheeled.GetWorldPosition();
      vs.m_hasDriveProgressPos = true;
      vs.m_lastDriveTarget = targetVec;
      vs.m_lastDriveSpeed = spd;
      vs.m_lastDriveMinSpeed = effMinSpd;
      vs.m_lastClearTraffic = effClearTraffic;
      const cmdStNow = IsDefined(ai) ? EnumInt(ai.GetCommandState(cmd)) : -1;
      NcLogInfo(
        s"Transit.DriveStart: id=\(tid) vi=\(vs.m_vehIndex) st=\(at.m_lastStatus) esc=\(vs.m_driveEscStage) to=(\(FloatToStringPrec(lx, 1)),\(FloatToStringPrec(ly, 1)),\(FloatToStringPrec(lz, 1))) spd=\(FloatToStringPrec(spd, 1)) minSpd=\(FloatToStringPrec(effMinSpd, 1)) clr=\(effClearTraffic) gap=\(FloatToStringPrec(signedGap, 1))m sent=\(sent) ai=\(IsDefined(ai)) cmdSt=\(cmdStNow) on=\(wheeled.IsVehicleTurnedOn()) eng=\(wheeled.IsEngineTurnedOn()) prk=\(wheeled.IsVehicleParked()) tphys=\(wheeled.IsInTrafficPhysicsState()) tslot=\(wheeled.HasTrafficSlot())"
      );
      return;
    }

    // Update lookahead, headway speed, and pace boost in-place with zero cancel jolt.
    if !vs.m_hasDriveTarget
      || Vector4.Distance(targetVec, vs.m_lastDriveTarget) > 4.0
      || AbsF(spd - vs.m_lastDriveSpeed) > 1.0
      || AbsF(effMinSpd - vs.m_lastDriveMinSpeed) > 1.0
      || NotEquals(effClearTraffic, vs.m_lastClearTraffic) {
      if IsDefined(ai) {
        let upd = new DriveToPointAutonomousUpdate();
        upd.targetPosition = targetVec;
        upd.maxSpeed = effMaxSpd;
        // Pass 0.1 when lowering a previously positive minSpeed to 0 so native
        // SetDriveToPointAutonomousUpdate reliably clears the old floor even if
        // 0.0 is treated as "leave unchanged".
        upd.minSpeed = (effMinSpd > 0.0 ? effMinSpd : vs.m_lastDriveMinSpeed > 0.5 ? 0.1 : 0.0);
        upd.minimumDistanceToTarget = 1.5;
        upd.clearTrafficOnPath = effClearTraffic;
        upd.driveDownTheRoadIndefinitely = false;
        ai.SetDriveToPointAutonomousUpdate(upd);
      }
      vs.m_hasDriveTarget = true;
      vs.m_lastDriveTarget = targetVec;
      vs.m_lastDriveSpeed = spd;
      vs.m_lastDriveMinSpeed = effMinSpd;
      vs.m_lastClearTraffic = effClearTraffic;
    }
  }

  private final func StopVehicleSmoothly(
    vs: ref<NeonAscendancy_TransitVehicleState>,
    turnOffEngine: Bool,
    applyCurbBrake: Bool
  ) -> Void {
    if !IsDefined(vs) || !IsDefined(vs.m_vehicle) {
      return;
    }
    if !vs.m_driveStopped {
      let wheeled = vs.m_vehicle as WheeledObject;
      if IsDefined(wheeled) {
        let ai = wheeled.GetAIComponent();
        if IsDefined(ai) {
          ai
            .CancelOrInterruptCommand(n"AIVehicleDriveToPointAutonomousCommand", false, true);
          ai
            .CancelOrInterruptCommand(n"AIVehicleJoinTrafficCommand", false, true);
          ai.CancelOrInterruptCommand(n"AIVehicleChaseCommand", false, true);
        }
        // Apply service brakes on curb stops so arriving cars park crisply
        // instead of coasting past the embark/dropoff spot; skip during transient headway holds.
        if applyCurbBrake {
          wheeled.ForceBrakesUntilStoppedOrFor(3.0);
        }
      }
      vs.m_driveStopped = true;
      vs.m_driveStarted = false;
      vs.m_hasDriveTarget = false;
      vs.m_activeDriveCmd = null;
      vs.m_driveStallAgeSec = 0.0;
      vs.m_driveEscStage = 0;
      vs.m_joinTrafficWaitSec = 0.0;
      vs.m_hasDriveProgressPos = false;
      vs.m_driveCleanTravelSec = 0.0;
    }
    if turnOffEngine {
      vs.m_vehicle.TurnEngineOn(false);
    }
  }

  private final func StopAllVehicles(at: ref<NeonAscendancy_ActiveTransit>, turnOffEngine: Bool) -> Void {
    for vs in at.m_vehicles {
      this.StopVehicleSmoothly(vs, turnOffEngine, true);
    }
  }

  private final func QueueVehicleDoorState(
    game: GameInstance,
    vps: ref<VehicleComponentPS>,
    door: EVehicleDoor,
    available: Bool
  ) -> Void {
    // Update PS state immediately AND queue VehicleQuestChangeDoorStateEvent so
    // VehicleComponent.OnVehicleDoorInteractionStateChange refreshes InteractionComponent
    // (DetermineInteractionState) and notifies IsVehicleDoorLocked prereqs.
    vps
      .SetDoorInteractionState(
        door,
        available ? VehicleDoorInteractionState.Available : VehicleDoorInteractionState.Disabled,
        "NA_Raid"
      );
    let qEvt = new VehicleQuestChangeDoorStateEvent();
    qEvt.door = door;
    qEvt.newState = (available ? EQuestVehicleDoorState.ForceUnlock : EQuestVehicleDoorState.DisableInteraction);
    GameInstance
      .GetPersistencySystem(game)
      .QueuePSEvent(vps.GetID(), vps.GetClassName(), qEvt);
  }

  private final func ApplyVehicleDoorPolicy(
    game: GameInstance,
    vs: ref<NeonAscendancy_TransitVehicleState>,
    mode: Int32,
    forceReapply: Bool
  ) -> Void {
    if !IsDefined(vs) || !IsDefined(vs.m_vehicle) {
      return;
    }
    if !forceReapply && vs.m_doorsMode == mode {
      return;
    }
    let vps = vs.m_vehicle.GetVehiclePS();
    if !IsDefined(vps) {
      return;
    }
    const allowFrontRight = mode == 2;
    this.QueueVehicleDoorState(game, vps, EVehicleDoor.seat_front_left, false);
    this
      .QueueVehicleDoorState(game, vps, EVehicleDoor.seat_front_right, allowFrontRight);
    this.QueueVehicleDoorState(game, vps, EVehicleDoor.seat_back_left, false);
    this.QueueVehicleDoorState(game, vps, EVehicleDoor.seat_back_right, false);
    this.QueueVehicleDoorState(game, vps, EVehicleDoor.trunk, false);
    this.QueueVehicleDoorState(game, vps, EVehicleDoor.hood, false);
    vs.m_doorsMode = mode;
  }

  private final func CommandVehicleCrewDismount(game: GameInstance, vs: ref<NeonAscendancy_TransitVehicleState>, dt: Float) -> Void {
    if !IsDefined(vs) || !IsDefined(vs.m_vehicle) {
      return;
    }
    let s = 0;
    while s < 4 {
      if !vs.m_seatOccupied[s] {
        s += 1;
        continue;
      }
      let obj = vs.m_seatObjs[s];
      if !IsDefined(obj) {
        s += 1;
        continue;
      }
      let puppet = obj as ScriptedPuppet;
      if IsDefined(puppet) && (puppet.IsDead() || puppet.IsIncapacitated()) {
        s += 1;
        continue;
      }
      if !VehicleComponent.IsMountedToVehicle(game, obj) {
        s += 1;
        continue;
      }

      if !vs.m_seatUnmountSent[s] {
        // Animated exit via vanilla ExitFromVehicle task (opens door, steps out, closes door).
        // ignoreHLS = true ensures alerted raiders still dismount when spotting defenders.
        let sentAnimated = false;
        if IsDefined(puppet) {
          let ai = puppet.GetAIControllerComponent();
          if IsDefined(ai) {
            let cmd = new AIUnmountCommand();
            let data = new MountEventData();
            data.mountParentEntityId = vs.m_vehicle.GetEntityID();
            data.slotName = this.SeatNameForIndex(s);
            data.isInstant = false;
            data.ignoreHLS = true;
            cmd.mountData = data;
            ai.SendCommand(cmd);
            sentAnimated = true;
          }
        }
        if !sentAnimated {
          this.ForceInstantUnmount(game, obj);
        }
        vs.m_seatUnmountSent[s] = true;
        vs.m_seatUnmountAgeSec[s] = 0.0;
      } else {
        vs.m_seatUnmountAgeSec[s] += dt;
        // Fallback after 4.5 s if a blocked curb/door prevented animated exit.
        if vs.m_seatUnmountAgeSec[s] >= 4.5 {
          this.ForceInstantUnmount(game, obj);
          vs.m_seatUnmountAgeSec[s] = 0.0;
        }
      }
      s += 1;
    }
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

  private final func ExecuteRaidHandoff(game: GameInstance, at: ref<NeonAscendancy_ActiveTransit>, listIdx: Int32) -> Void {
    const tid = at.m_transitId;
    this.ClearPickupMappin(game, at);
    this.StopAllVehicles(at, true);

    // Collect every surviving convoy NPC ordered by squad_slot_index, ensuring
    // any straggler is instantly unmounted before AssaultSystem adopts them.
    let orderedIds: array<EntityID>;
    let maxSlot = -1;
    for vs in at.m_vehicles {
      if !IsDefined(vs) {
        continue;
      }
      let s = 0;
      while s < 4 {
        if vs.m_seatOccupied[s] && vs.m_seatSquadSlots[s] > maxSlot {
          maxSlot = vs.m_seatSquadSlots[s];
        }
        s += 1;
      }
    }

    let slot = 0;
    while slot <= maxSlot {
      for vs in at.m_vehicles {
        if !IsDefined(vs) {
          continue;
        }
        let s = 0;
        while s < 4 {
          if vs.m_seatOccupied[s] && vs.m_seatSquadSlots[s] == slot {
            let obj = vs.m_seatObjs[s];
            if IsDefined(obj) {
              if VehicleComponent.IsMountedToVehicle(game, obj) {
                this.ForceInstantUnmount(game, obj);
              }
              let puppet = obj as ScriptedPuppet;
              if !IsDefined(puppet) || !puppet.IsDead() && !puppet.IsIncapacitated() {
                ArrayPush(orderedIds, vs.m_seatEntityIds[s]);
              }
            }
          }
          s += 1;
        }
      }
      slot += 1;
    }

    let assaultSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
    let handedOff = false;
    if IsDefined(assaultSys) && ArraySize(orderedIds) > 0 {
      handedOff = assaultSys
        .StartAssaultWithExistingUnits(at.m_destNodeId, at.m_factionId, at.m_battleId, orderedIds, at.m_qcOnly);
    }

    if handedOff {
      // Keep empty raid cars parked curbside as props until the fight ends & V leaves.
      for vs in at.m_vehicles {
        if IsDefined(vs) && EntityID.IsDefined(vs.m_vehEntityId) {
          let prop = new NeonAscendancy_ParkedConvoyVehicle();
          prop.m_entityId = vs.m_vehEntityId;
          prop.m_vehicle = vs.m_vehicle;
          prop.m_nodeId = at.m_destNodeId;
          prop.m_ageSec = 0.0;
          ArrayPush(this.m_parkedProps, prop);
        }
      }
      NcTransitMarkHandedOff(tid);
      ArrayErase(this.m_transits, listIdx);
      if tid == this.m_qcConvoyTransitId {
        this.m_qcConvoyHandedOff = true;
      }
      NcLogInfo(
        s"Transit.HandedOffToAssault: id=\(tid) dest=\(NcGarrisonGetNodeCode(at.m_destNodeId)) adopted=\(ArraySize(orderedIds))"
      );
      NeonAscendancy_ShowHudNotice(game, s"Assaulting \(NcGarrisonGetNodeDisplayName(at.m_destNodeId))!");
    } else {
      NcLogInfo(
        s"Transit.HandoffFailed: id=\(tid) dest=\(NcGarrisonGetNodeCode(at.m_destNodeId)) liveCrew=\(ArraySize(orderedIds))"
      );
      if tid == this.m_qcConvoyTransitId {
        this.m_qcConvoyFinished = true;
        this.m_qcConvoySummary = s"Failed: handoff to AssaultSystem failed (liveCrew=\(ArraySize(orderedIds)))";
      } else if !at.m_qcOnly {
        NeonAscendancy_ShowHudNotice(
          game,
          s"The battle at \(NcGarrisonGetNodeDisplayName(at.m_destNodeId)) ended before your squad could join."
        );
      }
      this.DespawnTransitAtIndex(listIdx, true);
    }
  }

  // =========================================================================
  // Helpers: Mounting, Mappins, Garrison Pre-Stream, Cleanup
  // =========================================================================
  private final func SeatNameForIndex(seatIndex: Int32) -> CName {
    if seatIndex == 0 {
      return n"seat_front_left";
    }
    if seatIndex == 1 {
      return n"seat_front_right";
    }
    if seatIndex == 2 {
      return n"seat_back_left";
    }
    return n"seat_back_right";
  }

  private final func IsPlayerInVehicle(game: GameInstance, player: ref<GameObject>, vehicle: ref<VehicleObject>) -> Bool {
    if !IsDefined(player) || !IsDefined(vehicle) {
      return false;
    }
    let mountedVeh: wref<VehicleObject>;
    if VehicleComponent.GetVehicle(game, player, mountedVeh)
      && IsDefined(mountedVeh) {
      return mountedVeh.GetEntityID() == vehicle.GetEntityID();
    }
    return false;
  }

  private final func EnsurePickupMappin(
    game: GameInstance,
    at: ref<NeonAscendancy_ActiveTransit>,
    car0: ref<VehicleObject>
  ) -> Void {
    if at.m_hasPickupPin || !IsDefined(car0) {
      return;
    }
    let ms = GameInstance.GetMappinSystem(game);
    if !IsDefined(ms) {
      return;
    }
    let data: MappinData;
    data.mappinType = t"Mappins.QuestStaticMappinDefinition";
    data.variant = gamedataMappinVariant.CustomPositionVariant;
    data.active = true;
    data.visibleThroughWalls = true;
    data.debugCaption = "NA_CONVOY_PICKUP";
    at.m_pickupPinId = ms.RegisterMappinWithObject(data, car0, n"vehMappin");
    ms.SetMappinActive(at.m_pickupPinId, true);
    at.m_hasPickupPin = true;
  }

  private final func ClearPickupMappin(game: GameInstance, at: ref<NeonAscendancy_ActiveTransit>) -> Void {
    if !IsDefined(at) || !at.m_hasPickupPin {
      return;
    }
    if GameInstance.IsValid(game) {
      let ms = GameInstance.GetMappinSystem(game);
      if IsDefined(ms) {
        ms.UnregisterMappin(at.m_pickupPinId);
      }
    }
    at.m_hasPickupPin = false;
  }

  private final func EnsureGarrisonStreamed(game: GameInstance, nodeId: Int32) -> Void {
    let garrisonSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem") as NeonAscendancy_GarrisonSystem;
    if IsDefined(garrisonSys) && !garrisonSys.IsNodeStreamed(nodeId) {
      garrisonSys.ForceRestreamNode(nodeId);
    }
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

  private final func FindActiveTransit(transitId: Int32) -> ref<NeonAscendancy_ActiveTransit> {
    for at in this.m_transits {
      if IsDefined(at) && at.m_transitId == transitId {
        return at;
      }
    }
    return null;
  }

  private final func DespawnTransitById(transitId: Int32, cancelInLedger: Bool) -> Void {
    let i = ArraySize(this.m_transits) - 1;
    while i >= 0 {
      if IsDefined(this.m_transits[i])
        && this.m_transits[i].m_transitId == transitId {
        this.DespawnTransitAtIndex(i, cancelInLedger);
        return;
      }
      i -= 1;
    }
    if cancelInLedger {
      NcTransitCancel(transitId);
    }
  }

  private final func DespawnTransitAtIndex(listIdx: Int32, cancelInLedger: Bool) -> Void {
    if listIdx < 0 || listIdx >= ArraySize(this.m_transits) {
      return;
    }
    let at = this.m_transits[listIdx];
    const game = this.GetGameInstance();
    if IsDefined(at) {
      this.ClearPickupMappin(game, at);
      for vs in at.m_vehicles {
        if !IsDefined(vs) {
          continue;
        }
        // Despawn plugin-spawned crew symmetrically via NcDespawnCharacter.
        let s = 0;
        while s < 4 {
          if EntityID.IsDefined(vs.m_seatEntityIds[s]) {
            if GameInstance.IsValid(game) && IsDefined(vs.m_seatObjs[s]) {
              this.ForceInstantUnmount(game, vs.m_seatObjs[s]);
            }
            NcDespawnCharacter(vs.m_seatEntityIds[s]);
          }
          s += 1;
        }
        // Despawn plugin-spawned vehicle symmetrically via NcDespawnVehicle.
        if EntityID.IsDefined(vs.m_vehEntityId) {
          NcDespawnVehicle(vs.m_vehEntityId);
        }
      }
      if at.m_transitId > 0 {
        if cancelInLedger {
          NcTransitCancel(at.m_transitId);
        } else {
          NcTransitDematerialize(at.m_transitId);
        }
      }
    }
    ArrayErase(this.m_transits, listIdx);
  }

  private final func DetachTransitWithoutDespawn(game: GameInstance, listIdx: Int32, moveVehiclesToProps: Bool) -> Void {
    if listIdx < 0 || listIdx >= ArraySize(this.m_transits) {
      return;
    }
    let at = this.m_transits[listIdx];
    if IsDefined(at) {
      this.ClearPickupMappin(game, at);
      if moveVehiclesToProps {
        for vs in at.m_vehicles {
          if IsDefined(vs) && EntityID.IsDefined(vs.m_vehEntityId) {
            let prop = new NeonAscendancy_ParkedConvoyVehicle();
            prop.m_entityId = vs.m_vehEntityId;
            prop.m_vehicle = vs.m_vehicle;
            prop.m_nodeId = at.m_destNodeId;
            prop.m_ageSec = 0.0;
            ArrayPush(this.m_parkedProps, prop);
          }
        }
      }
    }
    ArrayErase(this.m_transits, listIdx);
  }

  private final func DespawnAllTransits(cancelInLedger: Bool) -> Void {
    while ArraySize(this.m_transits) > 0 {
      this
        .DespawnTransitAtIndex(ArraySize(this.m_transits) - 1, cancelInLedger);
    }
  }

  private final func PruneParkedProps(game: GameInstance, pPos: Vector4, dt: Float) -> Void {
    if ArraySize(this.m_parkedProps) == 0 {
      return;
    }
    let assaultSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
    const raidActive = IsDefined(assaultSys) && assaultSys.IsAssaultActive();
    let cam = GameInstance.GetCameraSystem(game);

    let i = ArraySize(this.m_parkedProps) - 1;
    while i >= 0 {
      let prop = this.m_parkedProps[i];
      if !IsDefined(prop) {
        ArrayErase(this.m_parkedProps, i);
        i -= 1;
        continue;
      }
      prop.m_ageSec += dt;
      let veh = prop.m_vehicle;
      if !IsDefined(veh) {
        if EntityID.IsDefined(prop.m_entityId) {
          NcDespawnVehicle(prop.m_entityId);
        }
        ArrayErase(this.m_parkedProps, i);
        i -= 1;
        continue;
      }
      const dist = Vector4.Distance(pPos, veh.GetWorldPosition());
      const onScreen = IsDefined(cam) && cam.IsInCameraFrustum(veh, 2.5, 1.0);
      if !raidActive
        && (!onScreen && dist > 80.0 || dist > 180.0 || prop.m_ageSec > 300.0) {
        if EntityID.IsDefined(prop.m_entityId) {
          NcDespawnVehicle(prop.m_entityId);
        }
        ArrayErase(this.m_parkedProps, i);
      }
      i -= 1;
    }
  }

  private final func ClearParkedProps(despawnNow: Bool) -> Void {
    if despawnNow {
      for prop in this.m_parkedProps {
        if IsDefined(prop) && EntityID.IsDefined(prop.m_entityId) {
          NcDespawnVehicle(prop.m_entityId);
        }
      }
    }
    ArrayClear(this.m_parkedProps);
  }

  // =========================================================================
  // Passenger Convoy Pace Command ([V] while riding shotgun in Car 0)
  // =========================================================================
  private final func FindPlayerPaceConvoy(game: GameInstance, player: ref<GameObject>) -> ref<NeonAscendancy_ActiveTransit> {
    if !GameInstance.IsValid(game) || !IsDefined(player) {
      return null;
    }
    for at in this.m_transits {
      if !IsDefined(at)
        || at.m_lastStatus != 1 && at.m_lastStatus != 6
        || ArraySize(at.m_vehicles) == 0
        || !IsDefined(at.m_vehicles[0])
        || !IsDefined(at.m_vehicles[0].m_vehicle) {
        continue;
      }
      if this.IsPlayerInVehicle(game, player, at.m_vehicles[0].m_vehicle) {
        return at;
      }
    }
    return null;
  }

  public final func IsPlayerRidingPaceConvoy(player: ref<GameObject>) -> Bool {
    const game = this.GetGameInstance();
    return IsDefined(this.FindPlayerPaceConvoy(game, player));
  }

  public final func CyclePlayerConvoyPace(player: ref<GameObject>) -> Bool {
    const game = this.GetGameInstance();
    let at = this.FindPlayerPaceConvoy(game, player);
    if !IsDefined(at) {
      return false;
    }
    // Debounce 0.35 s so dual-context CallVehicle input events never double-toggle.
    const nowSec = EngineTime.ToFloat(GameInstance.GetSimTime(game));
    if this.m_hasPaceChangeTime && AbsF(nowSec - this.m_lastPaceChangeSec) < 0.35 {
      return true;
    }
    this.m_hasPaceChangeTime = true;
    this.m_lastPaceChangeSec = nowSec;

    const tid = at.m_transitId;
    const nextTier = (NcTransitGetPace(tid) + 1) % 2;
    if !NcTransitSetPace(tid, nextTier) {
      return false;
    }

    // Apply the updated convoy pace immediately across EVERY vehicle in the convoy.
    if at.m_lastStatus == 1 {
      for vs in at.m_vehicles {
        if IsDefined(vs)
          && IsDefined(vs.m_vehicle)
          && !vs.m_vehicle.IsDestroyed()
          && vs.m_carReadyToDrive
          && !NcTransitGetVehicleReachedStop(tid, vs.m_vehIndex) {
          // Force an immediate in-place DriveToPointAutonomousUpdate on every vehicle.
          vs.m_hasDriveTarget = false;
          this.DriveVehicleAlongLookahead(at, vs, 0.0);
          NcLogInfo(
            s"Transit.PaceApplied: id=\(tid) vi=\(vs.m_vehIndex) pace=\(nextTier) cmdSpd=\(FloatToStringPrec(NcTransitGetVehicleLookaheadSpeed(tid, vs.m_vehIndex), 1)) minSpd=\(FloatToStringPrec(NcTransitGetVehicleLookaheadMinSpeed(tid, vs.m_vehIndex), 1)) clr=\(NcTransitGetVehicleClearTraffic(tid, vs.m_vehIndex)) gap=\(FloatToStringPrec(NcTransitGetVehicleSignedGap(tid, vs.m_vehIndex), 1))m"
          );
        }
      }
    }

    this.ShowPaceInputHint(game, nextTier);
    GameInstance.GetAudioSystem(game).Play(n"ui_menu_onpress");

    const msg = nextTier == 1 ? "Driver: Picking up the pace! (Fast)" : "Driver: Easing back to normal speed. (Normal)";
    NeonAscendancy_ShowHudNotice(game, msg);
    NcLogInfo(s"Transit.PaceChanged: id=\(tid) pace=\(nextTier)");
    return true;
  }

  private final func SyncPaceInputHint(game: GameInstance, player: ref<GameObject>) -> Void {
    let at = this.FindPlayerPaceConvoy(game, player);
    if IsDefined(at) {
      const tier = NcTransitGetPace(at.m_transitId);
      if !this.m_paceHintVisible || this.m_paceHintTier != tier {
        this.ShowPaceInputHint(game, tier);
      }
    } else if this.m_paceHintVisible {
      this.ClearPaceInputHint(game);
    }
  }

  private final func ShowPaceInputHint(game: GameInstance, tier: Int32) -> Void {
    if !GameInstance.IsValid(game) {
      return;
    }
    let data: InputHintData;
    data.action = n"CallVehicle";
    data.source = n"NA_ConvoyPace";
    data.sortingPriority = 1;
    data.holdIndicationType = inkInputHintHoldIndicationType.Press;
    data.localizedLabel = (tier == 1 ? "Convoy Pace: Fast (Slow Down)" : "Convoy Pace: Normal (Speed Up)");
    let evt = new UpdateInputHintEvent();
    evt.data = data;
    evt.show = true;
    evt.targetHintContainer = n"GameplayInputHelper";
    GameInstance.GetUISystem(game).QueueEvent(evt);
    this.m_paceHintVisible = true;
    this.m_paceHintTier = tier;
  }

  private final func ClearPaceInputHint(game: GameInstance) -> Void {
    if !this.m_paceHintVisible {
      return;
    }
    if GameInstance.IsValid(game) {
      let evt = new DeleteInputHintBySourceEvent();
      evt.source = n"NA_ConvoyPace";
      evt.targetHintContainer = n"GameplayInputHelper";
      GameInstance.GetUISystem(game).QueueEvent(evt);
    }
    this.m_paceHintVisible = false;
    this.m_paceHintTier = 0;
  }

  private final func ResetQcState() -> Void {
    this.m_qcConvoyTransitId = 0;
    this.m_qcConvoyHandedOff = false;
    this.m_qcConvoyFinished = false;
    this.m_qcConvoySpawnDistM = 0.0;
    this.m_qcConvoySpawnHidden = false;
    this.m_qcConvoySummary = "";
    this.m_qcAmbientTransitId = 0;
    this.m_qcAmbientMaterialized = false;
    this.m_qcAmbientFinished = false;
    this.m_qcAmbientSpawnDistM = 0.0;
    this.m_qcAmbientMinDistM = 9999.0;
    this.m_qcAmbientSummary = "";
  }
}

// Intercepts CallVehicle ([V]) ONLY while V is riding shotgun in an active
// Neon Ascendancy convoy (where vanilla vehicle summoning is disabled) to
// toggle convoy driving pace (Normal <-> Fast) across every convoy vehicle.
// Intentionally skips wrappedMethod for CallVehicle while riding in a convoy
// so vanilla ProcessCallVehicleAction does not flash a failed-summon warning.
@wrapMethod(PlayerPuppet)
protected cb func OnAction(action: ListenerAction, consumer: ListenerActionConsumer) -> Bool {
  if Equals(ListenerAction.GetName(action), n"CallVehicle") {
    const game = this.GetGame();
    if GameInstance.IsValid(game) {
      let transitSys = GameInstance
        .GetScriptableSystemsContainer(game)
        .Get(n"NeonAscendancy.World.NeonAscendancy_TransitSystem") as NeonAscendancy_TransitSystem;
      if IsDefined(transitSys) && transitSys.IsPlayerRidingPaceConvoy(this) {
        const actType = ListenerAction.GetType(action);
        ListenerActionConsumer.Consume(consumer);
        if Equals(actType, gameinputActionType.BUTTON_PRESSED) {
          ListenerActionConsumer.DontSendReleaseEvent(consumer);
          transitSys.CyclePlayerConvoyPace(this);
        }
        return true;
      }
    }
  }
  return wrappedMethod(action, consumer);
}

