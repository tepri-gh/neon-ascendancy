module NeonAscendancy.World

import NeonAscendancy.Core.*
import NeonAscendancy.Sandbox.*

public class NeonAscendancy_TransitSpawnResult extends ScriptableSystemRequest {
  public let result: SpawnRequestResult;
}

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
  public let m_driverEntityId: EntityID;
  public let m_driver: wref<GameObject>;
  public let m_escortEntityId: EntityID;
  public let m_escort: wref<GameObject>;
  public let m_driverMounted: Bool;
  public let m_escortMounted: Bool;
  public let m_driveStarted: Bool;
}

// Thin redscript adapter for the Road-Chunk Vehicle Transit Ledger
// (native/lib/sim/transit.{hpp,cpp}). Handles 1-car transits (VIPs, couriers,
// patrols) and multi-vehicle convoys through the same primitive, including
// passenger-seat riding for V.
public class NeonAscendancy_TransitSystem extends ScriptableSystem {
  private let m_tickerRunning: Bool;
  private let m_activeTransitId: Int32;
  private let m_pendingPlayerMount: Bool;
  private let m_hasDriveTarget: Bool;
  private let m_lastDriveTarget: Vector4;
  private let m_pendingReqIds: array<Uint32>;
  private let m_pendingVehIndices: array<Int32>;
  private let m_pendingRoles: array<Int32>;
  // 0=vehicle, 1=driver, 2=escort/vip
  private let m_vehicles: array<ref<NeonAscendancy_TransitVehicleState>>;

  public func OnDetach() -> Void {
    this.m_tickerRunning = false;
    this.DespawnActiveTransit(true);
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

  public final func OwnsRequest(requestId: Uint32) -> Bool {
    return ArrayContains(this.m_pendingReqIds, requestId);
  }

  public const final func GetActiveTransitId() -> Int32 {
    return this.m_activeTransitId;
  }

  public const final func GetActiveStatusName() -> String {
    if this.m_activeTransitId <= 0 {
      return "None";
    }
    return NcTransitGetStatusName(this.m_activeTransitId);
  }

  public const final func GetActiveKindName() -> String {
    if this.m_activeTransitId <= 0 {
      return "None";
    }
    return NcTransitGetKindName(this.m_activeTransitId);
  }

  public const final func GetActiveProgressPct() -> Int32 {
    if this.m_activeTransitId <= 0 {
      return 0;
    }
    return NcTransitGetProgressPct(this.m_activeTransitId);
  }

  public const final func GetActiveVehicleCount() -> Int32 {
    if this.m_activeTransitId <= 0 {
      return 0;
    }
    return NcTransitGetVehicleCount(this.m_activeTransitId);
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
    this.DespawnActiveTransit(true);
    this.m_pendingPlayerMount = mountPlayerAsPassenger;
    this.MaterializeTransit(game, tid);
    this.EnsureTickerRunning();
    return tid;
  }

  // Schedules an offscreen abstract transit between two territory nodes.
  // It travels cheaply along the road graph and materializes automatically if V approaches.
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

  // Mounts V directly into the front passenger seat (seat_front_right) of the active lead vehicle.
  public final func MountPlayerInActiveLead() -> Bool {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || ArraySize(this.m_vehicles) == 0 {
      return false;
    }
    let lead = this.m_vehicles[0];
    if !IsDefined(lead) || !IsDefined(lead.m_vehicle) {
      this.m_pendingPlayerMount = true;
      return false;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    if !IsDefined(player) {
      return false;
    }
    this
      .MountActorToVehicle(game, lead.m_vehicle, player, n"seat_front_right", true);
    this.m_pendingPlayerMount = false;
    return true;
  }

  public final func CancelActiveTransit() -> Void {
    this.DespawnActiveTransit(true);
  }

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

    // 1. Advance all offscreen abstract transits along Night City's road graph.
    NcTransitTickAbstract(2.0);

    const pPos = player.GetWorldPosition();

    // 2. If no transit is currently materialized, stream in the nearest abstract transit within 180 m.
    if this.m_activeTransitId == 0 {
      const nearTid = NcTransitFindNearestAbstract(pPos.X, pPos.Y, pPos.Z, 180.0);
      if nearTid > 0 {
        this.MaterializeTransit(game, nearTid);
      }
      this.ScheduleNextTick();
      return;
    }

    // 3. Ensure spawned drivers/escorts are mounted and vehicles have active AI drive commands.
    this.MaintainMountsAndDriving(game, player);

    // 4. Sync physical lead vehicle state back into C++ ledger & refresh lookahead steering.
    if ArraySize(this.m_vehicles)
      > 0
      && IsDefined(this.m_vehicles[0])
      && IsDefined(this.m_vehicles[0].m_vehicle) {
      let lead = this.m_vehicles[0];
      let leadVeh = lead.m_vehicle;
      const vPos = leadVeh.GetWorldPosition();
      const vehAlive = !leadVeh.IsDestroyed();
      let driverAlive = true;
      if IsDefined(lead.m_driver) {
        let dp = lead.m_driver as ScriptedPuppet;
        if IsDefined(dp) {
          driverAlive = !dp.IsDead() && !dp.IsIncapacitated();
        }
      }
      let escortAlive = true;
      if IsDefined(lead.m_escort) {
        let ep = lead.m_escort as ScriptedPuppet;
        if IsDefined(ep) {
          escortAlive = !ep.IsDead() && !ep.IsIncapacitated();
        }
      }
      const playerRiding = VehicleComponent.IsMountedToVehicle(game, player);

      // Stream-out hysteresis (280 m) when player is not riding inside.
      if !playerRiding && Vector4.Distance(pPos, vPos) > 280.0 {
        this.DespawnActiveTransit(false);
        this.ScheduleNextTick();
        return;
      }

      const status = NcTransitSyncMaterialized(
        this.m_activeTransitId,
        vPos.X,
        vPos.Y,
        vPos.Z,
        vehAlive,
        driverAlive,
        escortAlive,
        playerRiding
      );
      if status == 2 {
        // Arrived!
        const kindName = NcTransitGetKindName(this.m_activeTransitId);
        NcLogInfo(s"Transit.Arrived: id=\(this.m_activeTransitId) kind=\(kindName)");
        NeonAscendancy_ShowHudNotice(game, s"\(kindName) reached its destination.");
        if !playerRiding {
          this.DespawnActiveTransit(true);
        } else {
          // Stop lead gently when V is inside so V can step out naturally.
          this.m_activeTransitId = 0;
        }
        this.ScheduleNextTick();
        return;
      }
      if status == 3 {
        // Intercepted!
        const kindName = NcTransitGetKindName(this.m_activeTransitId);
        NcLogInfo(s"Transit.Intercepted: id=\(this.m_activeTransitId) kind=\(kindName)");
        NeonAscendancy_ShowHudNotice(game, s"\(kindName) intercepted!");
        this.m_activeTransitId = 0;
        this.ScheduleNextTick();
        return;
      }

      // Refresh lead vehicle's road-graph lookahead point when approaching the
      // current target or when the road-graph lookahead shifts significantly.
      if lead.m_driverMounted && vehAlive && driverAlive {
        const nextTarget = Vector4(
          NcTransitGetLookaheadX(this.m_activeTransitId),
          NcTransitGetLookaheadY(this.m_activeTransitId),
          NcTransitGetLookaheadZ(this.m_activeTransitId),
          1.0
        );
        if !this.m_hasDriveTarget
          || Vector4.Distance(vPos, this.m_lastDriveTarget) < 42.0
          || Vector4.Distance(nextTarget, this.m_lastDriveTarget) > 35.0 {
          this.SendLeadDriveCommand(leadVeh, this.m_activeTransitId);
        }
      }
    }

    this.ScheduleNextTick();
  }

  private final func ScheduleNextTick() -> Void {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    let ds = GameInstance.GetDelaySystem(game);
    if IsDefined(ds) {
      let cb = new NeonAscendancy_TransitTickCallback();
      cb.m_system = this;
      ds.DelayCallback(cb, 2.0, false);
      this.m_tickerRunning = true;
    }
  }

  private final func MaterializeTransit(game: GameInstance, transitId: Int32) -> Void {
    if !NcTransitMarkMaterialized(transitId) {
      return;
    }
    let spawn = GameInstance.GetPreventionSpawnSystem(game);
    if !IsDefined(spawn) {
      NcTransitDematerialize(transitId);
      return;
    }

    this.m_activeTransitId = transitId;
    this.m_hasDriveTarget = false;
    ArrayClear(this.m_vehicles);
    const vCount = NcTransitGetVehicleCount(transitId);
    const yaw = NcTransitGetCurrentYaw(transitId);

    let i = 0;
    while i < vCount {
      let vs = new NeonAscendancy_TransitVehicleState();
      vs.m_vehIndex = i;
      ArrayPush(this.m_vehicles, vs);

      const x = NcTransitGetVehicleSpawnX(transitId, i);
      const y = NcTransitGetVehicleSpawnY(transitId, i);
      const z = NcTransitGetVehicleSpawnZ(transitId, i);

      let vehTransform: WorldTransform;
      WorldTransform.SetPosition(vehTransform, Vector4(x, y, z + 0.35, 1.0));
      let vehRot = EulerAngles();
      vehRot.Yaw = yaw;
      WorldTransform.SetOrientationEuler(vehTransform, vehRot);

      const vehRec = NcTransitGetVehicleRecordId(transitId, i);
      if StrLen(vehRec) > 0 {
        const reqV = spawn.RequestUnitSpawn(TDBID.Create(vehRec), vehTransform);
        ArrayPush(this.m_pendingReqIds, reqV);
        ArrayPush(this.m_pendingVehIndices, i);
        ArrayPush(this.m_pendingRoles, 0);
      }

      let crewTransform: WorldTransform;
      WorldTransform
        .SetPosition(crewTransform, Vector4(x + 2.5, y, z + 0.2, 1.0));
      const drvRec = NcTransitGetDriverRecordId(transitId, i);
      if StrLen(drvRec) > 0 {
        const reqD = spawn.RequestUnitSpawn(TDBID.Create(drvRec), crewTransform);
        ArrayPush(this.m_pendingReqIds, reqD);
        ArrayPush(this.m_pendingVehIndices, i);
        ArrayPush(this.m_pendingRoles, 1);
      }

      const escRec = NcTransitGetEscortRecordId(transitId, i);
      if StrLen(escRec) > 0 {
        WorldTransform
          .SetPosition(crewTransform, Vector4(x - 2.5, y, z + 0.2, 1.0));
        const reqE = spawn.RequestUnitSpawn(TDBID.Create(escRec), crewTransform);
        ArrayPush(this.m_pendingReqIds, reqE);
        ArrayPush(this.m_pendingVehIndices, i);
        ArrayPush(this.m_pendingRoles, 2);
      }
      i += 1;
    }

    NcLogInfo(
      s"Transit.Materialized: id=\(transitId) kind=\(NcTransitGetKindName(transitId)) vehicles=\(vCount)"
    );
  }

  private final func DespawnActiveTransit(cancelInLedger: Bool) -> Void {
    const game = this.GetGameInstance();
    if GameInstance.IsValid(game) {
      let spawn = GameInstance.GetPreventionSpawnSystem(game);
      if IsDefined(spawn) {
        for reqId in this.m_pendingReqIds {
          spawn.CancelSpawnRequest(reqId);
        }
        for vs in this.m_vehicles {
          if !IsDefined(vs) {
            continue;
          }
          if IsDefined(vs.m_vehicle) {
            spawn.RequestDespawnVehicleAndPassengers(vs.m_vehicle);
          } else {
            if EntityID.IsDefined(vs.m_driverEntityId) {
              spawn.RequestDespawn(vs.m_driverEntityId);
            }
            if EntityID.IsDefined(vs.m_escortEntityId) {
              spawn.RequestDespawn(vs.m_escortEntityId);
            }
          }
        }
      }
    }
    if this.m_activeTransitId > 0 {
      if cancelInLedger {
        NcTransitCancel(this.m_activeTransitId);
      } else {
        NcTransitDematerialize(this.m_activeTransitId);
      }
    }
    ArrayClear(this.m_pendingReqIds);
    ArrayClear(this.m_pendingVehIndices);
    ArrayClear(this.m_pendingRoles);
    ArrayClear(this.m_vehicles);
    this.m_activeTransitId = 0;
    this.m_pendingPlayerMount = false;
    this.m_hasDriveTarget = false;
  }

  private final func OnNeonAscendancy_TransitSpawnResult(req: ref<NeonAscendancy_TransitSpawnResult>) -> Void {
    const idx = ArrayFindFirst(this.m_pendingReqIds, req.result.requestID);
    if idx < 0 {
      return;
    }
    const vehIdx = this.m_pendingVehIndices[idx];
    const role = this.m_pendingRoles[idx];
    ArrayErase(this.m_pendingReqIds, idx);
    ArrayErase(this.m_pendingVehIndices, idx);
    ArrayErase(this.m_pendingRoles, idx);

    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    if this.m_activeTransitId
      <= 0
      || !req.result.success
      || vehIdx < 0
      || vehIdx >= ArraySize(this.m_vehicles) {
      let spawn = GameInstance.GetPreventionSpawnSystem(game);
      if IsDefined(spawn) {
        for obj in req.result.spawnedObjects {
          if IsDefined(obj) {
            spawn.RequestDespawn(obj.GetEntityID());
          }
        }
      }
      return;
    }

    let vs = this.m_vehicles[vehIdx];
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    let stats = GameInstance.GetStatsSystem(game);
    const powerLevel = NcTransitGetOccupantPowerLevel(this.m_activeTransitId, vehIdx);

    for obj in req.result.spawnedObjects {
      if !IsDefined(obj) {
        continue;
      }
      if role == 0 {
        let veh = obj as VehicleObject;
        if IsDefined(veh) {
          vs.m_vehicle = veh;
          vs.m_vehEntityId = veh.GetEntityID();
        }
      } else {
        // Apply de-scaled PowerLevel & neutral-to-V attitude to crew/VIP.
        if IsDefined(stats) && powerLevel > 0 {
          const sid = Cast<StatsObjectID>(obj.GetEntityID());
          stats.RemoveAllModifiers(sid, gamedataStatType.PowerLevel);
          stats
            .AddModifier(
              sid,
              RPGManager
                .CreateStatModifier(
                  gamedataStatType.PowerLevel,
                  gameStatModifierType.Additive,
                  Cast<Float>(powerLevel)
                )
            );
        }
        if IsDefined(player) {
          let aa = obj.GetAttitudeAgent();
          let paa = player.GetAttitudeAgent();
          if IsDefined(aa) && IsDefined(paa) {
            aa.SetAttitudeTowards(paa, EAIAttitude.AIA_Neutral);
          }
        }
        if role == 1 {
          vs.m_driver = obj;
          vs.m_driverEntityId = obj.GetEntityID();
        } else {
          vs.m_escort = obj;
          vs.m_escortEntityId = obj.GetEntityID();
        }
      }
    }

    NcTransitBindVehicleEntities(
      this.m_activeTransitId,
      vehIdx,
      EntityID.IsDefined(vs.m_vehEntityId) ? Cast<Uint64>(EntityID.GetHash(vs.m_vehEntityId)) : 0ul,
      EntityID.IsDefined(vs.m_driverEntityId) ? Cast<Uint64>(EntityID.GetHash(vs.m_driverEntityId)) : 0ul,
      EntityID.IsDefined(vs.m_escortEntityId) ? Cast<Uint64>(EntityID.GetHash(vs.m_escortEntityId)) : 0ul
    );

    if IsDefined(player) {
      this.MaintainMountsAndDriving(game, player);
    }
  }

  private final func MaintainMountsAndDriving(game: GameInstance, player: ref<GameObject>) -> Void {
    let leadVeh: wref<VehicleObject>;
    if ArraySize(this.m_vehicles) > 0 && IsDefined(this.m_vehicles[0]) {
      leadVeh = this.m_vehicles[0].m_vehicle;
    }

    for vs in this.m_vehicles {
      if !IsDefined(vs) || !IsDefined(vs.m_vehicle) {
        continue;
      }
      if !vs.m_driverMounted && IsDefined(vs.m_driver) {
        this
          .MountActorToVehicle(game, vs.m_vehicle, vs.m_driver, n"seat_front_left", true);
        vs.m_driverMounted = true;
      }
      if !vs.m_escortMounted && IsDefined(vs.m_escort) {
        this
          .MountActorToVehicle(game, vs.m_vehicle, vs.m_escort, n"seat_back_left", true);
        vs.m_escortMounted = true;
      }
      if vs.m_vehIndex == 0 && this.m_pendingPlayerMount && vs.m_driverMounted {
        this
          .MountActorToVehicle(game, vs.m_vehicle, player, n"seat_front_right", true);
        this.m_pendingPlayerMount = false;
      }
      if vs.m_driverMounted && !vs.m_driveStarted {
        if vs.m_vehIndex == 0 {
          this.SendLeadDriveCommand(vs.m_vehicle, this.m_activeTransitId);
          vs.m_driveStarted = true;
        } else if IsDefined(leadVeh) {
          this.SendEscortFollowCommand(vs.m_vehicle, leadVeh);
          vs.m_driveStarted = true;
        }
      }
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
    let opts = new MountEventOptions();
    opts.alive = true;
    opts.occupiedByNonFriendly = false;
    data.mountEventOptions = opts;
    req.lowLevelMountingInfo = info;
    req.preservePositionAfterMounting = false;
    req.mountData = data;
    GameInstance.GetMountingFacility(game).Mount(req);
  }

  private final func SendLeadDriveCommand(vehicle: ref<VehicleObject>, transitId: Int32) -> Void {
    let wheeled = vehicle as WheeledObject;
    if !IsDefined(wheeled) {
      return;
    }
    const tx = NcTransitGetLookaheadX(transitId);
    const ty = NcTransitGetLookaheadY(transitId);
    const tz = NcTransitGetLookaheadZ(transitId);
    const spd = NcTransitGetLookaheadSpeedMps(transitId);

    let cmd = new AIVehicleDriveToPointAutonomousCommand();
    cmd.targetPosition = Vector3(tx, ty, tz);
    cmd.maxSpeed = spd;
    cmd.minSpeed = 6.0;
    cmd.minimumDistanceToTarget = 12.0;
    cmd.clearTrafficOnPath = false;
    cmd.forcedStartSpeed = -1.0;
    cmd.driveDownTheRoadIndefinitely = false;

    let evt = new AICommandEvent();
    evt.command = cmd;
    wheeled.QueueEvent(evt);
    let ai = wheeled.GetAIComponent();
    if IsDefined(ai) {
      ai.SetInitCmd(cmd);
    }
    this.m_lastDriveTarget = Vector4(tx, ty, tz, 1.0);
    this.m_hasDriveTarget = true;
  }

  private final func SendEscortFollowCommand(vehicle: ref<VehicleObject>, leadVehicle: ref<VehicleObject>) -> Void {
    let wheeled = vehicle as WheeledObject;
    if !IsDefined(wheeled) {
      return;
    }
    let cmd = new AIVehicleChaseCommand();
    cmd.target = leadVehicle;
    cmd.distanceMin = 8.0;
    cmd.distanceMax = 18.0;
    cmd.forcedStartSpeed = -1.0;
    cmd.aggressiveRamming = false;
    cmd.ignoreChaseVehiclesLimit = true;
    cmd.boostDrivingStats = false;

    let evt = new AICommandEvent();
    evt.command = cmd;
    wheeled.QueueEvent(evt);
    let ai = wheeled.GetAIComponent();
    if IsDefined(ai) {
      ai.SetInitCmd(cmd);
    }
  }
}

@wrapMethod(PreventionSpawnSystem)
protected final func SpawnRequestFinished(requestResult: SpawnRequestResult) -> Void {
  let sys = GameInstance
    .GetScriptableSystemsContainer(GetGameInstance())
    .Get(n"NeonAscendancy.World.NeonAscendancy_TransitSystem") as NeonAscendancy_TransitSystem;
  if IsDefined(sys) && sys.OwnsRequest(requestResult.requestID) {
    let req = new NeonAscendancy_TransitSpawnResult();
    req.result = requestResult;
    sys.QueueRequest(req);
    return;
  }
  wrappedMethod(requestResult);
}

