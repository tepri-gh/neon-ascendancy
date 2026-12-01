module NeonAscendancy.Map

import NeonAscendancy.Core.*

// World Map Pass 1 Strategic UI (docs/design/ui-architecture.md §1):
// 1. Filled bounded-Voronoi inkShape territory overlay inside EntityPreview
//    (above MapImage, below GPS/labels/pins), projected via 4-anchor homography.
// 2. Top Map Mode bar (Territory / Loyalty / Contracts & Ops / Polygons toggle)
//    + Hybrid Ascendancy Hub toggle button.
// 3. Docked right-hand Tactical Node Inspector Drawer with live C++ WorldSim
//    actions (Assault, City Hall Claim, Covert Ops, Loyalty Spend, Track Waypoint).
@addField(WorldMapMenuGameController)
private let m_naPolyOverlay: wref<inkCanvas>;

@addField(WorldMapMenuGameController)
private let m_naPolyShapes: array<wref<inkShape>>;

@addField(WorldMapMenuGameController)
private let m_naPolyNodeIds: array<Int32>;

@addField(WorldMapMenuGameController)
private let m_naAnchorWidgets: array<wref<inkWidget>>;

@addField(WorldMapMenuGameController)
private let m_naLastAnchorHash: Float;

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
private let m_naBtnHub: wref<inkCanvas>;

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
private let m_naInspectorMappin: wref<BaseWorldMapMappinController>;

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

private func NeonAscendancy_MakeHudText(label: String, fontSize: Int32, color: HDRColor, wrapWidth: Float) -> ref<inkText> {
  let t = new inkText();
  t
    .SetFontFamily("base\\gameplay\\gui\\fonts\\blender\\blender.inkfontfamily", n"Bold");
  t.SetFontSize(fontSize);
  t.SetTintColor(color);
  t.SetText(label);
  if wrapWidth > 0.0 {
    t.SetWrapping(true, wrapWidth, textWrappingPolicy.Default);
  }
  return t;
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_CreateButton(
  parent: wref<inkCompoundWidget>,
  btnName: CName,
  label: String,
  width: Float,
  height: Float,
  accent: HDRColor
) -> ref<inkCanvas> {
  let btn = new inkCanvas();
  btn.SetName(btnName);
  btn.SetSize(Vector2(width, height));
  btn.SetInteractive(true);
  btn.SetMargin(inkMargin(4.0, 4.0, 4.0, 4.0));

  let bg = new inkRectangle();
  bg.SetName(n"bg");
  bg.SetAnchor(inkEAnchor.Fill);
  bg.SetTintColor(HDRColor(0.05, 0.07, 0.11, 0.9));
  bg.Reparent(btn);

  let bar = new inkRectangle();
  bar.SetName(n"bar");
  bar.SetAnchor(inkEAnchor.TopFillHorizontaly);
  bar.SetSize(Vector2(width, 3.0));
  bar.SetTintColor(accent);
  bar.Reparent(btn);

  let txt = NeonAscendancy_MakeHudText(label, 22, HDRColor(0.92, 0.97, 1.0, 1.0), 0.0);
  txt.SetName(n"label");
  txt.SetAnchor(inkEAnchor.Centered);
  txt.SetAnchorPoint(Vector2(0.5, 0.5));
  txt.Reparent(btn);

  btn.RegisterToCallback(n"OnRelease", this, n"OnNeonMapButtonRelease");
  btn.RegisterToCallback(n"OnEnter", this, n"OnNeonUiHoverEnter");
  btn.RegisterToCallback(n"OnLeave", this, n"OnNeonUiHoverLeave");
  btn.Reparent(parent);
  return btn;
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_SetButtonHighlight(btn: wref<inkCanvas>, active: Bool, accent: HDRColor) -> Void {
  if !IsDefined(btn) {
    return;
  }
  let bg = btn.GetWidgetByPathName(n"bg") as inkRectangle;
  if IsDefined(bg) {
    if active {
      bg
        .SetTintColor(
          HDRColor(accent.Red * 0.35, accent.Green * 0.35, accent.Blue * 0.35, 0.95)
        );
    } else {
      bg.SetTintColor(HDRColor(0.05, 0.07, 0.11, 0.88));
    }
  }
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
  this.m_naLastAnchorHash = -9.99999e5;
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

      ArrayClear(this.m_naPolyShapes);
      ArrayClear(this.m_naPolyNodeIds);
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
          shape.Reparent(overlay);
          ArrayPush(this.m_naPolyShapes, shape);
          ArrayPush(this.m_naPolyNodeIds, nodeId);
        }
        i += 1;
      }
      this.NeonAscendancy_RefreshPolygonColors();
    }
  }

  // 2. Top-center Strategic Header Bar (Map Modes + Polygons toggle + Ascendancy Hub toggle).
  let header = new inkHorizontalPanel();
  header.SetName(n"NeonAscendancy_HeaderBar");
  header.SetAnchor(inkEAnchor.TopCenter);
  header.SetAnchorPoint(Vector2(0.5, 0.0));
  header.SetMargin(inkMargin(0.0, 184.0, 0.0, 0.0));
  header.SetFitToContent(true);
  header.SetInteractive(true);
  header.RegisterToCallback(n"OnEnter", this, n"OnNeonUiHoverEnter");
  header.RegisterToCallback(n"OnLeave", this, n"OnNeonUiHoverLeave");
  header.Reparent(rootCompound);
  this.m_naHeaderBar = header;

  const cyan = HDRColor(0.18, 0.88, 0.96, 1.0);
  const amber = HDRColor(0.98, 0.72, 0.16, 1.0);
  const gold = HDRColor(1.0, 0.84, 0.3, 1.0);
  const crimson = HDRColor(0.95, 0.26, 0.36, 1.0);

  this.m_naModeBtnTerritory = this
    .NeonAscendancy_CreateButton(header, n"na_mode_territory", "TERRITORY", 170.0, 46.0, cyan);
  this.m_naModeBtnLoyalty = this
    .NeonAscendancy_CreateButton(header, n"na_mode_loyalty", "LOYALTY", 150.0, 46.0, amber);
  this.m_naModeBtnOps = this
    .NeonAscendancy_CreateButton(header, n"na_mode_ops", "CONTRACTS & OPS", 220.0, 46.0, gold);
  this.m_naBtnPolygons = this
    .NeonAscendancy_CreateButton(header, n"na_toggle_polys", "ZONES: ON", 150.0, 46.0, cyan);
  this.m_naBtnHub = this
    .NeonAscendancy_CreateButton(header, n"na_open_hub", "ASCENDANCY HUB", 220.0, 46.0, crimson);
  this.NeonAscendancy_SyncHeaderHighlights();

  // 3. Docked Right-Hand Tactical Node Inspector Drawer (hidden until a node pin is clicked).
  let drawer = new inkCanvas();
  drawer.SetName(n"NeonAscendancy_NodeInspector");
  drawer.SetAnchor(inkEAnchor.CenterRight);
  drawer.SetAnchorPoint(Vector2(1.0, 0.5));
  drawer.SetMargin(inkMargin(0.0, 20.0, 48.0, 0.0));
  drawer.SetSize(Vector2(510.0, 760.0));
  drawer.SetInteractive(true);
  drawer.SetVisible(false);
  drawer.RegisterToCallback(n"OnEnter", this, n"OnNeonUiHoverEnter");
  drawer.RegisterToCallback(n"OnLeave", this, n"OnNeonUiHoverLeave");
  drawer.Reparent(rootCompound);
  this.m_naInspectorPanel = drawer;

  let drawerBg = new inkRectangle();
  drawerBg.SetAnchor(inkEAnchor.Fill);
  drawerBg.SetTintColor(HDRColor(0.03, 0.05, 0.08, 0.94));
  drawerBg.Reparent(drawer);

  let drawerAccent = new inkRectangle();
  drawerAccent.SetAnchor(inkEAnchor.TopFillHorizontaly);
  drawerAccent.SetSize(Vector2(510.0, 4.0));
  drawerAccent.SetTintColor(cyan);
  drawerAccent.Reparent(drawer);

  let vstack = new inkVerticalPanel();
  vstack.SetAnchor(inkEAnchor.Fill);
  vstack.SetMargin(inkMargin(20.0, 18.0, 20.0, 18.0));
  vstack.SetFitToContent(false);
  vstack.Reparent(drawer);

  // Title row + close button
  let titleRow = new inkHorizontalPanel();
  titleRow.SetFitToContent(true);
  titleRow.Reparent(vstack);

  let titleTxt = NeonAscendancy_MakeHudText("NODE INSPECTOR", 30, cyan, 390.0);
  titleTxt.SetMargin(inkMargin(0.0, 4.0, 10.0, 8.0));
  titleTxt.Reparent(titleRow);
  this.m_naInspectorTitle = titleTxt;

  let closeBtn = this
    .NeonAscendancy_CreateButton(titleRow, n"na_insp_close", "X", 48.0, 40.0, crimson);
  if IsDefined(closeBtn) {
    closeBtn.SetVisible(true);
  }

  // Live tactical telemetry body
  let bodyTxt = NeonAscendancy_MakeHudText("", 22, HDRColor(0.88, 0.94, 0.98, 1.0), 466.0);
  bodyTxt.SetMargin(inkMargin(0.0, 8.0, 0.0, 12.0));
  bodyTxt.Reparent(vstack);
  this.m_naInspectorBody = bodyTxt;

  // Action buttons
  this.m_naActAssault = this
    .NeonAscendancy_CreateButton(vstack, n"na_act_assault", "LAUNCH ASSAULT", 460.0, 46.0, crimson);
  this.m_naActClaim = this
    .NeonAscendancy_CreateButton(vstack, n"na_act_claim", "FILE CITY HALL CLAIM", 460.0, 46.0, gold);

  let opsRow = new inkHorizontalPanel();
  opsRow.SetFitToContent(true);
  opsRow.Reparent(vstack);
  this.m_naActWiretap = this
    .NeonAscendancy_CreateButton(opsRow, n"na_act_wiretap", "WIRETAP", 146.0, 44.0, amber);
  this.m_naActSabotage = this
    .NeonAscendancy_CreateButton(opsRow, n"na_act_sabotage", "SABOTAGE", 146.0, 44.0, amber);
  this.m_naActUnrest = this
    .NeonAscendancy_CreateButton(opsRow, n"na_act_unrest", "UNREST", 146.0, 44.0, amber);

  let loyRow = new inkHorizontalPanel();
  loyRow.SetFitToContent(true);
  loyRow.Reparent(vstack);
  this.m_naActLoyaltyUp = this
    .NeonAscendancy_CreateButton(loyRow, n"na_act_loy_up", "LOYALTY +2500 E$", 224.0, 44.0, cyan);
  this.m_naActLoyaltyDown = this
    .NeonAscendancy_CreateButton(loyRow, n"na_act_loy_down", "LOYALTY -2500 E$", 224.0, 44.0, cyan);

  this.m_naActTrack = this
    .NeonAscendancy_CreateButton(vstack, n"na_act_track", "TRACK WAYPOINT", 460.0, 44.0, cyan);

  let statusTxt = NeonAscendancy_MakeHudText("", 20, gold, 466.0);
  statusTxt.SetMargin(inkMargin(0.0, 12.0, 0.0, 0.0));
  statusTxt.Reparent(vstack);
  this.m_naInspectorStatus = statusTxt;

  NcLogInfo(s"WorldMapOverlay: built ui shapes=\(ArraySize(this.m_naPolyShapes))");
  this.NeonAscendancy_StartOverlayTicker();
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_TeardownStrategicUi() -> Void {
  if IsDefined(this.m_naTickProxy) {
    this.m_naTickProxy.Stop();
    this.m_naTickProxy = null;
  }
  let rootCompound = this.GetRootCompoundWidget();
  if IsDefined(rootCompound) {
    if IsDefined(this.m_naHeaderBar) {
      rootCompound.RemoveChild(this.m_naHeaderBar);
    }
    if IsDefined(this.m_naInspectorPanel) {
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
  this.m_naInspectorPanel = null;
  this.m_naInspectorNodeId = 0;
  this.m_naInspectorMappin = null;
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
  this.m_naTickProxy = this.m_naHeaderBar.PlayAnimation(anim);
  if IsDefined(this.m_naTickProxy) {
    this
      .m_naTickProxy
      .RegisterToCallback(inkanimEventType.OnFinish, this, n"OnNeonOverlayTick");
  }
}

@addMethod(WorldMapMenuGameController)
protected cb func OnNeonOverlayTick(proxy: ref<inkAnimProxy>) -> Bool {
  if this.m_entityAttached {
    this.NeonAscendancy_UpdatePolygonProjection(false);
    this.NeonAscendancy_StartOverlayTicker();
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
private final func NeonAscendancy_UpdatePolygonProjection(force: Bool) -> Void {
  if !IsDefined(this.m_naPolyOverlay) {
    return;
  }
  this.m_naPolyOverlay.SetVisible(this.m_naOverlayVisible);
  if !this.m_naOverlayVisible {
    return;
  }
  if !this.NeonAscendancy_FindAnchorWidgets() {
    return;
  }

  // Convert global viewport coords to m_naPolyOverlay local pixel coords dynamically
  // (works at 1080p, 1440p, 4K, ultrawide with zero hardcoded resolution constants).
  const origin = WidgetUtils.LocalToGlobal(this.m_naPolyOverlay);
  const probe = WidgetUtils.LocalToGlobal(this.m_naPolyOverlay, Vector2(1000.0, 1000.0));
  let scaleX = (probe.X - origin.X) / 1000.0;
  let scaleY = (probe.Y - origin.Y) / 1000.0;
  if AbsF(scaleX) < 0.001 {
    scaleX = 1.0;
  }
  if AbsF(scaleY) < 0.001 {
    scaleY = 1.0;
  }

  let hash = 0.0;
  let a = 0;
  while a < 4 {
    const g = WidgetUtils.LocalToGlobal(this.m_naAnchorWidgets[a]);
    const lx = (g.X - origin.X) / scaleX;
    const ly = (g.Y - origin.Y) / scaleY;
    NcMapSetAnchorScreen(a, lx, ly);
    hash += lx * Cast<Float>((a + 1)) + ly * Cast<Float>((a + 5));
    a += 1;
  }

  if !force && AbsF(hash - this.m_naLastAnchorHash) < 0.5 {
    return;
  }
  this.m_naLastAnchorHash = hash;

  if !NcMapUpdateHomography() {
    return;
  }

  const count = ArraySize(this.m_naPolyShapes);
  let i = 0;
  let drawn = 0;
  while i < count {
    let shape = this.m_naPolyShapes[i];
    const nodeId = this.m_naPolyNodeIds[i];
    if IsDefined(shape) {
      const vc = NcMapGetNodePolyVertCount(nodeId);
      if vc >= 3 {
        let verts: array<Vector2>;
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
  const cyan = HDRColor(0.18, 0.88, 0.96, 1.0);
  const amber = HDRColor(0.98, 0.72, 0.16, 1.0);
  const gold = HDRColor(1.0, 0.84, 0.3, 1.0);
  this
    .NeonAscendancy_SetButtonHighlight(this.m_naModeBtnTerritory, mode == 0, cyan);
  this
    .NeonAscendancy_SetButtonHighlight(this.m_naModeBtnLoyalty, mode == 1, amber);
  this.NeonAscendancy_SetButtonHighlight(this.m_naModeBtnOps, mode == 2, gold);
  this
    .NeonAscendancy_SetButtonHighlight(this.m_naBtnPolygons, this.m_naOverlayVisible, cyan);
  this
    .NeonAscendancy_SetButtonLabel(this.m_naBtnPolygons, this.m_naOverlayVisible ? "ZONES: ON" : "ZONES: OFF");
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_OpenNodeInspector(nodeId: Int32, mappinCtrl: wref<BaseWorldMapMappinController>) -> Void {
  if nodeId <= 0 || !IsDefined(this.m_naInspectorPanel) {
    return;
  }
  this.m_naInspectorNodeId = nodeId;
  this.m_naInspectorMappin = mappinCtrl;
  this.m_naInspectorPanel.SetVisible(true);
  if IsDefined(this.m_naInspectorStatus) {
    this.m_naInspectorStatus.SetText("");
  }
  this.NeonAscendancy_RefreshInspector();
  this.NeonAscendancy_RefreshPolygonColors();
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_CloseNodeInspector() -> Void {
  this.m_naInspectorNodeId = 0;
  this.m_naInspectorMappin = null;
  if IsDefined(this.m_naInspectorPanel) {
    this.m_naInspectorPanel.SetVisible(false);
  }
  this.m_isHoveringOverFilters = false;
  this.NeonAscendancy_RefreshPolygonColors();
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_RefreshInspector() -> Void {
  const nodeId = this.m_naInspectorNodeId;
  if nodeId <= 0 {
    return;
  }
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
}

@addMethod(WorldMapMenuGameController)
private final func NeonAscendancy_CurrentGameSeconds() -> Int32 {
  if !IsDefined(this.m_player) {
    return 0;
  }
  let ts = GameInstance.GetTimeSystem(this.m_player.GetGame());
  if !IsDefined(ts) {
    return 0;
  }
  return GameTime.GetSeconds(ts.GetGameTime());
}

@addMethod(WorldMapMenuGameController)
protected cb func OnNeonUiHoverEnter(evt: ref<inkPointerEvent>) -> Bool {
  this.m_isHoveringOverFilters = true;
  return true;
}

@addMethod(WorldMapMenuGameController)
protected cb func OnNeonUiHoverLeave(evt: ref<inkPointerEvent>) -> Bool {
  this.m_isHoveringOverFilters = false;
  return true;
}

@addMethod(WorldMapMenuGameController)
protected cb func OnNeonMapButtonRelease(evt: ref<inkPointerEvent>) -> Bool {
  if !evt.IsAction(n"click") {
    return false;
  }
  let target = evt.GetCurrentTarget();
  if !IsDefined(target) {
    return false;
  }
  const btnName = target.GetName();
  evt.Handle();
  this.PlaySound(n"Button", n"OnPress");

  if Equals(btnName, n"na_mode_territory") {
    NcMapSetVisualMode(0);
    this.NeonAscendancy_SyncHeaderHighlights();
    this.NeonAscendancy_RefreshPolygonColors();
    this.NeonAscendancy_RefreshAllNodePinVisuals();
    return true;
  }
  if Equals(btnName, n"na_mode_loyalty") {
    NcMapSetVisualMode(1);
    this.NeonAscendancy_SyncHeaderHighlights();
    this.NeonAscendancy_RefreshPolygonColors();
    this.NeonAscendancy_RefreshAllNodePinVisuals();
    return true;
  }
  if Equals(btnName, n"na_mode_ops") {
    NcMapSetVisualMode(2);
    this.NeonAscendancy_SyncHeaderHighlights();
    this.NeonAscendancy_RefreshPolygonColors();
    this.NeonAscendancy_RefreshAllNodePinVisuals();
    return true;
  }
  if Equals(btnName, n"na_toggle_polys") {
    this.m_naOverlayVisible = !this.m_naOverlayVisible;
    this.NeonAscendancy_SyncHeaderHighlights();
    this.NeonAscendancy_UpdatePolygonProjection(true);
    return true;
  }
  if Equals(btnName, n"na_open_hub") {
    // Hybrid Entry Point C toggle — opens the 5-tab Ascendancy Hub in Pass 2.
    if IsDefined(this.m_naInspectorPanel) && !this.m_naInspectorPanel.IsVisible() {
      this.m_naInspectorPanel.SetVisible(true);
      if IsDefined(this.m_naInspectorTitle) {
        this.m_naInspectorTitle.SetText("ASCENDANCY HUB (PASS 2)");
      }
      if IsDefined(this.m_naInspectorBody) {
        this
          .m_naInspectorBody
          .SetText(
            "Map Header Toggle wired!\n\nFull 5-tab Ascendancy Hub (Overview & Economy, Politics & City Hall, Espionage, NCSE & N54 Wire, Contracts) lands in Pass 2."
          );
      }
    } else if IsDefined(this.m_naInspectorStatus) {
      this
        .m_naInspectorStatus
        .SetText("Ascendancy Hub 5-tab shell lands in Pass 2.");
    }
    return true;
  }
  if Equals(btnName, n"na_insp_close") {
    this.NeonAscendancy_CloseNodeInspector();
    return true;
  }

  const nodeId = this.m_naInspectorNodeId;
  if nodeId <= 0 {
    return true;
  }
  const nowSec = this.NeonAscendancy_CurrentGameSeconds();
  let feedback = "";
  if Equals(btnName, n"na_act_assault") {
    feedback = NcMapActionAssault(nodeId, nowSec);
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
    if IsDefined(this.m_naInspectorMappin) {
      this.UntrackCustomPositionMappin();
      this.TrackMappin(this.m_naInspectorMappin);
      this.PlaySound(n"MapPin", n"OnEnable");
      feedback = "GPS waypoint locked to node.";
    } else {
      feedback = "Hover pin again to lock GPS waypoint.";
    }
  }

  if IsDefined(this.m_naInspectorStatus) && StrLen(feedback) > 0 {
    this.m_naInspectorStatus.SetText(feedback);
  }
  this.NeonAscendancy_RefreshInspector();
  this.NeonAscendancy_RefreshPolygonColors();
  this.NeonAscendancy_RefreshAllNodePinVisuals();
  return true;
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
  const res = wrappedMethod();
  this.NeonAscendancy_BuildStrategicUi();
  this.NeonAscendancy_UpdatePolygonProjection(true);
  return res;
}

@wrapMethod(WorldMapMenuGameController)
protected cb func OnEntityDetached() -> Bool {
  this.NeonAscendancy_TeardownStrategicUi();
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

@wrapMethod(WorldMapMenuGameController)
private final func TryTrackQuestOrSetWaypoint() -> Void {
  if IsDefined(this.selectedMappin) {
    const nodeId = NeonAscendancy_ResolvePinNodeId(this.selectedMappin.GetMappin());
    if nodeId > 0 {
      this.PlaySound(n"Button", n"OnPress");
      this.NeonAscendancy_OpenNodeInspector(nodeId, this.selectedMappin);
      return;
    }
  }
  wrappedMethod();
}

@wrapMethod(WorldMapMenuGameController)
private final func HandlePressInput(e: ref<inkPointerEvent>) -> Void {
  if !this.m_isHoveringOverFilters
    && IsDefined(this.selectedMappin)
    && (e.IsAction(n"click") || e.IsAction(n"world_map_menu_zoom_to_mappin")) {
    const nodeId = NeonAscendancy_ResolvePinNodeId(this.selectedMappin.GetMappin());
    if nodeId > 0 {
      this.PlaySound(n"Button", n"OnPress");
      this.NeonAscendancy_OpenNodeInspector(nodeId, this.selectedMappin);
      return;
    }
  }
  wrappedMethod(e);
}

