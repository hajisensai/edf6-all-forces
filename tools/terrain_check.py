"""Offline terrain check of one map: collision.hkt (in <map>.MAD) against the rendered terrain pieces (no game run).

For a map it reports, as a structured `MapReport`:
- holes:        open collision edges inside the terrain whose outward side has no surface (units fall through);
- steps:        open collision edges whose neighbour surface does not continue the edge's triangle within `step` m
                (a seam that does not meet: a lip or a slot);
- missing:      terrain pieces (mapb def type 3, not far-only) with no collision body at all;
- miss_frac:    per piece, the share of rendered ground with no collision on its vertical (render without collision);
- above_frac:   per piece, the share of rendered ground >= `above` m above the collision (units stand sunk into it);
- nonmanifold:  collision edges shared by more than two triangles.

Collision: the Havok 2020 tagfile's hknpCompressedMeshShape bodies (compounds walked), each terrain piece's bodies
(`<stem>.<node>`) placed by every record of the piece. Open edges are found after welding vertices within 1 cm (8 offset
grids, so nearby vertices on either side of a grid line still weld), on the union of all pieces: a seam between two
pieces that shares vertices is closed. An open edge on the union's outer XZ box, or with no surface within `BORDER` m
outward, is the map's border; the rest are probed: a vertical ray `PROBE` m outward of the edge, at the height the
edge's own triangle continues to, finds the nearest surface (none = hole; off by more than `step` = step).

Render: <STEM>.FMB, else <stem>.mdb in the map's RAB; only opaque meshes (alpha / clip / water / far-map shaders are
decals, grass cards and water, which no collision is expected under), only upward-facing vertices (normal y >= 0.3).

As a library: `check_map(name, reader, limits, decor)`; `reader(file_name) -> bytes | None` reads 'X.MAD', 'X.MAC',
'X.RAB', 'STEM.FMB' (helpers: stock_reader / dir_reader / dict_reader). `report.ok` / `report.problems()` judge it
against `Limits`. As a tool:  py -3.12 -I tools/terrain_check.py [--dir FOLDER] [MAP ...]
(stock maps are read from the game's Chunk02.cpk, never Mods/; converted maps from Mods/MAP or --dir).
"""
from __future__ import annotations

import argparse
import itertools
import math
import os
import struct
import sys
import time
from dataclasses import dataclass, field
from typing import Callable, Iterable

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import bigmap  # noqa: E402
import fmb  # noqa: E402
import gamedir  # noqa: E402
import hkcms  # noqa: E402
import hktag  # noqa: E402
import mdb  # noqa: E402

STOCK = ['IG_HEIGEN601', 'IG_HEIGEN507', 'IG_SANGAKU506', 'IG_TERRACEMOUNTAIN', 'IG_MOUNTAINVILLAGE',
         'NW_DANTI01', 'NW_KOUSOUBLD601']
MOD41 = ['SK_HEIGEN02', 'SK_SANGAKU01']
MODXM = ['XM_DLC_FRANCE', 'XM_STORY_JAPAN']
MAX_SAMPLES = 400_000
UP_NY = 0.3          # render vertices / collision triangles whose normal y is below this (walls, cliffs) are not ground
WELD = 0.02          # weld cell; vertices closer than half of it on every axis weld
PROBE = 0.03         # how far outward of an open edge the crack probe looks
BORDER = 2.0         # an open edge with no surface this far outward is the map's border, not a hole
RIM = 0.5            # open edges this close to the union's XZ box are the border
SEAM_DROP = 0.05     # a wall meets an open edge when a level segment this far under the edge, from SEAM_BACK m inward
SEAM_BACK = 0.05     # to SEAM_REACH m outward, crosses it
SEAM_REACH = 0.1
SEED = 1
NOT_OPAQUE = ('Clip', 'Alpha', 'Water', 'FarMap')

Reader = Callable[[str], 'bytes | None']


@dataclass(frozen=True)
class Limits:
    step: float = 0.1            # seam mismatch that counts as a step
    above: float = 0.3           # render above collision by this much counts as "above"
    max_holes: int = 0
    max_steps: int = 0
    max_missing: int = 0
    max_nonmanifold: int = 0
    max_above_frac: float = 0.01
    max_miss_frac: float = 0.01


@dataclass
class PieceReport:
    stem: str
    records: int
    bodies: list[str]
    tris: int = 0
    nonmanifold: int = 0
    render_nonmanifold: int = 0  # the render's own (the same source mesh: not a conversion defect)
    render: str = ''             # 'FMB' / 'MDB' / '' (none found)
    samples: int = 0             # upward-facing opaque render triangles measured (at their centroids)
    area: float = 0.0            # their area (m2, XZ projection); the shares below are of it
    miss: float = 0.0            # area with no collision on the centroid's vertical
    above: float = 0.0           # area whose centroid is >= limits.above over the collision
    below: float = 0.0           # area whose centroid is >= limits.above under the collision
    p95: float = 0.0             # |dy| 95th percentile of the hits (by triangle)

    @property
    def miss_frac(self) -> float:
        return self.miss / self.area if self.area else 0.0

    @property
    def above_frac(self) -> float:
        hit = self.area - self.miss
        return self.above / hit if hit else 0.0


@dataclass
class MapReport:
    name: str
    limits: Limits
    pieces: list[PieceReport] = field(default_factory=list)
    missing: list[str] = field(default_factory=list)         # terrain pieces without a collision body
    decor: list[str] = field(default_factory=list)           # pieces the caller declared drawn-only
    unplaced: list[str] = field(default_factory=list)        # pieces with pitched / rolled records (not checked:
                                                             # the order of the record's x / z rotations is unknown)
    tris: int = 0                                            # union of placed terrain collision
    open_edges: int = 0
    border: int = 0
    walls: int = 0                                           # open edges of wall triangles (not probed)
    buried: int = 0                                          # open edges under another surface (a rock's foot)
    walled: int = 0                                          # open edges a wall meets (a cliff mesh's top)
    drawn: int = 0                                           # holes / steps the render has as well (level design:
                                                             # visible, so not a trap; not counted in holes / steps)
    holes: int = 0
    steps: int = 0
    hole_at: list[tuple[float, float, float]] = field(default_factory=list)   # first few, world space
    step_at: list[tuple[float, float, float]] = field(default_factory=list)
    other_shapes: dict[str, int] = field(default_factory=dict)

    @property
    def nonmanifold(self) -> int:
        """Non-manifold collision edges beyond what each piece's render has itself."""
        return sum(max(0, p.nonmanifold - p.render_nonmanifold) for p in self.pieces)

    def problems(self) -> list[str]:
        lim, out = self.limits, []
        if self.holes > lim.max_holes:
            out.append(f'{self.holes} holes (e.g. {_xyz(self.hole_at)})')
        if self.steps > lim.max_steps:
            out.append(f'{self.steps} steps > {lim.step} m (e.g. {_xyz(self.step_at)})')
        if len(self.missing) > lim.max_missing:
            out.append(f'terrain pieces without collision: {self.missing}')
        if self.nonmanifold > lim.max_nonmanifold:
            out.append(f'{self.nonmanifold} non-manifold edges')
        for p in self.pieces:
            if p.above_frac > lim.max_above_frac:
                out.append(f'{p.stem}: render >= {lim.above} m above collision at {p.above_frac * 100:.1f}%')
            if p.miss_frac > lim.max_miss_frac and p.stem not in self.decor:
                out.append(f'{p.stem}: no collision under {p.miss_frac * 100:.1f}% of the rendered ground')
        return out

    @property
    def ok(self) -> bool:
        return not self.problems()

    def lines(self) -> list[str]:
        out = [f'## {self.name}: {"OK" if self.ok else "FAIL"}; terrain collision {self.tris} tris, open edges '
               f'{self.open_edges} (border {self.border}, wall {self.walls}, buried {self.buried}, walled {self.walled}, drawn {self.drawn}), '
               f'holes {self.holes}, steps {self.steps}, '
               f'non-manifold {self.nonmanifold}; no body: {self.missing}; drawn-only: {len(self.decor)}; '
               f'tilted, not checked: {self.unplaced}'
               + (f'; non-mesh shapes {self.other_shapes}' if self.other_shapes else '')]
        for p in self.pieces:
            out.append(f'  {p.stem}: x{p.records} tris {p.tris} non-manifold {p.nonmanifold} (render {p.render_nonmanifold}); render {p.render or "-"} '
                       f'tris {p.samples} ({p.area:.0f} m2) miss {p.miss_frac * 100:.1f}% above {p.above_frac * 100:.1f}% '
                       f'below {p.below / p.area * 100 if p.area else 0:.1f}% p95 {p.p95:.3f}')
        out += [f'  problem: {s}' for s in self.problems()]
        return out


def _xyz(pts: list) -> str:
    return ', '.join(f'({x:.1f},{y:.1f},{z:.1f})' for x, y, z in pts[:3])


# ------------------------------------------------------------------------------------------------ readers


def stock_reader(game: str | None = None) -> Reader:
    """MAP/ files of the game's Chunk02.cpk (stock, never Mods/; `game`: pylib/gamedir's when not given)."""
    import cpk
    import crilayla
    pk = cpk.Cpk(os.path.join(game or gamedir.find_or_dev(), 'Chunk02.cpk'))

    def read(name: str) -> bytes | None:
        e = pk.index.get(('MAP', name))
        if e is None:
            return None
        with open(pk.path, 'rb') as h:
            h.seek(pk.base + int(e['FileOffset']))
            d = h.read(int(e['FileSize']))
        return crilayla.decompress(d) if int(e['ExtractSize']) != int(e['FileSize']) else d
    return read


def dir_reader(folder: str) -> Reader:
    def read(name: str) -> bytes | None:
        p = os.path.join(folder, name)
        if not os.path.isfile(p):
            return None
        with open(p, 'rb') as f:
            return f.read()
    return read


def dict_reader(files: dict[str, bytes], prefix: str = '') -> Reader:
    """Files of a converter's output dict (keys `prefix + name`, e.g. 'MAP/X.MAD')."""
    up = {k.upper(): v for k, v in files.items()}
    return lambda name: up.get((prefix + name).upper())


# ------------------------------------------------------------------------------------------------ collision


def quat_mat(q) -> np.ndarray:  # noqa: ANN001  (x, y, z, w)
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def cms_triangles(c: hkcms.Cms) -> np.ndarray:
    """hkcms.Cms.triangles, vectorised (same rules: index < numPacked = packed vertex, else shared via svi)."""
    sp = c.shared_positions()
    out = []
    for s in c.sections:
        pr = c.prims[s.first_prim:s.first_prim + s.num_prims].astype(np.int64)
        if not len(pr):
            continue
        pp = c.packed_positions(s)
        nsh = int(pr.max()) - s.num_packed + 1
        sh = sp[c.svi[s.first_shared:s.first_shared + max(nsh, 0)]] if nsh > 0 else np.zeros((0, 3))
        V = np.concatenate([pp, sh]) if len(sh) else pp
        pr = pr[(pr < len(V)).all(1)]    # (0xDE, 0xAD, 0xDE, 0xAD) = an unused primitive slot (IG_SANGAKU506: 14 of 1.5 M)
        a, b, cc, d = pr.T
        out.append(np.stack([V[a], V[b], V[cc]], 1))
        q = cc != d
        if q.any():
            out.append(np.stack([V[a[q]], V[cc[q]], V[d[q]]], 1))
    return np.concatenate(out) if out else np.zeros((0, 3, 3))


class Collision:
    def __init__(self, hkt: bytes) -> None:
        if hkt[4:8] != b'TAG0':
            raise ValueError('collision.hkt is not a Havok 2020 tagfile (EDF4.1 2014 collision is migrated at load)')
        self.tag = t = hktag.Tag(hkt)
        self.buf = bytearray(hkt)
        self.bodies = hkcms.bodies(t)
        self.other: dict[str, int] = {}          # non-mesh shape type -> count (boxes, convex hulls ...)
        B = 'hknpPhysicsSystemData::bodyCinfoWithAttachment'
        self._pos = {}
        scene = t.root_variant('hknpPhysicsSceneData')
        _, sat, ns = t.item(t.u32(scene + t.offset('hknpPhysicsSceneData', 'systemDatas')))
        bsize, o_name = t.size(B), t.offset(B, 'name')
        o_pos, o_rot = t.offset(B, 'position'), t.offset(B, 'orientation')
        for k in range(ns):
            _, sys_at, _ = t.item(t.u32(sat + 4 * k))
            bi = t.u32(sys_at + t.offset('hknpPhysicsSystemData', 'bodyCinfos'))
            if not bi:
                continue
            _, bat, nb = t.item(bi)
            for j in range(nb):
                at = bat + j * bsize
                pos = struct.unpack_from('<3f', hkt, at + o_pos)
                rot = struct.unpack_from('<4f', hkt, at + o_rot)
                self._pos[t.cstr(t.u32(at + o_name))] = (pos, rot)
        self.inst = t.size('hknpShapeInstance')
        self.io = {m: t.offset('hknpShapeInstance', m) for m in ('rotation', 'translation', 'scale', 'shape')}

    def shape_tris(self, item: int) -> np.ndarray:
        t = self.tag
        ty = t.item(item)[0]
        if ty == 'hknpCompressedMeshShape':
            return cms_triangles(hkcms.Cms(t, self.buf, item))
        if ty == 'hknpCompoundShape':
            _, at, _ = t.item(item)
            _, iat, n = t.item(t.u32(at + t.offset('hknpCompoundShape', 'instances')))
            out = []
            for k in range(n):
                ia = iat + k * self.inst
                sh = t.u32(ia + self.io['shape'])
                if not sh:
                    continue
                tri = self.shape_tris(sh)
                if not len(tri):
                    continue
                q = struct.unpack_from('<4f', self.buf, ia + self.io['rotation'])
                tr = np.array(struct.unpack_from('<3f', self.buf, ia + self.io['translation']))
                sc = np.array(struct.unpack_from('<3f', self.buf, ia + self.io['scale']))
                out.append((tri * sc) @ quat_mat(q).T + tr)
            return np.concatenate(out) if out else np.zeros((0, 3, 3))
        self.other[ty] = self.other.get(ty, 0) + 1
        return np.zeros((0, 3, 3))

    def body_tris(self, name: str) -> np.ndarray:
        tri = self.shape_tris(self.bodies[name])
        pos, rot = self._pos.get(name, ((0, 0, 0), (0, 0, 0, 1)))
        if any(abs(v) > 1e-6 for v in pos) or abs(rot[3] - 1) > 1e-6 and abs(rot[3] + 1) > 1e-6:
            tri = tri @ quat_mat(rot).T + np.array(pos)
        return tri

    def piece_bodies(self, stem: str) -> list[str]:
        return [b for b in self.bodies if b.lower().split('.', 1)[0] == stem]


# ------------------------------------------------------------------------------------------------ edges


def _vertex_keys(p: np.ndarray, off: Iterable[float]) -> np.ndarray:
    q = np.floor(p / WELD + np.asarray(off, dtype=np.float64)).astype(np.int64) + (1 << 20)
    if (q < 0).any() or (q >= 1 << 21).any():
        raise ValueError('terrain extends beyond +-20 km')
    return (q[:, 0] << 42) | (q[:, 1] << 21) | q[:, 2]


def _edge_count(e: np.ndarray, off: Iterable[float]) -> np.ndarray:
    """Per triangle edge (n, 2, 3): how many triangle edges share its welded vertex pair (degenerate edges: 2)."""
    k = _vertex_keys(e.reshape(-1, 3), off)
    _, vid = np.unique(k, return_inverse=True)
    vid = vid.reshape(-1, 2).astype(np.int64)
    vid.sort(1)
    key = vid[:, 0] * (int(vid.max()) + 1) + vid[:, 1]
    _, inv, cnt = np.unique(key, return_inverse=True, return_counts=True)
    c = cnt[inv.reshape(-1)]
    c[vid[:, 0] == vid[:, 1]] = 2
    return c


def tri_edges(tri: np.ndarray) -> np.ndarray:
    """(n, 3, 2, 3): edge j of triangle i runs from vertex j to vertex j + 1."""
    return np.stack([tri[:, [0, 1]], tri[:, [1, 2]], tri[:, [2, 0]]], 1)


def open_edges(tri: np.ndarray) -> np.ndarray:
    """Flat indices (3 * triangle + edge) of edges no other triangle shares within the weld tolerance."""
    if not len(tri):
        return np.zeros(0, np.int64)
    e = tri_edges(tri).reshape(-1, 2, 3)
    shared = np.zeros(len(e), bool)
    for off in itertools.product((0.0, 0.5), repeat=3):
        shared |= _edge_count(e, off) > 1
    return np.flatnonzero(~shared)


def nonmanifold_edges(tri: np.ndarray) -> int:
    if not len(tri):
        return 0
    c = _edge_count(tri_edges(tri).reshape(-1, 2, 3), (0.0, 0.0, 0.0))
    return int((c > 2).sum() // 3)       # each such edge is counted once per triangle using it (>= 3)


def crack_probe(grid: 'Grid', tri: np.ndarray, flat: np.ndarray, step: float, render: 'Grid | None' = None) -> dict:
    """Classify open edges `flat` (3 * triangle + edge) of `tri` (the union `grid` was built from). `render`: the drawn
    terrain; a hole / step it has too is counted as drawn, not as a hole / step."""
    res = dict(border=0, walls=0, buried=0, walled=0, drawn=0, holes=0, steps=0, hole_at=[], step_at=[])
    if not len(flat):
        return res
    lo, hi = tri.reshape(-1, 3).min(0), tri.reshape(-1, 3).max(0)
    ti, j = flat // 3, flat % 3
    T = tri[ti]
    a, b, c = T[np.arange(len(ti)), j], T[np.arange(len(ti)), (j + 1) % 3], T[np.arange(len(ti)), (j + 2) % 3]
    n = np.cross(b - a, c - a)
    ln = np.linalg.norm(n, axis=1)
    ny = np.abs(n[:, 1]) / np.where(ln > 0, ln, 1)
    mid = (a + b) / 2
    rim = ((np.abs(mid[:, 0] - lo[0]) < RIM) | (np.abs(mid[:, 0] - hi[0]) < RIM)
           | (np.abs(mid[:, 2] - lo[2]) < RIM) | (np.abs(mid[:, 2] - hi[2]) < RIM))
    d = b - a
    px, pz = -d[:, 2], d[:, 0]
    pl = np.hypot(px, pz)
    wall = (ny < UP_NY) | (pl < 1e-6)
    res['border'] += int((rim & ~wall).sum())
    res['walls'] += int(wall.sum())
    k = ~rim & ~wall
    buried = np.zeros(len(k), bool)
    buried[k] = grid.nearest_dy(mid[k], 'top') < -step     # a surface above the edge: it ends inside the ground
    res['buried'] += int(buried.sum())
    k &= ~buried
    a, c, n, mid, px, pz, pl = a[k], c[k], n[k], mid[k], px[k], pz[k], pl[k]
    px, pz = px / pl, pz / pl
    flip = px * (c[:, 0] - a[:, 0]) + pz * (c[:, 2] - a[:, 2]) > 0     # point away from the triangle
    px, pz = np.where(flip, -px, px), np.where(flip, -pz, pz)

    x, z = mid[:, 0] + PROBE * px, mid[:, 2] + PROBE * pz
    q = np.stack([x, a[:, 1] - (n[:, 0] * (x - a[:, 0]) + n[:, 2] * (z - a[:, 2])) / n[:, 1], z], 1)  # on the plane
    dy = grid.nearest_dy(q)
    none = np.isnan(dy)
    far = np.zeros(len(dy), bool)
    if none.any():
        x = mid[none][:, 0] + BORDER * px[none]
        z = mid[none][:, 2] + BORDER * pz[none]
        far[np.flatnonzero(none)] = np.isnan(grid.nearest_dy(np.stack([x, mid[none][:, 1], z], 1), 'any'))
    hole = none & ~far
    stp = ~none & (np.abs(dy) > step)
    bad = np.flatnonzero(hole | stp)
    if len(bad):        # a wall the edge meets (a separate cliff / skirt mesh whose vertices do not match): closed
        out = np.stack([px[bad], np.zeros(len(bad)), pz[bad]], 1)
        lo_ = mid[bad] - np.array([0.0, SEAM_DROP, 0.0])
        walled = grid.crosses(lo_ - SEAM_BACK * out, lo_ + SEAM_REACH * out)
        hole[bad[walled]] = stp[bad[walled]] = False
        res['walled'] += int(walled.sum())
    bad = np.flatnonzero(hole | stp)
    if len(bad) and render is not None:
        rdy = render.nearest_dy(q[bad])
        drawn = np.isnan(rdy) | (stp[bad] & (np.abs(rdy) > step))
        hole[bad[drawn]] = stp[bad[drawn]] = False
        res['drawn'] += int(drawn.sum())
    res['border'] += int(far.sum())
    res['holes'] += int(hole.sum())
    res['steps'] += int(stp.sum())
    res['hole_at'] = [tuple(float(v) for v in p) for p in q[hole][:8]]
    res['step_at'] = [tuple(float(v) for v in p) for p in q[stp][:8]]
    return res


# ------------------------------------------------------------------------------------------------ ray query


class Grid:
    def __init__(self, tri: np.ndarray) -> None:
        self.tri = tri
        if not len(tri):
            self.cs, self.keys = 1.0, np.zeros(0, np.int64)
            return
        x, z = tri[:, :, 0], tri[:, :, 2]
        lo = np.stack([x.min(1), z.min(1)], 1)
        hi = np.stack([x.max(1), z.max(1)], 1)
        cs = float(np.clip(np.median((hi - lo).max(1)), 0.5, 300.0))
        while True:
            i0 = np.floor(lo / cs).astype(np.int64)
            i1 = np.floor(hi / cs).astype(np.int64)
            n = (i1 - i0 + 1).prod(1)
            if n.sum() < 4e7:
                break
            cs *= 2
        self.cs = cs
        tid = np.repeat(np.arange(len(tri)), n)
        start = np.cumsum(n) - n
        local = np.arange(n.sum()) - np.repeat(start, n)
        w = np.repeat(i1[:, 1] - i0[:, 1] + 1, n)
        cx = np.repeat(i0[:, 0], n) + local // w
        cz = np.repeat(i0[:, 1], n) + local % w
        key = self._key(cx, cz)
        o = np.argsort(key, kind='stable')
        key, self.tid = key[o], tid[o]
        self.keys, self.first, self.cnt = np.unique(key, return_index=True, return_counts=True)

    @staticmethod
    def _key(cx: np.ndarray, cz: np.ndarray) -> np.ndarray:
        return (cx + (1 << 30)) * (1 << 31) + (cz + (1 << 30))

    def crosses(self, p0: np.ndarray, p1: np.ndarray) -> np.ndarray:
        """Whether each short segment p0 -> p1 crosses a triangle (candidates: those listed in either end's cell)."""
        out = np.zeros(len(p0), bool)
        if not len(self.keys):
            return out
        cs = self.cs
        for ends in (p0, p1):
            k = self._key(np.floor(ends[:, 0] / cs).astype(np.int64), np.floor(ends[:, 2] / cs).astype(np.int64))
            j = np.clip(np.searchsorted(self.keys, k), 0, len(self.keys) - 1)
            n = np.where(self.keys[j] == k, self.cnt[j], 0)
            if not n.sum():
                continue
            pid = np.repeat(np.arange(len(p0)), n)
            st = np.repeat(self.first[j] - (np.cumsum(n) - n), n)
            T = self.tri[self.tid[st + np.arange(n.sum())]]
            o, d = p0[pid], p1[pid] - p0[pid]            # Moller-Trumbore, t in [0, 1]
            e1, e2 = T[:, 1] - T[:, 0], T[:, 2] - T[:, 0]
            h = np.cross(d, e2)
            a = (e1 * h).sum(1)
            ok = np.abs(a) > 1e-12
            f = 1.0 / np.where(ok, a, 1.0)
            sv = o - T[:, 0]
            u = f * (sv * h).sum(1)
            q = np.cross(sv, e1)
            v = f * (d * q).sum(1)
            t = f * (e2 * q).sum(1)
            hit = ok & (u >= 0) & (v >= 0) & (u + v <= 1) & (t >= 0) & (t <= 1)
            out[pid[hit]] = True
        return out

    def nearest_dy(self, p: np.ndarray, mode: str = 'nearest', chunk: int = 40_000) -> np.ndarray:
        """p_y - surface_y on the vertical through each point, nan where the vertical hits nothing. The surface is the
        one nearest in y ('nearest'), the highest one ('top'), or any (`any`: 0 where the vertical hits)."""
        out = np.full(len(p), np.nan)
        if not len(self.keys):
            return out
        cs = self.cs
        for s in range(0, len(p), chunk):
            q = p[s:s + chunk]
            k = self._key(np.floor(q[:, 0] / cs).astype(np.int64), np.floor(q[:, 2] / cs).astype(np.int64))
            j = np.clip(np.searchsorted(self.keys, k), 0, len(self.keys) - 1)
            n = np.where(self.keys[j] == k, self.cnt[j], 0)
            if not n.sum():
                continue
            pid = np.repeat(np.arange(len(q)), n)
            st = np.repeat(self.first[j] - (np.cumsum(n) - n), n)
            T = self.tri[self.tid[st + np.arange(n.sum())]]
            px, pz = q[pid, 0], q[pid, 2]
            ax, az = T[:, 0, 0], T[:, 0, 2]
            bx, bz = T[:, 1, 0] - ax, T[:, 1, 2] - az
            cx, cz = T[:, 2, 0] - ax, T[:, 2, 2] - az
            det = bx * cz - bz * cx
            good = np.abs(det) > 1e-9
            det = np.where(good, det, 1.0)
            dx, dz = px - ax, pz - az
            u = (dx * cz - dz * cx) / det
            v = (bx * dz - bz * dx) / det
            eps = 1e-6
            hit = good & (u >= -eps) & (v >= -eps) & (u + v <= 1 + eps)
            res = np.full(len(q), np.nan)
            if mode == 'any':
                res[pid[hit]] = 0.0
                out[s:s + chunk] = res
                continue
            y = T[:, 0, 1] + u * (T[:, 1, 1] - T[:, 0, 1]) + v * (T[:, 2, 1] - T[:, 0, 1])
            dy = q[pid, 1] - y
            score = np.where(hit, np.abs(dy) if mode == 'nearest' else dy, np.inf)
            best = np.full(len(q), np.inf)
            np.minimum.at(best, pid, score)
            sel = hit & (score == best[pid])
            res[pid[sel]] = dy[sel]
            out[s:s + chunk] = res
        return out


# ------------------------------------------------------------------------------------------------ render


def fmb_triangles(data: bytes) -> np.ndarray:
    f = fmb.parse(data)
    out = []
    for i in sorted(f.leaves):
        lf = f.leaves[i]
        t = np.array(lf.triangles(), dtype=np.int64).reshape(-1, 3)
        if len(t):
            out.append(np.array(lf.verts, dtype=np.float64)[:, :3][t])
    return np.concatenate(out) if out else np.zeros((0, 3, 3))


def opaque(shader: str) -> bool:
    return not any(k in shader for k in NOT_OPAQUE)


def mdb_triangles(md: mdb.Mdb) -> np.ndarray:
    """Opaque meshes' triangles in the model's space (non-skinned meshes moved by their bone)."""
    w = None
    out = []
    for o in md.objects:
        for me in o.meshes:
            if not opaque(md.materials[me.material].shader):
                continue
            names = {e.name.lower(): e.name for e in me.elems}     # stock files say POSITION, ours position
            if 'position' not in names:
                continue
            p = np.array(mdb.read_elem(me, names['position']), dtype=np.float64)[:, :3]
            if not me.flags[1]:
                if w is None:
                    w = mdb.bind_world(md)
                M = np.array(w[o.bone], dtype=np.float64).reshape(4, 4)
                p = p @ M[:3, :3] + M[3, :3]
            t = np.frombuffer(me.indices, '<u2').astype(np.int64)
            out.append(p[t[:len(t) // 3 * 3].reshape(-1, 3)])
    return np.concatenate(out) if out else np.zeros((0, 3, 3))


def ground_tris(tri: np.ndarray) -> np.ndarray:
    """The upward-facing (either winding) non-degenerate triangles, at most MAX_SAMPLES of them."""
    if not len(tri):
        return tri
    n = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
    ln = np.linalg.norm(n, axis=1)
    up = tri[(ln > 1e-9) & (np.abs(n[:, 1]) >= UP_NY * ln)]
    if len(up) > MAX_SAMPLES:
        up = up[np.sort(np.random.default_rng(SEED).choice(len(up), MAX_SAMPLES, replace=False))]
    return up


def xz_area(tri: np.ndarray) -> np.ndarray:
    a, b, c = tri[:, 0], tri[:, 1], tri[:, 2]
    return 0.5 * np.abs((b[:, 0] - a[:, 0]) * (c[:, 2] - a[:, 2]) - (b[:, 2] - a[:, 2]) * (c[:, 0] - a[:, 0]))


# ------------------------------------------------------------------------------------------------ per map


def terrain_pieces(mac: bytes) -> dict[str, list[tuple[tuple, tuple]]]:
    """Terrain pieces (def type 3, not far-only) -> their records' (position, rotation in degrees)."""
    mb = bigmap.MapB(bigmap.Marc.parse(mac).get('map.mapb'))
    out: dict[str, list] = {}
    for i in range(mb.rec_n):
        k = mb.def_index(i)
        if mb.def_type(k) != 3:
            continue
        at = mb.rec_off + i * bigmap.REC
        if struct.unpack_from('<i', mb.raw, at + 0x44)[0]:
            continue
        stem = mb.def_name(k).rsplit('.', 1)[0].lower()
        out.setdefault(stem, []).append((struct.unpack_from('<3f', mb.raw, at + 4), struct.unpack_from('<3f', mb.raw, at + 0x10)))
    return out


def tilted(rot: tuple) -> bool:
    return abs(rot[0]) > 1e-4 or abs(rot[2]) > 1e-4


def place(p: np.ndarray, pos: tuple, rot: tuple) -> np.ndarray:
    """Points (..., 3) of a piece placed by an untilted record: rot y is the right-handed R_y (docs/notes/xmorph-maps.md)."""
    assert not tilted(rot)
    a = math.radians(rot[1])
    c, s = math.cos(a), math.sin(a)
    R = np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])
    return p @ R.T + np.asarray(pos, dtype=np.float64)


def render_of(stem: str, read: Reader, rab: Callable[[], dict]) -> tuple[str, np.ndarray]:
    """The piece's opaque render triangles in its own space."""
    f = read(stem.upper() + '.FMB')
    if f is not None:
        return 'FMB', fmb_triangles(f)
    m = rab().get(stem + '.mdb')
    if m is not None:
        return 'MDB', mdb_triangles(mdb.mdb_read(m.data))
    return '', np.zeros((0, 3, 3))


def check_map(name: str, read: Reader, limits: Limits = Limits(),
              decor: Callable[[str], bool] = lambda stem: False) -> MapReport:
    """Check map `name` (files through `read`). `decor(stem)`: the caller's drawn-only terrain pieces (no collision
    expected: X-Morph's overlay chunks of roads, decals and water)."""
    mad, mac = read(name + '.MAD'), read(name + '.MAC')
    if mad is None or mac is None:
        raise ValueError(f'{name}: MAD / MAC missing')
    col = Collision(bigmap.Marc.parse(mad).get('collision.hkt'))
    rep = MapReport(name, limits)
    cache: dict = {}

    def rab() -> dict:
        if 'rab' not in cache:
            rb = read(name + '.RAB')
            cache['rab'] = {x.name.lower(): x for x in mdb.rab_read(rb).files} if rb else {}
        return cache['rab']
    pieces = terrain_pieces(mac)
    world, renders, drawn = [], [], []
    for stem, recs in pieces.items():
        if any(tilted(r) for _, r in recs):
            rep.unplaced.append(stem)
            continue
        bodies = col.piece_bodies(stem)
        if not bodies:
            (rep.decor if decor(stem) else rep.missing).append(stem)
            if not decor(stem):
                continue
        pr = PieceReport(stem, len(recs), bodies)
        tri = np.concatenate([col.body_tris(b) for b in bodies]) if bodies else np.zeros((0, 3, 3))
        pr.tris, pr.nonmanifold = len(tri), nonmanifold_edges(tri)
        for pos, rot in recs:
            if len(tri):
                world.append(place(tri, pos, rot))
        pr.render, v = render_of(stem, read, rab)
        g = ground_tris(v)
        pr.render_nonmanifold = nonmanifold_edges(v)
        drawn += [place(v, pos, rot) for pos, rot in recs]
        renders.append((pr, [place(g, pos, rot) for pos, rot in recs]))
        rep.pieces.append(pr)
    union = np.concatenate(world) if world else np.zeros((0, 3, 3))
    rep.tris = len(union)
    rep.other_shapes = dict(sorted(col.other.items()))
    grid = Grid(union)
    for pr, rt in renders:
        t = np.concatenate(rt) if rt else np.zeros((0, 3, 3))
        dy = grid.nearest_dy(t.mean(1))     # centroids: a vertex on an open rim may sit just off its quantised triangle
        w = xz_area(t)
        miss = np.isnan(dy)
        d = np.where(miss, 0.0, dy)
        pr.samples, pr.area, pr.miss = len(t), float(w.sum()), float(w[miss].sum())
        pr.above, pr.below = float(w[~miss & (d >= limits.above)].sum()), float(w[~miss & (d <= -limits.above)].sum())
        pr.p95 = float(np.percentile(np.abs(dy[~miss]), 95)) if (~miss).any() else 0.0
    oe = open_edges(union)
    rep.open_edges = len(oe)
    cr = crack_probe(grid, union, oe, limits.step, Grid(np.concatenate(drawn)) if drawn else None)
    for k in ('border', 'walls', 'buried', 'walled', 'drawn', 'holes', 'steps', 'hole_at', 'step_at'):
        setattr(rep, k, cr[k])
    return rep


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('maps', nargs='*')
    ap.add_argument('--dir', help='read the maps from this folder (default: stock maps from Chunk02.cpk, the rest '
                                  'from the game\'s Mods/MAP)')
    a = ap.parse_args(argv)
    import xm_map  # the overlay naming; only the CLI needs it (converters pass their own predicate)
    game = gamedir.find_or_dev()
    st = stock_reader(game)
    mods = dir_reader(a.dir or os.path.join(game, 'Mods', 'MAP'))
    failed = 0
    for n in a.maps or STOCK + MOD41 + MODXM:
        t0 = time.time()
        rd = mods if a.dir or n in MOD41 + MODXM or st(n + '.MAD') is None else st
        try:
            rep = check_map(n, rd, decor=xm_map.is_overlay)
        except ValueError as e:
            print(f'## {n}: {e}', flush=True)
            failed += 1
            continue
        failed += not rep.ok
        print('\n'.join(rep.lines() + [f'  ({time.time() - t0:.0f} s)']), flush=True)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
