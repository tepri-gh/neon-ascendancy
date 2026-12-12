module NeonAscendancy.Core

// Native RTTI bindings exported by NeonAscendancy.dll (RED4ext + RedLib).
public native func NcCoreVersion() -> String;

public native func NcLogInfo(msg: String) -> Void;

public native func NcResolveNodeRefByHash(nodeRefHash: Uint64) -> GlobalNodeRef;

public native func NcHashNodeRefPath(path: String) -> Uint64;

public native func NcNodeRefFromHash(nodeRefHash: Uint64) -> NodeRef;

public native func NcSetSanitizerActive(active: Bool) -> Void;

public native func NcIsSanitizerActive() -> Bool;

public native func NcSetAscendancyStartPending(pending: Bool) -> Void;

public native func NcIsAscendancyStartPending() -> Bool;

public native func NcArmAscendancyStart() -> Bool;

public native func NcDisarmAscendancyStart() -> Bool;

public native func NcIsSuppressedVanillaMappinVariant(mappinVariantEnum: Int32) -> Bool;

public native func NcClearControlCenterPins() -> Void;

public native func NcBindControlCenterPin(mappinId: Uint64, subTerritoryId: Int32) -> Void;

public native func NcLookupControlCenterPin(mappinId: Uint64) -> Int32;

public native func NcGetBoundControlCenterPinCount() -> Int32;

public native func NcClearFactionHqPins() -> Void;

public native func NcBindFactionHqPin(mappinId: Uint64, factionId: Int32) -> Void;

public native func NcLookupFactionHqPin(mappinId: Uint64) -> Int32;

public native func NcGetSafeSanctuaryCount() -> Int32;

public native func NcPollHudNotice() -> String;

public native func NcEvaluateSanitizer(factBits: Uint32, enabled: Bool) -> Uint32;

public native func NcGetEraName(eraCode: Int32) -> String;

public native func NcClearSafeSanctuaries() -> Void;

public native func NcRegisterSafeSanctuaryPin(mappinVariantEnum: Int32, x: Float, y: Float, z: Float) -> Bool;

public native func NcIsAllowedSafeZone(x: Float, y: Float, z: Float) -> Bool;

public native func NcSessionBegin(
  schemaVersion: Int32,
  idHi: Uint32,
  idLo: Uint32,
  anchorRevision: Int32,
  gameSeconds: Int32
) -> Int32;

public native func NcSessionGetPlaythroughIdHi() -> Uint32;

public native func NcSessionGetPlaythroughIdLo() -> Uint32;

public native func NcSessionCurrentRevision() -> Int32;

public native func NcSessionEnd() -> Bool;

public native func NcGetControlCenterCount() -> Int32;

public native func NcGetControlCenterSubTerritoryId(index: Int32) -> Int32;

public native func NcGetControlCenterId(index: Int32) -> Int32;

public native func NcGetControlCenterX(index: Int32) -> Float;

public native func NcGetControlCenterY(index: Int32) -> Float;

public native func NcGetControlCenterZ(index: Int32) -> Float;

public native func NcGetFactionHqCount() -> Int32;

public native func NcGetFactionHqFactionId(index: Int32) -> Int32;

public native func NcGetFactionHqX(index: Int32) -> Float;

public native func NcGetFactionHqY(index: Int32) -> Float;

public native func NcGetFactionHqZ(index: Int32) -> Float;

public native func NcGetFactionHqTooltipTitle(factionId: Int32) -> String;

public native func NcGetFactionHqTooltipDesc(factionId: Int32) -> String;

public native func NcGetSubTerritoryOwner(subTerritoryId: Int32) -> Int32;

public native func NcGetFactionColorRgba(factionId: Int32) -> Uint32;

public native func NcGetControlCenterTooltipTitle(subTerritoryId: Int32) -> String;

public native func NcGetControlCenterTooltipDesc(subTerritoryId: Int32) -> String;

public native func NcLookupSubTerritoryAt(x: Float, y: Float) -> Int32;

public native func NcFindBestSubTerritoryAt(x: Float, y: Float) -> Int32;

public native func NcHasPlayerOrg() -> Bool;

public native func NcGetPlayerOrgName() -> String;

public native func NcGetPlayerOwnedCount() -> Int32;

public native func NcGetPlayerCycleIncome() -> Int64;

public native func NcGetPlayerTreasury() -> Int64;

public native func NcOfferCombatMission(
  subTerritoryId: Int32,
  controlCenterId: Int32,
  rewardEddies: Int32,
  gameSeconds: Int32
) -> Int32;

public native func NcOfferNearestRivalMission(x: Float, y: Float, gameSeconds: Int32) -> Int32;

public native func NcCompleteMission(missionId: Int32, gameSeconds: Int32) -> Int64;

public native func NcOnNpcIncapacitated(
  entityHash: Uint64,
  affiliationEnum: Int32,
  isCrowd: Bool,
  isCivilian: Bool,
  isVendor: Bool,
  isHostile: Bool,
  x: Float,
  y: Float,
  z: Float,
  gameSeconds: Int32
) -> Int64;

public native func NcAdvanceTime(currentGameSeconds: Int32) -> Int64;

public native func NcGetActiveMissionId() -> Int32;

public native func NcGetActiveMissionSubTerritoryId() -> Int32;

public native func NcGetActiveMissionTargetX() -> Float;

public native func NcGetActiveMissionTargetY() -> Float;

public native func NcGetActiveMissionTargetZ() -> Float;

public native func NcFormatStatusSummary() -> String;

// Faction Tech Tier & Dynamic Garrison Runtime bindings
public native func NcFactionSetTechTiers(factionId: Int32, weaponsTier: Int32, cyberwareTier: Int32) -> Bool;

public native func NcFactionGetWeaponsTier(factionId: Int32) -> Int32;

public native func NcFactionGetCyberwareTier(factionId: Int32) -> Int32;

public native func NcFactionSetVehiclesTier(factionId: Int32, vehiclesTier: Int32) -> Bool;

public native func NcFactionGetVehiclesTier(factionId: Int32) -> Int32;

public native func NcFactionSetRoboticsTier(factionId: Int32, roboticsTier: Int32) -> Bool;

public native func NcFactionGetRoboticsTier(factionId: Int32) -> Int32;

public native func NcGarrisonGetNodeCount() -> Int32;

public native func NcGarrisonGetEnabledCount() -> Int32;

public native func NcGarrisonFindNearestEnabledNode(x: Float, y: Float, z: Float, maxRadiusM: Float) -> Int32;

public native func NcGarrisonQueryEnabledNodesInRange(x: Float, y: Float, z: Float, maxRadiusM: Float) -> Int32;

public native func NcGarrisonGetRangeQueryNodeId(index: Int32) -> Int32;

public native func NcGarrisonGetNodeAreaRadius(nodeId: Int32) -> Float;

public native func NcGarrisonGetNodeBossSpotRef(nodeId: Int32) -> String;

public native func NcGarrisonFindNodeByCode(code: String) -> Int32;

public native func NcGarrisonGetNodeCode(nodeId: Int32) -> String;

public native func NcGarrisonGetNodeDisplayName(nodeId: Int32) -> String;

public native func NcGarrisonGetNodeAreaX(nodeId: Int32) -> Float;

public native func NcGarrisonGetNodeAreaY(nodeId: Int32) -> Float;

public native func NcGarrisonGetNodeAreaZ(nodeId: Int32) -> Float;

public native func NcGarrisonGetNodeFactionId(nodeId: Int32) -> Int32;

public native func NcGarrisonSetNodeController(nodeId: Int32, factionId: Int32) -> Bool;

public native func NcGarrisonSetNodeEnabled(nodeId: Int32, enabled: Bool) -> Bool;

public native func NcGarrisonBuildPlan(nodeId: Int32) -> Int32;

public native func NcGarrisonClearPlan(nodeId: Int32) -> Void;

public native func NcGarrisonGetSlotRecordId(nodeId: Int32, slotIndex: Int32) -> String;

public native func NcGarrisonGetSlotPowerLevel(nodeId: Int32, slotIndex: Int32) -> Int32;

public native func NcGarrisonGetSlotAssignment(nodeId: Int32, slotIndex: Int32) -> Int32;

public native func NcGarrisonGetSlotIsBoss(nodeId: Int32, slotIndex: Int32) -> Bool;

public native func NcGarrisonGetSlotX(nodeId: Int32, slotIndex: Int32) -> Float;

public native func NcGarrisonGetSlotY(nodeId: Int32, slotIndex: Int32) -> Float;

public native func NcGarrisonGetSlotZ(nodeId: Int32, slotIndex: Int32) -> Float;

public native func NcGarrisonGetSlotPatrolCount(nodeId: Int32, slotIndex: Int32) -> Int32;

public native func NcGarrisonGetSlotPatrolX(nodeId: Int32, slotIndex: Int32, pointIndex: Int32) -> Float;

public native func NcGarrisonGetSlotPatrolY(nodeId: Int32, slotIndex: Int32, pointIndex: Int32) -> Float;

public native func NcGarrisonGetSlotPatrolZ(nodeId: Int32, slotIndex: Int32, pointIndex: Int32) -> Float;

public native func NcGarrisonGetSlotPatrolRouteId(nodeId: Int32, slotIndex: Int32) -> String;

public native func NcGarrisonGetSlotPatrolPingPong(nodeId: Int32, slotIndex: Int32) -> Bool;

public native func NcGarrisonGetSlotRole(nodeId: Int32, slotIndex: Int32) -> Int32;

public native func NcGarrisonGetSlotSpotRef(nodeId: Int32, slotIndex: Int32) -> String;

public native func NcGarrisonGetSlotIsOffDuty(nodeId: Int32, slotIndex: Int32) -> Bool;

public native func NcGarrisonNotifyBossDied(nodeId: Int32) -> Void;

public native func NcGarrisonGetPersonCount() -> Int32;

public native func NcGarrisonBindEntity(entityHash: Uint64, nodeId: Int32, slotIndex: Int32) -> Void;

public native func NcGarrisonUnbindEntity(entityHash: Uint64) -> Void;

public native func NcGarrisonGetEntityBossName(entityHash: Uint64) -> String;

public native func NcGarrisonGetEntityAssignment(entityHash: Uint64) -> Int32;

public native func NcGarrisonOnEntityDown(entityHash: Uint64) -> Bool;

// Generic 4-Phase Assault & Elevator Boarding bindings
public native func NcAssaultStart(nodeId: Int32, attackerFactionId: Int32, squadSizeOverride: Int32) -> Bool;

// S15 / L30.1: start the live slice of an existing sim battle. The battle owns
// the troops; the slice fields min(remaining troops, 32) of them, stores the
// battle id in the assault state, and marks the battle in-world.
public native func NcAssaultStartForBattle(battleId: Int32) -> Bool;

public native func NcAssaultGetBattleId() -> Int32;

public native func NcAssaultAbort() -> Void;

public native func NcAssaultIsActive() -> Bool;

public native func NcAssaultGetPhase() -> Int32;

public native func NcAssaultGetPhaseName() -> String;

public native func NcAssaultGetLiftStateName() -> String;

public native func NcAssaultGetRequiresLift() -> Int32;

public native func NcAssaultGetLiftBoardedCount() -> Int32;

public native func NcAssaultGetLiftArrivedCount() -> Int32;

public native func NcAssaultGetLiftRidersCarried() -> Int32;

public native func NcAssaultGetAttackerWaitingForLift(slotIndex: Int32) -> Bool;

public native func NcAssaultGetLiftRidersPlaced() -> Int32;

public native func NcAssaultGetLiftExitTeleports() -> Int32;

// Attach (true) or detach (false) an entity to a LiftDevice's car.
public native func NcMovingPlatformAttach(platform: ref<Entity>, rider: ref<Entity>, attach: Bool) -> Bool;

public native func NcAssaultGetTargetNodeId() -> Int32;

public native func NcAssaultGetAttackerFactionId() -> Int32;

public native func NcAssaultGetSquadCount() -> Int32;

public native func NcAssaultGetAliveAttackers() -> Int32;

public native func NcAssaultGetAliveDefenders() -> Int32;

public native func NcAssaultGetSlotRecordId(slotIndex: Int32) -> String;

public native func NcAssaultGetSlotPowerLevel(slotIndex: Int32) -> Int32;

public native func NcAssaultGetSlotSpawnX(slotIndex: Int32) -> Float;

public native func NcAssaultGetSlotSpawnY(slotIndex: Int32) -> Float;

public native func NcAssaultGetSlotSpawnZ(slotIndex: Int32) -> Float;

public native func NcAssaultBindAttacker(entityHash: Uint64, slotIndex: Int32) -> Void;

public native func NcAssaultOnEntityDown(entityHash: Uint64) -> Bool;

public native func NcAssaultSetSquadCommand(mode: Int32) -> Void;

public native func NcAssaultGetSquadCommand() -> Int32;

public native func NcAssaultUpdateAttackerState(slotIndex: Int32, x: Float, y: Float, z: Float, alive: Bool) -> Void;

public native func NcAssaultBeginDefenderFrame() -> Void;

public native func NcAssaultPushDefender(entityHash: Uint64, x: Float, y: Float, z: Float, alive: Bool) -> Void;

// S14 / L30: whether the target node's garrison slice is streamed this tick.
// While false, StepAssault will not capture on zero living defenders.
public native func NcAssaultSetDefendersStreamed(streamed: Bool) -> Void;

public native func NcAssaultTick(
  dtSec: Float,
  liftValid: Bool,
  cabMoving: Bool,
  playerInCab: Bool,
  cabX: Float,
  cabY: Float,
  cabZ: Float,
  activeFloor: Int32,
  exitDx: Float,
  exitDy: Float,
  exitPointValid: Bool,
  exitX: Float,
  exitY: Float,
  exitZ: Float
) -> Int32;

public native func NcAssaultGetPendingLiftFloor() -> Int32;

public native func NcAssaultGetLiftNodeHash() -> Uint64;

public native func NcAssaultGetDirectiveKind(slotIndex: Int32) -> Int32;

public native func NcAssaultGetDirectiveX(slotIndex: Int32) -> Float;

public native func NcAssaultGetDirectiveY(slotIndex: Int32) -> Float;

public native func NcAssaultGetDirectiveZ(slotIndex: Int32) -> Float;

public native func NcAssaultGetDirectiveEntityHash(slotIndex: Int32) -> Uint64;

public native func NcAssaultGetDirectiveKeepsInCombat(slotIndex: Int32) -> Bool;

// Road-Chunk Vehicle Transit Ledger bindings (single cars, VIPs, convoys)
public native func NcTransitScheduleFromPointToNode(
  kind: Int32,
  factionId: Int32,
  startX: Float,
  startY: Float,
  startZ: Float,
  destNodeId: Int32,
  vehicleCount: Int32,
  payloadAmount: Int32
) -> Int32;

public native func NcTransitScheduleBetweenNodes(
  kind: Int32,
  factionId: Int32,
  originNodeId: Int32,
  destNodeId: Int32,
  vehicleCount: Int32,
  payloadAmount: Int32
) -> Int32;

public native func NcTransitCancel(transitId: Int32) -> Void;

public native func NcTransitTickAbstract(dtSec: Float) -> Int32;

public native func NcTransitFindNearestAbstract(x: Float, y: Float, z: Float, maxRadiusM: Float) -> Int32;

public native func NcTransitMarkMaterialized(transitId: Int32) -> Bool;

public native func NcTransitDematerialize(transitId: Int32) -> Void;

public native func NcTransitGetStatus(transitId: Int32) -> Int32;

public native func NcTransitGetStatusName(transitId: Int32) -> String;

public native func NcTransitGetKindName(transitId: Int32) -> String;

public native func NcTransitGetVehicleCount(transitId: Int32) -> Int32;

public native func NcTransitGetProgressPct(transitId: Int32) -> Int32;

public native func NcTransitGetVehicleSpawnX(transitId: Int32, vehIndex: Int32) -> Float;

public native func NcTransitGetVehicleSpawnY(transitId: Int32, vehIndex: Int32) -> Float;

public native func NcTransitGetVehicleSpawnZ(transitId: Int32, vehIndex: Int32) -> Float;

public native func NcTransitGetCurrentYaw(transitId: Int32) -> Float;

public native func NcTransitGetVehicleRecordId(transitId: Int32, vehIndex: Int32) -> String;

public native func NcTransitGetDriverRecordId(transitId: Int32, vehIndex: Int32) -> String;

public native func NcTransitGetEscortRecordId(transitId: Int32, vehIndex: Int32) -> String;

public native func NcTransitGetOccupantPowerLevel(transitId: Int32, vehIndex: Int32) -> Int32;

public native func NcTransitBindVehicleEntities(
  transitId: Int32,
  vehIndex: Int32,
  vehHash: Uint64,
  driverHash: Uint64,
  escortHash: Uint64
) -> Void;

public native func NcTransitSyncMaterialized(
  transitId: Int32,
  x: Float,
  y: Float,
  z: Float,
  vehAlive: Bool,
  driverAlive: Bool,
  escortAlive: Bool,
  playerRiding: Bool
) -> Int32;

public native func NcTransitGetLookaheadX(transitId: Int32) -> Float;

public native func NcTransitGetLookaheadY(transitId: Int32) -> Float;

public native func NcTransitGetLookaheadZ(transitId: Int32) -> Float;

public native func NcTransitGetLookaheadSpeedMps(transitId: Int32) -> Float;

// Player affiliation. Mutations return an empty string on success or a receipt message on failure.
public native func NcWorldSimCanJoinFaction(factionId: Int32) -> Bool;

public native func NcWorldSimIsPlayerFounder() -> Bool;

public native func NcWorldSimGetFoundingFee(isCorp: Bool) -> Int32;

public native func NcWorldSimJoinFaction(factionId: Int32, gameSeconds: Int32) -> String;

public native func NcWorldSimLeaveFaction(gameSeconds: Int32) -> String;

public native func NcWorldSimFoundOrg(
  displayName: String,
  isCorp: Bool,
  homeNodeId: Int32,
  techTrack: String,
  gameSeconds: Int32,
  playerEddies: Int64
) -> String;

public native func NcWorldSimSetPlayerFaction(factionId: Int32, rank: Int32) -> Bool;

public native func NcGarrisonGetRoadStopNodeId(nodeId: Int32) -> Int32;

public native func NcGarrisonGetRoadStopX(nodeId: Int32) -> Float;

public native func NcGarrisonGetRoadStopY(nodeId: Int32) -> Float;

public native func NcGarrisonGetRoadStopZ(nodeId: Int32) -> Float;

public native func NcGarrisonGetRoadStopYaw(nodeId: Int32) -> Float;

public native func NcGarrisonGetRoadStopWalkX(nodeId: Int32) -> Float;

public native func NcGarrisonGetRoadStopWalkY(nodeId: Int32) -> Float;

public native func NcGarrisonGetRoadStopWalkZ(nodeId: Int32) -> Float;

public native func NcRoadQueryUpstreamSpawnCandidates(
  goalRoadNodeId: Int32,
  minRoadDistM: Float,
  maxRoadDistM: Float,
  minCrowDistM: Float
) -> Int32;

public native func NcRoadGetUpstreamCandidateNodeId(idx: Int32) -> Int32;

public native func NcRoadGetUpstreamCandidateX(idx: Int32) -> Float;

public native func NcRoadGetUpstreamCandidateY(idx: Int32) -> Float;

public native func NcRoadGetUpstreamCandidateZ(idx: Int32) -> Float;

public native func NcRoadGetUpstreamCandidateYaw(idx: Int32) -> Float;

public native func NcRoadGetUpstreamCandidateClean(idx: Int32) -> Bool;

public native func NcTransitScheduleRaidConvoy(
  attackerFactionId: Int32,
  originNodeId: Int32,
  destNodeId: Int32,
  spawnRoadNodeId: Int32,
  squadSize: Int32,
  playerInSquad: Bool,
  battleId: Int32
) -> Int32;

public native func NcTransitQueryStreamCandidates(
  x: Float,
  y: Float,
  z: Float,
  vx: Float,
  vy: Float,
  maxRadiusM: Float,
  maxResults: Int32
) -> Int32;

public native func NcTransitGetStreamCandidateId(idx: Int32) -> Int32;

public native func NcTransitQueryRouteSlides(transitId: Int32) -> Int32;

public native func NcTransitGetRouteSlideX(idx: Int32) -> Float;

public native func NcTransitGetRouteSlideY(idx: Int32) -> Float;

public native func NcTransitGetRouteSlideZ(idx: Int32) -> Float;

public native func NcTransitGetRouteSlideDist(idx: Int32) -> Float;

public native func NcTransitMarkMaterializedAt(transitId: Int32, distM: Float) -> Bool;

public native func NcTransitGetVehicleSpawnYaw(transitId: Int32, vehIndex: Int32) -> Float;

public native func NcTransitGetVehicleLookaheadX(transitId: Int32, vehIndex: Int32) -> Float;

public native func NcTransitGetVehicleLookaheadY(transitId: Int32, vehIndex: Int32) -> Float;

public native func NcTransitGetVehicleLookaheadZ(transitId: Int32, vehIndex: Int32) -> Float;

public native func NcTransitGetVehicleLookaheadSpeed(transitId: Int32, vehIndex: Int32) -> Float;

public native func NcTransitGetVehicleLookaheadMinSpeed(transitId: Int32, vehIndex: Int32) -> Float;

public native func NcTransitGetVehicleClearTraffic(transitId: Int32, vehIndex: Int32) -> Bool;

public native func NcTransitGetVehicleHoldingForHeadway(transitId: Int32, vehIndex: Int32) -> Bool;

public native func NcTransitGetVehicleSignedGap(transitId: Int32, vehIndex: Int32) -> Float;

public native func NcTransitSetPace(transitId: Int32, paceTier: Int32) -> Bool;

public native func NcTransitGetPace(transitId: Int32) -> Int32;

public native func NcTransitGetVehicleStopX(transitId: Int32, vehIndex: Int32) -> Float;

public native func NcTransitGetVehicleStopY(transitId: Int32, vehIndex: Int32) -> Float;

public native func NcTransitGetVehicleStopZ(transitId: Int32, vehIndex: Int32) -> Float;

public native func NcTransitGetVehicleReachedStop(transitId: Int32, vehIndex: Int32) -> Bool;

public native func NcTransitGetVehicleDismountReleased(transitId: Int32, vehIndex: Int32) -> Bool;

public native func NcTransitGetSeatOccupied(transitId: Int32, vehIndex: Int32, seatIndex: Int32) -> Bool;

public native func NcTransitGetSeatReservedForPlayer(transitId: Int32, vehIndex: Int32, seatIndex: Int32) -> Bool;

public native func NcTransitGetSeatRecordId(transitId: Int32, vehIndex: Int32, seatIndex: Int32) -> String;

public native func NcTransitGetSeatPowerLevel(transitId: Int32, vehIndex: Int32, seatIndex: Int32) -> Int32;

public native func NcTransitGetSeatSquadSlot(transitId: Int32, vehIndex: Int32, seatIndex: Int32) -> Int32;

public native func NcTransitGetOriginNodeId(transitId: Int32) -> Int32;

public native func NcTransitGetDestNodeId(transitId: Int32) -> Int32;

public native func NcTransitGetFactionId(transitId: Int32) -> Int32;

public native func NcTransitGetBattleId(transitId: Int32) -> Int32;

public native func NcTransitGetPlayerInSquad(transitId: Int32) -> Bool;

public native func NcTransitUpdateVehicleTelemetry(
  transitId: Int32,
  vehIndex: Int32,
  x: Float,
  y: Float,
  z: Float,
  vehAlive: Bool,
  driverAlive: Bool,
  aliveOccupants: Int32,
  mountedOccupants: Int32
) -> Void;

public native func NcTransitStepConvoy(transitId: Int32, dtSec: Float, playerInLeadCar: Bool) -> Int32;

public native func NcTransitMarkHandedOff(transitId: Int32) -> Bool;

// Milestone #3: live world-sim raid convoys and ambient road traffic.
// Battle id of the player raid waiting for its convoy (map assault or accepted
// AssaultSupport contract), or 0. The getters read that pending order.
public native func NcTransitPeekPendingPlayerRaid() -> Int32;

public native func NcTransitGetPendingRaidAttackerFactionId() -> Int32;

public native func NcTransitGetPendingRaidTargetNodeId() -> Int32;

public native func NcTransitGetPendingRaidOriginNodeId() -> Int32;

public native func NcTransitGetPendingRaidSquadSize() -> Int32;

public native func NcTransitClearPendingPlayerRaid() -> Void;

public native func NcTransitIsPlayerRaidInbound(battleId: Int32) -> Bool;

public native func NcTransitGetActiveAmbientCount() -> Int32;

public native func NcRoadFindRaidPickupNode(x: Float, y: Float, z: Float, targetNodeId: Int32) -> Int32;

public native func NcTransitScheduleRaidConvoyAtRoad(
  attackerFactionId: Int32,
  originNodeId: Int32,
  stageRoadNodeId: Int32,
  destNodeId: Int32,
  spawnRoadNodeId: Int32,
  squadSize: Int32,
  playerInSquad: Bool,
  battleId: Int32
) -> Int32;

public native func NcSpawnVehicle(recordId: String, x: Float, y: Float, z: Float, yaw: Float) -> EntityID;

public native func NcDespawnVehicle(entityId: EntityID) -> Bool;

// 7-Pillar WorldSimEngine, Stock Market, N54 News, and Dynamic Contracts bindings
public native func NcSimGetDayIndex() -> Int32;

public native func NcSimGetWeekIndex() -> Int32;

public native func NcMarketIsOpen() -> Bool;

public native func NcMarketGetSessionPhaseName() -> String;

public native func NcMarketGetTickerCount() -> Int32;

public native func NcMarketGetTickerSymbol(index: Int32) -> String;

public native func NcMarketGetTickerName(index: Int32) -> String;

public native func NcMarketGetTickerKind(index: Int32) -> Int32;

public native func NcMarketGetTickerPrice(symbol: String) -> Float;

public native func NcMarketGetTickerOpenPrice(symbol: String) -> Float;

public native func NcMarketGetTickerPrevClose(symbol: String) -> Float;

public native func NcMarketGetPlayerShares(symbol: String) -> Int32;

public native func NcMarketGetPlayerPortfolioValue() -> Float;

public native func NcNewsGetCount() -> Int32;

public native func NcNewsGetHeadline(index: Int32) -> String;

public native func NcNewsGetSummary(index: Int32) -> String;

public native func NcNewsGetSymbol(index: Int32) -> String;

public native func NcNewsGetCategory(index: Int32) -> String;

public native func NcNewsGetShockBp(index: Int32) -> Int32;

public native func NcContractGetCount() -> Int32;

public native func NcContractGetId(index: Int32) -> Int32;

public native func NcContractGetStatus(contractId: Int32) -> Int32;

public native func NcContractGetChannel(contractId: Int32) -> Int32;

public native func NcContractGetKind(contractId: Int32) -> String;

public native func NcGetFactionCode(factionId: Int32) -> String;

public native func NcContractGetSponsorFactionId(contractId: Int32) -> Int32;

public native func NcContractGetSponsorBlocId(contractId: Int32) -> Int32;

public native func NcContractGetSponsorBlocName(contractId: Int32) -> String;

// Independent fixer behind a sponsorless gig ("" for faction contracts).
public native func NcContractGetFixerName(contractId: Int32) -> String;

// V's personal standing with a fixer and its tier name, by board display name.
public native func NcFixerStandingByName(fixerName: String) -> Int32;

public native func NcFixerStandingTierByName(fixerName: String) -> String;

// Game seconds until which the fixer refuses V after an abandoned gig (0 = none).
public native func NcFixerLockoutUntilByName(fixerName: String) -> Int32;

public native func NcContractGetTargetNodeId(contractId: Int32) -> Int32;

public native func NcContractGetRewardEddies(contractId: Int32) -> Int64;

public native func NcContractGetDifficulty(contractId: Int32) -> Int32;

public func NeonAscendancy_ContractXP(tier: Int32) -> Int32 {
  const rewards: array<Int32> = [0, 500, 1500, 3000, 5000, 10000];
  return rewards[Clamp(tier, 0, 5)];
}

public native func NcContractGetTitle(contractId: Int32) -> String;

public native func NcContractGetBriefing(contractId: Int32) -> String;

public native func NcContractAccept(contractId: Int32, gameSeconds: Int32) -> Bool;

public native func NcContractComplete(contractId: Int32, succeeded: Bool, discovered: Bool, gameSeconds: Int32) -> Int64;

public native func NcContractAbandon(contractId: Int32, gameSeconds: Int32) -> String;

public native func NcSimGetFactionEddies(factionId: Int32) -> Int64;

public native func NcSimGetFactionInfluence(factionId: Int32) -> Float;

public native func NcSimGetFactionIntel(factionId: Int32) -> Float;

public native func NcSimGetFactionManpower(factionId: Int32) -> Int32;

public native func NcSimGetNodeController(nodeId: Int32) -> Int32;

public native func NcSimGetNodeTitle(nodeId: Int32) -> Int32;

public native func NcSimGetNodeLoyalty(nodeId: Int32) -> Float;

public native func NcSimGetCityMayorParty() -> String;

public native func NcSimGetDaysUntilElection() -> Int32;

public native func NcSimGetPlayerPendingPayout() -> Int64;

public native func NcSimDrainPlayerPendingPayout() -> Int64;

public native func NcSimSetPlayerEmployment(factionId: Int32, rank: Int32) -> Bool;

public native func NcSimFileNodeClaim(factionId: Int32, nodeId: Int32, gameSeconds: Int32) -> Int32;

public native func NcSimLaunchNodeAssault(
  attackerFactionId: Int32,
  targetNodeId: Int32,
  requestedTroops: Int32,
  gameSeconds: Int32
) -> Int32;

// QC raid test: launch a sim battle at a node from the first faction the sim
// allows to attack it (not the controller or the player). 0 = none allowed; the
// native log's Assault.QcLaunch line lists each refusal.
public native func NcSimLaunchQcNodeAssault(targetNodeId: Int32, requestedTroops: Int32, gameSeconds: Int32) -> Int32;

// S15 / L30.1: read-only battle lookups the raid adapter uses to bind a live
// slice. The sim owns the battles; these never change one.
public native func NcSimAssaultGetActiveBattleIdForNode(nodeId: Int32) -> Int32;

// S15 / R3 2.6.4: clear in-world flags left by a save mid-raid (no slice is
// live after a load, so the hourly sim step must resume those battles).
public native func NcSimAssaultClearStaleInWorldOverrides() -> Bool;

public native func NcSimAssaultFindActiveBattleNear(x: Float, y: Float, z: Float) -> Int32;

public native func NcSimAssaultGetBattleTargetNodeId(battleId: Int32) -> Int32;

public native func NcSimAssaultGetBattleAttackerTroops(battleId: Int32) -> Int32;

// World Map Pass 1: 123-Node Pins, Bounded Voronoi Polygons, Homography & Inspector
public native func NcMapClearNodePins() -> Void;

public native func NcMapBindNodePin(mappinId: Uint64, nodeId: Int32) -> Void;

public native func NcMapLookupNodePin(mappinId: Uint64) -> Int32;

public native func NcMapBindAnchorPin(mappinId: Uint64, anchorIdx: Int32) -> Void;

public native func NcMapLookupAnchorPin(mappinId: Uint64) -> Int32;

public native func NcMapGetAnchorWorldX(anchorIdx: Int32) -> Float;

public native func NcMapGetAnchorWorldY(anchorIdx: Int32) -> Float;

public native func NcMapGetNodeCount() -> Int32;

public native func NcMapGetNodeIdByIndex(index: Int32) -> Int32;

public native func NcMapSetAnchorScreen(anchorIdx: Int32, sx: Float, sy: Float) -> Void;

public native func NcMapUpdateHomography() -> Bool;

public native func NcMapGetNodePolyVertCount(nodeId: Int32) -> Int32;

public native func NcMapGetNodePolyVertX(nodeId: Int32, vertIdx: Int32) -> Float;

public native func NcMapGetNodePolyVertY(nodeId: Int32, vertIdx: Int32) -> Float;

public native func NcMapGetNodeFlags(nodeId: Int32) -> Uint32;

public native func NcMapGetNodeIconPart(nodeId: Int32) -> String;

public native func NcMapSetVisualMode(mode: Int32) -> Void;

public native func NcMapGetVisualMode() -> Int32;

public native func NcMapGetNodeModeColorRgba(nodeId: Int32, mode: Int32) -> Uint32;

public native func NcMapGetNodeTooltipTitle(nodeId: Int32) -> String;

public native func NcMapGetNodeTooltipDesc(nodeId: Int32) -> String;

public native func NcMapGetNodeInspectorBody(nodeId: Int32) -> String;

public native func NcMapGetNodeActionMask(nodeId: Int32) -> Uint32;

public native func NcMapGetPlayerFactionId() -> Int32;

public native func NcMapActionAssault(nodeId: Int32, gameSeconds: Int32) -> String;

public native func NcMapActionFileClaim(nodeId: Int32, gameSeconds: Int32) -> String;

public native func NcMapActionCovertOp(nodeId: Int32, opKind: Int32, tier: Int32, gameSeconds: Int32) -> String;

public native func NcMapActionAdjustLoyalty(nodeId: Int32, deltaEddies: Int32) -> String;

// C6 Faction-Exclusive 3-Tier Special Tech Tree bindings
public native func NcSpecialTechGetTrackCode(factionId: Int32) -> String;

public native func NcSpecialTechGetTrackName(factionId: Int32) -> String;

public native func NcSpecialTechGetUnlockedTier(factionId: Int32) -> Int32;

public native func NcSpecialTechGetFundedTier(factionId: Int32) -> Int32;

public native func NcSpecialTechGetProgress(factionId: Int32) -> Float;

public native func NcSpecialTechIsFocused(factionId: Int32) -> Bool;

public native func NcSpecialTechGetTierName(trackCode: String, tier: Int32) -> String;

public native func NcSpecialTechGetTierDesc(trackCode: String, tier: Int32) -> String;

public native func NcSpecialTechGetTierResearchCost(trackCode: String, tier: Int32) -> Float;

public native func NcSpecialTechGetTierEddiesCost(trackCode: String, tier: Int32) -> Int64;

public native func NcSpecialTechGetTierPrereqSummary(trackCode: String, tier: Int32) -> String;

public native func NcSpecialTechGetTierCapabilityTag(trackCode: String, tier: Int32) -> String;

public native func NcSpecialTechHasCapability(factionId: Int32, capabilityTag: String) -> Bool;

public native func NcSpecialTechGetPlayerTrackCount() -> Int32;

public native func NcSpecialTechGetPlayerTrackCode(index: Int32) -> String;

public native func NcSpecialTechGetPlayerTrackName(index: Int32) -> String;

public native func NcSpecialTechAssignPlayerTrack(factionId: Int32, trackCode: String) -> Bool;

public native func NcSpecialTechFundNextTier(factionId: Int32, gameSeconds: Int32) -> String;

public native func NcSpecialTechSetFocus(factionId: Int32, focusSpecial: Bool) -> Bool;

// Ascendancy Hub
public native func NcHubMarketSession(gameSeconds: Int32) -> String;

public native func NcHubTickerKind(index: Int32) -> String;

// Returns "<cashDelta>|<message>"; apply cashDelta to V's real wallet (see Gameplay/MarketWallet.reds).
public native func NcHubPlaceOrder(
  symbol: String,
  side: Int32,
  shares: Int32,
  gameSeconds: Int32,
  realEddies: Int64
) -> String;

public native func NcHubMarketEscrow() -> Int64;

public native func NcWorldSimDrainCashSettlement() -> Int64;

public native func NcHubFactionName(factionId: Int32) -> String;

public native func NcContractGetExpiresInSec(contractId: Int32, gameSeconds: Int32) -> Int32;

public native func NcHubContractPerformanceBonus(contractId: Int32) -> Float;

public native func NcHubAcceptContract(contractId: Int32, gameSeconds: Int32) -> String;

public native func NcHubCanLead() -> Bool;

public native func NcHubRank() -> Int32;

public native func NcHubRankSummary() -> String;

public native func NcHubControlledNodes() -> Int32;

public native func NcHubLedger() -> array<String>;

public native func NcHubDealIds() -> array<Int32>;

public native func NcHubDealDescription(id: Int32) -> String;

public native func NcHubCancelDeal(id: Int32, gameSeconds: Int32) -> Bool;

public native func NcHubResearch(category: Int32) -> Vector4;

public native func NcHubSetResearch(category: Int32) -> Bool;

public native func NcHubSupply() -> String;

public native func NcHubCityShares() -> Vector3;

public native func NcHubLobby(party: Int32, useInfluence: Bool) -> String;

// City Hall office: [mayor, party, deputy, top backers, aura, claim approval tier].
public native func NcHubCityOffice() -> array<String>;

// Next Election: [countdown, cycle, then name / party / backer chips for each party].
public native func NcHubCityElection() -> array<String>;

public native func NcHubCityPlayerEndorsement() -> Int32;

public native func NcHubCityEndorse(party: Int32, gameSeconds: Int32) -> String;

public native func NcHubCityCanMobilize() -> Bool;

public native func NcHubCityMobilize(party: Int32, gameSeconds: Int32) -> String;

// Active City Policies: [code, name, sponsor, days left, summary] per policy.
public native func NcHubCityActivePolicies() -> array<String>;

// City Policy picker: [code, name, category, favored, terms, summary, status] per policy.
public native func NcHubCityPolicyCatalogue() -> array<String>;

public native func NcHubCityEnactPolicy(policyCode: String, gameSeconds: Int32) -> String;

public native func NcHubCityRepealPolicy(policyCode: String, gameSeconds: Int32) -> String;

public native func NcHubBlocIds() -> array<Int32>;

public native func NcHubBlocDescription(id: Int32) -> String;

public native func NcHubBlocSatisfaction(id: Int32) -> Float;

public native func NcHubBlocStanding(id: Int32) -> Int32;

public native func NcHubFactionStanding(factionId: Int32) -> Int32;

public native func NcHubFactionStandingTier(factionId: Int32) -> String;

public native func NcHubMinEnlistStanding() -> Int32;

public native func NcHubCivilWar() -> String;

public native func NcHubPolicies() -> array<String>;

public native func NcHubAdoptPolicy(code: String, gameSeconds: Int32) -> String;

public native func NcHubRivalFactions() -> array<Int32>;

public native func NcHubRelation(other: Int32) -> String;

public native func NcHubDiplomacy(other: Int32, breakPact: Bool, gameSeconds: Int32) -> String;

public native func NcHubPenetration(target: Int32) -> Float;

public native func NcHubVisibility(target: Int32) -> Int32;

public native func NcHubWiretapIds() -> array<Int32>;

public native func NcHubWiretapDescription(id: Int32) -> String;

public native func NcHubPurgeWiretap(id: Int32, gameSeconds: Int32) -> Bool;

public native func NcHubActiveOps() -> array<String>;

public native func NcHubTargetNodes(target: Int32) -> array<Int32>;

public native func NcHubOpPreview(node: Int32, kind: Int32, tier: Int32) -> String;

public native func NcHubLaunchOp(node: Int32, kind: Int32, tier: Int32, gameSeconds: Int32) -> String;

public native func NcHubLobbyCost(useInfluence: Bool) -> Int32;

public native func NcHubContractObjective(contractId: Int32) -> String;

public native func NcHubOverviewFactions() -> array<Int32>;

public native func NcHubFactionTechTiers(factionId: Int32) -> array<Int32>;

public native func NcHubFactionResearchTarget(factionId: Int32) -> Int32;

// Contract runner bridge (Milestone 2). NcContractComplete returns the eddies to credit
// to V's wallet directly. Objectives are an accepted contract (contractId > 0) or a
// standalone in-world covert op (contractId = 0, opId > 0).
public native func NcRunnerContractIds() -> array<Int32>;

public native func NcRunnerInWorldOpIds() -> array<Int32>;

// neon::sim::ObjectiveMode, or -1 when the objective is gone.
public native func NcRunnerObjectiveMode(contractId: Int32, opId: Int32) -> Int32;

public native func NcRunnerObjectiveNode(contractId: Int32, opId: Int32) -> Int32;

// neon::sim::BattleVerdict of the contract's linked sim battle.
public native func NcRunnerContractVerdict(contractId: Int32) -> Int32;

public native func NcRunnerOpTitle(opId: Int32) -> String;

// The objective waypoint (boss seat, staging, terminal, informant post or area); W = area radius,
// all zero when unknown.
public native func NcRunnerObjectivePoint(contractId: Int32, opId: Int32) -> Vector4;

// neon::sim::ContractKind of the objective (standalone ops report their mapped kind), -1 when gone.
public native func NcRunnerObjectiveSubtype(contractId: Int32, opId: Int32) -> Int32;

public native func NcRunnerNodeBossGeneration(nodeId: Int32) -> Int32;

public native func NcRunnerNodeInformantGeneration(nodeId: Int32) -> Int32;

// Empty string on success, otherwise the reason it was refused.
public native func NcEspionageResolveInWorldOp(opId: Int32, success: Bool, discovered: Bool, gameSeconds: Int32) -> String;

// P-06 NCPD criminal bounty bridge (Gameplay/BountyEncounterSystem.reds). The sim owns the
// warrant; the encounter system spawns the live slice from the plan the plugin builds.
public native func NcBountyActiveIds() -> array<Int32>;

public native func NcContractIsBounty(contractId: Int32) -> Bool;

// Site anchor in XYZ and the site radius in W; W = 0 when the warrant has no loaded site.
public native func NcBountyGetSitePoint(contractId: Int32) -> Vector4;

// Builds (or deterministically rebuilds) the encounter plan; returns its slot count. Slot 0 is the target.
public native func NcBountyBuildPlan(contractId: Int32) -> Int32;

public native func NcBountyClearPlan(contractId: Int32) -> Void;

public native func NcBountyForgetAll() -> Void;

public native func NcBountyGetSlotRecordId(contractId: Int32, slotIndex: Int32) -> String;

public native func NcBountyGetSlotPowerLevel(contractId: Int32, slotIndex: Int32) -> Int32;

// 0 = boss seat (the target), 1 = post, 2 = patrol.
public native func NcBountyGetSlotAssignment(contractId: Int32, slotIndex: Int32) -> Int32;

public native func NcBountyGetSlotPos(contractId: Int32, slotIndex: Int32) -> Vector4;

public native func NcBountyGetSlotSpotRef(contractId: Int32, slotIndex: Int32) -> String;

public native func NcBountyGetSlotPatrolCount(contractId: Int32, slotIndex: Int32) -> Int32;

public native func NcBountyGetSlotPatrolPoint(contractId: Int32, slotIndex: Int32, pointIndex: Int32) -> Vector4;

public native func NcBountyBindEntity(entityHash: Uint64, contractId: Int32, slotIndex: Int32) -> Void;

public native func NcBountyUnbindEntity(entityHash: Uint64) -> Void;

public native func NcBountyIsEntity(entityHash: Uint64) -> Bool;

// Live and in-flight bounty units; they share the garrison's live-unit ceiling.
public native func NcBountyBoundUnitCount() -> Int32;

// Closes an accepted warrant; returns the eddies to credit to V's wallet (0 when refused).
public native func NcBountyComplete(contractId: Int32, fullSiteClear: Bool, kills: Int32, gameSeconds: Int32) -> Int64;

public native func NcBountyGetStreetCred(contractId: Int32) -> Int32;

public native func NcBountyGetClearBonus(contractId: Int32) -> Int64;

public native func NcBountyGetTargetName(contractId: Int32) -> String;

public native func NcBountyGetLocation(contractId: Int32) -> String;

public native func NcBountyGetBoardLine(contractId: Int32) -> String;

public native func NcBountySetPlayerPos(x: Float, y: Float, z: Float) -> Void;

// Founding Overhaul, Personal City Hall Favor, Capital Injection & Captain Secession
public native func NcWorldSimGetFoundingMinStreetCred(isCorporation: Bool) -> Int32;

public native func NcWorldSimGetCorpBuyoutFee() -> Int32;

public native func NcWorldSimGetPersonalCityHallFavor() -> Float;

public native func NcWorldSimGetPersonalCityHallMinCharterFavor() -> Float;

public native func NcWorldSimGetPersonalLobbyRemainingToday(gameSeconds: Int32) -> Float;

public native func NcWorldSimPersonalLobbyCityHall(eddiesAmount: Int64, playerEddies: Int64, gameSeconds: Int32) -> String;

public native func NcWorldSimGetVisualStyleCount() -> Int32;

public native func NcWorldSimGetVisualStyleKey(index: Int32) -> String;

public native func NcWorldSimGetVisualStyleName(index: Int32) -> String;

public native func NcWorldSimGetFoundingCandidateNodes() -> array<Int32>;

public native func NcWorldSimGetFactionEmblemKey(factionId: Int32) -> String;

public native func NcWorldSimGetFactionVisualStyleKey(factionId: Int32) -> String;

public native func NcWorldSimGetFactionDoctrineKey(factionId: Int32) -> String;

public native func NcWorldSimGetFactionGraceDaysRemaining(factionId: Int32, gameSeconds: Int32) -> Int32;

public native func NcWorldSimFoundOrgFull(
  displayName: String,
  ticker: String,
  isCorporation: Bool,
  targetNodeId: Int32,
  corpHqBuyout: Bool,
  techTrack: String,
  visualStyle: String,
  colorRgba: Uint32,
  emblemKey: String,
  doctrineKey: String,
  streetCred: Int32,
  playerEddies: Int64,
  gameSeconds: Int32
) -> String;

public native func NcWorldSimCustomizeOrgIdentity(visualStyle: String, colorRgba: Uint32, emblemKey: String) -> String;

public native func NcWorldSimCanInjectCapital() -> Bool;

public native func NcWorldSimInjectPersonalCapital(eddiesAmount: Int64, playerEddies: Int64, gameSeconds: Int32) -> String;

public native func NcWorldSimCanSecede() -> Bool;

public native func NcWorldSimGetPlayerLedBlocName() -> String;

public native func NcWorldSimSecedeBloc(
  displayName: String,
  ticker: String,
  isCorporation: Bool,
  techTrack: String,
  visualStyle: String,
  colorRgba: Uint32,
  emblemKey: String,
  doctrineKey: String,
  gameSeconds: Int32
) -> String;

// Diplomacy actions bridge (ISS-14): pacts, peace, alliances.
public native func NcHubHasPact(other: Int32) -> Bool;

public native func NcHubProposePact(other: Int32, gameSeconds: Int32) -> String;

public native func NcHubProposePeace(other: Int32, gameSeconds: Int32) -> String;

public native func NcHubProposeAlliance(other: Int32, gameSeconds: Int32) -> String;

// Living Night City Comms & NCPD Bounty Scanner Sync bridge
public native func NcBountyGetTargetContractByEntity(entityHash: Uint64) -> Int32;

public native func NcBountyGetTier(contractId: Int32) -> Int32;

public native func NcBountyGetRewardEddies(contractId: Int32) -> Int32;

public native func NcBountyGetCharges(contractId: Int32) -> array<String>;

public native func NcCommsPopPendingToast() -> Int32;

public native func NcCommsGetUnreadCount() -> Int32;

public native func NcCommsGetThreadIds() -> array<Int32>;

public native func NcCommsGetThreadMeta(threadId: Int32) -> array<String>;

public native func NcCommsGetThreadAccentRgba(threadId: Int32) -> Uint32;

public native func NcCommsGetThreadMessageIds(threadId: Int32) -> array<Int32>;

public native func NcCommsGetMessageFields(messageId: Int32) -> array<String>;

public native func NcCommsGetMessageAccentRgba(messageId: Int32) -> Uint32;

public native func NcCommsGetMessageGameSeconds(messageId: Int32) -> Int32;

public native func NcCommsMarkThreadRead(threadId: Int32) -> Bool;

public native func NcCommsMarkAllRead() -> Void;

public native func NcCommsEmitRaceBriefing(
  raceId: Int32,
  raceName: String,
  raceMode: String,
  category: String,
  district: String,
  rivalName: String,
  rivalCar: String,
  buyIn: Int64,
  reward: Int64,
  laps: Int32,
  checkpoints: Int32,
  gameSeconds: Int32
) -> Int32;

public native func NcCommsEmitRaceOutcome(
  raceId: Int32,
  raceName: String,
  raceMode: String,
  district: String,
  rivalName: String,
  rivalCar: String,
  buyIn: Int64,
  reward: Int64,
  won: Bool,
  place: Int32,
  payout: Int64,
  takedowns: Int32,
  gameSeconds: Int32
) -> Int32;

// Street Racing bridge
public native func NcRaceGetTrackCount() -> Int32;

public native func NcRaceGetTrackId(trackIdx: Int32) -> String;

public native func NcRaceGetTrackName(trackIdx: Int32) -> String;

public native func NcRaceGetTrackDistrict(trackIdx: Int32) -> String;

public native func NcRaceGetTrackEntryFee(trackIdx: Int32) -> Int32;

public native func NcRaceGetTrackLengthM(trackIdx: Int32) -> Float;

public native func NcRaceGetTrackStartPos(trackIdx: Int32) -> Vector4;

public native func NcRaceFindNearestStart(x: Float, y: Float, z: Float) -> Int32;

public native func NcRaceStart(trackIdx: Int32, playerWalletEddies: Int64) -> Int32;

public native func NcRaceGetStartError() -> String;

public native func NcRaceAbort(reason: String) -> Bool;

public native func NcRaceResetToIdle() -> Void;

public native func NcRaceClearSession() -> Void;

public native func NcRaceUpdateRival(rivalIdx: Int32, x: Float, y: Float, z: Float, ready: Bool, alive: Bool) -> Void;

public native func NcRaceStep(dtSec: Float, px: Float, py: Float, pz: Float, inVehicle: Bool) -> Uint32;

public native func NcRaceGetPhase() -> Int32;

public native func NcRaceGetActiveTrackIndex() -> Int32;

public native func NcRaceGetActiveTrackName() -> String;

public native func NcRaceGetCountdownSec() -> Float;

public native func NcRaceGetGoBannerSec() -> Float;

public native func NcRaceGetElapsedSec() -> Float;

public native func NcRaceGetFormattedTime() -> String;

public native func NcRaceGetPlayerPosition() -> Int32;

public native func NcRaceGetTotalRacers() -> Int32;

public native func NcRaceGetPlayerCheckpoint() -> Int32;

public native func NcRaceGetTotalCheckpoints() -> Int32;

public native func NcRaceGetActiveCheckpointPos() -> Vector4;

public native func NcRaceGetPlayerDistToNextCp() -> Float;

public native func NcRaceIsWrongWay() -> Bool;

public native func NcRaceIsOffTrack() -> Bool;

public native func NcRaceGetOutOfVehicleRemSec() -> Float;

public native func NcRaceGetRecoveryPos() -> Vector4;

public native func NcRaceGetRecoveryYaw() -> Float;

public native func NcRaceGetRivalCount() -> Int32;

public native func NcRaceGetRivalVehicleRecord(rivalIdx: Int32) -> String;

public native func NcRaceGetRivalDriverRecord(rivalIdx: Int32) -> String;

public native func NcRaceGetRivalGridPos(rivalIdx: Int32) -> Vector4;

public native func NcRaceGetRivalGridYaw(rivalIdx: Int32) -> Float;

public native func NcRaceGetRivalLookaheadPos(rivalIdx: Int32) -> Vector4;

public native func NcRaceGetRivalLookaheadSpeed(rivalIdx: Int32) -> Float;

public native func NcRaceGetRivalLookaheadMinSpeed(rivalIdx: Int32) -> Float;

public native func NcRaceGetRivalClearTraffic(rivalIdx: Int32) -> Bool;

public native func NcRaceGetRivalFinished(rivalIdx: Int32) -> Bool;

public native func NcRaceGetFinishPlace() -> Int32;

public native func NcRaceGetFinishPayout() -> Int32;

public native func NcRaceGetFinishStreetCred() -> Int32;

public native func NcRaceGetFinishIsNewBest() -> Bool;

public native func NcRaceGetFinishTimeFormatted() -> String;

public native func NcRaceGetFinishBestFormatted() -> String;

public native func NcRaceGetAbortReason() -> String;

public native func NcRaceResetPlayerSample() -> Void;

public native func NcRaceRestoreBestTime(trackIdx: Int32, seconds: Float) -> Void;

public native func NcRaceFormatTime(seconds: Float) -> String;

public native func NcRaceGetTrackTopPrize(trackIdx: Int32) -> Int32;

public native func NcRaceGetGuidePosition() -> Vector4;

// Street Racing event catalog, lap guidance and rivalry integration.
public native func NcRaceGetTrackMode(trackIdx: Int32) -> Int32;

public native func NcRaceGetTrackLaps(trackIdx: Int32) -> Int32;

public native func NcRaceGetTrackModeBadge(trackIdx: Int32) -> String;

public native func NcRaceGetTrackRivalSummary(trackIdx: Int32) -> String;

public native func NcRaceGetTrackPrize(trackIdx: Int32, place: Int32) -> Int32;

public native func NcRaceGetActiveModeName() -> String;

public native func NcRaceGetActiveRivalSummary() -> String;

public native func NcRaceGetLastCompletedEvent() -> String;

public native func NcRaceGetPlayerLap() -> Int32;

public native func NcRaceGetUpcomingTurnName() -> String;

public native func NcRaceGetUpcomingTurn() -> Int32;

public native func NcRaceGetNextCheckpointPos() -> Vector4;

public native func NcRaceGetRivalGunnerRecord(rivalIdx: Int32) -> String;

public native func NcRaceRecordRivalWreck(rivalIdx: Int32) -> Void;

public native func NcRaceGetTakedowns() -> Int32;

public native func NcRaceGetCompletedEventSequence() -> Uint32;

public native func NcRaceGetUpcomingTurnDistanceM() -> Float;

