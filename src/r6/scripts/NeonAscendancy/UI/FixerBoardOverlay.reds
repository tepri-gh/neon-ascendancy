module NeonAscendancy.UI

import NeonAscendancy.Core.*
import NeonAscendancy.Gameplay.*
import NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem

public class FixerBoardNotification extends IScriptable {
  public let fixer: FixerHq;
  public let player: wref<PlayerPuppet>;
  public let dismissed: Bool;
}

@addField(GenericMessageNotificationData)
public let NeonAscendancy_fixerData: ref<FixerBoardNotification>;

private class FixerBoardOverlay extends IScriptable {
  private let owner: wref<GenericMessageNotification>;
  private let notification: ref<GenericMessageNotificationData>;
  private let data: ref<FixerBoardNotification>;
  private let uiSystem: wref<UISystem>;
  private let root: ref<inkCanvas>;
  private let content: ref<inkCanvas>;
  private let focus: ref<UiFocusGroup>;
  private let contracts: array<Int32>;
  private let page: Int32;
  private let confirmAbandon: Int32;
  private let feedback: String;

  public func Mount(
    owner: wref<GenericMessageNotification>,
    notification: ref<GenericMessageNotificationData>
  ) -> Void {
    this.owner = owner;
    this.notification = notification;
    let data = notification.NeonAscendancy_fixerData;
    this.data = data;
    let parent = owner.GetRootCompoundWidget();
    if !IsDefined(parent) || !IsDefined(data.player) || data.dismissed {
      this.Close();
      return;
    }
    // The notification layer owns the cursor. The modal context blocks gameplay input.
    this.uiSystem = GameInstance.GetUISystem(data.player.GetGame());
    this.uiSystem.PushGameContext(UIGameContext.ModalPopup);
    this.uiSystem.RequestNewVisualState(n"inkModalPopupState");
    let index = 0;
    while index < parent.GetNumChildren() {
      let child = parent.GetWidgetByIndex(index);
      if IsDefined(child) {
        child.SetVisible(false);
      }
      index += 1;
    }
    let size = Vector2(880.0, 526.0);
    this.root = UiCanvas(parent, 0.0, 0.0, size.X, size.Y);
    this.root.SetAnchor(inkEAnchor.Centered);
    this.root.SetAnchorPoint(Vector2(0.5, 0.5));
    this.root.SetRenderTransformPivot(Vector2(0.5, 0.5));
    let parentSize = parent.GetSize();
    let scale = MinF(parentSize.X / 1920.0, parentSize.Y / 1080.0);
    if scale > 0.0 {
      this.root.SetScale(Vector2(scale, scale));
    }
    this.focus = new UiFocusGroup();
    UiPlate(this.root, 0.0, 0.0, size.X, size.Y, UiSurfaceStyle.Overlay);
    UiHeaderBand(this.root, 0.0, 0.0, size.X, 128.0);
    this.DrawPortrait();
    UiLabel(
      this.root,
      s"FIXER NET / \(StrUpper(data.fixer.turf))",
      126.0,
      30.0,
      18,
      0.0,
      UiCyan(),
      true
    );
    UiTextBox(this.root, data.fixer.name, 126.0, 53.0, 580.0, 50.0, 34, UiBodyColor());
    UiLabel(
      this.root,
      s"STANDING  \(StrUpper(NcFixerStandingTierByName(data.fixer.contractName))) \(NcFixerStandingByName(data.fixer.contractName))",
      126.0,
      98.0,
      16,
      0.0,
      UiMutedColor(),
      true
    );
    UiRule(this.root, 28.0, 123.0, 824.0);
    this.Render();
    UiReveal(owner, this.root);
  }

  public func Unmount() -> Void {
    if IsDefined(this.uiSystem) {
      this.uiSystem.PopGameContext(UIGameContext.ModalPopup);
      this.uiSystem.RestorePreviousVisualState(n"inkModalPopupState");
      this.uiSystem = null;
    }
    if IsDefined(this.focus) {
      this.focus.Clear();
    }
    if IsDefined(this.root) {
      this.root.StopAllAnimations();
      let parent = this.owner.GetRootCompoundWidget();
      if IsDefined(parent) {
        parent.RemoveChild(this.root);
      }
    }
    this.root = null;
    this.content = null;
    this.focus = null;
    this.data = null;
    this.notification = null;
    this.owner = null;
  }

  public func Close() -> Void {
    if IsDefined(this.notification) && IsDefined(this.notification.token) {
      this.data.dismissed = true;
      this.notification.token.TriggerCallback(this.notification);
    }
  }

  private func DrawPortrait() -> Void {
    UiPlate(this.root, 28.0, 23.0, 80.0, 80.0, UiSurfaceStyle.Inset);
    let image = new inkImage();
    let atlas = Equals(this.data.fixer.portrait, n"dex") ? r"base\\gameplay\\gui\\common\\icons\\avatars\\avatars0.inkatlas" : r"base\\gameplay\\gui\\common\\icons\\avatars\\avatars_tooltips.inkatlas";
    image.SetAtlasResource(atlas);
    image.SetTexturePart(this.data.fixer.portrait);
    image.SetSize(Vector2(70.0, 70.0));
    image.SetInteractive(false);
    UiPosition(image, 33.0, 28.0);
    image.Reparent(this.root);
  }

  private func ReadContracts() -> Void {
    ArrayClear(this.contracts);
    let count = NcContractGetCount();
    let index = 0;
    while index < count {
      let id = NcContractGetId(index);
      let status = NcContractGetStatus(id);
      if (status == 0 || status == 1)
        && Equals(NcContractGetFixerName(id), this.data.fixer.contractName) {
        ArrayPush(this.contracts, id);
      }
      index += 1;
    }
    this.page = Clamp(this.page, 0, Max(0, ArraySize(this.contracts) - 1));
  }

  private func Render() -> Void {
    let focused = this.focus.GetFocusedAction();
    this.focus.Clear();
    if IsDefined(this.content) {
      this.root.RemoveChild(this.content);
    }
    this.content = UiCanvas(this.root, 0.0, 0.0, 880.0, 526.0);
    this.ReadContracts();
    let total = ArraySize(this.contracts);
    if total > 0 {
      this.DrawContract(this.contracts[this.page]);
      if total > 1 {
        if this.page > 0 {
          this.Button(n"previous", "PREV", 28.0, 458.0, 86.0, UiCyan());
        }
        UiLabel(
          this.content,
          s"\(this.page + 1) / \(total)",
          122.0,
          467.0,
          20,
          0.0,
          UiMutedColor(),
          true
        );
        if this.page + 1 < total {
          this.Button(n"next", "NEXT", 186.0, 458.0, 86.0, UiCyan());
        }
      }
    } else {
      UiLabel(this.content, "GIG BOARD", 28.0, 148.0, 19, 0.0, UiCyan(), true);
      UiTextBox(
        this.content,
        this.EmptyBoardText(),
        28.0,
        188.0,
        824.0,
        54.0,
        29,
        UiBodyColor()
      );
    }
    this.Button(n"close_board", "CLOSE", 720.0, 42.0, 132.0, UiMutedColor());
    if StrLen(this.feedback) > 0 {
      UiTextBox(this.content, this.feedback, 28.0, 400.0, 824.0, 52.0, 20, UiGold(), true);
    }
    this.focus.SetShown(UiIsGamepad(this.owner));
    let previous = this.content.GetWidgetByPathName(focused);
    if IsDefined(previous) {
      this.focus.SetWidget(previous);
    } else {
      this.focus.SetFirstAvailable();
    }
  }

  // A fixer who locked V out after an abandoned gig says how long is left;
  // otherwise the board just has no work today.
  private func EmptyBoardText() -> String {
    let until = NcFixerLockoutUntilByName(this.data.fixer.contractName);
    let now = UiGameSeconds(this.data.player);
    if until > now {
      let hours = Max(1, (until - now + 3599) / 3600);
      return s"You walked out on my last job. Come back in \(hours)h, V.";
    }
    return "No open jobs right now. Check back later, V.";
  }

  private func DrawContract(id: Int32) -> Void {
    let active = NcContractGetStatus(id) == 1;
    let node = NcContractGetTargetNodeId(id);
    let location = node > 0 ? NcMapGetNodeTooltipTitle(node) : "No fixed location";
    let tier = NcContractGetDifficulty(id);
    let reward = UiMoney(NcContractGetRewardEddies(id));
    UiLabel(
      this.content,
      active ? "ACTIVE GIG" : "OFFERED GIG",
      28.0,
      146.0,
      18,
      0.0,
      UiCyan(),
      true
    );
    UiTextBox(
      this.content,
      NcContractGetTitle(id),
      28.0,
      175.0,
      824.0,
      40.0,
      29,
      UiBodyColor()
    );
    UiTextBox(
      this.content,
      s"\(location)   /   Tier \(tier)",
      28.0,
      217.0,
      824.0,
      34.0,
      21,
      UiMutedColor()
    );
    UiTextBox(
      this.content,
      NcContractGetBriefing(id),
      28.0,
      261.0,
      824.0,
      77.0,
      22,
      UiBodyColor(),
      true
    );
    UiLabel(this.content, reward, 28.0, 356.0, 26, 0.0, UiGold(), true);
    // The sim awards the stealth bonus to these covert fixer gig kinds.
    let kind = NcContractGetKind(id);
    if Equals(kind, "fixer_informant_hit")
      || Equals(kind, "whistleblower_drop")
      || Equals(kind, "rogue_data_wipe") {
      UiLabel(
        this.content,
        "GHOST BONUS  +25% UNDETECTED",
        218.0,
        362.0,
        19,
        0.0,
        UiCyan(),
        true
      );
    }
    if active {
      this.Button(n"track", "TRACK ON MAP", 483.0, 458.0, 160.0, UiCyan());
      let confirm = this.confirmAbandon == id;
      this
        .Button(
          n"abandon",
          confirm ? "CONFIRM ABANDON" : "ABANDON",
          657.0,
          458.0,
          195.0,
          confirm ? UiCrimson() : UiAmber()
        );
    } else {
      this.Button(n"accept", "ACCEPT", 657.0, 458.0, 195.0, UiCyan());
    }
  }

  private func Button(
    action: CName,
    label: String,
    x: Float,
    y: Float,
    width: Float,
    color: HDRColor
  ) -> Void {
    let button = UiButton(this.content, action, label, width, 40.0, color, 20);
    UiPosition(button, x, y);
    button
      .RegisterToCallback(n"OnRelease", this.owner, n"NeonAscendancy_OnFixerBoardClick");
    button
      .RegisterToCallback(n"OnHoverOver", this.owner, n"NeonAscendancy_OnFixerBoardHover");
    button
      .RegisterToCallback(n"OnHoverOut", this.owner, n"NeonAscendancy_OnFixerBoardUnhover");
    this.focus.Add(button);
  }

  public func OnClick(evt: ref<inkPointerEvent>) -> Bool {
    if this.data.dismissed
      || !evt.IsAction(n"click")
      || evt.IsHandled()
      || evt.IsConsumed()
      || UiIsGamepad(this.owner) {
      return false;
    }
    let target = evt.GetCurrentTarget();
    if !IsDefined(target) {
      return false;
    }
    UiConsume(evt);
    this.focus.SetWidget(target);
    this.Activate(target.GetName());
    return true;
  }

  public func HandleInput(evt: ref<inkPointerEvent>) -> Bool {
    if this.data.dismissed || evt.IsHandled() || evt.IsConsumed() {
      return false;
    }
    if evt.IsAction(n"cancel")
      || evt.IsAction(n"close_popup")
      || evt.IsAction(n"HolsterWeapon") {
      UiConsume(evt);
      this.Close();
      return true;
    }
    let direction = UiDirection(evt);
    if evt.IsAction(n"popup_moveLeft") {
      direction = Vector2(-1.0, 0.0);
    } else if evt.IsAction(n"popup_moveRight") {
      direction = Vector2(1.0, 0.0);
    } else if evt.IsAction(n"popup_moveUp") {
      direction = Vector2(0.0, -1.0);
    } else if evt.IsAction(n"popup_moveDown") {
      direction = Vector2(0.0, 1.0);
    }
    if direction.X != 0.0 || direction.Y != 0.0 {
      this.focus.SetShown(true);
      this.focus.Move(direction);
      UiConsume(evt);
      return true;
    }
    if evt.IsAction(n"proceed") && UiIsGamepad(this.owner) {
      UiConsume(evt);
      this.Activate(this.focus.GetFocusedAction());
      return true;
    }
    return false;
  }

  private func Activate(action: CName) -> Void {
    if Equals(action, n"close_board") {
      this.Close();
      return;
    }
    if Equals(action, n"previous") || Equals(action, n"next") {
      this.page += (Equals(action, n"previous") ? -1 : 1);
      this.confirmAbandon = 0;
      this.feedback = "";
      this.Render();
      return;
    }
    let player = this.data.player;
    if !IsDefined(player) {
      this.Close();
      return;
    }
    if ArraySize(this.contracts) == 0 {
      return;
    }
    let id = this.contracts[this.page];
    let status = NcContractGetStatus(id);
    if !Equals(NcContractGetFixerName(id), this.data.fixer.contractName)
      || status != 0 && status != 1 {
      this.feedback = "That job is off the board.";
      this.Render();
      return;
    }
    let seconds = UiGameSeconds(player);
    switch action {
      case n"accept":
        if status == 0 && NcContractAccept(id, seconds) {
          NeonAscendancy_TrackContract(player, 0);
          this.SyncRevision(player);
          this.feedback = "Job accepted.";
        } else {
          this.feedback = "Can\'t take that job right now, V.";
        }
        break;
      case n"track":
        let point = NcRunnerObjectivePoint(id, 0);
        if status == 1 && point.W > 0.0 {
          let focus = new AscendancyMapFocus();
          focus.contractId = id;
          focus.trackContract = true;
          focus.m_moveTo = Vector3(point.X, point.Y, point.Z);
          let request = UiOpenMenu(n"world_map");
          request.m_eventData.userData = focus;
          request.m_eventData.m_overrideDefaultUserData = true;
          let owner = this.owner;
          this.Close();
          owner.QueueBroadcastEvent(request);
          return;
        }
        this.feedback = "No active map objective for this job.";
        break;
      case n"abandon":
        if status == 1 {
          if this.confirmAbandon == id {
            this.confirmAbandon = 0;
            this.feedback = NcContractAbandon(id, seconds);
            if NcContractGetStatus(id) != 1 {
              NeonAscendancy_OnContractAbandoned(player, id);
              this.SyncRevision(player);
            }
          } else {
            this.confirmAbandon = id;
            this.feedback = "Walk away and this fixer will cut you off for 48 hours.";
          }
        }
        break;
    }
    this.Render();
  }

  private func SyncRevision(player: wref<PlayerPuppet>) -> Void {
    let anchor = GameInstance
      .GetScriptableSystemsContainer(player.GetGame())
      .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
    if IsDefined(anchor) {
      anchor.SyncPublishedRevision();
    }
  }
}

@addField(GenericMessageNotification)
private let NeonAscendancy_fixerBoard: ref<FixerBoardOverlay>;

@wrapMethod(GenericMessageNotification)
protected cb func OnInitialize() -> Bool {
  let notification = this.GetRootWidget().GetUserData(n"GenericMessageNotificationData") as GenericMessageNotificationData;
  if !IsDefined(notification) || !IsDefined(notification.NeonAscendancy_fixerData) {
    return wrappedMethod();
  }
  this.NeonAscendancy_fixerBoard = new FixerBoardOverlay();
  this
    .RegisterToGlobalInputCallback(n"OnPreOnPress", this, n"NeonAscendancy_OnFixerBoardPress");
  this.NeonAscendancy_fixerBoard.Mount(this, notification);
  return true;
}

@wrapMethod(GenericMessageNotification)
protected cb func OnUninitialize() -> Bool {
  if !IsDefined(this.NeonAscendancy_fixerBoard) {
    return wrappedMethod();
  }
  this
    .UnregisterFromGlobalInputCallback(n"OnPreOnPress", this, n"NeonAscendancy_OnFixerBoardPress");
  this.NeonAscendancy_fixerBoard.Unmount();
  this.NeonAscendancy_fixerBoard = null;
  return true;
}

@addMethod(GenericMessageNotification)
protected cb func NeonAscendancy_OnFixerBoardPress(evt: ref<inkPointerEvent>) -> Bool {
  return IsDefined(this.NeonAscendancy_fixerBoard)
    && this.NeonAscendancy_fixerBoard.HandleInput(evt);
}

@addMethod(GenericMessageNotification)
protected cb func NeonAscendancy_OnFixerBoardClick(evt: ref<inkPointerEvent>) -> Bool {
  return IsDefined(this.NeonAscendancy_fixerBoard)
    && this.NeonAscendancy_fixerBoard.OnClick(evt);
}

@addMethod(GenericMessageNotification)
protected cb func NeonAscendancy_OnFixerBoardHover(evt: ref<inkPointerEvent>) -> Bool {
  UiSetControlHover(evt.GetCurrentTarget(), !UiIsGamepad(this));
  return true;
}

@addMethod(GenericMessageNotification)
protected cb func NeonAscendancy_OnFixerBoardUnhover(evt: ref<inkPointerEvent>) -> Bool {
  UiSetControlHover(evt.GetCurrentTarget(), false);
  return true;
}

