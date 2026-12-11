module NeonAscendancy.Api1

import NeonAscendancy.Core.*
import NeonAscendancy.Gameplay.*

// Supplies live text for a registered Hub card. Subclass it and override
// BuildCard. The registry keeps the card's id, owner, section, and order; a
// result that fails validation falls back to the registered card.
public abstract class NeonApi1HubCardProvider extends IScriptable {
  public func BuildCard(game: GameInstance, card: NeonApi1HubCard) -> NeonApi1HubCard {
    return card;
  }
}

// Per-game registry of add-on Hub cards. Not persisted: add-ons register again
// from their own ScriptableSystem.OnAttach on every session.
public class NeonAscendancy_Api1Registry extends ScriptableSystem {
  private let m_cards: array<NeonApi1HubCard>;
  // Parallel to m_cards; null for static cards.
  private let m_providers: array<ref<NeonApi1HubCardProvider>>;
  private let m_lastNoticeTime: Float;
  private let m_noticeSent: Bool;

  public func OnDetach() -> Void {
    ArrayClear(this.m_cards);
    ArrayClear(this.m_providers);
    this.m_noticeSent = false;
  }

  public final func Upsert(card: NeonApi1HubCard, provider: ref<NeonApi1HubCardProvider>) -> NeonApi1CommandResult {
    const index = this.IndexOf(card.id);
    if index >= 0 {
      if NotEquals(this.m_cards[index].owner, card.owner) {
        return NeonAscendancyApi1Commands
          .Fail(
            NeonApi1CommandError.Duplicate,
            s"Card id \(NameToString(card.id)) belongs to \(NameToString(this.m_cards[index].owner))."
          );
      }
      this.m_cards[index] = card;
      this.m_providers[index] = provider;
      return NeonAscendancyApi1Commands.Ok();
    }
    if ArraySize(this.m_cards) >= NeonAscendancyApi1Commands.MaxHubCards() {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.LimitReached, "The Hub card registry is full.");
    }
    if this.CountOwned(card.owner)
      >= NeonAscendancyApi1Commands.MaxHubCardsPerOwner() {
      return NeonAscendancyApi1Commands
        .Fail(
          NeonApi1CommandError.LimitReached,
          s"\(NameToString(card.owner)) already registered the most cards allowed."
        );
    }
    ArrayPush(this.m_cards, card);
    ArrayPush(this.m_providers, provider);
    return NeonAscendancyApi1Commands.Ok();
  }

  public final func Remove(owner: CName, id: CName) -> NeonApi1CommandResult {
    const index = this.IndexOf(id);
    if index < 0 {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.NotFound, "No card has that id.");
    }
    if NotEquals(this.m_cards[index].owner, owner) {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.Refused, "The card belongs to another mod.");
    }
    ArrayErase(this.m_cards, index);
    ArrayErase(this.m_providers, index);
    return NeonAscendancyApi1Commands.Ok();
  }

  public final func RemoveOwner(owner: CName) -> Int32 {
    let removed = 0;
    let i = ArraySize(this.m_cards) - 1;
    while i >= 0 {
      if Equals(this.m_cards[i].owner, owner) {
        ArrayErase(this.m_cards, i);
        ArrayErase(this.m_providers, i);
        removed += 1;
      }
      i -= 1;
    }
    return removed;
  }

  // Cards with live provider text, sorted by order then id.
  public final func Resolve(game: GameInstance) -> array<NeonApi1HubCard> {
    let out: array<NeonApi1HubCard>;
    let i = 0;
    while i < ArraySize(this.m_cards) {
      let card = this.m_cards[i];
      let provider = this.m_providers[i];
      if IsDefined(provider) {
        let built = provider.BuildCard(game, card);
        built.id = card.id;
        built.owner = card.owner;
        built.section = card.section;
        built.order = card.order;
        const check = NeonAscendancyApi1Commands.Validate(built);
        if check.ok {
          card = built;
        }
      }
      ArrayInsert(out, NeonAscendancy_Api1Registry.SortedIndex(out, card), card);
      i += 1;
    }
    return out;
  }

  // One HUD notice per NoticeIntervalSeconds across all add-ons.
  public final func TryTakeNoticeSlot(game: GameInstance) -> Bool {
    const now = EngineTime.ToFloat(GameInstance.GetSimTime(game));
    if this.m_noticeSent
      && now
        - this.m_lastNoticeTime
        < NeonAscendancyApi1Commands.NoticeIntervalSeconds() {
      return false;
    }
    this.m_noticeSent = true;
    this.m_lastNoticeTime = now;
    return true;
  }

  private final func IndexOf(id: CName) -> Int32 {
    let i = 0;
    while i < ArraySize(this.m_cards) {
      if Equals(this.m_cards[i].id, id) {
        return i;
      }
      i += 1;
    }
    return -1;
  }

  private final func CountOwned(owner: CName) -> Int32 {
    let count = 0;
    for card in this.m_cards {
      if Equals(card.owner, owner) {
        count += 1;
      }
    }
    return count;
  }

  private final static func SortedIndex(cards: array<NeonApi1HubCard>, card: NeonApi1HubCard) -> Int32 {
    let at = 0;
    while at < ArraySize(cards) {
      const other = cards[at];
      if card.order
        < other.order
        || card.order
          == other.order
          && StrCmp(NameToString(card.id), NameToString(other.id)) < 0 {
        return at;
      }
      at += 1;
    }
    return at;
  }
}

// Validated command facade, API level 1 (docs/api-v1.md).
//
// Commands validate every argument and return NeonApi1CommandResult instead of
// failing silently. They never write Neon Ascendancy state directly; anything
// that touches the simulation goes through the same paths the Hub uses.
public abstract class NeonAscendancyApi1Commands {
  public final static func MaxHubCards() -> Int32 {
    return 32;
  }

  public final static func MaxHubCardsPerOwner() -> Int32 {
    return 8;
  }

  public final static func MaxNoticeLength() -> Int32 {
    return 160;
  }

  public final static func NoticeIntervalSeconds() -> Float {
    return 4.0;
  }

  // ---- Hub cards -----------------------------------------------------------
  // Registers or replaces a static card. Re-registering an id you own replaces it.
  public final static func RegisterHubCard(game: GameInstance, card: NeonApi1HubCard) -> NeonApi1CommandResult {
    return NeonAscendancyApi1Commands.Register(game, card, null);
  }

  // Registers or replaces a card whose text the provider rebuilds on each read.
  public final static func RegisterHubCardProvider(
    game: GameInstance,
    card: NeonApi1HubCard,
    provider: ref<NeonApi1HubCardProvider>
  ) -> NeonApi1CommandResult {
    if !IsDefined(provider) {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.InvalidArgument, "The provider is null.");
    }
    return NeonAscendancyApi1Commands.Register(game, card, provider);
  }

  public final static func UnregisterHubCard(game: GameInstance, owner: CName, id: CName) -> NeonApi1CommandResult {
    if !IsNameValid(owner) || !IsNameValid(id) {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.InvalidArgument, "Owner and id are required.");
    }
    let registry = NeonAscendancyApi1Commands.Registry(game);
    if !IsDefined(registry) {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.SessionInactive, "No game is running.");
    }
    return registry.Remove(owner, id);
  }

  // Removes every card the owner registered; returns how many.
  public final static func UnregisterAllHubCards(game: GameInstance, owner: CName) -> Int32 {
    let registry = NeonAscendancyApi1Commands.Registry(game);
    if !IsNameValid(owner) || !IsDefined(registry) {
      return 0;
    }
    return registry.RemoveOwner(owner);
  }

  // Every registered card with live provider text, sorted by order then id.
  public final static func GetHubCards(game: GameInstance) -> array<NeonApi1HubCard> {
    let out: array<NeonApi1HubCard>;
    let registry = NeonAscendancyApi1Commands.Registry(game);
    if !IsDefined(registry) {
      return out;
    }
    return registry.Resolve(game);
  }

  public final static func GetHubCardsForSection(game: GameInstance, section: NeonApi1HubSection) -> array<NeonApi1HubCard> {
    let out: array<NeonApi1HubCard>;
    for card in NeonAscendancyApi1Commands.GetHubCards(game) {
      if Equals(card.section, section) {
        ArrayPush(out, card);
      }
    }
    return out;
  }

  // ---- Player-facing actions -----------------------------------------------
  // Puts the GPS and objective pins on a contract V has accepted, as the Hub's
  // Track button does.
  public final static func TrackContract(game: GameInstance, contractId: Int32) -> NeonApi1CommandResult {
    if !NeonAscendancyApi1.IsSessionActive(game) {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.SessionInactive, "No Neon Ascendancy session.");
    }
    if contractId <= 0 {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.InvalidArgument, "Contract ids are positive.");
    }
    const contract = NeonAscendancyApi1.GetContract(game, contractId);
    if !contract.valid {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.NotFound, "No contract has that id.");
    }
    if NotEquals(contract.status, NeonApi1ContractStatus.Accepted) {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.Refused, "Only accepted contracts can be tracked.");
    }
    let player = GameInstance.GetPlayerSystem(game).GetLocalPlayerMainGameObject();
    if !IsDefined(player) {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.Refused, "V is not in the world.");
    }
    NeonAscendancy_TrackContract(player, contractId);
    return NeonAscendancyApi1Commands.Ok();
  }

  // Shows a Neon Ascendancy HUD notice. Limited to one notice every
  // NoticeIntervalSeconds across all add-ons.
  public final static func PostHudNotice(game: GameInstance, owner: CName, text: String, opt warning: Bool) -> NeonApi1CommandResult {
    if !NeonAscendancyApi1.IsSessionActive(game) {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.SessionInactive, "No Neon Ascendancy session.");
    }
    if !IsNameValid(owner) {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.InvalidArgument, "Owner is required.");
    }
    const length = StrLen(text);
    if length == 0 || length > NeonAscendancyApi1Commands.MaxNoticeLength() {
      return NeonAscendancyApi1Commands
        .Fail(
          NeonApi1CommandError.InvalidArgument,
          s"Notices are 1..\(NeonAscendancyApi1Commands.MaxNoticeLength()) characters."
        );
    }
    let registry = NeonAscendancyApi1Commands.Registry(game);
    if !IsDefined(registry) {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.SessionInactive, "No game is running.");
    }
    if !registry.TryTakeNoticeSlot(game) {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.RateLimited, "Another notice was shown just now.");
    }
    NeonAscendancy_ShowHudNotice(game, text, warning);
    return NeonAscendancyApi1Commands.Ok();
  }

  // ---- Result helpers ------------------------------------------------------
  public final static func Ok() -> NeonApi1CommandResult {
    let r: NeonApi1CommandResult;
    r.ok = true;
    r.error = NeonApi1CommandError.None;
    return r;
  }

  public final static func Fail(error: NeonApi1CommandError, message: String) -> NeonApi1CommandResult {
    let r: NeonApi1CommandResult;
    r.ok = false;
    r.error = error;
    r.message = message;
    return r;
  }

  // Checks a card against the documented limits without registering it.
  public final static func Validate(card: NeonApi1HubCard) -> NeonApi1CommandResult {
    if !IsNameValid(card.id) || !IsNameValid(card.owner) {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.InvalidArgument, "Card id and owner are required.");
    }
    const titleLength = StrLen(card.title);
    if titleLength == 0 || titleLength > 48 {
      return NeonAscendancyApi1Commands
        .Fail(
          NeonApi1CommandError.InvalidArgument,
          "Card titles are 1..48 characters."
        );
    }
    if StrLen(card.subtitle) > 64 {
      return NeonAscendancyApi1Commands
        .Fail(
          NeonApi1CommandError.InvalidArgument,
          "Card subtitles are at most 64 characters."
        );
    }
    if StrLen(card.body) > 600 {
      return NeonAscendancyApi1Commands
        .Fail(
          NeonApi1CommandError.InvalidArgument,
          "Card bodies are at most 600 characters."
        );
    }
    return NeonAscendancyApi1Commands.Ok();
  }

  // ---- Internals (not part of the contract) ---------------------------------
  private final static func Register(
    game: GameInstance,
    card: NeonApi1HubCard,
    provider: ref<NeonApi1HubCardProvider>
  ) -> NeonApi1CommandResult {
    const valid = NeonAscendancyApi1Commands.Validate(card);
    if !valid.ok {
      return valid;
    }
    let registry = NeonAscendancyApi1Commands.Registry(game);
    if !IsDefined(registry) {
      return NeonAscendancyApi1Commands
        .Fail(NeonApi1CommandError.SessionInactive, "No game is running.");
    }
    return registry.Upsert(card, provider);
  }

  private final static func Registry(game: GameInstance) -> ref<NeonAscendancy_Api1Registry> {
    if !GameInstance.IsValid(game) {
      return null;
    }
    return GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Api1.NeonAscendancy_Api1Registry") as NeonAscendancy_Api1Registry;
  }
}

