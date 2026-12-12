module NeonAscendancy.UI

import NeonAscendancy.Core.*
import NeonAscendancy.Gameplay.*

public class PhoneSmsNotification extends IScriptable {
  public let player: wref<PlayerPuppet>;
  public let initialThreadId: Int32;
  public let dismissed: Bool;
}

@addField(GenericMessageNotificationData)
public let NeonAscendancy_phoneSmsData: ref<PhoneSmsNotification>;

// Unpacks 0xRRGGBBAA Uint32 without hex literals (redscript 1.x uses decimal Uint32).
private func NeonAscendancy_UnpackRgbaColor(rgba: Uint32) -> HDRColor {
  if rgba == 0u {
    return UiCyan();
  }
  let r = Cast<Float>(rgba / 16777216u % 256u) / 255.0;
  let g = Cast<Float>(rgba / 65536u % 256u) / 255.0;
  let b = Cast<Float>(rgba / 256u % 256u) / 255.0;
  return HDRColor(MaxF(0.18, r), MaxF(0.18, g), MaxF(0.18, b), 1.0);
}

private func NeonAscendancy_SenderInitials(sender: String, portraitKey: String) -> String {
  if Equals(portraitKey, "ncpd") {
    return "NCPD";
  }
  if Equals(portraitKey, "racing") {
    return "GRID";
  }
  let trimmed = StrUpper(sender);
  if StrLen(trimmed) >= 2 {
    return StrLeft(trimmed, 2);
  }
  return "NC";
}

private func NeonAscendancy_DrawCommsAvatar(
  parent: wref<inkCompoundWidget>,
  x: Float,
  y: Float,
  size: Float,
  portraitKey: String,
  senderName: String,
  accent: HDRColor
) -> Void {
  UiPlate(parent, x, y, size, size, UiSurfaceStyle.Inset);
  UiRect(parent, x + 2.0, y + 2.0, size - 4.0, 3.0, accent);

  if StrBeginsWith(portraitKey, "c_") || Equals(portraitKey, "dex") {
    let img = new inkImage();
    let atlas = Equals(portraitKey, "dex") ? r"base\\gameplay\\gui\\common\\icons\\avatars\\avatars0.inkatlas" : r"base\\gameplay\\gui\\common\\icons\\avatars\\avatars_tooltips.inkatlas";
    img.SetAtlasResource(atlas);
    img.SetTexturePart(StringToName(portraitKey));
    img.SetSize(Vector2(size - 10.0, size - 10.0));
    img.SetInteractive(false);
    UiPosition(img, x + 5.0, y + 5.0);
    img.Reparent(parent);
    return;
  }

  if Equals(portraitKey, "racing") {
    let icon = new inkImage();
    icon.SetAtlasResource(r"mod\\neon_ascendancy\\ui\\racing_icons.inkatlas");
    icon.SetTexturePart(n"na_race_trophy");
    icon.SetTintColor(UiGold());
    icon.SetSize(Vector2(size - 18.0, size - 18.0));
    icon.SetInteractive(false);
    UiPosition(icon, x + 9.0, y + 9.0);
    icon.Reparent(parent);
    return;
  }

  let badge = UiText(
    NeonAscendancy_SenderInitials(senderName, portraitKey),
    Cast<Int32>(size * 0.34),
    accent,
    0.0,
    true
  );
  UiConstrainText(badge, size, size);
  badge.SetHorizontalAlignment(textHorizontalAlignment.Center);
  badge.SetVerticalAlignment(textVerticalAlignment.Center);
  UiPosition(badge, x, y);
  badge.Reparent(parent);
}

private func NeonAscendancy_FormatGameClock(gameSeconds: Int32) -> String {
  if gameSeconds <= 0 {
    return "LIVE";
  }
  let day = gameSeconds / 86400 + 1;
  let rem = gameSeconds % 86400;
  let hour = rem / 3600;
  let minute = rem % 3600 / 60;
  let hh = hour < 10 ? s"0\(hour)" : s"\(hour)";
  let mm = minute < 10 ? s"0\(minute)" : s"\(minute)";
  return s"DAY \(day)  \(hh):\(mm)";
}

// ============================================================================
// Part A: Codeware-free Incoming Phone SMS HUD Toast (attached to HUD root)
// ============================================================================
@addField(MinimapContainerController)
private let NeonAscendancy_smsHudHost: wref<inkCompoundWidget>;

@addField(MinimapContainerController)
private let NeonAscendancy_smsHudRoot: wref<inkCanvas>;

@addField(MinimapContainerController)
private let NeonAscendancy_smsHudTickProxy: ref<inkAnimProxy>;

@addField(MinimapContainerController)
private let NeonAscendancy_smsToastPanel: wref<inkCanvas>;

@addField(MinimapContainerController)
private let NeonAscendancy_smsToastAccent: wref<inkRectangle>;

@addField(MinimapContainerController)
private let NeonAscendancy_smsToastAvatar: wref<inkCanvas>;

@addField(MinimapContainerController)
private let NeonAscendancy_smsToastBanner: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_smsToastSender: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_smsToastSubject: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_smsToastPreview: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_smsToastHint: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_smsPillPanel: wref<inkCanvas>;

@addField(MinimapContainerController)
private let NeonAscendancy_smsPillText: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_smsLastPortraitKey: String;

@addField(MinimapContainerController)
private let NeonAscendancy_smsLastSender: String;

@addMethod(MinimapContainerController)
private final func NeonAscendancy_FindSmsHudHost() -> wref<inkCompoundWidget> {
  let cur = this.GetRootWidget();
  let topCompound: wref<inkCompoundWidget>;
  while IsDefined(cur) {
    let cmp = cur as inkCompoundWidget;
    if IsDefined(cmp) {
      topCompound = cmp;
    }
    cur = cur.GetParentWidget();
  }
  return topCompound;
}

@addMethod(MinimapContainerController)
private final func NeonAscendancy_EnsureSmsHudBuilt() -> Void {
  if IsDefined(this.NeonAscendancy_smsHudRoot) {
    return;
  }
  let host = this.NeonAscendancy_FindSmsHudHost();
  if !IsDefined(host) {
    return;
  }
  host.RemoveChildByName(n"NeonAscendancy_PhoneSmsHudRoot");

  let root = new inkCanvas();
  root.SetName(n"NeonAscendancy_PhoneSmsHudRoot");
  root.SetAnchor(inkEAnchor.Fill);
  root.SetInteractive(false);
  root.Reparent(host);
  this.NeonAscendancy_smsHudHost = host;
  this.NeonAscendancy_smsHudRoot = root;

  // Incoming SMS card (left-mid screen, authentic Cyberpunk incoming-text slot).
  let card = UiCanvas(root, 72.0, 440.0, 920.0, 232.0);
  card.SetAnchor(inkEAnchor.TopLeft);
  card.SetInteractive(false);
  UiPlate(card, 0.0, 0.0, 920.0, 232.0, UiSurfaceStyle.Overlay);
  let accentBar = UiRect(card, 2.0, 2.0, 10.0, 228.0, UiCyan());

  let avatarSlot = UiCanvas(card, 28.0, 32.0, 128.0, 128.0);
  avatarSlot.SetInteractive(false);

  let banner = UiText("INCOMING MESSAGE", 22, UiCyan(), 0.0, true);
  UiConstrainText(banner, 720.0, 30.0);
  banner.SetLetterCase(textLetterCase.UpperCase);
  UiPosition(banner, 178.0, 20.0);
  banner.Reparent(card);

  let sender = UiText("", 36, UiBodyColor(), 0.0, true);
  UiConstrainText(sender, 720.0, 46.0);
  UiPosition(sender, 178.0, 50.0);
  sender.Reparent(card);

  let subj = UiText("", 24, UiGold(), 0.0, true);
  UiConstrainText(subj, 720.0, 34.0);
  UiPosition(subj, 178.0, 98.0);
  subj.Reparent(card);

  let preview = UiText("", 22, UiMutedColor(), 716.0, false);
  UiConstrainText(preview, 716.0, 56.0, true);
  UiPosition(preview, 178.0, 134.0);
  preview.Reparent(card);

  UiRule(card, 28.0, 192.0, 864.0);

  let hint = UiText("[T] OPEN MESSAGE", 22, UiCyan(), 0.0, true);
  UiConstrainText(hint, 864.0, 32.0);
  hint.SetLetterCase(textLetterCase.UpperCase);
  UiPosition(hint, 28.0, 196.0);
  hint.Reparent(card);

  card.SetVisible(false);
  this.NeonAscendancy_smsToastPanel = card;
  this.NeonAscendancy_smsToastAccent = accentBar;
  this.NeonAscendancy_smsToastAvatar = avatarSlot;
  this.NeonAscendancy_smsToastBanner = banner;
  this.NeonAscendancy_smsToastSender = sender;
  this.NeonAscendancy_smsToastSubject = subj;
  this.NeonAscendancy_smsToastPreview = preview;
  this.NeonAscendancy_smsToastHint = hint;

  // Compact unread indicator pill when toast fades while messages remain unread.
  let pill = UiCanvas(root, 72.0, 440.0, 420.0, 56.0);
  pill.SetAnchor(inkEAnchor.TopLeft);
  pill.SetInteractive(false);
  UiPlate(pill, 0.0, 0.0, 420.0, 56.0, UiSurfaceStyle.Readout);
  UiRect(pill, 2.0, 2.0, 8.0, 52.0, UiCyan());

  let pillTxt = UiText("", 24, UiCyan(), 0.0, true);
  UiConstrainText(pillTxt, 390.0, 40.0);
  pillTxt.SetVerticalAlignment(textVerticalAlignment.Center);
  pillTxt.SetLetterCase(textLetterCase.UpperCase);
  UiPosition(pillTxt, 20.0, 8.0);
  pillTxt.Reparent(pill);

  pill.SetVisible(false);
  this.NeonAscendancy_smsPillPanel = pill;
  this.NeonAscendancy_smsPillText = pillTxt;

  this.NeonAscendancy_StartSmsHudTicker();
}

@addMethod(MinimapContainerController)
private final func NeonAscendancy_StartSmsHudTicker() -> Void {
  if !IsDefined(this.NeonAscendancy_smsHudRoot) {
    return;
  }
  if IsDefined(this.NeonAscendancy_smsHudTickProxy) {
    this
      .NeonAscendancy_smsHudTickProxy
      .UnregisterFromCallback(inkanimEventType.OnEndLoop, this, n"NeonAscendancy_OnSmsHudTick");
    this.NeonAscendancy_smsHudTickProxy.Stop();
    this.NeonAscendancy_smsHudTickProxy = null;
  }
  let anim = new inkAnimDef();
  let interp = new inkAnimTransparency();
  interp.SetStartTransparency(1.0);
  interp.SetEndTransparency(1.0);
  interp.SetDuration(0.25);
  interp.SetType(inkanimInterpolationType.Linear);
  interp.SetMode(inkanimInterpolationMode.EasyIn);
  anim.AddInterpolator(interp);
  let options: inkAnimOptions;
  options.loopType = inkanimLoopType.Cycle;
  options.loopInfinite = true;
  this.NeonAscendancy_smsHudTickProxy = this.NeonAscendancy_smsHudRoot.PlayAnimationWithOptions(anim, options);
  if IsDefined(this.NeonAscendancy_smsHudTickProxy) {
    this
      .NeonAscendancy_smsHudTickProxy
      .RegisterToCallback(inkanimEventType.OnEndLoop, this, n"NeonAscendancy_OnSmsHudTick");
  }
}

@addMethod(MinimapContainerController)
private final func NeonAscendancy_TeardownSmsHud() -> Void {
  if IsDefined(this.NeonAscendancy_smsHudTickProxy) {
    this
      .NeonAscendancy_smsHudTickProxy
      .UnregisterFromCallback(inkanimEventType.OnEndLoop, this, n"NeonAscendancy_OnSmsHudTick");
    this.NeonAscendancy_smsHudTickProxy.Stop();
    this.NeonAscendancy_smsHudTickProxy = null;
  }
  if IsDefined(this.NeonAscendancy_smsHudHost)
    && IsDefined(this.NeonAscendancy_smsHudRoot) {
    this.NeonAscendancy_smsHudRoot.StopAllAnimations();
    this.NeonAscendancy_smsHudHost.RemoveChild(this.NeonAscendancy_smsHudRoot);
  }
  this.NeonAscendancy_smsHudHost = null;
  this.NeonAscendancy_smsHudRoot = null;
  this.NeonAscendancy_smsToastPanel = null;
  this.NeonAscendancy_smsPillPanel = null;
}

@addMethod(MinimapContainerController)
protected cb func NeonAscendancy_OnSmsHudTick(proxy: ref<inkAnimProxy>) -> Bool {
  if !IsDefined(this.NeonAscendancy_smsToastPanel)
    || !IsDefined(this.NeonAscendancy_smsPillPanel) {
    return true;
  }
  let player = this.GetPlayerControlledObject();
  if !IsDefined(player) {
    this.NeonAscendancy_smsToastPanel.SetVisible(false);
    this.NeonAscendancy_smsPillPanel.SetVisible(false);
    return true;
  }
  let game = player.GetGame();
  let ui = GameInstance.GetBlackboardSystem(game).Get(GetAllBlackboardDefs().UI_System);
  if !IsDefined(ui) || ui.GetBool(GetAllBlackboardDefs().UI_System.IsInMenu) {
    this.NeonAscendancy_smsToastPanel.SetVisible(false);
    this.NeonAscendancy_smsPillPanel.SetVisible(false);
    return true;
  }
  let smsSys = NeonAscendancy_PhoneSms(game);
  if !IsDefined(smsSys) {
    this.NeonAscendancy_smsToastPanel.SetVisible(false);
    this.NeonAscendancy_smsPillPanel.SetVisible(false);
    return true;
  }

  let unread = NcCommsGetUnreadCount();
  if smsSys.IsToastVisible() {
    let accent = NeonAscendancy_UnpackRgbaColor(smsSys.GetToastAccentRgba());
    let sender = smsSys.GetToastSender();
    let portrait = smsSys.GetToastPortrait();
    let tag = smsSys.GetToastTag();
    this.NeonAscendancy_smsToastAccent.SetTintColor(accent);
    this
      .NeonAscendancy_smsToastBanner
      .SetText(
        smsSys.IsToastDossier() ? s"DOSSIER RECEIVED // \(tag)" : s"NEW MESSAGE // \(tag)"
      );
    this
      .NeonAscendancy_smsToastBanner
      .SetTintColor(smsSys.IsToastDossier() ? UiGold() : accent);
    this.NeonAscendancy_smsToastSender.SetText(sender);
    this.NeonAscendancy_smsToastSubject.SetText(smsSys.GetToastSubject());
    this.NeonAscendancy_smsToastPreview.SetText(smsSys.GetToastPreview());
    this
      .NeonAscendancy_smsToastHint
      .SetText(
        unread > 1 ? s"[T] OPEN MESSAGE   |   \(unread) UNREAD IN INBOX" : "[T] OPEN MESSAGE"
      );

    if NotEquals(portrait, this.NeonAscendancy_smsLastPortraitKey)
      || NotEquals(sender, this.NeonAscendancy_smsLastSender) {
      this.NeonAscendancy_smsLastPortraitKey = portrait;
      this.NeonAscendancy_smsLastSender = sender;
      this.NeonAscendancy_smsToastAvatar.RemoveAllChildren();
      NeonAscendancy_DrawCommsAvatar(
        this.NeonAscendancy_smsToastAvatar,
        0.0,
        0.0,
        128.0,
        portrait,
        sender,
        accent
      );
    }

    this.NeonAscendancy_smsToastPanel.SetVisible(true);
    this.NeonAscendancy_smsPillPanel.SetVisible(false);
  } else {
    this.NeonAscendancy_smsToastPanel.SetVisible(false);
    if unread > 0 {
      this
        .NeonAscendancy_smsPillText
        .SetText(unread == 1 ? "[T] 1 UNREAD MESSAGE" : s"[T] \(unread) UNREAD MESSAGES");
      this.NeonAscendancy_smsPillPanel.SetVisible(true);
    } else {
      this.NeonAscendancy_smsPillPanel.SetVisible(false);
    }
  }
  return true;
}

@wrapMethod(MinimapContainerController)
protected cb func OnInitialize() -> Bool {
  const res = wrappedMethod();
  this.NeonAscendancy_EnsureSmsHudBuilt();
  return res;
}

@wrapMethod(MinimapContainerController)
protected cb func OnPlayerAttach(player: ref<GameObject>) -> Bool {
  const res = wrappedMethod(player);
  this.NeonAscendancy_EnsureSmsHudBuilt();
  return res;
}

@wrapMethod(MinimapContainerController)
protected cb func OnPlayerDetach(player: ref<GameObject>) -> Bool {
  if IsDefined(this.NeonAscendancy_smsToastPanel) {
    this.NeonAscendancy_smsToastPanel.SetVisible(false);
  }
  if IsDefined(this.NeonAscendancy_smsPillPanel) {
    this.NeonAscendancy_smsPillPanel.SetVisible(false);
  }
  return wrappedMethod(player);
}

@wrapMethod(MinimapContainerController)
protected cb func OnUnitialize() -> Bool {
  this.NeonAscendancy_TeardownSmsHud();
  return wrappedMethod();
}

// ============================================================================
// Part B: 2-Pane Codeware-Free Phone Messenger Reader (GenericMessageNotification)
// ============================================================================
private class PhoneSmsOverlay extends IScriptable {
  private let owner: wref<GenericMessageNotification>;
  private let notification: ref<GenericMessageNotificationData>;
  private let data: ref<PhoneSmsNotification>;
  private let uiSystem: wref<UISystem>;
  private let root: ref<inkCanvas>;
  private let content: ref<inkCanvas>;
  private let focus: ref<UiFocusGroup>;
  // Filter: 0 = ALL, 1 = CONTRACTS, 2 = BOUNTIES, 3 = RACES
  private let filterMode: Int32;
  private let threadIds: array<Int32>;
  private let selectedThreadId: Int32;
  private let threadPage: Int32;
  private let msgPage: Int32;
  private let feedback: String;

  public func Mount(
    owner: wref<GenericMessageNotification>,
    notification: ref<GenericMessageNotificationData>
  ) -> Void {
    this.owner = owner;
    this.notification = notification;
    let data = notification.NeonAscendancy_phoneSmsData;
    this.data = data;
    let parent = owner.GetRootCompoundWidget();
    if !IsDefined(parent) || !IsDefined(data.player) || data.dismissed {
      this.Close();
      return;
    }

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

    let size = Vector2(1240.0, 700.0);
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
    this.selectedThreadId = data.initialThreadId;
    if this.selectedThreadId > 0 {
      NcCommsMarkThreadRead(this.selectedThreadId);
    }

    UiPlate(this.root, 0.0, 0.0, size.X, size.Y, UiSurfaceStyle.Overlay);
    UiHeaderBand(this.root, 0.0, 0.0, size.X, 74.0);
    UiSectionTitle(this.root, "NIGHT CITY MESSENGER // ENCRYPTED COMMS", 28.0, 18.0, 700.0, 30);
    UiRule(this.root, 24.0, 74.0, 1192.0);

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

  private func AddControl(
    parent: wref<inkCompoundWidget>,
    btnName: CName,
    label: String,
    x: Float,
    y: Float,
    w: Float,
    h: Float,
    accent: HDRColor,
    fontSize: Int32,
    opt style: UiControlStyle,
    opt active: Bool
  ) -> ref<inkCanvas> {
    let btn = UiButton(parent, btnName, label, w, h, accent, fontSize, style);
    UiPosition(btn, x, y);
    if active {
      UiHighlight(btn, true, accent);
    }
    btn
      .RegisterToCallback(n"OnRelease", this.owner, n"NeonAscendancy_OnPhoneSmsClick");
    btn
      .RegisterToCallback(n"OnHoverOver", this.owner, n"NeonAscendancy_OnPhoneSmsHover");
    btn
      .RegisterToCallback(n"OnHoverOut", this.owner, n"NeonAscendancy_OnPhoneSmsUnhover");
    this.focus.Add(btn);
    return btn;
  }

  private func LoadFilteredThreads() -> Void {
    ArrayClear(this.threadIds);
    let allIds = NcCommsGetThreadIds();
    for tid in allIds {
      let meta = NcCommsGetThreadMeta(tid);
      if ArraySize(meta) < 10 {
        continue;
      }
      let flair = meta[5];
      let raceId = StringToInt(meta[8]);
      let isBounty = Equals(flair, "ncpd_and_maxtac");
      let isRace = raceId > 0 || Equals(flair, "underground_racing");
      let include = this.filterMode
        == 0
        || this.filterMode == 1 && !isBounty && !isRace
        || this.filterMode == 2 && isBounty
        || this.filterMode == 3 && isRace;
      if include {
        ArrayPush(this.threadIds, tid);
      }
    }
    if ArraySize(this.threadIds) == 0 {
      this.selectedThreadId = 0;
      this.threadPage = 0;
      return;
    }
    if !ArrayContains(this.threadIds, this.selectedThreadId) {
      this.selectedThreadId = this.threadIds[0];
      this.msgPage = 0;
      NcCommsMarkThreadRead(this.selectedThreadId);
    }
    let maxPage = (ArraySize(this.threadIds) - 1) / 6;
    this.threadPage = Clamp(this.threadPage, 0, Max(0, maxPage));
  }

  private func Render() -> Void {
    this.focus.Clear();
    if IsDefined(this.content) {
      this.root.RemoveChild(this.content);
    }
    this.content = UiCanvas(this.root, 0.0, 0.0, 1240.0, 700.0);
    this.LoadFilteredThreads();

    // Header actions (Unread count, Mark All Read, Close).
    let unread = NcCommsGetUnreadCount();
    UiLabel(
      this.content,
      unread > 0 ? s"\(unread) UNREAD" : "ALL CAUGHT UP",
      740.0,
      24.0,
      18,
      160.0,
      unread > 0 ? UiCyan() : UiMutedColor(),
      true
    );
    this
      .AddControl(
        this.content,
        n"mark_all",
        "MARK READ",
        920.0,
        17.0,
        140.0,
        38.0,
        UiCyan(),
        18
      );
    this
      .AddControl(
        this.content,
        n"close",
        "CLOSE [ESC]",
        1072.0,
        17.0,
        142.0,
        38.0,
        UiCrimson(),
        18
      );

    // Filter bar above left pane.
    this
      .AddControl(
        this.content,
        n"f_0",
        "ALL",
        24.0,
        88.0,
        74.0,
        34.0,
        UiBodyColor(),
        16,
        UiControlStyle.Tab,
        this.filterMode == 0
      );
    this
      .AddControl(
        this.content,
        n"f_1",
        "OPS",
        104.0,
        88.0,
        84.0,
        34.0,
        UiBodyColor(),
        16,
        UiControlStyle.Tab,
        this.filterMode == 1
      );
    this
      .AddControl(
        this.content,
        n"f_2",
        "NCPD",
        194.0,
        88.0,
        94.0,
        34.0,
        UiCyan(),
        16,
        UiControlStyle.Tab,
        this.filterMode == 2
      );
    this
      .AddControl(
        this.content,
        n"f_3",
        "RACING",
        294.0,
        88.0,
        106.0,
        34.0,
        UiGold(),
        16,
        UiControlStyle.Tab,
        this.filterMode == 3
      );

    // Left Pane: Thread List (6 threads per page).
    UiPlate(this.content, 24.0, 130.0, 380.0, 504.0, UiSurfaceStyle.Panel);
    let totalThreads = ArraySize(this.threadIds);
    if totalThreads == 0 {
      UiTextBox(
        this.content,
        "No messages in this channel yet.\n\nAccept a contract, claim an NCPD warrant, or enter a street race to receive live encrypted briefings and dossiers.",
        44.0,
        164.0,
        340.0,
        240.0,
        20,
        UiMutedColor(),
        true
      );
    } else {
      let startIdx = this.threadPage * 6;
      let row = 0;
      while row < 6 && startIdx + row < totalThreads {
        let tid = this.threadIds[startIdx + row];
        let meta = NcCommsGetThreadMeta(tid);
        if ArraySize(meta) >= 10 {
          let rowY = 140.0 + Cast<Float>(row) * 80.0;
          let selected = tid == this.selectedThreadId;
          let accent = NeonAscendancy_UnpackRgbaColor(NcCommsGetThreadAccentRgba(tid));
          let btnName = StringToName(s"t_\(row)");
          let btn = this
            .AddControl(
              this.content,
              btnName,
              "",
              34.0,
              rowY,
              360.0,
              72.0,
              accent,
              18,
              UiControlStyle.Row,
              selected
            );
          NeonAscendancy_DrawCommsAvatar(btn, 10.0, 10.0, 52.0, meta[2], meta[0], accent);
          let tUnread = StringToInt(meta[6]);
          if tUnread > 0 {
            UiRect(btn, 342.0, 12.0, 10.0, 10.0, UiCyan());
          }
          UiTextBox(
            btn,
            meta[0],
            72.0,
            8.0,
            262.0,
            24.0,
            20,
            selected ? UiCyan() : UiBodyColor()
          );
          UiTextBox(btn, meta[3], 72.0, 31.0, 274.0, 20.0, 16, UiGold());
          UiTextBox(btn, meta[4], 72.0, 50.0, 274.0, 18.0, 14, UiMutedColor());
        }
        row += 1;
      }
    }

    // Left pane paging footer.
    let totalThreadPages = Max(1, (totalThreads + 5) / 6);
    if totalThreadPages > 1 {
      this
        .AddControl(
          this.content,
          n"t_prev",
          "< PREV",
          24.0,
          644.0,
          116.0,
          36.0,
          UiBodyColor(),
          17
        );
      UiLabel(
        this.content,
        s"PAGE \(this.threadPage + 1) / \(totalThreadPages)",
        148.0,
        651.0,
        17,
        130.0,
        UiMutedColor()
      );
      this
        .AddControl(
          this.content,
          n"t_next",
          "NEXT >",
          288.0,
          644.0,
          116.0,
          36.0,
          UiBodyColor(),
          17
        );
    }

    // Right Pane: Conversation Transcript + Dossier Card.
    UiPlate(this.content, 422.0, 88.0, 794.0, 546.0, UiSurfaceStyle.Panel);
    if this.selectedThreadId > 0 {
      this.RenderSelectedThread();
    } else {
      UiTextBox(
        this.content,
        "Select a thread on the left to read briefings, target dossiers, and job debriefs.",
        452.0,
        140.0,
        720.0,
        80.0,
        22,
        UiMutedColor(),
        true
      );
    }

    if StrLen(this.feedback) > 0 {
      UiTextBox(this.content, this.feedback, 422.0, 648.0, 794.0, 32.0, 19, UiCyan());
    }

    this.focus.SetShown(UiIsGamepad(this.owner));
    this.focus.SetFirstAvailable();
  }

  private func RenderSelectedThread() -> Void {
    let meta = NcCommsGetThreadMeta(this.selectedThreadId);
    if ArraySize(meta) < 10 {
      return;
    }
    let accent = NeonAscendancy_UnpackRgbaColor(NcCommsGetThreadAccentRgba(this.selectedThreadId));
    let contractId = StringToInt(meta[7]);

    // Thread header bar.
    UiHeaderBand(this.content, 422.0, 88.0, 794.0, 92.0);
    NeonAscendancy_DrawCommsAvatar(this.content, 440.0, 100.0, 68.0, meta[2], meta[0], accent);
    UiTextBox(this.content, StrUpper(meta[1]), 524.0, 100.0, 440.0, 24.0, 16, accent);
    UiTextBox(this.content, meta[0], 524.0, 122.0, 440.0, 34.0, 28, UiBodyColor());
    UiTextBox(this.content, meta[3], 524.0, 156.0, 440.0, 22.0, 16, UiGold());

    if contractId > 0 && NcContractGetStatus(contractId) == 1 {
      this
        .AddControl(
          this.content,
          n"track_obj",
          "TRACK OBJECTIVE",
          976.0,
          114.0,
          222.0,
          42.0,
          UiCyan(),
          18
        );
    }
    UiRule(this.content, 438.0, 180.0, 762.0);

    // Message bubbles inside this thread (2 per page so Beat 1 + Beat 2 fit cleanly together).
    let msgIds = NcCommsGetThreadMessageIds(this.selectedThreadId);
    let totalMsgs = ArraySize(msgIds);
    let maxMsgPage = Max(0, (totalMsgs - 1) / 2);
    this.msgPage = Clamp(this.msgPage, 0, maxMsgPage);

    let y = 194.0;
    let startIdx = this.msgPage * 2;
    let shown = 0;
    while shown < 2 && startIdx + shown < totalMsgs {
      let mid = msgIds[startIdx + shown];
      let fields = NcCommsGetMessageFields(mid);
      if ArraySize(fields) >= 11 {
        let subj = fields[3];
        let body = fields[4];
        let signoff = fields[5];
        let attTitle = fields[6];
        let attBody = fields[7];
        let clock = NeonAscendancy_FormatGameClock(NcCommsGetMessageGameSeconds(mid));
        let hasAtt = StrLen(attTitle) > 0 && StrLen(attBody) > 0;
        let boxH = hasAtt ? 208.0 : 196.0;

        UiPlate(
          this.content,
          440.0,
          y,
          758.0,
          boxH,
          hasAtt ? UiSurfaceStyle.Readout : UiSurfaceStyle.Inset
        );
        UiRect(this.content, 440.0, y, 5.0, boxH, hasAtt ? UiGold() : accent);
        UiTextBox(
          this.content,
          subj,
          458.0,
          y + 8.0,
          560.0,
          24.0,
          19,
          hasAtt ? UiGold() : accent
        );
        UiLabel(this.content, clock, 1020.0, y + 10.0, 15, 164.0, UiMutedColor(), true);

        if hasAtt {
          UiTextBox(
            this.content,
            body,
            458.0,
            y + 34.0,
            724.0,
            42.0,
            17,
            UiBodyColor(),
            true
          );
          UiPlate(this.content, 458.0, y + 76.0, 724.0, 122.0, UiSurfaceStyle.Inset);
          UiTextBox(this.content, attTitle, 470.0, y + 81.0, 700.0, 22.0, 16, UiAmber());
          UiTextBox(
            this.content,
            attBody,
            470.0,
            y + 103.0,
            700.0,
            92.0,
            16,
            UiBodyColor(),
            true
          );
        } else {
          UiTextBox(
            this.content,
            body,
            458.0,
            y + 38.0,
            724.0,
            124.0,
            19,
            UiBodyColor(),
            true
          );
          if StrLen(signoff) > 0 {
            UiLabel(
              this.content,
              s"\u{2014} \(signoff)",
              458.0,
              y + 166.0,
              16,
              724.0,
              UiMutedColor(),
              true
            );
          }
        }
        y += boxH + 14.0;
      }
      shown += 1;
    }

    if maxMsgPage > 0 {
      this
        .AddControl(
          this.content,
          n"m_prev",
          "< EARLIER",
          900.0,
          644.0,
          140.0,
          36.0,
          UiBodyColor(),
          17
        );
      this
        .AddControl(
          this.content,
          n"m_next",
          "LATER >",
          1054.0,
          644.0,
          140.0,
          36.0,
          UiBodyColor(),
          17
        );
    }
  }

  public func HandleInput(evt: ref<inkPointerEvent>) -> Bool {
    if evt.IsAction(n"cancel")
      || evt.IsAction(n"back")
      || evt.IsAction(n"UI_Cancel") {
      UiConsume(evt);
      this.Close();
      return true;
    }
    let dir = UiDirection(evt);
    if dir.X != 0.0 || dir.Y != 0.0 {
      this.focus.SetShown(true);
      this.focus.Move(dir);
      UiConsume(evt);
      return true;
    }
    if evt.IsAction(n"click")
      || evt.IsAction(n"proceed")
      || evt.IsAction(n"UI_Apply") {
      let action = this.focus.GetFocusedAction();
      if NotEquals(action, n"") {
        this.Execute(action);
        UiConsume(evt);
        return true;
      }
    }
    return false;
  }

  public func OnClick(evt: ref<inkPointerEvent>) -> Bool {
    if !evt.IsAction(n"click") {
      return false;
    }
    let target = evt.GetCurrentTarget();
    if !IsDefined(target) {
      return false;
    }
    this.Execute(target.GetName());
    UiConsume(evt);
    return true;
  }

  private func PlaySelectSound() -> Void {
    if IsDefined(this.data) && IsDefined(this.data.player) {
      let audio = GameInstance.GetAudioSystem(this.data.player.GetGame());
      if IsDefined(audio) {
        audio.Play(n"ui_messenger_select");
      }
    }
  }

  private func Execute(action: CName) -> Void {
    this.feedback = "";
    switch action {
      case n"close":
        this.Close();
        return;
      case n"mark_all":
        NcCommsMarkAllRead();
        this.feedback = "All messages marked read.";
        break;
      case n"f_0":
        this.filterMode = 0;
        this.threadPage = 0;
        this.msgPage = 0;
        break;
      case n"f_1":
        this.filterMode = 1;
        this.threadPage = 0;
        this.msgPage = 0;
        break;
      case n"f_2":
        this.filterMode = 2;
        this.threadPage = 0;
        this.msgPage = 0;
        break;
      case n"f_3":
        this.filterMode = 3;
        this.threadPage = 0;
        this.msgPage = 0;
        break;
      case n"t_prev":
        this.threadPage = Max(0, this.threadPage - 1);
        break;
      case n"t_next":
        this.threadPage += 1;
        break;
      case n"m_prev":
        this.msgPage = Max(0, this.msgPage - 1);
        break;
      case n"m_next":
        this.msgPage += 1;
        break;
      case n"track_obj":
        if this.selectedThreadId
          > 0
          && IsDefined(this.data)
          && IsDefined(this.data.player) {
          let meta = NcCommsGetThreadMeta(this.selectedThreadId);
          if ArraySize(meta) >= 8 {
            let cid = StringToInt(meta[7]);
            if cid > 0 {
              NeonAscendancy_TrackContract(this.data.player, cid);
              NeonAscendancy_ShowHudNotice(this.data.player.GetGame(), s"OBJECTIVE TRACKED: \(meta[3])");
              this.Close();
              return;
            }
          }
        }
        break;
      default:
        let nameStr = NameToString(action);
        if StrBeginsWith(nameStr, "t_") {
          let rowIdx = StringToInt(StrMid(nameStr, 2));
          let fullIdx = this.threadPage * 6 + rowIdx;
          if fullIdx >= 0 && fullIdx < ArraySize(this.threadIds) {
            this.selectedThreadId = this.threadIds[fullIdx];
            this.msgPage = 0;
            NcCommsMarkThreadRead(this.selectedThreadId);
            this.PlaySelectSound();
          }
        }
        break;
    }
    this.Render();
  }
}

@addField(GenericMessageNotification)
private let NeonAscendancy_phoneSmsOverlay: ref<PhoneSmsOverlay>;

@wrapMethod(GenericMessageNotification)
protected cb func OnInitialize() -> Bool {
  let notification = this.GetRootWidget().GetUserData(n"GenericMessageNotificationData") as GenericMessageNotificationData;
  if !IsDefined(notification)
    || !IsDefined(notification.NeonAscendancy_phoneSmsData) {
    return wrappedMethod();
  }
  this.NeonAscendancy_phoneSmsOverlay = new PhoneSmsOverlay();
  this
    .RegisterToGlobalInputCallback(n"OnPreOnPress", this, n"NeonAscendancy_OnPhoneSmsPress");
  this.NeonAscendancy_phoneSmsOverlay.Mount(this, notification);
  return true;
}

@wrapMethod(GenericMessageNotification)
protected cb func OnUninitialize() -> Bool {
  if !IsDefined(this.NeonAscendancy_phoneSmsOverlay) {
    return wrappedMethod();
  }
  this
    .UnregisterFromGlobalInputCallback(n"OnPreOnPress", this, n"NeonAscendancy_OnPhoneSmsPress");
  this.NeonAscendancy_phoneSmsOverlay.Unmount();
  this.NeonAscendancy_phoneSmsOverlay = null;
  return true;
}

@addMethod(GenericMessageNotification)
protected cb func NeonAscendancy_OnPhoneSmsPress(evt: ref<inkPointerEvent>) -> Bool {
  return IsDefined(this.NeonAscendancy_phoneSmsOverlay)
    && this.NeonAscendancy_phoneSmsOverlay.HandleInput(evt);
}

@addMethod(GenericMessageNotification)
protected cb func NeonAscendancy_OnPhoneSmsClick(evt: ref<inkPointerEvent>) -> Bool {
  return IsDefined(this.NeonAscendancy_phoneSmsOverlay)
    && this.NeonAscendancy_phoneSmsOverlay.OnClick(evt);
}

@addMethod(GenericMessageNotification)
protected cb func NeonAscendancy_OnPhoneSmsHover(evt: ref<inkPointerEvent>) -> Bool {
  UiSetControlHover(evt.GetCurrentTarget(), !UiIsGamepad(this));
  return true;
}

@addMethod(GenericMessageNotification)
protected cb func NeonAscendancy_OnPhoneSmsUnhover(evt: ref<inkPointerEvent>) -> Bool {
  UiSetControlHover(evt.GetCurrentTarget(), false);
  return true;
}

