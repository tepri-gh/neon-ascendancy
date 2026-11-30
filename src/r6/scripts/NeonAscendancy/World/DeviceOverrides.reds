module NeonAscendancy.World

import NeonAscendancy.Core.*

// Device-level rules for devices whose vanilla state belongs to a quest the
// clean slate never runs. Gated by na_door_policy, like the door policy.
//
// - Lifts work (owner decision 58, 2026-11-27): every lift car
//   (LiftDevice) and floor terminal (ElevatorFloorTerminal) is enabled and
//   powered, and its authorization is turned off, so every floor it serves
//   is open. Floor access comes from the floor terminals
//   (LiftControllerPS.GetFloorAuthorizationFromSlaves). The only exceptions
//   are lift groups in places sealed for lore (excluded and deferred venues,
//   data/venues/lift_exclusions.json), listed in
//   NeonAscendancy_LiftExclusions. Their lift doors follow the door policy
//   (DoorPolicy.reds).
// - Quest marks (data/venues/device_quest_marks.json): some devices ship with
//   markAsQuest and personalLinkForced baked for a gig step; the Botanic
//   Gardens access point showed a yellow icon and jacking in froze V (tour
//   2026-11-26).
// Lookup tables are populated once on the main thread in OnAttach()/OnRestored()
// because Device.OnGameAttached() runs concurrently across streaming worker
// threads; lazy DynArray initialization there races CArray<CString>::Copy and
// DynamicBuffer::ResizeBuffer across workers and corrupts memory.
public class NeonAscendancy_DeviceOverrideSystem extends ScriptableSystem {
  private let m_questMarks: array<String>;
  private let m_liftExclusions: array<String>;
  private let m_built: Bool;

  public func OnAttach() -> Void {
    this.Build();
  }

  public func OnRestored(saveVersion: Int32, gameVersion: Int32) -> Void {
    this.Build();
  }

  private func Build() -> Void {
    if !this.m_built {
      this.m_questMarks = NeonAscendancy_DeviceQuestMarkClears();
      this.m_liftExclusions = NeonAscendancy_LiftExclusions();
      this.m_built = true;
    }
  }

  public func ClearsQuestMark(id: String) -> Bool {
    return this.m_built && ArrayContains(this.m_questMarks, id);
  }

  public func LiftExcluded(id: String) -> Bool {
    return this.m_built && ArrayContains(this.m_liftExclusions, id);
  }
}

@addMethod(ScriptableDeviceComponentPS)
public func NeonAscendancy_QueueDisconnectPersonalLink() -> Void {
  this
    .GetPersistencySystem()
    .QueuePSDeviceEvent(this.ActionQuestForceDisconnectPersonalLink());
}

// The quest actions vanilla phases queue on lifts, in their order. ForceON
// matters: a car only moves when it is ON (LiftControllerPS GoToFloor fails
// "Unpowered, Disabled or Off"), and ForceEnabled on a disabled car leaves it
// OFF, which ForcePower then skips as already powered. Each handler is a
// no-op when the device is already in that state, so this is idempotent
// across reattaches and save loads.
@addMethod(ScriptableDeviceComponentPS)
public func NeonAscendancy_QueueLiftAccess() -> Void {
  let ps = this.GetPersistencySystem();
  ps.QueuePSDeviceEvent(this.ActionQuestForceEnabled());
  ps.QueuePSDeviceEvent(this.ActionQuestForcePower());
  ps.QueuePSDeviceEvent(this.ActionQuestForceON());
  ps.QueuePSDeviceEvent(this.ActionQuestForceAuthorizationDisabled());
}

// Deferred lift recheck (1.0 s, main gameplay thread — mirrors
// NeonAscendancy_DoorPolicyRecheck). LiftDevice.OnGameAttached runs on a
// streaming worker thread; vanilla LiftControllerPS.GameAttached deliberately
// avoids calling GetImmediateSlaves() synchronously there (queuing
// RefreshFloorDataEvent instead) because DeviceSystem::GetChildren() during
// streaming attach deadlocks world streaming on teleport. Deferring by 1.0 s
// keeps GetImmediateSlaves() off the streaming worker thread AND catches floor
// terminals whose persistent DISABLED state lands after attach (All Foods
// #q003_maelstrom_elevator).
public class NeonAscendancy_LiftPolicyRecheck extends DelayCallback {
  public let m_ps: ref<ScriptableDeviceComponentPS>;
  public let m_pos: Vector4;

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
      .Get(n"NeonAscendancy.World.NeonAscendancy_DeviceOverrideSystem") as NeonAscendancy_DeviceOverrideSystem;
    if !IsDefined(sys) {
      return;
    }
    const id = EntityID.ToDebugStringDecimal(PersistentID.ExtractEntityID(ps.GetID()));
    if sys.LiftExcluded(id) {
      return;
    }
    if !ps.IsON() || ps.IsDisabled() || ps.IsUnpowered() || ps.IsAuthorizationModuleOn() {
      NcLogInfo(
        s"LiftPolicy (recheck): id=\(id) pos=(\(this.m_pos.X),\(this.m_pos.Y),\(this.m_pos.Z)) disabled=\(ps.IsDisabled()) unpowered=\(ps.IsUnpowered()) on=\(ps.IsON()) authorization=\(ps.IsAuthorizationModuleOn())"
      );
      ps.NeonAscendancy_QueueLiftAccess();
    }
    let liftPS = ps as LiftControllerPS;
    if IsDefined(liftPS) {
      let slaves = liftPS.GetImmediateSlaves();
      let si = 0;
      while si < ArraySize(slaves) {
        let termPS = slaves[si] as ElevatorFloorTerminalControllerPS;
        if IsDefined(termPS) {
          const slaveId = EntityID
            .ToDebugStringDecimal(PersistentID.ExtractEntityID(termPS.GetID()));
          if !sys.LiftExcluded(slaveId)
            && (!termPS.IsON()
              || termPS.IsDisabled()
              || termPS.IsUnpowered()
              || termPS.IsAuthorizationModuleOn()) {
            NcLogInfo(
              s"LiftPolicy (slave): car=\(id) terminal=\(slaveId) disabled=\(termPS.IsDisabled()) unpowered=\(termPS.IsUnpowered()) on=\(termPS.IsON()) authorization=\(termPS.IsAuthorizationModuleOn())"
            );
            termPS.NeonAscendancy_QueueLiftAccess();
          }
        }
        si += 1;
      }
    }
  }
}

@wrapMethod(Device)
protected cb func OnGameAttached() -> Bool {
  const res = wrappedMethod();
  const game = this.GetGame();
  if !NeonAscendancy_DoorPolicyEnabled(game) {
    return res;
  }
  let sys = GameInstance
    .GetScriptableSystemsContainer(game)
    .Get(n"NeonAscendancy.World.NeonAscendancy_DeviceOverrideSystem") as NeonAscendancy_DeviceOverrideSystem;
  let ps = this.GetDevicePS();
  if !IsDefined(sys) || !IsDefined(ps) {
    return res;
  }
  const id = EntityID.ToDebugStringDecimal(this.GetEntityID());
  if sys.ClearsQuestMark(id) {
    // ToggleQuestImportance clears the mark and refreshes the HUD icon.
    this.ToggleQuestImportance(false);
    ps.NeonAscendancy_QueueDisconnectPersonalLink();
    NcLogInfo(s"DeviceOverride: quest mark cleared id=\(id)");
  }
  const lift = IsDefined(this as LiftDevice) || IsDefined(this as ElevatorFloorTerminal);
  if lift {
    if sys.LiftExcluded(id) {
      if !ps.IsON() || ps.IsDisabled() || ps.IsUnpowered() || ps.IsAuthorizationModuleOn() {
        NcLogInfo(s"LiftPolicy: id=\(id) excluded (lore-sealed area), kept vanilla");
      }
    } else {
      const pos = this.GetWorldPosition();
      if IsDefined(this as LiftDevice) {
        NcLogInfo(
          s"LiftAttach: id=\(id) pos=(\(pos.X),\(pos.Y),\(pos.Z)) disabled=\(ps.IsDisabled()) unpowered=\(ps.IsUnpowered()) on=\(ps.IsON()) authorization=\(ps.IsAuthorizationModuleOn())"
        );
      }
      if !ps.IsON() || ps.IsDisabled() || ps.IsUnpowered() || ps.IsAuthorizationModuleOn() {
        NcLogInfo(
          s"LiftPolicy: id=\(id) pos=(\(pos.X),\(pos.Y),\(pos.Z)) disabled=\(ps.IsDisabled()) unpowered=\(ps.IsUnpowered()) on=\(ps.IsON()) authorization=\(ps.IsAuthorizationModuleOn())"
        );
        ps.NeonAscendancy_QueueLiftAccess();
      }
      // Schedule a 1.0 s main-thread recheck (and slave floor-terminal wake for
      // lift cars) instead of calling GetImmediateSlaves() inside OnGameAttached.
      let ds = GameInstance.GetDelaySystem(game);
      if IsDefined(ds) {
        let cb = new NeonAscendancy_LiftPolicyRecheck();
        cb.m_ps = ps;
        cb.m_pos = pos;
        ds.DelayCallback(cb, 1.0, false);
      }
    }
  }
  return res;
}

