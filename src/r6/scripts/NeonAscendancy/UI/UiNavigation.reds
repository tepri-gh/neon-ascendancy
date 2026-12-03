module NeonAscendancy.UI

public func UiIsGamepad(owner: wref<inkGameController>) -> Bool {
  let system = owner.GetBlackboardSystem();
  if !IsDefined(system) {
    return false;
  }
  let input = system.Get(GetAllBlackboardDefs().InputSchemes);
  return IsDefined(input)
    && input.GetUint(GetAllBlackboardDefs().InputSchemes.Device)
      == Cast<Uint32>(EnumInt(InputDevice.PAD));
}

public func UiDirection(evt: ref<inkPointerEvent>) -> Vector2 {
  if evt.IsAction(n"UI_MoveLeft")
    || evt.IsAction(n"left_button")
    || evt.IsAction(n"world_map_menu_cycle_filter_prev") {
    return Vector2(-1.0, 0.0);
  }
  if evt.IsAction(n"UI_MoveRight")
    || evt.IsAction(n"right_button")
    || evt.IsAction(n"world_map_menu_cycle_filter_next") {
    return Vector2(1.0, 0.0);
  }
  if evt.IsAction(n"UI_MoveUp")
    || evt.IsAction(n"up_button")
    || evt.IsAction(n"world_map_filter_navigation_up") {
    return Vector2(0.0, -1.0);
  }
  if evt.IsAction(n"UI_MoveDown")
    || evt.IsAction(n"down_button")
    || evt.IsAction(n"world_map_filter_navigation_down") {
    return Vector2(0.0, 1.0);
  }
  return Vector2(0.0, 0.0);
}

public func UiConsume(evt: ref<inkPointerEvent>) -> Void {
  evt.Handle();
  evt.Consume();
}

// The host owns command dispatch. This group owns the directional cursor and its outline.
public class UiFocusGroup extends IScriptable {
  private let controls: array<wref<inkWidget>>;
  private let current: wref<inkWidget>;
  private let shown: Bool;

  public func Add(widget: wref<inkWidget>) -> Void {
    ArrayPush(this.controls, widget);
  }

  public func Clear() -> Void {
    this.SetFocus(null);
    ArrayClear(this.controls);
  }

  public func GetIndex() -> Int32 {
    return this.IsAvailable(this.current) ? ArrayFindFirst(this.controls, this.current) : -1;
  }

  public func GetFocusedAction() -> CName {
    return this.IsAvailable(this.current) ? this.current.GetName() : n"";
  }

  public func SetShown(shown: Bool) -> Void {
    this.shown = shown;
    UiSetControlFocus(this.current, shown && this.IsAvailable(this.current));
  }

  public func SetIndex(index: Int32) -> Void {
    if index
      >= 0
      && index < ArraySize(this.controls)
      && this.IsAvailable(this.controls[index]) {
      this.SetFocus(this.controls[index]);
    } else {
      this.SetFocus(null);
    }
  }

  public func SetWidget(widget: wref<inkWidget>) -> Void {
    this.SetIndex(ArrayFindFirst(this.controls, widget));
  }

  public func SetFirstAvailable() -> Void {
    for widget in this.controls {
      if this.IsAvailable(widget) {
        this.SetFocus(widget);
        return;
      }
    }
    this.SetFocus(null);
  }

  public func Move(direction: Vector2) -> Bool {
    if !this.IsAvailable(this.current) {
      this.SetFirstAvailable();
      return IsDefined(this.current);
    }
    let originSize = this.current.GetSize();
    let origin = WidgetUtils
      .LocalToGlobal(this.current, Vector2(originSize.X * 0.5, originSize.Y * 0.5));
    let best: wref<inkWidget>;
    let bestDistance = 1.0e20;
    for widget in this.controls {
      if widget != this.current && this.IsAvailable(widget) {
        let size = widget.GetSize();
        let center = WidgetUtils.LocalToGlobal(widget, Vector2(size.X * 0.5, size.Y * 0.5));
        let along = (center.X - origin.X) * direction.X + (center.Y - origin.Y) * direction.Y;
        let across = AbsF((center.X - origin.X) * direction.Y - (center.Y - origin.Y) * direction.X);
        // Prefer controls in the same row or column before jumping across panels.
        let distance = along + across * 2.5;
        if along > 2.0 && distance < bestDistance {
          best = widget;
          bestDistance = distance;
        }
      }
    }
    if IsDefined(best) {
      this.SetFocus(best);
      return true;
    }
    return false;
  }

  private func SetFocus(widget: wref<inkWidget>) -> Void {
    UiSetControlFocus(this.current, false);
    this.current = widget;
    UiSetControlFocus(widget, this.shown);
  }

  private func IsAvailable(widget: wref<inkWidget>) -> Bool {
    if !IsDefined(widget) || !widget.IsInteractive() {
      return false;
    }
    let ancestor = widget;
    while IsDefined(ancestor) {
      if !ancestor.IsVisible() {
        return false;
      }
      ancestor = ancestor.GetParentWidget();
    }
    return true;
  }
}

public func UiSpawnButtonHints(owner: wref<inkGameController>, parent: wref<inkCompoundWidget>) -> ref<ButtonHints> {
  let root = owner
    .SpawnFromExternal(parent, r"base\\gameplay\\gui\\common\\buttonhints.inkwidget", n"Root");
  if IsDefined(root) {
    return root.GetController() as ButtonHints;
  }
  return null;
}

