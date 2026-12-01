module NeonAscendancy.UI

public func UiText(label: String, fontSize: Int32, color: HDRColor, wrapWidth: Float) -> ref<inkText> {
  let t = new inkText();
  t
    .SetFontFamily("base\\gameplay\\gui\\fonts\\raj\\raj.inkfontfamily", n"Medium");
  t.SetFontSize(fontSize);
  t.SetInteractive(false);
  t.SetTintColor(color);
  t.SetText(label);
  if wrapWidth > 0.0 {
    t.SetWrapping(true, wrapWidth, textWrappingPolicy.Default);
  }
  return t;
}

public enum UiControlStyle {
  Command = 0,
  Tab = 1,
  Row = 2,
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

  if Equals(style, UiControlStyle.Tab) || Equals(style, UiControlStyle.Row) {
    let track = UiShape(button, width, height, 0.0);
    track.SetName(n"control_track");
    track.borderOpacity = 0.0;
    let rule = UiCanvas(button, 0.0, height - 2.0, width, 2.0);
    rule.SetName(n"control_rule");
    UiRect(rule, 0.0, 0.0, width, 2.0, UiCrimson());
  } else {
    let frame = UiShape(button, width, height, 9.0);
    frame.SetName(n"control_frame");
  }

  let hover = UiShape(button, width, height, 9.0);
  hover.SetName(n"control_hover");
  hover.SetTintColor(UiCyan());
  hover.borderColor = UiCyan();
  hover.fillOpacity = 0.1;
  hover.borderOpacity = 0.7;
  hover.SetVisible(false);

  // Focus has a stronger outline. Selection and hover stay independent.
  let focus = UiShape(button, width, height, 9.0);
  focus.SetName(n"control_focus");
  focus.SetTintColor(UiCyan());
  focus.borderColor = UiCyan();
  focus.fillOpacity = 0.1;
  focus.borderOpacity = 1.0;
  focus.lineThickness = 2.0;
  focus.SetVisible(false);

  if StrLen(label) > 0 {
    let text = UiText(label, fontSize, accent, 0.0);
    text.SetName(n"label");
    text.SetAnchor(inkEAnchor.Centered);
    text.SetAnchorPoint(Vector2(0.5, 0.5));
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
  let frame = button.GetWidgetByPathName(n"control_frame") as inkShape;
  if IsDefined(frame) {
    frame.SetTintColor(active ? UiCyan() : UiSurfaceColor());
    frame.fillOpacity = (active ? 0.17 : 0.54);
    frame.borderColor = (active ? UiCyan() : UiCrimson());
    frame.borderOpacity = (active ? 0.85 : 0.34);
  }
  let track = button.GetWidgetByPathName(n"control_track") as inkShape;
  if IsDefined(track) {
    track.SetTintColor(active ? UiCyan() : UiSurfaceColor());
    track.fillOpacity = (active ? 0.13 : 0.16);
    let rule = button.GetWidgetByPathName(n"control_rule") as inkCompoundWidget;
    if IsDefined(rule) {
      let line = rule.GetWidgetByIndex(0) as inkRectangle;
      if IsDefined(line) {
        line.SetTintColor(active ? UiCyan() : UiCrimson());
        line.SetOpacity(active ? 1.0 : 0.33);
      }
    }
  }
  let label = button.GetWidgetByPathName(n"label") as inkText;
  if IsDefined(label) {
    label.SetTintColor(active ? UiCyan() : accent);
  }
}

public func UiSetControlHover(button: wref<inkWidget>, hovered: Bool) -> Void {
  let canvas = button as inkCanvas;
  if IsDefined(canvas) {
    let shape = canvas.GetWidgetByPathName(n"control_hover");
    if IsDefined(shape) {
      shape.SetVisible(hovered);
    }
  }
}

public func UiSetControlFocus(button: wref<inkWidget>, focused: Bool) -> Void {
  let canvas = button as inkCanvas;
  if IsDefined(canvas) {
    let shape = canvas.GetWidgetByPathName(n"control_focus");
    if IsDefined(shape) {
      shape.SetVisible(focused);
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

private func UiSurfaceColor() -> HDRColor {
  return HDRColor(0.045, 0.035, 0.045, 1.0);
}

private func UiShape(parent: wref<inkCompoundWidget>, width: Float, height: Float, corner: Float) -> ref<inkShape> {
  let shape = new inkShape();
  shape.SetSize(Vector2(width, height));
  shape.SetInteractive(false);
  shape.shapeVariant = inkEShapeVariant.FillAndBorder;
  shape.jointStyle = inkEJointStyle.MITER;
  shape.lineThickness = 1.0;
  if corner > 0.0 {
    shape.vertexList = [
      Vector2(0.0, 0.0),
      Vector2(width, 0.0),
      Vector2(width, height - corner),
      Vector2(width - corner, height),
      Vector2(0.0, height)
    ];
  } else {
    shape.vertexList = [
      Vector2(0.0, 0.0),
      Vector2(width, 0.0),
      Vector2(width, height),
      Vector2(0.0, height)
    ];
  }
  shape.Reparent(parent);
  return shape;
}

public func UiPanelFrame(parent: wref<inkCompoundWidget>, width: Float, height: Float, opacity: Float) -> Void {
  let frame = UiShape(parent, width, height, 14.0);
  frame.SetTintColor(UiSurfaceColor());
  frame.borderColor = UiCrimson();
  frame.borderOpacity = 0.31;
  frame.fillOpacity = opacity;
}

public func UiSectionTitle(
  parent: wref<inkCompoundWidget>,
  title: String,
  x: Float,
  y: Float,
  width: Float,
  size: Int32
) -> Void {
  let text = UiText(title, size, UiCrimson(), width);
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
) -> Void {
  let rect = new inkRectangle();
  rect.SetSize(Vector2(width, height));
  rect.SetTintColor(color);
  rect.SetInteractive(false);
  UiPosition(rect, x, y);
  rect.Reparent(parent);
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
  let text = UiText(label, size, color.Alpha > 0.0 ? color : UiBodyColor(), wrapWidth);
  UiPosition(text, x, y);
  if rightAligned {
    text.SetFitToContent(false);
    text.SetSize(Vector2(wrapWidth, Cast<Float>(size) * 1.5));
    text.SetHorizontalAlignment(textHorizontalAlignment.Right);
  }
  text.Reparent(parent);
}

public func UiMetric(
  parent: wref<inkCompoundWidget>,
  caption: String,
  value: String,
  x: Float,
  y: Float,
  opt color: HDRColor
) -> Void {
  UiLabel(parent, caption, x, y, 18, 0.0, UiMutedColor());
  UiLabel(parent, value, x, y + 24.0, 36, 0.0, color);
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
  UiPanelFrame(card, width, height, 0.36);
  UiSectionTitle(card, title, 20.0, 12.0, width - 40.0, 29);
  UiRule(card, 20.0, 46.0, width - 40.0);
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
  let cents = RoundF(AbsF(eddies) * 100.0);
  let fraction = cents % 100;
  return (eddies < 0.0 ? "-E$ " : "E$ ")
    + s"\(cents / 100).\(fraction < 10 ? "0" : "")\(fraction)";
}

