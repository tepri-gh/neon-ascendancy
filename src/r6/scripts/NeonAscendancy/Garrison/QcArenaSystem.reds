module NeonAscendancy.Garrison

import NeonAscendancy.Core.*

// S18 QC: a controlled two-squad fight off-road in the Badlands. The raid's
// attackers never fought back in the server room even with both attitude
// groups hostile (Assault.Relation scavengers/tygerClaws), while the guards
// fought them. This takes the lift, the basement and the garrison out: two
// squads spawn 15 m apart through the plugin spawner, get the raid's hostility
// setup (per-agent attitude both ways, mutual threat, group relation for the
// fight), receive no commands, and the log says who fights and who goes down.
private class NeonAscendancy_QcArenaTickCallback extends DelayCallback {
  public let m_system: wref<NeonAscendancy_QcArenaSystem>;

  public func Call() -> Void {
    if IsDefined(this.m_system) {
      this.m_system.OnArenaTick();
    }
  }
}

private class NeonAscendancy_QcArenaUnit {
  public let m_side: Int32;
  public let m_entityId: EntityID;
  public let m_unit: wref<GameObject>;
  public let m_downCounted: Bool;
}

public class NeonAscendancy_QcArenaSystem extends ScriptableSystem {
  // Phase: 0 idle, 1 spawning, 2 fighting, 3 done.
  private let m_phase: Int32;
  private let m_ticks: Int32;
  private let m_keyA: String;
  private let m_keyB: String;
  private let m_units: array<ref<NeonAscendancy_QcArenaUnit>>;
  private let m_downsA: Int32;
  private let m_downsB: Int32;
  private let m_combatPeakA: Int32;
  private let m_combatPeakB: Int32;
  private let m_summary: String;
  private let m_relSet: Bool;
  private let m_groupA: CName;
  private let m_groupB: CName;
  private let m_prevAB: EAIAttitude;
  private let m_prevBA: EAIAttitude;

  // Squad centres around the vanilla standing spots at (1547.4, -1978.6, 73.6),
  // 576 m from the nearest road; the QC step puts V between them.
  private final func SquadCentre(side: Int32) -> Vector4 {
    if side == 0 {
      return Vector4(1546.0, -1972.0, 74.4, 1.0);
    }
    return Vector4(1556.0, -1984.0, 74.2, 1.0);
  }

  // variant: "scav_vs_tyger" or "mox_vs_scav" (side A, side B). The Mox have
  // no vanilla attitude group; theirs is our TweakXL record, so that pairing
  // proves a custom group fights.
  public final func StartQcCombatArena(variant: String) -> Bool {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || this.m_phase == 1 || this.m_phase == 2 {
      return false;
    }
    if Equals(variant, "mox_vs_scav") {
      this.m_keyA = "TheMox";
      this.m_keyB = "Scavengers";
    } else {
      this.m_keyA = "Scavengers";
      this.m_keyB = "TygerClaws";
    }
    this.Clear(game);
    let side = 0;
    while side < 2 {
      const key = side == 0 ? this.m_keyA : this.m_keyB;
      const c = this.SquadCentre(side);
      let i = 0;
      while i < 4 {
        const x = c.X + Cast<Float>(i % 2) * 1.6;
        const y = c.Y + Cast<Float>(i / 2) * 1.6;
        const eid = NcSpawnCharacter(s"Character.NA_\(key)_GuardRanged_Low", x, y, c.Z, 0.0);
        if EntityID.IsDefined(eid) {
          let u = new NeonAscendancy_QcArenaUnit();
          u.m_side = side;
          u.m_entityId = eid;
          ArrayPush(this.m_units, u);
        }
        i += 1;
      }
      side += 1;
    }
    this.m_phase = 1;
    this.m_ticks = 0;
    this.m_summary = s"Running: spawning \(this.m_keyA) vs \(this.m_keyB) (\(ArraySize(this.m_units)) requested)";
    NcLogInfo(
      s"Arena.Start: a=\(this.m_keyA) b=\(this.m_keyB) requested=\(ArraySize(this.m_units))"
    );
    this.ScheduleTick(game);
    return true;
  }

  public const final func GetQcCombatArenaStatus() -> String {
    return StrLen(this.m_summary) > 0 ? this.m_summary : "Idle";
  }

  public final func OnArenaTick() -> Void {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || this.m_phase == 0 || this.m_phase == 3 {
      return;
    }
    this.m_ticks += 1;
    if this.m_phase == 1 {
      let resolved = 0;
      for u in this.m_units {
        if !IsDefined(u.m_unit) {
          u.m_unit = GameInstance.FindEntityByID(game, u.m_entityId) as GameObject;
        }
        if IsDefined(u.m_unit) && IsDefined(u.m_unit.GetAttitudeAgent()) {
          resolved += 1;
        }
      }
      if resolved < ArraySize(this.m_units) && this.m_ticks < 10 {
        this.m_summary = s"Running: spawning \(resolved)/\(ArraySize(this.m_units))";
        this.ScheduleTick(game);
        return;
      }
      this.ApplyHostility(game);
      this.m_phase = 2;
      this.m_ticks = 0;
      NcLogInfo(s"Arena.Fight: resolved=\(resolved)/\(ArraySize(this.m_units))");
    }
    // Phase 2: watch the fight for 60 s (30 ticks of 2 s).
    this.CountDowns();
    const line = this.CombatLine(game);
    if this.m_ticks % 3 == 0 {
      NcLogInfo(s"Arena.Combat: tick=\(this.m_ticks) \(line)");
    }
    if this.m_ticks < 30 {
      this.m_summary = s"Running: \(this.m_keyA) vs \(this.m_keyB) \(line) downs_a=\(this.m_downsA) downs_b=\(this.m_downsB)";
      this.ScheduleTick(game);
      return;
    }
    // Both squads in combat and someone went down is a fight; a 4-0 rout
    // still is (Mox vs Scavengers ended downs 0/4 with both sides in combat).
    const bothFought = this.m_combatPeakA > 0 && this.m_combatPeakB > 0;
    const anyDown = this.m_downsA + this.m_downsB > 0;
    const fought = bothFought && anyDown ? "both" : anyDown || this.m_combatPeakA + this.m_combatPeakB > 0 ? "one_side" : "none";
    this.m_summary = s"Done: a=\(this.m_keyA) b=\(this.m_keyB) downs_a=\(this.m_downsA) downs_b=\(this.m_downsB) combat_peak_a=\(this.m_combatPeakA) combat_peak_b=\(this.m_combatPeakB) fought=\(fought)";
    NcLogInfo(s"Arena.Done: \(this.m_summary)");
    this.Clear(game);
    this.m_phase = 3;
  }

  // The raid's hostility setup, nothing more: per-agent attitude both ways,
  // each side a threat to the other, and the two groups hostile for the fight.
  private final func ApplyHostility(game: GameInstance) -> Void {
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    let paa: ref<AttitudeAgent>;
    if IsDefined(player) {
      paa = player.GetAttitudeAgent();
    }
    for a in this.m_units {
      if !IsDefined(a.m_unit) {
        continue;
      }
      let aa = a.m_unit.GetAttitudeAgent();
      if IsDefined(aa) && IsDefined(paa) {
        aa.SetAttitudeTowards(paa, EAIAttitude.AIA_Neutral);
      }
      for b in this.m_units {
        if b.m_side == a.m_side || !IsDefined(b.m_unit) {
          continue;
        }
        let ba = b.m_unit.GetAttitudeAgent();
        if IsDefined(aa) && IsDefined(ba) {
          aa.SetAttitudeTowards(ba, EAIAttitude.AIA_Hostile);
        }
        let ap = a.m_unit as ScriptedPuppet;
        if IsDefined(ap) {
          let tt = ap.GetTargetTrackerComponent();
          if IsDefined(tt) {
            tt
              .AddThreat(b.m_unit, true, b.m_unit.GetWorldPosition(), 1.0, -1.0, false);
          }
        }
      }
    }
    let attSys = GameInstance.GetAttitudeSystem(game);
    let ua = this.FirstUnit(0);
    let ub = this.FirstUnit(1);
    if IsDefined(attSys) && IsDefined(ua) && IsDefined(ub) {
      // The system's lookup by entity id answers None for an NPC whose
      // record names no real group (the old "scavengers"); log both reads so
      // that shows.
      this.m_groupA = attSys.GetAttitudeGroup(ua.GetEntityID());
      this.m_groupB = attSys.GetAttitudeGroup(ub.GetEntityID());
      let agentA: CName;
      let agentB: CName;
      let aaA = ua.GetAttitudeAgent();
      let aaB = ub.GetAttitudeAgent();
      if IsDefined(aaA) {
        agentA = aaA.GetAttitudeGroup();
      }
      if IsDefined(aaB) {
        agentB = aaB.GetAttitudeGroup();
      }
      if IsNameValid(this.m_groupA)
        && IsNameValid(this.m_groupB)
        && !Equals(this.m_groupA, this.m_groupB) {
        this.m_prevAB = attSys.GetAttitudeRelation(this.m_groupA, this.m_groupB);
        this.m_prevBA = attSys.GetAttitudeRelation(this.m_groupB, this.m_groupA);
        attSys
          .SetAttitudeRelation(this.m_groupA, this.m_groupB, EAIAttitude.AIA_Hostile);
        attSys
          .SetAttitudeRelation(this.m_groupB, this.m_groupA, EAIAttitude.AIA_Hostile);
        this.m_relSet = true;
      }
      NcLogInfo(
        s"Arena.Relation: a=\(NameToString(this.m_groupA)) b=\(NameToString(this.m_groupB)) agent_a=\(NameToString(agentA)) agent_b=\(NameToString(agentB)) was=\(EnumInt(this.m_prevAB))/\(EnumInt(this.m_prevBA)) set=\(this.m_relSet)"
      );
    }
  }

  private final func FirstUnit(side: Int32) -> ref<GameObject> {
    for u in this.m_units {
      if u.m_side == side && IsDefined(u.m_unit) {
        return u.m_unit;
      }
    }
    return null;
  }

  private final func CountDowns() -> Void {
    for u in this.m_units {
      if u.m_downCounted {
        continue;
      }
      let p = u.m_unit as ScriptedPuppet;
      if !IsDefined(u.m_unit) || IsDefined(p) && (p.IsDead() || p.IsIncapacitated()) {
        u.m_downCounted = true;
        if u.m_side == 0 {
          this.m_downsA += 1;
        } else {
          this.m_downsB += 1;
        }
      }
    }
  }

  // Per side: alive, in combat, alerted, with no hostile threat at all.
  private final func CombatLine(game: GameInstance) -> String {
    let alive: array<Int32> = [0, 0];
    let combat: array<Int32> = [0, 0];
    let alerted: array<Int32> = [0, 0];
    let topNone: array<Int32> = [0, 0];
    for u in this.m_units {
      let p = u.m_unit as ScriptedPuppet;
      if !IsDefined(p) || p.IsDead() || p.IsIncapacitated() {
        continue;
      }
      const s = u.m_side;
      alive[s] += 1;
      const hl = p.GetHighLevelStateFromBlackboard();
      if Equals(hl, gamedataNPCHighLevelState.Combat) {
        combat[s] += 1;
      } else if Equals(hl, gamedataNPCHighLevelState.Alerted) {
        alerted[s] += 1;
      }
      let tt = p.GetTargetTrackerComponent();
      let top: TrackedLocation;
      if !IsDefined(tt)
        || !tt.GetTopHostileThreat(false, top)
        || !IsDefined(top.entity) {
        topNone[s] += 1;
      }
    }
    this.m_combatPeakA = Max(this.m_combatPeakA, combat[0]);
    this.m_combatPeakB = Max(this.m_combatPeakB, combat[1]);
    return s"a_alive=\(alive[0]) a_combat=\(combat[0]) a_alerted=\(alerted[0]) a_top_none=\(topNone[0]) b_alive=\(alive[1]) b_combat=\(combat[1]) b_alerted=\(alerted[1]) b_top_none=\(topNone[1])";
  }

  private final func Clear(game: GameInstance) -> Void {
    for u in this.m_units {
      if EntityID.IsDefined(u.m_entityId) {
        NcDespawnCharacter(u.m_entityId);
      }
    }
    ArrayClear(this.m_units);
    if this.m_relSet && GameInstance.IsValid(game) {
      let attSys = GameInstance.GetAttitudeSystem(game);
      if IsDefined(attSys) {
        attSys.SetAttitudeRelation(this.m_groupA, this.m_groupB, this.m_prevAB);
        attSys.SetAttitudeRelation(this.m_groupB, this.m_groupA, this.m_prevBA);
      }
    }
    this.m_relSet = false;
    this.m_downsA = 0;
    this.m_downsB = 0;
    this.m_combatPeakA = 0;
    this.m_combatPeakB = 0;
  }

  private final func ScheduleTick(game: GameInstance) -> Void {
    let ds = GameInstance.GetDelaySystem(game);
    if IsDefined(ds) {
      let cb = new NeonAscendancy_QcArenaTickCallback();
      cb.m_system = this;
      ds.DelayCallback(cb, 2.0, false);
    }
  }
}

