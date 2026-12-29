"""Clip convex walkable faces at destructible building footprints before stitching.

A building is a switchable blocker on the floor beneath it. Dropping all faces
that touch it would close adjacent streets, while baking a permanent hole would
leave it impassable after the destruction event. Preserve the boundary on both
sides of every cut so opening a group really does reconnect the floor.
"""
from __future__ import annotations

import math
import numpy as np


class Cutter:
    def __init__(self, tile: dict):
        self.points = tile['verts'].tolist()
        # A root edge may be cut more than once, in a different order on its two sides.
        self.roots = {}
        self.splits = {}

    def cut_edge(self, u, v, t):
        a, b = self.points[u], self.points[v]
        p = [a[i] + t * (b[i] - a[i]) for i in range(3)]
        root = self.roots.get((u, v), (min(u, v), max(u, v)))
        first, last = root
        start, end = self.points[first], self.points[last]
        axis = 0 if abs(start[0] - end[0]) > abs(start[2] - end[2]) else 2
        parts = self.splits.setdefault(root, (axis, [first, last]))[1]
        for i in parts:
            if abs(self.points[i][axis] - p[axis]) < 0.002:
                k = i
                break
        else:
            k = len(self.points)
            self.points.append(p)
            parts.append(k)
        # A reused endpoint still splits this side of the edge. Retain its
        # ancestry when the neighbour reaches the same points in another order.
        for i in (u, v):
            if i != k:
                self.roots[i, k] = self.roots[k, i] = root
        return k

    def conform(self, loop):
        if not self.splits:
            return loop
        result = []
        for u, v in zip(loop, loop[1:] + loop[:1]):
            result.append(u)
            info = self.splits.get(self.roots.get((u, v), (min(u, v), max(u, v))))
            if info:
                axis, parts = info
                a, b = self.points[u][axis], self.points[v][axis]
                inner = [i for i in parts if min(a, b) < self.points[i][axis] < max(a, b)]
                result.extend(sorted(inner, key=lambda i: self.points[i][axis], reverse=a > b))
        return result

    def clip(self, loop, planes):
        remaining = loop
        outside = []
        for nx, nz, c in planes:
            d = [nx*self.points[i][0] + nz*self.points[i][2] + c for i in remaining]
            if min(d) >= -0.002:
                continue
            if max(d) <= 0.002:
                return [loop], []
            inner, outer = [], []
            for j, v in enumerate(remaining):
                a, b = d[j-1], d[j]
                if (a < -0.002 and b > 0.002) or (b < -0.002 and a > 0.002):
                    mid = self.cut_edge(remaining[j-1], v, a/(a-b))
                    inner.append(mid)
                    outer.append(mid)
                if b >= -0.002:
                    inner.append(v)
                if b <= 0.002:
                    outer.append(v)
            if len(inner) < 3 or len(outer) < 3:
                return [loop], []
            outside.append(outer)
            remaining = inner
        return outside, remaining


def _planes(hull, radius):
    points = hull.tolist()
    if points[0] == points[-1]:
        points.pop()
    pairs = list(zip(points, points[1:] + points[:1]))
    area = sum(x*w-z*y for (x, z), (y, w) in pairs)
    if abs(area) < 0.05:
        return []
    planes = []
    for (x, z), (u, v) in pairs:
        length = math.hypot(u-x, v-z)
        if length < 1.e-5:
            continue
        scale = math.copysign(1./length, area)
        nx, nz = (z-v)*scale, (u-x)*scale
        planes.append((nx, nz, radius - nx*x - nz*z))
    return planes


def _collinear(verts, loops, owners):
    """A cut along an existing edge can round to a line at float32 precision.
    Dissolve just the zero-width strip, retaining all shared edge subdivisions.
    """
    if not loops:
        raise ValueError('no walkable faces after clipping the building footprint')
    offsets = np.cumsum([0] + [len(p) for p in loops[:-1]])
    a = verts[[i for p in loops for i in p]].astype(np.float64)
    b = verts[[i for p in loops for i in p[1:] + p[:1]]].astype(np.float64)
    areas = np.add.reduceat(a[:, 2]*b[:, 0] - a[:, 0]*b[:, 2], offsets)
    # Tile stitching can move a boundary by a float32 rounding unit. A
    # positive sliver narrower than that may be inverted by the final snap.
    longest = np.maximum.reduceat(np.hypot(a[:, 0]-b[:, 0], a[:, 2]-b[:, 2]), offsets)
    thin = areas <= 0.0002 * longest
    bad = np.flatnonzero(thin)
    if not len(bad):
        return loops, owners
    extra = {}
    for face in bad:
        poly = loops[face]
        xz = verts[poly][:, (0, 2)].astype(np.float64)
        axis = np.argmax(np.ptp(xz, axis=0))
        order = np.argsort(xz[:, axis])
        first, last = xz[order[0]], xz[order[-1]]
        dx, dz = last - first
        width = np.abs((xz[:, 0] - first[0])*dz - (xz[:, 1] - first[1])*dx)
        if np.any(width > .002 * math.hypot(dx, dz)):
            raise ValueError(f'building footprint inverted a non-degenerate face {face}')
        # Both sides now need the exact same chain of vertex IDs. A long edge
        # can be on either the street or the lot side of the vanished strip.
        rank = {poly[j]: i for i, j in enumerate(order)}
        for u, v in zip(poly, poly[1:] + poly[:1]):
            i, j = rank[u], rank[v]
            if abs(i-j) > 1:
                mid = [poly[order[k]] for k in range(i+1 if i<j else i-1, j, 1 if i<j else -1)]
                extra[u, v] = mid
                extra[v, u] = mid[::-1]
    kept, records = [], []
    for loop, owner, remove in zip(loops, owners, thin):
        if remove:
            continue
        ring = []
        for u, v in zip(loop, loop[1:] + loop[:1]):
            ring.append(u)
            ring.extend(extra.get((u, v), ()))
        kept.append(list(dict.fromkeys(ring)))
        records.append(owner)
    return kept, records


def _weld_once(verts, loops, owners):
    """Weld sub-millimetre cuts through the whole tile, including the adjoining face."""
    start = np.array([v for p in loops for v in p])
    end = np.array([v for p in loops for v in p[1:] + p[:1]])
    delta = verts[start] - verts[end]
    short = np.flatnonzero(np.sum(delta*delta, axis=1) < 0.002**2)
    if not len(short):
        return loops, owners
    alias = {}

    def root(i):
        while i in alias:
            i = alias[i]
        return i

    for edge in short:
        a, b = root(int(start[edge])), root(int(end[edge]))
        if a != b:
            alias[max(a, b)] = min(a, b)
    kept, records = [], []
    for loop, owner in zip(loops, owners):
        poly = list(dict.fromkeys(map(root, loop)))
        if len(poly) >= 3:
            kept.append(poly)
            records.append(owner)
    return kept, records


def _weld(verts, loops, owners):
    # Dissolving a strip can make coincident endpoints adjacent. Each pass
    # with work removes a face or a vertex ID. Revisit only those tiles.
    while True:
        if not loops:
            raise ValueError('no walkable faces remain in navigation tile')
        cleaned, records = _weld_once(verts, loops, owners)
        after, records = _collinear(verts, cleaned, records)
        if after is loops:
            return after, records
        if len(after) >= len(loops) and sum(map(len, after)) >= sum(map(len, loops)):
            raise ValueError('building cut did not reduce a degenerate navigation face')
        loops, owners = after, records


def _partition_tile_native(lib, tile, ids, shapes, boxes_arr, reach):
    import ctypes
    import itertools
    verts = np.ascontiguousarray(tile['verts'], dtype='<f4')
    loops = tile['polys']
    n_polys = len(loops)
    counts = np.fromiter((len(p) for p in loops), dtype='<i4', count=n_polys)
    starts = np.empty(n_polys, dtype='<i4')
    if n_polys:
        starts[0] = 0
        if n_polys > 1:
            np.cumsum(counts[:-1], out=starts[1:])
    poly_verts = np.fromiter(itertools.chain.from_iterable(loops), dtype='<i4', count=int(counts.sum()))

    n_obs = len(ids)
    obs_records = np.empty(n_obs, dtype='<i4')
    obs_y = np.empty(n_obs, dtype='<f8')
    obs_boxes = np.ascontiguousarray(boxes_arr[ids], dtype='<f8')
    obs_pstarts = np.empty(n_obs, dtype='<i4')
    obs_pcounts = np.empty(n_obs, dtype='<i4')
    plane_list = []
    cur = 0
    for k, oi in enumerate(ids):
        rec, y, planes = shapes[int(oi)]
        obs_records[k] = rec
        obs_y[k] = y
        obs_pstarts[k] = cur
        obs_pcounts[k] = len(planes)
        plane_list.extend(planes)
        cur += len(planes)
    planes_arr = np.ascontiguousarray(plane_list, dtype='<f8').reshape(-1, 3)

    out_size = ctypes.c_size_t(0)
    ptr = lib.edf6_nav_partition_tile(
        verts.ctypes.data, ctypes.c_int32(len(verts)),
        poly_verts.ctypes.data, starts.ctypes.data, counts.ctypes.data, ctypes.c_int32(n_polys),
        obs_records.ctypes.data, obs_y.ctypes.data, obs_boxes.ctypes.data,
        obs_pstarts.ctypes.data, obs_pcounts.ctypes.data, planes_arr.ctypes.data,
        ctypes.c_int32(n_obs), ctypes.c_double(reach), ctypes.byref(out_size),
    )
    if not ptr or out_size.value == 0:
        return False
    try:
        raw = ctypes.string_at(ptr, out_size.value)
    finally:
        lib.edf6_nav_clip_free(ptr)
    nv, np_out, tpv = np.frombuffer(raw, dtype='<i4', count=3)
    off = 12
    out_verts = np.frombuffer(raw, dtype='<f4', count=int(nv) * 3, offset=off).reshape(int(nv), 3).copy()
    off += int(nv) * 12
    out_owners = np.frombuffer(raw, dtype='<i4', count=int(np_out), offset=off).tolist()
    off += int(np_out) * 4
    out_counts = np.frombuffer(raw, dtype='<i4', count=int(np_out), offset=off).tolist()
    off += int(np_out) * 4
    out_pv = np.frombuffer(raw, dtype='<i4', count=int(tpv), offset=off).tolist()
    output = []
    cursor = 0
    for c in out_counts:
        output.append(out_pv[cursor:cursor + c])
        cursor += c
    tile['verts'] = out_verts
    tile['polys'], owners = _weld(tile['verts'], output, out_owners)
    tile['records'] = np.asarray(owners, dtype='<i4')
    return True


def partition(tiles, buildings, radius, reach=2.):
    """Cut the tiles at the buildings' footprints grown by `radius`; tile['records'] names the building each face lies under
    (-1: none). Only faces within `reach` m of a building's base are its floor (a bridge's deck and the street under it)."""
    import edf6native
    boxes, shapes = [], []
    if not math.isfinite(radius) or radius < 0:
        raise ValueError('invalid navigation clearance')
    for b in buildings:
        if (not isinstance(b.record, (int, np.integer)) or not 0 <= b.record <= 0x7fffffff
                or not math.isfinite(b.height) or b.height <= 0 or not math.isfinite(b.base_y)):
            raise ValueError('invalid building placement for navigation')
        for hull in b.hulls:
            if hull.ndim != 2 or hull.shape[1] != 2 or len(hull) < 3 or not np.isfinite(hull).all():
                raise ValueError(f'invalid building footprint at MAPB record {b.record}')
            planes = _planes(hull, radius)
            if len(planes) < 3:
                continue
            x0, z0 = hull.min(axis=0) - radius
            x1, z1 = hull.max(axis=0) + radius
            boxes.append((x0, z0, x1, z1))
            shapes.append((b.record, b.base_y, planes))
    if not boxes:
        return
    boxes_arr = np.asarray(boxes, dtype='<f8')
    x0, z0, x1, z1 = boxes_arr.T
    lib = edf6native.lib()
    for tile in tiles:
        verts, loops = tile['verts'], tile['polys']
        low, high = verts.min(axis=0), verts.max(axis=0)
        ids = np.flatnonzero((x0 < high[0]) & (x1 > low[0]) & (z0 < high[2]) & (z1 > low[2]))
        if not len(ids):
            continue
        if lib is not None:
            _partition_tile_native(lib, tile, ids, shapes, boxes_arr, reach)
            continue
        flat = np.array([v for loop in loops for v in loop])
        starts = np.cumsum([0] + [len(p) for p in loops[:-1]])
        lo = np.minimum.reduceat(verts[flat], starts, axis=0)
        hi = np.maximum.reduceat(verts[flat], starts, axis=0)
        cutter = Cutter(tile)
        parts = {}
        for i in ids:
            record, y, planes = shapes[i]
            hits = np.flatnonzero((hi[:, 0] > x0[i]) & (lo[:, 0] < x1[i]) &
                                  (hi[:, 2] > z0[i]) & (lo[:, 2] < z1[i]) &
                                  (lo[:, 1] <= y + reach) & (hi[:, 1] >= y - reach))
            for face in hits:
                split = []
                for loop, owner in parts.get(face, [(loops[face], -1)]):
                    if owner >= 0:
                        split.append((loop, owner))
                        continue
                    outside, inside = cutter.clip(loop, planes)
                    split.extend((p, -1) for p in outside)
                    if inside:
                        split.append((inside, record))
                parts[face] = split
        if not parts:
            continue
        output, owners = [], []
        for face, original in enumerate(loops):
            for loop, owner in parts.get(face, [(original, -1)]):
                output.append(cutter.conform(loop))
                owners.append(owner)
        tile['verts'] = np.asarray(cutter.points, dtype='<f4')
        tile['polys'], owners = _weld(tile['verts'], output, owners)
        tile['records'] = np.asarray(owners, dtype='<i4')
