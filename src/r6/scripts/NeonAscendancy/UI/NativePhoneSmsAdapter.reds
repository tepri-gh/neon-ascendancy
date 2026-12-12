module NeonAscendancy.UI

import NeonAscendancy.Core.*
import NeonAscendancy.Gameplay.*

// Native Cyberpunk 2077 2.5 Phone & SMS integration for Living Night City Comms.
// Zero custom HUD toasts or custom messenger overlays:
//  - Incoming SMS notifications use NewHudPhoneGameController + notification_message.
//  - Unread badge updates the native MessageCounterController.
//  - Threads appear natively in both [T] Phone (Unread & All Messages) and Hub -> Journal -> Messages.
//  - Opening a thread uses the native PhoneMessagePopupGameController & MessengerDialogViewController.
private func NeonAscendancy_CommsHashBase() -> Int32 {
  return 1900000000;
}

public func NeonAscendancy_CommsHashFromThread(threadId: Int32) -> Int32 {
  return NeonAscendancy_CommsHashBase() + threadId;
}

public func NeonAscendancy_IsCommsHash(hash: Int32) -> Bool {
  const base = NeonAscendancy_CommsHashBase();
  return hash > base && hash < base + 10000000;
}

public func NeonAscendancy_CommsThreadFromHash(hash: Int32) -> Int32 {
  return NeonAscendancy_IsCommsHash(hash) ? hash - NeonAscendancy_CommsHashBase() : 0;
}

private func NeonAscendancy_MakeCommsGameTime(gameSeconds: Int32) -> GameTime {
  if gameSeconds <= 0 {
    return GameTime.MakeGameTime(0, 0, 0, 1);
  }
  const days = gameSeconds / 86400;
  const rem = gameSeconds % 86400;
  const hours = rem / 3600;
  const mins = rem % 3600 / 60;
  const secs = rem % 60;
  return GameTime.MakeGameTime(days, hours, mins, secs);
}

private func NeonAscendancy_ResolveVanillaAvatar(journal: wref<JournalManager>, portraitKey: String) -> TweakDBID {
  if !IsDefined(journal) {
    return t"PhoneAvatars.Avatar_Unknown";
  }
  let target = "";
  switch portraitKey {
    case "c_regina_jones":
      target = "regina";
      break;
    case "c_wakako_okada":
      target = "wakako";
      break;
    case "c_padre_sebasitan_perez":
      target = "padre";
      break;
    case "c_muamar":
      target = "capitan";
      break;
    case "c_mr_hands":
      target = "mr_hands";
      break;
    case "c_dino_dinovic":
      target = "dino";
      break;
    case "c_dakota":
      target = "dakota";
      break;
    case "dex":
      target = "dex";
      break;
    case "racing":
      target = "claire";
      break;
    default:
      return t"PhoneAvatars.Avatar_Unknown";
  }
  let ctx: JournalRequestContext;
  ctx.stateFilter.inactive = true;
  ctx.stateFilter.active = true;
  ctx.stateFilter.succeeded = true;
  ctx.stateFilter.failed = true;
  let entries: array<wref<JournalEntry>>;
  journal.GetContacts(ctx, entries);
  for entry in entries {
    let contact = entry as JournalContact;
    if IsDefined(contact) && StrContains(StrLower(contact.GetId()), target) {
      let av = contact.GetAvatarID(journal);
      if TDBID.IsValid(av) {
        return av;
      }
    }
  }
  return t"PhoneAvatars.Avatar_Unknown";
}

private func NeonAscendancy_BuildContactData(
  journal: wref<JournalManager>,
  threadId: Int32,
  activeDataSync: wref<MessengerContactSyncData>
) -> ref<ContactData> {
  let meta = NcCommsGetThreadMeta(threadId);
  if ArraySize(meta) < 10 {
    return null;
  }
  const naHash = NeonAscendancy_CommsHashFromThread(threadId);
  const unread = StringToInt(meta[6]);
  let msgIds = NcCommsGetThreadMessageIds(threadId);
  let latestSec = 0;
  if ArraySize(msgIds) > 0 {
    latestSec = NcCommsGetMessageGameSeconds(msgIds[ArraySize(msgIds) - 1]);
  }

  let contact = new ContactData();
  contact.id = s"na_comms_\(threadId)";
  contact.contactId = contact.id;
  contact.hash = naHash;
  contact.conversationHash = naHash;
  contact.localizedName = meta[0];
  contact.localizedPreview = meta[3];
  contact.hasValidTitle = StrLen(meta[3]) > 0;
  contact.lastMesssagePreview = meta[4];
  contact.playerIsLastSender = false;
  contact.avatarID = NeonAscendancy_ResolveVanillaAvatar(journal, meta[2]);
  contact.activeDataSync = activeDataSync;
  contact.type = MessengerContactType.SingleThread;
  contact.isCallable = false;
  contact.hasMessages = true;
  contact.messagesCount = ArraySize(msgIds);
  contact.playerCanReply = false;
  contact.questRelated = false;
  contact.timeStamp = NeonAscendancy_MakeCommsGameTime(latestSec);
  if unread > 0 {
    ArrayPush(contact.unreadMessages, naHash);
  }
  return contact;
}

// Payload passed through native JournalEntriesListController -> MessangerItemRenderer.
public class NeonAscendancy_SmsBubbleData extends IScriptable {
  public let text: String;
  public let senderName: String;
  public let isDossier: Bool;
}

// Native HUD notification action: pressing [T] on an incoming SMS opens the
// native Cyberpunk Phone straight to our thread.
public class NeonAscendancy_OpenCommsNotificationAction extends GenericNotificationBaseAction {
  public let m_blackboard: wref<IBlackboard>;
  public let m_threadHash: Int32;

  public func Execute(data: ref<IScriptable>) -> Bool {
    if IsDefined(this.m_blackboard) && this.m_threadHash > 0 {
      this
        .m_blackboard
        .SetInt(
          GetAllBlackboardDefs().UI_ComDevice.MessageToOpenHash,
          this.m_threadHash,
          true
        );
      this
        .m_blackboard
        .SetBool(GetAllBlackboardDefs().UI_ComDevice.ContactsActive, true, true);
      return true;
    }
    return false;
  }

  public func GetLabel() -> String {
    return "[DB] Open Message";
  }
}

@addField(JournalNotificationData)
public let NeonAscendancy_commsThreadId: Int32;

@addField(MessengerDialogViewController)
private let NeonAscendancy_commsThreadId: Int32;

// ============================================================================
// 1. Native Incoming SMS HUD Notification + Phone Registration
// ============================================================================
@wrapMethod(NewHudPhoneGameController)
protected cb func OnPlayerAttach(playerPuppet: ref<GameObject>) -> Bool {
  let res = wrappedMethod(playerPuppet);
  if IsDefined(playerPuppet) {
    let smsSys = NeonAscendancy_PhoneSms(playerPuppet.GetGame());
    if IsDefined(smsSys) {
      smsSys.RegisterHudPhone(this);
    }
  }
  return res;
}

@addMethod(NewHudPhoneGameController)
public final func NeonAscendancy_PushCommsSms(messageId: Int32) -> Void {
  let fields = NcCommsGetMessageFields(messageId);
  if ArraySize(fields) < 11 {
    return;
  }
  const threadId = StringToInt(fields[10]);
  const naHash = NeonAscendancy_CommsHashFromThread(threadId);
  let sender = fields[0];
  let subject = fields[3];
  let body = fields[4];
  let attTitle = fields[6];
  let preview = StrLen(attTitle) > 0 ? s"[\(attTitle)] \(body)" : s"\(subject) \u{2014} \(body)";
  if StrLen(preview) > 120 {
    preview = StrLeft(preview, 117) + "...";
  }

  let action = new NeonAscendancy_OpenCommsNotificationAction();
  action.m_blackboard = this.m_bbUiComDevice;
  action.m_threadHash = naHash;

  let userData = new PhoneMessageNotificationViewData();
  userData.entryHash = naHash;
  userData.threadHash = naHash;
  userData.contactHash = naHash;
  userData.title = sender;
  userData.SMSLocKey = "";
  userData.SMSText = preview;
  userData.action = action;
  userData.animation = n"notification_phone_MSG";
  userData.soundEvent = n"PhoneSmsPopup";
  userData.soundAction = n"OnOpen";

  let notificationData: gameuiGenericNotificationData;
  notificationData.time = 6.7;
  notificationData.widgetLibraryItemName = n"notification_message";
  notificationData.notificationData = userData;
  this.AddNewNotificationData(notificationData);
}

@wrapMethod(MessengerNotification)
public func SetNotificationData(notificationData: ref<GenericNotificationViewData>) -> Void {
  wrappedMethod(notificationData);
  let msgData = notificationData as PhoneMessageNotificationViewData;
  if IsDefined(msgData) && NeonAscendancy_IsCommsHash(msgData.threadHash) {
    const tid = NeonAscendancy_CommsThreadFromHash(msgData.threadHash);
    let meta = NcCommsGetThreadMeta(tid);
    if ArraySize(meta) >= 3 {
      let av = NeonAscendancy_ResolveVanillaAvatar(this.m_journalMgr, meta[2]);
      InkImageUtils.RequestAvatarOrUnknown(this, this.m_avatar, av);
    }
  }
}

// ============================================================================
// 2. Native Phone HUD Unread Counter Badge
// ============================================================================
@wrapMethod(MessageCounterController)
protected cb func OnInitialize() -> Bool {
  let res = wrappedMethod();
  if IsDefined(this.m_Owner) {
    let smsSys = NeonAscendancy_PhoneSms(this.m_Owner.GetGame());
    if IsDefined(smsSys) {
      smsSys.RegisterMessageCounter(this);
    }
  }
  return res;
}

@wrapMethod(MessageCounterController)
public final func UpdateData() -> Void {
  wrappedMethod();
  const extra = NcCommsGetUnreadCount();
  if extra <= 0 {
    return;
  }
  let baseCount = 0;
  if IsDefined(this.m_rootWidget) && this.m_rootWidget.IsVisible() {
    baseCount = StringToInt(inkTextRef.GetText(this.m_messageCounter));
  }
  const total = baseCount + extra;
  inkTextRef.SetText(this.m_messageCounter, IntToString(total));
  if IsDefined(this.m_rootWidget) {
    this.m_rootWidget.SetVisible(total > 0);
  }
}

// ============================================================================
// 3. Inject Threads into Native [T] Phone & Hub -> Journal -> Messages
// ============================================================================
@wrapMethod(MessengerUtils)
public final static func GetSimpleContactDataArray(
  journal: ref<JournalManager>,
  includeUnknown: Bool,
  skipEmpty: Bool,
  includeWithNoUnread: Bool,
  opt activeDataSync: wref<MessengerContactSyncData>
) -> array<ref<IScriptable>> {
  let list = wrappedMethod(journal, includeUnknown, skipEmpty, includeWithNoUnread, activeDataSync);
  let threadIds = NcCommsGetThreadIds();
  for tid in threadIds {
    let contact = NeonAscendancy_BuildContactData(journal, tid, activeDataSync);
    if IsDefined(contact)
      && (includeWithNoUnread || ArraySize(contact.unreadMessages) > 0) {
      ArrayPush(list, contact);
    }
  }
  return list;
}

@wrapMethod(NewHudPhoneGameController)
public final func GotoSmsMessenger(contactData: wref<ContactData>) -> Void {
  if !IsDefined(contactData) || !NeonAscendancy_IsCommsHash(contactData.hash) {
    wrappedMethod(contactData);
    return;
  }
  let evt = new OpenSmsMessengerEvent();
  evt.m_data = new JournalNotificationData();
  evt.m_data.type = MessengerContactType.SingleThread;
  evt.m_data.contactNameLocKey = StringToName(contactData.localizedName);
  evt.m_data.NeonAscendancy_commsThreadId = NeonAscendancy_CommsThreadFromHash(contactData.hash);
  evt.m_data.mode = JournalNotificationMode.HUD;
  evt.m_data.openedFromPhone = true;
  evt.m_data.source = this.m_screenType;
  this.QueueEvent(evt);
}

@wrapMethod(NewHudPhoneGameController)
public final func RefreshSmsMessager(contactData: wref<ContactData>) -> Void {
  if !IsDefined(contactData) || !NeonAscendancy_IsCommsHash(contactData.hash) {
    wrappedMethod(contactData);
    return;
  }
  let evt = new RefreshSmsMessagerEvent();
  evt.m_data = new JournalNotificationData();
  evt.m_data.type = MessengerContactType.SingleThread;
  evt.m_data.contactNameLocKey = StringToName(contactData.localizedName);
  evt.m_data.NeonAscendancy_commsThreadId = NeonAscendancy_CommsThreadFromHash(contactData.hash);
  evt.m_data.mode = JournalNotificationMode.HUD;
  evt.m_data.openedFromPhone = true;
  evt.m_data.source = this.m_screenType;
  this.QueueEvent(evt);
}

@wrapMethod(NewHudPhoneGameController)
public final func RefreshReplies(contactData: ref<ContactData>) -> Bool {
  if !IsDefined(contactData) || !NeonAscendancy_IsCommsHash(contactData.hash) {
    return wrappedMethod(contactData);
  }
  const prevUnread = ArraySize(contactData.unreadMessages);
  const tid = NeonAscendancy_CommsThreadFromHash(contactData.hash);
  let meta = NcCommsGetThreadMeta(tid);
  ArrayClear(contactData.unreadMessages);
  if ArraySize(meta) >= 7 && StringToInt(meta[6]) > 0 {
    ArrayPush(contactData.unreadMessages, contactData.hash);
  }
  if IsDefined(this.m_player) {
    let smsSys = NeonAscendancy_PhoneSms(this.m_player.GetGame());
    if IsDefined(smsSys) {
      smsSys.RefreshUnreadBadge();
    }
  }
  return prevUnread != ArraySize(contactData.unreadMessages);
}

// ============================================================================
// 4. Native Conversation Thread Rendering (Popup + Hub Messenger)
// ============================================================================
@wrapMethod(PhoneMessagePopupGameController)
private final func SetupData() -> Void {
  if !IsDefined(this.m_data) || this.m_data.NeonAscendancy_commsThreadId <= 0 {
    wrappedMethod();
    return;
  }
  const tid = this.m_data.NeonAscendancy_commsThreadId;
  let meta = NcCommsGetThreadMeta(tid);
  const hasMeta = ArraySize(meta) >= 10;
  const sender = hasMeta ? meta[0] : "Night City Comms";
  const portrait = hasMeta ? meta[2] : "";
  const contractId = hasMeta ? StringToInt(meta[7]) : 0;
  const canTrack = contractId > 0 && NcContractGetStatus(contractId) == 1;

  this.m_contactEntry = null;
  this.m_entry = null;
  this.m_attachment = null;
  this.m_journalEntryHash = NeonAscendancy_CommsHashFromThread(tid);

  inkWidgetRef
    .SetVisible(
      this.m_menuBackgrouns,
      Equals(this.m_data.mode, JournalNotificationMode.Menu)
    );
  inkWidgetRef.SetVisible(this.m_hintTrack, canTrack);
  inkWidgetRef
    .SetVisible(this.m_contactsPath, Equals(this.m_data.source, PhoneScreenType.Contacts));
  inkWidgetRef
    .SetVisible(this.m_messagesPath, Equals(this.m_data.source, PhoneScreenType.Unread));
  inkWidgetRef.SetVisible(this.m_hintCall, false);
  inkWidgetRef.SetVisible(this.m_hintReply, false);
  inkWidgetRef.SetVisible(this.m_scrollReply, false);

  let av = NeonAscendancy_ResolveVanillaAvatar(this.m_journalMgr, portrait);
  InkImageUtils.RequestAvatarOrUnknown(this, this.m_avatarImage, av);
  inkTextRef.SetText(this.m_title, sender);

  this
    .m_dialogViewController
    .NeonAscendancy_ShowCommsThread(tid, !this.m_data.openedFromPhone || this.m_isFocused);

  if Equals(this.m_data.mode, JournalNotificationMode.Menu) {
    this
      .RegisterToGlobalInputCallback(n"OnPostOnRelease", this, n"OnHandleMenuInput");
    inkWidgetRef.SetVisible(this.m_hintMessenger, false);
  } else {
    if !this.m_data.openedFromPhone {
      PopupStateUtils.SetBackgroundBlurBlendTime(this, 0.1);
      PopupStateUtils.SetBackgroundBlur(this, true);
      this.m_uiSystem.PushGameContext(UIGameContext.ModalPopup);
      this.m_uiSystem.RequestNewVisualState(n"inkModalPopupState");
      this.SetTimeDilatation(true);
    }
    inkWidgetRef.SetVisible(this.m_hintMessenger, true);
  }
  this.SetFocus(!this.m_data.openedFromPhone);
  if !this.m_data.openedFromPhone {
    this.OnGotFocus(null);
  }
}

@wrapMethod(PhoneMessagePopupGameController)
protected cb func OnUninitialize() -> Bool {
  if IsDefined(this.m_data) && this.m_data.NeonAscendancy_commsThreadId > 0 {
    NcCommsMarkThreadRead(this.m_data.NeonAscendancy_commsThreadId);
    if IsDefined(this.m_player) {
      let smsSys = NeonAscendancy_PhoneSms(this.m_player.GetGame());
      if IsDefined(smsSys) {
        smsSys.RefreshUnreadBadge();
      }
    }
  }
  return wrappedMethod();
}

@wrapMethod(PhoneMessagePopupGameController)
private final func HandleCommonInputActions(actionName: CName) -> Bool {
  if IsDefined(this.m_data)
    && this.m_data.NeonAscendancy_commsThreadId > 0
    && Equals(actionName, n"phone_open_journal") {
    let meta = NcCommsGetThreadMeta(this.m_data.NeonAscendancy_commsThreadId);
    if ArraySize(meta) >= 8 {
      const cid = StringToInt(meta[7]);
      if cid > 0 && NcContractGetStatus(cid) == 1 && IsDefined(this.m_player) {
        NeonAscendancy_TrackContract(this.m_player, cid);
        NeonAscendancy_ShowHudNotice(this.m_player.GetGame(), s"OBJECTIVE TRACKED: \(meta[3])");
        return true;
      }
    }
    return true;
  }
  return wrappedMethod(actionName);
}

@wrapMethod(PhoneMessagePopupGameController)
private final func GotoMessengerMenu() -> Void {
  if IsDefined(this.m_data) && this.m_data.NeonAscendancy_commsThreadId > 0 {
    let userData = new MessageMenuAttachmentData();
    userData.m_entryHash = this.m_journalEntryHash;
    this.GotoHubMenu(n"phone", userData);
    return;
  }
  wrappedMethod();
}

@wrapMethod(MessengerGameController)
protected cb func OnContactActivated(evt: ref<MessengerContactSelectedEvent>) -> Bool {
  if IsDefined(evt) && NeonAscendancy_IsCommsHash(evt.m_entryHash) {
    this.SyncActiveData(evt);
    const tid = NeonAscendancy_CommsThreadFromHash(evt.m_entryHash);
    this.m_dialogController.NeonAscendancy_ShowCommsThread(tid, true);
    let player = this.GetPlayerControlledObject();
    if IsDefined(player) {
      let smsSys = NeonAscendancy_PhoneSms(player.GetGame());
      if IsDefined(smsSys) {
        smsSys.RefreshUnreadBadge();
      }
    }
    return true;
  }
  return wrappedMethod(evt);
}

@wrapMethod(MessengerDialogViewController)
public final func ShowDialog(contact: wref<JournalEntry>, setVisited: Bool) -> Void {
  this.NeonAscendancy_commsThreadId = 0;
  wrappedMethod(contact, setVisited);
}

@wrapMethod(MessengerDialogViewController)
public final func ShowThread(thread: wref<JournalEntry>, setVisited: Bool) -> Void {
  this.NeonAscendancy_commsThreadId = 0;
  wrappedMethod(thread, setVisited);
}

@wrapMethod(MessengerDialogViewController)
public final func SetCurrentMessagesAsVisited() -> Void {
  if this.NeonAscendancy_commsThreadId > 0 {
    NcCommsMarkThreadRead(this.NeonAscendancy_commsThreadId);
    if IsDefined(this.m_playerObject) {
      let smsSys = NeonAscendancy_PhoneSms(this.m_playerObject.GetGame());
      if IsDefined(smsSys) {
        smsSys.RefreshUnreadBadge();
      }
    }
    return;
  }
  wrappedMethod();
}

@addMethod(MessengerDialogViewController)
public final func NeonAscendancy_ShowCommsThread(threadId: Int32, setVisited: Bool) -> Void {
  this.NeonAscendancy_commsThreadId = threadId;
  this.StopDotsAnimation();
  ArrayClear(this.m_replyOptions);
  ArrayClear(this.m_messages);
  inkWidgetRef.SetVisible(this.m_replayFluff, false);
  if setVisited {
    NcCommsMarkThreadRead(threadId);
  }

  this.m_messagesListController.Clear();
  this.m_choicesListController.Clear();

  let items: array<ref<IScriptable>>;
  let msgIds = NcCommsGetThreadMessageIds(threadId);
  for mid in msgIds {
    let fields = NcCommsGetMessageFields(mid);
    if ArraySize(fields) < 11 {
      continue;
    }
    let sender = fields[0];
    let subj = fields[3];
    let body = fields[4];
    let signoff = fields[5];
    let attTitle = fields[6];
    let attBody = fields[7];
    const hasAtt = StrLen(attTitle) > 0 && StrLen(attBody) > 0;

    let text = "";
    if hasAtt {
      text = s"\(attTitle)\n\(body)\n\n\(attBody)";
    } else {
      text = (StrLen(subj) > 0 ? s"\(subj)\n\n\(body)" : body);
      if StrLen(signoff) > 0 {
        text += s"\n\n\u{2014} \(signoff)";
      }
    }

    let bubble = new NeonAscendancy_SmsBubbleData();
    bubble.text = text;
    bubble.senderName = sender;
    bubble.isDossier = hasAtt;

    let row = new JournalEntryListItemData();
    row.m_extraData = bubble;
    ArrayPush(items, row);
  }

  this.m_messagesListController.PushDataList(items, true);
  if IsDefined(this.m_scrollController) {
    this.m_scrollController.SetScrollPosition(1.0);
  }
}

@wrapMethod(MessangerItemRenderer)
protected func OnJournalEntryUpdated(entry: wref<JournalEntry>, extraData: ref<IScriptable>) -> Void {
  let bubble = extraData as NeonAscendancy_SmsBubbleData;
  if IsDefined(bubble) {
    inkWidgetRef.SetVisible(this.m_image, false);
    this
      .SetMessageView(bubble.text, MessageViewType.Received, bubble.senderName);
    if bubble.isDossier {
      this.GetRootWidget().SetState(this.m_stateQuestReply);
    }
    return;
  }
  wrappedMethod(entry, extraData);
}

