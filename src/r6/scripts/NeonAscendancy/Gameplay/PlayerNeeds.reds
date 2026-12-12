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
  return PlayerNeedsReserves(now, 24 * 3600, 16 * 3600, 12 * 3600);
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

private func PlayerNeedsGameSeconds(game: GameInstance) -> Int32 {
  return GameTime.GetSeconds(GameInstance.GetTimeSystem(game).GetGameTime());
}

public class NeonAscendancy_PlayerNeedsSystem extends ScriptableSystem {
  private persistent let m_schemaVersion: Int32;
  private persistent let m_reserves: PlayerNeedsReserves;
  private let m_penalty: ref<gameStatModifierData>;
  private let m_penaltyOwner: EntityID;
  private let m_lowNeeds: Int32;

  private const func SchemaVersion() -> Int32 {
    return 1;
  }

  public func OnRestored(saveVersion: Int32, gameVersion: Int32) -> Void {
    this.ClearPenalty();
    let game = this.GetGameInstance();
    if this.m_schemaVersion
      == 0
      && GameInstance.IsValid(game)
      && NeonAscendancy_IsSanitizerEnabled(game) {
      this.Initialize(PlayerNeedsGameSeconds(game));
    }
  }

  public func OnDetach() -> Void {
    this.ClearPenalty();
  }

  private func Initialize(now: Int32) -> Void {
    this.m_reserves = FullPlayerNeeds(now);
    this.m_schemaVersion = this.SchemaVersion();
  }

  public const func Snapshot(now: Int32) -> PlayerNeedsSnapshot {
    let full = FullPlayerNeeds(now);
    if this.m_schemaVersion > this.SchemaVersion() {
      return PlayerNeedsSnapshot(false, 0.0, 0.0, 0.0);
    }
    let reserves = this.m_schemaVersion == 0 ? full : AdvancePlayerNeeds(this.m_reserves, now);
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
      this.ClearPenalty();
      return;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject() as PlayerPuppet;
    if !IsDefined(player)
      || request.change != PlayerNeedsChange.Tick && request.actor != player {
      return;
    }

    let now = PlayerNeedsGameSeconds(game);
    if this.m_schemaVersion == 0 {
      this.Initialize(now);
    }
    let reserves = AdvancePlayerNeeds(this.m_reserves, now);
    let full = FullPlayerNeeds(now);
    switch request.change {
      case PlayerNeedsChange.Sleep:
        reserves.sleep = full.sleep;
        break;
      case PlayerNeedsChange.Eat:
        reserves.hunger = Min(full.hunger, reserves.hunger + full.hunger / 2);
        break;
      case PlayerNeedsChange.Drink:
        reserves.thirst = Min(full.thirst, reserves.thirst + full.thirst / 2);
        break;
    }
    this.m_reserves = reserves;
    this.SyncPenalty(player, this.Snapshot(now));
  }

  private func SyncPenalty(player: wref<PlayerPuppet>, needs: PlayerNeedsSnapshot) -> Void {
    let low = (PlayerNeedIsLow(needs.sleep) ? 1 : 0)
      + (PlayerNeedIsLow(needs.hunger) ? 1 : 0)
      + (PlayerNeedIsLow(needs.thirst) ? 1 : 0);
    let owner = player.GetEntityID();
    if this.m_lowNeeds == low && this.m_penaltyOwner == owner {
      return;
    }
    this.ClearPenalty();
    this.m_penaltyOwner = owner;
    if low > 0 {
      let modifier = RPGManager
        .CreateStatModifier(
          gamedataStatType.StaminaRegenRate,
          gameStatModifierType.Multiplier,
          1.0 - 0.1 * Cast<Float>(low)
        );
      if GameInstance
        .GetStatsSystem(this.GetGameInstance())
        .AddModifier(Cast<StatsObjectID>(owner), modifier) {
        this.m_penalty = modifier;
        this.m_lowNeeds = low;
      }
    }
  }

  private func ClearPenalty() -> Void {
    let game = this.GetGameInstance();
    if IsDefined(this.m_penalty) && GameInstance.IsValid(game) {
      GameInstance
        .GetStatsSystem(game)
        .RemoveModifier(Cast<StatsObjectID>(this.m_penaltyOwner), this.m_penalty);
    }
    this.m_penalty = null;
    let empty: EntityID;
    this.m_penaltyOwner = empty;
    this.m_lowNeeds = 0;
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
