#!/usr/bin/env python3
"""Pack tintable source PNGs into the map atlas; --check validates a packed round trip."""
import argparse
import base64
import copy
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


def run(wk, *args):
    subprocess.run([str(wk), *map(str, args)], check=True,
                   env={**os.environ, 'DOTNET_ROLL_FORWARD': 'Major'})


def read(path):
    return json.loads(path.read_text())


def check(wk, archive, expected, pixels):
    with tempfile.TemporaryDirectory(prefix='na-icons-check-') as tmp:
        tmp = Path(tmp)
        run(wk, 'extract', archive, '-o', tmp)
        paths = sorted(p.relative_to(tmp).as_posix() for p in tmp.rglob('*') if p.is_file())
        if paths != [DEPOT + '.inkatlas', DEPOT + '.xbm']:
            raise ValueError(f'Unexpected archive resources: {paths}')
        run(wk, 'convert', 'serialize', tmp)
        atlas = read(tmp / (DEPOT + '.inkatlas.json'))['Data']['RootChunk']
        slots = atlas['slots']['Elements']
        if len(slots) != 3:
            raise ValueError('Atlas must support all three resolutions')
        for slot in slots:
            if slot['texture']['DepotPath']['$value'] != DEPOT.replace('/', '\\') + '.xbm':
                raise ValueError('Incorrect texture depot path')
            if slot['parts'] != expected:
                raise ValueError('Atlas parts/UVs changed in round trip')
        texture = read(tmp / (DEPOT + '.xbm.json'))['Data']['RootChunk']
        blob = texture['renderTextureResource']['renderResourceBlobPC']['Data']
        if (texture['width'], texture['height']) != pixels.size:
            raise ValueError('Texture dimensions changed')
        if texture['setup']['compression'] != 'TCM_None':
            raise ValueError('Texture must remain uncompressed')
        # REDengine stores texture rows bottom-up; atlas UVs refer to the
        # upright image. Validate what each part renders, not just stored bytes.
        decoded = Image.frombytes('RGBA', pixels.size,
                                  base64.b64decode(blob['textureData']['Bytes']))
        decoded = decoded.transpose(Image.Transpose.FLIP_TOP_BOTTOM)
        if decoded.tobytes() != pixels.tobytes():
            raise ValueError('Decoded texture differs from the upright source sheet')
        for part in expected:
            uv = part['clippingRectInUVCoords']
            rect = tuple(round(uv[key] * pixels.width)
                         for key in ('Left', 'Top', 'Right', 'Bottom'))
            rendered = decoded.crop(rect)
            name = part['partName']['$value']
            with Image.open(ROOT / 'data/ui/map_icons' / (name + '.png')) as source:
                if rendered.tobytes() != source.tobytes():
                    raise ValueError(f'{name}: atlas UVs do not render the source icon')
            if rendered.getchannel('A').getbbox() is None:
                raise ValueError(f'{name}: atlas part is fully transparent')
        print(f'Checked {len(expected)} decoded atlas parts against source icons')
        if blob['header']['textureInfo']['textureDataSize'] != len(pixels.tobytes()):
            raise ValueError('Incorrect texture byte count')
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
    sources = sorted((ROOT / 'data/ui/map_icons').glob('na_*.png'))
    if not sources:
        raise ValueError('No icon source PNGs')
    tile, gutter = 64, 4
    pitch = tile + gutter * 2
    side = 1 << ((pitch * len(sources) - 1).bit_length())
    sheet = Image.new('RGBA', (side, side))
    parts = []
    for i, source in enumerate(sources):
        with Image.open(source) as img:
            if img.size != (tile, tile) or img.mode != 'RGBA':
                raise ValueError(f'{source}: expected 64x64 RGBA')
            x, y = gutter + pitch * i, gutter
            sheet.paste(img, (x, y))
        parts.append({'$type': 'inkTextureAtlasMapper',
                      'partName': {'$type': 'CName', '$storage': 'string', '$value': source.stem},
                      'clippingRectInPixels': {'$type': 'Rect', 'left': x, 'top': y, 'right': x + tile, 'bottom': y + tile},
                      'clippingRectInUVCoords': {'$type': 'RectF', 'Left': x / side, 'Top': y / side, 'Right': (x + tile) / side, 'Bottom': (y + tile) / side}})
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
        root = atlas['Data']['RootChunk']
        root['activeTexture'] = 'StaticTexture'
        root['isSingleTextureMode'] = 1
        for slot in root['slots']['Elements']:
            slot['texture'] = {'DepotPath': {'$type': 'ResourcePath', '$storage': 'string', '$value': DEPOT.replace('/', '\\') + '.xbm'}, 'Flags': 'Soft'}
            slot['parts'] = copy.deepcopy(parts)
        texture = read(raw / (TEMPLATE + '.xbm.json'))
        root = texture['Data']['RootChunk']
        root.update(width=side, height=side, depth=1)
        root['setup'].update(compression='TCM_None', rawFormat='TRF_TrueColor', hasMipchain=0, isStreamable=0)
        blob = root['renderTextureResource']['renderResourceBlobPC']['Data']
        header = blob['header']
        header['sizeInfo'].update(width=side, height=side, depth=1)
        size = side * side * 4
        header['textureInfo'].update(mipCount=1, sliceCount=1, sliceSize=size, textureDataSize=size)
        mip = header['mipMapInfo'][0]
        mip['layout'].update(rowPitch=side * 4, slicePitch=size)
        mip['placement'].update(offset=0, size=size)
        header['mipMapInfo'] = [mip]
        # Match WolvenKit's texture importer (SaveToXBM(args, vFlip: true)).
        encoded = sheet.transpose(Image.Transpose.FLIP_TOP_BOTTOM)
        blob['textureData']['Bytes'] = base64.b64encode(encoded.tobytes()).decode('ascii')
        for ext, data in [('inkatlas', atlas), ('xbm', texture)]:
            path = stage / (DEPOT + '.' + ext + '.json')
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(json.dumps(data))
        run(args.wk, 'convert', 'deserialize', stage)
        for path in stage.rglob('*.json'):
            path.unlink()
        run(args.wk, 'pack', stage, '-o', out)
    if args.check:
        check(args.wk, archive, parts, sheet)
    print(f'Built {archive} ({len(parts)} icons)')


if __name__ == '__main__':
    main()
