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
  // Walks `distM` meters along a navmesh polyline from `startPos` to yield a
  // short, guaranteed-walkable intermediate breadcrumb.
  public final static func StepAlongPathDistance(path: ref<NavigationPath>, startPos: Vector4, distM: Float) -> Vector4 {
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
  // For non-cab moves, snap the goal onto the navmesh, verify a real path from
  // the puppet's live position, and step in <= 12 m breadcrumbs: Cyberpunk's
  // AIMoveToCommand immediately warps relaxed NPCs onto targets that sit off
  // navmesh (like a lean workspot) or fail pathfinding.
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
          const crumb = NeonAscendancy_SquadNav.StepAlongPathDistance(path, startPos, 12.0);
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
    NeonAscendancy_SquadNav.CancelRideHold(u, ai);
    NeonAscendancy_SquadNav.CancelMove(u, ai);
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

  // Probes up to 4 spaced, walkable, wall-free formation spots around `center`
  // on the embark floor, keeping every spot clear of the lift switch/cab and
  // comfortably separated from all previously placed spots.
  public final static func ProbeFormationCluster(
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

