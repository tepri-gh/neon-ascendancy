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

// S14: one in-flight attacker spawn, whichever spawner issued it. The plugin
// spawner fills m_entityId (resolved by polling FindEntityByID each assault
// tick); the prevention fallback fills m_reqId (resolved by SpawnRequestFinished).
private class NeonAscendancy_AssaultPendingSpawn {
  public let m_slotIndex: Int32;
  public let m_reqId: Uint32;
  public let m_entityId: EntityID;
  public let m_ageSec: Float;
  public let m_isPlugin: Bool;
}

// S14: an attacker whose deferred, off-screen despawn is still pending (C4).
private class NeonAscendancy_AssaultRetiringUnit {
  public let m_entityId: EntityID;
  public let m_unit: wref<GameObject>;
  public let m_despawnRequested: Bool;
}

// Thin redscript coordinator for the pure C++20 Generic 4-Phase Assault &
// Elevator Boarding Controller (native/lib/sim/assault.{hpp,cpp}).
// Delegates navigation/staging to SquadNavigation.reds, lift/door hardware to
// LiftController.reds, and squad-sync isolation to CombatIsolationHooks.reds.
// Zero idle cost: ticks only while an assault or deferred despawn is active
// (0.5 s during Lift Transit for crisp door/boarding/exit response, 2.5 s otherwise).
public class NeonAscendancy_AssaultSystem extends ScriptableSystem {
  private let m_tickerRunning: Bool;
  private let m_tickDt: Float;
  private let m_spawnCooldownSec: Float;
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
  private let m_liftCtrl: ref<NeonAscendancy_LiftController>;
  private let m_embarkStage: ref<NeonAscendancy_EmbarkStaging>;
  // Attackers the game moved unexpectedly without a lift ride or our teleport.
  private let m_relocated: Int32;
  // S15 / L30.1: the sim battle this live slice is a view of (0 = a direct/QC
  // slice). m_retiredBattleId suppresses restarting that battle while V stays
  // in range, so a finished slice does not loop.
  private let m_simBattleId: Int32;
  private let m_retiredBattleId: Int32;
  // S15 / L30.2: arrival waves (one batch of 8 every 2.5 s) and the
  // attacker down count the raid QC reports.
  private let m_waveCount: Int32;
  private let m_attackerDowns: Int32;
  // Last non-empty lift summary snapshot, preserved across CaptureHandover /
  // Repelled AbortAssault so QC reads the real run counters instead of zeros.
  private let m_lastLiftSummary: String;
  // S18: the attitude-group relation the raid made hostile, and what it was.
  private let m_relSet: Bool;
  private let m_relAtkGroup: CName;
  private let m_relDefGroup: CName;
  private let m_relPrevAtkDef: EAIAttitude;
  private let m_relPrevDefAtk: EAIAttitude;
  private let m_relWaitLogged: Bool;

  private final func EnsureHelpers() -> Void {
    if !IsDefined(this.m_liftCtrl) {
      this.m_liftCtrl = new NeonAscendancy_LiftController();
      this.m_liftCtrl.m_exitProbeResult = "untested";
      this.m_liftCtrl.m_pendingDepartFloor = -1;
    }
    if !IsDefined(this.m_embarkStage) {
      this.m_embarkStage = new NeonAscendancy_EmbarkStaging();
    }
  }

  public func OnAttach() -> Void {
    this.EnsureHelpers();
  }

  public func OnDetach() -> Void {
    this.m_tickerRunning = false;
    if IsDefined(this.m_liftCtrl) {
      this.m_liftCtrl.ClearStreamedDoors();
    }
    // S14: the world is tearing down; the plugin forgets every character (the
    // garrison's OnDetach calls NcForgetAllCharacters), so make no engine call
    // here and only drop our own state.
    this.ClearStateForDetach();
  }

  public final func RegisterStreamedDoor(door: wref<Door>) -> Void {
    this.EnsureHelpers();
    this.m_liftCtrl.RegisterStreamedDoor(door);
  }

  public final func IsLiveAttacker(entityId: EntityID) -> Bool {
    if !EntityID.IsDefined(entityId) {
      return false;
    }
    for u in this.m_units {
      if IsDefined(u) && u.m_entityId == entityId && IsDefined(u.m_unit) {
        let puppet = u.m_unit as ScriptedPuppet;
        if IsDefined(puppet) && !puppet.IsDead() && !puppet.IsIncapacitated() {
          return true;
        }
      }
    }
    return false;
  }

  // True while an attacker is waiting for, boarding, riding, or stepping out
  // of a raid lift (including newly-spawned plugin attackers still awaiting
  // registration). Squad-sync and combat-entry hooks consult this so fighting
  // downstairs or on the street never pulls waiting waves into Combat.
  public final func IsHeldOutAttacker(entityId: EntityID) -> Bool {
    if !NcAssaultIsActive() || !EntityID.IsDefined(entityId) {
      return false;
    }
    for u in this.m_units {
      if IsDefined(u) && u.m_entityId == entityId {
        return u.m_heldOut
          || NcAssaultGetAttackerWaitingForLift(u.m_slotIndex)
          || u.m_pendingTeleport
          || NcAssaultGetDirectiveKind(u.m_slotIndex) == 5;
      }
    }
    if NcAssaultGetRequiresLift() != 0 {
      for p in this.m_pending {
        if IsDefined(p) && p.m_isPlugin && p.m_entityId == entityId {
          return true;
        }
      }
    }
    return false;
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

  // S17: lift progress the raid QC reports. requires_lift=0 means the anchors
  // put no lift on the path, so boarded/arrived stay 0 by definition.
  public const final func GetRequiresLift() -> Int32 {
    return NcAssaultGetRequiresLift();
  }

  public const final func GetLiftBoardedCount() -> Int32 {
    return NcAssaultGetLiftBoardedCount();
  }

  public const final func GetLiftArrivedCount() -> Int32 {
    return NcAssaultGetLiftArrivedCount();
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

  // S18: the attacker side of the raid QC's Assault.Combat line: living
  // attackers, how many are in combat, how many still carry a move command.
  public final func QcCombatSummary() -> String {
    const game = this.GetGameInstance();
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    let paa: ref<AttitudeAgent>;
    if IsDefined(player) {
      paa = player.GetAttitudeAgent();
    }
    let alive = 0;
    let combat = 0;
    let alerted = 0;
    let relaxed = 0;
    let fear = 0;
    let otherState = 0;
    let moving = 0;
    let hostileToV = 0;
    let topIsV = 0;
    let topIsOther = 0;
    let topNone = 0;
    let minZ = 1.0e9;
    let maxZ = -1.0e9;
    for u in this.m_units {
      if !IsDefined(u) || !IsDefined(u.m_unit) {
        continue;
      }
      let puppet = u.m_unit as ScriptedPuppet;
      if !IsDefined(puppet) || puppet.IsDead() || puppet.IsIncapacitated() {
        continue;
      }
      alive += 1;
      const atkPos = puppet.GetWorldPosition();
      const z = atkPos.Z;
      minZ = MinF(minZ, z);
      maxZ = MaxF(maxZ, z);
      const hl = puppet.GetHighLevelStateFromBlackboard();
      if Equals(hl, gamedataNPCHighLevelState.Combat) {
        combat += 1;
      } else if Equals(hl, gamedataNPCHighLevelState.Alerted) {
        alerted += 1;
      } else if Equals(hl, gamedataNPCHighLevelState.Relaxed) {
        relaxed += 1;
      } else if Equals(hl, gamedataNPCHighLevelState.Fear) {
        fear += 1;
      } else {
        otherState += 1;
      }
      if IsDefined(u.m_moveCmd) {
        moving += 1;
      }
      let aa = puppet.GetAttitudeAgent();
      if IsDefined(aa)
        && IsDefined(paa)
        && Equals(aa.GetAttitudeTowards(paa), EAIAttitude.AIA_Hostile) {
        hostileToV += 1;
      }
      let tt = puppet.GetTargetTrackerComponent();
      let top: TrackedLocation;
      if IsDefined(tt)
        && tt.GetTopHostileThreat(false, top)
        && IsDefined(top.entity) {
        if IsDefined(player) && top.entity == player {
          topIsV += 1;
        } else {
          topIsOther += 1;
        }
      } else {
        topNone += 1;
      }
    }
    const zText = alive > 0 ? s"[\(minZ),\(maxZ)]" : "none";
    return s"atk_alive=\(alive) atk_combat=\(combat) atk_alerted=\(alerted) atk_relaxed=\(relaxed) atk_fear=\(fear) atk_other=\(otherState) atk_move_cmd=\(moving) atk_hostile_to_v=\(hostileToV) atk_top_v=\(topIsV) atk_top_other=\(topIsOther) atk_top_none=\(topNone) atk_z=\(zText)";
  }

  public final func GetLivingAttackerPositions() -> array<Vector4> {
    let positions: array<Vector4>;
    for u in this.m_units {
      if !IsDefined(u) || !IsDefined(u.m_unit) {
        continue;
      }
      let puppet = u.m_unit as ScriptedPuppet;
      if IsDefined(puppet) && (puppet.IsDead() || puppet.IsIncapacitated()) {
        continue;
      }
      ArrayPush(positions, u.m_unit.GetWorldPosition());
    }
    return positions;
  }

  public const final func GetSpawnSummary() -> String {
    return s"requested=\(this.m_spawnRequested) resolved=\(this.m_spawnResolved) failed=\(this.m_spawnFailed)";
  }

  // S15: the battle this slice belongs to (0 when direct/QC), the arrival wave
  // count, and attackers downed so far (the raid QC reports all three).
  public const final func GetBattleId() -> Int32 {
    return NcAssaultGetBattleId();
  }

  public const final func GetWaveCount() -> Int32 {
    return this.m_waveCount;
  }

  public const final func GetBattleAttackerDowns() -> Int32 {
    return this.m_attackerDowns;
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
    this.EnsureNodeStreamed(nodeId);
    if !NcAssaultStart(nodeId, attackerFactionId, squadSizeOverride) {
      return false;
    }
    this.OnLiveSliceStarted(game, nodeId, 0);
    return true;
  }

  // S15 / L30.1: start the live slice of an existing sim battle. The battle owns
  // the troops and the outcome; the slice is a view of it.
  public final func StartAssaultForBattle(battleId: Int32) -> Bool {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || battleId <= 0 {
      return false;
    }
    const nodeId = NcSimAssaultGetBattleTargetNodeId(battleId);
    if nodeId <= 0 {
      return false;
    }
    this.AbortAssault();
    this.EnsureNodeStreamed(nodeId);
    if !NcAssaultStartForBattle(battleId) {
      return false;
    }
    this.OnLiveSliceStarted(game, nodeId, battleId);
    return true;
  }

  // S15 / L30.1 + R3 2.1: the garrison tick calls this while V is near a node
  // that an active sim battle targets. It starts one slice per battle and does
  // not restart a battle whose slice already ended while V stayed in range.
  public final func TryStartFromSimBattle() -> Bool {
    if NcAssaultIsActive() {
      return false;
    }
    // S15 / R3 2.6.4: no slice is live, so any in-world flag is stale (a save
    // mid-raid persists the flag, not the transient entities). Clear it and let
    // the battle resume off screen if V is not in range.
    NcSimAssaultClearStaleInWorldOverrides();
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return false;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    if !IsDefined(player) {
      return false;
    }
    const pos = player.GetWorldPosition();
    const battleId = NcSimAssaultFindActiveBattleNear(pos.X, pos.Y, pos.Z);
    if battleId <= 0 {
      this.m_retiredBattleId = 0;
      return false;
    }
    if battleId == this.m_retiredBattleId {
      return false;
    }
    // Milestone #3: V's raid convoy for this battle is on its way; its crew
    // becomes the slice at the curb (StartAssaultWithExistingUnits).
    if NcTransitIsPlayerRaidInbound(battleId) {
      return false;
    }
    if !this.StartAssaultForBattle(battleId) {
      // Anchors gone, both sides the same faction, or troops gone: do not retry
      // this battle on every garrison tick.
      this.m_retiredBattleId = battleId;
      return false;
    }
    return true;
  }

  // Starts a live assault by adopting NPCs that just dismounted from a raid
  // convoy (zero despawn/respawn pop). Each entity in unitIds must have been
  // spawned via the plugin spawner (NcSpawnCharacter) so DespawnUnit cleans it
  // up symmetrically when the raid finishes.
  public final func StartAssaultWithExistingUnits(
    nodeId: Int32,
    attackerFactionId: Int32,
    battleId: Int32,
    unitIds: array<EntityID>,
    qcOnly: Bool
  ) -> Bool {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || nodeId <= 0 || attackerFactionId <= 0 {
      return false;
    }
    let liveObjs: array<ref<GameObject>>;
    for eid in unitIds {
      if !EntityID.IsDefined(eid) {
        continue;
      }
      let obj = GameInstance.FindEntityByID(game, eid) as GameObject;
      if !IsDefined(obj) {
        continue;
      }
      let puppet = obj as ScriptedPuppet;
      if IsDefined(puppet) && (puppet.IsDead() || puppet.IsIncapacitated()) {
        continue;
      }
      ArrayPush(liveObjs, obj);
    }
    const liveCount = ArraySize(liveObjs);
    if liveCount == 0 {
      return false;
    }

    this.AbortAssault();
    this.EnsureNodeStreamed(nodeId);
    let started = false;
    if battleId > 0 {
      started = NcAssaultStartForBattle(battleId);
    } else {
      started = NcAssaultStart(nodeId, attackerFactionId, Max(2, liveCount));
    }
    if !started {
      return false;
    }

    this.InitLiveSliceState(game, nodeId, battleId, false);
    this.m_qcOnly = qcOnly;
    const adoptCount = Min(liveCount, this.m_squadCount);
    this.m_nextSlotToSpawn = this.m_squadCount;
    this.m_spawnRequested = adoptCount;
    this.m_waveCount = 1;

    let i = 0;
    while i < adoptCount {
      let obj = liveObjs[i];
      this.RegisterAttacker(game, i, obj);
      const pos = obj.GetWorldPosition();
      NcAssaultUpdateAttackerState(i, pos.X, pos.Y, pos.Z, true);
      i += 1;
    }
    while i < this.m_squadCount {
      NcAssaultUpdateAttackerState(i, 0.0, 0.0, 0.0, false);
      i += 1;
    }

    NcLogInfo(
      s"Assault.ConvoyHandoff: node=\(NcGarrisonGetNodeCode(nodeId)) attacker=\(attackerFactionId) adopted=\(adoptCount) squad=\(this.m_squadCount) qc=\(qcOnly)"
    );
    this.ScheduleNextTick();
    return true;
  }

  private final func EnsureNodeStreamed(nodeId: Int32) -> Void {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    let garrisonSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem") as NeonAscendancy_GarrisonSystem;
    if IsDefined(garrisonSys) && !garrisonSys.IsNodeStreamed(nodeId) {
      garrisonSys.ForceRestreamNode(nodeId);
    }
  }

  private final func OnLiveSliceStarted(game: GameInstance, nodeId: Int32, battleId: Int32) -> Void {
    this.InitLiveSliceState(game, nodeId, battleId, true);
  }

  private final func InitLiveSliceState(game: GameInstance, nodeId: Int32, battleId: Int32, spawnInitialBatch: Bool) -> Void {
    this.EnsureHelpers();
    this.m_targetNodeId = nodeId;
    this.m_simBattleId = battleId;
    this.m_retiredBattleId = 0;
    this.m_squadCount = NcAssaultGetSquadCount();
    this.m_nextSlotToSpawn = 0;
    this.m_spawnRequested = 0;
    this.m_spawnResolved = 0;
    this.m_spawnFailed = 0;
    this.m_spawnSummaryLogged = false;
    this.m_waveCount = 0;
    this.m_attackerDowns = 0;
    this.m_lastLiftSummary = "";
    this.m_relocated = 0;
    this.m_embarkStage.Reset();
    this.m_liftCtrl.ResetForRaid(game);

    // S15 / L30.4: defenders already at the node get the raid's V-side
    // attitude now; attackers get theirs as they spawn, and later defenders in
    // GarrisonSystem.RegisterLiveUnit.
    let garrisonSys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem") as NeonAscendancy_GarrisonSystem;
    if IsDefined(garrisonSys) {
      garrisonSys.ApplyRaidAttitudeToStreamedDefenders();
    }

    const code = NcGarrisonGetNodeCode(nodeId);
    if battleId > 0 {
      NcLogInfo(
        s"Assault.BattleStart: node=\(code) battle=\(battleId) troops=\(NcSimAssaultGetBattleAttackerTroops(battleId)) squad=\(this.m_squadCount) requires_lift=\(NcAssaultGetRequiresLift())"
      );
    } else {
      NcLogInfo(
        s"Assault.Start: node=\(code) attacker=\(NcAssaultGetAttackerFactionId()) squad=\(this.m_squadCount) requires_lift=\(NcAssaultGetRequiresLift())"
      );
    }
    if spawnInitialBatch {
      this.SpawnNextBatch(game, this.GetAttackerWaveSize());
      this.m_spawnCooldownSec = 2.5;
      this.ScheduleNextTick();
    }
  }

  // S15 / L30.2: attackers arrive in waves of 8, one wave per assault tick.
  private final func GetAttackerWaveSize() -> Int32 {
    return 8;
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
    this.EnsureHelpers();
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
        this.m_liftCtrl.LeaveLift(u, true);
        this.RetireAttacker(game, u.m_entityId, u.m_unit);
      }
    }
    if NcAssaultIsActive() {
      this.m_lastLiftSummary = s"lift_carried=\(NcAssaultGetLiftRidersCarried()) lift_placed=\(NcAssaultGetLiftRidersPlaced()) exit_teleports=\(NcAssaultGetLiftExitTeleports()) relocated=\(this.m_relocated) exit_probe=\(this.m_liftCtrl.m_exitProbeResult)";
    }
    NcAssaultAbort();
    this.RestoreRaidGroupRelation(game);
    ArrayClear(this.m_pending);
    ArrayClear(this.m_units);
    this.m_targetNodeId = 0;
    this.m_squadCount = 0;
    this.m_nextSlotToSpawn = 0;
    this.m_qcOnly = false;
    this.m_liftCtrl.ShutdownForRaidEnd(game);
    // S15: keep V from restarting this battle's slice while V stays in range.
    if this.m_simBattleId > 0 {
      this.m_retiredBattleId = this.m_simBattleId;
    }
    this.m_simBattleId = 0;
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
    this.EnsureHelpers();
    this.m_tickerRunning = false;
    const dt = this.m_tickDt > 0.0 ? this.m_tickDt : 2.5;
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }

    // S14: resolve plugin-spawner requests and finish deferred despawns first,
    // whether or not the fight is still running.
    this.TickPendingSpawns(game, dt);
    this.PruneRetiringUnits(game);

    if !NcAssaultIsActive() {
      this.DropPendingSpawns(game);
      if ArraySize(this.m_retiring) > 0 {
        this.ScheduleNextTick();
      }
      return;
    }

    // 1. Continue staggered attacker spawns at staging_pos (waves of 8 every 2.5 s).
    if this.m_nextSlotToSpawn < this.m_squadCount {
      this.m_spawnCooldownSec -= dt;
      if this.m_spawnCooldownSec <= 0.0 {
        this.SpawnNextBatch(game, this.GetAttackerWaveSize());
        this.m_spawnCooldownSec = 2.5;
      }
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
        if IsDefined(puppet) && !u.m_downCounted {
          u.m_downCounted = true;
          this.m_attackerDowns += 1;
        }
        NcAssaultUpdateAttackerState(u.m_slotIndex, 0.0, 0.0, 0.0, false);
        // The body stays while V can see it (the owner saw one vanish mid
        // fight); the retire list removes it once it is off screen.
        this.m_liftCtrl.LeaveLift(u, true);
        this.RetireAttacker(game, u.m_entityId, u.m_unit);
        ArrayErase(this.m_units, ui);
        ui -= 1;
        continue;
      }
      const alive = IsDefined(puppet) && !puppet.IsIncapacitated();
      // S15 QC: a downed attacker is a hit taken by the attackers' side.
      if !alive && !u.m_downCounted && IsDefined(puppet) {
        u.m_downCounted = true;
        this.m_attackerDowns += 1;
      }
      const pos = obj.GetWorldPosition();
      // A jump the raid didn't make (no lift ride, no teleport of ours) is the
      // game warping an NPC that couldn't reach its target (e.g. stuck behind
      // a shut door or off-navmesh). Scale by tick dt so normal sprinting up
      // ramps/stairs (~5.5 m/s, up to 4 m climb in 2.5 s) and Sandevistan
      // combat dashes never false-trigger while true engine teleports do.
      const moved = Vector4.Distance(pos, u.m_lastPos);
      const speed = moved / MaxF(dt, 0.1);
      const dz = AbsF(pos.Z - u.m_lastPos.Z);
      const landedOnTarget = u.m_hasMoveTarget
        && (Vector4.Distance(pos, u.m_moveTarget)
          < 0.75
          || Vector4.Distance(pos, u.m_goalTarget) < 0.75);
      const inCombat = IsDefined(puppet)
        && Equals(puppet.GetHighLevelStateFromBlackboard(), gamedataNPCHighLevelState.Combat);
      if u.m_hasLastPos
        && !u.m_onLift
        && !u.m_jumpIsOurs
        && moved > 6.0
        && (landedOnTarget
          && speed > 7.5
          || !inCombat && speed > 8.5
          || inCombat && moved > 14.0 && speed > 9.5
          || dz > 6.0) {
        this.m_relocated += 1;
        NcLogInfo(
          s"Assault.Relocated: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) slot=\(u.m_slotIndex) dt=\(dt) moved=\(moved) speed=\(speed) dz=\(dz) onTarget=\(landedOnTarget) from=(\(u.m_lastPos.X),\(u.m_lastPos.Y),\(u.m_lastPos.Z)) to=(\(pos.X),\(pos.Y),\(pos.Z))"
        );
      }
      u.m_lastPos = pos;
      u.m_hasLastPos = true;
      u.m_jumpIsOurs = u.m_onLift;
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
      // S15 / L30.1: the live slice ends; the battle stays active and goes back
      // to off-screen resolution. No live outcome is written (R3 2.6).
      NcLogInfo(
        s"Assault.StreamOut: node=\(code) battle=\(this.m_simBattleId) attackers=\(ArraySize(this.m_units))"
      );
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
    let activeFloor = -1;
    let exitDir = Vector4(0.0, 0.0, 0.0, 0.0);
    if !IsDefined(this.m_liftCtrl.m_lift) {
      this.m_liftCtrl.m_lift = this.m_liftCtrl.ResolveLift(game);
      this.m_liftCtrl.SetNpcLinks(false);
    }
    if IsDefined(this.m_liftCtrl.m_lift) {
      let lps = this.m_liftCtrl.m_lift.GetDevicePS();
      if IsDefined(lps) {
        liftValid = true;
        cabMoving = lps.IsMoving();
        playerInCab = lps.IsPlayerInsideLift();
        // S18: the car is the lift's moving platform; the LiftDevice entity
        // stays where it was placed (z 27.31 for the whole server-room ride).
        cabPos = this.m_liftCtrl.m_lift.NeonAscendancy_GetCabPosition();
        exitDir = this.m_liftCtrl.m_lift.NeonAscendancy_GetCabExitDirection();
        activeFloor = lps.GetActiveFloor();
      }
    }

    // The walk-out point for the floor the car stands at, probed once per
    // floor on the navmesh.
    let exitValid = false;
    let exitPoint = Vector4(0.0, 0.0, 0.0, 1.0);
    let doorwayValid = false;
    let doorwayPoint = Vector4(0.0, 0.0, 0.0, 1.0);
    let straightClear = false;
    if liftValid && !cabMoving && activeFloor >= 0 {
      const idx = this
        .m_liftCtrl
        .EnsureExitProbed(
          game,
          this.m_targetNodeId,
          activeFloor,
          cabPos,
          this.m_units,
          garrisonSys
        );
      if idx >= 0 && this.m_liftCtrl.m_exitOk[idx] {
        exitValid = true;
        exitPoint = this.m_liftCtrl.m_exitPoints[idx];
        doorwayValid = true;
        doorwayPoint = this.m_liftCtrl.m_exitDoorways[idx];
        straightClear = this.m_liftCtrl.m_exitStraightClear[idx];
      }
    }

    // 5. Step the pure C++ 4-phase state machine.
    const phase = NcAssaultTick(
      dt,
      liftValid,
      cabMoving,
      playerInCab,
      cabPos.X,
      cabPos.Y,
      cabPos.Z,
      activeFloor,
      exitDir.X,
      exitDir.Y,
      exitValid,
      exitPoint.X,
      exitPoint.Y,
      exitPoint.Z
    );

    // S17: one Assault.Lift line per lift state change, so a raid that is meant
    // to ride an elevator shows whether boarding/disembarking ever happened.
    const liftState = NcAssaultGetLiftStateName();
    if !Equals(liftState, this.m_liftCtrl.m_lastLiftState) {
      this.m_liftCtrl.m_lastLiftState = liftState;
      const isRiding = Equals(liftState, "Riding");
      const isDisembarking = Equals(liftState, "Disembarking");
      const liftDoorsOpen = Equals(liftState, "Boarding Wave") || isDisembarking;
      let doorsOpened = -1;
      // On Boarding -> Riding, hold CloseDoors 1 tick until RideLift attach
      // & hold settle and ActionQuestForceGoToFloor fires.
      if !isRiding {
        this.m_liftCtrl.CloseDoors(game);
      }
      // Keep NPC off-mesh links disabled for the entire raid (even during
      // Disembarking: LiftDevice.m_offMeshConnectionComponent is a bi-directional
      // vertical link that warped disembarking slot=1 48 m back up to floor 1).
      this.m_liftCtrl.SetNpcLinks(false);
      if isDisembarking {
        this.m_liftCtrl.m_exitProbeResult = (exitValid ? "ok" : "none");
      }
      if liftDoorsOpen && IsDefined(this.m_liftCtrl.m_lift) && activeFloor >= 0 {
        doorsOpened = this
          .m_liftCtrl
          .OpenFloorDoors(game, this.m_targetNodeId, activeFloor, cabPos);
      }
      NcLogInfo(
        s"Assault.Lift: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) state=\(liftState) boarded=\(NcAssaultGetLiftBoardedCount()) arrived=\(NcAssaultGetLiftArrivedCount()) carried=\(NcAssaultGetLiftRidersCarried()) placed=\(NcAssaultGetLiftRidersPlaced()) cab_z=\(cabPos.Z) active_floor=\(activeFloor) moving=\(cabMoving) exit=(\(exitDir.X),\(exitDir.Y)) doors_opened=\(doorsOpened) atk_z=[\(this.AttackerHeights())]"
      );
      if isDisembarking {
        this.LogLiftWaveState("arrive", cabPos);
      }
    }
    if Equals(liftState, "Disembarking") && exitValid {
      this.m_liftCtrl.m_exitProbeResult = "ok";
    }

    const pendingFloor = NcAssaultGetPendingLiftFloor();

    // 7. Handle terminal outcomes: Phase 4 CaptureHandover (4) or Repelled (5).
    if phase == 4 {
      if this.m_qcOnly {
        NcLogInfo(
          s"Assault.QcEnd: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) phase=CaptureHandover"
        );
        this.AbortAssault();
        return;
      }
      if this.m_simBattleId > 0 {
        // S15 / L30.1: a battle-bound slice never flips ownership itself. The
        // sim's BattleResolved/ResolveCapture is the only capture authority; the
        // slice hands the win back and the hourly step finishes it.
        NcLogInfo(
          s"Assault.LiveCapture: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) battle=\(this.m_simBattleId) handed_to_sim=true"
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

    // S18: set the raid's group hostility once a live attacker can give its
    // attitude group (it can be missing when the attacker first registers).
    if !this.m_relSet && IsDefined(garrisonSys) {
      for ru in this.m_units {
        if IsDefined(ru) && IsDefined(ru.m_unit) {
          this.EnsureRaidGroupHostility(game, ru.m_unit, garrisonSys);
          break;
        }
      }
    }

    // Attackers that haven't reached the defended floor stay out of the fight:
    // neutral, senses/tracker off, Relaxed, and squad-sync blocked until they
    // clear the lift doorway (>= 4.2 m) on the defended floor.
    if IsDefined(garrisonSys) {
      this.HoldOutWaitingAttackers(garrisonSys);
    }

    // Probe dynamic 4-man embark staging formations around the elevator
    // entrance once per raid (using the real cab doorway as soon as the cab
    // sits on the embark floor, or provisionally around the breach point).
    if NcAssaultGetRequiresLift() != 0 {
      let sampleWaitZ = 0.0;
      let haveWaitUnit = false;
      let fallbackAnchor = Vector4(0.0, 0.0, 0.0, 1.0);
      let haveFallback = false;
      for wu in this.m_units {
        if IsDefined(wu)
          && IsDefined(wu.m_unit)
          && !wu.m_onLift
          && NcAssaultGetAttackerWaitingForLift(wu.m_slotIndex) {
          let wp = wu.m_unit as ScriptedPuppet;
          if IsDefined(wp) && !wp.IsDead() && !wp.IsIncapacitated() {
            const wpos = wp.GetWorldPosition();
            sampleWaitZ = wpos.Z;
            haveWaitUnit = true;
            if NcAssaultGetDirectiveKind(wu.m_slotIndex) == 1 {
              fallbackAnchor = Vector4(
                NcAssaultGetDirectiveX(wu.m_slotIndex),
                NcAssaultGetDirectiveY(wu.m_slotIndex),
                NcAssaultGetDirectiveZ(wu.m_slotIndex),
                1.0
              );
              haveFallback = true;
              break;
            }
          }
        }
      }
      const cabOnEmbark = liftValid
        && !cabMoving
        && doorwayValid
        && haveWaitUnit
        && AbsF(cabPos.Z - sampleWaitZ) <= 8.0;
      if cabOnEmbark {
        this
          .m_embarkStage
          .EnsureProbed(
            game,
            this.m_targetNodeId,
            this.m_squadCount,
            this.m_units,
            cabPos,
            doorwayPoint,
            true,
            exitDir,
            true,
            fallbackAnchor
          );
      } else if !this.m_embarkStage.m_probed && haveWaitUnit && haveFallback {
        this
          .m_embarkStage
          .EnsureProbed(
            game,
            this.m_targetNodeId,
            this.m_squadCount,
            this.m_units,
            fallbackAnchor,
            fallbackAnchor,
            false,
            Vector4(1.0, 0.0, 0.0, 0.0),
            false,
            fallbackAnchor
          );
      }
    }

    // 8. Execute C++ per-unit directives (BEFORE lift departure so RideLift
    // attach + hold + bump-off always run before ActionQuestForceGoToFloor).
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    let anyRideLift = false;
    for u in this.m_units {
      if !IsDefined(u) || !IsDefined(u.m_unit) {
        continue;
      }
      let puppet = u.m_unit as ScriptedPuppet;
      if !IsDefined(puppet) || puppet.IsDead() || puppet.IsIncapacitated() {
        continue;
      }
      // A teleport held back a tick so the car let go of the rider first: one
      // teleported while still attached stayed on the car, and the car itself
      // ended 48 m below the basement (owner's run, cab_z -69).
      if u.m_pendingTeleport && !u.m_onLift {
        u.m_pendingTeleport = false;
        u.m_jumpIsOurs = true;
        NeonAscendancy_SquadNav
          .TeleportNpc(game, u, puppet, u.m_pendingTeleportPos);
      }
      const kind = NcAssaultGetDirectiveKind(u.m_slotIndex);
      if kind == 1 {
        // MoveTo (Rally, Lift boarding/disembark, Anti-stall leapfrog)
        const tx = NcAssaultGetDirectiveX(u.m_slotIndex);
        const ty = NcAssaultGetDirectiveY(u.m_slotIndex);
        const tz = NcAssaultGetDirectiveZ(u.m_slotIndex);
        const targetPos = Vector4(tx, ty, tz, 1.0);
        const keepInCombat = NcAssaultGetDirectiveKeepsInCombat(u.m_slotIndex);
        const puppetPos = puppet.GetWorldPosition();
        const boardingCab = keepInCombat
          && liftValid
          && Vector4.Distance2D(targetPos, cabPos) < 2.2
          && AbsF(targetPos.Z - cabPos.Z) < 2.5;
        const exitStraightRange = straightClear ? 4.5 : 2.5;
        const exitingCab = keepInCombat
          && liftValid
          && !boardingCab
          && Vector4.Distance2D(puppetPos, cabPos) < exitStraightRange
          && AbsF(puppetPos.Z - cabPos.Z) < 2.5
          && Vector4.Distance2D(targetPos, cabPos) >= 2.5;
        const embarkStaging = keepInCombat
          && !boardingCab
          && !exitingCab
          && this.m_embarkStage.m_probed
          && NcAssaultGetAttackerWaitingForLift(u.m_slotIndex);
        let moveGoal = targetPos;
        let usesLiftOffMesh = false;
        let ignoreNav = false;
        let desiredDist = keepInCombat ? 1.0 : 1.5;
        let moveType = moveMovementType.Sprint;
        let useStop = false;
        if boardingCab {
          // Disable capsule bumping as riders step through the narrow doorway
          // onto their fixed cab-local 2x2 spots so they never jostle or warp.
          let bump = puppet.GetBumpComponent();
          if IsDefined(bump) {
            bump.Toggle(false);
          }
          // Walk straight onto the 2x2 cab spot in one controlled Run when in
          // clear line-of-sight of the open doorway; if behind a lobby corner,
          // approach the doorway on navmesh first and let that move carry the
          // unit within 3.2 m of the cab before pivoting in (no mid-stride
          // CancelMove from a flickering raycast).
          let directCabEntry = true;
          const cabDist = Vector4.Distance2D(puppetPos, cabPos);
          let continuingDoorwayApproach = false;
          if IsDefined(u.m_moveCmd)
            && !u.m_moveCmd.ignoreNavigation
            && this.m_embarkStage.m_hasDoorway
            && Vector4.Distance(u.m_goalTarget, this.m_embarkStage.m_doorway)
              <= 1.0
            && cabDist > 3.2 {
            let aiCheck = puppet.GetAIControllerComponent();
            if IsDefined(aiCheck) {
              const st = aiCheck.GetCommandState(u.m_moveCmd);
              if Equals(st, AICommandState.Executing)
                || Equals(st, AICommandState.Enqueued) {
                continuingDoorwayApproach = true;
              }
            }
          }
          if continuingDoorwayApproach {
            directCabEntry = false;
          } else if cabDist >= 2.8 {
            if cabDist > 6.5 {
              directCabEntry = false;
            } else if this.m_embarkStage.m_hasDoorway {
              let nav = GameInstance.GetAINavigationSystem(game);
              if IsDefined(nav) {
                let los = nav
                  .FindWallInLineForCharacter(puppetPos, this.m_embarkStage.m_doorway, 0.4, puppet);
                if !Equals(los.status, worldNavigationRequestStatus.OK)
                  || los.isHit {
                  directCabEntry = false;
                }
              }
            }
          }
          moveType = moveMovementType.Run;
          if directCabEntry {
            usesLiftOffMesh = true;
            ignoreNav = true;
            desiredDist = 0.25;
            useStop = true;
          } else {
            if this.m_embarkStage.m_hasDoorway {
              moveGoal = this.m_embarkStage.m_doorway;
            }
            desiredDist = 0.5;
            useStop = false;
          }
        } else if exitingCab {
          usesLiftOffMesh = true;
          ignoreNav = true;
          desiredDist = (straightClear ? 0.6 : 0.4);
          if !straightClear {
            // Tight T-junction lobby: walk straight out of the navmesh-less cab
            // onto walkable navmesh at the doorway (~3.0 m), then let navmesh
            // pathing turn the corner to LobbySpot (~5.8 m). When straightClear
            // is true, keep targetPos (LobbySpot) so riders exit in one single
            // uninterrupted sprint with zero mid-doorway CancelMove stutter.
            if doorwayValid {
              moveGoal = doorwayPoint;
            } else if SqrtF(exitDir.X * exitDir.X + exitDir.Y * exitDir.Y) > 0.5 {
              moveGoal = Vector4(
                cabPos.X + exitDir.X * 3.0,
                cabPos.Y + exitDir.Y * 3.0,
                cabPos.Z,
                1.0
              );
            }
          }
        } else if embarkStaging {
          moveGoal = this
            .m_embarkStage
            .GetTargetForUnit(u.m_slotIndex, this.m_units, targetPos);
          // Keep one consistent Sprint moveType all the way to the formation
          // spot (never flip Sprint -> Run mid-stride, which triggers CancelMove
          // and halts units mid-approach).
          moveType = moveMovementType.Sprint;
          desiredDist = 0.45;
          useStop = true;
        }
        NeonAscendancy_SquadNav
          .SendMoveTo(
            game,
            u,
            puppet,
            moveGoal,
            keepInCombat,
            desiredDist,
            usesLiftOffMesh,
            ignoreNav,
            moveType,
            useStop
          );
      } else if kind == 2 {
        // Engage (Phase 2 Native Combat Handover via AddThreat + MoveTo if distant)
        const targetHash = NcAssaultGetDirectiveEntityHash(u.m_slotIndex);
        if IsDefined(garrisonSys) {
          let defObj = garrisonSys.FindLivingDefenderByHash(targetHash);
          if IsDefined(defObj) {
            this.SendEngage(u, puppet, defObj);
          }
        }
      } else if kind == 3 && IsDefined(player) {
        // FollowPlayer
        NeonAscendancy_SquadNav.SendFollowPlayer(puppet, player);
      } else if kind == 4 {
        // Hold
        NeonAscendancy_SquadNav.SendHoldPosition(puppet);
      } else if kind == 6 {
        // Ride: attach to the lift car so it carries the rider, and keep the
        // rider still for the ride. A wave that boarded in combat kept moving,
        // was pushed onto the car's roof and arrived 4 m above the floor; the
        // hold (as vanilla's roadblock police hold in combat) and no bumping
        // keep it standing in the car.
        let ai = puppet.GetAIControllerComponent();
        if IsDefined(ai) {
          NeonAscendancy_SquadNav.CancelMove(u, ai);
          let hold = new AIHoldPositionCommand();
          hold.duration = 60.0;
          hold.ignoreInCombat = false;
          ai.SendCommand(hold);
          u.m_rideHold = hold;
        }
        let bump = puppet.GetBumpComponent();
        if IsDefined(bump) {
          bump.Toggle(false);
        }
        if IsDefined(this.m_liftCtrl.m_lift) {
          u.m_onLift = NcMovingPlatformAttach(this.m_liftCtrl.m_lift, puppet, true);
        }
        anyRideLift = true;
      } else if kind == 7 {
        // Detach from the stopped platform right away, but keep m_rideHold and
        // bump-off until doors open and SendMoveTo launches the exit sprint so
        // riders stay poised instead of shuffling/bumping inside the closed cab.
        this.m_liftCtrl.LeaveLift(u, false);
      } else if kind == 5 {
        // S18: Teleport: a rider the car didn't carry lands on open lobby floor,
        // and one still in the car when it leaves goes to the lobby. An attached
        // rider is detached now and moved next tick via AITeleportCommand.
        const tp = Vector4(
          NcAssaultGetDirectiveX(u.m_slotIndex),
          NcAssaultGetDirectiveY(u.m_slotIndex),
          NcAssaultGetDirectiveZ(u.m_slotIndex),
          1.0
        );
        u.m_jumpIsOurs = true;
        if u.m_onLift {
          this.m_liftCtrl.LeaveLift(u, true);
          u.m_pendingTeleport = true;
          u.m_pendingTeleportPos = tp;
        } else {
          NeonAscendancy_SquadNav.TeleportNpc(game, u, puppet, tp);
        }
      }
    }

    if anyRideLift {
      this.LogLiftWaveState("depart", cabPos);
    }

    // 9. Dispatch pending lift floor command. On Boarding -> Riding (anyRideLift),
    // wait 1 tick (0.5 s) so MovingPlatformAttachEntity and AIHoldPositionCommand
    // settle before CloseDoors locks lift_door_1 and ActionQuestForceGoToFloor
    // enables safeguard colliders and departs.
    if this.m_liftCtrl.m_pendingDepartFloor
      >= 0
      && Equals(liftState, "Riding")
      && IsDefined(this.m_liftCtrl.m_lift) {
      this.m_liftCtrl.CloseDoors(game);
      this.m_liftCtrl.QueueGoToFloor(this.m_liftCtrl.m_pendingDepartFloor);
      this.m_liftCtrl.m_pendingDepartFloor = -1;
    } else if pendingFloor >= 0 && IsDefined(this.m_liftCtrl.m_lift) {
      if Equals(liftState, "Riding") && anyRideLift {
        this.m_liftCtrl.m_pendingDepartFloor = pendingFloor;
      } else {
        this.m_liftCtrl.QueueGoToFloor(pendingFloor);
        this.m_liftCtrl.m_pendingDepartFloor = -1;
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
      let dt = 2.5;
      if NcAssaultIsActive() {
        const phaseName = NcAssaultGetPhaseName();
        if Equals(phaseName, "Lift Transit") {
          dt = 0.5;
        } else if Equals(phaseName, "Phase 1: Rally & Advance") {
          dt = 1.0;
        }
      }
      let cb = new NeonAscendancy_AssaultTickCallback();
      cb.m_system = this;
      this.m_tickDt = dt;
      ds.DelayCallback(cb, dt, false);
      this.m_tickerRunning = true;
    }
  }

  private final func ClearStateForDetach() -> Void {
    NcAssaultAbort();
    this.RestoreRaidGroupRelation(this.GetGameInstance());
    ArrayClear(this.m_pending);
    ArrayClear(this.m_units);
    ArrayClear(this.m_retiring);
    this.m_targetNodeId = 0;
    this.m_squadCount = 0;
    this.m_nextSlotToSpawn = 0;
    this.m_qcOnly = false;
    if IsDefined(this.m_liftCtrl) {
      this.m_liftCtrl.ShutdownForRaidEnd(this.GetGameInstance());
    }
    if IsDefined(this.m_embarkStage) {
      this.m_embarkStage.Reset();
    }
    if this.m_simBattleId > 0 {
      this.m_retiredBattleId = this.m_simBattleId;
    }
    this.m_simBattleId = 0;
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
    // S17: this wave's spawn centroid and floor, so a raid that stalls above
    // (or below) its target is visible in the log without a re-run.
    let sumX = 0.0;
    let sumY = 0.0;
    let sumZ = 0.0;
    let minZ = 1.0e9;
    let maxZ = -1.0e9;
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
      sumX += x;
      sumY += y;
      sumZ += z;
      minZ = MinF(minZ, z);
      maxZ = MaxF(maxZ, z);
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
        p.m_ageSec = 0.0;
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
    // S15 / L30.2: one arrival wave per tick that issued attackers.
    if issued > 0 {
      this.m_waveCount += 1;
      // S17: centroid and floor of this wave (0.1 m), so a squad that spawns on
      // a different floor from its target is visible in the log alone.
      const inv = 1.0 / Cast<Float>(issued);
      const cx = Cast<Float>(RoundF(sumX * inv * 10.0)) / 10.0;
      const cy = Cast<Float>(RoundF(sumY * inv * 10.0)) / 10.0;
      const cz = Cast<Float>(RoundF(sumZ * inv * 10.0)) / 10.0;
      NcLogInfo(
        s"Assault.Wave: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) wave=\(this.m_waveCount) issued=\(issued) centroid=(\(cx),\(cy),\(cz)) floor_z=[\(Cast<Float>(RoundF(minZ * 10.0)) / 10.0),\(Cast<Float>(RoundF(maxZ * 10.0)) / 10.0)]"
      );
    }
    this.MaybeLogSpawnSummary();
  }

  // S14: poll each in-flight attacker id every tick; an id that has not
  // resolved in 10 s is a failed spawn and is dropped.
  private final func TickPendingSpawns(game: GameInstance, dt: Float) -> Void {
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
      p.m_ageSec += dt;
      if p.m_ageSec >= 10.0 {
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
    if !IsDefined(unit)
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

  // S15 / L30.4: applied when a defender spawns into a raid that is already
  // live, so late defenders are hostile to every attacker and follow V's side.
  public final func ApplyRaidAttitudeToDefender(defender: ref<GameObject>) -> Void {
    if !IsDefined(defender) {
      return;
    }
    const game = this.GetGameInstance();
    let player: ref<GameObject>;
    if GameInstance.IsValid(game) {
      player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    }
    let defAA = defender.GetAttitudeAgent();
    if !IsDefined(defAA) {
      return;
    }
    if IsDefined(player) {
      let paa = player.GetAttitudeAgent();
      if IsDefined(paa) {
        defAA.SetAttitudeTowards(paa, this.PlayerAttitudeForSide(false));
      }
    }
    // Pull seated defenders (including the node boss/lieutenant) out of casual
    // couch/lean workspots so they stand up and defend when the raid starts.
    // Force-stop the workspot directly (static crowd workspots ignore fast
    // exit), abort AIUseWorkspotCommand, wake them to Alerted, and step them
    // off furniture onto connected clear navmesh via AITeleportCommand.
    if GameInstance.IsValid(game) {
      let wsSys = GameInstance.GetWorkspotSystem(game);
      const wasInWorkspot = IsDefined(wsSys) && wsSys.IsActorInWorkspot(defender);
      if wasInWorkspot {
        wsSys.StopNpcInWorkspot(defender);
      }
      let defPuppet = defender as ScriptedPuppet;
      if IsDefined(defPuppet) {
        let defAi = defPuppet.GetAIControllerComponent();
        if IsDefined(defAi) {
          defAi.CancelOrInterruptCommand(n"AIUseWorkspotCommand", true, false);
        }
        if Equals(
          defPuppet.GetHighLevelStateFromBlackboard(),
          gamedataNPCHighLevelState.Relaxed
        ) {
          NPCPuppet
            .ChangeHighLevelState(defPuppet, gamedataNPCHighLevelState.Alerted);
        }
      }
      if wasInWorkspot {
        const nid = this.m_targetNodeId;
        const hasGoal = nid > 0;
        const goal = hasGoal ? Vector4(
          NcGarrisonGetNodeAreaX(nid),
          NcGarrisonGetNodeAreaY(nid),
          NcGarrisonGetNodeAreaZ(nid),
          1.0
        ) : Vector4(0.0, 0.0, 0.0, 1.0);
        NeonAscendancy_SquadNav
          .ScheduleClearFurnitureClip(game, defender, goal, hasGoal, 0.35);
        NeonAscendancy_SquadNav
          .ScheduleClearFurnitureClip(game, defender, goal, hasGoal, 1.2);
      }
    }
    for u in this.m_units {
      if !IsDefined(u) || !IsDefined(u.m_unit) {
        continue;
      }
      let atkAA = u.m_unit.GetAttitudeAgent();
      if IsDefined(atkAA) {
        const att = u.m_heldOut ? EAIAttitude.AIA_Neutral : EAIAttitude.AIA_Hostile;
        atkAA.SetAttitudeTowards(defAA, att);
        defAA.SetAttitudeTowards(atkAA, att);
      }
    }
  }

  private final func HoldOutWaitingAttackers(garrisonSys: ref<NeonAscendancy_GarrisonSystem>) -> Void {
    const game = this.GetGameInstance();
    let player = GameInstance.IsValid(game) ? GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject() : null;
    let paa = IsDefined(player) ? player.GetAttitudeAgent() : null;
    let defenders = garrisonSys.GetRaidDefenders();
    const vSideAttitude = this.PlayerAttitudeForSide(true);
    for u in this.m_units {
      if !IsDefined(u) || !IsDefined(u.m_unit) {
        continue;
      }
      let puppet = u.m_unit as ScriptedPuppet;
      let atkAA = u.m_unit.GetAttitudeAgent();
      if !IsDefined(atkAA) {
        continue;
      }
      const waiting = NcAssaultGetAttackerWaitingForLift(u.m_slotIndex)
        || u.m_pendingTeleport
        || NcAssaultGetDirectiveKind(u.m_slotIndex) == 5;
      if !waiting && !u.m_heldOut {
        continue;
      }
      if waiting {
        NeonAscendancy_CombatIsolation
          .IsolateWaitingUnit(u, puppet, atkAA, paa, defenders, this.m_relSet, this.m_relAtkGroup);
      } else {
        NeonAscendancy_CombatIsolation
          .ReleaseUnitToCombat(u, puppet, atkAA, paa, defenders, this.m_relAtkGroup, vSideAttitude);
      }
    }
  }

  // S15 / L30.4: which side V is on. 1 = V attacking (V's faction, or an
  // accepted assault-support contract for this node), 2 = V defending (V's
  // faction, or an accepted node-defense contract: friendly or employed),
  // 0 = neither side knows V (both stay neutral).
  private final func ResolvePlayerRaidSide() -> Int32 {
    const attackerFaction = NcAssaultGetAttackerFactionId();
    const defenderFaction = NcGarrisonGetNodeFactionId(this.m_targetNodeId);
    const playerFaction = NcMapGetPlayerFactionId();
    if playerFaction > 0 && playerFaction == attackerFaction {
      return 1;
    }
    if playerFaction > 0 && playerFaction == defenderFaction {
      return 2;
    }
    let i = 0;
    while i < NcContractGetCount() {
      const contractId = NcContractGetId(i);
      // 1 = ContractStatus.Accepted
      if NcContractGetStatus(contractId)
        == 1
        && NcContractGetTargetNodeId(contractId) == this.m_targetNodeId {
        const kind = NcContractGetKind(contractId);
        const sponsor = NcContractGetSponsorFactionId(contractId);
        if Equals(kind, "assault_support") && sponsor == attackerFaction {
          return 1;
        }
        if Equals(kind, "node_defense") && sponsor == defenderFaction {
          return 2;
        }
      }
      i += 1;
    }
    return 0;
  }

  // S18: per-agent hostility only works one way between some gangs. In the
  // server-room raid (Scavengers attacking Tyger Claws) the guards fought, but
  // the attackers never had a hostile threat (atk_top_none for every living
  // attacker), even while being shot. The group relation wins there, so for the
  // raid the two attitude groups are hostile both ways (SetAttitudeRelation is
  // not saved), and the old relations come back when the raid ends.
  private final func EnsureRaidGroupHostility(
    game: GameInstance,
    attacker: ref<GameObject>,
    garrisonSys: ref<NeonAscendancy_GarrisonSystem>
  ) -> Void {
    if this.m_relSet || !IsDefined(attacker) {
      return;
    }
    // The first try ran as the attacker's entity appeared, before its
    // attitude agent existed, and returned without a word (no Assault.Relation
    // line in the run). Read the group through the attitude system by entity
    // id, and the raid tick retries until the relation is set.
    let attSys = GameInstance.GetAttitudeSystem(game);
    if !IsDefined(attSys) {
      this.LogRelationWait("no attitude system");
      return;
    }
    let atkGroup = attSys.GetAttitudeGroup(attacker.GetEntityID());
    let atkAA = attacker.GetAttitudeAgent();
    if !IsNameValid(atkGroup) && IsDefined(atkAA) {
      atkGroup = atkAA.GetAttitudeGroup();
    }
    const defGroup = garrisonSys.GetRaidDefenderAttitudeGroup();
    if !IsNameValid(atkGroup) || !IsNameValid(defGroup) {
      this
        .LogRelationWait(s"atk=\(NameToString(atkGroup)) def=\(NameToString(defGroup))");
      return;
    }
    if Equals(atkGroup, defGroup) {
      NcLogInfo(
        s"Assault.Relation: skipped atk=\(NameToString(atkGroup)) def=\(NameToString(defGroup))"
      );
      return;
    }
    this.m_relAtkGroup = atkGroup;
    this.m_relDefGroup = defGroup;
    this.m_relPrevAtkDef = attSys.GetAttitudeRelation(atkGroup, defGroup);
    this.m_relPrevDefAtk = attSys.GetAttitudeRelation(defGroup, atkGroup);
    attSys.SetAttitudeRelation(atkGroup, defGroup, EAIAttitude.AIA_Hostile);
    attSys.SetAttitudeRelation(defGroup, atkGroup, EAIAttitude.AIA_Hostile);
    this.m_relSet = true;
    NcLogInfo(
      s"Assault.Relation: atk=\(NameToString(atkGroup)) def=\(NameToString(defGroup)) was=\(EnumInt(this.m_relPrevAtkDef))/\(EnumInt(this.m_relPrevDefAtk)) now=hostile"
    );
  }

  private final func LogRelationWait(reason: String) -> Void {
    if !this.m_relWaitLogged {
      this.m_relWaitLogged = true;
      NcLogInfo(s"Assault.Relation: waiting (\(reason))");
    }
  }

  private final func RestoreRaidGroupRelation(game: GameInstance) -> Void {
    this.m_relWaitLogged = false;
    if !this.m_relSet {
      return;
    }
    this.m_relSet = false;
    if !GameInstance.IsValid(game) {
      return;
    }
    let attSys = GameInstance.GetAttitudeSystem(game);
    if IsDefined(attSys) {
      attSys
        .SetAttitudeRelation(this.m_relAtkGroup, this.m_relDefGroup, this.m_relPrevAtkDef);
      attSys
        .SetAttitudeRelation(this.m_relDefGroup, this.m_relAtkGroup, this.m_relPrevDefAtk);
    }
  }

  private final func PlayerAttitudeForSide(isAttacker: Bool) -> EAIAttitude {
    const side = this.ResolvePlayerRaidSide();
    if side == 0 {
      return EAIAttitude.AIA_Neutral;
    }
    const vOnAttackerSide = side == 1;
    if vOnAttackerSide == isAttacker {
      return EAIAttitude.AIA_Friendly;
    }
    return EAIAttitude.AIA_Hostile;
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

    // 2. L30.4: read the squad's real attitude group for the raid relation
    // BEFORE isolating lift-bound attackers into `neutral`. Non-lift attackers
    // get mutual hostility right away; lift-bound attackers start isolated so
    // ambient street gang members cannot drag them into combat on spawn.
    if IsDefined(garrisonSys) {
      this.EnsureRaidGroupHostility(game, obj, garrisonSys);
    }

    NcAssaultBindAttacker(entityHash, slotIdx);
    let u = new NeonAscendancy_AssaultUnit();
    u.m_slotIndex = slotIdx;
    u.m_entityId = eid;
    u.m_unit = obj;
    u.m_downCounted = false;
    ArrayPush(this.m_units, u);

    const waitingForLift = NcAssaultGetAttackerWaitingForLift(slotIdx);
    let atkAA = obj.GetAttitudeAgent();
    let paa = IsDefined(player) ? player.GetAttitudeAgent() : null;
    if waitingForLift {
      if IsDefined(atkAA) {
        let defenders: array<wref<GameObject>>;
        if IsDefined(garrisonSys) {
          defenders = garrisonSys.GetRaidDefenders();
        }
        NeonAscendancy_CombatIsolation
          .IsolateWaitingUnit(
            u,
            obj as ScriptedPuppet,
            atkAA,
            paa,
            defenders,
            this.m_relSet,
            this.m_relAtkGroup
          );
      } else {
        u.m_heldOut = true;
      }
    } else {
      if IsDefined(atkAA) && IsDefined(paa) {
        atkAA.SetAttitudeTowards(paa, this.PlayerAttitudeForSide(true));
      }
      if IsDefined(garrisonSys) {
        garrisonSys.SetMutualHostilityWith(obj);
      }
    }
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

  // Every living attacker's height, rounded: shows riders the car carried,
  // left behind, or dragged back up.
  private final func AttackerHeights() -> String {
    let out = "";
    for u in this.m_units {
      let p = u.m_unit as ScriptedPuppet;
      if !IsDefined(p) || p.IsDead() || p.IsIncapacitated() {
        continue;
      }
      const pos = p.GetWorldPosition();
      const z = pos.Z;
      out += (StrLen(out) > 0 ? "," : "") + IntToString(RoundF(z));
    }
    return out;
  }

  // Living attackers that haven't reached the defended floor yet.
  public final func CountWaitingForLift() -> Int32 {
    let n = 0;
    for u in this.m_units {
      if IsDefined(u) && NcAssaultGetAttackerWaitingForLift(u.m_slotIndex) {
        n += 1;
      }
    }
    return n;
  }

  public final func GetLiftCheckSummary() -> String {
    if !NcAssaultIsActive() && StrLen(this.m_lastLiftSummary) > 0 {
      return this.m_lastLiftSummary;
    }
    const probeRes = IsDefined(this.m_liftCtrl) ? this.m_liftCtrl.m_exitProbeResult : "untested";
    return s"lift_carried=\(NcAssaultGetLiftRidersCarried()) lift_placed=\(NcAssaultGetLiftRidersPlaced()) exit_teleports=\(NcAssaultGetLiftExitTeleports()) relocated=\(this.m_relocated) exit_probe=\(probeRes)";
  }

  // Per-wave rider diagnostic on depart/arrive: logs exact cab distance, Z,
  // high-level state, attach flag, squad count, senses/tracker state, and top
  // threat for every rider near the cab or currently attached.
  private final func LogLiftWaveState(dir: String, cab: Vector4) -> Void {
    let out = "";
    for u in this.m_units {
      if !IsDefined(u) || !IsDefined(u.m_unit) {
        continue;
      }
      let p = u.m_unit as ScriptedPuppet;
      if !IsDefined(p) || p.IsDead() || p.IsIncapacitated() {
        continue;
      }
      const pos = p.GetWorldPosition();
      const d2 = Vector4.Distance2D(pos, cab);
      if !u.m_onLift && d2 > 4.5 {
        continue;
      }
      const hl = EnumInt(p.GetHighLevelStateFromBlackboard());
      let sqCount = 0;
      let smc = p.GetSquadMemberComponent();
      if IsDefined(smc) {
        let sqs = smc.MySquads();
        sqCount = ArraySize(sqs);
      }
      let senses = p.GetSensesComponent();
      const snOn = IsDefined(senses) && senses.IsEnabled() ? 1 : 0;
      let tt = p.GetTargetTrackerComponent();
      const ttOn = IsDefined(tt) && tt.IsEnabled() ? 1 : 0;
      let top: TrackedLocation;
      const hasThr = IsDefined(tt)
        && tt.GetTopHostileThreat(false, top)
        && IsDefined(top.entity) ? 1 : 0;
      out
        += (StrLen(out) > 0 ? " " : "")
          + s"s\(u.m_slotIndex):d=\(FloatToStringPrec(d2, 2)),z=\(FloatToStringPrec(pos.Z, 1)),hl=\(hl),on=\(u.m_onLift ? 1 : 0),sq=\(sqCount),sn=\(snOn),tt=\(ttOn),thr=\(hasThr)";
    }
    NcLogInfo(
      s"Assault.LiftWave: dir=\(dir) cab=(\(FloatToStringPrec(cab.X, 1)),\(FloatToStringPrec(cab.Y, 1)),\(FloatToStringPrec(cab.Z, 1))) riders=[\(out)]"
    );
  }

  private final func HasClearStaticLos(game: GameInstance, a: Vector4, b: Vector4) -> Bool {
    let sq = GameInstance.GetSpatialQueriesSystem(game);
    if !IsDefined(sq) {
      return true;
    }
    let hit: TraceResult;
    const fromPt = Vector4(a.X, a.Y, a.Z + 1.4, 1.0);
    const toPt = Vector4(b.X, b.Y, b.Z + 1.4, 1.0);
    return !sq.SyncRaycastByCollisionGroup(fromPt, toPt, n"Static", hit, true, false);
  }

  private final func SendEngage(
    u: ref<NeonAscendancy_AssaultUnit>,
    attacker: ref<ScriptedPuppet>,
    defender: ref<GameObject>
  ) -> Void {
    const game = attacker.GetGame();
    const atkPos = attacker.GetWorldPosition();
    const defPos = defender.GetWorldPosition();
    const defDist = Vector4.Distance(atkPos, defPos);
    const hasLos = defDist <= 6.0 || this.HasClearStaticLos(game, atkPos, defPos);
    let ai = attacker.GetAIControllerComponent();
    if IsDefined(ai) {
      NeonAscendancy_SquadNav.CancelRideHold(u, ai);
    }
    let atkAA = attacker.GetAttitudeAgent();
    let defAA = defender.GetAttitudeAgent();
    if IsDefined(atkAA) && IsDefined(defAA) {
      atkAA.SetAttitudeTowards(defAA, EAIAttitude.AIA_Hostile);
      defAA.SetAttitudeTowards(atkAA, EAIAttitude.AIA_Hostile);
    }
    // S18: keep V out of the attacker's fight unless V is on the other side.
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    let vAttitude = this.PlayerAttitudeForSide(true);
    if IsDefined(player) && IsDefined(atkAA) {
      let paa = player.GetAttitudeAgent();
      if IsDefined(paa) {
        atkAA.SetAttitudeTowards(paa, vAttitude);
      }
    }
    // Never inject accuracy=1.0 wallhack threats through solid Static walls
    // (perimeter concrete walls cause both sides to fire into walls and warp
    // through geometry). Keep navigating around the wall on navmesh until LOS
    // opens up; mutual AIA_Hostile ensures native senses engage immediately on sight.
    if !hasLos {
      NeonAscendancy_SquadNav
        .SendMoveTo(
          game,
          u,
          attacker,
          defPos,
          false,
          2.0,
          false,
          false,
          moveMovementType.Sprint,
          false
        );
      return;
    }
    // Hand the attacker to its combat AI once within 22 m AND already in
    // Combat: waiting for Combat lets a rider that just cleared the lift
    // doorway keep its forward stride into the lobby while AddThreat wakes up
    // combat AI instead of slamming on the brakes while still Relaxed.
    const inCombat = Equals(attacker.GetHighLevelStateFromBlackboard(), gamedataNPCHighLevelState.Combat);
    if defDist <= 22.0 && inCombat {
      if IsDefined(ai) {
        NeonAscendancy_SquadNav.CancelMove(u, ai);
      }
      u.m_hasMoveTarget = false;
    }
    let atkTT = attacker.GetTargetTrackerComponent();
    if IsDefined(atkTT) {
      if IsDefined(player) && !Equals(vAttitude, EAIAttitude.AIA_Hostile) {
        atkTT.DeactivateThreat(player);
      }
      atkTT.AddThreat(defender, true, defPos, 1.0, -1.0, false);
      atkTT.ActivateThreat(defender);
    }
    let defPuppet = defender as ScriptedPuppet;
    if IsDefined(defPuppet) {
      let defTT = defPuppet.GetTargetTrackerComponent();
      if IsDefined(defTT) {
        defTT.AddThreat(attacker, true, atkPos, 1.0, -1.0, false);
      }
    }
    // If still far from target (> 22 m), keep pushing forward while engaging.
    if defDist > 22.0 {
      NeonAscendancy_SquadNav
        .SendMoveTo(
          game,
          u,
          attacker,
          defPos,
          false,
          1.5,
          false,
          false,
          moveMovementType.Sprint,
          false
        );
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

