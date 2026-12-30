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
SELECTION = (('COMMON', (0, 1, 3)), ('OBJECT', (0, 1, 3)), ('BUILD_BASIC', (0, 1)), ('OBJECT_CLIP', (0, 1)), ('LOD', (0, 1)),
             ('MAP_BUILD_BASIC', (0, 1)), ('MAP_BUILD_SPOTDIRT', (1,)), ('FARMAP_BASIC', (0, 3)))


def stamp(data):
    value = 2166136261
    for b in data:
        value = ((value ^ b) * 16777619) & 0xffffffff
    return value


def require(ok, message):
    if not ok:
        raise ValueError(message)


def metadata(forward=False):
    table = ROOT / 'src/gpufx' / ('gpufx_instance12_forward_programs.inc' if forward else
                                  'gpufx_instance12_programs.inc')
    result = set()
    lines = table.read_text(encoding='utf-8-sig').splitlines()
    if forward:
        header = table.with_name('gpufx_instance12.h').read_text(encoding='utf-8-sig')
        declaration = re.search(r'inline constexpr Program kForward(.*);', header)
        require(declaration, 'Missing common Forward pair')
        lines.append(declaration[1])
    for line in lines:
        if not line.strip() or line.startswith('//'):
            continue
        values = re.findall(r'0x[0-9A-F]+|\d+|true|false', line)
        require(len(values) == (14 if forward else 10), 'Unexpected program declaration')
        require(all(x in ('true','false') for x in values[9:]), 'Unexpected material flags')
        row = tuple(int(x, 0) for x in values[:9]) + tuple(x == 'true' for x in values[9:])
        require(row not in result, 'Duplicate declaration')
        result.add(row)
    return result


def validate_pose_reads(assembly):
    """Check the single-copy addressing bound against every admitted VS."""
    lines = [line.strip() for line in assembly.splitlines() if line.strip()]
    require(any(re.match(r'//\s+BLENDINDICES\s+0\s+xyzw\s+1\s+NONE\s+int\s+x$', row)
                for row in lines), 'Unrecognized bone input')
    indices = [match[1] for row in lines if (match := re.fullmatch(r'dcl_input_sgv (v\d+\.x), instance_id', row))]
    require(len(indices) == 1, 'Missing or ambiguous instance input')
    reads = [i for i, row in enumerate(lines) if re.search(r'\bt0\b', row)
             and not row.startswith(('//', 'dcl_resource_structured '))]
    require(len(reads) == 2 and reads[0] > 0 and reads[1] == reads[0]+1, 'Unexpected pose reads')
    require(lines[reads[0]-1] == f'imad r0.x, {indices[0]}, cb2[0].x, v1.x', 'Unexpected pose address')
    for index, offset in zip(reads, (0, 16)):
        load = lines[index]
        require(load.startswith('ld_structured_indexable(structured_buffer, stride=32)') and
                load.endswith(f', r0.x, l({offset}), t0.xyzw'), 'Unexpected pose load')
    require(not re.search(r'\) r0\.', lines[reads[0]]),
            'Pose address overwritten before the second load')


def run(args):
    sys.path.insert(0, str(args.tools))
    from edf6shader.rootcpk import Game
    from edf6shader.shader_sgo import ShaderSgo
    from edf6shader.dxbc import disassemble
    game = Game(str(args.game), 'DX11.cpk')
    actual, files = set(), {}
    forward, lit_files = set(), {}
    for folder, name in sorted(game.cpk.index):
        if not name.startswith(('SND_BRDF_MAP_', 'SND_MAP_', 'SND_FARMAP_')) or not name.endswith('.SGO'):
            continue
        groups, lit = {}, {}
        for shader in ShaderSgo(game.read(folder, name)).shaders:
            technique = shader.path[0]
            if technique == 'Forward_Instancing' and 'WATER' not in name and name != 'SND_FARMAP_SIMPLE.SGO':
                stage=shader.profile[0]
                asm=disassemble(shader.data)
                constants={int(k):int(v)*16 for k,v in
                           re.findall(r'dcl_constantbuffer CB(\d+)\[(\d+)\], immediateIndexed', asm)}
                lit_files.setdefault(name, {})[stage] = shader.data
                if stage=='v':
                    validate_pose_reads(asm)
                    streams = re.findall(r'dcl_resource_structured t(\d+), (\d+)', asm)
                    expected = [('0', '32'), ('1', '64')]
                    if 10 in constants:
                        expected.append(('2', '80'))
                    require(streams == expected, name)
                    require(set(constants).issubset((0,2,10)) and constants.get(10,64)==64,name)
                    lit[stage]=(len(shader.data),stamp(shader.data),constants)
                else:
                    tex=[(int(k),t) for t,k in re.findall(r'dcl_resource_(\w+) [^\n]+? t(\d+)',asm)]
                    sampler=[int(k) for k in re.findall(r'dcl_sampler s(\d+)',asm)]
                    lights=[(int(k),int(t)) for k,t in re.findall(r'dcl_resource_structured t(\d+), (\d+)',asm)]
                    n=len(tex)
                    require(stage=='p' and 5<=n<=7 and set(constants)=={0,2},name)
                    dynamic=re.findall(r'dcl_constantbuffer CB(\d+)\[(\d+)\], dynamicIndexed',asm)
                    require(dynamic==[('3','25')],name)
                    require([k for k,_ in tex]==list(range(2,2+n)) and all(t=='texture2d' for _,t in tex[:-2]) and
                            tex[-2][1] in ('texturecube','texturecubearray') and tex[-1][1]=='texture2darray', name)
                    require(sampler==list(range(n-1)) and
                            lights==list(zip(range(2+n,6+n),(64,260,260,260))),name)
                    lit[stage]=(len(shader.data),stamp(shader.data),constants,n,tex[-2][1]=='texturecubearray')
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
            require(textures == list(range(2, 2 + len(textures))) and len(textures) <= 6, name)
            require(samplers == list(range(len(textures))), name)
            if stage == 'v':
                validate_pose_reads(asm)
                require('dcl_resource_structured t0, 32' in asm and 'dcl_resource_structured t1, 64' in asm, name)
            colour = technique == 'Deferred_Instancing'
            groups.setdefault(colour, {})[stage] = (shader.data, constants, len(textures))
        if lit:
            vb,vs,v=lit['v']
            pb,ps,p,n,cube=lit['p']
            forward.add((vb,vs,pb,ps,v[0],v[2],p[0],p[2],n,True,True,False,10 in v,cube))
        for colour, pair in groups.items():
            vs, v, _ = pair['v']
            ps, p, count = pair['p']
            actual.add((len(vs), stamp(vs), len(ps), stamp(ps), v.get(0, 0), v.get(2, 0),
                        p.get(0, 0), p.get(2, 0), count, colour))
            key=name[13:-4] if name.startswith('SND_BRDF_MAP_') else name[4:-4]
            files[(key, colour)] = (vs, ps)
    require(forward == metadata(True), 'Forward program ABI changed')
    require(actual == metadata(), 'Instance VS/PS, CB, or resource ABI changed')
    print(f'Checked {len(actual)} depth/colour programs across {len(files)} stages, {len(forward)} forward', flush=True)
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
    def exercise(material, num, fixture, vs, ps):
        block = struct.pack('<II', num, fixture)
        for code in (vs, ps):
            block += struct.pack('<I', len(code)) + code
        print(f'WARP {material} pass={num} fixture={fixture}', flush=True)
        subprocess.run([str(args.warp.resolve())], input=block, timeout=30, check=True)

    for material, passes in selection:
        for num in passes:
            vs, ps = files[material, num == 1]
            modes = [2 if material == 'COMMON' else int(material == 'BUILD_BASIC')]
            if material == 'COMMON' and num == 1 and args.shared:
                modes.extend([3, 4])
            for fixture in modes:
                exercise(material, num, fixture, vs, ps)
    if args.forward or args.all_programs:
        for name, pair in lit_files.items():
            exercise(name, 5, 2 if name == 'SND_BRDF_MAP_COMMON.SGO' else 0, pair['v'], pair['p'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tools', type=Path, required=True, help='Local edf6-shader-tools checkout')
    parser.add_argument('--game', type=Path, required=True, help='Local folder containing DX11.cpk')
    parser.add_argument('--warp', type=Path, help='Explicit gpufx_instance12_warp executable')
    parser.add_argument('--forward', action='store_true', help='Check every Forward pair and its light bindings')
    parser.add_argument('--shared', action='store_true', help='Also verify complete and incomplete shared G-buffers')
    parser.add_argument('--all-programs', action='store_true', help='Exercise every audited pair once on WARP')
    run(parser.parse_args())
