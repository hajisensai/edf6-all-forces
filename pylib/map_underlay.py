"""Underlay convex bodies for a map's ground (map redesign task A3, docs/plan-2026-11-29-map-redesign.md).

EDF6's ground collision is the FMB terrain mesh itself (docs/map-redesign-re-colerr.md: render = collision,
|dy| p95 <= 0.012 m), and its triangles are two-sided and have no thickness: whatever gets pushed through them keeps
being pushed down. A second mesh under the first would not help for the same reason, so the underlay is solid: convex
hulls that reach DEPTH metres below the ground, added to the map's own MAD (collision.hkt) at install time, so that
the stock loader builds them like every other map body (docs/map-redesign-re-addbody.md: the install-time route
needs no hook).

  underlay(mad, lookup) -> mad      the pure entry point (MAD bytes in, MAD bytes out); `build` also returns a Report
  MapLookup.from_mac(mac, read)     the map's terrain pieces (FMB bytes) and every record's placement
  verify(mad) -> (problems, stats)  the read-back check (bodies, filter info, hull consistency)

Cutting (per terrain piece = mapb def type 3 whose record +0x44 far-only flag is 0, in the piece's model space):
  * The ground is the FMB's triangles that face up (oriented by the stored vertex normals, face normal y > UP).
  * A quadtree over the ground's XZ bounds (triangles by centroid). A block's hull = the convex hull of its triangles'
    vertices and the same vertices DEPTH lower. The hull is a vertical extrusion region: its top is the upper hull of
    the vertices, its sides vertical, its bottom DEPTH below the lower hull.
  * Too far from the ground: some ground triangle (the block's own or any other of the piece under the hull) reaches
    into the hull lowered by TOLERANCE from the top, i.e. the hull's top lies more than TOLERANCE above the ground
    somewhere (an exact half-space clip, not sampling). Such a block is split, down to one triangle's prism.
  * Other collision: any other collision triangle (other bodies placed by their records, the piece's own non-ground
    FMB triangles, e.g. a tunnel roof) inside the hull lowered by CLEAR from the top (sides shrunk by SIDE). Such a
    block is split too; a single triangle's prism that still meets other collision is quartered at its edge midpoints
    down to MIN_EDGE and the parts that still do are left out (tunnels, lower levels, buried rocks: nothing may be
    filled in under them, and the hole stays at most MIN_EDGE wider than what is under it).
  * Hulls over hkshape.MAX_VERTICES vertices are split as well.
  * A map without FMB ground (an underground map) gets nothing.

Writing: the hulls of one terrain model go into hknpCompoundShape bodies of at most COMPOUND_LIMIT convex instances
each, named `<model>.<node of the model's ground body>_edf6underlay<k>` (the map loader splits body names at '.',
the model part picks the placed object: docs/map-format.md), with the model's ground body cinfo as the template:
static (motionType / qualityId as the stock ground), materialId of the ground, collisionFilterInfo FILTER_INFO
(layer 17 in bits 0-4, the 0xD929F0 layout; docs/map-redesign-re-havok.md, not relying on the loader's override,
docs/map-redesign-re-refute.md A-1), identity body transform (the hulls are in model space, the object's own world
matrix places them, every placement of the model).

Compound vs one body per hull: a body costs a body slot, a motion-less broadphase entry and a cinfo (0xA8 bytes in the
file, ~0xB0 at run time, docs/map-redesign-re-havok.md) each, and the broadphase tree grows with every body; a
compound is one broadphase entry whose instances are culled by the compound's own SIMD tree (128 bytes per node of 4
lanes) in the midphase, the path every stock compound (1,842 of them) already takes. Thousands of hulls per map make the
per-body cost dominate, so compounds it is; COMPOUND_LIMIT keeps the instance keys (16-bit instance ids) in range.

The model's placements are mapb records: position (+0x04), rotation in degrees (+0x10 x, +0x14 y, +0x18 z), turned
into the object matrix the way the map loader does (0x1169B0, row vectors: rows Rz(c) Ry(b) Rx(a) composed as in
_rotation; rotation about +Y alone is the right-handed R_y of docs/xmorph-maps.md). Stock rocks are tilted freely
(IG_HEIGEN601: 66 records), so the full rotation is needed for the below test.
"""
from __future__ import annotations

import math
import struct
from dataclasses import dataclass, field
from typing import Callable

import numpy as np

import bigmap
import fmb as fmbfile
import hkcms
import hkfile
import hkshape
import hktag

DEPTH = 3.0              # metres the underlay reaches below the ground
TOLERANCE = 0.1          # largest gap between a hull's top and the ground
CLEAR = 0.05             # other collision closer than this below the ground is not "below" (seams, flush props)
SIDE = 0.01              # a hull's sides shrunk by this for the other-collision test (walls flush with its edge)
UP = 0.1                 # ground = triangles whose oriented face normal has y above this
FILTER_INFO = 0x11       # layer 17 (bits 0-4), group / subsystem / don't-collide 0 (0xD929F0)
COMPOUND_LIMIT = 4096    # convex instances per compound body
TAG = '_edf6underlay'    # in the node part of every underlay body's name
MIN_EDGE = 4.0           # a triangle with other collision under it is quartered down to this longest edge
MAX_POINTS = 4096        # a block with more distinct vertices is split before a hull is tried
MERGE_CORNERS = 16       # the most corners of a polygon the kept quarters of a triangle are merged into
SIDE_NY = 1e-4           # hull planes with |normal y| below this are its (vertical) sides
FAR_ONLY = 0x44          # mapb record: the far-only flag

Vec3 = tuple[float, float, float]
Placement = tuple[Vec3, Vec3]          # record position, rotation in degrees (x, y, z)


# ------------------------------------------------------------------------------------------------ map lookup


@dataclass
class MapLookup:
    """What the underlay needs besides the MAD: the terrain pieces (model -> FMB bytes, None when the install lacks
    the FMB), every placed model's records (model -> placements; model = the def name without its extension, lower
    case, as the MAD's body names begin)."""
    terrain: dict[str, bytes | None]
    placements: dict[str, list[Placement]]

    @classmethod
    def from_mac(cls, mac: bytes, read: Callable[[str], bytes | None]) -> 'MapLookup':
        """From the map's MAC (map.mapb); `read(name)` returns a file of the map folder (e.g. 'IG_HEIGEN507_2.FMB')
        or None."""
        mb = bigmap.MapB(bigmap.Marc.parse(mac).get('map.mapb'))
        terrain: dict[str, bytes | None] = {}
        placements: dict[str, list[Placement]] = {}
        for i in range(mb.rec_n):
            k = mb.def_index(i)
            stem, _, ext = mb.def_name(k).lower().rpartition('.')
            at = mb.rec_off + i * bigmap.REC
            placements.setdefault(stem, []).append((struct.unpack_from('<3f', mb.raw, at + 4),
                                                    struct.unpack_from('<3f', mb.raw, at + 0x10)))
            # FMB ground: a terrain def (type 3; its .mdx entries are far meshes) loaded as .fmep -> <stem>.FMB
            if (mb.def_type(k) == 3 and ext == 'fmep' and not struct.unpack_from('<i', mb.raw, at + FAR_ONLY)[0]
                    and stem not in terrain):
                terrain[stem] = read(stem.upper() + '.FMB')
        return cls(terrain, placements)


# ------------------------------------------------------------------------------------------------ geometry


def _rotation(rot: Vec3) -> np.ndarray:
    """A mapb record's rotation (degrees x, y, z) as a column-vector matrix: world = R @ local + position. The map
    loader's own matrix (0x1169B0, sinf / cosf of each angle, row vectors): row x = (cz cy, sz cy, -sy),
    row y = (cz sy sx - sz cx, sz sy sx + cz cx, cy sx), row z = (cz sy cx + sz sx, sz sy cx - cz sx, cy cx)."""
    sx, cx = math.sin(math.radians(rot[0])), math.cos(math.radians(rot[0]))
    sy, cy = math.sin(math.radians(rot[1])), math.cos(math.radians(rot[1]))
    sz, cz = math.sin(math.radians(rot[2])), math.cos(math.radians(rot[2]))
    rows = np.array([[cz * cy, sz * cy, -sy],
                     [cz * sy * sx - sz * cx, sz * sy * sx + cz * cx, cy * sx],
                     [cz * sy * cx + sz * sx, sz * sy * cx - cz * sx, cy * cx]])
    return rows.T


def _quat_mat(q) -> np.ndarray:  # noqa: ANN001
    return np.array(hkshape.quat_matrix(tuple(q)), dtype=np.float64)


class Shapes:
    """Triangles of every body of a collision.hkt in its model space: meshes (compressed meshes, compounds of them)
    as their triangles, convex shapes (convex hulls, boxes) as their hull faces."""

    def __init__(self, hkt: bytes) -> None:
        self.tag = t = hktag.Tag(hkt)
        self.buf = bytearray(hkt)
        self.inst = t.size('hknpShapeInstance')
        self.io = {m: t.offset('hknpShapeInstance', m) for m in ('rotation', 'translation', 'scale', 'shape')}
        self.unknown: dict[str, int] = {}
        B = 'hknpPhysicsSystemData::bodyCinfoWithAttachment'
        o = {m: t.offset(B, m) for m in ('shape', 'name', 'position', 'orientation')}
        scene = t.root_variant('hknpPhysicsSceneData')
        _, sat, ns = t.item(t.u32(scene + t.offset('hknpPhysicsSceneData', 'systemDatas')))
        self.bodies: list[tuple[str, int, Vec3, tuple]] = []      # name, shape item, position, orientation
        for k in range(ns):
            _, sys_at, _ = t.item(t.u32(sat + 4 * k))
            bi = t.u32(sys_at + t.offset('hknpPhysicsSystemData', 'bodyCinfos'))
            if not bi:
                continue
            _, bat, nb = t.item(bi)
            for j in range(nb):
                at = bat + j * t.size(B)
                self.bodies.append((t.cstr(t.u32(at + o['name'])), t.u32(at + o['shape']),
                                    struct.unpack_from('<3f', hkt, at + o['position']),
                                    struct.unpack_from('<4f', hkt, at + o['orientation'])))

    def _arr(self, item: int) -> tuple[str, int, int, int]:
        ty, at, n = self.tag.item(item)
        return ty, at, n, (self.tag.size(ty) if n else 0)

    def _convex(self, item: int) -> np.ndarray | None:
        t = self.tag
        ty, at, _ = t.item(item)
        if 'hull' not in t.members(t.type_index(ty)):
            return None
        hull = at + t.offset(ty, 'hull')
        H = 'hknpConvexHull'
        vi, fi, ii = (t.u32(hull + t.offset(H, m)) for m in ('vertices', 'faces', 'indices'))
        if not vi:
            return np.zeros((0, 3, 3))
        vty, vat, nv, vsz = self._arr(vi)
        verts = np.array([struct.unpack_from('<3f', self.buf, vat + k * vsz) for k in range(nv)])
        if not fi or not ii:
            return np.zeros((0, 3, 3))
        fty, fat, nf, fsz = self._arr(fi)
        _, iat, ni, _ = self._arr(ii)
        idx = bytes(self.buf[iat:iat + ni])
        of, on = t.offset(fty, 'firstIndex'), t.offset(fty, 'numIndices')
        out = []
        for k in range(nf):
            first = struct.unpack_from('<H', self.buf, fat + k * fsz + of)[0]
            num = self.buf[fat + k * fsz + on]
            loop = idx[first:first + num]
            out += [(verts[loop[0]], verts[loop[j]], verts[loop[j + 1]]) for j in range(1, num - 1)]
        return np.array(out).reshape(-1, 3, 3)

    def shape(self, item: int) -> tuple[np.ndarray, bool]:
        """(triangles, is a mesh) of one shape."""
        t = self.tag
        ty = t.item(item)[0]
        if ty == 'hknpCompressedMeshShape':
            return hkcms.Cms(t, self.buf, item).triangles(), True
        if ty == 'hknpCompoundShape':
            _, at, _ = t.item(item)
            _, iat, n = t.item(t.u32(at + t.offset('hknpCompoundShape', 'instances')))
            out, mesh = [], False
            for k in range(n):
                ia = iat + k * self.inst
                sh = t.u32(ia + self.io['shape'])
                if not sh:
                    continue
                tri, m = self.shape(sh)
                mesh |= m
                if not len(tri):
                    continue
                q = struct.unpack_from('<4f', self.buf, ia + self.io['rotation'])
                tr = np.array(struct.unpack_from('<3f', self.buf, ia + self.io['translation']))
                sc = np.array(struct.unpack_from('<3f', self.buf, ia + self.io['scale']))
                out.append((tri * sc) @ _quat_mat(q).T + tr)
            return (np.concatenate(out) if out else np.zeros((0, 3, 3))), mesh
        tri = self._convex(item)
        if tri is None:
            self.unknown[ty] = self.unknown.get(ty, 0) + 1
            return np.zeros((0, 3, 3)), False
        return tri, False

    def body(self, k: int) -> tuple[np.ndarray, bool]:
        name, item, pos, rot = self.bodies[k]
        if not item:
            return np.zeros((0, 3, 3)), False
        tri, mesh = self.shape(item)
        if any(abs(v) > 1e-6 for v in pos) or abs(abs(rot[3]) - 1) > 1e-6:
            tri = tri @ _quat_mat(rot).T + np.array(pos)
        return tri, mesh


def ground(fmb: bytes) -> tuple[np.ndarray, np.ndarray]:
    """(up-facing triangles (n, 3, 3), every other triangle (m, 3, 3)) of an FMB, in its model space. A face is
    oriented by its vertices' stored normals (EDF's FMB winding is not relied on)."""
    f = fmbfile.parse(fmb)
    tris, norms = [], []
    for lf in f.leaves.values():
        if not lf.verts:
            continue
        v = np.array(lf.verts, dtype=np.float64)
        ix = np.array(lf.triangles(), dtype=np.int64).reshape(-1, 3)
        if not len(ix):
            continue
        tris.append(v[ix, :3])
        norms.append(v[ix, 3:6].sum(1))
    if not tris:
        return np.zeros((0, 3, 3)), np.zeros((0, 3, 3))
    tri, vn = np.concatenate(tris), np.concatenate(norms)
    n = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
    ln = np.linalg.norm(n, axis=1)
    ok = ln > 1e-9
    n[ok] /= ln[ok, None]
    flip = (n * vn).sum(1) < 0
    n[flip] *= -1
    up = ok & (n[:, 1] > UP)
    return tri[up], tri[~up & ok]


# ------------------------------------------------------------------------------------------------ hull tests


def _region(planes: np.ndarray, lower: float, shrink: float = SIDE) -> np.ndarray:
    """The hull's planes (n, d; n . p + d <= 0 inside) with the top lowered by `lower` and the sides shrunk by
    `shrink`."""
    p = planes.copy()
    top = p[:, 1] > SIDE_NY
    side = np.abs(p[:, 1]) <= SIDE_NY
    p[top, 3] += lower * p[top, 1]
    p[side, 3] += shrink
    return p


def _clip(poly: list[tuple[float, float, float]], planes: np.ndarray) -> list[tuple[float, float, float]]:
    """The part of a convex polygon inside the convex region (Sutherland-Hodgman; boundary points inside)."""
    for n0, n1, n2, w in planes:
        if not poly:
            break
        res = []
        m = len(poly)
        for i in range(m):
            a, b = poly[i], poly[(i + 1) % m]
            da = n0 * a[0] + n1 * a[1] + n2 * a[2] + w
            db = n0 * b[0] + n1 * b[1] + n2 * b[2] + w
            if da <= 0:
                res.append(a)
            if (da <= 0) != (db <= 0):
                t = da / (da - db)
                res.append((a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1]), a[2] + t * (b[2] - a[2])))
        poly = res
    return poly


def _clip_many(poly: np.ndarray, planes: np.ndarray) -> np.ndarray:
    """_clip of many convex polygons (n, k, 3) at once: the non-empty parts, (m, k', 3), each padded to k' corners by
    repeating its last (that edge has no length and separates nothing)."""
    poly = np.asarray(poly, dtype=np.float64)
    count = np.full(len(poly), poly.shape[1])
    for plane in planes:
        if not len(poly):
            break
        n, k = poly.shape[:2]
        rows = np.arange(n)[:, None]
        idx = np.arange(k)[None]
        valid = idx < count[:, None]
        d = poly @ plane[:3] + plane[3]
        nx = np.where(idx + 1 < count[:, None], idx + 1, 0)
        db = d[rows, nx]
        ina = d <= 0
        cross = (ina != (db <= 0)) & valid
        t = np.where(cross, d / np.where(cross, d - db, 1.0), 0.0)
        cand = np.stack([poly, poly + t[..., None] * (poly[rows, nx] - poly)], 2).reshape(n, 2 * k, 3)
        keep = np.stack([ina & valid, cross], 2).reshape(n, 2 * k)
        count = keep.sum(1)
        alive = count > 0
        cand, keep, count = cand[alive], keep[alive], count[alive]
        if not len(count):
            return cand[:, :1]
        order = np.argsort(~keep, axis=1, kind='stable')[:, :count.max()]
        poly = np.take_along_axis(cand, order[..., None], 1)
        n, k = poly.shape[:2]
        poly = poly[np.arange(n)[:, None], np.minimum(np.arange(k)[None], count[:, None] - 1)]
    return poly


def _clip_hits(planes: np.ndarray, tri: np.ndarray) -> bool:
    """Whether any triangle meets the convex region (exact half-space clipping)."""
    if not len(tri):
        return False
    d = tri @ planes[:, :3].T + planes[:, 3]               # (k, 3 vertices, planes)
    out = (d > 0).all(1).any(1)                            # all three vertices outside one plane: separate
    cand = np.nonzero(~out)[0]
    if not len(cand):
        return False
    if (d[cand] <= 0).all((1, 2)).any():
        return True
    return len(_clip_many(tri[cand], planes)) > 0


def _footprints(planes: np.ndarray, tri: np.ndarray) -> np.ndarray:
    """The parts of the triangles inside the convex region, seen from above: convex XZ polygons (n, k, 2), padded
    (a wall's part is a segment, a vertex's a point)."""
    if len(tri):
        d = tri @ planes[:, :3].T + planes[:, 3]
        tri = tri[~(d > 0).all(1).any(1)]
    if not len(tri):
        return np.zeros((0, 1, 2))
    return _clip_many(tri, planes)[..., [0, 2]]


def _join(*polys: np.ndarray) -> np.ndarray:
    """Padded polygon arrays (n, k, d) as one, padded to the largest k."""
    k = max(p.shape[1] for p in polys)
    return np.concatenate([np.concatenate([p, np.repeat(p[:, -1:], k - p.shape[1], 1)], 1) for p in polys])


def _edges2(t: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """(outward unit normals (m, 3, 2), offsets (m, 3)) of XZ triangles' (m, 3, 2) edges: inside = n . x <= c."""
    e = np.roll(t, -1, 1) - t
    n = np.stack([e[..., 1], -e[..., 0]], 2)
    n /= np.linalg.norm(n, axis=2)[..., None]
    c = (n * t).sum(2)
    flip = (np.einsum('med,md->me', n, t.mean(1)) > c).any(1)      # clockwise: every normal points in
    n[flip] *= -1
    c[flip] *= -1
    return n, c


class _Footprints:
    """_footprints' polygons (n, k, 2), padded, with what the separating-axis tests need of them."""

    def __init__(self, p: np.ndarray) -> None:
        self.p = p                                                   # (n, k, 2)
        self.lo, self.hi = p.min(1), p.max(1)
        e = np.roll(p, -1, 1) - p
        self.e = e
        self.axes = np.stack([e[..., 1], -e[..., 0]], 2)              # zero where a corner repeats
        a = np.einsum('nkd,njd->nkj', p, self.axes)
        self.amin, self.amax = a.min(1), a.max(1)
        x, z = p[..., 0], p[..., 1]
        self.solid = np.abs((x * np.roll(z, -1, 1) - z * np.roll(x, -1, 1)).sum(1)) > 1e-9

    def test(self, t: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
        """Per XZ triangle of t (m, 3, 2): (meets a footprint: one meets the triangle shrunk by SIDE, separating axes
        with the triangle's edges shrunk, the polygon's not, a hair on the safe side; lies inside one footprint with
        area)."""
        m = len(t)
        meets = np.zeros(m, dtype=bool)
        inside = np.zeros(m, dtype=bool)
        if not len(self.p):
            return meets, inside
        tlo, thi = t.min(1), t.max(1)
        i, j = np.nonzero(((tlo[:, None] <= self.hi[None] + SIDE) & (thi[:, None] >= self.lo[None] - SIDE)).all(2))
        if not len(i):
            return meets, inside
        n, c = _edges2(t)
        p = self.p[j]
        sep = (np.einsum('pkd,ped->pke', p, n[i]).min(1) >= c[i] - SIDE).any(1)
        b = np.einsum('pvd,pjd->pvj', t[i], self.axes[j])
        sep |= ((b.max(1) < self.amin[j] - 1e-9) | (b.min(1) > self.amax[j] + 1e-9)).any(1)
        hit = ~sep
        np.logical_or.at(meets, i[hit], True)
        i, j = i[hit], j[hit]
        k = self.solid[j]
        i, j = i[k], j[k]
        if len(i):
            e, p, q = self.e[j], self.p[j], t[i]
            cr = e[:, None, :, 0] * (q[:, :, None, 1] - p[:, None, :, 1]) \
                - e[:, None, :, 1] * (q[:, :, None, 0] - p[:, None, :, 0])      # (pairs, 3 corners, k edges)
            within = (cr >= -1e-9).all((1, 2)) | (cr <= 1e-9).all((1, 2))
            np.logical_or.at(inside, i[within], True)
        return meets, inside


class _Index:
    """Triangles bucketed on an XZ grid for box queries."""

    def __init__(self, tri: np.ndarray, cell: float = 16.0) -> None:
        self.tri = tri
        self.cell = cell
        self.lo = tri.min(1) if len(tri) else np.zeros((0, 3))
        self.hi = tri.max(1) if len(tri) else np.zeros((0, 3))
        grid: dict[tuple[int, int], list[int]] = {}
        if len(tri):
            i0 = np.floor(self.lo[:, [0, 2]] / cell).astype(np.int64)
            i1 = np.floor(self.hi[:, [0, 2]] / cell).astype(np.int64)
            for k in range(len(tri)):
                for gx in range(i0[k, 0], i1[k, 0] + 1):
                    for gz in range(i0[k, 1], i1[k, 1] + 1):
                        grid.setdefault((gx, gz), []).append(k)
        self.grid = {g: np.array(ks, dtype=np.int64) for g, ks in grid.items()}

    def query(self, lo: np.ndarray, hi: np.ndarray) -> np.ndarray:
        if not len(self.tri):
            return self.tri
        cells = [self.grid[g] for g in ((gx, gz)
                 for gx in range(int(math.floor(lo[0] / self.cell)), int(math.floor(hi[0] / self.cell)) + 1)
                 for gz in range(int(math.floor(lo[2] / self.cell)), int(math.floor(hi[2] / self.cell)) + 1))
                 if g in self.grid]
        if not cells:
            return self.tri[:0]
        k = np.unique(np.concatenate(cells)) if len(cells) > 1 else cells[0]
        keep = ((self.lo[k] <= hi) & (self.hi[k] >= lo)).all(1)
        return self.tri[k[keep]]


# ------------------------------------------------------------------------------------------------ cutting


@dataclass
class Hull:
    data: hkshape.ConvexData
    centre: Vec3
    deviation: float             # sampled largest gap between the hull's top and its own ground (statistics only)


@dataclass
class PieceReport:
    model: str
    ground: int = 0              # ground triangles
    hulls: int = 0
    prisms: int = 0              # of them single-triangle prisms
    skipped: int = 0             # triangle parts left without underlay: other collision under them
    skipped_area: float = 0.0    # their area, m^2
    degenerate: int = 0          # triangles too thin for a hull
    tested: int = 0              # blocks tested (cost)
    bodies: int = 0
    deviations: list[float] = field(default_factory=list)
    note: str = ''


@dataclass
class Report:
    pieces: list[PieceReport] = field(default_factory=list)
    bodies_before: int = 0
    bodies_after: int = 0
    bytes_before: int = 0
    bytes_after: int = 0
    unknown_shapes: dict[str, int] = field(default_factory=dict)
    already: bool = False        # the MAD already had underlay bodies: left as it was
    memory: int = 0              # estimated run-time bytes of the added shapes and bodies

    @property
    def hulls(self) -> int:
        return sum(p.hulls for p in self.pieces)

    def lines(self) -> list[str]:
        out = [f'bodies {self.bodies_before} -> {self.bodies_after}, hkt {self.bytes_before} -> {self.bytes_after} bytes, '
               f'hulls {self.hulls}, est. run-time memory {self.memory / 1024:.0f} KiB'
               + (', already underlaid' if self.already else '')]
        for p in self.pieces:
            dv = np.array(p.deviations) if p.deviations else np.zeros(1)
            out.append(f'  {p.model}: ground tris {p.ground}, hulls {p.hulls} (prisms {p.prisms}), skipped {p.skipped} '
                       f'({p.skipped_area:.0f} m^2), '
                       f'degenerate {p.degenerate}, tested {p.tested}, bodies {p.bodies}, top-ground gap max {dv.max():.3f} '
                       f'p95 {np.percentile(dv, 95):.3f} mean {dv.mean():.3f} m' + (f' ({p.note})' if p.note else ''))
        if self.unknown_shapes:
            out.append(f'  shapes without geometry for the below test: {self.unknown_shapes}')
        return out


def _sample_gap(planes: np.ndarray, tri: np.ndarray) -> float:
    """Largest gap between the hull's top and the triangles, sampled on a barycentric grid (statistics)."""
    top = planes[planes[:, 1] > SIDE_NY]
    if not len(top) or not len(tri):
        return 0.0
    w = np.array([(i / 4, j / 4, 1 - i / 4 - j / 4) for i in range(5) for j in range(5 - i)])
    pts = np.einsum('sk,nkd->nsd', w, tri).reshape(-1, 3)
    y_top = (-(pts[:, [0]] * top[:, 0] + pts[:, [2]] * top[:, 2] + top[:, 3]) / top[:, 1]).min(1)
    return float(max(0.0, (y_top - pts[:, 1]).max()))


def _centre(pts: np.ndarray) -> np.ndarray:
    """A hull's local origin (its instance translation): the mean of its distinct points and them DEPTH lower, as
    _try_hull centres it."""
    p = np.unique(np.round(pts.reshape(-1, 3), 4), axis=0)
    return np.concatenate([p, p - (0.0, DEPTH, 0.0)]).mean(0)


def _try_hull(tri: np.ndarray) -> hkshape.ConvexData | None:
    """The hull of the triangles' (or a polygon's: shape (1, n, 3)) points and them DEPTH lower, about _centre."""
    pts = np.unique(np.round(tri.reshape(-1, 3), 4), axis=0)
    if len(pts) > MAX_POINTS:
        return None
    both = np.concatenate([pts, pts - (0.0, DEPTH, 0.0)])
    c = both.mean(0)
    try:
        data = hkshape.convex_data([tuple(p) for p in both - c])
    except hkshape.HullError:
        return None
    except (ValueError, ZeroDivisionError, IndexError):     # QuickHull on a flat set: no hull
        return None
    # QuickHull's answer on hundreds of nearly coplanar points is not always convex (an NW_HAIKYO602 block of 512
    # triangles: a face turned inside out, its plane 187 m off): such a hull is never written, its block is split
    return None if hkshape.hull_problems(data.hull) else data


def _prism_planes(t: np.ndarray) -> np.ndarray | None:
    """The planes (n, d; n . p + d <= 0 inside, n outward) of one triangle's prism: the triangle on top, it DEPTH lower
    at the bottom, vertical sides through its edges. None for a triangle without area seen from above. The same region
    as the convex hull _try_hull builds of its six points, without QuickHull: the tests run on every quarter, the
    hull is built only for the ones kept."""
    a, b, c = t
    n = np.cross(b - a, c - a)
    ln = float(np.linalg.norm(n))
    if ln < 1e-9 or abs(n[1]) / ln <= SIDE_NY:
        return None
    n = n / ln if n[1] > 0 else -n / ln
    out = [(*n, -float(n @ a)), (*-n, float(n @ (a - (0.0, DEPTH, 0.0))))]
    for p, q, r in ((a, b, c), (b, c, a), (c, a, b)):
        e = np.array((q[2] - p[2], 0.0, p[0] - q[0]))         # (q - p) x (0, 1, 0): horizontal, normal to the edge
        le = float(np.linalg.norm(e))
        if le < 1e-9:
            return None
        e /= le
        if e @ (r - p) > 0:
            e = -e
        out.append((*e, -float(e @ p)))
    return np.array(out)


def _quarters(t: np.ndarray) -> list[np.ndarray]:
    """A triangle cut at its edge midpoints into four (the same plane: the prisms stay on the ground)."""
    a, b, c = t
    ab, bc, ca = (a + b) / 2, (b + c) / 2, (c + a) / 2
    return [np.array(q) for q in ((a, ab, ca), (ab, b, bc), (ca, bc, c), (ab, bc, ca))]


def _area_xz(p: np.ndarray) -> float:
    x, z = p[:, 0], p[:, 2]
    return 0.5 * abs(float(x @ np.roll(z, -1) - z @ np.roll(x, -1)))


def _hull_xz(p: np.ndarray) -> np.ndarray:
    """The convex hull of points seen from above (monotone chain, collinear points dropped)."""
    order = sorted(range(len(p)), key=lambda i: (p[i, 0], p[i, 2]))

    def turn(o: int, a: int, b: int) -> float:
        return float((p[a, 0] - p[o, 0]) * (p[b, 2] - p[o, 2]) - (p[a, 2] - p[o, 2]) * (p[b, 0] - p[o, 0]))

    lower: list[int] = []
    upper: list[int] = []
    for i in order:
        while len(lower) >= 2 and turn(lower[-2], lower[-1], i) <= 1e-9:
            lower.pop()
        lower.append(i)
    for i in reversed(order):
        while len(upper) >= 2 and turn(upper[-2], upper[-1], i) <= 1e-9:
            upper.pop()
        upper.append(i)
    return p[lower[:-1] + upper[:-1]]


def _merge(polys: list[np.ndarray]) -> list[np.ndarray]:
    """Coplanar convex polygons merged pairwise while the union of two is itself convex (its hull seen from above has
    their summed area) and has at most MERGE_CORNERS corners: the same region in fewer hulls, with no test (the prism
    of the union is the union of the prisms, each of which passed)."""
    polys = list(polys)
    i = 0
    while i < len(polys):
        merged = False
        for j in range(i + 1, len(polys)):
            a, b = polys[i], polys[j]
            if (a[:, [0, 2]].min(0) > b[:, [0, 2]].max(0) + 1e-6).any() or \
                    (b[:, [0, 2]].min(0) > a[:, [0, 2]].max(0) + 1e-6).any():
                continue
            u = _hull_xz(np.concatenate([a, b]))
            area = _area_xz(a) + _area_xz(b)
            if len(u) <= MERGE_CORNERS and abs(_area_xz(u) - area) <= 1e-6 * max(area, 1.0):
                polys[i] = u
                del polys[j]
                merged = True
                break
        if not merged:
            i += 1
    return polys


def cut(gtri: np.ndarray, gindex: _Index, oindex: _Index, rep: PieceReport) -> list[Hull]:
    """The quadtree cut of one piece's ground (model space). gindex: all ground triangles (the gap test), oindex:
    other collision (the below test).

    A block is a set of ground triangles; one that fails is split by the quadtree, down to a single triangle (a prism:
    its top is the triangle, no gap). A single triangle that still meets other collision (or another ground layer)
    within DEPTH under it is quartered at its edge midpoints while its longest edge exceeds MIN_EDGE, and the parts
    that still do are left out: the hole stays at most about MIN_EDGE wider than what is under it (a buried rock under
    one of IG_HEIGEN601's 114 m ground triangles would otherwise leave the whole triangle open). The parts kept are
    merged back into convex polygons (_merge) before their hulls are built."""
    out: list[Hull] = []
    cen = gtri.mean(1)

    def fails(planes: np.ndarray, pts: np.ndarray) -> bool:
        lo = pts.min(0) - (0.0, DEPTH, 0.0)
        hi = pts.max(0)
        return (_clip_hits(_region(planes, TOLERANCE), gindex.query(lo, hi))     # a gap, or another ground layer
                or _clip_hits(_region(planes, CLEAR), oindex.query(lo, hi)))   # other collision below

    def keep(data: hkshape.ConvexData, planes: np.ndarray, c: np.ndarray, tri: np.ndarray, prism: bool) -> None:
        gap = _sample_gap(planes, tri)
        out.append(Hull(data, (float(c[0]), float(c[1]), float(c[2])), gap))
        rep.deviations.append(gap)
        rep.hulls += 1
        rep.prisms += prism

    def block(tri: np.ndarray) -> bool:
        """Several triangles: their hull kept (True), or split them (False)."""
        rep.tested += 1
        data = _try_hull(tri)
        if data is None:
            return False
        c = _centre(tri)
        planes = np.array(data.hull.planes, dtype=np.float64)
        planes[:, 3] -= planes[:, :3] @ c                     # into model space
        if fails(planes, tri.reshape(-1, 3)):
            return False
        keep(data, planes, c, tri, False)
        return True

    def single(t: np.ndarray) -> None:
        """One ground triangle: its prism, or the prisms of its quarters that pass, merged.

        A quarter's test region is the triangle's (the same top plane, the same slab under it) cut down to the
        quarter's footprint, so what meets it is what meets the triangle's region, seen from above, over that
        footprint: the hits are clipped to the triangle's region (sides not shrunk) once, the quarters are tested
        against their XZ footprints (each quarter shrunk by SIDE), the same answer as the 3D test at a fraction of
        its cost. A quarter inside one footprint is left out at once (all of its own quarters would fail too)."""
        rep.tested += 1
        planes = _prism_planes(t)
        if planes is None:
            rep.degenerate += 1
            return
        if not fails(planes, t):
            parts = [t]
        else:
            lo = t.min(0) - (0.0, DEPTH, 0.0)
            hi = t.max(0)
            feet = _Footprints(_join(_footprints(_region(planes, TOLERANCE, 0.0), gindex.query(lo, hi)),
                                     _footprints(_region(planes, CLEAR, 0.0), oindex.query(lo, hi))))
            parts = []
            level = t[None]                                     # the quarters of one depth, all tested at once
            while len(level):
                rep.tested += len(level)
                meets, inside = feet.test(level[:, :, [0, 2]])
                parts += list(level[~meets])
                edge = np.linalg.norm(np.roll(level, -1, 1) - level, axis=2).max(1)
                drop = meets & (inside | (edge <= MIN_EDGE))
                if drop.any():
                    d = level[drop]
                    rep.skipped += int(drop.sum())
                    rep.skipped_area += float(np.linalg.norm(np.cross(d[:, 1] - d[:, 0], d[:, 2] - d[:, 0]),
                                                             axis=1).sum()) / 2
                split = level[meets & ~drop]
                a, b, c = split[:, 0], split[:, 1], split[:, 2]
                ab, bc, ca = (a + b) / 2, (b + c) / 2, (c + a) / 2
                level = np.concatenate([np.stack(q, 1) for q in ((a, ab, ca), (ab, b, bc), (ca, bc, c), (ab, bc, ca))])
        todo = _merge(parts) if len(parts) > 1 else parts
        while todo:
            poly = todo.pop()
            fan = np.array([(poly[0], poly[k], poly[k + 1]) for k in range(1, len(poly) - 1)])
            data = _try_hull(poly[None])
            if data is None:
                if len(poly) > 3:                       # a merged polygon without a valid hull: its triangles
                    todo.extend(fan)
                else:
                    rep.degenerate += 1
                continue
            c = _centre(poly)
            planes = np.array(data.hull.planes, dtype=np.float64)
            planes[:, 3] -= planes[:, :3] @ c
            keep(data, planes, c, fan, True)

    stack: list[np.ndarray] = [np.arange(len(gtri))]
    while stack:
        ids = stack.pop()
        if len(ids) == 1:
            single(gtri[ids[0]])
            continue
        if block(gtri[ids]):
            continue
        c = cen[ids]
        lo, hi = c.min(0), c.max(0)
        mx, mz = (lo[0] + hi[0]) / 2, (lo[2] + hi[2]) / 2
        parts = [ids[(c[:, 0] < mx) & (c[:, 2] < mz)], ids[(c[:, 0] >= mx) & (c[:, 2] < mz)],
                 ids[(c[:, 0] < mx) & (c[:, 2] >= mz)], ids[(c[:, 0] >= mx) & (c[:, 2] >= mz)]]
        parts = [p for p in parts if len(p)]
        if len(parts) == 1:                                     # every centroid in one spot: triangle by triangle
            parts = [ids[k:k + 1] for k in range(len(ids))]
        stack.extend(parts)
    return out


# ------------------------------------------------------------------------------------------------ writing


def _memory(hulls: list[Hull], sizes: list[int]) -> int:
    """Estimated run-time bytes (hknp layouts, docs/map-redesign-re-havok.md): a convex shape ~0x60 + its hull arrays
    (vertices 16 B, planes 16 B, faces 4 B, indices 1 B, face links 4 B, vertex edges 4 B), a compound instance 0x80,
    a SIMD tree node of 4 lanes 0x80, a body 0xB0 + broadphase / motion entries ~0x100, a compound header 0x100."""
    total = 0
    for h in hulls:
        hv = h.data.hull
        total += 0x60 + 16 * len(hv.vertices) + 16 * len(hv.planes) + 4 * len(hv.faces) + 5 * len(hv.indices) \
            + 4 * len(hv.vertices) + 0x80
    nodes = sum(2 + -(-n // 3) for n in sizes)     # a sentinel, the leaves (4 lanes) and their inner nodes (~n/12)
    return total + 0x80 * nodes + len(sizes) * (0x100 + 0xB0 + 0x100)


def _cinfos(tf: hkfile.Tagfile) -> tuple[hkfile.Block, hkfile.Block]:
    """(the system data, its body cinfo array) of the scene's first system."""
    scene = tf.root_variant('hknpPhysicsSceneData')
    system = scene.value['systemDatas'].target[0].target
    return system, system.value['bodyCinfos'].target


def build(mad: bytes, lookup: MapLookup) -> tuple[bytes, Report]:
    """The MAD with underlay bodies, and what was done."""
    marc = bigmap.Marc.parse(mad)
    hkt = marc.get('collision.hkt')
    rep = Report(bytes_before=len(hkt))
    shapes = Shapes(hkt)
    rep.bodies_before = rep.bodies_after = len(shapes.bodies)
    rep.bytes_after = len(hkt)
    if any(TAG in name for name, *_ in shapes.bodies):
        rep.already = True
        return mad, rep
    pieces = {m: f for m, f in lookup.terrain.items() if f is not None}
    missing = [m for m, f in lookup.terrain.items() if f is None]
    for m in missing:
        rep.pieces.append(PieceReport(m, note='FMB missing: the install is broken, no underlay'))
    if not pieces:
        return mad, rep
    model_of = [name.split('.', 1)[0].lower() for name, *_ in shapes.bodies]
    # every body placed by its model's records, in world space
    world: list[tuple[str, int, bool, np.ndarray]] = []       # model, placement, is mesh, triangles
    for k, model in enumerate(model_of):
        places = lookup.placements.get(model)
        if not places:
            continue
        tri, mesh = shapes.body(k)
        if not len(tri):
            continue
        for p, (pos, rot) in enumerate(places):
            world.append((model, p, mesh, tri @ _rotation(rot).T + np.array(pos)))
    rep.unknown_shapes = dict(shapes.unknown)

    tf = hkfile.read(hkt)
    system, cinfos = _cinfos(tf)
    names = [cinfos[j]['name'].string() for j in range(cinfos.count)]
    added: list[tuple[int, str, hkfile.Block]] = []           # template cinfo index, name, shape
    all_hulls: list[Hull] = []
    sizes: list[int] = []
    for model, fmb in sorted(pieces.items()):
        pr = PieceReport(model)
        rep.pieces.append(pr)
        tmpl = next((j for j, mo in enumerate(model_of) if mo == model and shapes.bodies[j][1]
                     and shapes.shape(shapes.bodies[j][1])[1]), None)
        if tmpl is None:
            pr.note = 'no ground body in the MAD (the piece does not collide)'
            continue
        places = lookup.placements.get(model, [])
        gtri, other_fmb = ground(fmb)
        pr.ground = len(gtri)
        if not len(gtri):
            pr.note = 'no ground triangles'
            continue
        glo = gtri.reshape(-1, 3).min(0) - (0.0, DEPTH, 0.0)
        ghi = gtri.reshape(-1, 3).max(0)
        others = [other_fmb]
        for p, (pos, rot) in enumerate(places):
            inv = _rotation(rot)
            for wm, wp, mesh, w in world:
                if wm == model and wp == p and mesh:
                    continue                                    # this placement's own ground: the FMB stands for it
                loc = (w - np.array(pos)) @ inv                 # world -> this placement's model space (R^T)
                lo, hi = loc.min(1), loc.max(1)
                keep = ((lo <= ghi) & (hi >= glo)).all(1)
                if keep.any():
                    others.append(loc[keep])
        oindex = _Index(np.concatenate(others) if others else np.zeros((0, 3, 3)))
        gindex = _Index(gtri)
        hulls = cut(gtri, gindex, oindex, pr)
        all_hulls += hulls
        node = names[tmpl].split('.', 1)[1] if '.' in names[tmpl] else model
        prefix = names[tmpl].split('.', 1)[0]
        for k in range(0, len(hulls), COMPOUND_LIMIT):
            part = hulls[k:k + COMPOUND_LIMIT]
            children = [((0.0, 0.0, 0.0, 1.0), h.centre, hkshape.write_convex(tf, h.data)) for h in part]
            comp = hkshape.write_compound(tf, children)
            added.append((tmpl, f'{prefix}.{node}{TAG}{k // COMPOUND_LIMIT}', comp))
            sizes.append(len(part))
            pr.bodies += 1
    if not added:
        return mad, rep
    new = tf.new(cinfos.type, cinfos.count + len(added))
    for j in range(cinfos.count):
        cinfos.copy_element(j, new, j)
    for k, (tmpl, name, comp) in enumerate(added, cinfos.count):
        cinfos.copy_element(tmpl, new, k)
        e = new[k]
        e['shape'].set_target(comp)
        e['name'].set_target(tf.string(name))
        e['collisionFilterInfo'].set_int(FILTER_INFO)
        e['position'].set_vec((0.0, 0.0, 0.0))
        e['orientation'].set_vec((0.0, 0.0, 0.0, 1.0))
    system.value['bodyCinfos'].set_target(new)
    out = tf.write()
    marc.put('collision.hkt', out)
    rep.bodies_after = new.count
    rep.bytes_after = len(out)
    rep.memory = _memory(all_hulls, sizes)
    return marc.build(), rep


def underlay(mad: bytes, lookup: MapLookup) -> bytes:
    """The MAD with underlay bodies under its FMB ground (the same bytes when it has no ground or has them already)."""
    return build(mad, lookup)[0]


def underlaid(mad: bytes) -> bool:
    """The MAD has underlay bodies."""
    return any(TAG in name for name, *_ in Shapes(bigmap.Marc.parse(mad).get('collision.hkt')).bodies)


def strip(mad: bytes) -> bytes:
    """The MAD without its underlay bodies (the inverse of `underlay`: the writer leaves nothing unreachable, so their
    shapes go with them)."""
    marc = bigmap.Marc.parse(mad)
    tf = hkfile.read(marc.get('collision.hkt'))
    system, cinfos = _cinfos(tf)
    keep = [j for j in range(cinfos.count) if TAG not in cinfos[j]['name'].string()]
    if len(keep) == cinfos.count:
        return mad
    new = tf.new(cinfos.type, len(keep))
    for k, j in enumerate(keep):
        cinfos.copy_element(j, new, k)
    system.value['bodyCinfos'].set_target(new)
    marc.put('collision.hkt', tf.write())
    return marc.build()


# ------------------------------------------------------------------------------------------------ read back


def verify(mad: bytes) -> tuple[list[str], dict]:
    """(problems, stats) of a MAD's underlay bodies: every one static, filter info FILTER_INFO, a compound of convex
    hulls within its limits whose arrays are consistent and whose box holds its instances."""
    tf = hkfile.read(bigmap.Marc.parse(mad).get('collision.hkt'))
    problems: list[str] = []
    stats = dict(bodies=0, underlay_bodies=0, hulls=0, max_vertices=0)
    for b in hkfile.Physics(tf).bodies():
        stats['bodies'] += 1
        if TAG not in b.name:
            continue
        stats['underlay_bodies'] += 1
        if b.filter_info != FILTER_INFO:
            problems.append(f'{b.name}: filter info {b.filter_info:#x}')
        if b.motion_type != 0:
            problems.append(f'{b.name}: motion type {b.motion_type}')
        sh = b.shape
        if sh is None or sh.type.full_name != 'hknpCompoundShape':
            problems.append(f'{b.name}: not a compound')
            continue
        insts = hkshape.instances(sh)
        if len(insts) > COMPOUND_LIMIT:
            problems.append(f'{b.name}: {len(insts)} instances')
        (lo, hi), _ = hkshape.compound_bounds(sh)
        for q, t, s, child in insts:
            if child is None or child.type.full_name != 'hknpConvexShape':
                problems.append(f'{b.name}: an instance is not a convex shape')
                continue
            h = hkshape.read_hull(child)
            stats['hulls'] += 1
            stats['max_vertices'] = max(stats['max_vertices'], len(h.vertices))
            for msg in hkshape.hull_problems(h):
                problems.append(f'{b.name}: {msg}')
            box = hkshape.instance_box((q, t, s, child))
            if box is None or any(box[0][i] < lo[i] - 1e-3 or box[1][i] > hi[i] + 1e-3 for i in range(3)):
                problems.append(f'{b.name}: an instance outside the compound box')
    return problems, stats
