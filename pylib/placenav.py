"""A real place's navigation mesh from its ground (docs/streamworld-data.md section 11).

The ground is a height field on the 4 m grid, so no voxel baker is needed: one right-triangulated irregular network over the
whole square is conforming by construction (no cracks, no T junctions). An edge is left whole where the ground at its middle is
within TOLERANCE of it, and at every middle below; what the levels add up to stays under twice that (tests/test_placenav.py). It covers +-HALF of the place, in sections of TILE_CELLS cells a side. Not in it:
  steep     a cell with a grade over 1 (45 degrees), and for the big agents the cells beside it;
  islands   ground no bigger than ISLAND_CELLS nothing leads to.
Water is walked in: every bed is at most 1.2 m down (pylib/worldsurface.py MAX_DEPTH_CM). Buildings and trees are not cut out here:
they are the runtime's obstacles (src/ai_obstacle.h), gone from the mesh when they fall.

    bake(cells' corner heights, donor hkt of each agent size) -> {'NAVMESH.HKT': bytes, ...}
"""
from __future__ import annotations

import numpy as np

import import_navmesh as nm
import nvmd

CELL = 4.0
CELLS = 1024                 # a side: +-2048 m, the 4 x 4 blocks round the place
HALF = CELLS * CELL / 2.0
TILE_CELLS = 64              # 256 m a section
TOLERANCE = {False: 1.25, True: 2.0}    # m: the soldier-sized agents' mesh, the big ones'
ISLAND_CELLS = 24            # 384 m2
KINDS = (('NAVMESH', False), ('NAVMESH_H', True))
SUFFIXES = tuple(f'{k}.{e}' for k, _ in KINDS for e in ('HKT', 'NVMD'))


def steep(h: np.ndarray) -> np.ndarray:
    """The cells either of whose triangles (cut along B-C, as the ground's are) is steeper than 45 degrees."""
    a, b, c, d = h[:-1, :-1], h[:-1, 1:], h[1:, :-1], h[1:, 1:]
    return np.maximum((b - a) ** 2 + (c - a) ** 2, (d - c) ** 2 + (d - b) ** 2) > CELL * CELL


def _grown(m: np.ndarray) -> np.ndarray:
    p = np.pad(m, 1)
    return np.logical_or.reduce([p[1 + j:p.shape[0] - 1 + j, 1 + i:p.shape[1] - 1 + i] for j in (-1, 0, 1) for i in (-1, 0, 1)])


def errors(h: np.ndarray, blocked: np.ndarray) -> np.ndarray:
    """For every grid point the worst miss of leaving out it and all points under it in the hierarchy of right triangles; inf
    where a triangle would hold blocked and free cells, or reach out of its section."""
    n = h.shape[0] - 1
    err = np.zeros(h.shape)
    free, stop = ~blocked, blocked
    s = 1
    while s < n:
        # `mixed`: of the squares of s cells; the triangles on both sides of an edge of 2 s lie in the squares round its middle
        mixed = ~(free | stop)
        e = 2 * s
        k = np.arange(0, n + 1, e)
        m = np.arange(s, n, e)
        big = e > TILE_CELLS
        for flat in (True, False):
            y, x = (k[:, None], m[None, :]) if flat else (m[:, None], k[None, :])
            ends = (h[y, x - s] + h[y, x + s]) if flat else (h[y - s, x] + h[y + s, x])
            v = np.abs(h[y, x] - ends / 2.0)
            iy, ix = np.broadcast_arrays(y // s, x // s)
            for dy in (-1, 0):
                for dx in (-1, 0):
                    ny, nx = iy + dy, ix + dx
                    ok = (ny >= 0) & (nx >= 0) & (ny < n // s) & (nx < n // s)
                    cy, cx = np.clip(ny, 0, n // s - 1), np.clip(nx, 0, n // s - 1)
                    v = np.where(ok & mixed[cy, cx], np.inf, v)
                    if s > 1:
                        v = np.maximum(v, np.where(ok, err[cy * s + s // 2, cx * s + s // 2], 0.0))
            err[y, x] = np.inf if big else v
        # the squares of 2 s cells: the diagonal goes through their parent's middle
        def pooled(q: np.ndarray, how: np.ufunc) -> np.ndarray:
            return how(how(q[::2, ::2], q[1::2, ::2]), how(q[::2, 1::2], q[1::2, 1::2]))
        free, stop = pooled(free, np.logical_and), pooled(stop, np.logical_and)
        y0, x0 = np.meshgrid(k[:-1], k[:-1], indexing='ij')
        main = (y0 // e + x0 // e) % 2 == 0
        d = np.where(main, h[y0, x0] + h[y0 + e, x0 + e], h[y0, x0 + e] + h[y0 + e, x0]) / 2.0
        v = np.abs(h[y0 + s, x0 + s] - d)
        for a, b in ((y0, x0 + s), (y0 + e, x0 + s), (y0 + s, x0), (y0 + s, x0 + e)):
            v = np.maximum(v, err[a, b])
        err[y0 + s, x0 + s] = np.inf if big else np.where(~(free | stop), np.inf, v)
        s = e
    return err


def triangles(err: np.ndarray, tolerance: float) -> np.ndarray:
    """(T, 3, 2) grid points (x, z) of the coarsest conforming network whose left-out points miss by `tolerance` at most."""
    n = err.shape[0] - 1
    t = np.array([[[0, 0], [n, n], [n, 0]], [[n, n], [0, 0], [0, n]]], np.int64)    # hypotenuse a - b, right angle c
    done = []
    while len(t):
        a, b, c = t[:, 0], t[:, 1], t[:, 2]
        m = (a + b) // 2
        split = (np.abs(a - b).max(axis=1) > 1) & (err[m[:, 1], m[:, 0]] > tolerance)
        done.append(t[~split])
        a, b, c, m = a[split], b[split], c[split], m[split]
        t = np.concatenate([np.stack([c, a, m], 1), np.stack([b, c, m], 1)])
    return np.concatenate(done)


def network(h: np.ndarray, blocked: np.ndarray, tolerance: float) -> np.ndarray:
    """The walkable triangles, small islands dropped, wound as the stock sections' faces are (normal up)."""
    t = triangles(errors(h, blocked), tolerance)
    mid = t.sum(axis=1)                                   # 3 x the centroid
    t = t[~blocked[mid[:, 1] // 3, mid[:, 0] // 3]]
    n = h.shape[0]
    ids = t[:, :, 1] * n + t[:, :, 0]
    u, v = ids, np.roll(ids, -1, axis=1)
    key = (np.minimum(u, v) * (n * n) + np.maximum(u, v)).ravel()
    order = np.argsort(key, kind='stable')
    same = key[order[1:]] == key[order[:-1]]
    count, label = nm.components(len(t), order[:-1][same] // 3, order[1:][same] // 3)
    e, f = t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]
    cross = e[:, 0] * f[:, 1] - e[:, 1] * f[:, 0]
    area = np.bincount(label, np.abs(cross) / 2.0, count)
    t, cross = t[area[label] > ISLAND_CELLS], cross[area[label] > ISLAND_CELLS]
    up = cross < 0                                        # x right, z on: up is e x f < 0 in (x, z)
    return np.where(up[:, None, None], t, t[:, ::-1])


def tiles(h: np.ndarray, t: np.ndarray, lo: float = -HALF) -> list[dict]:
    """The network cut into import_navmesh.assemble_tiles' tiles."""
    mid = t.sum(axis=1) // (3 * TILE_CELLS)
    out = []
    for tz, tx in sorted({(int(b), int(a)) for a, b in mid}):
        mine = t[(mid[:, 0] == tx) & (mid[:, 1] == tz)]
        ids = mine[:, :, 1] * h.shape[0] + mine[:, :, 0]
        used, at = np.unique(ids, return_inverse=True)
        gz, gx = np.divmod(used, h.shape[0])
        x0, z0, side = lo + tx * TILE_CELLS * CELL, lo + tz * TILE_CELLS * CELL, TILE_CELLS * CELL
        y = h[gz, gx]
        out.append({'tx': tx, 'tz': tz, 'bmin': np.array([x0, y.min(), z0], '<f4'), 'bmax': np.array([x0 + side, y.max(), z0 + side], '<f4'),
                    'verts': np.stack([lo + gx * CELL, y, lo + gz * CELL], 1).astype('<f4'), 'polys': at.reshape(-1, 3).tolist()})
    return out


def bake(h: np.ndarray, donors: dict[str, bytes]) -> dict[str, bytes]:
    """The four files of both agent sizes over the corner heights h[z][x] (CELLS + 1 a side), scene metres."""
    if h.shape != (CELLS + 1, CELLS + 1) or not np.isfinite(h).all():
        raise ValueError(f'a place\'s navigation takes {CELLS + 1} x {CELLS + 1} heights')
    h = np.asarray(h, '<f4').astype(np.float64)
    files = {}
    for kind, large in KINDS:
        blocked = _grown(steep(h)) if large else steep(h)
        mesh = nm.assemble_tiles(tiles(h, network(h, blocked, TOLERANCE[large])), nm.BakeConfig(large=large).resolved())
        hkt = nm.hkt(donors[kind], mesh)
        meta = nvmd.sections(len(mesh.sections))
        if nm.verify(hkt) != mesh.total_faces or nvmd.verify_pair(hkt, meta) != mesh.total_faces:
            raise ValueError(f'{kind}: faces were lost on the way into the file')
        files[f'{kind}.HKT'], files[f'{kind}.NVMD'] = hkt, meta
    return files
