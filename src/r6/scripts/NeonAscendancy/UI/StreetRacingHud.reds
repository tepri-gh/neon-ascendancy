module NeonAscendancy.UI

import NeonAscendancy.Core.*
import NeonAscendancy.Gameplay.*

// Codeware-free Cyberpunk 2077 Street Racing HUD overlay attached directly to the
// fullscreen HUD layer root above the minimap and driving HUD.
// Renders:
//   1. Diegetic start-line prompt ([F] ENTER STREET RACE — <TRACK> (E$ <FEE>))
//   2. Big center countdown (3 / 2 / 1 / GO!) & staging status
//   3. Top-center live race telemetry strip (Track Name, Position 1ST/5, CP 14/28, Timer 01:42.3)
//      + Wrong-Way / Off-Track / Return-to-Vehicle warning pill
//   4. Post-race Finish / Abort banner with real wallet payout, Street Cred XP, and PB badge
@addField(MinimapContainerController)
private let NeonAscendancy_raceHudHost: wref<inkCompoundWidget>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceHudRoot: wref<inkCanvas>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceHudTickProxy: ref<inkAnimProxy>;

@addField(MinimapContainerController)
private let NeonAscendancy_racePromptPanel: wref<inkCanvas>;

@addField(MinimapContainerController)
private let NeonAscendancy_racePromptTitle: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_racePromptSub: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceTelemetryPanel: wref<inkCanvas>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceTrackTitle: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_racePosValue: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceCpValue: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceCpDist: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceGuide: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceTimeValue: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceWarnPanel: wref<inkCanvas>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceWarnText: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceCountPanel: wref<inkCanvas>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceCountSub: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceCountBig: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceBannerPanel: wref<inkCanvas>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceBannerTitle: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceBannerTrack: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceBannerStats: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceBannerReward: wref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_raceBannerPb: wref<inkText>;

// CameraSystem.ProjectPoint(Vector4) -> Vector4 is the native projection API
// in refs/cyberpunk/orphans.swift. Use its normalized screen coordinates and
// camera-space depth to distinguish an off-screen gate from one behind V.
private class RacingGateWidgets extends IScriptable {
  public let root: ref<inkCanvas>;
  public let frame: ref<inkImage>;
  public let chevron: ref<inkImage>;
  public let finish: ref<inkImage>;
  public let distance: ref<inkText>;
}

private func RacingImage(
  parent: ref<inkCompoundWidget>,
  part: CName,
  x: Float,
  y: Float,
  width: Float,
  height: Float
) -> ref<inkImage> {
  let image = new inkImage();
  image.SetAtlasResource(r"mod\\neon_ascendancy\\ui\\racing_icons.inkatlas");
  image.SetTexturePart(part);
  image.SetSize(Vector2(width, height));
  image.SetTintColor(UiCyan());
  image.SetInteractive(false);
  UiPosition(image, x, y);
  image.Reparent(parent);
  return image;
}

private func BuildRacingGate(parent: ref<inkCanvas>) -> ref<RacingGateWidgets> {
  let gate = new RacingGateWidgets();
  gate.root = UiCanvas(parent, 0.0, 0.0, 260.0, 190.0);
  gate.root.SetAnchorPoint(Vector2(0.5, 0.5));
  gate.root.SetRenderTransformPivot(Vector2(0.5, 0.5));
  gate.root.SetInteractive(false);
  gate.frame = RacingImage(gate.root, n"na_race_gate_frame", 0.0, 0.0, 260.0, 140.0);
  gate.chevron = RacingImage(gate.root, n"na_race_gate_chevron", 82.0, 30.0, 96.0, 64.0);
  gate.finish = RacingImage(gate.root, n"na_race_finish_flag", 90.0, 24.0, 80.0, 80.0);
  UiPlate(gate.root, 60.0, 148.0, 140.0, 36.0, UiSurfaceStyle.Overlay);
  gate.distance = UiText("", 24, UiCyan(), 0.0, true);
  UiConstrainText(gate.distance, 140.0, 34.0);
  gate.distance.SetHorizontalAlignment(textHorizontalAlignment.Center);
  UiPosition(gate.distance, 60.0, 149.0);
  gate.distance.Reparent(gate.root);
  gate.root.SetVisible(false);
  return gate;
}

@addField(MinimapContainerController)
private let NeonAscendancy_racingGate: ref<RacingGateWidgets>;

@addField(MinimapContainerController)
private let NeonAscendancy_racingGhost: ref<RacingGateWidgets>;

@addField(MinimapContainerController)
private let NeonAscendancy_racingEdge: ref<inkImage>;

@addField(MinimapContainerController)
private let NeonAscendancy_racingCorner: ref<inkCanvas>;

@addField(MinimapContainerController)
private let NeonAscendancy_racingCornerText: ref<inkText>;

@addField(MinimapContainerController)
private let NeonAscendancy_racingCornerIcon: ref<inkImage>;

@addMethod(MinimapContainerController)
private final func NeonAscendancy_UpdateRacingGate(
  gate: ref<RacingGateWidgets>,
  game: GameInstance,
  point: Vector4,
  ghost: Bool,
  finish: Bool
) -> Void {
  gate.root.SetVisible(false);
  if point.W <= 0.0 {
    return;
  }
  let camera = GameInstance.GetCameraSystem(game);
  let transform: Transform;
  if !IsDefined(camera) || !camera.GetActiveCameraWorldTransform(transform) {
    return;
  }
  const position = point + Vector4(0.0, 0.0, 3.0, 0.0);
  const direction = position - Transform.GetPosition(transform);
  const depth = Vector4.Dot(direction, camera.GetActiveCameraForward());
  const projected = camera.ProjectPoint(position);
  const size = this.NeonAscendancy_raceHudHost.GetSize();
  if size.X < 320.0 || size.Y < 240.0 {
    return;
  }
  const visible = depth > 0.0 && AbsF(projected.X) < 0.88 && AbsF(projected.Y) < 0.78;
  if visible {
    const distance = Vector4.Length(direction);
    UiPosition(
      gate.root,
      (projected.X + 1.0) * size.X * 0.5,
      (1.0 - projected.Y) * size.Y * 0.5
    );
    const scale = ClampF(95.0 / MaxF(1.0, distance), 0.55, 1.35);
    gate.root.SetScale(Vector2(scale, scale));
    gate.root.SetOpacity(ghost ? 0.35 : 1.0);
    gate
      .frame
      .SetOpacity(ghost ? 1.0 : 0.75 + 0.25 * SinF((NcRaceGetElapsedSec() * 5.0)));
    gate.finish.SetVisible(finish);
    gate.chevron.SetVisible(!finish);
    gate.distance.SetText(s"\(RoundF(distance)) M");
    gate.root.SetVisible(true);
  } else if !ghost {
    // Intersect the target bearing with a safe screen rectangle. Behind-camera
    // bearings come from camera axes so reversing the car never flips guidance.
    let dx = projected.X * size.X * 0.5;
    let dy = -projected.Y * size.Y * 0.5;
    if depth <= 0.0 {
      dx = Vector4.Dot(direction, camera.GetActiveCameraRight());
      dy = -Vector4.Dot(direction, camera.GetActiveCameraUp());
      if AbsF(dx) + AbsF(dy) < 0.01 {
        dy = 1.0;
      }
    }
    const ratio = MaxF(AbsF(dx) / (size.X * 0.5 - 90.0), AbsF(dy) / (size.Y * 0.5 - 100.0));
    if ratio > 0.0 {
      let edge = this.NeonAscendancy_racingEdge;
      UiPosition(edge, size.X * 0.5 + dx / ratio, size.Y * 0.5 + dy / ratio);
      const bearing = Vector4.ToRotation(Vector4(dx, -dy, 0.0, 0.0));
      edge.SetRotation(-bearing.Yaw);
      edge.SetVisible(true);
    }
  }
}

private func NeonAscendancy_FormatOrdinal(place: Int32) -> String {
  switch place {
    case 1:
      return "1ST";
    case 2:
      return "2ND";
    case 3:
      return "3RD";
  }
  if place <= 0 {
    return "--";
  }
  return s"\(place)TH";
}

private func NeonAscendancy_PlaceColor(place: Int32) -> HDRColor {
  if place == 1 {
    return UiGold();
  }
  if place == 2 || place == 3 {
    return UiCyan();
  }
  return UiCrimson();
}

@addMethod(MinimapContainerController)
private final func NeonAscendancy_FindHudFullscreenHost() -> wref<inkCompoundWidget> {
  let cur = this.GetRootWidget();
  let topCompound: wref<inkCompoundWidget>;
  while IsDefined(cur) {
    let cmp = cur as inkCompoundWidget;
    if IsDefined(cmp) {
      topCompound = cmp;
    }
    cur = cur.GetParentWidget();
  }
  return topCompound;
}

@addMethod(MinimapContainerController)
private final func NeonAscendancy_EnsureRaceHudBuilt() -> Void {
  if IsDefined(this.NeonAscendancy_raceHudRoot) {
    return;
  }
  let host = this.NeonAscendancy_FindHudFullscreenHost();
  if !IsDefined(host) {
    return;
  }
  host.RemoveChildByName(n"NeonAscendancy_StreetRacingHudRoot");

  let root = new inkCanvas();
  root.SetName(n"NeonAscendancy_StreetRacingHudRoot");
  root.SetAnchor(inkEAnchor.Fill);
  root.SetInteractive(false);
  root.Reparent(host);
  this.NeonAscendancy_raceHudHost = host;
  this.NeonAscendancy_raceHudRoot = root;

  this.NeonAscendancy_racingGhost = BuildRacingGate(root);
  this.NeonAscendancy_racingGate = BuildRacingGate(root);
  this.NeonAscendancy_racingEdge = RacingImage(root, n"na_race_arrow_straight", 0.0, 0.0, 64.0, 64.0);
  this.NeonAscendancy_racingEdge.SetAnchorPoint(Vector2(0.5, 0.5));
  this.NeonAscendancy_racingEdge.SetRenderTransformPivot(Vector2(0.5, 0.5));
  this.NeonAscendancy_racingEdge.SetVisible(false);
  let corner = UiCanvas(root, 0.0, 220.0, 600.0, 60.0);
  corner.SetAnchor(inkEAnchor.TopCenter);
  corner.SetAnchorPoint(Vector2(0.5, 0.0));
  UiPlate(corner, 0.0, 0.0, 600.0, 60.0, UiSurfaceStyle.Overlay);
  this.NeonAscendancy_racingCornerIcon = RacingImage(corner, n"na_race_arrow_straight", 12.0, 6.0, 48.0, 48.0);
  let cornerText = UiText("", 28, UiCyan(), 0.0, true);
  UiConstrainText(cornerText, 516.0, 44.0);
  UiPosition(cornerText, 72.0, 10.0);
  cornerText.Reparent(corner);
  this.NeonAscendancy_racingCornerText = cornerText;
  this.NeonAscendancy_racingCorner = corner;
  corner.SetVisible(false);

  // 1. Diegetic Start-Line Prompt Banner (bottom-center).
  let promptPanel = UiCanvas(root, 0.0, -290.0, 1400.0, 128.0);
  promptPanel.SetAnchor(inkEAnchor.BottomCenter);
  promptPanel.SetAnchorPoint(Vector2(0.5, 1.0));
  promptPanel.SetInteractive(false);
  UiPlate(promptPanel, 0.0, 0.0, 1400.0, 128.0, UiSurfaceStyle.Overlay);
  UiRect(promptPanel, 2.0, 2.0, 8.0, 124.0, UiCyan());
  UiRect(promptPanel, 1390.0, 2.0, 8.0, 124.0, UiCrimson());

  let pTitle = UiText("", 36, UiCyan(), 0.0, true);
  UiConstrainText(pTitle, 1340.0, 54.0);
  pTitle.SetHorizontalAlignment(textHorizontalAlignment.Center);
  pTitle.SetVerticalAlignment(textVerticalAlignment.Center);
  pTitle.SetLetterCase(textLetterCase.UpperCase);
  UiPosition(pTitle, 30.0, 16.0);
  pTitle.Reparent(promptPanel);

  let pSub = UiText("", 24, UiBodyColor(), 0.0, false);
  UiConstrainText(pSub, 1340.0, 40.0);
  pSub.SetHorizontalAlignment(textHorizontalAlignment.Center);
  pSub.SetVerticalAlignment(textVerticalAlignment.Center);
  UiPosition(pSub, 30.0, 74.0);
  pSub.Reparent(promptPanel);

  promptPanel.SetVisible(false);
  this.NeonAscendancy_racePromptPanel = promptPanel;
  this.NeonAscendancy_racePromptTitle = pTitle;
  this.NeonAscendancy_racePromptSub = pSub;

  // 2. Top-Center Live Race Telemetry Strip.
  let tele = UiCanvas(root, 0.0, 48.0, 1500.0, 156.0);
  tele.SetAnchor(inkEAnchor.TopCenter);
  tele.SetAnchorPoint(Vector2(0.5, 0.0));
  tele.SetInteractive(false);
  UiPlate(tele, 0.0, 0.0, 1500.0, 156.0, UiSurfaceStyle.Overlay);
  UiHeaderBand(tele, 0.0, 0.0, 1500.0, 44.0);

  let trackLbl = UiText("", 26, UiCyan(), 0.0, true);
  UiConstrainText(trackLbl, 1020.0, 38.0);
  trackLbl.SetLetterCase(textLetterCase.UpperCase);
  UiPosition(trackLbl, 24.0, 4.0);
  trackLbl.Reparent(tele);

  // Column 1: POSITION
  let posCap = UiText("POSITION", 20, UiMutedColor(), 0.0, false);
  UiConstrainText(posCap, 420.0, 26.0);
  UiPosition(posCap, 32.0, 56.0);
  posCap.Reparent(tele);

  let posVal = UiText("1ST / 5", 52, UiGold(), 0.0, true);
  UiConstrainText(posVal, 420.0, 66.0);
  UiPosition(posVal, 32.0, 82.0);
  posVal.Reparent(tele);

  UiRect(tele, 486.0, 56.0, 2.0, 86.0, UiCrimson()).SetOpacity(0.45);

  // Column 2: CHECKPOINT + Distance
  let cpCap = UiText("CHECKPOINT", 20, UiMutedColor(), 0.0, false);
  UiConstrainText(cpCap, 460.0, 26.0);
  cpCap.SetHorizontalAlignment(textHorizontalAlignment.Center);
  UiPosition(cpCap, 510.0, 56.0);
  cpCap.Reparent(tele);

  let cpVal = UiText("0 / 28", 48, UiCyan(), 0.0, true);
  UiConstrainText(cpVal, 300.0, 62.0);
  cpVal.SetHorizontalAlignment(textHorizontalAlignment.Center);
  UiPosition(cpVal, 510.0, 82.0);
  cpVal.Reparent(tele);

  let cpDist = UiText("", 28, UiAmber(), 0.0, true);
  UiConstrainText(cpDist, 180.0, 48.0);
  cpDist.SetHorizontalAlignment(textHorizontalAlignment.Left);
  UiPosition(cpDist, 816.0, 96.0);
  cpDist.Reparent(tele);

  UiRect(tele, 1012.0, 56.0, 2.0, 86.0, UiCrimson()).SetOpacity(0.45);

  let guide = UiText("\u{25b2}", 34, UiCyan(), 0.0, true);
  UiConstrainText(guide, 60.0, 60.0);
  guide.SetHorizontalAlignment(textHorizontalAlignment.Center);
  guide.SetVerticalAlignment(textVerticalAlignment.Center);
  guide.SetRenderTransformPivot(0.5, 0.5);
  UiPosition(guide, 520.0, 87.0);
  guide.Reparent(tele);

  // Column 3: TIME
  let timeCap = UiText("RACE TIME", 20, UiMutedColor(), 0.0, false);
  UiConstrainText(timeCap, 430.0, 26.0);
  timeCap.SetHorizontalAlignment(textHorizontalAlignment.Right);
  UiPosition(timeCap, 1038.0, 56.0);
  timeCap.Reparent(tele);

  let timeVal = UiText("00:00.0", 52, UiBodyColor(), 0.0, true);
  UiConstrainText(timeVal, 430.0, 66.0);
  timeVal.SetHorizontalAlignment(textHorizontalAlignment.Right);
  UiPosition(timeVal, 1038.0, 82.0);
  timeVal.Reparent(tele);

  tele.SetVisible(false);
  this.NeonAscendancy_raceTelemetryPanel = tele;
  this.NeonAscendancy_raceTrackTitle = trackLbl;
  this.NeonAscendancy_racePosValue = posVal;
  this.NeonAscendancy_raceCpValue = cpVal;
  this.NeonAscendancy_raceCpDist = cpDist;
  this.NeonAscendancy_raceGuide = guide;
  this.NeonAscendancy_raceTimeValue = timeVal;

  // 2b. Warning Pill beneath telemetry (Wrong Way / Off Track / Out of Vehicle).
  let warnPanel = UiCanvas(root, 0.0, 294.0, 1000.0, 64.0);
  warnPanel.SetAnchor(inkEAnchor.TopCenter);
  warnPanel.SetAnchorPoint(Vector2(0.5, 0.0));
  warnPanel.SetInteractive(false);
  UiPlate(warnPanel, 0.0, 0.0, 1000.0, 64.0, UiSurfaceStyle.Readout);
  UiRect(warnPanel, 2.0, 2.0, 8.0, 60.0, UiCrimson());

  let warnTxt = UiText("", 32, UiCrimson(), 0.0, true);
  UiConstrainText(warnTxt, 960.0, 52.0);
  warnTxt.SetHorizontalAlignment(textHorizontalAlignment.Center);
  warnTxt.SetVerticalAlignment(textVerticalAlignment.Center);
  warnTxt.SetLetterCase(textLetterCase.UpperCase);
  UiPosition(warnTxt, 20.0, 6.0);
  warnTxt.Reparent(warnPanel);

  warnPanel.SetVisible(false);
  this.NeonAscendancy_raceWarnPanel = warnPanel;
  this.NeonAscendancy_raceWarnText = warnTxt;

  // 3. Big Center Countdown / GO! Overlay.
  let countPanel = UiCanvas(root, 0.0, 420.0, 1000.0, 280.0);
  countPanel.SetAnchor(inkEAnchor.TopCenter);
  countPanel.SetAnchorPoint(Vector2(0.5, 0.0));
  countPanel.SetInteractive(false);
  UiPlate(countPanel, 0.0, 0.0, 1000.0, 280.0, UiSurfaceStyle.Overlay);
  UiRect(countPanel, 0.0, 0.0, 1000.0, 5.0, UiAmber());
  UiRect(countPanel, 0.0, 275.0, 1000.0, 5.0, UiCrimson());

  let cSub = UiText("", 30, UiMutedColor(), 0.0, true);
  UiConstrainText(cSub, 940.0, 42.0);
  cSub.SetHorizontalAlignment(textHorizontalAlignment.Center);
  cSub.SetLetterCase(textLetterCase.UpperCase);
  UiPosition(cSub, 30.0, 26.0);
  cSub.Reparent(countPanel);

  let cBig = UiText("3", 160, UiAmber(), 0.0, true);
  UiConstrainText(cBig, 940.0, 196.0);
  cBig.SetHorizontalAlignment(textHorizontalAlignment.Center);
  cBig.SetVerticalAlignment(textVerticalAlignment.Center);
  cBig.SetLetterCase(textLetterCase.UpperCase);
  UiPosition(cBig, 30.0, 70.0);
  cBig.Reparent(countPanel);

  countPanel.SetVisible(false);
  this.NeonAscendancy_raceCountPanel = countPanel;
  this.NeonAscendancy_raceCountSub = cSub;
  this.NeonAscendancy_raceCountBig = cBig;

  // 4. Post-Race Finish / Abort Banner.
  let banner = UiCanvas(root, 0.0, -280.0, 1500.0, 348.0);
  banner.SetAnchor(inkEAnchor.Centered);
  banner.SetAnchorPoint(Vector2(0.5, 0.5));
  banner.SetInteractive(false);
  UiPlate(banner, 0.0, 0.0, 1500.0, 348.0, UiSurfaceStyle.Overlay);
  UiHeaderBand(banner, 0.0, 0.0, 1500.0, 88.0);

  let bTitle = UiText("", 54, UiGold(), 0.0, true);
  UiConstrainText(bTitle, 1440.0, 74.0);
  bTitle.SetHorizontalAlignment(textHorizontalAlignment.Center);
  bTitle.SetVerticalAlignment(textVerticalAlignment.Center);
  bTitle.SetLetterCase(textLetterCase.UpperCase);
  UiPosition(bTitle, 30.0, 8.0);
  bTitle.Reparent(banner);

  let bTrack = UiText("", 30, UiCyan(), 0.0, true);
  UiConstrainText(bTrack, 1440.0, 44.0);
  bTrack.SetHorizontalAlignment(textHorizontalAlignment.Center);
  bTrack.SetLetterCase(textLetterCase.UpperCase);
  UiPosition(bTrack, 30.0, 108.0);
  bTrack.Reparent(banner);

  let bStats = UiText("", 36, UiBodyColor(), 0.0, true);
  UiConstrainText(bStats, 1440.0, 52.0);
  bStats.SetHorizontalAlignment(textHorizontalAlignment.Center);
  UiPosition(bStats, 30.0, 162.0);
  bStats.Reparent(banner);

  let bReward = UiText("", 34, UiGold(), 0.0, true);
  UiConstrainText(bReward, 1440.0, 52.0);
  bReward.SetHorizontalAlignment(textHorizontalAlignment.Center);
  UiPosition(bReward, 30.0, 224.0);
  bReward.Reparent(banner);

  let bPb = UiText("", 28, UiAmber(), 0.0, true);
  UiConstrainText(bPb, 1440.0, 44.0);
  bPb.SetHorizontalAlignment(textHorizontalAlignment.Center);
  bPb.SetLetterCase(textLetterCase.UpperCase);
  UiPosition(bPb, 30.0, 286.0);
  bPb.Reparent(banner);

  banner.SetVisible(false);
  this.NeonAscendancy_raceBannerPanel = banner;
  this.NeonAscendancy_raceBannerTitle = bTitle;
  this.NeonAscendancy_raceBannerTrack = bTrack;
  this.NeonAscendancy_raceBannerStats = bStats;
  this.NeonAscendancy_raceBannerReward = bReward;
  this.NeonAscendancy_raceBannerPb = bPb;

  this.NeonAscendancy_StartRaceHudTicker();
}

@addMethod(MinimapContainerController)
private final func NeonAscendancy_StartRaceHudTicker() -> Void {
  if !IsDefined(this.NeonAscendancy_raceHudRoot) {
    return;
  }
  if IsDefined(this.NeonAscendancy_raceHudTickProxy) {
    this
      .NeonAscendancy_raceHudTickProxy
      .UnregisterFromCallback(inkanimEventType.OnEndLoop, this, n"NeonAscendancy_OnRaceHudTick");
    this.NeonAscendancy_raceHudTickProxy.Stop();
    this.NeonAscendancy_raceHudTickProxy = null;
  }
  let anim = new inkAnimDef();
  let interp = new inkAnimTransparency();
  interp.SetStartTransparency(1.0);
  interp.SetEndTransparency(1.0);
  interp.SetDuration(0.033333);
  interp.SetType(inkanimInterpolationType.Linear);
  interp.SetMode(inkanimInterpolationMode.EasyIn);
  anim.AddInterpolator(interp);
  let options: inkAnimOptions;
  options.loopType = inkanimLoopType.Cycle;
  options.loopInfinite = true;
  this.NeonAscendancy_raceHudTickProxy = this.NeonAscendancy_raceHudRoot.PlayAnimationWithOptions(anim, options);
  if IsDefined(this.NeonAscendancy_raceHudTickProxy) {
    this
      .NeonAscendancy_raceHudTickProxy
      .RegisterToCallback(inkanimEventType.OnEndLoop, this, n"NeonAscendancy_OnRaceHudTick");
  }
}

@addMethod(MinimapContainerController)
private final func NeonAscendancy_TeardownRaceHud() -> Void {
  if IsDefined(this.NeonAscendancy_raceHudTickProxy) {
    this
      .NeonAscendancy_raceHudTickProxy
      .UnregisterFromCallback(inkanimEventType.OnEndLoop, this, n"NeonAscendancy_OnRaceHudTick");
    this.NeonAscendancy_raceHudTickProxy.Stop();
    this.NeonAscendancy_raceHudTickProxy = null;
  }
  if IsDefined(this.NeonAscendancy_raceHudHost)
    && IsDefined(this.NeonAscendancy_raceHudRoot) {
    this.NeonAscendancy_raceHudRoot.StopAllAnimations();
    this
      .NeonAscendancy_raceHudHost
      .RemoveChild(this.NeonAscendancy_raceHudRoot);
  }
  this.NeonAscendancy_racingGate = null;
  this.NeonAscendancy_racingGhost = null;
  this.NeonAscendancy_racingEdge = null;
  this.NeonAscendancy_racingCorner = null;
  this.NeonAscendancy_racingCornerText = null;
  this.NeonAscendancy_racingCornerIcon = null;
  this.NeonAscendancy_raceHudHost = null;
  this.NeonAscendancy_raceHudRoot = null;
  this.NeonAscendancy_racePromptPanel = null;
  this.NeonAscendancy_raceTelemetryPanel = null;
  this.NeonAscendancy_raceWarnPanel = null;
  this.NeonAscendancy_raceCountPanel = null;
  this.NeonAscendancy_raceBannerPanel = null;
}

@addMethod(MinimapContainerController)
private final func NeonAscendancy_HideAllRacePanels() -> Void {
  if IsDefined(this.NeonAscendancy_racingGate) {
    this.NeonAscendancy_racingGate.root.SetVisible(false);
    this.NeonAscendancy_racingGhost.root.SetVisible(false);
    this.NeonAscendancy_racingEdge.SetVisible(false);
    this.NeonAscendancy_racingCorner.SetVisible(false);
  }
  if IsDefined(this.NeonAscendancy_racePromptPanel) {
    this.NeonAscendancy_racePromptPanel.SetVisible(false);
  }
  if IsDefined(this.NeonAscendancy_raceTelemetryPanel) {
    this.NeonAscendancy_raceTelemetryPanel.SetVisible(false);
  }
  if IsDefined(this.NeonAscendancy_raceWarnPanel) {
    this.NeonAscendancy_raceWarnPanel.SetVisible(false);
  }
  if IsDefined(this.NeonAscendancy_raceCountPanel) {
    this.NeonAscendancy_raceCountPanel.SetVisible(false);
  }
  if IsDefined(this.NeonAscendancy_raceBannerPanel) {
    this.NeonAscendancy_raceBannerPanel.SetVisible(false);
  }
}

@addMethod(MinimapContainerController)
protected cb func NeonAscendancy_OnRaceHudTick(proxy: ref<inkAnimProxy>) -> Bool {
  if proxy
    != this.NeonAscendancy_raceHudTickProxy
    || !IsDefined(this.NeonAscendancy_raceHudRoot) {
    return true;
  }
  let player = this.GetPlayerControlledObject();
  if !IsDefined(player) {
    this.NeonAscendancy_HideAllRacePanels();
    return true;
  }
  const game = player.GetGame();
  if !GameInstance.IsValid(game) {
    this.NeonAscendancy_HideAllRacePanels();
    return true;
  }

  let ui = GameInstance.GetBlackboardSystem(game).Get(GetAllBlackboardDefs().UI_System);
  if IsDefined(ui) && ui.GetBool(GetAllBlackboardDefs().UI_System.IsInMenu) {
    this.NeonAscendancy_HideAllRacePanels();
    return true;
  }

  let raceSys = NeonAscendancy_StreetRacing(game);
  if !IsDefined(raceSys) {
    this.NeonAscendancy_HideAllRacePanels();
    return true;
  }

  const phase = NcRaceGetPhase();

  // 1. Diegetic Start Prompt (Idle near start line in vehicle).
  const showPrompt = phase == 0 && raceSys.HasStartPrompt();
  this.NeonAscendancy_racePromptPanel.SetVisible(showPrompt);
  if showPrompt {
    const tidx = raceSys.GetPromptTrackIndex();
    const tName = NcRaceGetTrackName(tidx);
    const fee = NcRaceGetTrackEntryFee(tidx);
    const firstPrize = NcRaceGetTrackTopPrize(tidx);
    const distName = NcRaceGetTrackDistrict(tidx);
    const kmStr = FloatToStringPrec(NcRaceGetTrackLengthM(tidx) / 1000.0, 2);
    const best = raceSys.GetSavedBestTime(tidx);
    const pbStr = NcRaceFormatTime(best);
    this
      .NeonAscendancy_racePromptTitle
      .SetText(s"[F] ENTER STREET RACE \u{2014} \(tName) (E$ \(fee))");
    this
      .NeonAscendancy_racePromptSub
      .SetText(
        best > 0.0 ? s"\(distName)  |  \(kmStr) KM  |  1ST PRIZE: E$ \(firstPrize)  |  BEST: \(pbStr)" : s"\(distName)  |  \(kmStr) KM  |  1ST PRIZE: E$ \(firstPrize)"
      );
  }

  // 2. Live Race Telemetry (Staging=1, Countdown=2, Racing=3).
  const racingUi = phase == 1 || phase == 2 || phase == 3;
  this.NeonAscendancy_raceTelemetryPanel.SetVisible(racingUi);
  if racingUi {
    const pos = NcRaceGetPlayerPosition();
    const totalRacers = NcRaceGetTotalRacers();
    const cp = NcRaceGetPlayerCheckpoint();
    const totalCp = NcRaceGetTotalCheckpoints();
    const cpDistM = RoundF(NcRaceGetPlayerDistToNextCp());
    this.NeonAscendancy_raceTrackTitle.SetText(NcRaceGetActiveTrackName());
    this
      .NeonAscendancy_racePosValue
      .SetText(s"\(NeonAscendancy_FormatOrdinal(pos)) / \(totalRacers)");
    this
      .NeonAscendancy_racePosValue
      .SetTintColor(NeonAscendancy_PlaceColor(pos));
    const laps = NcRaceGetTrackLaps(NcRaceGetActiveTrackIndex());
    const lap = NcRaceGetPlayerLap();
    const kills = NcRaceGetTakedowns();
    this
      .NeonAscendancy_raceCpValue
      .SetText(laps > 1 ? s"LAP \(lap)/\(laps)" : s"\(cp) / \(totalCp)");
    this
      .NeonAscendancy_raceTrackTitle
      .SetText(
        s"\(NcRaceGetActiveTrackName())  /  \(NcRaceGetActiveModeName())"
          + (Equals(NcRaceGetActiveModeName(), "DEATH RACE") ? s"  /  \(kills) TAKEDOWNS" : "")
      );
    this.NeonAscendancy_raceCpDist.SetText(s"\(cpDistM) M");
    let vehicle: wref<VehicleObject>;
    const showGuide = phase
      == 3
      && VehicleComponent.GetVehicle(game, player, vehicle)
      && IsDefined(vehicle);
    this.NeonAscendancy_raceGuide.SetVisible(showGuide);
    if showGuide {
      const direction = NcRaceGetGuidePosition() - vehicle.GetWorldPosition();
      const heading = Vector4.ToRotation(vehicle.GetWorldForward());
      const target = Vector4.ToRotation(direction);
      this.NeonAscendancy_raceGuide.SetRotation(heading.Yaw - target.Yaw);
    }
    this.NeonAscendancy_raceTimeValue.SetText(NcRaceGetFormattedTime());
  }

  this.NeonAscendancy_racingGate.root.SetVisible(false);
  this.NeonAscendancy_racingGhost.root.SetVisible(false);
  this.NeonAscendancy_racingEdge.SetVisible(false);
  this.NeonAscendancy_racingCorner.SetVisible(phase == 3);
  if phase == 3 {
    const finish = NcRaceGetPlayerCheckpoint() == NcRaceGetTotalCheckpoints() - 1;
    this
      .NeonAscendancy_UpdateRacingGate(
        this.NeonAscendancy_racingGhost,
        game,
        NcRaceGetNextCheckpointPos(),
        true,
        NcRaceGetPlayerCheckpoint() + 1 == NcRaceGetTotalCheckpoints() - 1
      );
    this
      .NeonAscendancy_UpdateRacingGate(
        this.NeonAscendancy_racingGate,
        game,
        NcRaceGetActiveCheckpointPos(),
        false,
        finish
      );
    const turn = NcRaceGetUpcomingTurn();
    let icon = n"na_race_arrow_straight";
    if turn == 1 || turn == 3 {
      icon = n"na_race_arrow_left";
    } else if turn == 2 || turn == 4 {
      icon = n"na_race_arrow_right";
    } else if turn == 5 {
      icon = n"na_race_arrow_hairpin";
    }
    this
      .NeonAscendancy_racingCornerIcon
      .SetTexturePart(finish ? n"na_race_finish_flag" : icon);
    const callout = finish ? "FINISH" : NcRaceGetUpcomingTurnName();
    this
      .NeonAscendancy_racingCornerText
      .SetText(s"\(callout)  \u{b7}  \(RoundF(NcRaceGetUpcomingTurnDistanceM()))M");
  }

  // 2b. Warning Pill during Racing.
  let warnText = "";
  let warnColor = UiCrimson();
  if phase == 3 {
    const outRem = NcRaceGetOutOfVehicleRemSec();
    if outRem < 14.9 {
      warnText = s"RETURN TO VEHICLE \u{2014} \(CeilF(outRem))S";
      warnColor = UiCrimson();
    } else if NcRaceIsWrongWay() {
      warnText = "WRONG WAY \u{2014} TURN AROUND";
      warnColor = UiCrimson();
    } else if NcRaceIsOffTrack() {
      warnText = "OFF TRACK \u{2014} RETURNING TO ROUTE";
      warnColor = UiAmber();
    }
  }
  const hasWarn = StrLen(warnText) > 0;
  this.NeonAscendancy_raceWarnPanel.SetVisible(hasWarn);
  if hasWarn {
    this.NeonAscendancy_raceWarnText.SetText(warnText);
    this.NeonAscendancy_raceWarnText.SetTintColor(warnColor);
  }

  // 3. Staging / 3-2-1 Countdown / GO! Center Overlay.
  const goSec = NcRaceGetGoBannerSec();
  const showCount = phase == 1 || phase == 2 || phase == 3 && goSec > 0.0;
  this.NeonAscendancy_raceCountPanel.SetVisible(showCount);
  if showCount {
    this.NeonAscendancy_raceCountSub.SetText(NcRaceGetActiveTrackName());
    if phase == 1 {
      this.NeonAscendancy_raceCountBig.SetFontSize(72);
      this.NeonAscendancy_raceCountBig.SetTintColor(UiCyan());
      this.NeonAscendancy_raceCountBig.SetText("STAGING GRID");
    } else if phase == 2 {
      const n = Max(1, CeilF(NcRaceGetCountdownSec()));
      this.NeonAscendancy_raceCountBig.SetFontSize(164);
      this
        .NeonAscendancy_raceCountBig
        .SetTintColor(n == 1 ? UiCrimson() : UiAmber());
      this.NeonAscendancy_raceCountBig.SetText(s"\(n)");
    } else {
      this.NeonAscendancy_raceCountBig.SetFontSize(164);
      this.NeonAscendancy_raceCountBig.SetTintColor(UiCyan());
      this.NeonAscendancy_raceCountBig.SetText("GO!");
    }
  }

  // 4. Post-Race Finish / Abort Banner.
  const showBanner = !racingUi && raceSys.HasBannerVisible();
  this.NeonAscendancy_raceBannerPanel.SetVisible(showBanner);
  if showBanner {
    this.NeonAscendancy_raceBannerTrack.SetText(raceSys.GetBannerTrackName());
    if raceSys.IsBannerFinish() {
      const place = raceSys.GetBannerPlace();
      const total = raceSys.GetBannerTotalRacers();
      const payout = raceSys.GetBannerPayout();
      const sc = raceSys.GetBannerStreetCred();
      this
        .NeonAscendancy_raceBannerTitle
        .SetText(
          s"RACE FINISHED \u{2014} \(NeonAscendancy_FormatOrdinal(place)) / \(total)"
        );
      this
        .NeonAscendancy_raceBannerTitle
        .SetTintColor(NeonAscendancy_PlaceColor(place));
      this
        .NeonAscendancy_raceBannerStats
        .SetText(
          s"FINISH TIME: \(raceSys.GetBannerTimeStr())   |   BEST: \(raceSys.GetBannerBestStr())"
        );
      if payout > 0 {
        this
          .NeonAscendancy_raceBannerReward
          .SetText(
            place == 3 ? s"ENTRY REFUNDED: +E$ \(payout)   |   +\(sc) STREET CRED XP" : s"PRIZE CREDITED: +E$ \(payout)   |   +\(sc) STREET CRED XP"
          );
        this.NeonAscendancy_raceBannerReward.SetTintColor(UiGold());
      } else {
        this
          .NeonAscendancy_raceBannerReward
          .SetText(s"NO PRIZE MONEY   |   +\(sc) STREET CRED XP");
        this.NeonAscendancy_raceBannerReward.SetTintColor(UiMutedColor());
      }
      this
        .NeonAscendancy_raceBannerPb
        .SetText(raceSys.GetBannerNewBest() ? "NEW PERSONAL BEST RECORD!" : "");
    } else {
      this.NeonAscendancy_raceBannerTitle.SetText("RACE ABORTED \u{2014} DNF");
      this.NeonAscendancy_raceBannerTitle.SetTintColor(UiCrimson());
      this.NeonAscendancy_raceBannerStats.SetText(raceSys.GetBannerAbortReason());
      this
        .NeonAscendancy_raceBannerReward
        .SetText(
          raceSys.GetBannerPayout() > 0 ? s"ENTRY REFUNDED: +E$ \(raceSys.GetBannerPayout())" : "ENTRY FEE FORFEITED"
        );
      this.NeonAscendancy_raceBannerReward.SetTintColor(UiMutedColor());
      this.NeonAscendancy_raceBannerPb.SetText("");
    }
  }
  return true;
}

@wrapMethod(MinimapContainerController)
protected cb func OnInitialize() -> Bool {
  const res = wrappedMethod();
  this.NeonAscendancy_EnsureRaceHudBuilt();
  return res;
}

@wrapMethod(MinimapContainerController)
protected cb func OnPlayerAttach(player: ref<GameObject>) -> Bool {
  const res = wrappedMethod(player);
  this.NeonAscendancy_EnsureRaceHudBuilt();
  return res;
}

@wrapMethod(MinimapContainerController)
protected cb func OnPlayerDetach(player: ref<GameObject>) -> Bool {
  this.NeonAscendancy_HideAllRacePanels();
  return wrappedMethod(player);
}

@wrapMethod(MinimapContainerController)
protected cb func OnUnitialize() -> Bool {
  this.NeonAscendancy_TeardownRaceHud();
  return wrappedMethod();
}
