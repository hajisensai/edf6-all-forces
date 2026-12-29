"""A broken building's picture against its matter, of every building there is (tests/voxel_break_check.cpp, which says how).

    python -B tools/voxel_break.py [stock | generated] [--sample N] [--only NAME] [--shard K/N] [--workers N] [--seed N] [--out FILE.json]

Prints how many of the lines somebody looks along meet matter that is drawn nowhere near (`met`), or something drawn with no matter near it
(`drawn`), by how far off. Exit 1: any further off than MOST. Needs build/voxel_break_check.exe and build/pylib/edf6cmpl.dll.
"""
from __future__ import annotations

import argparse
import collections
import glob
import json
import multiprocessing as mp
import os
import struct
import subprocess
import sys
import time

import numpy as np

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import building_gen as bg  # noqa: E402
import building_plan  # noqa: E402
import obj_model  # noqa: E402
import rootcpk  # noqa: E402
import voxel_bake as vb  # noqa: E402
import voxel_check as vc  # noqa: E402
import voxel_recipe as vr  # noqa: E402
import voxel_stock as vs  # noqa: E402
import voxel_unfit  # noqa: E402

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
CHECK = os.path.join(ROOT, 'build', 'voxel_break_check.exe')
STEPS = .05, .1, .2, .35, .5, 1.
MOST = .5                               # m: as voxel_yard_test pictures
_exe: subprocess.Popen | None = None
SEED = 1


def _begin(models: dict, seed: int) -> None:
    global SEED
    SEED = seed
    vc.MODELS.update(models)
    vc.KEPT.open(False)


def looked(grid: vr.Grid, tri: np.ndarray) -> dict:
    global _exe
    if _exe is None:
        _exe = subprocess.Popen([CHECK, str(SEED)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    data, corners = vb.encoded(grid), np.ascontiguousarray(tri, np.int32)
    _exe.stdin.write(struct.pack('<3I', len(data), len(grid.forms), len(corners)) + data + grid.forms + corners.tobytes())
    _exe.stdin.flush()
    said = _exe.stdout.readline().decode()
    if not said.startswith('ok '):
        if not said:
            code, _exe = _exe.wait(), None
            said = f'gone, exit {code:#x}'
        return {'why': said.strip()}
    v = said.split()[1:]
    n = len(STEPS)
    count = [int(x) for x in v[:3 + 2 * n]]
    worst = v[3 + 2 * n:]
    return {'why': '', 'holes': count[0], 'eyes': count[1], 'lines': count[2], 'met': count[3:3 + n], 'drawn': count[3 + n:],
            'worst': {k: [float(x) for x in w] for k, w in (('met', worst[:8]), ('drawn', worst[8:16]))}, 'kinds': [int(x) for x in worst[16:23]], 'cell': float(worst[23])}


def _row(name: str, count: int, make) -> dict:  # noqa: ANN001
    try:
        return {'name': name, 'count': count} | make()
    except Exception as e:  # noqa: BLE001 - this one's, reported
        return {'name': name, 'count': count, 'why': f'FAILED {type(e).__name__}: {e}'}


def _stock(job) -> dict:  # noqa: ANN001
    name, group, count = job

    def make() -> dict:
        b = vb.bake(group, vc.MODELS, vb.kind_of(name), {}, False)
        if not b.grid:
            return {'why': 'refused'}
        tri, _ = vb.stands_for(b, group, vc.MODELS)
        if vs._digest(vb.encoded(b.grid)).hex() in voxel_unfit.UNFIT:
            return {'why': 'refused'}
        b = vb.with_forms(b, tri, {})
        return looked(b.grid, tri) if b.grid else {'why': 'refused'}
    return _row(name, count, make)


def _generated(job) -> dict:  # noqa: ANN001
    place, shape, count = job

    def make() -> dict:
        grid = vr.build(vr.of_shape(shape))
        tri = np.concatenate([np.floor(p.pos.astype(np.float64)[p.tris] * vr.UNIT + .5) for p in bg.model_parts(shape)]).astype(np.int64)
        grid.forms = vb.built(vr.of_shape(shape))[1]
        return looked(grid, tri)
    return _row(f'{place} {shape.key()}', count, make)


def stock_jobs(a: argparse.Namespace, pool) -> tuple[list, dict]:  # noqa: ANN001
    jobs = [(a.game, *at) for at in vs.stock_maps(a.game)]
    models, groups = {}, collections.Counter()
    with pool(None, ()) as p:
        for placed, own in p.imap(vc._map, jobs):
            models.update(own)
            groups.update(one for _, one in placed)
    work = vc._pick(a, {(name, repr(g)): (name, g, n) for (name, g), n in groups.items()}, '1/1')
    first = [work[some[0]] for some in vs.bodies([w[:2] for w in work], models)]        # one of each body
    k, n = (int(v) for v in a.shard.split('/'))
    return first[k - 1::n], models


def generated_jobs(a: argparse.Namespace) -> list:
    shapes: dict = {}
    for file in sorted(glob.glob(os.path.join(a.plans, '*' + building_plan.KIND))):
        with open(file, 'rb') as f:
            plan = building_plan.load(f.read())
        for q in plan.placed:
            shapes.setdefault(q.shape, [plan.place, 0])[1] += 1
    return vc._pick(a, {(place, s.key()): (place, s, n) for s, (place, n) in shapes.items()}, a.shard)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('what', nargs='?', choices=('stock', 'generated'), default='stock')
    ap.add_argument('--game', default=rootcpk.DEFAULT_GAME)
    ap.add_argument('--plans', default=os.path.join(obj_model.DEV_MODELS, 'worldmap_buildings'))
    ap.add_argument('--sample', type=int, default=0)
    ap.add_argument('--only', default='')
    ap.add_argument('--shard', default='1/1')
    ap.add_argument('--workers', type=int, default=4)
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--out')
    a = ap.parse_args()

    def pool(begin, args):  # noqa: ANN001, ANN202
        return mp.Pool(a.workers, begin, args)
    work, models = stock_jobs(a, pool) if a.what == 'stock' else (generated_jobs(a), {})
    print(f'{a.what}: {len(work)} buildings', flush=True)
    rows, t = [], time.time()
    with pool(_begin, (models, a.seed)) as p:
        for r in p.imap_unordered(_stock if a.what == 'stock' else _generated, work, 1):
            rows.append(r)
            if time.time() - t > 60:
                t = time.time()
                print(f'[heartbeat] {len(rows)} / {len(work)}', flush=True)
    ok = [r for r in rows if not r['why']]
    print('not looked at:', dict(collections.Counter(r['why'] for r in rows if r['why'])))
    lines = sum(r['lines'] for r in ok)
    print(f'{len(ok)} buildings, {sum(r["holes"] for r in ok)} holes, {sum(r["eyes"] for r in ok)} eyes, {lines} lines')
    print('  of them, over 0.5 m: drawn: inside faces, the model; met: in no solid cell, in a whole one, in one with a form; as before it was hit: drawn, met:', np.sum([r['kinds'] for r in ok], 0).tolist(), 'cells, m:', dict(collections.Counter(r['cell'] for r in ok)))
    bad = 0
    for k in ('met', 'drawn'):
        by = np.sum([r[k] for r in ok], 0)
        print(f'  {k}:', ', '.join(f'over {s} m {n} ({100 * n / max(1, lines):.3f} %)' for s, n in zip(STEPS, by)),
              f'; buildings over {MOST}: {sum(r[k][STEPS.index(MOST)] > 0 for r in ok)}')
        bad += int(by[STEPS.index(MOST)])
        for r in sorted(ok, key=lambda r: -r['worst'][k][0])[:12]:
            w = r['worst'][k]
            print(f'    {r["name"]}: {w[0]:.2f} m at {w[1]:.2f},{w[2]:.2f},{w[3]:.2f} form {int(w[4])} cell {int(w[5])}, from cell {int(w[6])} seen {int(w[7])}; {r[k]}')
    if a.out:
        with open(a.out, 'w', encoding='utf-8') as f:
            json.dump(rows, f)
    return int(bad > 0 or any(r['why'] not in ('', 'refused') for r in rows))


if __name__ == '__main__':
    sys.exit(main())
