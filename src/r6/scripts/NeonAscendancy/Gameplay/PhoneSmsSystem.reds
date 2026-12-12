module NeonAscendancy.Gameplay

import NeonAscendancy.Core.*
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

// Thin native-SMS dispatcher:
//  - Drains Beat 1 (Narrative / Warrant), Beat 2 (+2.5s delayed Tactical Dossier),
//    and Beat 3 (Post-Job / Post-Race Debrief) messages from C++ CommsEngine.
//  - Pushes each message straight into Cyberpunk 2077's native HUD SMS queue
//    (NewHudPhoneGameController) and refreshes the native phone unread badge
//    (MessageCounterController).
//  - Pauses delivery while menus are open so accepting a contract in the Hub or
//    Fixer Board chimes the moment V returns to Night City.
public class NeonAscendancy_PhoneSmsSystem extends ScriptableSystem {
  private let m_tickerRunning: Bool;
  private let m_generation: Int32;
  private let m_delayedMsgIds: array<Int32>;
  private let m_delayedCountdown: array<Float>;
  private let m_hudPhone: wref<NewHudPhoneGameController>;
  private let m_msgCounter: wref<MessageCounterController>;

  private const final func TickSeconds() -> Float {
    return 0.5;
  }

  public func OnDetach() -> Void {
    this.m_generation += 1;
    this.m_tickerRunning = false;
    ArrayClear(this.m_delayedMsgIds);
    ArrayClear(this.m_delayedCountdown);
    this.m_hudPhone = null;
    this.m_msgCounter = null;
  }

  public final func RegisterHudPhone(controller: wref<NewHudPhoneGameController>) -> Void {
    this.m_hudPhone = controller;
  }

  public final func RegisterMessageCounter(controller: wref<MessageCounterController>) -> Void {
    this.m_msgCounter = controller;
  }

  public final func RefreshUnreadBadge() -> Void {
    if IsDefined(this.m_msgCounter) {
      this.m_msgCounter.UpdateData();
    }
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
    let ui = GameInstance.GetBlackboardSystem(game).Get(GetAllBlackboardDefs().UI_System);
    const inMenu = !IsDefined(ui) || ui.GetBool(GetAllBlackboardDefs().UI_System.IsInMenu);

    if !inMenu && IsDefined(this.m_hudPhone) {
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
        this.m_hudPhone.NeonAscendancy_PushCommsSms(readyMsgId);
        this.RefreshUnreadBadge();
      } else {
        // 2. Drain newly generated messages from C++ CommsEngine.
        let popped = NcCommsPopPendingToast();
        while popped > 0 {
          let fields = NcCommsGetMessageFields(popped);
          if ArraySize(fields) >= 11 {
            let delaySec = StringToInt(fields[9]);
            if delaySec > 0 {
              ArrayPush(this.m_delayedMsgIds, popped);
              ArrayPush(this.m_delayedCountdown, 2.5);
            } else {
              this.m_hudPhone.NeonAscendancy_PushCommsSms(popped);
              this.RefreshUnreadBadge();
              break;
            }
          }
          popped = NcCommsPopPendingToast();
        }
      }
    }

    this.ScheduleTick();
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

