module NeonAscendancy.Map

import NeonAscendancy.Core.*
import NeonAscendancy.Gameplay.*
import NeonAscendancy.UI.*
import NeonAscendancy.World.*

// World Map Pass 1 Strategic UI (docs/design/ui-architecture.md §1):
// 1. Filled bounded-Voronoi inkShape territory overlay inside EntityPreview
//    (above MapImage, below GPS/labels/pins), projected via 4-anchor homography.
// 2. Top Map Mode bar (Territory / Loyalty / Contracts & Ops / Polygons toggle)
// 3. Docked right-hand Tactical Node Inspector Drawer with live C++ WorldSim
//    actions (Assault, City Hall Claim, Covert Ops, Loyalty Spend, Track Waypoint).
@addField(WorldMapMenuGameController)
private let m_naLoggedFirstOverlayTick: Bool;

@addField(WorldMapMenuGameController)
private let m_naContractPicker: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naContractFocus: ref<UiFocusGroup>;

@addField(WorldMapMenuGameController)
private let m_naContractIds: array<Int32>;

@addField(WorldMapMenuGameController)
private let m_naRouteContract: Int32;

@addField(WorldMapMenuGameController)
private let m_naRouteAttempts: Int32;

@addField(WorldMapMenuGameController)
private let NeonAscendancy_focusNode: Int32;

@addField(WorldMapMenuGameController)
private let NeonAscendancy_focusAttempts: Int32;

@addField(WorldMapMenuGameController)
private let m_naPolyOverlay: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naPolyShapes: array<wref<inkShape>>;

@addField(WorldMapMenuGameController)
private let m_naPolyNodeIds: array<Int32>;

@addField(WorldMapMenuGameController)
private let m_naAnchorWidgets: array<wref<inkWidget>>;

@addField(WorldMapMenuGameController)
private let NeonAscendancy_projectedAnchors: array<Vector2>;

@addField(WorldMapMenuGameController)
private let m_naOverlayVisible: Bool;

@addField(WorldMapMenuGameController)
private let m_naLoggedProjection: Bool;

@addField(WorldMapMenuGameController)
private let m_naTickProxy: ref<inkAnimProxy>;

@addField(WorldMapMenuGameController)
private let m_naHeaderBar: wref<inkHorizontalPanel>;

@addField(WorldMapMenuGameController)
private let m_naModeBtnTerritory: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naModeBtnLoyalty: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naModeBtnOps: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naBtnPolygons: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naInspectorPanel: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naInspectorTitle: wref<inkText>;

@addField(WorldMapMenuGameController)
private let m_naInspectorBody: wref<inkText>;

@addField(WorldMapMenuGameController)
private let m_naInspectorStatus: wref<inkText>;

@addField(WorldMapMenuGameController)
private let m_naInspectorNodeId: Int32;

@addField(WorldMapMenuGameController)
private let NeonAscendancy_inspectorMinute: Int32;

@addField(WorldMapMenuGameController)
private let NeonAscendancy_mapPlayerFaction: Int32;

@addField(WorldMapMenuGameController)
private let m_naHeaderFocus: ref<UiFocusGroup>;

@addField(WorldMapMenuGameController)
private let m_naInspectorFocus: ref<UiFocusGroup>;

@addField(WorldMapMenuGameController)
private let m_naActiveFocus: ref<UiFocusGroup>;

@addField(WorldMapMenuGameController)
private let m_naPressedAction: CName;

@addField(WorldMapMenuGameController)
private let m_naHoveredSurface: wref<inkWidget>;

@addField(WorldMapMenuGameController)
private let m_naHintMode: Int32;

@addField(WorldMapMenuGameController)
private let m_naActAssault: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naActClaim: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naActWiretap: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naActSabotage: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naActUnrest: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naActLoyaltyUp: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naActLoyaltyDown: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naActTrack: wref<inkCanvas>;

private func NeonAscendancy_RgbaToHdr(rgba: Uint32, alphaScale: Float) -> HDRColor {
  const r = Cast<Float>(rgba / 16777216u & 255u) / 255.0;
  const g = Cast<Float>(rgba / 65536u & 255u) / 255.0;
  const b = Cast<Float>(rgba / 256u & 255u) / 255.0;
  return HDRColor(r, g, b, alphaScale);
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_CreateButton(
  parent: wref<inkCompoundWidget>,
  btnName: CName,
  label: String,
  width: Float,
  height: Float,
  accent: HDRColor,
  focus: ref<UiFocusGroup>,
  opt style: UiControlStyle
) -> ref<inkCanvas> {
  let btn = UiButton(parent, btnName, label, width, height, accent, 26, style);
  focus.Add(btn);
  btn.RegisterToCallback(n"OnRelease", this, n"OnNeonMapButtonRelease");
  btn.RegisterToCallback(n"OnEnter", this, n"OnNeonUiHoverEnter");
  btn.RegisterToCallback(n"OnLeave", this, n"OnNeonUiHoverLeave");
  return btn;
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_SetButtonLabel(btn: wref<inkCanvas>, label: String) -> Void {
  if !IsDefined(btn) {
    return;
  }
  let txt = btn.GetWidgetByPathName(n"label") as inkText;
  if IsDefined(txt) {
    txt.SetText(label);
  }
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_BuildStrategicUi() -> Void {
  this.m_naOverlayVisible = true;
  this.m_naLoggedProjection = false;
  ArrayClear(this.NeonAscendancy_projectedAnchors);
  this.m_naInspectorNodeId = 0;

  let rootCompound = this.GetRootCompoundWidget();
  if !IsDefined(rootCompound) {
    return;
  }

  // 1. Filled inkShape territory overlay inside EntityPreview (above MapImage, below pins).
  let preview = this.GetEntityPreview();
  if IsDefined(preview) {
    let previewRoot = preview.GetRootWidget() as inkCompoundWidget;
    if IsDefined(previewRoot) {
      let overlay = new inkCanvas();
      overlay.SetName(n"NeonAscendancy_PolyOverlay");
      overlay.SetAnchor(inkEAnchor.Fill);
      overlay.SetInteractive(false);
      overlay.Reparent(previewRoot);
      this.m_naPolyOverlay = overlay;
    }
  }

  // 2. Top-center Strategic Header Bar (Map Modes + Polygons toggle).
  let header = new inkHorizontalPanel();
  header.SetName(n"NeonAscendancy_HeaderBar");
  header.SetAnchor(inkEAnchor.TopCenter);
  header.SetAnchorPoint(Vector2(0.5, 0.0));
  header.SetMargin(inkMargin(0.0, 160.0, 0.0, 0.0));
  header.SetFitToContent(true);
  header.SetInteractive(true);
  header.RegisterToCallback(n"OnEnter", this, n"OnNeonMapSurfaceEnter");
  header.RegisterToCallback(n"OnLeave", this, n"OnNeonMapSurfaceLeave");
  header.Reparent(rootCompound);
  this.m_naHeaderBar = header;
  this.m_naHeaderFocus = new UiFocusGroup();
  this.m_naInspectorFocus = new UiFocusGroup();

  const cyan = UiCyan();
  const amber = UiAmber();
  const gold = UiGold();
  const crimson = UiCrimson();

  this.m_naModeBtnTerritory = this
    .NeonAscendancy_CreateButton(
      header,
      n"na_mode_territory",
      "TERRITORY",
      220.0,
      60.0,
      UiCrimson(),
      this.m_naHeaderFocus,
      UiControlStyle.Tab
    );
  this.m_naModeBtnLoyalty = this
    .NeonAscendancy_CreateButton(
      header,
      n"na_mode_loyalty",
      "LOYALTY",
      188.0,
      60.0,
      UiCrimson(),
      this.m_naHeaderFocus,
      UiControlStyle.Tab
    );
  this.m_naModeBtnOps = this
    .NeonAscendancy_CreateButton(
      header,
      n"na_mode_ops",
      "CONTRACTS & OPS",
      280.0,
      60.0,
      UiCrimson(),
      this.m_naHeaderFocus,
      UiControlStyle.Tab
    );
  this.m_naBtnPolygons = this
    .NeonAscendancy_CreateButton(
      header,
      n"na_toggle_polys",
      "ZONES: ON",
      188.0,
      60.0,
      cyan,
      this.m_naHeaderFocus
    );
  this.m_naBtnPolygons.SetMargin(inkMargin(18.0, 4.0, 4.0, 4.0));
  this.NeonAscendancy_SyncHeaderHighlights();

  // 3. Docked Right-Hand Tactical Node Inspector Drawer (hidden until a node pin is clicked).
  let drawer = new inkCanvas();
  drawer.SetName(n"NeonAscendancy_NodeInspector");
  drawer.SetAnchor(inkEAnchor.CenterRight);
  drawer.SetAnchorPoint(Vector2(1.0, 0.5));
  drawer.SetRenderTransformPivot(Vector2(1.0, 0.5));
  drawer.SetScale(Vector2(1.2, 1.2));
  drawer.SetMargin(inkMargin(0.0, 20.0, 48.0, 0.0));
  drawer.SetSize(Vector2(510.0, 790.0));
  drawer.SetInteractive(true);
  drawer.SetVisible(false);
  drawer.RegisterToCallback(n"OnEnter", this, n"OnNeonMapSurfaceEnter");
  drawer.RegisterToCallback(n"OnLeave", this, n"OnNeonMapSurfaceLeave");
  drawer.Reparent(rootCompound);
  this.m_naInspectorPanel = drawer;

  UiPlate(drawer, 0.0, 0.0, 510.0, 790.0, UiSurfaceStyle.Overlay);

  let titleRow = UiCanvas(drawer, 20.0, 18.0, 470.0, 104.0);
  UiHeaderBand(titleRow, 0.0, 0.0, 470.0, 104.0);
  let titleTxt = UiText("", 24, cyan, 376.0, true);
  UiConstrainText(titleTxt, 376.0, 98.0, true);
  titleTxt.SetVerticalAlignment(textVerticalAlignment.Center);
  titleTxt.SetLetterCase(textLetterCase.UpperCase);
  UiPosition(titleTxt, 18.0, 3.0);
  titleTxt.Reparent(titleRow);
  this.m_naInspectorTitle = titleTxt;
  let close = this
    .NeonAscendancy_CreateButton(
      titleRow,
      n"na_insp_close",
      "X",
      48.0,
      40.0,
      crimson,
      this.m_naInspectorFocus
    );
  UiPosition(close, 408.0, 32.0);

  UiPlate(drawer, 20.0, 134.0, 470.0, 324.0, UiSurfaceStyle.Inset);
  let bodyTxt = UiText("", 21, UiBodyColor(), 446.0);
  UiConstrainText(bodyTxt, 446.0, 308.0, true);
  UiPosition(bodyTxt, 32.0, 142.0);
  bodyTxt.Reparent(drawer);
  this.m_naInspectorBody = bodyTxt;

  let vstack = new inkVerticalPanel();
  vstack.SetFitToContent(true);
  UiPosition(vstack, 20.0, 467.0);
  vstack.Reparent(drawer);
  this.m_naActTrack = this
    .NeonAscendancy_CreateButton(
      vstack,
      n"na_act_track",
      "TRACK WAYPOINT",
      460.0,
      44.0,
      cyan,
      this.m_naInspectorFocus
    );

  this.m_naActAssault = this
    .NeonAscendancy_CreateButton(
      vstack,
      n"na_act_assault",
      "LAUNCH ASSAULT",
      460.0,
      46.0,
      crimson,
      this.m_naInspectorFocus
    );
  this.m_naActClaim = this
    .NeonAscendancy_CreateButton(
      vstack,
      n"na_act_claim",
      "FILE CITY HALL CLAIM",
      460.0,
      46.0,
      gold,
      this.m_naInspectorFocus
    );

  let opsRow = new inkHorizontalPanel();
  opsRow.SetFitToContent(true);
  opsRow.Reparent(vstack);
  this.m_naActWiretap = this
    .NeonAscendancy_CreateButton(
      opsRow,
      n"na_act_wiretap",
      "WIRETAP",
      146.0,
      44.0,
      amber,
      this.m_naInspectorFocus
    );
  this.m_naActSabotage = this
    .NeonAscendancy_CreateButton(
      opsRow,
      n"na_act_sabotage",
      "SABOTAGE",
      146.0,
      44.0,
      amber,
      this.m_naInspectorFocus
    );
  this.m_naActUnrest = this
    .NeonAscendancy_CreateButton(
      opsRow,
      n"na_act_unrest",
      "UNREST",
      146.0,
      44.0,
      amber,
      this.m_naInspectorFocus
    );

  let loyRow = new inkHorizontalPanel();
  loyRow.SetFitToContent(true);
  loyRow.Reparent(vstack);
  this.m_naActLoyaltyUp = this
    .NeonAscendancy_CreateButton(
      loyRow,
      n"na_act_loy_up",
      "LOYALTY +2500 E$",
      224.0,
      44.0,
      cyan,
      this.m_naInspectorFocus
    );
  this.m_naActLoyaltyDown = this
    .NeonAscendancy_CreateButton(
      loyRow,
      n"na_act_loy_down",
      "LOYALTY -2500 E$",
      224.0,
      44.0,
      cyan,
      this.m_naInspectorFocus
    );

  UiRule(drawer, 24.0, 705.0, 462.0);
  let statusTxt = UiText("", 20, gold, 462.0);
  UiConstrainText(statusTxt, 462.0, 62.0, true);
  UiPosition(statusTxt, 24.0, 713.0);
  statusTxt.Reparent(drawer);
  this.m_naInspectorStatus = statusTxt;

  NcLogInfo("WorldMapOverlay: strategic controls mounted");
  this.NeonAscendancy_RefreshStrategicHints();
  this.NeonAscendancy_StartOverlayTicker();
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_TeardownStrategicUi() -> Void {
  this.NeonAscendancy_CloseContractPicker();
  this.m_naRouteContract = 0;
  if IsDefined(this.m_naTickProxy) {
    this
      .m_naTickProxy
      .UnregisterFromCallback(inkanimEventType.OnEndLoop, this, n"OnNeonOverlayTick");
    this.m_naTickProxy.Stop();
    this.m_naTickProxy = null;
  }
  this.NeonAscendancy_SetStrategicFocus(null);
  this.NeonAscendancy_UpdateStrategicHints(0);
  this.m_naHeaderFocus.Clear();
  this.m_naInspectorFocus.Clear();
  this.m_naHeaderFocus = null;
  this.m_naInspectorFocus = null;
  this.m_naHoveredSurface = null;
  let rootCompound = this.GetRootCompoundWidget();
  if IsDefined(rootCompound) {
    if IsDefined(this.m_naHeaderBar) {
      rootCompound.RemoveChild(this.m_naHeaderBar);
    }
    if IsDefined(this.m_naInspectorPanel) {
      this.m_naInspectorPanel.StopAllAnimations();
      rootCompound.RemoveChild(this.m_naInspectorPanel);
    }
  }
  let preview = this.GetEntityPreview();
  if IsDefined(preview) && IsDefined(this.m_naPolyOverlay) {
    let previewRoot = preview.GetRootWidget() as inkCompoundWidget;
    if IsDefined(previewRoot) {
      previewRoot.RemoveChild(this.m_naPolyOverlay);
    }
  }
  ArrayClear(this.m_naPolyShapes);
  ArrayClear(this.m_naPolyNodeIds);
  ArrayClear(this.m_naAnchorWidgets);
  this.m_naPolyOverlay = null;
  this.m_naHeaderBar = null;
  this.m_naModeBtnTerritory = null;
  this.m_naModeBtnLoyalty = null;
  this.m_naModeBtnOps = null;
  this.m_naBtnPolygons = null;
  this.m_naInspectorPanel = null;
  this.m_naInspectorTitle = null;
  this.m_naInspectorBody = null;
  this.m_naInspectorStatus = null;
  this.m_naActAssault = null;
  this.m_naActClaim = null;
  this.m_naActWiretap = null;
  this.m_naActSabotage = null;
  this.m_naActUnrest = null;
  this.m_naActLoyaltyUp = null;
  this.m_naActLoyaltyDown = null;
  this.m_naActTrack = null;
  this.m_naInspectorNodeId = 0;
  this.NeonAscendancy_focusNode = 0;
  this.NeonAscendancy_focusAttempts = 0;
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_StartOverlayTicker() -> Void {
  if !IsDefined(this.m_naHeaderBar) {
    return;
  }
  let anim = new inkAnimDef();
  let interp = new inkAnimTransparency();
  interp.SetStartTransparency(1.0);
  interp.SetEndTransparency(1.0);
  interp.SetDuration(0.05);
  interp.SetType(inkanimInterpolationType.Linear);
  interp.SetMode(inkanimInterpolationMode.EasyIn);
  anim.AddInterpolator(interp);
  let options: inkAnimOptions;
  options.loopType = inkanimLoopType.Cycle;
  options.loopInfinite = true;
  this.m_naTickProxy = this.m_naHeaderBar.PlayAnimationWithOptions(anim, options);
  if IsDefined(this.m_naTickProxy) {
    this
      .m_naTickProxy
      .RegisterToCallback(inkanimEventType.OnEndLoop, this, n"OnNeonOverlayTick");
  }
}

@addMethod(WorldMapMenuGameController)
protected cb func OnNeonOverlayTick(proxy: ref<inkAnimProxy>) -> Bool {
  if proxy == this.m_naTickProxy && IsDefined(this.m_naHeaderBar) {
    let trace = !this.m_naLoggedFirstOverlayTick;
    if trace {
      this.m_naLoggedFirstOverlayTick = true;
      NcLogInfo("ContractMapDiag: first overlay tick begin");
    }
    if IsDefined(this.m_naActiveFocus) && !UiIsGamepad(this) {
      this.NeonAscendancy_SetStrategicFocus(null);
    }
    this.NeonAscendancy_RefreshStrategicHints();
    this.NeonAscendancy_TrackRequestedNode();
    this.NeonAscendancy_TrackRequestedContract();
    let faction = NcMapGetPlayerFactionId();
    let affiliationChanged = this.NeonAscendancy_mapPlayerFaction != faction;
    if affiliationChanged {
      this.NeonAscendancy_mapPlayerFaction = faction;
      this.NeonAscendancy_RefreshPolygonColors();
      this.NeonAscendancy_RefreshAllNodePinVisuals();
    }
    if this.m_naInspectorNodeId
      > 0
      && (affiliationChanged
        || this.NeonAscendancy_inspectorMinute != UiGameSeconds(this.m_player) / 60) {
      this.NeonAscendancy_RefreshInspector();
    }
    if trace {
      NcLogInfo("ContractMapDiag: first overlay tick projection begin");
    }
    this.NeonAscendancy_UpdatePolygonProjection(false);
    if trace {
      NcLogInfo("ContractMapDiag: first overlay tick end");
    }
  }
  return true;
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_FindAnchorWidgets() -> Bool {
  if ArraySize(this.m_naAnchorWidgets) == 4 {
    let allValid = true;
    let k = 0;
    while k < 4 {
      if !IsDefined(this.m_naAnchorWidgets[k]) {
        allValid = false;
      }
      k += 1;
    }
    if allValid {
      return true;
    }
  }

  ArrayClear(this.m_naAnchorWidgets);
  ArrayResize(this.m_naAnchorWidgets, 4);

  let container = this.GetSpawnContainer();
  if !IsDefined(container) {
    return false;
  }
  const n = container.GetNumChildren();
  let found = 0;
  let i = 0;
  while i < n && found < 4 {
    let w = container.GetWidgetByIndex(i);
    if IsDefined(w) {
      let ctrl = w.GetController() as BaseWorldMapMappinController;
      if IsDefined(ctrl) {
        const aidx = NeonAscendancy_ResolvePinAnchorIdx(ctrl.GetMappin());
        if aidx >= 0 && aidx < 4 && !IsDefined(this.m_naAnchorWidgets[aidx]) {
          this.m_naAnchorWidgets[aidx] = w;
          found += 1;
        }
      }
    }
    i += 1;
  }
  return found == 4;
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_BuildPolygonShapes() -> Void {
  const nodeCount = NcMapGetNodeCount();
  let i = 0;
  while i < nodeCount {
    const nodeId = NcMapGetNodeIdByIndex(i);
    if nodeId > 0 {
      let shape = new inkShape();
      shape.SetName(StringToName(s"na_poly_\(nodeId)"));
      shape.SetInteractive(false);
      shape.shapeVariant = inkEShapeVariant.FillAndBorder;
      shape.fillOpacity = 0.22;
      shape.borderOpacity = 0.85;
      shape.lineThickness = 2.0;
      shape.jointStyle = inkEJointStyle.MITER;
      shape.SetVisible(false);
      shape.Reparent(this.m_naPolyOverlay);
      ArrayPush(this.m_naPolyShapes, shape);
      ArrayPush(this.m_naPolyNodeIds, nodeId);
    }
    i += 1;
  }
  this.NeonAscendancy_RefreshPolygonColors();
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_UpdatePolygonProjection(force: Bool) -> Void {
  if !IsDefined(this.m_naPolyOverlay) {
    return;
  }
  if !this.m_naOverlayVisible || !this.NeonAscendancy_FindAnchorWidgets() {
    this.m_naPolyOverlay.SetVisible(false);
    ArrayClear(this.NeonAscendancy_projectedAnchors);
    return;
  }
  if ArraySize(this.m_naPolyShapes) == 0 {
    this.NeonAscendancy_BuildPolygonShapes();
    if ArraySize(this.m_naPolyShapes) == 0 {
      return;
    }
  }

  // Convert global viewport coords to m_naPolyOverlay local pixel coords dynamically
  // (works at 1080p, 1440p, 4K, ultrawide with zero hardcoded resolution constants).
  this.m_naPolyOverlay.SetVisible(true);
  const origin = WidgetUtils.LocalToGlobal(this.m_naPolyOverlay);
  const probe = WidgetUtils.LocalToGlobal(this.m_naPolyOverlay, Vector2(1000.0, 1000.0));
  let scaleX = (probe.X - origin.X) / 1000.0;
  let scaleY = (probe.Y - origin.Y) / 1000.0;
  if AbsF(scaleX) < 0.001 || AbsF(scaleY) < 0.001 {
    this.m_naPolyOverlay.SetVisible(false);
    ArrayClear(this.NeonAscendancy_projectedAnchors);
    return;
  }

  let changed = force || ArraySize(this.NeonAscendancy_projectedAnchors) != 4;
  let anchors: array<Vector2>;
  let a = 0;
  while a < 4 {
    const g = WidgetUtils.LocalToGlobal(this.m_naAnchorWidgets[a]);
    const lx = (g.X - origin.X) / scaleX;
    const ly = (g.Y - origin.Y) / scaleY;
    ArrayPush(anchors, Vector2(lx, ly));
    if !changed {
      let last = this.NeonAscendancy_projectedAnchors[a];
      changed = AbsF(lx - last.X) >= 0.25 || AbsF(ly - last.Y) >= 0.25;
    }
    a += 1;
  }

  if !changed {
    return;
  }
  a = 0;
  while a < 4 {
    NcMapSetAnchorScreen(a, anchors[a].X, anchors[a].Y);
    a += 1;
  }
  if !NcMapUpdateHomography() {
    this.m_naPolyOverlay.SetVisible(false);
    ArrayClear(this.NeonAscendancy_projectedAnchors);
    return;
  }
  this.NeonAscendancy_projectedAnchors = anchors;

  const count = ArraySize(this.m_naPolyShapes);
  let i = 0;
  let drawn = 0;
  let verts: array<Vector2>;
  while i < count {
    let shape = this.m_naPolyShapes[i];
    const nodeId = this.m_naPolyNodeIds[i];
    if IsDefined(shape) {
      const vc = NcMapGetNodePolyVertCount(nodeId);
      if vc >= 3 {
        ArrayClear(verts);
        let vi = 0;
        while vi < vc {
          ArrayPush(
            verts,
            Vector2(NcMapGetNodePolyVertX(nodeId, vi), NcMapGetNodePolyVertY(nodeId, vi))
          );
          vi += 1;
        }
        shape.vertexList = verts;
        shape.SetVisible(true);
        drawn += 1;
      } else {
        shape.SetVisible(false);
      }
    }
    i += 1;
  }

  if !this.m_naLoggedProjection {
    this.m_naLoggedProjection = true;
    NcLogInfo(
      s"WorldMapOverlay: homography=ok anchors=4 polys=\(drawn)/\(count) scale=(\(scaleX),\(scaleY))"
    );
  }
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_RefreshPolygonColors() -> Void {
  const count = ArraySize(this.m_naPolyShapes);
  let i = 0;
  while i < count {
    let shape = this.m_naPolyShapes[i];
    const nodeId = this.m_naPolyNodeIds[i];
    if IsDefined(shape) {
      const rgba = NcMapGetNodeModeColorRgba(nodeId, -1);
      const isSelected = nodeId == this.m_naInspectorNodeId && nodeId > 0;
      const col = NeonAscendancy_RgbaToHdr(rgba, 1.0);
      shape.SetTintColor(col);
      shape.fillOpacity = (isSelected ? 0.36 : 0.2);
      shape.borderColor = (isSelected ? HDRColor(1.0, 0.96, 0.72, 1.0) : col);
      shape.borderOpacity = (isSelected ? 1.0 : 0.8);
      shape.lineThickness = (isSelected ? 3.5 : 1.75);
    }
    i += 1;
  }
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_RefreshAllNodePinVisuals() -> Void {
  let container = this.GetSpawnContainer();
  if !IsDefined(container) {
    return;
  }
  const n = container.GetNumChildren();
  let i = 0;
  while i < n {
    let w = container.GetWidgetByIndex(i);
    if IsDefined(w) {
      let ctrl = w.GetController() as BaseWorldMapMappinController;
      if IsDefined(ctrl) && NeonAscendancy_IsNeonNodePin(ctrl.GetMappin()) {
        ctrl.NeonAscendancy_RefreshNodePinVisual(true);
      }
    }
    i += 1;
  }
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_SyncHeaderHighlights() -> Void {
  const mode = NcMapGetVisualMode();
  const crimson = UiCrimson();
  UiHighlight(this.m_naModeBtnTerritory, mode == 0, crimson);
  UiHighlight(this.m_naModeBtnLoyalty, mode == 1, crimson);
  UiHighlight(this.m_naModeBtnOps, mode == 2, crimson);
  UiHighlight(this.m_naBtnPolygons, this.m_naOverlayVisible, UiBodyColor());
  this
    .NeonAscendancy_SetButtonLabel(this.m_naBtnPolygons, this.m_naOverlayVisible ? "ZONES: ON" : "ZONES: OFF");
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_OpenNodeInspector(nodeId: Int32) -> Void {
  if nodeId <= 0 || !IsDefined(this.m_naInspectorPanel) {
    return;
  }
  this.NeonAscendancy_CloseContractPicker();
  this.NeonAscendancy_focusNode = 0;
  let entering = !this.m_naInspectorPanel.IsVisible();
  this.m_naInspectorNodeId = nodeId;
  this.m_naInspectorPanel.SetVisible(true);
  if entering {
    UiReveal(this, this.m_naInspectorPanel);
  }
  if IsDefined(this.m_naInspectorStatus) {
    this.m_naInspectorStatus.SetText("");
  }
  this.NeonAscendancy_RefreshInspector();
  this.NeonAscendancy_RefreshPolygonColors();
  if UiIsGamepad(this) && !this.IsFastTravelEnabled() && !this.IsDelamainTaxiEnabled() {
    this.NeonAscendancy_SetStrategicFocus(this.m_naInspectorFocus);
  }
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_CloseNodeInspector() -> Void {
  this.NeonAscendancy_focusNode = 0;
  this.m_naInspectorNodeId = 0;
  if this.m_naActiveFocus == this.m_naInspectorFocus {
    this.NeonAscendancy_SetStrategicFocus(null);
  }
  if IsDefined(this.m_naInspectorPanel) {
    this.m_naInspectorPanel.StopAllAnimations();
    this.m_naInspectorPanel.SetOpacity(1.0);
    this.m_naInspectorPanel.SetVisible(false);
  }
  if this.m_naHoveredSurface == this.m_naInspectorPanel {
    this.m_naHoveredSurface = null;
  }
  this.NeonAscendancy_RefreshPolygonColors();
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_RefreshInspector() -> Void {
  const nodeId = this.m_naInspectorNodeId;
  if nodeId <= 0 {
    return;
  }
  this.NeonAscendancy_inspectorMinute = UiGameSeconds(this.m_player) / 60;
  if IsDefined(this.m_naInspectorTitle) {
    this.m_naInspectorTitle.SetText(NcMapGetNodeTooltipTitle(nodeId));
  }
  if IsDefined(this.m_naInspectorBody) {
    this.m_naInspectorBody.SetText(NcMapGetNodeInspectorBody(nodeId));
  }
  const mask = NcMapGetNodeActionMask(nodeId);
  const canAssault = (mask & 1u) != 0u;
  const canJoin = (mask & 2u) != 0u;
  const canClaim = (mask & 4u) != 0u;
  const canWiretap = (mask & 8u) != 0u;
  const canSabotage = (mask & 16u) != 0u;
  const canUnrest = (mask & 32u) != 0u;
  const canLoyalty = (mask & 64u) != 0u;

  if IsDefined(this.m_naActAssault) {
    this.m_naActAssault.SetVisible(canAssault || canJoin);
    this
      .NeonAscendancy_SetButtonLabel(this.m_naActAssault, canJoin ? "JOIN ACTIVE BATTLE" : "LAUNCH ASSAULT");
  }
  if IsDefined(this.m_naActClaim) {
    this.m_naActClaim.SetVisible(canClaim);
  }
  if IsDefined(this.m_naActWiretap) {
    this.m_naActWiretap.SetVisible(canWiretap);
  }
  if IsDefined(this.m_naActSabotage) {
    this.m_naActSabotage.SetVisible(canSabotage);
  }
  if IsDefined(this.m_naActUnrest) {
    this.m_naActUnrest.SetVisible(canUnrest);
  }
  if IsDefined(this.m_naActLoyaltyUp) {
    this.m_naActLoyaltyUp.SetVisible(canLoyalty);
  }
  if IsDefined(this.m_naActLoyaltyDown) {
    this.m_naActLoyaltyDown.SetVisible(canLoyalty);
  }
  if this.m_naActiveFocus
    == this.m_naInspectorFocus
    && this.m_naInspectorFocus.GetIndex() < 0 {
    this.m_naInspectorFocus.SetFirstAvailable();
  }
}

@wrapMethod(WorldMapMenuGameController)
private final func ShowMappinTooltip(controller: wref<BaseWorldMapMappinController>) -> Void {
  if IsDefined(this.m_naHoveredSurface) {
    return;
  }
  wrappedMethod(controller);
}

@addMethod(WorldMapMenuGameController)
protected cb func OnNeonMapSurfaceEnter(evt: ref<inkPointerEvent>) -> Bool {
  this.m_naHoveredSurface = evt.GetCurrentTarget();
  if IsDefined(this.m_tooltipController) {
    this.HideAllTooltips();
  }
  return true;
}

@addMethod(WorldMapMenuGameController)
protected cb func OnNeonMapSurfaceLeave(evt: ref<inkPointerEvent>) -> Bool {
  if this.m_naHoveredSurface == evt.GetCurrentTarget() {
    this.m_naHoveredSurface = null;
  }
  return true;
}

@addMethod(WorldMapMenuGameController)
protected cb func OnNeonUiHoverEnter(evt: ref<inkPointerEvent>) -> Bool {
  UiSetControlHover(evt.GetCurrentTarget(), !UiIsGamepad(this));
  return true;
}

@addMethod(WorldMapMenuGameController)
protected cb func OnNeonUiHoverLeave(evt: ref<inkPointerEvent>) -> Bool {
  UiSetControlHover(evt.GetCurrentTarget(), false);
  return true;
}

@addMethod(WorldMapMenuGameController)
protected cb func OnNeonMapButtonRelease(evt: ref<inkPointerEvent>) -> Bool {
  if evt.IsHandled()
    || evt.IsConsumed()
    || UiIsGamepad(this)
    || !evt.IsAction(n"click") {
    return false;
  }
  let target = evt.GetCurrentTarget();
  if !IsDefined(target) {
    return false;
  }
  UiConsume(evt);
  this.NeonAscendancy_ActivateMapButton(target.GetName());
  return true;
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_ActivateMapButton(btnName: CName) -> Void {
  this.PlaySound(n"Button", n"OnPress");

  if Equals(btnName, n"na_contract_close") {
    this.NeonAscendancy_CloseContractPicker();
    return;
  }
  if IsDefined(this.m_naContractPicker) {
    let actions: array<CName> = [n"na_contract_row_0", n"na_contract_row_1", n"na_contract_row_2"];
    let index = ArrayFindFirst(actions, btnName);
    if index >= 0 && index < ArraySize(this.m_naContractIds) {
      this.NeonAscendancy_TrackContractOnMap(this.m_naContractIds[index]);
      this.NeonAscendancy_CloseContractPicker();
      return;
    }
  }

  let mode = -1;
  let tab: wref<inkCanvas>;
  switch btnName {
    case n"na_mode_territory":
      mode = 0;
      tab = this.m_naModeBtnTerritory;
      break;
    case n"na_mode_loyalty":
      mode = 1;
      tab = this.m_naModeBtnLoyalty;
      break;
    case n"na_mode_ops":
      mode = 2;
      tab = this.m_naModeBtnOps;
      break;
  }
  if mode >= 0 {
    if mode != NcMapGetVisualMode() {
      this.SetSelectedMappin(null);
      this.NeonAscendancy_CloseNodeInspector();
      this.NeonAscendancy_CloseContractPicker();
      NcMapSetVisualMode(mode);
      this.NeonAscendancy_RefreshContractPins();
      this.NeonAscendancy_SyncHeaderHighlights();
      this.NeonAscendancy_RefreshPolygonColors();
      this.NeonAscendancy_RefreshAllNodePinVisuals();
      UiRevealTabMarker(this, tab);
    }
    return;
  }
  if Equals(btnName, n"na_toggle_polys") {
    this.m_naOverlayVisible = !this.m_naOverlayVisible;
    this.NeonAscendancy_SyncHeaderHighlights();
    this.NeonAscendancy_UpdatePolygonProjection(true);
    return;
  }
  if Equals(btnName, n"na_insp_close") {
    this.NeonAscendancy_CloseNodeInspector();
    return;
  }

  const nodeId = this.m_naInspectorNodeId;
  if nodeId <= 0 {
    return;
  }
  this.NeonAscendancy_focusNode = 0;
  const nowSec = UiGameSeconds(this.m_player);
  let feedback = "";
  if Equals(btnName, n"na_act_assault") {
    feedback = NcMapActionAssault(nodeId, nowSec);
    // The raid convoy order launches on the transit tick once the map closes.
    if NcTransitPeekPendingPlayerRaid() > 0 && IsDefined(this.m_player) {
      let transitSys = GameInstance
        .GetScriptableSystemsContainer(this.m_player.GetGame())
        .Get(n"NeonAscendancy.World.NeonAscendancy_TransitSystem") as NeonAscendancy_TransitSystem;
      if IsDefined(transitSys) {
        transitSys.EnsureTickerRunning();
      }
    }
  } else if Equals(btnName, n"na_act_claim") {
    feedback = NcMapActionFileClaim(nodeId, nowSec);
  } else if Equals(btnName, n"na_act_wiretap") {
    feedback = NcMapActionCovertOp(nodeId, 0, 1, nowSec);
  } else if Equals(btnName, n"na_act_sabotage") {
    feedback = NcMapActionCovertOp(nodeId, 1, 1, nowSec);
  } else if Equals(btnName, n"na_act_unrest") {
    feedback = NcMapActionCovertOp(nodeId, 3, 1, nowSec);
  } else if Equals(btnName, n"na_act_loy_up") {
    feedback = NcMapActionAdjustLoyalty(nodeId, 2500);
  } else if Equals(btnName, n"na_act_loy_down") {
    feedback = NcMapActionAdjustLoyalty(nodeId, -2500);
  } else if Equals(btnName, n"na_act_track") {
    let pin = this.NeonAscendancy_FindNodePin(nodeId);
    if IsDefined(pin) {
      this.UntrackCustomPositionMappin();
      this.TrackMappin(pin);
      this.PlaySound(n"MapPin", n"OnEnable");
      feedback = "GPS waypoint locked to node.";
    } else {
      feedback = "The node waypoint is unavailable at this zoom level.";
    }
  }

  if IsDefined(this.m_naInspectorStatus) && StrLen(feedback) > 0 {
    this.m_naInspectorStatus.SetText(feedback);
  }
  this.NeonAscendancy_RefreshInspector();
  this.NeonAscendancy_RefreshPolygonColors();
  this.NeonAscendancy_RefreshAllNodePinVisuals();
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_FindNodePin(nodeId: Int32) -> ref<BaseWorldMapMappinController> {
  let container = this.GetSpawnContainer();
  if IsDefined(container) {
    let i = 0;
    while i < container.GetNumChildren() {
      let widget = container.GetWidgetByIndex(i);
      if IsDefined(widget) {
        let pin = widget.GetController() as BaseWorldMapMappinController;
        if IsDefined(pin)
          && NeonAscendancy_ResolvePinNodeId(pin.GetMappin()) == nodeId {
          return pin;
        }
      }
      i += 1;
    }
  }
  return null;
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_RefreshContractPins() -> Void {
  let container = this.GetSpawnContainer();
  if !IsDefined(container) {
    return;
  }
  let i = 0;
  while i < container.GetNumChildren() {
    let widget = container.GetWidgetByIndex(i);
    if IsDefined(widget) {
      let ctrl = widget.GetController() as BaseWorldMapMappinController;
      if IsDefined(ctrl)
        && IsDefined(NeonAscendancy_GetContractPin(ctrl.GetMappin())) {
        ctrl.NeonAscendancy_RefreshContractPin();
      }
    }
    i += 1;
  }
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_TrackRequestedContract() -> Void {
  let contract = this.m_naRouteContract;
  if contract <= 0 {
    return;
  }
  if NcContractGetStatus(contract) != 1 {
    this.m_naRouteContract = 0;
    return;
  }
  if this.m_naRouteAttempts <= 0 {
    this.m_naRouteContract = 0;
    if IsDefined(this.m_player) {
      NeonAscendancy_ShowHudNotice(
        this.m_player.GetGame(),
        "Contract GPS is unavailable at this zoom. Zoom in and select Track again."
      );
    }
    return;
  }
  this.m_naRouteAttempts -= 1;
  let container = this.GetSpawnContainer();
  if !IsDefined(container) {
    return;
  }
  let i = 0;
  while i < container.GetNumChildren() {
    let widget = container.GetWidgetByIndex(i);
    if IsDefined(widget) {
      let ctrl = widget.GetController() as BaseWorldMapMappinController;
      if IsDefined(ctrl) {
        let pin = NeonAscendancy_GetContractPin(ctrl.GetMappin());
        if IsDefined(pin) && pin.contractId == contract {
          this.TrackMappin(ctrl);
          this.m_naRouteContract = 0;
          return;
        }
      }
    }
    i += 1;
  }
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_TrackContractOnMap(id: Int32) -> Void {
  if !IsDefined(this.m_player) || NcContractGetStatus(id) != 1 {
    return;
  }
  NeonAscendancy_TrackContract(this.m_player, id);
  this.NeonAscendancy_focusNode = 0;
  this.m_naRouteContract = id;
  this.m_naRouteAttempts = 40;
  this.NeonAscendancy_RefreshContractPins();
  this.NeonAscendancy_TrackRequestedContract();
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_OpenContractPicker(id: Int32) -> Void {
  if !IsDefined(this.m_player) {
    return;
  }
  let runner = NeonAscendancy_ContractRunner(this.m_player.GetGame());
  if !IsDefined(runner) {
    return;
  }
  this.NeonAscendancy_CloseNodeInspector();
  this.NeonAscendancy_CloseContractPicker();
  runner.PrepareMap();
  this.m_naContractIds = runner.ContractGroup(id);
  let parent = this.GetRootCompoundWidget();
  let count = Min(3, ArraySize(this.m_naContractIds));
  if !IsDefined(parent) || count == 0 {
    return;
  }
  let drawer = new inkCanvas();
  drawer.SetAnchor(inkEAnchor.CenterRight);
  drawer.SetAnchorPoint(Vector2(1.0, 0.5));
  drawer.SetRenderTransformPivot(Vector2(1.0, 0.5));
  drawer.SetScale(Vector2(1.2, 1.2));
  drawer.SetMargin(inkMargin(0.0, 20.0, 48.0, 0.0));
  let height = 74.0 + 96.0 * Cast<Float>(count);
  drawer.SetSize(Vector2(510.0, height));
  drawer.SetInteractive(true);
  drawer.Reparent(parent);
  drawer.RegisterToCallback(n"OnEnter", this, n"OnNeonMapSurfaceEnter");
  drawer.RegisterToCallback(n"OnLeave", this, n"OnNeonMapSurfaceLeave");
  this.m_naContractPicker = drawer;
  let focus = new UiFocusGroup();
  this.m_naContractFocus = focus;
  UiPlate(drawer, 0.0, 0.0, 510.0, height, UiSurfaceStyle.Overlay);
  UiLabel(
    drawer,
    count == 1 ? "ACTIVE CONTRACT" : s"ACTIVE CONTRACTS   \(count)",
    20.0,
    19.0,
    23,
    390.0,
    UiCyan()
  );
  let close = this
    .NeonAscendancy_CreateButton(drawer, n"na_contract_close", "X", 44.0, 34.0, UiCrimson(), focus);
  UiPosition(close, 444.0, 16.0);
  let i = 0;
  while i < count {
    let id = this.m_naContractIds[i];
    let y = 64.0 + Cast<Float>(i) * 96.0;
    let fixer = NcContractGetFixerName(id);
    let sponsor = StrLen(fixer) > 0 ? fixer : NcHubFactionName(NcContractGetSponsorFactionId(id));
    UiTextBox(drawer, sponsor, 22.0, y, 328.0, 20.0, 16, UiCyan());
    UiTextBox(drawer, NcContractGetTitle(id), 22.0, y + 20.0, 328.0, 25.0, 20, UiBodyColor());
    let detail = NcHubContractObjective(id);
    if StrLen(detail) == 0 {
      detail = NcContractGetBriefing(id);
    }
    UiTextBox(drawer, detail, 22.0, y + 46.0, 462.0, 44.0, 17, UiMutedColor(), true);
    let button = this
      .NeonAscendancy_CreateButton(
        drawer,
        StringToName(s"na_contract_row_\(i)"),
        "TRACK",
        126.0,
        35.0,
        UiCyan(),
        focus
      );
    UiPosition(button, 362.0, y + 8.0);
    i += 1;
  }
  if UiIsGamepad(this) {
    this.NeonAscendancy_SetStrategicFocus(focus);
    focus.SetIndex(1);
  }
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_CloseContractPicker() -> Void {
  if this.m_naActiveFocus
    == this.m_naContractFocus
    && IsDefined(this.m_naContractFocus) {
    this.NeonAscendancy_SetStrategicFocus(null);
  }
  if IsDefined(this.m_naContractPicker) {
    if this.m_naHoveredSurface == this.m_naContractPicker {
      this.m_naHoveredSurface = null;
    }
    let parent = this.GetRootCompoundWidget();
    if IsDefined(parent) {
      parent.RemoveChild(this.m_naContractPicker);
    }
  }
  this.m_naContractPicker = null;
  this.m_naContractFocus = null;
  ArrayClear(this.m_naContractIds);
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_TrackRequestedNode() -> Void {
  let node = this.NeonAscendancy_focusNode;
  if node <= 0 || this.NeonAscendancy_focusAttempts <= 0 {
    return;
  }
  this.NeonAscendancy_focusAttempts -= 1;
  let pin = this.NeonAscendancy_FindNodePin(node);
  if IsDefined(pin) {
    this.NeonAscendancy_focusNode = 0;
    this.UntrackCustomPositionMappin();
    this.TrackMappin(pin);
  } else if this.NeonAscendancy_focusAttempts == 0 {
    this.NeonAscendancy_focusNode = 0;
    this
      .m_naInspectorStatus
      .SetText("Waypoint unavailable at this zoom. Zoom in and select Track Waypoint.");
  }
}

@wrapMethod(WorldMapMenuGameController)
protected cb func OnMapNavigationDelay(evt: ref<MapNavigationDelay>) -> Bool {
  let result = wrappedMethod(evt);
  if IsDefined(this.m_naHeaderBar) {
    let focus = this.m_initMappinFocus as AscendancyMapFocus;
    if IsDefined(focus) && focus.contractId > 0 {
      NcMapSetVisualMode(2);
      this.NeonAscendancy_SyncHeaderHighlights();
      this.NeonAscendancy_RefreshPolygonColors();
      this.NeonAscendancy_RefreshContractPins();
      this.NeonAscendancy_RefreshAllNodePinVisuals();
      if focus.trackContract {
        this.NeonAscendancy_TrackContractOnMap(focus.contractId);
      } else {
        this.NeonAscendancy_OpenContractPicker(focus.contractId);
      }
      return result;
    }
    if IsDefined(focus) && focus.nodeId > 0 {
      this.NeonAscendancy_OpenNodeInspector(focus.nodeId);
      this.NeonAscendancy_focusNode = focus.nodeId;
      this.NeonAscendancy_focusAttempts = 40;
      this.NeonAscendancy_TrackRequestedNode();
    }
  }
  return result;
}

@wrapMethod(WorldMapMenuGameController)
protected cb func OnInitialize() -> Bool {
  const res = wrappedMethod();
  NcLogInfo(
    s"WorldMap opened: sanitizer=\(NcIsSanitizerActive()) nodes=\(NcMapGetNodeCount()) mode=\(NcMapGetVisualMode())"
  );
  return res;
}

@wrapMethod(WorldMapMenuGameController)
protected cb func OnEntityAttached() -> Bool {
  NcLogInfo("ContractMapDiag: map attach vanilla begin");
  const res = wrappedMethod();
  NcLogInfo("ContractMapDiag: map attach vanilla end");
  if NcIsSanitizerActive()
    && !IsDefined(this.m_naHeaderBar)
    && !this.IsFastTravelEnabled()
    && !this.IsDelamainTaxiEnabled() {
    if IsDefined(this.m_player) {
      let runner = NeonAscendancy_ContractRunner(this.m_player.GetGame());
      if IsDefined(runner) {
        NcLogInfo("ContractMapDiag: prepare contract pins begin");
        runner.PrepareMap();
        NcLogInfo("ContractMapDiag: prepare contract pins end");
      }
    }
    this.m_naLoggedFirstOverlayTick = false;
    NcLogInfo("ContractMapDiag: build strategic controls begin");
    this.NeonAscendancy_BuildStrategicUi();
    NcLogInfo("ContractMapDiag: initial projection begin");
    this.NeonAscendancy_UpdatePolygonProjection(true);
    NcLogInfo("ContractMapDiag: initial projection end");
  }
  return res;
}

@wrapMethod(WorldMapMenuGameController)
protected cb func OnEntityDetached() -> Bool {
  if IsDefined(this.m_naHeaderBar) {
    this.NeonAscendancy_TeardownStrategicUi();
  }
  return wrappedMethod();
}

@wrapMethod(WorldMapMenuGameController)
protected cb func OnZoomLevelChanged(oldLevel: Int32, newLevel: Int32) -> Bool {
  const res = wrappedMethod(oldLevel, newLevel);
  this.NeonAscendancy_UpdatePolygonProjection(true);
  return res;
}

@wrapMethod(WorldMapMenuGameController)
protected cb func OnZoomTransitionFinished() -> Bool {
  const res = wrappedMethod();
  this.NeonAscendancy_UpdatePolygonProjection(true);
  return res;
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_SetStrategicFocus(group: ref<UiFocusGroup>) -> Void {
  if IsDefined(this.m_naActiveFocus) {
    this.m_naActiveFocus.SetShown(false);
  }
  this.m_naActiveFocus = group;
  this.m_naPressedAction = n"";
  if IsDefined(group) {
    group.SetShown(true);
    if group == this.m_naHeaderFocus {
      group.SetIndex(Clamp(NcMapGetVisualMode(), 0, 2));
    } else {
      group.SetWidget(this.m_naActTrack);
    }
  }
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_RefreshStrategicHints() -> Void {
  let mode = 0;
  if UiIsGamepad(this) && !this.IsFastTravelEnabled() && !this.IsDelamainTaxiEnabled() {
    if IsDefined(this.m_naActiveFocus) {
      mode = 2;
    } else if !inkWidgetRef.IsVisible(this.m_customFilters) {
      mode = 1;
    }
  }
  this.NeonAscendancy_UpdateStrategicHints(mode);
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_UpdateStrategicHints(mode: Int32) -> Void {
  if mode == this.m_naHintMode {
    return;
  }
  this.m_naHintMode = mode;
  let evt = new UpdateInputHintMultipleEvent();
  evt.targetHintContainer = n"WorldMapInputHints";
  let data: InputHintData;
  data.source = n"NeonAscendancy";
  data.sortingPriority = 8;
  data.queuePriority = 8;
  data.action = n"up_button";
  data.localizedLabel = (mode == 2 ? "Move focus" : "Strategic controls");
  evt.AddInputHint(data, mode > 0);
  data.action = n"select";
  data.localizedLabel = GetLocalizedText("UI-UserActions-Select");
  evt.AddInputHint(data, mode == 2);
  data.action = n"back";
  data.localizedLabel = "Return to map";
  evt.AddInputHint(data, mode == 2);
  this.QueueEvent(evt);
}

@wrapMethod(WorldMapMenuGameController)
protected cb func OnBack(userData: ref<IScriptable>) -> Bool {
  if IsDefined(this.m_naHeaderBar) && (!this.m_pressedRMB || UiIsGamepad(this)) {
    if this.m_naActiveFocus == this.m_naHeaderFocus {
      this.NeonAscendancy_SetStrategicFocus(null);
    } else if IsDefined(this.m_naContractPicker) {
      this.NeonAscendancy_CloseContractPicker();
    } else if this.m_naInspectorNodeId > 0 {
      this.NeonAscendancy_CloseNodeInspector();
    } else {
      return wrappedMethod(userData);
    }
    this.m_pressedRMB = false;
    this.PlaySound(n"Button", n"OnPress");
    return true;
  }
  return wrappedMethod(userData);
}

@wrapMethod(WorldMapMenuGameController)
private final func TryTrackQuestOrSetWaypoint() -> Void {
  if IsDefined(this.m_naHeaderBar)
    && IsDefined(this.selectedMappin)
    && (UiIsGamepad(this) || !IsDefined(this.m_naHoveredSurface)) {
    let pin = NeonAscendancy_GetContractPin(this.selectedMappin.GetMappin());
    if IsDefined(pin) && pin.contractId > 0 && pin.IsActive() {
      this.NeonAscendancy_OpenContractPicker(pin.contractId);
      return;
    }
    const nodeId = NeonAscendancy_ResolvePinNodeId(this.selectedMappin.GetMappin());
    if nodeId > 0 {
      this.PlaySound(n"Button", n"OnPress");
      this.NeonAscendancy_OpenNodeInspector(nodeId);
      return;
    }
  }
  wrappedMethod();
}

@wrapMethod(WorldMapMenuGameController)
private final func HandlePressInput(e: ref<inkPointerEvent>) -> Void {
  if !IsDefined(this.m_naHeaderBar) {
    wrappedMethod(e);
    return;
  }
  if e.IsHandled() || e.IsConsumed() {
    return;
  }

  if UiIsGamepad(this) && !this.IsFastTravelEnabled() && !this.IsDelamainTaxiEnabled() {
    let direction = UiDirection(e);
    if IsDefined(this.m_naActiveFocus) {
      if direction.X != 0.0 || direction.Y != 0.0 {
        if this.m_naActiveFocus.Move(direction) {
          this.PlaySound(n"Button", n"OnHover");
        }
        UiConsume(e);
        return;
      }
      if e.IsAction(n"world_map_menu_track_waypoint")
        || e.IsAction(n"click")
        || e.IsAction(n"select") {
        this.m_naPressedAction = this.m_naActiveFocus.GetFocusedAction();
        UiConsume(e);
        return;
      }
    } else if direction.Y < 0.0 && !inkWidgetRef.IsVisible(this.m_customFilters) {
      this.NeonAscendancy_SetStrategicFocus(this.m_naHeaderFocus);
      UiConsume(e);
      return;
    }
  }

  if !UiIsGamepad(this) && IsDefined(this.m_naHoveredSurface) {
    if e.IsAction(n"world_map_menu_move_mouse")
      || e.IsAction(n"world_map_menu_track_waypoint") {
      UiConsume(e);
      return;
    }
  } else if !this.m_isHoveringOverFilters
    && IsDefined(this.selectedMappin)
    && (e.IsAction(n"click") || e.IsAction(n"world_map_menu_zoom_to_mappin")) {
    let pin = NeonAscendancy_GetContractPin(this.selectedMappin.GetMappin());
    if IsDefined(pin) && pin.contractId > 0 && pin.IsActive() {
      this.NeonAscendancy_OpenContractPicker(pin.contractId);
      UiConsume(e);
      return;
    }
    const nodeId = NeonAscendancy_ResolvePinNodeId(this.selectedMappin.GetMappin());
    if nodeId > 0 {
      this.PlaySound(n"Button", n"OnPress");
      this.NeonAscendancy_OpenNodeInspector(nodeId);
      UiConsume(e);
      return;
    }
  }
  wrappedMethod(e);
}

@wrapMethod(WorldMapMenuGameController)
private final func HandleReleaseInput(e: ref<inkPointerEvent>) -> Void {
  if IsDefined(this.m_naActiveFocus)
    && UiIsGamepad(this)
    && !e.IsHandled()
    && !e.IsConsumed() {
    let direction = UiDirection(e);
    if direction.X != 0.0 || direction.Y != 0.0 {
      UiConsume(e);
      return;
    }
    if e.IsAction(n"world_map_menu_track_waypoint")
      || e.IsAction(n"click")
      || e.IsAction(n"select") {
      let name = this.m_naPressedAction;
      this.m_naPressedAction = n"";
      this.m_pressedRMB = false;
      UiConsume(e);
      if NotEquals(name, n"")
        && Equals(name, this.m_naActiveFocus.GetFocusedAction()) {
        this.NeonAscendancy_ActivateMapButton(name);
      }
      return;
    }
  }
  wrappedMethod(e);
}

