"""Run the optional depth and seven-colour fixtures against an installed game.

Use the repository's normal PYTHONPATH (pylib and tools). For example

    python -B tests/gpufx_mesh12_inputs.py --game <EDF6-directory> --driver hardware

Use --colour for the hardware-only seven-output handoff. An explicit
--driver warp can report filtering differences. A one-byte difference
fails the test and prevents native publication.

The default build/gpufx_mesh12_test.exe runs the static checks without
game data. This helper streams only the selected shader pairs into that
same test process. It never extracts archive members to disk.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import struct
import subprocess
import sys

from rootcpk import Game
from shader_sgo import ShaderSgo


TECHNIQUES = ('ZPass', 'ZPass_Skinning1', 'ZPass_Skinning2', 'ZPass_Skinning3', 'ZPass_Skinning4')
TREAD = 'SND_BRDF_MECH_CATAPILLAR'
CHARACTER = 'SND_CHARA_2COLORCHANGE'
MATERIALS = (
    'SND_BRDF_CHARA_2COLORCHANGE_CLIP', 'SND_BRDF_CHARA_HAIR_CLIP', 'SND_BRDF_MAP_COMMON_CLIP',
    'SND_BRDF_MAP_OBJECT_CLIP', 'SND_MAP_OBJECT_NOAO_CLIP', 'SND_BRDF_COMMON_SIMPLE_CLIP',
    'SND_SPIDERFUR_CLIP', 'SND_BRDF_MAP_SIMPLE_CLIP', 'SND_MAP_SIMPLE_CLIP',
    'SND_BRDF_E614GRANDMOTHER_GATEEFFECT', 'SND_BRDF_MAP_COMMON_CLIPOCC', 'SND_MAP_BUILD_SIMPLE_CLIP',
    'SND_BRDF_CHARA_DECOY_DAMAGE_CLIP', 'SND_BRDF_CHARA_DECOY_DAMAGE_CLIPR',
    'SND_CHARA_DECOY_DAMAGE_CLIP', TREAD, 'SND_MECH_CATAPILLAR',
)
DEFERRED = (
    'SND_BRDF_COMMON_LIGHT', 'SND_BRDF_COMMON_BASIC', 'SND_BRDF_COMMON_SEPARATEOCC', TREAD,
    'SND_BRDF_CHARA_2COLORCHANGE', 'SND_BRDF_COMMON_BASIC_DAMAGE', 'SND_BRDF_COMMON_LIGHT_DAMAGE',
    'SND_BRDF_CHARA_DECOY_DAMAGE', 'SND_BRDF_CHARA_HAIR_CLIP', 'SND_MECH',
)
DEFAULT_EXE = Path(__file__).resolve().parents[1] / 'build' / 'gpufx_mesh12_test.exe'


def load_pairs(game: Game, material: str, colour: bool = False,
               edf41: bool = False) -> dict[str, tuple[bytes, bytes]]:
    source = game.read('SHADER/DX11', material + '.SGO')
    if edf41:
        # The installed 4.1 effect is derived locally by this same
        # verified transform. Never substitute the base game's bytes.
        from edf41materials import build_shader
        source = build_shader(material, source)
    document = ShaderSgo(source)
    pairs = {}
    for name in TECHNIQUES:
        if colour:
            name = name.replace('ZPass', 'Deferred')
        passes = [q for q in document.shaders if q.path[0] == name]
        if not passes:
            continue
        if (len(passes) != 2 or [q.profile for q in passes] != ['vs_5_0', 'ps_5_0'] or
                [q.path[1:] for q in passes] != [(0, 0), (0, 4)]):
            raise ValueError(f'Unexpected shader slots in {material} {name}')
        pairs[name] = (passes[0].data, passes[1].data)
    return pairs


def payload(install: Path, tread: bool, colour: bool = False, character: bool = False) -> tuple[bytes, int]:
    game = Game(str(install), 'DX11.cpk')
    opaque = load_pairs(game, 'TEST_SIMPLE')
    data = [opaque[name][0] for name in TECHNIQUES] + [opaque['ZPass'][1]]
    if [len(blob) for blob in data] != [3348, 3548, 3796, 3936, 4076, 452]:
        raise ValueError('Unexpected depth program sizes')
    if colour:
        if tread:
            pairs = [load_pairs(game, TREAD, True)['Deferred_Skinning2']]
        else:
            base = load_pairs(game, CHARACTER, True)
            adjusted = load_pairs(game, CHARACTER, True, edf41=True)
            if (len(base) != 5 or base.keys() != adjusted.keys() or
                    any(vs != adjusted[k][0] or ps == adjusted[k][1] for k, (vs, ps) in base.items())):
                raise ValueError('Expected five distinct EDF4.1 character materials')
            pairs = [*base.values(), *adjusted.values()]
            if not character:
                pairs += [pair for name in DEFERRED for pair in load_pairs(game, name, True).values()]
                if len(pairs) != 57:
                    raise ValueError(f'Unexpected deferred pair count {len(pairs)}')
    elif tread:
        pairs = [load_pairs(game, TREAD)['ZPass_Skinning2']]
    else:
        pairs = [pair for material in MATERIALS for pair in load_pairs(game, material).values()]
        if len(pairs) != 70:
            raise ValueError(f'Unexpected cutout pair count {len(pairs)}')
    data.append(struct.pack('<I', len(pairs)))
    for vs, ps in pairs:
        data.extend((struct.pack('<II', len(vs), len(ps)), vs, ps))
    return b''.join(data), len(pairs)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--game', type=Path, required=True, help='Directory containing DX11.cpk')
    parser.add_argument('--exe', type=Path, default=DEFAULT_EXE, help='Compiled gpufx_mesh12_test.exe')
    parser.add_argument('--driver', choices=('warp', 'hardware', 'both'))
    subset = parser.add_mutually_exclusive_group()
    subset.add_argument('--tread', action='store_true', help='Only the observed dual-weight V505 tread')
    subset.add_argument('--character', action='store_true', help='Only native and EDF4.1 two-colour programs')
    parser.add_argument('--colour', action='store_true', help='Verify seven deferred colour targets and depth')
    subset.add_argument('--pages', action='store_true', help='Exercise multiple physical sheets')
    args = parser.parse_args()
    args.colour = args.colour or args.character
    args.driver = args.driver or ('hardware' if args.colour else 'warp')
    data, count = payload(args.game, args.tread or args.pages, args.colour, args.character)
    mode = '--pages' if args.pages else '--colour' if args.colour else '--cutouts'
    for driver in (('warp', 'hardware') if args.driver == 'both' else (args.driver,)):
        label = 'multi-page transfer' if args.pages else f'{count} {mode[2:]} pairs'
        print(f'mesh12 {driver}, {label}', flush=True)
        result = subprocess.run([str(args.exe.resolve()), '--' + driver, mode], input=data, check=False)
        if result.returncode:
            return result.returncode
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError) as error:
        sys.exit(str(error))
