module NeonAscendancy.Garrison

import NeonAscendancy.Core.*
import NeonAscendancy.Sandbox.*

public class NeonAscendancy_GarrisonSpawnResult extends ScriptableSystemRequest {
  public let result: SpawnRequestResult;
}

private class NeonAscendancy_GarrisonTickCallback extends DelayCallback {
  public let m_system: wref<NeonAscendancy_GarrisonSystem>;

  public func Call() -> Void {
    if IsDefined(this.m_system) {
      this.m_system.OnGarrisonTick();
    }
  }
}

private class NeonAscendancy_GarrisonUnit {
  public let m_slotIndex: Int32;
  public let m_entityId: EntityID;
  public let m_unit: wref<GameObject>;
  public let m_assignment: Int32;
  public let m_patrolIdx: Int32;
  public let m_patrolCount: Int32;
  public let m_patrolStallTicks: Int32;
  public let m_powerLevel: Int32;
}

// Proximity-driven Dynamic Garrison adapter backed by NeonAscendancy.dll.
// Uses the Q1-Q5 spike-verified primitives:
//   - PreventionSpawnSystem.RequestUnitSpawn (batch-staggered, zero NCPD heat)
//   - StatsSystem PowerLevel override (fixed sim-driven de-scaling)
//   - Neutral-to-V initial attitude + AIMoveToCommand patrol loops
//   - CompileScannerChunks boss nameplate override via O(1) native hash lookup
public class NeonAscendancy_GarrisonSystem extends ScriptableSystem {
  private let m_tickerRunning: Bool;
  private let m_activeNodeId: Int32;
  private let m_plannedSlotCount: Int32;
  private let m_nextSlotToSpawn: Int32;
  private let m_pendingReqIds: array<Uint32>;
  private let m_pendingNodeIds: array<Int32>;
  private let m_pendingSlotIndices: array<Int32>;
  private let m_units: array<ref<NeonAscendancy_GarrisonUnit>>;

  public func OnDetach() -> Void {
    this.m_tickerRunning = false;
    this.DespawnActiveNode();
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

  public const final func GetActiveNodeId() -> Int32 {
    return this.m_activeNodeId;
  }

  public const final func GetActivePlannedCount() -> Int32 {
    return this.m_plannedSlotCount;
  }

  public const final func GetActiveSpawnedCount() -> Int32 {
    return ArraySize(this.m_units);
  }

  public const final func GetNodeCount() -> Int32 {
    return NcGarrisonGetNodeCount();
  }

  public const final func GetEnabledCount() -> Int32 {
    return NcGarrisonGetEnabledCount();
  }

  public const final func FindNodeByCode(code: String) -> Int32 {
    return NcGarrisonFindNodeByCode(code);
  }

  public const final func GetNodeCode(nodeId: Int32) -> String {
    return NcGarrisonGetNodeCode(nodeId);
  }

  public const final func GetNodeAreaPos(nodeId: Int32) -> Vector4 {
    return Vector4(
      NcGarrisonGetNodeAreaX(nodeId),
      NcGarrisonGetNodeAreaY(nodeId),
      NcGarrisonGetNodeAreaZ(nodeId),
      1.0
    );
  }

  public final func SwapNodeControllerAndRestream(nodeId: Int32, factionId: Int32, weaponsTier: Int32, cyberwareTier: Int32) -> Bool {
    if !NcFactionSetTechTiers(factionId, weaponsTier, cyberwareTier) {
      return false;
    }
    if !NcGarrisonSetNodeController(nodeId, factionId) {
      return false;
    }
    this.ForceRestreamNode(nodeId);
    return true;
  }

  public const final func GetActiveFactionWeaponsTier() -> Int32 {
    if this.m_activeNodeId <= 0 {
      return 0;
    }
    return NcFactionGetWeaponsTier(NcGarrisonGetNodeFactionId(this.m_activeNodeId));
  }

  public const final func GetActiveFactionCyberwareTier() -> Int32 {
    if this.m_activeNodeId <= 0 {
      return 0;
    }
    return NcFactionGetCyberwareTier(NcGarrisonGetNodeFactionId(this.m_activeNodeId));
  }

  public final func PushLivingDefendersToAssault() -> Void {
    for u in this.m_units {
      if !IsDefined(u) {
        continue;
      }
      let obj = u.m_unit;
      if !IsDefined(obj) {
        continue;
      }
      let puppet = obj as ScriptedPuppet;
      const alive = IsDefined(puppet) && !puppet.IsDead() && !puppet.IsIncapacitated();
      const pos = obj.GetWorldPosition();
      const hash = Cast<Uint64>(EntityID.GetHash(u.m_entityId));
      NcAssaultPushDefender(hash, pos.X, pos.Y, pos.Z, alive);
    }
  }

  public const final func FindLivingDefenderByHash(targetHash: Uint64) -> wref<GameObject> {
    if targetHash == 0ul {
      return null;
    }
    for u in this.m_units {
      if IsDefined(u) && Cast<Uint64>(EntityID.GetHash(u.m_entityId)) == targetHash {
        return u.m_unit;
      }
    }
    return null;
  }

  public final func SetMutualHostilityWith(attacker: ref<GameObject>) -> Void {
    if !IsDefined(attacker) {
      return;
    }
    let atkAA = attacker.GetAttitudeAgent();
    if !IsDefined(atkAA) {
      return;
    }
    for u in this.m_units {
      if !IsDefined(u) || !IsDefined(u.m_unit) {
        continue;
      }
      let defAA = u.m_unit.GetAttitudeAgent();
      if IsDefined(defAA) {
        atkAA.SetAttitudeTowards(defAA, EAIAttitude.AIA_Hostile);
        defAA.SetAttitudeTowards(atkAA, EAIAttitude.AIA_Hostile);
      }
    }
  }

  public final func OwnsRequest(requestId: Uint32) -> Bool {
    return ArrayContains(this.m_pendingReqIds, requestId);
  }

  // Dev/capture helper: tear down current active garrison and immediately
  // re-stream the requested node (e.g. after a live faction/tier swap).
  public final func ForceRestreamNode(nodeId: Int32) -> Void {
    if nodeId <= 0 {
      return;
    }
    this.DespawnActiveNode();
    NcGarrisonSetNodeEnabled(nodeId, true);
    this.BeginStreamNode(nodeId);
    this.EnsureTickerRunning();
  }

  public final func DespawnActiveNode() -> Void {
    const game = this.GetGameInstance();
    if GameInstance.IsValid(game) {
      let spawn = GameInstance.GetPreventionSpawnSystem(game);
      if IsDefined(spawn) {
        for reqId in this.m_pendingReqIds {
          spawn.CancelSpawnRequest(reqId);
        }
        for u in this.m_units {
          if IsDefined(u) {
            const hash = Cast<Uint64>(EntityID.GetHash(u.m_entityId));
            NcGarrisonUnbindEntity(hash);
            if EntityID.IsDefined(u.m_entityId) {
              spawn.RequestDespawn(u.m_entityId);
            }
          }
        }
      }
    }
    if this.m_activeNodeId > 0 {
      const code = NcGarrisonGetNodeCode(this.m_activeNodeId);
      NcLogInfo(s"Garrison.Despawn: node=\(code) spawned=\(ArraySize(this.m_units))");
      NcGarrisonClearPlan(this.m_activeNodeId);
    }
    ArrayClear(this.m_pendingReqIds);
    ArrayClear(this.m_pendingNodeIds);
    ArrayClear(this.m_pendingSlotIndices);
    ArrayClear(this.m_units);
    this.m_activeNodeId = 0;
    this.m_plannedSlotCount = 0;
    this.m_nextSlotToSpawn = 0;
  }

  public final func OnGarrisonTick() -> Void {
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

    const pPos = player.GetWorldPosition();

    // 1. Hysteresis stream-out check (200 m).
    if this.m_activeNodeId > 0 {
      const nx = NcGarrisonGetNodeAreaX(this.m_activeNodeId);
      const ny = NcGarrisonGetNodeAreaY(this.m_activeNodeId);
      const nz = NcGarrisonGetNodeAreaZ(this.m_activeNodeId);
      const dist = Vector4.Distance(pPos, Vector4(nx, ny, nz, 1.0));
      if dist > 200.0 {
        this.DespawnActiveNode();
      }
    }

    // 2. Proximity stream-in check (140 m) when no node is active.
    if this.m_activeNodeId == 0 {
      const nearId = NcGarrisonFindNearestEnabledNode(pPos.X, pPos.Y, pPos.Z, 140.0);
      if nearId > 0 {
        this.BeginStreamNode(nearId);
      }
    }

    // 3. Staggered batch spawn (up to 4 units per 2 s tick).
    if this.m_activeNodeId > 0 && this.m_nextSlotToSpawn < this.m_plannedSlotCount {
      this.SpawnNextBatch(game, 4);
    }

    // 4. Advance non-combat patrol loops.
    if this.m_activeNodeId > 0 && ArraySize(this.m_units) > 0 {
      this.TickPatrols();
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
      let cb = new NeonAscendancy_GarrisonTickCallback();
      cb.m_system = this;
      ds.DelayCallback(cb, 2.0, false);
      this.m_tickerRunning = true;
    }
  }

  private final func BeginStreamNode(nodeId: Int32) -> Void {
    const slotCount = NcGarrisonBuildPlan(nodeId);
    if slotCount <= 0 {
      return;
    }
    this.m_activeNodeId = nodeId;
    this.m_plannedSlotCount = slotCount;
    this.m_nextSlotToSpawn = 0;
    const code = NcGarrisonGetNodeCode(nodeId);
    const factionId = NcGarrisonGetNodeFactionId(nodeId);
    NcLogInfo(s"Garrison.StreamIn: node=\(code) faction=\(factionId) planned=\(slotCount)");
    const game = this.GetGameInstance();
    if GameInstance.IsValid(game) {
      this.SpawnNextBatch(game, 4);
    }
  }

  private final func SpawnNextBatch(game: GameInstance, batchSize: Int32) -> Void {
    let spawn = GameInstance.GetPreventionSpawnSystem(game);
    if !IsDefined(spawn) {
      return;
    }
    let issued = 0;
    while issued < batchSize && this.m_nextSlotToSpawn < this.m_plannedSlotCount {
      const slotIdx = this.m_nextSlotToSpawn;
      this.m_nextSlotToSpawn += 1;
      const recStr = NcGarrisonGetSlotRecordId(this.m_activeNodeId, slotIdx);
      if StrLen(recStr) == 0 {
        continue;
      }
      const x = NcGarrisonGetSlotX(this.m_activeNodeId, slotIdx);
      const y = NcGarrisonGetSlotY(this.m_activeNodeId, slotIdx);
      const z = NcGarrisonGetSlotZ(this.m_activeNodeId, slotIdx);
      let transform: WorldTransform;
      WorldTransform.SetPosition(transform, Vector4(x, y, z, 1.0));
      const reqId = spawn.RequestUnitSpawn(TDBID.Create(recStr), transform);
      ArrayPush(this.m_pendingReqIds, reqId);
      ArrayPush(this.m_pendingNodeIds, this.m_activeNodeId);
      ArrayPush(this.m_pendingSlotIndices, slotIdx);
      issued += 1;
    }
  }

  private final func OnNeonAscendancy_GarrisonSpawnResult(req: ref<NeonAscendancy_GarrisonSpawnResult>) -> Void {
    const idx = ArrayFindFirst(this.m_pendingReqIds, req.result.requestID);
    if idx < 0 {
      return;
    }
    const nodeId = this.m_pendingNodeIds[idx];
    const slotIdx = this.m_pendingSlotIndices[idx];
    ArrayErase(this.m_pendingReqIds, idx);
    ArrayErase(this.m_pendingNodeIds, idx);
    ArrayErase(this.m_pendingSlotIndices, idx);

    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }

    // Node unstreamed or swapped while request was in flight: despawn cleanly.
    if nodeId != this.m_activeNodeId || !req.result.success {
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
    const powerLevel = NcGarrisonGetSlotPowerLevel(nodeId, slotIdx);
    const assignment = NcGarrisonGetSlotAssignment(nodeId, slotIdx);
    const patrolCount = NcGarrisonGetSlotPatrolCount(nodeId, slotIdx);

    for obj in req.result.spawnedObjects {
      if !IsDefined(obj) {
        continue;
      }
      const eid = obj.GetEntityID();
      const entityHash = Cast<Uint64>(EntityID.GetHash(eid));

      // 1. De-scaling PowerLevel override (Q2 verified).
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

      // 2. Neutral-to-V initial attitude unless provoked (Q3 verified).
      if IsDefined(player) {
        let aa = obj.GetAttitudeAgent();
        let paa = player.GetAttitudeAgent();
        if IsDefined(aa) && IsDefined(paa) {
          aa.SetAttitudeTowards(paa, EAIAttitude.AIA_Neutral);
        }
      }

      // 3. Register entity in C++ core for O(1) scanner boss name + death tracking.
      NcGarrisonBindEntity(entityHash, nodeId, slotIdx);

      let u = new NeonAscendancy_GarrisonUnit();
      u.m_slotIndex = slotIdx;
      u.m_entityId = eid;
      u.m_unit = obj;
      u.m_assignment = assignment;
      u.m_patrolCount = patrolCount;
      u.m_patrolIdx = (patrolCount >= 2 ? 1 : 0);
      u.m_patrolStallTicks = 0;
      u.m_powerLevel = powerLevel;
      ArrayPush(this.m_units, u);

      // 4. Kick off patrol movement if assigned to a patrol route.
      if assignment == 2 && patrolCount >= 2 {
        this.SendMoveToPatrolPoint(obj, nodeId, slotIdx, u.m_patrolIdx);
      }
    }
  }

  private final func TickPatrols() -> Void {
    for u in this.m_units {
      if !IsDefined(u) || u.m_assignment != 2 || u.m_patrolCount < 2 {
        continue;
      }
      let obj = u.m_unit;
      if !IsDefined(obj) {
        continue;
      }
      let puppet = obj as ScriptedPuppet;
      if !IsDefined(puppet)
        || puppet.IsDead()
        || Equals(puppet.GetHighLevelStateFromBlackboard(), gamedataNPCHighLevelState.Combat) {
        continue;
      }
      const tx = NcGarrisonGetSlotPatrolX(this.m_activeNodeId, u.m_slotIndex, u.m_patrolIdx);
      const ty = NcGarrisonGetSlotPatrolY(this.m_activeNodeId, u.m_slotIndex, u.m_patrolIdx);
      const tz = NcGarrisonGetSlotPatrolZ(this.m_activeNodeId, u.m_slotIndex, u.m_patrolIdx);
      const target = Vector4(tx, ty, tz, 1.0);
      const dist = Vector4.Distance(obj.GetWorldPosition(), target);
      u.m_patrolStallTicks += 1;
      if dist <= 2.2 || u.m_patrolStallTicks >= 12 {
        u.m_patrolIdx = (u.m_patrolIdx + 1) % u.m_patrolCount;
        u.m_patrolStallTicks = 0;
        this
          .SendMoveToPatrolPoint(obj, this.m_activeNodeId, u.m_slotIndex, u.m_patrolIdx);
      }
    }
  }

  private final func SendMoveToPatrolPoint(obj: ref<GameObject>, nodeId: Int32, slotIdx: Int32, pointIdx: Int32) -> Void {
    let puppet = obj as ScriptedPuppet;
    if !IsDefined(puppet) {
      return;
    }
    const tx = NcGarrisonGetSlotPatrolX(nodeId, slotIdx, pointIdx);
    const ty = NcGarrisonGetSlotPatrolY(nodeId, slotIdx, pointIdx);
    const tz = NcGarrisonGetSlotPatrolZ(nodeId, slotIdx, pointIdx);
    let wp: WorldPosition;
    WorldPosition.SetVector4(wp, Vector4(tx, ty, tz, 1.0));
    let spec: AIPositionSpec;
    AIPositionSpec.SetWorldPosition(spec, wp);
    let cmd = new AIMoveToCommand();
    cmd.movementTarget = spec;
    cmd.finishWhenDestinationReached = true;
    cmd.desiredDistanceFromTarget = 1.2;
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
    .Get(n"NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem") as NeonAscendancy_GarrisonSystem;
  if IsDefined(sys) && sys.OwnsRequest(requestResult.requestID) {
    let req = new NeonAscendancy_GarrisonSpawnResult();
    req.result = requestResult;
    sys.QueueRequest(req);
    return;
  }
  wrappedMethod(requestResult);
}

@wrapMethod(NPCPuppet)
public const func CompileScannerChunks() -> Bool {
  const result = wrappedMethod();
  const entityHash = Cast<Uint64>(EntityID.GetHash(this.GetEntityID()));
  const bossName = NcGarrisonGetEntityBossName(entityHash);
  if StrLen(bossName) > 0 {
    let chunk = new ScannerName();
    chunk.Set(bossName);
    let bb = GameInstance
      .GetBlackboardSystem(this.GetGame())
      .Get(GetAllBlackboardDefs().UI_ScannerModules);
    if IsDefined(bb) {
      bb
        .SetVariant(GetAllBlackboardDefs().UI_ScannerModules.ScannerName, ToVariant(chunk));
    }
  }
  return result;
}

