"""Which side of each triangle a model shows from outside: orthographic depth-buffered views of a triangle mesh from
directions all round it (the nearest triangle at each pixel), each pixel's triangle seen from its front (the side its
winding draws: cross(b - a, c - a), tools/cabin_view.py WINDING) or from its back.

The game culls back faces. A source drawn two-sided (a glTF material's doubleSided: every Sketchfab download's
material tools/prep_real_jets.py takes) may model a thin part (a fin, a canard, a strake's side) as one sheet, or turn
a sheet the wrong way: seen from the side the sheet's back is turned to, the game draws nothing there (a fin as a
stick). `seen_sides` finds them (prep_real_jets gives such a triangle its back face); `back_fraction` is the check.

    seen_sides(P, T) -> (front, back): per triangle, the pixels it is seen from its front / its back, every view summed
    back_fraction(P, T) -> [(direction, covered pixels, fraction of them showing a back face)]
"""
from __future__ import annotations

import numpy as np

PIXEL = 0.03     # m: a view's pixel (the thinnest part a view resolves; a fin's tip 0.1 m across is 3 pixels)
TIE = 0.002      # m: a back face no nearer than this to a front face at a pixel loses to it (two coinciding sheets
                 # turned opposite ways: the game draws the one turned to the eye)
CHUNK = 3_000_000   # candidate pixels a step tests at once (memory bound)


def directions(edges: bool = True) -> list[np.ndarray]:
    """The views: the 6 axes, the 8 corners and (edges) the 12 edge diagonals of a cube; each a unit vector the view
    looks along."""
    out = [(1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, -1, 0), (0, 0, 1), (0, 0, -1)]
    out += [(x, y, z) for x in (1, -1) for y in (1, -1) for z in (1, -1)]
    if edges:
        out += [(x, y, 0) for x in (1, -1) for y in (1, -1)] + [(x, 0, z) for x in (1, -1) for z in (1, -1)]
        out += [(0, y, z) for y in (1, -1) for z in (1, -1)]
    return [np.array(d, dtype=np.float64) / np.linalg.norm(d) for d in out]


def facing(P: np.ndarray, T: np.ndarray) -> np.ndarray:
    """Each triangle's unit normal on its drawn side."""
    n = np.cross(P[T[:, 1]] - P[T[:, 0]], P[T[:, 2]] - P[T[:, 0]])
    return n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-20)


def _frame(d: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    up = np.array([0.0, 1.0, 0.0]) if abs(d[1]) < 0.9 else np.array([1.0, 0.0, 0.0])
    u = np.cross(up, d)
    u /= np.linalg.norm(u)
    return u, np.cross(d, u)


def view(P: np.ndarray, T: np.ndarray, d: np.ndarray, back: np.ndarray, pixel: float = PIXEL) -> np.ndarray:
    """Looking along `d` (from far off at -d): the triangle nearest at each pixel (a flat array, -1 where none).
    `back` (per triangle: turned away from this view) puts a back face TIE behind a front face at the same depth."""
    u, v = _frame(d)
    A = np.stack([P @ u, P @ v, P @ d], 1)
    lo = A[:, :2].min(0)
    W, H = (np.ceil((A[:, :2].max(0) - lo) / pixel).astype(int) + 2)
    depth = np.full(W * H, np.inf)
    ids = np.full(W * H, -1, dtype=np.int64)
    tri = A[T]
    z0 = tri[:, :, 2] + np.where(back, TIE, 0.0)[:, None]
    xy = (tri[:, :, :2] - lo) / pixel
    bmin = np.floor(xy.min(1)).astype(np.int64)
    ext = (np.ceil(xy.max(1)).astype(np.int64) - bmin).max(1)
    a, b, c = xy[:, 0], xy[:, 1], xy[:, 2]
    den = (b[:, 1] - c[:, 1]) * (a[:, 0] - c[:, 0]) + (c[:, 0] - b[:, 0]) * (a[:, 1] - c[:, 1])
    flat = np.abs(den) < 1e-12                      # edge-on: covers no pixel
    den = np.where(flat, 1.0, den)
    k_lo = 0
    k = 1
    while k_lo <= int(ext.max(initial=0)):
        sel = np.flatnonzero((ext >= k_lo) & (ext <= k) & ~flat)
        if len(sel):
            g = np.arange(k + 1)
            gx, gy = (m.ravel() for m in np.meshgrid(g, g, indexing='ij'))
            for part in np.array_split(sel, len(sel) * len(gx) // CHUNK + 1):
                cx = bmin[part, 0, None] + gx[None]
                cy = bmin[part, 1, None] + gy[None]
                px, py = cx + 0.5, cy + 0.5
                ta, tb, tc = a[part], b[part], c[part]
                l1 = ((tb[:, 1] - tc[:, 1])[:, None] * (px - tc[:, 0, None])
                      + (tc[:, 0] - tb[:, 0])[:, None] * (py - tc[:, 1, None])) / den[part, None]
                l2 = ((tc[:, 1] - ta[:, 1])[:, None] * (px - tc[:, 0, None])
                      + (ta[:, 0] - tc[:, 0])[:, None] * (py - tc[:, 1, None])) / den[part, None]
                l3 = 1.0 - l1 - l2
                inside = (l1 >= 0) & (l2 >= 0) & (l3 >= 0) & (cx < W) & (cy < H)
                r, col = np.nonzero(inside)
                if not len(r):
                    continue
                zz = l1[r, col] * z0[part[r], 0] + l2[r, col] * z0[part[r], 1] + l3[r, col] * z0[part[r], 2]
                pix = cx[r, col] * H + cy[r, col]
                tid = part[r]
                o = np.lexsort((zz, pix))
                pix, zz, tid = pix[o], zz[o], tid[o]
                first = np.r_[True, pix[1:] != pix[:-1]]
                pix, zz, tid = pix[first], zz[first], tid[first]
                nearer = zz < depth[pix]
                depth[pix[nearer]] = zz[nearer]
                ids[pix[nearer]] = tid[nearer]
        k_lo, k = k + 1, k * 2
    return ids


def seen_sides(P: np.ndarray, T: np.ndarray, dirs: list[np.ndarray] | None = None,
               pixel: float = PIXEL) -> tuple[np.ndarray, np.ndarray]:
    """Per triangle, the pixels of all `dirs` views (directions()) showing it from its front, and from its back."""
    n = facing(P, T)
    front = np.zeros(len(T), dtype=np.int64)
    back = np.zeros(len(T), dtype=np.int64)
    for d in directions() if dirs is None else dirs:
        away = n @ d > 0
        ids = view(P, T, d, away, pixel)
        ids = ids[ids >= 0]
        seen_back = away[ids]
        back += np.bincount(ids[seen_back], minlength=len(T))
        front += np.bincount(ids[~seen_back], minlength=len(T))
    return front, back


def back_fraction(P: np.ndarray, T: np.ndarray, dirs: list[np.ndarray] | None = None,
                  pixel: float = PIXEL) -> list[tuple[np.ndarray, int, float, np.ndarray]]:
    """Per view: (direction, covered pixels, fraction showing a back face, the centres of the back faces seen)."""
    n = facing(P, T)
    out = []
    for d in directions() if dirs is None else dirs:
        away = n @ d > 0
        ids = view(P, T, d, away, pixel)
        ids = ids[ids >= 0]
        seen = away[ids]
        bad = np.unique(ids[seen])
        out.append((d, len(ids), float(seen.mean()) if len(ids) else 0.0, P[T[bad]].mean(1)))
    return out
