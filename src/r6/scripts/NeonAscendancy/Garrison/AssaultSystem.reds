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

// Main-thread hop from Door.OnGameAttached() (which runs concurrently across
// streaming worker threads) so the live door registry is only mutated on the
// main gameplay thread.
private class NeonAscendancy_RegisterDoorCallback extends DelayCallback {
  public let m_game: GameInstance;
  public let m_door: wref<Door>;

  public func Call() -> Void {
    if !GameInstance.IsValid(this.m_game) || !IsDefined(this.m_door) {
      return;
    }
    let sys = GameInstance
      .GetScriptableSystemsContainer(this.m_game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
    if IsDefined(sys) {
      sys.RegisterStreamedDoor(this.m_door);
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
  // Kept out of the fight while it waits for, rides, or steps out of the lift
  // (senses/targetTracker disabled, neutral attitude group, Relaxed state, and
  // squad-sync hooks suppressed), so every wave rides calm instead of getting
  // squad-synced into combat upstairs and pushed onto the cab roof.
  public let m_heldOut: Bool;
  public let m_origAttitudeGroup: CName;
  // Relocation check: the last position seen, and whether the next move is
  // ours (a teleport) rather than the game's.
  public let m_lastPos: Vector4;
  public let m_hasLastPos: Bool;
  public let m_jumpIsOurs: Bool;
  // The last move target sent (intermediate breadcrumb or direct target) and
  // the overall goal target it serves, for move dedup and relocation checks.
  public let m_moveTarget: Vector4;
  public let m_goalTarget: Vector4;
  public let m_hasMoveTarget: Bool;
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

// Thin redscript adapter for the pure C++20 Generic 4-Phase Assault & Elevator
// Boarding Controller (native/lib/sim/assault.{hpp,cpp}).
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
  private let m_lift: wref<LiftDevice>;
  // Streamed doors seen via Door.OnGameAttached() (weak refs; never cleared on
  // raid abort so subsequent raids in the same sector still see every door).
  private let m_streamedDoors: array<wref<Door>>;
  // Lift doors at the car (both floor-terminal slaves and unparented lift
  // doors) opened for a wave, so CloseLiftDoors always relocks/closes the shaft
  // on departure and nobody can fall down it.
  private let m_liftDoors: array<ref<DoorControllerPS>>;
  // Unlocked non-lift outer vestibule gates opened for disembarking; gently
  // nudged to auto-close via DoorTriggerDelayedEvent once riders clear 4.2 m.
  private let m_vestibuleDoors: array<wref<Door>>;
  // Walk-out points probed on the navmesh, one per lift floor index:
  // m_exitDoorways sits right outside the open car/vestibule door (~3.0 m,
  // fallback target for tight 90-deg T-junction lobbies); m_exitPoints sits
  // further into the lobby (~5.8 m) along the real navmesh corridor to the
  // defenders; m_exitStraightClear is true when a direct unobstructed line
  // connects the doorway to m_exitPoints so riders exit in one continuous move.
  private let m_exitFloors: array<Int32>;
  private let m_exitOk: array<Bool>;
  private let m_exitDoorways: array<Vector4>;
  private let m_exitPoints: array<Vector4>;
  private let m_exitStraightClear: array<Bool>;
  private let m_exitRetries: array<Int32>;
  // Dynamically probed embark-floor formation spots (groups of 4 spaced apart
  // around the elevator entrance on walkable navmesh). Group 0 (0..3) is the
  // ready fireteam clear of the lift switch; Groups 1+ (4..N-1) are reserve
  // holding clusters spaced apart around the entrance area.
  private let m_embarkSpots: array<Vector4>;
  private let m_embarkProbed: Bool;
  private let m_embarkProbedWithCab: Bool;
  private let m_embarkDoorway: Vector4;
  private let m_embarkHasDoorway: Bool;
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
  // S15 / L30.2: arrival waves (one batch of 8 every 2.5 s) and the
  // attacker down count the raid QC reports.
  private let m_waveCount: Int32;
  private let m_attackerDowns: Int32;
  // S17: last lift state name, so Assault.Lift logs each transition once.
  private let m_lastLiftState: String;
  // Floor command held 1 tick (0.5 s) after Boarding -> Riding so every rider's
  // MovingPlatformAttachEntity and AIHoldPositionCommand settle before the lift
  // closes doors and enables safeguard colliders.
  private let m_pendingDepartFloor: Int32;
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

  public func OnDetach() -> Void {
    this.m_tickerRunning = false;
    ArrayClear(this.m_streamedDoors);
    // S14: the world is tearing down; the plugin forgets every character (the
    // garrison's OnDetach calls NcForgetAllCharacters), so make no engine call
    // here and only drop our own state.
    this.ClearStateForDetach();
  }

  public final func RegisterStreamedDoor(door: wref<Door>) -> Void {
    if !IsDefined(door) {
      return;
    }
    const id = door.GetEntityID();
    let i = ArraySize(this.m_streamedDoors) - 1;
    let found = false;
    while i >= 0 {
      let existing = this.m_streamedDoors[i];
      if !IsDefined(existing) {
        ArrayErase(this.m_streamedDoors, i);
      } else if existing.GetEntityID() == id {
        found = true;
      }
      i -= 1;
    }
    if !found {
      ArrayPush(this.m_streamedDoors, door);
    }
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
    this.m_pendingDepartFloor = -1;
    this.m_lastLiftSummary = "";
    ArrayClear(this.m_exitFloors);
    ArrayClear(this.m_exitOk);
    ArrayClear(this.m_exitDoorways);
    ArrayClear(this.m_exitPoints);
    ArrayClear(this.m_exitStraightClear);
    ArrayClear(this.m_exitRetries);
    ArrayClear(this.m_embarkSpots);
    this.m_embarkProbed = false;
    this.m_embarkProbedWithCab = false;
    this.m_embarkHasDoorway = false;
    this.m_exitProbeResult = "untested";
    this.m_relocated = 0;
    this.m_lift = this.ResolveAssaultLift(game);
    // Keep NPC off-mesh links on the lift disabled for the whole raid: the
    // lift's off-mesh component includes a bi-directional vertical shaft link
    // that warps NPCs 48 m between floors in either direction. Riders walk in
    // and out across the cab threshold directly with ignoreNavigation=true.
    this.SetLiftNpcLinks(false);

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
    this.m_spawnCooldownSec = 2.5;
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
        this.LeaveLift(u, true);
        this.RetireAttacker(game, u.m_entityId, u.m_unit);
      }
    }
    if NcAssaultIsActive() {
      this.m_lastLiftSummary = s"lift_carried=\(NcAssaultGetLiftRidersCarried()) lift_placed=\(NcAssaultGetLiftRidersPlaced()) exit_teleports=\(NcAssaultGetLiftExitTeleports()) relocated=\(this.m_relocated) exit_probe=\(this.m_exitProbeResult)";
    }
    NcAssaultAbort();
    this.RestoreRaidGroupRelation(game);
    ArrayClear(this.m_pending);
    ArrayClear(this.m_units);
    this.m_targetNodeId = 0;
    this.m_squadCount = 0;
    this.m_nextSlotToSpawn = 0;
    this.m_qcOnly = false;
    this.m_pendingDepartFloor = -1;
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
        this.LeaveLift(u, true);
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
    if !IsDefined(this.m_lift) {
      this.m_lift = this.ResolveAssaultLift(game);
      this.SetLiftNpcLinks(false);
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
    let doorwayValid = false;
    let doorwayPoint = Vector4(0.0, 0.0, 0.0, 1.0);
    let straightClear = false;
    if liftValid && !cabMoving && activeFloor >= 0 {
      const idx = this.EnsureLiftExitProbed(game, activeFloor, cabPos, garrisonSys);
      if idx >= 0 && this.m_exitOk[idx] {
        exitValid = true;
        exitPoint = this.m_exitPoints[idx];
        doorwayValid = true;
        doorwayPoint = this.m_exitDoorways[idx];
        straightClear = this.m_exitStraightClear[idx];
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
    if !Equals(liftState, this.m_lastLiftState) {
      this.m_lastLiftState = liftState;
      const isRiding = Equals(liftState, "Riding");
      const isDisembarking = Equals(liftState, "Disembarking");
      const liftDoorsOpen = Equals(liftState, "Boarding Wave") || isDisembarking;
      let doorsOpened = -1;
      // On Boarding -> Riding, hold CloseLiftDoors 1 tick until RideLift attach
      // & hold settle and ActionQuestForceGoToFloor fires.
      if !isRiding {
        this.CloseLiftDoors(game);
      }
      // Keep NPC off-mesh links disabled for the entire raid (even during
      // Disembarking: LiftDevice.m_offMeshConnectionComponent is a bi-directional
      // vertical link that warped disembarking slot=1 48 m back up to floor 1).
      this.SetLiftNpcLinks(false);
      if isDisembarking {
        this.m_exitProbeResult = (exitValid ? "ok" : "none");
      }
      if liftDoorsOpen && IsDefined(this.m_lift) && activeFloor >= 0 {
        doorsOpened = this.OpenLiftFloorDoors(game, activeFloor, cabPos);
      }
      NcLogInfo(
        s"Assault.Lift: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) state=\(liftState) boarded=\(NcAssaultGetLiftBoardedCount()) arrived=\(NcAssaultGetLiftArrivedCount()) carried=\(NcAssaultGetLiftRidersCarried()) placed=\(NcAssaultGetLiftRidersPlaced()) cab_z=\(cabPos.Z) active_floor=\(activeFloor) moving=\(cabMoving) exit=(\(exitDir.X),\(exitDir.Y)) doors_opened=\(doorsOpened) atk_z=[\(this.AttackerHeights())]"
      );
      if isDisembarking {
        this.LogLiftWaveState("arrive", cabPos);
      }
    }
    if Equals(liftState, "Disembarking") && exitValid {
      this.m_exitProbeResult = "ok";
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
    // the squad shares threats, so once the first wave met the guards the
    // waves upstairs went to combat, and a rider in combat isn't carried
    // right (every later wave arrived 4 m above the car floor). Neutral
    // towards the defenders until it arrives, then hostile again.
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
            }
            break;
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
          .EnsureEmbarkFormationsProbed(game, cabPos, doorwayPoint, true, exitDir, true, fallbackAnchor);
      } else if !this.m_embarkProbed && haveWaitUnit && haveFallback {
        this
          .EnsureEmbarkFormationsProbed(
            game,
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
        this.TeleportNpc(game, u, puppet, u.m_pendingTeleportPos);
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
          && this.m_embarkProbed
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
          // approach the doorway on navmesh first.
          let directCabEntry = true;
          const cabDist = Vector4.Distance2D(puppetPos, cabPos);
          if cabDist >= 2.8 {
            if cabDist > 6.5 {
              directCabEntry = false;
            } else if this.m_embarkHasDoorway {
              let nav = GameInstance.GetAINavigationSystem(game);
              if IsDefined(nav) {
                let los = nav
                  .FindWallInLineForCharacter(puppetPos, this.m_embarkDoorway, 0.4, puppet);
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
            if this.m_embarkHasDoorway {
              moveGoal = this.m_embarkDoorway;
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
          moveGoal = this.GetEmbarkTargetForUnit(u.m_slotIndex, targetPos);
          const farApproach = Vector4.Distance2D(puppetPos, moveGoal) > 16.0;
          moveType = (farApproach ? moveMovementType.Sprint : moveMovementType.Run);
          desiredDist = 0.45;
          useStop = !farApproach;
        }
        this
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
        anyRideLift = true;
      } else if kind == 7 {
        // Detach from the stopped platform right away, but keep m_rideHold and
        // bump-off until doors open and SendMoveTo launches the exit sprint so
        // riders stay poised instead of shuffling/bumping inside the closed cab.
        this.LeaveLift(u, false);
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
          this.LeaveLift(u, true);
          u.m_pendingTeleport = true;
          u.m_pendingTeleportPos = tp;
        } else {
          this.TeleportNpc(game, u, puppet, tp);
        }
      }
    }

    if anyRideLift {
      this.LogLiftWaveState("depart", cabPos);
    }

    // 9. Dispatch pending lift floor command. On Boarding -> Riding (anyRideLift),
    // wait 1 tick (0.5 s) so MovingPlatformAttachEntity and AIHoldPositionCommand
    // settle before CloseLiftDoors locks lift_door_1 and ActionQuestForceGoToFloor
    // enables safeguard colliders and departs.
    if this.m_pendingDepartFloor
      >= 0
      && Equals(liftState, "Riding")
      && IsDefined(this.m_lift) {
      this.CloseLiftDoors(game);
      let lps = this.m_lift.GetDevicePS();
      if IsDefined(lps) {
        let action = lps.ActionQuestForceGoToFloor();
        action.SetProperties(this.m_pendingDepartFloor);
        this.m_lift.QueueEvent(action);
      }
      this.m_pendingDepartFloor = -1;
    } else if pendingFloor >= 0 && IsDefined(this.m_lift) {
      if Equals(liftState, "Riding") && anyRideLift {
        this.m_pendingDepartFloor = pendingFloor;
      } else {
        let lps = this.m_lift.GetDevicePS();
        if IsDefined(lps) {
          let action = lps.ActionQuestForceGoToFloor();
          action.SetProperties(pendingFloor);
          this.m_lift.QueueEvent(action);
        }
        this.m_pendingDepartFloor = -1;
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
      const dt = NcAssaultIsActive() && Equals(NcAssaultGetPhaseName(), "Lift Transit") ? 0.5 : 2.5;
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
    this.m_pendingDepartFloor = -1;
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

  // Places one waiting/boarding/riding/disembarking attacker in lift isolation:
  // neutral attitude group, neutral toward V and garrison defenders, Senses and
  // TargetTracker off, threats cleared, CombatTarget cleared, Relaxed state.
  // Squad-sync / threat-injection hooks consult IsHeldOutAttacker(eid) so
  // downstairs squadmates cannot bypass this via PullSquadSyncOnSquadmate.
  private final func IsolateWaitingAttacker(
    u: ref<NeonAscendancy_AssaultUnit>,
    puppet: ref<ScriptedPuppet>,
    atkAA: ref<AttitudeAgent>,
    paa: ref<AttitudeAgent>,
    defenders: array<wref<GameObject>>
  ) -> Void {
    // Wait until EnsureRaidGroupHostility has read the squad's real group
    // before temporarily switching this waiting unit to `neutral`.
    if this.m_relSet {
      if !IsNameValid(u.m_origAttitudeGroup) {
        const curGroup = atkAA.GetAttitudeGroup();
        if IsNameValid(curGroup) && NotEquals(curGroup, n"neutral") {
          u.m_origAttitudeGroup = curGroup;
        } else if IsNameValid(this.m_relAtkGroup) {
          u.m_origAttitudeGroup = this.m_relAtkGroup;
        }
      }
      if NotEquals(atkAA.GetAttitudeGroup(), n"neutral") {
        atkAA.SetAttitudeGroupUnsavable(n"neutral");
      }
    }
    if IsDefined(paa) {
      atkAA.SetAttitudeTowards(paa, EAIAttitude.AIA_Neutral);
    }
    for d in defenders {
      let defAA = IsDefined(d) ? d.GetAttitudeAgent() : null;
      if IsDefined(defAA) {
        atkAA.SetAttitudeTowards(defAA, EAIAttitude.AIA_Neutral);
        defAA.SetAttitudeTowards(atkAA, EAIAttitude.AIA_Neutral);
      }
    }
    if IsDefined(puppet) {
      let senses = puppet.GetSensesComponent();
      if IsDefined(senses) && senses.IsEnabled() {
        senses.Toggle(false);
      }
      let tt = puppet.GetTargetTrackerComponent();
      if IsDefined(tt) {
        tt.ClearThreats();
        if tt.IsEnabled() {
          tt.Toggle(false);
        }
      }
      let ai = puppet.GetAIControllerComponent();
      if IsDefined(ai) {
        ai.SetBehaviorArgument(n"CombatTarget", ToVariant(null));
      }
      if NotEquals(puppet.GetHighLevelStateFromBlackboard(), gamedataNPCHighLevelState.Relaxed) {
        NPCPuppet
          .ChangeHighLevelState(puppet, gamedataNPCHighLevelState.Relaxed);
      }
    }
    u.m_heldOut = true;
  }

  // Waiting, boarding, riding, and disembarking attackers are completely
  // isolated from combat (Senses and TargetTracker toggled off, CombatTarget
  // cleared, neutral attitude group, Relaxed state, and squad-sync hooks
  // blocked). Once an attacker clears the lift doorway (>= 4.2 m) on the
  // defended floor, senses, target tracker, attitude group, hostility, and
  // squad combat sync restore.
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
        this.IsolateWaitingAttacker(u, puppet, atkAA, paa, defenders);
      } else {
        // Cleared the lift doorway on the defended floor: restore senses,
        // target tracker, faction attitude group, hostility, and pull live
        // combat threats from any downstairs squadmates already fighting.
        u.m_heldOut = false;
        const restoreGroup = IsNameValid(u.m_origAttitudeGroup) ? u.m_origAttitudeGroup : this.m_relAtkGroup;
        if IsNameValid(restoreGroup)
          && NotEquals(atkAA.GetAttitudeGroup(), restoreGroup) {
          atkAA.SetAttitudeGroupUnsavable(restoreGroup);
        }
        if IsDefined(paa) {
          atkAA.SetAttitudeTowards(paa, vSideAttitude);
        }
        for d in defenders {
          let defAA = IsDefined(d) ? d.GetAttitudeAgent() : null;
          if IsDefined(defAA) {
            atkAA.SetAttitudeTowards(defAA, EAIAttitude.AIA_Hostile);
            defAA.SetAttitudeTowards(atkAA, EAIAttitude.AIA_Hostile);
          }
        }
        if IsDefined(puppet) {
          let ai = puppet.GetAIControllerComponent();
          if IsDefined(ai) {
            this.CancelRideHold(u, ai);
          }
          let bump = puppet.GetBumpComponent();
          if IsDefined(bump) {
            bump.Toggle(true);
          }
          let senses = puppet.GetSensesComponent();
          if IsDefined(senses) && !senses.IsEnabled() {
            senses.Toggle(true);
          }
          let tt = puppet.GetTargetTrackerComponent();
          if IsDefined(tt) {
            if !tt.IsEnabled() {
              tt.Toggle(true);
            }
            tt.PullSquadSync(AISquadType.Combat);
          }
        }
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
        this
          .IsolateWaitingAttacker(u, obj as ScriptedPuppet, atkAA, paa, defenders);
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

  // Walks `distM` meters along a navmesh polyline from `startPos` to yield a
  // short, guaranteed-walkable intermediate breadcrumb.
  private final func StepAlongPathDistance(path: ref<NavigationPath>, startPos: Vector4, distM: Float) -> Vector4 {
    let cur = startPos;
    let walked = 0.0;
    if !IsDefined(path) {
      return startPos;
    }
    for segEnd in path.path {
      const segLen = Vector4.Distance(cur, segEnd);
      if segLen < 0.05 {
        cur = segEnd;
        continue;
      }
      if walked + segLen >= distM {
        const t = ClampF((distM - walked) / segLen, 0.0, 1.0);
        return Vector4(
          cur.X + (segEnd.X - cur.X) * t,
          cur.Y + (segEnd.Y - cur.Y) * t,
          cur.Z + (segEnd.Z - cur.Z) * t,
          1.0
        );
      }
      walked += segLen;
      cur = segEnd;
    }
    return cur;
  }

  // S18: a raid move gives way to combat. An NPC carrying out a move command
  // doesn't fight, so ignoreInCombat drops the move in combat (keepInCombat on
  // the lift route leaves it off so waves finish boarding/exiting).
  // For non-cab moves, snap the goal onto the navmesh, verify a real path from
  // the puppet's live position, and step in <= 12 m breadcrumbs: Cyberpunk's
  // AIMoveToCommand immediately warps relaxed NPCs onto targets that sit off
  // navmesh (like a lean workspot) or fail pathfinding.
  private final func SendMoveTo(
    game: GameInstance,
    u: ref<NeonAscendancy_AssaultUnit>,
    puppet: ref<ScriptedPuppet>,
    pos: Vector4,
    keepInCombat: Bool,
    desiredDist: Float,
    usesLiftOffMesh: Bool,
    ignoreNav: Bool,
    moveType: moveMovementType,
    useStop: Bool
  ) -> Void {
    let ai = puppet.GetAIControllerComponent();
    if !IsDefined(ai) {
      return;
    }
    const puppetPos = puppet.GetWorldPosition();
    const goalTol = useStop ? 0.35 : 1.0;
    if IsDefined(u.m_moveCmd)
      && u.m_hasMoveTarget
      && Vector4.Distance(u.m_goalTarget, pos) <= goalTol
      && Equals(u.m_moveCmd.ignoreInCombat, !keepInCombat)
      && Equals(u.m_moveCmd.ignoreNavigation, ignoreNav)
      && Equals(u.m_moveCmd.movementType, moveType) {
      const cmdState = ai.GetCommandState(u.m_moveCmd);
      if Equals(cmdState, AICommandState.Executing)
        || Equals(cmdState, AICommandState.Enqueued) {
        // Keep a running breadcrumb uninterrupted until the unit nears it
        // (or keep a direct/cab move uninterrupted all the way in).
        const isBreadcrumb = Vector4.Distance(u.m_moveTarget, u.m_goalTarget) > 1.5;
        if !isBreadcrumb || Vector4.Distance(puppetPos, u.m_moveTarget) > 3.5 {
          return;
        }
      }
      if Equals(cmdState, AICommandState.Success)
        && Vector4.Distance(puppetPos, pos) <= desiredDist + 0.8 {
        return;
      }
    }
    let movePos = pos;
    let moveDesired = desiredDist;
    let effectiveUseStop = useStop;
    if !usesLiftOffMesh {
      let nav = GameInstance.GetAINavigationSystem(game);
      if IsDefined(nav) {
        let startPos = puppetPos;
        let startSnap = nav
          .FindPointInBoxForCharacter(puppetPos, Vector4(0.6, 0.6, 1.2, 0.0), puppet);
        if Equals(startSnap.status, worldNavigationRequestStatus.OK) {
          startPos = startSnap.point;
        }
        let snap = nav
          .FindPointInBoxForCharacter(pos, Vector4(1.0, 1.0, 1.5, 0.0), puppet);
        if Equals(snap.status, worldNavigationRequestStatus.OK) {
          movePos = snap.point;
        }
        let path = nav.CalculatePathForCharacter(startPos, movePos, 0.5, puppet);
        if !IsDefined(path) || ArraySize(path.path) == 0 {
          // Never feed an unreachable target to AIMoveToCommand: the engine's
          // fallback teleports the NPC straight onto movementTarget.
          return;
        }
        if path.CalculateLength() > 14.0 {
          const crumb = this.StepAlongPathDistance(path, startPos, 12.0);
          let csnap = nav
            .FindPointInBoxForCharacter(crumb, Vector4(0.4, 0.4, 1.2, 0.0), puppet);
          if Equals(csnap.status, worldNavigationRequestStatus.OK) {
            movePos = csnap.point;
            moveDesired = 1.0;
            effectiveUseStop = false;
          }
        }
      }
    }
    this.CancelRideHold(u, ai);
    this.CancelMove(u, ai);
    let wp: WorldPosition;
    WorldPosition.SetVector4(wp, movePos);
    let spec: AIPositionSpec;
    AIPositionSpec.SetWorldPosition(spec, wp);
    let cmd = new AIMoveToCommand();
    cmd.movementTarget = spec;
    cmd.finishWhenDestinationReached = true;
    cmd.desiredDistanceFromTarget = moveDesired;
    cmd.movementType = moveType;
    cmd.ignoreInCombat = !keepInCombat;
    cmd.ignoreNavigation = ignoreNav;
    // Skip slow start animations on raid moves; only plant to a stop when
    // arriving at cab/formation posts (never on mid-exit or breadcrumb moves).
    cmd.useStart = false;
    cmd.useStop = effectiveUseStop;
    ai.SendCommand(cmd);
    u.m_moveCmd = cmd;
    u.m_moveTarget = movePos;
    u.m_goalTarget = pos;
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

  // Opens the car's configured inner doors for `floor` (never solid shaft
  // walls), every slave door of that floor's terminal, and any passable
  // unparented door standing right at the car (e.g. -05 Server Room's outer
  // automatic gate 4392132059262223752 at 2.72 m, which has no terminal parent
  // and no TargetingComponent). Only shaft/lift doors are tracked for closing
  // on departure; unlocked hallway doors stay open until riders walk through
  // and then auto-close normally.
  private final func OpenLiftFloorDoors(game: GameInstance, floor: Int32, cabPos: Vector4) -> Int32 {
    let lps = this.m_lift.GetDevicePS();
    if !IsDefined(lps) {
      return 0;
    }
    this.m_lift.NeonAscendancy_OpenFloorInnerDoors(floor);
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
    let desc = "";
    for ps in slaves {
      let door = ps as DoorControllerPS;
      if IsDefined(door) {
        // Track slave lift doors too so CloseLiftDoors always relocks/closes
        // the shaft the instant a wave departs (preventing waiting attackers
        // from stepping into an open shaft).
        ArrayPush(this.m_liftDoors, door);
        ArrayPush(this.m_liftDoorsWasLocked, true);
        this.ForceOpenDoor(game, door);
        ArrayPush(seen, door.GetID());
        opened += 1;
        desc
          += (StrLen(desc) > 0 ? "," : "")
            + "slave:"
            + EntityID
              .ToDebugStringDecimal(PersistentID.ExtractEntityID(door.GetID()));
      }
    }
    let di = ArraySize(this.m_streamedDoors) - 1;
    while di >= 0 {
      let doorEnt = this.m_streamedDoors[di];
      if !IsDefined(doorEnt) {
        ArrayErase(this.m_streamedDoors, di);
        di -= 1;
        continue;
      }
      const epos = doorEnt.GetWorldPosition();
      const dist2D = Vector4.Distance2D(epos, cabPos);
      if dist2D > 4.5 || AbsF(epos.Z - cabPos.Z) > 2.0 {
        di -= 1;
        continue;
      }
      let dps = doorEnt.GetDevicePS();
      if IsDefined(dps)
        && !ArrayContains(seen, dps.GetID())
        && !dps.IsSealed()
        && !dps.IsDisabled()
        && !dps.IsUnpowered()
        && (dps.IsLiftDoor() || !dps.IsLocked()) {
        ArrayPush(seen, dps.GetID());
        if dps.IsLiftDoor() {
          ArrayPush(this.m_liftDoors, dps);
          ArrayPush(this.m_liftDoorsWasLocked, dps.IsLocked());
          this.ForceOpenDoor(game, dps);
        } else {
          ArrayPush(this.m_vestibuleDoors, doorEnt);
          this.OpenUnlockedDoor(game, dps);
        }
        opened += 1;
        desc
          += (StrLen(desc) > 0 ? "," : "")
            + (dps.IsLiftDoor() ? "lift:" : "gate:")
            + EntityID.ToDebugStringDecimal(doorEnt.GetEntityID())
            + "@"
            + FloatToStringPrec(dist2D, 1);
      }
      di -= 1;
    }
    NcLogInfo(
      s"Assault.LiftDoors: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) floor=\(floor) opened=\(opened) tracked=\(ArraySize(this.m_streamedDoors)) doors=[\(desc)]"
    );
    return opened;
  }

  // Shuts the lift doors the raid opened itself once the car leaves (or the
  // raid ends), relocking any that were locked, so no shaft stands open.
  // Unlocked outer vestibule gates get a gentle DoorTriggerDelayedEvent so
  // they close cleanly once riders and V are out of their proximity trigger.
  private final func CloseLiftDoors(game: GameInstance) -> Void {
    if !GameInstance.IsValid(game) {
      ArrayClear(this.m_liftDoors);
      ArrayClear(this.m_liftDoorsWasLocked);
      ArrayClear(this.m_vestibuleDoors);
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
    let ds = GameInstance.GetDelaySystem(game);
    if IsDefined(ds) {
      for vdoor in this.m_vestibuleDoors {
        if IsDefined(vdoor) {
          let closeEvt = new DoorTriggerDelayedEvent();
          ds.DelayEvent(vdoor, closeEvt, 1.5);
        }
      }
    }
    ArrayClear(this.m_liftDoors);
    ArrayClear(this.m_liftDoorsWasLocked);
    ArrayClear(this.m_vestibuleDoors);
  }

  private final func ForceOpenDoor(game: GameInstance, door: ref<DoorControllerPS>) -> Void {
    let action = new QuestForceOpen();
    action.clearanceLevel = 99;
    action.SetUp(door);
    action.SetProperties();
    GameInstance.GetPersistencySystem(game).QueuePSDeviceEvent(action);
  }

  private final func OpenUnlockedDoor(game: GameInstance, door: ref<DoorControllerPS>) -> Void {
    if !door.IsOpen() {
      GameInstance
        .GetPersistencySystem(game)
        .QueuePSDeviceEvent(door.ActionSetOpened());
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
    if !NcAssaultIsActive() && StrLen(this.m_lastLiftSummary) > 0 {
      return this.m_lastLiftSummary;
    }
    return s"lift_carried=\(NcAssaultGetLiftRidersCarried()) lift_placed=\(NcAssaultGetLiftRidersPlaced()) exit_teleports=\(NcAssaultGetLiftExitTeleports()) relocated=\(this.m_relocated) exit_probe=\(this.m_exitProbeResult)";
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

  // Teleports an AI-driven NPC cleanly via AITeleportCommand (updating AI
  // locomotion) plus TeleportationFacility fallback, after cancelling any
  // active move command.
  private final func TeleportNpc(
    game: GameInstance,
    u: ref<NeonAscendancy_AssaultUnit>,
    puppet: ref<ScriptedPuppet>,
    pos: Vector4
  ) -> Void {
    const fromPos = puppet.GetWorldPosition();
    let ai = puppet.GetAIControllerComponent();
    if IsDefined(ai) {
      this.CancelRideHold(u, ai);
      this.CancelMove(u, ai);
      let cmd = new AITeleportCommand();
      cmd.position = pos;
      cmd.rotation = puppet.GetWorldYaw();
      cmd.doNavTest = false;
      ai.SendCommand(cmd);
    }
    GameInstance
      .GetTeleportationFacility(game)
      .Teleport(puppet, pos, Vector4.ToRotation(puppet.GetWorldForward()));
    NcLogInfo(
      s"Assault.Teleport: slot=\(u.m_slotIndex) from=(\(FloatToStringPrec(fromPos.X, 1)),\(FloatToStringPrec(fromPos.Y, 1)),\(FloatToStringPrec(fromPos.Z, 1))) to=(\(FloatToStringPrec(pos.X, 1)),\(FloatToStringPrec(pos.Y, 1)),\(FloatToStringPrec(pos.Z, 1)))"
    );
  }

  // Walks along an already-computed navmesh polyline from `doorway` toward the
  // defenders until reaching `desiredCabDist` (2D) from `cab`, stopping before
  // any floor change (> 1.0 m Z). Because it follows the real navmesh corridor,
  // it turns corners in tight T-junction lobbies and never jumps through a wall.
  private final func StepAlongNavPath(
    path: ref<NavigationPath>,
    cab: Vector4,
    doorway: Vector4,
    desiredCabDist: Float
  ) -> Vector4 {
    let cur = doorway;
    let chosen = doorway;
    let bestDist = Vector4.Distance2D(doorway, cab);
    if !IsDefined(path) {
      return chosen;
    }
    for segEnd in path.path {
      if AbsF(segEnd.Z - cab.Z) > 1.0 {
        break;
      }
      const segLen = Vector4.Distance2D(cur, segEnd);
      if segLen < 0.05 {
        cur = segEnd;
        continue;
      }
      const steps = Max(1, CeilF(segLen / 0.5));
      let s = 1;
      while s <= steps {
        const t = Cast<Float>(s) / Cast<Float>(steps);
        const pt = Vector4(
          cur.X + (segEnd.X - cur.X) * t,
          cur.Y + (segEnd.Y - cur.Y) * t,
          cur.Z + (segEnd.Z - cur.Z) * t,
          1.0
        );
        const d = Vector4.Distance2D(pt, cab);
        if d > bestDist {
          chosen = pt;
          bestDist = d;
        }
        if d >= desiredCabDist {
          return pt;
        }
        s += 1;
      }
      cur = segEnd;
    }
    return chosen;
  }

  // Probes the walk-out point for lift floor `floor` once (the car stands
  // there at `cab`) and returns its index in the exit cache, or -1 when it
  // can't be probed yet (no attacker to size the query, navmesh not
  // streamed). First finds the nearest walkable doorway point around the car
  // with a path to the nearest defender, then walks ~5.8 m out along that
  // exact navmesh path (or navmesh wall-ray fallback when no defender exists)
  // so riders always exit clear of both the car and any vestibule gate without
  // stepping through a lobby wall.
  private final func EnsureLiftExitProbed(
    game: GameInstance,
    floor: Int32,
    cab: Vector4,
    garrisonSys: ref<NeonAscendancy_GarrisonSystem>
  ) -> Int32 {
    let cachedIdx = -1;
    let i = 0;
    while i < ArraySize(this.m_exitFloors) {
      if this.m_exitFloors[i] == floor {
        if this.m_exitOk[i] || this.m_exitRetries[i] >= 3 {
          return i;
        }
        cachedIdx = i;
        break;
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
          if AbsF(dp.Z - cab.Z) <= 8.0 {
            const dd = Vector4.Distance(dp, cab);
            if dd < bestTargetDist {
              bestTargetDist = dd;
              target = dp;
              haveTarget = true;
            }
          }
        }
      }
    }
    let rings: array<Float> = [2.4, 3.0, 3.6, 4.4];
    let walkable = 0;
    let pathed = 0;
    let found = false;
    let best: Vector4;
    let bestPath: ref<NavigationPath>;
    let bestLen = 1.0e5;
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
          let path: ref<NavigationPath>;
          if haveTarget {
            path = nav.CalculatePathForCharacter(np, target, 0.5, sizer);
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
              bestPath = path;
              bestLen = len;
            }
          }
        }
        k += 1;
      }
      if found {
        break;
      }
    }
    const doorway = best;
    let exitDoorway = doorway;
    let straightClear = false;
    if found {
      // Compute a guaranteed-walkable doorway target ~3.0 m out from cab center
      // (past the inner car door and any vestibule threshold) for straight-line
      // cab exit, plus the deeper lobby target (~5.8 m) along the real navmesh
      // corridor to the defenders.
      let doorCand = doorway;
      if IsDefined(bestPath) && ArraySize(bestPath.path) > 0 {
        doorCand = this.StepAlongNavPath(bestPath, cab, doorway, 3.0);
      } else {
        const ddx = doorway.X - cab.X;
        const ddy = doorway.Y - cab.Y;
        const ddlen = SqrtF(ddx * ddx + ddy * ddy);
        if ddlen > 0.1 && ddlen < 3.0 {
          const dEnd = Vector4(cab.X + ddx / ddlen * 3.0, cab.Y + ddy / ddlen * 3.0, doorway.Z, 1.0);
          let dfw = nav.FindWallInLineForCharacter(doorway, dEnd, 0.5, sizer);
          if Equals(dfw.status, worldNavigationRequestStatus.OK) && !dfw.isHit {
            doorCand = dEnd;
          }
        }
      }
      if Vector4.Distance2D(doorCand, cab) > Vector4.Distance2D(doorway, cab) + 0.1 {
        let dsnap = nav
          .FindPointInBoxForCharacter(doorCand, Vector4(0.3, 0.3, 1.0, 0.0), sizer);
        const dsnp = dsnap.point;
        if Equals(dsnap.status, worldNavigationRequestStatus.OK)
          && AbsF(dsnp.Z - cab.Z) <= 1.0
          && Vector4.Distance2D(dsnp, doorCand) <= 0.5 {
          exitDoorway = dsnp;
        }
      }
      let lobbyCand = best;
      if IsDefined(bestPath) && ArraySize(bestPath.path) > 0 {
        lobbyCand = this.StepAlongNavPath(bestPath, cab, doorway, 5.8);
      } else {
        // Undefended fallback: step outward along doorway direction without
        // crossing any navmesh wall.
        const dx = doorway.X - cab.X;
        const dy = doorway.Y - cab.Y;
        const dlen = SqrtF(dx * dx + dy * dy);
        if dlen > 0.1 {
          const rayEnd = Vector4(cab.X + dx / dlen * 5.8, cab.Y + dy / dlen * 5.8, doorway.Z, 1.0);
          let fw = nav.FindWallInLineForCharacter(doorway, rayEnd, 0.5, sizer);
          if Equals(fw.status, worldNavigationRequestStatus.OK) && !fw.isHit {
            lobbyCand = rayEnd;
          } else if Equals(fw.status, worldNavigationRequestStatus.OK) && fw.isHit {
            const hitDist = Vector4.Distance2D(cab, fw.hitPosition);
            if hitDist > Vector4.Distance2D(cab, doorway) + 0.8 {
              const safeDist = hitDist - 0.6;
              lobbyCand = Vector4(
                cab.X + dx / dlen * safeDist,
                cab.Y + dy / dlen * safeDist,
                doorway.Z,
                1.0
              );
            }
          }
        }
      }
      if Vector4.Distance2D(lobbyCand, cab) > Vector4.Distance2D(best, cab) + 0.3 {
        let snap = nav
          .FindPointInBoxForCharacter(lobbyCand, Vector4(0.3, 0.3, 1.0, 0.0), sizer);
        const snp = snap.point;
        if Equals(snap.status, worldNavigationRequestStatus.OK)
          && AbsF(snp.Z - cab.Z) <= 1.0
          && Vector4.Distance2D(snp, lobbyCand) <= 0.5 {
          best = snp;
        }
      }
      // Check whether a straight, unobstructed hallway connects the doorway
      // directly to the lobby exit (aligned with the cab's door axis so we
      // never clip a T-junction corner). When clear, riders exit the cab in a
      // single uninterrupted sprint straight to LobbySpot.
      const d1x = doorway.X - cab.X;
      const d1y = doorway.Y - cab.Y;
      const d1Len = SqrtF(d1x * d1x + d1y * d1y);
      const d2x = best.X - doorway.X;
      const d2y = best.Y - doorway.Y;
      const d2Len = SqrtF(d2x * d2x + d2y * d2y);
      if d1Len > 0.1 && d2Len > 0.3 {
        const align = (d1x * d2x + d1y * d2y) / (d1Len * d2Len);
        if align > 0.75 {
          let lineCheck = nav.FindWallInLineForCharacter(doorway, best, 0.5, sizer);
          if Equals(lineCheck.status, worldNavigationRequestStatus.OK)
            && !lineCheck.isHit {
            straightClear = true;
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
    let outIdx = cachedIdx;
    if outIdx >= 0 {
      this.m_exitOk[outIdx] = found;
      this.m_exitDoorways[outIdx] = exitDoorway;
      this.m_exitPoints[outIdx] = best;
      this.m_exitStraightClear[outIdx] = straightClear;
      this.m_exitRetries[outIdx] += 1;
    } else {
      ArrayPush(this.m_exitFloors, floor);
      ArrayPush(this.m_exitOk, found);
      ArrayPush(this.m_exitDoorways, exitDoorway);
      ArrayPush(this.m_exitPoints, best);
      ArrayPush(this.m_exitStraightClear, straightClear);
      ArrayPush(this.m_exitRetries, 1);
      outIdx = ArraySize(this.m_exitFloors) - 1;
    }
    if found {
      const exitDist = Vector4.Distance2D(best, cab);
      NcLogInfo(
        s"Assault.LiftExit: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) floor=\(floor) cab=(\(cab.X),\(cab.Y),\(cab.Z)) walkable=\(walkable) pathed=\(pathed) doorway=(\(exitDoorway.X),\(exitDoorway.Y),\(exitDoorway.Z)) exit=(\(best.X),\(best.Y),\(best.Z)) dist=\(exitDist) straight=\(straightClear) path_to_defender=\(bestLen)"
      );
    } else if this.m_exitRetries[outIdx] >= 3 {
      NcLogInfo(
        s"Assault.LiftExit: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) floor=\(floor) cab=(\(cab.X),\(cab.Y),\(cab.Z)) walkable=\(walkable) pathed=\(pathed) exit=none target=\(haveTarget)"
      );
    }
    return outIdx;
  }

  // Probes up to 4 spaced, walkable, wall-free formation spots around `center`
  // on the embark floor, keeping every spot clear of the lift switch/cab and
  // comfortably separated from all previously placed spots.
  private final func ProbeFormationCluster(
    nav: ref<AINavigationSystem>,
    sizer: ref<GameObject>,
    center: Vector4,
    cab: Vector4,
    existingSpots: array<Vector4>,
    minSpotSep: Float,
    angleOffset: Float
  ) -> array<Vector4> {
    let cluster: array<Vector4>;
    let radii: array<Float> = [1.45, 1.05];
    for r in radii {
      let k = 0;
      while k < 8 {
        const a = angleOffset + Cast<Float>(k) * 0.7853982;
        const cand = Vector4(center.X + CosF(a) * r, center.Y + SinF(a) * r, center.Z + 0.4, 1.0);
        let res = nav
          .FindPointInBoxForCharacter(cand, Vector4(0.4, 0.4, 1.5, 0.0), sizer);
        const snp = res.point;
        if Equals(res.status, worldNavigationRequestStatus.OK)
          && AbsF(snp.Z - center.Z) <= 1.5
          && Vector4.Distance2D(snp, cab) >= 3.6 {
          let fw = nav.FindWallInLineForCharacter(center, snp, 0.4, sizer);
          if Equals(fw.status, worldNavigationRequestStatus.OK) && !fw.isHit {
            let clear = true;
            for pt in existingSpots {
              if Vector4.Distance2D(snp, pt) < minSpotSep {
                clear = false;
                break;
              }
            }
            if clear {
              for pt in cluster {
                if Vector4.Distance2D(snp, pt) < minSpotSep {
                  clear = false;
                  break;
                }
              }
            }
            if clear {
              ArrayPush(cluster, snp);
              if ArraySize(cluster) >= 4 {
                return cluster;
              }
            }
          }
        }
        k += 1;
      }
    }
    return cluster;
  }

  // Dynamically discovers groups of 4 spaced, walkable formation spots around
  // the elevator entrance so attackers hold in distinct fireteams in free space
  // instead of piling up beside the lift call button. Runs once per raid (and
  // upgrades once the real cab arrives if initially probed provisionally).
  private final func EnsureEmbarkFormationsProbed(
    game: GameInstance,
    cab: Vector4,
    doorway: Vector4,
    hasDoorway: Bool,
    exitDir: Vector4,
    hasCab: Bool,
    fallbackAnchor: Vector4
  ) -> Void {
    if this.m_embarkProbed && (this.m_embarkProbedWithCab || !hasCab) {
      return;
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
      return;
    }
    let streamNav = GameInstance.GetNavigationSystem(game);
    if IsDefined(streamNav) && !streamNav.IsNavmeshStreamedInLocation(doorway, 6.0) {
      return;
    }
    if hasCab && hasDoorway {
      this.m_embarkDoorway = doorway;
      this.m_embarkHasDoorway = true;
    }
    const needed = Max(4, this.m_squadCount);
    const numGroups = Max(1, (needed + 3) / 4);
    let ex = exitDir.X;
    let ey = exitDir.Y;
    const elen = SqrtF(ex * ex + ey * ey);
    if elen >= 0.5 {
      ex /= elen;
      ey /= elen;
    } else {
      ex = 1.0;
      ey = 0.0;
    }
    let allSpots: array<Vector4>;
    let groupCenters: array<Vector4>;
    let centersDesc = "";
    let g = 0;
    while g < numGroups {
      const isReady = g == 0;
      let rings: array<Float>;
      if isReady {
        rings = [4.6, 5.6, 6.8];
      } else {
        rings = [7.5, 10.0, 12.5, 15.5, 18.5];
      }
      const origin = isReady ? cab : doorway;
      const maxPathLen = isReady ? 14.0 : 28.0;
      const minCabDist = isReady ? 4.0 : 5.5;
      const maxDz = isReady ? 2.5 : 3.5;
      let bestCluster: array<Vector4>;
      let bestCenter = doorway;
      let pass = 0;
      while pass < 2 && ArraySize(bestCluster) < 4 {
        const curCenterSep = isReady ? 0.0 : pass == 0 ? 4.5 : 3.2;
        const curSpotSep = pass == 0 ? 1.25 : 1.0;
        for r in rings {
          let k = 0;
          while k < 16 {
            const idx = (k + g * 5) % 16;
            const a = Cast<Float>(idx) * 0.3926991;
            const ca = CosF(a);
            const sa = SinF(a);
            if isReady && hasCab && pass == 0 && ca * ex + sa * ey < 0.15 {
              k += 1;
              continue;
            }
            const cand = Vector4(origin.X + ca * r, origin.Y + sa * r, origin.Z + 0.5, 1.0);
            let res = nav
              .FindPointInBoxForCharacter(cand, Vector4(0.8, 0.8, 2.0, 0.0), sizer);
            const np = res.point;
            if Equals(res.status, worldNavigationRequestStatus.OK)
              && AbsF(np.Z - doorway.Z) <= maxDz
              && Vector4.Distance2D(np, cab) >= minCabDist {
              let farEnough = true;
              for pc in groupCenters {
                if Vector4.Distance2D(np, pc) < curCenterSep {
                  farEnough = false;
                  break;
                }
              }
              if farEnough {
                let path = nav.CalculatePathForCharacter(np, doorway, 0.5, sizer);
                if IsDefined(path)
                  && ArraySize(path.path) > 0
                  && path.CalculateLength() <= maxPathLen {
                  let cluster = this
                    .ProbeFormationCluster(
                      nav,
                      sizer,
                      np,
                      cab,
                      allSpots,
                      curSpotSep,
                      Cast<Float>(g) * 0.55
                    );
                  if ArraySize(cluster) > ArraySize(bestCluster) {
                    bestCluster = cluster;
                    bestCenter = np;
                    if ArraySize(bestCluster) >= 4 {
                      break;
                    }
                  }
                }
              }
            }
            k += 1;
          }
          if ArraySize(bestCluster) >= 4 {
            break;
          }
        }
        pass += 1;
      }
      if ArraySize(bestCluster) > 0 {
        for sp in bestCluster {
          ArrayPush(allSpots, sp);
        }
        ArrayPush(groupCenters, bestCenter);
        centersDesc
          += (StrLen(centersDesc) > 0 ? " " : "")
            + s"g\(g)@\(FloatToStringPrec(Vector4.Distance2D(bestCenter, cab), 1))m(\(ArraySize(bestCluster)))";
      }
      g += 1;
    }
    // Tight-corridor fallback: fill any missing slots with walkable spaced
    // points reachable to the lift doorway.
    if ArraySize(allSpots) < needed {
      let fillRings: array<Float> = [4.2, 5.5, 7.0, 9.0, 11.5, 14.0];
      for r in fillRings {
        let k = 0;
        while k < 16 && ArraySize(allSpots) < needed {
          const a = Cast<Float>(k) * 0.3926991;
          const cand = Vector4(doorway.X + CosF(a) * r, doorway.Y + SinF(a) * r, doorway.Z + 0.5, 1.0);
          let res = nav
            .FindPointInBoxForCharacter(cand, Vector4(0.6, 0.6, 1.8, 0.0), sizer);
          const np = res.point;
          if Equals(res.status, worldNavigationRequestStatus.OK)
            && AbsF(np.Z - doorway.Z) <= 3.5
            && Vector4.Distance2D(np, cab) >= 3.4 {
            let clear = true;
            for pt in allSpots {
              if Vector4.Distance2D(np, pt) < 0.95 {
                clear = false;
                break;
              }
            }
            if clear {
              let path = nav.CalculatePathForCharacter(np, doorway, 0.5, sizer);
              if IsDefined(path)
                && ArraySize(path.path) > 0
                && path.CalculateLength() <= 28.0 {
                ArrayPush(allSpots, np);
              }
            }
          }
          k += 1;
        }
        if ArraySize(allSpots) >= needed {
          break;
        }
      }
    }
    while ArraySize(allSpots) < needed {
      ArrayPush(allSpots, hasDoorway ? doorway : fallbackAnchor);
    }
    this.m_embarkSpots = allSpots;
    this.m_embarkProbed = true;
    this.m_embarkProbedWithCab = hasCab;
    NcLogInfo(
      s"Assault.EmbarkStage: node=\(NcGarrisonGetNodeCode(this.m_targetNodeId)) cab_anchor=\(hasCab) groups=\(ArraySize(groupCenters)) spots=\(ArraySize(this.m_embarkSpots)) centers=[\(centersDesc)]"
    );
  }

  // Maps a waiting ground attacker to its dynamically probed 4-man formation
  // spot: the next 4 waiting units (rank 0..3) step into Group 0's ready spots
  // clear of the lift switch, while reserve fireteams stay calmly planted in
  // their own spaced holding spots until promoted.
  private final func GetEmbarkTargetForUnit(slotIdx: Int32, fallback: Vector4) -> Vector4 {
    const spotCount = ArraySize(this.m_embarkSpots);
    if !this.m_embarkProbed || spotCount == 0 {
      return fallback;
    }
    let rank = 0;
    for other in this.m_units {
      if !IsDefined(other)
        || !IsDefined(other.m_unit)
        || other.m_slotIndex >= slotIdx
        || other.m_onLift
        || other.m_pendingTeleport {
        continue;
      }
      if !NcAssaultGetAttackerWaitingForLift(other.m_slotIndex)
        || NcAssaultGetDirectiveKind(other.m_slotIndex) == 5 {
        continue;
      }
      let p = other.m_unit as ScriptedPuppet;
      if IsDefined(p) && !p.IsDead() && !p.IsIncapacitated() {
        rank += 1;
      }
    }
    if rank < 4 && rank < spotCount {
      return this.m_embarkSpots[rank];
    }
    if slotIdx >= 0 && slotIdx < spotCount {
      return this.m_embarkSpots[slotIdx];
    }
    return this.m_embarkSpots[slotIdx % spotCount];
  }

  private final func CancelRideHold(u: ref<NeonAscendancy_AssaultUnit>, ai: ref<AIComponent>) -> Void {
    if IsDefined(u.m_rideHold) {
      const st = ai.GetCommandState(u.m_rideHold);
      if Equals(st, AICommandState.Executing)
        || Equals(st, AICommandState.Enqueued) {
        ai.CancelCommand(u.m_rideHold);
      }
      u.m_rideHold = null;
    }
  }

  private final func LeaveLift(u: ref<NeonAscendancy_AssaultUnit>, releaseHold: Bool) -> Void {
    if u.m_onLift {
      u.m_onLift = false;
      if IsDefined(this.m_lift) && IsDefined(u.m_unit) {
        NcMovingPlatformAttach(this.m_lift, u.m_unit, false);
      }
    }
    if !releaseHold {
      return;
    }
    let puppet = u.m_unit as ScriptedPuppet;
    if IsDefined(puppet) {
      let ai = puppet.GetAIControllerComponent();
      if IsDefined(ai) {
        this.CancelRideHold(u, ai);
      }
      let bump = puppet.GetBumpComponent();
      if IsDefined(bump) {
        bump.Toggle(true);
      }
    } else {
      u.m_rideHold = null;
    }
  }

  private final func CancelMove(u: ref<NeonAscendancy_AssaultUnit>, ai: ref<AIComponent>) -> Void {
    if IsDefined(u.m_moveCmd) {
      // Cancel only a command that is still Enqueued/Executing: cancelling an
      // already-completed command races the next SendCommand in CP2077 (S5/S7).
      const st = ai.GetCommandState(u.m_moveCmd);
      if Equals(st, AICommandState.Executing)
        || Equals(st, AICommandState.Enqueued) {
        ai.CancelCommand(u.m_moveCmd);
      }
      u.m_moveCmd = null;
    }
  }

  private final func SendEngage(
    u: ref<NeonAscendancy_AssaultUnit>,
    attacker: ref<ScriptedPuppet>,
    defender: ref<GameObject>
  ) -> Void {
    const defDist = Vector4.Distance(attacker.GetWorldPosition(), defender.GetWorldPosition());
    let ai = attacker.GetAIControllerComponent();
    if IsDefined(ai) {
      this.CancelRideHold(u, ai);
    }
    // Hand the attacker to its combat AI once within 22 m AND already in
    // Combat: waiting for Combat lets a rider that just cleared the lift
    // doorway keep its forward stride into the lobby while AddThreat wakes up
    // combat AI instead of slamming on the brakes while still Relaxed.
    const inCombat = Equals(attacker.GetHighLevelStateFromBlackboard(), gamedataNPCHighLevelState.Combat);
    if defDist <= 22.0 && inCombat {
      if IsDefined(ai) {
        this.CancelMove(u, ai);
      }
      u.m_hasMoveTarget = false;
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
    if defDist > 22.0 {
      this
        .SendMoveTo(
          attacker.GetGame(),
          u,
          attacker,
          defender.GetWorldPosition(),
          false,
          1.5,
          false,
          false,
          moveMovementType.Sprint,
          false
        );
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

// Opens only the inner car door side(s) configured for `floor` (plus releases
// safeguard colliders and occluders), matching LiftDevice.OnArrivedAt instead
// of blasting QuestCloseAllDoors(false) across solid shaft walls.
@addMethod(LiftDevice)
public final func NeonAscendancy_OpenFloorInnerDoors(floor: Int32) -> Void {
  let floors = this.m_floors;
  if ArraySize(floors) == 0 {
    let lps = this.GetDevicePS();
    if IsDefined(lps) {
      floors = lps.GetFloors();
    }
  }
  let openFront = true;
  let openLeft = false;
  let openRight = false;
  if floor >= 0 && floor < ArraySize(floors) {
    let sides = floors[floor].doorShouldOpenFrontLeftRight;
    if ArraySize(sides) >= 3 {
      openFront = sides[0];
      openLeft = sides[1];
      openRight = sides[2];
    }
  }
  this.UpdateAnimState(openFront, openLeft, openRight);
  this.ToggleSafeguardColliders(false);
  this.ToggleOccluders(false);
}

// Register every streamed Door on the main thread so lift raids find unparented
// vestibule gates (like -05 Server Room's outer automatic door) without relying
// on TargetingSystem.
@wrapMethod(Door)
protected cb func OnGameAttached() -> Bool {
  const res = wrappedMethod();
  const game = this.GetGame();
  if !GameInstance.IsValid(game) {
    return res;
  }
  let ds = GameInstance.GetDelaySystem(game);
  if IsDefined(ds) {
    let cb = new NeonAscendancy_RegisterDoorCallback();
    cb.m_game = game;
    cb.m_door = this;
    ds.DelayCallbackNextFrame(cb);
  }
  return res;
}

// Active-raid pass-through: vanilla Door.OnAreaEnter relies on a fragile
// AIApproachingAreaEvent round-trip for NPCs, which drops when an attacker's
// move target updates while standing inside the trigger. Open unlocked,
// non-lift doors immediately when a live raid attacker enters the trigger.
@wrapMethod(Door)
protected cb func OnAreaEnter(evt: ref<AreaEnteredEvent>) -> Bool {
  const res = wrappedMethod(evt);
  if !NcAssaultIsActive() || NotEquals(evt.componentName, n"trigger") {
    return res;
  }
  let activator = EntityGameInterface.GetEntity(evt.activator) as GameObject;
  if !IsDefined((activator as NPCPuppet)) {
    return res;
  }
  let ps = this.GetDevicePS();
  if !IsDefined(ps) || ps.IsLiftDoor() || !ps.IsLogicallyClosed() || !ps.IsON() {
    return res;
  }
  const game = this.GetGame();
  if !GameInstance.IsValid(game) {
    return res;
  }
  let sys = GameInstance
    .GetScriptableSystemsContainer(game)
    .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
  if IsDefined(sys) && sys.IsLiveAttacker(activator.GetEntityID()) {
    this.OpenDoor();
  }
  return res;
}

// Do not auto-close an open door while a live raid attacker is still standing
// inside its trigger; re-delay the close check until the doorway clears.
// Intentionally defers wrappedMethod(evt) while occupied so riders filing out
// of a lift are never pinched by a slow automatic vestibule gate.
@wrapMethod(Door)
protected cb func OnDoorTriggerDelayedEvent(evt: ref<DoorTriggerDelayedEvent>) -> Bool {
  if NcAssaultIsActive() && IsDefined(this.m_triggerComponent) {
    let ps = this.GetDevicePS();
    const game = this.GetGame();
    if IsDefined(ps) && ps.IsOpen() && GameInstance.IsValid(game) {
      let sys = GameInstance
        .GetScriptableSystemsContainer(game)
        .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
      if IsDefined(sys) {
        let overlapping = this.m_triggerComponent.GetOverlappingEntities();
        for ent in overlapping {
          if IsDefined(ent) && sys.IsLiveAttacker(ent.GetEntityID()) {
            let ds = GameInstance.GetDelaySystem(game);
            if IsDefined(ds) {
              ds.DelayEvent(this, evt, 1.5);
            }
            return true;
          }
        }
      }
    }
  }
  return wrappedMethod(evt);
}

// Fast lookup used by squad-sync and combat-entry wrappers below: returns
// false immediately with zero script-system lookup when no raid is active.
private func NeonAscendancy_IsHeldOutLiftAttacker(game: GameInstance, entityId: EntityID) -> Bool {
  if !NcAssaultIsActive()
    || !GameInstance.IsValid(game)
    || !EntityID.IsDefined(entityId) {
    return false;
  }
  let sys = GameInstance
    .GetScriptableSystemsContainer(game)
    .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
  return IsDefined(sys) && sys.IsHeldOutAttacker(entityId);
}

// Block squad threat propagation from fighting waves (downstairs) or street
// skirmishes into attackers still waiting for, boarding, riding, or stepping
// out of the raid lift. Intentionally skips wrappedMethod while held out so
// PullSquadSyncOnSquadmate cannot inject threats past Senses/TargetTracker off.
@wrapMethod(AISquadHelper)
public final static func PullSquadSyncOnSquadmate(
  game: GameInstance,
  squadmate: wref<ScriptedPuppet>,
  squadType: AISquadType,
  currentTopThreat: wref<Entity>
) -> Void {
  if IsDefined(squadmate)
    && NeonAscendancy_IsHeldOutLiftAttacker(game, squadmate.GetEntityID()) {
    return;
  }
  wrappedMethod(game, squadmate, squadType, currentTopThreat);
}

@wrapMethod(TargetTrackingExtension)
protected cb func OnEnemyPushedToSquad(evt: ref<EnemyPushedToSquad>) -> Bool {
  let obj = this.GetEntity() as GameObject;
  if IsDefined(obj)
    && NeonAscendancy_IsHeldOutLiftAttacker(obj.GetGame(), obj.GetEntityID()) {
    return false;
  }
  return wrappedMethod(evt);
}

@wrapMethod(TargetTrackingExtension)
protected cb func OnHostJoinedSquad(th: ref<HostJoinedSquad>) -> Bool {
  let obj = this.GetEntity() as GameObject;
  if IsDefined(obj)
    && NeonAscendancy_IsHeldOutLiftAttacker(obj.GetGame(), obj.GetEntityID()) {
    return false;
  }
  return wrappedMethod(th);
}

@wrapMethod(TargetTrackingExtension)
protected final func OnHostileThreatAdded(owner: wref<Entity>, threat: wref<Entity>) -> Void {
  let obj = this.GetEntity() as GameObject;
  if IsDefined(obj)
    && NeonAscendancy_IsHeldOutLiftAttacker(obj.GetGame(), obj.GetEntityID()) {
    this.ClearThreats();
    return;
  }
  wrappedMethod(owner, threat);
}

@wrapMethod(TargetTrackingExtension)
protected cb func OnPlayerHostileThreatDetected(evt: ref<PlayerHostileThreatDetected>) -> Bool {
  let obj = this.GetEntity() as GameObject;
  if IsDefined(obj)
    && NeonAscendancy_IsHeldOutLiftAttacker(obj.GetGame(), obj.GetEntityID()) {
    return false;
  }
  return wrappedMethod(evt);
}

@wrapMethod(TargetTrackingExtension)
protected cb func OnEnemyThreatDetected(th: ref<EnemyThreatDetected>) -> Bool {
  let obj = this.GetEntity() as GameObject;
  if IsDefined(obj)
    && NeonAscendancy_IsHeldOutLiftAttacker(obj.GetGame(), obj.GetEntityID()) {
    return false;
  }
  return wrappedMethod(th);
}

@wrapMethod(TargetTrackingExtension)
protected cb func OnPullSquadSyncRequest(evt: ref<PullSquadSyncRequest>) -> Bool {
  let obj = this.GetEntity() as GameObject;
  if IsDefined(obj)
    && NeonAscendancy_IsHeldOutLiftAttacker(obj.GetGame(), obj.GetEntityID()) {
    return false;
  }
  return wrappedMethod(evt);
}

@wrapMethod(TargetTrackingExtension)
public final static func InjectThreat(puppet: wref<ScriptedPuppet>, const threat: script_ref<TrackedLocation>) -> Void {
  if IsDefined(puppet)
    && NeonAscendancy_IsHeldOutLiftAttacker(puppet.GetGame(), puppet.GetEntityID()) {
    return;
  }
  wrappedMethod(puppet, threat);
}

@wrapMethod(TargetTrackingExtension)
public final static func InjectThreat(puppet: wref<ScriptedPuppet>, pos: Vector4, timeToLive: Float) -> Void {
  if IsDefined(puppet)
    && NeonAscendancy_IsHeldOutLiftAttacker(puppet.GetGame(), puppet.GetEntityID()) {
    return;
  }
  wrappedMethod(puppet, pos, timeToLive);
}

@wrapMethod(TargetTrackingExtension)
public final static func InjectThreat(
  puppet: wref<ScriptedPuppet>,
  threat: wref<Entity>,
  accuracy: Float,
  opt cooldown: Float
) -> Void {
  if IsDefined(puppet)
    && NeonAscendancy_IsHeldOutLiftAttacker(puppet.GetGame(), puppet.GetEntityID()) {
    return;
  }
  wrappedMethod(puppet, threat, accuracy, cooldown);
}

@wrapMethod(NPCStatesComponent)
protected cb func OnNotifyNearbyAboutCombatEvent(evt: ref<NotifyNearbyAboutCombatEvent>) -> Bool {
  let obj = this.GetEntity() as GameObject;
  if IsDefined(obj)
    && NeonAscendancy_IsHeldOutLiftAttacker(obj.GetGame(), obj.GetEntityID()) {
    return true;
  }
  return wrappedMethod(evt);
}

@wrapMethod(AISubActionSquadSync_Record_Implementation)
public final static func SquadSync(context: ScriptExecutionContext, record: wref<AISubActionSquadSync_Record>) -> Void {
  let obj = ScriptExecutionContext.GetOwner(context);
  if IsDefined(obj)
    && NeonAscendancy_IsHeldOutLiftAttacker(obj.GetGame(), obj.GetEntityID()) {
    return;
  }
  wrappedMethod(context, record);
}

// Keep held-out lift attackers out of Alerted/Combat/Fear transitions while
// still allowing Relaxed, Dead, and Unconscious.
@wrapMethod(NPCPuppet)
public final static func ChangeHighLevelState(obj: ref<GameObject>, newState: gamedataNPCHighLevelState) -> Void {
  if IsDefined(obj)
    && NotEquals(newState, gamedataNPCHighLevelState.Relaxed)
    && NotEquals(newState, gamedataNPCHighLevelState.Dead)
    && NotEquals(newState, gamedataNPCHighLevelState.Unconscious)
    && NeonAscendancy_IsHeldOutLiftAttacker(obj.GetGame(), obj.GetEntityID()) {
    return;
  }
  wrappedMethod(obj, newState);
}

