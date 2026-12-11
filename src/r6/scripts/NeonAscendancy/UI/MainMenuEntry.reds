module NeonAscendancy.UI

import NeonAscendancy.Core.*

// Codeware-free "New Sandbox" Main Menu entry placed directly below "New Game".
//
// The item is pushed through the exact same AddMenuItem / PauseMenuListItemData
// / inkListController path vanilla uses for New Game / Load Game, so focus,
// hover, keyboard, gamepad, and click behavior are identical. Activation
// dispatches OnStartAscendancy to the active MenuScenario_SingleplayerMenu
// scenario handler (the same inkMenuEventDispatcher path as vanilla OnNewGame).
@wrapMethod(gameuiMenuItemListGameController)
protected final func AddMenuItem(const label: script_ref<String>, spawnEvent: CName) -> Void {
  wrappedMethod(label, spawnEvent);
  if Equals(spawnEvent, n"OnNewGame")
    && IsDefined(this as SingleplayerMenuGameController) {
    const sandboxLabel = "New Sandbox";
    wrappedMethod(sandboxLabel, n"OnStartAscendancy");
  }
}

// Locate a SingleplayerMenu item dynamically by its eventName so shifting the
// list when inserting "New Sandbox" below "New Game" never drifts hardcoded
// indices (such as vanilla's Mod.io button lookup at index 4/3).
@addMethod(SingleplayerMenuGameController)
private final func NeonAscendancy_FindMenuItemIndex(eventName: CName) -> Int32 {
  const count = inkCompoundRef.GetNumChildren(this.m_menuList);
  let i = 0;
  while i < count {
    let widget = inkCompoundRef.GetWidgetByIndex(this.m_menuList, i);
    if IsDefined(widget) {
      let itemCtrl = widget.GetController() as ListItemController;
      if IsDefined(itemCtrl) {
        let data = itemCtrl.GetData() as PauseMenuListItemData;
        if IsDefined(data) && Equals(data.eventName, eventName) {
          return i;
        }
      }
    }
    i += 1;
  }
  return -1;
}

// Vanilla ShowActionsList hardcodes index 4 (or 3 with no saves) for the Mod.io
// button. After inserting "New Sandbox" below "New Game", that index points at
// Settings, causing hovering Settings offline to pop up the Mod.io "offline"
// tooltip. Rebind m_modioButton dynamically to the real OnSwitchToModioMenu row.
@wrapMethod(SingleplayerMenuGameController)
protected func ShowActionsList() -> Void {
  wrappedMethod();
  if IsDefined(this.m_modioButton) {
    this
      .m_modioButton
      .UnregisterFromCallback(n"OnEnter", this, n"OnModioButtonEnter");
    this
      .m_modioButton
      .UnregisterFromCallback(n"OnLeave", this, n"OnModioButtonLeave");
    this.m_modioButton = null;
  }
  const modioIndex = this.NeonAscendancy_FindMenuItemIndex(n"OnSwitchToModioMenu");
  if modioIndex >= 0 {
    this.m_modioButton = inkCompoundRef.GetWidgetByIndex(this.m_menuList, modioIndex);
    if IsDefined(this.m_modioButton) {
      this
        .m_modioButton
        .RegisterToCallback(n"OnEnter", this, n"OnModioButtonEnter");
      this
        .m_modioButton
        .RegisterToCallback(n"OnLeave", this, n"OnModioButtonLeave");
    }
    this.RefreshModioToolTipPos();
  }
}

// Recompute the Mod.io tooltip vertical offset against the real Mod.io row index
// instead of vanilla's hardcoded 4 / 3.
@wrapMethod(SingleplayerMenuGameController)
public final func RefreshModioToolTipPos() -> Void {
  wrappedMethod();
  if !IsDefined(this.m_modioTooltipController) {
    return;
  }
  const modioIndex = this.NeonAscendancy_FindMenuItemIndex(n"OnSwitchToModioMenu");
  if modioIndex < 0 {
    return;
  }
  let modioButton = inkCompoundRef.GetWidgetByIndex(this.m_menuList, modioIndex);
  if IsDefined(modioButton) {
    const modioBtnSize = modioButton.GetSize();
    this
      .m_modioTooltipController
      .SetMarginTop((modioBtnSize.Y + 10.0) * Cast<Float>(modioIndex));
  }
}

// Skips the EP1 base-vs-PL picker while keeping the full vanilla
// Difficulty -> LifePath -> BodyType -> CharacterCustomization -> Stats ->
// Summary chain.
@addMethod(MenuScenario_SingleplayerMenu)
protected cb func OnStartAscendancy() -> Bool {
  NcSetAscendancyStartPending(true);
  this.CloseSubMenu();
  this.SwitchToScenario(n"MenuScenario_Difficulty");
}

// On EP1 installs, vanilla initializes CharacterCustomizationSystem state in
// ExpansionNewGame and skips InitializeState/ClearState in
// CharacterCreationBackstorySelectionMenu. Because New Sandbox skips
// ExpansionNewGame, mirror the non-EP1 lifecycle here when EP1 is enabled.
@wrapMethod(CharacterCreationBackstorySelectionMenu)
protected cb func OnInitialize() -> Bool {
  if NcIsAscendancyStartPending()
    && this.GetSystemRequestsHandler().IsAdditionalContentEnabled(n"EP1") {
    let ccSys = this.GetCharacterCustomizationSystem();
    if IsDefined(ccSys) {
      ccSys.InitializeState();
      let state = ccSys.GetState();
      if IsDefined(state) {
        state.SetIsExpansionStandalone(false);
      }
    }
  }
  return wrappedMethod();
}

@wrapMethod(CharacterCreationBackstorySelectionMenu)
protected func PriorMenu() -> Void {
  if NcIsAscendancyStartPending()
    && this.GetSystemRequestsHandler().IsAdditionalContentEnabled(n"EP1") {
    let ccSys = this.GetCharacterCustomizationSystem();
    if IsDefined(ccSys) {
      ccSys.ClearState();
    }
  }
  wrappedMethod();
}

// Returning to the main menu (or any vanilla New Game / Load Game) must never
// observe an armed .gamedef redirect.
@wrapMethod(MenuScenario_SingleplayerMenu)
protected cb func OnEnterScenario(prevScenario: CName, userData: ref<IScriptable>) -> Bool {
  NcSetAscendancyStartPending(false);
  NcDisarmAscendancyStart();
  return wrappedMethod(prevScenario, userData);
}

// Arm the native .gamedef + LifePath spawn-tag redirect immediately before the
// vanilla FinalizeState + StartNewGame call site runs. Pending stays true until
// the world attaches so SanitizerSystem can also detect the clean-slate entry.
@wrapMethod(characterCreationSummaryMenu)
protected cb func OnOutroComplete(anim: ref<inkAnimProxy>) -> Bool {
  if NcIsAscendancyStartPending() {
    if IsDefined(this.m_characterCustomizationState) {
      this.m_characterCustomizationState.SetIsExpansionStandalone(false);
    }
    const armed = NcArmAscendancyStart();
    let spawnTag = "None";
    if IsDefined(this.m_characterCustomizationState) {
      let lpRec = TweakDBInterface
        .GetLifePathRecord(this.m_characterCustomizationState.GetLifePath());
      if IsDefined(lpRec) {
        spawnTag = NameToString(lpRec.NewGameSpawnTag());
      }
    }
    NcLogInfo(s"MainMenu.StartAscendancy: armed=\(armed) spawnTag=\(spawnTag)");
  }
  return wrappedMethod(anim);
}

