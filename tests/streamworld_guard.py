"""The streamed terrain's install grid is the plugin's (docs/re/streamworld-re.md 2). pylib/streamworld.py builds the
blocks' FMBs, height fields and STREAM header from its own copy of the numbers; src/streamworld_logic.h holds the run
time's. Both are read here, so a change on one side alone turns this red. Source only, no game."""
from __future__ import annotations

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
import numpy as np  # noqa: E402
import streamworld  # noqa: E402
import srcscan  # noqa: E402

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

# The surface's numbers (src/streamworld_surface.h, src/streamworld.cpp) and the generators' (pylib/worldsurface.py, streamworld_layers.py)
import streamworld_layers as layers  # noqa: E402
import worldsurface as ws  # noqa: E402

with open(os.path.join(ROOT, 'src', 'streamworld_surface.h'), encoding='utf-8') as f:
    header = f.read()
with open(os.path.join(ROOT, 'src', 'streamworld.cpp'), encoding='utf-8') as f:
    runtime = f.read()


def tint(name: str) -> tuple[int, ...]:
    m = re.search(rf'\b{name}\{{([^}}]+)\}}', header)
    check(m, f'src/streamworld_surface.h defines {name}')
    return tuple(round(255 * eval(v, {'__builtins__': {}})) for v in m.group(1).split(','))  # noqa: S307 - our own source's numbers


check((tint('kOrange'), tint('kGreen'), tint('kBlue')) == (layers.ORANGE, layers.GREEN, layers.BLUE), 'the tints')
m = re.search(r'kDetailMean=([\d.]+),kGroundLit=([\d.]+)', header)
check(m and float(m.group(2)) == layers.GROUND_LIT and abs(float(m.group(1)) * 255 - layers.DETAIL_MEAN) < 0.5, 'the detail mean and the ground\'s gain')
m = re.search(r'kNearFirst=(-?\d+),kNearBlocks=(\d+)', header)
check(m and (int(m.group(1)), int(m.group(2))) == (ws.NEAR_FIRST, ws.NEAR_BLOCKS), 'the near blocks')
m = re.search(r'kRoadCell=([\d.e+]+)f', runtime)
check(m and float(m.group(1)) == layers.ROAD_CELL, 'the road material\'s cell')
m = re.search(r'kFarTiles=(\d+)', header)
check(m and streamworld.POOL - int(m.group(1)) >= streamworld.RING, 'the far tiles leave the ring its slots')
check(ws.SLOPE_STEP / 2 * max(abs(x) for c in ws.CLUMPS for x, _, _ in c) < ws.FOOT_MISS, 'a clump\'s slope step keeps its trunks in the ground')
# the ground that stays under a place's mission: the core's blocks, the navigation mesh, the points
import placenav  # noqa: E402

with open(os.path.join(ROOT, 'src', 'streamworld_logic.h'), encoding='utf-8') as f:
    logic = f.read()
m = re.search(r'kCoreLo=(-?\d+),kCoreHi=(-?\d+)', logic)
check(m and (-int(m.group(1)) * streamworld.BLOCK, (int(m.group(2)) + 1) * streamworld.BLOCK) == (placenav.HALF, placenav.HALF),
      'the core is the navigation mesh\'s square')
# A place runs on the test range's files: what the range's ground piece grows is kept off it, both the cards and the bodies.
m = re.search(r'kGrowPlantsCalls\[2\]=\{(\w+),(\w+)\}', runtime)
check(m and {int(x, 16) for x in m.groups()} == {0x13FF5A, 0x13FFF1} and 'if(place.empty()){reinterpret_cast<GrowPlantsFn>' in runtime,
      'both of the map pieces\' growings ask whether the map is a place\'s')
# What a script creates before the first block is laid: the game's ray finds nothing over y -1000 and a group of it makes no one at all
# (run 20, 2026-12-24: 0 enemies). Every caller asks the streamed ground too (the callers themselves: render_arrays_sig_audit.py).
m = re.search(r'kSpawnGroundCalls\[3\]=\{(\w+),(\w+),(\w+)\}', runtime)
check(m and {int(x, 16) for x in m.groups()} == {0x1DC4D7, 0x1B3997, 0x1D8D80} and 'RedirectCall(image+kSpawnGroundCalls[i],' in runtime
      and re.search(r'SpawnPlace\(void\* maker(?:(?!\n\}\n).)*sw::SpawnOn\(hit && !byData,', runtime, re.S), 'what a script creates stands on the streamed ground')
spawn = re.sub(r'\s+', '', srcscan.masked(srcscan.function(runtime, 'SpawnPlace')))
check('constboolbyData=earthStart||(member&&(place||generated));' in spawn and
      'if(inside&&PlacedAt(at[0]+o.x,at[2]+o.z))inside=false;' in spawn and
      'generated=landscape&&!landscape->Inside(at[0]+o.x,at[2]+o.z);' in spawn and
      'place=!placeBase.empty()||globalGround;' in spawn and 'kSpawnMember=0x1D8D80' in runtime and
      'kSpawnGroundCalls[i]==kSpawnMember ? &SpawnMember' in runtime and
      'SpawnPlace(maker,out,at,from,ceiling,true)' in srcscan.function(runtime,'SpawnMember'),
      'group members still use shared place and generated terrain while native interiors are excluded')
check('earthStart=!live&&globalGround&&placeBase.empty()&&!ceiling&&!member;' in spawn and
      'constboolcleared=byData&&StreamWorldPropsOpenGround(x,z,x,z);' in spawn and
      'sw::SpawnOn(hit&&!byData,static_cast<double>(out[1]),sw::SurfaceY(*ground,o.y,x,z)-o.y)' in spawn and
      srcscan.order(spawn,'ReleaseSRWLockExclusive','StreamWorldPropsOpenGround','SpawnOn','SurfaceY') and
      'out[0]=static_cast<float>(x-o.x);out[1]=static_cast<float>(put.y);out[2]=static_cast<float>(z-o.z);' in spawn,
      'initial Earth player spawn clears the building before sampling the edited floor at its final position')
props = open(os.path.join(ROOT,'src','streamworld_props.cpp'),encoding='utf-8').read()
floor = re.sub(r'\s+', '',srcscan.masked(srcscan.function(props,'FloorAt')))
check('if(earthVisit||onPlace){' in floor and 'if(!StreamWorldSurfaceAt(x,z,at,base,material)||!std::isfinite(at))returnfalse;' in floor
      and 'if(MapFixedRay(lo,hi,hit)>=0.f)returnfalse;' in floor and '}elseif(!MapGroundNear(' in floor
      and 'h=static_cast<double>(at)+origin[1];' in floor,
      'geographic relocation checks live terrain and overhead clearance without falling back to a parked slab')
surface = re.sub(r'\s+', '',srcscan.masked(srcscan.function(runtime,'StreamWorldSurfaceAt')))
check('phase==Phase::kLive&&!PlacedAt(x,z)&&LiveAt(x,z)' in surface and 'if(!live||!terrain)returnfalse;' in surface and
      'sw::SurfaceY(*terrain,datum,x,z)-datum' in surface, 'the geographic floor belongs to a live quantised block')
check(re.search(r'placeData=ok \? [^\n]*\n    \}\n    ReleaseSRWLockExclusive\(&lock\);\n    WakeAllConditionVariable\(&placeRead\);', runtime),
      'the reader of the heights wakes a script waiting for them')
check('swshift::AabbOf(reinterpret_cast<const float*>(body+kBodyBox),lo,hi)' in runtime, 'the body\'s box is read as the engine packs it')
check(all(call in runtime for call in ('AppendCore(', 'PlaceNavigationPath(')), 'the core is laid and the navigation files are the place\'s')
# A probe's allocation trace (src/heap_trace.h) is in every module's imports: whatever ends a run, mid-flight too, takes it out.
m = re.search(r'void NewProbe\(\) noexcept \{([^\n]*)\}\n', runtime)
check(m and m.group(1).split() == ['StopTrace();probe=Probe{};'] and len(re.findall(r'\bprobe\s*=\s*Probe\b', runtime)) == 1, 'the probe is cleared by NewProbe alone, the trace with it')
for end in ('void ResetStreamWorld() noexcept {', 'void StreamWorldSceneOver() noexcept {', 'void ProbeStop(const char* why) noexcept {'):
    body = runtime.split(end)
    check(len(body) == 2 and re.search(r'\b(NewProbe|StopTrace)\(\);', body[1].split('\n}\n')[0]), f'{end.split("(")[0][5:]} takes the trace out')
print(f'streamworld_guard: {checks} checks')
