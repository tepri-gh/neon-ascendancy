# Custom UI & World Map Icons

How to author, pack, bind, and verify custom UI icons (starting with World Map
mappin icons) under Neon Ascendancy's **Codeware-free** Cyberpunk 2077 2.5 stack
(`redscript 1.x` + `RED4ext` + `TweakXL` + `ArchiveXL` + pinned Linux
`WolvenKit.CLI 10.0.0-beta.1`).

## Shipped node icons

`data/ui/map_icons/` contains original 64×64 transparent, white source PNGs:
shield/chevrons (military), box truck (logistics), eye (espionage), revenue bars
(economy), and chip (the existing tech type). Map pins use a 32×32 logical
widget with the source padding retained. Logistics capability takes precedence;
otherwise the primary node type selects the symbol. HQ, contract and battle
state no longer replace a node's type symbol; those details remain in the
inspector and tooltip. Faction/map-mode tint still applies.

Build and verify with `python3 tools/build-ui-icons.py --check`. It uses Pillow
and the pinned WolvenKit CLI, serializes vanilla templates, and validates the
packed resource paths, all three atlas slots, UV rectangles, dimensions and
decoded atlas parts against the upright source icons after extraction. `tools/deploy.sh` builds/checks this
archive before installing scripts and deploys it even with `--scripts-only`.
Use `tools/deploy.sh --ui-only` for icon fixes without replacing scripts,
tweaks or the native plugin.
The adapter reapplies its part/tint after vanilla `UpdateIcon` and restores the
vanilla atlas, size and scale before a pooled controller renders a vanilla pin.

Static validation does not prove in-game rendering. Pending owner QC: icon
appearance at each display resolution and zoom, tint/hover/tracking, reopening
the map, and vanilla fast-travel/vendor pins after widget reuse. No game launch
is part of this build.

---

## 1. Architecture Overview

Cyberpunk 2077's World Map does **not** resolve custom mappin icons from
TweakDB alone:

- `gamedataMappinVariant` is a compiled native enum; TweakXL cannot add new enum
  members.
- `MappinUISettings_Record` / `MappinUIRuntimeProfile_Record` control clamping,
  hover radius, zoom tiers, and distance scaling — not icon atlas paths.
- Vanilla `BaseWorldMapMappinController.UpdateIcon`
  (`refs/cyberpunk/cyberpunk/UI/fullscreen/map/worldMap.swift`) maps a mappin to
  an atlas part name in script and calls `inkImageRef.SetTexturePart` against
  the atlas bound on `default_mappin.inkwidget`
  (`base\gameplay\gui\common\icons\mappin_icons.inkatlas`).

Because native Redscript 1.x exposes both `inkImageRef.SetAtlasResource` and
`inkImageRef.SetTexturePart` (`refs/cyberpunk/orphans.swift`), custom icons need
**zero Codeware** and **no ArchiveXL `.xl` patch**:

1. Pack a custom `.xbm` sprite sheet and `.inkatlas` into a mod `.archive` under
   `archive/pc/mod/` (mounted automatically by CP2077's VFS).
2. Bind the custom `.inkatlas` and part name on the pin's `iconWidget` in
   Redscript (or via a dedicated cloned `.inkwidget` returned from
   `CreateMappinUIProfile`).

### Supported Integration Paths

| Path | Best For | How It Works | Tradeoffs |
| --- | --- | --- | --- |
| **A1. Custom `.xbm` + `.inkatlas` + `SetAtlasResource` (Recommended default)** | World Map node pins, faction emblems, contract markers | Pack `mod\neon_ascendancy\ui\map_icons.{xbm,inkatlas}` into `.archive`; call `inkImageRef.SetAtlasResource` once per controller then `SetTexturePart` in `TerritoryMapSystem.reds`. | Minimal script change; must restore vanilla atlas if a `default_mappin` widget is recycled for a vanilla pin. |
| **A2. Dedicated `.inkwidget` via `CreateMappinUIProfile`** | Eliminating any 1-frame async atlas swap flicker or widget-pool sharing | Clone `default_mappin.inkwidget` to `mod\neon_ascendancy\ui\node_mappin.inkwidget` pre-bound to our `.inkatlas`, and return it for Neon pins in `SanitizerSystem.reds` (`CreateMappinUIProfile`). | Cleanest pool isolation; adds one `.inkwidget` CR2W file to the archive build. |
| **A3. TweakXL `UIIcon.*` indirection** | Reusing the same icons across World Map, Node Inspector, HUD, and tooltips | Define `UIIcon.NeonAscendancy_*` (`$type: gamedataUIIcon_Record`, `atlasResourcePath`, `atlasPartName`) in `src/r6/tweaks/NeonAscendancy/` and load via `TweakDBInterface.GetUIIconRecord` / `InkImageUtils.RequestSetImage`. | Single data-driven icon table shared across UI panels. |
| **B. Procedural `inkShape` fallback** | Simple geometric badges (hex, diamond, shield, star) without raster art | Hide `this.iconWidget` and attach `new inkShape()` children (`vertexList`) on the mappin root. | Zero asset pipeline, infinitely sharp, multi-color fill+border; limited to flat vector polygons. |

---

## 2. Source Art Conventions

Store source PNGs in Git under `data/ui/map_icons/` (never commit compiled
`.xbm`, `.inkatlas`, or `.archive` binaries).

- **Canvas size:** Square `64x64` or `128x128` transparent PNGs with uniform
  visual padding (~10–15% margin inside the tile) so `MapMappinUIProfile.Default`
  (`hoverRadius = 40.f`) and hover scale animations stay visually centered.
- **Tintable icons (recommended for faction/mode-colored pins):** Draw solid
  white (`#FFFFFF`) silhouettes with clean anti-aliased alpha. Our existing
  `TerritoryMapSystem.reds` calls `UnbindProperty(n"tintColor")` +
  `SetTintColor(hdrColor)` to color pins by owning faction or map mode.
- **Pre-colored / multi-color emblems:** Keep full RGB in the PNG, and on those
  pins explicitly set `SetTintColor(HDRColor(1.0, 1.0, 1.0, 1.0))` after
  `UnbindProperty(n"tintColor")` so tint multiplication does not distort colors.
- **Sheet padding:** Leave `2–4 px` of fully transparent gutter around each tile
  in the packed sprite sheet to prevent bilinear UV bleeding at zoomed-out
  scales.

---

## 3. Headless Linux Asset Pipeline (`PNG -> .xbm + .inkatlas -> .archive`)

### Important Linux Constraint
Do **not** call `WolvenKit.CLI import` on Linux. The pinned Linux
`WolvenKit.CLI 10.0.0-beta.1` bundle ships Windows PE DLLs
(`DirectXTexNetImpl.dll`, `texconv.dll`, `Ijwhost.dll`) in `lib/` and fails
with P/Invoke errors if asked to import PNGs directly.

Instead, follow the exact **template-serialize -> Python JSON generation ->
`WolvenKit.CLI convert deserialize` -> `pack` -> round-trip `--check`** pattern
already proven in [`tools/build-clean-slate.py`](../tools/build-clean-slate.py)
using only our pinned `WolvenKit.CLI` + Python (`Pillow` / `numpy`).

### Step-by-Step Build Flow (`tools/build-ui-icons.py`)

1. **Extract & serialize vanilla templates** from
   `<game>/archive/pc/content/basegame_1_engine.archive` into a temporary
   directory:

   ```bash
   DOTNET_ROLL_FORWARD=Major ~/.cache/neon-ascendancy/wolvenkit-10.0.0-beta.1/WolvenKit.CLI extract \
     "$GAME_DIR/archive/pc/content/basegame_1_engine.archive" \
     -o "$TMP/raw" \
     -r '^base\\gameplay\\gui\\common\\icons\\mappin_icons\.(inkatlas|xbm)$'

   DOTNET_ROLL_FORWARD=Major ~/.cache/neon-ascendancy/wolvenkit-10.0.0-beta.1/WolvenKit.CLI convert serialize "$TMP/raw"
   ```

2. **Stitch the sprite sheet in Python (Pillow + numpy):**
   - Pack all PNGs from `data/ui/map_icons/*.png` in sorted filename order
     (deterministic output) onto a power-of-2 RGBA canvas (e.g. `512x512` or
     `1024x1024`) with `2–4 px` transparent padding per tile.
   - Record each tile's normalized UV rectangle (`0.0–1.0`):
     `Left = x0 / W`, `Top = y0 / H`, `Right = x1 / W`, `Bottom = y1 / H`.

3. **Emit `mod/neon_ascendancy/ui/map_icons.xbm.json` from the serialized
   `mappin_icons.xbm.json` template:**
   - Use **uncompressed 32-bit true color** (`TCM_None` + `TRF_TrueColor`) so we
     avoid Windows `texconv.dll` and avoid BC7 artifacts on thin vector edges.
     A `512x512` RGBA8 sheet is `1,048,576 B` uncompressed and typically
     `30–80 KB` Kraken-compressed inside the `.archive`.
   - Verified CP2077 2.5 `CBitmapTexture` (`mappin_icons.xbm.json`) fields to
     update on `Data.RootChunk`:
     - `width`: `W` (e.g. `512`), `height`: `H` (e.g. `512`), `depth`: `1`
     - `setup`:
       - `compression`: `"TCM_None"`
       - `rawFormat`: `"TRF_TrueColor"`
       - `group`: `"TEXG_Generic_UI"`
       - `hasMipchain`: `0`
       - `isGamma`: `1`
       - `isStreamable`: `0`
     - `renderTextureResource.renderResourceBlobPC.Data`:
       - `header.sizeInfo`: `{ "width": W, "height": H, "depth": 1 }`
       - `header.textureInfo`:
         - `mipCount`: `1`, `sliceCount`: `1`, `type`: `"TEXTYPE_2D"`
         - `sliceSize`: `W * H * 4`, `textureDataSize`: `W * H * 4`
       - `header.mipMapInfo`: single entry with
         `layout: { "rowPitch": W * 4, "slicePitch": W * H * 4 }` and
         `placement: { "offset": 0, "size": W * H * 4 }`
       - `textureData.Bytes`: base64-encoded raw RGBA pixel buffer with rows **vertically flipped**
         from the upright source sheet (`Flags: 131072`). The game stores
         textures bottom-up; UVs still describe the upright image. Omitting
         this flip makes these top-row UVs sample transparent pixels.
   - *Note:* If BC7 compression is ever desired for very large textures, run
     `texconv.exe` under the existing Wine prefix (`~/.cache/neon-ascendancy/wineprefix`)
     and set `compression: "TCM_QualityColor"` with `rowPitch = (W / 4) * 16`
     and `slicePitch = rowPitch * (H / 4)`. This is unnecessary for small UI
     icon sheets.

4. **Emit `mod/neon_ascendancy/ui/map_icons.inkatlas.json` from the serialized
   `mappin_icons.inkatlas.json` template:**
   - Verified CP2077 2.5 `inkTextureAtlas` fields on `Data.RootChunk`:
     - `activeTexture`: `"StaticTexture"`
     - `isSingleTextureMode`: `1`
     - `textureResolution`: `"UltraHD_3840_2160"`
   - **Populate ALL THREE resolution slots** (`slots.Elements[0..2]` for 4K,
     1080p, and 720p):
     - Set each slot's `texture.DepotPath.$value` to
       `"mod\\neon_ascendancy\\ui\\map_icons.xbm"` (with `Flags: "Soft"`), or to
       pre-downscaled `_1080p.xbm` / `_720p.xbm` variants.
     - Set each slot's `parts` to identical `inkTextureAtlasMapper` entries:

       ```json
       {
         "$type": "inkTextureAtlasMapper",
         "partName": { "$type": "CName", "$storage": "string", "$value": "na_node_military" },
         "clippingRectInPixels": {
           "$type": "Rect",
           "left": 2, "top": 2, "right": 66, "bottom": 66
         },
         "clippingRectInUVCoords": {
           "$type": "RectF",
           "Left": 0.00390625, "Top": 0.00390625, "Right": 0.12890625, "Bottom": 0.12890625
         }
       }
       ```

     - **Critical:** Leaving `slots.Elements[1]` (1080p) or `slots.Elements[2]`
       (720p) empty causes icons to render blank on 1080p/720p displays.

5. **Deserialize & pack via `WolvenKit.CLI`:**

   ```bash
   DOTNET_ROLL_FORWARD=Major ~/.cache/neon-ascendancy/wolvenkit-10.0.0-beta.1/WolvenKit.CLI convert deserialize "$TMP/stage"
   rm -f "$TMP/stage"/mod/neon_ascendancy/ui/*.json
   DOTNET_ROLL_FORWARD=Major ~/.cache/neon-ascendancy/wolvenkit-10.0.0-beta.1/WolvenKit.CLI pack \
     "$TMP/stage" -o dist/ -n neon_ascendancy_ui
   ```

6. **Round-trip `--check`:** Extract `dist/neon_ascendancy_ui.archive` into a
   fresh temp dir, serialize back to JSON, and assert:
   - Exact expected resource paths exist (`mod\neon_ascendancy\ui\map_icons.{xbm,inkatlas}`).
   - Zero `.json` files leaked into the archive.
   - All 3 `.inkatlas` slots contain every expected `partName` and valid UV
     bounds in `[0.0, 1.0]`.
   - `textureDataSize == width * height * 4` and decoded byte length matches.
   - Flip decoded rows back upright and crop every UV rectangle; each crop
     must exactly match its source PNG and contain nonzero alpha.

The row orientation follows [WolvenKit’s texture importer](https://github.com/WolvenKit/WolvenKit/blob/main/WolvenKit.Modkit/RED4/Import.cs)
(`SaveToXBM(args, true)`) and its
[atlas viewer](https://github.com/WolvenKit/WolvenKit/blob/main/WolvenKit.App/ViewModels/Documents/RDTInkTextureAtlasViewModel.cs)
(`GetPreview(true)` before UV cropping).

7. **Deploy:** Copy `dist/neon_ascendancy_ui.archive` to
   `"$GAME_DIR/archive/pc/mod/neon_ascendancy_ui.archive"` in
   [`tools/deploy.sh`](../tools/deploy.sh) (alongside `neon_ascendancy_world.archive`).

---

## 4. Binding Icons in Redscript (Codeware-Free)

### Option A1 — Direct Binding on `BaseWorldMapMappinController`

In [`src/r6/scripts/NeonAscendancy/Map/TerritoryMapSystem.reds`](../src/r6/scripts/NeonAscendancy/Map/TerritoryMapSystem.reds),
cache a per-controller boolean so we only swap atlases when the pin's ownership
(Neon vs vanilla) changes:

```redscript
@addField(BaseWorldMapMappinController)
public let NeonAscendancy_customAtlasBound: Bool;
```

Inside `NeonAscendancy_RefreshNodePinVisual` (called from wrapped `UpdateIcon`):

```redscript
if nodeId > 0 {
  if !this.NeonAscendancy_customAtlasBound {
    inkImageRef.SetAtlasResource(
      this.iconWidget,
      r"mod\\neon_ascendancy\\ui\\map_icons.inkatlas"
    );
    this.NeonAscendancy_customAtlasBound = true;
  }
  inkImageRef.SetTexturePart(this.iconWidget, iconPart);
} else if this.NeonAscendancy_customAtlasBound {
  // Guard against widget-pool recycling onto a vanilla mappin.
  inkImageRef.SetAtlasResource(
    this.iconWidget,
    r"base\\gameplay\\gui\\common\\icons\\mappin_icons.inkatlas"
  );
  this.NeonAscendancy_customAtlasBound = false;
}
```

**Call order matters:** always call `SetAtlasResource` **before**
`SetTexturePart`.

### Option A2 — Dedicated `.inkwidget` (Zero Flicker / Full Pool Isolation)

If Option A1 exhibits a 1-frame flash on first map open while the custom atlas
streams in:

1. Extract & serialize
   `base\gameplay\gui\fullscreen\world_map\mappins\default_mappin.inkwidget`
   from `basegame_1_engine.archive`.
2. Rewrite its `iconWidget`'s `textureAtlas` DepotPath to
   `mod\neon_ascendancy\ui\map_icons.inkatlas` and pack it as
   `mod\neon_ascendancy\ui\node_mappin.inkwidget`.
3. Return `r"mod\\neon_ascendancy\\ui\\node_mappin.inkwidget"` in
   [`SanitizerSystem.reds`](../src/r6/scripts/NeonAscendancy/Sandbox/SanitizerSystem.reds)
   (`CreateMappinUIProfile`) for Neon Ascendancy pins.

### Option A3 — Shared TweakXL `UIIcon.*` Records (Optional for Inspector / HUD)

When reusing the same icons outside the map pins (e.g. Node Inspector badges or
HUD notices), declare them once in `src/r6/tweaks/NeonAscendancy/UiIcons.yaml`:

```yaml
UIIcon.NeonAscendancy_NodeMilitary:
  $type: gamedataUIIcon_Record
  atlasResourcePath: mod\neon_ascendancy\ui\map_icons.inkatlas
  atlasPartName: na_node_military
```

Then bind onto any `inkImage` widget with native
`InkImageUtils.RequestSetImage(controller, imageRef, t"UIIcon.NeonAscendancy_NodeMilitary")`
(or `TweakDBInterface.GetUIIconRecord(...)` -> `SetAtlasResource` +
`SetTexturePart`).

---

## 5. Recommended First Verification Spike

Before authoring a full icon library, run a small **2-icon verification spike**
and inspect it in-game:

1. Build `tools/build-ui-icons.py` with 2 test PNGs:
   - `na_test_white.png`: solid `#FFFFFF` geometric silhouette with soft alpha
     (verifies faction/mode `SetTintColor` tinting and crisp edges).
   - `na_test_rgb.png`: 3 colored bars (`#FF0000` red, `#00FF00` green,
     `#0000FF` blue) rendered with white tint (`1, 1, 1, 1`) to **prove exact
     channel order (`RGBA` vs `BGRA`)** in `rendRenderTextureBlobPC` with
     `TCM_None` + `TRF_TrueColor`.
2. Verify in-game on the World Map:
   - Red bar renders red (not blue; swap `R`/`B` in `build-ui-icons.py` if
     `BGRA` is expected).
   - Icons render crisply at both 1080p and 4K/1440p (confirming `slots[0..2]`).
   - Hover highlight, zoom scaling, map-mode switches (`TERRITORY` / `LOYALTY` /
     `CONTRACTS & OPS`), and repeated map open/close show zero 1-frame flicker
     and zero atlas leakage onto vanilla fast-travel/vendor pins.
3. Once verified, replace the 2 test PNGs with the real node-type, HQ,
   logistics, meeting-spot, and faction icon set.
