"""The streamed terrain's install grid is the plugin's (docs/streamworld-re.md 2). pylib/streamworld.py builds the
blocks' FMBs, height fields and STREAM header from its own copy of the numbers; src/streamworld_logic.h holds the run
time's. Both are read here, so a change on one side alone turns this red. Source only, no game."""
from __future__ import annotations

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
import numpy as np  # noqa: E402
import streamworld  # noqa: E402

checks = 0


def check(ok: object, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


with open(os.path.join(ROOT, 'src', 'streamworld_logic.h'), encoding='utf-8') as f:
    header = f.read()


def const(name: str) -> str:
    m = re.search(rf'constexpr\s+[\w:]+\s+{name}\s*=\s*([^;]+?)\s*;', header)
    check(m, f'src/streamworld_logic.h defines {name}')
    return m.group(1).strip()


check(float(const('kBlock')) == streamworld.BLOCK, 'block side')
check(float(const('kCell')) == streamworld.CELL, 'sample spacing')
check(int(const('kCells')) == streamworld.CELLS, 'cells per side')
check(const('kSamples') == 'kCells+1' and streamworld.SAMPLES == streamworld.CELLS + 1, 'samples per side')
check(int(const('kPoolSlots')) == streamworld.POOL, 'pool slots')
check(float(const('kHeightOffset').rstrip('f')) == streamworld.HEIGHT_OFFSET, 'height offset')
check(const('kHeightScale') == '4000.0f/65535.0f', 'height scale is 4000 / 65535 in float32')
check(np.float32(streamworld.HEIGHT_SCALE) == np.float32(4000.0) / np.float32(65535.0), 'height scale value')
m = re.search(r'kHeightMin\s*=\s*(-?[\d.]+)\s*,\s*kHeightMax\s*=\s*(-?[\d.]+)', header)
check(m, 'src/streamworld_logic.h defines kHeightMin / kHeightMax')
check((float(m.group(1)), float(m.group(2))) == (streamworld.HEIGHT_MIN, streamworld.HEIGHT_MAX), 'height range')
check(streamworld.BLOCK == streamworld.CELLS * streamworld.CELL, 'a block is CELLS cells of CELL metres')
check(streamworld.CELLS % streamworld.LEAF_CELLS == 0, 'the lattice divides into leaves')
check(streamworld.RING <= streamworld.POOL, 'the ring fits the pool')

# Quantize: floor((h - offset) / scale) in float32 and down while over (terraindig::Quantize), the flat level
body = re.search(r'inline std::uint16_t Quantize\(float h,float scale,float offset\)[^{]*\{(.*?)\n\}', open(
    os.path.join(ROOT, 'src', 'terrain_destruct_logic.h'), encoding='utf-8').read(), re.S)
check(body and 'std::floor((h-offset)/scale)' in body.group(1) and '--s' in body.group(1), 'terraindig::Quantize is the floor-then-step-down form')
check(streamworld.quantize(streamworld.HEIGHT_OFFSET) == 0, 'the minimum quantises to 0')
check(streamworld.quantize(streamworld.HEIGHT_MAX) == 65535 or streamworld.dequantize(65535) <= streamworld.HEIGHT_MAX,
      'the maximum is the top sample')
for h in (-499.0, 0.0, 1.5, 1234.567, 3499.9):
    q = streamworld.quantize(h)
    check(streamworld.dequantize(q) <= np.float32(h) and (q == 65535 or streamworld.dequantize(q + 1) > np.float32(h)),
          f'{h} rounds down to its sample')
print(f'streamworld_guard: {checks} checks')
