module NeonAscendancy.Gameplay

import NeonAscendancy.Core.*
import NeonAscendancy.Persistence.*

// Mirrors neon::sim::ObjectiveMode (native/lib/sim/contract_runner.hpp).
// Bounty (P-06): an NCPD warrant at a hustle site; BountyEncounterSystem owns its payout.
enum NeonAscendancy_ObjectiveMode {
  Battle = 0,
  Infiltrate = 1,
  Eliminate = 2,
  Deliver = 3,
  Stabilize = 4,
  Bounty = 5,
  EliminateInformant = 6,
}

// 5 is reserved for Bounty (NCPD bounties).
// Mirrors neon::sim::BattleVerdict.
enum NeonAscendancy_BattleVerdict {
  None = 0,
  Pending = 1,
  EmployerWon = 2,
  EmployerLost = 3,
  Aborted = 4,
}

// Attached to runtime pins so map and HUD controllers can identify them without a global registry.
public class NeonAscendancy_ContractPin extends MappinScriptData {
  public let contractId: Int32;
  public let tracked: Bool;
  public let id: NewMappinID;
  public let groupCount: Int32;
  public let groupLeader: Int32;

  public func IsActive() -> Bool {
    return this.contractId == 0 || NcContractGetStatus(this.contractId) == 1;
  }
}

public func NeonAscendancy_GetContractPin(mappin: wref<IMappin>) -> ref<NeonAscendancy_ContractPin> {
  if !IsDefined(mappin) {
    return null;
  }
  // The base visibility hooks also run on native map pins whose script data
  // is unavailable during map startup. Only our objective variants can carry it.
  switch mappin.GetVariant() {
    case gamedataMappinVariant.Zzz06_NCPDGigVariant:
    case gamedataMappinVariant.HuntForPsychoVariant:
    case gamedataMappinVariant.Zzz09_CourierSandboxActivityVariant:
    case gamedataMappinVariant.SabotageVariant:
    case gamedataMappinVariant.QuestGiverVariant:
      let data: ref<MappinScriptData> = mappin.GetScriptData();
      return data as NeonAscendancy_ContractPin;
  }
  return null;
}

// Live progress of one objective. Transient: a reload starts a fresh run of the job.
private class NeonAscendancy_RunnerObjective {
  public let contractId: Int32;
  public let opId: Int32;
  public let mode: NeonAscendancy_ObjectiveMode;
  public let nodeId: Int32;
  public let title: String;
  public let point: Vector4;
  public let area: Vector4;
  public let radius: Float;
  public let seen: Bool;
  public let closed: Bool;
  public let inPerimeter: Bool;
  public let discovered: Bool;
  public let participated: Bool;
  public let pin: ref<NeonAscendancy_ContractPin>;
  public let holdSeconds: Float;
  public let hostilesWarned: Bool;
  public let bossGeneration: Int32;
  public let informantGeneration: Int32;
  // neon::sim::ContractKind of the job; picks the upload HUD copy.
  public let subtype: Int32;
}

private class NeonAscendancy_ContractRunnerTick extends DelayCallback {
  public let m_system: wref<NeonAscendancy_ContractRunnerSystem>;
  public let m_generation: Int32;

  public func Call() -> Void {
    if IsDefined(this.m_system) {
      this.m_system.OnTick(this.m_generation);
    }
  }
}

// Runs V's accepted contracts and in-world covert ops in Night City: one waypoint on the
// tracked objective, completion checks for every objective, outcomes back to the sim and
// eddies into V's wallet. Ticks only while objectives exist; Wake() restarts it.
public class NeonAscendancy_ContractRunnerSystem extends ScriptableSystem {
  private let m_objectives: array<ref<NeonAscendancy_RunnerObjective>>;
  private let m_trackedContract: Int32;
  private let m_trackedOp: Int32;
  private let m_tickPending: Bool;
  private let m_generation: Int32;

  private const final func TickSeconds() -> Float {
    return 1.0;
  }

  private const final func HoldSeconds() -> Float {
    return 4.0;
  }

  private const final func CalmSeconds() -> Float {
    return 9.0;
  }

  // Extra metres around a node's area radius where V counts as on site (seen, fighting).
  private const final func PerimeterMargin() -> Float {
    return 30.0;
  }

  public func OnDetach() -> Void {
    this.m_generation += 1;
    this.m_tickPending = false;
    for objective in this.m_objectives {
      this.ClearPin(this.GetGameInstance(), objective);
    }
    ArrayClear(this.m_objectives);
    this.m_trackedContract = 0;
    this.m_trackedOp = 0;
  }

  // Refresh soon: a contract was accepted, an op launched, or a session started.
  public final func Wake() -> Void {
    this.ScheduleTick(0.1);
  }

  public final func TrackContract(contractId: Int32) -> Void {
    if contractId <= 0 || NcContractGetStatus(contractId) != 1 {
      return;
    }
    this.m_trackedContract = contractId;
    this.m_trackedOp = 0;
    this.PrepareMap();
    this.Wake();
  }

  public final func OnContractAbandoned(contractId: Int32) -> Void {
    if contractId <= 0 {
      return;
    }
    const game = this.GetGameInstance();
    for objective in this.m_objectives {
      if objective.contractId == contractId {
        objective.closed = true;
        this.ClearPin(game, objective);
      }
    }
    if this.m_trackedContract == contractId {
      this.m_trackedContract = 0;
    }
    this.Refresh();
    this.SyncPins(game);
  }

  public final func PrepareMap() -> Void {
    this.Refresh();
    this.SyncPins(this.GetGameInstance());
  }

  public final func ContractGroup(contractId: Int32) -> array<Int32> {
    let leader = contractId;
    for objective in this.m_objectives {
      if objective.contractId == contractId && IsDefined(objective.pin) {
        leader = objective.pin.groupLeader;
      }
    }
    let ids: array<Int32>;
    for objective in this.m_objectives {
      if objective.contractId
        > 0
        && IsDefined(objective.pin)
        && objective.pin.groupLeader == leader
        && objective.pin.IsActive() {
        ArrayPush(ids, objective.contractId);
      }
    }
    return ids;
  }

  public final func NextContractInGroup(contractId: Int32) -> Int32 {
    let group = this.ContractGroup(contractId);
    let count = ArraySize(group);
    if count <= 1 {
      return contractId;
    }
    let idx = ArrayFindFirst(group, this.m_trackedContract);
    if idx >= 0 {
      return group[(idx + 1) % count];
    }
    return group[0];
  }

  public final func OnTick(generation: Int32) -> Void {
    if generation != this.m_generation {
      return;
    }
    this.m_tickPending = false;
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    this.Refresh();
    if ArraySize(this.m_objectives) == 0 {
      return;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject() as PlayerPuppet;
    if IsDefined(player) {
      for objective in this.m_objectives {
        if !objective.closed {
          this.Advance(game, player, objective);
        }
      }
    }
    this.SyncPins(game);
    this.ScheduleTick(this.TickSeconds());
  }

  private final func ScheduleTick(delay: Float) -> Void {
    if this.m_tickPending {
      return;
    }
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    let ds = GameInstance.GetDelaySystem(game);
    if !IsDefined(ds) {
      return;
    }
    let cb = new NeonAscendancy_ContractRunnerTick();
    cb.m_system = this;
    cb.m_generation = this.m_generation;
    ds.DelayCallback(cb, delay, false);
    this.m_tickPending = true;
  }

  // Reconcile with the sim: keep progress for objectives still live, add new ones, drop the rest.
  private final func Refresh() -> Void {
    for objective in this.m_objectives {
      objective.seen = false;
    }
    let game = this.GetGameInstance();
    let seconds = GameTime.GetSeconds(GameInstance.GetTimeSystem(game).GetGameTime());
    for contractId in NcRunnerContractIds() {
      if NcContractGetExpiresInSec(contractId, seconds) > 0 {
        this.Keep(contractId, 0);
      }
    }
    for opId in NcRunnerInWorldOpIds() {
      this.Keep(0, opId);
    }
    let live: array<ref<NeonAscendancy_RunnerObjective>>;
    for objective in this.m_objectives {
      if objective.seen {
        ArrayPush(live, objective);
      } else {
        this.ClearPin(game, objective);
      }
    }
    this.m_objectives = live;
  }

  private final func Keep(contractId: Int32, opId: Int32) -> Void {
    for objective in this.m_objectives {
      if objective.contractId == contractId && objective.opId == opId {
        objective.seen = true;
        return;
      }
    }
    const mode = NcRunnerObjectiveMode(contractId, opId);
    const point = NcRunnerObjectivePoint(contractId, opId);
    if mode < 0 || point.W <= 0.0 {
      return;
    }
    let objective = new NeonAscendancy_RunnerObjective();
    objective.contractId = contractId;
    objective.opId = opId;
    objective.mode = IntEnum<NeonAscendancy_ObjectiveMode>(mode);
    objective.nodeId = NcRunnerObjectiveNode(contractId, opId);
    objective.title = (contractId > 0 ? NcContractGetTitle(contractId) : NcRunnerOpTitle(opId));
    objective.point = Vector4(point.X, point.Y, point.Z, 1.0);
    objective.radius = point.W;
    objective.area = Vector4(
      NcGarrisonGetNodeAreaX(objective.nodeId),
      NcGarrisonGetNodeAreaY(objective.nodeId),
      NcGarrisonGetNodeAreaZ(objective.nodeId),
      1.0
    );
    // P-06: a bounty has no node; its area is the hustle site itself.
    if Equals(objective.mode, NeonAscendancy_ObjectiveMode.Bounty) {
      objective.area = objective.point;
    }
    objective.bossGeneration = NcRunnerNodeBossGeneration(objective.nodeId);
    objective.informantGeneration = NcRunnerNodeInformantGeneration(objective.nodeId);
    objective.subtype = NcRunnerObjectiveSubtype(contractId, opId);
    objective.seen = true;
    ArrayPush(this.m_objectives, objective);
  }

  private final func Advance(
    game: GameInstance,
    player: ref<PlayerPuppet>,
    objective: ref<NeonAscendancy_RunnerObjective>
  ) -> Void {
    const pos = player.GetWorldPosition();
    const toArea = NeonAscendancy_RunnerDistance(pos, objective.area);
    const toPoint = NeonAscendancy_RunnerDistance(pos, objective.point);
    const onSite = toArea <= objective.radius + this.PerimeterMargin();
    if onSite && !objective.inPerimeter {
      NeonAscendancy_ShowHudNotice(game, s"OBJECTIVE ZONE: \(objective.title)");
    }
    objective.inPerimeter = onSite;
    if onSite && player.IsInCombat() && !objective.discovered {
      objective.discovered = true;
      if Equals(objective.mode, NeonAscendancy_ObjectiveMode.Infiltrate)
        || Equals(objective.mode, NeonAscendancy_ObjectiveMode.Eliminate)
        || Equals(objective.mode, NeonAscendancy_ObjectiveMode.EliminateInformant) {
        NeonAscendancy_ShowHudNotice(game, "You\'ve been made. The job is loud now.");
      }
    }
    switch objective.mode {
      case NeonAscendancy_ObjectiveMode.Battle:
        this.AdvanceBattle(game, objective, onSite);
        break;
      case NeonAscendancy_ObjectiveMode.Infiltrate:
        this.AdvanceUpload(game, objective, toPoint);
        break;
      case NeonAscendancy_ObjectiveMode.Eliminate:
        this.AdvanceElimination(game, objective, onSite);
        break;
      case NeonAscendancy_ObjectiveMode.Deliver:
        if toPoint <= 15.0 {
          this.Close(game, objective, true);
        }
        break;
      case NeonAscendancy_ObjectiveMode.Stabilize:
        this.AdvanceStabilize(game, player, objective, toArea);
        break;
      case NeonAscendancy_ObjectiveMode.EliminateInformant:
        this.AdvanceInformant(game, objective, onSite);
        break;
      case NeonAscendancy_ObjectiveMode.Bounty:
        // Pin only: BountyEncounterSystem closes the warrant (Option B payout).
        break;
    }
  }

  // The sim battle decides the outcome (L30.1); V must have been in the fight.
  private final func AdvanceBattle(
    game: GameInstance,
    objective: ref<NeonAscendancy_RunnerObjective>,
    onSite: Bool
  ) -> Void {
    const verdict = IntEnum<NeonAscendancy_BattleVerdict>(NcRunnerContractVerdict(objective.contractId));
    if Equals(verdict, NeonAscendancy_BattleVerdict.Pending) {
      if onSite && !objective.participated {
        objective.participated = true;
        NeonAscendancy_ShowHudNotice(game, s"In the fight: \(objective.title)");
      }
      return;
    }
    if !objective.participated {
      return;
    }
    if Equals(verdict, NeonAscendancy_BattleVerdict.EmployerWon) {
      this.Close(game, objective, true);
    } else if Equals(verdict, NeonAscendancy_BattleVerdict.EmployerLost) {
      this.Close(game, objective, false);
    }
  }

  private final func AdvanceUpload(
    game: GameInstance,
    objective: ref<NeonAscendancy_RunnerObjective>,
    toPoint: Float
  ) -> Void {
    if toPoint <= 7.0 {
      objective.holdSeconds += this.TickSeconds();
      if objective.holdSeconds >= this.HoldSeconds() {
        this.Close(game, objective, true);
        return;
      }
      const done = RoundF(objective.holdSeconds);
      const total = RoundF(this.HoldSeconds());
      const label = NeonAscendancy_RunnerUploadLabel(objective.subtype);
      NeonAscendancy_ShowHudNotice(game, s"\(label)... \(done)/\(total)s");
    } else if objective.holdSeconds > 0.0 && toPoint > 9.0 {
      objective.holdSeconds = 0.0;
      NeonAscendancy_ShowHudNotice(game, "Connection dropped. Get back to the terminal.");
    }
  }

  // The marked informant must go down while V is on site; the node boss is not the target.
  private final func AdvanceInformant(
    game: GameInstance,
    objective: ref<NeonAscendancy_RunnerObjective>,
    onSite: Bool
  ) -> Void {
    const generation = NcRunnerNodeInformantGeneration(objective.nodeId);
    if generation == objective.informantGeneration {
      return;
    }
    if generation > objective.informantGeneration && onSite {
      this.Close(game, objective, true);
      return;
    }
    // The informant fell elsewhere (or the garrison reset): the next marked informant is the job.
    objective.informantGeneration = generation;
  }

  private final func AdvanceElimination(
    game: GameInstance,
    objective: ref<NeonAscendancy_RunnerObjective>,
    onSite: Bool
  ) -> Void {
    const generation = NcRunnerNodeBossGeneration(objective.nodeId);
    if generation == objective.bossGeneration {
      return;
    }
    if generation > objective.bossGeneration && onSite {
      this.Close(game, objective, true);
      return;
    }
    // Someone else got the boss (or the garrison reset): the job moves to the successor.
    objective.bossGeneration = generation;
  }

  private final func AdvanceStabilize(
    game: GameInstance,
    player: ref<PlayerPuppet>,
    objective: ref<NeonAscendancy_RunnerObjective>,
    toArea: Float
  ) -> Void {
    if toArea > objective.radius {
      if objective.holdSeconds > 0.0 {
        objective.holdSeconds = 0.0;
        NeonAscendancy_ShowHudNotice(game, "Left the area. Stabilization reset.");
      }
      return;
    }
    if player.IsInCombat() {
      objective.holdSeconds = 0.0;
      if !objective.hostilesWarned {
        objective.hostilesWarned = true;
        NeonAscendancy_ShowHudNotice(game, "Clear the hostiles to calm the area.");
      }
      return;
    }
    objective.hostilesWarned = false;
    objective.holdSeconds += this.TickSeconds();
    if objective.holdSeconds >= this.CalmSeconds() {
      this.Close(game, objective, true);
      return;
    }
    const done = RoundF(objective.holdSeconds);
    const total = RoundF(this.CalmSeconds());
    NeonAscendancy_ShowHudNotice(game, s"Stabilizing the area... \(done)/\(total)s");
  }

  // Hand the outcome to the sim. A refused close (save failure, sim already moved on) stops
  // this run instead of retrying every tick.
  private final func Close(
    game: GameInstance,
    objective: ref<NeonAscendancy_RunnerObjective>,
    success: Bool
  ) -> Void {
    objective.closed = true;
    const seconds = GameTime.GetSeconds(GameInstance.GetTimeSystem(game).GetGameTime());
    const style = objective.discovered ? "made" : "ghosted";
    if objective.contractId > 0 {
      const id = objective.contractId;
      const paid = NcContractComplete(id, success, objective.discovered, seconds);
      if paid < 0l {
        NeonAscendancy_ShowHudNotice(game, s"Contract could not be closed: \(objective.title)");
      } else if success {
        NeonAscendancy_GiveRunnerEddies(game, paid);
        NeonAscendancy_RollExpertIconicReward(game, id, Clamp(NcContractGetDifficulty(id), 1, 5));
        let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject() as PlayerPuppet;
        let xp = NeonAscendancy_AwardContractXP(player, id);
        let line = s"CONTRACT COMPLETE: \(objective.title) | +E$ \(paid) | +\(xp) XP | \(style)";
        if NcContractGetChannel(id) == 1 {
          const bonus = RoundF(NcHubContractPerformanceBonus(id));
          line += s" | +\(bonus) performance";
        }
        NeonAscendancy_ShowHudNotice(game, line);
      } else {
        NeonAscendancy_ShowHudNotice(game, s"CONTRACT FAILED: \(objective.title)");
      }
    } else {
      const refused = NcEspionageResolveInWorldOp(objective.opId, success, objective.discovered, seconds);
      if NotEquals(refused, "") {
        NeonAscendancy_ShowHudNotice(game, s"Operation could not be closed: \(refused)");
      } else if success {
        NeonAscendancy_ShowHudNotice(game, s"COVERT OP COMPLETE: \(objective.title) | \(style)");
      } else {
        NeonAscendancy_ShowHudNotice(game, s"COVERT OP FAILED: \(objective.title)");
      }
    }
    let anchor = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
    if IsDefined(anchor) {
      anchor.SyncPublishedRevision();
    }
  }

  private final func PinVariant(mode: NeonAscendancy_ObjectiveMode) -> gamedataMappinVariant {
    switch mode {
      case NeonAscendancy_ObjectiveMode.Bounty:
        return gamedataMappinVariant.Zzz06_NCPDGigVariant;
      case NeonAscendancy_ObjectiveMode.Battle:
      case NeonAscendancy_ObjectiveMode.Eliminate:
      case NeonAscendancy_ObjectiveMode.EliminateInformant:
        return gamedataMappinVariant.HuntForPsychoVariant;
      case NeonAscendancy_ObjectiveMode.Deliver:
        return gamedataMappinVariant.Zzz09_CourierSandboxActivityVariant;
      case NeonAscendancy_ObjectiveMode.Infiltrate:
        return gamedataMappinVariant.SabotageVariant;
    }
    return gamedataMappinVariant.QuestGiverVariant;
  }

  private final func SyncPins(game: GameInstance) -> Void {
    if !GameInstance.IsValid(game) {
      return;
    }
    let ms = GameInstance.GetMappinSystem(game);
    if !IsDefined(ms) {
      return;
    }
    let hasTracked = false;
    let standalone: ref<NeonAscendancy_RunnerObjective>;
    for objective in this.m_objectives {
      if !objective.closed {
        if objective.contractId == 0 && !IsDefined(standalone) {
          standalone = objective;
        }
        if objective.contractId
          == this.m_trackedContract
          && objective.opId == this.m_trackedOp {
          hasTracked = true;
        }
      }
    }
    if !hasTracked {
      this.m_trackedContract = 0;
      this.m_trackedOp = (IsDefined(standalone) ? standalone.opId : 0);
    }
    for objective in this.m_objectives {
      if objective.closed {
        this.ClearPin(game, objective);
      } else {
        let tracked = objective.contractId
          == this.m_trackedContract
          && objective.opId == this.m_trackedOp;
        if !IsDefined(objective.pin) {
          let pin = new NeonAscendancy_ContractPin();
          pin.contractId = objective.contractId;
          pin.tracked = tracked;
          pin.groupLeader = objective.contractId;
          pin.groupCount = 1;
          let data: MappinData;
          data.mappinType = t"Mappins.QuestStaticMappinDefinition";
          data.variant = this.PinVariant(objective.mode);
          data.active = true;
          data.visibleThroughWalls = true;
          data.debugCaption = objective.title;
          data.scriptData = pin;
          let id = ms.RegisterMappin(data, objective.point);
          if id.value != 0ul {
            pin.id = id;
            objective.pin = pin;
            NcLogInfo(
              s"ContractMapDiag: registered contract=\(pin.contractId) pin=\(id.value) variant=\(EnumInt(data.variant))"
            );
          }
        } else {
          objective.pin.tracked = tracked;
        }
      }
    }
    this.GroupContractPins();
  }

  private func GroupContractPins() -> Void {
    // Group only close, colocated objectives. A tracked pin leads its group so
    // the map badge and native route are bound to the same exact objective.
    let leaders: array<ref<NeonAscendancy_RunnerObjective>>;
    for objective in this.m_objectives {
      if IsDefined(objective.pin) {
        objective.pin.groupCount = 1;
        objective.pin.groupLeader = objective.contractId;
        if objective.contractId > 0 && objective.pin.tracked {
          ArrayPush(leaders, objective);
        }
      }
    }
    for objective in this.m_objectives {
      if objective.contractId
        <= 0
        || !IsDefined(objective.pin)
        || objective.pin.tracked {
        continue;
      }
      for leader in leaders {
        if NeonAscendancy_ContractPinsOverlap(leader.point, objective.point) {
          leader.pin.groupCount += 1;
          objective.pin.groupLeader = leader.contractId;
          break;
        }
      }
      if objective.pin.groupLeader == objective.contractId {
        ArrayPush(leaders, objective);
      }
    }
  }

  private final func ClearPin(game: GameInstance, objective: ref<NeonAscendancy_RunnerObjective>) -> Void {
    if !IsDefined(objective.pin) {
      return;
    }
    if GameInstance.IsValid(game) {
      let ms = GameInstance.GetMappinSystem(game);
      if IsDefined(ms) {
        let trackedId = ms.GetManuallyTrackedMappinID();
        let pinId = objective.pin.id;
        if trackedId.value == pinId.value {
          ms.UntrackMappin();
        }
        ms.UnregisterMappin(objective.pin.id);
      }
    }
    objective.pin = null;
  }
}

// Upload progress copy per neon::sim::ContractKind.
private func NeonAscendancy_RunnerUploadLabel(subtype: Int32) -> String {
  switch subtype {
    case 2:
      return "Planting wiretap daemon";
    case 3:
      return "Overloading relay controls";
    case 4:
      return "Exfiltrating R&D schematics";
    case 5:
      return "Copying the dossier";
    case 10:
      return "Mapping patrol rotations";
    case 13:
      return "Pulling the whistleblower archive";
    case 15:
      return "Purging black-box logs";
  }
  return "Uploading payload";
}

private func NeonAscendancy_RunnerDistance(a: Vector4, b: Vector4) -> Float {
  const dx = a.X - b.X;
  const dy = a.Y - b.Y;
  const dz = a.Z - b.Z;
  return SqrtF(dx * dx + dy * dy + dz * dz);
}

public func NeonAscendancy_AwardContractXP(player: ref<PlayerPuppet>, id: Int32) -> Int32 {
  if !IsDefined(player) {
    return 0;
  }
  let dev = PlayerDevelopmentSystem.GetData(player);
  let xp = NeonAscendancy_ContractXP(NcContractGetDifficulty(id));
  if !IsDefined(dev) || xp <= 0 {
    return 0;
  }
  dev
    .AddExperience(xp, gamedataProficiencyType.Level, telemetryLevelGainReason.Gameplay);
  return xp;
}

private func NeonAscendancy_GiveRunnerEddies(game: GameInstance, amount: Int64) -> Void {
  let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
  let ts = GameInstance.GetTransactionSystem(game);
  if amount <= 0l || !IsDefined(player) || !IsDefined(ts) {
    return;
  }
  let remaining = amount;
  while remaining > 0l {
    let chunk = remaining > 2147483647l ? 2147483647 : Cast<Int32>(remaining);
    ts.GiveItem(player, MarketSystem.Money(), chunk);
    remaining -= Cast<Int64>(chunk);
  }
}

public func NeonAscendancy_ContractRunner(game: GameInstance) -> ref<NeonAscendancy_ContractRunnerSystem> {
  if !GameInstance.IsValid(game) {
    return null;
  }
  return GameInstance
    .GetScriptableSystemsContainer(game)
    .Get(n"NeonAscendancy.Gameplay.NeonAscendancy_ContractRunnerSystem") as NeonAscendancy_ContractRunnerSystem;
}

// Hub entry point: track a contract (0 just wakes the runner after an op launch).
public func NeonAscendancy_TrackContract(player: wref<GameObject>, contractId: Int32) -> Void {
  if !IsDefined(player) {
    return;
  }
  let runner = NeonAscendancy_ContractRunner(player.GetGame());
  if IsDefined(runner) {
    if contractId > 0 {
      runner.TrackContract(contractId);
    } else {
      runner.Wake();
    }
  }
}

// Hub entry point: clear pins, untrack GPS, and despawn any live bounty crew immediately on abandon.
public func NeonAscendancy_OnContractAbandoned(player: wref<GameObject>, contractId: Int32) -> Void {
  if !IsDefined(player) || contractId <= 0 {
    return;
  }
  let game = player.GetGame();
  let runner = NeonAscendancy_ContractRunner(game);
  if IsDefined(runner) {
    runner.OnContractAbandoned(contractId);
  }
  let bounties = NeonAscendancy_BountyEncounters(game);
  if IsDefined(bounties) {
    bounties.OnContractAbandoned(contractId);
  }
}

private func NeonAscendancy_ContractPinsOverlap(left: Vector4, right: Vector4) -> Bool {
  return Vector4.Distance(left, right) < 12.0;
}

// These controllers also render ordinary game pins. Only apply the tracking rule to ours.
@wrapMethod(QuestMappinController)
private func UpdateVisibility() -> Void {
  wrappedMethod();
  let pin = NeonAscendancy_GetContractPin(this.GetMappin());
  if IsDefined(pin) && (!pin.tracked || !pin.IsActive()) {
    this.SetRootVisible(false);
  }
}

@wrapMethod(BaseMinimapMappinController)
protected cb func OnUpdate() -> Bool {
  let result = wrappedMethod();
  let pin = NeonAscendancy_GetContractPin(this.GetMappin());
  if IsDefined(pin) {
    let root = this.GetRootWidget();
    if IsDefined(root) {
      root.SetVisible(pin.tracked && pin.IsActive());
    }
  }
  return result;
}

