module NeonAscendancy.Gameplay

import NeonAscendancy.Core.*

private func IconicCoreID() -> TweakDBID {
  return t"Items.NA_IconicCore";
}

private func IconicAbilityMods() -> array<wref<Item_Record>> {
  let mods: array<wref<Item_Record>>;
  let catalog = TweakDBInterface.GetCraftableRecord(t"Items.NA_IconicAbilityMods");
  if IsDefined(catalog) {
    catalog.CraftableItem(mods);
  }
  return mods;
}

private func IsIconicAbilityMod(record: wref<Item_Record>) -> Bool {
  return IsDefined(record) && record.TagsContains(n"NA_IconicAbilityMod");
}

private func IsBuiltInIconicSlot(slot: TweakDBID) -> Bool {
  return slot
    == t"AttachmentSlots.IconicWeaponModLegendary"
    || slot == t"AttachmentSlots.IconicMeleeWeaponMod1";
}

private func IsIconicModPlacementBlocked(owner: wref<GameObject>, weapon: ItemID, part: ItemID, slot: TweakDBID) -> Bool {
  let record = TweakDBInterface.GetItemRecord(ItemID.GetTDBID(part));
  if !IsDefined(record) || !IsDefined((owner as PlayerPuppet)) {
    return false;
  }
  if IsBuiltInIconicSlot(slot) {
    return true;
  }
  let incomingAbility = IsIconicAbilityMod(record);
  if !incomingAbility && !record.TagsContains(n"ChimeraMod") {
    return false;
  }
  let ts = GameInstance.GetTransactionSystem(owner.GetGame());
  let weaponData = ts.GetItemData(owner, weapon);
  if !IsDefined(weaponData) {
    return true;
  }
  if incomingAbility
    && (!ts.HasItem(owner, part)
      || !record
        .PlacementSlotsContains(TweakDBInterface.GetAttachmentSlotRecord(slot))) {
    return true;
  }
  if incomingAbility
    && (weaponData.HasTag(n"IconicWeapon")
      || weaponData.HasPartInSlot(t"AttachmentSlots.IconicWeaponModLegendary")
      || weaponData.HasPartInSlot(t"AttachmentSlots.IconicMeleeWeaponMod1")) {
    NeonAscendancy_ShowHudNotice(owner.GetGame(), "Iconic Ability Mods require a non-Iconic weapon.", true);
    return true;
  }
  let usedSlots: array<TweakDBID>;
  weaponData.GetUsedSlotsOnItem(usedSlots);
  let hasChimeraMod = false;
  let hasOtherIconicAbility = false;
  for usedSlot in usedSlots {
    let installed: InnerItemData;
    weaponData.GetItemPart(installed, usedSlot);
    let installedRecord = InnerItemData.GetStaticData(installed);
    if IsDefined(installedRecord) && installedRecord.TagsContains(n"ChimeraMod") {
      hasChimeraMod = true;
      hasOtherIconicAbility = hasOtherIconicAbility || incomingAbility && usedSlot != slot;
    } else if usedSlot != slot && IsIconicAbilityMod(installedRecord) {
      hasOtherIconicAbility = true;
    }
  }
  if incomingAbility && RPGManager.IsItemIconic(weaponData) && !hasChimeraMod {
    NeonAscendancy_ShowHudNotice(owner.GetGame(), "Iconic Ability Mods require a non-Iconic weapon.", true);
    return true;
  }
  if hasOtherIconicAbility {
    NeonAscendancy_ShowHudNotice(
      owner.GetGame(),
      "Only one Iconic Ability or Chimera mod fits per weapon.",
      true
    );
  }
  return hasOtherIconicAbility;
}

private class NeonAscendancy_ExpertIconicRewardRequest extends ScriptableSystemRequest {
  public let difficultyTier: Int32;
}

private class NeonAscendancy_IconicRewardNotice extends DelayCallback {
  public let player: wref<PlayerPuppet>;
  public let item: TweakDBID;

  public func Call() -> Void {
    if IsDefined(this.player) {
      let label = UIItemsHelper.GetItemName(this.item, null);
      NeonAscendancy_ShowHudNotice(this.player.GetGame(), s"ICONIC MOD ACQUIRED \u{2014} \(label)");
    }
  }
}

public class NeonAscendancy_IconicModSystem extends ScriptableSystem {
  private persistent let m_schemaVersion: Int32;
  private persistent let m_droppedIconicMods: array<TweakDBID>;

  private const func SchemaVersion() -> Int32 {
    return 1;
  }

  public func OnAttach() -> Void {
    this.InitializeSchema();
  }

  public func OnRestored(saveVersion: Int32, gameVersion: Int32) -> Void {
    this.InitializeSchema();
  }

  private func InitializeSchema() -> Void {
    if this.m_schemaVersion == 0 {
      this.m_schemaVersion = this.SchemaVersion();
    }
  }

  private func OnNeonAscendancy_ExpertIconicRewardRequest(request: ref<NeonAscendancy_ExpertIconicRewardRequest>) -> Void {
    if this.m_schemaVersion
      != this.SchemaVersion()
      || request.difficultyTier == 4 && RandF() >= 0.5 {
      return;
    }
    let game = this.GetGameInstance();
    let player = GetPlayer(game);
    let ts = GameInstance.GetTransactionSystem(game);
    if !IsDefined(player) || !IsDefined(ts) {
      return;
    }

    let pool: array<TweakDBID>;
    let unseen: array<TweakDBID>;
    for mod in IconicAbilityMods() {
      if IsIconicAbilityMod(mod) {
        let id = mod.GetID();
        ArrayPush(pool, id);
        if !ArrayContains(this.m_droppedIconicMods, id) {
          ArrayPush(unseen, id);
        }
      }
    }
    if ArraySize(pool) == 0 {
      return;
    }
    let newCycle = ArraySize(unseen) == 0;
    if newCycle {
      unseen = pool;
    }
    let chosen = unseen[RandRange(0, ArraySize(unseen))];
    if !ts.GiveItemByTDBID(player, chosen, 1) {
      return;
    }
    if newCycle {
      ArrayClear(this.m_droppedIconicMods);
    }
    ArrayPush(this.m_droppedIconicMods, chosen);

    // Let the contract-complete message finish before showing the reward.
    let notice = new NeonAscendancy_IconicRewardNotice();
    notice.player = player;
    notice.item = chosen;
    GameInstance.GetDelaySystem(game).DelayCallback(notice, 5.0, false);
  }
}

public func NeonAscendancy_RollExpertIconicReward(game: GameInstance, contractId: Int32, difficultyTier: Int32) -> Void {
  if contractId <= 0 || difficultyTier != 4 && difficultyTier != 5 {
    return;
  }
  let system = GameInstance
    .GetScriptableSystemsContainer(game)
    .Get(n"NeonAscendancy.Gameplay.NeonAscendancy_IconicModSystem");
  if IsDefined(system) {
    let request = new NeonAscendancy_ExpertIconicRewardRequest();
    request.difficultyTier = difficultyTier;
    system.QueueRequest(request);
  }
}

@wrapMethod(RPGManager)
public final static func CanPartBeUnequipped(data: InventoryItemData, slotId: TweakDBID) -> Bool {
  // These slots carry abilities integral to the original weapon.
  if IsBuiltInIconicSlot(slotId) {
    return false;
  }
  if RPGManager.IsWeaponMod(data.ID) {
    return true;
  }
  return wrappedMethod(data, slotId);
}

@wrapMethod(ItemModificationSystem)
private const final func RemoveItemPart(
  obj: ref<GameObject>,
  itemID: ItemID,
  slotID: TweakDBID,
  shouldUpdateEntity: Bool
) -> ItemID {
  if IsBuiltInIconicSlot(slotID) && IsDefined(obj as PlayerPuppet) {
    return ItemID.None();
  }
  return wrappedMethod(obj, itemID, slotID, shouldUpdateEntity);
}

@wrapMethod(ItemModificationSystem)
private final func InstallItemPart(obj: ref<GameObject>, itemID: ItemID, partItemID: ItemID, opt slotID: TweakDBID) -> Bool {
  let effectiveSlot = IsDefined(TweakDBInterface.GetAttachmentSlotRecord(slotID)) ? slotID : EquipmentSystem.GetPlacementSlot(partItemID);
  if IsIconicModPlacementBlocked(obj, itemID, partItemID, effectiveSlot) {
    return false;
  }
  return wrappedMethod(obj, itemID, partItemID, slotID);
}

@wrapMethod(ItemModificationSystem)
private final func SwapItemPart(obj: ref<GameObject>, itemID: ItemID, partItemID: ItemID, slotID: TweakDBID) -> Bool {
  // Validate before vanilla removes the old part.
  if IsIconicModPlacementBlocked(obj, itemID, partItemID, slotID) {
    return false;
  }
  return wrappedMethod(obj, itemID, partItemID, slotID);
}

@wrapMethod(InventoryItemModeLogicController)
private final func EquipPart(const itemData: script_ref<InventoryItemData>, slotID: TweakDBID) -> Void {
  let part = InventoryItemData.GetID(itemData);
  if IsIconicAbilityMod(TweakDBInterface.GetItemRecord(ItemID.GetTDBID(part)))
    && IsDefined(this.m_player)
    && IsDefined(this.m_selectedItemChooser)
    && this.m_InventoryManager.CanInstallPart(itemData) {
    let selected = this.m_selectedItemChooser.GetModifiedItemData();
    let weapon = InventoryItemData.GetID(selected);
    if IsIconicModPlacementBlocked(this.m_player, weapon, part, slotID) {
      return;
    }
    if this.IsMatchingSlot(selected, itemData, slotID)
      && ItemModificationSystem.IsItemSlotTaken(this.m_player, weapon, slotID) {
      // A valid same-slot swap returns the old mod to inventory.
      let request = new SwapItemPart();
      request.Set(this.m_player, weapon, part, slotID);
      GameInstance
        .GetScriptableSystemsContainer(this.m_player.GetGame())
        .Get(n"ItemModificationSystem")
        .QueueRequest(request);
      this.TelemetryLogPartInstalled(selected, itemData, slotID);
      return;
    }
  }
  wrappedMethod(itemData, slotID);
}

@wrapMethod(CraftingSystem)
public const final func GetDisassemblyResultItems(
  target: wref<GameObject>,
  itemID: ItemID,
  amount: Int32,
  restoredAttachments: script_ref<array<ItemAttachments>>,
  opt calledFromUI: Bool
) -> array<IngredientData> {
  let result = wrappedMethod(target, itemID, amount, restoredAttachments, calledFromUI);
  if amount
    > 0
    && IsIconicAbilityMod(TweakDBInterface.GetItemRecord(ItemID.GetTDBID(itemID))) {
    let core = TweakDBInterface.GetItemRecord(IconicCoreID());
    if IsDefined(core) {
      let ingredient = this.CreateIngredientData(core, 1);
      ingredient.itemAmount = amount;
      this.AddIngredientToResult(ingredient, amount, result);
    }
  }
  return result;
}

@wrapMethod(CraftingSystem)
public const final func GetItemCraftingCost(
  record: wref<Item_Record>,
  const craftingData: script_ref<array<wref<RecipeElement_Record>>>
) -> array<IngredientData> {
  let cost = wrappedMethod(record, craftingData);
  if IsIconicAbilityMod(record) {
    let i = 0;
    while i < ArraySize(cost) {
      if cost[i].id.GetID() == IconicCoreID() {
        // A Crafting Cost Reduction perk can discount standard components.
        cost[i].quantity = cost[i].baseQuantity;
      }
      i += 1;
    }
  }
  return cost;
}

@wrapMethod(CraftingSystem)
private final func OnPlayerAttach(request: ref<PlayerAttachRequest>) -> Void {
  wrappedMethod(request);
  let book = this.GetPlayerCraftBook();
  if IsDefined(book) {
    for mod in IconicAbilityMods() {
      if IsIconicAbilityMod(mod) && !book.KnowsRecipe(mod.GetID()) {
        book.AddRecipe(mod.GetID());
      }
    }
  }
}

@wrapMethod(UIItemsHelper)
public final static func GetItemName(itemRecord: ref<Item_Record>, itemData: wref<gameItemData>) -> String {
  if IsDefined(itemRecord) && itemRecord.GetID() == IconicCoreID() {
    return "Iconic Core";
  }
  let name = wrappedMethod(itemRecord, itemData);
  return IsIconicAbilityMod(itemRecord) ? s"\(name) \u{2014} Iconic Mod" : name;
}

@wrapMethod(IngredientListItemLogicController)
public final func SetupData(
  const data: script_ref<IngredientData>,
  tooltipsManager: wref<gameuiTooltipsManager>,
  itemAmount: Int32
) -> Void {
  wrappedMethod(data, tooltipsManager, itemAmount);
  let ingredient = Deref(data).id;
  if IsDefined(ingredient) && ingredient.GetID() == IconicCoreID() {
    inkTextRef
      .SetText(this.m_itemName, UIItemsHelper.GetItemName(ingredient, null));
  }
}

@wrapMethod(IngredientListItemLogicController)
protected cb func OnDisplayHoverOver(evt: ref<inkPointerEvent>) -> Bool {
  if IsDefined(this.m_data.id) && this.m_data.id.GetID() == IconicCoreID() {
    let tooltip = new MaterialTooltipData();
    tooltip.Title = UIItemsHelper.GetItemName(this.m_data.id, null);
    tooltip.BaseMaterialQuantity = this.m_data.baseQuantity * this.m_itemAmount;
    tooltip.MaterialQuantity = this.m_data.quantity * this.m_itemAmount;
    this
      .m_TooltipsManager
      .ShowTooltipAtWidget(
        n"materialTooltip",
        evt.GetTarget(),
        tooltip,
        gameuiETooltipPlacement.RightTop,
        true
      );
    return true;
  }
  return wrappedMethod(evt);
}

