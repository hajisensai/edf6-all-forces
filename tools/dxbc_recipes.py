"""Derive DXBC inputs from the exact HLSL literals and their production call sites.

Keep the adjacent raw-string boundaries for MSVC's per-literal length limit.
Reject unknown forms rather than silently dropping an entry from a shipped build.
"""
from pathlib import Path
import re
import sys

SRC = Path(__file__).resolve().parents[1] / 'src'
RAW = re.compile(r'R"hlsl\(.*?\)hlsl"', re.S)
SPACE = re.compile(r'(?:\s|//[^\n]*\n|/\*.*?\*/)*', re.S)


def source(code: str, name: str) -> str:
    decl = re.search(rf'\bconstexpr\s+char\s+{name}\[\]\s*=\s*', code)
    if not decl:
        raise ValueError(f'missing shader source {name}')
    i, pieces = decl.end(), []
    while m := RAW.match(code, i):
        pieces.append(m.group())
        i = SPACE.match(code, m.end()).end()
    if not pieces or code[i:i+1] != ';':
        raise ValueError(f'unrecognized shader source form for {name}')
    return '\n'.join(pieces)


def render_entries(code: str) -> list[tuple[str, str]]:
    entries, count = [], 0
    for call in re.finditer(r'\bCompile\s*\(\s*([^,]+),\s*"([a-z]+_5_0)"\s*,', code):
        count += 1
        arg, profile = call.groups()
        if arg == 'kPs[k]':
            array = re.search(r'\bkPs\[(\d+)\]\s*=\s*\{([^}]+)\}', code)
            names = re.findall(r'"(\w+)"', array[2]) if array else []
            if not array or len(names) != int(array[1]):
                raise ValueError('unrecognized kPs entry list')
            entries.extend((name, profile) for name in names)
        elif literal := re.fullmatch(r'"(\w+)"', arg):
            entries.append((literal[1], profile))
        else:
            raise ValueError(f'unrecognized DXBC entry {arg}')
    expected = len(re.findall(r'\bCompile\s*\(', code)) - 1  # the Compile method itself
    if count != expected:
        raise ValueError(f'expected {expected} shader calls, recognized {count}')
    return entries


def compute_entries(code: str) -> list[tuple[str, str]]:
    table = re.search(r'const Entry entries\[\]\s*=\s*\{(.*?)\};', code, re.S)
    names = re.findall(r'\{\s*"(\w+)"\s*,\s*&\w+\s*\}', table[1]) if table else []
    if not names or len(names) != table[1].count('{'):
        raise ValueError('unrecognized compute entry list')
    return [(name, 'cs_5_0') for name in names]


def recipes() -> str:
    sources, records = [], []
    for unit, path, array in (('thermal_gpu', 'thermal_gpu.cpp', 'kShaders'),
                              ('gpufx', 'gpufx/gpufx_gpu.cpp', 'kShaders'),
                              ('gpufx_compute', 'gpufx/gpufx_compute.cpp', 'kCompute'),
                              ('radar_dots', 'radar_dots_shader.cpp', 'kShaders'),
                              ('scene_occlusion', 'scene_draw/occlusion_shader.cpp', 'kShaders')):
        code = (SRC/path).read_text(encoding='utf-8')
        if unit == 'gpufx':
            code = code.replace('#include "gpufx_soot.inc"', (SRC/'gpufx/gpufx_soot.inc').read_text(encoding='utf-8'))
            code += (SRC/'gpufx/mech_worm_gpu.inc').read_text(encoding='utf-8')
        entries = compute_entries(code) if unit == 'gpufx_compute' else render_entries(code)
        if not entries or len(entries) != len(set(entries)):
            raise ValueError(f'empty or duplicate DXBC entries in {path}')
        sources.append(f'constexpr char {unit}[]={source(code, array)};')
        for name, profile in entries:
            records.append(f'    {{"{unit}", "{name}", "{profile}", {unit}, sizeof({unit})-1}},')
    return '\n'.join([*sources, 'constexpr Recipe recipes[]={', *records, '};', ''])


if __name__ == '__main__':
    output = Path(sys.argv[1])
    raw = recipes().encode('utf-8')
    if not output.is_file() or raw != output.read_bytes():
        output.write_bytes(raw)
