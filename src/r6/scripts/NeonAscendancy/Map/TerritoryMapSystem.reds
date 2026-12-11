module NeonAscendancy.Map

import NeonAscendancy.Core.*
import NeonAscendancy.Gameplay.*
import NeonAscendancy.UI.*

// Thin map adapter registering the 123 WorldSim territory node pins, 4 invisible
// homography calibration anchor pins, faction HQ markers, and the active combat
// mission waypoint. All ownership, map-mode color, tooltip, and pin-id lookup
// state lives in C++ so WorldMap UI controllers never rely on global GetGameInstance().
public class NeonAscendancy_TerritoryMapSystem extends ScriptableSystem {
  private let m_pinsRegistered: Bool;
  private let m_nodePinIds: array<Uint64>;
  private let m_anchorPinIds: array<Uint64>;
  private let m_hasMissionPin: Bool;
  private let m_missionPinId: NewMappinID;
  private let m_missionPinSubTerritory: Int32;

  public func OnDetach() -> Void {
    this.ClearAllPins();
  }

  public final func SyncAllPins() -> Void {
    const game = this.GetGameInstance();
    if !GameInstance.IsValid(game) {
      return;
    }
    if !this.m_pinsRegistered {
      this.RegisterTerritoryNodePins(game);
    }
    this.SyncMissionWaypoint(game);
  }

  public final func SyncMissionWaypoint(game: GameInstance) -> Void {
    let ms = GameInstance.GetMappinSystem(game);
    if !IsDefined(ms) {
      return;
    }
    const activeId = NcGetActiveMissionId();
    const targetSt = NcGetActiveMissionSubTerritoryId();
    if activeId <= 0 || targetSt <= 0 {
      if this.m_hasMissionPin {
        ms.UnregisterMappin(this.m_missionPinId);
        this.m_hasMissionPin = false;
        this.m_missionPinSubTerritory = 0;
      }
      return;
    }
    if this.m_hasMissionPin && this.m_missionPinSubTerritory == targetSt {
      return;
    }
    if this.m_hasMissionPin {
      ms.UnregisterMappin(this.m_missionPinId);
      this.m_hasMissionPin = false;
    }
    let data: MappinData;
    data.mappinType = t"Mappins.QuestStaticMappinDefinition";
    data.variant = gamedataMappinVariant.CustomPositionVariant;
    data.active = true;
    data.visibleThroughWalls = true;
    data.debugCaption = "NA_RAID";
    const pos = Vector4(
      NcGetActiveMissionTargetX(),
      NcGetActiveMissionTargetY(),
      NcGetActiveMissionTargetZ() + 1.5,
      1.0
    );
    this.m_missionPinId = ms.RegisterMappin(data, pos);
    ms.SetMappinActive(this.m_missionPinId, true);
    this.m_missionPinSubTerritory = targetSt;
    this.m_hasMissionPin = true;
  }

  public final func ClearAllPins() -> Void {
    const game = this.GetGameInstance();
    if GameInstance.IsValid(game) {
      let ms = GameInstance.GetMappinSystem(game);
      if IsDefined(ms) {
        for rawId in this.m_nodePinIds {
          let id: NewMappinID;
          id.value = rawId;
          ms.UnregisterMappin(id);
        }
        for rawAnchorId in this.m_anchorPinIds {
          let aid: NewMappinID;
          aid.value = rawAnchorId;
          ms.UnregisterMappin(aid);
        }
        if this.m_hasMissionPin {
          ms.UnregisterMappin(this.m_missionPinId);
        }
      }
    }
    ArrayClear(this.m_nodePinIds);
    ArrayClear(this.m_anchorPinIds);
    NcMapClearNodePins();
    NcClearControlCenterPins();
    NcClearFactionHqPins();
    this.m_pinsRegistered = false;
    this.m_hasMissionPin = false;
    this.m_missionPinSubTerritory = 0;
  }

  private final func RegisterTerritoryNodePins(game: GameInstance) -> Void {
    let ms = GameInstance.GetMappinSystem(game);
    if !IsDefined(ms) {
      return;
    }
    const count = NcMapGetNodeCount();
    if count <= 0 {
      return;
    }
    NcMapClearNodePins();
    NcClearControlCenterPins();
    NcClearFactionHqPins();
    ArrayClear(this.m_nodePinIds);
    ArrayClear(this.m_anchorPinIds);

    let i = 0;
    while i < count {
      const nodeId = NcMapGetNodeIdByIndex(i);
      if nodeId > 0 {
        let data: MappinData;
        data.mappinType = t"Mappins.DropPointStaticMappin";
        data.variant = gamedataMappinVariant.ServicePointDropPointVariant;
        data.active = true;
        data.visibleThroughWalls = false;
        data.debugCaption = s"NA_NODE_\(nodeId)";
        const pos = Vector4(
          NcGarrisonGetNodeAreaX(nodeId),
          NcGarrisonGetNodeAreaY(nodeId),
          NcGarrisonGetNodeAreaZ(nodeId) + 1.0,
          1.0
        );
        const pinId = ms.RegisterMappin(data, pos);
        ms.SetMappinActive(pinId, true);
        ArrayPush(this.m_nodePinIds, pinId.value);
        NcMapBindNodePin(pinId.value, nodeId);
      }
      i += 1;
    }

    // 4 invisible world-plane calibration anchors for the exact 3x3 homography.
    let a = 0;
    while a < 4 {
      let adata: MappinData;
      adata.mappinType = t"Mappins.DropPointStaticMappin";
      adata.variant = gamedataMappinVariant.ServicePointDropPointVariant;
      adata.active = true;
      adata.visibleThroughWalls = false;
      adata.debugCaption = s"NA_ANCHOR_\(a)";
      const apos = Vector4(NcMapGetAnchorWorldX(a), NcMapGetAnchorWorldY(a), 25.0, 1.0);
      const apinId = ms.RegisterMappin(adata, apos);
      ms.SetMappinActive(apinId, true);
      ArrayPush(this.m_anchorPinIds, apinId.value);
      NcMapBindAnchorPin(apinId.value, a);
      a += 1;
    }

    this.m_pinsRegistered = true;
    NcLogInfo(
      s"TerritoryMap: registered \(ArraySize(this.m_nodePinIds)) node pins + \(ArraySize(this.m_anchorPinIds)) homography anchors"
    );
  }
}

public func NeonAscendancy_ResolvePinNodeId(mappin: wref<IMappin>) -> Int32 {
  if !IsDefined(mappin) {
    return 0;
  }
  const pinId = mappin.GetNewMappinID();
  return NcMapLookupNodePin(pinId.value);
}

public func NeonAscendancy_ResolvePinAnchorIdx(mappin: wref<IMappin>) -> Int32 {
  if !IsDefined(mappin) {
    return -1;
  }
  const pinId = mappin.GetNewMappinID();
  return NcMapLookupAnchorPin(pinId.value);
}

public func NeonAscendancy_IsNeonNodePin(mappin: wref<IMappin>) -> Bool {
  return NeonAscendancy_ResolvePinNodeId(mappin) > 0;
}

public func NeonAscendancy_IsNeonAnchorPin(mappin: wref<IMappin>) -> Bool {
  return NeonAscendancy_ResolvePinAnchorIdx(mappin) >= 0;
}

public func NeonAscendancy_IsNeonPin(mappin: wref<IMappin>) -> Bool {
  return NeonAscendancy_IsNeonNodePin(mappin) || NeonAscendancy_IsNeonAnchorPin(mappin);
}

private func NeonAscendancy_ShouldHideWorldMapPin(mappin: wref<IMappin>) -> Bool {
  if !IsDefined(mappin) || !NcIsSanitizerActive() {
    return false;
  }
  if NeonAscendancy_IsNeonPin(mappin)
    || IsDefined(NeonAscendancy_GetContractPin(mappin)) {
    return false;
  }
  return NcIsSuppressedVanillaMappinVariant(EnumInt(mappin.GetVariant()));
}

@addField(BaseWorldMapMappinController)
private let NeonAscendancy_cachedColor: Uint32;

@addField(BaseWorldMapMappinController)
private let NeonAscendancy_cachedFlags: Uint32;

@addField(BaseWorldMapMappinController)
private let NeonAscendancy_customAtlasBound: Bool;

@addField(BaseWorldMapMappinController)
private let NeonAscendancy_originalIconOpacity: Float;

private func NeonAscendancy_ShouldShowTerritoryPins() -> Bool {
  return NcMapGetVisualMode() != 2;
}

@addMethod(BaseWorldMapMappinController)
private final func NeonAscendancy_ApplyTerritoryPinVisibility() -> Void {
  let show = NeonAscendancy_ShouldShowTerritoryPins();
  let root = this.GetRootWidget();
  this.isVisibleInFilterAndZoom = show;
  if IsDefined(root) {
    root.SetVisible(show);
    root.SetOpacity(show ? 1.0 : 0.0);
    root.SetInteractive(show);
  }
}

@addMethod(BaseWorldMapMappinController)
public final func NeonAscendancy_RefreshNodePinVisual(force: Bool) -> Void {
  let mappin = this.GetMappin();
  const nodeId = NeonAscendancy_ResolvePinNodeId(mappin);
  if nodeId <= 0 {
    return;
  }
  this.NeonAscendancy_ApplyTerritoryPinVisibility();
  const flags = NcMapGetNodeFlags(nodeId);
  const rgba = NcMapGetNodeModeColorRgba(nodeId, -1);
  if !force
    && rgba == this.NeonAscendancy_cachedColor
    && flags == this.NeonAscendancy_cachedFlags {
    return;
  }
  this.NeonAscendancy_cachedColor = rgba;
  this.NeonAscendancy_cachedFlags = flags;

  let icon = inkWidgetRef.Get(this.iconWidget);
  if !IsDefined(icon) {
    return;
  }
  if !this.NeonAscendancy_customAtlasBound {
    this.NeonAscendancy_originalIconOpacity = icon.GetOpacity();
    inkImageRef
      .SetAtlasResource(this.iconWidget, r"mod\\neon_ascendancy\\ui\\map_icons.inkatlas");
    this.NeonAscendancy_customAtlasBound = true;
  }
  inkImageRef
    .SetTexturePart(this.iconWidget, StringToName(NcMapGetNodeIconPart(nodeId)));
  icon.UnbindProperty(n"opacity");
  icon.SetOpacity(1.0);
  icon.UnbindProperty(n"tintColor");
  // Lift dark faction colors on the glyph without changing the map's zone colors.
  const r = Cast<Float>(rgba / 16777216u & 255u) / 255.0;
  const g = Cast<Float>(rgba / 65536u & 255u) / 255.0;
  const b = Cast<Float>(rgba / 256u & 255u) / 255.0;
  const lift = 0.28;
  icon
    .SetTintColor(HDRColor(LerpF(lift, r, 1.0), LerpF(lift, g, 1.0), LerpF(lift, b, 1.0), 1.0));
}

private func NeonAscendancy_ShouldShowContractPin(pin: wref<NeonAscendancy_ContractPin>) -> Bool {
  return pin.IsActive()
    && pin.groupLeader == pin.contractId
    && (pin.tracked || NcMapGetVisualMode() == 2);
}

// Log only the first pass of each pin callback per controller.
@addField(BaseWorldMapMappinController)
private let m_naPinDiag: Uint32;

@addMethod(BaseWorldMapMappinController)
private final func NeonAscendancy_TraceFirstPinPass(bit: Uint32, stage: String) -> Bool {
  if (this.m_naPinDiag & bit) != 0u || !NcIsSanitizerActive() {
    return false;
  }
  this.m_naPinDiag |= bit;
  NcLogInfo(s"ContractMapDiag: pin \(stage) begin");
  return true;
}

@addField(BaseWorldMapMappinController)
private let m_naContractBadge: wref<inkText>;

@addMethod(BaseWorldMapMappinController)
public final func NeonAscendancy_RefreshContractPin() -> Void {
  let root = this.GetRootWidget();
  if !IsDefined(root) {
    return;
  }
  let pin = NeonAscendancy_GetContractPin(this.GetMappin());
  if !IsDefined(pin) || pin.contractId <= 0 {
    if IsDefined(this.m_naContractBadge) {
      this.m_naContractBadge.SetVisible(false);
    }
    return;
  }
  let show = NeonAscendancy_ShouldShowContractPin(pin);
  this.isVisibleInFilterAndZoom = show;
  root.SetVisible(show);
  root.SetInteractive(show);
  root.SetOpacity(show ? pin.tracked ? 1.0 : 0.68 : 0.0);
  if inkWidgetRef.IsValid(this.playerTrackedWidget) {
    inkWidgetRef.SetVisible(this.playerTrackedWidget, show && pin.tracked);
  }
  if show && pin.groupCount > 1 && !IsDefined(this.m_naContractBadge) {
    let parent = root as inkCompoundWidget;
    if IsDefined(parent) {
      let badge = UiText("", 19, UiGold(), 0.0, true);
      UiPosition(badge, 22.0, -10.0);
      badge.Reparent(parent);
      this.m_naContractBadge = badge;
    }
  }
  if IsDefined(this.m_naContractBadge) {
    this.m_naContractBadge.SetVisible(show && pin.groupCount > 1);
    this.m_naContractBadge.SetText(ToString(pin.groupCount));
  }
}

@wrapMethod(BaseWorldMapMappinController)
private final func GetDesiredOpacityAndInteractivity(out opacity: Float, out interactive: Bool) -> Void {
  let trace = this.NeonAscendancy_TraceFirstPinPass(1u, "filter");
  wrappedMethod(opacity, interactive);
  let mappin = this.GetMappin();
  if trace {
    NcLogInfo("ContractMapDiag: pin filter script data begin");
  }
  let pinData = NeonAscendancy_GetContractPin(mappin);
  if trace {
    NcLogInfo("ContractMapDiag: pin filter script data end");
  }
  let pin = pinData;
  if IsDefined(pin) && pin.contractId > 0 {
    interactive = NeonAscendancy_ShouldShowContractPin(pin);
    opacity = (interactive ? pin.tracked ? 1.0 : 0.68 : 0.0);
    this.isVisibleInFilterAndZoom = interactive;
    return;
  }
  if NeonAscendancy_IsNeonAnchorPin(mappin) {
    // Keep anchor pins projected by the engine at every zoom, but invisible and non-clickable.
    opacity = 0.0;
    interactive = false;
    this.isVisibleInFilterAndZoom = true;
    return;
  }
  if NeonAscendancy_IsNeonNodePin(mappin) {
    interactive = NeonAscendancy_ShouldShowTerritoryPins();
    opacity = (interactive ? 1.0 : 0.0);
    this.isVisibleInFilterAndZoom = interactive;
    return;
  }
  if NeonAscendancy_ShouldHideWorldMapPin(mappin) {
    opacity = 0.0;
    interactive = false;
    this.isVisibleInFilterAndZoom = false;
  }
}

@wrapMethod(BaseWorldMapMappinController)
protected func UpdateVisibility() -> Void {
  let trace = this.NeonAscendancy_TraceFirstPinPass(2u, "visibility");
  wrappedMethod();
  let mappin = this.GetMappin();
  if trace {
    NcLogInfo("ContractMapDiag: pin visibility script data begin");
  }
  let pinData: ref<NeonAscendancy_ContractPin>;
  if !NeonAscendancy_IsNeonPin(mappin) {
    pinData = NeonAscendancy_GetContractPin(mappin);
  }
  if trace {
    NcLogInfo("ContractMapDiag: pin visibility script data end");
  }
  let root = this.GetRootWidget();
  if !IsDefined(root) {
    return;
  }
  if IsDefined(pinData) {
    this.NeonAscendancy_RefreshContractPin();
    return;
  }
  if NeonAscendancy_IsNeonAnchorPin(mappin) {
    root.SetVisible(true);
    root.SetOpacity(0.0);
    root.SetInteractive(false);
    return;
  }
  if NeonAscendancy_IsNeonNodePin(mappin) {
    this.NeonAscendancy_ApplyTerritoryPinVisibility();
    return;
  }
  if NeonAscendancy_ShouldHideWorldMapPin(mappin) {
    root.SetVisible(false);
    root.SetOpacity(0.0);
    root.SetInteractive(false);
  }
}

@wrapMethod(BaseWorldMapMappinController)
protected func UpdateIcon() -> Void {
  let trace = this.NeonAscendancy_TraceFirstPinPass(4u, "icon");
  // Restore before vanilla resolves its part when a pooled controller changes pins.
  if this.NeonAscendancy_customAtlasBound
    && !NeonAscendancy_IsNeonNodePin(this.GetMappin()) {
    inkImageRef
      .SetAtlasResource(
        this.iconWidget,
        r"base\\gameplay\\gui\\common\\icons\\mappin_icons.inkatlas"
      );
    let icon = inkWidgetRef.Get(this.iconWidget);
    if IsDefined(icon) {
      icon.SetOpacity(this.NeonAscendancy_originalIconOpacity);
      icon.BindProperty(n"opacity", n"Mappin.Opacity");
      icon.BindProperty(n"tintColor", n"Mappin.IconColor");
    }
    this.NeonAscendancy_customAtlasBound = false;
  }
  wrappedMethod();
  let mappin = this.GetMappin();
  if trace {
    NcLogInfo("ContractMapDiag: pin icon script data begin");
  }
  let pinData = NeonAscendancy_GetContractPin(mappin);
  if trace {
    NcLogInfo("ContractMapDiag: pin icon script data end");
  }
  if IsDefined(pinData) {
    this.NeonAscendancy_RefreshContractPin();
    return;
  }
  if NeonAscendancy_IsNeonAnchorPin(mappin) {
    let aRoot = this.GetRootWidget();
    if IsDefined(aRoot) {
      aRoot.SetVisible(true);
      aRoot.SetOpacity(0.0);
      aRoot.SetInteractive(false);
    }
    return;
  }
  const nodeId = NeonAscendancy_ResolvePinNodeId(mappin);
  if nodeId <= 0 {
    if NeonAscendancy_ShouldHideWorldMapPin(mappin) {
      let hiddenRoot = this.GetRootWidget();
      if IsDefined(hiddenRoot) {
        hiddenRoot.SetVisible(false);
        hiddenRoot.SetOpacity(0.0);
        hiddenRoot.SetInteractive(false);
      }
    }
    return;
  }
  // Vanilla just replaced the part and tint binding, so always reapply our visual.
  this.NeonAscendancy_RefreshNodePinVisual(true);
}

@wrapMethod(WorldMapTooltipController)
public func SetData(
  const data: script_ref<WorldMapTooltipData>,
  menu: ref<WorldMapMenuGameController>
) -> Void {
  wrappedMethod(data, menu);
  let mappin = Deref(data).mappin;
  const nodeId = NeonAscendancy_ResolvePinNodeId(mappin);
  if nodeId <= 0 {
    return;
  }
  inkTextRef.SetText(this.m_titleText, NcMapGetNodeTooltipTitle(nodeId));
  inkWidgetRef.SetVisible(this.m_descText, true);
  inkTextRef.SetText(this.m_descText, NcMapGetNodeTooltipDesc(nodeId));
  inkWidgetRef.SetVisible(this.m_warningText, false);
  inkWidgetRef.SetVisible(this.m_threatLevelPanel, false);
  inkWidgetRef.SetVisible(this.m_fixerPanel, false);
  inkWidgetRef.SetVisible(this.m_travelCostContainer, false);
}

