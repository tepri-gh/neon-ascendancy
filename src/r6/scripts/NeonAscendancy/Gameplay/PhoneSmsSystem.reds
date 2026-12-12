module NeonAscendancy.Gameplay

import NeonAscendancy.Core.*
import NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem
import NeonAscendancy.Sandbox.*
import NeonAscendancy.UI.*

private class NeonAscendancy_PhoneSmsTick extends DelayCallback {
  public let m_system: wref<NeonAscendancy_PhoneSmsSystem>;
  public let m_generation: Int32;

  public func Call() -> Void {
    if IsDefined(this.m_system) {
      this.m_system.OnTick(this.m_generation);
    }
  }
}

// Drives the Living Night City Phone SMS pipeline:
//  - Drains pending Beat 1 (Narrative / Warrant), Beat 2 (2.5s delayed Tactical
//    Dossier), and Beat 3 (Post-Job / Post-Race Debrief) messages from C++.
//  - Pauses toast delivery while menus are open so accepting a contract in the
//    Hub or Fixer Board chimes the moment V returns to Night City.
//  - Exposes live HUD toast state and coordinates the [T] quick-open hotkey
//    into the 2-pane Phone Messenger Reader (PhoneSmsOverlay.reds).
public class NeonAscendancy_PhoneSmsSystem extends ScriptableSystem {
  private let m_tickerRunning: Bool;
  private let m_generation: Int32;
  private let m_delayedMsgIds: array<Int32>;
  private let m_delayedCountdown: array<Float>;
  private let m_toastVisible: Bool;
  private let m_toastRemainingSec: Float;
  private let m_toastMessageId: Int32;
  private let m_toastThreadId: Int32;
  private let m_toastSender: String;
  private let m_toastTag: String;
  private let m_toastPortrait: String;
  private let m_toastSubject: String;
  private let m_toastPreview: String;
  private let m_toastIsDossier: Bool;
  private let m_toastAccentRgba: Uint32;

  private const final func TickSeconds() -> Float {
    return 0.5;
  }

  private const final func ToastDurationSeconds() -> Float {
    return 10.0;
  }

  public func OnDetach() -> Void {
    this.m_generation += 1;
    this.m_tickerRunning = false;
    ArrayClear(this.m_delayedMsgIds);
    ArrayClear(this.m_delayedCountdown);
    this.ClearToast();
  }

  public final func EnsureTickerRunning() -> Void {
    if this.m_tickerRunning {
      return;
    }
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || !NeonAscendancy_IsSanitizerEnabled(game) {
      return;
    }
    this.ScheduleTick();
  }

  private final func ScheduleTick() -> Void {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      this.m_tickerRunning = false;
      return;
    }
    let ds = GameInstance.GetDelaySystem(game);
    if !IsDefined(ds) {
      this.m_tickerRunning = false;
      return;
    }
    let cb = new NeonAscendancy_PhoneSmsTick();
    cb.m_system = this;
    cb.m_generation = this.m_generation;
    ds.DelayCallback(cb, this.TickSeconds(), false);
    this.m_tickerRunning = true;
  }

  public final func OnTick(generation: Int32) -> Void {
    if generation != this.m_generation {
      return;
    }
    this.m_tickerRunning = false;
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) || !NeonAscendancy_IsSanitizerEnabled(game) {
      return;
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject() as PlayerPuppet;
    let ui = GameInstance.GetBlackboardSystem(game).Get(GetAllBlackboardDefs().UI_System);
    const inMenu = !IsDefined(ui) || ui.GetBool(GetAllBlackboardDefs().UI_System.IsInMenu);

    if this.m_toastVisible {
      this.m_toastRemainingSec -= this.TickSeconds();
      if this.m_toastRemainingSec <= 0.0 {
        this.m_toastVisible = false;
        this.m_toastRemainingSec = 0.0;
      }
    }

    if IsDefined(player) && !inMenu {
      // 1. Advance delayed Beat 2 (Tactical Dossier) countdowns.
      let readyMsgId = 0;
      let i = 0;
      while i < ArraySize(this.m_delayedMsgIds) {
        this.m_delayedCountdown[i] -= this.TickSeconds();
        if readyMsgId == 0 && this.m_delayedCountdown[i] <= 0.0 {
          readyMsgId = this.m_delayedMsgIds[i];
          ArrayErase(this.m_delayedMsgIds, i);
          ArrayErase(this.m_delayedCountdown, i);
          continue;
        }
        i += 1;
      }

      if readyMsgId > 0 {
        this.ShowToastForMessage(game, player, readyMsgId, true);
      } else {
        // 2. Drain newly generated messages from C++ CommsEngine.
        let popped = NcCommsPopPendingToast();
        while popped > 0 {
          let fields = NcCommsGetMessageFields(popped);
          if ArraySize(fields) >= 11 {
            let delaySec = StringToInt(fields[9]);
            if delaySec > 0 {
              // Beat 2 Target Dossier arrives ~2.5s after Beat 1 with a follow-up chime.
              ArrayPush(this.m_delayedMsgIds, popped);
              ArrayPush(this.m_delayedCountdown, 2.5);
            } else {
              this.ShowToastForMessage(game, player, popped, false);
              break;
            }
          }
          popped = NcCommsPopPendingToast();
        }
      }
    }

    this.ScheduleTick();
  }

  private final func ShowToastForMessage(
    game: GameInstance,
    player: ref<PlayerPuppet>,
    messageId: Int32,
    isDelayedBeat: Bool
  ) -> Void {
    let fields = NcCommsGetMessageFields(messageId);
    if ArraySize(fields) < 11 {
      return;
    }
    this.m_toastMessageId = messageId;
    this.m_toastThreadId = StringToInt(fields[10]);
    this.m_toastSender = fields[0];
    this.m_toastTag = fields[1];
    this.m_toastPortrait = fields[2];
    this.m_toastSubject = fields[3];
    let body = fields[4];
    let attTitle = fields[6];
    this.m_toastIsDossier = StrLen(attTitle) > 0 || StringToInt(fields[8]) == 1;
    this.m_toastPreview = (StrLen(body) > 108 ? StrLeft(body, 105) + "..." : body);
    this.m_toastAccentRgba = NcCommsGetMessageAccentRgba(messageId);
    this.m_toastVisible = true;
    this.m_toastRemainingSec = this.ToastDurationSeconds();

    let audio = GameInstance.GetAudioSystem(game);
    if IsDefined(audio) {
      audio.Play(isDelayedBeat ? n"ui_messenger_recieved" : n"ui_phone_sms");
    } else {
      GameObject
        .PlaySoundEvent(player, isDelayedBeat ? n"ui_messenger_recieved" : n"ui_phone_sms");
    }
  }

  public final func ClearToast() -> Void {
    this.m_toastVisible = false;
    this.m_toastRemainingSec = 0.0;
    this.m_toastMessageId = 0;
    this.m_toastThreadId = 0;
  }

  public const final func IsToastVisible() -> Bool {
    return this.m_toastVisible;
  }

  public const final func GetToastThreadId() -> Int32 {
    return this.m_toastThreadId;
  }

  public const final func GetToastSender() -> String {
    return this.m_toastSender;
  }

  public const final func GetToastTag() -> String {
    return this.m_toastTag;
  }

  public const final func GetToastPortrait() -> String {
    return this.m_toastPortrait;
  }

  public const final func GetToastSubject() -> String {
    return this.m_toastSubject;
  }

  public const final func GetToastPreview() -> String {
    return this.m_toastPreview;
  }

  public const final func IsToastDossier() -> Bool {
    return this.m_toastIsDossier;
  }

  public const final func GetToastAccentRgba() -> Uint32 {
    return this.m_toastAccentRgba;
  }
}

public func NeonAscendancy_PhoneSms(game: GameInstance) -> ref<NeonAscendancy_PhoneSmsSystem> {
  if !GameInstance.IsValid(game) {
    return null;
  }
  return GameInstance
    .GetScriptableSystemsContainer(game)
    .Get(n"NeonAscendancy.Gameplay.NeonAscendancy_PhoneSmsSystem") as NeonAscendancy_PhoneSmsSystem;
}

// Listens for short-tap [T] (NotificationOpenSMS / PhoneInteract release) on
// PopupsManager so V can jump straight into an incoming SMS or open the inbox
// without interfering with holding [T] for the vanilla phone dialer or answering calls.
private class PhoneSmsInputAdapter extends IScriptable {
  private let owner: wref<PopupsManager>;
  private let player: wref<PlayerPuppet>;
  private let game: GameInstance;
  private let anchor: wref<NeonAscendancy_AnchorSystem>;
  private let modalData: ref<GenericMessageNotificationData>;
  private let modalToken: ref<inkGameNotificationToken>;
  private let holdTriggered: Bool;

  public func Start(owner: wref<PopupsManager>, player: ref<PlayerPuppet>) -> Void {
    this.owner = owner;
    this.player = player;
    this.game = player.GetGame();
    this.anchor = GameInstance
      .GetScriptableSystemsContainer(this.game)
      .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
    this.holdTriggered = false;
    player.RegisterInputListener(this, n"NotificationOpenSMS");
    player.RegisterInputListener(this, n"PhoneInteract");
  }

  public func Stop() -> Void {
    if IsDefined(this.player) {
      this.player.UnregisterInputListener(this);
    }
    if IsDefined(this.modalToken) && IsDefined(this.modalData) {
      this.modalData.NeonAscendancy_phoneSmsData.dismissed = true;
      this.modalToken.TriggerCallback(this.modalData);
    }
    this.modalData = null;
    this.modalToken = null;
    this.player = null;
    this.owner = null;
  }

  private func IsVanillaCallActive() -> Bool {
    let bb = GameInstance
      .GetBlackboardSystem(this.game)
      .Get(GetAllBlackboardDefs().UI_ComDevice);
    if !IsDefined(bb) {
      return false;
    }
    let callInfo = FromVariant<PhoneCallInformation>(bb.GetVariant(GetAllBlackboardDefs().UI_ComDevice.PhoneCallInformation));
    return Equals(callInfo.callPhase, questPhoneCallPhase.IncomingCall)
      || Equals(callInfo.callPhase, questPhoneCallPhase.StartCall);
  }

  private func CanOpenMessenger() -> Bool {
    if !IsDefined(this.owner)
      || !IsDefined(this.player)
      || !IsDefined(this.anchor)
      || !this.anchor.IsSessionReady()
      || !NcIsSanitizerActive()
      || IsDefined(this.modalToken)
      || !this.owner.NeonAscendancy_CanOpenPhoneSms()
      || this.IsVanillaCallActive() {
      return false;
    }
    let scanner = GameInstance
      .GetBlackboardSystem(this.game)
      .Get(GetAllBlackboardDefs().UI_Scanner);
    if IsDefined(scanner)
      && scanner.GetBool(GetAllBlackboardDefs().UI_Scanner.UIVisible) {
      return false;
    }
    return true;
  }

  protected cb func OnAction(action: ListenerAction, consumer: ListenerActionConsumer) -> Bool {
    const actionName = ListenerAction.GetName(action);
    const actionType = ListenerAction.GetType(action);
    if Equals(actionName, n"PhoneInteract") {
      if Equals(actionType, gameinputActionType.BUTTON_PRESSED) {
        this.holdTriggered = false;
        return false;
      }
      if Equals(actionType, gameinputActionType.BUTTON_HOLD_COMPLETE) {
        // Hold [T] belongs to vanilla Phone Dialer.
        this.holdTriggered = true;
        return false;
      }
      if !Equals(actionType, gameinputActionType.BUTTON_RELEASED)
        || this.holdTriggered {
        return false;
      }
    } else if Equals(actionName, n"NotificationOpenSMS") {
      if !Equals(actionType, gameinputActionType.BUTTON_RELEASED) {
        return false;
      }
    } else {
      return false;
    }

    if !this.CanOpenMessenger() {
      return false;
    }
    let smsSys = NeonAscendancy_PhoneSms(this.game);
    const toastOpen = IsDefined(smsSys) && smsSys.IsToastVisible();
    let threadIds = NcCommsGetThreadIds();
    const hasThreads = ArraySize(threadIds) > 0;
    if !toastOpen && !hasThreads {
      return false;
    }

    let initialThread = toastOpen ? smsSys.GetToastThreadId() : 0;
    if IsDefined(smsSys) {
      smsSys.ClearToast();
    }
    let payload = new PhoneSmsNotification();
    payload.player = this.player;
    payload.initialThreadId = initialThread;

    let notif = new GenericMessageNotificationData();
    notif.NeonAscendancy_phoneSmsData = payload;
    notif.notificationName = n"base\\gameplay\\gui\\widgets\\notifications\\generic_fullscreen_message_notification.inkwidget";
    notif.queueName = n"modal_popup";
    notif.isBlocking = true;
    notif.useCursor = true;
    this.modalToken = this.owner.ShowGameNotification(notif);
    if !IsDefined(this.modalToken) {
      return false;
    }
    this.modalData = notif;
    this.modalToken.RegisterListener(this, n"OnPhoneSmsClosed");
    ListenerActionConsumer.Consume(consumer);
    return true;
  }

  protected cb func OnPhoneSmsClosed(data: ref<inkGameNotificationData>) -> Bool {
    this.modalData = null;
    this.modalToken = null;
    return true;
  }
}

@addField(PopupsManager)
private let NeonAscendancy_phoneSmsInput: ref<PhoneSmsInputAdapter>;

@addMethod(PopupsManager)
public final func NeonAscendancy_CanOpenPhoneSms() -> Bool {
  return IsDefined(this.m_uiSystemBB)
    && !this.m_uiSystemBB.GetBool(this.m_uiSystemBBDef.IsInMenu)
    && this.CanShowExclusivePopUp();
}

@wrapMethod(PopupsManager)
protected cb func OnPlayerAttach(playerPuppet: ref<GameObject>) -> Bool {
  let result = wrappedMethod(playerPuppet);
  let player = playerPuppet as PlayerPuppet;
  if IsDefined(player) {
    this.NeonAscendancy_StopPhoneSmsInput();
    this.NeonAscendancy_phoneSmsInput = new PhoneSmsInputAdapter();
    this.NeonAscendancy_phoneSmsInput.Start(this, player);
  }
  return result;
}

@wrapMethod(PopupsManager)
protected cb func OnPlayerDetach(playerPuppet: ref<GameObject>) -> Bool {
  this.NeonAscendancy_StopPhoneSmsInput();
  return wrappedMethod(playerPuppet);
}

@wrapMethod(PopupsManager)
protected cb func OnUninitialize() -> Bool {
  this.NeonAscendancy_StopPhoneSmsInput();
  return wrappedMethod();
}

@addMethod(PopupsManager)
private final func NeonAscendancy_StopPhoneSmsInput() -> Void {
  if IsDefined(this.NeonAscendancy_phoneSmsInput) {
    this.NeonAscendancy_phoneSmsInput.Stop();
    this.NeonAscendancy_phoneSmsInput = null;
  }
}

