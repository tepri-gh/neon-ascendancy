module NeonAscendancy.Api1

// Public value types for add-on API level 1 (docs/api-v1.md).
//
// Contract: additive-only. A field, enum member, or type is never renamed,
// retyped, or removed; new fields are appended. Enum values are this API's own
// numbering, not the native core's, so a native renumbering never leaks out.
// Every snapshot carries `valid`; when it is false every other field holds its
// default (0, false, "", n"None", empty array).
//
// NeonApi1ContractStatus: lifecycle of a contract or NCPD bounty.
public enum NeonApi1ContractStatus {
  Unknown = 0,
  Offered = 1,
  Accepted = 2,
  Completed = 3,
  Failed = 4,
  Expired = 5,
  Cancelled = 6,
}

// Who issued a contract. FreelanceBoard: a fixer or net gig that pays V's
// wallet and personal standing. FactionOrder: an order from V's employer that
// feeds weekly performance and stipend.
public enum NeonApi1ContractChannel {
  Unknown = 0,
  FreelanceBoard = 1,
  FactionOrder = 2,
}

// V's rank inside the faction V belongs to.
public enum NeonApi1PlayerRank {
  None = 0,
  Grunt = 1,
  Enforcer = 2,
  Lieutenant = 3,
  SubLeader = 4,
  Leader = 5,
}

// Night City Stock Exchange session phase.
public enum NeonApi1MarketPhase {
  Unknown = 0,
  Closed = 1,
  PreMarket = 2,
  RegularOpen = 3,
  AfterHours = 4,
}

// Market ticker category.
public enum NeonApi1TickerKind {
  Unknown = 0,
  Megacorp = 1,
  GangFront = 2,
  SecondaryCity = 3,
  ExternalGlobal = 4,
  PlayerCorp = 5,
}

// Hub area a custom card asks to appear in.
public enum NeonApi1HubSection {
  Overview = 0,
  Territory = 1,
  Market = 2,
  Contracts = 3,
  CityHall = 4,
}

// Why a command was refused. None means it succeeded.
public enum NeonApi1CommandError {
  None = 0,
  SessionInactive = 1,
  InvalidArgument = 2,
  NotFound = 3,
  Duplicate = 4,
  LimitReached = 5,
  Refused = 6,
  RateLimited = 7,
}

// One territory node (a garrisonable venue on the strategic map).
public struct NeonApi1TerritorySnapshot {
  let valid: Bool;
  let nodeId: Int32;
  // Stable data code, e.g. for logging or add-on config keys.
  let code: String;
  let displayName: String;
  // Faction holding the node on the ground; 0 = nobody.
  let controllerFactionId: Int32;
  // Faction holding the City Hall legal title; 0 = nobody.
  let titleFactionId: Int32;
  // Local loyalty to the controller (sim scale).
  let loyalty: Float;
  // A sim battle is running at the node.
  let contested: Bool;
  // Ground controller and legal title differ, or the title is vacant.
  let titleDisputed: Bool;
  let isHq: Bool;
  let isLogistics: Bool;
  let x: Float;
  let y: Float;
  let z: Float;
}

// One faction (gang, corporation, or player-founded organization).
public struct NeonApi1FactionSnapshot {
  let valid: Bool;
  let factionId: Int32;
  // Data code; empty for player-founded organizations.
  let code: String;
  let displayName: String;
  let isPlayerFaction: Bool;
  let isPlayerFounded: Bool;
  let treasuryEddies: Int64;
  let politicalInfluence: Float;
  let intel: Float;
  let manpower: Int32;
  let controlledNodes: Int32;
  // Public technology levels (0 when unknown).
  let weaponsTier: Int32;
  let cyberwareTier: Int32;
  let vehiclesTier: Int32;
  let drugsTier: Int32;
  let roboticsTier: Int32;
  // V's personal standing with the faction, -100..100.
  let playerStanding: Int32;
  // Hostile, Cold, Neutral, Friendly, or Trusted.
  let playerStandingTier: String;
  // Map tint as 0xRRGGBBAA.
  let colorRgba: Uint32;
}

// One political bloc inside V's own faction.
public struct NeonApi1BlocSnapshot {
  let valid: Bool;
  let blocId: Int32;
  // Display line: name, escalation, and demand.
  let description: String;
  let satisfaction: Float;
  // V's personal standing with the bloc, -100..100.
  let playerStanding: Int32;
}

// V's affiliation and personal political standing.
public struct NeonApi1PlayerSnapshot {
  let valid: Bool;
  // 0 = freelance.
  let factionId: Int32;
  let factionName: String;
  let rank: NeonApi1PlayerRank;
  // Rank title with reputation progress, e.g. "Member (40/100 rep to Lieutenant)".
  let rankSummary: String;
  let isFounder: Bool;
  let canLead: Bool;
  let controlledNodes: Int32;
  // Personal favor with the party holding the mayoralty.
  let cityHallFavor: Float;
  // Favor a corporation charter needs.
  let cityHallMinCharterFavor: Float;
  // Payout waiting to reach V's wallet on the next settlement.
  let pendingPayoutEddies: Int64;
  let portfolioValue: Float;
}

// The organization V founded. valid is false while V is not a founder.
public struct NeonApi1OrgSnapshot {
  let valid: Bool;
  let factionId: Int32;
  let displayName: String;
  let treasuryEddies: Int64;
  let manpower: Int32;
  let politicalInfluence: Float;
  let controlledNodes: Int32;
  let emblemKey: String;
  let visualStyleKey: String;
  let doctrineKey: String;
  let colorRgba: Uint32;
  // Days left of the new-organization grace period.
  let graceDaysRemaining: Int32;
}

// Exchange session state.
public struct NeonApi1MarketSession {
  let valid: Bool;
  let phase: NeonApi1MarketPhase;
  // Orders fill only while the regular session is open.
  let isOpen: Bool;
  let tickerCount: Int32;
}

// One stock quote.
public struct NeonApi1MarketQuote {
  let valid: Bool;
  let symbol: String;
  let displayName: String;
  let kind: NeonApi1TickerKind;
  let price: Float;
  let openPrice: Float;
  let previousClose: Float;
  // Percent change against the previous close (0 when unknown).
  let changePct: Float;
  // V's net position; negative when short.
  let playerShares: Int32;
}

// One contract or NCPD bounty.
public struct NeonApi1ContractSnapshot {
  let valid: Bool;
  let contractId: Int32;
  let status: NeonApi1ContractStatus;
  let channel: NeonApi1ContractChannel;
  // Native kind code, e.g. "assault_support" or "ncpd_bounty".
  let kindCode: String;
  let isBounty: Bool;
  let title: String;
  let briefing: String;
  let sponsorFactionId: Int32;
  let sponsorBlocId: Int32;
  let sponsorBlocName: String;
  // Independent fixer for sponsorless gigs; empty for faction contracts.
  let fixerName: String;
  // 0 when the objective is not a territory node.
  let targetNodeId: Int32;
  let rewardEddies: Int64;
  let difficulty: Int32;
  // Seconds of game time left on an accepted contract (0 otherwise).
  let expiresInSeconds: Int32;
}

// One city policy in force.
public struct NeonApi1CityPolicy {
  let valid: Bool;
  let code: String;
  let displayName: String;
  // Sponsoring faction name, or "Mayor's Office".
  let sponsor: String;
  let daysLeft: Int32;
  let summary: String;
}

// The mayoralty and the next election.
public struct NeonApi1CityHallSnapshot {
  let valid: Bool;
  let mayorVacant: Bool;
  // "VACANT" while the seat is empty.
  let mayorName: String;
  // Party code ("vacant" while the seat is empty).
  let mayorPartyCode: String;
  let mayorPartyName: String;
  let deputyMayorName: String;
  let topBackers: String;
  let daysUntilElection: Int32;
  // Current poll shares for the three parties, in party order.
  let pollShares: array<Float>;
  let activePolicyCount: Int32;
}

// A Hub info card supplied by an add-on.
public struct NeonApi1HubCard {
  // Unique card id; namespace it with your mod, e.g. n"MyMod.Heat".
  let id: CName;
  // Registering mod; must match on re-registration and removal.
  let owner: CName;
  let section: NeonApi1HubSection;
  // Lower values sort first; ties sort by id.
  let order: Int32;
  // 1..48 characters.
  let title: String;
  // 0..64 characters.
  let subtitle: String;
  // 0..600 characters.
  let body: String;
}

// Outcome of a command.
public struct NeonApi1CommandResult {
  let ok: Bool;
  let error: NeonApi1CommandError;
  let message: String;
}

// Event payloads below are delivered once each, on the settled event tick.
//
// Fired when a node's ground controller changes.
public struct NeonApi1TerritoryOwnerChanged {
  let nodeId: Int32;
  let previousFactionId: Int32;
  let newFactionId: Int32;
  let gameSeconds: Int32;
}

// Fired when a contract reaches Completed or Failed.
public struct NeonApi1ContractCompleted {
  let contract: NeonApi1ContractSnapshot;
  let succeeded: Bool;
  let gameSeconds: Int32;
}

// Fired when V becomes the founder of a new organization (founding or secession).
public struct NeonApi1OrgFounded {
  let org: NeonApi1OrgSnapshot;
  let gameSeconds: Int32;
}

// Fired for each new market news item that moved a price.
public struct NeonApi1MarketShock {
  // Empty for market-wide news.
  let symbol: String;
  let headline: String;
  let category: String;
  // Price shock in basis points (100 = 1%).
  let shockBp: Int32;
  let gameSeconds: Int32;
}

// Fired when the seated mayor or the mayor's party changes.
public struct NeonApi1MayorChanged {
  let previousPartyCode: String;
  let newPartyCode: String;
  let previousMayorName: String;
  let newMayorName: String;
  let gameSeconds: Int32;
}

