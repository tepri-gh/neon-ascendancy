module NeonAscendancy.Garrison

import NeonAscendancy.Core.*

// Shared live attacker tracking slot used by AssaultSystem, LiftController,
// CombatIsolation, and SquadNavigation.
public class NeonAscendancy_AssaultUnit {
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

// Reusable navmesh-safe movement, breadcrumb stepping, command cancellation,
// teleportation, and dynamic formation probing helpers for raid squads,
// QRF waves, convoys, and player-led fireteams.
public class NeonAscendancy_SquadNav {
  // Walks along an already-computed navmesh polyline from `doorway` toward the
  // defenders until reaching `desiredCabDist` (2D) from `cab`, stopping before
  // any floor change (> 1.0 m Z). Because it follows the real navmesh corridor,
  // it turns corners in tight T-junction lobbies and never jumps through a wall.
  public final static func StepAlongNavPath(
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

  public final static func CancelRideHold(u: ref<NeonAscendancy_AssaultUnit>, ai: ref<AIComponent>) -> Void {
    if IsDefined(u.m_rideHold) {
      const st = ai.GetCommandState(u.m_rideHold);
      if Equals(st, AICommandState.Executing)
        || Equals(st, AICommandState.Enqueued) {
        ai.CancelCommand(u.m_rideHold);
      }
      u.m_rideHold = null;
    }
  }

  public final static func CancelMove(u: ref<NeonAscendancy_AssaultUnit>, ai: ref<AIComponent>) -> Void {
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

  // S18: a raid move gives way to combat. An NPC carrying out a move command
  // doesn't fight, so ignoreInCombat drops the move in combat (keepInCombat on
  // the lift route leaves it off so waves finish boarding/exiting).
  // For non-cab moves, snap start/goal onto the navmesh and verify a real path
  // exists before sending AIMoveToCommand (Cyberpunk warps relaxed NPCs onto
  // unreachable or off-navmesh targets), then let Detour follow the full
  // verified path in one uninterrupted command with zero breadcrumb halts.
  public final static func SendMoveTo(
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
        return;
      }
      const settledSlack = usesLiftOffMesh ? 0.35 : 0.9;
      if Equals(cmdState, AICommandState.Success)
        && Vector4.Distance(puppetPos, u.m_moveTarget)
          <= desiredDist + settledSlack {
        return;
      }
    }
    let movePos = pos;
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
      }
    }
    NeonAscendancy_SquadNav.CancelRideHold(u, ai);
    NeonAscendancy_SquadNav.CancelMove(u, ai);
    let wp: WorldPosition;
    WorldPosition.SetVector4(wp, movePos);
    let spec: AIPositionSpec;
    AIPositionSpec.SetWorldPosition(spec, wp);
    let cmd = new AIMoveToCommand();
    cmd.movementTarget = spec;
    cmd.finishWhenDestinationReached = true;
    cmd.desiredDistanceFromTarget = desiredDist;
    cmd.movementType = moveType;
    cmd.ignoreInCombat = !keepInCombat;
    cmd.ignoreNavigation = ignoreNav;
    // Skip slow start animations on raid moves; only plant to a stop when
    // arriving at cab/formation posts (never on mid-exit moves).
    cmd.useStart = false;
    cmd.useStop = useStop;
    ai.SendCommand(cmd);
    u.m_moveCmd = cmd;
    u.m_moveTarget = movePos;
    u.m_goalTarget = pos;
    u.m_hasMoveTarget = true;
  }

  // Teleports an AI-driven NPC cleanly via AITeleportCommand (updating AI
  // locomotion) plus TeleportationFacility fallback, after cancelling any
  // active move or hold command.
  public final static func TeleportNpc(
    game: GameInstance,
    u: ref<NeonAscendancy_AssaultUnit>,
    puppet: ref<ScriptedPuppet>,
    pos: Vector4
  ) -> Void {
    const fromPos = puppet.GetWorldPosition();
    let ai = puppet.GetAIControllerComponent();
    if IsDefined(ai) {
      NeonAscendancy_SquadNav.CancelRideHold(u, ai);
      NeonAscendancy_SquadNav.CancelMove(u, ai);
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

  public final static func SendFollowPlayer(puppet: ref<ScriptedPuppet>, player: ref<GameObject>) -> Void {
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

  public final static func SendHoldPosition(puppet: ref<ScriptedPuppet>) -> Void {
    let cmd = new AIHoldPositionCommand();
    cmd.duration = 4.0;
    let ai = puppet.GetAIControllerComponent();
    if IsDefined(ai) {
      ai.SendCommand(cmd);
    }
  }

  // Checks whether a 5-point standing footprint (center + 4 capsule-edge
  // offsets at +/-0.35 m) has clean static floor near `baseZ` (no couch
  // cushion, table, or prop rising more than 0.16 m above `baseZ`).
  private final static func IsFootprintClearOfProps(sq: ref<SpatialQueriesSystem>, pt: Vector4, baseZ: Float) -> Bool {
    const ox: array<Float> = [0.0, 0.35, -0.35, 0.0, 0.0];
    const oy: array<Float> = [0.0, 0.0, 0.0, 0.35, -0.35];
    let i = 0;
    while i < ArraySize(ox) {
      let hit: TraceResult;
      const sx = pt.X + ox[i];
      const sy = pt.Y + oy[i];
      if sq
        .SyncRaycastByCollisionGroup(
          Vector4(sx, sy, baseZ + 1.2, 1.0),
          Vector4(sx, sy, baseZ - 0.35, 1.0),
          n"Static",
          hit,
          true,
          false
        ) {
        if hit.position.Z > baseZ + 0.16 {
          return false;
        }
      }
      i += 1;
    }
    return true;
  }

  // Moves a standing NPC off a couch/chair/prop workspot origin onto clear,
  // connected walkable navmesh in the same room so defenders pulled out of
  // casual sit workspots (or spawned standing during an active raid) never
  // clip inside furniture collision or get trapped on a couch island.
  public final static func ClearFurnitureClip(
    game: GameInstance,
    actor: ref<GameObject>,
    connectGoal: Vector4,
    hasConnectGoal: Bool
  ) -> Bool {
    if !GameInstance.IsValid(game) || !IsDefined(actor) {
      return false;
    }
    let nav = GameInstance.GetAINavigationSystem(game);
    let sq = GameInstance.GetSpatialQueriesSystem(game);
    if !IsDefined(nav) || !IsDefined(sq) {
      return false;
    }
    let wsSys = GameInstance.GetWorkspotSystem(game);
    const inWsBefore = IsDefined(wsSys) && wsSys.IsActorInWorkspot(actor);
    if inWsBefore {
      wsSys.StopNpcInWorkspot(actor);
    }
    let puppet = actor as ScriptedPuppet;
    if IsDefined(puppet) {
      let ai = puppet.GetAIControllerComponent();
      if IsDefined(ai) {
        ai.CancelOrInterruptCommand(n"AIUseWorkspotCommand", true, false);
      }
    }

    const pos = actor.GetWorldPosition();
    let tightSnap = nav.FindPointInBoxForCharacter(pos, Vector4(0.25, 0.25, 0.5, 0.0), actor);
    const onTightNav = Equals(tightSnap.status, worldNavigationRequestStatus.OK)
      && Vector4.Distance2D(tightSnap.point, pos) <= 0.15
      && AbsF(tightSnap.point.Z - pos.Z) <= 0.25;
    const clearFootprint = NeonAscendancy_SquadNav.IsFootprintClearOfProps(sq, pos, pos.Z);
    let goalSnapPos = connectGoal;
    let goalValid = false;
    if hasConnectGoal && AbsF(connectGoal.Z - pos.Z) <= 2.5 {
      let gSnap = nav
        .FindPointInBoxForCharacter(connectGoal, Vector4(2.5, 2.5, 1.5, 0.0), actor);
      if Equals(gSnap.status, worldNavigationRequestStatus.OK) {
        goalSnapPos = gSnap.point;
        goalValid = true;
      }
    }
    let curPathOk = true;
    if onTightNav && goalValid {
      let curPath = nav.CalculatePathForCharacter(tightSnap.point, goalSnapPos, 0.5, actor);
      curPathOk = IsDefined(curPath) && ArraySize(curPath.path) > 0;
    }
    if !inWsBefore && onTightNav && clearFootprint && curPathOk {
      return false;
    }

    let fwd = actor.GetWorldForward();
    fwd.Z = 0.0;
    const fwdLen = SqrtF(fwd.X * fwd.X + fwd.Y * fwd.Y);
    if fwdLen > 0.01 {
      fwd.X /= fwdLen;
      fwd.Y /= fwdLen;
    } else {
      fwd = Vector4(0.0, 1.0, 0.0, 0.0);
    }
    const right = Vector4(fwd.Y, -fwd.X, 0.0, 0.0);
    const baseDirX: array<Float> = [
      fwd.X,
      fwd.X + right.X,
      fwd.X - right.X,
      right.X,
      -right.X,
      -fwd.X + right.X,
      -fwd.X - right.X,
      -fwd.X
    ];
    const baseDirY: array<Float> = [
      fwd.Y,
      fwd.Y + right.Y,
      fwd.Y - right.Y,
      right.Y,
      -right.Y,
      -fwd.Y + right.Y,
      -fwd.Y - right.Y,
      -fwd.Y
    ];
    const rings: array<Float> = [1.5, 2.2, 3.0, 3.8];

    const headFrom = Vector4(pos.X, pos.Y, pos.Z + 1.4, 1.0);
    let foundPath = false;
    let bestPathPos: Vector4;
    let foundFallback = false;
    let bestFallbackPos: Vector4;

    let ri = 0;
    while ri < ArraySize(rings) && !foundPath {
      const dist = rings[ri];
      let di = 0;
      while di < ArraySize(baseDirX) {
        let dx = baseDirX[di];
        let dy = baseDirY[di];
        const dLen = SqrtF(dx * dx + dy * dy);
        if dLen > 0.01 {
          dx /= dLen;
          dy /= dLen;
        }
        const cand = Vector4(pos.X + dx * dist, pos.Y + dy * dist, pos.Z, 1.0);
        let snap = nav
          .FindPointInBoxForCharacter(cand, Vector4(0.5, 0.5, 1.0, 0.0), actor);
        if Equals(snap.status, worldNavigationRequestStatus.OK)
          && AbsF(snap.point.Z - pos.Z) <= 0.45 {
          const sp = snap.point;
          let losHit: TraceResult;
          const headClear = !sq
            .SyncRaycastByCollisionGroup(
              headFrom,
              Vector4(sp.X, sp.Y, sp.Z + 1.4, 1.0),
              n"Static",
              losHit,
              true,
              false
            );
          if headClear
            && NeonAscendancy_SquadNav.IsFootprintClearOfProps(sq, sp, pos.Z) {
            let pathOk = !goalValid;
            if goalValid {
              let path = nav.CalculatePathForCharacter(sp, goalSnapPos, 0.5, actor);
              pathOk = IsDefined(path) && ArraySize(path.path) > 0;
            }
            if pathOk {
              bestPathPos = sp;
              foundPath = true;
              break;
            }
            if !foundFallback {
              bestFallbackPos = sp;
              foundFallback = true;
            }
          }
        }
        di += 1;
      }
      ri += 1;
    }

    let found = foundPath;
    let bestPos = bestPathPos;
    if !found && foundFallback {
      found = true;
      bestPos = bestFallbackPos;
    }
    if !found {
      let wideSnap = nav.FindPointInBoxForCharacter(pos, Vector4(3.5, 3.5, 1.2, 0.0), actor);
      if Equals(wideSnap.status, worldNavigationRequestStatus.OK)
        && AbsF(wideSnap.point.Z - pos.Z) <= 0.6 {
        let losHit: TraceResult;
        if !sq
          .SyncRaycastByCollisionGroup(
            headFrom,
            Vector4(wideSnap.point.X, wideSnap.point.Y, wideSnap.point.Z + 1.4, 1.0),
            n"Static",
            losHit,
            true,
            false
          ) {
          bestPos = wideSnap.point;
          found = true;
        }
      }
    }

    if !found {
      return false;
    }
    if IsDefined(puppet) {
      let ai = puppet.GetAIControllerComponent();
      if IsDefined(ai) {
        let tpCmd = new AITeleportCommand();
        tpCmd.position = bestPos;
        tpCmd.rotation = actor.GetWorldYaw();
        tpCmd.doNavTest = false;
        ai.SendCommand(tpCmd);
      }
    }
    GameInstance
      .GetTeleportationFacility(game)
      .Teleport(actor, bestPos, Vector4.ToRotation(actor.GetWorldForward()));
    const inWsAfter = IsDefined(wsSys) && wsSys.IsActorInWorkspot(actor);
    const afterPos = actor.GetWorldPosition();
    NcLogInfo(
      s"Garrison.ClearFurnitureClip: inWs=\(inWsBefore)->\(inWsAfter) onTightNav=\(onTightNav) clearFootprint=\(clearFootprint) curPath=\(curPathOk) pickedPath=\(foundPath) from=(\(FloatToStringPrec(pos.X, 1)),\(FloatToStringPrec(pos.Y, 1)),\(FloatToStringPrec(pos.Z, 1))) to=(\(FloatToStringPrec(bestPos.X, 1)),\(FloatToStringPrec(bestPos.Y, 1)),\(FloatToStringPrec(bestPos.Z, 1))) after=(\(FloatToStringPrec(afterPos.X, 1)),\(FloatToStringPrec(afterPos.Y, 1)),\(FloatToStringPrec(afterPos.Z, 1)))"
    );
    return true;
  }

  public final static func ScheduleClearFurnitureClip(
    game: GameInstance,
    actor: ref<GameObject>,
    connectGoal: Vector4,
    hasConnectGoal: Bool,
    delaySec: Float
  ) -> Void {
    if !GameInstance.IsValid(game) || !IsDefined(actor) {
      return;
    }
    let ds = GameInstance.GetDelaySystem(game);
    if !IsDefined(ds) {
      return;
    }
    let cb = new NeonAscendancy_ClearFurnitureClipCallback();
    cb.m_game = game;
    cb.m_actor = actor;
    cb.m_connectGoal = connectGoal;
    cb.m_hasConnectGoal = hasConnectGoal;
    ds.DelayCallback(cb, delaySec, false);
  }

  // Probes up to 4 spaced, walkable, wall-free formation spots around `center`
  // on the embark floor, keeping every spot clear of the lift switch/cab and
  // comfortably separated from all previously placed spots. When
  // `requireDoorLos` is true (Group 0 ready spots), also requires straight
  // wall-free line-of-sight to `doorway` so riders board in one direct move.
  public final static func ProbeFormationCluster(
    nav: ref<AINavigationSystem>,
    sizer: ref<GameObject>,
    center: Vector4,
    cab: Vector4,
    doorway: Vector4,
    requireDoorLos: Bool,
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
          let losOk = Equals(fw.status, worldNavigationRequestStatus.OK) && !fw.isHit;
          if losOk && requireDoorLos {
            let dl = nav.FindWallInLineForCharacter(doorway, snp, 0.35, sizer);
            losOk = Equals(dl.status, worldNavigationRequestStatus.OK) && !dl.isHit;
          }
          if losOk {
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
}

// Dynamically probed embark-floor formation spots (groups of 4 spaced apart
// around an elevator entrance on walkable navmesh). Group 0 (0..3) is the ready
// fireteam clear of the lift switch; Groups 1+ (4..N-1) are reserve holding
// clusters spaced apart around the entrance area.
public class NeonAscendancy_EmbarkStaging {
  public let m_spots: array<Vector4>;
  public let m_probed: Bool;
  public let m_probedWithCab: Bool;
  public let m_doorway: Vector4;
  public let m_hasDoorway: Bool;

  public final func Reset() -> Void {
    ArrayClear(this.m_spots);
    this.m_probed = false;
    this.m_probedWithCab = false;
    this.m_hasDoorway = false;
  }

  // Dynamically discovers groups of 4 spaced, walkable formation spots around
  // the elevator entrance so attackers hold in distinct fireteams in free space
  // instead of piling up beside the lift call button. Runs once per raid (and
  // upgrades once the real cab arrives if initially probed provisionally).
  public final func EnsureProbed(
    game: GameInstance,
    nodeId: Int32,
    squadCount: Int32,
    units: array<ref<NeonAscendancy_AssaultUnit>>,
    cab: Vector4,
    doorway: Vector4,
    hasDoorway: Bool,
    exitDir: Vector4,
    hasCab: Bool,
    fallbackAnchor: Vector4
  ) -> Void {
    if this.m_probed && (this.m_probedWithCab || !hasCab) {
      return;
    }
    let sizer: ref<GameObject>;
    for u in units {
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
      this.m_doorway = doorway;
      this.m_hasDoorway = true;
    }
    const needed = Max(4, squadCount);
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
                  let cluster = NeonAscendancy_SquadNav
                    .ProbeFormationCluster(
                      nav,
                      sizer,
                      np,
                      cab,
                      doorway,
                      isReady && hasCab && hasDoorway && pass == 0,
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
    this.m_spots = allSpots;
    this.m_probed = true;
    this.m_probedWithCab = hasCab;
    NcLogInfo(
      s"Assault.EmbarkStage: node=\(NcGarrisonGetNodeCode(nodeId)) cab_anchor=\(hasCab) groups=\(ArraySize(groupCenters)) spots=\(ArraySize(this.m_spots)) centers=[\(centersDesc)]"
    );
  }

  // Maps a waiting ground attacker to its dynamically probed 4-man formation
  // spot: the next 4 waiting units (rank 0..3) step into Group 0's ready spots
  // clear of the lift switch, while reserve fireteams stay calmly planted in
  // their own spaced holding spots until promoted.
  public final func GetTargetForUnit(
    slotIdx: Int32,
    units: array<ref<NeonAscendancy_AssaultUnit>>,
    fallback: Vector4
  ) -> Vector4 {
    const spotCount = ArraySize(this.m_spots);
    if !this.m_probed || spotCount == 0 {
      return fallback;
    }
    let rank = 0;
    for other in units {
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
      return this.m_spots[rank];
    }
    if slotIdx >= 0 && slotIdx < spotCount {
      return this.m_spots[slotIdx];
    }
    return this.m_spots[slotIdx % spotCount];
  }
}

public class NeonAscendancy_ClearFurnitureClipCallback extends DelayCallback {
  public let m_game: GameInstance;
  public let m_actor: wref<GameObject>;
  public let m_connectGoal: Vector4;
  public let m_hasConnectGoal: Bool;

  public func Call() -> Void {
    if GameInstance.IsValid(this.m_game) && IsDefined(this.m_actor) {
      let puppet = this.m_actor as ScriptedPuppet;
      if !IsDefined(puppet) || !puppet.IsDead() {
        NeonAscendancy_SquadNav
          .ClearFurnitureClip(this.m_game, this.m_actor, this.m_connectGoal, this.m_hasConnectGoal);
      }
    }
  }
}

