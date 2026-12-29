"""Every building the voxels are to stand for, checked without the game running: reads the game's CPK files and the model
pack's plans, writes nothing but --out (docs/plan-2026-12-22-voxel-buildings.md §4, §11).

    python -B tools/voxel_check.py [stock | generated] [--sample N] [--only NAME] [--shard K/N] [--first] [--fresh] [--write-unfit] [--workers N] [--out FILE.json]

  stock       every different placement of the maps' buildings, baked (pylib/voxel_bake.py)
  generated   every different shape of the real places' plans, from its recipe (pylib/voxel_recipe.py, src/voxel_source.cpp)

--sample N: of each definition (or place) N, evenly out of all; --shard K/N: every N-th from K (1 based), of the stock every N-th
body with all its placements, so that several runs share the work; --only: definitions whose name has it. Prints how many are
taken and which are refused, and measures by its own means, not the baker's (native/voxel_measure.cpp: points on the triangles,
heights, distances), each building that is taken. What is wrong with one is printed as soon as it is known.

The hardest come first: of every kind the largest, those of the most triangles, those with the most that lies askew, those nearest
to the most a chunk's collision may be (by the last run), and some more by chance; --first: only those.

A grid, its forms and what is measured are each kept (build/voxel_check.sqlite) by all that goes into them and the source they
are made by, so after a change only what it changes is done again; the same grid and surfaces are measured once whatever they
are called, and --out says for which placements (`covers`). --fresh: nothing of an earlier run. --write-unfit: what does not
pass goes into pylib/voxel_unfit.py, which the installer goes by; else all of the stock is held against that list.

  ways        solid cells the model draws nothing in, where somebody 1 m wide and 1.75 m high gets from outside
              (every part drawn there stops them, the stock's own too; none may be)
  bare        cells the model draws something in without matter in them or the 26 round them (none may be;
              what lies just between two cells is in both)
  top, side   how far what the collision is made of (src/voxel_core.h Solids) is from the surface that is drawn, m, met from
              above and from the four sides: over (nearer than what is drawn) and under it (further in), and missed (none
              there). `flat`: where the surface lies along the axes; `other`: slopes, roundings and edges, from the nearest of
              the heights within 6 hundredths of a cell; where something is beside the way within 0.05 m, from that (a thin floor
              seen from its edge). §11: 99 of 100 within 0.05 m, of every building
  pieces      what a chunk's collision is made of, and how long that takes (voxel_core.h MakingOf); forms: their bytes
  steel       stock: cells at the end of a floor's span that were made steel to hold (voxel_bake._beam)
  narrowed    stock: cells of matter put where somebody passes, on what the model draws there (voxel_bake._fill)
  outline     generated: from the plan's outline to the cells' edge and back, m

A building that raises (no memory for it) is a row of its own, `failed`, and takes none of the others with it.

Exit 1: a failed building, a refused generated one, one whose C++ and Python bytes differ, a way or a bare cell, a building whose
99th of 100 places by any of the four is further than 0.05 m, or under 95 of 100 stock placements taken (§11). Needs build/pylib/edf6cmpl.dll (build.cmd) no older than its source.
"""
from __future__ import annotations

import argparse
import collections
import ctypes
import glob
import hashlib
import importlib
import json
import multiprocessing as mp
import os
import pickle
import random
import sqlite3
import sys
import time
import zlib
from dataclasses import replace

import numpy as np

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import building_gen as bg  # noqa: E402
import building_plan  # noqa: E402
import edf6native  # noqa: E402
import obj_model  # noqa: E402
import rootcpk  # noqa: E402
import voxel_bake as vb  # noqa: E402
import voxel_recipe as vr  # noqa: E402
import voxel_stock as vs  # noqa: E402
import voxel_unfit  # noqa: E402

STOCK_SHARE = 95                        # of 100 placements
MODELS: dict[str, np.ndarray] = {}      # a worker's
MISNAMED: list[str] = []                # of voxel_bake's FRAMES and MASSES


# ------------------------------------------------------------------------------------------------ measures
OFF = 256                               # further off than that (1/256 m) is one lot; the last lot: missed
NEAR = .05 * vr.UNIT                     # plan §11
KINDS = 'top flat', 'top other', 'side flat', 'side other'


def measured(grid: vr.Grid, tri: np.ndarray, others: np.ndarray | None = None, what: int = 3) -> dict:
    """What is drawn, `tri`, against what is there (native/voxel_measure.cpp): the cells of `ways` and `bare`; `off`, how far the
    collision is from the surface, as counts by 1/256 m from -OFF to OFF; `pieces`, the boxes and the slabs of each chunk.
    `what`: 1, for `ways` it is looked closely how wide each is, else some may be too narrow; 2, with `off`."""
    data, size = vb.encoded(grid), (OFF * 2 + 2) * 4
    tri, others = (np.ascontiguousarray(t, np.int64) for t in (tri, np.zeros((0, 3, 3)) if others is None else others))
    chunks = ctypes.c_size_t(int(np.prod([-(-n // 16) for n in grid.size])))
    out, pieces = np.zeros(2 + size, np.int64), np.zeros((chunks.value, 2), np.int32)
    bad = edf6native.lib().edf6_voxel_measure(data, len(data), grid.forms, len(grid.forms), tri.ctypes.data, len(tri), others.ctypes.data, len(others), what,
                                              out.ctypes.data, pieces.ctypes.data, ctypes.byref(chunks))
    if bad == -2:
        raise MemoryError
    if bad:
        raise ValueError('the forms are not the grid\'s')
    return {'ways': int(out[0]), 'bare': int(out[1]), 'off': dict(zip(KINDS, out[2:].reshape(4, -1).copy())), 'pieces': pieces.T}


def _within(counts: np.ndarray, share: float) -> float:
    """What so many of 100 places are within, m; a missed one is further than all."""
    by = np.bincount(np.append(np.abs(np.arange(2 * OFF + 1) - OFF), OFF + 1)[:len(counts)], counts)
    return int(np.searchsorted(np.cumsum(by), share / 100 * by.sum() - 1e-6)) / vr.UNIT


def _off(rows: list[dict], key: str) -> dict:
    some = [r['off'][key] for r in rows if r['off'][key].any()]
    if not some:
        return {'places': 0}
    all_ = np.sum(some, 0)
    n, near = int(all_.sum()), int(NEAR)
    return {'places': n, '50%': _within(all_, 50), '99%': _within(all_, 99),
            'over 5 cm, %': round(100 * float(all_[OFF + near + 1:-1].sum()) / n, 3), 'under 5 cm, %': round(100 * float(all_[:OFF - near].sum()) / n, 3),
            'missed, %': round(100 * float(all_[-1]) / n, 4),
            'buildings within 5 cm at 99%': [sum(_within(c, 99) <= .05 for c in some), len(some)]}


def amiss(off: dict) -> list[str]:
    """In which of the four a building's collision is not where it is drawn (§11)."""
    return [k for k, v in off.items() if v.any() and _within(v, 99) > .05]


def outline(grid: vr.Grid, rings) -> tuple[float, float]:  # noqa: ANN001 - the furthest from the outline to the cells' edge, and back
    plan = np.pad((grid.cells[:2] != vr.OUTSIDE).any(0), 1)
    edge = []
    for axis in (0, 1):
        z, x = np.nonzero(np.diff(plan, axis=axis))
        for t in (0, .25, .5, .75, 1):
            edge.append(np.c_[grid.origin[0] + (x - 1 + (t if axis == 0 else 1)) * grid.cell[0],
                              grid.origin[2] + (z - 1 + (1 if axis == 0 else t)) * grid.cell[2]])
    line = []
    for ring in rings:
        r = np.array(ring, np.float64)
        for a, b in zip(r, np.roll(r, -1, 0)):
            n = max(1, int(np.hypot(*(b - a)) / 64))
            line.append(a + (b - a) * np.arange(n)[:, None] / n)
    a, b = (np.ascontiguousarray(np.concatenate(v) / vr.UNIT) for v in (edge, line))
    apart = edf6native.lib().edf6_voxel_apart
    return apart(b.ctypes.data, len(b), a.ctypes.data, len(a)), apart(a.ctypes.data, len(a), b.ctypes.data, len(b))


def _spread(values: np.ndarray) -> list[float]:
    return [round(float(v), 3) for v in np.percentile(values, (0, 1, 50, 99, 100))]


# ------------------------------------------------------------------------------------------------ what is known from before
# What each is made by, besides what goes into it. What measures reads forms by their bytes: FormsOf is not in it.
CORE = ('src/voxel_types.h', 'src/voxel_core.h', 'src/voxel_codec.cpp')
PLANS = (*CORE, 'src/voxel_source.cpp', 'src/voxel_source.h', 'src/voxel_structure.cpp', 'src/voxel_carve.cpp', 'pylib/voxel_recipe.py')
FORMS = (*CORE, 'src/voxel_forms.cpp', 'src/voxel_forms.h', 'src/voxel_boxes.cpp')
MADE_BY = {'bake': (*PLANS, 'native/voxel_bake.cpp', 'native/voxel_bake.h', 'native/voxel_hold.cpp', 'pylib/voxel_bake.py'),
           'forms': FORMS, 'measure': (*CORE, 'src/voxel_boxes.cpp', 'native/voxel_measure.cpp')}
MADE_BY['generated'] = (*dict.fromkeys((*PLANS, *FORMS, *MADE_BY['measure'], 'tools/voxel_check.py')),)
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')


class Kept:
    """What was worked out before, by what went into it and what it is made by; closed: nothing is kept."""

    def __init__(self) -> None:
        self.db: sqlite3.Connection | None = None
        self.fresh, self.by = False, {}

    def open(self, fresh: bool, path: str = os.path.join(ROOT, 'build', 'voxel_check.sqlite')) -> None:
        self.db, self.fresh = sqlite3.connect(path, timeout=600, isolation_level=None), fresh
        self.db.execute('PRAGMA journal_mode=WAL')
        self.db.execute('PRAGMA synchronous=OFF')
        self.db.execute('CREATE TABLE IF NOT EXISTS kept (key BLOB PRIMARY KEY, run TEXT, value BLOB) WITHOUT ROWID')
        self.run = str(os.getppid())
        for what, files in MADE_BY.items():
            h = hashlib.sha1()
            for name in files:
                with open(os.path.join(ROOT, name), 'rb') as f:
                    h.update(hashlib.sha1(f.read()).digest())
            self.by[what] = h.digest()

    def get(self, what: str, of, make):  # noqa: ANN001, ANN201
        """`of`: all that goes into it; `make`: it, when it is not known."""
        if self.db is None:
            return make()
        key = hashlib.sha1(repr((what, self.by[what], of)).encode()).digest()
        found = self.db.execute('SELECT value, run FROM kept WHERE key = ?', (key,)).fetchone()
        if found and (not self.fresh or found[1] == self.run):
            return pickle.loads(zlib.decompress(found[0]))
        value = make()
        self.db.execute('INSERT OR REPLACE INTO kept VALUES (?, ?, ?)', (key, self.run, zlib.compress(pickle.dumps(value, 5), 1)))
        return value


    def last(self, rows: list[dict] = ()) -> dict[str, float]:
        """By name, how long the longest chunk's collision took to make in the last run, ms; with `rows`: this is one."""
        self.db.execute('CREATE TABLE IF NOT EXISTS last (name TEXT PRIMARY KEY, ms REAL)')
        longest: dict = collections.defaultdict(float)
        for r in rows:
            if 'pieces' in r or r['why'] == vb.TOO_MUCH:
                longest[r['name']] = max(longest[r['name']], 1e9 if r['why'] else float(making(r['pieces']).max(initial=0)))
        self.db.executemany('INSERT OR REPLACE INTO last VALUES (?, ?)', longest.items())
        return dict(self.db.execute('SELECT name, ms FROM last'))


def making(pieces: np.ndarray) -> np.ndarray:
    """How long each chunk's collision takes to make, ms (src/voxel_core.h MakingOf)."""
    return (1250 * pieces[0] + 350 * pieces[1]) / 1e6


KEPT = Kept()
LAST: dict[str, float] = {}             # KEPT.last()
_NAMED: dict[str, str | None] = {}


def stale() -> list[str]:
    """The native sources that are newer than what was built of them."""
    built = os.path.getmtime(edf6native.path())
    return sorted({n for files in MADE_BY.values() for n in files if not n.endswith('.py') and os.path.getmtime(os.path.join(ROOT, n)) > built})


# ------------------------------------------------------------------------------------------------ the stock's
def _map(job: tuple[str, str, str]) -> tuple[list, dict]:
    some, models = vs.placed_in(*job)
    return [(p.record, (p.name, p.parts)) for p in some], models


def _begin(models: dict, fresh: bool) -> None:
    MODELS.update(models)
    KEPT.open(fresh)


def _one(measure, name: str, count: int, key: str = '') -> dict:  # noqa: ANN001
    """A building's row; `failed` with what it raised."""
    t = time.perf_counter()
    try:
        return measure() | {'seconds': time.perf_counter() - t}
    except Exception as e:  # noqa: BLE001 - whatever it is, it is this one's, and is reported
        what = f'{type(e).__name__}{": " if str(e) else ""}{e}'
        return {'name': name, 'key': key, 'count': count, 'why': what, 'failed': True, 'left': 0, 'crumbs': 0, 'same': True, 'seconds': time.perf_counter() - t}


def _stock(job, known: dict | None = None) -> dict:  # noqa: ANN001
    return _one(lambda: _stock_row(*job, {} if known is None else known), job[0], job[2]) | {'group': repr(job[1])}


def _body(jobs) -> list[dict]:  # noqa: ANN001
    """The placements of one body (voxel_stock.bodies): what they have in common is worked out once."""
    known: dict = {}
    return [_stock(job, known) for job in jobs]


def _stock_row(name: str, group, count: int, known: dict) -> dict:  # noqa: ANN001
    kind = vb.kind_of(name)

    def bake() -> tuple:
        b = vb.bake(group, MODELS, kind, known, False)
        return b.why, b.parts, b.left, b.crumbs, b.steel, b.narrowed, b.grid and _packed(b.grid)
    why, parts, left, crumbs, steel, narrowed, grid = KEPT.get('bake', (kind, [(_named(p[0]), *p[1:]) for p in group]), bake)
    b = vb.Baked(grid and _unpacked(grid), parts, why, left, crumbs, steel, narrowed)
    out = {'name': name, 'count': count, 'why': why, 'left': len(left), 'crumbs': sum(len(t) for _, t in crumbs), 'steel': steel, 'narrowed': narrowed}
    if grid:
        tri, rest = vb.stands_for(b, group, MODELS)
        out |= _measured(b, tri, rest, known)
    return out


def _named(model: str) -> str | None:
    """A model by what it is; None: nothing of it is drawn."""
    if model not in _NAMED:
        tri = MODELS.get(model, ())
        _NAMED[model] = hashlib.sha1(np.ascontiguousarray(tri)).hexdigest() if len(tri) else None
    return _NAMED[model]


def _packed(g: vr.Grid) -> tuple:
    return zlib.compress(g.cells.tobytes(), 1), g.cells.shape, zlib.compress(g.health.tobytes(), 1), g.cell, g.origin, g.version


def _unpacked(v: tuple) -> vr.Grid:
    cells, shape, health, cell, origin, version = v
    cells, health = (np.frombuffer(bytearray(zlib.decompress(d)), np.uint8).reshape(shape) for d in (cells, health))
    return vr.Grid(cells=cells, health=health, cell=cell, origin=origin, version=version)


def _measured(b: vb.Baked, tri: np.ndarray, rest: np.ndarray, known: dict) -> dict:
    """What is measured of a baked one without its forms: why it has none, or all of it."""
    data = vb.encoded(b.grid)
    surface, bare = hashlib.sha1(np.ascontiguousarray(tri)).digest(), hashlib.sha1(data).digest()

    def forms() -> tuple[int, int]:
        made = vb.with_forms(replace(b, grid=replace(b.grid)), tri, known)
        return (made.grid.forms_hash(), len(made.grid.forms)) if made.grid else (0, 0)
    which, size = KEPT.get('forms', (bare, surface), forms)
    grid_ = {'grid': vs._digest(data).hex()}
    if not which:
        return grid_ | {'why': vb.TOO_MUCH}

    def grid() -> vr.Grid:
        made = vb.with_forms(replace(b, grid=replace(b.grid)), tri, known).grid
        if made.forms_hash() != which:
            raise ValueError('its forms are others than before')
        return made
    key = bare, which, surface
    # Beside the stock's own parts a place is off by as much as without them or less, and whoever is stopped without them is with
    # them: what passes without them, which is worked out once, passes.
    out = KEPT.get('measure', key, lambda: measured(grid(), tri, None, 2))
    what = (out['ways'] > 0) + 2 * (len(rest) > 0 and amiss(out['off']) != [])
    if what:
        more = KEPT.get('measure', (*key, what, hashlib.sha1(np.ascontiguousarray(rest)).digest()), lambda: measured(grid(), tri, rest, what))
        out |= {k: more[k] for k, bit in (('ways', 1), ('off', 2)) if what & bit}
    return out | grid_ | {'bytes': len(data), 'forms': size, 'sha': hashlib.sha1(repr(key).encode()).hexdigest(), 'cell': max(b.grid.cell) / vr.UNIT}


def stock(a: argparse.Namespace, pool) -> list[dict]:  # noqa: ANN001
    jobs = [(a.game, *at) for at in vs.stock_maps(a.game)]
    models, groups = {}, collections.defaultdict(list)
    for (_, _, stem), (placed, own) in zip(jobs, pool(None, ()).imap(_map, jobs)):
        models.update(own)
        for i, one in placed:
            groups[one].append(f'{stem}:{i}')
    print(f'stock: {len(jobs)} maps, {sum(map(len, groups.values()))} placements, {len({n for n, _ in groups})} definitions, {len(groups)} different')
    for wrong in vb.misnamed({n for n, _ in groups}):
        MISNAMED.append(wrong)
    work = _pick(a, {(name, repr(g)): (name, g, len(at)) for (name, g), at in groups.items()}, '1/1')
    k, n = (int(v) for v in a.shard.split('/'))
    work = [[work[i] for i in some] for some in vs.bodies([w[:2] for w in work], models)[k - 1::n]]
    askew = {name: _askew(tri) for name, tri in models.items()}

    def hard(body) -> tuple:  # noqa: ANN001
        name, group, _ = body[0]
        drawn = [p for p in group if len(models.get(p[0], ()))]
        ends = [e for p in drawn for e in vb.placed(models[p[0]], p[1], p[2]).reshape(-1, 3)[[0, -1]]] or [np.zeros(3)]
        return vb.kind_of(name), (sum(len(models[p[0]]) for p in drawn), float(np.prod(np.ptp(ends, 0) + 1.)), sum(askew[p[0]] for p in drawn), LAST.get(name, 0))
    work = _hardest(work, hard, a.first)
    rows = _go(_flat(pool(_begin, (models, a.fresh)).imap_unordered(_body, work, 1)), sum(map(len, work)))
    where = {(name, repr(g)): at for (name, g), at in groups.items()}
    rows = [r | {'at': where[r['name'], r['group']]} for r in rows]
    if a.write_unfit:
        write_unfit(unfit([dict(r) for r in rows])[0])
        importlib.reload(voxel_unfit)
    wrong = unfit(rows)[1]
    if not partial(a):
        MISNAMED.extend(wrong)
    return rows


def partial(a: argparse.Namespace) -> bool:
    return bool(a.first or a.sample or a.only or a.shard != '1/1')


def unfit(rows: list[dict]) -> tuple[dict[str, tuple[str, str]], list[str]]:
    """The grids the installer has to leave out, {digest: (why, name)}, and what is wrong with its list of them (voxel_unfit.py); the
    rows of those in the list become refused."""
    found: dict = {}
    for r in rows:
        if r['why'] == vb.TOO_MUCH or not r['why'] and amiss(r['off']):
            found.setdefault(r['grid'], (r['why'] or vb.OFF, r['name']))
    for r in rows:
        r['why'] = r['why'] or voxel_unfit.UNFIT.get(r.get('grid', ''), '')
    return found, [f'{name}: not in voxel_unfit.py' for grid, (_, name) in found.items() if grid not in voxel_unfit.UNFIT] \
        + [f'{grid}: in voxel_unfit.py, and nothing is wrong with it' for grid in voxel_unfit.UNFIT if grid not in found]


def write_unfit(found: dict[str, tuple[str, str]], path: str = voxel_unfit.__file__) -> None:
    some = sorted((name, grid, why) for grid, (why, name) in found.items())
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('"""Generated by tools/voxel_check.py stock --write-unfit: the stock\'s grids (blake2b of what voxel_bake.encoded gives) whose\n'
                'collision is over 5 cm off what is seen, or too much in one place: the installer leaves these to the stock."""\n\nUNFIT = {\n')
        for name, grid, why in some:
            f.write(f'    {grid!r}: {why!r},  # {name}\n')
        f.write('}\n')


def _askew(tri: np.ndarray) -> int:
    """How many of the triangles lie along no axis."""
    n = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0]) if len(tri) else np.zeros((0, 3))
    return int(np.count_nonzero(np.count_nonzero(np.abs(n) > 1e-3 * np.abs(n).max(1, initial=0)[:, None], 1) > 1))


# ------------------------------------------------------------------------------------------------ the generated
def _generated(job) -> dict:  # noqa: ANN001
    place, shape, count = job
    return _one(lambda: _generated_row(place, shape, count), place, count, shape.key())


def _generated_row(place: str, shape: bg.Shape, count: int) -> dict:
    r = vr.of_shape(shape)
    out = {'name': place, 'key': shape.key(), 'count': count, 'left': 0, 'crumbs': 0}
    tri = np.concatenate([np.floor(p.pos.astype(np.float64)[p.tris] * vr.UNIT + .5) for p in bg.model_parts(shape)]).astype(np.int64)

    def row() -> dict:
        grid, (native, forms) = vr.build(r), vb.built(r)
        if grid is not None:
            grid.forms = forms                  # the installer makes none: those are the game's own
        same = (grid is None) == (not native) and (grid is None or vr.encode(grid) == native)
        if grid is None:
            return {'why': 'no building', 'same': same}
        ok, why, _, _ = vb.judge(grid)
        sha = hashlib.sha1(native + tri.tobytes()).hexdigest()
        return {'why': '' if ok else why or 'refused', 'same': same, 'outline': outline(grid, r.rings), 'bytes': len(native), 'forms': len(forms), 'sha': sha,
                'cell': max(grid.cell) / vr.UNIT} | KEPT.get('measure', (hashlib.sha1(native).digest(), hashlib.sha1(tri).digest()), lambda: measured(grid, tri))
    return out | KEPT.get('generated', (hashlib.sha1(vr.pack(r)).digest(), hashlib.sha1(tri).digest()), row)


def generated(a: argparse.Namespace, pool) -> list[dict]:  # noqa: ANN001
    shapes: dict[bg.Shape, list] = {}
    files = sorted(glob.glob(os.path.join(a.plans, '*' + building_plan.KIND)))
    for file in files:
        with open(file, 'rb') as f:
            plan = building_plan.load(f.read())
        for q in plan.placed:
            shapes.setdefault(q.shape, [plan.place, 0])[1] += 1
    print(f'generated: {len(files)} places, {sum(n for _, n in shapes.values())} placements, {len(shapes)} different')
    work = _pick(a, {(place, s.key()): (place, s, n) for s, (place, n) in shapes.items()}, a.shard)

    def hard(job) -> tuple:  # noqa: ANN001
        place, s, _ = job
        size = np.ptp(np.array(s.rings[0]), 0).prod() * s.unit ** 2 * s.height
        return s.roof, (sum(map(len, s.rings)), float(size), s.roof_height, LAST.get(place, 0))
    work = _hardest(work, hard, a.first)
    return [r | {'at': [r['key']]} for r in _go(pool(_begin, ({}, a.fresh)).imap_unordered(_generated, work, 16), len(work))]


# ------------------------------------------------------------------------------------------------ both
def _hardest(work: list, hard, only: bool) -> list:  # noqa: ANN001
    """The work, what is likeliest to go wrong first: of each kind the five that have the most of each thing, and five by chance.
    `hard`: a job's kind and how much it has of each."""
    kinds = collections.defaultdict(list)
    for i, job in enumerate(work):
        kind, much = hard(job)
        kinds[kind].append((i, much))
    first: dict = {}
    for some in kinds.values():
        for k in range(len(some[0][1])):
            first |= dict.fromkeys(i for i, much in sorted(some, key=lambda v: -v[1][k])[:5] if much[k])
        first |= dict.fromkeys(i for i, _ in random.Random(1222).sample(some, min(5, len(some))))
    return [work[i] for i in first] + ([] if only else [job for i, job in enumerate(work) if i not in first])


def _flat(lots):  # noqa: ANN001, ANN202
    for lot in lots:
        yield from lot


def _pick(a: argparse.Namespace, jobs: dict, shard: str) -> list:
    keys = [k for k in sorted(jobs) if a.only.lower() in k[0].lower()]
    if a.sample:
        by = collections.defaultdict(list)
        for k in keys:
            by[k[0]].append(k)
        keys = [v[len(v) * i // min(a.sample, len(v))] for v in by.values() for i in range(min(a.sample, len(v)))]
    k, n = (int(v) for v in shard.split('/'))
    return [jobs[key] for key in keys[k - 1::n]]


def _go(results, count: int):  # noqa: ANN001, ANN202
    t = time.time()
    for i, r in enumerate(results, 1):
        if said := complaint(r):
            print(f'  {r["name"]} {r.get("key", "")} x{r["count"]}: {said}', flush=True)
        if time.time() - t > 60:
            t = time.time()
            print(f'[heartbeat] {i} / {count}', flush=True)
        yield r


def complaint(r: dict) -> str:
    """What is wrong with a building; empty: nothing."""
    if r['why']:
        return ('FAILED ' if r.get('failed') else 'refused: ') + r['why']
    out = [f'{r[k]} {k}' for k in ('ways', 'bare') if r[k]] + [f'{k} {_within(r["off"][k], 99):.3f} m off' for k in amiss(r['off'])]
    return ', '.join(out + ['C++ and Python differ'] * (not r.get('same', True)))


def report(what: str, rows: list[dict]) -> dict:
    """Prints the whole; the numbers, for --out."""
    ok, failed = [r for r in rows if not r['why']], [r for r in rows if r.get('failed')]
    total, good = sum(r['count'] for r in rows), sum(r['count'] for r in ok)
    out: dict = {'placements': total, 'taken': good, 'different': len(rows), 'different taken': len(ok), 'cpu seconds': round(sum(r['seconds'] for r in rows))}
    print(f'{what}: taken {good} / {total} placements ({100 * good / max(1, total):.2f} %), {len(ok)} / {len(rows)} different')
    kinds: dict = collections.defaultdict(lambda: [0, 0])
    why = collections.defaultdict(collections.Counter)
    names: dict = collections.defaultdict(lambda: [0, 0])
    for r in rows:
        kinds[vb.kind_of(r['name'])][0] += r['count'] * (not r['why'])
        kinds[vb.kind_of(r['name'])][1] += r['count']
        names[r['name']][0] += r['count'] * bool(r['why'])
        names[r['name']][1] += r['count']
        if r['why']:
            why[r['name']][r['why']] += r['count']
    if what == 'stock':
        out['kinds'] = {k: v for k, v in kinds.items()}
        print('  by kind:', ', '.join(f'{k} {v[0]} / {v[1]}' for k, v in sorted(kinds.items())))
    out['reasons'] = dict(sum(why.values(), collections.Counter()))
    out['refused'] = {n: {'refused': names[n][0], 'of': names[n][1], 'why': dict(c)} for n, c in sorted(why.items(), key=lambda v: -names[v[0]][0])}
    print('  reasons:', out['reasons'])
    for n, v in out['refused'].items():
        print(f'  refused {n}: {v["refused"]} / {v["of"]} {v["why"]}', *(sorted(r['key'] for r in rows if r['name'] == n and r['why'])[:9] if what == 'generated' else ()))
    names = collections.defaultdict(collections.Counter)
    for r in failed:
        names[r['name']][r['why']] += r['count']
    out['failed'] = {'placements': sum(r['count'] for r in failed), 'buildings': {n: dict(c) for n, c in sorted(names.items())}}
    if failed:
        print('  FAILED:', out['failed'], *(sorted(r['key'] for r in failed)[:9] if what == 'generated' else ()))
    if not ok:
        return out
    for k in ('ways', 'bare'):
        if k in ok[0]:
            bad = [r for r in ok if r[k]]
            out[k] = {'cells': sum(r[k] for r in bad), 'buildings': len(bad), 'names': dict(collections.Counter(r['name'] for r in bad))}
            print(f'  {k}: {out[k]["cells"]} cells in {len(bad)} buildings', out[k]['names'] if bad else '',
                  *(sorted(r['key'] for r in bad)[:9] if what == 'generated' else ()))
    left = [r for r in ok if r['left'] or r['crumbs']]
    out['parts left to the stock'] = {'buildings': len(left), 'parts': sum(r['left'] for r in left), 'loose triangles': sum(r['crumbs'] for r in left), 'names': dict(collections.Counter(r['name'] for r in left))}
    if what == 'stock':
        print('  parts left to the stock:', out['parts left to the stock'])
        for k in ('steel', 'narrowed'):
            some = sorted((r for r in ok if r[k]), key=lambda r: -r[k])
            by: collections.Counter = collections.Counter()
            for r in some:
                by[r['name']] += r[k]
            out[k] = {'cells': sum(by.values()), 'buildings': len(some), 'placements': sum(r['count'] for r in some), 'names': dict(by.most_common())}
            print(f'  {k}: {out[k]["cells"]} cells in {len(some)} buildings, {out[k]["placements"]} placements', dict(by.most_common(12)))
    for k in ok[0]['off']:
        out[k] = _off(ok, k)
        print(f'  {k}, m:', out[k])
    bad = [r for r in ok if amiss(r['off'])]
    by = collections.defaultdict(collections.Counter)
    for r in bad:
        by[r['name']][', '.join(f'{k} {_within(r["off"][k], 99):.3f}' for k in amiss(r['off']))] += r['count']
    out['off the model'] = {'buildings': len(bad), 'placements': sum(r['count'] for r in bad), 'names': {n: dict(c) for n, c in sorted(by.items())}}
    print(f'  off the model by over 5 cm at 99 %: {len(bad)} buildings, {out["off the model"]["placements"]} placements')
    for n, c in out['off the model']['names'].items():
        print(f'    {n}: {c}', *(sorted(r['key'] for r in bad if r['name'] == n)[:9] if what == 'generated' else ()))
    pieces = np.concatenate([r['pieces'] for r in ok], 1)
    pieces = pieces[:, pieces.any(0)]
    ms = making(pieces)
    out['pieces'] = {'chunks': pieces.shape[1]} | {k: [round(float(v), 3) for v in np.percentile(a, (50, 99, 100))]
                                                   for k, a in (('boxes, 50% 99% max', pieces[0]), ('slabs', pieces[1]), ('to make, ms', ms))}
    print('  pieces a chunk:', out['pieces'])
    if 'outline' in ok[0]:
        d = np.array([r['outline'] for r in ok])
        out['outline'] = {'to the cells': _spread(d[:, 0]), 'back': _spread(d[:, 1])}
        out['differ'] = sum(not r['same'] for r in rows)
        print('  outline, m (min 1% 50% 99% max):', out['outline'], ' C++ and Python differ:', out['differ'])
    once = {r['sha']: r for r in ok}.values()
    for k in ('bytes', 'forms'):
        v = sorted(r[k] for r in once)
        out[k] = {'grids': len(v), 'sum': sum(v), 'median': v[len(v) // 2], 'max': v[-1]}
        print(f'  {k}:', out[k])
    covers = collections.defaultdict(list)
    for r in ok:
        covers[r['sha']] += r.get('at', ())
    out['measured'], out['covers'] = len(covers), covers
    print(f'  {len(covers)} measured for {good} placements')
    out['coarsest cell, m'] = max(r['cell'] for r in ok)
    slow = max(rows, key=lambda r: r['seconds'])
    print(f'  {out["cpu seconds"]} CPU s; slowest {slow["name"]} {slow["seconds"]:.1f} s; coarsest cell {out["coarsest cell, m"]} m')
    return out


def failures(what: str, r: dict) -> list[str]:
    out = [f'{r[k]["cells"]} {k}' for k in ('ways', 'bare') if r.get(k, {}).get('cells')]
    if r['failed']['placements']:
        out.append(f'{r["failed"]["placements"]} failed')
    if r.get('off the model', {}).get('buildings'):
        out.append(f'{r["off the model"]["buildings"]} off the model')
    if r.get('differ'):
        out.append(f'{r["differ"]} differ')
    share = 100 if what == 'generated' else STOCK_SHARE
    if r['taken'] * 100 < r['placements'] * share:
        out.append(f'under {share} % taken')
    return out


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('what', nargs='?', choices=('stock', 'generated'))
    ap.add_argument('--sample', type=int, default=0)
    ap.add_argument('--only', default='')
    ap.add_argument('--shard', default='1/1')
    ap.add_argument('--first', action='store_true')
    ap.add_argument('--fresh', action='store_true')
    ap.add_argument('--write-unfit', action='store_true')
    ap.add_argument('--workers', type=int, default=max(1, (os.cpu_count() or 2) // 2))
    ap.add_argument('--game', default=rootcpk.DEFAULT_GAME)
    ap.add_argument('--plans', default=os.path.join(obj_model.DEV_MODELS, 'worldmap_buildings'))
    ap.add_argument('--out')
    a = ap.parse_args(argv)
    if a.write_unfit and (a.what != 'stock' or partial(a)):
        ap.error('--write-unfit: all of the stock, and only it')
    if edf6native.lib() is None:
        print('edf6cmpl.dll is not built: run build.cmd', file=sys.stderr)
        return 2
    if old := stale():
        print('edf6cmpl.dll is older than ' + ', '.join(old) + ': run build.cmd', file=sys.stderr)
        return 2
    KEPT.open(False)
    LAST.update(KEPT.last())
    out, bad = {}, []
    for what, run in (('stock', stock), ('generated', generated)):
        if a.what not in (None, what):
            continue
        pools = []

        def pool(start, args):  # noqa: ANN001, ANN202
            pools.append(mp.get_context('spawn').Pool(a.workers, start, args))
            return pools[-1]
        try:
            rows = run(a, pool)
        finally:
            for p in pools:
                p.terminate()
        if not rows:
            print(f'{what}: nothing to check')
            bad.append(f'{what}: nothing')
            continue
        KEPT.last(rows)
        out[what] = report(what, rows)
        bad += [f'{what}: {v}' for v in failures(what, out[what]) + (MISNAMED if what == 'stock' else [])]
    if a.out:
        with open(a.out, 'w', encoding='utf-8', newline='\n') as f:
            json.dump(out, f, ensure_ascii=False, indent=1)
    print('FAILED: ' + '; '.join(bad) if bad else 'ok')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
