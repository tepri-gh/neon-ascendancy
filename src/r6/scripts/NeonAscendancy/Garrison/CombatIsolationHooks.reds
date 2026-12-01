module NeonAscendancy.Garrison

import NeonAscendancy.Core.*

// Combat-isolation helpers and squad-sync suppression hooks for raid attackers
// that are waiting for, boarding, riding, or stepping out of an elevator.
public class NeonAscendancy_CombatIsolation {
  // Places one waiting/boarding/riding/disembarking attacker in lift isolation:
  // neutral attitude group, neutral toward V and garrison defenders, Senses and
  // TargetTracker off, threats cleared, CombatTarget cleared, Relaxed state.
  // Squad-sync / threat-injection hooks below consult IsHeldOutAttacker(eid) so
  // downstairs squadmates cannot bypass this via PullSquadSyncOnSquadmate.
  public final static func IsolateWaitingUnit(
    u: ref<NeonAscendancy_AssaultUnit>,
    puppet: ref<ScriptedPuppet>,
    atkAA: ref<AttitudeAgent>,
    paa: ref<AttitudeAgent>,
    defenders: array<wref<GameObject>>,
    relSet: Bool,
    relAtkGroup: CName
  ) -> Void {
    // Wait until EnsureRaidGroupHostility has read the squad's real group
    // before temporarily switching this waiting unit to `neutral`.
    if relSet {
      if !IsNameValid(u.m_origAttitudeGroup) {
        const curGroup = atkAA.GetAttitudeGroup();
        if IsNameValid(curGroup) && NotEquals(curGroup, n"neutral") {
          u.m_origAttitudeGroup = curGroup;
        } else if IsNameValid(relAtkGroup) {
          u.m_origAttitudeGroup = relAtkGroup;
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
      const ttActive = IsDefined(tt) && tt.IsEnabled();
      if IsDefined(tt) && (!u.m_heldOut || ttActive) {
        tt.ClearThreats();
        if ttActive {
          tt.Toggle(false);
        }
      }
      if !u.m_heldOut || ttActive {
        let ai = puppet.GetAIControllerComponent();
        if IsDefined(ai) {
          ai.SetBehaviorArgument(n"CombatTarget", ToVariant(null));
        }
      }
      if NotEquals(puppet.GetHighLevelStateFromBlackboard(), gamedataNPCHighLevelState.Relaxed) {
        NPCPuppet
          .ChangeHighLevelState(puppet, gamedataNPCHighLevelState.Relaxed);
      }
    }
    u.m_heldOut = true;
  }

  // Cleared the lift doorway on the defended floor: restore bump collision,
  // senses, target tracker, faction attitude group, hostility, and pull live
  // combat threats from any downstairs squadmates already fighting.
  public final static func ReleaseUnitToCombat(
    u: ref<NeonAscendancy_AssaultUnit>,
    puppet: ref<ScriptedPuppet>,
    atkAA: ref<AttitudeAgent>,
    paa: ref<AttitudeAgent>,
    defenders: array<wref<GameObject>>,
    relAtkGroup: CName,
    vSideAttitude: EAIAttitude
  ) -> Void {
    u.m_heldOut = false;
    const restoreGroup = IsNameValid(u.m_origAttitudeGroup) ? u.m_origAttitudeGroup : relAtkGroup;
    if IsNameValid(restoreGroup) && NotEquals(atkAA.GetAttitudeGroup(), restoreGroup) {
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
        NeonAscendancy_SquadNav.CancelRideHold(u, ai);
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

