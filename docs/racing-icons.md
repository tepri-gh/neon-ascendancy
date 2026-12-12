# Racing HUD and waypoint icons

Bind `mod/neon_ascendancy/ui/racing_icons.inkatlas` with `SetAtlasResource`
before selecting a part with `SetTexturePart`. Each part is white with alpha
cutouts. Use `inkImage.SetTintColor(HDRColor)` at full opacity. The suggested
colors below are sRGB references for a dark HUD. Use a dark backing when
projecting over bright scenery.

## Part catalog

The table follows packing order, left to right across each row.

| Part | HUD use | Suggested tint |
| --- | --- | --- |
| `na_race_circuit` | Lap race, loop with apex marker | Cyan `#31F5FF` |
| `na_race_sprint` | Point-to-point race | Yellow `#FFDA45` |
| `na_race_duel` | Head-to-head race, crossed pistons | Magenta `#FF58C8` |
| `na_race_death` | Death Race, crowned skull in rim | Red `#FF485C` |
| `na_race_gate_chevron` | Next checkpoint, points down | Yellow `#FFDA45` |
| `na_race_gate_frame` | Projected gate boundary | Cyan `#31F5FF` |
| `na_race_finish_flag` | Finish line | White `#FFFFFF` |
| `na_race_start_lights` | Countdown, then release | Red `#FF485C` to green `#52FF99` |
| `na_race_arrow_straight` | Full throttle, points up | Cyan `#31F5FF` |
| `na_race_arrow_left` | Left apex | Yellow `#FFDA45` |
| `na_race_arrow_right` | Right apex | Yellow `#FFDA45` |
| `na_race_arrow_hairpin` | 180° turn warning | Orange `#FF8A39` |
| `na_race_trophy` | Podium or championship | Yellow `#FFDA45` |
| `na_race_skull_kill` | Rival takedown | Red `#FF485C` |
| `na_race_nitro_flame` | Boost active | Cyan `#31F5FF` |
| `na_race_rival_pip` | Rival heading, rotate from up | Magenta `#FF58C8` |

## Geometry and build

The 16 RGBA sources in `data/ui/racing_icons/` were rasterized at 256 × 256
and reduced with Lanczos to 64 × 64. Each slot filters directly from these
sources. All sheets use eight columns and two rows under `mod/neon_ascendancy/ui/`.

| Slot | Texture | Tile | Gutter per side | Stride | Sheet | RGBA bytes |
| --- | --- | ---: | ---: | ---: | --- | ---: |
| 4K | `racing_icons.xbm` | 60 | 2 | 64 | 512 × 128 | 262,144 |
| 1080p | `racing_icons_1080p.xbm` | 32 | 4 | 40 | 512 × 128 | 262,144 |
| 720p | `racing_icons_720p.xbm` | 22 | 4 | 30 | 256 × 64 | 65,536 |

For zero-based column and row, the tile starts at
`(column × stride + gutter, row × stride + gutter)` in upright pixels.
UVs exclude the gutters. The Linux Kraken fallback can zero uncompressed
textures above 262,144 bytes. Both larger sheets reach that limit exactly.
Keep additional art in a separate atlas.

Run `python3 tools/build-racing-icons.py --check` with Pillow, the pinned
WolvenKit CLI and the game installed. Override paths with `--wk` and
`--game-dir` if needed. The builder reuses the [map pipeline](ui-icons.md)
for template conversion and verification. It extracts the packed resources,
checks all three slots and compares every decoded UV crop with its filtered
source before replacing `dist/neon_ascendancy_racing_ui.archive`.
Deployment and in-game checks for contrast, projection and scaling are separate.
