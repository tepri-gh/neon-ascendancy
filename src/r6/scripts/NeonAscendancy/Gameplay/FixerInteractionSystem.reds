module NeonAscendancy.Gameplay

import NeonAscendancy.Core.*
import NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem
import NeonAscendancy.UI.*

public struct FixerHq {
  public let name: String;
  public let contractName: String;
  public let turf: String;
  public let portrait: CName;
  public let position: Vector4;
}

private func FixerHeadquarters() -> array<FixerHq> {
  // Default workspot coordinates from the EP1 compiled cast spawn sets.
  return [
    // #regina_jones_ws_default_leaning
      FixerHq(
      "Regina Jones",
      "Regina Jones",
      "Watson",
      n"c_regina_jones",
      Vector4(-1142.951, 1568.1, 71.712, 1.0)
    ),
    // #ws_wakako_okada_default
      FixerHq(
      "Wakako Okada",
      "Wakako Okada",
      "Westbrook",
      n"c_wakako_okada",
      Vector4(-671.67, 822.375, 19.554, 1.0)
    ),
    // #ws_padre_default_glen
      FixerHq(
      "Sebastian \"Padre\" Ibarra",
      "Padre Ibarra",
      "Heywood",
      n"c_padre_sebasitan_perez",
      Vector4(-1805.418, -1275.537, 21.858, 1.0)
    ),
    // #ws_dakota_smith_default
      FixerHq(
      "Dakota Smith",
      "Dakota Smith",
      "Badlands",
      n"c_dakota",
      Vector4(2422.587, -796.887, 66.997, 1.0)
    ),
    // #ws_dyno_default
      FixerHq(
      "Dino Dinovic",
      "Dino Dinovic",
      "City Center",
      n"c_dino_dinovic",
      Vector4(-1969.884, 377.748, 8.046, 1.0)
    ),
    // #ws_el_capitan_default
      FixerHq(
      "Muamar \"El Capitan\" Reyes",
      "Muamar \"El Capitan\" Reyes",
      "Santo Domingo",
      n"c_muamar",
      Vector4(405.149, -2358.135, 182.01, 1.0)
    ),
    // #ws_mr_hands_default, Heavy Hearts instance selected by EP1 #mr_hands/default
      FixerHq(
      "Mr. Hands",
      "Mr. Hands",
      "Pacifica / Dogtown",
      n"c_mr_hands",
      Vector4(-1586.429, -2340.512, 57.827, 1.0)
    ),
    // #q005_ws_dex_afterlife_01
      FixerHq(
      "Dexter DeShawn",
      "Dexter DeShawn",
      "Watson / Afterlife",
      n"dex",
      Vector4(-1440.948, 977.945, 16.868, 1.0)
    )
  ];
}

private class FixerProximityTick extends DelayCallback {
  public let system: wref<FixerInteractionSystem>;

  public func Call() -> Void {
    if IsDefined(this.system) {
      this.system.Tick();
    }
  }
}

private class FixerInteractionSystem extends IScriptable {
  private let owner: wref<PopupsManager>;
  private let player: wref<PlayerPuppet>;
  private let game: GameInstance;
  private let anchor: wref<NeonAscendancy_AnchorSystem>;
  private let headquarters: array<FixerHq>;
  private let delay: DelayID;
  private let nearby: Int32;
  private let board: ref<GenericMessageNotificationData>;
  private let boardToken: ref<inkGameNotificationToken>;

  public func Start(owner: wref<PopupsManager>, player: wref<PlayerPuppet>) -> Void {
    this.owner = owner;
    this.player = player;
    this.game = player.GetGame();
    this.anchor = GameInstance
      .GetScriptableSystemsContainer(this.game)
      .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
    this.headquarters = FixerHeadquarters();
    this.nearby = -1;
    this.Schedule(1.0);
  }

  public func Stop() -> Void {
    if GameInstance.IsValid(this.game) {
      GameInstance.GetDelaySystem(this.game).CancelCallback(this.delay);
    }
    this.SetPrompt(-1);
    this.player = null;
    this.owner = null;
    if IsDefined(this.boardToken) {
      this.board.NeonAscendancy_fixerData.dismissed = true;
      this.boardToken.TriggerCallback(this.board);
    }
    this.board = null;
    this.boardToken = null;
  }

  public func Tick() -> Void {
    if !IsDefined(this.owner) || !IsDefined(this.player) {
      return;
    }
    let withinHq = false;
    let index = -1;
    if !IsDefined(this.boardToken) && this.CanTalk() {
      index = this.FindFixer(withinHq);
    }
    this.SetPrompt(index);
    this.Schedule(withinHq ? 0.2 : 1.0);
  }

  private func Schedule(seconds: Float) -> Void {
    let callback = new FixerProximityTick();
    callback.system = this;
    this.delay = GameInstance
      .GetDelaySystem(this.game)
      .DelayCallback(callback, seconds, false);
  }

  private func CanTalk() -> Bool {
    if !IsDefined(this.anchor)
      || !this.anchor.IsSessionReady()
      || !NcIsSanitizerActive()
      || !ScriptedPuppet.IsActive(this.player)
      || this.player.IsInCombat()
      || VehicleComponent.IsMountedToVehicle(this.game, this.player)
      || !this.owner.NeonAscendancy_CanOpenFixerBoard() {
      return false;
    }
    let scanner = GameInstance
      .GetBlackboardSystem(this.game)
      .Get(GetAllBlackboardDefs().UI_Scanner);
    return !scanner.GetBool(GetAllBlackboardDefs().UI_Scanner.UIVisible);
  }

  private func FindFixer(out withinHq: Bool) -> Int32 {
    let position = this.player.GetWorldPosition();
    let bestDistance = 4.0;
    let match = -1;
    let index = 0;
    while index < ArraySize(this.headquarters) {
      let hq = this.headquarters[index];
      let distance = Vector4.Distance(position, hq.position);
      withinHq = withinHq || distance <= 25.0;
      if distance <= bestDistance {
        bestDistance = distance;
        match = index;
      }
      index += 1;
    }
    return match;
  }

  private func SetPrompt(index: Int32) -> Void {
    if index == this.nearby {
      return;
    }
    let ui: ref<UISystem>;
    if GameInstance.IsValid(this.game) {
      ui = GameInstance.GetUISystem(this.game);
    }
    if this.nearby >= 0 {
      let remove = new DeleteInputHintBySourceEvent();
      remove.source = n"NeonAscendancy_Fixer";
      remove.targetHintContainer = n"GameplayInputHelper";
      if IsDefined(ui) {
        ui.QueueEvent(remove);
      }
      if IsDefined(this.player) {
        this.player.UnregisterInputListener(this, n"Choice1");
      }
    }
    this.nearby = index;
    if index >= 0 && IsDefined(ui) {
      let hint = new UpdateInputHintEvent();
      hint.data.action = n"Choice1";
      hint.data.source = n"NeonAscendancy_Fixer";
      hint.data.localizedLabel = s"Talk to \(this.headquarters[index].name) \u{2014} Gig Board";
      hint.show = true;
      hint.targetHintContainer = n"GameplayInputHelper";
      ui.QueueEvent(hint);
      this.player.RegisterInputListener(this, n"Choice1");
    }
  }

  protected cb func OnAction(action: ListenerAction, consumer: ListenerActionConsumer) -> Bool {
    if !ListenerAction.IsButtonJustReleased(action)
      || this.nearby < 0
      || IsDefined(this.boardToken)
      || !IsDefined(this.owner)
      || !IsDefined(this.player)
      || !this.CanTalk() {
      return false;
    }
    let withinHq: Bool;
    if this.FindFixer(withinHq) != this.nearby {
      return false;
    }
    let data = new FixerBoardNotification();
    data.fixer = this.headquarters[this.nearby];
    data.player = this.player;
    let board = new GenericMessageNotificationData();
    board.NeonAscendancy_fixerData = data;
    board.notificationName = n"base\\gameplay\\gui\\widgets\\notifications\\generic_fullscreen_message_notification.inkwidget";
    board.queueName = n"modal_popup";
    board.isBlocking = true;
    board.useCursor = true;
    this.boardToken = this.owner.ShowGameNotification(board);
    if !IsDefined(this.boardToken) {
      return false;
    }
    this.board = board;
    this.boardToken.RegisterListener(this, n"OnFixerBoardClosed");
    this.SetPrompt(-1);
    ListenerActionConsumer.Consume(consumer);
    return true;
  }

  protected cb func OnFixerBoardClosed(data: ref<inkGameNotificationData>) -> Bool {
    this.board = null;
    this.boardToken = null;
    return true;
  }
}

@addField(PopupsManager)
private let NeonAscendancy_fixerInteraction: ref<FixerInteractionSystem>;

@addMethod(PopupsManager)
public final func NeonAscendancy_CanOpenFixerBoard() -> Bool {
  return IsDefined(this.m_uiSystemBB)
    && !this.m_uiSystemBB.GetBool(this.m_uiSystemBBDef.IsInMenu)
    && this.CanShowExclusivePopUp();
}

@wrapMethod(PopupsManager)
protected cb func OnPlayerAttach(playerPuppet: ref<GameObject>) -> Bool {
  let result = wrappedMethod(playerPuppet);
  let player = playerPuppet as PlayerPuppet;
  if IsDefined(player) {
    this.NeonAscendancy_StopFixerInteraction();
    this.NeonAscendancy_fixerInteraction = new FixerInteractionSystem();
    this.NeonAscendancy_fixerInteraction.Start(this, player);
  }
  return result;
}

@wrapMethod(PopupsManager)
protected cb func OnPlayerDetach(playerPuppet: ref<GameObject>) -> Bool {
  this.NeonAscendancy_StopFixerInteraction();
  return wrappedMethod(playerPuppet);
}

@wrapMethod(PopupsManager)
protected cb func OnUninitialize() -> Bool {
  this.NeonAscendancy_StopFixerInteraction();
  return wrappedMethod();
}

@addMethod(PopupsManager)
private final func NeonAscendancy_StopFixerInteraction() -> Void {
  if IsDefined(this.NeonAscendancy_fixerInteraction) {
    this.NeonAscendancy_fixerInteraction.Stop();
    this.NeonAscendancy_fixerInteraction = null;
  }
}

