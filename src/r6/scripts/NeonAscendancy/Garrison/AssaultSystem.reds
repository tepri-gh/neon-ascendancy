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
  public let m_downCounted: Bool;
  // S18: the move command this attacker is carrying out, so a new one or an
  // engage replaces it instead of stacking behind it.
  public let m_moveCmd: ref<AIMoveToCommand>;
  // Attached to the lift car's moving platform (RideLift) and not yet detached.
  public let m_onLift: Bool;
  // The hold that keeps a rider still for the ride.
  public let m_rideHold: ref<AIHoldPositionCommand>;
  // A teleport waiting for the rider's detach to go through first.
  public let m_pendingTeleport: Bool;
  public let m_pendingTeleportPos: Vector4;
  // Kept out of the fight while it waits for the lift (neutral towards the
  // defenders), so it rides calm.
  public let m_heldOut: Bool;
  // Relocation check: the last position seen, and whether the next move is
  // ours (a teleport) rather than the game's.
  public let m_lastPos: Vector4;
  public let m_hasLastPos: Bool;
  public let m_jumpIsOurs: Bool;
  // The last move target sent, to recognise the game putting the NPC there.
  public let m_moveTarget: Vector4;
  public let m_hasMoveTarget: Bool;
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
  // Doors at the car the raid opened itself (not the floor terminal's, which
  // the lift relocks on departure), and whether each was locked before.
  private let m_liftDoors: array<ref<DoorControllerPS>>;
  // Walk-out points probed on the navmesh, one per lift floor index.
  private let m_exitFloors: array<Int32>;
  private let m_exitOk: array<Bool>;
  private let m_exitPoints: array<Vector4>;
  // The probe's result at the floor riders last got off ("untested" until a
  // wave disembarks), and attackers the game moved by itself.
  private let m_exitProbeResult: String;
  private let m_relocated: Int32;
  private let m_liftDoorsWasLocked: array<Bool>;
  // S15 / L30.1: the sim battle this live slice is a view of (0 = a direct/QC
  // slice). m_retiredBattleId suppresses restarting that battle while V stays
  // in range, so a finished slice does not loop.
  private let m_simBattleId: Int32;
  private let m_retiredBattleId: Int32;
  // S15 / L30.2: arrival waves (one batch of 8 per assault tick) and the
  // attacker down count the raid QC reports.
  private let m_waveCount: Int32;
  private let m_attackerDowns: Int32;
  // S17: last lift state name, so Assault.Lift logs each transition once.
  private let m_lastLiftState: String;
  // S18: the attitude-group relation the raid made hostile, and what it was.
  private let m_relSet: Bool;
  private let m_relAtkGroup: CName;
  private let m_relDefGroup: CName;
  private let m_relPrevAtkDef: EAIAttitude;
  private let m_relPrevDefAtk: EAIAttitude;
  private let m_relWaitLogged: Bool;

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

  // S17: the living attackers' world positions. The raid QC measures how close
  // the squad actually got to the defenders (a "fought=none" run needs the
  // distance, not just the phase name).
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
    if !this.StartAssaultForBattle(battleId) {
      // Anchors gone, both sides the same faction, or troops gone: do not retry
      // this battle on every garrison tick.
      this.m_retiredBattleId = battleId;
      return false;
    }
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
    this.m_lastLiftState = "";
    ArrayClear(this.m_exitFloors);
    ArrayClear(this.m_exitOk);
    ArrayClear(this.m_exitPoints);
    this.m_exitProbeResult = "untested";
    this.m_relocated = 0;
    this.m_lift = this.ResolveAssaultLift(game);
    this.SetLiftNpcLinks(true);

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
    this.SpawnNextBatch(game, this.GetAttackerWaveSize());
    this.ScheduleNextTick();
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
        this.LeaveLift(u);
        this.RetireAttacker(game, u.m_entityId, u.m_unit);
      }
    }
    NcAssaultAbort();
    this.RestoreRaidGroupRelation(game);
    ArrayClear(this.m_pending);
    ArrayClear(this.m_units);
    this.m_targetNodeId = 0;
    this.m_squadCount = 0;
    this.m_nextSlotToSpawn = 0;
    this.m_qcOnly = false;
    this.SetLiftNpcLinks(false);
    this.CloseLiftDoors(this.GetGameInstance());
    this.m_lift = null;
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

    // 1. Continue staggered attacker spawns at staging_pos (waves of 8).
    if this.m_nextSlotToSpawn < this.m_squadCount {
      this.SpawnNextBatch(game, this.GetAttackerWaveSize());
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
        this.LeaveLift(u);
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
      // game putting an NPC somewhere: what it does with a move target off the
      // walkable floor (the owner's runs: three riders reappeared in the room).
      // A sprinter covers ~16 m in a 2.5 s tick, so distance alone isn't a
      // jump: it is one when it changes floor (> 2.5 m height), lands on the
      // unit's move target (the owner saw riders appear exactly on theirs, in
      // view), or covers more than 20 m.
      const moved = Vector4.Distance(pos, u.m_lastPos);
      const landedOnTarget = u.m_hasMoveTarget && Vector4.Distance(pos, u.m_moveTarget) < 1.0;
      if u.m_hasLastPos
        && !u.m_onLift
        && !u.m_jumpIsOurs
        && moved > 6.0
        && (AbsF(pos.Z - u.m_lastPos.Z) > 2.5 || landedOnTarget || moved > 20.0) {
        this.m_relocated += 1;
        NcLogInfo(
          s"Assault.Relocated: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) slot=\(u.m_slotIndex) from=(\(u.m_lastPos.X),\(u.m_lastPos.Y),\(u.m_lastPos.Z)) to=(\(pos.X),\(pos.Y),\(pos.Z))"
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
    if !IsDefined(this.m_lift) {
      this.m_lift = this.ResolveAssaultLift(game);
      this.SetLiftNpcLinks(true);
    }
    if IsDefined(this.m_lift) {
      let lps = this.m_lift.GetDevicePS();
      if IsDefined(lps) {
        liftValid = true;
        cabMoving = lps.IsMoving();
        playerInCab = lps.IsPlayerInsideLift();
        // S18: the car is the lift's moving platform; the LiftDevice entity
        // stays where it was placed (z 27.31 for the whole server-room ride).
        cabPos = this.m_lift.NeonAscendancy_GetCabPosition();
        exitDir = this.m_lift.NeonAscendancy_GetCabExitDirection();
        activeFloor = lps.GetActiveFloor();
      }
    }

    // The walk-out point for the floor the car stands at, probed once per
    // floor on the navmesh.
    let exitValid = false;
    let exitPoint = Vector4(0.0, 0.0, 0.0, 1.0);
    if liftValid && !cabMoving && activeFloor >= 0 {
      const idx = this.EnsureLiftExitProbed(game, activeFloor, cabPos, garrisonSys);
      if idx >= 0 && this.m_exitOk[idx] {
        exitValid = true;
        exitPoint = this.m_exitPoints[idx];
      }
    }

    // 5. Step the pure C++ 4-phase state machine.
    const phase = NcAssaultTick(
      2.5,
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
    if !Equals(liftState, this.m_lastLiftState) {
      this.m_lastLiftState = liftState;
      // The car stands at the floor where a wave boards or leaves it: open
      // that floor's lift doors. Vanilla opens them only for an authorized
      // user near the door (the player), so the raiders met a shut gate and
      // pushed through it; the lift locks and closes them when it departs.
      let doorsOpened = -1;
      this.CloseLiftDoors(game);
      if Equals(liftState, "Disembarking") {
        this.m_exitProbeResult = (exitValid ? "ok" : "none");
      }
      if (Equals(liftState, "Boarding Wave") || Equals(liftState, "Disembarking"))
        && IsDefined(this.m_lift)
        && activeFloor >= 0 {
        doorsOpened = this.OpenLiftFloorDoors(game, activeFloor, cabPos);
      }
      NcLogInfo(
        s"Assault.Lift: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) state=\(liftState) boarded=\(NcAssaultGetLiftBoardedCount()) arrived=\(NcAssaultGetLiftArrivedCount()) carried=\(NcAssaultGetLiftRidersCarried()) placed=\(NcAssaultGetLiftRidersPlaced()) cab_z=\(cabPos.Z) active_floor=\(activeFloor) moving=\(cabMoving) exit=(\(exitDir.X),\(exitDir.Y)) doors_opened=\(doorsOpened) atk_z=[\(this.AttackerHeights())]"
      );
    }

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
    // the squad shares threats, so once the first wave met the guards the
    // waves upstairs went to combat, and a rider in combat isn't carried
    // right (every later wave arrived 4 m above the car floor). Neutral
    // towards the defenders until it arrives, then hostile again.
    if IsDefined(garrisonSys) {
      this.HoldOutWaitingAttackers(garrisonSys);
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
      // A teleport held back a tick so the car let go of the rider first: one
      // teleported while still attached stayed on the car, and the car itself
      // ended 48 m below the basement (owner's run, cab_z -69).
      if u.m_pendingTeleport && !u.m_onLift {
        u.m_pendingTeleport = false;
        u.m_jumpIsOurs = true;
        GameInstance
          .GetTeleportationFacility(game)
          .Teleport(
            puppet,
            u.m_pendingTeleportPos,
            Vector4.ToRotation(puppet.GetWorldForward())
          );
      }
      const kind = NcAssaultGetDirectiveKind(u.m_slotIndex);
      if kind == 1 {
        // MoveTo (Rally, Lift boarding/disembark, Anti-stall leapfrog)
        const tx = NcAssaultGetDirectiveX(u.m_slotIndex);
        const ty = NcAssaultGetDirectiveY(u.m_slotIndex);
        const tz = NcAssaultGetDirectiveZ(u.m_slotIndex);
        this
          .SendMoveTo(
            u,
            puppet,
            Vector4(tx, ty, tz, 1.0),
            NcAssaultGetDirectiveKeepsInCombat(u.m_slotIndex)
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
        this.SendFollowPlayer(puppet, player);
      } else if kind == 4 {
        // Hold
        this.SendHoldPosition(puppet);
      } else if kind == 6 {
        // Ride: attach to the lift car so it carries the rider, and keep the
        // rider still for the ride. A wave that boarded in combat kept moving,
        // was pushed onto the car's roof and arrived 4 m above the floor; the
        // hold (as vanilla's roadblock police hold in combat) and no bumping
        // keep it standing in the car.
        let ai = puppet.GetAIControllerComponent();
        if IsDefined(ai) {
          this.CancelMove(u, ai);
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
        if IsDefined(this.m_lift) {
          u.m_onLift = NcMovingPlatformAttach(this.m_lift, puppet, true);
        }
      } else if kind == 7 {
        this.LeaveLift(u);
      } else if kind == 5 {
        // S18: Teleport: a rider the car didn't carry is placed in it at the
        // target floor, and one still in the car when it leaves goes to the
        // lobby. An attached rider is detached now and moved next tick.
        const tp = Vector4(
          NcAssaultGetDirectiveX(u.m_slotIndex),
          NcAssaultGetDirectiveY(u.m_slotIndex),
          NcAssaultGetDirectiveZ(u.m_slotIndex),
          1.0
        );
        u.m_jumpIsOurs = true;
        if u.m_onLift {
          this.LeaveLift(u);
          u.m_pendingTeleport = true;
          u.m_pendingTeleportPos = tp;
        } else {
          GameInstance
            .GetTeleportationFacility(game)
            .Teleport(puppet, tp, Vector4.ToRotation(puppet.GetWorldForward()));
        }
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
    this.RestoreRaidGroupRelation(this.GetGameInstance());
    ArrayClear(this.m_pending);
    ArrayClear(this.m_units);
    ArrayClear(this.m_retiring);
    this.m_targetNodeId = 0;
    this.m_squadCount = 0;
    this.m_nextSlotToSpawn = 0;
    this.m_qcOnly = false;
    this.SetLiftNpcLinks(false);
    this.CloseLiftDoors(this.GetGameInstance());
    this.m_lift = null;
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
    for u in this.m_units {
      if !IsDefined(u) || !IsDefined(u.m_unit) {
        continue;
      }
      let atkAA = u.m_unit.GetAttitudeAgent();
      if IsDefined(atkAA) {
        atkAA
          .SetAttitudeTowards(
            defAA,
            u.m_heldOut ? EAIAttitude.AIA_Neutral : EAIAttitude.AIA_Hostile
          );
        defAA.SetAttitudeTowards(atkAA, EAIAttitude.AIA_Hostile);
      }
    }
  }

  private final func HoldOutWaitingAttackers(garrisonSys: ref<NeonAscendancy_GarrisonSystem>) -> Void {
    let defenders = garrisonSys.GetRaidDefenders();
    for u in this.m_units {
      if !IsDefined(u) || !IsDefined(u.m_unit) {
        continue;
      }
      let atkAA = u.m_unit.GetAttitudeAgent();
      if !IsDefined(atkAA) {
        continue;
      }
      const waiting = NcAssaultGetAttackerWaitingForLift(u.m_slotIndex);
      if !waiting && !u.m_heldOut {
        continue;
      }
      // Waiting: neutral every tick (new defenders stream in); arrived: back
      // to hostile once.
      const attitude = waiting ? EAIAttitude.AIA_Neutral : EAIAttitude.AIA_Hostile;
      for d in defenders {
        let defAA = IsDefined(d) ? d.GetAttitudeAgent() : null;
        if IsDefined(defAA) {
          atkAA.SetAttitudeTowards(defAA, attitude);
        }
      }
      u.m_heldOut = waiting;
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

    // 2. L30.4: attitude to V by V's raid side; mutual Hostile with the
    // defending garrison (also applied to late defenders in
    // ApplyRaidAttitudeToDefender).
    if IsDefined(player) {
      let aa = obj.GetAttitudeAgent();
      let paa = player.GetAttitudeAgent();
      if IsDefined(aa) && IsDefined(paa) {
        aa.SetAttitudeTowards(paa, this.PlayerAttitudeForSide(true));
      }
    }
    if IsDefined(garrisonSys) {
      garrisonSys.SetMutualHostilityWith(obj);
      this.EnsureRaidGroupHostility(game, obj, garrisonSys);
    }

    NcAssaultBindAttacker(entityHash, slotIdx);
    let u = new NeonAscendancy_AssaultUnit();
    u.m_slotIndex = slotIdx;
    u.m_entityId = eid;
    u.m_unit = obj;
    u.m_downCounted = false;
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

  // S18: a raid move gives way to combat. An NPC carrying out a move command
  // doesn't fight, and the raid re-sends one every tick: in the server-room run
  // the attackers stood 1.4 m from the guards and took 7 downs for 0 kills.
  // ignoreInCombat makes the AI drop the move while the NPC is in combat
  // (vanilla tweakAIConditionChecks), and the previous move is cancelled first.
  // keepInCombat (the lift route) leaves it off: the squad shares threats, so
  // waves still upstairs enter combat with guards they can't reach and must
  // still walk into the car.
  private final func SendMoveTo(
    u: ref<NeonAscendancy_AssaultUnit>,
    puppet: ref<ScriptedPuppet>,
    pos: Vector4,
    keepInCombat: Bool
  ) -> Void {
    let ai = puppet.GetAIControllerComponent();
    if !IsDefined(ai) {
      return;
    }
    this.CancelMove(u, ai);
    let wp: WorldPosition;
    WorldPosition.SetVector4(wp, pos);
    let spec: AIPositionSpec;
    AIPositionSpec.SetWorldPosition(spec, wp);
    let cmd = new AIMoveToCommand();
    cmd.movementTarget = spec;
    cmd.finishWhenDestinationReached = true;
    // A lift move has to end where it points: in the car, not 1.5 m short of
    // it in the doorway.
    cmd.desiredDistanceFromTarget = (keepInCombat ? 0.3 : 1.5);
    cmd.movementType = moveMovementType.Sprint;
    cmd.ignoreInCombat = !keepInCombat;
    ai.SendCommand(cmd);
    u.m_moveCmd = cmd;
    u.m_moveTarget = pos;
    u.m_hasMoveTarget = true;
  }

  // The lift's walk-in/walk-out links (off-mesh connections from each floor
  // into the car, which has no navmesh) are on for the player only in vanilla.
  // The raid turns them on for NPCs while it uses the lift, so riders path into
  // and out of the car, and back to player-only afterwards.
  private final func SetLiftNpcLinks(on: Bool) -> Void {
    if IsDefined(this.m_lift) {
      this.m_lift.NeonAscendancy_SetNpcOffMeshLinks(on);
    }
  }

  // Opens the car's own doors (the lift's "open all doors" quest action) and
  // every door the floor terminal at `floor` controls; returns how many
  // terminal doors it asked to open. At -05 Server Room the terminal controls
  // none (doors_opened=0), and the gate stayed shut until V came near.
  private final func OpenLiftFloorDoors(game: GameInstance, floor: Int32, cabPos: Vector4) -> Int32 {
    let lps = this.m_lift.GetDevicePS();
    if !IsDefined(lps) {
      return 0;
    }
    GameInstance
      .GetPersistencySystem(game)
      .QueuePSDeviceEvent(lps.ActionQuestCloseAllDoors(false));
    let floors = lps.GetFloors();
    if floor >= ArraySize(floors) {
      return 0;
    }
    let slaves: array<ref<DeviceComponentPS>>;
    GameInstance
      .GetDeviceSystem(game)
      .GetChildren(lps.GetFloorID(floor), slaves);
    let opened = 0;
    let seen: array<PersistentID>;
    for ps in slaves {
      let door = ps as DoorControllerPS;
      if IsDefined(door) {
        this.ForceOpenDoor(game, door);
        ArrayPush(seen, door.GetID());
        opened += 1;
      }
    }
    // A gate the floor's terminal doesn't control (-05 Server Room): any door
    // standing at the car on this floor. The query runs from an attacker at
    // the car (the lift entity stays at its placed floor, 48 m up; from there
    // it found none), and every object within 6 m is logged so an unknown
    // gate type shows up in Assault.LiftNear.
    let source: ref<GameObject> = this.m_lift;
    for u in this.m_units {
      if IsDefined(u)
        && IsDefined(u.m_unit)
        && Vector4.Distance(u.m_unit.GetWorldPosition(), cabPos) < 6.0 {
        source = u.m_unit;
        break;
      }
    }
    let near = "";
    let nearCount = 0;
    let ts = GameInstance.GetTargetingSystem(game);
    if IsDefined(ts) {
      let tsq = TSQ_ALL();
      tsq.maxDistance = 70.0;
      tsq.filterObjectByDistance = true;
      let parts: array<TS_TargetPartInfo>;
      ts.GetTargetParts(source, tsq, parts);
      let logged: array<EntityID>;
      for part in parts {
        let comp = TS_TargetPartInfo.GetComponent(part);
        if !IsDefined(comp) {
          continue;
        }
        let ent = comp.GetEntity() as GameObject;
        if !IsDefined(ent) {
          continue;
        }
        const epos = ent.GetWorldPosition();
        if Vector4.Distance2D(epos, cabPos) > 6.0 || AbsF(epos.Z - cabPos.Z) > 3.0 {
          continue;
        }
        if !ArrayContains(logged, ent.GetEntityID()) && nearCount < 10 {
          ArrayPush(logged, ent.GetEntityID());
          near
            += (StrLen(near) > 0 ? "," : "")
              + NameToString(ent.GetClassName())
              + "@"
              + FloatToStringPrec(Vector4.Distance2D(epos, cabPos), 1);
          nearCount += 1;
        }
        let doorEnt = ent as Door;
        if !IsDefined(doorEnt) {
          continue;
        }
        let dps = doorEnt.GetDevicePS();
        if IsDefined(dps) && !ArrayContains(seen, dps.GetID()) {
          ArrayPush(seen, dps.GetID());
          ArrayPush(this.m_liftDoors, dps);
          ArrayPush(this.m_liftDoorsWasLocked, dps.IsLocked());
          this.ForceOpenDoor(game, dps);
          opened += 1;
        }
      }
    }
    NcLogInfo(
      s"Assault.LiftNear: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) floor=\(floor) source=\(NameToString(source.GetClassName())) near=[\(near)]"
    );
    return opened;
  }

  // Shuts the doors the raid opened at the car once the car leaves (or the
  // raid ends), relocking any that were locked, so no shaft stands open.
  private final func CloseLiftDoors(game: GameInstance) -> Void {
    if !GameInstance.IsValid(game) {
      ArrayClear(this.m_liftDoors);
      ArrayClear(this.m_liftDoorsWasLocked);
      return;
    }
    let i = 0;
    while i < ArraySize(this.m_liftDoors) {
      let door = this.m_liftDoors[i];
      if IsDefined(door) {
        if this.m_liftDoorsWasLocked[i] {
          let lock = new ForceLockElevator();
          lock.clearanceLevel = 99;
          lock.SetUp(door);
          lock.SetProperties();
          GameInstance.GetPersistencySystem(game).QueuePSDeviceEvent(lock);
        } else {
          let close = new QuestForceClose();
          close.clearanceLevel = 99;
          close.SetUp(door);
          close.SetProperties(1.0);
          GameInstance.GetPersistencySystem(game).QueuePSDeviceEvent(close);
        }
      }
      i += 1;
    }
    ArrayClear(this.m_liftDoors);
    ArrayClear(this.m_liftDoorsWasLocked);
  }

  private final func ForceOpenDoor(game: GameInstance, door: ref<DoorControllerPS>) -> Void {
    let action = new QuestForceOpen();
    action.clearanceLevel = 99;
    action.SetUp(door);
    action.SetProperties();
    GameInstance.GetPersistencySystem(game).QueuePSDeviceEvent(action);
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

  // The lift check for the QC raid line: riders the car carried, riders it
  // left behind (placed), walk-outs that failed (exit teleports), attackers
  // the game relocated, and the exit probe at the floor riders got off.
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
    return s"lift_carried=\(NcAssaultGetLiftRidersCarried()) lift_placed=\(NcAssaultGetLiftRidersPlaced()) exit_teleports=\(NcAssaultGetLiftExitTeleports()) relocated=\(this.m_relocated) exit_probe=\(this.m_exitProbeResult)";
  }

  // Probes the walk-out point for lift floor `floor` once (the car stands
  // there at `cab`) and returns its index in the exit cache, or -1 when it
  // can't be probed yet (no attacker to size the query, navmesh not
  // streamed). Candidates ring the car at 2.4-4.4 m every 22.5 degrees; a
  // candidate counts when the navmesh has a point within 0.5 m of it, on the
  // car's floor (within 1 m), outside the car (2 m), with a walking path to the
  // nearest defender. The nearest ring wins (the doorway is the walkable floor
  // nearest the car; walls and the shaft aren't walkable), then the shortest
  // path. No door-side guess involved.
  private final func EnsureLiftExitProbed(
    game: GameInstance,
    floor: Int32,
    cab: Vector4,
    garrisonSys: ref<NeonAscendancy_GarrisonSystem>
  ) -> Int32 {
    let i = 0;
    while i < ArraySize(this.m_exitFloors) {
      if this.m_exitFloors[i] == floor {
        return i;
      }
      i += 1;
    }
    let sizer: ref<GameObject>;
    for u in this.m_units {
      let p = IsDefined(u) ? u.m_unit as ScriptedPuppet : null;
      if IsDefined(p) && !p.IsDead() {
        sizer = p;
        break;
      }
    }
    let nav = GameInstance.GetAINavigationSystem(game);
    if !IsDefined(sizer) || !IsDefined(nav) {
      return -1;
    }
    let target: Vector4;
    let haveTarget = false;
    let bestTargetDist = 1.0e5;
    if IsDefined(garrisonSys) {
      for d in garrisonSys.GetRaidDefenders() {
        if IsDefined(d) {
          const dp = d.GetWorldPosition();
          const dd = Vector4.Distance(dp, cab);
          if dd < bestTargetDist {
            bestTargetDist = dd;
            target = dp;
            haveTarget = true;
          }
        }
      }
    }
    let rings: array<Float> = [2.4, 3.0, 3.6, 4.4];
    let walkable = 0;
    let pathed = 0;
    let found = false;
    let best: Vector4;
    let bestLen = 1.0e5;
    let bestRing = 0.0;
    let bestAngle = 0.0;
    for r in rings {
      let k = 0;
      while k < 16 {
        const a = Cast<Float>(k) * 0.3926991;
        const cand = Vector4(cab.X + CosF(a) * r, cab.Y + SinF(a) * r, cab.Z + 0.5, 1.0);
        let res = nav
          .FindPointInBoxForCharacter(cand, Vector4(0.3, 0.3, 1.2, 0.0), sizer);
        const np = res.point;
        if Equals(res.status, worldNavigationRequestStatus.OK)
          && AbsF(np.Z - cab.Z) <= 1.0
          && Vector4.Distance2D(np, cand) <= 0.5
          && Vector4.Distance2D(np, cab) >= 2.0 {
          walkable += 1;
          let len = 0.0;
          let ok = !haveTarget;
          if haveTarget {
            let path = nav.CalculatePathForCharacter(np, target, 0.5, sizer);
            if IsDefined(path) && ArraySize(path.path) > 0 {
              ok = true;
              len = path.CalculateLength();
            }
          }
          if ok {
            pathed += 1;
            if !found || len < bestLen {
              found = true;
              best = np;
              bestLen = len;
              bestRing = r;
              bestAngle = a;
            }
          }
        }
        k += 1;
      }
      if found {
        break;
      }
    }
    // The nearest walkable point is the doorway itself, where the door closes
    // (owner's run: three riders stood there in the gate). It only gives the
    // way out: step on along it (or 22.5 degrees either side) to the
    // farthest point up to 5.2 m that is still walkable and reaches a
    // defender.
    if found {
      let outward: array<Float> = [5.2, 4.4, 3.6];
      let offsets: array<Float> = [0.0, 0.3926991, -0.3926991];
      let stepped = false;
      for r in outward {
        if stepped || r <= bestRing {
          break;
        }
        for off in offsets {
          const oa = bestAngle + off;
          const ocand = Vector4(cab.X + CosF(oa) * r, cab.Y + SinF(oa) * r, cab.Z + 0.5, 1.0);
          let ores = nav
            .FindPointInBoxForCharacter(ocand, Vector4(0.3, 0.3, 1.2, 0.0), sizer);
          const onp = ores.point;
          if Equals(ores.status, worldNavigationRequestStatus.OK)
            && AbsF(onp.Z - cab.Z) <= 1.0
            && Vector4.Distance2D(onp, ocand) <= 0.5 {
            let ook = !haveTarget;
            let olen = 0.0;
            if haveTarget {
              let opath = nav.CalculatePathForCharacter(onp, target, 0.5, sizer);
              if IsDefined(opath) && ArraySize(opath.path) > 0 {
                ook = true;
                olen = opath.CalculateLength();
              }
            }
            if ook {
              best = onp;
              bestLen = olen;
              bestRing = r;
              stepped = true;
              break;
            }
          }
        }
      }
    }
    if walkable == 0 {
      let streamNav = GameInstance.GetNavigationSystem(game);
      if !IsDefined(streamNav) || !streamNav.IsNavmeshStreamedInLocation(cab, 5.0) {
        return -1;
      }
    }
    ArrayPush(this.m_exitFloors, floor);
    ArrayPush(this.m_exitOk, found);
    ArrayPush(this.m_exitPoints, best);
    if found {
      NcLogInfo(
        s"Assault.LiftExit: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) floor=\(floor) cab=(\(cab.X),\(cab.Y),\(cab.Z)) walkable=\(walkable) pathed=\(pathed) exit=(\(best.X),\(best.Y),\(best.Z)) ring=\(bestRing) path_to_defender=\(bestLen)"
      );
    } else {
      NcLogInfo(
        s"Assault.LiftExit: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) floor=\(floor) cab=(\(cab.X),\(cab.Y),\(cab.Z)) walkable=\(walkable) pathed=\(pathed) exit=none target=\(haveTarget)"
      );
    }
    return ArraySize(this.m_exitFloors) - 1;
  }

  private final func LeaveLift(u: ref<NeonAscendancy_AssaultUnit>) -> Void {
    if !u.m_onLift {
      return;
    }
    u.m_onLift = false;
    if IsDefined(this.m_lift) && IsDefined(u.m_unit) {
      NcMovingPlatformAttach(this.m_lift, u.m_unit, false);
    }
    let puppet = u.m_unit as ScriptedPuppet;
    if IsDefined(puppet) {
      let ai = puppet.GetAIControllerComponent();
      if IsDefined(ai) && IsDefined(u.m_rideHold) {
        ai.CancelCommand(u.m_rideHold);
      }
      let bump = puppet.GetBumpComponent();
      if IsDefined(bump) {
        bump.Toggle(true);
      }
    }
    u.m_rideHold = null;
  }

  private final func CancelMove(u: ref<NeonAscendancy_AssaultUnit>, ai: ref<AIComponent>) -> Void {
    if IsDefined(u.m_moveCmd) {
      ai.CancelCommand(u.m_moveCmd);
      u.m_moveCmd = null;
    }
  }

  private final func SendEngage(
    u: ref<NeonAscendancy_AssaultUnit>,
    attacker: ref<ScriptedPuppet>,
    defender: ref<GameObject>
  ) -> Void {
    // Hand the attacker to its combat AI: no move command left running.
    let ai = attacker.GetAIControllerComponent();
    if IsDefined(ai) {
      this.CancelMove(u, ai);
    }
    let atkAA = attacker.GetAttitudeAgent();
    let defAA = defender.GetAttitudeAgent();
    if IsDefined(atkAA) && IsDefined(defAA) {
      atkAA.SetAttitudeTowards(defAA, EAIAttitude.AIA_Hostile);
      defAA.SetAttitudeTowards(atkAA, EAIAttitude.AIA_Hostile);
    }
    // S18: keep V out of the attacker's fight unless V is on the other side.
    // Scavengers are hostile to V by default; in the lift run the attackers'
    // netrunner traced V while the squad, shot by the guards, never fought
    // back. Re-apply the side attitude every engage and drop V as a threat
    // when V is not an enemy, so the guard is the only one to fight.
    let player = GameInstance
      .GetPlayerSystem(attacker.GetGame())
      .GetLocalPlayerMainGameObject();
    let vAttitude = this.PlayerAttitudeForSide(true);
    if IsDefined(player) && IsDefined(atkAA) {
      let paa = player.GetAttitudeAgent();
      if IsDefined(paa) {
        atkAA.SetAttitudeTowards(paa, vAttitude);
      }
    }
    let atkTT = attacker.GetTargetTrackerComponent();
    if IsDefined(atkTT) {
      if IsDefined(player) && !Equals(vAttitude, EAIAttitude.AIA_Hostile) {
        atkTT.DeactivateThreat(player);
      }
      atkTT
        .AddThreat(defender, true, defender.GetWorldPosition(), 1.0, -1.0, false);
      atkTT.ActivateThreat(defender);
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
      this.SendMoveTo(u, attacker, defender.GetWorldPosition(), false);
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

// S18: the lift car's live position. LiftDevice keeps the car in its private
// moving-platform component (vanilla reads it the same way in OnArrivedAt);
// the entity's own position never moves.
@addMethod(LiftDevice)
public final func NeonAscendancy_GetCabPosition() -> Vector4 {
  if IsDefined(this.m_movingPlatform) {
    return Matrix.GetTranslation(this.m_movingPlatform.GetLocalToWorld());
  }
  return this.GetWorldPosition();
}

@addMethod(LiftDevice)
public final func NeonAscendancy_SetNpcOffMeshLinks(on: Bool) -> Void {
  if !IsDefined(this.m_offMeshConnectionComponent) {
    return;
  }
  if on {
    this.m_offMeshConnectionComponent.EnableOffMeshConnection();
  } else {
    // Back to vanilla: off for NPCs, and the player's link as the lift's own
    // power/on state sets it.
    this.m_offMeshConnectionComponent.DisableOffMeshConnection();
    this.EvaluateOffMeshLinks();
  }
}

// The car's door side in world space: the car's local +X axis. (Its
// "elevator_door_device" mesh sits at local x -2.57, but that is the back:
// the owner's run with -X sent riders away from the opening, and the read
// direction, west, is opposite the lobby east of the server-room lift.)
// Returns (0, 0) when the car can't be read.
@addMethod(LiftDevice)
public final func NeonAscendancy_GetCabExitDirection() -> Vector4 {
  if !IsDefined(this.m_movingPlatform) {
    return Vector4(0.0, 0.0, 0.0, 0.0);
  }
  const axis = Matrix.GetAxisX(this.m_movingPlatform.GetLocalToWorld());
  const len = SqrtF(axis.X * axis.X + axis.Y * axis.Y);
  if len < 0.01 {
    return Vector4(0.0, 0.0, 0.0, 0.0);
  }
  return Vector4(axis.X / len, axis.Y / len, 0.0, 0.0);
}

