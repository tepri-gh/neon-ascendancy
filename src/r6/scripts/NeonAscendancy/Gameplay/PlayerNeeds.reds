module NeonAscendancy.Gameplay

import NeonAscendancy.Sandbox.*

public struct PlayerNeedsSnapshot {
  let available: Bool;
  let sleep: Float;
  let hunger: Float;
  let thirst: Float;
}

private struct PlayerNeedsReserves {
  persistent let updatedAt: Int32;
  persistent let sleep: Int32;
  persistent let hunger: Int32;
  persistent let thirst: Int32;
}

private enum PlayerNeedsChange {
  Tick = 0,
  Sleep = 1,
  Eat = 2,
  Drink = 3,
}

private class NeonAscendancy_PlayerNeedsRequest extends ScriptableSystemRequest {
  public let change: PlayerNeedsChange;
  public let actor: wref<PlayerPuppet>;
}

private func FullPlayerNeeds(now: Int32) -> PlayerNeedsReserves {
  // Reserve units are in-game seconds at the normal rate of depletion.
  let wakingDay = 16 * 3600;
  return PlayerNeedsReserves(now, 24 * 3600, wakingDay / 2, wakingDay / 3);
}

private func AdvancePlayerNeeds(reserves: PlayerNeedsReserves, now: Int32) -> PlayerNeedsReserves {
  let elapsed = Max(0, now - reserves.updatedAt);
  return PlayerNeedsReserves(
    now,
    Max(0, reserves.sleep - elapsed),
    Max(0, reserves.hunger - elapsed),
    Max(0, reserves.thirst - elapsed)
  );
}

private func PlayerNeedsPercent(reserve: Int32, capacity: Int32) -> Float {
  return 100.0 * Cast<Float>(reserve) / Cast<Float>(capacity);
}

public func PlayerNeedIsLow(value: Float) -> Bool {
  return value <= 25.0;
}

private func SetPlayerNeedEffect(effects: ref<StatusEffectSystem>, owner: EntityID, id: TweakDBID, enabled: Bool) -> Void {
  let applied = effects.HasStatusEffect(owner, id);
  if enabled && !applied {
    effects.ApplyStatusEffect(owner, id);
  } else if !enabled && applied {
    effects.RemoveStatusEffect(owner, id);
  }
}

private func SyncPlayerNeedEffects(effects: ref<StatusEffectSystem>, owner: EntityID, needs: PlayerNeedsSnapshot) -> Void {
  if !IsDefined(effects) {
    return;
  }
  let wellSupplied = 75.0;
  SetPlayerNeedEffect(
    effects,
    owner,
    t"NeonAscendancyNeeds.Rested",
    needs.available && needs.sleep >= wellSupplied
  );
  SetPlayerNeedEffect(
    effects,
    owner,
    t"NeonAscendancyNeeds.Fatigued",
    needs.available && PlayerNeedIsLow(needs.sleep)
  );
  SetPlayerNeedEffect(
    effects,
    owner,
    t"NeonAscendancyNeeds.Nourished",
    needs.available && needs.hunger >= wellSupplied
  );
  SetPlayerNeedEffect(
    effects,
    owner,
    t"NeonAscendancyNeeds.Hungry",
    needs.available && PlayerNeedIsLow(needs.hunger)
  );
  SetPlayerNeedEffect(
    effects,
    owner,
    t"NeonAscendancyNeeds.Hydrated",
    needs.available && needs.thirst >= wellSupplied
  );
  SetPlayerNeedEffect(
    effects,
    owner,
    t"NeonAscendancyNeeds.Dehydrated",
    needs.available && PlayerNeedIsLow(needs.thirst)
  );
}

private func PlayerNeedsGameSeconds(game: GameInstance) -> Int32 {
  return GameTime.GetSeconds(GameInstance.GetTimeSystem(game).GetGameTime());
}

public class NeonAscendancy_PlayerNeedsSystem extends ScriptableSystem {
  private persistent let m_schemaVersion: Int32;
  private persistent let m_reserves: PlayerNeedsReserves;
  private let m_effectOwner: EntityID;

  private const func SchemaVersion() -> Int32 {
    return 2;
  }

  public func OnRestored(saveVersion: Int32, gameVersion: Int32) -> Void {
    this.ClearEffects();
    let game = this.GetGameInstance();
    if this.m_schemaVersion
      < this.SchemaVersion()
      && GameInstance.IsValid(game)
      && NeonAscendancy_IsSanitizerEnabled(game) {
      this.StoreReserves(this.ReservesAt(PlayerNeedsGameSeconds(game)));
    }
  }

  public func OnDetach() -> Void {
    this.ClearEffects();
  }

  private func StoreReserves(reserves: PlayerNeedsReserves) -> Void {
    this.m_reserves = reserves;
    this.m_schemaVersion = this.SchemaVersion();
  }

  private const func ReservesAt(now: Int32) -> PlayerNeedsReserves {
    let full = FullPlayerNeeds(now);
    if this.m_schemaVersion == 0 {
      return full;
    }
    let reserves = AdvancePlayerNeeds(this.m_reserves, now);
    // Keep the previous save's percentage after settling time at the old rates.
    if this.m_schemaVersion == 1 {
      reserves.hunger = Cast<Int32>(Cast<Int64>(reserves.hunger) * Cast<Int64>(full.hunger) / (16l * 3600l));
      reserves.thirst = Cast<Int32>(Cast<Int64>(reserves.thirst) * Cast<Int64>(full.thirst) / (12l * 3600l));
    }
    return reserves;
  }

  public const func Snapshot(now: Int32) -> PlayerNeedsSnapshot {
    let full = FullPlayerNeeds(now);
    if this.m_schemaVersion > this.SchemaVersion() {
      return PlayerNeedsSnapshot(false, 0.0, 0.0, 0.0);
    }
    let reserves = this.ReservesAt(now);
    return PlayerNeedsSnapshot(
      true,
      PlayerNeedsPercent(reserves.sleep, full.sleep),
      PlayerNeedsPercent(reserves.hunger, full.hunger),
      PlayerNeedsPercent(reserves.thirst, full.thirst)
    );
  }

  private func OnNeonAscendancy_PlayerNeedsRequest(request: ref<NeonAscendancy_PlayerNeedsRequest>) -> Void {
    let game = this.GetGameInstance();
    if !GameInstance.IsValid(game)
      || !NeonAscendancy_IsSanitizerEnabled(game)
      || this.m_schemaVersion > this.SchemaVersion() {
      this.ClearEffects();
      return;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject() as PlayerPuppet;
    if !IsDefined(player)
      || request.change != PlayerNeedsChange.Tick && request.actor != player {
      return;
    }

    let now = PlayerNeedsGameSeconds(game);
    let reserves = this.ReservesAt(now);
    let full = FullPlayerNeeds(now);
    switch request.change {
      case PlayerNeedsChange.Sleep:
        reserves.sleep = full.sleep;
        break;
      case PlayerNeedsChange.Eat:
        reserves.hunger = full.hunger;
        break;
      case PlayerNeedsChange.Drink:
        reserves.thirst = full.thirst;
        break;
    }
    this.StoreReserves(reserves);
    let owner = player.GetEntityID();
    if this.m_effectOwner != owner {
      this.ClearEffects();
      this.m_effectOwner = owner;
    }
    SyncPlayerNeedEffects(GameInstance.GetStatusEffectSystem(game), owner, this.Snapshot(now));
  }

  private func ClearEffects() -> Void {
    let game = this.GetGameInstance();
    if EntityID.IsDefined(this.m_effectOwner) && GameInstance.IsValid(game) {
      SyncPlayerNeedEffects(
        GameInstance.GetStatusEffectSystem(game),
        this.m_effectOwner,
        PlayerNeedsSnapshot(false, 0.0, 0.0, 0.0)
      );
    }
    let empty: EntityID;
    this.m_effectOwner = empty;
  }
}

private func PlayerNeedsSystem(game: GameInstance) -> ref<NeonAscendancy_PlayerNeedsSystem> {
  return GameInstance
    .GetScriptableSystemsContainer(game)
    .Get(n"NeonAscendancy.Gameplay.NeonAscendancy_PlayerNeedsSystem") as NeonAscendancy_PlayerNeedsSystem;
}

public func ReadPlayerNeeds(game: GameInstance) -> PlayerNeedsSnapshot {
  if GameInstance.IsValid(game) && NeonAscendancy_IsSanitizerEnabled(game) {
    let system = PlayerNeedsSystem(game);
    if IsDefined(system) {
      return system.Snapshot(PlayerNeedsGameSeconds(game));
    }
  }
  return PlayerNeedsSnapshot(false, 0.0, 0.0, 0.0);
}

private func QueuePlayerNeeds(game: GameInstance, change: PlayerNeedsChange, opt actor: wref<PlayerPuppet>) -> Void {
  let system = PlayerNeedsSystem(game);
  if IsDefined(system) {
    let request = new NeonAscendancy_PlayerNeedsRequest();
    request.change = change;
    request.actor = actor;
    system.QueueRequest(request);
  }
}

private func ConsumedPlayerNeed(item: wref<gameItemData>) -> PlayerNeedsChange {
  if !IsDefined(item) || item.HasTag(n"Alcohol") {
    return PlayerNeedsChange.Tick;
  }
  let record = TweakDBInterface.GetConsumableItemRecord(ItemID.GetTDBID(item.GetID()));
  if IsDefined(record) && IsDefined(record.ConsumableBaseName()) {
    switch record.ConsumableBaseName().Type() {
      case gamedataConsumableBaseName.Alcohol:
        return PlayerNeedsChange.Tick;
      case gamedataConsumableBaseName.Edible:
        return PlayerNeedsChange.Eat;
      case gamedataConsumableBaseName.Drinkable:
        return PlayerNeedsChange.Drink;
    }
  }
  if item.HasTag(n"Drink") {
    return PlayerNeedsChange.Drink;
  }
  return item.HasTag(n"Food") ? PlayerNeedsChange.Eat : PlayerNeedsChange.Tick;
}

@wrapMethod(GameTimeUtils)
public final static func FastForwardPlayerState(player: ref<GameObject>) -> Void {
  wrappedMethod(player);
  if IsDefined(player) && NeonAscendancy_IsSanitizerEnabled(player.GetGame()) {
    // The time skip has set GameTime. The normal tick and this request use the
    // same saved timestamp, so either can settle the elapsed hours first.
    QueuePlayerNeeds(player.GetGame(), PlayerNeedsChange.Tick);
  }
}

@wrapMethod(ConsumeAction)
public func CompleteAction(gameInstance: GameInstance) -> Void {
  let player = this.GetExecutor() as PlayerPuppet;
  let active = IsDefined(player) && NeonAscendancy_IsSanitizerEnabled(gameInstance);
  // Inventory consumption can release the item data during the vanilla call.
  let change = active ? ConsumedPlayerNeed(this.GetItemData()) : PlayerNeedsChange.Tick;
  wrappedMethod(gameInstance);
  if change != PlayerNeedsChange.Tick {
    QueuePlayerNeeds(gameInstance, change, player);
  }
}

@wrapMethod(PlayerPuppet)
protected cb func OnStatusEffectApplied(evt: ref<ApplyStatusEffectEvent>) -> Bool {
  let result = wrappedMethod(evt);
  if !evt.isAppliedOnSpawn
    && evt.staticData.GetID() == t"HousingStatusEffect.Rested"
    && NeonAscendancy_IsSanitizerEnabled(this.GetGame()) {
    QueuePlayerNeeds(this.GetGame(), PlayerNeedsChange.Sleep, this);
  }
  return result;
}
