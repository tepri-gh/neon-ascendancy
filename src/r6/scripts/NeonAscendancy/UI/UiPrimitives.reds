module NeonAscendancy.UI

public func UiText(
  label: String,
  fontSize: Int32,
  color: HDRColor,
  wrapWidth: Float,
  opt emphasis: Bool
) -> ref<inkText> {
  let t = new inkText();
  t
    .SetFontFamily(
      "base\\gameplay\\gui\\fonts\\raj\\raj.inkfontfamily",
      emphasis ? n"Semi-Bold" : n"Medium"
    );
  t.SetFontSize(fontSize);
  t.SetInteractive(false);
  t.SetTintColor(color);
  t.SetText(label);
  if wrapWidth > 0.0 {
    t.SetWrapping(true, wrapWidth, textWrappingPolicy.Default);
  }
  return t;
}

public func UiConstrainText(text: wref<inkText>, width: Float, height: Float, opt multiline: Bool) -> Void {
  text.SetFitToContent(false);
  text.SetSize(Vector2(width, height));
  text.textOverflowPolicy = (multiline ? textOverflowPolicy.DotsEndLastLine : textOverflowPolicy.DotsEnd);
}

private func UiMotionEnabled(owner: wref<inkGameController>) -> Bool {
  let handler = owner.GetSystemRequestsHandler();
  if IsDefined(handler) {
    let settings = handler.GetUserSettings();
    if IsDefined(settings) {
      let reduced = settings.GetVar(n"/accessibility/interface", n"FluffReduction") as ConfigVarBool;
      return !IsDefined(reduced) || !reduced.GetValue();
    }
  }
  return true;
}

// Play once, on the incoming surface only. Its layout and hit targets stay fixed.
public func UiReveal(owner: wref<inkGameController>, surface: wref<inkWidget>) -> Void {
  if !UiMotionEnabled(owner) {
    return;
  }
  let fade = new inkAnimTransparency();
  fade.SetStartTransparency(0.62);
  fade.SetEndTransparency(1.0);
  fade.SetDuration(0.16);
  fade.SetType(inkanimInterpolationType.Quadratic);
  fade.SetMode(inkanimInterpolationMode.EasyOut);
  let animation = new inkAnimDef();
  animation.AddInterpolator(fade);
  surface.PlayAnimation(animation);
}

public func UiRevealTabMarker(owner: wref<inkGameController>, tab: wref<inkCanvas>) -> Void {
  let marker = tab.GetWidgetByPathName(n"control_marker");
  if !IsDefined(marker) || !UiMotionEnabled(owner) {
    return;
  }
  marker.StopAllAnimations();
  let sweep = new inkAnimScale();
  sweep.SetStartScale(Vector2(0.25, 1.0));
  sweep.SetEndScale(Vector2(1.0, 1.0));
  sweep.SetDuration(0.14);
  sweep.SetType(inkanimInterpolationType.Quadratic);
  sweep.SetMode(inkanimInterpolationMode.EasyOut);
  let animation = new inkAnimDef();
  animation.AddInterpolator(sweep);
  marker.PlayAnimation(animation);
}

public enum UiControlStyle {
  Command = 0,
  Tab = 1,
  Row = 2,
}

public enum UiSurfaceStyle {
  Panel = 0,
  Inset = 1,
  Readout = 2,
  Overlay = 3,
}

public func UiButton(
  parent: wref<inkCompoundWidget>,
  btnName: CName,
  label: String,
  width: Float,
  height: Float,
  accent: HDRColor,
  fontSize: Int32,
  opt style: UiControlStyle
) -> ref<inkCanvas> {
  let button = new inkCanvas();
  button.SetName(btnName);
  button.SetSize(Vector2(width, height));
  button.SetInteractive(true);
  button.SetMargin(inkMargin(4.0, 4.0, 4.0, 4.0));

  let tab = Equals(style, UiControlStyle.Tab);
  let row = Equals(style, UiControlStyle.Row);
  let fill = UiRect(button, 0.0, 0.0, width, height, UiControlColor());
  fill.SetName(n"control_fill");
  fill.SetOpacity(0.96);
  let frame = UiOutline(button, width, height, tab ? 2.0 : 1.0, UiCrimson());
  frame.SetOpacity(0.37);

  // Leave room between a tab marker and the frame, including the focus outline.
  let marker: ref<inkRectangle>;
  if tab {
    marker = UiRect(button, 6.0, height - 8.0, width - 12.0, 2.0, UiCrimson());
    marker.SetRenderTransformPivot(Vector2(0.0, 0.5));
  } else {
    marker = UiRect(button, 0.0, 0.0, (row ? 3.0 : 4.0), height, UiCrimson());
  }
  marker.SetName(n"control_marker");

  let hover = UiOutline(button, width, height, 1.0, UiCyan());
  hover.SetName(n"control_hover");
  hover.SetOpacity(0.72);
  hover.SetVisible(false);

  let focus = UiOutline(button, width, height, 2.0, UiCyan());
  focus.SetName(n"control_focus");
  focus.SetVisible(false);

  if StrLen(label) > 0 {
    // Use the entire button height for the font's line box. Short controls
    // otherwise clip a standard 22-point label before it can be drawn.
    let size = Min(fontSize, Cast<Int32>(height * 0.58));
    let text = UiText(label, size, accent, 0.0, true);
    text.SetName(n"label");
    UiConstrainText(text, width - (row ? 28.0 : 16.0), height);
    text.SetVerticalAlignment(textVerticalAlignment.Center);
    UiPosition(text, row ? 16.0 : 8.0, 0.0);
    if !row {
      text.SetHorizontalAlignment(textHorizontalAlignment.Center);
    }
    text.Reparent(button);
  }
  button.Reparent(parent);
  UiHighlight(button, false, accent);
  return button;
}

public func UiHighlight(button: wref<inkCanvas>, active: Bool, accent: HDRColor) -> Void {
  if !IsDefined(button) {
    return;
  }
  let fill = button.GetWidgetByPathName(n"control_fill") as inkRectangle;
  if IsDefined(fill) {
    fill
      .SetTintColor(active ? HDRColor(0.075, 0.235, 0.274, 1.0) : UiControlColor());
  }
  let marker = button.GetWidgetByPathName(n"control_marker") as inkRectangle;
  if IsDefined(marker) {
    marker.SetTintColor(active ? UiCyan() : UiCrimson());
    marker.SetOpacity(active ? 1.0 : 0.47);
  }
  let label = button.GetWidgetByPathName(n"label") as inkText;
  if IsDefined(label) {
    label.SetTintColor(active ? UiCyan() : accent);
  }
}

public func UiSetControlHover(button: wref<inkWidget>, hovered: Bool) -> Void {
  let canvas = button as inkCanvas;
  if IsDefined(canvas) {
    let outline = canvas.GetWidgetByPathName(n"control_hover");
    if IsDefined(outline) {
      outline.SetVisible(hovered);
    }
  }
}

public func UiSetControlFocus(button: wref<inkWidget>, focused: Bool) -> Void {
  let canvas = button as inkCanvas;
  if IsDefined(canvas) {
    let outline = canvas.GetWidgetByPathName(n"control_focus");
    if IsDefined(outline) {
      outline.SetVisible(focused);
    }
  }
}

public func UiCyan() -> HDRColor {
  return HDRColor(0.18, 0.88, 0.96, 1.0);
}

public func UiAmber() -> HDRColor {
  return HDRColor(0.98, 0.72, 0.16, 1.0);
}

public func UiGold() -> HDRColor {
  return HDRColor(1.0, 0.84, 0.3, 1.0);
}

public func UiCrimson() -> HDRColor {
  return HDRColor(1.0, 0.25, 0.23, 1.0);
}

public func UiBodyColor() -> HDRColor {
  return HDRColor(0.87, 0.94, 0.95, 1.0);
}

public func UiMutedColor() -> HDRColor {
  return HDRColor(0.62, 0.73, 0.75, 1.0);
}

private func UiControlColor() -> HDRColor {
  return HDRColor(0.072, 0.067, 0.108, 1.0);
}

private func UiReadoutColor() -> HDRColor {
  return HDRColor(0.177, 0.087, 0.108, 1.0);
}

private func UiOutline(
  parent: wref<inkCompoundWidget>,
  width: Float,
  height: Float,
  line: Float,
  color: HDRColor
) -> ref<inkCanvas> {
  let outline = UiCanvas(parent, 0.0, 0.0, width, height);
  outline.SetInteractive(false);
  // Stroke one path so the four edges share their corners. Inset the
  // centerline by half its width to keep the stroke inside the widget bounds.
  let inset = line * 0.5;
  let right = width - inset;
  let bottom = height - inset;
  let stroke = new inkShape();
  stroke.SetSize(Vector2(width, height));
  stroke.SetInteractive(false);
  stroke.shapeVariant = inkEShapeVariant.Border;
  stroke.borderColor = color;
  stroke.borderOpacity = 1.0;
  stroke.lineThickness = line;
  stroke.jointStyle = inkEJointStyle.MITER;
  stroke.endCapStyle = inkEEndCapStyle.SQUARE;
  stroke.vertexList = [
    Vector2(inset, inset),
    Vector2(right, inset),
    Vector2(right, bottom),
    Vector2(inset, bottom),
    Vector2(inset, inset)
  ];
  stroke.Reparent(outline);
  return outline;
}

public func UiPlate(
  parent: wref<inkCompoundWidget>,
  x: Float,
  y: Float,
  width: Float,
  height: Float,
  opt style: UiSurfaceStyle
) -> Void {
  let fill = UiControlColor();
  let opacity = 0.88;
  let border = 0.39;
  switch style {
    case UiSurfaceStyle.Inset:
      opacity = 0.94;
      border = 0.33;
      break;
    case UiSurfaceStyle.Readout:
      fill = UiReadoutColor();
      opacity = 0.9;
      border = 0.56;
      break;
    case UiSurfaceStyle.Overlay:
      opacity = 0.97;
      break;
  }
  // Runtime menu geometry uses the same rectangle renderer as the accent strips.
  let background = UiRect(parent, x, y, width, height, fill);
  background.SetOpacity(opacity);
  let outline = UiOutline(parent, width, height, 1.0, UiCrimson());
  UiPosition(outline, x, y);
  outline.SetOpacity(border);
}

public func UiHeaderBand(parent: wref<inkCompoundWidget>, x: Float, y: Float, width: Float, height: Float) -> Void {
  UiPlate(parent, x, y, width, height, UiSurfaceStyle.Readout);
  let rail = UiRect(parent, x + 2.0, y + 6.0, 4.0, height - 12.0, UiCrimson());
  rail.SetOpacity(0.76);
}

public func UiSectionTitle(
  parent: wref<inkCompoundWidget>,
  title: String,
  x: Float,
  y: Float,
  width: Float,
  size: Int32
) -> Void {
  let text = UiText(title, size, UiCrimson(), width, true);
  text.SetLetterCase(textLetterCase.UpperCase);
  UiPosition(text, x, y);
  text.Reparent(parent);
}

public func UiPosition(widget: wref<inkWidget>, x: Float, y: Float) -> Void {
  widget.SetMargin(inkMargin(x, y, 0.0, 0.0));
}

public func UiCanvas(parent: wref<inkCompoundWidget>, x: Float, y: Float, width: Float, height: Float) -> ref<inkCanvas> {
  let canvas = new inkCanvas();
  canvas.SetSize(Vector2(width, height));
  UiPosition(canvas, x, y);
  canvas.Reparent(parent);
  return canvas;
}

public func UiRect(
  parent: wref<inkCompoundWidget>,
  x: Float,
  y: Float,
  width: Float,
  height: Float,
  color: HDRColor
) -> ref<inkRectangle> {
  let rect = new inkRectangle();
  rect.SetSize(Vector2(width, height));
  rect.SetTintColor(color);
  rect.SetInteractive(false);
  UiPosition(rect, x, y);
  rect.Reparent(parent);
  return rect;
}

public func UiRule(parent: wref<inkCompoundWidget>, x: Float, y: Float, width: Float) -> Void {
  let color = UiCrimson();
  color.Alpha = 0.35;
  UiRect(parent, x, y, width, 1.0, color);
}

public func UiLabel(
  parent: wref<inkCompoundWidget>,
  label: String,
  x: Float,
  y: Float,
  size: Int32,
  wrapWidth: Float,
  opt color: HDRColor,
  opt rightAligned: Bool
) -> Void {
  let text = UiText(
    label,
    size,
    color.Alpha > 0.0 ? color : UiBodyColor(),
    rightAligned ? 0.0 : wrapWidth
  );
  UiPosition(text, x, y);
  if rightAligned {
    UiConstrainText(text, wrapWidth, Cast<Float>(size) * 1.5);
    text.SetHorizontalAlignment(textHorizontalAlignment.Right);
  }
  text.Reparent(parent);
}

// Use for copy that shares a fixed row or sits immediately above another control.
public func UiTextBox(
  parent: wref<inkCompoundWidget>,
  label: String,
  x: Float,
  y: Float,
  width: Float,
  height: Float,
  size: Int32,
  opt color: HDRColor,
  opt multiline: Bool
) -> Void {
  let text = UiText(
    label,
    size,
    color.Alpha > 0.0 ? color : UiBodyColor(),
    multiline ? width : 0.0
  );
  UiConstrainText(text, width, height, multiline);
  UiPosition(text, x, y);
  text.Reparent(parent);
}

public func UiMetric(
  parent: wref<inkCompoundWidget>,
  caption: String,
  value: String,
  x: Float,
  y: Float,
  width: Float,
  opt color: HDRColor
) -> Void {
  UiPlate(parent, x, y, width, 64.0, UiSurfaceStyle.Readout);
  let name = UiText(caption, 17, UiMutedColor(), 0.0);
  UiConstrainText(name, width - 24.0, 22.0);
  UiPosition(name, x + 12.0, y + 4.0);
  name.Reparent(parent);
  let number = UiText(value, 26, color.Alpha > 0.0 ? color : UiBodyColor(), 0.0, true);
  UiConstrainText(number, width - 24.0, 36.0);
  UiPosition(number, x + 12.0, y + 25.0);
  number.Reparent(parent);
}

public func UiCard(
  parent: wref<inkCompoundWidget>,
  title: String,
  x: Float,
  y: Float,
  width: Float,
  height: Float
) -> ref<inkCanvas> {
  let card = UiCanvas(parent, x, y, width, height);
  UiPlate(card, 0.0, 0.0, width, height);
  UiHeaderBand(card, 0.0, 0.0, width, 43.0);
  UiSectionTitle(card, title, 20.0, 5.0, width - 40.0, 28);
  return card;
}

public func UiProgress(
  parent: wref<inkCompoundWidget>,
  x: Float,
  y: Float,
  width: Float,
  progress: Float,
  accent: HDRColor
) -> Void {
  UiRect(parent, x, y, width, 5.0, HDRColor(0.42, 0.19, 0.21, 0.54));
  UiRect(parent, x, y, width * ClampF(progress, 0.0, 1.0), 5.0, accent);
}

public func UiMoney(eddies: Int64) -> String {
  return s"E$ \(eddies)";
}

public func UiPercent(basisPoints: Int32) -> String {
  let absPoints = Abs(basisPoints);
  let fraction = absPoints % 100;
  return (basisPoints < 0 ? "-" : "")
    + s"\(absPoints / 100).\(fraction < 10 ? "0" : "")\(fraction)%";
}

public func UiOpenMenu(menuName: CName) -> ref<OpenMenuRequest> {
  let evt = new OpenMenuRequest();
  evt.m_menuName = menuName;
  evt.m_eventData.fullscreenName = menuName;
  evt.m_isMainMenu = true;
  return evt;
}

public func UiGameSeconds(player: wref<GameObject>) -> Int32 {
  if IsDefined(player) {
    let time = GameInstance.GetTimeSystem(player.GetGame());
    if IsDefined(time) {
      return GameTime.GetSeconds(time.GetGameTime());
    }
  }
  return 0;
}

public func UiQuote(eddies: Float) -> String {
  return (eddies < 0.0 ? "-E$ " : "E$ ") + FloatToStringPrec(AbsF(eddies), 2);
}

