"""What covers a dug terrain piece: per sample of its underlay field, the lowest other ground over its own surface
(docs/destruct-format.md, the covers section; tools/make_destruct_data.py writes it, src/terrain_destruct.cpp reads it).

A blast digs a placed piece only where a ray shot down from over the blast (the top of its sphere: centre y + radius)
meets that piece first: ground of another terrain record lying over the piece there (a street block laid over the FMB
of IG_CRATER601 5.7 m above it, a bridge, a slab) takes the blast, and the piece under it stays as it is. Digging it
would be a crater nobody sees, its collision handed to a field under a road that still stands, a room event and the
leaf's vertex budget (kMaxVertices) spent on nothing. The run time cannot ask Havok for this: a ray meets cars, enemies
and buildings that fall at different moments on each machine of a room, and a crater must be the same function of the
map and the event everywhere. So it is measured here, once, from the installed MAD:

  * the grid is the piece's underlay field (map_underlay: model x = x0 + i sx, z = z0 + j sz), the dig grid itself;
  * the piece's surface at a sample is the highest of its own ground collision there (render = collision);
  * the other ground is every other terrain record of the map (mapb def type 3, not far-only: the FMB pieces and every
    .mdx block, dug or not), each placement's collision bodies brought into the piece's model space (the underlay's
    `_placed_around`); never the underlay bodies, nor buildings and props (a building's footprint digs, as hardness 3,
    once it is down; it falls at different moments on each machine);
  * a sample is covered when other ground lies more than COVER_MIN over the piece's surface there; its ceiling is the
    lowest such ground. COVER_MIN is the most any ground ever sinks (kMaxDepth, all blasts summed): ground that much
    over the piece stays over it whatever the room digs, in whatever order, so the cover is a fact of the installed
    map and the run time needs nothing but it and the event (cover by ground closer than that, the crater FMB a few
    decimetres over a street block, the street under it may come out once the FMB sinks: both are dug as before).

The run time (Covered) refuses a covered sample when its ceiling lies under the blast's sphere top (model y: centre +
radius): the ray from over the blast meets the other ground first. Under a bridge higher than that, the ground is dug.

  covers(hkt, records, pieces) -> {record: Cover}   the pure entry point (collision.hkt bytes, the map's terrain records)
"""
from __future__ import annotations

from dataclasses import dataclass, field

import numpy as np

import map_underlay

COVER_MIN = 1.0     # m other ground must lie over a piece's surface to cover it: kMaxDepth (src/terrain_destruct_logic.h)
CHUNK = 1_000_000   # (triangle, sample) pairs per step


@dataclass
class Cover:
    """The covered samples of one placement's field: res_x * res_z samples; runs (at = j * res_x + i0, ceilings of
    samples at .. at + len - 1, all in one row j), ascending."""
    res_x: int
    res_z: int
    runs: list[tuple[int, list[float]]] = field(default_factory=list)

    @property
    def samples(self) -> int:
        return sum(len(c) for _, c in self.runs)


def sample_heights(tri: np.ndarray, x0: float, z0: float, sx: float, sz: float, nx: int, nz: int):  # noqa: ANN201
    """(i, j, y) of every sample (x0 + i sx, z0 + j sz), 0 <= i < nx, 0 <= j < nz, inside a triangle (n, 3, 3) seen from
    above, y the triangle's height there; a sample on a shared edge comes once per triangle."""
    if not len(tri):
        return
    xs, zs = tri[:, :, 0], tri[:, :, 2]
    i0 = np.maximum(np.ceil((xs.min(1) - x0) / sx - 1e-9).astype(np.int64), 0)
    i1 = np.minimum(np.floor((xs.max(1) - x0) / sx + 1e-9).astype(np.int64), nx - 1)
    j0 = np.maximum(np.ceil((zs.min(1) - z0) / sz - 1e-9).astype(np.int64), 0)
    j1 = np.minimum(np.floor((zs.max(1) - z0) / sz + 1e-9).astype(np.int64), nz - 1)
    keep = (i1 >= i0) & (j1 >= j0)
    tri, i0, i1, j0, j1 = tri[keep], i0[keep], i1[keep], j0[keep], j1[keep]
    if not len(tri):
        return
    w = j1 - j0 + 1
    cnt = (i1 - i0 + 1) * w
    ends = np.cumsum(cnt)
    start = 0
    while start < len(cnt):
        base = ends[start - 1] if start else 0
        stop = max(start + 1, int(np.searchsorted(ends, base + CHUNK, side='right')))
        c = cnt[start:stop]
        k = np.repeat(np.arange(start, stop), c)
        off = np.arange(len(k)) - np.repeat(np.cumsum(c) - c, c)
        start = stop
        si = i0[k] + off // w[k]
        sj = j0[k] + off % w[k]
        px, pz = x0 + si * sx, z0 + sj * sz
        t = tri[k]
        ax, az = t[:, 0, 0], t[:, 0, 2]
        e1x, e1z = t[:, 1, 0] - ax, t[:, 1, 2] - az
        e2x, e2z = t[:, 2, 0] - ax, t[:, 2, 2] - az
        det = e1x * e2z - e2x * e1z
        ok = np.abs(det) > 1e-12
        det = np.where(ok, det, 1.0)
        u = ((px - ax) * e2z - e2x * (pz - az)) / det
        v = (e1x * (pz - az) - (px - ax) * e1z) / det
        inside = ok & (u >= -1e-9) & (v >= -1e-9) & (u + v <= 1 + 1e-9)
        y = t[:, 0, 1] + u * (t[:, 1, 1] - t[:, 0, 1]) + v * (t[:, 2, 1] - t[:, 0, 1])
        yield si[inside], sj[inside], y[inside]


def ceilings(own: list[np.ndarray], others, grid: tuple) -> tuple[np.ndarray, np.ndarray]:  # noqa: ANN001
    """(the piece's surface, the ceiling) per sample of `grid` (x0, z0, sx, sz, res_x, res_z), shape (res_x, res_z):
    the surface the highest of `own`'s triangles (-inf: none), the ceiling the lowest triangle of `others` (an iterable
    of triangle arrays) more than COVER_MIN over the surface (+inf: none, or no surface)."""
    x0, z0, sx, sz, rx, rz = grid
    top = np.full((rx, rz), -np.inf)
    for tri in own:
        for si, sj, y in sample_heights(tri, x0, z0, sx, sz, rx, rz):
            np.maximum.at(top, (si, sj), y)
    ceil = np.full((rx, rz), np.inf)
    for tri in others:
        for si, sj, y in sample_heights(tri, x0, z0, sx, sz, rx, rz):
            ok = y > top[si, sj] + COVER_MIN          # -inf + COVER_MIN: no surface, every y over it; dropped below
            np.minimum.at(ceil, (si[ok], sj[ok]), y[ok])
    ceil[~np.isfinite(top)] = np.inf
    return top, ceil


def runs_of(ceil: np.ndarray) -> list[tuple[int, list[float]]]:
    """The covered samples (finite ceilings) of a (res_x, res_z) grid as runs along x: (j * res_x + i0, ceilings)."""
    rx, rz = ceil.shape
    out: list[tuple[int, list[float]]] = []
    for j in range(rz):
        col = ceil[:, j]
        cov = np.isfinite(col)
        if not cov.any():
            continue
        edge = np.diff(np.concatenate([[False], cov, [False]]).astype(np.int8))
        for a, b in zip(np.flatnonzero(edge == 1), np.flatnonzero(edge == -1)):
            out.append((j * rx + int(a), [float(v) for v in col[a:b].astype(np.float32)]))
    return out


Record = tuple  # (model, mapb record, pos, rot): a terrain record of the map (def type 3, not far-only)


def covers(hkt: bytes, records: list[Record], pieces: set[int]) -> dict[int, Cover]:
    """Per mapb record in `pieces` (placements to dig, each its model's only one) with an underlay field in the
    collision.hkt `hkt`: its Cover (none when nothing covers it). `records`: every terrain record of the map."""
    import hkfile
    import hkheightfield
    tf = hkfile.read(hkt)
    if tf.find_root_variant('hknpPhysicsSceneData') is None:
        return {}                     # a classic hkp (2014 / 2015) collision: no underlay, nothing dug
    fields: dict[str, tuple] = {}
    for b in hkfile.Physics(tf).bodies():
        got = map_underlay.field_of(b.shape) if map_underlay.TAG in b.name else None
        if got is not None:
            r = hkheightfield.read(got[0])
            fields[b.name.split('.', 1)[0].lower()] = (got[1], got[2], r.sx, r.sz, *r.h.shape)
    if not fields:
        return {}
    shapes = map_underlay.Shapes(hkt)
    by_model: dict[str, list[int]] = {}
    for k, (name, item, _pos, _rot) in enumerate(shapes.bodies):
        if item and map_underlay.TAG not in name:
            by_model.setdefault(name.split('.', 1)[0].lower(), []).append(k)
    places: dict[str, list[Record]] = {}
    for r in records:
        if r[0] in by_model:
            places.setdefault(r[0], []).append(r)
    xforms = {m: map_underlay._transforms([(p, rot) for _, _, p, rot in pl]) for m, pl in places.items()}
    boxes: dict[int, np.ndarray] = {}

    def box(k: int) -> np.ndarray:
        if k not in boxes:
            pts = shapes.body(k)[0].reshape(-1, 3)
            lo, hi = pts.min(0), pts.max(0)
            boxes[k] = np.array([[x, y, z] for x in (lo[0], hi[0]) for y in (lo[1], hi[1]) for z in (lo[2], hi[2])])
        return boxes[k]
    # Every placed body's box corners in world space (w = box R_q^T + pos_q), once: a piece then hands to
    # `_placed_around` only the bodies one of whose placements comes near its grid (2026-12-01: every body of the map
    # for every dug piece was 3.6 M calls, 176 s of IG_2000MCITY601's 211). The test here is `_placed_around`'s own (the
    # box in the piece's model space reaching the grid's XZ rectangle), widened by map_underlay.NEAR_PAD for its
    # rounding: a body it drops yields nothing there, so the same triangles go on, the same ceilings come out. A big body
    # goes with its `Cells` (the underlay's: only its groups reaching the grid are transformed, the same triangles kept).
    owner_k: list[int] = []
    world: list[np.ndarray] = []
    for m in places:
        rots, poss = xforms[m]
        for k in by_model[m]:
            if len(shapes.body(k)[0]):
                world.append(np.einsum('ec,qdc->qed', box(k), rots) + poss[:, None, :])
                owner_k += [k] * len(rots)
    corners = np.concatenate(world) if world else np.zeros((0, 8, 3))
    owners = np.array(owner_k, dtype=np.int64)
    pad = map_underlay.NEAR_PAD
    cells: dict[int, map_underlay.Cells | None] = {}

    def cells_of(k: int) -> map_underlay.Cells | None:
        if k not in cells:
            tri = shapes.body(k)[0]
            cells[k] = map_underlay.Cells.of(tri) if len(tri) >= map_underlay.CELLS_FROM else None
        return cells[k]
    out: dict[int, Cover] = {}
    for model, rec, pos, rot in records:
        if rec not in pieces or model not in fields:
            continue
        grid = fields[model]
        x0, z0, sx, sz, rx, rz = grid
        own = [tri for k in by_model.get(model, []) for tri, mesh in [shapes.body(k)] if mesh and len(tri)]
        r_p, pos_p = map_underlay._rotation(rot), np.array(pos, dtype=np.float64)
        glo = np.array([x0, z0])
        ghi = np.array([x0 + (rx - 1) * sx, z0 + (rz - 1) * sz])
        local = np.einsum('ped,dk->pek', corners - pos_p, r_p)
        lo_, hi_ = local.min(1), local.max(1)
        near = set(owners[(hi_[:, 0] >= glo[0] - pad) & (lo_[:, 0] <= ghi[0] + pad)
                          & (hi_[:, 2] >= glo[1] - pad) & (lo_[:, 2] <= ghi[1] + pad)].tolist())

        def others():  # noqa: ANN202
            for m, pl in places.items():
                skip = next((n for n, r in enumerate(pl) if r[1] == rec), -1)
                for k in by_model[m]:
                    if k not in near:
                        continue
                    tri = shapes.body(k)[0]
                    if len(tri):
                        yield from map_underlay._placed_around(tri, box(k), *xforms[m], r_p, pos_p, glo, ghi, skip,
                                                                   cells_of(k))
        _top, ceil = ceilings(own, others(), grid)
        runs = runs_of(ceil)
        if runs:
            out[rec] = Cover(rx, rz, runs)
    return out


def covered(c: Cover | None, i: int, j: int, top: float) -> bool:
    """The run time's test (src/terrain_destruct_logic.h Covered): sample (i, j) has other ground under `top` (the blast's
    sphere top, model y) over it."""
    if c is None or not (0 <= i < c.res_x and 0 <= j < c.res_z):
        return False
    at = j * c.res_x + i
    for start, ceil in c.runs:
        if start <= at < start + len(ceil):
            return ceil[at - start] < top
    return False

