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
  public let m_nodeId: Int32;
  public let m_slotIndex: Int32;
  public let m_entityId: EntityID;
  public let m_unit: wref<GameObject>;
  public let m_assignment: Int32;
  public let m_isBoss: Bool;
  public let m_isOffDuty: Bool;
  public let m_bossDeathReported: Bool;
  public let m_spawnPos: Vector4;
  public let m_spawnAgeTicks: Int32;
  public let m_fellCounted: Bool;
  public let m_spotRef: String;
  public let m_workspotAttempts: Int32;
  public let m_workspotRetryWait: Int32;
  public let m_workspotFailLogged: Bool;
  public let m_patrolRouteId: String;
  public let m_patrolPingPong: Bool;
  public let m_patrolDir: Int32;
  public let m_patrolIdx: Int32;
  public let m_patrolCount: Int32;
  public let m_patrolStallTicks: Int32;
  public let m_patrolLastPos: Vector4;
  public let m_patrolNoMoveTicks: Int32;
  public let m_lastPatrolCmd: ref<AIMoveToCommand>;
  public let m_stuckCounted: Bool;
  public let m_powerLevel: Int32;
  // S15 raid QC: a unit downed during the live raid's QC window, counted once.
  public let m_raidDownCounted: Bool;
  // S18: seen alive during the raid QC's live window. A guard killed in the
  // raid can lose its entity before the next tick sees it dead (the run read
  // def_no_unit=3, defender_downs=0); one seen alive whose entity is gone is
  // a down.
  public let m_raidSeenAlive: Bool;
}

// C4: Tracks entities whose deferred removal is still pending off-screen cleanup
// so a node re-entering range before cleanup never double-spawns a second garrison.
private class NeonAscendancy_RetiringUnit {
  public let m_nodeId: Int32;
  public let m_slotIndex: Int32;
  public let m_factionId: Int32;
  public let m_entityId: EntityID;
  public let m_unit: wref<GameObject>;
  public let m_despawnRequested: Bool;
}

// S7: one in-flight spawn request, whichever spawner issued it. The prevention
// spawner fills m_reqId (resolved by SpawnRequestFinished); the plugin spawner
// fills m_entityId (resolved by polling FindEntityByID each tick).
private class NeonAscendancy_PendingSpawn {
  public let m_nodeId: Int32;
  public let m_slotIndex: Int32;
  public let m_attempt: Int32;
  public let m_reqId: Uint32;
  public let m_entityId: EntityID;
  public let m_ageTicks: Int32;
  public let m_isPlugin: Bool;
}

// C10 + C3 + C11: Per-node streamed garrison state, retry queue, & sweep telemetry.
private class NeonAscendancy_StreamedNode {
  public let m_nodeId: Int32;
  public let m_code: String;
  public let m_factionId: Int32;
  public let m_areaPos: Vector4;
  public let m_areaRadius: Float;
  public let m_plannedSlotCount: Int32;
  public let m_nextSlotToSpawn: Int32;
  public let m_failedSpawns: Int32;
  public let m_fellCount: Int32;
  public let m_stuckCount: Int32;
  public let m_stuckRoutes: array<String>;
  public let m_retrySlots: array<Int32>;
  public let m_retryAttempts: array<Int32>;
  public let m_retryWaitTicks: array<Int32>;
  public let m_streamAgeTicks: Int32;
  public let m_spawnDoneAgeTicks: Int32;
  public let m_streamInSummaryLogged: Bool;
  public let m_devicesAligned: Bool;
  public let m_units: array<ref<NeonAscendancy_GarrisonUnit>>;
}

// Proximity-driven Multi-Node Dynamic Garrison adapter backed by NeonAscendancy.dll.
// Contracts satisfied:
//   - C2: Lore boss records (including visual-preserving combat wrappers) + scanner names
//   - C3: Per-node stream-in / stream-out sweep summary line (fell <=10s, stuck >=30s + routes + workspots)
//   - C4: Deferred-despawn duplicate guard (m_retiringUnits reclamation / blocking)
//   - C5: Vanilla -> Derived -> Generated post priority (handled in native C++ placement)
//   - C6: Robotics tech tree units (drones, mechs, autonomous androids via faction tech tier)
//   - C7: Multi-route patrols with loop + pingpong modes and per-route stuck telemetry
//   - C8: Boss death reporting + AIUseWorkspotCommand seating for boss_spot_ref
//   - C9: Runtime attitude realignment of nearby SensorDevice turrets/cameras on stream-in/flip
//   - C10 + D6: Multi-node simultaneous streaming (95m in / 150m out, scaled by area radius)
//          with global unit budget
//   - C11: Engine pool-aware batch throttling + automatic spawn retry queue + L18 workspots
//          for both on-duty and off-duty posts (sit, lean, bar, smoke, drink, terminal)
//   - C12 + C13 (D1): One unified live budget (96 ceiling around V, 64 per 32v32 engagement).
public class NeonAscendancy_GarrisonSystem extends ScriptableSystem {
  private let m_tickerRunning: Bool;
  private let m_streamedNodes: array<ref<NeonAscendancy_StreamedNode>>;
  private let m_retiringUnits: array<ref<NeonAscendancy_RetiringUnit>>;
  private let m_pendingSpawns: array<ref<NeonAscendancy_PendingSpawn>>;
  // S6: plugin-spawner stress test state (NcSpawnCharacter).
  private let m_stubStressActive: Bool;
  private let m_stubAnchorPos: Vector4;
  private let m_stubForward: Vector4;
  private let m_stubEntityIds: array<EntityID>;
  private let m_stubResolvedFlags: array<Bool>;
  private let m_stubIssuedCount: Int32;
  private let m_stubResolvedCount: Int32;
  private let m_stubMovedCount: Int32;
  private let m_stubFailCount: Int32;
  private let m_stubAgeTicks: Int32;
  private let m_stubSummary: String;
  // S7 / L25.2: QC status for the kill (death persistence) and save/load checks.
  private let m_killTestActive: Bool;
  private let m_killTestNodeId: Int32;
  private let m_killTestEntityId: EntityID;
  private let m_killTestBeforeAlive: Int32;
  private let m_killTestPlanned: Int32;
  private let m_killTestSummary: String;
  private let m_killTestArmedNodeId: Int32;
  private let m_killTestArmTicks: Int32;
  private let m_reloadCheckSummary: String;
  // S14: QC-only 32-attacker spawn test (drives the assault + plugin spawner).
  private let m_qcAssaultPhase: Int32;
  private let m_qcAssaultNodeId: Int32;
  private let m_qcAssaultTicks: Int32;
  private let m_qcAssaultSummary: String;
  private let m_qcAssaultAtkEnd: Int32;
  private let m_qcAssaultDefEnd: Int32;
  private let m_qcAssaultSpawnEnd: String;
  private let m_qcAssaultPhaseEnd: String;
  private let m_hasLastTickPos: Bool;
  private let m_lastTickPos: Vector4;
  // S15 / L30.1: QC raid-from-battle state (one sim battle, one live slice).
  private let m_qcRaidPhase: Int32;
  private let m_qcRaidNodeId: Int32;
  private let m_qcRaidBattleId: Int32;
  private let m_qcRaidTicks: Int32;
  private let m_qcRaidSummary: String;
  private let m_qcRaidDefenderFaction: Int32;
  private let m_qcRaidSquad: Int32;
  private let m_qcRaidWaves: Int32;
  private let m_qcRaidAttackersPeak: Int32;
  private let m_qcRaidDefendersPeak: Int32;
  private let m_qcRaidAttackerDowns: Int32;
  private let m_qcRaidDefenderDowns: Int32;
  private let m_qcRaidPhaseEnd: String;
  private let m_qcRaidCaptured: Bool;
  // S17: end-of-window proximity (min attacker-defender distance, attackers
  // within 30 m, living/tracked defenders).
  private let m_qcRaidProximity: String;
  // S17: whether the plan needed a lift and how far the lift waves got.
  private let m_qcRaidRequiresLift: Int32;
  private let m_qcRaidLiftState: String;
  private let m_qcRaidLiftBoarded: Int32;
  private let m_qcRaidLiftArrived: Int32;
  // The lift check from the raid (carried/placed riders, failed walk-outs,
  // game relocations, exit probe): the QC grader fails the step on any.
  private let m_qcRaidLiftCheck: String;

  public func OnDetach() -> Void {
    this.m_tickerRunning = false;
    this.m_hasLastTickPos = false;
    this.StopStubSpawnStressTest();
    // S7 / L25.2 (lead): a save/load must leave no plugin-spawned entity behind.
    // The ids are transient, so the world teardown takes the entities with it; the
    // plugin only forgets its records here and makes no engine call during detach
    // (Codeware's OnAfterWorldDetach does the same).
    if this.UsePluginSpawner() {
      NcForgetAllCharacters();
    }
    this.DespawnAllNodes();
    ArrayClear(this.m_pendingSpawns);
    ArrayClear(this.m_retiringUnits);
    this.m_killTestActive = false;
    this.m_killTestArmedNodeId = 0;
  }

  // S7: the spawner switch. true = the plugin's stub/population spawner
  // (NcSpawnCharacter, the default); false = PreventionSpawnSystem (fallback).
  // This is the only line to change to fall back. S14: the assault reads it too,
  // so attackers and defenders always spawn the same way.
  public const final func UsePluginSpawner() -> Bool {
    return true;
  }

  // C12 + C13 (D1): Single source of truth for the live combat unit ceiling around V
  // (64 for a single 32v32 engagement, 96 ceiling when neighbouring nodes overlap).
  public const final func GetLiveUnitCeiling() -> Int32 {
    return 96;
  }

  // S6: QC-callable plugin-spawner stress test. Spawns 96 neutral
  // Character.NA_Scavengers_GuardRanged_Low units with NcSpawnCharacter (the
  // RED4ext stub/population path, not PreventionSpawnSystem) in batches of 8 on
  // a flat pad behind V, sends each resolved unit one
  // AIMoveToCommand a few metres away, logs the result line, and despawns them.
  // Workspot commands are skipped: there is no free-workspot lookup worth the
  // risk in a spike (noted in S6-report.md).
  public final func StartStubSpawnStressTest() -> Bool {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return false;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    if !IsDefined(player) {
      return false;
    }
    this.StopStubSpawnStressTest();
    this.DespawnAllNodes();
    const fwd = player.GetWorldForward();
    const fLen = SqrtF(fwd.X * fwd.X + fwd.Y * fwd.Y);
    this.m_stubForward = (fLen > 0.001 ? Vector4(fwd.X / fLen, fwd.Y / fLen, 0.0, 0.0) : Vector4(0.0, 1.0, 0.0, 0.0));
    this.m_stubAnchorPos = player.GetWorldPosition();
    this.m_stubStressActive = true;
    this.m_stubIssuedCount = 0;
    this.m_stubResolvedCount = 0;
    this.m_stubMovedCount = 0;
    this.m_stubFailCount = 0;
    this.m_stubAgeTicks = 0;
    this.m_stubSummary = s"Running: 0/\(this.GetStubStressTarget())";
    NcLogInfo(s"Garrison.StubStress: started target=\(this.GetStubStressTarget()) batch=8");
    this.IssueStubBatch(8);
    this.EnsureTickerRunning();
    return true;
  }

  public final func StopStubSpawnStressTest() -> Void {
    for eid in this.m_stubEntityIds {
      if EntityID.IsDefined(eid) {
        NcDespawnCharacter(eid);
      }
    }
    ArrayClear(this.m_stubEntityIds);
    ArrayClear(this.m_stubResolvedFlags);
    this.m_stubStressActive = false;
  }

  public const final func GetStubStressStatus() -> String {
    if StrLen(this.m_stubSummary) == 0 {
      return "Idle";
    }
    return this.m_stubSummary;
  }

  public const final func GetStubStressTarget() -> Int32 {
    return 96;
  }

  // S14: QC-only 32-attacker spawn test (R3 batch 3, no sim battle yet). Streams
  // the node, waits for its garrison, starts a 32-attacker assault through the
  // plugin spawner, lets it run, then ends it without a capture side effect.
  // Poll GetQcAssaultSpawnStatus for the Assault.Spawn counters and end counts.
  public final func StartQcAssaultSpawnTest(nodeCode: String) -> Bool {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return false;
    }
    const nodeId = NcGarrisonFindNodeByCode(nodeCode);
    if nodeId <= 0 {
      this.m_qcAssaultPhase = 0;
      this.m_qcAssaultSummary = s"Done: node not found: \(nodeCode)";
      return false;
    }
    this.StopStubSpawnStressTest();
    this.DespawnAllNodes();
    this.m_qcAssaultNodeId = nodeId;
    this.m_qcAssaultTicks = 0;
    this.m_qcAssaultAtkEnd = 0;
    this.m_qcAssaultDefEnd = 0;
    this.m_qcAssaultSpawnEnd = "";
    this.m_qcAssaultPhaseEnd = "";
    if this.FindStreamedNodeIndex(nodeId) < 0 {
      this.BeginStreamNode(nodeId);
    }
    if !this.IsNodeStreamed(nodeId) {
      this.m_qcAssaultPhase = 0;
      this.m_qcAssaultSummary = s"Done: node has no garrison plan: \(nodeCode)";
      return false;
    }
    this.m_qcAssaultPhase = 1;
    this.m_qcAssaultSummary = s"Running: streaming \(nodeCode)...";
    NcLogInfo(s"Garrison.QcAssault: start node=\(nodeCode)");
    this.EnsureTickerRunning();
    return true;
  }

  public const final func GetQcAssaultSpawnStatus() -> String {
    if StrLen(this.m_qcAssaultSummary) == 0 {
      return "Idle";
    }
    return this.m_qcAssaultSummary;
  }

  private final func TickQcAssaultSpawnTest(game: GameInstance) -> Void {
    if this.m_qcAssaultPhase == 0 {
      return;
    }
    this.m_qcAssaultTicks += 1;
    if this.m_qcAssaultPhase == 1 {
      // Wait for the target garrison to finish spawning so both sides are live.
      const idx = this.FindStreamedNodeIndex(this.m_qcAssaultNodeId);
      if idx < 0 {
        if this.m_qcAssaultTicks >= 15 {
          this.m_qcAssaultPhase = 0;
          this.m_qcAssaultSummary = s"Done: node did not stream: \(NcGarrisonGetNodeCode(this.m_qcAssaultNodeId))";
        }
        return;
      }
      let sn = this.m_streamedNodes[idx];
      const spawning = sn.m_nextSlotToSpawn
        < sn.m_plannedSlotCount
        || this.HasPendingRequestsForNode(this.m_qcAssaultNodeId)
        || ArraySize(sn.m_retrySlots) > 0;
      if spawning {
        if this.m_qcAssaultTicks >= 30 {
          this.m_qcAssaultPhase = 0;
          this.m_qcAssaultSummary = s"Done: garrison did not finish spawning: \(sn.m_code) spawned=\(ArraySize(sn.m_units))/\(sn.m_plannedSlotCount)";
        }
        return;
      }
      let assault = GameInstance
        .GetScriptableSystemsContainer(game)
        .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
      if !IsDefined(assault) {
        this.m_qcAssaultPhase = 0;
        this.m_qcAssaultSummary = "Done: assault system unavailable";
        return;
      }
      const defenderFaction = NcGarrisonGetNodeFactionId(this.m_qcAssaultNodeId);
      const attackerFaction = defenderFaction == 1 ? 2 : 1;
      if !assault.StartQcAssault(this.m_qcAssaultNodeId, attackerFaction, 32) {
        this.m_qcAssaultPhase = 0;
        this.m_qcAssaultSummary = s"Done: assault start failed: \(sn.m_code) attacker=\(attackerFaction) defender=\(defenderFaction)";
        return;
      }
      this.m_qcAssaultPhase = 2;
      this.m_qcAssaultTicks = 0;
      this.m_qcAssaultSummary = s"Running: attackers spawning at \(sn.m_code)...";
      return;
    }
    if this.m_qcAssaultPhase == 2 {
      let assault = GameInstance
        .GetScriptableSystemsContainer(game)
        .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
      if IsDefined(assault)
        && assault.IsAssaultActive()
        && this.m_qcAssaultTicks < 20 {
        this.m_qcAssaultSummary = s"Running: \(assault.GetPhaseName()) \(assault.GetSpawnSummary()) live=\(NcSpawnedCharacterCount())";
        return;
      }
      // Record the end numbers, tear the test down at once, then report.
      if IsDefined(assault) {
        this.m_qcAssaultAtkEnd = assault.GetAliveAttackers();
        this.m_qcAssaultDefEnd = assault.GetAliveDefenders();
        this.m_qcAssaultSpawnEnd = assault.GetSpawnSummary();
        this.m_qcAssaultPhaseEnd = assault.GetPhaseName();
        assault.AbortQcAssault();
      } else {
        this.m_qcAssaultSpawnEnd = "requested=0 resolved=0 failed=0";
        this.m_qcAssaultPhaseEnd = "Unavailable";
      }
      this.m_qcAssaultPhase = 3;
      this.m_qcAssaultTicks = 0;
      this.m_qcAssaultSummary = s"Running: ending \(this.m_qcAssaultSpawnEnd) attackers=\(this.m_qcAssaultAtkEnd) defenders=\(this.m_qcAssaultDefEnd)...";
      return;
    }
    // Phase 3: let the despawn calls drain, then the leak gate reads clean.
    if this.m_qcAssaultTicks < 2 {
      return;
    }
    const code = NcGarrisonGetNodeCode(this.m_qcAssaultNodeId);
    const plugin = NcSpawnedCharacterCount();
    this.m_qcAssaultPhase = 0;
    this.m_qcAssaultSummary = s"Done: node=\(code) \(this.m_qcAssaultSpawnEnd) attackers_end=\(this.m_qcAssaultAtkEnd) defenders_end=\(this.m_qcAssaultDefEnd) phase=\(this.m_qcAssaultPhaseEnd) plugin_after=\(plugin)";
    NcLogInfo(
      s"Garrison.QcAssault: done node=\(code) \(this.m_qcAssaultSpawnEnd) attackers_end=\(this.m_qcAssaultAtkEnd) defenders_end=\(this.m_qcAssaultDefEnd) phase=\(this.m_qcAssaultPhaseEnd) plugin_after=\(plugin)"
    );
  }

  // S15 / L30.1: QC live raid from a real sim battle. Streams a small node,
  // launches (or reuses) a sim battle at it, starts the live slice from that
  // battle, runs it, then ends the slice (no capture). Poll
  // GetQcRaidFromBattleStatus for the battle id, the attacker waves, whether
  // both sides fought, and that the live slice did not capture.
  public final func StartQcRaidFromBattle(nodeCode: String) -> Bool {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return false;
    }
    const nodeId = NcGarrisonFindNodeByCode(nodeCode);
    if nodeId <= 0 {
      this.m_qcRaidPhase = 0;
      this.m_qcRaidSummary = s"Done: node not found: \(nodeCode)";
      return false;
    }
    this.StopStubSpawnStressTest();
    this.DespawnAllNodes();
    this.m_qcRaidNodeId = nodeId;
    this.m_qcRaidBattleId = 0;
    this.m_qcRaidTicks = 0;
    this.m_qcRaidDefenderFaction = NcGarrisonGetNodeFactionId(nodeId);
    this.m_qcRaidSquad = 0;
    this.m_qcRaidWaves = 0;
    this.m_qcRaidAttackersPeak = 0;
    this.m_qcRaidDefendersPeak = 0;
    this.m_qcRaidAttackerDowns = 0;
    this.m_qcRaidDefenderDowns = 0;
    this.m_qcRaidPhaseEnd = "";
    this.m_qcRaidCaptured = false;
    this.m_qcRaidProximity = "min_dist=none within30=0/0 defenders=0/0";
    this.m_qcRaidRequiresLift = 0;
    this.m_qcRaidLiftState = "Idle";
    this.m_qcRaidLiftBoarded = 0;
    this.m_qcRaidLiftArrived = 0;
    this.m_qcRaidLiftCheck = "";
    if this.FindStreamedNodeIndex(nodeId) < 0 {
      this.BeginStreamNode(nodeId);
    }
    if !this.IsNodeStreamed(nodeId) {
      this.m_qcRaidPhase = 0;
      this.m_qcRaidSummary = s"Done: node has no garrison plan: \(nodeCode)";
      return false;
    }
    this.m_qcRaidPhase = 1;
    this.m_qcRaidSummary = s"Running: streaming \(nodeCode)...";
    this.EnsureTickerRunning();
    return true;
  }

  public const final func GetQcRaidFromBattleStatus() -> String {
    if StrLen(this.m_qcRaidSummary) == 0 {
      return "Idle";
    }
    return this.m_qcRaidSummary;
  }

  private final func TickQcRaidFromBattle(game: GameInstance) -> Void {
    if this.m_qcRaidPhase == 0 {
      return;
    }
    this.m_qcRaidTicks += 1;
    if this.m_qcRaidPhase == 1 {
      // Wait for the target garrison to finish spawning so both sides are live.
      const idx = this.FindStreamedNodeIndex(this.m_qcRaidNodeId);
      if idx < 0 {
        if this.m_qcRaidTicks >= 15 {
          this
            .FailQcRaid(
              s"node did not stream: \(NcGarrisonGetNodeCode(this.m_qcRaidNodeId))"
            );
        }
        return;
      }
      let sn = this.m_streamedNodes[idx];
      const spawning = sn.m_nextSlotToSpawn
        < sn.m_plannedSlotCount
        || this.HasPendingRequestsForNode(this.m_qcRaidNodeId)
        || ArraySize(sn.m_retrySlots) > 0;
      if spawning {
        if this.m_qcRaidTicks >= 30 {
          this
            .FailQcRaid(
              s"garrison did not finish spawning: \(sn.m_code) spawned=\(ArraySize(sn.m_units))/\(sn.m_plannedSlotCount)"
            );
        }
        return;
      }
      let assault = GameInstance
        .GetScriptableSystemsContainer(game)
        .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
      if !IsDefined(assault) {
        this.FailQcRaid("assault system unavailable");
        return;
      }
      // Reuse an active battle at this node (a previous run leaves one for the
      // off-screen sim); otherwise launch a small one: 16 troops = two waves of 8.
      this.m_qcRaidBattleId = NcSimAssaultGetActiveBattleIdForNode(this.m_qcRaidNodeId);
      if this.m_qcRaidBattleId <= 0 {
        // The native picks the first faction the sim's territory rules allow to
        // attack this node; the Assault.QcLaunch log line names it and each refusal.
        const gameSeconds = GameTime.GetSeconds(GameInstance.GetTimeSystem(game).GetGameTime());
        this.m_qcRaidBattleId = NcSimLaunchQcNodeAssault(this.m_qcRaidNodeId, 16, gameSeconds);
        if this.m_qcRaidBattleId <= 0 {
          this
            .FailQcRaid(
              s"sim battle launch failed: \(sn.m_code) defender=\(this.m_qcRaidDefenderFaction) (no faction may attack it; see Assault.QcLaunch)"
            );
          return;
        }
      }
      if !assault.StartAssaultForBattle(this.m_qcRaidBattleId) {
        this
          .FailQcRaid(
            s"live slice start failed: \(sn.m_code) battle=\(this.m_qcRaidBattleId)"
          );
        return;
      }
      this.m_qcRaidSquad = NcAssaultGetSquadCount();
      this.LogQcRaidDefenders(sn);
      this.m_qcRaidPhase = 2;
      this.m_qcRaidTicks = 0;
      this.m_qcRaidSummary = s"Running: battle=\(this.m_qcRaidBattleId) attackers spawning at \(sn.m_code)...";
      return;
    }
    if this.m_qcRaidPhase == 2 {
      let assault = GameInstance
        .GetScriptableSystemsContainer(game)
        .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
      if IsDefined(assault) && assault.IsAssaultActive() {
        this.TrackQcRaidPeaks(assault);
        this.m_qcRaidPhaseEnd = assault.GetPhaseName();
        // S17: the server room is a basement under a street staging point, so
        // the window must cover a ~100 m ordered path plus a lift ride:
        // 75 garrison ticks x 2 s = 150 s. End early once both sides have a
        // down, so a working fight does not always run the full window.
        const bothDown = assault.GetBattleAttackerDowns() > 0 && this.m_qcRaidDefenderDowns > 0;
        // S18: every 5 s, who is alive and who is actually fighting. The run
        // after the lift fix ended 9 attacker downs to 0 defender downs with
        // the squads 1.7 m apart; this says whether attackers ever fight.
        if this.m_qcRaidTicks % 5 == 0 {
          NcLogInfo(
            s"Assault.Combat: node=\(NcGarrisonGetNodeCode(this.m_qcRaidNodeId)) tick=\(this.m_qcRaidTicks) \(assault.QcCombatSummary()) \(this.QcDefenderCombatSummary())"
          );
        }
        // On a lift route the test also waits for every trip: ending at the
        // first downs cut wave 2 off mid-ride (owner's run, 00:0x), so later
        // trips were never tested. Four trips take ~140 s, hence the longer
        // window there.
        const onLiftRoute = assault.GetRequiresLift() != 0;
        const liftPending = onLiftRoute && assault.CountWaitingForLift() > 0;
        const window = onLiftRoute ? 160 : 75;
        if (!bothDown || liftPending) && this.m_qcRaidTicks < window {
          this.m_qcRaidSummary = s"Running: battle=\(this.m_qcRaidBattleId) \(assault.GetPhaseName()) lift=\(assault.GetLiftStateName()) \(this.QcRaidProximitySummary(assault)) attackers=\(assault.GetAliveAttackers()) defenders=\(assault.GetAliveDefenders()) live=\(NcSpawnedCharacterCount())";
          return;
        }
      }
      // Record the end numbers, tear the test down at once, then report.
      if IsDefined(assault) {
        this.TrackQcRaidPeaks(assault);
        this.m_qcRaidPhaseEnd = assault.GetPhaseName();
        this.m_qcRaidWaves = assault.GetWaveCount();
        this.m_qcRaidAttackerDowns = assault.GetBattleAttackerDowns();
        this.m_qcRaidCaptured = NcGarrisonGetNodeFactionId(this.m_qcRaidNodeId)
          != this.m_qcRaidDefenderFaction;
        this.m_qcRaidProximity = this.QcRaidProximitySummary(assault);
        // Capture lift progress before AbortQcAssault resets the native state.
        this.m_qcRaidRequiresLift = assault.GetRequiresLift();
        this.m_qcRaidLiftState = assault.GetLiftStateName();
        this.m_qcRaidLiftBoarded = assault.GetLiftBoardedCount();
        this.m_qcRaidLiftArrived = assault.GetLiftArrivedCount();
        this.m_qcRaidLiftCheck = assault.GetLiftCheckSummary();
        assault.AbortQcAssault();
      } else {
        this.m_qcRaidPhaseEnd = "Unavailable";
      }
      this.m_qcRaidPhase = 3;
      this.m_qcRaidTicks = 0;
      this.m_qcRaidSummary = s"Running: ending battle=\(this.m_qcRaidBattleId)...";
      return;
    }
    // Phase 3: let the despawn calls drain, then report the raid line.
    if this.m_qcRaidTicks < 2 {
      return;
    }
    const code = NcGarrisonGetNodeCode(this.m_qcRaidNodeId);
    const fought = this.QcRaidFoughtLabel();
    const plugin = NcSpawnedCharacterCount();
    const detail = s"battle=\(this.m_qcRaidBattleId) node=\(code) attackers=\(this.m_qcRaidSquad) waves=\(this.m_qcRaidWaves) attackers_peak=\(this.m_qcRaidAttackersPeak) defenders_peak=\(this.m_qcRaidDefendersPeak) attacker_downs=\(this.m_qcRaidAttackerDowns) defender_downs=\(this.m_qcRaidDefenderDowns) \(this.m_qcRaidProximity) requires_lift=\(this.m_qcRaidRequiresLift) lift=\(this.m_qcRaidLiftState) lift_boarded=\(this.m_qcRaidLiftBoarded) lift_arrived=\(this.m_qcRaidLiftArrived) \(this.m_qcRaidLiftCheck) fought=\(fought) phase=\(this.m_qcRaidPhaseEnd) captured=\(this.m_qcRaidCaptured) plugin_after=\(plugin)";
    this.m_qcRaidPhase = 0;
    this.m_qcRaidSummary = s"Done: \(detail)";
    NcLogInfo(s"Assault.Battle: \(detail)");
  }

  // S15 / L30.1: the adapter starts the live slice; the garrison tick is the
  // clock that notices a battle is now in range.
  private final func TryStartRaidFromSimBattle(game: GameInstance) -> Void {
    let assault = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
    if IsDefined(assault) {
      assault.TryStartFromSimBattle();
    }
  }

  // An early stop ends the test and writes the reason to the native log too, so
  // the sweep report sees a failed raid step instead of a missing line.
  private final func FailQcRaid(reason: String) -> Void {
    this.m_qcRaidPhase = 0;
    this.m_qcRaidSummary = s"Done: \(reason)";
    NcLogInfo(s"Assault.Battle: failed \(reason)");
  }

  // S17: at the end of the raid window, how close the squad actually got. A
  // `fought=none` run with 0 downs needs the distance, not just the phase: 16
  // attackers on the wrong floor read as "Combat & Leapfrog" too. defenders is
  // living/tracked, which explains a peak below the spawned count.
  private final func QcRaidProximitySummary(assault: ref<NeonAscendancy_AssaultSystem>) -> String {
    let defPos: array<Vector4>;
    let tracked = 0;
    // S18: why a tracked defender is not alive. The lift run ended with
    // defenders=4/8 and defender_downs=0: four were never counted as killed.
    let noUnit = 0;
    let notPuppet = 0;
    let dead = 0;
    let incap = 0;
    for sn in this.m_streamedNodes {
      if !IsDefined(sn) || sn.m_nodeId != this.m_qcRaidNodeId {
        continue;
      }
      for u in sn.m_units {
        tracked += 1;
        if !IsDefined(u) || !IsDefined(u.m_unit) {
          noUnit += 1;
          continue;
        }
        let puppet = u.m_unit as ScriptedPuppet;
        if !IsDefined(puppet) {
          notPuppet += 1;
          continue;
        }
        if puppet.IsDead() {
          dead += 1;
          continue;
        }
        if puppet.IsIncapacitated() {
          incap += 1;
          continue;
        }
        ArrayPush(defPos, u.m_unit.GetWorldPosition());
      }
    }
    const attackers = assault.GetLivingAttackerPositions();
    let minDist = 1.0e9;
    let within = 0;
    for a in attackers {
      let nearest = 1.0e9;
      let near30 = false;
      for d in defPos {
        const dist = Vector4.Distance(a, d);
        if dist < nearest {
          nearest = dist;
        }
        if dist <= 30.0 {
          near30 = true;
        }
      }
      if nearest < minDist {
        minDist = nearest;
      }
      if near30 {
        within += 1;
      }
    }
    const minText = ArraySize(defPos) > 0 && ArraySize(attackers) > 0 ? s"\(Cast<Float>(RoundF(minDist * 10.0)) / 10.0)" : "none";
    return s"min_dist=\(minText) within30=\(within)/\(ArraySize(attackers)) defenders=\(ArraySize(defPos))/\(tracked) def_no_unit=\(noUnit) def_not_puppet=\(notPuppet) def_dead=\(dead) def_incap=\(incap)";
  }

  // S18: each defender slot once at the raid's start. Runs ended with 1 and 3
  // tracked defenders that had no entity and were never alive in the window.
  private final func LogQcRaidDefenders(sn: ref<NeonAscendancy_StreamedNode>) -> Void {
    for u in sn.m_units {
      if !IsDefined(u) {
        continue;
      }
      let state = "no_unit";
      let pos = u.m_spawnPos;
      if IsDefined(u.m_unit) {
        let puppet = u.m_unit as ScriptedPuppet;
        pos = u.m_unit.GetWorldPosition();
        state = (!IsDefined(puppet) ? "not_puppet" : puppet.IsDead() ? "dead" : "alive");
      }
      NcLogInfo(
        s"Assault.Defender: node=\(sn.m_code) slot=\(u.m_slotIndex) assign=\(u.m_assignment) entity=\(EntityID.ToDebugStringDecimal(u.m_entityId)) state=\(state) pos=(\(pos.X),\(pos.Y),\(pos.Z)) age=\(u.m_spawnAgeTicks)"
      );
    }
  }

  // S18: the raid QC's defender side of Assault.Combat.
  private final func QcDefenderCombatSummary() -> String {
    let alive = 0;
    let combat = 0;
    let seated = 0;
    let noUnit = 0;
    let wsSys = GameInstance.GetWorkspotSystem(this.GetGameInstance());
    for sn in this.m_streamedNodes {
      if !IsDefined(sn) || sn.m_nodeId != this.m_qcRaidNodeId {
        continue;
      }
      for u in sn.m_units {
        if !IsDefined(u) {
          continue;
        }
        if !IsDefined(u.m_unit) {
          noUnit += 1;
          continue;
        }
        let puppet = u.m_unit as ScriptedPuppet;
        if !IsDefined(puppet) || puppet.IsDead() || puppet.IsIncapacitated() {
          continue;
        }
        alive += 1;
        if Equals(puppet.GetHighLevelStateFromBlackboard(), gamedataNPCHighLevelState.Combat) {
          combat += 1;
        }
        if IsDefined(wsSys) && wsSys.IsActorInWorkspot(u.m_unit) {
          seated += 1;
        }
      }
    }
    return s"def_alive=\(alive) def_combat=\(combat) def_seated=\(seated) def_no_unit=\(noUnit)";
  }

  private final func TrackQcRaidPeaks(assault: ref<NeonAscendancy_AssaultSystem>) -> Void {
    const aliveAttackers = assault.GetAliveAttackers();
    const aliveDefenders = assault.GetAliveDefenders();
    if aliveAttackers > this.m_qcRaidAttackersPeak {
      this.m_qcRaidAttackersPeak = aliveAttackers;
    }
    if aliveDefenders > this.m_qcRaidDefendersPeak {
      this.m_qcRaidDefendersPeak = aliveDefenders;
    }
  }

  // S15: both sides fought when each side took at least one down. A down is a
  // hit landed by the other side (attackers down = defenders' hits, and vice
  // versa); V's own shots count too, since the QC only asks that the two sides
  // engaged.
  private final func QcRaidFoughtLabel() -> String {
    if this.m_qcRaidAttackerDowns > 0 && this.m_qcRaidDefenderDowns > 0 {
      return "both";
    }
    if this.m_qcRaidAttackerDowns > 0 || this.m_qcRaidDefenderDowns > 0 {
      return "one_side";
    }
    return "none";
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

  // Returns the primary (nearest) streamed node ID for backwards compatibility.
  public const final func GetActiveNodeId() -> Int32 {
    if ArraySize(this.m_streamedNodes) == 0 {
      return 0;
    }
    return this.m_streamedNodes[0].m_nodeId;
  }

  public const final func GetStreamedNodeCount() -> Int32 {
    return ArraySize(this.m_streamedNodes);
  }

  public const final func IsNodeStreamed(nodeId: Int32) -> Bool {
    return this.FindStreamedNodeIndex(nodeId) >= 0;
  }

  public const final func GetActivePlannedCount() -> Int32 {
    if ArraySize(this.m_streamedNodes) == 0 {
      return 0;
    }
    return this.m_streamedNodes[0].m_plannedSlotCount;
  }

  public const final func GetActiveSpawnedCount() -> Int32 {
    if ArraySize(this.m_streamedNodes) == 0 {
      return 0;
    }
    return ArraySize(this.m_streamedNodes[0].m_units);
  }

  public const final func GetTotalSpawnedCount() -> Int32 {
    let total = 0;
    for sn in this.m_streamedNodes {
      if IsDefined(sn) {
        total += ArraySize(sn.m_units);
      }
    }
    return total;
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

  public final func SetFactionRoboticsTierAndRestream(nodeId: Int32, factionId: Int32, roboticsTier: Int32) -> Bool {
    if !NcFactionSetRoboticsTier(factionId, roboticsTier) {
      return false;
    }
    if nodeId > 0 && this.IsNodeStreamed(nodeId) {
      this.ForceRestreamNode(nodeId);
    }
    return true;
  }

  public const final func GetActiveFactionWeaponsTier() -> Int32 {
    const nid = this.GetActiveNodeId();
    if nid <= 0 {
      return 0;
    }
    return NcFactionGetWeaponsTier(NcGarrisonGetNodeFactionId(nid));
  }

  public const final func GetActiveFactionCyberwareTier() -> Int32 {
    const nid = this.GetActiveNodeId();
    if nid <= 0 {
      return 0;
    }
    return NcFactionGetCyberwareTier(NcGarrisonGetNodeFactionId(nid));
  }

  public const final func GetActiveFactionRoboticsTier() -> Int32 {
    const nid = this.GetActiveNodeId();
    if nid <= 0 {
      return 0;
    }
    return NcFactionGetRoboticsTier(NcGarrisonGetNodeFactionId(nid));
  }

  // C6: maps an unlocked special-tech capability tag to the lowest robotics
  // tier whose GarrisonTemplates.yaml drone/mech/android records represent
  // that signature unit. Only verified records-backed capabilities are listed;
  // non-robotic tracks (netrunning, bioware, culture) leave garrisons alone.
  private const final func SpecialTechRoboticsFloor(capabilityTag: String) -> Int32 {
    switch capabilityTag {
      case "kangtao_smart_uplink":
        return 2;
      case "kangtao_hunter_swarm":
        return 3;
      case "militech_exo_harness":
      case "militech_centaur_power_armor":
      case "maelstrom_borg_exosuit":
      case "wraiths_scavenged_power_frame":
      case "animals_hydraulic_frame":
      case "aldecaldos_panzer_retrofit":
      case "barghest_heavy_ballistic_rig":
      case "player_exo_frame":
      case "player_powered_vanguard":
      case "player_autonomous_minotaurs":
        return 4;
      case "arasaka_oni_exoskeleton":
      case "militech_basilisk_vanguard":
      case "kangtao_autonomous_aegis":
      case "barghest_chimera_doctrine":
      case "sixth_street_veteran_exo_cadre":
      case "animals_alpha_juggernaut":
      case "maelstrom_chrome_singularity":
      case "aldecaldos_mobile_fortress":
      case "ncpd_maxtac_av_response":
      case "player_titan_exosuit":
      case "player_gunship_overwatch":
        return 5;
      default:
        return 0;
    }
  }

  // C6: before the native plan is built, raise the node faction's effective
  // robotics tier to the floor granted by its unlocked special-tech tiers. The
  // existing faction-tech override path keeps BuildGarrisonRoster on the
  // verified drone/mech/android records and preserves total headcount.
  private final func ApplySpecialTechGarrisonRoboticsFloor(nodeId: Int32) -> Void {
    const factionId = NcGarrisonGetNodeFactionId(nodeId);
    if factionId <= 0 {
      return;
    }
    const trackCode = NcSpecialTechGetTrackCode(factionId);
    const unlockedTier = NcSpecialTechGetUnlockedTier(factionId);
    if StrLen(trackCode) == 0 || unlockedTier <= 0 {
      return;
    }
    let floorTier = 0;
    let tier = 1;
    while tier <= unlockedTier {
      const capabilityTag = NcSpecialTechGetTierCapabilityTag(trackCode, tier);
      floorTier = Max(floorTier, this.SpecialTechRoboticsFloor(capabilityTag));
      tier += 1;
    }
    if floorTier <= 0 {
      return;
    }
    const currentTier = NcFactionGetRoboticsTier(factionId);
    if floorTier > currentTier && NcFactionSetRoboticsTier(factionId, floorTier) {
      NcLogInfo(
        s"Garrison.SpecialTech: node=\(NcGarrisonGetNodeCode(nodeId)) faction=\(factionId) track=\(trackCode) unlocked=\(unlockedTier) robotics=\(floorTier)"
      );
    }
  }

  // Returns 0=boss, 1=post, 2=patrol, or -1 if this entity is not a bound garrison unit.
  public const final func GetEntityAssignment(entityId: EntityID) -> Int32 {
    if !EntityID.IsDefined(entityId) {
      return -1;
    }
    return NcGarrisonGetEntityAssignment(Cast<Uint64>(EntityID.GetHash(entityId)));
  }

  // C8: Verifies AIUseWorkspotCommand on a PreventionSpawnSystem-spawned boss.
  public final func SeatBossAtWorkspot(nodeId: Int32) -> Bool {
    const snIdx = this.FindStreamedNodeIndex(nodeId);
    if snIdx < 0 {
      return false;
    }
    let sn = this.m_streamedNodes[snIdx];
    let spotRef = NcGarrisonGetNodeBossSpotRef(nodeId);
    for u in sn.m_units {
      if IsDefined(u) && u.m_isBoss && IsDefined(u.m_unit) {
        if StrLen(spotRef) == 0 {
          spotRef = u.m_spotRef;
        }
        if StrLen(spotRef) == 0 {
          NcLogInfo(s"Garrison.WorkspotFail: node=\(sn.m_code) reason=no_boss_spot_ref");
          return false;
        }
        const snapDirectly = Vector4.Distance(u.m_unit.GetWorldPosition(), u.m_spawnPos) <= 2.5;
        return this.SendUseWorkspotCommand(u.m_unit, spotRef, nodeId, snapDirectly);
      }
    }
    return false;
  }

  public final func PushLivingDefendersToAssault() -> Void {
    const targetNodeId = NcAssaultGetTargetNodeId();
    for sn in this.m_streamedNodes {
      if !IsDefined(sn) {
        continue;
      }
      if targetNodeId > 0 && sn.m_nodeId != targetNodeId {
        continue;
      }
      for u in sn.m_units {
        if !IsDefined(u) || !IsDefined(u.m_unit) {
          continue;
        }
        let puppet = u.m_unit as ScriptedPuppet;
        const alive = IsDefined(puppet) && !puppet.IsDead() && !puppet.IsIncapacitated();
        const pos = u.m_unit.GetWorldPosition();
        const hash = Cast<Uint64>(EntityID.GetHash(u.m_entityId));
        NcAssaultPushDefender(hash, pos.X, pos.Y, pos.Z, alive);
      }
    }
  }

  public const final func FindLivingDefenderByHash(targetHash: Uint64) -> wref<GameObject> {
    if targetHash == 0ul {
      return null;
    }
    for sn in this.m_streamedNodes {
      if !IsDefined(sn) {
        continue;
      }
      for u in sn.m_units {
        if IsDefined(u)
          && Cast<Uint64>(EntityID.GetHash(u.m_entityId)) == targetHash {
          return u.m_unit;
        }
      }
    }
    return null;
  }

  // The raid target's live defenders.
  public final func GetRaidDefenders() -> array<wref<GameObject>> {
    let out: array<wref<GameObject>>;
    const targetNodeId = NcAssaultGetTargetNodeId();
    for sn in this.m_streamedNodes {
      if !IsDefined(sn) || targetNodeId > 0 && sn.m_nodeId != targetNodeId {
        continue;
      }
      for u in sn.m_units {
        let p = IsDefined(u) ? u.m_unit as ScriptedPuppet : null;
        if IsDefined(p) && !p.IsDead() {
          ArrayPush(out, u.m_unit);
        }
      }
    }
    return out;
  }

  // S18: the raid target's defenders' attitude group (the first live unit's).
  public final func GetRaidDefenderAttitudeGroup() -> CName {
    const targetNodeId = NcAssaultGetTargetNodeId();
    for sn in this.m_streamedNodes {
      if !IsDefined(sn) || targetNodeId > 0 && sn.m_nodeId != targetNodeId {
        continue;
      }
      for u in sn.m_units {
        if IsDefined(u) && IsDefined(u.m_unit) {
          let aa = u.m_unit.GetAttitudeAgent();
          if IsDefined(aa) {
            return aa.GetAttitudeGroup();
          }
        }
      }
    }
    return n"None";
  }

  public final func SetMutualHostilityWith(attacker: ref<GameObject>) -> Void {
    if !IsDefined(attacker) {
      return;
    }
    let atkAA = attacker.GetAttitudeAgent();
    if !IsDefined(atkAA) {
      return;
    }
    const targetNodeId = NcAssaultGetTargetNodeId();
    for sn in this.m_streamedNodes {
      if !IsDefined(sn) {
        continue;
      }
      if targetNodeId > 0 && sn.m_nodeId != targetNodeId {
        continue;
      }
      for u in sn.m_units {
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
  }

  // S15 / L30.4: when the slice starts, defenders already streamed at the node
  // keep the neutral attitude they got on stream-in; apply the raid's V-side
  // attitude to them. Defenders that spawn later are covered by RegisterLiveUnit.
  public final func ApplyRaidAttitudeToStreamedDefenders() -> Void {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    const targetNodeId = NcAssaultGetTargetNodeId();
    if targetNodeId <= 0 {
      return;
    }
    let assault = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
    if !IsDefined(assault) {
      return;
    }
    for sn in this.m_streamedNodes {
      if !IsDefined(sn) || sn.m_nodeId != targetNodeId {
        continue;
      }
      for u in sn.m_units {
        if IsDefined(u) && IsDefined(u.m_unit) {
          assault.ApplyRaidAttitudeToDefender(u.m_unit);
        }
      }
    }
  }

  public final func OwnsRequest(requestId: Uint32) -> Bool {
    for p in this.m_pendingSpawns {
      if IsDefined(p) && !p.m_isPlugin && p.m_reqId == requestId {
        return true;
      }
    }
    return false;
  }

  // Dev/capture helper: tear down this node's garrison and immediately re-stream it.
  public final func ForceRestreamNode(nodeId: Int32) -> Void {
    if nodeId <= 0 {
      return;
    }
    this.DespawnNode(nodeId);
    NcGarrisonSetNodeEnabled(nodeId, true);
    this.BeginStreamNode(nodeId);
    this.EnsureTickerRunning();
  }

  public final func DespawnActiveNode() -> Void {
    this.DespawnAllNodes();
  }

  public final func DespawnAllNodes() -> Void {
    while ArraySize(this.m_streamedNodes) > 0 {
      this.DespawnNode(this.m_streamedNodes[0].m_nodeId);
    }
  }

  private final func DespawnNode(nodeId: Int32) -> Void {
    const idx = this.FindStreamedNodeIndex(nodeId);
    const game = this.GetGameInstance();

    // Cancel pending spawn requests for this node (S7: whichever spawner issued them).
    let spawn: wref<PreventionSpawnSystem>;
    if GameInstance.IsValid(game) {
      spawn = GameInstance.GetPreventionSpawnSystem(game);
    }
    let pi = ArraySize(this.m_pendingSpawns) - 1;
    while pi >= 0 {
      let p = this.m_pendingSpawns[pi];
      if IsDefined(p) && p.m_nodeId == nodeId {
        if p.m_isPlugin {
          if EntityID.IsDefined(p.m_entityId) {
            NcDespawnCharacter(p.m_entityId);
          }
        } else if IsDefined(spawn) {
          spawn.CancelSpawnRequest(p.m_reqId);
        }
        ArrayErase(this.m_pendingSpawns, pi);
      }
      pi -= 1;
    }

    if idx >= 0 {
      let sn = this.m_streamedNodes[idx];
      // C3: Emit grep-able stream-out summary line.
      this.LogSweepSummary(sn, "StreamOut");

      for u in sn.m_units {
        if IsDefined(u) {
          this.RetireUnit(game, spawn, sn.m_factionId, u);
        }
      }
      ArrayClear(sn.m_units);
      ArrayClear(sn.m_retrySlots);
      ArrayClear(sn.m_retryAttempts);
      ArrayClear(sn.m_retryWaitTicks);
      ArrayErase(this.m_streamedNodes, idx);
    }
    NcGarrisonClearPlan(nodeId);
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

    // C4: Prune retired entities that have finished despawning off-screen.
    this.PruneRetiringUnits(game);

    const pPos = player.GetWorldPosition();
    const jumped = !this.m_hasLastTickPos || Vector4.Distance(pPos, this.m_lastTickPos) > 50.0;
    this.m_lastTickPos = pPos;
    this.m_hasLastTickPos = true;

    // 1. C10 + D6 Hysteresis stream-out: tighten normal out-radius to 150 m, expanding for
    // large venues via MaxF(150, areaRadius + 80) so huge interiors never pop out early.
    let si = ArraySize(this.m_streamedNodes) - 1;
    while si >= 0 {
      let sn = this.m_streamedNodes[si];
      if IsDefined(sn) {
        const streamOutRadius = MaxF(150.0, sn.m_areaRadius + 80.0);
        if Vector4.Distance(pPos, sn.m_areaPos) > streamOutRadius {
          this.DespawnNode(sn.m_nodeId);
        }
      }
      si -= 1;
    }

    // 2. C10 + D6 Multi-node stream-in: query a wide 140 m candidate band, then only start
    // streaming a node when V is inside MaxF(95, areaRadius + 30) so interior sectors and
    // proximity_wait prefabs are loaded when units spawn and seat.
    const inRangeCount = NcGarrisonQueryEnabledNodesInRange(pPos.X, pPos.Y, pPos.Z, 140.0);
    if jumped {
      NcLogInfo(
        s"Garrison.Tick: pos=(\(pPos.X),\(pPos.Y),\(pPos.Z)) inRange=\(inRangeCount) streamed=\(ArraySize(this.m_streamedNodes)) spawned=\(this.GetTotalSpawnedCount()) retiring=\(ArraySize(this.m_retiringUnits)) plugin=\(NcSpawnedCharacterCount())"
      );
    }
    let ri = 0;
    while ri < inRangeCount {
      const nid = NcGarrisonGetRangeQueryNodeId(ri);
      if nid > 0 && this.FindStreamedNodeIndex(nid) < 0 {
        const nodeRadius = NcGarrisonGetNodeAreaRadius(nid);
        const nodePos = Vector4(
          NcGarrisonGetNodeAreaX(nid),
          NcGarrisonGetNodeAreaY(nid),
          NcGarrisonGetNodeAreaZ(nid),
          1.0
        );
        if Vector4.Distance(pPos, nodePos) <= MaxF(95.0, nodeRadius + 30.0) {
          this.BeginStreamNode(nid);
        }
      }
      ri += 1;
    }

    // Keep m_streamedNodes ordered nearest-first so index 0 is always nearest &
    // index N-1 is always furthest for budget shedding.
    this.SortStreamedNodesByDistance(pPos);

    // Tick retry backoff counters for every streamed node (C11).
    for sn in this.m_streamedNodes {
      if IsDefined(sn) {
        let rti = 0;
        while rti < ArraySize(sn.m_retryWaitTicks) {
          if sn.m_retryWaitTicks[rti] > 0 {
            sn.m_retryWaitTicks[rti] = sn.m_retryWaitTicks[rti] - 1;
          }
          rti += 1;
        }
      }
    }

    // S7: resolve plugin-spawner requests before applying the budget, so freshly
    // created units count against the ceiling in the same tick.
    this.TickPendingPluginSpawns(game);
    this.TickKillTestArm();
    // S14: drive the QC 32-attacker spawn test (stream wait, run, teardown).
    this.TickQcAssaultSpawnTest(game);
    // S15: drive the QC raid-from-battle test, and in normal play start a live
    // slice when V stands inside a node an active sim battle targets.
    this.TickQcRaidFromBattle(game);
    if this.m_qcAssaultPhase
      == 0
      && this.m_qcRaidPhase == 0
      && !this.m_stubStressActive {
      this.TryStartRaidFromSimBattle(game);
    }

    // 3. C12 + C13 (L21): Single unified live-unit ceiling (64 around V).
    const liveCeiling = this.GetLiveUnitCeiling();
    this.EnforceGlobalUnitBudget(game, liveCeiling);

    // S6: If the plugin-spawner stress test is running, resolve/move its units and
    // issue the next batch of 8 per tick until 96 are requested.
    if this.m_stubStressActive {
      this.TickStubStress(game);
      this.ScheduleNextTick();
      return;
    }

    // 4. Staggered batch spawn across streamed nodes (nearest first, up to 4 per tick total).
    let batchBudget = 4;
    for sn in this.m_streamedNodes {
      if batchBudget <= 0 {
        break;
      }
      if IsDefined(sn)
        && (sn.m_nextSlotToSpawn
          < sn.m_plannedSlotCount
          || ArraySize(sn.m_retrySlots) > 0) {
        const spawnedNow = this.SpawnNextBatch(game, sn, batchBudget, liveCeiling);
        batchBudget -= spawnedNow;
      }
    }

    // 5. C3 + C7 + C8 + C11: Tick fall checks, workspot checks, patrols, boss deaths, and summaries.
    for sn in this.m_streamedNodes {
      if IsDefined(sn) {
        this.TickStreamedNode(game, sn, pPos);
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
      let cb = new NeonAscendancy_GarrisonTickCallback();
      cb.m_system = this;
      ds.DelayCallback(cb, 2.0, false);
      this.m_tickerRunning = true;
    }
  }

  private final func BeginStreamNode(nodeId: Int32) -> Void {
    this.ApplySpecialTechGarrisonRoboticsFloor(nodeId);
    const slotCount = NcGarrisonBuildPlan(nodeId);
    if slotCount <= 0 {
      return;
    }
    let sn = new NeonAscendancy_StreamedNode();
    sn.m_nodeId = nodeId;
    sn.m_code = NcGarrisonGetNodeCode(nodeId);
    sn.m_factionId = NcGarrisonGetNodeFactionId(nodeId);
    sn.m_areaPos = Vector4(
      NcGarrisonGetNodeAreaX(nodeId),
      NcGarrisonGetNodeAreaY(nodeId),
      NcGarrisonGetNodeAreaZ(nodeId),
      1.0
    );
    sn.m_areaRadius = NcGarrisonGetNodeAreaRadius(nodeId);
    sn.m_plannedSlotCount = slotCount;
    sn.m_nextSlotToSpawn = 0;
    sn.m_spawnDoneAgeTicks = -1;
    ArrayPush(this.m_streamedNodes, sn);

    NcLogInfo(
      s"Garrison.StreamIn: node=\(sn.m_code) faction=\(sn.m_factionId) planned=\(slotCount) streamed=\(ArraySize(this.m_streamedNodes))"
    );
    const game = this.GetGameInstance();
    if GameInstance.IsValid(game) {
      this.SpawnNextBatch(game, sn, 4, this.GetLiveUnitCeiling());
    }
  }

  private final func SpawnNextBatch(
    game: GameInstance,
    sn: ref<NeonAscendancy_StreamedNode>,
    batchSize: Int32,
    globalCap: Int32
  ) -> Int32 {
    let spawn = GameInstance.GetPreventionSpawnSystem(game);
    if !IsDefined(spawn) && !this.UsePluginSpawner() {
      return 0;
    }
    let issued = 0;

    // Pass A (C11): Process any due retry slots first.
    let ri = 0;
    while issued < batchSize && ri < ArraySize(sn.m_retrySlots) {
      if sn.m_retryWaitTicks[ri] > 0 {
        ri += 1;
        continue;
      }
      if !this.HasEngineSpawnHeadroom(game, spawn, sn.m_nodeId, globalCap) {
        break;
      }
      const retrySlot = sn.m_retrySlots[ri];
      const retryAttempt = sn.m_retryAttempts[ri];
      ArrayErase(sn.m_retrySlots, ri);
      ArrayErase(sn.m_retryAttempts, ri);
      ArrayErase(sn.m_retryWaitTicks, ri);
      if this.TryIssueSlotSpawn(game, spawn, sn, retrySlot, retryAttempt) {
        issued += 1;
      }
    }

    // Pass B: Issue fresh planned slots.
    while issued < batchSize && sn.m_nextSlotToSpawn < sn.m_plannedSlotCount {
      if !this.HasEngineSpawnHeadroom(game, spawn, sn.m_nodeId, globalCap) {
        break;
      }
      const slotIdx = sn.m_nextSlotToSpawn;
      sn.m_nextSlotToSpawn += 1;

      // C4: Check if a previous deferred-despawn entity for (nodeId, slotIdx) still exists.
      const retIdx = this.FindRetiringUnitIndex(sn.m_nodeId, slotIdx);
      if retIdx >= 0 {
        let ret = this.m_retiringUnits[retIdx];
        let retObj = GameInstance.FindEntityByID(game, ret.m_entityId);
        if IsDefined(retObj) {
          let retPuppet = retObj as ScriptedPuppet;
          const retDead = IsDefined(retPuppet) && retPuppet.IsDead();
          if !retDead && ret.m_factionId == sn.m_factionId && IsDefined(ret.m_unit) {
            ArrayErase(this.m_retiringUnits, retIdx);
            this.RegisterLiveUnit(game, sn, slotIdx, ret.m_unit);
            issued += 1;
            continue;
          }
          if retDead {
            // L25.2: a dead unit is never reclaimed or revived by a restream.
            this.RequestDespawnUnit(game, spawn, ret.m_entityId);
            ArrayErase(this.m_retiringUnits, retIdx);
          } else {
            // Different faction and old entity has not despawned off-screen yet: defer slot.
            sn.m_nextSlotToSpawn -= 1;
            break;
          }
        } else {
          this.DropRetiringUnit(game, spawn, retIdx);
        }
      }

      if this.TryIssueSlotSpawn(game, spawn, sn, slotIdx, 1) {
        issued += 1;
      }
    }
    return issued;
  }

  // C12 + C13 (L21): Checks our single unified live-unit ceiling (64 around V) against
  // both tracked garrison units and PreventionSpawnSystem's native unit count.
  private final func HasEngineSpawnHeadroom(
    game: GameInstance,
    spawn: ref<PreventionSpawnSystem>,
    protectNodeId: Int32,
    globalCap: Int32
  ) -> Bool {
    if this.CountTotalLiveAndPending() >= globalCap {
      if !this.ShedOneFurthestUnit(game, protectNodeId) {
        return false;
      }
    }
    // The prevention fallback also has its own engine pool. The plugin spawner
    // has no script-visible engine count, so the tracked total above is the gate.
    if !this.UsePluginSpawner() {
      const engineUnits = spawn.GetNumberOfSpawnedPreventionUnits() + ArraySize(this.m_pendingSpawns);
      if engineUnits >= globalCap {
        if !this.ShedOneFurthestUnit(game, protectNodeId) {
          return false;
        }
      }
    }
    return true;
  }

  private final func TryIssueSlotSpawn(
    game: GameInstance,
    spawn: ref<PreventionSpawnSystem>,
    sn: ref<NeonAscendancy_StreamedNode>,
    slotIdx: Int32,
    attempt: Int32
  ) -> Bool {
    const recStr = NcGarrisonGetSlotRecordId(sn.m_nodeId, slotIdx);
    if StrLen(recStr) == 0 {
      return false;
    }
    const x = NcGarrisonGetSlotX(sn.m_nodeId, slotIdx);
    const y = NcGarrisonGetSlotY(sn.m_nodeId, slotIdx);
    const z = NcGarrisonGetSlotZ(sn.m_nodeId, slotIdx);
    let pending = new NeonAscendancy_PendingSpawn();
    pending.m_nodeId = sn.m_nodeId;
    pending.m_slotIndex = slotIdx;
    pending.m_attempt = attempt;
    if this.UsePluginSpawner() {
      // The plugin spawner creates the entity synchronously but not the object:
      // TickPendingPluginSpawns polls FindEntityByID until it resolves.
      const eid = NcSpawnCharacter(recStr, x, y, z, 0.0);
      if !EntityID.IsDefined(eid) {
        this
          .HandleSlotSpawnFailure(game, sn, slotIdx, attempt, recStr, NcSpawnedCharacterCount());
        return true;
      }
      pending.m_entityId = eid;
      pending.m_isPlugin = true;
      ArrayPush(this.m_pendingSpawns, pending);
      return true;
    }
    if !IsDefined(spawn) {
      return false;
    }
    let transform: WorldTransform;
    WorldTransform.SetPosition(transform, Vector4(x, y, z, 1.0));
    pending.m_reqId = spawn.RequestUnitSpawn(TDBID.Create(recStr), transform);
    pending.m_isPlugin = false;
    ArrayPush(this.m_pendingSpawns, pending);
    return true;
  }

  // S7: common slot-failure path for both spawners (Garrison.SpawnFail + retry
  // queue). A slot that never resolves in ~10 s lands here too.
  private final func HandleSlotSpawnFailure(
    game: GameInstance,
    sn: ref<NeonAscendancy_StreamedNode>,
    slotIdx: Int32,
    attempt: Int32,
    recStr: String,
    prevUnits: Int32
  ) -> Void {
    let spawn = GameInstance.GetPreventionSpawnSystem(game);
    const sx = NcGarrisonGetSlotX(sn.m_nodeId, slotIdx);
    const sy = NcGarrisonGetSlotY(sn.m_nodeId, slotIdx);
    const sz = NcGarrisonGetSlotZ(sn.m_nodeId, slotIdx);
    const freeArea = IsDefined(spawn) ? spawn.IsPointInPreventionFreeArea(Vector4(sx, sy, sz, 1.0)) : false;
    NcLogInfo(
      s"Garrison.SpawnFail: node=\(sn.m_code) slot=\(slotIdx) rec=\(recStr) attempt=\(attempt)/5 prevUnits=\(prevUnits) freeArea=\(freeArea)"
    );
    // C11: Re-queue transient post-teleport / pool-drain failures with 4 s backoff.
    if attempt < 5 {
      ArrayPush(sn.m_retrySlots, slotIdx);
      ArrayPush(sn.m_retryAttempts, attempt + 1);
      ArrayPush(sn.m_retryWaitTicks, 2);
    } else {
      sn.m_failedSpawns += 1;
    }
  }

  private final func OnNeonAscendancy_GarrisonSpawnResult(req: ref<NeonAscendancy_GarrisonSpawnResult>) -> Void {
    const idx = this.FindPendingRequestIndex(req.result.requestID);
    if idx < 0 {
      return;
    }
    const nodeId = this.m_pendingSpawns[idx].m_nodeId;
    const slotIdx = this.m_pendingSpawns[idx].m_slotIndex;
    const attempt = this.m_pendingSpawns[idx].m_attempt;
    ArrayErase(this.m_pendingSpawns, idx);

    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }

    const snIdx = this.FindStreamedNodeIndex(nodeId);
    if snIdx < 0 || !req.result.success {
      let spawn = GameInstance.GetPreventionSpawnSystem(game);
      if snIdx >= 0 && !req.result.success {
        let snFail = this.m_streamedNodes[snIdx];
        const recStr = NcGarrisonGetSlotRecordId(nodeId, slotIdx);
        const prevUnits = IsDefined(spawn) ? spawn.GetNumberOfSpawnedPreventionUnits() : -1;
        this
          .HandleSlotSpawnFailure(game, snFail, slotIdx, attempt, recStr, prevUnits);
      }
      for obj in req.result.spawnedObjects {
        if IsDefined(obj) {
          this.RequestDespawnUnit(game, spawn, obj.GetEntityID());
        }
      }
      return;
    }

    let sn = this.m_streamedNodes[snIdx];
    for obj in req.result.spawnedObjects {
      if IsDefined(obj) {
        this.RegisterLiveUnit(game, sn, slotIdx, obj);
      }
    }
  }

  // S7: plugin-spawner resolution. Poll each in-flight entity id every tick; an
  // id that has not resolved in ~10 s (5 x 2 s) is a failed spawn and goes
  // through the same retry queue the prevention callback uses.
  private final func TickPendingPluginSpawns(game: GameInstance) -> Void {
    if !this.UsePluginSpawner() {
      return;
    }
    let i = ArraySize(this.m_pendingSpawns) - 1;
    while i >= 0 {
      let p = this.m_pendingSpawns[i];
      if !IsDefined(p) || !p.m_isPlugin {
        i -= 1;
        continue;
      }
      const snIdx = this.FindStreamedNodeIndex(p.m_nodeId);
      if snIdx < 0 {
        // Node streamed out while the request was in flight.
        ArrayErase(this.m_pendingSpawns, i);
        if EntityID.IsDefined(p.m_entityId) {
          NcDespawnCharacter(p.m_entityId);
        }
        i -= 1;
        continue;
      }
      let obj = GameInstance.FindEntityByID(game, p.m_entityId) as GameObject;
      if IsDefined(obj) {
        ArrayErase(this.m_pendingSpawns, i);
        this
          .RegisterLiveUnit(game, this.m_streamedNodes[snIdx], p.m_slotIndex, obj);
        i -= 1;
        continue;
      }
      p.m_ageTicks += 1;
      if p.m_ageTicks >= 5 {
        ArrayErase(this.m_pendingSpawns, i);
        const recStr = NcGarrisonGetSlotRecordId(p.m_nodeId, p.m_slotIndex);
        this
          .HandleSlotSpawnFailure(
            game,
            this.m_streamedNodes[snIdx],
            p.m_slotIndex,
            p.m_attempt,
            recStr,
            NcSpawnedCharacterCount()
          );
        // Drop the request so a late stub completion cannot pop in later.
        if EntityID.IsDefined(p.m_entityId) {
          NcDespawnCharacter(p.m_entityId);
        }
      }
      i -= 1;
    }
  }

  private final func RegisterLiveUnit(
    game: GameInstance,
    sn: ref<NeonAscendancy_StreamedNode>,
    slotIdx: Int32,
    obj: ref<GameObject>
  ) -> Void {
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    let stats = GameInstance.GetStatsSystem(game);
    const powerLevel = NcGarrisonGetSlotPowerLevel(sn.m_nodeId, slotIdx);
    const assignment = NcGarrisonGetSlotAssignment(sn.m_nodeId, slotIdx);
    const isBoss = NcGarrisonGetSlotIsBoss(sn.m_nodeId, slotIdx);
    const isOffDuty = NcGarrisonGetSlotIsOffDuty(sn.m_nodeId, slotIdx);
    const spotRef = NcGarrisonGetSlotSpotRef(sn.m_nodeId, slotIdx);
    const patrolCount = NcGarrisonGetSlotPatrolCount(sn.m_nodeId, slotIdx);
    const routeId = NcGarrisonGetSlotPatrolRouteId(sn.m_nodeId, slotIdx);
    const pingPong = NcGarrisonGetSlotPatrolPingPong(sn.m_nodeId, slotIdx);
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
    let aa = obj.GetAttitudeAgent();
    if IsDefined(player) && IsDefined(aa) {
      let paa = player.GetAttitudeAgent();
      if IsDefined(paa) {
        aa.SetAttitudeTowards(paa, EAIAttitude.AIA_Neutral);
      }
    }

    // 2b. S15 / L30.4: a defender that spawns after a raid started is hostile to
    // every attacker and follows V's side, exactly like the units present when
    // the slice began. AssaultSystem owns the rule.
    if NcAssaultIsActive() && NcAssaultGetTargetNodeId() == sn.m_nodeId {
      let assaultSys = GameInstance
        .GetScriptableSystemsContainer(game)
        .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
      if IsDefined(assaultSys) {
        assaultSys.ApplyRaidAttitudeToDefender(obj);
      }
    }

    // 3. C9: Once the first unit spawns, align nearby SensorDevice turrets & cameras
    //    to this controlling faction's exact AttitudeGroup so they never fire on us.
    if !sn.m_devicesAligned && IsDefined(aa) {
      const ctrlGroup = aa.GetAttitudeGroup();
      if IsNameValid(ctrlGroup) {
        this.RealignNodeSecurityDevices(game, sn, obj, ctrlGroup, player);
        sn.m_devicesAligned = true;
      }
    }

    // 4. Register entity in C++ core for O(1) scanner boss name + death tracking.
    NcGarrisonBindEntity(entityHash, sn.m_nodeId, slotIdx);

    let u = new NeonAscendancy_GarrisonUnit();
    u.m_nodeId = sn.m_nodeId;
    u.m_slotIndex = slotIdx;
    u.m_entityId = eid;
    u.m_unit = obj;
    u.m_assignment = assignment;
    u.m_isBoss = isBoss;
    u.m_isOffDuty = isOffDuty;
    u.m_spotRef = spotRef;
    u.m_spawnPos = Vector4(
      NcGarrisonGetSlotX(sn.m_nodeId, slotIdx),
      NcGarrisonGetSlotY(sn.m_nodeId, slotIdx),
      NcGarrisonGetSlotZ(sn.m_nodeId, slotIdx),
      1.0
    );
    u.m_patrolRouteId = routeId;
    u.m_patrolPingPong = pingPong;
    u.m_patrolDir = 1;
    u.m_patrolCount = patrolCount;
    u.m_patrolIdx = (patrolCount >= 2 ? 1 : 0);
    u.m_patrolStallTicks = 0;
    u.m_patrolLastPos = u.m_spawnPos;
    u.m_patrolNoMoveTicks = 0;
    u.m_powerLevel = powerLevel;
    u.m_raidDownCounted = false;
    ArrayPush(sn.m_units, u);

    // 5. C8 + C11/L18: Put any boss or post unit (on-duty OR off-duty) into its
    //    vanilla workspot when spot_ref is present (unless the node is actively
    //    under assault, in which case step them clear of sit-furniture props);
    //    otherwise start patrol loops.
    const nodeUnderAssault = NcAssaultIsActive() && NcAssaultGetTargetNodeId() == sn.m_nodeId;
    if !nodeUnderAssault && (isBoss || assignment == 1) && StrLen(spotRef) > 0 {
      u.m_workspotAttempts = 1;
      u.m_workspotRetryWait = 2;
      this.SendUseWorkspotCommand(obj, spotRef, sn.m_nodeId, true);
    } else if nodeUnderAssault && (isBoss || assignment == 1) && StrLen(spotRef) > 0 {
      const areaGoal = Vector4(
        NcGarrisonGetNodeAreaX(sn.m_nodeId),
        NcGarrisonGetNodeAreaY(sn.m_nodeId),
        NcGarrisonGetNodeAreaZ(sn.m_nodeId),
        1.0
      );
      NeonAscendancy_SquadNav.ClearFurnitureClip(game, obj, areaGoal, true);
    } else if assignment == 2 && patrolCount >= 2 {
      this.SendMoveToPatrolPoint(u, obj);
    }
  }

  private final func TickStreamedNode(game: GameInstance, sn: ref<NeonAscendancy_StreamedNode>, playerPos: Vector4) -> Void {
    sn.m_streamAgeTicks += 1;
    let wsSys = GameInstance.GetWorkspotSystem(game);

    for u in sn.m_units {
      if !IsDefined(u) {
        continue;
      }
      if !IsDefined(u.m_unit) {
        if this.m_qcRaidPhase
          == 2
          && sn.m_nodeId == this.m_qcRaidNodeId
          && u.m_raidSeenAlive
          && !u.m_raidDownCounted {
          u.m_raidDownCounted = true;
          this.m_qcRaidDefenderDowns += 1;
        }
        continue;
      }
      u.m_spawnAgeTicks += 1;
      let obj = u.m_unit;
      let puppet = obj as ScriptedPuppet;
      if this.m_qcRaidPhase
        == 2
        && sn.m_nodeId == this.m_qcRaidNodeId
        && IsDefined(puppet)
        && !puppet.IsDead()
        && !puppet.IsIncapacitated() {
        u.m_raidSeenAlive = true;
      }

      // C8: Report lore/named boss death once to PersonLedger.
      if u.m_isBoss && !u.m_bossDeathReported && IsDefined(puppet) && puppet.IsDead() {
        u.m_bossDeathReported = true;
        NcGarrisonNotifyBossDied(sn.m_nodeId);
      }

      // S15 raid QC: a defender downed during the live window is a hit taken by
      // the defenders' side (the qc status reports both sides' downs).
      if this.m_qcRaidPhase
        == 2
        && sn.m_nodeId == this.m_qcRaidNodeId
        && !u.m_raidDownCounted
        && IsDefined(puppet)
        && (puppet.IsDead() || puppet.IsIncapacitated()) {
        u.m_raidDownCounted = true;
        this.m_qcRaidDefenderDowns += 1;
      }

      // C3: 10 s fall detection (5 x 2 s ticks): z dropped > 4 m below post.
      if !u.m_fellCounted && u.m_spawnAgeTicks <= 5 {
        const curPos = obj.GetWorldPosition();
        if curPos.Z < u.m_spawnPos.Z - 4.0 {
          u.m_fellCounted = true;
          sn.m_fellCount += 1;
        }
      }

      // C11/L18: Retry workspot seating every 2 ticks (4 s) up to 4 attempts while the
      // unit is not seated, not in combat, and the node is not under active assault;
      // log once on give-up for diagnostics.
      const nodeUnderAssault = NcAssaultIsActive() && NcAssaultGetTargetNodeId() == sn.m_nodeId;
      if !nodeUnderAssault
        && StrLen(u.m_spotRef) > 0
        && (u.m_isBoss || u.m_assignment == 1)
        && IsDefined(puppet)
        && !puppet.IsDead()
        && !Equals(puppet.GetHighLevelStateFromBlackboard(), gamedataNPCHighLevelState.Combat) {
        if IsDefined(wsSys) && wsSys.IsActorInWorkspot(obj) {
          u.m_workspotAttempts = 4;
        } else if u.m_workspotAttempts < 4 {
          if u.m_workspotRetryWait > 0 {
            u.m_workspotRetryWait -= 1;
          } else {
            u.m_workspotAttempts += 1;
            u.m_workspotRetryWait = 2;
            this.SendUseWorkspotCommand(obj, u.m_spotRef, sn.m_nodeId, true);
          }
        } else if !u.m_workspotFailLogged && u.m_spawnAgeTicks >= 10 {
          u.m_workspotFailLogged = true;
          NcLogInfo(
            s"Garrison.WorkspotFail: node=\(sn.m_code) reason=not_seated spotRef=\(u.m_spotRef)"
          );
        }
      }

      // C3 + C7: Patrol loop / pingpong progression & 30 s stuck detection (15 x 2 s ticks).
      if u.m_assignment != 2 || u.m_patrolCount < 2 {
        continue;
      }
      if !IsDefined(puppet)
        || puppet.IsDead()
        || Equals(puppet.GetHighLevelStateFromBlackboard(), gamedataNPCHighLevelState.Combat) {
        continue;
      }
      const curPos = obj.GetWorldPosition();
      const tx = NcGarrisonGetSlotPatrolX(sn.m_nodeId, u.m_slotIndex, u.m_patrolIdx);
      const ty = NcGarrisonGetSlotPatrolY(sn.m_nodeId, u.m_slotIndex, u.m_patrolIdx);
      const tz = NcGarrisonGetSlotPatrolZ(sn.m_nodeId, u.m_slotIndex, u.m_patrolIdx);
      const dist = Vector4.Distance(curPos, Vector4(tx, ty, tz, 1.0));
      u.m_patrolStallTicks += 1;

      if Vector4.Distance2D(curPos, u.m_patrolLastPos) >= 0.4 {
        u.m_patrolLastPos = curPos;
        u.m_patrolNoMoveTicks = 0;
      } else {
        u.m_patrolNoMoveTicks += 1;
      }

      // Recover dropped spawn-frame MoveTo command once AI controller is warm (2 s).
      if u.m_spawnAgeTicks == 1 && Vector4.Distance2D(curPos, u.m_spawnPos) < 0.5 {
        this.SendMoveToPatrolPoint(u, obj);
      }

      // A waypoint the puppet cannot reach (a bad vanilla spline end wedged in
      // geometry, a crowd/patrol collision) must not freeze the guard: after 6 s
      // of no progress, treat the current point as patrolled and walk to the next
      // one instead of re-issuing the same unreachable point forever.
      const noProgress = u.m_patrolNoMoveTicks >= 3;
      const reached = dist <= 1.6 || noProgress;
      const stalled = u.m_patrolStallTicks >= 15;
      if stalled && !u.m_stuckCounted {
        u.m_stuckCounted = true;
        sn.m_stuckCount += 1;
        if StrLen(u.m_patrolRouteId)
          > 0
          && !ArrayContains(sn.m_stuckRoutes, u.m_patrolRouteId) {
          ArrayPush(sn.m_stuckRoutes, u.m_patrolRouteId);
        }
      }
      if reached || stalled {
        if u.m_patrolPingPong {
          let nextIdx = u.m_patrolIdx + u.m_patrolDir;
          if nextIdx >= u.m_patrolCount {
            u.m_patrolDir = -1;
            nextIdx = u.m_patrolCount - 2;
          } else if nextIdx < 0 {
            u.m_patrolDir = 1;
            nextIdx = 1;
          }
          u.m_patrolIdx = Clamp(nextIdx, 0, u.m_patrolCount - 1);
        } else {
          u.m_patrolIdx = (u.m_patrolIdx + 1) % u.m_patrolCount;
        }
        u.m_patrolStallTicks = 0;
        u.m_patrolNoMoveTicks = 0;
        this.SendMoveToPatrolPoint(u, obj);
      }
    }

    // C3 + C11: Emit stream-in sweep summary once spawning + retries + 30 s patrol checks settle
    // (min 16 ticks = 32 s, max 26 ticks = 52 s if retries are still draining).
    const doneSpawning = sn.m_nextSlotToSpawn
      >= sn.m_plannedSlotCount
      && ArraySize(sn.m_retrySlots) == 0
      && !this.HasPendingRequestsForNode(sn.m_nodeId);
    if doneSpawning && sn.m_spawnDoneAgeTicks < 0 {
      sn.m_spawnDoneAgeTicks = sn.m_streamAgeTicks;
    }
    // S7/S8: give the last spawn batch a couple of ticks to resolve and seat
    // before sampling workspots (a same-tick sample counted fresh units that had
    // not entered a seat yet, the kab_102 7/11 false failure).
    const spawnSettled = sn.m_spawnDoneAgeTicks
      >= 0
      && sn.m_streamAgeTicks - sn.m_spawnDoneAgeTicks >= 2;
    if !sn.m_streamInSummaryLogged
      && (sn.m_streamAgeTicks >= 16 && spawnSettled || sn.m_streamAgeTicks >= 26) {
      sn.m_streamInSummaryLogged = true;
      this.LogSweepSummary(sn, "StreamIn");
    }
  }

  private final func LogSweepSummary(sn: ref<NeonAscendancy_StreamedNode>, phase: String) -> Void {
    let routesCsv = "";
    let i = 0;
    while i < ArraySize(sn.m_stuckRoutes) {
      if i > 0 {
        routesCsv += ",";
      }
      routesCsv += sn.m_stuckRoutes[i];
      i += 1;
    }
    if StrLen(routesCsv) == 0 {
      routesCsv = "none";
    }
    if Equals(phase, "StreamOut") {
      NcLogInfo(
        s"Garrison: node=\(sn.m_code) event=\(phase) spawned=\(ArraySize(sn.m_units))/\(sn.m_plannedSlotCount) failed=\(sn.m_failedSpawns) fell=\(sn.m_fellCount) stuck=\(sn.m_stuckCount) stuck_routes=\(routesCsv)"
      );
      return;
    }
    const game = this.GetGameInstance();
    let wsSys: wref<WorkspotGameSystem>;
    if GameInstance.IsValid(game) {
      wsSys = GameInstance.GetWorkspotSystem(game);
    }
    let wsAssigned = 0;
    let wsActive = 0;
    for u in sn.m_units {
      // S8: only count units old enough to have entered a seat. Freshly spawned
      // units (the last batch) would otherwise make the settled line read short.
      if IsDefined(u) && StrLen(u.m_spotRef) > 0 && u.m_spawnAgeTicks >= 4 {
        let puppet = u.m_unit as ScriptedPuppet;
        if IsDefined(puppet) && puppet.IsDead() {
          continue;
        }
        wsAssigned += 1;
        if IsDefined(wsSys)
          && IsDefined(u.m_unit)
          && wsSys.IsActorInWorkspot(u.m_unit) {
          wsActive += 1;
        }
      }
    }
    NcLogInfo(
      s"Garrison: node=\(sn.m_code) event=\(phase) spawned=\(ArraySize(sn.m_units))/\(sn.m_plannedSlotCount) failed=\(sn.m_failedSpawns) fell=\(sn.m_fellCount) stuck=\(sn.m_stuckCount) stuck_routes=\(routesCsv) workspots=\(wsActive)/\(wsAssigned)"
    );
  }

  // C9: Re-align nearby turrets & surveillance cameras to the controlling faction's AttitudeGroup.
  private final func RealignNodeSecurityDevices(
    game: GameInstance,
    sn: ref<NeonAscendancy_StreamedNode>,
    refObj: ref<GameObject>,
    ctrlGroup: CName,
    player: wref<GameObject>
  ) -> Void {
    let ts = GameInstance.GetTargetingSystem(game);
    if !IsDefined(ts) {
      return;
    }
    let tsq = TSQ_ALL();
    tsq.maxDistance = sn.m_areaRadius + 20.0;
    tsq.filterObjectByDistance = true;
    let parts: array<TS_TargetPartInfo>;
    ts.GetTargetParts(refObj, tsq, parts);

    let aligned = 0;
    let seen: array<EntityID>;
    for part in parts {
      let comp = TS_TargetPartInfo.GetComponent(part);
      if !IsDefined(comp) {
        continue;
      }
      let sensor = comp.GetEntity() as SensorDevice;
      if !IsDefined(sensor) {
        continue;
      }
      const seid = sensor.GetEntityID();
      if ArrayContains(seen, seid) {
        continue;
      }
      ArrayPush(seen, seid);
      if Vector4.Distance(sensor.GetWorldPosition(), sn.m_areaPos)
        > sn.m_areaRadius + 20.0 {
        continue;
      }
      let saa = sensor.GetAttitudeAgent();
      if IsDefined(saa) {
        saa.SetAttitudeGroup(ctrlGroup);
        if IsDefined(player) {
          let paa = player.GetAttitudeAgent();
          if IsDefined(paa) {
            saa.SetAttitudeTowards(paa, EAIAttitude.AIA_Neutral);
          }
        }
        aligned += 1;
      }
    }
    if aligned > 0 {
      NcLogInfo(
        s"Garrison.DevicesAligned: node=\(sn.m_code) sensors=\(aligned) group=\(NameToString(ctrlGroup))"
      );
    }
  }

  private final func SendUseWorkspotCommand(obj: ref<GameObject>, spotRef: String, nodeId: Int32, snapDirectly: Bool) -> Bool {
    let puppet = obj as ScriptedPuppet;
    if !IsDefined(puppet) {
      return false;
    }
    let ai = puppet.GetAIControllerComponent();
    if !IsDefined(ai) {
      return false;
    }
    const workspotNr = NcNodeRefFromHash(NcHashNodeRefPath(spotRef));
    const resolved = ResolveNodeRef(workspotNr, Cast<GlobalNodeRef>(GlobalNodeID.GetRoot()));
    if !GlobalNodeRef.IsDefined(resolved) {
      NcLogInfo(s"Garrison.WorkspotFail: node=\(nodeId) unresolved spotRef=\(spotRef)");
      return false;
    }
    let cmd = new AIUseWorkspotCommand();
    cmd.workspotNode = workspotNr;
    cmd.moveToWorkspot = !snapDirectly;
    cmd.jumpToEntry = true;
    cmd.movementType = moveMovementType.Walk;
    cmd.continueInCombat = false;
    ai.SendCommand(cmd);
    return true;
  }

  private final func SendMoveToPatrolPoint(u: ref<NeonAscendancy_GarrisonUnit>, obj: ref<GameObject>) -> Void {
    let puppet = obj as ScriptedPuppet;
    if !IsDefined(puppet) {
      return;
    }
    let ai = puppet.GetAIControllerComponent();
    if !IsDefined(ai) {
      return;
    }
    // S7: the real patrol freeze. A new AIMoveToCommand sent while the previous
    // one is still executing is dropped by the AI controller, so the guard stays
    // at the last waypoint forever (the lch_01 / lch_06 "0/1 moved" cases).
    // Cancel only a command that is still Enqueued/Executing: cancelling one
    // that already succeeded races the new command (S5) and freezes the guard.
    if IsDefined(u.m_lastPatrolCmd) {
      let state = ai.GetCommandState(u.m_lastPatrolCmd);
      if Equals(state, AICommandState.Executing)
        || Equals(state, AICommandState.Enqueued) {
        ai.CancelCommand(u.m_lastPatrolCmd);
      }
    }
    u.m_lastPatrolCmd = null;
    const tx = NcGarrisonGetSlotPatrolX(u.m_nodeId, u.m_slotIndex, u.m_patrolIdx);
    const ty = NcGarrisonGetSlotPatrolY(u.m_nodeId, u.m_slotIndex, u.m_patrolIdx);
    const tz = NcGarrisonGetSlotPatrolZ(u.m_nodeId, u.m_slotIndex, u.m_patrolIdx);
    let wp: WorldPosition;
    WorldPosition.SetVector4(wp, Vector4(tx, ty, tz, 1.0));
    let spec: AIPositionSpec;
    AIPositionSpec.SetWorldPosition(spec, wp);
    let cmd = new AIMoveToCommand();
    cmd.movementTarget = spec;
    cmd.movementType = moveMovementType.Walk;
    cmd.ignoreNavigation = false;
    cmd.finishWhenDestinationReached = true;
    cmd.desiredDistanceFromTarget = 0.8;
    u.m_lastPatrolCmd = cmd;
    ai.SendCommand(cmd);
  }

  // S7: the final despawn call for a unit, per spawner (C4 keeps the deferred,
  // off-screen removal; this is the line that actually removes the entity).
  private final func RequestDespawnUnit(game: GameInstance, spawn: wref<PreventionSpawnSystem>, eid: EntityID) -> Void {
    if !EntityID.IsDefined(eid) {
      return;
    }
    if this.UsePluginSpawner() {
      NcDespawnCharacter(eid);
    } else if IsDefined(spawn) {
      spawn.RequestDespawn(eid);
    }
  }

  // Lead fix (sweep 0c21df4): drop a retiring record only after its entity's
  // despawn has been requested. On the plugin path FindEntityByID goes null as
  // soon as the population system streams the object out, but the entity stays
  // registered: dropping the record without NcDespawnCharacter leaked it, and
  // the engine re-created it on the next visit as an untracked duplicate.
  private final func DropRetiringUnit(game: GameInstance, spawn: wref<PreventionSpawnSystem>, idx: Int32) -> Void {
    let r = this.m_retiringUnits[idx];
    if IsDefined(r) && !r.m_despawnRequested {
      this.RequestDespawnUnit(game, spawn, r.m_entityId);
    }
    ArrayErase(this.m_retiringUnits, idx);
  }

  private final func IsUnitOnScreen(game: GameInstance, obj: ref<GameObject>) -> Bool {
    let cam = GameInstance.GetCameraSystem(game);
    return IsDefined(cam) && cam.IsInCameraFrustum(obj, 1.8, 0.6);
  }

  private final func RetireUnit(
    game: GameInstance,
    spawn: wref<PreventionSpawnSystem>,
    factionId: Int32,
    u: ref<NeonAscendancy_GarrisonUnit>
  ) -> Void {
    const hash = Cast<Uint64>(EntityID.GetHash(u.m_entityId));
    NcGarrisonUnbindEntity(hash);
    if !EntityID.IsDefined(u.m_entityId) {
      return;
    }
    let r = new NeonAscendancy_RetiringUnit();
    r.m_nodeId = u.m_nodeId;
    r.m_slotIndex = u.m_slotIndex;
    r.m_factionId = factionId;
    r.m_entityId = u.m_entityId;
    r.m_unit = u.m_unit;
    r.m_despawnRequested = false;
    ArrayPush(this.m_retiringUnits, r);
    // L25.2: a dead unit is removed now, never deferred until off-screen and
    // never reclaimed by a restream.
    let puppet = u.m_unit as ScriptedPuppet;
    if IsDefined(puppet) && puppet.IsDead() {
      this.RequestDespawnUnit(game, spawn, r.m_entityId);
      r.m_despawnRequested = true;
    }
  }

  private final func PruneRetiringUnits(game: GameInstance) -> Void {
    let spawn = GameInstance.GetPreventionSpawnSystem(game);
    let i = ArraySize(this.m_retiringUnits) - 1;
    while i >= 0 {
      let r = this.m_retiringUnits[i];
      let obj = IsDefined(r) ? GameInstance.FindEntityByID(game, r.m_entityId) as GameObject : null;
      if !IsDefined(r) || !IsDefined(obj) {
        this.DropRetiringUnit(game, spawn, i);
      } else if !r.m_despawnRequested {
        // C4: leave it until it is off screen so the removal does not pop in view.
        if this.UsePluginSpawner() {
          if !this.IsUnitOnScreen(game, obj) {
            this.RequestDespawnUnit(game, spawn, r.m_entityId);
            r.m_despawnRequested = true;
          }
        } else {
          this.RequestDespawnUnit(game, spawn, r.m_entityId);
          r.m_despawnRequested = true;
        }
      }
      i -= 1;
    }
  }

  private final func EnforceGlobalUnitBudget(game: GameInstance, globalCap: Int32) -> Void {
    while this.CountTotalLiveAndPending() > globalCap {
      if !this.ShedOneFurthestUnit(game, 0) {
        break;
      }
    }
  }

  // C10 + C13 (L21): Shed one unit from the furthest non-engaged streamed node
  // (patrols first, then non-boss posts; never shed from protectNodeId or active assault target).
  private final func ShedOneFurthestUnit(game: GameInstance, protectNodeId: Int32) -> Bool {
    let spawn = GameInstance.GetPreventionSpawnSystem(game);
    const engagedNodeId = NcAssaultGetTargetNodeId();
    let ni = ArraySize(this.m_streamedNodes) - 1;
    while ni >= 0 {
      let sn = this.m_streamedNodes[ni];
      if !IsDefined(sn)
        || sn.m_nodeId == protectNodeId
        || engagedNodeId > 0 && sn.m_nodeId == engagedNodeId {
        ni -= 1;
        continue;
      }
      // Pass 1: shed patrol units first.
      let ui = ArraySize(sn.m_units) - 1;
      while ui >= 0 {
        let u = sn.m_units[ui];
        if IsDefined(u) && !u.m_isBoss && u.m_assignment == 2 {
          this.RetireUnit(game, spawn, sn.m_factionId, u);
          ArrayErase(sn.m_units, ui);
          return true;
        }
        ui -= 1;
      }
      // Pass 2: shed non-boss static posts next (keep boss).
      ui = ArraySize(sn.m_units) - 1;
      while ui >= 0 {
        let u = sn.m_units[ui];
        if IsDefined(u) && !u.m_isBoss {
          this.RetireUnit(game, spawn, sn.m_factionId, u);
          ArrayErase(sn.m_units, ui);
          return true;
        }
        ui -= 1;
      }
      ni -= 1;
    }
    return false;
  }

  private final func SortStreamedNodesByDistance(pPos: Vector4) -> Void {
    const n = ArraySize(this.m_streamedNodes);
    let i = 1;
    while i < n {
      let key = this.m_streamedNodes[i];
      const keyDist = Vector4.Distance(pPos, key.m_areaPos);
      let j = i - 1;
      while j
        >= 0
        && Vector4.Distance(pPos, this.m_streamedNodes[j].m_areaPos) > keyDist {
        this.m_streamedNodes[j + 1] = this.m_streamedNodes[j];
        j -= 1;
      }
      this.m_streamedNodes[j + 1] = key;
      i += 1;
    }
  }

  private final func CountTotalLiveAndPending() -> Int32 {
    // Retiring units are already leaving and must not count: shedding moves a
    // unit into m_retiringUnits, so counting them would keep the total flat and
    // the budget loop would shed every garrison.
    return this.GetTotalSpawnedCount()
      + ArraySize(this.m_pendingSpawns)
      + this.CountLiveAttackers()
      + this.CountLiveBountyUnits();
  }

  // P-06: NCPD bounty crews spawn through the same plugin spawner and share this budget.
  // They are bound at spawn, so in-flight units count too.
  private final func CountLiveBountyUnits() -> Int32 {
    return NcBountyBoundUnitCount();
  }

  // S14 / L30: attackers spawn through the same plugin spawner and share this
  // one live budget with the defending garrisons (32 + 32 = 64 of 96).
  private final func CountLiveAttackers() -> Int32 {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return 0;
    }
    let assault = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_AssaultSystem") as NeonAscendancy_AssaultSystem;
    return IsDefined(assault) ? assault.GetLiveUnitCount() : 0;
  }

  // S14: the assault asks the same budget before it issues each attacker.
  public final func HasLiveUnitHeadroom() -> Bool {
    return this.CountTotalLiveAndPending() < this.GetLiveUnitCeiling();
  }

  private const final func HasPendingRequestsForNode(nodeId: Int32) -> Bool {
    for p in this.m_pendingSpawns {
      if IsDefined(p) && p.m_nodeId == nodeId {
        return true;
      }
    }
    return false;
  }

  private const final func FindPendingRequestIndex(reqId: Uint32) -> Int32 {
    let i = 0;
    while i < ArraySize(this.m_pendingSpawns) {
      let p = this.m_pendingSpawns[i];
      if IsDefined(p) && !p.m_isPlugin && p.m_reqId == reqId {
        return i;
      }
      i += 1;
    }
    return -1;
  }

  private const final func FindStreamedNodeIndex(nodeId: Int32) -> Int32 {
    let i = 0;
    while i < ArraySize(this.m_streamedNodes) {
      if IsDefined(this.m_streamedNodes[i])
        && this.m_streamedNodes[i].m_nodeId == nodeId {
        return i;
      }
      i += 1;
    }
    return -1;
  }

  // S6: spawn the next batch of plugin-spawner units on a 10x12-style grid
  // BEHIND V (-forward), so they spawn out of the camera frustum
  // and on the flat yard. NcSpawnCharacter takes world position + yaw.
  private final func IssueStubBatch(count: Int32) -> Void {
    if count <= 0 {
      return;
    }
    const target = this.GetStubStressTarget();
    const bx = -this.m_stubForward.X;
    const by = -this.m_stubForward.Y;
    const rx = this.m_stubForward.Y;
    const ry = -this.m_stubForward.X;
    let i = 0;
    while i < count && this.m_stubIssuedCount < target {
      const ord = this.m_stubIssuedCount;
      this.m_stubIssuedCount += 1;
      const col = ord % 12;
      const row = ord / 12;
      const backDist = 10.0 + Cast<Float>(row) * 2.5;
      const lateralDist = (Cast<Float>(col) - 5.5) * 2.5;
      const sx = this.m_stubAnchorPos.X + bx * backDist + rx * lateralDist;
      const sy = this.m_stubAnchorPos.Y + by * backDist + ry * lateralDist;
      const sz = this.m_stubAnchorPos.Z + 0.1;
      const eid = NcSpawnCharacter("Character.NA_Scavengers_GuardRanged_Low", sx, sy, sz, 180.0);
      if EntityID.IsDefined(eid) {
        ArrayPush(this.m_stubEntityIds, eid);
        ArrayPush(this.m_stubResolvedFlags, false);
      } else {
        this.m_stubFailCount += 1;
      }
      i += 1;
    }
    this.m_stubSummary = s"Running: \(this.m_stubIssuedCount)/\(target) resolved=\(this.m_stubResolvedCount)";
  }

  private final func TickStubStress(game: GameInstance) -> Void {
    const target = this.GetStubStressTarget();
    this.m_stubAgeTicks += 1;
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    let i = 0;
    while i < ArraySize(this.m_stubEntityIds) {
      if !this.m_stubResolvedFlags[i] {
        let obj = GameInstance.FindEntityByID(game, this.m_stubEntityIds[i]) as GameObject;
        if IsDefined(obj) {
          this.m_stubResolvedFlags[i] = true;
          this.m_stubResolvedCount += 1;
          let aa = obj.GetAttitudeAgent();
          if IsDefined(player) && IsDefined(aa) {
            let paa = player.GetAttitudeAgent();
            if IsDefined(paa) {
              aa.SetAttitudeTowards(paa, EAIAttitude.AIA_Neutral);
            }
          }
          if this.SendStubMoveCommand(obj, i) {
            this.m_stubMovedCount += 1;
          }
        }
      }
      i += 1;
    }
    if this.m_stubIssuedCount < target {
      this.IssueStubBatch(8);
      return;
    }
    // Done when every requested unit has resolved or failed, or after 60 s (30 x 2 s ticks).
    if this.m_stubResolvedCount
      + this.m_stubFailCount
      >= this.m_stubIssuedCount
      || this.m_stubAgeTicks >= 30 {
      this.FinishStubStress(game);
      return;
    }
    this.m_stubSummary = s"Running: \(this.m_stubIssuedCount)/\(target) resolved=\(this.m_stubResolvedCount)";
  }

  // One AIMoveToCommand a few metres away, fanned per unit so the 96 do not all
  // walk to the same point.
  private final func SendStubMoveCommand(obj: ref<GameObject>, unitIndex: Int32) -> Bool {
    let puppet = obj as ScriptedPuppet;
    if !IsDefined(puppet) {
      return false;
    }
    let ai = puppet.GetAIControllerComponent();
    if !IsDefined(ai) {
      return false;
    }
    const pos = obj.GetWorldPosition();
    const ang = Cast<Float>(unitIndex) * 0.7;
    const tx = pos.X + CosF(ang) * 3.0;
    const ty = pos.Y + SinF(ang) * 3.0;
    let wp: WorldPosition;
    WorldPosition.SetVector4(wp, Vector4(tx, ty, pos.Z, 1.0));
    let spec: AIPositionSpec;
    AIPositionSpec.SetWorldPosition(spec, wp);
    let cmd = new AIMoveToCommand();
    cmd.movementTarget = spec;
    cmd.movementType = moveMovementType.Walk;
    cmd.ignoreNavigation = false;
    cmd.finishWhenDestinationReached = true;
    cmd.desiredDistanceFromTarget = 0.8;
    ai.SendCommand(cmd);
    return true;
  }

  private final func FinishStubStress(game: GameInstance) -> Void {
    const requested = this.m_stubIssuedCount;
    let live = 0;
    for eid in this.m_stubEntityIds {
      if EntityID.IsDefined(eid)
        && IsDefined(GameInstance.FindEntityByID(game, eid)) {
        live += 1;
      }
    }
    this.m_stubSummary = s"Done: requested=\(requested) live=\(live) resolved=\(this.m_stubResolvedCount) moved=\(this.m_stubMovedCount) failed=\(this.m_stubFailCount)";
    const nativeCreated = NcSpawnedCharacterCount();
    const nativeFailed = NcSpawnCharacterFailureCount();
    NcLogInfo(
      s"Garrison.StubStress: done requested=\(requested) live=\(live) resolved=\(this.m_stubResolvedCount) moved=\(this.m_stubMovedCount) failed=\(this.m_stubFailCount) nativeCreated=\(nativeCreated) nativeFailed=\(nativeFailed)"
    );
    this.StopStubSpawnStressTest();
  }

  // S7 / L25.2 QC: kill one live non-boss garrison unit (or the boss if it is the
  // only live one), then force a restream so the same entity id must stay dead.
  // Polled through GetKillTestStatus until the restream has fully spawned.
  // Lead: the kill waits until the node has spawned every slot. The first run
  // killed 4 s after stream-in with 8/16 up, so the count check read nothing.
  public final func RunKillTest(nodeId: Int32) -> Bool {
    if nodeId <= 0 {
      return false;
    }
    this.m_killTestActive = false;
    this.m_killTestArmedNodeId = nodeId;
    this.m_killTestArmTicks = 0;
    this.m_killTestSummary = "Running: waiting for the node to finish spawning";
    this.EnsureTickerRunning();
    return true;
  }

  private final func TickKillTestArm() -> Void {
    const nodeId = this.m_killTestArmedNodeId;
    if nodeId <= 0 {
      return;
    }
    const idx = this.FindStreamedNodeIndex(nodeId);
    if idx >= 0 {
      let sn = this.m_streamedNodes[idx];
      if sn.m_nextSlotToSpawn
        >= sn.m_plannedSlotCount
        && !this.HasPendingRequestsForNode(nodeId)
        && ArraySize(sn.m_retrySlots) == 0 {
        this.m_killTestArmedNodeId = 0;
        this.ExecuteKillTest(nodeId);
        return;
      }
    }
    this.m_killTestArmTicks += 1;
    if this.m_killTestArmTicks >= 30 {
      this.m_killTestArmedNodeId = 0;
      this.m_killTestSummary = "Done: node never finished spawning (60 s)";
      NcLogInfo(
        s"Garrison.KillTest: node=\(nodeId) reason=spawn_incomplete_60s streamed=\(idx >= 0)"
      );
    }
  }

  private final func ExecuteKillTest(nodeId: Int32) -> Bool {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return false;
    }
    const idx = this.FindStreamedNodeIndex(nodeId);
    if idx < 0 {
      this.m_killTestActive = false;
      this.m_killTestSummary = "Done: node not streamed";
      NcLogInfo(s"Garrison.KillTest: node=\(nodeId) reason=node_not_streamed");
      return false;
    }
    let sn = this.m_streamedNodes[idx];
    let target: ref<GameObject>;
    let bossTarget: ref<GameObject>;
    let aliveBefore = 0;
    for u in sn.m_units {
      if !IsDefined(u) || !IsDefined(u.m_unit) {
        continue;
      }
      let puppet = u.m_unit as ScriptedPuppet;
      if !IsDefined(puppet) || puppet.IsDead() {
        continue;
      }
      aliveBefore += 1;
      if u.m_isBoss {
        if !IsDefined(bossTarget) {
          bossTarget = u.m_unit;
        }
      } else if !IsDefined(target) {
        target = u.m_unit;
      }
    }
    if !IsDefined(target) {
      target = bossTarget;
    }
    let npc = target as NPCPuppet;
    if !IsDefined(target) || !IsDefined(npc) {
      this.m_killTestActive = false;
      this.m_killTestSummary = "Done: no live killable unit";
      NcLogInfo(s"Garrison.KillTest: node=\(sn.m_code) reason=no_live_unit");
      return false;
    }
    const eid = target.GetEntityID();
    const hash = Cast<Uint64>(EntityID.GetHash(eid));
    npc.Kill();
    this.m_killTestActive = true;
    this.m_killTestNodeId = nodeId;
    this.m_killTestEntityId = eid;
    this.m_killTestBeforeAlive = aliveBefore - 1;
    this.m_killTestPlanned = sn.m_plannedSlotCount;
    this.m_killTestSummary = s"Running: killed=\(hash) beforeRestream=\(aliveBefore - 1)/\(sn.m_plannedSlotCount)";
    NcLogInfo(
      s"Garrison.KillTest: kill node=\(sn.m_code) id=\(hash) aliveBefore=\(aliveBefore) planned=\(sn.m_plannedSlotCount)"
    );
    this.ForceRestreamNode(nodeId);
    this.EnsureTickerRunning();
    return true;
  }

  public final func GetKillTestStatus() -> String {
    if !this.m_killTestActive {
      if StrLen(this.m_killTestSummary) == 0 {
        return "Idle";
      }
      return this.m_killTestSummary;
    }
    const game = this.GetGameInstance();
    const hash = Cast<Uint64>(EntityID.GetHash(this.m_killTestEntityId));
    let sameAlive = false;
    let afterAlive = 0;
    let code = "";
    let planned = this.m_killTestPlanned;
    let done = false;
    if GameInstance.IsValid(game) {
      let killed = GameInstance.FindEntityByID(game, this.m_killTestEntityId) as GameObject;
      if IsDefined(killed) {
        let killedPuppet = killed as ScriptedPuppet;
        sameAlive = IsDefined(killedPuppet) && !killedPuppet.IsDead();
      }
      const idx = this.FindStreamedNodeIndex(this.m_killTestNodeId);
      if idx >= 0 {
        let sn = this.m_streamedNodes[idx];
        code = sn.m_code;
        planned = sn.m_plannedSlotCount;
        let ui = 0;
        while ui < ArraySize(sn.m_units) {
          let u = sn.m_units[ui];
          if IsDefined(u) && IsDefined(u.m_unit) {
            let puppet = u.m_unit as ScriptedPuppet;
            if IsDefined(puppet) && !puppet.IsDead() {
              afterAlive += 1;
            }
          }
          ui += 1;
        }
        done = sn.m_nextSlotToSpawn
          >= planned
          && !this.HasPendingRequestsForNode(this.m_killTestNodeId);
      }
    }
    if done {
      this.m_killTestActive = false;
      // One lower than the count alive at the kill (stored as that count minus
      // one), not than planned: an earlier step at this node may have killed some.
      const oneLower = afterAlive == this.m_killTestBeforeAlive;
      this.m_killTestSummary = s"Done: stayed_dead=\(!sameAlive) same_id_alive=\(sameAlive) count_one_lower=\(oneLower) beforeRestream=\(this.m_killTestBeforeAlive)/\(planned) after=\(afterAlive)/\(planned)";
      NcLogInfo(
        s"Garrison.KillTest: node=\(code) killed=\(hash) sameIdAlive=\(sameAlive) countOneLower=\(oneLower) beforeRestream=\(this.m_killTestBeforeAlive)/\(planned) afterAlive=\(afterAlive)/\(planned)"
      );
      return this.m_killTestSummary;
    }
    this.m_killTestSummary = s"Running: killed=\(hash) same_id_alive=\(sameAlive) after=\(afterAlive)/\(planned)";
    return this.m_killTestSummary;
  }

  // S7 / L25.2 QC: after the owner saves, loads that save, and presses the
  // button, report what the runtime sees: live plugin entities, each streamed
  // node's spawned count, and any duplicate slot/entity. Logs Garrison.ReloadCheck.
  public final func RunReloadCheck() -> String {
    let dup = 0;
    let dupSlots = "";
    let nodesCsv = "";
    let tracked = 0;
    let seenIds: array<Uint64>;
    let seenSlots: array<Int32>;
    for sn in this.m_streamedNodes {
      if !IsDefined(sn) {
        continue;
      }
      if StrLen(nodesCsv) > 0 {
        nodesCsv += ",";
      }
      nodesCsv
        += s"\(sn.m_code):\(ArraySize(sn.m_units))/\(sn.m_plannedSlotCount)";
      ArrayClear(seenSlots);
      for u in sn.m_units {
        if !IsDefined(u) {
          continue;
        }
        tracked += 1;
        if ArrayContains(seenSlots, u.m_slotIndex) {
          dup += 1;
          if StrLen(dupSlots) < 160 {
            dupSlots += s"\(sn.m_code):\(u.m_slotIndex) ";
          }
        } else {
          ArrayPush(seenSlots, u.m_slotIndex);
        }
        const entityHash = Cast<Uint64>(EntityID.GetHash(u.m_entityId));
        if entityHash != 0ul {
          if ArrayContains(seenIds, entityHash) {
            dup += 1;
          } else {
            ArrayPush(seenIds, entityHash);
          }
        }
      }
    }
    const pluginLive = NcSpawnedCharacterCount();
    if StrLen(nodesCsv) == 0 {
      nodesCsv = "none";
    }
    if StrLen(dupSlots) == 0 {
      dupSlots = "none";
    }
    this.m_reloadCheckSummary = s"Done: pluginLive=\(pluginLive) tracked=\(tracked) nodes=\(nodesCsv) duplicates=\(dup)";
    NcLogInfo(
      s"Garrison.ReloadCheck: pluginLive=\(pluginLive) tracked=\(tracked) nodes=\(nodesCsv) duplicates=\(dup) dupSlots=\(dupSlots)"
    );
    return this.m_reloadCheckSummary;
  }

  public const final func GetReloadCheckStatus() -> String {
    if StrLen(this.m_reloadCheckSummary) == 0 {
      return "Idle";
    }
    return this.m_reloadCheckSummary;
  }

  private const final func FindRetiringUnitIndex(nodeId: Int32, slotIdx: Int32) -> Int32 {
    let i = 0;
    while i < ArraySize(this.m_retiringUnits) {
      let r = this.m_retiringUnits[i];
      if IsDefined(r) && r.m_nodeId == nodeId && r.m_slotIndex == slotIdx {
        return i;
      }
      i += 1;
    }
    return -1;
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

