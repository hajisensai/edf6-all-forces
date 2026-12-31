"""The game's own city as voxels (docs/plan-2026-12-22-voxel-buildings.md §4), one command, one launch, PASS / FAIL by itself:

  python tests/autopilot/voxel_city_run.py [--build DIR] [--map NW_KITAGUNICITY] [--dry]

As voxel_probe_run.py (queue, mount, muted, in the background, everything put back), but on a stock map with nobody else in it: a mission
made here that loads the map and, RAZED_S after its start, razes two places with the game's own MapObjectDestroy2 and MapObjectDestroy4.
What the installer makes (Mods/MAP/VOXEL_STOCK.VXST, tools/make_voxel_stock.py) goes in with the run; it is baked into build/ the first
time and again when what it is made with has changed. So does what the ground of that map is of (its DESTRUCT, tools/make_destruct_data.py):
the installed one is of the plugin that was installed, and this checkout's may read another version. Which five buildings are looked at is worked out here, from the map and that file:
one gets a hole, one is brought down by its lowest storey, one with a hole and one untouched are the script's, one has no voxels.

Of them it asks (tests/autopilot/voxel_probe.cpp mode=city, pylib/voxel_judge.py city): that the map's buildings are found by their
numbers; that the one hit stands and is met on every tick till ours is there; that what is drawn is what is met, pixel by pixel, with the
hole in it; that the other comes down, to rest and not through the ground; how long the frames were meanwhile; that the script fells
both; that the one without voxels falls as the stock's do. Fixed cameras; photos city-whole, city-hole, city-fall-before, city-fall for a
person to look at. Kept in build/voxel_city/.
Exit code: 0 when all of it passed and everything is put back, else 1.
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import json
import math
import os
import shutil
import struct
import sys
from dataclasses import asdict, dataclass

import numpy as np  # noqa: E402

import bigmap  # noqa: E402
import bigworld_run as big  # noqa: E402
import buildcache  # noqa: E402
import combined_arms_mission as ca  # noqa: E402
import gamedir  # noqa: E402
import live_place  # noqa: E402
import make_destruct_data  # noqa: E402
import make_voxel_fracture  # noqa: E402
import make_voxel_stock  # noqa: E402
import map_underlay  # noqa: E402
import modfiles  # noqa: E402
import rmpa_legacy  # noqa: E402
import rootcpk  # noqa: E402
import voxel_bake as vb  # noqa: E402
import voxel_judge as judge  # noqa: E402
import voxel_probe_run as probe  # noqa: E402
import voxel_recipe as vr  # noqa: E402
import voxel_stock as vs  # noqa: E402

MAP, LIGHT = 'NW_KITAGUNICITY', 'fine'
RAZED_S = 75                                          # the first hole is long made by then
BAKED = os.path.join(big.BUILD, 'voxel_stock_run.vxst')
INI = ('RangePlace=0', 'TerrainDestruction=1', 'StreamWorldProps=0', 'Debug=0', 'VoxelBuildings=1', 'FrameRateCap=-1')
MODEL_SLACK_M = 3.                                    # voxel_probe_logic.h kModelSlack: how far a model may reach past its matter's box
SMALL_M = 3.                                          # round the place of what is no building: a lamp, a tree, a car


@dataclass(frozen=True)
class House:
    """A building of the map; `low`, `high`: the box of its matter, in its own frame."""
    record: int
    pos: tuple[float, float, float]
    turn: tuple[float, float, float]
    low: tuple[float, float, float]
    high: tuple[float, float, float]
    whole: bool                                       # nothing drawn on it but its own matter
    voxels: bool = True

    @property
    def height(self) -> float:
        return self.high[1] - self.low[1]

    @property
    def plan(self) -> tuple[float, float]:
        """Its shorter and its longer side."""
        a, b = (self.high[k] - self.low[k] for k in (0, 2))
        return min(a, b), max(a, b)

    def centre(self) -> tuple[float, float, float]:
        mid = [(a + b) / 2 for a, b in zip(self.low, self.high)]
        return tuple(float(v) + p for v, p in zip(map_underlay._rotation(self.turn) @ mid, self.pos))

    def off(self, p: tuple[float, float, float]) -> float:
        """How far its box is from a place, level."""
        q = map_underlay._rotation(self.turn).T @ [a - b for a, b in zip(p, self.pos)]
        return math.hypot(*(max(self.low[k] - q[k], q[k] - self.high[k], 0.) for k in (0, 2)))

    def reach(self) -> float:
        return math.hypot(*self.plan) / 2


@dataclass(frozen=True)
class Rail:
    """Bars of a building's in a line, a floor behind them and nothing before them, in the map's frame, m."""
    record: int
    stand: tuple[float, float, float]                 # on the floor, a metre behind the middle of it
    out: tuple[float, float]                          # level, across it: x, z
    top: tuple[float, float, float]                   # of what one's hand lies on
    beside: tuple[float, float, float]                # on the building, where a blast does not reach it
    bars: tuple[tuple[float, float, float], ...]
    gaps: tuple[tuple[float, float, float], ...]


@dataclass(frozen=True)
class Field:
    houses: tuple[House, ...]                         # voxel_probe.cpp CityWhich
    start: tuple[float, float, float]
    map: str = MAP


def houses(game: str, name: str, stock: vs.Reader) -> tuple[list[House], list[tuple[float, float]]]:
    """The map's buildings, and where all else of it stands."""
    archive = next(a for a, stem in vs.stock_maps(game) if stem.upper() == name.upper())
    m = bigmap.Marc.parse(rootcpk.Game(game, archive).read('MAP', name + '.MAC'))
    mb = bigmap.MapB(m.get('map.mapb'))
    rows = {r: p for r, p, _ in stock.maps[name.upper()]}
    out, small = [], []
    for i in range(mb.rec_n):
        v = struct.unpack_from('<6f', mb.record(i), 4)
        k = mb.def_index(i)
        if mb.def_type(k) not in vs.TYPES or not mb.def_name(k).lower().endswith('.mosb'):
            small.append((v[0], v[2]))
            continue
        grid, _, rest, *box = stock.placements[rows[i]] if i in rows else (vs.NONE, 0, 0, *[0] * 6)
        some = grid != vs.NONE
        low, high = ([c / 256 for c in box[k:k + 3]] for k in (0, 3)) if some else ((-8., 0., -8.), (8., 8., 8.))
        out.append(House(i, v[:3], v[3:], tuple(low), tuple(high), some and not any(all(a <= b for a, b in zip(v[1:4], v[4:])) for v in struct.iter_unpack('<I6i', stock.blob(rest))), some))
    return out, small


def choose(all_: list[House], small: list[tuple[float, float]], name: str = MAP) -> Field:
    """The five, each as free as there are any, all in a part of the town, and a free place for the player, of whom nothing is asked."""
    at = {h.record: h.centre() for h in all_}

    def apart(h: House, other: House) -> float:
        return math.dist(at[h.record][::2], at[other.record][::2]) - h.reach() - other.reach()

    def room(h: House) -> float:
        return min((apart(h, o) for o in all_ if o is not h), default=1e9)

    def alone(h: House) -> bool:
        """Whether the script's ball round it meets no other."""
        ball, r = razed(h)
        return all(o is h or o.off(ball) > r + .5 for o in all_)

    def pick(near: tuple[float, float] | None, taken: list[House], fits) -> House:  # noqa: ANN001
        some = [h for h in all_ if h.voxels and fits(h) and all(apart(h, t) >= 25 for t in taken) and (near is None or math.dist(at[h.record][::2], near) <= 300)]
        if not some:
            raise SystemExit(f'{name}: no building for no. {len(taken)}')
        return max(some, key=lambda h: (min(room(h), 12.), -math.dist(at[h.record][::2], near) if near else 0, -h.record))

    def big_one(h: House) -> bool:
        return 14 <= h.plan[0] and h.plan[1] <= 40 and 12 <= h.height <= 45
    first = pick(None, [], lambda h: h.whole and big_one(h))    # its picture is held against the rays: no sign of the stock's in it
    near = at[first.record][::2]
    felled = pick(near, [first], lambda h: 9 <= h.plan[0] and h.plan[1] <= 24 and 10 <= h.height <= 30)
    broken = pick(near, [first, felled], lambda h: big_one(h) and alone(h))
    whole = pick(near, [first, felled, broken], lambda h: 8 <= h.plan[0] and h.plan[1] <= 30 and 6 <= h.height <= 40 and alone(h))
    bare = min((h for h in all_ if not h.voxels), key=lambda h: math.dist(at[h.record][::2], near), default=None)
    if bare is None:
        raise SystemExit(f'{name}: every building of it has voxels')
    five = (first, felled, broken, whole, bare)
    for k in range(4000):                             # outwards from the first, in a sunflower's turns
        r, a = 45 + 2.5 * math.sqrt(k), 2.399963 * k
        x, z = near[0] + r * math.cos(a), near[1] + r * math.sin(a)
        if all(math.dist((x, z), at[h.record][::2]) >= h.reach() + (35 if h in five else 4) for h in all_) and all(math.dist((x, z), s) >= SMALL_M for s in small):
            return Field(five, (x, at[first.record][1], z), name)
    raise SystemExit(f'{name}: nowhere for the player')


BAR_M, BAR_TALL_M, BAR_APART_M = .1, .5, (.08, .4)    # how thick at most, how high at least, how far one from the next: nobody fits between two
BLAST_M = 11., 25.                                    # voxel_probe.cpp kBlow and a little


def bars_of(drawn: np.ndarray) -> np.ndarray:
    """What of a model, triangles [n, 3, 3], m, are upright bars, [k, 6]: triangles no wider than one, those of each bar together."""
    low, high = drawn.min(1), drawn.max(1)
    size = high - low
    cells: dict[tuple[int, int], list[list[np.ndarray]]] = {}
    out: list[list[np.ndarray]] = []
    for i in np.flatnonzero((size[:, 0] < BAR_M) & (size[:, 2] < BAR_M) & (size[:, 1] >= BAR_TALL_M)):
        x, z = (int(v // BAR_M) for v in ((low[i] + high[i]) / 2)[[0, 2]])
        of = next((b for a in (-1, 0, 1) for c in (-1, 0, 1) for b in cells.get((x + a, z + c), ())
                   if (np.maximum(b[1], high[i]) - np.minimum(b[0], low[i]))[[0, 2]].max() < BAR_M and b[0][1] < high[i, 1] and b[1][1] > low[i, 1]), None)
        if of is None:
            out.append([low[i], high[i]])
            cells.setdefault((x, z), []).append(out[-1])
        else:
            of[0], of[1] = np.minimum(of[0], low[i]), np.maximum(of[1], high[i])
    return np.array([np.concatenate(b) for b in out]).reshape(-1, 6)


def rail_of(boxes: np.ndarray, drawn: np.ndarray):  # noqa: ANN201
    """The longest rail of a building as it is drawn (`drawn`, its model's triangles [n, 3, 3]): one that is seen and that nothing stops at has to
    be found too. `boxes`: its matter, [n, 6], low and high x y z, for the floor behind and what is in the way; all m, in its own frame. Where one
    stands, the way out, its top, a place beside it, its bars, its gaps; or None."""
    bar = bars_of(drawn)
    thin = range(len(bar))
    seen = np.concatenate([drawn.min(1), drawn.max(1)], 1)
    all_ = np.concatenate([bar, seen, boxes])
    low, high = all_[:, :3], all_[:, 3:]
    size = high - low
    mid = (low + high) / 2
    matter = len(bar) + len(seen)

    def met(p, half: float, bottom: float, top: float, of: slice = slice(matter, None)) -> np.ndarray:  # noqa: ANN001
        """What of its matter is in an upright box round a place."""
        a, b = low[of], high[of]
        return (of.start or 0) + np.flatnonzero((a[:, 0] < p[0] + half) & (b[:, 0] > p[0] - half) & (a[:, 2] < p[2] + half) & (b[:, 2] > p[2] - half) & (a[:, 1] < top) & (b[:, 1] > bottom))
    lines: dict = {}
    for i in thin:
        for a in (0, 2):
            lines.setdefault((a, round(mid[i, a] * 16), round(low[i, 1] * 8)), []).append(i)
    runs = []
    for (a, *_), of in lines.items():
        of = sorted(of, key=lambda i: mid[i, 2 - a])
        run = [of[0]]
        for i in [*of[1:], None]:
            apart = mid[i, 2 - a] - mid[run[-1], 2 - a] if i is not None else 1e9
            if apart < BAR_APART_M[0]:
                continue
            if apart <= BAR_APART_M[1]:
                run.append(i)
                continue
            if len(run) >= 5:
                runs.append((a, run))
            run = [i]
    for a, run in sorted(runs, key=lambda r: (-len(r[1]), low[r[1][0], 1], r[1][0])):
        c = run[len(run) // 2]
        at, foot = mid[c].copy(), low[c, 1]
        for side in (1., -1.):
            out = np.zeros(3)
            out[a] = side
            stand = at - out
            floor = [high[i, 1] for i in met(stand, .01, foot - .5, foot + .2) if high[i, 1] <= foot + .2]
            if not floor:
                continue
            y = max(floor)
            if any(len(met(at - out * d, .35, y + .15, y + 2.)) for d in (1., .7, .5)) or any(len(met(at + out * d, .35, foot - 1, y + 2.5)) for d in (.5, 1., 1.5)):
                continue
            top = high[c, 1]
            for i in sorted(met(at, BAR_M / 2, high[c, 1] - .05, high[c, 1] + .5, slice(0, matter)), key=lambda i: low[i, 1]):
                if low[i, 1] <= top + .06:
                    top = max(top, high[i, 1])
            if len(met(at, .35, top + .02, top + 2.)):
                continue
            off = np.linalg.norm(mid - at, axis=1)
            near = np.flatnonzero((off >= BLAST_M[0]) & (off <= BLAST_M[1]) & (size.max(1) >= .4) & (mid[:, 1] > 1.) & (np.arange(len(mid)) >= matter))
            if not len(near):
                continue
            here = mid[run]
            here[:, 1] = foot + (high[c, 1] - foot) * .4
            between = [(p + q) / 2 for p, q in zip(here, here[1:])]
            return (*(tuple(map(float, v)) for v in ((stand[0], y, stand[2]), out, (at[0], top, at[2]), mid[near[np.argmin(off[near])]])), here, np.array(between))
    return None


def matter(placement: int) -> np.ndarray:
    """What a building's collision is made of, [n, 6] m; of a leaning piece the box round it."""
    data, forms, why = vs.made(BAKED, placement)
    if not data:
        raise SystemExit(f'placement {placement}: {why}')
    boxes, slabs = vb.solids_of(data, forms)
    corners = slabs[:, -24:].reshape(-1, 8, 3)
    return np.concatenate([boxes[:, 1:], np.concatenate([corners.min(1), corners.max(1)], 1)]) / vr.UNIT


def rail(all_: list[House], field: Field, rows: dict[int, int], grids: dict[int, int], drawn_of, matter_of=matter) -> Rail | None:  # noqa: ANN001
    """The nearest to the five that has one and is none of them. `rows`: the placements by record; `grids`: what they are made of; `drawn_of`: a
    record's own triangles, [n, 3, 3] m."""
    known: dict = {}
    some = [h for h in all_ if h.voxels and h.record in rows and all(math.dist(h.centre()[::2], o.centre()[::2]) - h.reach() - o.reach() >= 25 for o in field.houses)]
    for h in sorted(some, key=lambda h: (math.dist(h.centre()[::2], field.start[::2]), h.record)):
        key = grids[rows[h.record]]
        if key not in known:
            known[key] = rail_of(matter_of(rows[h.record]), drawn_of(h.record))
        if known[key] is None:
            continue
        stand, out, top, beside, bars, gaps = known[key]
        turn = map_underlay._rotation(h.turn)
        at = [tuple(float(v) + p for v, p in zip(turn @ q, h.pos)) for q in (stand, top, beside, *bars, *gaps)]
        way = turn @ out
        n = len(bars)
        return Rail(h.record, at[0], (float(way[0]), float(way[2])), at[1], at[2], tuple(at[3:3 + n]), tuple(at[3 + n:]))
    return None


def razed(h: House) -> tuple[tuple[float, float, float], float]:
    """A ball that its walls are in, and no other's."""
    return h.centre(), h.plan[0] / 2 + .5


def mission(field: Field) -> dict[str, bytes]:
    tree, _ = rmpa_legacy.decode6(ca.mission_rmpa({'player': (field.start, field.houses[0].centre())}, (), ()))
    items = []
    for i, k in enumerate((2, 3)):
        (x, y, z), r = razed(field.houses[k])
        items.append({'typelen': 6, 'type': 'Sphere', 'namelen': 5, 'name': f'raze{i}', 'id': 9000 + i, 'props': {'items': [rmpa_legacy.USAGE]},
                      'data': [{'v0': ca._vec((x, y, z)), 'v1': ca._vec((0, 0, 0)), 'v2': ca._vec((0, 0, 0)), 'f30': struct.pack('>f', r), 'f34': bytes(4)}]})
    tree['shapes'] = {'list': [{'i0': -1, 'namelen': 0, 'name': '', 'items': [{'i0': 0, 'namelen': 0, 'name': '', 'items': items}]}]}
    script = ca.lab_files()[ca.LAB_SCRIPT].decode('utf-8')
    for old, new in (('app:/Map/AF_STREAM_RANGE.mac', f'app:/Map/{field.map}.mac'), ('(map, "cloudy", -1)', f'(map, "{LIGHT}", -1)'), ('(map, "cloudy")', f'(map, "{LIGHT}")'),
                     ('    while (true)', f'    Wait({RAZED_S}.0);\n    MapObjectDestroy2("raze0");\n    MapObjectDestroy4("raze1", 0);\n    while (true)')):
        if script.count(old) != 1:
            raise SystemExit(f'the Unit Lab\'s script has not one {old!r}')
        script = script.replace(old, new)
    return {'MISSION.AC': script.encode('utf-8'), 'MISSION.RMPA': rmpa_legacy.encode6(tree)}


def spec(field: Field, bars: Rail | None = None) -> str:
    """What voxel_probe.cpp ReadCity reads."""
    line = 'rail -1\n' if bars is None else f'rail {bars.record} {len(bars.bars)} {len(bars.gaps)} ' + ' '.join(
        f'{v:.3f}' for p in (bars.stand, bars.out, bars.top, bars.beside, *bars.bars, *bars.gaps) for v in p) + '\n'
    return ''.join(f'{h.record} {h.pos[0] - field.start[0]:.3f} {h.pos[2] - field.start[2]:.3f} {" ".join(f"{v:.3f}" for v in (*h.low, *h.high))}\n' for h in field.houses) + line


def model_bytes(house: House, tris: np.ndarray) -> bytes:
    """voxel_probe.cpp ReadCity: `tris`, as voxel_bake.placed gives them, 9 float32 each, m. Never of another building or another unit: held to
    the box the probe is told (city, 2026-12-24: 1/256 m given for m, and the probe did not come back from sorting them into cubes of 1 m)."""
    if not len(tris):
        raise SystemExit(f'no. {house.record} has no model')
    m = (tris / vr.UNIT).astype('<f4')
    low, high = m.reshape(-1, 3).min(0), m.reshape(-1, 3).max(0)
    if np.abs(low - house.low).max() > MODEL_SLACK_M or np.abs(high - house.high).max() > MODEL_SLACK_M:
        raise SystemExit(f'no. {house.record}: its model is from {low.round(2)} to {high.round(2)}, its matter from {house.low} to {house.high}')
    return m.tobytes()


def models_of(game: str, name: str):  # noqa: ANN201
    """By a building's record its own triangles in its frame, as voxel_bake.placed gives them: what is drawn on none of them is somebody else's."""
    archive = next(a for a, stem in vs.stock_maps(game) if stem.upper() == name.upper())
    placed, models = vs.placed_in(game, archive, name)
    parts = {p.record: p.parts for p in placed}
    return lambda record: np.concatenate([vb.placed(models[n], pos, q) for n, pos, q in parts[record]])


def baked(game: str) -> str:
    """The installer's file, made with this checkout."""
    stamp, note = buildcache.recipes()[make_voxel_stock.OWNER], BAKED + '.of'
    if not os.path.isfile(BAKED) or (big.read(note) or b'').decode() != stamp:
        print('baking the stock\'s cities (some minutes) ...', flush=True)
        make_voxel_stock.bake(game, BAKED)
        with open(note, 'w', encoding='utf-8') as f:
            f.write(stamp)
    return BAKED


def ground(game: str, name: str) -> dict[str, bytes]:
    """What the installer makes of the map's ground, made with this checkout and read back. Of the map's own files as they are installed: the
    ground of a city that has a terrain put under it is not in the game's own (map_underlay), and nothing of that can be dug."""
    data, _ = make_destruct_data.job(game, name, modfiles.profile(game))
    if not make_destruct_data.unpack(data)['pieces']:
        raise SystemExit(f'{name}: no ground of it can be dug: is all of it installed?')
    return {f'MAP/{name}.DESTRUCT': data}


def prepare(game: str, plan: probe.Plan, name: str) -> list[str]:
    """SRC=DEST of all that goes in."""
    stock = baked(game)
    shutil.rmtree(plan.work, ignore_errors=True)
    os.makedirs(plan.work)
    read = vs.Reader(stock)
    all_, small = houses(game, name, read)
    field = choose(all_, small, name)
    model = models_of(game, name)
    bars = rail(all_, field, {r: p for r, p, _ in read.maps[name.upper()]}, {i: p[0] for i, p in enumerate(read.placements)}, lambda r: model(r).reshape(-1, 3, 3) / vr.UNIT)
    if bars is None:
        raise SystemExit(f'{name}: no building with a rail')
    with open(plan.at('city.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(spec(field, bars))
    with open(plan.at('city_model.bin'), 'wb') as f:
        f.write(model_bytes(field.houses[0], model(field.houses[0].record)))
    print(f'{name}: ' + ', '.join(f'{what} no. {h.record}' for what, h in zip(('a hole in', 'felled', 'razed with a hole', 'razed whole', 'no voxels'), field.houses)) + f', a rail no. {bars.record}, {len(bars.bars)} bars at {bars.top}')
    files = {**make_voxel_fracture.build(game), **ground(game, name), **{f'MISSION/{big.ROWS[0]}/{n}': d for n, d in mission(field).items()}}
    items = [f'{src}=Plugins/{os.path.basename(src)}' for src in probe.plugin_files(plan)[:-1]]
    return items + [f'{stock}={make_voxel_stock.FILE}'] + big.written(plan.at('put'), files)


def main(argv: list[str]) -> int:
    if any(a in ('-h', '--help') for a in argv):
        print(__doc__)
        return 0
    rest, name = list(argv), MAP
    if '--map' in rest:
        k = rest.index('--map')
        name = rest[k + 1].upper()
        del rest[k:k + 2]
    if '--items' in rest:
        raise SystemExit('the city\'s run is one whole')
    o = probe.options(rest, __doc__)
    game = gamedir.find_or_dev()
    plan = probe.Plan(os.path.join(big.BUILD, 'voxel_city'), (), False, ' mode=city', probe.symbols(True), o['build'], INI, 900)
    bad = probe.build_problems(plan)
    if bad:
        print('\n'.join(['the build is not whole (build.cmd, cmake --build build --target EDF6Autopilot, or --build DIR):', *bad]))
        return 1
    items = prepare(game, plan, name)
    if o['dry']:
        return 0
    if probe.running():
        return 1
    ended = probe.go(game, plan, items, 'voxel_city_run.py ' + ' '.join(argv))
    verdicts = judge.city(ended.rows, probe.lines_of(plan.at('plugin.log')), plan.photos)
    with open(plan.at('verdict.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump([asdict(v) for v in verdicts], f, ensure_ascii=False, indent=1)
    print('\n'.join(v.line() for v in verdicts))
    code, last = judge.conclude(verdicts, False, ended.broke, ended.left)
    print(last)
    return code


if __name__ == '__main__':
    sys.exit(live_place.run(lambda: main(sys.argv[1:]), __file__))
