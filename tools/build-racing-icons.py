#!/usr/bin/env python3
"""Pack the racing HUD atlas and optionally verify the archive with WolvenKit."""
import argparse
import importlib.util
import os
from pathlib import Path
import re
import tempfile

from PIL import Image

# Load the hyphenated map builder in isolation so its texture writer and
# verifier use the racing depot without changing the map build.
spec = importlib.util.spec_from_file_location('ui_icons', Path(__file__).with_name('build-ui-icons.py'))
ui = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ui)
ui.DEPOT = 'mod/neon_ascendancy/ui/racing_icons'
ARCHIVE = 'neon_ascendancy_racing_ui'
SLOTS = ui.SLOTS
PARTS = (
    'circuit', 'sprint', 'duel', 'death', 'gate_chevron', 'gate_frame', 'finish_flag', 'start_lights',
    'arrow_straight', 'arrow_left', 'arrow_right', 'arrow_hairpin', 'trophy', 'skull_kill', 'nitro_flame', 'rival_pip',
)


def load_icons():
    folder = ui.ROOT / 'data/ui/racing_icons'
    names = ['na_race_' + part for part in PARTS]
    mismatch = {p.stem for p in folder.glob('*.png')} ^ set(names)
    if mismatch:
        raise ValueError(f'Missing or unexpected racing icons: {sorted(mismatch)}')
    icons = {}
    for name in names:
        with Image.open(folder / (name + '.png')) as image:
            if image.size != (64, 64) or image.mode != 'RGBA':
                raise ValueError(f'{name}: expected 64x64 RGBA')
            if any(a and (r, g, b) != (255, 255, 255) for _, (r, g, b, a) in image.getcolors(64 * 64)):
                raise ValueError(f'{name}: expected white artwork with alpha')
            icons[name] = image.copy()
    return icons


def pack_sheet(icons, tile):
    gutter = 2 if tile == 60 else 4
    stride = tile + 2 * gutter
    cols = 8
    rows = (len(icons) + cols - 1) // cols
    width = 1 << (cols * stride - 1).bit_length()
    height = 1 << (rows * stride - 1).bit_length()
    # Larger uncompressed buffers can silently decode as zeros on Linux.
    if width * height * 4 > 262144:
        raise ValueError(f'{width}x{height} RGBA exceeds the Kraken limit')
    sheet = Image.new('RGBA', (width, height))
    parts = []
    tiles = {}
    for index, (name, source) in enumerate(icons.items()):
        row, col = divmod(index, cols)
        x, y = col * stride + gutter, row * stride + gutter
        tiles[name] = source.resize((tile, tile), Image.Resampling.LANCZOS)
        sheet.paste(tiles[name], (x, y))
        parts.append({
            '$type': 'inkTextureAtlasMapper',
            'partName': {'$type': 'CName', '$storage': 'string', '$value': name},
            'clippingRectInPixels': {'$type': 'Rect', 'left': x, 'top': y,
                                     'right': x + tile, 'bottom': y + tile},
            'clippingRectInUVCoords': {'$type': 'RectF', 'Left': x / width, 'Top': y / height,
                                       'Right': (x + tile) / width, 'Bottom': (y + tile) / height},
        })
    return sheet, parts, tiles


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--game-dir', type=Path, default=Path(os.environ.get('GAME_DIR', Path.home() / 'Games/Cyberpunk 2077')))
    pins = (ui.ROOT / 'tools/lib/versions.sh').read_text()
    version = re.search(r'^NEON_WOLVENKIT_VERSION="([^"]+)"', pins, re.M)[1]
    cli = Path.home() / f'.cache/neon-ascendancy/wolvenkit-{version}/WolvenKit.CLI'
    parser.add_argument('--wk', type=Path, default=Path(os.environ.get('WK_CLI', cli)))
    args = parser.parse_args()
    icons = load_icons()
    sheets = {ui.DEPOT + suffix + '.xbm': pack_sheet(icons, tile) for suffix, tile in SLOTS}
    out = ui.ROOT / 'dist'
    out.mkdir(exist_ok=True)
    archive = out / (ARCHIVE + '.archive')
    with tempfile.TemporaryDirectory(prefix='na-racing-', dir=out) as tmp:
        tmp = Path(tmp)
        raw, stage = tmp / 'templates', tmp / ARCHIVE
        regex = '^' + re.escape(ui.TEMPLATE.replace('/', '\\')) + r'\.(inkatlas|xbm)$'
        ui.run(args.wk, 'extract', args.game_dir / 'archive/pc/content/basegame_1_engine.archive', '-o', raw, '-r', regex)
        ui.run(args.wk, 'convert', 'serialize', raw)
        atlas = ui.read(raw / (ui.TEMPLATE + '.inkatlas.json'))
        slots = atlas['Data']['RootChunk']['slots']['Elements']
        for slot, (resource, (sheet, parts, _)) in zip(slots, sheets.items(), strict=True):
            slot['texture'] = {
                'DepotPath': {'$type': 'ResourcePath', '$storage': 'string',
                              '$value': resource.replace('/', '\\')}, 'Flags': 'Soft',
            }
            slot['parts'] = parts
            ui.write_texture(stage, resource, ui.read(raw / (ui.TEMPLATE + '.xbm.json')), sheet)
        ui.write_resource(stage, ui.DEPOT + '.inkatlas', atlas)
        ui.run(args.wk, 'convert', 'deserialize', stage)
        for path in stage.rglob('*.json'):
            path.unlink()
        ui.run(args.wk, 'pack', stage, '-o', tmp)
        packed = tmp / archive.name
        if args.check:
            ui.check(args.wk, packed, sheets)
        packed.replace(archive)
    print(f'Built {archive} ({len(icons)} icons)')


if __name__ == '__main__':
    main()
