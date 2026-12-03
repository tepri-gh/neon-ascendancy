module NeonAscendancy.UI

import NeonAscendancy.Sandbox.*

// Decision A2: the item only exists inside an active Ascendancy run (clean-slate
// boot or an enabled sanitizer), so vanilla campaign saves stay 100% untouched.
@wrapMethod(PauseMenuGameController)
private func PopulateMenuItemList() -> Void {
  wrappedMethod();
  let qs = GameInstance.GetQuestsSystem(this.m_gameInstance);
  const cleanSlateRun = IsDefined(qs) && qs.GetFact(n"na_clean_slate") > 0;
  if cleanSlateRun || NeonAscendancy_IsSanitizerEnabled(this.m_gameInstance) {
    this.AddMenuItem("ASCENDANCY HUB", n"NeonAscendancy_PauseAction");
    this.m_menuListController.Refresh();
  }
}

@wrapMethod(PauseMenuGameController)
protected cb func OnMenuItemActivated(index: Int32, target: ref<ListItemController>) -> Bool {
  const data = target.GetData() as PauseMenuListItemData;
  if IsDefined(data) && Equals(data.eventName, n"NeonAscendancy_PauseAction") {
    this.PlaySound(n"Button", n"OnPress");
    let event = new StartHubMenuEvent();
    event.SetStartMenu(n"quest_log");
    let ui = GameInstance.GetUISystem(this.m_gameInstance);
    this.m_menuEventDispatcher.SpawnEvent(n"OnClosePauseMenu");
    ui.QueueEvent(event);
    return true;
  }
  return wrappedMethod(index, target);
}

