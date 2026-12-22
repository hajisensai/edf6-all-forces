"""Convex solids that follow the land battleship's mesh, and how far they are from it.

The hull used to be a row of 24 full-width slabs with one block for the whole superstructure: shots stopped metres in
front of the bow flare and went through the upper bridge. Here the mesh is rasterised, its closed inside filled, the
filled cells merged into runs, and each run wrapped in the convex hull of the plating it holds.
"""
import numpy as np
from scipy.ndimage import label
from scipy.spatial import ConvexHull, cKDTree

import hkshape
import landship_layout

CELL = np.array((3., 2.5, 6.))  # metres across, up and along the ship
RUN = (6, 4, 4)                   # most cells one solid spans on each axis: a long one bridges the hull's curves
VERTICES = 20
LIMIT = 1200                      # solids in one compound
SKIN = .06                        # thickness given to a single plate


def surface(positions, triangles, spacing=.4):
    return landship_layout.sample(positions, triangles, spacing)


def _fill(points):
    lo = points.min(axis=0) - CELL * 1.5
    size = np.ceil((points.max(axis=0) - lo) / CELL).astype(int) + 2
    index = np.floor((points - lo) / CELL).astype(int)
    shell = np.zeros(size, bool)
    shell[tuple(index.T)] = True
    regions, _ = label(~shell)
    return lo, index, shell, shell | (regions != regions[0, 0, 0])


def _merge(cells):
    left = cells.copy()
    boxes = []
    for x, y, z in zip(*np.nonzero(cells)):
        if not left[x, y, z]:
            continue
        end = [x + 1, y + 1, z + 1]
        for axis in (2, 0, 1):
            while end[axis] < left.shape[axis] and end[axis] - (x, y, z)[axis] < RUN[axis]:
                face = [slice(a, b) for a, b in zip((x, y, z), end)]
                face[axis] = end[axis]
                if not left[tuple(face)].all():
                    break
                end[axis] += 1
        left[x:end[0], y:end[1], z:end[2]] = False
        boxes.append(((x, y, z), tuple(end)))
    return boxes


def wrap(points):
    """The hull vertices of points that may all lie in one plate."""
    thick = np.concatenate([points] + [points + SKIN * np.eye(3)[axis] for axis in range(3)])
    corners = thick[ConvexHull(thick).vertices]
    return np.array(landship_layout.spread(corners, VERTICES))


def solids(points):
    """[vertices] of the convex pieces covering the mesh sampled by `points`."""
    origin, index, shell, cells = _fill(points)
    owner = np.full(cells.shape, -1)
    runs = _merge(cells)
    for i, (a, b) in enumerate(runs):
        owner[a[0]:b[0], a[1]:b[1], a[2]:b[2]] = i
    of = owner[tuple(index.T)]
    order = np.argsort(of, kind='stable')
    starts = np.searchsorted(of[order], np.arange(len(runs) + 1))
    corner = np.array([(i, j, k) for i in (0, 1) for j in (0, 1) for k in (0, 1)])
    result = []
    for i, (a, b) in enumerate(runs):
        held = points[order[starts[i]:starts[i + 1]]]
        inside = np.argwhere(~shell[a[0]:b[0], a[1]:b[1], a[2]:b[2]])
        if len(inside):
            held = np.concatenate((held, origin + ((inside[:, None] + a + corner).reshape(-1, 3)) * CELL))
        result.append(wrap(held))
    if len(result) > LIMIT:
        raise ValueError(f'{len(result)} collision solids for the hull')
    return result


def outside(points, pieces, reach=25.):
    """Distance from each point to the nearest solid (to its nearest face plane), 0 inside one. Infinite beyond
    `reach`."""
    best = np.full(len(points), np.inf)
    tree = cKDTree(points)
    for piece in pieces:
        planes = ConvexHull(piece).equations
        centre = (piece.min(0) + piece.max(0)) / 2
        near = np.array(tree.query_ball_point(centre, np.linalg.norm(np.ptp(piece, axis=0)) / 2 + reach), int)
        if len(near):
            best[near] = np.minimum(best[near], np.maximum((points[near] @ planes[:, :3].T + planes[:, 3]).max(1), 0.))
    return best


def skin(pieces, spacing=.8):
    """Points on the outer faces of a set of solids. A face against the next solid is inside the ship."""
    result = []
    for piece in pieces:
        hull = ConvexHull(piece)
        corners = piece[hull.simplices] + hull.equations[:, None, :3] * .05
        flat = corners.reshape(-1, 3)
        result.append(landship_layout.sample(flat, np.arange(len(flat)).reshape(-1, 3), spacing))
    points = np.concatenate(result)
    return points[outside(points, pieces, .5) > .01]


def error(points, pieces):
    """How the solids and the mesh disagree. `missing`: plating outside every solid, that shots pass through.
    `phantom`: solid skin with no plating near it, that stops shots in the air."""
    pieces = [np.asarray(p, float) for p in pieces]
    face = skin(pieces)
    face = face[np.random.default_rng(2).permutation(len(face))[:60000]]

    def row(d):
        return {'mean_m': round(float(d.mean()), 3), 'p95_m': round(float(np.percentile(d, 95)), 3),
                'max_m': round(float(d.max()), 3)}
    checked = points[np.random.default_rng(1).permutation(len(points))[:60000]]
    return {'missing': row(outside(checked, pieces)), 'phantom': row(cKDTree(points).query(face)[0]),
            'pieces': len(pieces)}


def convex(tf, point_sets, magic=0):
    children = [((0., 0., 0., 1.), (0., 0., 0.), hkshape.write_convex(tf, hkshape.convex_data(points)))
                for points in point_sets]
    return hkshape.write_compound(tf, children, user_data=magic)
