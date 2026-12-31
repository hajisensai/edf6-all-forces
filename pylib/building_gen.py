"""Building footprints -> destructible map objects in extra map packs (docs/notes/streamworld-buildings.md).

A footprint (pylib/building_footprints.py: rings in the site frame, heights, roof) becomes
  * a MODEL: walls (one quad per ring edge, a concrete skirt below the ground line for slopes), a roof (flat: the polygon
    ear-clipped with its holes; gabled / hipped on rectangles, hipped on the other outlines without a hole: building_roof), procedural facade / roof textures (one tile = one bay x
    one storey), as map_build writes X-Morph's static models (one kind-2 bone, one object, a mesh per material);
    a collision body `<stem>.<stem>` (hknpCompressedMeshShape of the main mesh, hkcms_build, like the stock buildings'
    main bodies); the `_hk` debris the stock breaks it into where the voxels do not have it (pylib/building_hk.py: storey
    slabs x cells, a bone, a convex body and a map.mapo +0x58 child per piece); a voxel recipe (pylib/voxel_recipe.py);
  * a PLACEMENT: the model's origin at the footprint's minimum-area-rectangle centre, on the highest ground under the
    footprint, turned about +Y.
Footprints of the same shape (rings quantised in their own rectangle frame, height, roof, style, tint, skirt) share a
model inside a pack. Packs are cut by the 1024 m stream blocks (pylib/streamworld.py BLOCK), every pack its own textures
(they bind inside the RAB that opens) and its own name prefix (a name two packs' indexes have is the first pack's).

Frame (docs/notes/streamworld-data.md §3, the ground's: pylib/hires_format.py SiteGround): EDF x = -east (west), y = up,
z = north, of the place's origin (right-handed, y up); yaw degrees counter-clockwise seen from above (from +x towards
-z), the mapb rotation's right-handed R_y; model local (a, b) (east-like, north-like in the rectangle frame) -> (x, z) =
(a, -b), so a model unturned in the rectangle frame is turned half round in the world: yaw = angle + 180.

    Generator(...).add(footprint) ... .build() -> Result      the packs' files, the object table, the stats
    validate(result) -> list[str]                               problems (empty: every object resolves in its pack)
"""
from __future__ import annotations

import functools
import hashlib
import json
import math
import struct
from dataclasses import dataclass, field
from types import SimpleNamespace

import numpy as np

import bigmap
import building_far
import building_footprints as bf
import building_hk
import building_roof
import detmath
import hkcms_build
import map_build
import map_pack_index
import map_resources
import mapo_hk
import mdb
import texfile
import texfile_accel
import voxel_recipe

FORMAT = 'EDF6 building objects'
VERSION = 5                       # 2: the models' `_hk` debris pair; 3: a model is a part a storey slab (+ its structure);
                                  # 4: `dy`, an object's and a far group's height over the runtime's ground at its pos;
                                  # 5: a debris bone at its body's position (all at the model's origin before: the
                                  # pieces' rigid bodies started in the ground, off what was drawn).
                                  # A building's row has one part since (the voxels break it) and no `structure`: the
                                  # trees' rows are as they were, and the model pack's .WOODS tables with them
DATA_VERSION = 4                  # in every stable id: bump when the same input would place different objects
BLOCK = 1024.0                    # the stream block (pylib/streamworld.py BLOCK)
QUANT = 0.25                      # m: ring vertices in their rectangle frame
BOX_QUANT = 0.5                   # m: rectangles' sides (more sharing)
H_QUANT = 0.5                     # m: wall / roof heights
SKIRT_QUANT = 1.0                 # m
SKIRT_MIN = 1.0                   # m below the highest ground under the footprint, always
SKIRT_MAX = 40.0
BAY_M = 4.0                       # facade tile width
STOREY_M = 3.2                    # facade tile height
TEX = 256                         # px, every texture square
PACK_MB_MAX = 50.0                # a pack bigger than this (its files) is cut in four
PREFIX_MAX = 26                   # stem prefix; stems stay under kStemMax - 8 (src/streamworld_objects_logic.h)
DUR_MIN, DUR_MAX = 20.0, 5000.0
MERGE_BOX_DIST = 1.0              # m, merge: a hole-free outline this close to its rectangle everywhere is boxed
MERGE_CORNERS = 8
MERGE_ROOF = 1.0                  # m: roof heights with merge
MERGE_SKIRTS = (4.0, 12.0, SKIRT_MAX)  # m: deeper is free (the same quads, under ground)
ID_MASK = (1 << 63) - 1
ROOF_CORNERS = 16                 # an outline of more is flat
FAR_ID_BASE = 0x40000000           # far group ids: stable_id(cx, cz, FAR_ID_BASE + k), apart from the objects'
DONOR_MAD = map_build.DONOR_MAD

# facade styles: (tile painter, tints)
TINTS = {
    'office': [(70, 96, 122), (92, 104, 110), (58, 84, 88)],
    'apartment': [(214, 206, 190), (188, 186, 182), (200, 180, 160)],
    'house': [(222, 214, 196), (196, 184, 168), (180, 190, 196)],
    'old_eu': [(226, 210, 170), (214, 176, 140), (206, 196, 186)],
    'industrial': [(150, 156, 160), (120, 140, 160), (130, 150, 128)],
}
ROOFS = {'roof_flat': (128, 126, 120), 'roof_red': (150, 70, 50), 'roof_grey': (86, 90, 96)}
BASE = 'base'
# The palette above as the eye wants it; the textures carry it times a gain, the stock maps' albedo range. The game's
# sun lifts an upward face about 2.2 times (IG_HEIGEN601: its terrain colour map's mean (32, 30, 19) shows as
# (70, 67, 43)), so the first live shots (2026-12-14) showed the flat roof's 127 as a solid 255 and the walls' 183 at
# 250 with half their pixels clipped. The stock buildings' own (NW_DANTI01's building meshes): roofs 70..87 (the
# danchi roof tiles 87, sk_tile202 70, the far city's roofs 80), walls 53..147 (a white house wall 147).
# ALBEDO_GAIN 0.62 (walls, skirt): the brightest wall 138.
# ROOF_GAIN (roofs): 0.62 was calibrated on the 2.2 above, but the live shots after it (2026-12-15) measured the roof
# lifted about 3.35 times (mean (254, 254, 246) with 20.9 % of the pixels clipped; walls (173, 165, 137): 1.5 times,
# ground (79, 74, 47)): the roof's lit value is 3.35 x its albedo, so 0.40 puts the flat roof at 50 (about 168 lit) and the
# brightest roof (red tiles) under 235 lit.
ALBEDO_GAIN = 0.62
ROOF_GAIN = 0.40
ROOF_LIT = 3.35                   # the measured lift of an upward face (the test's bound)


# ------------------------------------------------------------------------------------------------ textures
def _noise(rng: np.random.Generator, amp: float) -> np.ndarray:
    def normal(n: int) -> np.ndarray:                   # out of uniforms, additions only: the same on every machine
        total = np.zeros((n, n))
        for _ in range(12):
            total += rng.random((n, n))
        return total - 6.0
    n = np.kron(normal(TEX // 8), np.ones((8, 8)))
    n = 0.5 * n + 0.5 * normal(TEX)
    return n * amp


def _rect(img: np.ndarray, x0: float, y0: float, x1: float, y1: float, rgb) -> None:  # noqa: ANN001
    img[int(y0 * TEX):int(y1 * TEX), int(x0 * TEX):int(x1 * TEX)] = rgb


CUT = 'cut_'                      # `cut_<texture>`: that texture darkened, a debris piece's broken faces (building_hk)
CUT_SHADE = 0.55


def cut_tex(name: str) -> str:
    """The broken-face texture of the building texture `name`: the same picture darkened (texture_pixels)."""
    return CUT + name


def texture_pixels(name: str) -> np.ndarray:
    """The TEX x TEX RGB uint8 image of a texture `<style>_<tint>` / roof / base (row 0 the top: the storey's ceiling;
    u across one bay), or `cut_<one of those>`: it times CUT_SHADE. Deterministic."""
    if name.startswith(CUT):
        return (texture_pixels(name[len(CUT):]).astype(np.float64) * CUT_SHADE).astype(np.uint8)
    rng = np.random.default_rng(int(hashlib.sha1(name.encode()).hexdigest()[:8], 16))
    img = np.zeros((TEX, TEX, 3), np.float64)
    if name in ROOFS or name == BASE:
        rgb = ROOFS.get(name, (150, 148, 142))
        img[:] = rgb
        img += _noise(rng, 10.0)[..., None]
        if name in ('roof_red', 'roof_grey'):           # tile courses: 8 rows a tile, dark seams
            y = np.arange(TEX)
            img[(y % 32) < 3] *= 0.6
            x = np.arange(TEX)
            for r in range(8):
                off = 16 * (r % 2)
                img[r * 32:(r + 1) * 32, ((x + off) % 32) < 2] *= 0.75
        if name == 'roof_flat':
            img[:, :4] *= 0.8
            img[:4, :] *= 0.8
        return np.clip(img * (ROOF_GAIN if name in ROOFS else ALBEDO_GAIN), 0, 255).astype(np.uint8)
    style, tint = name.rsplit('_', 1)
    wall = np.array(TINTS[style][int(tint)], np.float64)
    img[:] = wall
    img += _noise(rng, 6.0)[..., None]
    glass = np.array((48, 62, 78), np.float64)
    frame = wall * 0.7
    if style == 'office':
        img[:] = wall * 0.85 + glass * 0.15
        img += _noise(rng, 4.0)[..., None]
        _rect(img, 0.0, 0.78, 1.0, 1.0, wall * 0.55 + 60)       # spandrel
        for k in range(4):
            _rect(img, k / 4, 0.0, k / 4 + 0.02, 1.0, (170, 174, 178))
        _rect(img, 0.0, 0.76, 1.0, 0.79, (170, 174, 178))
    elif style == 'apartment':
        _rect(img, 0.12, 0.18, 0.88, 0.70, frame)
        _rect(img, 0.15, 0.21, 0.85, 0.67, glass)
        _rect(img, 0.49, 0.21, 0.51, 0.67, frame)
        _rect(img, 0.0, 0.70, 1.0, 0.74, wall * 0.8)             # slab edge
        _rect(img, 0.0, 0.74, 1.0, 0.92, wall * 0.92 + 8)        # balcony parapet
        _rect(img, 0.0, 0.92, 1.0, 1.0, wall * 0.75)
    elif style == 'house':
        _rect(img, 0.30, 0.30, 0.70, 0.66, frame)
        _rect(img, 0.33, 0.33, 0.67, 0.63, glass)
        _rect(img, 0.0, 0.94, 1.0, 1.0, wall * 0.8)
    elif style == 'old_eu':
        _rect(img, 0.0, 0.0, 1.0, 0.07, wall * 0.82)             # cornice
        _rect(img, 0.32, 0.16, 0.68, 0.86, frame * 0.9)
        _rect(img, 0.35, 0.20, 0.65, 0.84, glass)
        _rect(img, 0.49, 0.20, 0.51, 0.84, frame)
        _rect(img, 0.30, 0.12, 0.70, 0.16, wall * 0.75)          # lintel
        _rect(img, 0.30, 0.86, 0.70, 0.89, wall * 0.75)          # sill
    elif style == 'industrial':
        x = np.arange(TEX)
        img *= (0.9 + 0.1 * np.array([detmath.turn(22.5 * (k % 16))[1] for k in x.tolist()]))[None, :, None]
        _rect(img, 0.05, 0.10, 0.95, 0.24, frame)
        _rect(img, 0.07, 0.12, 0.93, 0.22, glass)
    else:
        raise ValueError(f'no texture {name}')
    return np.clip(img * ALBEDO_GAIN, 0, 255).astype(np.uint8)


@functools.cache
def texture_dds(name: str) -> bytes:
    """One of a few, in every pack of every place."""
    rgb = texture_pixels(name)
    rgba = np.concatenate([rgb, np.full((TEX, TEX, 1), 255, np.uint8)], axis=2)
    return texfile_accel.bc7_dds(texfile.Image(TEX, TEX, bytearray(rgba.tobytes())))


# ------------------------------------------------------------------------------------------------ 2-D helpers
def _hull(p: np.ndarray) -> np.ndarray:
    pts = sorted(set(map(tuple, np.round(p, 6))))
    if len(pts) < 3:
        return np.array(pts)

    def half(seq):  # noqa: ANN001, ANN202
        out: list = []
        for q in seq:
            while len(out) >= 2 and ((out[-1][0] - out[-2][0]) * (q[1] - out[-2][1])
                                     - (out[-1][1] - out[-2][1]) * (q[0] - out[-2][0])) <= 0:
                out.pop()
            out.append(q)
        return out
    lo, hi = half(pts), half(pts[::-1])
    return np.array(lo[:-1] + hi[:-1])


def min_rect(ring: np.ndarray) -> tuple[float, np.ndarray, float, float]:
    """(angle rad in [-pi/4, pi/4), centre (e, n), width along the angle, depth across) of the minimum-area rectangle."""
    h = _hull(ring)
    best = None
    for i in range(len(h)):
        d = h[(i + 1) % len(h)] - h[i]
        if math.hypot(*d) < 1e-6:
            continue
        a = math.atan2(d[1], d[0])
        a = (a + math.pi / 4) % (math.pi / 2) - math.pi / 4
        c, s = math.cos(a), math.sin(a)
        loc = h @ np.array([[c, -s], [s, c]])
        lo, hi = loc.min(0), loc.max(0)
        ar = float(np.prod(hi - lo))
        if best is None or ar < best[0] - 1e-6:
            mid = (lo + hi) / 2
            best = (ar, a, np.array([mid[0] * c - mid[1] * s, mid[0] * s + mid[1] * c]), float(hi[0] - lo[0]),
                    float(hi[1] - lo[1]))
    if best is None:
        raise ValueError('degenerate ring')
    return best[1], best[2], best[3], best[4]


def to_local(ring: np.ndarray, angle: float, centre: np.ndarray) -> np.ndarray:
    c, s = math.cos(angle), math.sin(angle)
    return (ring - centre) @ np.array([[c, -s], [s, c]])


def _canon_ring(q: np.ndarray) -> tuple:
    """A quantised ring (ints) as a tuple starting at its smallest vertex (so equal shapes key equal)."""
    k = min(range(len(q)), key=lambda i: (q[i][0], q[i][1]))
    return tuple(tuple(int(v) for v in q[(k + i) % len(q)]) for i in range(len(q)))


MOST_CORNERS = 4096                 # of all rings of a plan: src/voxel_source.cpp kMostCorners (the real places' have 211 at the most)
MOST_PAIRS = 1 << 26                # of edges looked at before an outline is given up


def uncrossed(rings: tuple) -> tuple:
    """Quantised rings none of whose edges cross. Rounding the corners of a sliver to the lattice can lay one side of it over
    the other (or a hole's edge over the outline's): where two edges cross, both get the lattice point nearest to it as a
    corner, and what is no wider than nothing then goes: a hole that lies along the outline is a notch in it. Rings that do
    not cross come back as they are; one that is there twice (Prague's data has such a court) once."""
    once = dict.fromkeys(tuple(r) for r in rings)
    if len(once) != len(rings):
        rings = tuple(once)
    out, pairs = [list(r) for r in rings], 0
    for _ in range(1000):
        edges = [(k, i, r[i], r[(i + 1) % len(r)]) for k, r in enumerate(out) for i in range(len(r))]
        pairs += len(edges) ** 2
        if len(edges) > MOST_CORNERS:
            raise ValueError('an outline of too many corners')
        if pairs > MOST_PAIRS:
            break
        hit = bf.first_crossing([e[2] for e in edges], [e[3] for e in edges])
        if hit is None:
            return tuple(_canon_ring(np.array(r)) for r in out) if out != [list(r) for r in rings] else rings
        hit = tuple(edges[k] for k in hit)
        (_, _, a, b), (_, _, c, d) = hit
        # a + (b - a) t / whole, whole numbers up to the rounding
        whole = (b[0] - a[0]) * (d[1] - c[1]) - (b[1] - a[1]) * (d[0] - c[0])
        t = (c[0] - a[0]) * (d[1] - c[1]) - (c[1] - a[1]) * (d[0] - c[0])
        if whole < 0:
            whole, t = -whole, -t
        at = tuple(a[k] + (2 * (b[k] - a[k]) * t + whole) // (2 * whole) for k in (0, 1))
        for k, i, *_ in sorted((e[:2] for e in hit), reverse=True):       # the later corner first: the numbers before it stay
            out[k].insert(i + 1, at)
        for k in {e[0] for e in hit}:
            out[k] = _spikeless(out[k])
        for hole in [r for r in out[1:] if len(r) >= 3]:
            way = {(hole[i - 1], hole[i]): i for i in range(len(hole))}
            i = next((i for i in range(len(out[0])) if (out[0][i], out[0][i - 1]) in way), None)
            if i is not None:                                             # the outline round to there, the hole round to here
                j = way[out[0][i], out[0][i - 1]]
                out[0] = _spikeless(out[0][i:] + out[0][:i] + (hole[j:] + hole[:j])[1:-1])
                out.remove(hole)
        if len(out[0]) < 3:
            raise ValueError('an outline that is nothing once its crossings are gone')
        out = out[:1] + [r for r in out[1:] if len(r) >= 3]
    raise ValueError('an outline that goes on crossing itself')


def _spikeless(ring: list) -> list:
    """Without repeated corners, corners on a straight edge and edges that go out and straight back."""
    i = 0
    while len(ring) >= 3 and i < len(ring):
        a, b, c = ring[i - 1], ring[i], ring[(i + 1) % len(ring)]
        if _cross2(a, b, c) == 0:
            ring.pop(i)
            i = max(0, i - 2)
        else:
            i += 1
    return ring if len(ring) >= 3 and all(_cross2(ring[k - 1], ring[k], ring[(k + 1) % len(ring)]) for k in range(len(ring))) else ring[:2]


def _cross2(o, a, b) -> float:  # noqa: ANN001
    return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])


def _bridge(outer: list, hole: list, others: list) -> list:
    """The outer ring (CCW, list of points) with a CW hole joined in by a two-way bridge from the hole's rightmost vertex
    to the nearest outer vertex it sees (crossing no edge of the outer ring, the hole or the holes not joined yet)."""
    hi = max(range(len(hole)), key=lambda i: (hole[i][0], hole[i][1]))
    m = hole[hi]
    best, bd = None, None
    for i, p in enumerate(outer):
        ok = not any(bf._segments_cross(m, p, o[j], o[(j + 1) % len(o)]) for o in others for j in range(len(o)))
        for j in range(len(outer)):
            a, b = outer[j], outer[(j + 1) % len(outer)]
            if j == i or (j + 1) % len(outer) == i:
                continue
            if bf._segments_cross(m, p, a, b):
                ok = False
                break
        if ok:
            for j in range(len(hole)):
                a, b = hole[j], hole[(j + 1) % len(hole)]
                if j == hi or (j + 1) % len(hole) == hi:
                    continue
                if bf._segments_cross(m, p, a, b):
                    ok = False
                    break
        mid = ((m[0] + p[0]) / 2, (m[1] + p[1]) / 2)
        if ok and bf.point_in_ring(mid, np.array(outer)) and not bf.point_in_ring(mid, np.array(hole)):
            d = (p[0] - m[0]) ** 2 + (p[1] - m[1]) ** 2
            if bd is None or d < bd:
                best, bd = i, d
    if best is None:
        raise ValueError('no bridge to a hole')
    ring = hole[hi:] + hole[:hi + 1]
    return outer[:best + 1] + ring + outer[best:]


def _strips(outer: np.ndarray, holes: list[np.ndarray]) -> np.ndarray:
    """triangulate, for rings that may touch but not cross: from corner to corner along b, what lies between two sides."""
    sides = [(*(p if p[1] < q[1] else q), *(q if p[1] < q[1] else p)) for r in (outer, *holes)
             for p, q in zip(np.asarray(r).tolist(), np.roll(r, -1, 0).tolist()) if p[1] != q[1]]
    levels = sorted({b for r in (outer, *holes) for _, b in np.asarray(r).tolist()})
    out = []
    for low, high in zip(levels, levels[1:]):
        # where each side is at the strip's bottom and top; what comes to the same in both is one
        at = sorted({tuple(a0 if b == b0 else a1 if b == b1 else a0 + (a1 - a0) * (b - b0) / (b1 - b0) for b in (low, high))
                     for a0, b0, a1, b1 in sides if b0 <= low and b1 >= high}, key=sum)
        for (p, q), (r, s) in zip(at, at[1:]):
            mid = ((p + q + r + s) / 4, (low + high) / 2)
            if bf.point_in_ring(mid, np.asarray(outer)) and not any(bf.point_in_ring(mid, np.asarray(h)) for h in holes):
                out += [t for t in (((p, low), (r, low), (s, high)), ((p, low), (s, high), (q, high))) if _cross2(*t) > 1e-9]
    return np.array(out, np.float64).reshape(-1, 3, 2)


def triangulate(outer: np.ndarray, holes: list[np.ndarray] = ()) -> np.ndarray:
    """Triangles (k, 3, 2) of a polygon (outer CCW, holes CW) by ear clipping (holes bridged in first). CCW triangles.
    Every ear is the way round it should be, so together they cover the polygon once, unless a corner that is none had to go
    (corners on one another, on a side or on a bridge): such a polygon is cut in strips."""
    poly = [tuple(p) for p in outer]
    todo = [[tuple(p) for p in h] for h in sorted(holes, key=lambda r: -float(r[:, 0].max()))]
    while todo:
        h = todo.pop(0)
        poly = _bridge(poly, h, todo)
    idx = list(range(len(poly)))
    out = []
    guard = 0
    while len(idx) > 3 and guard < 10 * len(poly) * len(poly):
        guard += 1
        n = len(idx)
        cut = False
        for k in range(n):
            i0, i1, i2 = idx[k - 1], idx[k], idx[(k + 1) % n]
            a, b, c = poly[i0], poly[i1], poly[i2]
            if _cross2(a, b, c) <= 1e-9:
                continue
            inside = False
            for j in idx:
                if j in (i0, i1, i2):
                    continue
                p = poly[j]
                if p in (a, b, c):
                    continue
                if _cross2(a, b, p) >= -1e-9 and _cross2(b, c, p) >= -1e-9 and _cross2(c, a, p) >= -1e-9:
                    inside = True
                    break
            if inside:
                continue
            out.append((a, b, c))
            idx.pop(k)
            cut = True
            break
        if not cut:      # a corner on a straight line may go
            k = next((k for k in range(n) if abs(_cross2(poly[idx[k - 1]], poly[idx[k]], poly[idx[(k + 1) % n]])) <= 1e-9), None)
            if k is None:
                return _strips(outer, holes)
            idx.pop(k)
    if len(idx) != 3 or _cross2(*(poly[i] for i in idx)) < -1e-9:
        return _strips(outer, holes)
    if _cross2(*(poly[i] for i in idx)) > 1e-9:
        out.append(tuple(poly[i] for i in idx))
    return np.array(out, np.float64).reshape(-1, 3, 2)


# ------------------------------------------------------------------------------------------------ meshes
@dataclass
class Part:
    tex: str
    pos: list = field(default_factory=list)
    nrm: list = field(default_factory=list)
    uv: list = field(default_factory=list)
    tris: list = field(default_factory=list)

    def tri(self, p3: np.ndarray, n: np.ndarray, uv: np.ndarray) -> None:
        """One triangle: points (3, 3) wound counter-clockwise seen from the front (the stock buildings' winding:
        cross(b - a, c - a) along the normal)."""
        k = len(self.pos)
        self.pos += list(p3)
        self.nrm += [n] * 3
        self.uv += list(uv)
        self.tris.append((k, k + 1, k + 2))

    def quad(self, p4: np.ndarray, n: np.ndarray, uv4: np.ndarray) -> None:
        self.tri(p4[[0, 1, 2]], n, uv4[[0, 1, 2]])
        self.tri(p4[[0, 2, 3]], n, uv4[[0, 2, 3]])

    def arrays(self) -> SimpleNamespace:
        return SimpleNamespace(tex=self.tex, pos=np.array(self.pos, np.float32).reshape(-1, 3),
                               nrm=np.array(self.nrm, np.float32).reshape(-1, 3), uv=np.array(self.uv, np.float32).reshape(-1, 2),
                               tris=np.array(self.tris, np.int64).reshape(-1, 3))


def _p3(a: float, y: float, b: float) -> np.ndarray:
    return np.array([a, y, -b])            # model local (a, b) -> (x, z) = (a, -b)


def _walls(part: Part, ring: np.ndarray, y0: float, y1: float, storeys: float, v_of) -> None:  # noqa: ANN001
    n = len(ring)
    for i in range(n):
        a, b = ring[i], ring[(i + 1) % n]
        d = b - a
        ln = detmath.length(*d)
        if ln < 1e-6:
            continue
        nrm = _p3(d[1] / ln, 0.0, -d[0] / ln)      # outward (right of the CCW edge)
        bays = max(1.0, round(ln / BAY_M)) if ln >= BAY_M / 2 else ln / BAY_M
        p = np.array([_p3(a[0], y0, a[1]), _p3(b[0], y0, b[1]), _p3(b[0], y1, b[1]), _p3(a[0], y1, a[1])])
        uv = np.array([[0.0, v_of(y0)], [bays, v_of(y0)], [bays, v_of(y1)], [0.0, v_of(y1)]])
        part.quad(p, nrm, uv)


def _flat_roof(part: Part, outer: np.ndarray, holes: list[np.ndarray], y: float) -> None:
    up = np.array([0.0, 1.0, 0.0])
    for t in triangulate(outer, holes):
        # CCW in (a, b) seen from above -> with z = -b the points' cross product points +y
        p = np.array([_p3(q[0], y, q[1]) for q in t])
        part.tri(p, up, t / 8.0)


def _pitched(roof: Part, facade: Part, w: float, d: float, y: float, rh: float, kind: str, v_of) -> None:  # noqa: ANN001
    """A gabled / hipped roof on the rectangle [-w/2, w/2] x [-d/2, d/2] (local a, b), eaves at y, ridge at y + rh."""
    swap = d > w
    L, S = (d, w) if swap else (w, d)

    def P(u: float, v: float, yy: float) -> np.ndarray:        # u along the ridge, v across
        return _p3(v, yy, u) if swap else _p3(u, yy, v)

    def face(pts: list, ref: np.ndarray, uvs: np.ndarray, part: Part) -> None:
        p = np.array(pts)
        n = np.cross(p[1] - p[0], p[2] - p[0])
        n /= max(detmath.norm(n), 1e-9)
        if detmath.dot(n, ref) < 0:
            p = p[::-1]
            uvs = uvs[::-1]
            n = -n
        if len(p) == 3:
            part.tri(p, n, uvs)
        else:
            part.quad(p, n, uvs)

    hl, hs = L / 2, S / 2
    ridge = hl if kind == 'gabled' else max(hl - hs, 0.0)     # half the ridge's length
    top = y + rh
    slope = detmath.length(hs, rh) / 4.0
    for sgn in (1, -1):        # the two long faces
        out = P(0.0, sgn, 0.0) - P(0.0, 0.0, 0.0)
        out = out + np.array([0.0, 1.0, 0.0])
        pts = [P(-hl, sgn * hs, y), P(hl, sgn * hs, y), P(ridge, 0.0, top), P(-ridge, 0.0, top)]
        uvs = np.array([[-hl / 4, slope], [hl / 4, slope], [ridge / 4, 0.0], [-ridge / 4, 0.0]])
        if ridge < 1e-6:
            face(pts[:3], out, uvs[:3], roof)
        else:
            face(pts, out, uvs, roof)
    for sgn in (1, -1):        # the two ends
        out = P(sgn, 0.0, 0.0) - P(0.0, 0.0, 0.0)
        if kind == 'gabled':
            pts = [P(sgn * hl, -hs, y), P(sgn * hl, hs, y), P(sgn * hl, 0.0, top)]
            uvs = np.array([[-hs / BAY_M, v_of(y)], [hs / BAY_M, v_of(y)], [0.0, v_of(top)]])
            face(pts, out, uvs, facade)
        else:
            out = out + np.array([0.0, 1.0, 0.0])
            pts = [P(sgn * hl, -hs, y), P(sgn * hl, hs, y), P(sgn * ridge, 0.0, top)]
            uvs = np.array([[-hs / 4, slope], [hs / 4, slope], [0.0, 0.0]])
            face(pts, out, uvs, roof)


def _roof(roof: Part, facade: Part, s: Shape, outer: np.ndarray, v_of) -> None:  # noqa: ANN001
    """The roof on the top: a flat one, a gabled / hipped rectangle, or any other outline's hipped one (building_roof)."""
    if s.roof == 'flat':
        _flat_roof(roof, outer, s.holes(), s.height)
        return
    if len(outer) == 4 and len({float(a) for a, _ in outer}) == 2 and len({float(b) for _, b in outer}) == 2:
        lo, hi = outer.min(0), outer.max(0)
        _pitched(roof, facade, float(hi[0] - lo[0]), float(hi[1] - lo[1]), s.height, s.roof_height, s.roof, v_of)
        return
    got = building_roof.faces(outer)
    if got is None:
        raise ValueError(f'no hipped roof on {s.rings[0]}: place() makes such an outline flat')
    k = s.roof_height / got[1]                                  # m up a metre in
    run = detmath.length(1.0, k)
    for side, poly in got[0]:
        a, b = outer[side], outer[(side + 1) % len(outer)]
        d = (b - a) / detmath.length(*(b - a))
        n = _p3(d[1] * k / run, 1.0 / run, -d[0] * k / run)      # outwards and up
        p = np.array([_p3(x, s.height + k * t, y) for x, y, t in poly])
        uv = np.array([[detmath.dot((x - a[0], y - a[1]), d) / 4.0, (got[1] - t) * run / 4.0] for x, y, t in poly])
        for i in range(1, len(poly) - 1):
            roof.tri(p[[0, i, i + 1]], n, uv[[0, i, i + 1]])


@dataclass(frozen=True)
class Shape:
    """A model's inputs, all quantised: equal Shapes are one model."""
    rings: tuple                  # outer then holes, each a canonical tuple of int (a, b) in QUANT (or BOX_QUANT) units
    unit: float
    height: float                 # walls, m
    roof: str
    roof_height: float
    style: str
    tint: int
    skirt: float
    roof_tex: str

    def key(self) -> str:
        return hashlib.sha1(repr(self).encode()).hexdigest()[:12]

    def outer(self) -> np.ndarray:
        return np.array(self.rings[0], np.float64) * self.unit

    def holes(self) -> list[np.ndarray]:
        return [np.array(r, np.float64) * self.unit for r in self.rings[1:]]

    def area(self) -> float:
        return bf.area(self.outer()) - sum(abs(bf.area(h)) for h in self.holes())


def facade_tex(s: Shape) -> str:
    return f'{s.style}_{s.tint}'


def model_parts(s: Shape) -> list[SimpleNamespace]:
    """The meshes of a Shape: facade, roof, base (skirt) parts."""
    storeys = max(1, round(s.height / STOREY_M))
    sh = s.height / storeys

    def v_of(y: float) -> float:
        return (s.height - y) / sh
    facade, roof, base = Part(facade_tex(s)), Part(s.roof_tex), Part(BASE)
    outer = s.outer()
    for r in [outer] + s.holes():
        _walls(facade, r, 0.0, s.height, storeys, v_of)
        _walls(base, r, -s.skirt, 0.0, storeys, lambda y: -y / STOREY_M)
    _roof(roof, facade, s, outer, v_of)
    return [p.arrays() for p in (facade, roof, base) if p.tris]


def far_parts(s: Shape) -> list[SimpleNamespace]:
    """What a far group has of a Shape (building_far.merged_parts): all that stands over the ground, as it is near. Neighbours share their walls:
    any other roof than the near one's lies in the next house's (2026-12-24). The skirt is the walls', pushed down there."""
    return [p for p in model_parts(s) if p.tex != BASE]


def collision_triangles(parts: list[SimpleNamespace]) -> np.ndarray:
    return np.concatenate([p.pos[p.tris] for p in parts]).astype(np.float32)


# ------------------------------------------------------------------------------------------------ footprints -> shapes
def style_of(fp: bf.Footprint, region: str) -> str:
    h = fp.height
    if region == 'jp':
        return 'office' if h >= 25 else 'apartment' if h >= 9.5 else 'house'
    if fp.kind == 'industrial':
        return 'industrial'
    if fp.kind == 'commercial':
        return 'office' if h >= 20 else 'old_eu'
    if fp.kind == 'house':
        return 'house' if h < 9 else 'old_eu'
    return 'office' if h >= 30 else 'old_eu'


@dataclass
class Placed:
    source: str                   # the footprint's key
    shape: Shape
    centre: np.ndarray            # (e, n) of the frame's origin
    angle: float                  # rad, CCW (east towards north), of the outline (nothing after the placement uses it)
    ground: float                 # the model origin's height (the highest ground under the footprint)
    area: float
    height: float                 # walls + roof (the real top above the origin)
    yaw: float                    # degrees, to 0.001: what everything after the placement turns by
    dy: float = 0.0               # `ground` over the ground the runtime stands an object at the origin on

    def pos(self) -> tuple[float, float, float]:
        """EDF position (x = -east, y = up, z = north)."""
        return float(-self.centre[0]), float(self.ground), float(self.centre[1])

    def yaw_deg(self) -> float:
        return self.yaw


def place(fp: bf.Footprint, region: str, ground, merge: float | None = None) -> Placed:  # noqa: ANN001 - ground(e, n) -> heights
    """The model and placement of a footprint. `ground(e, n)` gives terrain heights (arrays) or None (flat 0);
    its attribute `bed`, where it has one, the ground the runtime stands objects on (a water's bed under the water).
    merge (m): coarser models for more sharing (MERGE_*): ring vertices and rectangle sides in `merge`, a near-rectangle
    (its rectangle within MERGE_BOX_DIST of the outline, at most MERGE_CORNERS corners, no hole) boxed, walls in whole storeys, roof heights
    and skirts in coarser steps."""
    angle0, centre, w0, d0 = min_rect(fp.outer)
    rect_area = w0 * d0
    # a rectangle (its sides quantised coarser: shared more often). Real outlines rarely repeat otherwise (Prague: 2730
    # buildings, 2725 shapes; boxing near-rectangles under 400 m2 too only made it 2715): no coarser snapping than this
    is_rect = not fp.holes and len(fp.outer) == 4 and abs(bf.area(fp.outer) - rect_area) < 0.02 * rect_area
    if merge and not is_rect and not fp.holes and len(fp.outer) <= MERGE_CORNERS:
        c, s = math.cos(angle0), math.sin(angle0)
        box = np.array([[-w0, -d0], [w0, -d0], [w0, d0], [-w0, d0]]) / 2 @ np.array([[c, s], [-s, c]]) + centre
        is_rect = max(float(_ring_dist(_densify(box), fp.outer).max()),
                      float(_ring_dist(_densify(fp.outer), box).max())) <= MERGE_BOX_DIST
    quant = merge or QUANT

    def rings_at(turn: int) -> tuple:
        """The quantised rings in the rectangle frame turned by turn x 90 degrees (the same building, another yaw)."""
        a = angle0 + turn * math.pi / 2
        if is_rect:
            w, d = (d0, w0) if turn % 2 else (w0, d0)
            unit = (merge or BOX_QUANT) / 2                     # half sides in unit: sides in BOX_QUANT (merge)
            lo = max(1, round(1.0 / unit))                      # sides at least 2 m
            iw, id_ = max(lo, round(w / 2 / unit)), max(lo, round(d / 2 / unit))
            return (_canon_ring(np.array([[-iw, -id_], [iw, -id_], [iw, id_], [-iw, id_]])),), unit, a
        clean = []
        for k, r in enumerate([fp.outer] + list(fp.holes)):
            q = np.round(to_local(r, a, centre) / quant).astype(np.int64)
            r2 = bf.clean_ring(q.astype(np.float64) * quant)
            if len(r2) < 3 or abs(bf.area(r2)) < 1e-3:
                if k == 0:
                    raise ValueError('degenerate after quantising')
                continue
            if (bf.area(r2) > 0) != (k == 0):
                r2 = r2[::-1]
            clean.append(_canon_ring(np.round(r2 / quant).astype(np.int64)))
        return uncrossed(tuple(clean[:1] + sorted(clean[1:]))), quant, a
    # of the four quarter turns, the one with the smallest rings: one model for an outline whatever its min_rect turn
    rings, unit, angle = min((rings_at(t) for t in range(4)), key=lambda c: c[0])
    shape_rings = [np.array(r, np.float64) for r in rings]
    if len(triangulate(shape_rings[0], shape_rings[1:])) == 0:
        raise ValueError('no roof triangles')
    style = style_of(fp, region)
    roof = fp.roof
    rh = fp.roof_height
    if fp.holes or (not is_rect and len(rings[0]) > ROOF_CORNERS):
        roof, rh = 'flat', 0.0
    elif roof == 'flat' and region == 'jp' and style == 'house':          # PLATEAU's LOD1 boxes and OSM have no roofs there
        roof, rh = 'hipped', min(2.5, 0.3 * min(w0, d0))
    elif roof == 'flat' and region == 'eu' and style in ('old_eu', 'house') and max(w0, d0) <= 40 and fp.height <= 16:
        roof, rh = 'gabled', min(6.0, 0.35 * min(w0, d0))
    if roof != 'flat' and not is_rect:
        sk = building_roof.faces(shape_rings[0] * unit)
        # as steep as the rectangle's: `rh` over half its short side, the outline's own ridge at most
        roof, rh = ('flat', 0.0) if sk is None else ('hipped', rh * min(1.0, 2.0 * sk[1] / min(w0, d0)))
    if roof != 'flat':
        rq = MERGE_ROOF if merge else H_QUANT
        rh = max(rq, round(rh / rq) * rq)
    roof_tex = 'roof_flat' if roof == 'flat' else ('roof_red' if region == 'eu' else 'roof_grey')
    # merge: the tint follows the outline (equal outlines, one model); otherwise the building
    tint = int(hashlib.sha1((repr(rings) if merge else fp.key).encode()).hexdigest()[:4], 16) % 3
    gz = 0.0
    skirt = SKIRT_MIN
    dy = 0.0
    if ground is not None:
        bed = getattr(ground, 'bed', ground)
        pts = np.vstack([_densify(fp.outer, 1.0), _lattice(fp.outer), centre[None, :]])
        gz = round(float(np.asarray(ground(pts[:, 0], pts[:, 1]), np.float64).max()), 3)
        lows = np.asarray(bed(pts[:, 0], pts[:, 1]), np.float64)
        skirt = min(SKIRT_MAX, max(SKIRT_MIN, math.ceil((gz - float(lows.min()) + 0.5) / SKIRT_QUANT) * SKIRT_QUANT))
        dy = round(gz - float(np.asarray(bed(np.round(centre[:1], 3), np.round(centre[1:], 3)), np.float64)[0]), 3)
    if merge:
        skirt = next(k for k in MERGE_SKIRTS if k >= skirt)
        height = STOREY_M * max(1, round(fp.height / STOREY_M))
    else:
        height = max(H_QUANT * 4, round(fp.height / H_QUANT) * H_QUANT)
    s = Shape(rings, unit, height, roof, rh if roof != 'flat' else 0.0, style, tint, skirt, roof_tex)
    yaw = round(math.degrees(math.remainder(angle + math.pi, 2 * math.pi)), 3)
    return Placed(fp.key, s, np.round(np.asarray(centre, np.float64), 3), angle, gz, s.area(), height + s.roof_height, yaw, dy)


def _lattice(ring: np.ndarray) -> np.ndarray:
    """The ground's 4 m grid points inside the outline: with the outline, everywhere its highest can be."""
    lo, hi = np.ceil(ring.min(0) / 4.0), np.floor(ring.max(0) / 4.0)
    if (lo > hi).any():
        return np.zeros((0, 2))
    p = np.stack(np.meshgrid(np.arange(lo[0], hi[0] + 1), np.arange(lo[1], hi[1] + 1)), -1).reshape(-1, 2) * 4.0
    a, b = ring, np.roll(ring, -1, 0)
    y = p[:, 1:]
    up = (a[:, 1] > y) != (b[:, 1] > y)
    with np.errstate(divide='ignore', invalid='ignore'):
        x = a[:, 0] + (y - a[:, 1]) * (b[:, 0] - a[:, 0]) / (b[:, 1] - a[:, 1])
    return p[(up & (p[:, :1] < x)).sum(1) % 2 == 1]


def _ring_dist(pts: np.ndarray, ring: np.ndarray) -> np.ndarray:
    """Each point's distance to the closed polyline `ring`."""
    a, b = ring, np.roll(ring, -1, 0)
    ab = b - a
    t = np.clip(((pts[:, None, :] - a[None]) * ab[None]).sum(2) / np.maximum((ab * ab).sum(1), 1e-12)[None], 0.0, 1.0)
    return np.hypot(*(pts[:, None, :] - (a[None] + t[..., None] * ab[None])).transpose(2, 0, 1)).min(1)


def _densify(ring: np.ndarray, step: float = 0.5) -> np.ndarray:
    out = []
    for a, b in zip(ring, np.roll(ring, -1, 0)):
        n = max(1, int(math.ceil(np.linalg.norm(b - a) / step)))
        out.append(a + (b - a) * (np.arange(n)[:, None] / n))
    return np.concatenate(out)


def placement_error(fp: bf.Footprint, p: Placed) -> tuple[float, float, float]:
    """How far the placed model is from its footprint, seen from outside: (the outer outlines' Hausdorff distance, m,
    sampled every 0.5 m; |model area - footprint area| / footprint area; |wall height - footprint height|, m)."""
    c, s = math.cos(p.angle), math.sin(p.angle)
    model = p.shape.outer() @ np.array([[c, s], [-s, c]]) + p.centre
    dist = max(float(_ring_dist(_densify(model), fp.outer).max()), float(_ring_dist(_densify(fp.outer), model).max()))
    fa = bf.area(fp.outer) - sum(abs(bf.area(h)) for h in fp.holes)
    return dist, abs(p.area - fa) / max(fa, 1e-6), abs(p.shape.height - fp.height)


def durability(p: Placed) -> float:
    floors = max(1, round(p.shape.height / STOREY_M))
    return float(min(DUR_MAX, max(DUR_MIN, round(3.5 * math.sqrt(max(p.area, 1.0)) * floors))))


def stable_id(cx: int, cz: int, k: int) -> int:
    """docs/re/streamworld-objects-re.md §3.6: FNV-1a 64 of (data version, cx, cz, index in the block), little-endian i32s."""
    h = 0xCBF29CE484222325
    for b in struct.pack('<4i', DATA_VERSION, cx, cz, k):
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h & ID_MASK                # the top bit is the online mark of a streamed building (pylib/streamworld_props.py ID_TOP)


def block_of(p: Placed) -> tuple[int, int]:
    x, _, z = p.pos()
    return int(math.floor(x / BLOCK)), int(math.floor(z / BLOCK))


def _code(v: int) -> str:
    return f'm{-v}' if v < 0 else str(v)


# ------------------------------------------------------------------------------------------------ packs
@dataclass
class Pack:
    name: str                     # [A-Za-z0-9_]
    prefix: str                   # every stem and texture of the pack starts with it
    files: dict[str, bytes]
    models: dict[str, Shape]      # stem -> shape
    textures: list[str]
    resident: int                 # bytes: the uncompressed models, the HD textures, the MAD
    objects: int
    triangles: int


@dataclass
class Result:
    site: str
    frame: dict
    packs: list[Pack]
    table: dict                   # the object table (JSON-able)
    placed: list[Placed]
    stats: dict

    def table_json(self) -> bytes:
        return (json.dumps(self.table, ensure_ascii=False, indent=1) + '\n').encode('utf-8')


def _prefix(pack: str) -> str:
    p = pack.lower()
    if p.startswith('edf6bld_'):
        p = 'bd_' + p[len('edf6bld_'):]
    if len(p) > PREFIX_MAX:
        p = p[:PREFIX_MAX - 7] + '_' + hashlib.sha1(p.encode()).hexdigest()[:6]
    return p


@functools.lru_cache(64)
def _texture_members(dds: bytes) -> tuple[bytes, bytes, int]:
    """A texture's two members as stored (HD, lod) and their size in memory."""
    hd, lod = texfile.texture_pair(dds)
    return mdb.cmpl_compress(hd), mdb.cmpl_compress(lod), len(hd) + len(lod)


def pack_files(name: str, meshes: list[tuple[str, list[SimpleNamespace]]], bodies: list, debris: list, donor_mad: bytes,
               texture) -> tuple[dict[str, bytes], list[str], int]:  # noqa: ANN001 - texture(name) -> DDS bytes
    """A map pack's four files ({file name: bytes}) out of its models, collision bodies and debris; and the textures' names
    and the pack's resident bytes."""
    prefix = _prefix(name)
    files = map_build.TextureFiles(prefix)
    rab = mdb.Rab(272, ['TEXTURE', 'MODEL', 'HD-TEXTURE'], [])
    resident = 0

    def add_texture(fname: str, dds: bytes) -> None:
        nonlocal resident
        hd, lod, size = _texture_members(dds)
        mdb.insert_member(rab, mdb.RabFile(f'{fname[:-4]}.lod.dds', 0, 0, lod))
        mdb.insert_member(rab, mdb.RabFile(fname, 2, 1, hd))
        resident += size

    add_texture(files.normal, texfile.solid_bc5())
    add_texture(files.rmo, texfile.solid_dxt1(map_build.FLAT_RMO, 16))
    used = sorted({pt.tex for _, parts in meshes for pt in parts} | {pt.tex for d in debris for pt in d.parts})
    scene = SimpleNamespace(textures={t: SimpleNamespace(name=f'{prefix}_{t}', mode='opaque') for t in used})
    for t in used:
        add_texture(files.albedo(f'{prefix}_{t}'), texture(t))
    for nm, parts in meshes:
        data = map_build.model_mdb(SimpleNamespace(name=nm, parts=parts), scene, files)
        resident += len(data)
        mdb.insert_member(rab, mdb.RabFile(f'{nm}.mdb', 1, 0, mdb.cmpl_compress(data)))
    for d in debris:
        data = building_hk.debris_mdb(d, scene, files)
        resident += len(data)
        mdb.insert_member(rab, mdb.RabFile(f'{d.name}.mdb', 1, 0, mdb.cmpl_compress(data)))
    rab_bytes = mdb.rab_write(rab)
    donor = bigmap.Marc.parse(donor_mad).get('collision.hkt')
    mad = hkcms_build.write_mad(hkcms_build.build_collision(donor, prefix, None, 0.0, 0.0, 1.0, bodies,
                                                            pieces=[b for d in debris for b in d.bodies]))
    resident += len(mad)
    mapo = mapo_hk.write([d.mapo for d in debris]) if debris else empty_mapo()
    mac = bigmap.Marc(5, [('map.mapo', mapo)]).build()
    out = {f'{name}.MAC': mac, f'{name}.RAB': rab_bytes, f'{name}.MAD': mad,
           f'{name}.IDX': map_pack_index.write(map_pack_index.entries(mac, rab_bytes, mad))}
    return out, used, resident


def build_pack(name: str, placed: list[Placed], donor_mad: bytes, log=print,  # noqa: ANN001
               far: dict[str, list[SimpleNamespace]] | None = None) -> tuple[Pack, dict[int, str]]:
    """The four files of one pack holding `placed`'s models; returns the pack and {index in placed: stem}. With `far`
    ({stem: merged parts}, building_far) the pack holds those low models instead (no collision bodies)."""
    prefix = _prefix(name)
    stems: dict[Shape, str] = {}
    of: dict[int, str] = {}
    for i, p in enumerate(placed):
        if p.shape not in stems:
            stems[p.shape] = f'{prefix}_{len(stems):04d}'
        of[i] = stems[p.shape]
    meshes: list[tuple[str, list[SimpleNamespace]]] = []       # (mdb name, parts)
    bodies = []
    debris: list[building_hk.Debris] = []
    tris = 0
    if far is None:
        for s, stem in stems.items():
            # one template part. No LOD: far away the far group stands in (the props runtime,
            # docs/notes/streamworld-buildings.md "部件")
            ps = building_hk.part_stem(stem)
            parts = model_parts(s)
            tris += sum(len(pt.tris) for pt in parts)
            meshes.append((ps, parts))
            bodies.append(hkcms_build.Body(f'{ps}.{ps}', collision_triangles(parts)))
            debris.append(building_hk.pieces(s, ps))
    else:                                                      # far low models (building_far): no collision
        for stem, parts in far.items():
            tris += sum(len(pt.tris) for pt in parts)
            meshes.append((stem, parts))
    out, used, resident = pack_files(name, meshes, bodies, debris, donor_mad, texture_dds)
    what = f'{len(placed)} objects, {len(stems)} models' if far is None else f'{len(far)} far models'
    log(f'  {name}: {what}, {sum(map(len, out.values())) / 1e6:.2f} MB')
    return Pack(name, prefix, out, {v: k for k, v in stems.items()}, used, resident, len(placed), tris), of


MAPO_HDR_INTS = 24


def empty_mapo() -> bytes:
    """map.mapo with every table empty (what tools/map_pack.py _empty_mapo makes of a stock one: 'MAPO', 0, zeros)."""
    return struct.pack(f'<4si{MAPO_HDR_INTS - 2}i', b'MAPO', 0, *([0] * (MAPO_HDR_INTS - 2)))


class Generator:
    """Footprints in, packs and the object table out."""

    def __init__(self, site: str, pack_base: str, region: str, frame: dict, ground=None, donor_mad: bytes = b'',  # noqa: ANN001
                 log=print, single_pack: bool = False, far: bool = False, merge: float | None = None):  # noqa: ANN001
        """single_pack: every object in the one pack `pack_base` (the probe's sample), not one pack per stream block.
        far: the far groups and their low models too (building_far; a `<pack_base>_far_<cx>_<cz>` pack per block).
        merge: the coarser quantisation (place: sides in `merge` m, heights in storeys) for more shared models."""
        if region not in ('jp', 'eu'):
            raise ValueError(region)
        self.single = single_pack
        self.far = far
        self.merge = merge
        self.site, self.base, self.region, self.frame = site, pack_base, region, frame
        self.ground, self.donor_mad, self.log = ground, donor_mad, log
        self.placed: list[Placed] = []
        self.groups: list[SimpleNamespace] | None = None         # the far groups where they are given (worldmap_buildings pack)
        self.rejected = 0
        self.errors: list[tuple[float, float, float]] = []       # placement_error of each placed

    def add(self, fp: bf.Footprint) -> None:
        try:
            self.placed.append(place(fp, self.region, self.ground, self.merge))
            self.errors.append(placement_error(fp, self.placed[-1]))
        except ValueError as e:
            self.rejected += 1
            self.log(f'  skipped {fp.key}: {e}')

    def _groups(self) -> list[tuple[str, list[Placed]]]:
        if self.single:
            return [(self.base, list(self.placed))]
        by: dict[tuple[int, int], list[Placed]] = {}
        for p in self.placed:
            by.setdefault(block_of(p), []).append(p)
        return [(f'{self.base}_{_code(cx)}_{_code(cz)}', ps) for (cx, cz), ps in sorted(by.items())]

    def build(self) -> Result:
        if not self.donor_mad:
            raise ValueError('the donor MAD is needed (IG_HEIGEN601.MAD)')
        packs: list[Pack] = []
        model_of: dict[int, tuple[str, str]] = {}            # id(placed) -> (pack, stem)
        todo = self._groups()
        while todo:
            name, ps = todo.pop(0)
            pack, of = build_pack(name, ps, self.donor_mad, self.log)
            if sum(map(len, pack.files.values())) > PACK_MB_MAX * 1e6 and len(ps) > 1:
                xs = np.array([p.pos()[0] for p in ps])
                zs = np.array([p.pos()[2] for p in ps])
                mx, mz = float(np.median(xs)), float(np.median(zs))
                quads = [[p for p in ps if (p.pos()[0] >= mx) == bool(i & 1) and (p.pos()[2] >= mz) == bool(i & 2)]
                         for i in range(4)]
                todo[:0] = [(f'{name}{"abcd"[i]}', q) for i, q in enumerate(quads) if q]
                continue
            packs.append(pack)
            for i, p in enumerate(ps):
                model_of[id(p)] = (pack.name, of[i])
        blocks: dict[tuple[int, int], list[dict]] = {}
        oid: dict[int, str] = {}
        for p in sorted(self.placed, key=lambda q: (block_of(q), q.source)):
            pk, stem = model_of[id(p)]
            cx, cz = block_of(p)
            objs = blocks.setdefault((cx, cz), [])
            x, y, z = p.pos()
            oid[id(p)] = f'{stable_id(cx, cz, len(objs)):016x}'
            objs.append({'id': oid[id(p)], 'model': stem, 'pack': pk,
                         'pos': [round(x, 3), round(y, 3), round(z, 3)], 'yaw_deg': p.yaw_deg(),
                         'dy': p.dy, 'durability': durability(p), 'source': p.source})
        models = {}
        for pk in packs:
            for stem, s in pk.models.items():
                o, lo, hi = s.outer(), s.outer().min(0), s.outer().max(0)
                ps = building_hk.part_stem(stem)
                models[stem] = {'pack': pk.name, 'lod': '',
                                'parts': [{'mdb': f'{ps}.mdb', 'hkt': f'{ps}.hkt', 'hk_mdb': f'{ps}_hk.mdb',
                                           'hk_hkt': f'{ps}_hk.hkt'}],
                                'size': [round(float(hi[0] - lo[0]), 2), round(s.height + s.roof_height, 2),
                                         round(float(hi[1] - lo[1]), 2)], 'vertices': len(o), 'roof': s.roof,
                                'style': s.style, 'voxel': voxel_recipe.pack(voxel_recipe.of_shape(s)).hex()}
        far_rows, far_diag = self._far(packs, models, oid) if self.far else ([], [])
        table = {'format': FORMAT, 'version': VERSION, 'data_version': DATA_VERSION, 'site': self.site,
                 'frame': dict(self.frame, axes='x=-east y=up z=north; yaw_deg CCW from above (R_y right-handed)'),
                 'block_m': BLOCK, 'packs': [p.name for p in packs], 'models': models,
                 'blocks': [{'cx': cx, 'cz': cz, 'objects': objs} for (cx, cz), objs in sorted(blocks.items())]}
        if self.far:
            table['far'] = far_rows
        size = sum(len(d) for p in packs for d in p.files.values())
        per_block = [sum(map(len, p.files.values())) for p in packs]
        stats = {'buildings': len(self.placed), 'rejected': self.rejected,
                 'shapes': len({p.shape for p in self.placed}), 'models': sum(len(p.models) for p in packs),
                 'packs': len(packs), 'bytes': size, 'pack_mb_max': max(per_block) / 1e6 if per_block else 0.0,
                 'resident_bytes': sum(p.resident for p in packs),
                 'resident_mb_max_pack': max((p.resident for p in packs), default=0) / 1e6,
                 'triangles': sum(p.triangles for p in packs)}
        if self.errors:
            e = np.array(self.errors)
            stats.update(err_dist_p50=float(np.median(e[:, 0])), err_dist_p95=float(np.percentile(e[:, 0], 95)),
                         err_dist_max=float(e[:, 0].max()), err_area_p95=float(np.percentile(e[:, 1], 95)),
                         err_height_p95=float(np.percentile(e[:, 2], 95)), err_height_max=float(e[:, 2].max()))
        if self.far:
            stats.update(far_groups=len(far_rows), far_models=len({r['model'] for r in far_rows}),
                         far_members_max=max((len(r['members']) for r in far_rows), default=0),
                         far_diag_max=round(max(far_diag, default=0.0), 1),
                         far_over_diag=sum(d > building_far.FAR_DIAG_MAX for d in far_diag),
                         far_bytes=sum(len(d) for p in packs if not p.models for d in p.files.values()))
        return Result(self.site, self.frame, packs, table, self.placed, stats)

    def _far(self, packs: list[Pack], models: dict, oid: dict[int, str]) -> tuple[list[dict], list[float]]:
        """The far groups (building_far): a low-model pack per block appended to `packs`, each low model's row added to
        `models`; returns the table's `far` rows and each group's diagonal."""
        gs = self.groups
        if gs is None:
            gs = building_far.groups(self.placed, block_of, getattr(self.ground, 'bed', self.ground))
        by_pack: dict[str, list] = {}
        for g in gs:
            cx, cz = g.block
            by_pack.setdefault(f'{self.base}_far' if self.single else f'{self.base}_far_{_code(cx)}_{_code(cz)}', []).append(g)
        rows: list[dict] = []
        diag: list[float] = []
        index: dict[tuple[int, int], int] = {}
        for name, pgs in by_pack.items():
            prefix = _prefix(name)
            stem_of: dict[str, str] = {}
            far: dict[str, list[SimpleNamespace]] = {}
            for g in pgs:
                key = building_far.layout_key(g)
                if key not in stem_of:
                    stem_of[key] = f'{prefix}_f{len(stem_of):03d}'
                    far[stem_of[key]] = building_far.merged_parts(g, far_parts)
                k = index[g.block] = index.get(g.block, -1) + 1
                x, y, z = g.pos
                rows.append({'id': f'{stable_id(*g.block, FAR_ID_BASE + k):016x}', 'model': stem_of[key],
                             'pos': [round(x, 3), round(y, 3), round(z, 3)], 'yaw_deg': 0.0, 'dy': g.dy,
                             'members': [oid[id(m)] for m in g.members]})
                diag.append(building_far.diagonal(g))
            pack, _ = build_pack(name, [], self.donor_mad, self.log, far=far)
            packs.append(pack)
            for stem in far:
                models[stem] = {'pack': name, 'mdb': f'{stem}.mdb', 'lod': '', 'hkt': ''}
        return rows, diag


# ------------------------------------------------------------------------------------------------ checks
def _wstr(s: str) -> bytes:
    return s.encode('utf-16-le') + b'\0\0'


def check_mac(models: list[str]) -> bigmap.Marc:
    """A MAC asking for `models` as the plugin's stream objects do (src/streamworld_objects_logic.h StemNames): one
    `.mosb` record each, its one part naming <stem>.mdb, <stem>.hkt and the _hk pair (optional); `models` are the
    template parts' stems (building_hk.part_stem)."""
    def_off = 0x30
    rec_off = def_off + len(models) * bigmap.DEF
    mb = bytearray(rec_off + len(models) * bigmap.REC)
    mb[:4] = b'MAPB'
    struct.pack_into('<i', mb, 4, 2)
    struct.pack_into('<4i', mb, 0x18, def_off, len(models), rec_off, len(models))
    for k, m in enumerate(models):
        o = def_off + k * bigmap.DEF
        struct.pack_into('<i', mb, o, 1)
        struct.pack_into('<i', mb, o + 0xC, len(mb) - (o + 0xC))
        mb += _wstr(f'{m}.mosb')
    for i in range(len(models)):
        o = rec_off + i * bigmap.REC
        struct.pack_into('<i', mb, o, def_off + i * bigmap.DEF - o)
    ent_off = 0x60
    mo = bytearray(ent_off + len(models) * bigmap.ENT)
    mo[:4] = b'MAPO'
    struct.pack_into('<2i', mo, 0x08, ent_off, len(models))
    for i, m in enumerate(models):
        e = ent_off + i * bigmap.ENT
        refs = len(mo)
        mo += bytes(4)
        struct.pack_into('<ii', mo, e + 4, refs - e, 1)
        part = len(mo)
        mo += bytes(0x3C)
        struct.pack_into('<i', mo, refs, part - refs)
        for f, nm in ((map_resources.PART_HKT, f'{m}.hkt'), (map_resources.PART_HK_MDB, f'{m}_hk.mdb'),
                      (map_resources.PART_HK_HKT, f'{m}_hk.hkt'), (map_resources.PART_MDB, f'{m}.mdb')):
            struct.pack_into('<i', mo, part + f, len(mo) - part)
            mo += _wstr(nm)
    struct.pack_into('<2i', mo, 0x48, len(mo), 0)
    struct.pack_into('<2i', mo, 0x50, len(mo), 0)
    return bigmap.Marc(1, [('map.mapb', bytes(mb)), ('map.mapo', bytes(mo))])


def validate(res: Result) -> list[str]:
    """Problems (empty: fine): every object's model, LOD and collision resolve through the packs' indexes and in the
    object's own pack; no name in two indexes; every mdb reads back (one bone, its bounds round the vertices) and every
    MAD body's shape is a compressed mesh."""
    import hkfile
    problems: list[str] = []
    owner: dict[tuple[str, str], str] = {}
    rab_names: set[str] = set()
    groups: dict = {}
    debris: dict[str, mdb.Mdb] = {}
    for p in res.packs:
        for kind, nm in map_pack_index.read(p.files[f'{p.name}.IDX']):
            if (kind, nm) in owner:
                problems.append(f'{kind} {nm} in {owner[(kind, nm)]} and {p.name}')
            owner.setdefault((kind, nm), p.name)
        rab = mdb.rab_read(p.files[f'{p.name}.RAB'])
        pack_rab_names = {f.name for f in rab.files}
        rab_names |= pack_rab_names
        tf = hkfile.read(bigmap.Marc.parse(p.files[f'{p.name}.MAD']).get('collision.hkt'))
        g: dict = {}
        for b in hkfile.Physics(tf).bodies():
            g.setdefault(map_resources.collision_key(b.name), []).append(b)
            # hkcms_build: a compressed mesh, or a compound of them when the mesh needs more than one section; the
            # debris pieces (building_hk) convex
            want = ('hknpConvexShape',) if '_hk.' in b.name else ('hknpCompressedMeshShape', 'hknpCompoundShape')
            if b.shape is None or b.shape.type.name not in want:
                problems.append(f'{p.name}: body {b.name} shape {b.shape.type.name if b.shape else None}')
        groups.update(g)
        for f in rab.files:
            if f.name.endswith('_hk.mdb'):
                m = mdb.mdb_read(f.data)
                debris[f'{p.name}/{f.name[:-4]}'] = m
            elif f.name.endswith('.mdb'):
                raw = f.data
                if raw[:4] != b'MDB0':
                    problems.append(f'{p.name}/{f.name}: not an MDB model')
                    continue
                _ver, _nn, _nt, nb, _bt, no, ot, _nm, _mt, ntx, tt = struct.unpack_from('<11I', raw, 4)
                mc = struct.unpack_from('<4i', raw, ot)[2] if no >= 1 else 0
                if nb != 1 or no != 1 or not mc:
                    problems.append(f'{p.name}/{f.name}: {nb} bones, {no} objects')
                tex = {mdb._wstr(raw, tt + k * 0x10 + struct.unpack_from('<i', raw, tt + k * 0x10 + 8)[0])
                       for k in range(ntx)} - pack_rab_names
                if tex:
                    problems.append(f'{p.name}/{f.name}: textures not in its own RAB: {sorted(tex)}')
        mapo = dict((n, [c[0] for c in kids]) for n, kids in
                    mapo_hk.read(bigmap.Marc.parse(p.files[f'{p.name}.MAC']).get('map.mapo')))
        for key, m in debris.items():
            if not key.startswith(f'{p.name}/'):
                continue
            hkt = f'{key.split("/", 1)[1]}.hkt'
            problems += building_hk.problems(key, m, g.get(hkt, []), mapo.get(hkt))
    stems = [o['model'] for blk in res.table['blocks'] for o in blk['objects']]
    problems += [f'{s}: no voxel recipe' for s in sorted(set(stems)) if not res.table['models'][s].get('voxel')]
    pack_of = {o['model']: o['pack'] for blk in res.table['blocks'] for o in blk['objects']}
    uniq = sorted(set(stems))
    rows = res.table['models']
    part_stems = [pt['mdb'][:-4] for s in uniq for pt in rows[s]['parts']]
    for n in map_resources.unresolved_resources(check_mac(part_stems), rab_names, groups):
        problems.append(f'unresolved {n.rule} {n.name}')
    for s in uniq:
        m = rows[s]
        if m['lod']:
            problems.append(f'{s}: a LOD: far away the far group stands in')
        if [pt['mdb'] for pt in m['parts']] != [f'{building_hk.part_stem(s)}.mdb']:
            problems.append(f'{s}: parts {m["parts"]}')
        for pt in m['parts']:
            for kind, nm in (('mb', pt['mdb']), ('hkt', pt['hkt']), ('mb', pt['hk_mdb']), ('hkt', pt['hk_hkt'])):
                got = owner.get((kind, nm))
                if got != pack_of[s]:
                    problems.append(f'{kind} {nm}: index says {got}, the object table {pack_of[s]}')
            if len(pt['hk_mdb']) >= 48 - 8:
                problems.append(f'{pt["hk_mdb"]}: name too long for the probe')
    problems += _validate_far(res, owner)
    return problems


def _validate_far(res: Result, owner: dict[tuple[str, str], str]) -> list[str]:
    """SWPR v3 far (docs/notes/streamworld-props.md §8.2): every member an object of one block, in one group at most; each
    low model its own (no building's stem), its mdb in its pack, no _lod / hkt."""
    problems: list[str] = []
    block_of_id = {o['id']: (blk['cx'], blk['cz']) for blk in res.table['blocks'] for o in blk['objects']}
    building_stems = {o['model'] for blk in res.table['blocks'] for o in blk['objects']}
    seen: dict[str, str] = {}
    for g in res.table.get('far', []):
        m = res.table['models'].get(g['model'])
        if m is None or g['model'] in building_stems:
            problems.append(f'far {g["id"]}: model {g["model"]} missing or a building\'s')
            continue
        if m['lod'] or m['hkt'] or m.get('parts') or owner.get(('mb', m['mdb'])) != m['pack']:
            problems.append(f'far {g["id"]}: model row {m}')
        if not 0 < len(g['members']) <= building_far.FAR_MOST:
            problems.append(f'far {g["id"]}: {len(g["members"])} members')
        blocks = {block_of_id.get(i) for i in g['members']}
        if None in blocks or len(blocks) != 1:
            problems.append(f'far {g["id"]}: members in blocks {sorted(map(str, blocks))}')
        for i in g['members']:
            if i in seen:
                problems.append(f'far: object {i} in {seen[i]} and {g["id"]}')
            seen[i] = g['id']
    return problems


# ------------------------------------------------------------------------------------------------ built-in samples
def sample_footprints() -> list[bf.Footprint]:
    """Four footprints with no download behind them (tests, the in-game probe's small pack): an L-shaped block of
    flats, a gabled house turned 30 degrees, a courtyard block (a hole), a plain box (the
    voxel probe's: its front is one flat wall, its roof whole)."""
    def ring(pts, dx: float, dy: float, turn: float = 0.0) -> np.ndarray:  # noqa: ANN001
        c, s = math.cos(math.radians(turn)), math.sin(math.radians(turn))
        p = np.array(pts, np.float64)
        return p @ np.array([[c, s], [-s, c]]) + (dx, dy)
    st = bf.Stats()
    out = [
        bf.Footprint('sample:l', ring([(0, 0), (24, 0), (24, 10), (10, 10), (10, 22), (0, 22)], 0.0, 0.0), [], 18.0,
                     'flat', 0.0, 6, 'apartments', None, 'sample'),
        bf.Footprint('sample:house', ring([(-5, -4), (5, -4), (5, 4), (-5, 4)], 60.0, 10.0, 30.0), [], 6.0, 'gabled', 3.0,
                     2, 'house', None, 'sample'),
        bf.Footprint('sample:court', ring([(0, 0), (40, 0), (40, 30), (0, 30)], -70.0, -10.0),
                     [ring([(12, 10), (12, 20), (28, 20), (28, 10)], -70.0, -10.0)], 21.0, 'flat', 0.0, 6, 'other', None,
                     'sample'),
        bf.Footprint('sample:box', ring([(0, 0), (24, 0), (24, 22), (0, 22)], 60.0, 40.0), [], 18.0, 'flat', 0.0, 6, 'apartments', None,
                     'sample'),
    ]
    return [f for f in (bf.normalise(fp, st) for fp in out) if f is not None]
