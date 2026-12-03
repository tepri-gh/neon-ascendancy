module NeonAscendancy.Gameplay

import NeonAscendancy.Core.*
import NeonAscendancy.Persistence.*

// NCMX trades with V's real inventory eddies. The native exchange validates
// each order against the wallet read here and returns the exact signed cash
// change; asynchronous credits (market-open fills, escrow refunds, dividends,
// margin-call refunds) wait in a native ledger until
// NeonAscendancy_SettleMarketCash pays them out. Every wallet change re-anchors
// the save to the native revision that recorded it, so a save/load can never
// replay or drop a trade or settlement.
public func NeonAscendancy_PlayerEddies(player: ref<GameObject>) -> Int64 {
  if !IsDefined(player) {
    return 0l;
  }
  let transactions = GameInstance.GetTransactionSystem(player.GetGame());
  if !IsDefined(transactions) {
    return 0l;
  }
  return Cast<Int64>(transactions.GetItemQuantity(player, MarketSystem.Money()));
}

public func NeonAscendancy_PlaceMarketOrder(
  player: ref<GameObject>,
  symbol: String,
  side: Int32,
  shares: Int32,
  gameSeconds: Int32
) -> String {
  if !IsDefined(player) {
    return "Player wallet unavailable.";
  }
  let transactions = GameInstance.GetTransactionSystem(player.GetGame());
  if !IsDefined(transactions) {
    return "Player wallet unavailable.";
  }
  let wallet = transactions.GetItemQuantity(player, MarketSystem.Money());
  let reply = NcHubPlaceOrder(symbol, side, shares, gameSeconds, Cast<Int64>(wallet));
  // The native side keeps every cash change within Int32 and never puts "|" in the message.
  let delta = StringToInt(StrBeforeFirst(reply, "|"));
  if delta < 0 {
    transactions.RemoveItem(player, MarketSystem.Money(), -delta);
  } else if delta > 0 {
    transactions.GiveItem(player, MarketSystem.Money(), delta);
  }
  // Anchor even without cash: a queued sell or cover is still a saved order.
  NeonAscendancy_AnchorWalletChange(player.GetGame());
  return StrAfterFirst(reply, "|");
}

// Pays queued NCMX settlements into V's wallet. Safe to call every tick: the
// native drain commits the cleared ledger first and returns 0 when empty.
public func NeonAscendancy_SettleMarketCash(game: GameInstance) -> Int64 {
  if !GameInstance.IsValid(game) {
    return 0l;
  }
  let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
  if !IsDefined(player) {
    return 0l;
  }
  let transactions = GameInstance.GetTransactionSystem(game);
  if !IsDefined(transactions) {
    return 0l;
  }
  let amount = NcWorldSimDrainCashSettlement();
  if amount <= 0l {
    return 0l;
  }
  let remaining = amount;
  while remaining > 0l {
    let chunk = remaining > 2147483647l ? 2147483647 : Cast<Int32>(remaining);
    transactions.GiveItem(player, MarketSystem.Money(), chunk);
    remaining -= Cast<Int64>(chunk);
  }
  NeonAscendancy_AnchorWalletChange(game);
  NeonAscendancy_ShowHudNotice(game, s"+E$ \(amount) NCMX Settlement");
  return amount;
}

private func NeonAscendancy_AnchorWalletChange(game: GameInstance) -> Void {
  let anchor = GameInstance
    .GetScriptableSystemsContainer(game)
    .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
  if IsDefined(anchor) {
    anchor.SyncPublishedRevision();
  }
}

