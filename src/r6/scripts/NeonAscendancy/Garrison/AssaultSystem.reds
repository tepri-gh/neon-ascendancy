module NeonAscendancy.Garrison

import NeonAscendancy.Core.*
import NeonAscendancy.Sandbox.*

public class NeonAscendancy_AssaultSpawnResult extends ScriptableSystemRequest {
  public let result: SpawnRequestResult;
}

private class NeonAscendancy_AssaultTickCallback extends DelayCallback {
  public let m_system: wref<NeonAscendancy_AssaultSystem>;

  public func Call() -> Void {
    if IsDefined(this.m_system) {
      this.m_system.OnAssaultTick();
    }
  }
}

private class NeonAscendancy_AssaultUnit {
  public let m_slotIndex: Int32;
  public let m_entityId: EntityID;
  public let m_unit: wref<GameObject>;
}

// Thin redscript adapter for the pure C++20 Generic 4-Phase Assault & Elevator
// Boarding Controller (native/lib/sim/assault.{hpp,cpp}).
// Zero idle cost: tick runs every 2.5 s only while an assault is active.
public class NeonAscendancy_AssaultSystem extends ScriptableSystem {
  private let m_tickerRunning: Bool;
  private let m_targetNodeId: Int32;
  private let m_squadCount: Int32;
  private let m_nextSlotToSpawn: Int32;
  private let m_pendingReqIds: array<Uint32>;
  private let m_pendingSlotIndices: array<Int32>;
  private let m_units: array<ref<NeonAscendancy_AssaultUnit>>;
  private let m_lift: wref<LiftDevice>;

  public func OnDetach() -> Void {
    this.m_tickerRunning = false;
    this.AbortAssault();
  }

  public final func OwnsRequest(requestId: Uint32) -> Bool {
    return ArrayContains(this.m_pendingReqIds, requestId);
  }

  public const final func IsAssaultActive() -> Bool {
    return NcAssaultIsActive();
  }

  public const final func GetPhaseName() -> String {
    return NcAssaultGetPhaseName();
  }

  public const final func GetLiftStateName() -> String {
    return NcAssaultGetLiftStateName();
  }

  public const final func GetAliveAttackers() -> Int32 {
    return NcAssaultGetAliveAttackers();
  }

  public const final func GetAliveDefenders() -> Int32 {
    return NcAssaultGetAliveDefenders();
  }

  public final func SetSquadCommand(mode: Int32) -> Void {
    NcAssaultSetSquadCommand(mode);
  }

  public const final func GetSquadCommand() -> Int32 {
    return NcAssaultGetSquadCommand();
  }

  // Starts a 4-phase assault on nodeId by attackerFactionId.
  // Ensures the defending garrison is streamed in so both sides engage live.
  public final func StartAssault(nodeId: Int32, attackerFactionId: Int32, squadSizeOverride: Int32) -> Bool {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || nodeId <= 0 || attackerFactionId <= 0 {
      return false;
    }
    this.AbortAssault();

    // Ensure defending garrison is active at target node.
    let garrisonSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem") as NeonAscendancy_GarrisonSystem;
    if IsDefined(garrisonSys) && garrisonSys.GetActiveNodeId() != nodeId {
      garrisonSys.ForceRestreamNode(nodeId);
    }

    if !NcAssaultStart(nodeId, attackerFactionId, squadSizeOverride) {
      return false;
    }

    this.m_targetNodeId = nodeId;
    this.m_squadCount = NcAssaultGetSquadCount();
    this.m_nextSlotToSpawn = 0;
    this.m_lift = this.ResolveAssaultLift(game);

    const code = NcGarrisonGetNodeCode(nodeId);
    NcLogInfo(
      s"Assault.Start: node=\(code) attacker=\(attackerFactionId) squad=\(this.m_squadCount)"
    );
    this.SpawnNextBatch(game, 4);
    this.ScheduleNextTick();
    return true;
  }

  public final func AbortAssault() -> Void {
    const game = this.GetGameInstance();
    if GameInstance.IsValid(game) {
      let spawn = GameInstance.GetPreventionSpawnSystem(game);
      if IsDefined(spawn) {
        for reqId in this.m_pendingReqIds {
          spawn.CancelSpawnRequest(reqId);
        }
        for u in this.m_units {
          if IsDefined(u) && EntityID.IsDefined(u.m_entityId) {
            spawn.RequestDespawn(u.m_entityId);
          }
        }
      }
    }
    NcAssaultAbort();
    ArrayClear(this.m_pendingReqIds);
    ArrayClear(this.m_pendingSlotIndices);
    ArrayClear(this.m_units);
    this.m_targetNodeId = 0;
    this.m_squadCount = 0;
    this.m_nextSlotToSpawn = 0;
    this.m_lift = null;
  }

  public final func OnAssaultTick() -> Void {
    this.m_tickerRunning = false;
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || !NcAssaultIsActive() {
      return;
    }

    // 1. Continue staggered attacker spawns at staging_pos.
    if this.m_nextSlotToSpawn < this.m_squadCount {
      this.SpawnNextBatch(game, 4);
    }

    // 2. Push living attacker positions to C++.
    for u in this.m_units {
      if !IsDefined(u) {
        continue;
      }
      let obj = u.m_unit;
      if !IsDefined(obj) {
        NcAssaultUpdateAttackerState(u.m_slotIndex, 0.0, 0.0, 0.0, false);
        continue;
      }
      let puppet = obj as ScriptedPuppet;
      const alive = IsDefined(puppet) && !puppet.IsDead() && !puppet.IsIncapacitated();
      const pos = obj.GetWorldPosition();
      NcAssaultUpdateAttackerState(u.m_slotIndex, pos.X, pos.Y, pos.Z, alive);
    }

    // 3. Push living garrison defenders to C++.
    let garrisonSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem") as NeonAscendancy_GarrisonSystem;
    NcAssaultBeginDefenderFrame();
    if IsDefined(garrisonSys) && garrisonSys.GetActiveNodeId() == this.m_targetNodeId {
      garrisonSys.PushLivingDefendersToAssault();
    }

    // 4. Read lift telemetry if node uses an elevator.
    let liftValid = false;
    let cabMoving = false;
    let playerInCab = false;
    let cabPos = Vector4(0.0, 0.0, 0.0, 1.0);
    if !IsDefined(this.m_lift) {
      this.m_lift = this.ResolveAssaultLift(game);
    }
    if IsDefined(this.m_lift) {
      let lps = this.m_lift.GetDevicePS();
      if IsDefined(lps) {
        liftValid = true;
        cabMoving = lps.IsMoving();
        playerInCab = lps.IsPlayerInsideLift();
        cabPos = this.m_lift.GetWorldPosition();
      }
    }

    // 5. Step the pure C++ 4-phase state machine.
    const phase = NcAssaultTick(2.5, liftValid, cabMoving, playerInCab, cabPos.X, cabPos.Y, cabPos.Z);

    // 6. Issue pending lift floor command if requested (non-blocking QuestForceGoToFloor).
    const pendingFloor = NcAssaultGetPendingLiftFloor();
    if pendingFloor >= 0 && IsDefined(this.m_lift) {
      let lps = this.m_lift.GetDevicePS();
      if IsDefined(lps) {
        let action = lps.ActionQuestForceGoToFloor();
        action.SetProperties(pendingFloor);
        this.m_lift.QueueEvent(action);
      }
    }

    // 7. Handle terminal outcomes: Phase 4 CaptureHandover (4) or Repelled (5).
    if phase == 4 {
      const attackerFac = NcAssaultGetAttackerFactionId();
      const nodeId = this.m_targetNodeId;
      const code = NcGarrisonGetNodeCode(nodeId);
      NcLogInfo(s"Assault.Captured: node=\(code) newController=\(attackerFac)");
      NcGarrisonSetNodeController(nodeId, attackerFac);
      NeonAscendancy_ShowHudNotice(game, s"Captured \(NcGarrisonGetNodeDisplayName(nodeId))!");
      // Despawn assault wave and stream in the victorious faction's garrison cleanly.
      this.AbortAssault();
      if IsDefined(garrisonSys) {
        garrisonSys.ForceRestreamNode(nodeId);
      }
      return;
    }
    if phase == 5 {
      const code = NcGarrisonGetNodeCode(this.m_targetNodeId);
      NcLogInfo(s"Assault.Repelled: node=\(code)");
      NeonAscendancy_ShowHudNotice(
        game,
        s"Assault repelled at \(NcGarrisonGetNodeDisplayName(this.m_targetNodeId))"
      );
      this.AbortAssault();
      return;
    }

    // 8. Execute C++ per-unit directives.
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    for u in this.m_units {
      if !IsDefined(u) || !IsDefined(u.m_unit) {
        continue;
      }
      let puppet = u.m_unit as ScriptedPuppet;
      if !IsDefined(puppet) || puppet.IsDead() || puppet.IsIncapacitated() {
        continue;
      }
      const kind = NcAssaultGetDirectiveKind(u.m_slotIndex);
      if kind == 1 {
        // MoveTo (Rally, Lift boarding/disembark, Anti-stall leapfrog)
        const tx = NcAssaultGetDirectiveX(u.m_slotIndex);
        const ty = NcAssaultGetDirectiveY(u.m_slotIndex);
        const tz = NcAssaultGetDirectiveZ(u.m_slotIndex);
        this.SendMoveTo(puppet, Vector4(tx, ty, tz, 1.0));
      } else if kind == 2 {
        // Engage (Phase 2 Native Combat Handover via AddThreat + MoveTo if distant)
        const targetHash = NcAssaultGetDirectiveEntityHash(u.m_slotIndex);
        if IsDefined(garrisonSys) {
          let defObj = garrisonSys.FindLivingDefenderByHash(targetHash);
          if IsDefined(defObj) {
            this.SendEngage(puppet, defObj);
          }
        }
      } else if kind == 3 && IsDefined(player) {
        // FollowPlayer
        this.SendFollowPlayer(puppet, player);
      } else if kind == 4 {
        // Hold
        this.SendHoldPosition(puppet);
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
      let cb = new NeonAscendancy_AssaultTickCallback();
      cb.m_system = this;
      ds.DelayCallback(cb, 2.5, false);
      this.m_tickerRunning = true;
    }
  }

  private final func ResolveAssaultLift(game: GameInstance) -> wref<LiftDevice> {
    const liftHash = NcAssaultGetLiftNodeHash();
    if liftHash == 0ul {
      return null;
    }
    const gnr = NcResolveNodeRefByHash(liftHash);
    const eid = Cast<EntityID>(gnr);
    if !EntityID.IsDefined(eid) {
      return null;
    }
    return GameInstance.FindEntityByID(game, eid) as LiftDevice;
  }

  private final func SpawnNextBatch(game: GameInstance, batchSize: Int32) -> Void {
    let spawn = GameInstance.GetPreventionSpawnSystem(game);
    if !IsDefined(spawn) {
      return;
    }
    let issued = 0;
    while issued < batchSize && this.m_nextSlotToSpawn < this.m_squadCount {
      const slotIdx = this.m_nextSlotToSpawn;
      this.m_nextSlotToSpawn += 1;
      const recStr = NcAssaultGetSlotRecordId(slotIdx);
      if StrLen(recStr) == 0 {
        continue;
      }
      const x = NcAssaultGetSlotSpawnX(slotIdx);
      const y = NcAssaultGetSlotSpawnY(slotIdx);
      const z = NcAssaultGetSlotSpawnZ(slotIdx);
      let transform: WorldTransform;
      WorldTransform.SetPosition(transform, Vector4(x, y, z, 1.0));
      const reqId = spawn.RequestUnitSpawn(TDBID.Create(recStr), transform);
      ArrayPush(this.m_pendingReqIds, reqId);
      ArrayPush(this.m_pendingSlotIndices, slotIdx);
      issued += 1;
    }
  }

  private final func OnNeonAscendancy_AssaultSpawnResult(req: ref<NeonAscendancy_AssaultSpawnResult>) -> Void {
    const idx = ArrayFindFirst(this.m_pendingReqIds, req.result.requestID);
    if idx < 0 {
      return;
    }
    const slotIdx = this.m_pendingSlotIndices[idx];
    ArrayErase(this.m_pendingReqIds, idx);
    ArrayErase(this.m_pendingSlotIndices, idx);

    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    if !NcAssaultIsActive() || !req.result.success {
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

    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    let stats = GameInstance.GetStatsSystem(game);
    let garrisonSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem") as NeonAscendancy_GarrisonSystem;
    const powerLevel = NcAssaultGetSlotPowerLevel(slotIdx);

    for obj in req.result.spawnedObjects {
      if !IsDefined(obj) {
        continue;
      }
      const eid = obj.GetEntityID();
      const entityHash = Cast<Uint64>(EntityID.GetHash(eid));

      // 1. De-scaled PowerLevel from attacker's tech tiers.
      if IsDefined(stats) && powerLevel > 0 {
        const sid = Cast<StatsObjectID>(eid);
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

      // 2. Neutral/Allied attitude to V, mutual Hostile to defending garrison!
      if IsDefined(player) {
        let aa = obj.GetAttitudeAgent();
        let paa = player.GetAttitudeAgent();
        if IsDefined(aa) && IsDefined(paa) {
          aa.SetAttitudeTowards(paa, EAIAttitude.AIA_Neutral);
        }
      }
      if IsDefined(garrisonSys) {
        garrisonSys.SetMutualHostilityWith(obj);
      }

      NcAssaultBindAttacker(entityHash, slotIdx);
      let u = new NeonAscendancy_AssaultUnit();
      u.m_slotIndex = slotIdx;
      u.m_entityId = eid;
      u.m_unit = obj;
      ArrayPush(this.m_units, u);
    }
  }

  private final func SendMoveTo(puppet: ref<ScriptedPuppet>, pos: Vector4) -> Void {
    let wp: WorldPosition;
    WorldPosition.SetVector4(wp, pos);
    let spec: AIPositionSpec;
    AIPositionSpec.SetWorldPosition(spec, wp);
    let cmd = new AIMoveToCommand();
    cmd.movementTarget = spec;
    cmd.finishWhenDestinationReached = true;
    cmd.desiredDistanceFromTarget = 1.5;
    cmd.movementType = moveMovementType.Sprint;
    let ai = puppet.GetAIControllerComponent();
    if IsDefined(ai) {
      ai.SendCommand(cmd);
    }
  }

  private final func SendEngage(attacker: ref<ScriptedPuppet>, defender: ref<GameObject>) -> Void {
    let atkAA = attacker.GetAttitudeAgent();
    let defAA = defender.GetAttitudeAgent();
    if IsDefined(atkAA) && IsDefined(defAA) {
      atkAA.SetAttitudeTowards(defAA, EAIAttitude.AIA_Hostile);
      defAA.SetAttitudeTowards(atkAA, EAIAttitude.AIA_Hostile);
    }
    let atkTT = attacker.GetTargetTrackerComponent();
    if IsDefined(atkTT) {
      atkTT
        .AddThreat(defender, true, defender.GetWorldPosition(), 1.0, -1.0, false);
    }
    let defPuppet = defender as ScriptedPuppet;
    if IsDefined(defPuppet) {
      let defTT = defPuppet.GetTargetTrackerComponent();
      if IsDefined(defTT) {
        defTT
          .AddThreat(attacker, true, attacker.GetWorldPosition(), 1.0, -1.0, false);
      }
    }
    // If still far from target (> 22 m), keep pushing forward while engaging.
    if Vector4.Distance(attacker.GetWorldPosition(), defender.GetWorldPosition())
      > 22.0 {
      this.SendMoveTo(attacker, defender.GetWorldPosition());
    }
  }

  private final func SendFollowPlayer(puppet: ref<ScriptedPuppet>, player: ref<GameObject>) -> Void {
    let cmd = new AIFollowTargetCommand();
    cmd.target = player;
    cmd.desiredDistance = 3.5;
    cmd.tolerance = 1.5;
    cmd.stopWhenDestinationReached = false;
    cmd.movementType = moveMovementType.Sprint;
    let ai = puppet.GetAIControllerComponent();
    if IsDefined(ai) {
      ai.SendCommand(cmd);
    }
  }

  private final func SendHoldPosition(puppet: ref<ScriptedPuppet>) -> Void {
    let cmd = new AIHoldPositionCommand();
    cmd.duration = 4.0;
    let ai = puppet.GetAIControllerComponent();
    if IsDefined(ai) {
      ai.SendCommand(cmd);
    }
  }
}

@wrapMethod(PreventionSpawnSystem)
protected final func SpawnRequestFinished(requestResult: SpawnRequestResult) -> Void {
  let sys = GameInstance
    .GetScriptableSystemsContainer(GetGameInstance())
    .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
  if IsDefined(sys) && sys.OwnsRequest(requestResult.requestID) {
    let req = new NeonAscendancy_AssaultSpawnResult();
    req.result = requestResult;
    sys.QueueRequest(req);
    return;
  }
  wrappedMethod(requestResult);
}

