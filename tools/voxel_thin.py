"""Every rail, ladder, sign frame and thin plate of every building against its collision, before anything broke: what is drawn with nothing there to
meet, and what is met with nothing drawn, wherever it is (native/voxel_measure.cpp edf6_voxel_lacking; no sample of rays).

    python -B tools/voxel_thin.py [stock | generated] [--only NAME] [--sample N] [--shard K/N] [--limit M] [--step M] [--workers N] [--list N] [--out FILE.json]

A place on a triangle that is further than --limit from all matter is one, and a place on the matter's sides that is as far from all that
is drawn, where one sees it from outside past all that is drawn (inside are rooms the model does not have). The rows are cells of a building that
have such places; `seen`: from outside. Exit 1: there are any past MOST.
"""
from __future__ import annotations

import argparse
import collections
import json
import multiprocessing as mp
import os
import sys
import time

import numpy as np

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import building_gen as bg  # noqa: E402
import edf6native  # noqa: E402
import obj_model  # noqa: E402
import rootcpk  # noqa: E402
import voxel_bake as vb  # noqa: E402
import voxel_break  # noqa: E402
import voxel_check as vc  # noqa: E402
import voxel_recipe as vr  # noqa: E402
import voxel_stock as vs  # noqa: E402
import voxel_unfit  # noqa: E402

STEPS = .05, .1, .2, .35, .5, 1.
MOST = .35                              # m
LIMIT, STEP = .1, .2
KINDS = 'nothing to meet', 'nothing drawn'


def lacking(grid: vr.Grid, own: np.ndarray, others: np.ndarray, step: float, limit: float) -> np.ndarray:
    """[n, 13], m: which of KINDS, how far off, where, places, low x y z, high x y z, seen."""
    data = vb.encoded(grid)
    own, others = (np.ascontiguousarray(t, np.int64) for t in (own, others))
    out = np.zeros((1 << 12, 13))
    while True:
        n = edf6native.lib().edf6_voxel_lacking(data, len(data), grid.forms, len(grid.forms), own.ctypes.data, len(own), others.ctypes.data, len(others),
                                                step * vr.UNIT, limit * vr.UNIT, out.ctypes.data, len(out))
        if n < 0:
            raise MemoryError if n == -2 else ValueError('the forms are not the grid\'s')
        if n <= len(out):
            out = out[:n]
            out[:, [1, 2, 3, 4, *range(6, 12)]] /= vr.UNIT
            return out[(out[:, 0] == 0) | (out[:, 12] != 0)]    # what stands inside with nothing drawn: the rooms the model does not have
        out = np.zeros((n, 13))


def _row(name: str, count: int, a, make) -> dict:  # noqa: ANN001
    t = time.perf_counter()
    try:
        grid, own, others = make()
        if grid is None:
            return {'name': name, 'count': count, 'why': 'refused'}
        boxes, slabs = vb.solids(grid)
        return {'name': name, 'count': count, 'why': '', 'rows': np.round(lacking(grid, own, others, a.step, a.limit), 3).tolist(), 'cell': max(grid.cell) / vr.UNIT,
                'boxes': len(boxes), 'slabs': len(slabs), 'forms': len(grid.forms), 'seconds': time.perf_counter() - t}
    except Exception as e:  # noqa: BLE001 - this one's, reported
        return {'name': name, 'count': count, 'why': f'FAILED {type(e).__name__}: {e}'}


def _stock(job) -> dict:  # noqa: ANN001
    (name, group, count), a = job

    def make() -> tuple:
        b = vb.bake(group, vc.MODELS, vb.kind_of(name), {}, False)
        if not b.grid or vs._digest(vb.encoded(b.grid)).hex() in voxel_unfit.UNFIT:
            return None, None, None
        own, others = vb.stands_for(b, group, vc.MODELS)
        b = vb.with_forms(b, own, {})
        return b.grid, own, others
    return _row(name, count, a, make)


def _generated(job) -> dict:  # noqa: ANN001
    (place, shape, count), a = job

    def make() -> tuple:
        grid = vr.build(vr.of_shape(shape))
        own = np.concatenate([np.floor(p.pos.astype(np.float64)[p.tris] * vr.UNIT + .5) for p in bg.model_parts(shape)]).astype(np.int64)
        grid.forms = vb.built(vr.of_shape(shape))[1]
        return grid, own, np.zeros((0, 3, 3), np.int64)
    return _row(f'{place} {shape.key()}', count, a, make)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('what', nargs='?', choices=('stock', 'generated'), default='stock')
    ap.add_argument('--game', default=rootcpk.DEFAULT_GAME)
    ap.add_argument('--plans', default=os.path.join(obj_model.DEV_MODELS, 'worldmap_buildings'))
    ap.add_argument('--sample', type=int, default=0)
    ap.add_argument('--only', default='')
    ap.add_argument('--shard', default='1/1')
    ap.add_argument('--limit', type=float, default=LIMIT)
    ap.add_argument('--step', type=float, default=STEP)
    ap.add_argument('--workers', type=int, default=4)
    ap.add_argument('--list', type=int, default=40)
    ap.add_argument('--out')
    a = ap.parse_args()

    def pool(begin, args):  # noqa: ANN001, ANN202
        return mp.Pool(a.workers, begin, args)
    work, models = voxel_break.stock_jobs(a, pool) if a.what == 'stock' else (voxel_break.generated_jobs(a), {})
    print(f'{a.what}: {len(work)} buildings', flush=True)
    rows, t = [], time.time()
    with pool(voxel_break._begin, (models, 1)) as p:
        for r in p.imap_unordered(_stock if a.what == 'stock' else _generated, [(w, a) for w in work], 1):
            rows.append(r)
            if time.time() - t > 60:
                t = time.time()
                print(f'[heartbeat] {len(rows)} / {len(work)}', flush=True)
    ok = [r for r in rows if not r['why']]
    print('not looked at:', dict(collections.Counter(r['why'] for r in rows if r['why'])))
    print(f'{len(ok)} buildings; boxes {sum(r["boxes"] for r in ok)}, slabs {sum(r["slabs"] for r in ok)}, forms {sum(r["forms"] for r in ok)} bytes, {sum(r["seconds"] for r in ok):.0f} s')
    bad = 0
    for kind, what in enumerate(KINDS):
        mine = [(r, c) for r in ok for c in r['rows'] if c[0] == kind]
        for seen in (1, 0)[:2 - kind]:
            some = [(r, c) for r, c in mine if c[12] == seen]
            print(f'  {what}, {"seen from outside" if seen else "hidden"}:', ', '.join(f'over {s} m {sum(c[1] > s for _, c in some)} cells in {len({id(r) for r, c in some if c[1] > s})} buildings' for s in STEPS))
            for r, c in sorted(some, key=lambda v: -v[1][1])[:a.list if seen else a.list // 4]:
                print(f'    {r["name"]} x{r["count"]}: {c[1]:.2f} m at {c[2]:.2f},{c[3]:.2f},{c[4]:.2f}, {c[5]:.0f} places, {c[9] - c[6]:.2f} x {c[10] - c[7]:.2f} x {c[11] - c[8]:.2f} m, cell {r["cell"]:.2f}')
        bad += sum(c[1] > MOST for _, c in mine)
    if a.out:
        with open(a.out, 'w', encoding='utf-8') as f:
            json.dump(rows, f)
    return int(bad > 0 or any(r['why'] not in ('', 'refused') for r in rows))


if __name__ == '__main__':
    sys.exit(main())
