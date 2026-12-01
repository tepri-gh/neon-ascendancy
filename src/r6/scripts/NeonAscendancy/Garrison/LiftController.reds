module NeonAscendancy.Garrison

import NeonAscendancy.Core.*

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

// Manages raid LiftDevice hardware: door open/close/relock, outer vestibule
// gates, floor exit/doorway/straight-corridor navmesh probing, platform
// attach/detach, and deferred departure commands.
public class NeonAscendancy_LiftController {
  public let m_lift: wref<LiftDevice>;
  // Streamed doors seen via Door.OnGameAttached() (weak refs; never cleared on
  // raid abort so subsequent raids in the same sector still see every door).
  private let m_streamedDoors: array<wref<Door>>;
  // Lift doors at the car (both floor-terminal slaves and unparented lift
  // doors) opened for a wave, so CloseDoors always relocks/closes the shaft on
  // departure and nobody can fall down it.
  private let m_liftDoors: array<ref<DoorControllerPS>>;
  private let m_liftDoorsWasLocked: array<Bool>;
  // Unlocked non-lift outer vestibule gates opened for disembarking; gently
  // nudged to auto-close via DoorTriggerDelayedEvent once riders clear 4.2 m.
  private let m_vestibuleDoors: array<wref<Door>>;
  // Walk-out points probed on the navmesh, one per lift floor index:
  // m_exitDoorways sits right outside the open car/vestibule door (~3.0 m,
  // fallback target for tight 90-deg T-junction lobbies); m_exitPoints sits
  // further into the lobby (~5.8 m) along the real navmesh corridor to the
  // defenders; m_exitStraightClear is true when a direct unobstructed line
  // connects the doorway to m_exitPoints so riders exit in one continuous move.
  public let m_exitFloors: array<Int32>;
  public let m_exitOk: array<Bool>;
  public let m_exitDoorways: array<Vector4>;
  public let m_exitPoints: array<Vector4>;
  public let m_exitStraightClear: array<Bool>;
  public let m_exitRetries: array<Int32>;
  public let m_exitProbeResult: String;
  // S17: last lift state name, so Assault.Lift logs each transition once.
  public let m_lastLiftState: String;
  // Floor command held 1 tick (0.5 s) after Boarding -> Riding so every rider's
  // MovingPlatformAttachEntity and AIHoldPositionCommand settle before the lift
  // closes doors and enables safeguard colliders.
  public let m_pendingDepartFloor: Int32;

  public final func ClearStreamedDoors() -> Void {
    ArrayClear(this.m_streamedDoors);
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

  public final func ResetForRaid(game: GameInstance) -> Void {
    this.m_lastLiftState = "";
    this.m_pendingDepartFloor = -1;
    ArrayClear(this.m_exitFloors);
    ArrayClear(this.m_exitOk);
    ArrayClear(this.m_exitDoorways);
    ArrayClear(this.m_exitPoints);
    ArrayClear(this.m_exitStraightClear);
    ArrayClear(this.m_exitRetries);
    this.m_exitProbeResult = "untested";
    this.m_lift = this.ResolveLift(game);
    // Keep NPC off-mesh links on the lift disabled for the whole raid: the
    // lift's off-mesh component includes a bi-directional vertical shaft link
    // that warps NPCs 48 m between floors in either direction. Riders walk in
    // and out across the cab threshold directly with ignoreNavigation=true.
    this.SetNpcLinks(false);
  }

  public final func ShutdownForRaidEnd(game: GameInstance) -> Void {
    this.m_pendingDepartFloor = -1;
    this.SetNpcLinks(false);
    this.CloseDoors(game);
    this.m_lift = null;
  }

  public final func ResolveLift(game: GameInstance) -> wref<LiftDevice> {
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

  public final func SetNpcLinks(on: Bool) -> Void {
    if IsDefined(this.m_lift) {
      this.m_lift.NeonAscendancy_SetNpcOffMeshLinks(on);
    }
  }

  public final func QueueGoToFloor(floor: Int32) -> Void {
    if !IsDefined(this.m_lift) || floor < 0 {
      return;
    }
    let lps = this.m_lift.GetDevicePS();
    if IsDefined(lps) {
      let action = lps.ActionQuestForceGoToFloor();
      action.SetProperties(floor);
      this.m_lift.QueueEvent(action);
    }
  }

  public final func LeaveLift(u: ref<NeonAscendancy_AssaultUnit>, releaseHold: Bool) -> Void {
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
        NeonAscendancy_SquadNav.CancelRideHold(u, ai);
      }
      let bump = puppet.GetBumpComponent();
      if IsDefined(bump) {
        bump.Toggle(true);
      }
    } else {
      u.m_rideHold = null;
    }
  }

  // Opens the car's configured inner doors for `floor` (never solid shaft
  // walls), every slave door of that floor's terminal, and any passable
  // unparented door standing right at the car (e.g. -05 Server Room's outer
  // automatic gate 4392132059262223752 at 2.72 m, which has no terminal parent
  // and no TargetingComponent). Only shaft/lift doors are tracked for closing
  // on departure; unlocked hallway doors stay open until riders walk through
  // and then auto-close normally.
  public final func OpenFloorDoors(game: GameInstance, nodeId: Int32, floor: Int32, cabPos: Vector4) -> Int32 {
    if !IsDefined(this.m_lift) {
      return 0;
    }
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
        // Track slave lift doors too so CloseDoors always relocks/closes the
        // shaft the instant a wave departs (preventing waiting attackers from
        // stepping into an open shaft).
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
      s"Assault.LiftDoors: node=\(NcGarrisonGetNodeCode(nodeId)) floor=\(floor) opened=\(opened) tracked=\(ArraySize(this.m_streamedDoors)) doors=[\(desc)]"
    );
    return opened;
  }

  // Shuts the lift doors the raid opened itself once the car leaves (or the
  // raid ends), relocking any that were locked, so no shaft stands open.
  // Unlocked outer vestibule gates get a gentle DoorTriggerDelayedEvent so
  // they close cleanly once riders and V are out of their proximity trigger.
  public final func CloseDoors(game: GameInstance) -> Void {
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

  // Probes the walk-out point for lift floor `floor` once (the car stands
  // there at `cab`) and returns its index in the exit cache, or -1 when it
  // can't be probed yet (no attacker to size the query, navmesh not
  // streamed). First finds the nearest walkable doorway point around the car
  // with a path to the nearest defender, then walks ~5.8 m out along that
  // exact navmesh path (or navmesh wall-ray fallback when no defender exists)
  // so riders always exit clear of both the car and any vestibule gate without
  // stepping through a lobby wall.
  public final func EnsureExitProbed(
    game: GameInstance,
    nodeId: Int32,
    floor: Int32,
    cab: Vector4,
    units: array<ref<NeonAscendancy_AssaultUnit>>,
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
    for u in units {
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
        doorCand = NeonAscendancy_SquadNav.StepAlongNavPath(bestPath, cab, doorway, 3.0);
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
        lobbyCand = NeonAscendancy_SquadNav.StepAlongNavPath(bestPath, cab, doorway, 5.8);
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
        s"Assault.LiftExit: node=\(NcGarrisonGetNodeCode(nodeId)) floor=\(floor) cab=(\(cab.X),\(cab.Y),\(cab.Z)) walkable=\(walkable) pathed=\(pathed) doorway=(\(exitDoorway.X),\(exitDoorway.Y),\(exitDoorway.Z)) exit=(\(best.X),\(best.Y),\(best.Z)) dist=\(exitDist) straight=\(straightClear) path_to_defender=\(bestLen)"
      );
    } else if this.m_exitRetries[outIdx] >= 3 {
      NcLogInfo(
        s"Assault.LiftExit: node=\(NcGarrisonGetNodeCode(nodeId)) floor=\(floor) cab=(\(cab.X),\(cab.Y),\(cab.Z)) walkable=\(walkable) pathed=\(pathed) exit=none target=\(haveTarget)"
      );
    }
    return outIdx;
  }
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

