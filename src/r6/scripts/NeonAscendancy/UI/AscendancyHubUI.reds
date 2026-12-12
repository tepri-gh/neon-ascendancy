module NeonAscendancy.UI

import NeonAscendancy.Core.*
import NeonAscendancy.Gameplay.*
import NeonAscendancy.Persistence.*

public class AscendancyMapFocus extends MapMenuUserData {
  public let nodeId: Int32;
  public let contractId: Int32;
  public let trackContract: Bool;
}

private class HubButtonAction extends IScriptable {
  public let widget: wref<inkCanvas>;
  public let action: CName;
  public let value: Int32;
  public let code: String;
}

private func HubTechCategories() -> array<String> {
  return ["Weapons", "Cyberware", "Vehicles", "Drugs", "Robotics"];
}

public class AscendancyHubView extends IScriptable {
  private let owner: wref<questLogGameController>;
  private let root: ref<inkCanvas>;
  private let selector: ref<inkCanvas>;
  private let content: ref<inkCanvas>;
  private let receipt: ref<inkCanvas>;
  private let receiptText: ref<inkText>;
  private let tabCount: Int32;
  private let hints: ref<ButtonHints>;
  private let focus: ref<UiFocusGroup>;
  private let gamepad: Bool;
  private let buttons: array<ref<HubButtonAction>>;
  private let pressed: ref<HubButtonAction>;
  private let tab: Int32;
  private let feedback: String;
  private let marketFilter: Int32;
  private let marketPage: Int32;
  private let newsPage: Int32;
  private let marketSymbol: String;
  private let marketQuantity: Int32;
  private let racingFilter: Int32;
  private let racingPage: Int32;
  private let contractFilter: Int32;
  private let contractPage: Int32;
  private let contractId: Int32;
  private let abandonContractId: Int32;
  private let dealPage: Int32;
  private let ledgerPage: Int32;
  private let overviewFaction: Int32;
  private let overviewNodePage: Int32;
  private let overviewRosterOpen: Bool;
  private let overviewRosterPage: Int32;
  private let resignFaction: Int32;
  private let specialTrack: Int32;
  private let blocPage: Int32;
  private let policyPage: Int32;
  private let cityPolicyPickerOpen: Bool;
  private let cityPolicyPage: Int32;
  private let diplomacyPage: Int32;
  private let diplomacyFaction: Int32;
  private let spyFaction: Int32;
  private let tapPage: Int32;
  private let opsPage: Int32;
  private let opNode: Int32;
  private let opKind: Int32;
  private let opTier: Int32;
  private let foundStudioOpen: Bool;
  private let foundStudioMode: Int32;
  private let foundIsCorp: Bool;
  private let foundCorpBuyout: Bool;
  private let foundPrefixIdx: Int32;
  private let foundSuffixIdx: Int32;
  private let foundStyleIdx: Int32;
  private let foundSwatchIdx: Int32;
  private let foundEmblemIdx: Int32;
  private let foundDoctrineIdx: Int32;
  private let foundTargetIdx: Int32;
  private let confirmSecede: Bool;

  public func Mount(controller: wref<questLogGameController>, parent: wref<inkCompoundWidget>) -> Void {
    this.owner = controller;
    this.EnsureSessionReady();
    this.marketQuantity = 1;
    this.opTier = 1;
    let designSize = Vector2(1920.0, 1080.0);
    this.root = UiCanvas(parent, 0.0, 0.0, designSize.X, designSize.Y);
    this.root.SetName(n"NeonAscendancy_HubRoot");
    this.root.SetAnchor(inkEAnchor.TopCenter);
    this.root.SetAnchorPoint(Vector2(0.5, 0.0));
    this.root.SetRenderTransformPivot(Vector2(0.5, 0.0));
    let parentSize = parent.GetSize();
    let scale = MinF(parentSize.X / designSize.X, parentSize.Y / designSize.Y);
    if scale > 0.0 {
      this.root.SetScale(Vector2(scale, scale));
    }
    this.focus = new UiFocusGroup();
    this.gamepad = UiIsGamepad(this.owner);
    this.focus.SetShown(this.gamepad);
    let body = UiCanvas(this.root, 154.0, 130.0, 1792.0, 924.0);
    body.SetRenderTransformPivot(Vector2(0.0, 0.0));
    body.SetScale(Vector2(0.9, 0.9));
    let nav = UiCanvas(body, 0.0, 0.0, 1792.0, 58.0);
    this.BuildTabStrip(nav);
    this.tabCount = ArraySize(this.buttons);
    UiPlate(nav, 1044.0, 0.0, 748.0, 50.0, UiSurfaceStyle.Inset);
    this.selector = UiCanvas(nav, 1044.0, 0.0, 748.0, 50.0);
    this.content = UiCanvas(body, 0.0, 72.0, 1792.0, 732.0);
    this.receipt = UiCanvas(body, 0.0, 822.0, 1792.0, 52.0);
    UiPlate(this.receipt, 0.0, 0.0, 1792.0, 52.0, UiSurfaceStyle.Inset);
    this.receiptText = UiText("", 23, UiGold(), 0.0);
    UiConstrainText(this.receiptText, 1756.0, 38.0);
    UiPosition(this.receiptText, 18.0, 10.0);
    this.receiptText.Reparent(this.receipt);
    let footer = UiCanvas(this.root, 1768.0, 1042.0, 0.0, 0.0);
    this.hints = UiSpawnButtonHints(this.owner, footer);
    if IsDefined(this.hints) {
      let widget = this.hints.GetRootWidget();
      widget.SetRenderTransformPivot(Vector2(0.0, 0.0));
      widget.SetScale(Vector2(0.5, 0.5));
    }
    this.Render(true);
    this.RefreshHints();
  }

  // The Clean-Slate bootstrap starts the native session about a second after load; opening the
  // Hub inside that window would otherwise render a blank Mayor and election countdown.
  private func EnsureSessionReady() -> Void {
    let player = this.owner.GetPlayerControlledObject();
    if !IsDefined(player) {
      return;
    }
    let anchor = GameInstance
      .GetScriptableSystemsContainer(player.GetGame())
      .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
    if IsDefined(anchor) && !anchor.IsSessionReady() {
      anchor.EnsureSessionInitialized();
    }
  }

  public func Unmount() -> Void {
    this.content.StopAllAnimations();
    let parent = this.owner.GetRootCompoundWidget();
    if IsDefined(parent) {
      parent.RemoveChild(this.root);
    }
    this.pressed = null;
    this.focus.Clear();
    ArrayClear(this.buttons);
    this.hints = null;
    this.content = null;
    this.receipt = null;
    this.receiptText = null;
    this.selector = null;
    this.root = null;
    this.owner = null;
  }

  private func Button(
    parent: wref<inkCompoundWidget>,
    label: String,
    x: Float,
    y: Float,
    width: Float,
    height: Float,
    accent: HDRColor,
    action: CName,
    opt value: Int32,
    opt code: String,
    opt active: Bool,
    opt style: UiControlStyle
  ) -> Void {
    let labelColor = accent;
    if Equals(action, n"na_hub_tab")
      || Equals(action, n"market_filter")
      || Equals(action, n"contract_filter") {
      style = UiControlStyle.Tab;
      labelColor = UiCrimson();
    } else if StrLen(label) == 0 {
      style = UiControlStyle.Row;
    }
    let button = UiButton(parent, action, label, width, height, labelColor, 22, style);
    UiPosition(button, x, y);
    UiHighlight(button, active, labelColor);
    button
      .RegisterToCallback(n"OnRelease", this.owner, n"NeonAscendancy_OnHubButton");
    button
      .RegisterToCallback(n"OnEnter", this.owner, n"NeonAscendancy_OnHubEnter");
    button
      .RegisterToCallback(n"OnLeave", this.owner, n"NeonAscendancy_OnHubLeave");
    this.focus.Add(button);
    let binding = new HubButtonAction();
    binding.widget = button;
    binding.action = action;
    binding.value = value;
    binding.code = code;
    ArrayPush(this.buttons, binding);
  }

  private func BuildTabStrip(nav: ref<inkCanvas>) -> Void {
    UiRule(nav, 0.0, 56.0, 1792.0);
    let labels: array<String> = ["OVERVIEW", "POLITICS", "ESPIONAGE", "STOCK MARKET", "CONTRACTS", "RACING"];
    let i = 0;
    while i < ArraySize(labels) {
      this
        .Button(
          nav,
          labels[i],
          Cast<Float>(i) * 174.0,
          0.0,
          168.0,
          50.0,
          UiCrimson(),
          n"na_hub_tab",
          i,
          "",
          this.tab == i
        );
      i += 1;
    }
  }

  private func Render(opt reveal: Bool) -> Void {
    let oldIndex = this.focus.GetIndex();
    let previous: ref<HubButtonAction>;
    if oldIndex >= 0 && oldIndex < ArraySize(this.buttons) {
      previous = this.buttons[oldIndex];
    }
    this.pressed = null;
    this.focus.Clear();
    ArrayResize(this.buttons, this.tabCount);
    for entry in this.buttons {
      UiHighlight(entry.widget, entry.value == this.tab, UiCrimson());
      this.focus.Add(entry.widget);
    }
    this.selector.RemoveAllChildren();
    this.content.StopAllAnimations();
    this.content.SetOpacity(1.0);
    this.content.RemoveAllChildren();
    let faction = NcMapGetPlayerFactionId();
    let overviewFactions: array<Int32>;
    if this.tab == 0 {
      overviewFactions = this.OverviewFactions(faction);
      this.RenderOverviewSelector(this.selector, overviewFactions);
    } else {
      let identity = faction > 0 ? NcHubFactionName(faction) : "V";
      if faction > 0 {
        let treasury = UiMoney(NcSimGetFactionEddies(faction));
        identity = s"\(identity)  /  \(treasury)";
      }
      UiLabel(this.selector, identity, 18.0, 10.0, 24, 704.0, UiCyan(), true);
    }

    let content = this.content;
    switch this.tab {
      case 0:
        if this.overviewRosterOpen {
          this.RenderOverviewRoster(content, overviewFactions);
        } else {
          this.RenderOverview(content, faction);
        }
        break;
      case 1:
        this.RenderPolitics(content);
        break;
      case 2:
        this.RenderEspionage(content, faction);
        break;
      case 3:
        this.RenderMarket(content);
        break;
      case 4:
        this.RenderContracts(content);
        break;
      case 5:
        this.RenderRacingTab(content);
        break;
    }
    this.receiptText.SetText(this.feedback);
    this.receipt.SetVisible(StrLen(this.feedback) > 0);
    if reveal {
      UiReveal(this.owner, content);
    }
    this.RestoreFocus(previous, oldIndex);
  }

  private func RenderRacingTab(parent: ref<inkCanvas>) -> Void {
    const filters: array<String> = ["ALL", "CIRCUIT", "SPRINT", "DUEL", "DEATH RACE"];
    let index = 0;
    while index < ArraySize(filters) {
      this
        .Button(
          parent,
          filters[index],
          Cast<Float>(index) * 212.0,
          0.0,
          202.0,
          44.0,
          UiCyan(),
          n"racing_filter",
          index,
          "",
          this.racingFilter == index,
          UiControlStyle.Tab
        );
      index += 1;
    }
    this
      .Button(
        parent,
        "ABORT / CLEAR TRACKING",
        1310.0,
        0.0,
        482.0,
        44.0,
        UiCrimson(),
        n"racing_select",
        -1
      );
    let tracks: array<Int32>;
    index = 0;
    while index < NcRaceGetTrackCount() {
      if this.racingFilter
        == 0
        || NcRaceGetTrackMode(index) == this.racingFilter - 1 {
        ArrayPush(tracks, index);
      }
      index += 1;
    }
    const pages = Max(1, (ArraySize(tracks) + 3) / 4);
    this.racingPage = Clamp(this.racingPage, 0, pages - 1);
    let racing: ref<NeonAscendancy_StreetRacingSystem>;
    let player = this.owner.GetPlayerControlledObject();
    if IsDefined(player) {
      racing = NeonAscendancy_StreetRacing(player.GetGame());
    }
    index = 0;
    while index < 4 && this.racingPage * 4 + index < ArraySize(tracks) {
      const track = tracks[this.racingPage * 4 + index];
      const x = Cast<Float>(index % 2) * 906.0;
      const y = 58.0 + Cast<Float>(index / 2) * 312.0;
      let card = UiCard(parent, NcRaceGetTrackName(track), x, y, 886.0, 300.0);
      const mode = NcRaceGetTrackModeBadge(track);
      const district = NcRaceGetTrackDistrict(track);
      const km = FloatToStringPrec(NcRaceGetTrackLengthM(track) / 1000.0, 2);
      const fee = NcRaceGetTrackEntryFee(track);
      UiLabel(
        card,
        s"\(mode)  /  \(district)  /  \(km) KM",
        20.0,
        48.0,
        21,
        846.0,
        UiCyan(),
        true
      );
      UiLabel(card, s"BUY-IN: E$ \(fee)", 20.0, 78.0, 21, 846.0, UiGold());
      const first = NcRaceGetTrackPrize(track, 1);
      const second = NcRaceGetTrackPrize(track, 2);
      const third = NcRaceGetTrackPrize(track, 3);
      UiLabel(
        card,
        s"1ST E$ \(first)  /  2ND E$ \(second)  /  3RD E$ \(third)",
        20.0,
        108.0,
        20,
        846.0
      );
      UiTextBox(
        card,
        NcRaceGetTrackRivalSummary(track),
        20.0,
        140.0,
        846.0,
        80.0,
        18,
        UiBodyColor(),
        true
      );
      const best = IsDefined(racing) ? racing.GetSavedBestTime(track) : 0.0;
      const pb = best > 0.0 ? NcRaceFormatTime(best) : "UNSET";
      const bonus = NcRaceGetTrackMode(track) == 3 ? "  /  +E$ 2,500 PER WRECK" : "";
      UiLabel(card, s"PERSONAL BEST: \(pb)\(bonus)", 20.0, 226.0, 19, 846.0, UiAmber());
      this
        .Button(
          card,
          "SELECT & TRACK START",
          20.0,
          258.0,
          846.0,
          34.0,
          UiCyan(),
          n"racing_select",
          track
        );
      index += 1;
    }
    if this.racingPage > 0 {
      this
        .Button(
          parent,
          "PREVIOUS",
          0.0,
          690.0,
          200.0,
          40.0,
          UiCyan(),
          n"racing_page",
          this.racingPage - 1
        );
    }
    UiLabel(
      parent,
      s"UNDERGROUND RACING  /  PAGE \(this.racingPage + 1) OF \(pages)",
      240.0,
      698.0,
      22,
      1200.0,
      UiCyan()
    );
    if this.racingPage + 1 < pages {
      this
        .Button(
          parent,
          "NEXT",
          1592.0,
          690.0,
          200.0,
          40.0,
          UiCyan(),
          n"racing_page",
          this.racingPage + 1
        );
    }
  }

  private func RestoreFocus(previous: ref<HubButtonAction>, oldIndex: Int32) -> Void {
    let best = this.tab;
    let distance = 65536;
    let index = 0;
    for entry in this.buttons {
      if IsDefined(previous) && Equals(previous.action, entry.action) {
        // A pager can keep its place even when a button's page payload changes.
        let score = Abs(index - oldIndex);
        if previous.value != entry.value {
          score += ArraySize(this.buttons);
        }
        if !Equals(previous.code, entry.code) {
          score += 2 * ArraySize(this.buttons);
        }
        if score < distance {
          distance = score;
          best = index;
        }
      }
      index += 1;
    }
    this.focus.SetIndex(best);
  }

  private func RefreshHints() -> Void {
    if !IsDefined(this.hints) {
      return;
    }
    this.hints.ClearButtonHints();
    if this.gamepad {
      this.hints.AddButtonHint(n"UI_MoveDown", "Move focus");
    }
    this
      .hints
      .AddButtonHint(n"click", GetLocalizedText("UI-UserActions-Select"));
    this
      .hints
      .AddButtonHint(this.gamepad ? n"prior_sub_menu" : n"UI_MoveUp", "Previous tab");
    this
      .hints
      .AddButtonHint(this.gamepad ? n"next_sub_menu" : n"UI_MoveDown", "Next tab");
    if !this.gamepad {
      this.hints.AddButtonHint(n"toggle_map", "World Map");
    }
    this.hints.AddButtonHint(n"back", GetLocalizedText("Common-Access-Close"));
  }

  public func SetGamepad(gamepad: Bool) -> Void {
    if this.gamepad != gamepad {
      this.pressed = null;
      this.gamepad = gamepad;
      if gamepad {
        for entry in this.buttons {
          UiSetControlHover(entry.widget, false);
        }
      }
      this.focus.SetShown(gamepad);
      this.RefreshHints();
    }
  }

  private func SwitchTab(offset: Int32) -> Void {
    this.owner.PlaySound(n"TabButton", n"OnPress");
    this.overviewRosterOpen = false;
    this.cityPolicyPickerOpen = false;
    this.tab = (this.tab + offset + this.tabCount) % this.tabCount;
    this.feedback = "";
    this.focus.SetIndex(-1);
    this.Render(true);
    UiRevealTabMarker(this.owner, this.buttons[this.tab].widget);
  }

  public func OnPress(evt: ref<inkPointerEvent>) -> Bool {
    if evt.IsHandled() || evt.IsConsumed() {
      return false;
    }
    this.SetGamepad(UiIsGamepad(this.owner));
    if this.gamepad {
      if evt.IsAction(n"prior_sub_menu") || evt.IsAction(n"next_sub_menu") {
        UiConsume(evt);
        this.SwitchTab(evt.IsAction(n"prior_sub_menu") ? -1 : 1);
        return true;
      }
      let direction = UiDirection(evt);
      if direction.X != 0.0 || direction.Y != 0.0 {
        UiConsume(evt);
        if this.focus.Move(direction) {
          this.owner.PlaySound(n"Button", n"OnHover");
        }
        return true;
      }
      if evt.IsAction(n"click") || evt.IsAction(n"select") {
        let index = this.focus.GetIndex();
        this.pressed = (index >= 0 ? this.buttons[index] : null);
        UiConsume(evt);
        return true;
      }
    }
    return false;
  }

  public func OnRelease(evt: ref<inkPointerEvent>) -> Bool {
    if evt.IsHandled() || evt.IsConsumed() {
      return false;
    }
    this.SetGamepad(UiIsGamepad(this.owner));
    if !this.gamepad {
      if evt.IsAction(n"UI_MoveUp") || evt.IsAction(n"UI_MoveDown") {
        UiConsume(evt);
        this.SwitchTab(evt.IsAction(n"UI_MoveUp") ? -1 : 1);
        return true;
      }
      return false;
    }
    if evt.IsAction(n"click") || evt.IsAction(n"select") {
      UiConsume(evt);
      let pressed = this.pressed;
      this.pressed = null;
      let index = this.focus.GetIndex();
      if IsDefined(pressed) && index >= 0 && this.buttons[index] == pressed {
        this.Activate(pressed);
      }
      return true;
    }
    return false;
  }

  public func BackFromRoster() -> Bool {
    if this.tab != 0 || !this.overviewRosterOpen {
      return false;
    }
    this.overviewRosterOpen = false;
    this.Render(true);
    this.FocusBinding(n"overview_roster");
    this.owner.PlaySound(n"Button", n"OnPress");
    return true;
  }

  public func BackFromSubView() -> Bool {
    if this.tab == 1 && this.cityPolicyPickerOpen {
      this.cityPolicyPickerOpen = false;
      this.Render(true);
      this.FocusBinding(n"city_policy_picker");
      this.owner.PlaySound(n"Button", n"OnPress");
      return true;
    }
    return this.BackFromRoster();
  }

  public func OnClick(evt: ref<inkPointerEvent>) -> Bool {
    if !evt.IsAction(n"click") || evt.IsHandled() || evt.IsConsumed() || this.gamepad {
      return false;
    }
    let target = evt.GetCurrentTarget();
    let index = 0;
    while index < ArraySize(this.buttons) {
      let entry = this.buttons[index];
      if entry.widget == target {
        UiConsume(evt);
        this.focus.SetIndex(index);
        this.Activate(entry);
        return true;
      }
      index += 1;
    }
    return false;
  }

  private func Activate(entry: ref<HubButtonAction>) -> Void {
    let tab = Equals(entry.action, n"na_hub_tab") || Equals(entry.action, n"open_hub_tab");
    this.owner.PlaySound(tab ? n"TabButton" : n"Button", n"OnPress");
    this.ApplyAction(entry);
  }

  private func ApplyAction(entry: ref<HubButtonAction>) -> Void {
    let oldTab = this.tab;
    let wasRoster = oldTab == 0 && this.overviewRosterOpen;
    let wasPicker = oldTab == 1 && this.cityPolicyPickerOpen;
    this.feedback = "";
    if !Equals(entry.action, n"leave_faction") {
      this.resignFaction = 0;
    }
    if !Equals(entry.action, n"abandon_contract") {
      this.abandonContractId = 0;
    }
    if !Equals(entry.action, n"secede_submit") {
      this.confirmSecede = false;
    }
    let player = this.owner.GetPlayerControlledObject();
    let seconds = UiGameSeconds(player);
    switch entry.action {
      case n"racing_filter":
        this.racingFilter = entry.value;
        this.racingPage = 0;
        break;
      case n"racing_page":
        this.racingPage = entry.value;
        break;
      case n"racing_select":
        if IsDefined(player) {
          let racing = NeonAscendancy_StreetRacing(player.GetGame());
          if IsDefined(racing) {
            racing.SelectAndTrackStart(entry.value);
            if entry.value >= 0 && entry.value < NcRaceGetTrackCount() {
              const point = NcRaceGetTrackStartPos(entry.value);
              let focus = new StreetRaceMapFocus();
              focus.track = entry.value;
              focus.m_moveTo = Vector3(point.X, point.Y, point.Z);
              let request = UiOpenMenu(n"world_map");
              request.m_eventData.userData = focus;
              request.m_eventData.m_overrideDefaultUserData = true;
              request.m_jumpBack = true;
              this.owner.QueueBroadcastEvent(request);
            }
            this.feedback = (entry.value >= 0 ? s"Tracking start: \(NcRaceGetTrackName(entry.value)). Drive to the grid and press [F]." : "Race selection cleared. Active race aborted.");
          }
        }
        break;
      case n"join_faction":
        this.feedback = NcWorldSimJoinFaction(entry.value, seconds);
        if StrLen(this.feedback) == 0 {
          this
            .AffiliationChanged(player, s"Enlisted in \(NcHubFactionName(entry.value)).");
        }
        break;
      case n"leave_faction":
        if this.resignFaction != entry.value {
          this.resignFaction = entry.value;
          this.feedback = "Select CONFIRM RESIGNATION to go freelance.";
        } else {
          this.resignFaction = 0;
          this.feedback = NcWorldSimLeaveFaction(seconds);
          if StrLen(this.feedback) == 0 {
            this.AffiliationChanged(player, "Resigned. You are now freelance.");
          }
        }
        break;
      case n"found_org":
        this.FoundOrganization(player, entry.value == 1, entry.code, seconds);
        break;
      case n"open_found_studio":
        this.OpenFoundingStudio(0, entry.value == 1);
        break;
      case n"open_secede_studio":
        this.OpenFoundingStudio(1, false);
        break;
      case n"open_customize_studio":
        this.OpenFoundingStudio(2, false);
        break;
      case n"close_found_studio":
        this.foundStudioOpen = false;
        this.confirmSecede = false;
        break;
      case n"found_mode_corp":
        this.foundIsCorp = entry.value == 1;
        this.foundCorpBuyout = false;
        this.foundPrefixIdx = 0;
        this.foundSuffixIdx = 0;
        if this.foundIsCorp {
          this.foundEmblemIdx = 9;
          this.foundStyleIdx = 11;
          this.foundDoctrineIdx = 3;
        } else {
          this.foundEmblemIdx = 0;
          this.foundStyleIdx = 0;
          this.foundDoctrineIdx = 0;
        }
        break;
      case n"found_buyout_toggle":
        this.foundCorpBuyout = entry.value == 1;
        break;
      case n"found_prefix":
        this.foundPrefixIdx = entry.value;
        break;
      case n"found_suffix":
        this.foundSuffixIdx = entry.value;
        break;
      case n"found_style":
        this.foundStyleIdx = entry.value;
        break;
      case n"found_swatch":
        this.foundSwatchIdx = entry.value;
        break;
      case n"found_emblem":
        this.foundEmblemIdx = entry.value;
        break;
      case n"found_doctrine":
        this.foundDoctrineIdx = entry.value;
        break;
      case n"found_target":
        this.foundTargetIdx = entry.value;
        break;
      case n"found_submit":
        this.ExecuteFoundOrgFull(player, seconds);
        break;
      case n"customize_submit":
        this.ExecuteCustomizeIdentity();
        break;
      case n"secede_submit":
        this.ExecuteSecedeBloc(player, seconds);
        break;
      case n"personal_lobby":
        this.ExecutePersonalLobby(player, seconds);
        break;
      case n"inject_capital":
        this.ExecuteCapitalInjection(player, Cast<Int64>(entry.value), seconds);
        break;
      case n"overview_faction":
        this.overviewFaction = entry.value;
        this.overviewNodePage = 0;
        this.overviewRosterOpen = false;
        break;
      case n"browse_factions":
        this.tab = 0;
        this.overviewRosterOpen = true;
        break;
      case n"overview_roster":
        this.overviewRosterOpen = !this.overviewRosterOpen;
        break;
      case n"overview_roster_page":
        this.overviewRosterPage = entry.value;
        break;
      case n"overview_node_page":
        this.overviewNodePage = entry.value;
        break;
      case n"claim_payout":
        this.feedback = this.ClaimPayout();
        break;
      case n"ledger_page":
        this.ledgerPage = entry.value;
        break;
      case n"deal_page":
        this.dealPage = entry.value;
        break;
      case n"cancel_deal":
        this.feedback = (NcHubCancelDeal(entry.value, seconds) ? "Deal cancelled." : "Deal could not be cancelled.");
        break;
      case n"research_focus":
        this.feedback = (NcHubSetResearch(entry.value) ? "Research focus updated." : "Research focus could not be updated.");
        break;
      case n"special_track":
        this.specialTrack = entry.value;
        break;
      case n"special_assign":
        this.feedback = (NcSpecialTechAssignPlayerTrack(entry.value, entry.code) ? "Special tech track assigned." : "Special tech track could not be assigned.");
        break;
      case n"special_fund":
        this.feedback = NcSpecialTechFundNextTier(entry.value, seconds);
        break;
      case n"special_focus":
        this.feedback = (NcSpecialTechSetFocus(entry.value, true) ? "Special research focus active." : "Research focus could not be updated.");
        break;
      case n"bloc_page":
        this.blocPage = entry.value;
        break;
      case n"policy_page":
        this.policyPage = entry.value;
        break;
      case n"adopt_policy":
        this.feedback = NcHubAdoptPolicy(entry.code, seconds);
        break;
      case n"lobby_eddies":
      case n"lobby_influence":
        this.feedback = NcHubLobby(entry.value, Equals(entry.action, n"lobby_influence"));
        break;
      case n"city_endorse":
        this.feedback = NcHubCityEndorse(entry.value, seconds);
        break;
      case n"city_mobilize":
        this.feedback = NcHubCityMobilize(entry.value, seconds);
        break;
      case n"city_policy_picker":
        this.cityPolicyPickerOpen = !this.cityPolicyPickerOpen;
        break;
      case n"city_policy_page":
        this.cityPolicyPage = entry.value;
        break;
      case n"city_policy_enact":
        this.feedback = NcHubCityEnactPolicy(entry.code, seconds);
        break;
      case n"city_policy_repeal":
        this.feedback = NcHubCityRepealPolicy(entry.code, seconds);
        break;
      case n"diplomacy_page":
        this.diplomacyPage = entry.value;
        break;
      case n"diplomacy_faction":
        this.diplomacyFaction = entry.value;
        break;
      case n"break_pact":
      case n"declare_war":
        this.feedback = NcHubDiplomacy(entry.value, Equals(entry.action, n"break_pact"), seconds);
        break;
      case n"propose_pact":
        this.feedback = NcHubProposePact(entry.value, seconds);
        break;
      case n"propose_peace":
        this.feedback = NcHubProposePeace(entry.value, seconds);
        break;
      case n"propose_alliance":
        this.feedback = NcHubProposeAlliance(entry.value, seconds);
        break;
      case n"inspect_network":
        this.spyFaction = entry.value;
        this.opNode = 0;
        this.tab = 2;
        break;
      case n"spy_faction":
        let rivals = NcHubRivalFactions();
        if entry.value >= 0 && entry.value < ArraySize(rivals) {
          this.spyFaction = rivals[entry.value];
          this.opNode = 0;
        }
        break;
      case n"tap_page":
        this.tapPage = entry.value;
        break;
      case n"purge_tap":
        this.feedback = (NcHubPurgeWiretap(entry.value, seconds) ? "Wiretap purged." : "Wiretap could not be purged.");
        break;
      case n"ops_page":
        this.opsPage = entry.value;
        break;
      case n"op_node":
        let nodes = NcHubTargetNodes(this.spyFaction);
        if entry.value >= 0 && entry.value < ArraySize(nodes) {
          this.opNode = nodes[entry.value];
        }
        break;
      case n"op_kind":
        this.opKind = entry.value;
        break;
      case n"op_tier":
        this.opTier = entry.value;
        break;
      case n"launch_op":
        this.feedback = NcHubLaunchOp(this.opNode, this.opKind, this.opTier, seconds);
        NeonAscendancy_TrackContract(this.owner.GetPlayerControlledObject(), 0);
        break;
      case n"na_hub_tab":
      case n"open_hub_tab":
        this.overviewRosterOpen = false;
        this.cityPolicyPickerOpen = false;
        this.tab = entry.value;
        break;
      case n"market_filter":
        this.marketFilter = entry.value;
        this.marketPage = 0;
        this.marketSymbol = "";
        break;
      case n"market_page":
        this.marketPage = entry.value;
        break;
      case n"news_page":
        this.newsPage = entry.value;
        break;
      case n"market_select":
        this.marketSymbol = entry.code;
        break;
      case n"market_news_ticker":
        this.SelectNewsTicker(entry.code);
        break;
      case n"market_quantity":
        this.marketQuantity = entry.value;
        break;
      case n"market_order":
        this.feedback = NeonAscendancy_PlaceMarketOrder(player, this.marketSymbol, entry.value, this.marketQuantity, seconds);
        break;
      case n"contract_filter":
        this.contractFilter = entry.value;
        this.contractPage = 0;
        break;
      case n"open_bounties":
        this.overviewRosterOpen = false;
        this.tab = 4;
        this.contractFilter = 3;
        this.contractPage = 0;
        break;
      case n"track_contract":
      case n"show_contract":
        if this
          .ShowContractOnMap(entry.value, Equals(entry.action, n"track_contract")) {
          return;
        }
        break;
      case n"contract_page":
        this.contractPage = entry.value;
        break;
      case n"contract_select":
        this.contractId = entry.value;
        break;
      case n"contract_accept":
        this.feedback = NcHubAcceptContract(entry.value, seconds);
        NeonAscendancy_TrackContract(player, 0);
        break;
      case n"abandon_contract":
        if this.abandonContractId != entry.value {
          this.abandonContractId = entry.value;
          this.feedback = "Select CONFIRM ABANDON to drop this contract (standing penalty applies).";
        } else {
          this.abandonContractId = 0;
          this.feedback = NcContractAbandon(entry.value, seconds);
          if NcContractGetStatus(entry.value) != 1 {
            NeonAscendancy_OnContractAbandoned(player, entry.value);
            if IsDefined(player) {
              let anchor = GameInstance
                .GetScriptableSystemsContainer(player.GetGame())
                .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
              if IsDefined(anchor) {
                anchor.SyncPublishedRevision();
              }
            }
          }
        }
        break;
      case n"track_node":
        this.TrackNode(entry.value);
        return;
    }
    let isRoster = this.tab == 0 && this.overviewRosterOpen;
    if isRoster && !wasRoster {
      let ids = this.OverviewFactions(NcMapGetPlayerFactionId());
      this.overviewRosterPage = Max(0, ArrayFindFirst(ids, this.overviewFaction)) / this.RosterPageSize();
    }
    let isPicker = this.tab == 1 && this.cityPolicyPickerOpen;
    this
      .Render(oldTab != this.tab || wasRoster != isRoster || wasPicker != isPicker);
    if this.tab != oldTab {
      UiRevealTabMarker(this.owner, this.buttons[this.tab].widget);
    }
    if wasPicker != isPicker && this.tab == 1 {
      this.FocusBinding(n"city_policy_picker");
    }
    if isRoster && !wasRoster {
      this.FocusBinding(n"overview_faction", this.overviewFaction, "roster");
    } else if wasRoster && !isRoster && this.tab == 0 {
      this.FocusBinding(n"overview_roster");
    }
  }

  // Player affiliation and founding
  private func AffiliationChanged(player: wref<GameObject>, message: String) -> Void {
    if IsDefined(player) {
      let anchor = GameInstance
        .GetScriptableSystemsContainer(player.GetGame())
        .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
      if IsDefined(anchor) {
        anchor.SyncPublishedRevision();
      }
    }
    this.overviewFaction = 0;
    this.overviewNodePage = 0;
    this.overviewRosterOpen = false;
    this.foundStudioOpen = false;
    this.confirmSecede = false;
    this.diplomacyFaction = 0;
    this.spyFaction = 0;
    this.opNode = 0;
    this.feedback = message;
  }

  private func FoundOrganization(player: wref<GameObject>, corp: Bool, name: String, seconds: Int32) -> Void {
    if !IsDefined(player) {
      this.feedback = "Player wallet unavailable.";
      return;
    }
    let transactions = GameInstance.GetTransactionSystem(player.GetGame());
    if !IsDefined(transactions) {
      this.feedback = "Player wallet unavailable.";
      return;
    }
    if NcMapGetPlayerFactionId() > 0 {
      this.feedback = "Resign from your current faction first.";
      return;
    }
    let fee = NcWorldSimGetFoundingFee(corp);
    let money = MarketSystem.Money();
    let balance = transactions.GetItemQuantity(player, money);
    if balance < fee {
      this.feedback = "You cannot afford the founding fee.";
      return;
    }
    let track = NcSpecialTechGetPlayerTrackCode(this.specialTrack);
    // Charge before publishing the organization. Return the fee if native validation or persistence fails.
    if !transactions.RemoveItem(player, money, fee) {
      this.feedback = "The founding fee could not be withdrawn.";
      return;
    }
    this.feedback = NcWorldSimFoundOrg(name, corp, 0, track, seconds, Cast<Int64>(balance));
    if StrLen(this.feedback) > 0 {
      if !transactions.GiveItem(player, money, fee) {
        this.feedback = s"\(this.feedback) The wallet refund failed.";
      }
      return;
    }
    this.AffiliationChanged(player, s"Founded \(name).");
  }

  private func PlayerStreetCred(player: wref<GameObject>) -> Int32 {
    if !IsDefined(player) {
      return 0;
    }
    let stats = GameInstance.GetStatsSystem(player.GetGame());
    if !IsDefined(stats) {
      return 0;
    }
    return Cast<Int32>(
      stats
        .GetStatValue(Cast<StatsObjectID>(player.GetEntityID()), gamedataStatType.StreetCred)
    );
  }

  private func FoundSwatchPalette() -> array<Uint32> {
    let p: array<Uint32>;
    ArrayPush(p, 15794175u);
    // #00F0FF Neon Cyan
    ArrayPush(p, 4281230335u);
    // #FF2E63 Cyber Magenta
    ArrayPush(p, 4123263231u);
    // #F5C400 Night City Gold
    ArrayPush(p, 973018367u);
    // #39FF14 Toxic Lime
    ArrayPush(p, 4285202687u);
    // #FF6B00 Blaze Orange
    ArrayPush(p, 2955378687u);
    // #B026FF Electric Violet
    ArrayPush(p, 11075583u);
    // #00A8FF Holo Blue
    ArrayPush(p, 4280193279u);
    // #FF1E90 Hot Pink
    ArrayPush(p, 3862513407u);
    // #E63946 Crimson Red
    ArrayPush(p, 784643839u);
    // #2EC4B6 Bio Teal
    ArrayPush(p, 2833645823u);
    // #A8E600 Acid Chartreuse
    ArrayPush(p, 4288617727u);
    // #FF9F1C Amber Signal
    ArrayPush(p, 2070020095u);
    // #7B61FF Deep Indigo
    ArrayPush(p, 4284321791u);
    // #FF5D8F Rose Neon
    ArrayPush(p, 1319689983u);
    // #4EA8DE Steel Sky
    ArrayPush(p, 3640928767u);
    // #D90429 Blood Ruby
    ArrayPush(p, 3568252927u);
    // #D4AF37 Sovereign Brass
    ArrayPush(p, 3487096063u);
    // #CFD8DC Chrome Silver
    return p;
  }

  private func SwatchRgbaToColor(rgba: Uint32) -> HDRColor {
    let r = Cast<Float>(rgba / 16777216u & 255u) / 255.0;
    let g = Cast<Float>(rgba / 65536u & 255u) / 255.0;
    let b = Cast<Float>(rgba / 256u & 255u) / 255.0;
    return HDRColor(r, g, b, 1.0);
  }

  private func FoundEmblemKeys() -> array<String> {
    let keys: array<String>;
    ArrayPush(keys, "na_emblem_viper");
    ArrayPush(keys, "na_emblem_crown");
    ArrayPush(keys, "na_emblem_skull");
    ArrayPush(keys, "na_emblem_bolt");
    ArrayPush(keys, "na_emblem_hex");
    ArrayPush(keys, "na_emblem_eye");
    ArrayPush(keys, "na_emblem_blade");
    ArrayPush(keys, "na_emblem_shield");
    ArrayPush(keys, "na_emblem_phoenix");
    ArrayPush(keys, "na_emblem_tower");
    return keys;
  }

  private func FoundEmblemLabels() -> array<String> {
    let labels: array<String>;
    ArrayPush(labels, "VIPER");
    ArrayPush(labels, "CROWN");
    ArrayPush(labels, "SKULL");
    ArrayPush(labels, "BOLT");
    ArrayPush(labels, "HEX");
    ArrayPush(labels, "EYE");
    ArrayPush(labels, "BLADE");
    ArrayPush(labels, "SHIELD");
    ArrayPush(labels, "PHOENIX");
    ArrayPush(labels, "TOWER");
    return labels;
  }

  private func FoundDoctrineKeys() -> array<String> {
    let keys: array<String>;
    ArrayPush(keys, "street_muscle");
    ArrayPush(keys, "netrunner_cell");
    ArrayPush(keys, "chrome_syndicate");
    ArrayPush(keys, "black_ops_sec");
    return keys;
  }

  private func FoundDoctrineLabels() -> array<String> {
    let labels: array<String>;
    ArrayPush(labels, "STREET MUSCLE");
    ArrayPush(labels, "NETRUNNER CELL");
    ArrayPush(labels, "CHROME SYNDICATE");
    ArrayPush(labels, "BLACK-OPS SECURITY");
    return labels;
  }

  private func FoundDoctrineSummaries() -> array<String> {
    let sums: array<String>;
    ArrayPush(sums, "+12 crew, +12% combat, +15% manpower regen / -8% espionage");
    ArrayPush(sums, "+35 intel, +15 PI, +15% covert, +10% tech / -8% combat");
    ArrayPush(sums, "+E$ 25k liquidity, +12% economy & influence / +8% upkeep");
    ArrayPush(sums, "+20 materiel, +12% defense, -10% upkeep / -8% culture");
    return sums;
  }

  private func FoundPrefixes(isCorp: Bool) -> array<String> {
    let list: array<String>;
    if isCorp {
      ArrayPush(list, "Apex");
      ArrayPush(list, "Vanguard");
      ArrayPush(list, "Helios");
      ArrayPush(list, "Aegis");
      ArrayPush(list, "Kuro");
      ArrayPush(list, "Meridian");
      ArrayPush(list, "Orbital");
      ArrayPush(list, "Hyperion");
      ArrayPush(list, "Vertex");
      ArrayPush(list, "Stratos");
      ArrayPush(list, "Novus");
      ArrayPush(list, "Obsidian");
    } else {
      ArrayPush(list, "Neon");
      ArrayPush(list, "Chrome");
      ArrayPush(list, "Iron");
      ArrayPush(list, "Zero");
      ArrayPush(list, "Crimson");
      ArrayPush(list, "Phantom");
      ArrayPush(list, "Night");
      ArrayPush(list, "Cobalt");
      ArrayPush(list, "Razor");
      ArrayPush(list, "Shadow");
      ArrayPush(list, "Volt");
      ArrayPush(list, "Ghost");
    }
    return list;
  }

  private func FoundSuffixes(isCorp: Bool) -> array<String> {
    let list: array<String>;
    if isCorp {
      ArrayPush(list, "Dynamics");
      ArrayPush(list, "Industries");
      ArrayPush(list, "Logistics");
      ArrayPush(list, "Security");
      ArrayPush(list, "Systems");
      ArrayPush(list, "BioTech");
      ArrayPush(list, "Holdings");
      ArrayPush(list, "Solutions");
      ArrayPush(list, "Cybernetics");
      ArrayPush(list, "Ventures");
      ArrayPush(list, "Group");
      ArrayPush(list, "Capital");
    } else {
      ArrayPush(list, "Vipers");
      ArrayPush(list, "Reapers");
      ArrayPush(list, "Kings");
      ArrayPush(list, "Wraiths");
      ArrayPush(list, "Jackals");
      ArrayPush(list, "Ronin");
      ArrayPush(list, "Syndicate");
      ArrayPush(list, "Outlaws");
      ArrayPush(list, "Serpents");
      ArrayPush(list, "Hounds");
      ArrayPush(list, "Borgs");
      ArrayPush(list, "Crew");
    }
    return list;
  }

  private func FoundPresetName() -> String {
    let prefixes = this.FoundPrefixes(this.foundIsCorp);
    let suffixes = this.FoundSuffixes(this.foundIsCorp);
    let pi = Clamp(this.foundPrefixIdx, 0, ArraySize(prefixes) - 1);
    let si = Clamp(this.foundSuffixIdx, 0, ArraySize(suffixes) - 1);
    return s"\(prefixes[pi]) \(suffixes[si])";
  }

  private func FoundPresetTicker() -> String {
    let prefixes = this.FoundPrefixes(true);
    let suffixes = this.FoundSuffixes(true);
    let pi = Clamp(this.foundPrefixIdx, 0, ArraySize(prefixes) - 1);
    let si = Clamp(this.foundSuffixIdx, 0, ArraySize(suffixes) - 1);
    return StrUpper(StrLeft(prefixes[pi], 2) + StrLeft(suffixes[si], 2));
  }

  private func OpenFoundingStudio(mode: Int32, isCorp: Bool) -> Void {
    this.tab = 0;
    this.overviewFaction = 0;
    this.overviewRosterOpen = false;
    this.foundStudioOpen = true;
    this.foundStudioMode = mode;
    this.confirmSecede = false;
    if mode == 2 {
      // Load current player org customization.
      let fid = NcMapGetPlayerFactionId();
      let curStyle = NcWorldSimGetFactionVisualStyleKey(fid);
      let sCount = NcWorldSimGetVisualStyleCount();
      let i = 0;
      while i < sCount {
        if Equals(NcWorldSimGetVisualStyleKey(i), curStyle) {
          this.foundStyleIdx = i;
          break;
        }
        i += 1;
      }
      let curEmblem = NcWorldSimGetFactionEmblemKey(fid);
      let emblems = this.FoundEmblemKeys();
      i = 0;
      while i < ArraySize(emblems) {
        if Equals(emblems[i], curEmblem) {
          this.foundEmblemIdx = i;
          break;
        }
        i += 1;
      }
      let curRgba = NcGetFactionColorRgba(fid);
      let swatches = this.FoundSwatchPalette();
      i = 0;
      while i < ArraySize(swatches) {
        if swatches[i] == curRgba {
          this.foundSwatchIdx = i;
          break;
        }
        i += 1;
      }
    } else {
      this.foundIsCorp = isCorp;
      this.foundCorpBuyout = false;
      this.foundTargetIdx = 0;
      if isCorp {
        this.foundEmblemIdx = 9;
        this.foundStyleIdx = 11;
        this.foundDoctrineIdx = 3;
      } else {
        this.foundEmblemIdx = 0;
        this.foundStyleIdx = 0;
        this.foundDoctrineIdx = 0;
      }
    }
  }

  private func ExecuteFoundOrgFull(player: wref<GameObject>, seconds: Int32) -> Void {
    if !IsDefined(player) {
      this.feedback = "Player wallet unavailable.";
      return;
    }
    let transactions = GameInstance.GetTransactionSystem(player.GetGame());
    if !IsDefined(transactions) {
      this.feedback = "Player wallet unavailable.";
      return;
    }
    let candidates = NcWorldSimGetFoundingCandidateNodes();
    let targetNode = 0;
    if ArraySize(candidates) > 0 {
      this.foundTargetIdx = Clamp(this.foundTargetIdx, 0, ArraySize(candidates) - 1);
      targetNode = candidates[this.foundTargetIdx];
    }
    let name = this.FoundPresetName();
    let ticker = this.foundIsCorp ? this.FoundPresetTicker() : "";
    let track = NcSpecialTechGetPlayerTrackCode(this.specialTrack);
    let styleKey = NcWorldSimGetVisualStyleKey(this.foundStyleIdx);
    let swatches = this.FoundSwatchPalette();
    let colorRgba = swatches[Clamp(this.foundSwatchIdx, 0, ArraySize(swatches) - 1)];
    let emblems = this.FoundEmblemKeys();
    let emblemKey = emblems[Clamp(this.foundEmblemIdx, 0, ArraySize(emblems) - 1)];
    let doctrines = this.FoundDoctrineKeys();
    let doctrineKey = doctrines[Clamp(this.foundDoctrineIdx, 0, ArraySize(doctrines) - 1)];
    let streetCred = this.PlayerStreetCred(player);
    let balance = transactions.GetItemQuantity(player, MarketSystem.Money());

    let reply = NcWorldSimFoundOrgFull(
      name,
      ticker,
      this.foundIsCorp,
      targetNode,
      this.foundCorpBuyout,
      track,
      styleKey,
      colorRgba,
      emblemKey,
      doctrineKey,
      streetCred,
      Cast<Int64>(balance),
      seconds
    );
    let spent = StringToInt(StrBeforeFirst(reply, "|"));
    let err = StrAfterFirst(reply, "|");
    if StrLen(err) > 0 {
      this.feedback = err;
      return;
    }
    if spent > 0 {
      transactions.RemoveItem(player, MarketSystem.Money(), spent);
      NeonAscendancy_AnchorWalletChange(player.GetGame());
    }
    let msg = this.foundIsCorp && this.foundCorpBuyout ? s"Incorporated \(name) [\(ticker)] and acquired HQ charter (7d grace active)." : s"Founded \(name)! Close Hub to meet your Founding Crew for the HQ takeover.";
    this.AffiliationChanged(player, msg);
  }

  private func ExecuteCustomizeIdentity() -> Void {
    let styleKey = NcWorldSimGetVisualStyleKey(this.foundStyleIdx);
    let swatches = this.FoundSwatchPalette();
    let colorRgba = swatches[Clamp(this.foundSwatchIdx, 0, ArraySize(swatches) - 1)];
    let emblems = this.FoundEmblemKeys();
    let emblemKey = emblems[Clamp(this.foundEmblemIdx, 0, ArraySize(emblems) - 1)];
    let err = NcWorldSimCustomizeOrgIdentity(styleKey, colorRgba, emblemKey);
    if StrLen(err) > 0 {
      this.feedback = err;
      return;
    }
    this.foundStudioOpen = false;
    this.feedback = s"Organization identity updated (\(NcWorldSimGetVisualStyleName(this.foundStyleIdx))).";
  }

  private func ExecuteSecedeBloc(player: wref<GameObject>, seconds: Int32) -> Void {
    if !this.confirmSecede {
      this.confirmSecede = true;
      this.feedback = "Select CONFIRM SECESSION to split your bloc and declare war on your parent faction.";
      return;
    }
    this.confirmSecede = false;
    let name = this.FoundPresetName();
    let ticker = this.foundIsCorp ? this.FoundPresetTicker() : "";
    let track = NcSpecialTechGetPlayerTrackCode(this.specialTrack);
    let styleKey = NcWorldSimGetVisualStyleKey(this.foundStyleIdx);
    let swatches = this.FoundSwatchPalette();
    let colorRgba = swatches[Clamp(this.foundSwatchIdx, 0, ArraySize(swatches) - 1)];
    let emblems = this.FoundEmblemKeys();
    let emblemKey = emblems[Clamp(this.foundEmblemIdx, 0, ArraySize(emblems) - 1)];
    let doctrines = this.FoundDoctrineKeys();
    let doctrineKey = doctrines[Clamp(this.foundDoctrineIdx, 0, ArraySize(doctrines) - 1)];
    let err = NcWorldSimSecedeBloc(
      name,
      ticker,
      this.foundIsCorp,
      track,
      styleKey,
      colorRgba,
      emblemKey,
      doctrineKey,
      seconds
    );
    if StrLen(err) > 0 {
      this.feedback = err;
      return;
    }
    this
      .AffiliationChanged(player, s"Seceded as \(name)! War declared with your former faction.");
  }

  private func ExecutePersonalLobby(player: wref<GameObject>, seconds: Int32) -> Void {
    if !IsDefined(player) {
      this.feedback = "Player wallet unavailable.";
      return;
    }
    let transactions = GameInstance.GetTransactionSystem(player.GetGame());
    if !IsDefined(transactions) {
      this.feedback = "Player wallet unavailable.";
      return;
    }
    let balance = transactions.GetItemQuantity(player, MarketSystem.Money());
    let reply = NcWorldSimPersonalLobbyCityHall(10000l, Cast<Int64>(balance), seconds);
    let spent = StringToInt(StrBeforeFirst(reply, "|"));
    let msg = StrAfterFirst(reply, "|");
    if spent > 0 {
      transactions.RemoveItem(player, MarketSystem.Money(), spent);
      NeonAscendancy_AnchorWalletChange(player.GetGame());
    }
    this.feedback = msg;
  }

  private func ExecuteCapitalInjection(player: wref<GameObject>, amount: Int64, seconds: Int32) -> Void {
    if !IsDefined(player) {
      this.feedback = "Player wallet unavailable.";
      return;
    }
    let transactions = GameInstance.GetTransactionSystem(player.GetGame());
    if !IsDefined(transactions) {
      this.feedback = "Player wallet unavailable.";
      return;
    }
    let balance = transactions.GetItemQuantity(player, MarketSystem.Money());
    let reply = NcWorldSimInjectPersonalCapital(amount, Cast<Int64>(balance), seconds);
    let spent = StringToInt(StrBeforeFirst(reply, "|"));
    let msg = StrAfterFirst(reply, "|");
    if spent > 0 {
      transactions.RemoveItem(player, MarketSystem.Money(), spent);
      NeonAscendancy_AnchorWalletChange(player.GetGame());
    }
    this.feedback = msg;
  }

  private func FocusBinding(action: CName, opt value: Int32, opt code: String) -> Void {
    let index = 0;
    for button in this.buttons {
      if Equals(button.action, action)
        && button.value == value
        && Equals(button.code, code) {
        this.focus.SetIndex(index);
        return;
      }
      index += 1;
    }
  }

  private func SelectNewsTicker(symbol: String) -> Void {
    let i = 0;
    let count = NcMarketGetTickerCount();
    while i < count {
      if Equals(symbol, NcMarketGetTickerSymbol(i)) {
        this.marketFilter = 0;
        this.marketPage = i / this.MarketPageSize();
        this.marketSymbol = symbol;
        return;
      }
      i += 1;
    }
    this.feedback = "The linked ticker is unavailable.";
  }

  private func OverviewFactions(playerFaction: Int32) -> array<Int32> {
    let ids: array<Int32> = [0];
    for faction in NcHubOverviewFactions() {
      if faction != playerFaction {
        ArrayPush(ids, faction);
      }
    }
    return ids;
  }

  private func OverviewFactionName(faction: Int32) -> String {
    return faction > 0 ? NcHubFactionName(faction) : "My Overview";
  }

  private func RenderOverviewSelector(nav: ref<inkCanvas>, ids: array<Int32>) -> Void {
    let index = ArrayFindFirst(ids, this.overviewFaction);
    if index < 0 {
      this.overviewFaction = 0;
      this.overviewNodePage = 0;
      index = 0;
    }
    let count = ArraySize(ids);
    let name = UiText(this.OverviewFactionName(this.overviewFaction), 21, UiCyan(), 0.0);
    UiConstrainText(name, 270.0, 26.0);
    UiPosition(name, 92.0, 2.0);
    name.Reparent(nav);
    UiLabel(
      nav,
      s"FACTIONS   \(index + 1) / \(count)",
      92.0,
      28.0,
      16,
      0.0,
      UiMutedColor()
    );
    if count > 1 {
      this
        .Button(
          nav,
          "PREV",
          0.0,
          6.0,
          76.0,
          38.0,
          UiCyan(),
          n"overview_faction",
          ids[(index + count - 1) % count],
          "prev"
        );
      this
        .Button(
          nav,
          "NEXT",
          376.0,
          6.0,
          76.0,
          38.0,
          UiCyan(),
          n"overview_faction",
          ids[(index + 1) % count],
          "next"
        );
      this
        .Button(
          nav,
          this.overviewRosterOpen ? "CLOSE" : "BROWSE",
          464.0,
          6.0,
          108.0,
          38.0,
          UiCyan(),
          n"overview_roster"
        );
      if this.overviewFaction > 0 {
        this
          .Button(
            nav,
            "MY OVERVIEW",
            584.0,
            6.0,
            148.0,
            38.0,
            UiCyan(),
            n"overview_faction",
            0,
            "home"
          );
      }
    }
  }

  private func RosterPageSize() -> Int32 {
    return 18;
  }

  private func StandingLabel(faction: Int32) -> String {
    let standing = NcHubFactionStanding(faction);
    let tier = NcHubFactionStandingTier(faction);
    let minEnlist = NcHubMinEnlistStanding();
    if standing >= 0 && standing < minEnlist {
      return s"\(tier) \(standing)/\(minEnlist)";
    }
    return s"\(tier) \(standing)";
  }

  private func StandingColor(standing: Int32) -> HDRColor {
    if standing <= -25 {
      return UiCrimson();
    }
    if standing < 0 {
      return UiAmber();
    }
    if standing >= NcHubMinEnlistStanding() {
      return UiCyan();
    }
    return UiMutedColor();
  }

  private func RenderOverviewRoster(parent: ref<inkCanvas>, ids: array<Int32>) -> Void {
    let panel = UiCard(parent, "Factions", 0.0, 0.0, 1792.0, 559.0);
    let columns = 3;
    let pageSize = this.RosterPageSize();
    let count = ArraySize(ids);
    let pages = (count + pageSize - 1) / pageSize;
    this.overviewRosterPage = Clamp(this.overviewRosterPage, 0, pages - 1);
    let first = this.overviewRosterPage * pageSize;
    let minEnlist = NcHubMinEnlistStanding();
    let index = first;
    while index < Min(first + pageSize, count) {
      let faction = ids[index];
      let position = index - first;
      let x = 20.0 + Cast<Float>(position % columns) * 586.0;
      let y = 60.0 + Cast<Float>(position / columns) * 73.0;
      let joinable = NcWorldSimCanJoinFaction(faction);
      let rowWidth = joinable ? 314.0 : 568.0;
      this
        .Button(
          panel,
          faction <= 0 ? this.OverviewFactionName(faction) : "",
          x,
          y,
          rowWidth,
          62.0,
          UiCyan(),
          n"overview_faction",
          faction,
          "roster",
          faction == this.overviewFaction,
          UiControlStyle.Row
        );
      if faction > 0 {
        let standing = NcHubFactionStanding(faction);
        UiTextBox(
          panel,
          this.OverviewFactionName(faction),
          x + 14.0,
          y + 6.0,
          rowWidth - 24.0,
          26.0,
          21,
          UiCyan()
        );
        UiTextBox(
          panel,
          this.StandingLabel(faction),
          x + 14.0,
          y + 33.0,
          rowWidth - 24.0,
          22.0,
          17,
          this.StandingColor(standing)
        );
      }
      if joinable {
        let standing = NcHubFactionStanding(faction);
        let ready = standing >= minEnlist;
        this
          .Button(
            panel,
            ready ? "ENLIST" : s"NEED FRIENDLY (\(standing)/\(minEnlist))",
            x + 324.0,
            y + 7.0,
            244.0,
            48.0,
            ready ? UiGold() : UiMutedColor(),
            n"join_faction",
            faction
          );
      }
      index += 1;
    }
    this
      .Page(
        panel,
        n"overview_roster_page",
        this.overviewRosterPage,
        pages,
        20.0,
        508.0,
        UiCyan()
      );
  }

  private func RenderFactionOverview(parent: ref<inkCanvas>, faction: Int32, playerFaction: Int32) -> Void {
    let color = UiCyan();
    let summary = UiCard(parent, "Faction Overview", 0.0, 0.0, 860.0, 212.0);
    let intel = UiCard(parent, "Faction Intelligence", 0.0, 226.0, 860.0, 208.0);
    let tech = UiCard(parent, "Faction Technology", 0.0, 448.0, 860.0, 284.0);
    let territory = UiCard(parent, "Territory", 876.0, 0.0, 916.0, 732.0);
    let nodes = NcHubTargetNodes(faction);
    let titled = 0;
    for node in nodes {
      if NcSimGetNodeTitle(node) == faction {
        titled += 1;
      }
    }
    let count = ArraySize(nodes);
    let standing = NcHubFactionStanding(faction);
    let minEnlist = NcHubMinEnlistStanding();
    UiTextBox(summary, NcHubFactionName(faction), 20.0, 48.0, 818.0, 46.0, 35, UiCyan());
    UiLabel(
      summary,
      s"\(count) controlled nodes  /  \(titled) held with legal title",
      20.0,
      99.0,
      21,
      815.0
    );
    UiLabel(
      summary,
      s"PERSONAL STANDING  /  \(this.StandingLabel(faction))",
      20.0,
      125.0,
      19,
      815.0,
      this.StandingColor(standing)
    );
    if playerFaction <= 0 && NcWorldSimCanJoinFaction(faction) {
      let ready = standing >= minEnlist;
      this
        .Button(
          summary,
          ready ? "ENLIST" : s"NEED FRIENDLY (\(standing)/\(minEnlist))",
          20.0,
          156.0,
          320.0,
          42.0,
          ready ? UiGold() : UiMutedColor(),
          n"join_faction",
          faction
        );
    }
    let rivals = NcHubRivalFactions();
    let participates = ArrayContains(rivals, faction);
    if playerFaction > 0 && participates {
      let relation = NcHubRelation(faction);
      UiLabel(
        summary,
        s"RELATIONS WITH YOUR FACTION  /  \(relation)",
        20.0,
        160.0,
        20,
        815.0,
        color
      );
    }

    let visibility = playerFaction > 0 ? NcHubVisibility(faction) : 0;
    let penetration = playerFaction > 0 ? NcHubPenetration(faction) : 0.0;
    let tiers: array<String> = ["Public", "Operational", "Full"];
    let tier = tiers[Clamp(visibility, 0, 2)];
    UiTextBox(
      intel,
      s"\(tier) access  /  \(RoundF(penetration))% penetration",
      20.0,
      62.0,
      585.0,
      32.0,
      23
    );
    UiProgress(intel, 20.0, 107.0, 815.0, penetration / 100.0, UiAmber());
    if !participates {
      UiLabel(
        intel,
        "No intelligence network is available for this faction.",
        20.0,
        142.0,
        22,
        815.0
      );
    } else if visibility >= 1 {
      let treasury = UiMoney(NcSimGetFactionEddies(faction));
      let manpower = NcSimGetFactionManpower(faction);
      UiLabel(
        intel,
        s"TREASURY  /  \(treasury)     ACTIVE MANPOWER  /  \(manpower)",
        20.0,
        142.0,
        22,
        815.0
      );
    } else {
      let message = playerFaction > 0 ? "Operational intelligence reveals the faction\'s treasury and manpower." : "Join or found a faction to build an intelligence network.";
      UiLabel(intel, message, 20.0, 142.0, 22, 815.0);
    }

    if playerFaction > 0 && participates {
      this
        .Button(
          intel,
          "VIEW NETWORK",
          621.0,
          56.0,
          219.0,
          40.0,
          UiCyan(),
          n"inspect_network",
          faction
        );
    }

    this.RenderFactionTechnology(tech, faction, visibility);
    if count == 0 {
      UiLabel(territory, "This faction controls no territory.", 20.0, 64.0, 22, 870.0);
      return;
    }
    UiLabel(
      territory,
      "SELECT TO TRACK ON MAP",
      490.0,
      9.0,
      18,
      399.0,
      UiMutedColor(),
      true
    );
    let pageSize = 12;
    let pages = (count + pageSize - 1) / pageSize;
    this.overviewNodePage = Clamp(this.overviewNodePage, 0, pages - 1);
    let first = this.overviewNodePage * pageSize;
    let index = first;
    while index < Min(first + pageSize, count) {
      let node = nodes[index];
      let y = 57.0 + Cast<Float>(index - first) * 48.0;
      this
        .Button(territory, "", 20.0, y, 876.0, 41.0, UiCyan(), n"track_node", node);
      UiTextBox(territory, NcMapGetNodeTooltipTitle(node), 33.0, y + 6.0, 659.0, 31.0, 22);
      let legalTitle = NcSimGetNodeTitle(node);
      let status = legalTitle == faction ? "TITLED" : legalTitle > 0 ? "OCCUPIED" : "UNTITLED";
      UiLabel(
        territory,
        status,
        714.0,
        y + 8.0,
        18,
        168.0,
        legalTitle == faction ? color : UiAmber(),
        true
      );
      index += 1;
    }
    this
      .Page(
        territory,
        n"overview_node_page",
        this.overviewNodePage,
        pages,
        20.0,
        678.0,
        color
      );
  }

  private func RenderFactionTechnology(panel: ref<inkCanvas>, faction: Int32, visibility: Int32) -> Void {
    let levels = NcHubFactionTechTiers(faction);
    if ArraySize(levels) == 0 {
      UiLabel(
        panel,
        "Technology levels are unavailable for this faction.",
        20.0,
        66.0,
        22,
        815.0
      );
      return;
    }

    let categories = HubTechCategories();
    let track = NcSpecialTechGetTrackName(faction);
    let unlockedSpecial = NcSpecialTechGetUnlockedTier(faction);
    let focus = visibility >= 2 ? NcHubFactionResearchTarget(faction) : -1;
    let index = 0;
    while index < Min(ArraySize(categories), ArraySize(levels)) {
      let x = 20.0 + Cast<Float>(index) * 166.0;
      let color = index == focus ? UiCyan() : UiBodyColor();
      UiMetric(panel, categories[index], s"T\(levels[index])", x, 57.0, 156.0, color);
      index += 1;
    }
    if StrLen(track) > 0 {
      let tier = unlockedSpecial > 0 ? s"T\(unlockedSpecial)" : "Unresearched";
      UiLabel(
        panel,
        s"SPECIAL TECH   /   \(track)   /   \(tier)",
        20.0,
        145.0,
        20,
        815.0
      );
    }

    let research = "No active research target";
    if visibility < 2 {
      research = "Requires Full intelligence";
    } else if focus >= 0 && focus < index {
      research = s"\(categories[focus])   /   T\(levels[focus] + 1)";
    } else if focus == ArraySize(categories) && StrLen(track) > 0 {
      let next = unlockedSpecial + 1;
      let code = NcSpecialTechGetTrackCode(faction);
      let nextTech = NcSpecialTechGetTierName(code, next);
      research = s"\(track)   /   T\(next) \(nextTech)";
    }
    UiPlate(panel, 20.0, 185.0, 820.0, 77.0, UiSurfaceStyle.Inset);
    UiLabel(panel, "CURRENT RESEARCH", 33.0, 192.0, 18, 0.0, UiAmber());
    UiLabel(panel, research, 33.0, 221.0, 22, 786.0);
  }

  private func RenderOverview(parent: ref<inkCanvas>, faction: Int32) -> Void {
    if this.foundStudioOpen {
      this.RenderFoundingStudio(parent);
      return;
    }
    if this.overviewFaction > 0 {
      this.RenderFactionOverview(parent, this.overviewFaction, faction);
      return;
    }
    if faction <= 0 {
      this.RenderFreelanceOverview(parent);
      return;
    }
    let identity = UiCard(parent, "Organization & Treasury", 0.0, 0.0, 860.0, 241.0);
    let name = NcHubFactionName(faction);
    let nodes = NcHubControlledNodes();
    let isFounder = NcWorldSimIsPlayerFounder();
    let canSecede = NcWorldSimCanSecede();
    let canInject = NcWorldSimCanInjectCapital();
    let player = this.owner.GetPlayerControlledObject();
    let graceDays = NcWorldSimGetFactionGraceDaysRemaining(faction, UiGameSeconds(player));
    let rank = isFounder ? "Founder / Boss" : NcHubRankSummary();
    if graceDays > 0 {
      rank = s"\(rank)   \u{b7}   UNDER THE RADAR: \(graceDays)D LEFT";
    }
    let emblemKey = NcWorldSimGetFactionEmblemKey(faction);
    let textX = 20.0;
    if StrLen(emblemKey) > 0 {
      let badgeColor = this.SwatchRgbaToColor(NcGetFactionColorRgba(faction));
      let crest = new inkImage();
      crest.SetAtlasResource(r"mod\\neon_ascendancy\\ui\\map_icons.inkatlas");
      crest.SetTexturePart(StringToName(emblemKey));
      crest.SetSize(Vector2(44.0, 44.0));
      crest.SetTintColor(badgeColor);
      crest.SetInteractive(false);
      UiPosition(crest, 20.0, 50.0);
      crest.Reparent(identity);
      textX = 74.0;
    }
    let actionLeft = isFounder || canSecede ? 534.0 : 620.0;
    UiTextBox(identity, name, textX, 48.0, actionLeft - textX - 10.0, 28.0, 25, UiCyan());
    UiTextBox(
      identity,
      rank,
      textX,
      77.0,
      actionLeft - textX - 10.0,
      23.0,
      18,
      UiBodyColor()
    );
    if isFounder {
      this
        .Button(
          identity,
          "CUSTOMIZE",
          534.0,
          54.0,
          144.0,
          40.0,
          UiCyan(),
          n"open_customize_studio"
        );
    } else if canSecede {
      this
        .Button(
          identity,
          "SECEDE",
          534.0,
          54.0,
          144.0,
          40.0,
          UiCrimson(),
          n"open_secede_studio"
        );
    }
    let resign = this.resignFaction == faction ? "CONFIRM" : "RESIGN";
    this
      .Button(
        identity,
        resign,
        isFounder || canSecede ? 688.0 : 620.0,
        54.0,
        isFounder || canSecede ? 152.0 : 220.0,
        40.0,
        UiGold(),
        n"leave_faction",
        faction
      );
    UiMetric(
      identity,
      "TREASURY",
      UiMoney(NcSimGetFactionEddies(faction)),
      20.0,
      106.0,
      252.0,
      UiGold()
    );
    UiMetric(identity, "NODES", IntToString(nodes), 282.0, 106.0, 122.0, UiCyan());
    UiMetric(
      identity,
      "INFLUENCE",
      ToString(RoundF(NcSimGetFactionInfluence(faction))),
      414.0,
      106.0,
      134.0
    );
    UiMetric(
      identity,
      "INTEL",
      ToString(RoundF(NcSimGetFactionIntel(faction))),
      558.0,
      106.0,
      122.0
    );
    UiMetric(
      identity,
      "MANPOWER",
      ToString(NcSimGetFactionManpower(faction)),
      690.0,
      106.0,
      150.0
    );

    UiRule(identity, 20.0, 177.0, 820.0);
    if canInject {
      UiLabel(identity, "PAYOUT", 20.0, 198.0, 17, 0.0, UiMutedColor());
      this.RenderPayout(identity, 108.0, 184.0, 322.0);
      this
        .Button(
          identity,
          "INJECT +10K",
          534.0,
          190.0,
          144.0,
          38.0,
          UiGold(),
          n"inject_capital",
          10000
        );
      this
        .Button(
          identity,
          "INJECT +50K",
          688.0,
          190.0,
          152.0,
          38.0,
          UiGold(),
          n"inject_capital",
          50000
        );
    } else {
      UiLabel(identity, "PERSONAL PAYOUT", 20.0, 198.0, 18, 0.0, UiMutedColor());
      this.RenderPayout(identity, 215.0, 184.0, 632.0);
    }

    this.RenderCharacterInformation(parent, 0.0, 255.0, 860.0);
    let ledger = UiCard(parent, "12-Week Ledger", 0.0, 357.0, 860.0, 189.0);
    let deals = UiCard(parent, "Active Deals", 0.0, 560.0, 860.0, 172.0);
    let research = UiCard(parent, "Research & Materiel", 876.0, 0.0, 916.0, 352.0);
    let special = UiCard(parent, "Faction Special Tech", 876.0, 366.0, 916.0, 366.0);
    this.RenderLedger(ledger);
    this.RenderDeals(deals);
    this.RenderResearch(research);
    this.RenderSpecial(special, faction);
  }

  private func RenderCharacterInformation(parent: ref<inkCanvas>, x: Float, y: Float, width: Float) -> Void {
    let card = UiCard(parent, "Character Information", x, y, width, 88.0);
    let player = this.owner.GetPlayerControlledObject();
    if IsDefined(player) {
      let needs = ReadPlayerNeeds(player.GetGame());
      if needs.available {
        UiLabel(
          card,
          "LOW RESERVES SLOW STAMINA RECOVERY",
          width - 380.0,
          10.0,
          18,
          360.0,
          UiMutedColor(),
          true
        );
        NeedsStrip.Build(card, 20.0, 49.0, width - 40.0).Update(needs);
        return;
      }
    }
    UiLabel(card, "Needs unavailable", 20.0, 52.0, 20, 0.0, UiMutedColor());
  }

  private func RenderFreelanceOverview(parent: ref<inkCanvas>) -> Void {
    let affiliation = UiCanvas(parent, 0.0, 0.0, 966.0, 365.0);
    UiPlate(affiliation, 0.0, 0.0, 966.0, 365.0, UiSurfaceStyle.Readout);
    UiSectionTitle(affiliation, "Affiliation", 32.0, 31.0, 900.0, 25);
    UiLabel(affiliation, "FREELANCE", 28.0, 64.0, 72, 898.0, UiCyan());
    let minEnlist = NcHubMinEnlistStanding();
    UiLabel(
      affiliation,
      s"Complete faction contracts to earn Friendly standing (\(minEnlist)+) and enlist, or found your own org anytime.",
      32.0,
      152.0,
      23,
      898.0
    );
    let standingLine = "";
    let shown = 0;
    for fid in NcHubOverviewFactions() {
      let s = NcHubFactionStanding(fid);
      if s != 0 && shown < 3 {
        if shown > 0 {
          standingLine += "   \u{b7}   ";
        }
        standingLine += s"\(NcHubFactionName(fid)): \(this.StandingLabel(fid))";
        shown += 1;
      }
    }
    UiTextBox(
      affiliation,
      shown > 0 ? s"STANDING: \(standingLine)" : "STANDING: Neutral across Night City \u{2014} run contracts to build reputation.",
      32.0,
      216.0,
      898.0,
      26.0,
      19,
      shown > 0 ? UiCyan() : UiMutedColor()
    );
    UiRule(affiliation, 32.0, 250.0, 899.0);
    this
      .Button(
        affiliation,
        "BROWSE FACTIONS",
        32.0,
        272.0,
        306.0,
        54.0,
        UiCyan(),
        n"browse_factions"
      );

    this.RenderFounding(parent);
    this.RenderCharacterInformation(parent, 989.0, 379.0, 803.0);

    let wallet = UiCard(parent, "Personal Payout", 989.0, 0.0, 803.0, 132.0);
    this.RenderPayout(wallet, 20.0, 57.0, 573.0);

    let work = UiCard(parent, "Independent Work", 989.0, 148.0, 803.0, 217.0);
    UiPlate(work, 20.0, 60.0, 763.0, 62.0, UiSurfaceStyle.Inset);
    UiPlate(work, 20.0, 136.0, 763.0, 62.0, UiSurfaceStyle.Inset);
    this
      .Button(
        work,
        "OPEN CONTRACTS",
        548.0,
        68.0,
        235.0,
        42.0,
        UiBodyColor(),
        n"open_hub_tab",
        4
      );
    this
      .Button(work, "NCPD BOUNTIES", 300.0, 68.0, 235.0, 42.0, UiGold(), n"open_bounties");
    UiLabel(work, "Take freelance jobs.", 33.0, 75.0, 24, 255.0);
    this
      .Button(
        work,
        "STOCK MARKET",
        548.0,
        146.0,
        235.0,
        42.0,
        UiBodyColor(),
        n"open_hub_tab",
        3
      );
    UiLabel(work, "Trade on the Night City Stock Exchange.", 33.0, 151.0, 24, 475.0);
  }

  private func RenderFounding(parent: ref<inkCanvas>) -> Void {
    let panel = UiCard(parent, "Found an Organization", 0.0, 379.0, 966.0, 298.0);
    let balance = 0;
    let player = this.owner.GetPlayerControlledObject();
    if IsDefined(player) {
      let transactions = GameInstance.GetTransactionSystem(player.GetGame());
      if IsDefined(transactions) {
        balance = transactions.GetItemQuantity(player, MarketSystem.Money());
      }
    }
    let streetCred = this.PlayerStreetCred(player);
    let chFavor = RoundF(NcWorldSimGetPersonalCityHallFavor());
    let chReq = RoundF(NcWorldSimGetPersonalCityHallMinCharterFavor());
    let gangFee = UiMoney(Cast<Int64>(NcWorldSimGetFoundingFee(false)));
    let corpFee = UiMoney(Cast<Int64>(NcWorldSimGetFoundingFee(true)));
    let wallet = UiMoney(Cast<Int64>(balance));
    UiTextBox(
      panel,
      s"WALLET: \(wallet)   \u{b7}   STREET CRED: \(streetCred)   \u{b7}   CITY HALL FAVOR: \(chFavor)/\(chReq)",
      32.0,
      58.0,
      902.0,
      28.0,
      21,
      UiGold()
    );
    UiLabel(
      panel,
      s"GANG: \(gangFee) + Street Cred > 10 + Live HQ Takeover Op (7-day grace).",
      32.0,
      100.0,
      20,
      902.0,
      UiBodyColor()
    );
    UiLabel(
      panel,
      s"CORP: \(corpFee) + Street Cred > 20 + City Hall Favor >= \(chReq) + Takeover or Buyout + NCSE listing.",
      32.0,
      132.0,
      20,
      902.0,
      UiBodyColor()
    );
    UiLabel(
      panel,
      "Customize name, visual crew style, swatch color, monochrome emblem, doctrine, and special tech.",
      32.0,
      170.0,
      18,
      902.0,
      UiMutedColor()
    );
    this
      .Button(
        panel,
        s"OPEN FOUNDING STUDIO  /  GANG",
        32.0,
        220.0,
        436.0,
        54.0,
        UiCyan(),
        n"open_found_studio",
        0
      );
    this
      .Button(
        panel,
        s"OPEN FOUNDING STUDIO  /  CORP",
        498.0,
        220.0,
        436.0,
        54.0,
        UiGold(),
        n"open_found_studio",
        1
      );
  }

  private func RenderFoundingStudio(parent: ref<inkCanvas>) -> Void {
    let mode = this.foundStudioMode;
    let isCustomize = mode == 2;
    let isSecede = mode == 1;
    let titleLeft = isCustomize ? "Customize Organization Identity" : isSecede ? s"Splinter / Secede (\(NcWorldSimGetPlayerLedBlocName()))" : "Founding Studio  /  Identity & Style";
    let left = UiCard(parent, titleLeft, 0.0, 0.0, 880.0, 732.0);
    let right = UiCard(
      parent,
      isCustomize ? "Preview & Save" : "Doctrine, Tech, HQ & Charter",
      896.0,
      0.0,
      896.0,
      732.0
    );
    this
      .Button(left, "BACK", 740.0, 4.0, 120.0, 35.0, UiBodyColor(), n"close_found_studio");

    let swatches = this.FoundSwatchPalette();
    this.foundSwatchIdx = Clamp(this.foundSwatchIdx, 0, ArraySize(swatches) - 1);
    let swatchRgba = swatches[this.foundSwatchIdx];
    let swatchColor = this.SwatchRgbaToColor(swatchRgba);
    let emblems = this.FoundEmblemKeys();
    let emblemLabels = this.FoundEmblemLabels();
    this.foundEmblemIdx = Clamp(this.foundEmblemIdx, 0, ArraySize(emblems) - 1);

    // Live crest preview + Org Name / Ticker header
    UiRect(
      left,
      20.0,
      54.0,
      84.0,
      84.0,
      HDRColor(swatchColor.Red, swatchColor.Green, swatchColor.Blue, 0.55)
    );
    UiRect(left, 22.0, 56.0, 80.0, 80.0, HDRColor(0.039, 0.051, 0.069, 1.0));
    let previewImg = new inkImage();
    previewImg
      .SetAtlasResource(r"mod\\neon_ascendancy\\ui\\map_icons.inkatlas");
    previewImg.SetTexturePart(StringToName(emblems[this.foundEmblemIdx]));
    previewImg.SetSize(Vector2(68.0, 68.0));
    previewImg.SetTintColor(swatchColor);
    previewImg.SetInteractive(false);
    UiPosition(previewImg, 28.0, 62.0);
    previewImg.Reparent(left);

    let orgLabel = isCustomize ? NcHubFactionName(NcMapGetPlayerFactionId()) : this.foundIsCorp ? s"\(this.FoundPresetName())  [\(this.FoundPresetTicker())]" : this.FoundPresetName();
    UiTextBox(left, orgLabel, 118.0, 56.0, 740.0, 34.0, 28, swatchColor);
    let styleCount = Max(1, NcWorldSimGetVisualStyleCount());
    this.foundStyleIdx = Clamp(this.foundStyleIdx, 0, styleCount - 1);
    let styleName = NcWorldSimGetVisualStyleName(this.foundStyleIdx);
    UiTextBox(
      left,
      s"CREW KIT: \(styleName)   \u{b7}   EMBLEM: \(emblemLabels[this.foundEmblemIdx])",
      118.0,
      96.0,
      740.0,
      26.0,
      19,
      UiBodyColor()
    );

    // Day-1 Binary Type + Preset Name Picker (disabled in Customize mode)
    let curY = 152.0;
    if !isCustomize {
      UiLabel(left, "PATH (DAY-1 BINARY)", 20.0, curY + 8.0, 17, 220.0, UiMutedColor());
      this
        .Button(
          left,
          "INDEPENDENT GANG",
          250.0,
          curY,
          295.0,
          38.0,
          UiCyan(),
          n"found_mode_corp",
          0,
          "",
          !this.foundIsCorp
        );
      this
        .Button(
          left,
          "CORPORATION (NCSE)",
          560.0,
          curY,
          300.0,
          38.0,
          UiGold(),
          n"found_mode_corp",
          1,
          "",
          this.foundIsCorp
        );
      curY += 52.0;
      let prefixes = this.FoundPrefixes(this.foundIsCorp);
      let suffixes = this.FoundSuffixes(this.foundIsCorp);
      this.foundPrefixIdx = Clamp(this.foundPrefixIdx, 0, ArraySize(prefixes) - 1);
      this.foundSuffixIdx = Clamp(this.foundSuffixIdx, 0, ArraySize(suffixes) - 1);
      UiLabel(
        left,
        s"NAME PREFIX  /  \(prefixes[this.foundPrefixIdx])",
        20.0,
        curY + 7.0,
        19,
        360.0
      );
      this
        .Page(
          left,
          n"found_prefix",
          this.foundPrefixIdx,
          ArraySize(prefixes),
          390.0,
          curY,
          UiCyan()
        );
      curY += 46.0;
      UiLabel(
        left,
        s"NAME SUFFIX  /  \(suffixes[this.foundSuffixIdx])",
        20.0,
        curY + 7.0,
        19,
        360.0
      );
      this
        .Page(
          left,
          n"found_suffix",
          this.foundSuffixIdx,
          ArraySize(suffixes),
          390.0,
          curY,
          UiCyan()
        );
      curY += 50.0;
    }

    // Crew Visual Style Picker
    UiLabel(
      left,
      s"CREW VISUAL STYLE  /  \(styleName)",
      20.0,
      curY + 7.0,
      19,
      440.0,
      UiCyan()
    );
    this
      .Page(left, n"found_style", this.foundStyleIdx, styleCount, 480.0, curY, UiCyan());
    curY += 52.0;

    // 18-Color Cyberpunk Swatch Grid (2 rows x 9)
    UiLabel(left, "FACTION COLOR SWATCH", 20.0, curY, 17, 400.0, UiMutedColor());
    curY += 26.0;
    let si = 0;
    while si < ArraySize(swatches) {
      let col = si % 9;
      let row = si / 9;
      let sx = 20.0 + Cast<Float>(col) * 94.0;
      let sy = curY + Cast<Float>(row) * 44.0;
      let sc = this.SwatchRgbaToColor(swatches[si]);
      let active = si == this.foundSwatchIdx;
      this
        .Button(
          left,
          "",
          sx,
          sy,
          84.0,
          36.0,
          active ? UiBodyColor() : sc,
          n"found_swatch",
          si,
          "",
          active
        );
      UiRect(left, sx + 6.0, sy + 6.0, 72.0, 24.0, sc);
      si += 1;
    }
    curY += 98.0;

    // 10 Monochrome Emblem Picker (2 rows x 5, live-tinted by swatch)
    UiLabel(
      left,
      "MONOCHROME EMBLEM (TINTED LIVE BY SWATCH)",
      20.0,
      curY,
      17,
      600.0,
      UiMutedColor()
    );
    curY += 26.0;
    let ei = 0;
    while ei < ArraySize(emblems) {
      let col = ei % 5;
      let row = ei / 5;
      let ex = 20.0 + Cast<Float>(col) * 168.0;
      let ey = curY + Cast<Float>(row) * 58.0;
      let active = ei == this.foundEmblemIdx;
      this
        .Button(
          left,
          "",
          ex,
          ey,
          158.0,
          48.0,
          active ? swatchColor : UiMutedColor(),
          n"found_emblem",
          ei,
          "",
          active
        );
      let icon = new inkImage();
      icon.SetAtlasResource(r"mod\\neon_ascendancy\\ui\\map_icons.inkatlas");
      icon.SetTexturePart(StringToName(emblems[ei]));
      icon.SetSize(Vector2(34.0, 34.0));
      icon.SetTintColor(swatchColor);
      icon.SetInteractive(false);
      UiPosition(icon, ex + 8.0, ey + 7.0);
      icon.Reparent(left);
      UiLabel(
        left,
        emblemLabels[ei],
        ex + 50.0,
        ey + 13.0,
        17,
        102.0,
        active ? swatchColor : UiBodyColor()
      );
      ei += 1;
    }

    // --- Right Card ---
    if isCustomize {
      UiLabel(
        right,
        "Changes apply immediately to map zones, Hub emblems, future garrisons, raid squads, and convoys.",
        24.0,
        64.0,
        21,
        848.0
      );
      this
        .Button(
          right,
          "SAVE IDENTITY CHANGES",
          24.0,
          160.0,
          420.0,
          56.0,
          UiCyan(),
          n"customize_submit"
        );
      return;
    }

    // Doctrine Picker (4 buttons)
    UiLabel(right, "DOCTRINE / STARTING FOCUS", 20.0, 52.0, 17, 400.0, UiMutedColor());
    let docLabels = this.FoundDoctrineLabels();
    let docSums = this.FoundDoctrineSummaries();
    this.foundDoctrineIdx = Clamp(this.foundDoctrineIdx, 0, ArraySize(docLabels) - 1);
    let di = 0;
    while di < ArraySize(docLabels) {
      let col = di % 2;
      let row = di / 2;
      let dx = 20.0 + Cast<Float>(col) * 432.0;
      let dy = 78.0 + Cast<Float>(row) * 48.0;
      let active = di == this.foundDoctrineIdx;
      this
        .Button(
          right,
          docLabels[di],
          dx,
          dy,
          420.0,
          40.0,
          active ? UiGold() : UiCyan(),
          n"found_doctrine",
          di,
          "",
          active
        );
      di += 1;
    }
    UiTextBox(right, docSums[this.foundDoctrineIdx], 20.0, 176.0, 856.0, 26.0, 18, UiGold());

    // Special Tech Track
    let trackCount = NcSpecialTechGetPlayerTrackCount();
    this.specialTrack = Clamp(this.specialTrack, 0, Max(0, trackCount - 1));
    let trackName = NcSpecialTechGetPlayerTrackName(this.specialTrack);
    UiLabel(right, s"SPECIAL TECH  /  \(trackName)", 20.0, 218.0, 19, 520.0, UiCyan());
    this
      .Page(
        right,
        n"special_track",
        this.specialTrack,
        trackCount,
        550.0,
        212.0,
        UiCyan()
      );

    if isSecede {
      UiRule(right, 20.0, 272.0, 856.0);
      UiLabel(
        right,
        s"SECESSION TERMS  /  \(NcWorldSimGetPlayerLedBlocName())",
        20.0,
        292.0,
        20,
        856.0,
        UiCrimson()
      );
      UiLabel(
        right,
        "Your bloc splits off with its non-HQ nodes, reserve manpower, and 15-35% of the parent treasury.",
        20.0,
        328.0,
        19,
        856.0
      );
      UiLabel(
        right,
        "Triggers immediate WAR with your former faction. Third-party AI factions respect a 7-day grace window.",
        20.0,
        362.0,
        19,
        856.0,
        UiMutedColor()
      );
      UiLabel(
        right,
        "New internal sub-blocs emerge organically at 2, 4, and 8 controlled nodes.",
        20.0,
        406.0,
        18,
        856.0,
        UiCyan()
      );
      let secLabel = this.confirmSecede ? "CONFIRM SECESSION (INSTANT WAR)" : "DECLARE SECESSION";
      this
        .Button(right, secLabel, 20.0, 644.0, 856.0, 58.0, UiCrimson(), n"secede_submit");
      return;
    }

    // Starting HQ Target Picker
    UiRule(right, 20.0, 268.0, 856.0);
    let candidates = NcWorldSimGetFoundingCandidateNodes();
    let candCount = ArraySize(candidates);
    UiLabel(
      right,
      "STARTING HQ TARGET (LIVE TAKEOVER OR CORP BUYOUT)",
      20.0,
      282.0,
      17,
      600.0,
      UiMutedColor()
    );
    if candCount > 0 {
      this.foundTargetIdx = Clamp(this.foundTargetIdx, 0, candCount - 1);
      let tNode = candidates[this.foundTargetIdx];
      let tOwner = NcSimGetNodeController(tNode);
      let tOwnerName = tOwner > 0 ? NcHubFactionName(tOwner) : "Unclaimed";
      UiTextBox(
        right,
        s"\(NcMapGetNodeTooltipTitle(tNode))   \u{b7}   HELD BY: \(tOwnerName)",
        20.0,
        312.0,
        550.0,
        28.0,
        20,
        UiCyan()
      );
      this
        .Page(
          right,
          n"found_target",
          this.foundTargetIdx,
          candCount,
          580.0,
          306.0,
          UiCyan()
        );
    } else {
      UiLabel(
        right,
        "No eligible uncontested small/medium nodes available.",
        20.0,
        312.0,
        19,
        856.0,
        UiCrimson()
      );
    }
    if this.foundIsCorp {
      let buyFee = UiMoney(Cast<Int64>(NcWorldSimGetCorpBuyoutFee()));
      this
        .Button(
          right,
          "HOSTILE HQ TAKEOVER",
          20.0,
          358.0,
          420.0,
          40.0,
          UiCrimson(),
          n"found_buyout_toggle",
          0,
          "",
          !this.foundCorpBuyout
        );
      this
        .Button(
          right,
          s"PEACEFUL HQ BUYOUT (+\(buyFee))",
          456.0,
          358.0,
          420.0,
          40.0,
          UiGold(),
          n"found_buyout_toggle",
          1,
          "",
          this.foundCorpBuyout
        );
    }

    // Requirements Checklist
    UiRule(right, 20.0, 416.0, 856.0);
    let player = this.owner.GetPlayerControlledObject();
    let balance = NeonAscendancy_PlayerEddies(player);
    let sc = this.PlayerStreetCred(player);
    let reqSc = NcWorldSimGetFoundingMinStreetCred(this.foundIsCorp);
    let baseFee = Cast<Int64>(NcWorldSimGetFoundingFee(this.foundIsCorp));
    let buyoutExtra = this.foundIsCorp && this.foundCorpBuyout ? Cast<Int64>(NcWorldSimGetCorpBuyoutFee()) : 0l;
    let totalCost = baseFee + buyoutExtra;
    let chFavor = NcWorldSimGetPersonalCityHallFavor();
    let chReq = NcWorldSimGetPersonalCityHallMinCharterFavor();
    let okCash = balance >= totalCost;
    let okSc = sc >= reqSc;
    let okCh = !this.foundIsCorp || chFavor + 0.01 >= chReq;

    UiLabel(
      right,
      "CHARTER & FOUNDING REQUIREMENTS",
      20.0,
      430.0,
      17,
      500.0,
      UiMutedColor()
    );
    UiLabel(
      right,
      s"[\(okCash ? "OK" : "NEED")]  SEED CAPITAL: \(UiMoney(balance)) / \(UiMoney(totalCost))",
      20.0,
      462.0,
      20,
      856.0,
      okCash ? UiCyan() : UiCrimson()
    );
    UiLabel(
      right,
      s"[\(okSc ? "OK" : "NEED")]  STREET CRED: \(sc) / \(reqSc)+",
      20.0,
      494.0,
      20,
      856.0,
      okSc ? UiCyan() : UiCrimson()
    );
    if this.foundIsCorp {
      UiLabel(
        right,
        s"[\(okCh ? "OK" : "NEED")]  CITY HALL FAVOR: \(RoundF(chFavor)) / \(RoundF(chReq))  (NCPD Bounties, Corp jobs, or City Hall Donations)",
        20.0,
        526.0,
        19,
        856.0,
        okCh ? UiCyan() : UiCrimson()
      );
    }
    UiLabel(
      right,
      "7-day Under-the-Radar grace protects your HQ from unprovoked AI dogpiling. Sub-blocs emerge at 2, 4, and 8 nodes.",
      20.0,
      576.0,
      17,
      856.0,
      UiMutedColor()
    );

    let btnLabel = this.foundIsCorp ? this.foundCorpBuyout ? s"INCORPORATE & BUYOUT HQ  /  \(UiMoney(totalCost))" : s"INCORPORATE & LAUNCH TAKEOVER  /  \(UiMoney(totalCost))" : s"FOUND GANG & LAUNCH HQ TAKEOVER  /  \(UiMoney(totalCost))";
    this
      .Button(
        right,
        btnLabel,
        20.0,
        644.0,
        856.0,
        58.0,
        okCash && okSc && okCh ? UiGold() : UiMutedColor(),
        n"found_submit"
      );
  }

  private func RenderPayout(panel: ref<inkCanvas>, x: Float, y: Float, actionX: Float) -> Void {
    let pending = NcSimGetPlayerPendingPayout();
    UiTextBox(panel, UiMoney(pending), x, y, actionX - x - 12.0, 52.0, 37, UiGold());
    if pending > 0l {
      this
        .Button(
          panel,
          "CLAIM PAYOUT",
          actionX,
          y + 6.0,
          208.0,
          42.0,
          UiCyan(),
          n"claim_payout"
        );
    }
  }

  private func RenderLedger(panel: ref<inkCanvas>) -> Void {
    let rows = NcHubLedger();
    if ArraySize(rows) == 0 {
      UiLabel(
        panel,
        "The ledger records its first entry after weekly settlement.",
        20.0,
        65.0,
        22,
        815.0
      );
      return;
    }
    let weeks = ArraySize(rows) / 4;
    let pageSize = 4;
    let pages = Max(1, (weeks + pageSize - 1) / pageSize);
    this.ledgerPage = Clamp(this.ledgerPage, 0, pages - 1);
    let first = this.ledgerPage * pageSize;
    let peak = 1.0;
    let week = 0;
    while week < weeks {
      peak = MaxF(peak, AbsF(StringToFloat(rows[week * 4 + 3])));
      week += 1;
    }
    UiPlate(panel, 12.0, 49.0, 836.0, 27.0, UiSurfaceStyle.Inset);
    UiLabel(panel, "WEEK", 24.0, 51.0, 18, 0.0, UiMutedColor());
    UiLabel(panel, "GROSS  E$", 105.0, 51.0, 18, 149.0, UiMutedColor(), true);
    UiLabel(panel, "UPKEEP / PAYROLL  E$", 265.0, 51.0, 18, 205.0, UiMutedColor(), true);
    UiLabel(panel, "NET  E$", 482.0, 51.0, 18, 180.0, UiMutedColor(), true);
    week = first;
    while week < Min(weeks, first + pageSize) {
      let offset = week * 4;
      let y = 78.0 + Cast<Float>(week - first) * 27.0;
      if week % 2 == 0 {
        UiRect(panel, 12.0, y, 836.0, 27.0, HDRColor(0.103, 0.084, 0.117, 1.0));
      }
      let net = StringToFloat(rows[offset + 3]);
      let color = net < 0.0 ? UiCrimson() : net > 0.0 ? UiCyan() : UiMutedColor();
      UiLabel(panel, rows[offset], 24.0, y + 1.0, 20, 0.0);
      UiLabel(panel, rows[offset + 1], 105.0, y + 1.0, 20, 149.0, UiBodyColor(), true);
      UiLabel(panel, rows[offset + 2], 265.0, y + 1.0, 20, 205.0, UiBodyColor(), true);
      UiLabel(
        panel,
        (net > 0.0 ? "+" : "") + rows[offset + 3],
        482.0,
        y + 1.0,
        20,
        180.0,
        color,
        true
      );
      // All twelve weeks share a zero line and a scale, even across pages.
      let length = 70.0 * AbsF(net) / peak;
      if net != 0.0 {
        UiRect(panel, net < 0.0 ? 759.0 - length : 760.0, y + 10.0, length, 6.0, color);
      }
      UiRect(panel, 759.0, y + 3.0, 1.0, 21.0, UiMutedColor());
      week += 1;
    }
    this
      .Page(panel, n"ledger_page", this.ledgerPage, pages, 574.0, 4.0, UiCyan());
  }

  private func RenderDeals(panel: ref<inkCanvas>) -> Void {
    let ids = NcHubDealIds();
    let count = ArraySize(ids);
    if count == 0 {
      UiLabel(panel, "No active or suspended deals.", 20.0, 65.0, 22, 815.0);
      return;
    }
    let pages = (count + 1) / 2;
    this.dealPage = Clamp(this.dealPage, 0, pages - 1);
    let i = this.dealPage * 2;
    let y = 56.0;
    while i < Min(count, (this.dealPage + 1) * 2) {
      let id = ids[i];
      UiTextBox(panel, NcHubDealDescription(id), 20.0, y + 5.0, 684.0, 31.0, 20);
      if NcHubCanLead() {
        this
          .Button(panel, "CANCEL", 724.0, y, 116.0, 32.0, UiAmber(), n"cancel_deal", id);
      }
      y += 42.0;
      i += 1;
    }
    this.Page(panel, n"deal_page", this.dealPage, pages, 20.0, 132.0, UiCyan());
  }

  private func RenderResearch(panel: ref<inkCanvas>) -> Void {
    let categories = HubTechCategories();
    UiLabel(panel, "CATEGORY", 20.0, 55.0, 18, 0.0, UiMutedColor());
    UiLabel(
      panel,
      "TECH TIER  /  NEXT TIER PROGRESS",
      285.0,
      55.0,
      18,
      0.0,
      UiMutedColor()
    );
    UiLabel(panel, "AVAILABLE STOCK", 663.0, 55.0, 18, 0.0, UiMutedColor());
    let index = 0;
    while index < ArraySize(categories) {
      let data = NcHubResearch(index);
      let y = 84.0 + Cast<Float>(index) * 44.0;
      let tier = Cast<Int32>(data.X);
      let stock = Cast<Int32>(data.W);
      let progress = UiPercent(RoundF(data.Y * 1.0e4));
      let active = data.Z > 0.0;
      let focus = active ? "  \u{b7}  Focus" : "";
      if NcHubCanLead() {
        this
          .Button(
            panel,
            categories[index] + focus,
            20.0,
            y,
            236.0,
            35.0,
            UiCyan(),
            n"research_focus",
            index,
            "",
            active
          );
      } else {
        UiLabel(panel, categories[index] + focus, 20.0, y + 6.0, 20, 240.0);
      }
      UiLabel(panel, s"T\(tier)", 285.0, y + 6.0, 20, 0.0);
      UiProgress(panel, 341.0, y + 15.0, 170.0, data.Y, UiCyan());
      UiLabel(panel, tier >= 5 ? "MAX" : progress, 530.0, y + 6.0, 20, 0.0);
      UiLabel(panel, s"\(stock) units", 663.0, y + 6.0, 20, 0.0);
      index += 1;
    }
    let supply = NcHubSupply();
    UiLabel(panel, s"Node supply   /   \(supply)", 20.0, 311.0, 20, 860.0);
  }

  private func RenderSpecial(panel: ref<inkCanvas>, faction: Int32) -> Void {
    let code = NcSpecialTechGetTrackCode(faction);
    let canLead = NcHubCanLead();
    if StrLen(code) == 0 {
      let count = NcSpecialTechGetPlayerTrackCount();
      if NcHasPlayerOrg() && canLead && count > 0 {
        this.specialTrack = Clamp(this.specialTrack, 0, count - 1);
        let candidate = NcSpecialTechGetPlayerTrackCode(this.specialTrack);
        UiLabel(
          panel,
          "Select your organization\'s special research track.",
          20.0,
          62.0,
          22,
          870.0
        );
        UiLabel(
          panel,
          NcSpecialTechGetPlayerTrackName(this.specialTrack),
          20.0,
          115.0,
          28,
          870.0,
          UiAmber()
        );
        UiLabel(panel, NcSpecialTechGetTierDesc(candidate, 1), 20.0, 160.0, 22, 870.0);
        this
          .Page(
            panel,
            n"special_track",
            this.specialTrack,
            count,
            20.0,
            261.0,
            UiAmber()
          );
        this
          .Button(
            panel,
            "ASSIGN TRACK",
            665.0,
            253.0,
            228.0,
            44.0,
            UiAmber(),
            n"special_assign",
            faction,
            candidate
          );
      } else {
        UiLabel(
          panel,
          "No special track is available to this faction.",
          20.0,
          62.0,
          22,
          870.0
        );
      }
      return;
    }
    let unlocked = NcSpecialTechGetUnlockedTier(faction);
    let funded = NcSpecialTechGetFundedTier(faction);
    let track = NcSpecialTechGetTrackName(faction);
    let focused = NcSpecialTechIsFocused(faction);
    UiLabel(
      panel,
      s"\(track)   /   \(unlocked) of 3 tiers unlocked",
      20.0,
      57.0,
      24,
      870.0,
      UiAmber()
    );
    let tier = 1;
    while tier <= 3 {
      let name = NcSpecialTechGetTierName(code, tier);
      let status = tier <= unlocked ? "UNLOCKED" : tier == funded ? "FUNDED" : "LOCKED";
      UiLabel(
        panel,
        s"T\(tier)   \(name)   \u{b7}   \(status)",
        20.0,
        102.0 + Cast<Float>(tier - 1) * 28.0,
        20,
        870.0
      );
      tier += 1;
    }
    if unlocked >= 3 {
      return;
    }
    let next = unlocked + 1;
    let research = NcSpecialTechGetTierResearchCost(code, next);
    let cost = UiMoney(NcSpecialTechGetTierEddiesCost(code, next));
    let prereqs = NcSpecialTechGetTierPrereqSummary(code, next);
    UiLabel(panel, NcSpecialTechGetTierDesc(code, next), 20.0, 192.0, 20, 870.0);
    UiLabel(panel, s"Requirements   /   \(prereqs)", 20.0, 242.0, 20, 870.0);
    let progress = NcSpecialTechGetProgress(faction);
    UiLabel(
      panel,
      s"\(RoundF(progress)) / \(RoundF(research)) research   \u{b7}   \(cost) funding",
      20.0,
      283.0,
      20,
      870.0,
      UiAmber()
    );
    if research > 0.0 {
      UiProgress(panel, 20.0, 321.0, 596.0, progress / research, UiAmber());
    }
    if canLead {
      if funded != next {
        this
          .Button(
            panel,
            "FUND NEXT TIER",
            665.0,
            315.0,
            228.0,
            36.0,
            UiAmber(),
            n"special_fund",
            faction
          );
      } else if !focused {
        this
          .Button(
            panel,
            "FOCUS RESEARCH",
            665.0,
            315.0,
            228.0,
            36.0,
            UiAmber(),
            n"special_focus",
            faction
          );
      } else {
        UiLabel(panel, "RESEARCH FOCUS ACTIVE", 665.0, 320.0, 18, 228.0, UiAmber());
      }
    }
  }

  private func ClaimPayout() -> String {
    let player = this.owner.GetPlayerControlledObject();
    if !IsDefined(player) {
      return "Player wallet unavailable.";
    }
    let transactions = GameInstance.GetTransactionSystem(player.GetGame());
    if !IsDefined(transactions) {
      return "Player wallet unavailable.";
    }
    let amount = NcSimDrainPlayerPendingPayout();
    if amount <= 0l {
      return "No payout available.";
    }
    let remaining = amount;
    while remaining > 0l {
      let chunk = remaining > 2147483647l ? 2147483647 : Cast<Int32>(remaining);
      transactions.GiveItem(player, MarketSystem.Money(), chunk);
      remaining -= Cast<Int64>(chunk);
    }
    let paid = UiMoney(amount);
    return s"Claimed \(paid).";
  }

  // Politics tab: faction politics on the left, City Hall (readable while freelance) on the right.
  private func RenderPolitics(parent: ref<inkCanvas>) -> Void {
    if this.cityPolicyPickerOpen {
      this.RenderCityPolicyPicker(parent);
      return;
    }
    if NcMapGetPlayerFactionId() <= 0 {
      this
        .RenderFactionAccess(
          parent,
          0.0,
          0.0,
          880.0,
          "Internal blocs, faction policies, and diplomacy require faction membership. City Hall stays readable while freelance."
        );
    } else {
      this
        .RenderBlocs(UiCard(parent, "Internal Blocs", 0.0, 0.0, 880.0, 236.0));
      this
        .RenderPolicies(UiCard(parent, "Faction Policies", 0.0, 250.0, 880.0, 236.0));
      this
        .RenderDiplomacy(UiCard(parent, "Diplomacy", 0.0, 500.0, 880.0, 232.0));
    }
    this
      .RenderMayorOffice(UiCard(parent, "Mayor & Office", 896.0, 0.0, 896.0, 212.0));
    this
      .RenderElection(UiCard(parent, "Next Election", 896.0, 226.0, 896.0, 300.0));
    this.RenderActiveCityPolicies(parent, 896.0, 540.0);
  }

  private func RenderFactionAccess(parent: ref<inkCanvas>, x: Float, y: Float, width: Float, detail: String) -> Void {
    let access = UiCard(parent, "Faction Access", x, y, width, 215.0);
    UiLabel(access, detail, 20.0, 63.0, 25, width - 40.0);
    this
      .Button(
        access,
        "BROWSE FACTIONS",
        20.0,
        139.0,
        275.0,
        48.0,
        UiCyan(),
        n"browse_factions"
      );
  }

  private func RenderBlocs(panel: ref<inkCanvas>) -> Void {
    let civil = NcHubCivilWar();
    let ids = NcHubBlocIds();
    if StrLen(civil) > 0 {
      UiLabel(panel, civil, 20.0, 55.0, 20, 830.0, UiCrimson());
    }
    let count = ArraySize(ids);
    if count == 0 {
      UiLabel(panel, "No internal blocs to display.", 20.0, 85.0, 22, 830.0);
      return;
    }
    let pages = (count + 1) / 2;
    this.blocPage = Clamp(this.blocPage, 0, pages - 1);
    let i = this.blocPage * 2;
    let y = 88.0;
    while i < Min(count, (this.blocPage + 1) * 2) {
      let id = ids[i];
      let satisfaction = NcHubBlocSatisfaction(id);
      let blocStanding = NcHubBlocStanding(id);
      let signedStanding = blocStanding > 0 ? s"+\(blocStanding)" : IntToString(blocStanding);
      UiTextBox(
        panel,
        s"\(NcHubBlocDescription(id))   /   Standing: \(signedStanding)",
        20.0,
        y,
        840.0,
        26.0,
        20
      );
      UiProgress(panel, 20.0, y + 27.0, 720.0, satisfaction / 100.0, UiCyan());
      UiLabel(panel, s"\(RoundF(satisfaction))%", 769.0, y + 18.0, 18, 0.0);
      y += 49.0;
      i += 1;
    }
    this.Page(panel, n"bloc_page", this.blocPage, pages, 20.0, 188.0, UiCyan());
  }

  private func RenderPolicies(panel: ref<inkCanvas>) -> Void {
    let options = NcHubPolicies();
    let count = ArraySize(options) / 4;
    if count == 0 {
      UiLabel(panel, "No faction policy options available.", 20.0, 67.0, 22, 840.0);
      return;
    }
    let pageSize = 3;
    let pages = (count + pageSize - 1) / pageSize;
    this.policyPage = Clamp(this.policyPage, 0, pages - 1);
    let i = this.policyPage * pageSize;
    let y = 54.0;
    while i < Min(count, (this.policyPage + 1) * pageSize) {
      let offset = i * 4;
      let slot = StrUpper(options[offset + 1]);
      let name = options[offset + 2];
      let action = options[offset + 3];
      UiTextBox(panel, s"\(slot)   /   \(name)", 20.0, y + 6.0, 616.0, 30.0, 19);
      if Equals(action, "ACTIVE") {
        UiLabel(panel, action, 698.0, y + 6.0, 20, 0.0, UiCyan());
      } else if NcHubCanLead() {
        this
          .Button(
            panel,
            action,
            653.0,
            y,
            205.0,
            36.0,
            UiCyan(),
            n"adopt_policy",
            0,
            options[offset]
          );
      }
      y += 44.0;
      i += 1;
    }
    this
      .Page(panel, n"policy_page", this.policyPage, pages, 20.0, 188.0, UiCyan());
  }

  private func RenderMayorOffice(panel: ref<inkCanvas>) -> Void {
    let office = NcHubCityOffice();
    if ArraySize(office) < 6 {
      UiLabel(panel, "City Hall records are unavailable.", 20.0, 65.0, 22, 856.0);
      return;
    }
    let vacant = Equals(office[0], "VACANT");
    let player = this.owner.GetPlayerControlledObject();
    let chFavor = RoundF(NcWorldSimGetPersonalCityHallFavor());
    let chReq = RoundF(NcWorldSimGetPersonalCityHallMinCharterFavor());
    let remToday = RoundF(NcWorldSimGetPersonalLobbyRemainingToday(UiGameSeconds(player)));
    this
      .Button(
        panel,
        s"PERSONAL DONATION  /  E$ 10K (+\(remToday) LEFT)",
        486.0,
        4.0,
        390.0,
        35.0,
        remToday > 0 ? UiGold() : UiMutedColor(),
        n"personal_lobby"
      );
    UiMetric(panel, "MAYOR", office[0], 20.0, 54.0, 420.0, vacant ? UiCrimson() : UiGold());
    UiMetric(panel, "DEPUTY  /  LINE OF SUCCESSION", office[2], 456.0, 54.0, 420.0);
    UiTextBox(
      panel,
      s"PARTY  \(office[1])   \u{b7}   CLAIM  \(office[5])   \u{b7}   V\'S CHARTER FAVOR  \(chFavor)/\(chReq)",
      20.0,
      128.0,
      856.0,
      24.0,
      18
    );
    UiTextBox(panel, office[4], 20.0, 154.0, 856.0, 22.0, 16, UiMutedColor());
    UiTextBox(panel, s"TOP BACKERS  \(office[3])", 20.0, 178.0, 856.0, 22.0, 16);
  }

  private func RenderElection(panel: ref<inkCanvas>) -> Void {
    let election = NcHubCityElection();
    if ArraySize(election) < 11 {
      UiLabel(panel, "Election data is unavailable.", 20.0, 65.0, 22, 856.0);
      return;
    }
    UiLabel(
      panel,
      s"\(election[0])   /   \(election[1])",
      300.0,
      9.0,
      20,
      576.0,
      UiGold(),
      true
    );
    let shares = NcHubCityShares();
    let support: array<Float> = [shares.X, shares.Y, shares.Z];
    let lead = NcHubCanLead();
    let endorsed = NcHubCityPlayerEndorsement();
    let canMobilize = lead && NcHubCityCanMobilize();
    let cashCost = NcHubLobbyCost(false);
    let influenceCost = NcHubLobbyCost(true);
    let i = 0;
    while i < 3 {
      let y = 52.0 + Cast<Float>(i) * 72.0;
      let name = election[2 + i * 3];
      let party = election[3 + i * 3];
      let backers = election[4 + i * 3];
      let rowWidth = lead ? 440.0 : 856.0;
      UiTextBox(panel, s"\(name)   /   \(party)", 20.0, y, rowWidth, 28.0, 21);
      UiProgress(panel, 20.0, y + 36.0, rowWidth - 90.0, support[i], UiGold());
      UiLabel(
        panel,
        UiPercent(RoundF(support[i] * 1.0e4)),
        rowWidth - 54.0,
        y + 26.0,
        18,
        0.0
      );
      UiTextBox(panel, backers, 20.0, y + 44.0, rowWidth, 24.0, 16, UiMutedColor());
      if lead {
        this
          .Button(
            panel,
            endorsed == i ? "ENDORSED" : "ENDORSE",
            480.0,
            y,
            192.0,
            32.0,
            UiCyan(),
            n"city_endorse",
            i,
            "",
            endorsed == i
          );
        this
          .Button(
            panel,
            s"FUND  /  E$ \(cashCost)",
            684.0,
            y,
            192.0,
            32.0,
            UiGold(),
            n"lobby_eddies",
            i
          );
        this
          .Button(
            panel,
            s"FUND  /  \(influenceCost) PI",
            480.0,
            y + 36.0,
            192.0,
            32.0,
            UiGold(),
            n"lobby_influence",
            i
          );
        if canMobilize {
          this
            .Button(
              panel,
              "MOBILIZE",
              684.0,
              y + 36.0,
              192.0,
              32.0,
              UiGold(),
              n"city_mobilize",
              i
            );
        }
      }
      i += 1;
    }
    UiTextBox(
      panel,
      lead ? "Smear a rival from Espionage: Leak Scandal hits 1.5x in campaign season, but costs your own party 15 points if discovered." : "Faction leaders can endorse, fund, and mobilize voters for a candidate.",
      20.0,
      268.0,
      856.0,
      24.0,
      16,
      UiMutedColor()
    );
  }

  private func RenderActiveCityPolicies(parent: ref<inkCanvas>, x: Float, y: Float) -> Void {
    let active = NcHubCityActivePolicies();
    let count = ArraySize(active) / 5;
    let panel = UiCard(parent, s"Active City Policies   \(count) / 3", x, y, 896.0, 192.0);
    let lead = NcHubCanLead();
    if lead {
      this
        .Button(
          panel,
          "LOBBY CITY POLICY",
          616.0,
          4.0,
          260.0,
          35.0,
          UiGold(),
          n"city_policy_picker"
        );
    }
    if count == 0 {
      UiLabel(
        panel,
        "No city policies are in force.",
        20.0,
        60.0,
        20,
        856.0,
        UiMutedColor()
      );
      return;
    }
    let rowWidth = lead ? 716.0 : 856.0;
    let i = 0;
    while i < Min(count, 3) {
      let offset = i * 5;
      let rowY = 50.0 + Cast<Float>(i) * 46.0;
      UiTextBox(
        panel,
        s"\(active[offset + 1])   /   \(active[offset + 2])   /   \(active[offset + 3])",
        20.0,
        rowY,
        rowWidth,
        24.0,
        19
      );
      UiTextBox(
        panel,
        active[offset + 4],
        20.0,
        rowY + 23.0,
        rowWidth,
        20.0,
        15,
        UiMutedColor()
      );
      if lead {
        this
          .Button(
            panel,
            "REPEAL",
            746.0,
            rowY + 4.0,
            130.0,
            34.0,
            UiCrimson(),
            n"city_policy_repeal",
            0,
            active[offset]
          );
      }
      i += 1;
    }
  }

  private func RenderCityPolicyPicker(parent: ref<inkCanvas>) -> Void {
    let panel = UiCard(parent, "Lobby City Policy", 0.0, 0.0, 1792.0, 732.0);
    this
      .Button(panel, "BACK", 1622.0, 4.0, 150.0, 35.0, UiCyan(), n"city_policy_picker");
    let catalogue = NcHubCityPolicyCatalogue();
    let fields = 7;
    let count = ArraySize(catalogue) / fields;
    if count == 0 {
      UiLabel(panel, "No city policies are available.", 20.0, 65.0, 22, 1750.0);
      return;
    }
    let pageSize = 5;
    let pages = (count + pageSize - 1) / pageSize;
    this.cityPolicyPage = Clamp(this.cityPolicyPage, 0, pages - 1);
    let lead = NcHubCanLead();
    let i = this.cityPolicyPage * pageSize;
    let y = 56.0;
    while i < Min(count, (this.cityPolicyPage + 1) * pageSize) {
      let offset = i * fields;
      let status = catalogue[offset + 6];
      UiTextBox(
        panel,
        s"\(catalogue[offset + 1])   /   \(StrUpper(catalogue[offset + 2]))",
        20.0,
        y,
        1480.0,
        28.0,
        22,
        UiCyan()
      );
      UiTextBox(
        panel,
        s"\(catalogue[offset + 4])   /   Favored by \(catalogue[offset + 3])",
        20.0,
        y + 30.0,
        1480.0,
        24.0,
        18,
        UiMutedColor()
      );
      UiTextBox(
        panel,
        catalogue[offset + 5],
        20.0,
        y + 56.0,
        1480.0,
        50.0,
        18,
        UiBodyColor(),
        true
      );
      if StrLen(status) == 0 && lead {
        this
          .Button(
            panel,
            "LOBBY",
            1530.0,
            y + 20.0,
            242.0,
            40.0,
            UiGold(),
            n"city_policy_enact",
            0,
            catalogue[offset]
          );
      } else {
        UiLabel(
          panel,
          StrLen(status) > 0 ? status : "LEADERS ONLY",
          1530.0,
          y + 28.0,
          20,
          242.0,
          Equals(status, "ACTIVE") ? UiCyan() : UiMutedColor(),
          true
        );
      }
      y += 122.0;
      i += 1;
    }
    this
      .Page(
        panel,
        n"city_policy_page",
        this.cityPolicyPage,
        pages,
        20.0,
        686.0,
        UiCyan()
      );
  }

  private func RenderDiplomacy(panel: ref<inkCanvas>) -> Void {
    let ids = NcHubRivalFactions();
    if NcMapGetPlayerFactionId() <= 0 || ArraySize(ids) == 0 {
      UiLabel(
        panel,
        "Join or found a faction to view its relations.",
        20.0,
        65.0,
        22,
        850.0
      );
      return;
    }
    let count = ArraySize(ids);
    let pageSize = 3;
    let pages = (count + pageSize - 1) / pageSize;
    this.diplomacyPage = Clamp(this.diplomacyPage, 0, pages - 1);
    let i = this.diplomacyPage * pageSize;
    let end = Min(count, i + pageSize);
    let selected = ArrayFindFirst(ids, this.diplomacyFaction);
    if selected < i || selected >= end {
      this.diplomacyFaction = ids[i];
    }
    let y = 57.0;
    while i < end {
      let id = ids[i];
      let status = NcHubRelation(id);
      this
        .Button(
          panel,
          NcHubFactionName(id),
          20.0,
          y,
          856.0,
          35.0,
          UiCyan(),
          n"diplomacy_faction",
          id,
          "",
          id == this.diplomacyFaction,
          UiControlStyle.Row
        );
      UiLabel(
        panel,
        status,
        480.0,
        y + 5.0,
        20,
        382.0,
        Equals(status, "AT WAR") ? UiCrimson() : UiBodyColor(),
        true
      );
      y += 42.0;
      i += 1;
    }
    this
      .Page(panel, n"diplomacy_page", this.diplomacyPage, pages, 20.0, 186.0, UiCyan());
    let target = this.diplomacyFaction;
    let targetName = NcHubFactionName(target);
    UiLabel(panel, targetName, 600.0, 7.0, 19, 260.0, UiCyan(), true);
    if !NcHubCanLead() {
      return;
    }
    let status = NcHubRelation(target);
    let atWar = Equals(status, "AT WAR");
    let allied = Equals(status, "ALLIED");
    let friendly = Equals(status, "FRIENDLY");
    let pact = Equals(status, "NON-AGGRESSION PACT") || allied && NcHubHasPact(target);
    if atWar {
      this
        .Button(
          panel,
          "PROPOSE PEACE",
          661.0,
          185.0,
          200.0,
          40.0,
          UiCyan(),
          n"propose_peace",
          target
        );
      return;
    }
    if allied {
      if pact {
        this
          .Button(
            panel,
            "BREAK PACT",
            661.0,
            185.0,
            200.0,
            40.0,
            UiCrimson(),
            n"break_pact",
            target
          );
      } else {
        this
          .Button(
            panel,
            "DECLARE WAR",
            661.0,
            185.0,
            200.0,
            40.0,
            UiCrimson(),
            n"declare_war",
            target
          );
      }
      return;
    }
    if pact {
      this
        .Button(
          panel,
          "PROPOSE ALLIANCE",
          308.0,
          185.0,
          273.0,
          40.0,
          UiCyan(),
          n"propose_alliance",
          target
        );
      this
        .Button(
          panel,
          "BREAK PACT",
          588.0,
          185.0,
          273.0,
          40.0,
          UiCrimson(),
          n"break_pact",
          target
        );
      return;
    }
    if friendly {
      this
        .Button(
          panel,
          "PROPOSE PACT",
          308.0,
          185.0,
          180.0,
          40.0,
          UiCyan(),
          n"propose_pact",
          target
        );
      this
        .Button(
          panel,
          "PROPOSE ALLIANCE",
          494.0,
          185.0,
          180.0,
          40.0,
          UiCyan(),
          n"propose_alliance",
          target
        );
      this
        .Button(
          panel,
          "DECLARE WAR",
          680.0,
          185.0,
          180.0,
          40.0,
          UiCrimson(),
          n"declare_war",
          target
        );
      return;
    }
    this
      .Button(
        panel,
        "PROPOSE PACT",
        308.0,
        185.0,
        273.0,
        40.0,
        UiCyan(),
        n"propose_pact",
        target
      );
    this
      .Button(
        panel,
        "DECLARE WAR",
        588.0,
        185.0,
        273.0,
        40.0,
        UiCrimson(),
        n"declare_war",
        target
      );
  }

  private func RenderEspionage(parent: ref<inkCanvas>, faction: Int32) -> Void {
    if faction <= 0 {
      this
        .RenderFactionAccess(
          parent,
          0.0,
          0.0,
          960.0,
          "A faction\'s intelligence network gives you access to wiretaps, counterintelligence, and covert operations."
        );
      return;
    }
    let network = UiCard(parent, "Spy Network", 0.0, 0.0, 810.0, 215.0);
    let taps = UiCard(parent, "Wiretaps & Counter-Intel", 0.0, 229.0, 810.0, 503.0);
    let queue = UiCard(parent, "Active Operations", 826.0, 0.0, 966.0, 288.0);
    let launch = UiCard(parent, "Launch Covert Operation", 826.0, 302.0, 966.0, 430.0);
    let rivals = NcHubRivalFactions();
    if ArraySize(rivals) == 0 {
      UiLabel(
        network,
        "No rival factions are available for intelligence operations.",
        20.0,
        65.0,
        22,
        760.0
      );
      return;
    }
    if !ArrayContains(rivals, this.spyFaction) {
      this.spyFaction = rivals[0];
    }
    let index = ArrayFindFirst(rivals, this.spyFaction);
    let target = NcHubFactionName(this.spyFaction);
    let intel = RoundF(NcSimGetFactionIntel(faction));
    let tiers: array<String> = ["No access", "Operational", "Full"];
    let visibility = tiers[Clamp(NcHubVisibility(this.spyFaction), 0, 2)];
    let penetration = NcHubPenetration(this.spyFaction);
    UiLabel(network, s"\(target)   /   \(visibility)", 20.0, 58.0, 27, 760.0);
    this
      .Page(network, n"spy_faction", index, ArraySize(rivals), 20.0, 105.0, UiAmber());
    UiMetric(
      network,
      "PENETRATION",
      s"\(RoundF(penetration))%",
      326.0,
      104.0,
      206.0,
      UiCyan()
    );
    UiMetric(network, "INTEL AVAILABLE", ToString(intel), 546.0, 104.0, 244.0);
    UiProgress(network, 20.0, 188.0, 770.0, penetration / 100.0, UiAmber());
    this.RenderWiretaps(taps);
    this.RenderActiveOps(queue);
    this.RenderOpForm(launch);
  }

  private func RenderWiretaps(panel: ref<inkCanvas>) -> Void {
    let ids = NcHubWiretapIds();
    let count = ArraySize(ids);
    if count == 0 {
      UiLabel(
        panel,
        "No active outgoing or detected hostile wiretaps.",
        20.0,
        64.0,
        22,
        760.0
      );
      return;
    }
    let pageSize = 6;
    let pages = (count + pageSize - 1) / pageSize;
    this.tapPage = Clamp(this.tapPage, 0, pages - 1);
    let i = this.tapPage * pageSize;
    let y = 56.0;
    while i < Min(count, (this.tapPage + 1) * pageSize) {
      let tap = ids[i];
      UiPlate(panel, 20.0, y, 770.0, 57.0, UiSurfaceStyle.Inset);
      UiTextBox(
        panel,
        NcHubWiretapDescription(Abs(tap)),
        32.0,
        y + 2.0,
        tap < 0 ? 610.0 : 745.0,
        53.0,
        20,
        tap < 0 ? UiCrimson() : UiBodyColor(),
        true
      );
      if tap < 0 {
        this
          .Button(
            panel,
            "PURGE",
            651.0,
            y + 9.0,
            128.0,
            34.0,
            UiCrimson(),
            n"purge_tap",
            -tap
          );
      }
      y += 65.0;
      i += 1;
    }
    this.Page(panel, n"tap_page", this.tapPage, pages, 20.0, 455.0, UiAmber());
  }

  private func RenderActiveOps(panel: ref<inkCanvas>) -> Void {
    let ops = NcHubActiveOps();
    let count = ArraySize(ops);
    if count == 0 {
      UiLabel(panel, "No active operations.", 20.0, 65.0, 22, 910.0);
      return;
    }
    let pageSize = 3;
    let pages = (count + pageSize - 1) / pageSize;
    this.opsPage = Clamp(this.opsPage, 0, pages - 1);
    let i = this.opsPage * pageSize;
    let y = 57.0;
    while i < Min(count, (this.opsPage + 1) * pageSize) {
      UiPlate(panel, 20.0, y, 925.0, 54.0, UiSurfaceStyle.Inset);
      UiTextBox(panel, ops[i], 32.0, y + 1.0, 900.0, 53.0, 20, UiBodyColor(), true);
      y += 60.0;
      i += 1;
    }
    this.Page(panel, n"ops_page", this.opsPage, pages, 20.0, 240.0, UiAmber());
  }

  private func RenderOpForm(panel: ref<inkCanvas>) -> Void {
    let ids = NcHubTargetNodes(this.spyFaction);
    let count = ArraySize(ids);
    if count == 0 {
      this.opNode = 0;
      UiLabel(panel, "This faction controls no target nodes.", 20.0, 65.0, 22, 920.0);
      return;
    }
    if !ArrayContains(ids, this.opNode) {
      this.opNode = ids[0];
    }
    let index = ArrayFindFirst(ids, this.opNode);
    let node = NcMapGetNodeTooltipTitle(this.opNode);
    UiLabel(panel, "TARGET NODE", 20.0, 56.0, 18, 0.0, UiAmber());
    UiTextBox(panel, node, 20.0, 78.0, 626.0, 59.0, 22, UiBodyColor(), true);
    this.Page(panel, n"op_node", index, count, 665.0, 73.0, UiAmber());

    // Kind indexes match HubCovertRequestLocked in Main.cpp; RECON and INFORMANT work on any node.
    let kinds: array<String> = [
      "WIRETAP",
      "SABOTAGE",
      "INTEL THEFT",
      "FOMENT UNREST",
      "ASSASSINATION",
      "RECON",
      "INFORMANT"
    ];
    let i = 0;
    while i < ArraySize(kinds) {
      this
        .Button(
          panel,
          kinds[i],
          20.0 + Cast<Float>(i % 4) * 232.0,
          144.0 + Cast<Float>(i / 4) * 44.0,
          220.0,
          38.0,
          UiBodyColor(),
          n"op_kind",
          i,
          "",
          i == this.opKind
        );
      i += 1;
    }
    UiLabel(panel, "CONTRACTOR", 20.0, 234.0, 18, 0.0, UiAmber());
    // SELF (V): V runs the op in Night City for intel only; the runner gets the waypoint.
    let contractors: array<String> = ["STREET", "PRO", "LEGEND", "SELF (V)"];
    i = 0;
    while i < ArraySize(contractors) {
      this
        .Button(
          panel,
          contractors[i],
          20.0 + Cast<Float>(i) * 232.0,
          258.0,
          220.0,
          38.0,
          UiBodyColor(),
          n"op_tier",
          i,
          "",
          i == this.opTier
        );
      i += 1;
    }
    let wiretapEligible = this.opKind != 0 || (NcMapGetNodeFlags(this.opNode) & 4u) != 0u;
    let preview = wiretapEligible ? NcHubOpPreview(this.opNode, this.opKind, this.opTier) : "Wiretaps require a meeting spot or espionage node.";
    UiPlate(panel, 20.0, 306.0, 924.0, 110.0, UiSurfaceStyle.Inset);
    UiTextBox(
      panel,
      preview,
      36.0,
      318.0,
      wiretapEligible ? 595.0 : 888.0,
      87.0,
      22,
      wiretapEligible ? UiBodyColor() : UiAmber(),
      true
    );
    if wiretapEligible {
      this
        .Button(
          panel,
          "LAUNCH OPERATION",
          657.0,
          337.0,
          270.0,
          47.0,
          UiAmber(),
          n"launch_op"
        );
    }
  }

  private func Page(
    parent: ref<inkCanvas>,
    action: CName,
    page: Int32,
    pages: Int32,
    x: Float,
    y: Float,
    accent: HDRColor
  ) -> Void {
    if pages <= 1 {
      return;
    }
    if page > 0 {
      this
        .Button(parent, "PREV", x, y, 88.0, 34.0, accent, action, page - 1, "prev");
    }
    UiLabel(parent, s"\(page + 1) / \(pages)", x + 104.0, y + 4.0, 20, 0.0);
    if page + 1 < pages {
      this
        .Button(
          parent,
          "NEXT",
          x + 178.0,
          y,
          88.0,
          34.0,
          accent,
          action,
          page + 1,
          "next"
        );
    }
  }

  private func MarketPageSize() -> Int32 {
    return 7;
  }

  private func MarketFilterMatches(kind: String) -> Bool {
    switch this.marketFilter {
      case 1:
        return Equals(kind, "megacorp");
      case 2:
        return Equals(kind, "gang_front");
      case 3:
        return Equals(kind, "secondary_city") || Equals(kind, "external_global");
    }
    return true;
  }

  private func RenderMarket(parent: ref<inkCanvas>) -> Void {
    let market = UiCard(parent, "Night City Stock Exchange", 0.0, 0.0, 1024.0, 732.0);
    let news = UiCard(parent, "N54 Wire", 1040.0, 0.0, 752.0, 732.0);
    let player = this.owner.GetPlayerControlledObject();
    // Pay any queued NCMX settlement first so the wallet below is current.
    if IsDefined(player) {
      NeonAscendancy_SettleMarketCash(player.GetGame());
    }
    let seconds = UiGameSeconds(player);
    let hour = seconds / 3600 % 24;
    let minute = seconds / 60 % 60;
    let time = s"\(hour < 10 ? "0" : "")\(hour):\(minute < 10 ? "0" : "")\(minute)";
    let session = NcHubMarketSession(seconds);
    switch session {
      case "regular_open":
        session = "OPEN";
        break;
      case "pre_market":
        session = "PRE-MARKET";
        break;
      case "after_hours":
        session = "AFTER HOURS";
        break;
      default:
        session = "CLOSED";
    }
    let value = UiQuote(NcMarketGetPlayerPortfolioValue());
    let cash = UiMoney(NeonAscendancy_PlayerEddies(player));
    let escrow = NcHubMarketEscrow();
    UiMetric(
      market,
      s"\(session)   /   MON\u{2013}FRI 09:30\u{2013}16:00",
      time,
      20.0,
      53.0,
      394.0,
      UiCyan()
    );
    UiMetric(market, "PORTFOLIO", value, 428.0, 53.0, 291.0, UiGold());
    UiMetric(
      market,
      escrow > 0l ? s"WALLET   +\(UiMoney(escrow)) ESCROW" : "WALLET",
      cash,
      733.0,
      53.0,
      271.0,
      UiGold()
    );
    let filters: array<String> = ["ALL", "MEGACORPS", "GANG FRONTS", "EXTERNAL"];
    let i = 0;
    while i < ArraySize(filters) {
      this
        .Button(
          market,
          filters[i],
          20.0 + Cast<Float>(i) * 192.0,
          130.0,
          180.0,
          36.0,
          UiCyan(),
          n"market_filter",
          i,
          "",
          this.marketFilter == i
        );
      i += 1;
    }
    let tickers: array<Int32>;
    let total = NcMarketGetTickerCount();
    i = 0;
    while i < total {
      if this.MarketFilterMatches(NcHubTickerKind(i)) {
        ArrayPush(tickers, i);
      }
      i += 1;
    }
    let pageSize = this.MarketPageSize();
    let size = ArraySize(tickers);
    let pages = Max(1, (size + pageSize - 1) / pageSize);
    this.marketPage = Clamp(this.marketPage, 0, pages - 1);
    i = this.marketPage * pageSize;
    let finish = Min(i + pageSize, size);
    let selected = i;
    while selected
      < finish
      && NotEquals(this.marketSymbol, NcMarketGetTickerSymbol(tickers[selected])) {
      selected += 1;
    }
    if selected == finish {
      this.marketSymbol = (i < finish ? NcMarketGetTickerSymbol(tickers[i]) : "");
    }
    UiPlate(market, 20.0, 173.0, 984.0, 27.0, UiSurfaceStyle.Inset);
    UiLabel(market, "SYMBOL", 36.0, 176.0, 18, 0.0, UiMutedColor());
    UiLabel(market, "COMPANY", 139.0, 176.0, 18, 0.0, UiMutedColor());
    UiLabel(market, "PRICE", 631.0, 176.0, 18, 146.0, UiMutedColor(), true);
    UiLabel(market, "DAY %", 785.0, 176.0, 18, 91.0, UiMutedColor(), true);
    UiLabel(market, "POSITION", 890.0, 176.0, 18, 103.0, UiMutedColor(), true);
    if size == 0 {
      UiLabel(market, "No tickers in this category.", 24.0, 220.0, 22, 0.0);
    }
    let y = 204.0;
    while i < finish {
      let symbol = NcMarketGetTickerSymbol(tickers[i]);
      let quote = NcMarketGetTickerPrice(symbol);
      let previous = NcMarketGetTickerPrevClose(symbol);
      let change = previous > 0.0 ? RoundF((quote / previous - 1.0) * 1.0e4) : 0;
      let shares = NcMarketGetPlayerShares(symbol);
      this
        .Button(
          market,
          "",
          20.0,
          y,
          984.0,
          38.0,
          UiCyan(),
          n"market_select",
          0,
          symbol,
          Equals(symbol, this.marketSymbol)
        );
      UiLabel(
        market,
        symbol,
        36.0,
        y + 6.0,
        22,
        96.0,
        Equals(symbol, this.marketSymbol) ? UiCyan() : UiBodyColor()
      );
      UiTextBox(market, NcMarketGetTickerName(tickers[i]), 139.0, y + 6.0, 476.0, 29.0, 21);
      UiLabel(market, UiQuote(quote), 631.0, y + 6.0, 20, 146.0, UiBodyColor(), true);
      UiLabel(
        market,
        (change > 0 ? "+" : "") + UiPercent(change),
        785.0,
        y + 6.0,
        20,
        91.0,
        change < 0 ? UiCrimson() : change > 0 ? UiCyan() : UiMutedColor(),
        true
      );
      UiLabel(
        market,
        shares < 0 ? s"\(-shares) short" : shares > 0 ? ToString(shares) : "\u{2014}",
        890.0,
        y + 6.0,
        20,
        103.0,
        UiBodyColor(),
        true
      );
      y += 45.0;
      i += 1;
    }
    this
      .Page(market, n"market_page", this.marketPage, pages, 20.0, 524.0, UiCyan());

    if StrLen(this.marketSymbol) > 0 {
      UiPlate(market, 20.0, 572.0, 984.0, 144.0, UiSurfaceStyle.Inset);
      UiHeaderBand(market, 20.0, 572.0, 984.0, 42.0);
      let quote = NcMarketGetTickerPrice(this.marketSymbol);
      let estimate = UiQuote(quote * Cast<Float>(this.marketQuantity));
      UiTextBox(
        market,
        s"\(this.marketSymbol)   /   \(UiQuote(quote)) per share",
        36.0,
        578.0,
        485.0,
        34.0,
        24,
        UiCyan()
      );
      UiLabel(
        market,
        s"EST. TRADE VALUE   \(estimate)",
        526.0,
        580.0,
        21,
        460.0,
        UiGold(),
        true
      );
      UiLabel(market, "SHARES", 36.0, 620.0, 17, 0.0, UiMutedColor());
      UiLabel(
        market,
        Equals(session, "OPEN") ? "ORDER AT MARKET" : "ORDER AT NEXT OPEN",
        260.0,
        620.0,
        17,
        0.0,
        UiMutedColor()
      );
      let quantities: array<Int32> = [1, 10, 50];
      i = 0;
      while i < ArraySize(quantities) {
        let q = quantities[i];
        this
          .Button(
            market,
            ToString(q),
            36.0 + Cast<Float>(i) * 70.0,
            648.0,
            62.0,
            44.0,
            UiCyan(),
            n"market_quantity",
            q,
            "",
            this.marketQuantity == q
          );
        i += 1;
      }
      let orders: array<String> = ["BUY", "SELL", "SHORT", "COVER"];
      i = 0;
      while i < ArraySize(orders) {
        this
          .Button(
            market,
            orders[i],
            260.0 + Cast<Float>(i) * 182.0,
            648.0,
            170.0,
            44.0,
            i >= 2 ? UiAmber() : UiCyan(),
            n"market_order",
            i
          );
        i += 1;
      }
    }
    this.RenderNews(news);
  }

  private func NewsTag(category: String) -> String {
    switch category {
      case "night_city_conflict":
        return "NIGHT CITY CONFLICT";
      case "city_hall_politics":
        return "CITY HALL";
      case "corporate_earnings":
        return "EARNINGS";
      case "espionage_leak":
        return "INTELLIGENCE LEAK";
    }
    return "GLOBAL MARKETS";
  }

  private func RenderNews(panel: ref<inkCanvas>) -> Void {
    let count = NcNewsGetCount();
    let pageSize = 3;
    let pages = Max(1, (count + pageSize - 1) / pageSize);
    this.newsPage = Clamp(this.newsPage, 0, pages - 1);
    if count == 0 {
      UiLabel(panel, "No dispatches yet.", 20.0, 70.0, 22, 700.0);
    }
    let i = this.newsPage * pageSize;
    let y = 57.0;
    while i < Min(count, (this.newsPage + 1) * pageSize) {
      UiPlate(panel, 20.0, y, 712.0, 190.0, UiSurfaceStyle.Inset);
      let category = NcNewsGetCategory(i);
      let accent = Equals(category, "night_city_conflict") ? UiCrimson() : Equals(category, "espionage_leak") ? UiAmber() : UiCyan();
      let symbol = NcNewsGetSymbol(i);
      UiLabel(panel, this.NewsTag(category), 36.0, y + 12.0, 18, 485.0, accent);
      if StrLen(symbol) > 0 {
        let shock = UiPercent(NcNewsGetShockBp(i));
        this
          .Button(
            panel,
            s"\(symbol)  \(shock)",
            532.0,
            y + 8.0,
            184.0,
            32.0,
            accent,
            n"market_news_ticker",
            0,
            symbol
          );
      }
      UiTextBox(
        panel,
        NcNewsGetHeadline(i),
        36.0,
        y + 42.0,
        680.0,
        65.0,
        24,
        UiBodyColor(),
        true
      );
      UiTextBox(
        panel,
        NcNewsGetSummary(i),
        36.0,
        y + 109.0,
        680.0,
        79.0,
        20,
        UiMutedColor(),
        true
      );
      y += 202.0;
      i += 1;
    }
    this.Page(panel, n"news_page", this.newsPage, pages, 20.0, 678.0, UiCyan());
  }

  private func ContractDifficultyMeter(panel: ref<inkCanvas>, x: Float, y: Float, tier: Int32) -> Void {
    let accent = tier >= 4 ? UiCrimson() : tier == 3 ? UiAmber() : UiCyan();
    let inactive = UiMutedColor();
    inactive.Alpha = 0.22;
    UiLabel(panel, s"DIFFICULTY  \(tier)/5", x, y, 16, 130.0, UiMutedColor());
    let segment = 0;
    while segment < 5 {
      let left = x + 132.0 + Cast<Float>(segment) * 19.0;
      UiRect(panel, left, y + 6.0, 15.0, 10.0, segment < tier ? accent : inactive);
      if segment < tier {
        let shadow = accent;
        shadow.Alpha = 0.38;
        UiRect(panel, left, y + 18.0, 15.0, 2.0, shadow);
      }
      segment += 1;
    }
  }

  private func ContractSponsorColor(faction: Int32) -> HDRColor {
    if faction <= 0 {
      return UiCyan();
    }
    let rgba = NcGetFactionColorRgba(faction);
    // Lift dark faction colors enough to remain legible against the row.
    let r = Cast<Float>(rgba / 16777216u & 255u) / 255.0;
    let g = Cast<Float>(rgba / 65536u & 255u) / 255.0;
    let b = Cast<Float>(rgba / 256u & 255u) / 255.0;
    return HDRColor(0.22 + 0.78 * r, 0.22 + 0.78 * g, 0.22 + 0.78 * b, 1.0);
  }

  private func ContractSponsorPortrait(
    panel: ref<inkCanvas>,
    x: Float,
    y: Float,
    faction: Int32,
    fixer: String,
    sponsor: String,
    accent: HDRColor
  ) -> Void {
    let part: CName;
    let atlas = r"base\\gameplay\\gui\\common\\icons\\avatars\\avatars_tooltips.inkatlas";
    switch fixer {
      case "Regina Jones":
        part = n"c_regina_jones";
        break;
      case "Wakako Okada":
        part = n"c_wakako_okada";
        break;
      case "Padre Ibarra":
        part = n"c_padre_sebasitan_perez";
        break;
      case "Muamar \"El Capitan\" Reyes":
        part = n"c_muamar";
        break;
      case "Mr. Hands":
        part = n"c_mr_hands";
        break;
      case "Dino Dinovic":
        part = n"c_dino_dinovic";
        break;
      case "Dakota Smith":
        part = n"c_dakota";
        break;
      case "Dexter DeShawn":
        atlas = r"base\\gameplay\\gui\\common\\icons\\avatars\\avatars0.inkatlas";
        part = n"dex";
        break;
    }
    let customEmblem = false;
    if StrLen(fixer) == 0 {
      let playerEmblem = NcWorldSimGetFactionEmblemKey(faction);
      if StrLen(playerEmblem) > 0 {
        atlas = r"mod\\neon_ascendancy\\ui\\map_icons.inkatlas";
        part = StringToName(playerEmblem);
        customEmblem = true;
      } else {
        atlas = r"base\\gameplay\\gui\\common\\icons\\gang_logos.inkatlas";
        switch NcGetFactionCode(faction) {
          case "sixth_street":
            part = n"logo_6thstreet";
            break;
          case "tyger_claws":
            part = n"logo_tygerclaws";
            break;
          case "voodoo_boys":
            part = n"logo_voodooboys";
            break;
          case "kang_tao":
            part = n"logo_kangtao";
            break;
          case "trauma_team":
            part = n"logo_traumateam";
            break;
          case "the_mox":
            part = n"logo_themox";
            break;
          case "aldecaldos":
            part = n"logo_aldecados";
            break;
          case "maelstrom":
            part = n"logo_maelstrom";
            break;
          case "valentinos":
            part = n"logo_valentinos";
            break;
          case "animals":
            part = n"logo_animals";
            break;
          case "scavengers":
            part = n"logo_scavengers";
            break;
          case "wraiths":
            part = n"logo_wraiths";
            break;
          case "barghest":
            part = n"logo_barghest";
            break;
          case "arasaka":
            part = n"logo_arasaka";
            break;
          case "militech":
            part = n"logo_militech";
            break;
          case "netwatch":
            part = n"logo_netwatch";
            break;
          case "ncpd":
            part = n"logo_ncpd";
            break;
        }
      }
    }
    let frame = accent;
    frame.Alpha = 0.48;
    UiRect(panel, x, y, 60.0, 60.0, frame);
    UiRect(panel, x + 1.0, y + 1.0, 58.0, 58.0, HDRColor(0.039, 0.051, 0.069, 1.0));
    if Equals(part, n"None") {
      UiLabel(panel, StrUpper(StrLeft(sponsor, 2)), x + 16.0, y + 17.0, 21, 0.0, accent);
      return;
    }
    let image = new inkImage();
    image.SetAtlasResource(atlas);
    image.SetTexturePart(part);
    image.SetSize(Vector2(50.0, 50.0));
    if customEmblem {
      image.SetTintColor(accent);
    }
    image.SetInteractive(false);
    UiPosition(image, x + 5.0, y + 5.0);
    image.Reparent(panel);
  }

  private func ContractRewardColumn(
    panel: ref<inkCanvas>,
    x: Float,
    y: Float,
    label: String,
    amount: String,
    color: HDRColor
  ) -> Void {
    UiLabel(panel, label, x, y, 14, 96.0, UiMutedColor(), true);
    UiLabel(panel, amount, x, y + 15.0, 19, 96.0, color, true);
  }

  private func ContractRewards(panel: ref<inkCanvas>, x: Float, y: Float, id: Int32, tier: Int32) -> Void {
    let blue = HDRColor(0.34, 0.72, 1.0, 1.0);
    let green = HDRColor(0.45, 0.91, 0.49, 1.0);
    this
      .ContractRewardColumn(panel, x, y, "EDDIES", UiMoney(NcContractGetRewardEddies(id)), UiGold());
    this
      .ContractRewardColumn(panel, x + 112.0, y, "XP", s"+\(NeonAscendancy_ContractXP(tier))", blue);
    let cred = NcBountyGetStreetCred(id);
    if cred > 0 {
      this
        .ContractRewardColumn(panel, x + 224.0, y, "STREET CRED", s"+\(cred)", green);
      let bonus = UiMoney(NcBountyGetClearBonus(id));
      UiLabel(panel, s"+\(bonus) clear bonus", x, y + 34.0, 15, 320.0, UiGold(), true);
    } else if NcContractGetChannel(id) == 1 {
      let bonus = RoundF(NcHubContractPerformanceBonus(id));
      UiLabel(
        panel,
        s"+\(bonus) performance",
        x,
        y + 34.0,
        15,
        320.0,
        UiMutedColor(),
        true
      );
    }
  }

  private func ContractLocation(node: Int32) -> String {
    return node > 0 ? NcMapGetNodeTooltipTitle(node) : "No fixed location";
  }

  // P-06: NCPD warrants sit at a hustle site, not a node.
  private func ContractWhere(id: Int32) -> String {
    return NcContractIsBounty(id) ? NcBountyGetLocation(id) : this.ContractLocation(NcContractGetTargetNodeId(id));
  }

  private func ContractSponsorLabel(id: Int32, faction: Int32, fixer: String) -> String {
    if StrLen(fixer) > 0 {
      return fixer;
    }
    let factionName = NcHubFactionName(faction);
    let blocName = NcContractGetSponsorBlocName(id);
    if StrLen(blocName) > 0 {
      return s"\(factionName) \u{b7} \(blocName)";
    }
    return factionName;
  }

  private func ContractMatchesFilter(id: Int32) -> Bool {
    if this.contractFilter == 3 {
      return NcContractIsBounty(id);
    }
    return this.contractFilter
      == 0
      || NcContractGetChannel(id) == this.contractFilter - 1;
  }

  private func RenderContracts(parent: ref<inkCanvas>) -> Void {
    let board = UiCard(parent, "Open Contract Board", 0.0, 0.0, 960.0, 732.0);
    let briefing = UiCard(parent, "Briefing", 976.0, 0.0, 816.0, 334.0);
    let tracker = UiCard(parent, "Active Contracts", 976.0, 346.0, 816.0, 386.0);
    let filters: array<String> = ["ALL", "FIXER NET", "FACTION ORDERS", "NCPD BOUNTIES"];
    let i = 0;
    while i < ArraySize(filters) {
      this
        .Button(
          board,
          filters[i],
          20.0 + Cast<Float>(i) * 220.0,
          60.0,
          208.0,
          38.0,
          UiGold(),
          n"contract_filter",
          i,
          "",
          this.contractFilter == i
        );
      i += 1;
    }
    let offered: array<Int32>;
    let accepted: array<Int32>;
    i = 0;
    let total = NcContractGetCount();
    while i < total {
      let id = NcContractGetId(i);
      let status = NcContractGetStatus(id);
      if status == 0 && this.ContractMatchesFilter(id) {
        ArrayPush(offered, id);
      } else if status == 1 {
        ArrayPush(accepted, id);
      }
      i += 1;
    }
    if ArraySize(offered) == 0 {
      UiLabel(board, "No open offers in this channel.", 20.0, 128.0, 22, 0.0);
    }
    let pageSize = 6;
    let pages = Max(1, (ArraySize(offered) + pageSize - 1) / pageSize);
    this.contractPage = Clamp(this.contractPage, 0, pages - 1);
    let y = 116.0;
    i = this.contractPage * pageSize;
    let selected = ArrayFindFirst(offered, this.contractId);
    if selected < i || selected >= i + pageSize {
      this.contractId = (i < ArraySize(offered) ? offered[i] : 0);
    }
    this.RenderContractBrief(briefing);
    while i < Min(ArraySize(offered), (this.contractPage + 1) * pageSize) {
      let id = offered[i];
      let faction = NcContractGetSponsorFactionId(id);
      let fixer = NcContractGetFixerName(id);
      let sponsor = this.ContractSponsorLabel(id, faction, fixer);
      let accent = this.ContractSponsorColor(faction);
      let tier = NcContractGetDifficulty(id);
      this
        .Button(
          board,
          "",
          20.0,
          y,
          920.0,
          82.0,
          UiGold(),
          n"contract_select",
          id,
          "",
          id == this.contractId
        );
      this
        .ContractSponsorPortrait(board, 32.0, y + 11.0, faction, fixer, sponsor, accent);
      UiTextBox(board, sponsor, 106.0, y + 4.0, 448.0, 24.0, 17, accent);
      UiTextBox(
        board,
        NcContractGetTitle(id),
        106.0,
        y + 25.0,
        448.0,
        30.0,
        22,
        UiBodyColor()
      );
      UiTextBox(
        board,
        this.ContractWhere(id),
        106.0,
        y + 55.0,
        448.0,
        23.0,
        17,
        UiMutedColor()
      );
      UiRect(board, 574.0, y + 10.0, 1.0, 62.0, HDRColor(0.22, 0.25, 0.31, 0.62));
      this.ContractRewards(board, 604.0, y + 3.0, id, tier);
      this.ContractDifficultyMeter(board, 702.0, y + 55.0, tier);
      y += 90.0;
      i += 1;
    }
    this
      .Page(board, n"contract_page", this.contractPage, pages, 20.0, 674.0, UiGold());
    this.RenderContractTracker(tracker, accepted);
  }

  private func RenderContractBrief(panel: ref<inkCanvas>) -> Void {
    if this.contractId <= 0 {
      UiLabel(panel, "Select an open offer to see its briefing.", 20.0, 65.0, 22, 770.0);
      return;
    }
    let id = this.contractId;
    let faction = NcContractGetSponsorFactionId(id);
    let fixer = NcContractGetFixerName(id);
    let sponsor = this.ContractSponsorLabel(id, faction, fixer);
    let accent = this.ContractSponsorColor(faction);
    let tier = NcContractGetDifficulty(id);
    this
      .ContractSponsorPortrait(panel, 20.0, 55.0, faction, fixer, sponsor, accent);
    UiTextBox(panel, sponsor, 94.0, 53.0, 690.0, 24.0, 17, accent);
    UiTextBox(panel, NcContractGetTitle(id), 94.0, 76.0, 690.0, 31.0, 24, UiBodyColor());
    UiTextBox(panel, this.ContractWhere(id), 94.0, 106.0, 690.0, 24.0, 17, UiMutedColor());
    let kind = NcContractIsBounty(id) ? NcBountyGetBoardLine(id) : NcContractGetKind(id);
    UiTextBox(panel, kind, 20.0, 134.0, 776.0, 23.0, 17, accent);
    UiTextBox(
      panel,
      NcContractGetBriefing(id),
      20.0,
      159.0,
      776.0,
      65.0,
      19,
      UiBodyColor(),
      true
    );
    UiRule(panel, 20.0, 225.0, 776.0);
    this.ContractRewards(panel, 20.0, 227.0, id, tier);
    this.ContractDifficultyMeter(panel, 574.0, 235.0, tier);
    this
      .Button(
        panel,
        "ACCEPT CONTRACT",
        20.0,
        282.0,
        238.0,
        42.0,
        UiGold(),
        n"contract_accept",
        id
      );
  }

  private func RenderContractTracker(panel: ref<inkCanvas>, accepted: array<Int32>) -> Void {
    if ArraySize(accepted) == 0 {
      UiLabel(
        panel,
        "No active contracts. Accept an offer to track it here.",
        20.0,
        65.0,
        22,
        765.0
      );
      return;
    }
    let seconds = UiGameSeconds(this.owner.GetPlayerControlledObject());
    let i = 0;
    while i < Min(3, ArraySize(accepted)) {
      let y = 61.0 + Cast<Float>(i) * 104.0;
      UiPlate(panel, 20.0, y - 5.0, 776.0, 101.0, UiSurfaceStyle.Inset);
      let id = accepted[i];
      let remaining = NcContractGetExpiresInSec(id, seconds);
      let minutes = (remaining + 59) / 60;
      let location = this.ContractWhere(id);
      let objective = NcHubContractObjective(id);
      let faction = NcContractGetSponsorFactionId(id);
      let fixer = NcContractGetFixerName(id);
      let sponsor = this.ContractSponsorLabel(id, faction, fixer);
      let accent = this.ContractSponsorColor(faction);
      this
        .ContractSponsorPortrait(panel, 33.0, y + 10.0, faction, fixer, sponsor, accent);
      UiTextBox(panel, NcContractGetTitle(id), 106.0, y, 445.0, 26.0, 21);
      UiTextBox(
        panel,
        remaining > 0 ? s"\(sponsor)   \u{b7}   \(minutes / 60)h \(minutes % 60)m" : s"\(sponsor)   \u{b7}   HOLD EXPIRED",
        106.0,
        y + 27.0,
        445.0,
        22.0,
        17,
        UiGold()
      );
      UiTextBox(panel, objective, 106.0, y + 49.0, 445.0, 24.0, 18, UiBodyColor());
      UiTextBox(panel, location, 106.0, y + 72.0, 445.0, 23.0, 17, UiMutedColor());
      this
        .ContractDifficultyMeter(panel, 560.0, y + 70.0, NcContractGetDifficulty(id));
      this
        .Button(
          panel,
          "TRACK",
          560.0,
          y + 1.0,
          108.0,
          30.0,
          UiCyan(),
          n"track_contract",
          id
        );
      this
        .Button(panel, "MAP", 674.0, y + 1.0, 110.0, 30.0, UiCyan(), n"show_contract", id);
      let confirmAbandon = this.abandonContractId == id;
      this
        .Button(
          panel,
          confirmAbandon ? "CONFIRM ABANDON" : "ABANDON",
          560.0,
          y + 35.0,
          224.0,
          30.0,
          confirmAbandon ? UiCrimson() : UiAmber(),
          n"abandon_contract",
          id
        );
      i += 1;
    }
  }

  private func ShowContractOnMap(id: Int32, track: Bool) -> Bool {
    let point = NcRunnerObjectivePoint(id, 0);
    if NcContractGetStatus(id) != 1 || point.W <= 0.0 {
      this.feedback = "This contract has no active map objective.";
      return false;
    }
    let focus = new AscendancyMapFocus();
    focus.contractId = id;
    focus.trackContract = track;
    focus.m_moveTo = Vector3(point.X, point.Y, point.Z);
    let request = UiOpenMenu(n"world_map");
    request.m_eventData.userData = focus;
    request.m_eventData.m_overrideDefaultUserData = true;
    request.m_jumpBack = true;
    this.owner.QueueBroadcastEvent(request);
    return true;
  }

  private func TrackNode(id: Int32) -> Void {
    let focus = new AscendancyMapFocus();
    focus.nodeId = id;
    focus.m_moveTo = Vector3(
      NcGarrisonGetNodeAreaX(id),
      NcGarrisonGetNodeAreaY(id),
      NcGarrisonGetNodeAreaZ(id) + 1.0
    );
    let request = UiOpenMenu(n"world_map");
    request.m_eventData.userData = focus;
    request.m_eventData.m_overrideDefaultUserData = true;
    request.m_jumpBack = true;
    this.owner.QueueBroadcastEvent(request);
  }
}

// This overload feeds both vanilla hub menu builders.
@wrapMethod(MenuDataBuilder)
private final func Add(
  data: MenuData,
  identifier: HubMenuItems,
  parentIdentifier: HubMenuItems,
  fullscreenName: CName,
  icon: CName,
  opt userData: ref<IScriptable>,
  opt disabled: Bool
) -> ref<MenuDataBuilder> {
  let entry = data;
  if Equals(fullscreenName, n"quest_log") && NcIsSanitizerActive() {
    entry.label = "ASCENDANCY";
  }
  return wrappedMethod(entry, identifier, parentIdentifier, fullscreenName, icon, userData, disabled);
}

@addField(questLogGameController)
private let NeonAscendancy_hub: ref<AscendancyHubView>;

@addField(questLogGameController)
private let NeonAscendancy_hubInputListener: ref<CallbackHandle>;

@addField(questLogGameController)
private let NeonAscendancy_hiddenJournalWidgets: array<wref<inkWidget>>;

@wrapMethod(questLogGameController)
protected cb func OnInitialize() -> Bool {
  let parent = this.GetRootCompoundWidget();
  if !NcIsSanitizerActive() || !IsDefined(parent) {
    return wrappedMethod();
  }
  if IsDefined(this.NeonAscendancy_hub) {
    return true;
  }
  // This resource uses questLogGameController. The dispatcher still owns Back.
  // The Journal's intro animation and global input handlers are only for campaign saves.
  let index = 0;
  while index < parent.GetNumChildren() {
    let child = parent.GetWidgetByIndex(index);
    if IsDefined(child) && child.IsVisible() {
      child.SetVisible(false);
      ArrayPush(this.NeonAscendancy_hiddenJournalWidgets, child);
    }
    index += 1;
  }
  this.NeonAscendancy_hub = new AscendancyHubView();
  this.NeonAscendancy_hub.Mount(this, parent);
  this
    .RegisterToGlobalInputCallback(n"OnPreOnPress", this, n"NeonAscendancy_OnHubPress");
  this
    .RegisterToGlobalInputCallback(n"OnPreOnRelease", this, n"NeonAscendancy_OnHubRelease");
  let input = this.GetBlackboardSystem().Get(GetAllBlackboardDefs().InputSchemes);
  if IsDefined(input) {
    this.NeonAscendancy_hubInputListener = input
      .RegisterListenerUint(
        GetAllBlackboardDefs().InputSchemes.Device,
        this,
        n"NeonAscendancy_OnHubDeviceChanged"
      );
  }
  return true;
}

@wrapMethod(questLogGameController)
protected cb func OnUninitialize() -> Bool {
  if !IsDefined(this.NeonAscendancy_hub) {
    return wrappedMethod();
  }
  this
    .UnregisterFromGlobalInputCallback(n"OnPreOnPress", this, n"NeonAscendancy_OnHubPress");
  this
    .UnregisterFromGlobalInputCallback(n"OnPreOnRelease", this, n"NeonAscendancy_OnHubRelease");
  if IsDefined(this.NeonAscendancy_hubInputListener) {
    let input = this.GetBlackboardSystem().Get(GetAllBlackboardDefs().InputSchemes);
    if IsDefined(input) {
      input
        .UnregisterListenerUint(
          GetAllBlackboardDefs().InputSchemes.Device,
          this.NeonAscendancy_hubInputListener
        );
    }
    this.NeonAscendancy_hubInputListener = null;
  }
  this.NeonAscendancy_hub.Unmount();
  this.NeonAscendancy_hub = null;
  for child in this.NeonAscendancy_hiddenJournalWidgets {
    if IsDefined(child) {
      child.SetVisible(true);
    }
  }
  ArrayClear(this.NeonAscendancy_hiddenJournalWidgets);
  // The stock dispatcher registers Back separately from Journal initialization.
  if IsDefined(this.m_menuEventDispatcher) {
    this.m_menuEventDispatcher.UnregisterFromEvent(n"OnBack", this, n"OnBack");
  }
  return true;
}

@wrapMethod(questLogGameController)
protected cb func OnBack(userData: ref<IScriptable>) -> Bool {
  if IsDefined(this.NeonAscendancy_hub)
    && NcIsSanitizerActive()
    && this.NeonAscendancy_hub.BackFromSubView() {
    return true;
  }
  return wrappedMethod(userData);
}

@addMethod(questLogGameController)
protected cb func NeonAscendancy_OnHubButton(evt: ref<inkPointerEvent>) -> Bool {
  return IsDefined(this.NeonAscendancy_hub)
    && NcIsSanitizerActive()
    && this.NeonAscendancy_hub.OnClick(evt);
}

@addMethod(questLogGameController)
protected cb func NeonAscendancy_OnHubEnter(evt: ref<inkPointerEvent>) -> Bool {
  UiSetControlHover(evt.GetCurrentTarget(), !UiIsGamepad(this));
  return true;
}

@addMethod(questLogGameController)
protected cb func NeonAscendancy_OnHubLeave(evt: ref<inkPointerEvent>) -> Bool {
  UiSetControlHover(evt.GetCurrentTarget(), false);
  return true;
}

@addMethod(questLogGameController)
protected cb func NeonAscendancy_OnHubPress(evt: ref<inkPointerEvent>) -> Bool {
  return IsDefined(this.NeonAscendancy_hub)
    && NcIsSanitizerActive()
    && this.NeonAscendancy_hub.OnPress(evt);
}

@addMethod(questLogGameController)
protected cb func NeonAscendancy_OnHubRelease(evt: ref<inkPointerEvent>) -> Bool {
  return IsDefined(this.NeonAscendancy_hub)
    && NcIsSanitizerActive()
    && this.NeonAscendancy_hub.OnRelease(evt);
}

@addMethod(questLogGameController)
protected cb func NeonAscendancy_OnHubDeviceChanged(device: Uint32) -> Bool {
  if IsDefined(this.NeonAscendancy_hub) {
    this
      .NeonAscendancy_hub
      .SetGamepad(device == Cast<Uint32>(EnumInt(InputDevice.PAD)));
  }
  return true;
}

