module NeonAscendancy.Gameplay

import NeonAscendancy.Core.*
import NeonAscendancy.Garrison.*
import NeonAscendancy.Persistence.*
import NeonAscendancy.Sandbox.*

// P-06: NCPD criminal bounty encounters on non-node hustle sites.
//
// The sim owns each warrant (contract, payout, cooldown, attrition). This system owns the
// live slice: it streams a warrant's crew in when V is close, spawns it through the plugin
// spawner under the garrison's shared live-unit ceiling, watches for the named target to go
// down, and closes the warrant with the Option B payout. Encounter state is transient: a
// reload starts the crew fresh, and the warrant itself survives in the sim save.
private class NeonAscendancy_BountyUnit {
  public let slotIndex: Int32;
  public let entityId: EntityID;
  public let entityHash: Uint64;
  public let unit: wref<GameObject>;
  public let resolved: Bool;
  public let pendingTicks: Int32;
  public let down: Bool;
  public let isTarget: Bool;
  public let patrolCount: Int32;
  public let patrolIdx: Int32;
  public let lastPatrolCmd: ref<AIMoveToCommand>;
}

private class NeonAscendancy_BountyEncounter {
  public let contractId: Int32;
  public let site: Vector4;
  public let radius: Float;
  public let targetName: String;
  public let streamed: Bool;
  public let slotCount: Int32;
  // Slots still to spawn in this stream-in, and their failed attempts.
  public let spawnQueue: array<Int32>;
  public let spawnAttempts: array<Int32>;
  public let units: array<ref<NeonAscendancy_BountyUnit>>;
  // Slots that are finished for this warrant (down, or lost to repeated spawn failures).
  // Kept across stream-out so a returning V does not face the dead again.
  public let doneSlots: array<Int32>;
  public let kills: Int32;
  public let targetDown: Bool;
  public let escortNoticeShown: Bool;
  // Set once the warrant is closed (paid) or gone (expired, abandoned): only cleanup remains.
  public let closed: Bool;
  public let seen: Bool;
}

private class NeonAscendancy_BountyTick extends DelayCallback {
  public let m_system: wref<NeonAscendancy_BountyEncounterSystem>;
  public let m_generation: Int32;

  public func Call() -> Void {
    if IsDefined(this.m_system) {
      this.m_system.OnTick(this.m_generation);
    }
  }
}

public class NeonAscendancy_BountyEncounterSystem extends ScriptableSystem {
  private let m_encounters: array<ref<NeonAscendancy_BountyEncounter>>;
  private let m_tickerRunning: Bool;
  private let m_generation: Int32;

  private const final func TickSeconds() -> Float {
    return 1.0;
  }

  private const final func StreamInRadius() -> Float {
    return 110.0;
  }

  private const final func StreamOutRadius() -> Float {
    return 160.0;
  }

  // Leaving this far after the target is down collects the base payout.
  private const final func CollectRadius() -> Float {
    return 90.0;
  }

  // Off-screen units this far away are removed during cleanup.
  private const final func OffscreenDespawnRadius() -> Float {
    return 120.0;
  }

  private const final func SpawnsPerTick() -> Int32 {
    return 2;
  }

  public func OnDetach() -> Void {
    // Entity ids are transient: the world teardown takes the crew with it, so only the
    // records are dropped here (the garrison's detach forgets the plugin characters).
    this.m_generation += 1;
    this.m_tickerRunning = false;
    ArrayClear(this.m_encounters);
    NcBountyForgetAll();
  }

  public final func EnsureTickerRunning() -> Void {
    if this.m_tickerRunning {
      return;
    }
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || !NeonAscendancy_IsSanitizerEnabled(game) {
      return;
    }
    this.ScheduleTick();
  }

  private final func ScheduleTick() -> Void {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      this.m_tickerRunning = false;
      return;
    }
    let ds = GameInstance.GetDelaySystem(game);
    if !IsDefined(ds) {
      this.m_tickerRunning = false;
      return;
    }
    let cb = new NeonAscendancy_BountyTick();
    cb.m_system = this;
    cb.m_generation = this.m_generation;
    ds.DelayCallback(cb, this.TickSeconds(), false);
    this.m_tickerRunning = true;
  }

  public final func OnTick(generation: Int32) -> Void {
    if generation != this.m_generation {
      return;
    }
    this.m_tickerRunning = false;
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || !NeonAscendancy_IsSanitizerEnabled(game) {
      return;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject() as PlayerPuppet;
    if IsDefined(player) {
      const pos = player.GetWorldPosition();
      NcBountySetPlayerPos(pos.X, pos.Y, pos.Z);
      this.Reconcile();
      let i = ArraySize(this.m_encounters) - 1;
      while i >= 0 {
        let enc = this.m_encounters[i];
        if enc.closed {
          if this.TickCleanup(game, enc, pos) {
            NcBountyClearPlan(enc.contractId);
            ArrayErase(this.m_encounters, i);
          }
        } else {
          this.Advance(game, player, enc, pos);
        }
        i -= 1;
      }
    }
    this.ScheduleTick();
  }

  // Track every accepted warrant; a warrant that left the sim (expired, abandoned, failed)
  // ends its encounter and leaves only cleanup.
  private final func Reconcile() -> Void {
    for enc in this.m_encounters {
      enc.seen = false;
    }
    for contractId in NcBountyActiveIds() {
      let enc = this.FindEncounter(contractId);
      if IsDefined(enc) {
        enc.seen = true;
        continue;
      }
      const point = NcBountyGetSitePoint(contractId);
      if point.W <= 0.0 {
        continue;
      }
      let created = new NeonAscendancy_BountyEncounter();
      created.contractId = contractId;
      created.site = Vector4(point.X, point.Y, point.Z, 1.0);
      created.radius = point.W;
      created.targetName = NcBountyGetTargetName(contractId);
      created.seen = true;
      ArrayPush(this.m_encounters, created);
    }
    for enc in this.m_encounters {
      if !enc.seen && !enc.closed {
        enc.closed = true;
        ArrayClear(enc.spawnQueue);
        ArrayClear(enc.spawnAttempts);
      }
    }
  }

  private final func FindEncounter(contractId: Int32) -> ref<NeonAscendancy_BountyEncounter> {
    for enc in this.m_encounters {
      if enc.contractId == contractId {
        return enc;
      }
    }
    return null;
  }

  private final func Advance(
    game: GameInstance,
    player: ref<PlayerPuppet>,
    enc: ref<NeonAscendancy_BountyEncounter>,
    pos: Vector4
  ) -> Void {
    const distance = Vector4.Distance(pos, enc.site);
    if !enc.streamed {
      if distance <= this.StreamInRadius() {
        this.StreamIn(enc);
      } else {
        return;
      }
    }
    // V fled before the target went down: the crew leaves with them and returns on the next visit.
    if !enc.targetDown && distance > this.StreamOutRadius() {
      this.StreamOut(enc);
      return;
    }
    this.SpawnQueued(game, enc);
    this.TickUnits(game, player, enc);
    this.EvaluateOutcome(game, player, enc, distance);
  }

  private final func StreamIn(enc: ref<NeonAscendancy_BountyEncounter>) -> Void {
    const slotCount = NcBountyBuildPlan(enc.contractId);
    if slotCount <= 0 {
      return;
    }
    enc.slotCount = slotCount;
    enc.streamed = true;
    ArrayClear(enc.spawnQueue);
    ArrayClear(enc.spawnAttempts);
    let slot = 0;
    while slot < slotCount {
      if !ArrayContains(enc.doneSlots, slot) {
        ArrayPush(enc.spawnQueue, slot);
        ArrayPush(enc.spawnAttempts, 0);
      }
      slot += 1;
    }
    NcLogInfo(
      s"Bounty.StreamIn: contract=\(enc.contractId) slots=\(slotCount) queued=\(ArraySize(enc.spawnQueue))"
    );
  }

  private final func StreamOut(enc: ref<NeonAscendancy_BountyEncounter>) -> Void {
    for u in enc.units {
      this.DespawnUnit(u);
    }
    ArrayClear(enc.units);
    ArrayClear(enc.spawnQueue);
    ArrayClear(enc.spawnAttempts);
    enc.streamed = false;
    NcLogInfo(
      s"Bounty.StreamOut: contract=\(enc.contractId) done=\(ArraySize(enc.doneSlots))"
    );
  }

  private final func HasHeadroom(game: GameInstance) -> Bool {
    let garrison = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Garrison.NeonAscendancy_GarrisonSystem") as NeonAscendancy_GarrisonSystem;
    return !IsDefined(garrison) || garrison.HasLiveUnitHeadroom();
  }

  private final func SpawnQueued(game: GameInstance, enc: ref<NeonAscendancy_BountyEncounter>) -> Void {
    let budget = this.SpawnsPerTick();
    while budget > 0 && ArraySize(enc.spawnQueue) > 0 {
      if !this.HasHeadroom(game) {
        return;
      }
      const slot = enc.spawnQueue[0];
      const attempts = enc.spawnAttempts[0];
      ArrayErase(enc.spawnQueue, 0);
      ArrayErase(enc.spawnAttempts, 0);
      const record = NcBountyGetSlotRecordId(enc.contractId, slot);
      const at = NcBountyGetSlotPos(enc.contractId, slot);
      let eid: EntityID;
      if StrLen(record) > 0 {
        eid = NcSpawnCharacter(record, at.X, at.Y, at.Z, 0.0);
      }
      if !EntityID.IsDefined(eid) {
        this.RequeueOrDrop(enc, slot, attempts, record);
      } else {
        let u = new NeonAscendancy_BountyUnit();
        u.slotIndex = slot;
        u.entityId = eid;
        u.entityHash = Cast<Uint64>(EntityID.GetHash(eid));
        u.isTarget = slot == 0;
        // Bound at spawn so in-flight units count against the live ceiling and the
        // prevention hooks know them from their first frame.
        NcBountyBindEntity(u.entityHash, enc.contractId, slot);
        ArrayPush(enc.units, u);
      }
      budget -= 1;
    }
  }

  private final func RequeueOrDrop(
    enc: ref<NeonAscendancy_BountyEncounter>,
    slot: Int32,
    attempts: Int32,
    record: String
  ) -> Void {
    NcLogInfo(
      s"Bounty.SpawnFail: contract=\(enc.contractId) slot=\(slot) rec=\(record) attempt=\(attempts + 1)"
    );
    // The target is always retried: dropping it would unlock the payout without a fight.
    if slot == 0 || attempts + 1 < 3 {
      ArrayPush(enc.spawnQueue, slot);
      ArrayPush(enc.spawnAttempts, attempts + 1);
      return;
    }
    // A slot that never spawns is not left blocking the clear; it earns no kill credit.
    if !ArrayContains(enc.doneSlots, slot) {
      ArrayPush(enc.doneSlots, slot);
    }
  }

  private final func TickUnits(
    game: GameInstance,
    player: ref<PlayerPuppet>,
    enc: ref<NeonAscendancy_BountyEncounter>
  ) -> Void {
    let i = ArraySize(enc.units) - 1;
    while i >= 0 {
      let u = enc.units[i];
      if !u.resolved {
        let obj = GameInstance.FindEntityByID(game, u.entityId) as GameObject;
        if IsDefined(obj) {
          this.RegisterUnit(game, player, enc, u, obj);
        } else {
          u.pendingTicks += 1;
          if u.pendingTicks >= 10 {
            // Never resolved: drop the request so a late completion cannot pop in.
            this.DespawnUnit(u);
            ArrayErase(enc.units, i);
            this
              .RequeueOrDrop(
                enc,
                u.slotIndex,
                1,
                NcBountyGetSlotRecordId(enc.contractId, u.slotIndex)
              );
          }
        }
      } else if !u.down {
        let live = u.unit;
        if !IsDefined(live) {
          // Seen alive, entity gone while V is on site: the population system removed a body.
          this.MarkDown(enc, u);
        } else if NeonAscendancy_IsBountyUnitDown(live) {
          this.MarkDown(enc, u);
        } else if u.patrolCount >= 2 {
          this.TickPatrol(enc, u, live);
        }
      }
      i -= 1;
    }
  }

  private final func RegisterUnit(
    game: GameInstance,
    player: ref<PlayerPuppet>,
    enc: ref<NeonAscendancy_BountyEncounter>,
    u: ref<NeonAscendancy_BountyUnit>,
    obj: ref<GameObject>
  ) -> Void {
    u.unit = obj;
    u.resolved = true;

    // Fixed threat-tier PowerLevel: the warrant never scales with V's level.
    const powerLevel = NcBountyGetSlotPowerLevel(enc.contractId, u.slotIndex);
    let stats = GameInstance.GetStatsSystem(game);
    if IsDefined(stats) && powerLevel > 0 {
      const sid = Cast<StatsObjectID>(u.entityId);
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

    // Wanted criminals: hostile to V on sight.
    let aa = obj.GetAttitudeAgent();
    let paa = player.GetAttitudeAgent();
    if IsDefined(aa) && IsDefined(paa) {
      aa.SetAttitudeTowards(paa, EAIAttitude.AIA_Hostile);
    }

    // Sync the target's Bounty object to the sim warrant and mark it awarded so
    // vanilla BountyManager never double-pays, while Kiroshi optics display the
    // exact NCPD warrant payout, stars, and felony charges from the CAD SMS.
    if u.isTarget {
      let npc = obj as NPCPuppet;
      if IsDefined(npc) {
        let bounty: Bounty;
        bounty.m_bountySetter = t"Factions.NCPD";
        bounty.m_moneyAmount = NcBountyGetRewardEddies(enc.contractId);
        bounty.m_streetCredAmount = NcBountyGetStreetCred(enc.contractId);
        bounty.m_wantedStars = Clamp(NcBountyGetTier(enc.contractId) + 1, 1, 5);
        bounty.m_awarded = true;
        bounty.m_filteredOut = false;
        NPCPuppet.SetBountyObject(npc, bounty);
        npc.SetBountyAwarded(true);
      }
    }

    u.patrolCount = NcBountyGetSlotPatrolCount(enc.contractId, u.slotIndex);
    if u.patrolCount >= 2 {
      u.patrolIdx = 1;
      this.SendPatrolMove(enc, u, obj);
    } else {
      this
        .TryUseWorkspot(obj, NcBountyGetSlotSpotRef(enc.contractId, u.slotIndex));
    }
  }

  // Best effort: hustle spot refs are often prefab-relative and do not resolve from the world
  // root, in which case the unit simply holds its post.
  private final func TryUseWorkspot(obj: ref<GameObject>, spotRef: String) -> Void {
    if StrLen(spotRef) == 0 {
      return;
    }
    let puppet = obj as ScriptedPuppet;
    if !IsDefined(puppet) {
      return;
    }
    let ai = puppet.GetAIControllerComponent();
    if !IsDefined(ai) {
      return;
    }
    const workspotNr = NcNodeRefFromHash(NcHashNodeRefPath(spotRef));
    const resolved = ResolveNodeRef(workspotNr, Cast<GlobalNodeRef>(GlobalNodeID.GetRoot()));
    if !GlobalNodeRef.IsDefined(resolved) {
      return;
    }
    let cmd = new AIUseWorkspotCommand();
    cmd.workspotNode = workspotNr;
    cmd.moveToWorkspot = false;
    cmd.jumpToEntry = true;
    cmd.movementType = moveMovementType.Walk;
    cmd.continueInCombat = false;
    ai.SendCommand(cmd);
  }

  private final func TickPatrol(
    enc: ref<NeonAscendancy_BountyEncounter>,
    u: ref<NeonAscendancy_BountyUnit>,
    obj: ref<GameObject>
  ) -> Void {
    let puppet = obj as ScriptedPuppet;
    if !IsDefined(puppet) || NPCPuppet.IsInCombat(puppet) {
      return;
    }
    const goal = NcBountyGetSlotPatrolPoint(enc.contractId, u.slotIndex, u.patrolIdx);
    if Vector4
      .Distance(obj.GetWorldPosition(), Vector4(goal.X, goal.Y, goal.Z, 1.0))
      <= 1.5 {
      u.patrolIdx = (u.patrolIdx + 1) % u.patrolCount;
      this.SendPatrolMove(enc, u, obj);
    }
  }

  private final func SendPatrolMove(
    enc: ref<NeonAscendancy_BountyEncounter>,
    u: ref<NeonAscendancy_BountyUnit>,
    obj: ref<GameObject>
  ) -> Void {
    let puppet = obj as ScriptedPuppet;
    if !IsDefined(puppet) {
      return;
    }
    let ai = puppet.GetAIControllerComponent();
    if !IsDefined(ai) {
      return;
    }
    // A new move sent while the previous one still runs is dropped (garrison S7), so cancel
    // only a command that is still queued or executing.
    if IsDefined(u.lastPatrolCmd) {
      const state = ai.GetCommandState(u.lastPatrolCmd);
      if Equals(state, AICommandState.Executing)
        || Equals(state, AICommandState.Enqueued) {
        ai.CancelCommand(u.lastPatrolCmd);
      }
    }
    const goal = NcBountyGetSlotPatrolPoint(enc.contractId, u.slotIndex, u.patrolIdx);
    let wp: WorldPosition;
    WorldPosition.SetVector4(wp, Vector4(goal.X, goal.Y, goal.Z, 1.0));
    let spec: AIPositionSpec;
    AIPositionSpec.SetWorldPosition(spec, wp);
    let cmd = new AIMoveToCommand();
    cmd.movementTarget = spec;
    cmd.movementType = moveMovementType.Walk;
    cmd.ignoreNavigation = false;
    cmd.finishWhenDestinationReached = true;
    cmd.desiredDistanceFromTarget = 0.8;
    u.lastPatrolCmd = cmd;
    ai.SendCommand(cmd);
  }

  private final func MarkDown(enc: ref<NeonAscendancy_BountyEncounter>, u: ref<NeonAscendancy_BountyUnit>) -> Void {
    if u.down {
      return;
    }
    u.down = true;
    enc.kills += 1;
    if !ArrayContains(enc.doneSlots, u.slotIndex) {
      ArrayPush(enc.doneSlots, u.slotIndex);
    }
    if u.isTarget && !enc.targetDown {
      enc.targetDown = true;
      NcLogInfo(s"Bounty.TargetDown: contract=\(enc.contractId) kills=\(enc.kills)");
    }
  }

  // Lethal or non-lethal takedowns reported by AscendancySystem.OnNpcIncapacitated.
  public final func OnEntityDown(entityHash: Uint64) -> Void {
    for enc in this.m_encounters {
      for u in enc.units {
        if u.entityHash == entityHash {
          if !enc.closed {
            this.MarkDown(enc, u);
          } else {
            u.down = true;
          }
          return;
        }
      }
    }
  }

  private final func RemainingEscorts(enc: ref<NeonAscendancy_BountyEncounter>) -> Int32 {
    let remaining = 0;
    let slot = 1;
    while slot < enc.slotCount {
      if !ArrayContains(enc.doneSlots, slot) {
        remaining += 1;
      }
      slot += 1;
    }
    return remaining;
  }

  // Option B: the target down unlocks the warrant. No escorts left pays base + clear bonus at
  // once; otherwise V can clear the rest for the bonus, or walk away to collect the base.
  private final func EvaluateOutcome(
    game: GameInstance,
    player: ref<PlayerPuppet>,
    enc: ref<NeonAscendancy_BountyEncounter>,
    distance: Float
  ) -> Void {
    if !enc.targetDown {
      return;
    }
    const remaining = this.RemainingEscorts(enc);
    if remaining == 0 {
      this.CloseWarrant(game, player, enc, true);
      return;
    }
    if !enc.escortNoticeShown {
      enc.escortNoticeShown = true;
      const bonus = NcBountyGetClearBonus(enc.contractId);
      NeonAscendancy_ShowHudNotice(
        game,
        s"TARGET NEUTRALIZED \u{2014} Clear remaining suspects for +E$ \(bonus) bonus or leave area to collect"
      );
    }
    if distance > this.CollectRadius() {
      this.CloseWarrant(game, player, enc, false);
    }
  }

  private final func CloseWarrant(
    game: GameInstance,
    player: ref<PlayerPuppet>,
    enc: ref<NeonAscendancy_BountyEncounter>,
    fullClear: Bool
  ) -> Void {
    enc.closed = true;
    ArrayClear(enc.spawnQueue);
    ArrayClear(enc.spawnAttempts);
    const seconds = GameTime.GetSeconds(GameInstance.GetTimeSystem(game).GetGameTime());
    const paid = NcBountyComplete(enc.contractId, fullClear, enc.kills, seconds);
    if paid <= 0l {
      NeonAscendancy_ShowHudNotice(game, s"NCPD warrant could not be closed: \(enc.targetName)", true);
      return;
    }
    NeonAscendancy_GiveBountyEddies(game, player, paid);
    const levelXP = NeonAscendancy_AwardContractXP(player, enc.contractId);
    const xp = NcBountyGetStreetCred(enc.contractId);
    if xp > 0 {
      let dev = PlayerDevelopmentSystem.GetData(player);
      if IsDefined(dev) {
        dev
          .AddExperience(
            xp,
            gamedataProficiencyType.StreetCred,
            telemetryLevelGainReason.Gameplay
          );
      }
    }
    NeonAscendancy_ShowHudNotice(
      game,
      s"NCPD WARRANT CLEARED: \(enc.targetName) | +E$ \(paid) | +\(levelXP) XP | +\(xp) Street Cred"
    );
    NcLogInfo(
      s"Bounty.Closed: contract=\(enc.contractId) full=\(fullClear) kills=\(enc.kills) paid=\(paid) xp=\(xp)"
    );
    let anchor = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
    if IsDefined(anchor) {
      anchor.SyncPublishedRevision();
    }
  }

  // Removes the crew of a closed or abandoned warrant without popping it in front of V.
  // Returns true once nothing is left.
  private final func TickCleanup(game: GameInstance, enc: ref<NeonAscendancy_BountyEncounter>, pos: Vector4) -> Bool {
    let i = ArraySize(enc.units) - 1;
    while i >= 0 {
      let u = enc.units[i];
      let obj = u.unit;
      let remove = !u.resolved || !IsDefined(obj);
      if !remove {
        const distance = Vector4.Distance(pos, obj.GetWorldPosition());
        remove = distance
          > this.StreamOutRadius()
          || distance
            > this.OffscreenDespawnRadius()
            && !NeonAscendancy_IsOnScreen(game, obj);
      }
      if remove {
        this.DespawnUnit(u);
        ArrayErase(enc.units, i);
      }
      i -= 1;
    }
    return ArraySize(enc.units) == 0;
  }

  private final func DespawnUnit(u: ref<NeonAscendancy_BountyUnit>) -> Void {
    NcBountyUnbindEntity(u.entityHash);
    if EntityID.IsDefined(u.entityId) {
      NcDespawnCharacter(u.entityId);
    }
  }

  public final func OnContractAbandoned(contractId: Int32) -> Void {
    if contractId <= 0 {
      return;
    }
    let i = ArraySize(this.m_encounters) - 1;
    while i >= 0 {
      let enc = this.m_encounters[i];
      if enc.contractId == contractId {
        enc.closed = true;
        ArrayClear(enc.spawnQueue);
        ArrayClear(enc.spawnAttempts);
        for u in enc.units {
          this.DespawnUnit(u);
        }
        ArrayClear(enc.units);
        NcBountyClearPlan(contractId);
        ArrayErase(this.m_encounters, i);
        return;
      }
      i -= 1;
    }
    NcBountyClearPlan(contractId);
  }

  // A streamed warrant crew can pursue V past the authored encounter radius.
  public final func IsInsideLiveEncounter(pos: Vector4) -> Bool {
    for enc in this.m_encounters {
      if ArraySize(enc.units)
        > 0
        && Vector4.Distance(pos, enc.site) <= this.StreamInRadius() {
        return true;
      }
    }
    return false;
  }
}

private func NeonAscendancy_IsBountyUnitDown(obj: ref<GameObject>) -> Bool {
  if obj.IsDead() || ScriptedPuppet.IsDefeated(obj) {
    return true;
  }
  let puppet = obj as ScriptedPuppet;
  return IsDefined(puppet) && puppet.IsIncapacitated();
}

private func NeonAscendancy_IsOnScreen(game: GameInstance, obj: ref<GameObject>) -> Bool {
  let cam = GameInstance.GetCameraSystem(game);
  return IsDefined(cam) && cam.IsInCameraFrustum(obj, 1.8, 0.6);
}

private func NeonAscendancy_GiveBountyEddies(game: GameInstance, player: ref<PlayerPuppet>, amount: Int64) -> Void {
  let ts = GameInstance.GetTransactionSystem(game);
  if amount <= 0l || !IsDefined(ts) {
    return;
  }
  let remaining = amount;
  while remaining > 0l {
    let chunk = remaining > 2147483647l ? 2147483647 : Cast<Int32>(remaining);
    ts.GiveItem(player, MarketSystem.Money(), chunk);
    remaining -= Cast<Int64>(chunk);
  }
}

public func NeonAscendancy_BountyEncounters(game: GameInstance) -> ref<NeonAscendancy_BountyEncounterSystem> {
  if !GameInstance.IsValid(game) {
    return null;
  }
  return GameInstance
    .GetScriptableSystemsContainer(game)
    .Get(n"NeonAscendancy.Gameplay.NeonAscendancy_BountyEncounterSystem") as NeonAscendancy_BountyEncounterSystem;
}

private func NeonAscendancy_IsBountyCombatant(target: wref<GameObject>) -> Bool {
  return IsDefined(target)
    && NcBountyIsEntity(Cast<Uint64>(EntityID.GetHash(target.GetEntityID())));
}

// Prevention tracks direct damage and combat-start requests independently.
@wrapMethod(PreventionSystem)
public final static func ShouldPreventionSystemReactToAttack(target: wref<GameObject>, attackTime: Float, istargetDefeated: Bool) -> Bool {
  if NeonAscendancy_IsBountyCombatant(target) {
    return false;
  }
  return wrappedMethod(target, attackTime, istargetDefeated);
}

@wrapMethod(PreventionSystem)
public final static func ShouldPreventionSystemReactToDamageDealt(puppet: wref<ScriptedPuppet>) -> Bool {
  if NeonAscendancy_IsBountyCombatant(puppet) {
    return false;
  }
  return wrappedMethod(puppet);
}

@wrapMethod(PreventionSystem)
public final static func ShouldPreventionSystemReactToCombat(puppet: wref<ScriptedPuppet>) -> Bool {
  if NeonAscendancy_IsBountyCombatant(puppet) {
    return false;
  }
  return wrappedMethod(puppet);
}

// Ambient gunfire reports have no victim. Filter them at the AI source,
// leaving vehicle crimes and direct damage to civilians and police to vanilla.
@wrapMethod(CallPolice)
protected func Activate(context: ScriptExecutionContext) -> Void {
  let witness = ScriptExecutionContext.GetOwner(context);
  if IsDefined(witness) {
    let game = witness.GetGame();
    let bounties = NeonAscendancy_BountyEncounters(game);
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    if IsDefined(bounties)
      && IsDefined(player)
      && bounties.IsInsideLiveEncounter(player.GetWorldPosition()) {
      return;
    }
  }
  wrappedMethod(context);
}

// Kiroshi Scanner Sync: when V scans an active NCPD warrant target, push the
// exact warrant name, reward, Street Cred, wanted stars, and felony charges
// from the NCPD CAD SMS straight into the vanilla scanner blackboard chunks.
@wrapMethod(NPCPuppet)
public const func CompileScannerChunks() -> Bool {
  let ok = wrappedMethod();
  let entityHash = Cast<Uint64>(EntityID.GetHash(this.GetEntityID()));
  let contractId = NcBountyGetTargetContractByEntity(entityHash);
  if contractId <= 0 {
    return ok;
  }
  let bb = GameInstance
    .GetBlackboardSystem(this.GetGame())
    .Get(GetAllBlackboardDefs().UI_ScannerModules);
  if !IsDefined(bb) {
    return ok;
  }
  let targetName = NcBountyGetTargetName(contractId);
  if StrLen(targetName) > 0 {
    let nameChunk = new ScannerName();
    nameChunk.Set(targetName);
    bb
      .SetVariant(GetAllBlackboardDefs().UI_ScannerModules.ScannerName, ToVariant(nameChunk));
  }
  let charges = NcBountyGetCharges(contractId);
  let bountyUI: BountyUI;
  bountyUI.issuedBy = "NCPD";
  bountyUI.moneyReward = NcBountyGetRewardEddies(contractId);
  bountyUI.streetCredReward = NcBountyGetStreetCred(contractId);
  bountyUI.level = Clamp(NcBountyGetTier(contractId) + 1, 1, 5);
  bountyUI.hasAccess = true;
  for charge in charges {
    ArrayPush(bountyUI.transgressions, charge);
  }
  let bountyChunk = new ScannerBountySystem();
  bountyChunk.Set(bountyUI);
  bb
    .SetVariant(
      GetAllBlackboardDefs().UI_ScannerModules.ScannerBountySystem,
      ToVariant(bountyChunk)
    );
  return ok;
}

// Vanilla ScannerBountySystemGameController passes transgression strings through
// GetLocalizedText(), which returns "" for custom plain-text NCPD felony charges.
// Fall back to the literal charge text whenever a custom warrant charge is present.
@wrapMethod(ScannerBountySystemGameController)
protected cb func OnBountySystemChanged(value: Variant) -> Bool {
  let res = wrappedMethod(value);
  if !this.IsNPC() || !this.m_isAlive {
    return res;
  }
  let bountyData = FromVariant<ref<ScannerBountySystem>>(value);
  if !IsDefined(bountyData) {
    return res;
  }
  let bountyStruct = bountyData.GetBounty();
  if !bountyStruct.hasAccess || ArraySize(bountyStruct.transgressions) == 0 {
    return res;
  }
  let hasCustom = false;
  let joined = "";
  let i = 0;
  let limit = ArraySize(bountyStruct.transgressions);
  while i < limit {
    let raw = bountyStruct.transgressions[i];
    let loc = GetLocalizedText(raw);
    if Equals(loc, "") && StrLen(raw) > 0 {
      hasCustom = true;
      joined += raw;
    } else {
      joined += loc;
    }
    if i + 1 < limit {
      joined += "; ";
    }
    i += 1;
  }
  if hasCustom {
    inkWidgetRef.SetVisible(this.m_transgressionsWidget, true);
    inkTextRef.SetText(this.m_transgressions, joined);
  }
  return res;
}

