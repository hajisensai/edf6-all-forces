"""The voxel stages of the big world's run (tests/autopilot/bigworld_run.py --stages voxelshift,voxel,voxelroom), what they are made of:

  voxelshift   the open test ground with voxel_run.py's sample field: the player flown 6 km out, the room's origin with him, and back; ten
               houses' feet blown away and the origin moved while their blocks are in the air; out again and back (voxel_probe.cpp mode=shift)
  voxel        PLACE's own ground and buildings: one holed, one brought down, then the player far off, where the buildings are merged group by
               group (the felled one not up again there, one that nobody touched still drawn), then so far that their blocks are let go, and
               back to them (mode=world)
  voxelroom    the plugin's `probe swprops room=4`: buildings with a way out of them put up again over a soldier, a tank and an ant, who stay;
               one broken at the roof alone, out of which nobody walks, moves its soldier

A real place's origin never moves (src/streamworld.cpp DecideShift), so that is asked on the test ground, which moves the same runtime's same
state. pylib/voxel_judge.py world_shift, world has the limits; the first two stages are the autopilot's probe, handed over by voxel_probe_run.Watch.
"""
from __future__ import annotations

import math
import os
import struct
from dataclasses import dataclass

import numpy as np

import bigworld_mission
import bigworld_run as big
import mdb
import streamworld
import streamworld_props as swp
import voxel_bake as vb
import voxel_city_run as city
import voxel_judge as judge
import voxel_probe_run as probe
import voxel_recipe as vr
import voxel_run

PROBES = ('voxelshift', 'voxel')                      # the autopilot's; voxelroom is the plugin's
MODES = {'voxelshift': 'shift', 'voxel': 'world'}
INI = (*(k for k in big.INI if not k.startswith('RangePlace=')), 'RangePlace=1', 'VoxelBuildings=1', 'FrameRateCap=-1')
LONGEST = {'voxelshift': 420, 'voxel': 900, 'voxelroom': 600}      # s once the mission runs
NEAR_M, APART_M, FAR_M = 300., 25., 900.              # of the start; of each other; of all three: only merged there (streamworld_props.cpp: 500 m)
GONE_M = 3600.                                        # of the start along one axis: out of the place (voxel_probe.cpp WorldFar)
MOST_SKIRT_M, CLEAR_M = 3., 12.                       # under the base, on a slope; as free as is asked for


@dataclass(frozen=True)
class House:
    """A placed building; `low`, `high`: the box of its cells in its own frame, m."""
    id: int
    x: float
    z: float
    low: tuple[float, float, float]
    high: tuple[float, float, float]
    template: int

    @property
    def plan(self) -> tuple[float, float]:
        a, b = (self.high[k] - self.low[k] for k in (0, 2))
        return min(a, b), max(a, b)

    @property
    def height(self) -> float:
        return self.high[1] - max(self.low[1], 0.)

    def reach(self) -> float:
        return max(math.hypot(x, z) for x in (self.low[0], self.high[0]) for z in (self.low[2], self.high[2]))


@dataclass(frozen=True)
class Scene:
    houses: tuple[House, House, House]                # voxel_probe.cpp kHoled, kFelled, kApart
    start: tuple[float, float]
    far: tuple[float, float]                          # from the start
    gone: tuple[float, float]                         # from the start: out of the place


def box(recipe: bytes) -> tuple[tuple[float, float, float], tuple[float, float, float]] | None:
    """Where the cells of a recipe are, m in the building's frame, as the game makes them; None: no building comes of it."""
    grid, _ = vb.built(recipe)
    if not grid:
        return None
    head = struct.Struct('<I9iIQ3i')
    nx, ny, nz, *rest = head.unpack_from(grid)[1:10]
    cell, origin = rest[:3], rest[3:]
    cells, at, i, n = np.zeros(nx * ny * nz, np.uint8), head.size, 0, 0
    while i < len(cells):
        kind, at, n, by = grid[at], at + 2, 0, 0
        while True:
            b = grid[at]
            at += 1
            n |= (b & 0x7F) << by
            by += 7
            if b < 0x80:
                break
        cells[i:i + n] = kind
        i += n
    some = np.nonzero(cells.reshape(ny, nz, nx))
    if not len(some[0]):
        return None
    y, z, x = ((int(a.min()), int(a.max()) + 1) for a in some)
    return tuple(tuple((origin[k] + v[e] * cell[k]) / vr.UNIT for k, v in enumerate((x, y, z))) for e in (0, 1))


def choose(table: swp.Table, start: tuple[float, float]) -> Scene:
    """The three, each as free as there are any, near the start, and a place far from all of them that the ground still reaches."""
    size: dict[int, float] = {}
    for i, t in enumerate(table.templates):
        size[i] = max([math.hypot(p[0], p[2]) for p in t.hull] + [math.hypot(x, z) + r for x, z, r in t.stems] + [1.])
    around = [p for p in table.props() if math.dist((p.x, p.z), start) <= NEAR_M + 100]
    boxes: dict[int, tuple | None] = {}
    all_ = []
    for p in around:
        t = table.templates[p.template]
        if not t.recipe or p.far < 0 or not 40 <= math.dist((p.x, p.z), start) <= NEAR_M:
            continue
        if p.template not in boxes:
            boxes[p.template] = box(t.recipe)
        got = boxes[p.template]
        if got and got[0][1] >= -MOST_SKIRT_M:
            all_.append(House(p.id, p.x, p.z, *got, p.template))

    def room(h: House) -> float:
        return min((math.dist((h.x, h.z), (p.x, p.z)) - h.reach() - size[p.template] for p in around if p.id != h.id), default=1e9)

    def pick(taken: list[House], fits) -> House:  # noqa: ANN001
        some = [h for h in all_ if fits(h) and all(math.dist((h.x, h.z), (t.x, t.z)) - h.reach() - t.reach() >= APART_M for t in taken)]
        if not some:
            raise SystemExit(f'no building for no. {len(taken)} within {NEAR_M:.0f} m of the start')
        return max(some, key=lambda h: (min(room(h), CLEAR_M), -math.dist((h.x, h.z), start), -h.id))
    holed = pick([], lambda h: 10 <= h.plan[0] and h.plan[1] <= 40 and 9 <= h.height <= 45)
    felled = pick([holed], lambda h: 8 <= h.plan[0] and h.plan[1] <= 24 and 8 <= h.height <= 30)
    apart = pick([holed, felled], lambda h: 8 <= h.plan[0] and h.plan[1] <= 40 and 8 <= h.height <= 45)
    three = holed, felled, apart
    lo, hi = ([f(k) for k in range(2)] for f in (lambda k: min((p.x, p.z)[k] for p in table.props()), lambda k: max((p.x, p.z)[k] for p in table.props())))
    ways = [(start[0] + FAR_M * 1.3 * math.cos(a), start[1] + FAR_M * 1.3 * math.sin(a)) for a in np.arange(16) * math.pi / 8]
    ways = [w for w in ways if all(lo[k] <= w[k] <= hi[k] for k in range(2)) and all(math.dist(w, (h.x, h.z)) >= FAR_M for h in three)]
    if not ways:
        raise SystemExit('nowhere far from all three that is still in the place')
    away = max(ways, key=lambda w: (min(w[k] - lo[k] for k in range(2)) + min(hi[k] - w[k] for k in range(2)), w))
    k = max(range(2), key=lambda k: abs(away[k] - start[k]))             # on, the way that is
    gone = tuple(math.copysign(GONE_M, away[k] - start[k]) if n == k else 0. for n in range(2))
    return Scene(three, start, (away[0] - start[0], away[1] - start[1]), gone)


def spec(scene: Scene) -> str:
    """What voxel_probe.cpp ReadCity reads of mode=world."""
    out = ''
    for h in scene.houses:
        out += f'{h.id | voxel_run.STREAMED:x} {h.x - scene.start[0]:.3f} {h.z - scene.start[1]:.3f} {" ".join(f"{v:.3f}" for v in (*h.low, *h.high))}\n'
    return out + f'{scene.far[0]:.1f} {scene.far[1]:.1f} {scene.gone[0]:.1f} {scene.gone[1]:.1f}\n'


def model_of(table: swp.Table, house: House, archives: dict[str, str]) -> bytes:
    """The holed one's own triangles out of its pack, one of `archives` (dest -> file): what is drawn on none of them is somebody else's."""
    names = {part.names[swp.P_MDB].lower() for part in table.templates[house.template].parts}
    some = min(names).encode('utf-16-le')
    data = next((d for _, src in sorted(archives.items()) if some in (d := big.read(src) or b'').lower()), None)
    if data is None:
        raise SystemExit(f'building {house.id:x}: no pack that goes in has {min(names)}')
    found = {f.name.lower(): f.data for f in mdb.rab_read(data).files if f.name.lower() in names}
    if len(found) != len(names):
        raise SystemExit(f'building {house.id:x}: {len(found)} of its {len(names)} models are in its pack')
    tris = np.concatenate([vb.placed(vb.triangles(mdb.mdb_read(d)), (0, 0, 0), (0, 0, 0, 1)) for d in found.values()])
    return city.model_bytes(city.House(0, (house.x, 0., house.z), (0., 0., 0.), house.low, house.high, True), tris)


def plan_of(place: str, name: str) -> probe.Plan:
    """The autopilot's probe of a stage, as voxel_probe_run.py knows one."""
    start = f' mode={MODES[name]}'
    if name == 'voxelshift':
        f = voxel_run.FIELD
        start += ' keys=' + ','.join(f'{probe.prop_id(i) | voxel_run.STREAMED:x}' for i in (0, 1, len(f) - 2, len(f) - 1, len(f) - 3))
    return probe.Plan(big.folder(place, name), voxel_run.FIELD if name == 'voxelshift' else (), False, start, probe.symbols(True), big.BUILD, INI, LONGEST[name])


def sample(game: str, place: str) -> tuple[dict[str, bytes], dict[str, bytes]]:
    """(the range's ground with no grass on the field, the field's buildings)."""
    plan = plan_of(place, 'voxelshift')
    return streamworld.range_assets(game, probe.bare(plan)), probe.field_files(game, plan)


def field(place: str, items: list[str]) -> Scene:
    """The place's three chosen from what goes in, and what the probe reads of them written down."""
    at = {dest.upper(): src for src, _, dest in (i.partition('=') for i in items)}
    data = big.read(at[f'MAP/{streamworld.place_map(place)}.PROPS'.upper()])
    table = swp.read(data)
    player = bigworld_mission.spots(bigworld_mission.plans()[place])['player'][0]
    scene = choose(table, (player[0], player[2]))
    first = scene.houses[0]
    plan = plan_of(place, 'voxel')
    with open(plan.at('city.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(spec(scene))
    with open(plan.at('city_model.bin'), 'wb') as f:
        f.write(model_of(table, first, {d: s for d, s in at.items() if d.startswith('MAP/') and d.endswith('.RAB')}))
    said = (f'{what} {h.id:x} ({h.plan[0]:.0f} x {h.plan[1]:.0f} m, {h.height:.0f} m high, {math.dist((h.x, h.z), scene.start):.0f} m off)' for what, h in zip(('a hole in', 'felled', 'untouched'), scene.houses))
    print(f'{place}: ' + ', '.join(said))
    return scene


MAP = ' STREAMWORLD map '


def of_its_world(rows: list[str]) -> list[str]:
    """A stage's rows from its own mission's map on: till then the world of the stage before is there, and leaves (`VOXEL off: its world
    goes`), of which this stage says nothing: that is the stage before's (tail). What goes off later is its own."""
    return rows[next((i for i, r in enumerate(rows) if MAP in f' {r}'), 0):]


def tail(launch: list[str], end: int) -> list[str]:
    """What the runtime said of a stage's world after the stage's rows, which end there: till the next world's map, or the game's end."""
    rest = launch[end:]
    return [r for r in rest[:next((i for i, r in enumerate(rest) if MAP in f' {r}'), len(rest))] if ' VOXEL ' in f' {r}']


def verdicts(name: str, plan: dict, rows: list[str]) -> list[judge.Verdict]:
    """Of a stage: `rows` the plugin's, the autopilot's and where the photos are in what the run kept of it."""
    says = judge.world if name == 'voxel' else judge.world_shift
    return says(plan.get('pilot', []), [*plan.get('cap', []), *of_its_world(rows)], photos(plan.get('work', '')), plan.get('tail'))


def photos(folder: str) -> dict[str, np.ndarray]:
    from PIL import Image
    path = os.path.join(folder, 'city-hole.png')
    if not os.path.isfile(path):
        return {}
    with Image.open(path) as img:
        return {'city-hole': np.asarray(img.convert('RGB'))}
