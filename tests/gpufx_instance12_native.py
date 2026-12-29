'''Verify the instance program contracts against a private local DX11.cpk.

No extraction. --warp explicitly runs the software-only native fixture with
two original shader blobs passed over an anonymous pipe per case. Without that
argument this checks only input declarations, resource ranges and identity.
'''
from __future__ import annotations

import argparse
from pathlib import Path
import re
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
SELECTION = (('COMMON', (0, 1, 3)), ('OBJECT', (0, 1, 3)), ('BUILD_BASIC', (0, 1)), ('OBJECT_CLIP', (0, 1)), ('LOD', (0, 1)))


def stamp(data):
    value = 2166136261
    for b in data:
        value = ((value ^ b) * 16777619) & 0xffffffff
    return value


def require(ok, message):
    if not ok:
        raise ValueError(message)


def metadata():
    table = ROOT / 'src/gpufx/gpufx_instance12_programs.inc'
    result = set()
    for line in table.read_text(encoding='utf-8-sig').splitlines():
        if not line.strip() or line.startswith('//'):
            continue
        values = re.findall(r'0x[0-9A-F]+|\d+|true|false', line)
        require(len(values) == 10, 'Unexpected program declaration')
        row = tuple(int(x, 0) for x in values[:-1]) + (values[-1] == 'true',)
        require(row not in result, 'Duplicate declaration')
        result.add(row)
    return result


def run(args):
    sys.path.insert(0, str(args.tools))
    from edf6shader.rootcpk import Game
    from edf6shader.shader_sgo import ShaderSgo
    from edf6shader.dxbc import disassemble
    game = Game(str(args.game), 'DX11.cpk')
    actual, files = set(), {}
    for folder, name in sorted(game.cpk.index):
        if not name.startswith('SND_BRDF_MAP_') or not name.endswith('.SGO'):
            continue
        groups = {}
        for shader in ShaderSgo(game.read(folder, name)).shaders:
            technique = shader.path[0]
            if technique not in ('ZPass_Instancing', 'Deferred_Instancing'):
                continue
            stage = shader.profile[0]
            require(stage in 'vp', name)
            asm = disassemble(shader.data)
            constants = {int(k): int(v) * 16 for k, v in
                         re.findall(r'dcl_constantbuffer CB(\d+)\[(\d+)\], immediateIndexed', asm)}
            require(set(constants).issubset((0, 2)), name)
            textures = [int(k) for k in re.findall(r'dcl_resource_texture2d [^\n]+ t(\d+)', asm)]
            samplers = [int(k) for k in re.findall(r'dcl_sampler s(\d+)', asm)]
            require(textures == list(range(2, 2 + len(textures))) and len(textures) <= 5, name)
            require(samplers == list(range(len(textures))), name)
            if stage == 'v':
                require('dcl_resource_structured t0, 32' in asm and 'dcl_resource_structured t1, 64' in asm, name)
            colour = technique == 'Deferred_Instancing'
            groups.setdefault(colour, {})[stage] = (shader.data, constants, len(textures))
        for colour, pair in groups.items():
            vs, v, _ = pair['v']
            ps, p, count = pair['p']
            actual.add((len(vs), stamp(vs), len(ps), stamp(ps), v.get(0, 0), v.get(2, 0),
                        p.get(0, 0), p.get(2, 0), count, colour))
            files[(name[13:-4], colour)] = (vs, ps)
    require(actual == metadata(), 'Instance VS/PS, CB, or resource ABI changed')
    print(f'Checked {len(actual)} distinct local programs across {len(files)} material stages', flush=True)
    if not args.warp:
        return
    selection = list(SELECTION)
    if args.all_programs:
        exercised = {files[material, num == 1] for material, passes in selection for num in passes}
        for (name, colour), shaders in files.items():
            if shaders in exercised:
                continue
            exercised.add(shaders)
            selection.append((name, (int(colour),)))
        require(len(exercised) == len(actual), 'Incomplete program selection')
    for material, passes in selection:
        for num in passes:
            vs, ps = files[material, num == 1]
            modes = [2 if material == 'COMMON' else int(material == 'BUILD_BASIC')]
            if material == 'COMMON' and num == 1 and args.shared:
                modes.extend([3, 4])
            for fixture in modes:
                block = struct.pack('<II', num, fixture)
                for code in (vs, ps):
                    block += struct.pack('<I', len(code)) + code
                print(f'WARP {material} pass={num} fixture={fixture}', flush=True)
                subprocess.run([str(args.warp.resolve())], input=block, timeout=30, check=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tools', type=Path, required=True, help='Local edf6-shader-tools checkout')
    parser.add_argument('--game', type=Path, required=True, help='Local folder containing DX11.cpk')
    parser.add_argument('--warp', type=Path, help='Explicit gpufx_instance12_warp executable')
    parser.add_argument('--shared', action='store_true', help='Also verify complete and incomplete shared G-buffers')
    parser.add_argument('--all-programs', action='store_true', help='Exercise every audited pair once on WARP')
    run(parser.parse_args())
