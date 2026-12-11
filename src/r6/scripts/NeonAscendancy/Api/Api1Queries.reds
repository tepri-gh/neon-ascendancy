module NeonAscendancy.Api1

import NeonAscendancy.Core.*
import NeonAscendancy.Persistence.*
import NeonAscendancy.Sandbox.*

// Read-only add-on facade, API level 1 (docs/api-v1.md).
//
// Every query is safe to call at any time: with no active Neon Ascendancy
// session, an invalid GameInstance, or an unknown id it returns the default
// value (0, false, "", empty array) or a snapshot whose valid field is false.
// Queries never change simulation state.
public abstract class NeonAscendancyApi1 {
  // ---- API identity --------------------------------------------------------
  // Highest API level this build implements.
  public final static func ApiLevel() -> Int32 {
    return 1;
  }

  // Neon Ascendancy release version (see VERSION).
  public final static func ModVersion() -> String {
    return NeonAscendancy_ModVersion();
  }

  // True when a Neon Ascendancy playthrough is running and its sim is loaded.
  public final static func IsSessionActive(game: GameInstance) -> Bool {
    if !GameInstance.IsValid(game) || !NeonAscendancy_IsSanitizerEnabled(game) {
      return false;
    }
    let anchor = GameInstance
      .GetScriptableSystemsContainer(game)
      .Get(n"NeonAscendancy.Persistence.NeonAscendancy_AnchorSystem") as NeonAscendancy_AnchorSystem;
    return IsDefined(anchor) && anchor.IsSessionReady();
  }

  // Current game time in seconds, or 0 with no valid game.
  public final static func GameSeconds(game: GameInstance) -> Int32 {
    if !GameInstance.IsValid(game) {
      return 0;
    }
    return GameTime.GetSeconds(GameInstance.GetTimeSystem(game).GetGameTime());
  }

  // ---- Territory -----------------------------------------------------------
  // Every territory node id, in map order.
  public final static func GetTerritoryNodeIds(game: GameInstance) -> array<Int32> {
    let ids: array<Int32>;
    if !NeonAscendancyApi1.IsSessionActive(game) {
      return ids;
    }
    const count = NcMapGetNodeCount();
    let i = 0;
    while i < count {
      const id = NcMapGetNodeIdByIndex(i);
      if id > 0 {
        ArrayPush(ids, id);
      }
      i += 1;
    }
    return ids;
  }

  public final static func GetTerritory(game: GameInstance, nodeId: Int32) -> NeonApi1TerritorySnapshot {
    let s: NeonApi1TerritorySnapshot;
    if nodeId <= 0 || !NeonAscendancyApi1.IsSessionActive(game) {
      return s;
    }
    const code = NcGarrisonGetNodeCode(nodeId);
    if StrLen(code) == 0 {
      return s;
    }
    const flags = NcMapGetNodeFlags(nodeId);
    s.valid = true;
    s.nodeId = nodeId;
    s.code = code;
    s.displayName = NcGarrisonGetNodeDisplayName(nodeId);
    s.controllerFactionId = NcSimGetNodeController(nodeId);
    s.titleFactionId = NcSimGetNodeTitle(nodeId);
    s.loyalty = NcSimGetNodeLoyalty(nodeId);
    s.isHq = (flags & 1u) != 0u;
    s.isLogistics = (flags & 2u) != 0u;
    s.contested = (flags & 8u) != 0u;
    s.titleDisputed = (flags & 16u) != 0u;
    s.x = NcGarrisonGetNodeAreaX(nodeId);
    s.y = NcGarrisonGetNodeAreaY(nodeId);
    s.z = NcGarrisonGetNodeAreaZ(nodeId);
    return s;
  }

  // Faction holding the node on the ground; 0 when unknown or unheld.
  public final static func GetNodeController(game: GameInstance, nodeId: Int32) -> Int32 {
    if nodeId <= 0 || !NeonAscendancyApi1.IsSessionActive(game) {
      return 0;
    }
    return NcSimGetNodeController(nodeId);
  }

  // True while a sim battle runs at the node.
  public final static func IsNodeContested(game: GameInstance, nodeId: Int32) -> Bool {
    if nodeId <= 0 || !NeonAscendancyApi1.IsSessionActive(game) {
      return false;
    }
    return (NcMapGetNodeFlags(nodeId) & 8u) != 0u;
  }

  // Node ids the faction controls on the ground.
  public final static func GetFactionNodeIds(game: GameInstance, factionId: Int32) -> array<Int32> {
    let owned: array<Int32>;
    if factionId <= 0 {
      return owned;
    }
    for id in NeonAscendancyApi1.GetTerritoryNodeIds(game) {
      if NcSimGetNodeController(id) == factionId {
        ArrayPush(owned, id);
      }
    }
    return owned;
  }

  // ---- Factions ------------------------------------------------------------
  // Every live faction id (gangs, corporations, player-founded organizations).
  public final static func GetFactionIds(game: GameInstance) -> array<Int32> {
    let ids: array<Int32>;
    if !NeonAscendancyApi1.IsSessionActive(game) {
      return ids;
    }
    return NcHubOverviewFactions();
  }

  public final static func GetFaction(game: GameInstance, factionId: Int32) -> NeonApi1FactionSnapshot {
    return NeonAscendancyApi1
      .BuildFaction(game, factionId, NeonAscendancyApi1.GetTerritoryNodeIds(game));
  }

  // All factions, sharing one territory pass for the node counts.
  public final static func GetFactions(game: GameInstance) -> array<NeonApi1FactionSnapshot> {
    let out: array<NeonApi1FactionSnapshot>;
    let nodes = NeonAscendancyApi1.GetTerritoryNodeIds(game);
    for id in NeonAscendancyApi1.GetFactionIds(game) {
      const s = NeonAscendancyApi1.BuildFaction(game, id, nodes);
      if s.valid {
        ArrayPush(out, s);
      }
    }
    return out;
  }

  // V's personal standing with a faction, -100..100 (0 when unknown).
  public final static func GetFactionStanding(game: GameInstance, factionId: Int32) -> Int32 {
    if factionId <= 0 || !NeonAscendancyApi1.IsSessionActive(game) {
      return 0;
    }
    return NcHubFactionStanding(factionId);
  }

  // Hostile, Cold, Neutral, Friendly, or Trusted ("" when unknown).
  public final static func GetFactionStandingTier(game: GameInstance, factionId: Int32) -> String {
    if factionId <= 0 || !NeonAscendancyApi1.IsSessionActive(game) {
      return "";
    }
    return NcHubFactionStandingTier(factionId);
  }

  // Blocs inside V's own faction; empty while V is freelance.
  public final static func GetPlayerFactionBlocs(game: GameInstance) -> array<NeonApi1BlocSnapshot> {
    let out: array<NeonApi1BlocSnapshot>;
    if !NeonAscendancyApi1.IsSessionActive(game) {
      return out;
    }
    for id in NcHubBlocIds() {
      let b: NeonApi1BlocSnapshot;
      b.valid = true;
      b.blocId = id;
      b.description = NcHubBlocDescription(id);
      b.satisfaction = NcHubBlocSatisfaction(id);
      b.playerStanding = NcHubBlocStanding(id);
      ArrayPush(out, b);
    }
    return out;
  }

  // ---- Player and organization ---------------------------------------------
  public final static func GetPlayer(game: GameInstance) -> NeonApi1PlayerSnapshot {
    let s: NeonApi1PlayerSnapshot;
    if !NeonAscendancyApi1.IsSessionActive(game) {
      return s;
    }
    const faction = NcMapGetPlayerFactionId();
    s.valid = true;
    s.factionId = Max(faction, 0);
    s.factionName = (faction > 0 ? NcHubFactionName(faction) : "");
    s.rank = NeonAscendancyApi1.RankFromNative(NcHubRank());
    s.rankSummary = NcHubRankSummary();
    s.isFounder = NcWorldSimIsPlayerFounder();
    s.canLead = NcHubCanLead();
    s.controlledNodes = NcHubControlledNodes();
    s.cityHallFavor = NcWorldSimGetPersonalCityHallFavor();
    s.cityHallMinCharterFavor = NcWorldSimGetPersonalCityHallMinCharterFavor();
    s.pendingPayoutEddies = NcSimGetPlayerPendingPayout();
    s.portfolioValue = NcMarketGetPlayerPortfolioValue();
    return s;
  }

  // The organization V founded; valid is false while V is not a founder.
  public final static func GetOrg(game: GameInstance) -> NeonApi1OrgSnapshot {
    let s: NeonApi1OrgSnapshot;
    if !NeonAscendancyApi1.IsSessionActive(game) || !NcWorldSimIsPlayerFounder() {
      return s;
    }
    const faction = NcMapGetPlayerFactionId();
    if faction <= 0 {
      return s;
    }
    s.valid = true;
    s.factionId = faction;
    s.displayName = NcHubFactionName(faction);
    s.treasuryEddies = NcSimGetFactionEddies(faction);
    s.manpower = NcSimGetFactionManpower(faction);
    s.politicalInfluence = NcSimGetFactionInfluence(faction);
    s.controlledNodes = NcHubControlledNodes();
    s.emblemKey = NcWorldSimGetFactionEmblemKey(faction);
    s.visualStyleKey = NcWorldSimGetFactionVisualStyleKey(faction);
    s.doctrineKey = NcWorldSimGetFactionDoctrineKey(faction);
    s.colorRgba = NcGetFactionColorRgba(faction);
    s.graceDaysRemaining = NcWorldSimGetFactionGraceDaysRemaining(faction, NeonAscendancyApi1.GameSeconds(game));
    return s;
  }

  // ---- Market --------------------------------------------------------------
  public final static func GetMarketSession(game: GameInstance) -> NeonApi1MarketSession {
    let s: NeonApi1MarketSession;
    if !NeonAscendancyApi1.IsSessionActive(game) {
      return s;
    }
    s.valid = true;
    s.phase = NeonAscendancyApi1
      .PhaseFromName(NcHubMarketSession(NeonAscendancyApi1.GameSeconds(game)));
    s.isOpen = Equals(s.phase, NeonApi1MarketPhase.RegularOpen);
    s.tickerCount = NcMarketGetTickerCount();
    return s;
  }

  // Every listed ticker symbol, in exchange order.
  public final static func GetTickerSymbols(game: GameInstance) -> array<String> {
    let out: array<String>;
    if !NeonAscendancyApi1.IsSessionActive(game) {
      return out;
    }
    const count = NcMarketGetTickerCount();
    let i = 0;
    while i < count {
      const symbol = NcMarketGetTickerSymbol(i);
      if StrLen(symbol) > 0 {
        ArrayPush(out, symbol);
      }
      i += 1;
    }
    return out;
  }

  // Quote for one symbol (exact, case-sensitive); valid is false when unlisted.
  public final static func GetQuote(game: GameInstance, symbol: String) -> NeonApi1MarketQuote {
    let empty: NeonApi1MarketQuote;
    if StrLen(symbol) == 0 || !NeonAscendancyApi1.IsSessionActive(game) {
      return empty;
    }
    const count = NcMarketGetTickerCount();
    let i = 0;
    while i < count {
      if Equals(NcMarketGetTickerSymbol(i), symbol) {
        return NeonAscendancyApi1.BuildQuote(i, symbol);
      }
      i += 1;
    }
    return empty;
  }

  public final static func GetQuotes(game: GameInstance) -> array<NeonApi1MarketQuote> {
    let out: array<NeonApi1MarketQuote>;
    if !NeonAscendancyApi1.IsSessionActive(game) {
      return out;
    }
    const count = NcMarketGetTickerCount();
    let i = 0;
    while i < count {
      const symbol = NcMarketGetTickerSymbol(i);
      if StrLen(symbol) > 0 {
        ArrayPush(out, NeonAscendancyApi1.BuildQuote(i, symbol));
      }
      i += 1;
    }
    return out;
  }

  // ---- Contracts and bounties ----------------------------------------------
  public final static func GetContract(game: GameInstance, contractId: Int32) -> NeonApi1ContractSnapshot {
    let s: NeonApi1ContractSnapshot;
    if contractId <= 0 || !NeonAscendancyApi1.IsSessionActive(game) {
      return s;
    }
    const status = NcContractGetStatus(contractId);
    if status < 0 {
      return s;
    }
    s.valid = true;
    s.contractId = contractId;
    s.status = NeonAscendancyApi1.StatusFromNative(status);
    s.channel = NeonAscendancyApi1.ChannelFromNative(NcContractGetChannel(contractId));
    s.kindCode = NcContractGetKind(contractId);
    s.isBounty = NcContractIsBounty(contractId);
    s.title = NcContractGetTitle(contractId);
    s.briefing = NcContractGetBriefing(contractId);
    s.sponsorFactionId = NcContractGetSponsorFactionId(contractId);
    s.sponsorBlocId = NcContractGetSponsorBlocId(contractId);
    s.sponsorBlocName = NcContractGetSponsorBlocName(contractId);
    s.fixerName = NcContractGetFixerName(contractId);
    s.targetNodeId = NcContractGetTargetNodeId(contractId);
    s.rewardEddies = NcContractGetRewardEddies(contractId);
    s.difficulty = NcContractGetDifficulty(contractId);
    s.expiresInSeconds = NcContractGetExpiresInSec(contractId, NeonAscendancyApi1.GameSeconds(game));
    return s;
  }

  // Contracts and bounties V has accepted and not yet resolved.
  public final static func GetActiveContracts(game: GameInstance) -> array<NeonApi1ContractSnapshot> {
    return NeonAscendancyApi1
      .ContractsWithStatus(game, NeonApi1ContractStatus.Accepted);
  }

  // Contracts on offer to V right now.
  public final static func GetOfferedContracts(game: GameInstance) -> array<NeonApi1ContractSnapshot> {
    return NeonAscendancyApi1
      .ContractsWithStatus(game, NeonApi1ContractStatus.Offered);
  }

  // Accepted NCPD bounties.
  public final static func GetActiveBounties(game: GameInstance) -> array<NeonApi1ContractSnapshot> {
    let out: array<NeonApi1ContractSnapshot>;
    if !NeonAscendancyApi1.IsSessionActive(game) {
      return out;
    }
    for id in NcBountyActiveIds() {
      const s = NeonAscendancyApi1.GetContract(game, id);
      if s.valid {
        ArrayPush(out, s);
      }
    }
    return out;
  }

  // ---- City Hall -----------------------------------------------------------
  public final static func GetCityHall(game: GameInstance) -> NeonApi1CityHallSnapshot {
    let s: NeonApi1CityHallSnapshot;
    if !NeonAscendancyApi1.IsSessionActive(game) {
      return s;
    }
    const office = NcHubCityOffice();
    if ArraySize(office) < 4 {
      return s;
    }
    const party = NcSimGetCityMayorParty();
    s.valid = true;
    s.mayorVacant = Equals(party, "vacant");
    s.mayorName = office[0];
    s.mayorPartyCode = party;
    s.mayorPartyName = office[1];
    s.deputyMayorName = office[2];
    s.topBackers = office[3];
    s.daysUntilElection = NcSimGetDaysUntilElection();
    const shares = NcHubCityShares();
    ArrayPush(s.pollShares, shares.X);
    ArrayPush(s.pollShares, shares.Y);
    ArrayPush(s.pollShares, shares.Z);
    const policies = NcHubCityActivePolicies();
    s.activePolicyCount = ArraySize(policies) / 5;
    return s;
  }

  public final static func GetActiveCityPolicies(game: GameInstance) -> array<NeonApi1CityPolicy> {
    let out: array<NeonApi1CityPolicy>;
    if !NeonAscendancyApi1.IsSessionActive(game) {
      return out;
    }
    const rows = NcHubCityActivePolicies();
    let i = 0;
    while i + 4 < ArraySize(rows) {
      let p: NeonApi1CityPolicy;
      p.valid = true;
      p.code = rows[i];
      p.displayName = rows[i + 1];
      p.sponsor = rows[i + 2];
      p.daysLeft = StringToInt(StrReplace(rows[i + 3], "d left", ""), 0);
      p.summary = rows[i + 4];
      ArrayPush(out, p);
      i += 5;
    }
    return out;
  }

  // ---- Internals (not part of the contract) ---------------------------------
  private final static func BuildFaction(game: GameInstance, factionId: Int32, nodes: array<Int32>) -> NeonApi1FactionSnapshot {
    let s: NeonApi1FactionSnapshot;
    if factionId <= 0 || !NeonAscendancyApi1.IsSessionActive(game) {
      return s;
    }
    const name = NcHubFactionName(factionId);
    if StrLen(name) == 0 {
      return s;
    }
    const player = NcMapGetPlayerFactionId();
    s.valid = true;
    s.factionId = factionId;
    s.code = NcGetFactionCode(factionId);
    s.displayName = name;
    s.isPlayerFaction = player > 0 && player == factionId;
    s.isPlayerFounded = s.isPlayerFaction && NcWorldSimIsPlayerFounder();
    s.treasuryEddies = NcSimGetFactionEddies(factionId);
    s.politicalInfluence = NcSimGetFactionInfluence(factionId);
    s.intel = NcSimGetFactionIntel(factionId);
    s.manpower = NcSimGetFactionManpower(factionId);
    for node in nodes {
      if NcSimGetNodeController(node) == factionId {
        s.controlledNodes += 1;
      }
    }
    // Order matches the Hub's technology categories.
    const tiers = NcHubFactionTechTiers(factionId);
    s.weaponsTier = (ArraySize(tiers) > 0 ? tiers[0] : 0);
    s.cyberwareTier = (ArraySize(tiers) > 1 ? tiers[1] : 0);
    s.vehiclesTier = (ArraySize(tiers) > 2 ? tiers[2] : 0);
    s.drugsTier = (ArraySize(tiers) > 3 ? tiers[3] : 0);
    s.roboticsTier = (ArraySize(tiers) > 4 ? tiers[4] : 0);
    s.playerStanding = NcHubFactionStanding(factionId);
    s.playerStandingTier = NcHubFactionStandingTier(factionId);
    s.colorRgba = NcGetFactionColorRgba(factionId);
    return s;
  }

  private final static func BuildQuote(index: Int32, symbol: String) -> NeonApi1MarketQuote {
    let q: NeonApi1MarketQuote;
    q.valid = true;
    q.symbol = symbol;
    q.displayName = NcMarketGetTickerName(index);
    q.kind = NeonAscendancyApi1.TickerKindFromName(NcHubTickerKind(index));
    q.price = NcMarketGetTickerPrice(symbol);
    q.openPrice = NcMarketGetTickerOpenPrice(symbol);
    q.previousClose = NcMarketGetTickerPrevClose(symbol);
    q.changePct = (q.previousClose > 0.0 ? (q.price - q.previousClose) / q.previousClose * 100.0 : 0.0);
    q.playerShares = NcMarketGetPlayerShares(symbol);
    return q;
  }

  private final static func ContractsWithStatus(game: GameInstance, wanted: NeonApi1ContractStatus) -> array<NeonApi1ContractSnapshot> {
    let out: array<NeonApi1ContractSnapshot>;
    if !NeonAscendancyApi1.IsSessionActive(game) {
      return out;
    }
    const count = NcContractGetCount();
    let i = 0;
    while i < count {
      const id = NcContractGetId(i);
      if id
        > 0
        && Equals(NeonAscendancyApi1.StatusFromNative(NcContractGetStatus(id)), wanted) {
        const s = NeonAscendancyApi1.GetContract(game, id);
        if s.valid {
          ArrayPush(out, s);
        }
      }
      i += 1;
    }
    return out;
  }

  // neon::sim::ContractStatus (0..5) shifted past Unknown.
  private final static func StatusFromNative(status: Int32) -> NeonApi1ContractStatus {
    if status < 0 || status > 5 {
      return NeonApi1ContractStatus.Unknown;
    }
    return IntEnum<NeonApi1ContractStatus>(status + 1);
  }

  // neon::sim::ContractChannel (0..1) shifted past Unknown.
  private final static func ChannelFromNative(channel: Int32) -> NeonApi1ContractChannel {
    if channel < 0 || channel > 1 {
      return NeonApi1ContractChannel.Unknown;
    }
    return IntEnum<NeonApi1ContractChannel>(channel + 1);
  }

  // neon::sim::PlayerRank (0..5), same numbering.
  private final static func RankFromNative(rank: Int32) -> NeonApi1PlayerRank {
    if rank < 0 || rank > 5 {
      return NeonApi1PlayerRank.None;
    }
    return IntEnum<NeonApi1PlayerRank>(rank);
  }

  // neon::sim::MarketSessionPhaseName codes.
  private final static func PhaseFromName(name: String) -> NeonApi1MarketPhase {
    switch name {
      case "closed":
        return NeonApi1MarketPhase.Closed;
      case "pre_market":
        return NeonApi1MarketPhase.PreMarket;
      case "regular_open":
        return NeonApi1MarketPhase.RegularOpen;
      case "after_hours":
        return NeonApi1MarketPhase.AfterHours;
      default:
        return NeonApi1MarketPhase.Unknown;
    }
  }

  // neon::sim::TickerKindName codes.
  private final static func TickerKindFromName(name: String) -> NeonApi1TickerKind {
    switch name {
      case "megacorp":
        return NeonApi1TickerKind.Megacorp;
      case "gang_front":
        return NeonApi1TickerKind.GangFront;
      case "secondary_city":
        return NeonApi1TickerKind.SecondaryCity;
      case "external_global":
        return NeonApi1TickerKind.ExternalGlobal;
      case "player_corp":
        return NeonApi1TickerKind.PlayerCorp;
      default:
        return NeonApi1TickerKind.Unknown;
    }
  }
}

