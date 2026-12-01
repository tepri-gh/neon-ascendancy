module NeonAscendancy.UI

import NeonAscendancy.Core.*

public class AscendancyMapFocus extends MapMenuUserData {
  public let nodeId: Int32;
}

private class HubButtonAction extends IScriptable {
  public let widget: wref<inkCanvas>;
  public let action: CName;
  public let value: Int32;
  public let code: String;
}

public class AscendancyHubView extends IScriptable {
  private let owner: wref<questLogV2GameController>;
  private let root: ref<inkCanvas>;
  private let buttons: array<ref<HubButtonAction>>;
  private let tab: Int32;
  private let feedback: String;

  public func Mount(controller: wref<questLogV2GameController>, parent: wref<inkCompoundWidget>) -> Void {
    this.owner = controller;
    this.root = UiCanvas(parent, 0.0, 0.0, 1920.0, 1080.0);
    this.root.SetName(n"NeonAscendancy_HubRoot");
    this.root.SetAnchor(inkEAnchor.TopCenter);
    this.root.SetAnchorPoint(Vector2(0.5, 0.0));
    this.Render();
  }

  public func Unmount() -> Void {
    let parent = this.owner.GetRootCompoundWidget();
    if IsDefined(parent) {
      parent.RemoveChild(this.root);
    }
    ArrayClear(this.buttons);
    this.root = null;
    this.owner = null;
  }

  private func Button(
    parent: wref<inkCompoundWidget>,
    label: String,
    x: Float,
    y: Float,
    width: Float,
    height: Float,
    accent: HDRColor,
    action: CName,
    opt value: Int32,
    opt code: String,
    opt active: Bool
  ) -> Void {
    let button = UiButton(parent, action, label, width, height, accent, 20);
    UiPosition(button, x, y);
    UiHighlight(button, active, accent);
    button.RegisterToCallback(n"OnRelease", this.owner, n"OnNeonHubButton");
    let binding = new HubButtonAction();
    binding.widget = button;
    binding.action = action;
    binding.value = value;
    binding.code = code;
    ArrayPush(this.buttons, binding);
  }

  private func Render() -> Void {
    this.root.RemoveAllChildren();
    ArrayClear(this.buttons);

    let nav = UiCanvas(this.root, 64.0, 184.0, 1792.0, 50.0);
    UiRect(nav, 0.0, 0.0, 1792.0, 50.0, HDRColor(0.03, 0.05, 0.08, 0.94));
    let labels: array<String> = ["OVERVIEW", "POLITICS", "ESPIONAGE", "NCSE & N54", "CONTRACTS"];
    let colors: array<HDRColor> = [UiCyan(), UiCyan(), UiAmber(), UiCyan(), UiGold()];
    let i = 0;
    while i < ArraySize(labels) {
      this
        .Button(
          nav,
          labels[i],
          Cast<Float>(i) * 208.0,
          0.0,
          200.0,
          50.0,
          colors[i],
          n"na_hub_tab",
          i,
          "",
          this.tab == i
        );
      i += 1;
    }
    let identity = NcHasPlayerOrg() ? NcGetPlayerOrgName() : "V";
    let faction = NcMapGetPlayerFactionId();
    if faction > 0 {
      let treasury = UiMoney(NcSimGetFactionEddies(faction));
      identity = s"\(identity)  /  \(treasury)";
    }
    UiLabel(nav, identity, 1062.0, 13.0, 22, 704.0);

    let content = UiCanvas(this.root, 64.0, 248.0, 1792.0, 742.0);
    switch this.tab {
      case 0:
        this.RenderOverview(content, faction);
        break;
      case 1:
        this.RenderPolitics(content);
        break;
      case 2:
        this.RenderEspionage(content, faction);
        break;
      case 3:
        this.RenderMarket(content);
        break;
      case 4:
        this.RenderContracts(content);
        break;
    }
    UiRect(this.root, 64.0, 990.0, 1792.0, 54.0, HDRColor(0.03, 0.05, 0.08, 0.94));
    UiLabel(
      this.root,
      "[Q / E] SWITCH TAB     [M] WORLD MAP     [ESC] CLOSE",
      84.0,
      1005.0,
      20,
      0.0
    );
    UiLabel(this.root, this.feedback, 705.0, 1005.0, 20, 1125.0, UiGold());
  }

  public func SwitchTab(offset: Int32) -> Void {
    this.tab = (this.tab + offset + 5) % 5;
    this.feedback = "";
    this.Render();
  }

  public func OnClick(evt: ref<inkPointerEvent>) -> Bool {
    if !evt.IsAction(n"click") || evt.IsHandled() {
      return false;
    }
    let target = evt.GetCurrentTarget();
    for entry in this.buttons {
      if entry.widget == target {
        evt.Handle();
        evt.Consume();
        this.owner.PlaySound(n"Button", n"OnPress");
        this.ApplyAction(entry);
        return true;
      }
    }
    return false;
  }

  private func ApplyAction(entry: ref<HubButtonAction>) -> Void {
    if Equals(entry.action, n"na_hub_tab") {
      this.tab = entry.value;
    }
    this.feedback = "";
    this.Render();
  }

  private func RenderOverview(parent: ref<inkCanvas>, faction: Int32) -> Void {
    let org = UiCard(parent, "Overview & Economy", 0.0, 0.0, 860.0, 742.0, UiCyan());
    UiLabel(org, NcHasPlayerOrg() ? NcGetPlayerOrgName() : "V", 24.0, 64.0, 26, 0.0);
    if faction > 0 {
      UiLabel(org, UiMoney(NcSimGetFactionEddies(faction)), 24.0, 110.0, 22, 0.0);
    }
  }

  private func RenderPolitics(parent: ref<inkCanvas>) -> Void {
    let city = UiCard(parent, "Politics & City Hall", 0.0, 0.0, 880.0, 742.0, UiCyan());
    let mayor = NcSimGetCityMayorParty();
    let days = NcSimGetDaysUntilElection();
    UiLabel(
      city,
      s"Mayor  \u{b7}  \(mayor)\nNext election  \u{b7}  \(days) days",
      24.0,
      64.0,
      24,
      800.0
    );
  }

  private func RenderEspionage(parent: ref<inkCanvas>, faction: Int32) -> Void {
    let intel = UiCard(parent, "Espionage", 0.0, 0.0, 810.0, 742.0, UiAmber());
    UiLabel(
      intel,
      faction > 0 ? s"Faction intel  \u{b7}  \(RoundF(NcSimGetFactionIntel(faction)))" : "Join or found a faction to run covert operations.",
      24.0,
      64.0,
      24,
      750.0
    );
  }

  private func RenderMarket(parent: ref<inkCanvas>) -> Void {
    let market = UiCard(parent, "Night City Stock Exchange", 0.0, 0.0, 1024.0, 742.0, UiCyan());
    let value = UiMoney(Cast<Int64>(NcMarketGetPlayerPortfolioValue()));
    UiLabel(market, s"Portfolio value  \u{b7}  \(value)", 24.0, 64.0, 24, 0.0);
  }

  private func RenderContracts(parent: ref<inkCanvas>) -> Void {
    let board = UiCard(parent, "Open Contracts", 0.0, 0.0, 960.0, 742.0, UiGold());
    let i = 0;
    let row = 0;
    while i < NcContractGetCount() && row < 12 {
      let id = NcContractGetId(i);
      if NcContractGetStatus(id) == 0 {
        UiLabel(
          board,
          NcContractGetTitle(id),
          24.0,
          64.0 + Cast<Float>(row) * 45.0,
          22,
          0.0
        );
        row += 1;
      }
      i += 1;
    }
  }
}

// This overload feeds both vanilla hub menu builders.
@wrapMethod(MenuDataBuilder)
private final func Add(
  data: MenuData,
  identifier: HubMenuItems,
  parentIdentifier: HubMenuItems,
  fullscreenName: CName,
  icon: CName,
  opt userData: ref<IScriptable>,
  opt disabled: Bool
) -> ref<MenuDataBuilder> {
  let entry = data;
  if Equals(fullscreenName, n"quest_log") && NcIsSanitizerActive() {
    entry.label = "ASCENDANCY";
  }
  return wrappedMethod(entry, identifier, parentIdentifier, fullscreenName, icon, userData, disabled);
}

@addField(questLogV2GameController)
private let NeonAscendancy_hub: ref<AscendancyHubView>;

@addField(questLogV2GameController)
private let NeonAscendancy_hiddenJournalWidgets: array<wref<inkWidget>>;

@wrapMethod(questLogV2GameController)
protected cb func OnInitialize() -> Bool {
  let result = wrappedMethod();
  let parent = this.GetRootCompoundWidget();
  if !NcIsSanitizerActive()
    || !IsDefined(parent)
    || IsDefined(this.NeonAscendancy_hub) {
    return result;
  }
  // Retain vanilla menu dispatcher registration and Back handling.
  let index = 0;
  while index < parent.GetNumChildren() {
    let child = parent.GetWidgetByIndex(index);
    if IsDefined(child) && child.IsVisible() {
      child.SetVisible(false);
      ArrayPush(this.NeonAscendancy_hiddenJournalWidgets, child);
    }
    index += 1;
  }
  this.NeonAscendancy_hub = new AscendancyHubView();
  this.NeonAscendancy_hub.Mount(this, parent);
  this.RegisterToGlobalInputCallback(n"OnPreOnRelease", this, n"OnNeonHubKey");
  return result;
}

@wrapMethod(questLogV2GameController)
protected cb func OnUninitialize() -> Bool {
  if IsDefined(this.NeonAscendancy_hub) {
    this
      .UnregisterFromGlobalInputCallback(n"OnPreOnRelease", this, n"OnNeonHubKey");
    this.NeonAscendancy_hub.Unmount();
    this.NeonAscendancy_hub = null;
    for child in this.NeonAscendancy_hiddenJournalWidgets {
      if IsDefined(child) {
        child.SetVisible(true);
      }
    }
    ArrayClear(this.NeonAscendancy_hiddenJournalWidgets);
  }
  return wrappedMethod();
}

@addMethod(questLogV2GameController)
protected cb func OnNeonHubButton(evt: ref<inkPointerEvent>) -> Bool {
  return IsDefined(this.NeonAscendancy_hub)
    && NcIsSanitizerActive()
    && this.NeonAscendancy_hub.OnClick(evt);
}

@addMethod(questLogV2GameController)
protected cb func OnNeonHubKey(evt: ref<inkPointerEvent>) -> Bool {
  if !IsDefined(this.NeonAscendancy_hub) || !NcIsSanitizerActive() || evt.IsHandled() {
    return false;
  }
  if evt.IsAction(n"UI_MoveUp") || evt.IsAction(n"UI_MoveDown") {
    evt.Handle();
    evt.Consume();
    this.NeonAscendancy_hub.SwitchTab(evt.IsAction(n"UI_MoveUp") ? -1 : 1);
    return true;
  }
  return false;
}

