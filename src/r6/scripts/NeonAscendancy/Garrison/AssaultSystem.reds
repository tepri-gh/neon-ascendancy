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

// S14: one in-flight attacker spawn, whichever spawner issued it. The plugin
// spawner fills m_entityId (resolved by polling FindEntityByID each assault
// tick); the prevention fallback fills m_reqId (resolved by SpawnRequestFinished).
private class NeonAscendancy_AssaultPendingSpawn {
  public let m_slotIndex: Int32;
  public let m_reqId: Uint32;
  public let m_entityId: EntityID;
  public let m_ageTicks: Int32;
  public let m_isPlugin: Bool;
}

// S14: an attacker whose deferred, off-screen despawn is still pending (C4).
private class NeonAscendancy_AssaultRetiringUnit {
  public let m_entityId: EntityID;
  public let m_unit: wref<GameObject>;
  public let m_despawnRequested: Bool;
}

// Thin redscript adapter for the pure C++20 Generic 4-Phase Assault & Elevator
// Boarding Controller (native/lib/sim/assault.{hpp,cpp}).
// Zero idle cost: tick runs every 2.5 s only while an assault is active.
public class NeonAscendancy_AssaultSystem extends ScriptableSystem {
  private let m_tickerRunning: Bool;
  private let m_targetNodeId: Int32;
  private let m_squadCount: Int32;
  private let m_nextSlotToSpawn: Int32;
  private let m_pending: array<ref<NeonAscendancy_AssaultPendingSpawn>>;
  private let m_units: array<ref<NeonAscendancy_AssaultUnit>>;
  private let m_retiring: array<ref<NeonAscendancy_AssaultRetiringUnit>>;
  // S14: Assault.Spawn telemetry (one line once every slot is requested and
  // resolved or failed).
  private let m_spawnRequested: Int32;
  private let m_spawnResolved: Int32;
  private let m_spawnFailed: Int32;
  private let m_spawnSummaryLogged: Bool;
  // S14 QC: a test assault must not flip the node controller or restream it.
  private let m_qcOnly: Bool;
  private let m_lift: wref<LiftDevice>;

  public func OnDetach() -> Void {
    this.m_tickerRunning = false;
    // S14: the world is tearing down; the plugin forgets every character (the
    // garrison's OnDetach calls NcForgetAllCharacters), so make no engine call
    // here and only drop our own state.
    this.ClearStateForDetach();
  }

  public final func OwnsRequest(requestId: Uint32) -> Bool {
    return this.FindPendingRequestIndex(requestId) >= 0;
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

  // S14 / L30: attackers count against the garrison's one live budget (96).
  // Bound attackers plus in-flight spawns; retiring units have been despawned
  // or are leaving off screen and do not count, like the garrison's retiring
  // units.
  public const final func GetLiveUnitCount() -> Int32 {
    return ArraySize(this.m_units) + ArraySize(this.m_pending);
  }

  public const final func GetSpawnSummary() -> String {
    return s"requested=\(this.m_spawnRequested) resolved=\(this.m_spawnResolved) failed=\(this.m_spawnFailed)";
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
    if IsDefined(garrisonSys) && !garrisonSys.IsNodeStreamed(nodeId) {
      garrisonSys.ForceRestreamNode(nodeId);
    }

    if !NcAssaultStart(nodeId, attackerFactionId, squadSizeOverride) {
      return false;
    }

    this.m_targetNodeId = nodeId;
    this.m_squadCount = NcAssaultGetSquadCount();
    this.m_nextSlotToSpawn = 0;
    this.m_spawnRequested = 0;
    this.m_spawnResolved = 0;
    this.m_spawnFailed = 0;
    this.m_spawnSummaryLogged = false;
    this.m_lift = this.ResolveAssaultLift(game);

    const code = NcGarrisonGetNodeCode(nodeId);
    NcLogInfo(
      s"Assault.Start: node=\(code) attacker=\(attackerFactionId) squad=\(this.m_squadCount)"
    );
    this.SpawnNextBatch(game, 4);
    this.ScheduleNextTick();
    return true;
  }

  // S14 QC: a live-slice spawn test with no capture side effect. The caller
  // owns the duration and ends it with AbortQcAssault.
  public final func StartQcAssault(nodeId: Int32, attackerFactionId: Int32, squadSize: Int32) -> Bool {
    if !this.StartAssault(nodeId, attackerFactionId, squadSize) {
      return false;
    }
    this.m_qcOnly = true;
    return true;
  }

  public final func AbortAssault() -> Void {
    const game = this.GetGameInstance();
    if GameInstance.IsValid(game) {
      let spawn = GameInstance.GetPreventionSpawnSystem(game);
      for p in this.m_pending {
        if !IsDefined(p) {
          continue;
        }
        if p.m_isPlugin {
          if EntityID.IsDefined(p.m_entityId) {
            NcDespawnCharacter(p.m_entityId);
          }
        } else if IsDefined(spawn) {
          spawn.CancelSpawnRequest(p.m_reqId);
        }
      }
    }
    for u in this.m_units {
      if IsDefined(u) {
        this.RetireAttacker(game, u.m_entityId, u.m_unit);
      }
    }
    NcAssaultAbort();
    ArrayClear(this.m_pending);
    ArrayClear(this.m_units);
    this.m_targetNodeId = 0;
    this.m_squadCount = 0;
    this.m_nextSlotToSpawn = 0;
    this.m_qcOnly = false;
    this.m_lift = null;
    // A partial summary would read as a spawn failure; the completed line is
    // the only one that matters.
    this.m_spawnSummaryLogged = true;
    // Deferred despawns still need ticks; the fight state is gone, so OnAssaultTick
    // only prunes m_retiring and stops when it is empty.
    if ArraySize(this.m_retiring) > 0 {
      this.EnsureTickerRunning();
    }
  }

  // S14 QC: end the test immediately. QC is the only place an on-screen
  // attacker is removed without waiting for C4's off-screen rule.
  public final func AbortQcAssault() -> Void {
    const game = this.GetGameInstance();
    if GameInstance.IsValid(game) {
      let spawn = GameInstance.GetPreventionSpawnSystem(game);
      for p in this.m_pending {
        if !IsDefined(p) {
          continue;
        }
        if p.m_isPlugin {
          this.DespawnUnit(game, p.m_entityId);
        } else if IsDefined(spawn) {
          spawn.CancelSpawnRequest(p.m_reqId);
        }
      }
    }
    for u in this.m_units {
      if IsDefined(u) {
        this.DespawnUnit(game, u.m_entityId);
      }
    }
    for r in this.m_retiring {
      if IsDefined(r) {
        this.DespawnUnit(game, r.m_entityId);
      }
    }
    this.ClearStateForDetach();
    this.m_tickerRunning = false;
  }

  public final func OnAssaultTick() -> Void {
    this.m_tickerRunning = false;
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }

    // S14: resolve plugin-spawner requests and finish deferred despawns first,
    // whether or not the fight is still running.
    this.TickPendingSpawns(game);
    this.PruneRetiringUnits(game);

    if !NcAssaultIsActive() {
      this.DropPendingSpawns(game);
      if ArraySize(this.m_retiring) > 0 {
        this.ScheduleNextTick();
      }
      return;
    }

    // 1. Continue staggered attacker spawns at staging_pos.
    if this.m_nextSlotToSpawn < this.m_squadCount {
      this.SpawnNextBatch(game, 4);
    }

    // 2. Push living attacker positions to C++ and remove dead/lost ones at once.
    let ui = ArraySize(this.m_units) - 1;
    while ui >= 0 {
      let u = this.m_units[ui];
      if !IsDefined(u) {
        ArrayErase(this.m_units, ui);
        ui -= 1;
        continue;
      }
      let obj = u.m_unit;
      let puppet: ref<ScriptedPuppet>;
      if IsDefined(obj) {
        puppet = obj as ScriptedPuppet;
      }
      if !IsDefined(obj) || IsDefined(puppet) && puppet.IsDead() {
        NcAssaultUpdateAttackerState(u.m_slotIndex, 0.0, 0.0, 0.0, false);
        this.DespawnUnit(game, u.m_entityId);
        ArrayErase(this.m_units, ui);
        ui -= 1;
        continue;
      }
      const alive = IsDefined(puppet) && !puppet.IsIncapacitated();
      const pos = obj.GetWorldPosition();
      NcAssaultUpdateAttackerState(u.m_slotIndex, pos.X, pos.Y, pos.Z, alive);
      ui -= 1;
    }

    // 3. Push living garrison defenders to C++. A streamed-out target node is
    // the "V left mid-fight" case: zero living defenders then means "not
    // loaded", so the live fight ends and nothing is captured (R3 2.6).
    let garrisonSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem") as NeonAscendancy_GarrisonSystem;
    const nodeStreamed = IsDefined(garrisonSys) && garrisonSys.IsNodeStreamed(this.m_targetNodeId);
    if !nodeStreamed {
      const code = NcGarrisonGetNodeCode(this.m_targetNodeId);
      NcLogInfo(s"Assault.StreamOut: node=\(code) attackers=\(ArraySize(this.m_units))");
      this.AbortAssault();
      return;
    }
    NcAssaultBeginDefenderFrame();
    garrisonSys.PushLivingDefendersToAssault();
    NcAssaultSetDefendersStreamed(true);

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
      if this.m_qcOnly {
        NcLogInfo(
          s"Assault.QcEnd: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) phase=CaptureHandover"
        );
        this.AbortAssault();
        return;
      }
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
      if this.m_qcOnly {
        this.AbortAssault();
        return;
      }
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

  private final func EnsureTickerRunning() -> Void {
    if this.m_tickerRunning {
      return;
    }
    this.ScheduleNextTick();
  }

  // S14: the final despawn call for one attacker, per the single spawner switch.
  private final func DespawnUnit(game: GameInstance, eid: EntityID) -> Void {
    if !EntityID.IsDefined(eid) {
      return;
    }
    if this.UsePluginSpawner(game) {
      NcDespawnCharacter(eid);
      return;
    }
    let spawn = GameInstance.GetPreventionSpawnSystem(game);
    if IsDefined(spawn) {
      spawn.RequestDespawn(eid);
    }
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
      let cb = new NeonAscendancy_AssaultTickCallback();
      cb.m_system = this;
      ds.DelayCallback(cb, 2.5, false);
      this.m_tickerRunning = true;
    }
  }

  private final func ClearStateForDetach() -> Void {
    NcAssaultAbort();
    ArrayClear(this.m_pending);
    ArrayClear(this.m_units);
    ArrayClear(this.m_retiring);
    this.m_targetNodeId = 0;
    this.m_squadCount = 0;
    this.m_nextSlotToSpawn = 0;
    this.m_qcOnly = false;
    this.m_lift = null;
    this.m_spawnSummaryLogged = true;
  }

  private final func FindPendingRequestIndex(reqId: Uint32) -> Int32 {
    let i = 0;
    while i < ArraySize(this.m_pending) {
      let p = this.m_pending[i];
      if IsDefined(p) && !p.m_isPlugin && p.m_reqId == reqId {
        return i;
      }
      i += 1;
    }
    return -1;
  }

  private final func UsePluginSpawner(game: GameInstance) -> Bool {
    let garrisonSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem") as NeonAscendancy_GarrisonSystem;
    return IsDefined(garrisonSys) && garrisonSys.UsePluginSpawner();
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

  // S14: attackers spawn through the garrison's plugin spawner (NcSpawnCharacter,
  // resolved by polling) unless the one switch falls back to PreventionSpawnSystem.
  private final func SpawnNextBatch(game: GameInstance, batchSize: Int32) -> Void {
    const usePlugin = this.UsePluginSpawner(game);
    let spawn = GameInstance.GetPreventionSpawnSystem(game);
    if !usePlugin && !IsDefined(spawn) {
      return;
    }
    let garrisonSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem") as NeonAscendancy_GarrisonSystem;
    let issued = 0;
    while issued < batchSize && this.m_nextSlotToSpawn < this.m_squadCount {
      // L30: one live budget for both sides. Stop requesting when the 96
      // ceiling is full; the next tick retries the remaining slots.
      if IsDefined(garrisonSys) && !garrisonSys.HasLiveUnitHeadroom() {
        break;
      }
      const slotIdx = this.m_nextSlotToSpawn;
      this.m_nextSlotToSpawn += 1;
      const recStr = NcAssaultGetSlotRecordId(slotIdx);
      if StrLen(recStr) == 0 {
        continue;
      }
      const x = NcAssaultGetSlotSpawnX(slotIdx);
      const y = NcAssaultGetSlotSpawnY(slotIdx);
      const z = NcAssaultGetSlotSpawnZ(slotIdx);
      this.m_spawnRequested += 1;
      if usePlugin {
        const eid = NcSpawnCharacter(recStr, x, y, z, 0.0);
        if !EntityID.IsDefined(eid) {
          this.m_spawnFailed += 1;
          continue;
        }
        let p = new NeonAscendancy_AssaultPendingSpawn();
        p.m_slotIndex = slotIdx;
        p.m_entityId = eid;
        p.m_ageTicks = 0;
        p.m_isPlugin = true;
        ArrayPush(this.m_pending, p);
        issued += 1;
        continue;
      }
      let transform: WorldTransform;
      WorldTransform.SetPosition(transform, Vector4(x, y, z, 1.0));
      let p = new NeonAscendancy_AssaultPendingSpawn();
      p.m_slotIndex = slotIdx;
      p.m_reqId = spawn.RequestUnitSpawn(TDBID.Create(recStr), transform);
      p.m_isPlugin = false;
      ArrayPush(this.m_pending, p);
      issued += 1;
    }
    this.MaybeLogSpawnSummary();
  }

  // S14: poll each in-flight attacker id every tick (2.5 s); an id that has not
  // resolved in ~10 s is a failed spawn and is dropped.
  private final func TickPendingSpawns(game: GameInstance) -> Void {
    let i = ArraySize(this.m_pending) - 1;
    while i >= 0 {
      let p = this.m_pending[i];
      if !IsDefined(p) || !p.m_isPlugin {
        i -= 1;
        continue;
      }
      let obj = GameInstance.FindEntityByID(game, p.m_entityId) as GameObject;
      if IsDefined(obj) {
        ArrayErase(this.m_pending, i);
        this.RegisterAttacker(game, p.m_slotIndex, obj);
        i -= 1;
        continue;
      }
      p.m_ageTicks += 1;
      if p.m_ageTicks >= 4 {
        ArrayErase(this.m_pending, i);
        this.m_spawnFailed += 1;
        // Drop the stub so a late completion cannot pop in later.
        if EntityID.IsDefined(p.m_entityId) {
          NcDespawnCharacter(p.m_entityId);
        }
        this.MaybeLogSpawnSummary();
      }
      i -= 1;
    }
  }

  private final func DropPendingSpawns(game: GameInstance) -> Void {
    if ArraySize(this.m_pending) == 0 {
      return;
    }
    let spawn = GameInstance.GetPreventionSpawnSystem(game);
    for p in this.m_pending {
      if !IsDefined(p) {
        continue;
      }
      if p.m_isPlugin {
        if EntityID.IsDefined(p.m_entityId) {
          NcDespawnCharacter(p.m_entityId);
        }
      } else if IsDefined(spawn) {
        spawn.CancelSpawnRequest(p.m_reqId);
      }
    }
    ArrayClear(this.m_pending);
  }

  // S14: C4-style deferred despawn for attackers. Dead units are removed at
  // once (above); an on-screen survivor is kept until it is off camera.
  private final func RetireAttacker(game: GameInstance, eid: EntityID, unit: wref<GameObject>) -> Void {
    if !EntityID.IsDefined(eid) {
      return;
    }
    let puppet: ref<ScriptedPuppet>;
    if IsDefined(unit) {
      puppet = unit as ScriptedPuppet;
    }
    if !IsDefined(unit)
      || IsDefined(puppet) && puppet.IsDead()
      || !GameInstance.IsValid(game)
      || !this.IsUnitOnScreen(game, unit) {
      this.DespawnUnit(game, eid);
      return;
    }
    let r = new NeonAscendancy_AssaultRetiringUnit();
    r.m_entityId = eid;
    r.m_unit = unit;
    r.m_despawnRequested = false;
    ArrayPush(this.m_retiring, r);
  }

  private final func PruneRetiringUnits(game: GameInstance) -> Void {
    let i = ArraySize(this.m_retiring) - 1;
    while i >= 0 {
      let r = this.m_retiring[i];
      let obj = IsDefined(r) ? GameInstance.FindEntityByID(game, r.m_entityId) as GameObject : null;
      if !IsDefined(r) || !IsDefined(obj) {
        // Lead: an entity that no longer resolves can still be registered;
        // release it before dropping the record (the garrison's 79e0ba6 leak).
        if IsDefined(r) && !r.m_despawnRequested {
          this.DespawnUnit(game, r.m_entityId);
        }
        ArrayErase(this.m_retiring, i);
      } else if !r.m_despawnRequested && !this.IsUnitOnScreen(game, obj) {
        this.DespawnUnit(game, r.m_entityId);
        r.m_despawnRequested = true;
      }
      i -= 1;
    }
  }

  private final func IsUnitOnScreen(game: GameInstance, obj: ref<GameObject>) -> Bool {
    let cam = GameInstance.GetCameraSystem(game);
    return IsDefined(cam) && cam.IsInCameraFrustum(obj, 1.8, 0.6);
  }

  private final func MaybeLogSpawnSummary() -> Void {
    if this.m_spawnSummaryLogged {
      return;
    }
    if this.m_spawnRequested < this.m_squadCount {
      return;
    }
    if this.m_spawnResolved + this.m_spawnFailed < this.m_spawnRequested {
      return;
    }
    this.m_spawnSummaryLogged = true;
    NcLogInfo(
      s"Assault.Spawn: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) requested=\(this.m_spawnRequested) resolved=\(this.m_spawnResolved) failed=\(this.m_spawnFailed)"
    );
  }

  private final func RegisterAttacker(game: GameInstance, slotIdx: Int32, obj: ref<GameObject>) -> Void {
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    let stats = GameInstance.GetStatsSystem(game);
    let garrisonSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem") as NeonAscendancy_GarrisonSystem;
    const powerLevel = NcAssaultGetSlotPowerLevel(slotIdx);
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
    this.m_spawnResolved += 1;
    this.MaybeLogSpawnSummary();
  }

  private final func OnNeonAscendancy_AssaultSpawnResult(req: ref<NeonAscendancy_AssaultSpawnResult>) -> Void {
    const idx = this.FindPendingRequestIndex(req.result.requestID);
    const game = this.GetGameInstance();
    if idx < 0 {
      // A cancelled request can still finish; remove what it made.
      if GameInstance.IsValid(game) {
        let spawn = GameInstance.GetPreventionSpawnSystem(game);
        if IsDefined(spawn) {
          for obj in req.result.spawnedObjects {
            if IsDefined(obj) {
              spawn.RequestDespawn(obj.GetEntityID());
            }
          }
        }
      }
      return;
    }
    const slotIdx = this.m_pending[idx].m_slotIndex;
    ArrayErase(this.m_pending, idx);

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
      this.m_spawnFailed += 1;
      this.MaybeLogSpawnSummary();
      return;
    }

    for obj in req.result.spawnedObjects {
      if IsDefined(obj) {
        this.RegisterAttacker(game, slotIdx, obj);
      }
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

