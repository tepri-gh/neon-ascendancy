module NeonAscendancy.UI

import NeonAscendancy.Core.*

public class AscendancyMapFocus extends MapMenuUserData {
  public let nodeId: Int32;
}

private class HubButtonAction extends IScriptable {
  public let widget: wref<inkCanvas>;
  public let action: CName;
  public let value: Int32;
  public let code: String;
}

public class AscendancyHubView extends IScriptable {
  private let owner: wref<questLogV2GameController>;
  private let root: ref<inkCanvas>;
  private let buttons: array<ref<HubButtonAction>>;
  private let tab: Int32;
  private let feedback: String;
  private let marketFilter: Int32;
  private let marketPage: Int32;
  private let newsPage: Int32;
  private let marketSymbol: String;
  private let marketQuantity: Int32;
  private let contractFilter: Int32;
  private let contractPage: Int32;
  private let contractId: Int32;

  public func Mount(controller: wref<questLogV2GameController>, parent: wref<inkCompoundWidget>) -> Void {
    this.owner = controller;
    this.marketQuantity = 1;
    this.root = UiCanvas(parent, 0.0, 0.0, 1920.0, 1080.0);
    this.root.SetName(n"NeonAscendancy_HubRoot");
    this.root.SetAnchor(inkEAnchor.TopCenter);
    this.root.SetAnchorPoint(Vector2(0.5, 0.0));
    this.Render();
  }

  public func Unmount() -> Void {
    let parent = this.owner.GetRootCompoundWidget();
    if IsDefined(parent) {
      parent.RemoveChild(this.root);
    }
    ArrayClear(this.buttons);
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
    opt active: Bool
  ) -> Void {
    let button = UiButton(parent, action, label, width, height, accent, 20);
    UiPosition(button, x, y);
    UiHighlight(button, active, accent);
    button.RegisterToCallback(n"OnRelease", this.owner, n"OnNeonHubButton");
    let binding = new HubButtonAction();
    binding.widget = button;
    binding.action = action;
    binding.value = value;
    binding.code = code;
    ArrayPush(this.buttons, binding);
  }

  private func Render() -> Void {
    this.root.RemoveAllChildren();
    ArrayClear(this.buttons);

    let nav = UiCanvas(this.root, 64.0, 184.0, 1792.0, 50.0);
    UiRect(nav, 0.0, 0.0, 1792.0, 50.0, HDRColor(0.03, 0.05, 0.08, 0.94));
    let labels: array<String> = ["OVERVIEW", "POLITICS", "ESPIONAGE", "NCSE & N54", "CONTRACTS"];
    let colors: array<HDRColor> = [UiCyan(), UiCyan(), UiAmber(), UiCyan(), UiGold()];
    let i = 0;
    while i < ArraySize(labels) {
      this
        .Button(
          nav,
          labels[i],
          Cast<Float>(i) * 208.0,
          0.0,
          200.0,
          50.0,
          colors[i],
          n"na_hub_tab",
          i,
          "",
          this.tab == i
        );
      i += 1;
    }
    let identity = NcHasPlayerOrg() ? NcGetPlayerOrgName() : "V";
    let faction = NcMapGetPlayerFactionId();
    if faction > 0 {
      let treasury = UiMoney(NcSimGetFactionEddies(faction));
      identity = s"\(identity)  /  \(treasury)";
    }
    UiLabel(nav, identity, 1062.0, 13.0, 22, 704.0);

    let content = UiCanvas(this.root, 64.0, 248.0, 1792.0, 742.0);
    switch this.tab {
      case 0:
        this.RenderOverview(content, faction);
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
    }
    UiRect(this.root, 64.0, 990.0, 1792.0, 54.0, HDRColor(0.03, 0.05, 0.08, 0.94));
    UiLabel(
      this.root,
      "[Q / E] SWITCH TAB     [M] WORLD MAP     [ESC] CLOSE",
      84.0,
      1005.0,
      20,
      0.0
    );
    UiLabel(this.root, this.feedback, 705.0, 1005.0, 20, 1125.0, UiGold());
  }

  public func SwitchTab(offset: Int32) -> Void {
    this.tab = (this.tab + offset + 5) % 5;
    this.feedback = "";
    this.Render();
  }

  public func OnClick(evt: ref<inkPointerEvent>) -> Bool {
    if !evt.IsAction(n"click") || evt.IsHandled() {
      return false;
    }
    let target = evt.GetCurrentTarget();
    for entry in this.buttons {
      if entry.widget == target {
        evt.Handle();
        evt.Consume();
        this.owner.PlaySound(n"Button", n"OnPress");
        this.ApplyAction(entry);
        return true;
      }
    }
    return false;
  }

  private func ApplyAction(entry: ref<HubButtonAction>) -> Void {
    this.feedback = "";
    switch entry.action {
      case n"na_hub_tab":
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
        this.feedback = NcHubPlaceOrder(
          this.marketSymbol,
          entry.value,
          this.marketQuantity,
          UiGameSeconds(this.owner.GetPlayerControlledObject())
        );
        break;
      case n"contract_filter":
        this.contractFilter = entry.value;
        this.contractPage = 0;
        break;
      case n"contract_page":
        this.contractPage = entry.value;
        break;
      case n"contract_select":
        this.contractId = entry.value;
        break;
      case n"contract_accept":
        this.feedback = NcHubAcceptContract(entry.value, UiGameSeconds(this.owner.GetPlayerControlledObject()));
        break;
      case n"track_node":
        this.TrackNode(entry.value);
        return;
    }
    this.Render();
  }

  private func SelectNewsTicker(symbol: String) -> Void {
    let i = 0;
    let count = NcMarketGetTickerCount();
    while i < count {
      if Equals(symbol, NcMarketGetTickerSymbol(i)) {
        this.marketFilter = 0;
        this.marketPage = i / 7;
        this.marketSymbol = symbol;
        return;
      }
      i += 1;
    }
    this.feedback = "The linked ticker is unavailable.";
  }

  private func RenderOverview(parent: ref<inkCanvas>, faction: Int32) -> Void {
    let org = UiCard(parent, "Overview & Economy", 0.0, 0.0, 860.0, 742.0, UiCyan());
    UiLabel(org, NcHasPlayerOrg() ? NcGetPlayerOrgName() : "V", 24.0, 64.0, 26, 0.0);
    if faction > 0 {
      UiLabel(org, UiMoney(NcSimGetFactionEddies(faction)), 24.0, 110.0, 22, 0.0);
    }
  }

  private func RenderPolitics(parent: ref<inkCanvas>) -> Void {
    let city = UiCard(parent, "Politics & City Hall", 0.0, 0.0, 880.0, 742.0, UiCyan());
    let mayor = NcSimGetCityMayorParty();
    let days = NcSimGetDaysUntilElection();
    UiLabel(
      city,
      s"Mayor  \u{b7}  \(mayor)\nNext election  \u{b7}  \(days) days",
      24.0,
      64.0,
      24,
      800.0
    );
  }

  private func RenderEspionage(parent: ref<inkCanvas>, faction: Int32) -> Void {
    let intel = UiCard(parent, "Espionage", 0.0, 0.0, 810.0, 742.0, UiAmber());
    UiLabel(
      intel,
      faction > 0 ? s"Faction intel  \u{b7}  \(RoundF(NcSimGetFactionIntel(faction)))" : "Join or found a faction to run covert operations.",
      24.0,
      64.0,
      24,
      750.0
    );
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
      this.Button(parent, "PREV", x, y, 88.0, 34.0, accent, action, page - 1);
    }
    UiLabel(parent, s"\(page + 1) / \(pages)", x + 104.0, y + 4.0, 20, 0.0);
    if page + 1 < pages {
      this
        .Button(parent, "NEXT", x + 178.0, y, 88.0, 34.0, accent, action, page + 1);
    }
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
    let market = UiCard(parent, "Night City Stock Exchange", 0.0, 0.0, 1024.0, 732.0, UiCyan());
    let news = UiCard(parent, "N54 Wire", 1040.0, 0.0, 752.0, 732.0, UiCyan());
    let seconds = UiGameSeconds(this.owner.GetPlayerControlledObject());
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
    let cash = UiMoney(NcSimGetPlayerPendingPayout());
    UiLabel(
      market,
      s"\(time)  /  \(session)   \u{b7}   Mon\u{2013}Fri 09:30\u{2013}16:00",
      20.0,
      56.0,
      22,
      0.0
    );
    UiLabel(
      market,
      s"Portfolio  \(value)     \u{2022}     Available to trade  \(cash)",
      20.0,
      84.0,
      20,
      0.0
    );
    let filters: array<String> = ["ALL", "MEGACORPS", "GANG FRONTS", "EXTERNAL"];
    let i = 0;
    while i < ArraySize(filters) {
      this
        .Button(
          market,
          filters[i],
          20.0 + Cast<Float>(i) * 192.0,
          122.0,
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
    let pageSize = 7;
    let size = ArraySize(tickers);
    let pages = Max(1, (size + pageSize - 1) / pageSize);
    this.marketPage = Clamp(this.marketPage, 0, pages - 1);
    i = this.marketPage * pageSize;
    let finish = Min(i + pageSize, size);
    if StrLen(this.marketSymbol) == 0 && i < finish {
      this.marketSymbol = NcMarketGetTickerSymbol(tickers[i]);
    }
    UiLabel(market, "SYMBOL    COMPANY", 24.0, 174.0, 18, 0.0, UiCyan());
    UiLabel(market, "PRICE", 683.0, 174.0, 18, 0.0, UiCyan());
    UiLabel(market, "DAY %", 802.0, 174.0, 18, 0.0, UiCyan());
    UiLabel(market, "POSITION", 909.0, 174.0, 18, 0.0, UiCyan());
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
          symbol,
          20.0,
          y,
          104.0,
          38.0,
          UiCyan(),
          n"market_select",
          0,
          symbol,
          Equals(symbol, this.marketSymbol)
        );
      UiLabel(market, NcMarketGetTickerName(tickers[i]), 139.0, y + 6.0, 20, 522.0);
      UiLabel(market, UiQuote(quote), 683.0, y + 6.0, 20, 0.0);
      UiLabel(
        market,
        UiPercent(change),
        802.0,
        y + 6.0,
        20,
        0.0,
        change < 0 ? UiCrimson() : UiCyan()
      );
      UiLabel(
        market,
        shares < 0 ? s"\(-shares) short" : s"\(shares)",
        909.0,
        y + 6.0,
        20,
        0.0
      );
      y += 45.0;
      i += 1;
    }
    this
      .Page(market, n"market_page", this.marketPage, pages, 20.0, 524.0, UiCyan());

    UiRect(market, 20.0, 575.0, 984.0, 1.0, UiCyan());
    if StrLen(this.marketSymbol) > 0 {
      let price = UiQuote(NcMarketGetTickerPrice(this.marketSymbol));
      UiLabel(
        market,
        s"ORDER TICKET   \u{b7}   \(this.marketSymbol)   /   \(price)",
        20.0,
        588.0,
        24,
        0.0
      );
      let quantities: array<Int32> = [1, 10, 50];
      i = 0;
      while i < ArraySize(quantities) {
        let q = quantities[i];
        this
          .Button(
            market,
            ToString(q),
            20.0 + Cast<Float>(i) * 70.0,
            641.0,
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
            252.0 + Cast<Float>(i) * 184.0,
            641.0,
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
    let pages = Max(1, (count + 3) / 4);
    this.newsPage = Clamp(this.newsPage, 0, pages - 1);
    if count == 0 {
      UiLabel(panel, "No dispatches yet.", 20.0, 70.0, 22, 700.0);
    }
    let i = this.newsPage * 4;
    let y = 65.0;
    while i < Min(count, (this.newsPage + 1) * 4) {
      let category = NcNewsGetCategory(i);
      let accent = Equals(category, "night_city_conflict") ? UiCrimson() : Equals(category, "espionage_leak") ? UiAmber() : UiCyan();
      let symbol = NcNewsGetSymbol(i);
      UiLabel(panel, this.NewsTag(category), 20.0, y + 4.0, 18, 410.0, accent);
      if StrLen(symbol) > 0 {
        let shock = UiPercent(NcNewsGetShockBp(i));
        this
          .Button(
            panel,
            s"\(symbol)  \(shock)",
            543.0,
            y,
            188.0,
            29.0,
            accent,
            n"market_news_ticker",
            0,
            symbol
          );
      }
      UiLabel(panel, NcNewsGetHeadline(i), 20.0, y + 35.0, 22, 710.0);
      UiLabel(panel, NcNewsGetSummary(i), 20.0, y + 75.0, 18, 710.0);
      UiRect(panel, 20.0, y + 130.0, 712.0, 1.0, HDRColor(0.15, 0.2, 0.26, 1.0));
      y += 148.0;
      i += 1;
    }
    this.Page(panel, n"news_page", this.newsPage, pages, 20.0, 678.0, UiCyan());
  }

  private func ContractReward(id: Int32) -> String {
    let base = UiMoney(NcContractGetRewardEddies(id));
    if NcContractGetChannel(id) == 1 {
      let bonus = RoundF(NcHubContractPerformanceBonus(id));
      return s"\(base)   +\(bonus) performance";
    }
    return base;
  }

  private func ContractLocation(node: Int32) -> String {
    return node > 0 ? NcMapGetNodeTooltipTitle(node) : "No fixed location";
  }

  private func RenderContracts(parent: ref<inkCanvas>) -> Void {
    let board = UiCard(parent, "Open Contract Board", 0.0, 0.0, 960.0, 732.0, UiGold());
    let briefing = UiCard(parent, "Briefing", 976.0, 0.0, 816.0, 334.0, UiGold());
    let tracker = UiCard(parent, "Active Contracts", 976.0, 346.0, 816.0, 386.0, UiGold());
    let filters: array<String> = ["ALL", "FIXER NET", "FACTION ORDERS"];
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
      if status
        == 0
        && (this.contractFilter
          == 0
          || NcContractGetChannel(id) == this.contractFilter - 1) {
        ArrayPush(offered, id);
      } else if status == 1 {
        ArrayPush(accepted, id);
      }
      i += 1;
    }
    if !ArrayContains(offered, this.contractId) {
      this.contractId = (ArraySize(offered) > 0 ? offered[0] : 0);
    }
    this.RenderContractBrief(briefing);
    if ArraySize(offered) == 0 {
      UiLabel(board, "No open offers in this channel.", 20.0, 128.0, 22, 0.0);
    }
    let pageSize = 8;
    let pages = Max(1, (ArraySize(offered) + pageSize - 1) / pageSize);
    this.contractPage = Clamp(this.contractPage, 0, pages - 1);
    let y = 116.0;
    i = this.contractPage * pageSize;
    while i < Min(ArraySize(offered), (this.contractPage + 1) * pageSize) {
      let id = offered[i];
      let title = NcContractGetTitle(id);
      let sponsor = NcHubFactionName(NcContractGetSponsorFactionId(id));
      let kind = NcContractGetKind(id);
      let node = this.ContractLocation(NcContractGetTargetNodeId(id));
      let reward = this.ContractReward(id);
      this
        .Button(
          board,
          title,
          20.0,
          y,
          590.0,
          35.0,
          UiGold(),
          n"contract_select",
          id,
          "",
          id == this.contractId
        );
      UiLabel(board, reward, 634.0, y + 5.0, 18, 306.0, UiGold());
      UiLabel(
        board,
        s"\(sponsor)   /   \(kind)   /   \(node)",
        20.0,
        y + 39.0,
        18,
        900.0
      );
      y += 67.0;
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
    let node = NcContractGetTargetNodeId(id);
    UiLabel(panel, NcContractGetTitle(id), 20.0, 58.0, 24, 770.0);
    UiLabel(panel, NcContractGetBriefing(id), 20.0, 96.0, 22, 770.0);
    let location = this.ContractLocation(node);
    let reward = this.ContractReward(id);
    UiLabel(panel, s"\(location)   \u{b7}   \(reward)", 20.0, 232.0, 20, 770.0, UiGold());
    this
      .Button(
        panel,
        "ACCEPT CONTRACT",
        20.0,
        272.0,
        238.0,
        42.0,
        UiGold(),
        n"contract_accept",
        id
      );
    if node > 0 {
      this
        .Button(
          panel,
          "TRACK ON MAP",
          274.0,
          272.0,
          206.0,
          42.0,
          UiCyan(),
          n"track_node",
          node
        );
    }
  }

  private func RenderContractTracker(panel: ref<inkCanvas>, accepted: array<Int32>) -> Void {
    let seconds = UiGameSeconds(this.owner.GetPlayerControlledObject());
    let i = 0;
    while i < 3 {
      let y = 61.0 + Cast<Float>(i) * 104.0;
      if i < ArraySize(accepted) {
        let id = accepted[i];
        let node = NcContractGetTargetNodeId(id);
        let remaining = NcContractGetExpiresInSec(id, seconds);
        let minutes = (remaining + 59) / 60;
        let location = this.ContractLocation(node);
        let kind = NcContractGetKind(id);
        UiLabel(panel, NcContractGetTitle(id), 20.0, y, 22, 577.0);
        UiLabel(
          panel,
          remaining > 0 ? s"ACTIVE   \u{b7}   \(minutes / 60)h \(minutes % 60)m remaining" : "HOLD EXPIRED",
          20.0,
          y + 28.0,
          20,
          577.0,
          UiGold()
        );
        UiLabel(panel, s"\(kind)   /   \(location)", 20.0, y + 54.0, 18, 577.0);
        if node > 0 {
          this
            .Button(
              panel,
              "TRACK ON MAP",
              620.0,
              y + 16.0,
              176.0,
              37.0,
              UiCyan(),
              n"track_node",
              node
            );
        }
      } else {
        UiLabel(panel, "Open slot", 20.0, y + 20.0, 20, 577.0);
      }
      i += 1;
    }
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

@addField(questLogV2GameController)
private let NeonAscendancy_hub: ref<AscendancyHubView>;

@addField(questLogV2GameController)
private let NeonAscendancy_hiddenJournalWidgets: array<wref<inkWidget>>;

@wrapMethod(questLogV2GameController)
protected cb func OnInitialize() -> Bool {
  let result = wrappedMethod();
  let parent = this.GetRootCompoundWidget();
  if !NcIsSanitizerActive()
    || !IsDefined(parent)
    || IsDefined(this.NeonAscendancy_hub) {
    return result;
  }
  // Retain vanilla menu dispatcher registration and Back handling.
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
  this.RegisterToGlobalInputCallback(n"OnPreOnRelease", this, n"OnNeonHubKey");
  return result;
}

@wrapMethod(questLogV2GameController)
protected cb func OnUninitialize() -> Bool {
  if IsDefined(this.NeonAscendancy_hub) {
    this
      .UnregisterFromGlobalInputCallback(n"OnPreOnRelease", this, n"OnNeonHubKey");
    this.NeonAscendancy_hub.Unmount();
    this.NeonAscendancy_hub = null;
    for child in this.NeonAscendancy_hiddenJournalWidgets {
      if IsDefined(child) {
        child.SetVisible(true);
      }
    }
    ArrayClear(this.NeonAscendancy_hiddenJournalWidgets);
  }
  return wrappedMethod();
}

@addMethod(questLogV2GameController)
protected cb func OnNeonHubButton(evt: ref<inkPointerEvent>) -> Bool {
  return IsDefined(this.NeonAscendancy_hub)
    && NcIsSanitizerActive()
    && this.NeonAscendancy_hub.OnClick(evt);
}

@addMethod(questLogV2GameController)
protected cb func OnNeonHubKey(evt: ref<inkPointerEvent>) -> Bool {
  if !IsDefined(this.NeonAscendancy_hub) || !NcIsSanitizerActive() || evt.IsHandled() {
    return false;
  }
  if evt.IsAction(n"UI_MoveUp") || evt.IsAction(n"UI_MoveDown") {
    evt.Handle();
    evt.Consume();
    this.NeonAscendancy_hub.SwitchTab(evt.IsAction(n"UI_MoveUp") ? -1 : 1);
    return true;
  }
  return false;
}

