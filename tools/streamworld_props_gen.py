"""The test range's site props (docs/notes/streamworld-props.md §2): a deterministic scatter of stock city buildings round the
test range's streamed ground, as the props table (pylib/streamworld_props.py) and the extra map packs (tools/map_pack.py)
holding what the buildings are made of. The stand-in for the real-data generator (OSM / PLATEAU): that one writes the
same two things.

  templates  TEMPLATES: ten NW_KITAGUNICITY .mosb records (each a whole building: its def, SGO, map.mapo entry and
             parts), one of a kind, no linked records, 4..35 parts;
  packs      the templates grouped so that the ones sharing a model (the `_gr` grounds are shared: yy_bd3020_gr01 ...)
             fall in one pack, the groups dealt into PACKS districts (EDF6SWP_TR_0..), each district one pack cut from
             the donor (map_pack.cut): every name a template's Preload asks for (streamworld_props.resources) is answered
             by exactly its district's pack index;
  props      cells of CELL m over AREA (the test range's runway and spawn kept clear: their level areas and a margin),
             shuffled with SEED, the first COUNT taken; each cell's district is its sector round the area's centre, its
             template one of that district's; a jitter of JITTER m and a yaw; dy 0 (on the base ground); ids 1..COUNT in
             cell order.
  far groups the props (all but every FAR_LONE-th id: those stand near only) grouped by cells of a third of a block
             (FAR_CELL m: a cell never straddles two blocks), one far group a cell at its members' centroid (dy 0, yaw
             0); each district one far template `far_<d>` (docs/notes/streamworld-props.md §8.1): its first template's root
             part with only its model named (the LOD1 when it has one), no entry names, no hull, no collision; a group's
             template its first member's district's. The stand-in for the real merged street-block model: it runs the
             tiers' chain (lease, build, attach, hand over) on names the district's pack already answers.
  hulls      each template's AI obstacle (docs/notes/streamworld-props.md §5): an upright box round the readable extents of its
             `_gr` and its parts' models (a part's model at its offset, the root part's at the origin), from the base to
             the highest top (at least STOREY over the highest part's offset); no readable model: no hull (the
             template blocks no path).

  build(game, count=COUNT, seed=SEED) -> {'AF_STREAM_RANGE.PROPS': bytes, '<pack>.MAC' / .RAB / .MAD / .IDX: bytes}
  python tools/streamworld_props_gen.py build --out DIR [--count N] [--seed S]
  python tools/streamworld_props_gen.py install / remove [--game DIR]   (live tests only: game files never go into
                                                                        the repository)
  python tools/streamworld_props_gen.py check                          (build in memory, verify, print a summary)
"""
from __future__ import annotations

import argparse
import math
import os
import random
import sys

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import bigmap  # noqa: E402
import edf41_maps  # noqa: E402
import gamedir  # noqa: E402
import map_pack  # noqa: E402
import map_pack_index  # noqa: E402
import mdb  # noqa: E402
import streamworld_props as swp  # noqa: E402

MAP = 'AF_STREAM_RANGE'   # pylib/streamworld.py RANGE_MAP
PROPS_FILE = f'{MAP}.PROPS'
DONOR = 'NW_KITAGUNICITY'
# (record, def name it must be, template name): checked, so a different stock map refuses rather than placing the wrong
# building.
TEMPLATES = (
    (5, 'com_ym_bd7040.mosb', 'kg_bd7040'),
    (43, 'dan_nw_bd1010_1f.mosb', 'kg_bd1010_1f'),
    (46, 'nw_map_bd1515kado_01.mosb', 'kg_bd1515kado'),
    (95, 'nw_map_bd1010_01.mosb', 'kg_bd1010'),
    (228, 'nw_map_bd1020_01.mosb', 'kg_bd1020'),
    (365, 'nw_map_bd2020_02.mosb', 'kg_bd2020'),
    (568, 'ym_map_bd3020_02.mosb', 'kg_bd3020'),
    (577, 'sk_map_bd3030_02.mosb', 'kg_bd3030'),
    (811, 'nw_map_bd4030_01.mosb', 'kg_bd4030'),
    (961, 'ktg_nw_olddanti5011.mosb', 'kg_olddanti'),
)
PACKS = 3
PACK_PREFIX = 'EDF6SWP_TR_'
COUNT = 360
SEED = 20261214
CELL = 120.0
STOREY = 3.5
JITTER = 20.0
AREA = (-2048.0, -2648.0, 2048.0, 1448.0)       # x0, z0, x1, z1 (world m): 4 x 4 km round the runway and spawn
# The test range's level areas (src/streamworld_logic.h kLevelAreas) grown by their feather and a margin.
FAR_CELL = swp.BLOCK / 3
FAR_LONE = 4
CLEAR = ((-440.0 - 300, -1400.0 - 300, 440.0 + 300, -1160.0 + 300), (-1060.0 - 290, -720.0 - 290, 405.0 + 290, 615.0 + 290))


def _stems(t: swp.Template) -> list[str]:
    """The donor models (map_pack.cut stems) a template's names come from: each `.mdb` it asks for without the extension,
    less `<stem>_hk` when `<stem>` is there (the cut takes a model's _hk MDB and bodies with it). A `_gr` / LOD stem
    stays its own: the RAB cut matches by prefix (no harm twice), the MAD cut needs its bodies by name."""
    names = sorted({map_pack_index.fold(n[:-4]) for n in swp.resources(t)['mb'] if n.lower().endswith('.mdb')})
    return [s for s in names if not (s.endswith('_hk') and s[:-3] in names)]


def _collided(t: swp.Template) -> set[str]:
    """The stems of _stems(t) whose bodies the template's collision keys name (a key is a body name up to its first '.'
    and '.hkt'; `<stem>_hk` pieces count for `<stem>`); the rest are models that need none (map_pack.cut `bodiless`:
    an LOD, a lamp, a number plate)."""
    keys = {map_pack_index.fold(k[:-4]) for k in swp.resources(t)['hkt'] if k.lower().endswith('.hkt')}
    return {s for s in _stems(t) if s in keys or s + '_hk' in keys}


def templates(game: str) -> list[swp.Template]:
    marc = bigmap.Marc.parse(edf41_maps.Archives(game).read(f'{DONOR}.MAC'))
    out = []
    for record, def_name, name in TEMPLATES:
        t = swp.template_of(marc, record, name)
        if t.def_name != def_name:
            raise ValueError(f'{DONOR} record {record} is {t.def_name}, not {def_name}: not the stock map this expects')
        out.append(t)
    return out


def _box(x0: float, x1: float, top: float, z0: float, z1: float) -> tuple[tuple[float, float, float], ...]:
    c = swp.MOST_HULL_COORD
    x0, x1, z0, z1 = (max(-c, min(c, v)) for v in (x0, x1, z0, z1))
    top = max(0.0, min(c, top))
    return tuple((x, y, z) for y in (0.0, top) for x, z in ((x0, z0), (x1, z0), (x1, z1), (x0, z1)))


def _turned(e, q):  # noqa: ANN001, ANN202
    """The extent of a box turned by the quaternion (x, y, z, w) about the origin."""
    if e is None or q is None:
        return e
    x, y, z, w = q
    rows = ((1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)),
            (2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)),
            (2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)))
    return tuple(tuple(sum(side(m * a, m * b) for m, (a, b) in zip(r, e)) for side in (min, max)) for r in rows)


def hull(t: swp.Template, extent) -> tuple[tuple[float, float, float], ...]:  # noqa: ANN001
    """The template's hull: `extent(name)` -> ((x0, x1), (y0, y1), (z0, z1)) of a model, or None (not readable)."""
    boxes = []
    if t.entry_names[0]:
        boxes.append((extent(t.entry_names[0]), (0.0, 0.0, 0.0)))
    for p in t.parts:
        if p.names[swp.P_MDB]:
            boxes.append((_turned(extent(p.names[swp.P_MDB]), p.rot), p.v3 or (0.0, 0.0, 0.0)))
    boxes = [(e, o) for e, o in boxes if e is not None]
    if not boxes:
        return ()
    # A storey whose model is not readable still stands at its offset: the top at least STOREY over the highest part.
    top = max([e[1][1] + o[1] for e, o in boxes] + [p.v3[1] + STOREY for p in t.parts[1:] if p.v3])
    return _box(min(e[0][0] + o[0] for e, o in boxes), max(e[0][1] + o[0] for e, o in boxes), top,
                min(e[2][0] + o[2] for e, o in boxes), max(e[2][1] + o[2] for e, o in boxes))


def _extents(rab: bytes):  # noqa: ANN202
    """extent(name) over a cut RAB's models (case-folded names): the vertices' box, None when a model has no readable
    vertex (some stock models keep theirs where pylib/mdb does not read)."""
    models = {map_pack_index.fold(f.name): f for f in mdb.rab_read(rab).files if f.name.lower().endswith('.mdb')}
    memo: dict[str, object] = {}

    def extent(name: str):  # noqa: ANN202
        key = map_pack_index.fold(name)
        if key not in memo:
            f, box = models.get(key), None
            if f is not None:
                lo, hi = [math.inf] * 3, [-math.inf] * 3
                for ob in mdb.mdb_read(f.data).objects:
                    for me in ob.meshes:
                        for v in mdb.read_elem(me, 'position') or ():
                            for a in range(3):
                                lo[a], hi[a] = min(lo[a], v[a]), max(hi[a], v[a])
                if lo[0] <= hi[0] and all(math.isfinite(c) for c in lo + hi):
                    box = tuple((lo[a], hi[a]) for a in range(3))
            memo[key] = box
        return memo[key]
    return extent


def districts(ts: list[swp.Template], n: int = PACKS) -> list[list[int]]:
    """The templates (indexes) of each district: the ones sharing a donor model together (union by stem), the groups
    dealt largest first to the district with the fewest parts so far."""
    parent = list(range(len(ts)))

    def root(i: int) -> int:
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i
    owner: dict[str, int] = {}
    for i, t in enumerate(ts):
        for s in _stems(t):
            if s in owner:
                parent[root(i)] = root(owner[s])
            else:
                owner[s] = i
    groups: dict[int, list[int]] = {}
    for i in range(len(ts)):
        groups.setdefault(root(i), []).append(i)
    order = sorted(groups.values(), key=lambda g: (-sum(len(ts[i].parts) for i in g), g[0]))
    if len(order) < n:
        raise ValueError(f'{len(order)} template groups for {n} districts')
    out: list[list[int]] = [[] for _ in range(n)]
    weight = [0] * n
    for g in order:
        k = min(range(n), key=lambda d: (weight[d], d))
        out[k] += g
        weight[k] += sum(len(ts[i].parts) for i in g)
    return [sorted(d) for d in out]


def _clear(x: float, z: float) -> bool:
    return not any(x0 <= x <= x1 and z0 <= z <= z1 for x0, z0, x1, z1 in CLEAR)


def scatter(ds: list[list[int]], count: int = COUNT, seed: int = SEED) -> list[swp.Prop]:
    rng = random.Random(seed)
    x0, z0, x1, z1 = AREA
    cx, cz = (x0 + x1) / 2, (z0 + z1) / 2
    cells = []
    for i in range(int((x1 - x0) // CELL)):
        for k in range(int((z1 - z0) // CELL)):
            x, z = x0 + (i + 0.5) * CELL, z0 + (k + 0.5) * CELL
            if _clear(x, z):
                cells.append((x, z))
    rng.shuffle(cells)
    if count > len(cells):
        raise ValueError(f'{count} props for {len(cells)} cells')
    props = []
    for n, (x, z) in enumerate(cells[:count]):
        sector = int(((math.atan2(z - cz, x - cx) + math.pi) / (2 * math.pi)) * len(ds)) % len(ds)
        tpl = rng.choice(ds[sector])
        px = round(x + rng.uniform(-JITTER, JITTER), 3)
        pz = round(z + rng.uniform(-JITTER, JITTER), 3)
        yaw = round(rng.uniform(-math.pi, math.pi) * 0.999, 4)
        props.append(swp.Prop(id=n + 1, x=px, dy=0.0, z=pz, yaw=yaw, template=tpl))
    return props


def far_template(t: swp.Template, d: int) -> swp.Template:
    """District d's far template from its first template t: the root part with only its model (the LOD1 if any)."""
    root = t.parts[0]
    names = [''] * 6
    names[swp.P_MDB] = root.names[swp.P_LOD1] or root.names[swp.P_MDB]
    part = swp.Part(**{**root.__dict__, 'names': tuple(names)})
    return swp.Template(**{**t.__dict__, 'name': f'far_{d}', 'entry_names': ('', '', ''), 'hull': (), 'parts': (part,)})


def _cell(v: float) -> tuple[int, int]:
    """The block and the third of it a coordinate is in (by the block first: a cell is in one block)."""
    b = math.floor(v / swp.BLOCK)
    return b, min(2, math.floor((v - b * swp.BLOCK) / FAR_CELL))


def far_groups(ds: list[list[int]], props: list[swp.Prop], far_of: list[int]) -> tuple[list[swp.Prop], list[swp.Far]]:
    """The props with their far group set and the groups: a group per FAR_CELL cell of the props not lone, the template
    `far_of[district]` of its first member."""
    district = {i: d for d, members in enumerate(ds) for i in members}
    cells: dict[tuple, list[int]] = {}
    for i, p in enumerate(props):
        if p.id % FAR_LONE:
            cells.setdefault(tuple(_cell(v) for v in (p.x, p.z)), []).append(i)
    out = list(props)
    fars = []
    for _, members in sorted(cells.items()):
        k = len(fars)
        n = len(members)
        fars.append(swp.Far(x=round(sum(props[i].x for i in members) / n, 3), dy=0.0,
                            z=round(sum(props[i].z for i in members) / n, 3), yaw=0.0,
                            template=far_of[district[props[members[0]].template]]))
        for i in members:
            out[i] = swp.Prop(**{**props[i].__dict__, 'far': k})
    return out, fars


def build(game: str, count: int = COUNT, seed: int = SEED) -> dict[str, bytes]:
    ts = templates(game)
    ds = districts(ts)
    files: dict[str, bytes] = {}
    for d, members in enumerate(ds):
        stems = sorted({s for i in members for s in _stems(ts[i])})
        collided = {s for i in members for s in _collided(ts[i])}
        cut = map_pack.cut(game, DONOR, stems, f'{PACK_PREFIX}{d}', bodiless=frozenset(set(stems) - collided))
        extent = _extents(cut[f'{PACK_PREFIX}{d}.RAB'])
        for i in members:
            ts[i] = swp.Template(**{**ts[i].__dict__, 'hull': hull(ts[i], extent)})
        files.update(cut)
    far_of = []
    for d, members in enumerate(ds):
        far_of.append(len(ts))
        ts.append(far_template(ts[members[0]], d))
    props, fars = far_groups(ds, scatter(ds, count, seed), far_of)
    files[PROPS_FILE] = swp.write(ts, props, fars)
    return files


def verify(files: dict[str, bytes]) -> list[str]:
    """What is wrong with a build (empty: nothing): the table's problems, and any name a template asks for that its
    district's pack index does not answer, or that another pack answers too."""
    bad = list(swp.problems(files[PROPS_FILE]))
    if bad:
        return bad
    table = swp.read(files[PROPS_FILE])
    index = {fn[:-4]: set(map_pack_index.read(data)) for fn, data in files.items() if fn.endswith('.IDX')}
    folded = {p: {(k, map_pack_index.fold(n)) for k, n in have} for p, have in index.items()}
    for t in table.templates:
        res = swp.resources(t)
        want = {('mb', map_pack_index.fold(n)) for n in res['mb']} | {('hkt', map_pack_index.fold(n)) for n in res['hkt']}
        packs = [p for p, have in sorted(folded.items()) if want <= have]
        if len(packs) != 1:
            missing = sorted(min((want - have for have in folded.values()), key=len))
            bad.append(f'template {t.name}: answered by {packs or "no pack"}' + (f' (short of {missing[:4]})' if not packs else ''))
    return bad


def summary(files: dict[str, bytes]) -> list[str]:
    table = swp.read(files[PROPS_FILE])
    sizes = sorted((fn, len(b)) for fn, b in files.items())
    lines = [f'{PROPS_FILE}: {len(table.templates)} templates, {len(table.buckets)} blocks, '
             f'{sum(len(v) for v in table.buckets.values())} props, {len(table.fars)} far groups, {len(files[PROPS_FILE])} bytes']
    lines += [f'  template {t.name}: hull ' + (f'x {t.hull[0][0]:.1f}..{t.hull[2][0]:.1f} z {t.hull[0][2]:.1f}..'
              f'{t.hull[2][2]:.1f} top {t.hull[4][1]:.1f}' if t.hull else 'none') for t in table.templates]
    lines += [f'  block {k}: {len(v)} props, {sum(1 for p in v if p.far != -1)} in far groups' for k, v in sorted(table.buckets.items())]
    lines += [f'{fn}: {n} bytes' for fn, n in sizes if fn != PROPS_FILE]
    return lines


def file_names() -> list[str]:
    return [PROPS_FILE] + [f'{PACK_PREFIX}{d}.{e}' for d in range(PACKS) for e in ('MAC', 'RAB', 'MAD', 'IDX')]


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('cmd', choices=('build', 'install', 'remove', 'check'))
    ap.add_argument('--game')
    ap.add_argument('--out')
    ap.add_argument('--count', type=int, default=COUNT)
    ap.add_argument('--seed', type=int, default=SEED)
    a = ap.parse_args(argv)
    game = a.game or gamedir.find_or_dev()
    if a.cmd == 'remove':
        map_pack.remove([os.path.join(game, 'Mods', 'MAP', n) for n in file_names()])
        return 0
    files = build(game, a.count, a.seed)
    bad = verify(files)
    for line in bad:
        print('PROBLEM ' + line)
    if bad:
        return 1
    for line in summary(files):
        print(line)
    if a.cmd == 'install':
        paths = map_pack.install(game, files)
    elif a.cmd == 'build':
        if not a.out:
            ap.error('build needs --out')
        paths = map_pack.install_to(a.out, files)
    else:
        return 0
    for p in paths:
        print(f'{p}  {os.path.getsize(p)} bytes')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
