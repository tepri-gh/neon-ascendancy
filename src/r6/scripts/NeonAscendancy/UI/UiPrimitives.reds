module NeonAscendancy.UI

public func UiText(label: String, fontSize: Int32, color: HDRColor, wrapWidth: Float) -> ref<inkText> {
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

public func UiButton(
  parent: wref<inkCompoundWidget>,
  btnName: CName,
  label: String,
  width: Float,
  height: Float,
  accent: HDRColor,
  fontSize: Int32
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

  if StrLen(label) > 0 {
    let txt = UiText(label, fontSize, HDRColor(0.92, 0.97, 1.0, 1.0), 0.0);
    txt.SetName(n"label");
    txt.SetAnchor(inkEAnchor.Centered);
    txt.SetAnchorPoint(Vector2(0.5, 0.5));
    txt.Reparent(btn);
  }

  btn.Reparent(parent);
  return btn;
}

public func UiHighlight(btn: wref<inkCanvas>, active: Bool, accent: HDRColor) -> Void {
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
  return HDRColor(0.95, 0.26, 0.36, 1.0);
}

public func UiBodyColor() -> HDRColor {
  return HDRColor(0.88, 0.94, 0.98, 1.0);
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
  UiPosition(rect, x, y);
  rect.Reparent(parent);
}

public func UiLabel(
  parent: wref<inkCompoundWidget>,
  label: String,
  x: Float,
  y: Float,
  size: Int32,
  wrapWidth: Float,
  opt color: HDRColor
) -> Void {
  let text = UiText(label, size, color.Alpha > 0.0 ? color : UiBodyColor(), wrapWidth);
  UiPosition(text, x, y);
  text.Reparent(parent);
}

public func UiCard(
  parent: wref<inkCompoundWidget>,
  title: String,
  x: Float,
  y: Float,
  width: Float,
  height: Float,
  accent: HDRColor
) -> ref<inkCanvas> {
  let card = UiCanvas(parent, x, y, width, height);
  UiRect(card, 0.0, 0.0, width, height, HDRColor(0.03, 0.05, 0.08, 0.94));
  UiRect(card, 0.0, 0.0, width, 3.0, accent);
  UiLabel(card, title, 20.0, 12.0, 30, 0.0, accent);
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
  UiRect(parent, x, y, width, 5.0, HDRColor(0.15, 0.2, 0.26, 1.0));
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

