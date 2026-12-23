"""A real place's navigation mesh from its ground (docs/streamworld-data.md section 11).

The ground is a height field on the 4 m grid, so no voxel baker is needed: one right-triangulated irregular network over the
whole square is conforming by construction (no cracks, no T junctions). An edge is left whole where the ground at its middle is
within TOLERANCE of it, and at every middle below; what the levels add up to stays under twice that (tests/test_placenav.py). It covers +-HALF of the place, in sections of TILE_CELLS cells a side. Not in it:
  steep     a cell with a grade over 1 (45 degrees), and for the big agents the cells beside it;
  islands   ground no bigger than ISLAND_CELLS nothing leads to.
All of it is street (nvmd.STREET) and no face has many more than MAX_EDGES sides: a face costs the search about the square of
them, and it takes up to 10000 (docs/npc-navmesh-re.md section 8).
Water is walked in: every bed is at most 1.2 m down (pylib/worldsurface.py MAX_DEPTH_CM).

The buildings and trees of the place's PROPS are in it the way the stock's are in a stock map's: the ground under each is cut along
its outline (a building's own, else the hull its runtime obstacle has; grown by the agent's radius) and marked with a group of its
own, and a path pays the
group's toll to enter it (docs/aiworld-re.md). The group's record is the object's place in PROPS (src/streamworld_props.cpp); the
runtime opens it when the object falls (src/ai_obstacle.h Open). The stock's toll is the building's height; here it is never less
than the way round the row the building stands in, or a path would go through a low house that is long.

    bake(cells' corner heights, the place's PROPS table, donor hkt of each agent size, outlines) -> {'NAVMESH.HKT': bytes, ...}
"""
from __future__ import annotations

import numpy as np

import import_navmesh as nm
import nav_buildings
import nav_obstacles
import nvmd

CELL = 4.0
CELLS = 1024                 # a side: +-2048 m, the 4 x 4 blocks round the place
HALF = CELLS * CELL / 2.0
TILE_CELLS = 64              # 256 m a section
TOLERANCE = {False: 1.25, True: 2.0}    # m: the soldier-sized agents' mesh, the big ones'
ISLAND_CELLS = 24            # 384 m2
MAX_EDGES = 8                # sides of a face; the stock cities' have 3 to 5, 13 at the 99th percentile
THIN = 0.1                   # m: no face is cut into a piece thinner than this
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


def convex(shape) -> tuple[np.ndarray, ...]:  # noqa: ANN001 - shapely.Polygon
    """Convex rings (counter-clockwise, unclosed) that make up a polygon, triangles joined while what they make stays convex."""
    import shapely

    def whole(p) -> bool:  # noqa: ANN001
        return p.geom_type == 'Polygon' and not p.interiors and shapely.convex_hull(p).area - p.area < 1e-6
    out = []
    todo = [shape] if whole(shape) else list(shapely.constrained_delaunay_triangles(shape).geoms)
    while todo:
        at = todo.pop(0)
        while todo:
            beside = np.flatnonzero(shapely.length(shapely.intersection(at, np.array(todo))) > 1e-6)
            k = next((int(k) for k in beside if whole(shapely.union(at, todo[k]))), None)
            if k is None:
                break
            at = shapely.union(at, todo.pop(k))
        out.append(np.asarray(shapely.orient_polygons(at).exterior.coords)[:-1])
    return tuple(sorted(out, key=lambda r: -shapely.Polygon(r).area))


def grown(ring: np.ndarray, radius: float):  # noqa: ANN201 - shapely.Polygon
    """The ground nobody of `radius` gets onto round a wall along `ring`, without holes: a closed court is as shut as the walls
    round it. A footprint may cross itself (a lobe wound the other way is ground too), and GEOS may give a mitred outline a second
    piece inside the first: what grows from one ring is one piece, the largest's outside."""
    import shapely
    at = shapely.buffer(shapely.make_valid(shapely.Polygon(ring)), radius, join_style='mitre')
    return shapely.Polygon(max(shapely.get_parts(at), key=lambda p: p.area).exterior)


def buildings(table, h: np.ndarray, radius: float, lo: float = -HALF, outlines: dict | None = None) -> list[nav_buildings.Building]:
    """The objects of a PROPS table over the network's square as nav_obstacles.partition's buildings: `record` the object's place in
    the file, `hulls` its ground grown by the agent's `radius` in convex pieces, `height` its toll.

    outlines (building_plan.outlines): a building's own ring by where it stands. Its hull is only the box round it: with that cut
    out, the yard of an L is the building's ground, and a soldier in it gets a path through the wall he stands at (one out of a
    group's ground costs nothing)."""
    import shapely
    side = (h.shape[0] - 1) * CELL
    out, shapes = [], []
    for i, p in enumerate(table.props()):
        pts = np.asarray(table.templates[p.template].hull, np.float64).reshape(-1, 3)
        if len(pts) < 3:
            continue
        # src/streamworld_props.cpp HullOf.
        c, s = np.cos(p.yaw), np.sin(p.yaw)
        xz = np.stack([pts[:, 0] * c + pts[:, 2] * s + p.x, -pts[:, 0] * s + pts[:, 2] * c + p.z], 1)
        hull = shapely.MultiPoint(xz).convex_hull
        if hull.geom_type != 'Polygon' or hull.area < 0.05:
            continue
        lo_xz, hi_xz = xz.min(0), xz.max(0)
        if lo_xz.max() - radius >= lo + side or hi_xz.min() + radius <= lo:       # its ground (grown by the agent) wholly off the square
            continue
        own = (outlines or {}).get((round(p.x, 2), round(p.z, 2)))
        shape = grown(np.asarray(hull.exterior.coords) if own is None else own, radius)
        # Its middle may be off the square: the ground at the nearest of it then.
        row, col = (min(max(int((v - lo) / CELL + 0.5), 0), h.shape[0] - 1) for v in (p.z, p.x))
        base = float(h[row, col]) + p.dy
        top = float(pts[:, 1].max())
        out.append(nav_buildings.Building(i, base, max(top, 1.0), np.array([*lo_xz, 0.0]), np.array([*hi_xz, top]), convex(shape), (),
                                          np.eye(3), np.zeros(3)))
        shapes.append(shape)
    if out:
        # A row: buildings no agent of this size gets between. The way round one is at most half its outline.
        grounds = np.array(shapes)
        a, b = shapely.STRtree(grounds).query(grounds, predicate='intersects')
        count, row = nm.components(len(out), a, b)
        order = np.argsort(row, kind='stable')
        for part in np.split(order, np.searchsorted(row[order], np.arange(1, count))):
            row_ = shapely.union_all(grounds[part])
            around = max([float(shapely.convex_hull(row_).length), *(float(g.exterior.length) for g in shapely.get_parts(row_))]) / 2.0
            for k in part:
                out[k].height = max(out[k].height, around)
    return out


def divided(ring: np.ndarray, most: int = MAX_EDGES) -> list[list[int]]:
    """A convex ring (x, z), points along its sides allowed, as rings of `most` points at most: cut across from point to point, the
    shortest way that leaves neither part with over three quarters of them. A part no cut goes through without leaving a sliver
    stays as it is. Places in `ring`; a ring keeps its winding."""
    out, todo = [], [list(range(len(ring)))]
    while todo:
        p = todo.pop()
        k = len(p)
        if k <= most:
            out.append(p)
            continue
        x, z = ring[p].astype(np.float64).T
        turned = np.concatenate([[0.0], np.cumsum(x * np.roll(z, -1) - z * np.roll(x, -1))])
        i, j = np.triu_indices(k, 2)
        area = turned[j] - turned[i] + x[j] * z[i] - z[j] * x[i]              # twice that of i .. j
        length = np.hypot(x[i] - x[j], z[i] - z[j])
        sign = np.sign(turned[-1])
        ok = np.minimum(area * sign, (turned[-1] - area) * sign) > THIN * np.maximum(length, 1e-6)
        if not ok.any():
            out.append(p)
            continue
        larger = np.maximum(j - i + 1, k - (j - i) + 1)
        at = np.lexsort((length, np.where(larger > 0.75 * k, larger, 0), ~ok))[0]
        a, b = int(i[at]), int(j[at])
        todo += [p[a:b + 1], p[b:] + p[:a + 1]]
    return out


def divide(tile: dict) -> None:
    """The tile's faces, and the records they lie under, with MAX_EDGES sides."""
    records = tile.get('records')
    polys, owners = [], []
    for f, loop in enumerate(tile['polys']):
        for part in divided(np.asarray(tile['verts'])[loop][:, [0, 2]]):
            polys.append([loop[k] for k in part])
            owners.append(-1 if records is None else records[f])
    tile['polys'] = polys
    if records is not None:
        tile['records'] = np.asarray(owners, dtype='<i4')


def block(cut: list[dict], standing: list[nav_buildings.Building], cfg: nm.BakeConfig) -> bytes:
    """The tiles cut and marked under the buildings; the NVMD of the groups."""
    nav_obstacles.partition(cut, standing, 0.0, reach=np.inf)          # one ground, on however steep a slope the building stands
    nm.split_borders(cut, cfg)      # before: a wide face takes a point from every face across the section's side, hundreds along a town
    for t in cut:
        divide(t)
    tolls = {b.record: b.height for b in standing}
    used = sorted({int(v) for t in cut if 'records' in t for v in np.unique(t['records']) if v >= 0})
    meta, states = nvmd.obstacles(len(cut), {i: tolls[i] for i in used}, nvmd.STREET)
    for t in cut:
        records = t.pop('records', None)
        if records is not None:
            t['face_data'] = np.array([states.get(int(v), 1) for v in records], dtype='<i4')
    return meta


def bake(h: np.ndarray, table, donors: dict[str, bytes], outlines: dict | None = None) -> dict[str, bytes]:
    """The four files of both agent sizes over the corner heights h[z][x] (CELLS + 1 a side), scene metres."""
    if h.shape != (CELLS + 1, CELLS + 1) or not np.isfinite(h).all():
        raise ValueError(f'a place\'s navigation takes {CELLS + 1} x {CELLS + 1} heights')
    h = np.asarray(h, '<f4').astype(np.float64)
    files = {}
    for kind, large in KINDS:
        blocked = _grown(steep(h)) if large else steep(h)
        cfg = nm.BakeConfig(large=large).resolved()
        cut = tiles(h, network(h, blocked, TOLERANCE[large]))
        meta = block(cut, buildings(table, h, cfg.agent_radius, outlines=outlines), cfg)
        mesh = nm.assemble_tiles(cut, cfg)
        hkt = nm.hkt(donors[kind], mesh)
        nvmd.validate(meta, expected_sections=len(mesh.sections))
        if nm.verify(hkt) != mesh.total_faces or nvmd.verify_pair(hkt, meta) != mesh.total_faces:
            raise ValueError(f'{kind}: faces were lost on the way into the file')
        files[f'{kind}.HKT'], files[f'{kind}.NVMD'] = hkt, meta
    return files
