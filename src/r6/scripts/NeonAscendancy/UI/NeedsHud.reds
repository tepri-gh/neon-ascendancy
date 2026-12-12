module NeonAscendancy.UI

import NeonAscendancy.Core.*
import NeonAscendancy.Gameplay.*

private class NeedMeter extends IScriptable {
  private let amount: ref<inkText>;
  private let fill: ref<inkRectangle>;
  private let width: Float;
  private let lastPercent: Int32;

  public static func Build(parent: ref<inkCanvas>, label: String, x: Float, width: Float) -> ref<NeedMeter> {
    let meter = new NeedMeter();
    meter.width = width;
    meter.lastPercent = -1;
    UiLabel(parent, label, x, 0.0, 18, 0.0);
    meter.amount = UiText("", 19, UiCyan(), 0.0, true);
    UiConstrainText(meter.amount, 54.0, 25.0);
    meter.amount.SetHorizontalAlignment(textHorizontalAlignment.Right);
    UiPosition(meter.amount, x + width - 54.0, 0.0);
    meter.amount.Reparent(parent);
    UiRect(parent, x, 26.0, width, 4.0, HDRColor(0.42, 0.19, 0.21, 0.54));
    meter.fill = UiRect(parent, x, 26.0, width, 4.0, UiCyan());
    return meter;
  }

  public func Update(value: Float) -> Void {
    let percent = CeilF(value);
    if this.lastPercent == percent {
      return;
    }
    this.lastPercent = percent;
    let color = PlayerNeedIsLow(value) ? UiAmber() : UiCyan();
    this.amount.SetText(s"\(percent)%");
    this.amount.SetTintColor(color);
    this.fill.SetTintColor(color);
    this.fill.SetSize(Vector2(this.width * Cast<Float>(percent) / 100.0, 4.0));
  }
}

private class NeedsStrip extends IScriptable {
  private let sleep: ref<NeedMeter>;
  private let hunger: ref<NeedMeter>;
  private let thirst: ref<NeedMeter>;

  public static func Build(parent: ref<inkCanvas>, x: Float, y: Float, width: Float) -> ref<NeedsStrip> {
    let strip = new NeedsStrip();
    let row = UiCanvas(parent, x, y, width, 30.0);
    row.SetInteractive(false);
    let gap = 18.0;
    let column = (width - 2.0 * gap) / 3.0;
    strip.sleep = NeedMeter.Build(row, "SLEEP", 0.0, column);
    strip.hunger = NeedMeter.Build(row, "HUNGER", column + gap, column);
    strip.thirst = NeedMeter.Build(row, "THIRST", 2.0 * (column + gap), column);
    return strip;
  }

  public func Update(needs: PlayerNeedsSnapshot) -> Void {
    this.sleep.Update(needs.sleep);
    this.hunger.Update(needs.hunger);
    this.thirst.Update(needs.thirst);
  }
}

private class NeedsHud extends IScriptable {
  public let root: wref<inkCanvas>;
  public let panel: wref<inkCanvas>;
  public let meters: ref<NeedsStrip>;
  public let ticker: ref<inkAnimProxy>;
  public let ui: wref<IBlackboard>;
  public let menuListener: ref<CallbackHandle>;
}

@addField(healthbarWidgetGameController)
private let NeonAscendancy_needsHud: ref<NeedsHud>;

@wrapMethod(healthbarWidgetGameController)
protected cb func OnPlayerAttach(playerGameObject: ref<GameObject>) -> Bool {
  let result = wrappedMethod(playerGameObject);
  this.NeonAscendancy_RemoveNeedsHud();
  if !IsDefined(playerGameObject) {
    return result;
  }
  let game = playerGameObject.GetGame();
  let quests = GameInstance.GetQuestsSystem(game);
  if !NcIsSanitizerActive()
    && !NcIsAscendancyStartPending()
    && (!IsDefined(quests) || quests.GetFact(n"na_clean_slate") <= 0) {
    return result;
  }

  // Health auto-hides at full HP. Use the same fullscreen layer as the race
  // overlay so reserves remain readable during ordinary exploration.
  let host = this.GetRootWidget() as inkCompoundWidget;
  while IsDefined(host) && IsDefined(host.GetParentWidget() as inkCompoundWidget) {
    host = host.GetParentWidget() as inkCompoundWidget;
  }
  if !IsDefined(host) {
    return result;
  }
  let hud = new NeedsHud();
  this.NeonAscendancy_needsHud = hud;
  hud.root = UiCanvas(host, 64.0, 212.0, 444.0, 46.0);
  hud.root.SetName(n"NeonAscendancy_NeedsHud");
  hud.root.SetInteractive(false);
  hud.panel = UiCanvas(hud.root, 0.0, 0.0, 444.0, 46.0);
  hud.panel.SetInteractive(false);
  UiRect(hud.panel, 0.0, 0.0, 444.0, 46.0, HDRColor(0.025, 0.017, 0.035, 0.78));
  UiRect(hud.panel, 0.0, 0.0, 3.0, 46.0, UiCrimson());
  hud.meters = NeedsStrip.Build(hud.panel, 12.0, 7.0, 420.0);
  hud.ui = GameInstance.GetBlackboardSystem(game).Get(GetAllBlackboardDefs().UI_System);
  if IsDefined(hud.ui) {
    hud.menuListener = hud
      .ui
      .RegisterDelayedListenerBool(
        GetAllBlackboardDefs().UI_System.IsInMenu,
        this,
        n"NeonAscendancy_OnNeedsMenu"
      );
  }

  // Keep the ticker on the visible container even when the readout is hidden.
  let anim = new inkAnimDef();
  let clock = new inkAnimTransparency();
  clock.SetStartTransparency(1.0);
  clock.SetEndTransparency(1.0);
  clock.SetDuration(1.0);
  anim.AddInterpolator(clock);
  let options: inkAnimOptions;
  options.loopType = inkanimLoopType.Cycle;
  options.loopInfinite = true;
  hud.ticker = hud.root.PlayAnimationWithOptions(anim, options);
  if IsDefined(hud.ticker) {
    hud
      .ticker
      .RegisterToCallback(inkanimEventType.OnEndLoop, this, n"NeonAscendancy_OnNeedsTick");
  }
  this.NeonAscendancy_RefreshNeeds();
  return result;
}

@addMethod(healthbarWidgetGameController)
private final func NeonAscendancy_NeedsEnabled() -> Bool {
  let handler = this.GetSystemRequestsHandler();
  if IsDefined(handler) {
    let settings = handler.GetUserSettings();
    if IsDefined(settings) {
      let preset = settings.GetVar(n"/interface/hud", n"hud_presets") as ConfigVarListString;
      let health = settings.GetVar(n"/interface/hud", n"healthbar") as ConfigVarBool;
      return (!IsDefined(preset) || NotEquals(preset.GetValue(), "WholeHUDHidden"))
        && (!IsDefined(health) || health.GetValue());
    }
  }
  return true;
}

@addMethod(healthbarWidgetGameController)
private final func NeonAscendancy_RefreshNeeds() -> Void {
  let hud = this.NeonAscendancy_needsHud;
  if !IsDefined(hud) || !IsDefined(hud.panel) {
    return;
  }
  let player = this.GetPlayerControlledObject();
  if !IsDefined(player)
    || !GameInstance.IsValid(player.GetGame())
    || !IsDefined(hud.ui)
    || hud.ui.GetBool(GetAllBlackboardDefs().UI_System.IsInMenu)
    || !this.NeonAscendancy_NeedsEnabled() {
    hud.panel.SetVisible(false);
    return;
  }
  let needs = ReadPlayerNeeds(player.GetGame());
  hud.panel.SetVisible(needs.available);
  if needs.available {
    hud.meters.Update(needs);
  }
}

@addMethod(healthbarWidgetGameController)
protected cb func NeonAscendancy_OnNeedsTick(proxy: ref<inkAnimProxy>) -> Bool {
  if IsDefined(this.NeonAscendancy_needsHud)
    && proxy == this.NeonAscendancy_needsHud.ticker {
    this.NeonAscendancy_RefreshNeeds();
  }
  return true;
}

@addMethod(healthbarWidgetGameController)
protected cb func NeonAscendancy_OnNeedsMenu(inMenu: Bool) -> Bool {
  this.NeonAscendancy_RefreshNeeds();
  return true;
}

@addMethod(healthbarWidgetGameController)
private final func NeonAscendancy_RemoveNeedsHud() -> Void {
  let hud = this.NeonAscendancy_needsHud;
  if !IsDefined(hud) {
    return;
  }
  this.NeonAscendancy_needsHud = null;
  if IsDefined(hud.ui) && IsDefined(hud.menuListener) {
    hud
      .ui
      .UnregisterDelayedListener(GetAllBlackboardDefs().UI_System.IsInMenu, hud.menuListener);
  }
  if IsDefined(hud.ticker) {
    hud
      .ticker
      .UnregisterFromCallback(inkanimEventType.OnEndLoop, this, n"NeonAscendancy_OnNeedsTick");
    hud.ticker.Stop();
  }
  if IsDefined(hud.root) {
    let host = hud.root.GetParentWidget() as inkCompoundWidget;
    if IsDefined(host) {
      host.RemoveChild(hud.root);
    }
  }
}

@wrapMethod(healthbarWidgetGameController)
protected cb func OnPlayerDetach(playerGameObject: ref<GameObject>) -> Bool {
  this.NeonAscendancy_RemoveNeedsHud();
  return wrappedMethod(playerGameObject);
}

@wrapMethod(healthbarWidgetGameController)
protected cb func OnUninitialize() -> Bool {
  this.NeonAscendancy_RemoveNeedsHud();
  return wrappedMethod();
}
