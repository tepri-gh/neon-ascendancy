#!/usr/bin/env python3
"""Pack tintable source PNGs into the map atlas; --check validates a packed round trip."""
import argparse
import base64
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
DEPOT = 'mod/neon_ascendancy/ui/map_icons'
TEMPLATE = 'base/gameplay/gui/common/icons/mappin_icons'
# Vanilla orders atlas slots by 4K, 1080p, and 720p.
SLOTS = (('', 60), ('_1080p', 32), ('_720p', 22))


def run(wk, *args):
    subprocess.run([str(wk), *map(str, args)], check=True,
                   env={**os.environ, 'DOTNET_ROLL_FORWARD': 'Major'})


def read(path):
    return json.loads(path.read_text())


def pack_sheet(icons, tile):
    gutter = 2 if tile >= 60 else 4
    stride = tile + gutter * 2
    count = len(icons)
    best = None
    for cols in range(1, count + 1):
        rows = (count + cols - 1) // cols
        w = 1 << (stride * cols - 1).bit_length()
        h = 1 << (stride * rows - 1).bit_length()
        cand = (w * h, max(w, h), cols, w, h)
        if best is None or cand < best:
            best = cand
    _, _, cols, width, height = best
    sheet = Image.new('RGBA', (width, height))
    parts = []
    tiles = {}
    for index, (name, source) in enumerate(icons.items()):
        image = source.resize((tile, tile), Image.Resampling.LANCZOS)
        tiles[name] = image
        col, row = index % cols, index // cols
        x, y = gutter + stride * col, gutter + stride * row
        sheet.paste(image, (x, y))
        parts.append({
            '$type': 'inkTextureAtlasMapper',
            'partName': {'$type': 'CName', '$storage': 'string', '$value': name},
            'clippingRectInPixels': {'$type': 'Rect', 'left': x, 'top': y,
                                     'right': x + tile, 'bottom': y + tile},
            'clippingRectInUVCoords': {'$type': 'RectF', 'Left': x / width, 'Top': y / height,
                                       'Right': (x + tile) / width, 'Bottom': (y + tile) / height},
        })
    return sheet, parts, tiles


def write_resource(stage, resource, data):
    path = stage / (resource + '.json')
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data))


def write_texture(stage, resource, texture, sheet):
    width, height = sheet.size
    root = texture['Data']['RootChunk']
    root.update(width=width, height=height, depth=1)
    root['setup'].update(compression='TCM_None', rawFormat='TRF_TrueColor', hasMipchain=0, isStreamable=0)
    blob = root['renderTextureResource']['renderResourceBlobPC']['Data']
    header = blob['header']
    header['sizeInfo'].update(width=width, height=height, depth=1)
    size = width * height * 4
    header['textureInfo'].update(mipCount=1, sliceCount=1, sliceSize=size, textureDataSize=size)
    mip = header['mipMapInfo'][0]
    mip['layout'].update(rowPitch=width * 4, slicePitch=size)
    mip['placement'].update(offset=0, size=size)
    header['mipMapInfo'] = [mip]
    # Match WolvenKit's texture importer (SaveToXBM(args, vFlip: true)).
    encoded = sheet.transpose(Image.Transpose.FLIP_TOP_BOTTOM)
    blob['textureData']['Bytes'] = base64.b64encode(encoded.tobytes()).decode('ascii')
    write_resource(stage, resource, texture)


def check(wk, archive, sheets):
    with tempfile.TemporaryDirectory(prefix='na-icons-check-') as tmp:
        tmp = Path(tmp)
        run(wk, 'extract', archive, '-o', tmp)
        paths = {p.relative_to(tmp).as_posix() for p in tmp.rglob('*') if p.is_file()}
        if paths != {DEPOT + '.inkatlas', *sheets}:
            raise ValueError(f'Unexpected archive resources: {sorted(paths)}')
        run(wk, 'convert', 'serialize', tmp)
        atlas = read(tmp / (DEPOT + '.inkatlas.json'))['Data']['RootChunk']
        slots = atlas['slots']['Elements']
        for slot, (resource, (sheet, parts, tiles)) in zip(slots, sheets.items(), strict=True):
            if slot['texture']['DepotPath']['$value'] != resource.replace('/', '\\'):
                raise ValueError(f'{resource}: incorrect texture depot path')
            if slot['parts'] != parts:
                raise ValueError(f'{resource}: atlas parts/UVs changed in round trip')
            texture = read(tmp / (resource + '.json'))['Data']['RootChunk']
            blob = texture['renderTextureResource']['renderResourceBlobPC']['Data']
            if (texture['width'], texture['height']) != sheet.size:
                raise ValueError(f'{resource}: texture dimensions changed')
            if texture['setup']['compression'] != 'TCM_None':
                raise ValueError(f'{resource}: texture must remain uncompressed')
            # UVs refer to the upright image. Decode REDengine's bottom-up rows.
            raw = base64.b64decode(blob['textureData']['Bytes'])
            if len(raw) != sheet.width * sheet.height * 4 or blob['header']['textureInfo']['textureDataSize'] != len(raw):
                raise ValueError(f'{resource}: incorrect texture byte count')
            decoded = Image.frombytes('RGBA', sheet.size, raw).transpose(Image.Transpose.FLIP_TOP_BOTTOM)
            if decoded.tobytes() != sheet.tobytes():
                raise ValueError(f'{resource}: decoded texture differs from the source sheet')
            for part in parts:
                uv = part['clippingRectInUVCoords']
                rect = (round(uv['Left'] * sheet.width), round(uv['Top'] * sheet.height),
                        round(uv['Right'] * sheet.width), round(uv['Bottom'] * sheet.height))
                rendered = decoded.crop(rect)
                name = part['partName']['$value']
                if rendered.tobytes() != tiles[name].tobytes() or rendered.getchannel('A').getbbox() is None:
                    raise ValueError(f'{resource}: atlas UVs do not render {name}')
            print(f'Checked {len(parts)} decoded atlas parts in {resource}')
    print('UI archive round-trip check passed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--game-dir', type=Path, default=Path(os.environ.get('GAME_DIR', Path.home() / 'Games/Cyberpunk 2077')))
    # Read the pin from its canonical source, never duplicate the version here.
    pins = (ROOT / 'tools/lib/versions.sh').read_text()
    version = re.search(r'^NEON_WOLVENKIT_VERSION="([^"]+)"', pins, re.M)[1]
    parser.add_argument('--wk', type=Path, default=Path(os.environ.get('WK_CLI', Path.home() / f'.cache/neon-ascendancy/wolvenkit-{version}/WolvenKit.CLI')))
    args = parser.parse_args()
    icons = {}
    for source in sorted((ROOT / 'data/ui/map_icons').glob('na_*.png')):
        with Image.open(source) as img:
            if img.size != (64, 64) or img.mode != 'RGBA':
                raise ValueError(f'{source}: expected 64x64 RGBA')
            icons[source.stem] = img.copy()
    if not icons:
        raise ValueError('No icon source PNGs')
    sheets = {DEPOT + suffix + '.xbm': pack_sheet(icons, tile) for suffix, tile in SLOTS}
    out = ROOT / 'dist'
    out.mkdir(exist_ok=True)
    archive = out / 'neon_ascendancy_ui.archive'
    with tempfile.TemporaryDirectory(prefix='na-icons-') as tmp:
        tmp = Path(tmp)
        raw, stage = tmp / 'templates', tmp / 'neon_ascendancy_ui'
        regex = '^' + re.escape(TEMPLATE.replace('/', '\\')) + r'\.(inkatlas|xbm)$'
        run(args.wk, 'extract', args.game_dir / 'archive/pc/content/basegame_1_engine.archive', '-o', raw, '-r', regex)
        run(args.wk, 'convert', 'serialize', raw)
        atlas = read(raw / (TEMPLATE + '.inkatlas.json'))
        slots = atlas['Data']['RootChunk']['slots']['Elements']
        for slot, (resource, (sheet, parts, _)) in zip(slots, sheets.items(), strict=True):
            slot['texture'] = {
                'DepotPath': {'$type': 'ResourcePath', '$storage': 'string',
                              '$value': resource.replace('/', '\\')}, 'Flags': 'Soft',
            }
            slot['parts'] = parts
            write_texture(stage, resource, read(raw / (TEMPLATE + '.xbm.json')), sheet)
        write_resource(stage, DEPOT + '.inkatlas', atlas)
        run(args.wk, 'convert', 'deserialize', stage)
        for path in stage.rglob('*.json'):
            path.unlink()
        run(args.wk, 'pack', stage, '-o', out)
    if args.check:
        check(args.wk, archive, sheets)
    print(f'Built {archive} ({len(icons)} icons)')


if __name__ == '__main__':
    main()
