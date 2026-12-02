module NeonAscendancy.World

import NeonAscendancy.Core.*

// Global runtime door policy (docs/venue-playbook.md rule 12):
// Every real Door in Night City that is not behind an active skill check,
// not a purchasable/excluded apartment door, and not in the lore exclusion
// blacklist is enabled, powered, turned ON, de-authorized, unlocked, and
// (when it has a usable INTERACTIVE/AUTOMATIC side) unsealed. Doors are
// never ForceOpen'd.
//
// Exclusions (left strictly vanilla):
//   - Lore-sealed doors, excluded/deferred venues, and V's apartment doors
//     (NeonAscendancy_DoorExclusionHashes in DoorScope.reds; keeps the 4
//     dlc6_apart purchasable apartments locked until bought and preserves
//     H10's vanilla door/lock toggle).
//   - Any pay-to-unlock door (CanPayToUnlock()) or door owned by an
//     ApartmentScreenControllerPS.
//   - Physical doors (EDoorType.PHYSICAL), secret TV wall screens
//     (MovableWallScreen), and doors with neither side INTERACTIVE/AUTOMATIC
//     (EDoorType.NONE or REMOTELY_CONTROLLED on both sides).
//   - Doors already open, mid-animation (IsBusy()), or already forced/passed
//     via Body/Tech/Hacking skill checks (never re-enables a door after
//     ActionDemolition calls ForceDisableDevice()).
//   - Lift doors outside lift exclusions are only enabled, powered, and
//     turned ON — never unlocked or unsealed.
//   - Active skill-check doors (Body/Tech/Hacking) keep their lock and skill
//     check; they are only enabled/powered/turned ON if they shipped dead.
public struct NeonAscendancy_DoorFacts {
  public let excluded: Bool;
  public let liftDoor: Bool;
  public let isOpen: Bool;
  public let isBusy: Bool;
  public let skillCheckPassed: Bool;
  public let hasActiveSkillCheck: Bool;
  public let payToUnlock: Bool;
  public let apartmentScreen: Bool;
  public let isPhysical: Bool;
  public let hasUsableSide: Bool;
  public let oneSided: Bool;
  public let shutter: Bool;
  public let disabled: Bool;
  public let unpowered: Bool;
  public let isOff: Bool;
  public let locked: Bool;
  public let sealed: Bool;
  public let authorization: Bool;
}

public struct NeonAscendancy_DoorDecision {
  public let enable: Bool;
  public let power: Bool;
  public let turnOn: Bool;
  public let disableAuthorization: Bool;
  public let unlock: Bool;
  public let unseal: Bool;
  public let fixSides: Bool;
  // Re-evaluate once after waking a disabled/unpowered/OFF door so vanilla
  // registers any Body/Tech/Hacking skill checks before lock decisions run.
  public let recheck: Bool;
}

// Pure policy. Waking dead doors (enable + power + ForceON) runs first and
// waits for one recheck before any lock/seal/auth change so active skill
// checks are never stripped.
public func NeonAscendancy_DecideDoor(f: NeonAscendancy_DoorFacts) -> NeonAscendancy_DoorDecision {
  let d: NeonAscendancy_DoorDecision;
  if f.excluded
    || f.isOpen
    || f.isBusy
    || f.skillCheckPassed
    || f.payToUnlock
    || f.apartmentScreen
    || f.isPhysical {
    return d;
  }
  // Lift doors may be REMOTELY_CONTROLLED on both sides, so handle them
  // before the hasUsableSide filter. Never unlock/unseal a lift door.
  if f.liftDoor {
    if f.disabled || f.unpowered || f.isOff {
      d.enable = f.disabled;
      d.power = f.unpowered;
      d.turnOn = true;
    }
    return d;
  }
  if !f.hasUsableSide {
    return d;
  }
  // Pass 1: wake dead doors into EDeviceStatus.ON (ForceEnabled alone leaves
  // uncached devices in OFF, where DoorControllerPS.GetActions returns false).
  if f.disabled || f.unpowered || f.isOff {
    d.enable = f.disabled;
    d.power = f.unpowered;
    d.turnOn = true;
    d.recheck = true;
    return d;
  }
  // Pass 2: door is enabled, powered, and ON. Preserve active skill checks.
  if f.hasActiveSkillCheck {
    // A sealed door hides its Body/Tech prompt (doorController.swift:625).
    // Only unseal if it is also locked so the skill check stays gating entry.
    d.unseal = f.sealed && f.locked;
    return d;
  }
  d.disableAuthorization = f.authorization;
  d.unlock = f.locked;
  d.unseal = f.sealed;
  d.fixSides = f.oneSided && !f.shutter;
  return d;
}

public func NeonAscendancy_DescribeDoorDecision(d: NeonAscendancy_DoorDecision) -> String {
  if !d.enable
    && !d.power
    && !d.turnOn
    && !d.disableAuthorization
    && !d.unlock
    && !d.unseal
    && !d.fixSides {
    return "keep";
  }
  let parts = "";
  if d.enable {
    parts += "enable ";
  }
  if d.power {
    parts += "power ";
  }
  if d.turnOn {
    parts += "on ";
  }
  if d.disableAuthorization {
    parts += "authorize ";
  }
  if d.unlock {
    parts += "unlock ";
  }
  if d.unseal {
    parts += "unseal ";
  }
  if d.fixSides {
    parts += "sides ";
  }
  if d.recheck {
    parts += "recheck";
  }
  return parts;
}

// Holds the immutable exclusion list built once on the main thread in
// OnAttach()/OnRestored() so concurrent Door.OnGameAttached() streaming
// workers only perform read-only lookups on m_excluded.
// m_processed is read and written strictly on the main gameplay thread inside
// NeonAscendancy_DoorPolicyRecheck.Call() so repeated OnGameAttached() bursts
// never race or re-run policy on doors the player has interacted with.
public class NeonAscendancy_DoorPolicySystem extends ScriptableSystem {
  private let m_excluded: array<Uint32>;
  private let m_processed: array<Uint32>;
  private let m_built: Bool;

  public func OnAttach() -> Void {
    this.Build();
    ArrayClear(this.m_processed);
  }

  public func OnRestored(saveVersion: Int32, gameVersion: Int32) -> Void {
    this.Build();
    ArrayClear(this.m_processed);
  }

  private func Build() -> Void {
    if !this.m_built {
      for h in NeonAscendancy_DoorExclusionHashes() {
        const eid = Cast<EntityID>(NcResolveNodeRefByHash(h));
        if EntityID.IsDefined(eid) {
          ArrayPush(this.m_excluded, EntityID.GetHash(eid));
        }
      }
      this.m_built = true;
    }
  }

  public func IsExcluded(id: EntityID) -> Bool {
    return this.m_built && ArrayContains(this.m_excluded, EntityID.GetHash(id));
  }

  // Main-thread only (called from DelayCallback).
  public func IsProcessed(entityHash: Uint32) -> Bool {
    return ArrayContains(this.m_processed, entityHash);
  }

  // Main-thread only (called from DelayCallback).
  public func MarkProcessed(entityHash: Uint32) -> Void {
    if !ArrayContains(this.m_processed, entityHash) {
      ArrayPush(this.m_processed, entityHash);
    }
  }
}

public func NeonAscendancy_DoorPolicyEnabled(game: GameInstance) -> Bool {
  if !GameInstance.IsValid(game) {
    return false;
  }
  let qs = GameInstance.GetQuestsSystem(game);
  return IsDefined(qs) && qs.GetFact(n"na_door_policy") > 0;
}

public class NeonAscendancy_DoorPolicyRecheck extends DelayCallback {
  // Strong until Call(): with a weak ref the PS can be gone before the 0.5 s
  // recheck runs. Always executes on the main gameplay thread so parent
  // queries, SetNewDoorType(), and m_processed tracking never race streaming
  // worker threads.
  public let m_ps: ref<DoorControllerPS>;
  public let m_pos: Vector4;
  public let m_entityHash: Uint32;
  public let m_isRecheck: Bool;

  public func Call() -> Void {
    let ps = this.m_ps;
    if !IsDefined(ps) {
      return;
    }
    const game = ps.GetGameInstance();
    if !NeonAscendancy_DoorPolicyEnabled(game) {
      return;
    }
    let sys = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.World.NeonAscendancy_DoorPolicySystem") as NeonAscendancy_DoorPolicySystem;
    if !IsDefined(sys) {
      return;
    }
    if !this.m_isRecheck {
      if sys.IsProcessed(this.m_entityHash) {
        return;
      }
      sys.MarkProcessed(this.m_entityHash);
    }
    ps
      .NeonAscendancy_ApplyDoorPolicy(this.m_isRecheck, this.m_pos, this.m_entityHash);
  }
}

@addMethod(DoorControllerPS)
public func NeonAscendancy_DoorFacts() -> NeonAscendancy_DoorFacts {
  let f: NeonAscendancy_DoorFacts;
  f.liftDoor = this.IsLiftDoor();
  f.isOpen = this.IsOpen();
  f.isBusy = this.IsBusy();
  f.hasActiveSkillCheck = this.HasAnySkillCheckActive();
  f.skillCheckPassed = this.DemolitionPerformed() || this.EngineeringPerformed() || this.HackingPerformed();
  if !f.skillCheckPassed && IsDefined(this.m_skillCheckContainer) {
    f.skillCheckPassed = this.WasDemolitionSkillCheckActive()
      && !this.IsDemolitionSkillCheckActive()
      || this.WasEngineeringSkillCheckActive() && !this.IsEngineeringSkillCheckActive();
  }
  f.payToUnlock = this.CanPayToUnlock();
  f.shutter = this.IsShutter();
  const sideOne = this.GetDoorTypeSideOne();
  const sideTwo = this.GetDoorTypeSideTwo();
  f.isPhysical = Equals(sideOne, EDoorType.PHYSICAL) || Equals(sideTwo, EDoorType.PHYSICAL);
  const oneUsable = NeonAscendancy_DoorSideUsable(sideOne);
  const twoUsable = NeonAscendancy_DoorSideUsable(sideTwo);
  f.hasUsableSide = oneUsable || twoUsable;
  f.oneSided = oneUsable != twoUsable;
  f.disabled = this.IsDisabled();
  f.unpowered = this.IsUnpowered();
  f.isOff = this.IsOFF();
  f.locked = this.IsLocked();
  f.sealed = this.IsSealed();
  f.authorization = this.IsAuthorizationModuleOn();
  for parent in this.GetImmediateParents() {
    if IsDefined(parent as ApartmentScreenControllerPS) {
      f.apartmentScreen = true;
    }
  }
  return f;
}

public func NeonAscendancy_IsLiftDoorExcluded(game: GameInstance, id: EntityID) -> Bool {
  let sys = GameInstance
    .GetScriptableSystemsContainer(game)
    .Get(n"NeonAscendancy.World.NeonAscendancy_DeviceOverrideSystem") as NeonAscendancy_DeviceOverrideSystem;
  return IsDefined(sys) && sys.LiftExcluded(EntityID.ToDebugStringDecimal(id));
}

public func NeonAscendancy_DoorSideUsable(t: EDoorType) -> Bool {
  return Equals(t, EDoorType.INTERACTIVE) || Equals(t, EDoorType.AUTOMATIC);
}

// Evaluate and apply the policy through the same quest actions vanilla phases
// queue, so the entity and its notifier update normally. Runs at most once
// per door entity (plus one 0.5 s recheck when waking a dead door).
@addMethod(DoorControllerPS)
public func NeonAscendancy_ApplyDoorPolicy(isRecheck: Bool, pos: Vector4, entityHash: Uint32) -> Void {
  const game = this.GetGameInstance();
  if !NeonAscendancy_DoorPolicyEnabled(game) {
    return;
  }
  const eid = PersistentID.ExtractEntityID(this.GetID());
  let facts = this.NeonAscendancy_DoorFacts();
  if facts.liftDoor && NeonAscendancy_IsLiftDoorExcluded(game, eid) {
    facts.excluded = true;
  }
  const d = NeonAscendancy_DecideDoor(facts);
  let ps = this.GetPersistencySystem();
  if d.enable {
    ps.QueuePSDeviceEvent(this.ActionQuestForceEnabled());
  }
  if d.power {
    ps.QueuePSDeviceEvent(this.ActionQuestForcePower());
  }
  if d.turnOn {
    ps.QueuePSDeviceEvent(this.ActionQuestForceON());
  }
  if d.disableAuthorization {
    ps.QueuePSDeviceEvent(this.ActionQuestForceAuthorizationDisabled());
  }
  if d.unlock {
    ps.QueuePSDeviceEvent(this.ActionQuestForceUnlock());
  }
  if d.unseal {
    ps.QueuePSDeviceEvent(this.ActionQuestForceUnseal());
  }
  if d.fixSides {
    let sides = new SetDoorType();
    let usable = this.GetDoorTypeSideOne();
    if !NeonAscendancy_DoorSideUsable(usable) {
      usable = this.GetDoorTypeSideTwo();
    }
    sides.doorTypeSideOne = usable;
    sides.doorTypeSideTwo = usable;
    this.SetNewDoorType(sides);
  }
  if d.recheck && !isRecheck {
    let ds = GameInstance.GetDelaySystem(game);
    if IsDefined(ds) {
      let cb = new NeonAscendancy_DoorPolicyRecheck();
      cb.m_ps = this;
      cb.m_pos = pos;
      cb.m_entityHash = entityHash;
      cb.m_isRecheck = true;
      ds.DelayCallback(cb, 0.5, false);
    }
  }
  const desc = NeonAscendancy_DescribeDoorDecision(d);
  if NotEquals(desc, "keep")
    || facts.hasActiveSkillCheck
    || facts.payToUnlock
    || facts.apartmentScreen
    || facts.locked
    || facts.sealed
    || facts.disabled
    || facts.unpowered
    || facts.isOff {
    NcLogInfo(
      s"DoorPolicy: id=\(EntityID.ToDebugStringDecimal(eid)) pos=(\(pos.X),\(pos.Y),\(pos.Z)) recheck=\(isRecheck) open=\(facts.isOpen) disabled=\(facts.disabled) unpowered=\(facts.unpowered) off=\(facts.isOff) locked=\(facts.locked) sealed=\(facts.sealed) auth=\(facts.authorization) skill=\(facts.hasActiveSkillCheck) skillPassed=\(facts.skillCheckPassed) pay=\(facts.payToUnlock) aptScreen=\(facts.apartmentScreen) usableSide=\(facts.hasUsableSide) oneSided=\(facts.oneSided) lift=\(facts.liftDoor) decision=\(desc)"
    );
  }
}

@wrapMethod(Door)
protected cb func OnGameAttached() -> Bool {
  const res = wrappedMethod();
  if IsDefined(this as MovableWallScreen) {
    return res;
  }
  const game = this.GetGame();
  if !NeonAscendancy_DoorPolicyEnabled(game) {
    return res;
  }
  let sys = GameInstance
    .GetScriptableSystemsContainer(game)
    .Get(n"NeonAscendancy.World.NeonAscendancy_DoorPolicySystem") as NeonAscendancy_DoorPolicySystem;
  if !IsDefined(sys) {
    return res;
  }
  const id = this.GetEntityID();
  if sys.IsExcluded(id) {
    return res;
  }
  let ps = this.GetDevicePS();
  if !IsDefined(ps) {
    return res;
  }
  if ps.IsLiftDoor() && NeonAscendancy_IsLiftDoorExcluded(game, id) {
    return res;
  }
  // Defer evaluation to the next main-thread frame so GetImmediateParents(),
  // SetNewDoorType(), and m_processed tracking never run on streaming workers.
  let ds = GameInstance.GetDelaySystem(game);
  if IsDefined(ds) {
    let cb = new NeonAscendancy_DoorPolicyRecheck();
    cb.m_ps = ps;
    cb.m_pos = this.GetWorldPosition();
    cb.m_entityHash = EntityID.GetHash(id);
    cb.m_isRecheck = false;
    ds.DelayCallbackNextFrame(cb);
  }
  return res;
}

