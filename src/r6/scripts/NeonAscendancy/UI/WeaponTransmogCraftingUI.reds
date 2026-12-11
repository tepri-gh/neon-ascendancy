module NeonAscendancy.UI

import NeonAscendancy.Gameplay.*

private class NeonAscendancy_WeaponSkinPanel extends IScriptable {
  private let m_owner: wref<CraftingMainGameController>;
  private let m_player: wref<PlayerPuppet>;
  private let m_system: wref<NeonAscendancy_WeaponSkinSystem>;
  private let m_root: ref<inkCanvas>;
  private let m_weaponLabel: wref<inkText>;
  private let m_skinLabel: wref<inkText>;
  private let m_status: wref<inkText>;
  private let m_previousWeapon: wref<inkCanvas>;
  private let m_nextWeapon: wref<inkCanvas>;
  private let m_previousSkin: wref<inkCanvas>;
  private let m_nextSkin: wref<inkCanvas>;
  private let m_apply: wref<inkCanvas>;
  private let m_focus: ref<UiFocusGroup>;
  private let m_weapons: array<ItemID>;
  private let m_skins: array<CName>;
  private let m_weaponIndex: Int32;
  private let m_skinIndex: Int32;

  public func Create(owner: wref<CraftingMainGameController>) -> Void {
    this.m_owner = owner;
    this.m_player = owner.GetPlayer();
    if !IsDefined(this.m_player) {
      return;
    }
    this.m_system = NeonAscendancy_WeaponSkins(this.m_player.GetGame());
    let parent = owner.GetRootWidget() as inkCompoundWidget;
    if !IsDefined(parent) || !IsDefined(this.m_system) {
      return;
    }
    this.m_root = UiCard(parent, "Weapon Skins", 0.0, 0.0, 1060.0, 250.0);
    this.m_root.SetAnchor(inkEAnchor.Centered);
    this.m_root.SetAnchorPoint(Vector2(0.5, 0.5));
    this.m_focus = new UiFocusGroup();

    this.m_weaponLabel = this.Label(24.0, 77.0, 530.0, 23);
    this.m_skinLabel = this.Label(24.0, 139.0, 530.0, 23);
    this.m_status = this.Label(24.0, 202.0, 1000.0, 20);
    this.m_previousWeapon = this.Button(n"na_previous_weapon", "<", 560.0, 65.0, 78.0);
    this.m_nextWeapon = this.Button(n"na_next_weapon", ">", 648.0, 65.0, 78.0);
    this.m_previousSkin = this.Button(n"na_previous_skin", "<", 560.0, 127.0, 78.0);
    this.m_nextSkin = this.Button(n"na_next_skin", ">", 648.0, 127.0, 78.0);
    let fee = NeonAscendancy_WeaponSkinFee();
    this.m_apply = this.Button(n"na_apply_skin", s"APPLY E$ \(fee)", 754.0, 127.0, 270.0);
  }

  public func Destroy() -> Void {
    if IsDefined(this.m_root) {
      let parent = this.m_root.GetParentWidget() as inkCompoundWidget;
      if IsDefined(parent) {
        parent.RemoveChild(this.m_root);
      }
    }
  }

  private func Label(x: Float, y: Float, width: Float, size: Int32) -> wref<inkText> {
    let text = UiText("", size, UiBodyColor(), 0.0, true);
    UiConstrainText(text, width, 40.0);
    UiPosition(text, x, y);
    text.Reparent(this.m_root);
    return text;
  }

  private func Button(name: CName, label: String, x: Float, y: Float, width: Float) -> wref<inkCanvas> {
    let button = UiButton(this.m_root, name, label, width, 50.0, UiBodyColor(), 24);
    UiPosition(button, x, y);
    button
      .RegisterToCallback(n"OnRelease", this.m_owner, n"NeonAscendancy_OnSkinClick");
    button
      .RegisterToCallback(n"OnHoverOver", this.m_owner, n"NeonAscendancy_OnSkinHover");
    button
      .RegisterToCallback(n"OnHoverOut", this.m_owner, n"NeonAscendancy_OnSkinUnhover");
    this.m_focus.Add(button);
    return button;
  }

  public func IsOpen() -> Bool {
    return IsDefined(this.m_root) && this.m_root.IsVisible();
  }

  public func SetOpen(open: Bool) -> Void {
    if !IsDefined(this.m_root) {
      return;
    }
    this.m_root.SetVisible(open);
    if open {
      this.RefreshWeapons();
      this.m_focus.SetShown(UiIsGamepad(this.m_owner));
      this.m_focus.SetFirstAvailable();
    }
  }

  public func RefreshWeapons() -> Void {
    let selected = this.Weapon();
    ArrayClear(this.m_weapons);
    if IsDefined(this.m_player) {
      let items: array<wref<gameItemData>>;
      GameInstance
        .GetTransactionSystem(this.m_player.GetGame())
        .GetItemList(this.m_player, items);
      for item in items {
        if IsDefined(item) && item.HasTag(n"Weapon") {
          let id = item.GetID();
          if IsDefined(TweakDBInterface.GetWeaponItemRecord(ItemID.GetTDBID(id))) {
            ArrayPush(this.m_weapons, id);
          }
        }
      }
    }
    this.m_weaponIndex = Max(0, ArrayFindFirst(this.m_weapons, selected));
    this.RefreshSkins();
  }

  private func Weapon() -> ItemID {
    return ArraySize(this.m_weapons) > 0 ? this.m_weapons[this.m_weaponIndex] : ItemID.None();
  }

  private func RefreshSkins() -> Void {
    let weapon = this.Weapon();
    this.m_skins = NeonAscendancy_WeaponSkinOptions(weapon);
    this.m_skinIndex = Max(0, ArrayFindFirst(this.m_skins, this.m_system.GetSkin(weapon)));
    this.m_status.SetText("");
    this.Draw();
  }

  private func Draw() -> Void {
    let weapons = ArraySize(this.m_weapons);
    let skins = ArraySize(this.m_skins);
    this.m_previousWeapon.SetVisible(weapons > 1);
    this.m_nextWeapon.SetVisible(weapons > 1);
    this.m_previousSkin.SetVisible(skins > 1);
    this.m_nextSkin.SetVisible(skins > 1);
    this.m_apply.SetVisible(skins > 1);
    if weapons == 0 {
      this.m_weaponLabel.SetText("No weapons in your backpack.");
      this.m_skinLabel.SetText("");
      return;
    }

    let weapon = this.Weapon();
    let data = GameInstance
      .GetTransactionSystem(this.m_player.GetGame())
      .GetItemData(this.m_player, weapon);
    let name = UIItemsHelper.GetItemName(ItemID.GetTDBID(weapon), data);
    let position = this.m_weaponIndex + 1;
    this.m_weaponLabel.SetText(s"\(name)  \u{b7}  \(position) / \(weapons)");
    if skins < 2 {
      this.m_skinLabel.SetText("No alternative finishes available.");
      return;
    }

    let appearance = this.m_skins[this.m_skinIndex];
    let label = NeonAscendancy_WeaponSkinName(weapon, appearance);
    this.m_skinLabel.SetText(s"Skin  \u{b7}  \(label)");
    let applied = this.m_system.GetSkin(weapon) == appearance;
    this.m_apply.SetInteractive(!applied);
    this.m_apply.SetOpacity(applied ? 0.6 : 1.0);
    let buttonLabel = this.m_apply.GetWidgetByPathName(n"label") as inkText;
    let fee = NeonAscendancy_WeaponSkinFee();
    if IsDefined(buttonLabel) {
      buttonLabel.SetText(applied ? "APPLIED" : s"APPLY E$ \(fee)");
    }
    if UiIsGamepad(this.m_owner) && this.m_focus.GetIndex() < 0 {
      this.m_focus.SetFirstAvailable();
    }
  }

  public func Invoke(action: CName) -> Bool {
    let weapons = ArraySize(this.m_weapons);
    let skins = ArraySize(this.m_skins);
    switch action {
      case n"na_previous_weapon":
      case n"na_next_weapon":
        if weapons > 1 {
          let step = action == n"na_next_weapon" ? 1 : -1;
          this.m_weaponIndex = (this.m_weaponIndex + step + weapons) % weapons;
          this.RefreshSkins();
        }
        return true;
      case n"na_previous_skin":
      case n"na_next_skin":
        if skins > 1 {
          let step = action == n"na_next_skin" ? 1 : -1;
          this.m_skinIndex = (this.m_skinIndex + step + skins) % skins;
          this.m_status.SetText("");
          this.Draw();
        }
        return true;
      case n"na_apply_skin":
        if skins > 1 {
          let message = this
            .m_system
            .ApplySkin(this.m_player, this.Weapon(), this.m_skins[this.m_skinIndex]);
          this.m_status.SetText(message);
          this.Draw();
        }
        return true;
    }
    return false;
  }

  public func HandleNavigation(evt: ref<inkPointerEvent>) -> Bool {
    if !this.IsOpen() || evt.IsHandled() {
      return false;
    }
    let direction = UiDirection(evt);
    if direction.X != 0.0 || direction.Y != 0.0 {
      this.m_focus.SetShown(true);
      this.m_focus.Move(direction);
      return true;
    }
    if evt.IsAction(n"UI_Apply") || evt.IsAction(n"proceed") {
      return this.Invoke(this.m_focus.GetFocusedAction());
    }
    return false;
  }
}

@addField(TabRadioGroup)
private let NeonAscendancy_IncludeWeaponSkins: Bool;

@addMethod(TabRadioGroup)
public final func NeonAscendancy_EnableWeaponSkinTab() -> Void {
  this.NeonAscendancy_IncludeWeaponSkins = true;
}

@wrapMethod(TabRadioGroup)
public final func SetData(
  enumCount: Int32,
  opt tooltipsManager: wref<gameuiTooltipsManager>,
  opt labelList: array<String>,
  opt iconList: array<String>
) -> Void {
  if this.NeonAscendancy_IncludeWeaponSkins
    && enumCount == 2
    && ArraySize(labelList) == 2 {
    let labels = labelList;
    ArrayPush(labels, "Weapon Skins");
    wrappedMethod(enumCount + 1, tooltipsManager, labels, iconList);
    return;
  }
  wrappedMethod(enumCount, tooltipsManager, labelList, iconList);
}

@addField(CraftingMainGameController)
private let NeonAscendancy_WeaponSkinPanel: ref<NeonAscendancy_WeaponSkinPanel>;

@wrapMethod(CraftingMainGameController)
protected final func RegisterTabButtons() -> Void {
  this.m_tabRoot.NeonAscendancy_EnableWeaponSkinTab();
  wrappedMethod();
}

@wrapMethod(CraftingMainGameController)
private final func SelectTab(selectedIndex: Int32) -> Void {
  // The third tab has its own owned-item selector. Vanilla owns the first two.
  if selectedIndex == 2 {
    if !IsDefined(this.NeonAscendancy_WeaponSkinPanel) {
      this.NeonAscendancy_WeaponSkinPanel = new NeonAscendancy_WeaponSkinPanel();
      this.NeonAscendancy_WeaponSkinPanel.Create(this);
    }
    this.m_craftingLogicController.ClosePanel();
    this.m_upgradingLogicController.ClosePanel();
    this.m_tooltipsManager.HideTooltips();
    this.NeonAscendancy_WeaponSkinPanel.SetOpen(true);
    this.PlaySound(n"TabButton", n"OnPress");
    return;
  }
  if IsDefined(this.NeonAscendancy_WeaponSkinPanel) {
    this.NeonAscendancy_WeaponSkinPanel.SetOpen(false);
  }
  wrappedMethod(selectedIndex);
}

@wrapMethod(CraftingMainGameController)
private final func RefreshUI(opt inventoryItemData: InventoryItemData) -> Void {
  if IsDefined(this.NeonAscendancy_WeaponSkinPanel)
    && this.NeonAscendancy_WeaponSkinPanel.IsOpen() {
    this.NeonAscendancy_WeaponSkinPanel.RefreshWeapons();
    return;
  }
  wrappedMethod(inventoryItemData);
}

@wrapMethod(CraftingMainGameController)
protected cb func OnSubMenuRelease(evt: ref<inkPointerEvent>) -> Bool {
  if IsDefined(this.NeonAscendancy_WeaponSkinPanel)
    && this.NeonAscendancy_WeaponSkinPanel.HandleNavigation(evt) {
    UiConsume(evt);
    return true;
  }
  return wrappedMethod(evt);
}

@wrapMethod(CraftingMainGameController)
protected cb func OnUninitialize() -> Bool {
  if IsDefined(this.NeonAscendancy_WeaponSkinPanel) {
    this.NeonAscendancy_WeaponSkinPanel.Destroy();
    this.NeonAscendancy_WeaponSkinPanel = null;
  }
  return wrappedMethod();
}

@addMethod(CraftingMainGameController)
protected cb func NeonAscendancy_OnSkinClick(evt: ref<inkPointerEvent>) -> Bool {
  if evt.IsHandled() || !evt.IsAction(n"click") && !evt.IsAction(n"tap") {
    return false;
  }
  let panel = this.NeonAscendancy_WeaponSkinPanel;
  if IsDefined(panel) && panel.IsOpen() && panel.Invoke(evt.GetCurrentTarget().GetName()) {
    UiConsume(evt);
    return true;
  }
  return false;
}

@addMethod(CraftingMainGameController)
protected cb func NeonAscendancy_OnSkinHover(evt: ref<inkPointerEvent>) -> Bool {
  UiSetControlHover(evt.GetCurrentTarget(), true);
  return false;
}

@addMethod(CraftingMainGameController)
protected cb func NeonAscendancy_OnSkinUnhover(evt: ref<inkPointerEvent>) -> Bool {
  UiSetControlHover(evt.GetCurrentTarget(), false);
  return false;
}

