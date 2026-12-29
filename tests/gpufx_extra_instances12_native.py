"""Verify the actual ModelDebris program bindings without exporting game data.

Pass --warp only to run the existing software-only integration executable.
"""
import argparse
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import sys

from gpufx_instance12_native import stamp, require

ROOT = Path(__file__).resolve().parents[1]


def signatures():
    source = (ROOT / 'src/gpufx/gpufx_instance12.h').read_text(encoding='utf8')
    records = source.split('Program rigidPrograms[]={', 1)[1].split('};', 1)[0]
    profiles = set()
    for line in records.splitlines():
        if not line.strip():
            continue
        fields = re.findall(r'0x[\dA-F]+|\d+|true|false', line)
        require(len(fields) == 12 and fields[-1] == 'true', 'invalid debris signature')
        profiles.add(tuple(int(x, 0) for x in fields[:9]) + tuple(x == 'true' for x in fields[9:11]))
    return profiles


def run(args):
    sys.path.insert(0, str(args.tools))
    from edf6shader.rootcpk import Game
    from edf6shader.shader_sgo import ShaderSgo
    from edf6shader.dxbc import disassemble
    with (args.game / 'DX11.cpk').open('rb') as f:
        require(hashlib.file_digest(f, 'sha256').hexdigest() ==
                '3c39004cd7f2874879e4cdc85c88dc22869d026823911d6519ed3269bb9b3187',
                'expected Steam 17055427 DX11.cpk')
    game = Game(str(args.game), 'DX11.cpk')
    programmes = {}
    for group in ('COMMON', 'CHARA'):
        shader = ShaderSgo(game.read('SHADER/DX11', 'SND_DEBRIS_' + group + '_BASIC.SGO'))
        codes = {}
        for sh in shader.shaders:
            stage = sh.path[0]
            if stage not in ('Deferred_Instancing', 'ZPass_Instancing', 'Forward_Instancing'):
                continue
            codes.setdefault(stage, {})[sh.profile[0]] = sh.data
        for stage, code in codes.items():
            live = stage == 'Forward_Instancing'
            colour = stage != 'ZPass_Instancing'
            attrs = []
            for part in 'vp':
                asm = disassemble(code[part])
                constants = {int(n):int(v) * 16 for n, v in re.findall(r'dcl_constantbuffer CB(\d+)\[(\d+)\]', asm)}
                require(set(constants) <= ({0} if part == 'v' else {0, 2, 3}), stage)
                attrs.extend((constants.get(0, 0), constants.get(2, 0)))
                resources = [int(n) for n in re.findall(r'dcl_resource_texture\S* [^\n]+ t(\d+)', asm)]
                samplers = [int(n) for n in re.findall(r'dcl_sampler s(\d+)', asm)]
                structured = [(int(n), int(step)) for n, step in
                              re.findall(r'dcl_resource_structured t(\d+), (\d+)', asm)]
                if part == 'v':
                    require(not resources and not structured and not samplers, stage)
                    require(all(name in code[part] for name in
                            (b'INSTANCING_rotation_xyzw\0', b'INSTANCING_trans_xyz_scale_w\0')), stage)
                else:
                    require(resources == list(range(5 if live else 3 if colour else 0)), stage)
                    require(samplers == list(range(4 if live else 3 if colour else 0)), stage)
                    expected = [(5, 64), (6, 260), (7, 260), (8, 260)] if live else []
                    require(structured == expected and constants.get(3, 0) == (400 if live else 0), stage)
                    attrs.append(len(resources))
            vs, ps = code['v'], code['p']
            signature = (len(vs), stamp(vs), len(ps), stamp(ps), *attrs, colour, live)
            programmes[signature] = vs, ps
    require(set(programmes) == signatures(), 'unmatched debris programmes or resource ABI')
    print('ModelDebris verified distinct program pairs', len(programmes), flush=True)
    if not args.warp:
        return
    for (_, _, _, _, _, _, _, _, _, colour, live), shaders in programmes.items():
        cases = [(5, 6)] if live else [(1, 5), (1, 6)] if colour else [(0, 5), (3, 6)]
        for stage, fixture in cases:
            payload = struct.pack('<II', stage, fixture)
            for code in shaders:
                payload += struct.pack('<I', len(code)) + code
            print('debris WARP pass', stage, 'fixture', fixture, flush=True)
            subprocess.run([str(args.warp.resolve())], input=payload, check=True, timeout=30)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tools', type=Path, required=True)
    parser.add_argument('--game', type=Path, required=True)
    parser.add_argument('--warp', type=Path)
    run(parser.parse_args())
