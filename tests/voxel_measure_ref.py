"""What native/voxel_measure.cpp measures, in numpy and scipy: its reference (tests/test_voxel_bake.py has both measure the same
buildings). measure(grid, tri, others): what voxel_check.measured gives."""
from __future__ import annotations

import numpy as np

import voxel_bake as vb
import voxel_recipe as vr

SPARE = [(a, b, c) for a in (24, -24) for b in (24, -24) for c in (24, -24)]     # 1/256 m


def measure(grid: vr.Grid, tri: np.ndarray, others: np.ndarray | None = None) -> dict:
    ways, bare = ways_and_bare(grid, Drawn(grid, tri, others))
    made_of = vb.solids(grid)
    return {'ways': ways, 'bare': bare, 'off': off_surface(grid, made_of, tri, others)}


def points(tri: np.ndarray, step: float):  # noqa: ANN201
    """Points on the triangles (float [n, 3], 1/256 m) in lots, none further than `step` along two sides from the next."""
    a, b, c = (tri[:, k].astype(np.float64) for k in range(3))
    sides = np.stack([np.abs(b - c).max(1), np.abs(c - a).max(1), np.abs(a - b).max(1)], 1)
    first, at = sides.argmax(1), np.arange(len(tri))            # from the corner between the two shorter sides
    p, q, r = (tri[at, (first + k) % 3].astype(np.float64) for k in range(3))
    nq, nr = (np.maximum(1, np.ceil(np.abs(v - p).max(1) / step)).astype(int) for v in (q, r))
    order = np.lexsort((nr, nq))
    for lot in np.split(order, np.flatnonzero(np.diff(nq[order]) | np.diff(nr[order])) + 1):
        if not len(lot):
            continue
        n, m = int(nq[lot[0]]), int(nr[lot[0]])
        u, v = (g.ravel() for g in np.meshgrid(np.arange(n + 1) / n, np.arange(m + 1) / m, indexing='ij'))
        # past the third side: on it
        over = np.maximum(u + v, 1)
        u, v = u / over, v / over
        size = max(1, 200000 // len(u))
        for k in range(0, len(lot), size):
            t = lot[k:k + size]
            # a corner on the plane between two cells stays on it: floats leave it a hair short of the cell it is in
            yield np.round((p[t, None] + (q - p)[t, None] * u[None, :, None] + (r - p)[t, None] * v[None, :, None]).reshape(-1, 3), 6)


def heights(tri: np.ndarray, first: np.ndarray, step: np.ndarray, size: tuple[int, int]) -> np.ndarray:
    """How high the highest triangle (corners x, z, height) is at each of size[0] x size[1] places: `first`, then every `step`;
    by x + z * size[0]; -inf without any."""
    out = np.full(size[0] * size[1], -np.inf)
    t = tri.astype(np.float64)
    low = np.maximum(np.ceil((t[:, :, :2].min(1) - first) / step), 0).astype(np.int64)
    high = np.minimum(np.floor((t[:, :, :2].max(1) - first) / step), np.array(size) - 1).astype(np.int64)
    a, ab, ac = t[:, 0], t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]
    area = ab[:, 0] * ac[:, 1] - ab[:, 1] * ac[:, 0]
    count = np.maximum(high - low + 1, 0)
    many = np.where(area != 0, count[:, 0] * count[:, 1], 0)
    for lot in np.array_split(np.flatnonzero(many), max(1, int(many.sum()) // 2000000)):
        i = np.repeat(lot, many[lot])
        n = np.arange(len(i)) - np.repeat(np.cumsum(many[lot]) - many[lot], many[lot])
        x, z = low[i, 0] + n % count[i, 0], low[i, 1] + n // count[i, 0]
        px, pz = first[0] + x * step[0] - a[i, 0], first[1] + z * step[1] - a[i, 1]
        u, v = (px * ac[i, 1] - pz * ac[i, 0]) / area[i], (pz * ab[i, 0] - px * ab[i, 1]) / area[i]
        on = (u >= 0) & (v >= 0) & (u + v <= 1)
        y = a[i, 2] + u * ab[i, 2] + v * ac[i, 2]
        np.maximum.at(out, (x + z * size[0])[on], y[on])
    return out


class Drawn:
    """What the model draws where: by cell, by cell with 3/32 m to spare (a nick may lie between the points)."""

    def __init__(self, grid: vr.Grid, tri: np.ndarray, others: np.ndarray | None = None) -> None:
        shape = grid.cells.shape
        self.cell, self.near = np.zeros(shape, bool), np.zeros(shape, bool)
        self.grid, self.tri, self.others = grid, tri, others
        self.bares: int | None = None                           # ways_and_bare's, the same whatever else stands there
        cell, most = np.array(grid.cell, np.float64), np.array((shape[2], shape[0], shape[1]))
        for p in points(tri, min(grid.cell) / 4):
            at = (p - grid.origin) / cell
            for mask, off in ((self.cell, 0), *((self.near, np.array(s)) for s in SPARE)):
                k = np.clip(np.floor(at + off / cell).astype(np.int64), 0, most - 1)
                mask[k[:, 1], k[:, 2], k[:, 0]] = True
        self.near |= self.cell

    def bare(self, solid: np.ndarray) -> int:
        """The cells something is drawn in that have no matter in them or the 26 round them. What lies just on the plane
        between two cells is in both: it is bare if neither has any (the tip of a plan's corner, one cell from its wall)."""
        from scipy import ndimage as nd
        by = nd.binary_dilation(solid, np.ones((3, 3, 3), bool))
        doubt = self.cell & ~by
        if not doubt.any():
            return 0
        cell, (y, z, x) = np.array(self.grid.cell, np.float64), solid.shape
        most, out = np.array((x, y, z)) - 1, np.zeros(solid.shape, bool)
        for p in points(self.tri, min(self.grid.cell) / 4):
            at = (p - self.grid.origin) / cell
            up = np.clip(np.floor(at).astype(np.int64), 0, most)
            kept = doubt[up[:, 1], up[:, 2], up[:, 0]]
            up, low = up[kept], np.clip(np.ceil(at[kept]).astype(np.int64) - 1, 0, most)
            some = np.zeros(len(up), bool)
            for k in np.ndindex(2, 2, 2):
                c = np.where(k, low, up)
                some |= by[c[:, 1], c[:, 2], c[:, 0]]
            up = up[~some]
            out[up[:, 1], up[:, 2], up[:, 0]] = True
        return int(np.count_nonzero(out))

    def ways(self, parts: int, whole: bool) -> np.ndarray:
        """The cells somebody 1 m wide and 1.75 m high gets to from outside, looked for with cells in `parts` a side. What
        stops them is every surface there, the parts' that stay the stock's too. Of a gap just as wide as they are the parts at
        both ends may have a surface in them: with one part less than their size none is overlooked, but some narrower gaps
        are taken too; `whole`: those through which all of them goes."""
        from scipy import ndimage as nd
        cell, (y, z, x) = np.array(self.grid.cell, np.float64), self.cell.shape
        most = np.array((x, y, z)) * parts
        box = [max(1, int(np.ceil(m * vr.UNIT * parts / cell[k])) - (not whole)) for m, k in ((1.75, 1), (1., 2), (1., 0))]
        wall = np.zeros((y * parts + box[0], z * parts + 2 * box[1], x * parts + 2 * box[2]), np.uint8)
        for tri in (self.tri, self.others):
            for p in points(tri, min(self.grid.cell) / parts / (4 if whole else 2)) if tri is not None and len(tri) else ():
                k = np.floor((p - self.grid.origin) / cell * parts).astype(np.int64)
                k = k[((k >= 0) & (k < most)).all(1)]
                wall[k[:, 1], k[:, 2] + box[1], k[:, 0] + box[2]] = 1
        free = nd.maximum_filter(wall, box, origin=[-(b // 2) for b in box], mode='constant', cval=1) == 0     # by the box's low corner
        lots, _ = nd.label(free)
        swept = nd.maximum_filter((lots == lots[-box[0], 0, 0]).view(np.uint8), box, origin=[(b - 1) // 2 for b in box], mode='constant', cval=0)
        swept = swept[:y * parts, box[1]:box[1] + z * parts, box[2]:box[2] + x * parts] != 0
        return swept.reshape(y, parts, z, parts, x, parts).any((1, 3, 5))


def ways_and_bare(grid: vr.Grid, drawn: Drawn) -> tuple[int, int]:
    solid = grid.cells & vr.MATERIAL != 0
    if drawn.bares is None:
        drawn.bares = drawn.bare(solid)
    bare = drawn.bares
    made = solid & ~drawn.near
    if not made.any():
        return 0, bare
    parts = max(2, -(-max(grid.cell) * 4 // vr.UNIT))           # quarters of a metre, or finer
    made &= drawn.ways(parts, False)
    if made.any():                                              # is the gap that wide?
        made &= drawn.ways(2 * parts, True)
    return int(np.count_nonzero(made)), bare


def _seen(tri: np.ndarray, axis: int, way: int) -> np.ndarray:
    """Triangles as `heights` has them: the two other axes, and how near they are along +axis or -axis."""
    out = tri[:, :, [k for k in range(3) if k != axis] + [axis]].astype(np.float64)
    out[:, :, 2] *= way
    return out


def _sides(boxes: np.ndarray, axis: int, way: int) -> np.ndarray:
    """The boxes' sides (low x y z, high x y z) that look along +axis or -axis, the same way."""
    u, v = (k for k in range(3) if k != axis)
    b = boxes.astype(np.float64)
    near = b[:, 3 + axis] if way > 0 else -b[:, axis]
    p, q, r, s = (np.stack([b[:, i], b[:, j], near], 1) for i, j in ((u, v), (u + 3, v), (u + 3, v + 3), (u, v + 3)))
    return np.concatenate([np.stack([p, q, r], 1), np.stack([p, r, s], 1)])


def _along(axis: int, way: int) -> np.ndarray:
    out = np.ones(3)
    out[axis] = way
    return out


def _faces(slabs: np.ndarray) -> np.ndarray:
    """The slabs' sides, all of them, as triangles [n, 3, 3]."""
    out = [np.zeros((0, 3, 3))]
    for n in np.unique(slabs[:, 2]):
        s = slabs[slabs[:, 2] == n]
        near = s[:, 4:4 + 3 * n].reshape(-1, n, 3).astype(np.float64)
        far = near.copy()
        far[np.arange(len(s)), :, s[:, 1]] += s[:, 3, None]
        for c in range(2, n):
            out += [side[:, [0, c - 1, c]] for side in (near, far)]
        for c in range(n):
            d = (c + 1) % n
            out += [np.stack([near[:, c], near[:, d], far[:, d]], 1), np.stack([near[:, c], far[:, d], far[:, c]], 1)]
    return np.concatenate(out)


OFF = 256                               # further off than that (1/256 m) is one lot; the last lot: missed
NEAR = .05 * vr.UNIT                     # plan §11
PLACES = ((.29, .61), (.77, .13))       # in every cell's side


def off_surface(grid: vr.Grid, made_of: tuple[np.ndarray, np.ndarray], tri: np.ndarray, others: np.ndarray | None) -> dict[str, np.ndarray]:
    """How far what voxel_bake.solids gives is from the surface that is drawn (module's text), as counts by 1/256 m from -OFF to OFF."""
    out = {f'{w} {k}': np.zeros(2 * OFF + 2, np.int64) for w in ('top', 'side') for k in ('flat', 'other')}
    cell, origin = np.array(grid.cell, np.float64), np.array(grid.origin, np.float64)
    boxes, askew = made_of[0][:, 1:], _faces(made_of[1])
    every = np.concatenate([tri, others]).astype(np.float64) if others is not None and len(others) else tri.astype(np.float64)
    stops = np.concatenate([_sides(boxes, a, w)[:, :, np.argsort([k for k in range(3) if k != a] + [a])] * _along(a, w)
                            for a in range(3) for w in (1, -1)] + [askew])
    for axis, way in ((1, 1), (0, 1), (0, -1), (2, 1), (2, -1)):
        k = [a for a in range(3) if a != axis]
        size = (grid.size[k[0]], grid.size[k[1]])
        own, made = _seen(tri, axis, way), np.concatenate([_sides(boxes, axis, way), _seen(askew, axis, way)])
        rest = _seen(others, axis, way) if others is not None and len(others) else None
        for place in PLACES:
            def at(t: np.ndarray, u: float = 0, v: float = 0) -> np.ndarray:
                return heights(t, origin[k] + cell[k] * (place[0] + u, place[1] + v), cell[k], size)  # noqa: B023
            drawn, got = at(own), at(made)
            near = np.array([at(own, *d) for d in ((.06, 0), (-.06, 0), (0, .06), (0, -.06))])
            nearest = drawn if rest is None else np.maximum(drawn, at(rest))    # a part of the stock's before it
            on = np.isfinite(drawn)
            drawn, got, near, nearest = drawn[on], got[on], near[:, on], nearest[on]
            with np.errstate(invalid='ignore'):
                flat = (np.abs(near - drawn) < .0025 * cell[k][[0, 0, 1, 1]][:, None] + .02).all(0)
            place_ = np.zeros((len(drawn), 3))
            place_[:, k[0]] = origin[k[0]] + cell[k[0]] * (np.flatnonzero(on) % size[0] + place[0])
            place_[:, k[1]] = origin[k[1]] + cell[k[1]] * (np.flatnonzero(on) // size[0] + place[1])
            for kind, some, low, high in (('flat', flat, drawn, nearest), ('other', ~flat, np.minimum(near.min(0), drawn), np.maximum(near.max(0), nearest))):
                g, low, high, where = got[some], low[some], high[some], place_[some]
                with np.errstate(invalid='ignore'):             # nothing met beside where nothing is drawn: as it should be
                    d = np.where(g > high, g - high, np.where(g < low, g - low, 0))
                for m, height, these in ((d > NEAR, g, every), (d < -NEAR, drawn[some], stops)):    # beside it?
                    at_ = where[m]
                    at_[:, axis] = height[m] * way
                    d[m] = np.sign(d[m]) * np.minimum(np.abs(d[m]), _nearest(at_, these, NEAR))
                lot = np.where(np.isinf(d), 2 * OFF + 1, np.clip(np.rint(np.nan_to_num(d)), -OFF, OFF).astype(np.int64) + OFF)
                out[f'{"top" if axis == 1 else "side"} {kind}'] += np.bincount(lot, minlength=2 * OFF + 2)
    return out


def _nearest(at: np.ndarray, tri: np.ndarray, most: float) -> np.ndarray:
    """How far each of the points [n, 3] is from the nearest of the triangles; inf: further than `most`."""
    out = np.full(len(at), np.inf)

    def split(points_: np.ndarray, tris: np.ndarray, low: np.ndarray, high: np.ndarray, axes: tuple[int, ...]) -> None:
        if not axes:                                            # few of both
            for i in points_:
                near = tris[((low <= at[i]) & (high >= at[i])).all(1)]
                if len(near) and (d := _distance(at[i], near)) <= most:
                    out[i] = d
            return
        tile = np.floor(at[points_, axes[0]] / 512)
        for n in np.unique(tile):
            some = (low[:, axes[0]] < (n + 1) * 512) & (high[:, axes[0]] >= n * 512)
            split(points_[tile == n], tris[some], low[some], high[some], axes[1:])

    if len(at) and len(tri):
        split(np.arange(len(at)), tri, tri.min(1) - most, tri.max(1) + most, (1, 0, 2))
    return out


def _distance(p: np.ndarray, tri: np.ndarray) -> float:
    """From a point to the nearest of the triangles: to their planes where it is over them, to their sides."""
    best = np.inf
    for k in range(3):
        a, d = tri[:, k], tri[:, (k + 1) % 3] - tri[:, k]
        along = np.clip(((p - a) * d).sum(1) / np.maximum((d * d).sum(1), 1e-9), 0, 1)
        best = min(best, float(np.linalg.norm(a + along[:, None] * d - p, axis=1).min()))
    n = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
    size = np.linalg.norm(n, axis=1)
    over = size > 1e-9
    for k in range(3):
        d = tri[:, (k + 1) % 3] - tri[:, k]
        over &= (np.cross(d, p - tri[:, k]) * n).sum(1) >= 0
    if over.any():
        best = min(best, float((np.abs(((p - tri[over, 0]) * n[over]).sum(1)) / size[over]).min()))
    return best
