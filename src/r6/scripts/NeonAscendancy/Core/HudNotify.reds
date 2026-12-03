module NeonAscendancy.Core

// Push a short HUD onscreen toast using the vanilla UI_Notifications blackboard.
public func NeonAscendancy_ShowHudNotice(game: GameInstance, text: String, opt warning: Bool) -> Void {
  if !GameInstance.IsValid(game) || Equals(text, "") {
    return;
  }
  let bb = GameInstance
    .GetBlackboardSystem(game)
    .Get(GetAllBlackboardDefs().UI_Notifications);
  if !IsDefined(bb) {
    return;
  }
  let msg: SimpleScreenMessage;
  msg.isShown = true;
  msg.duration = 5.0;
  msg.message = text;
  msg.type = SimpleMessageType.Neutral;
  let notifications = GetAllBlackboardDefs().UI_Notifications;
  if warning {
    bb.SetVariant(notifications.WarningMessage, ToVariant(msg), true);
  } else {
    bb.SetVariant(notifications.OnscreenMessage, ToVariant(msg), true);
  }
}

