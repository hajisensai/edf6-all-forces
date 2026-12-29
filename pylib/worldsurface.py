"""What covers the ground of a real place (docs/notes/streamworld-data.md section 10): the pure part, no network.

World frame (pylib/hires_format.py SiteGround): the place at (0, 0), x = -(east - e0), z = north - n0, metres.

  near blocks  the 12 x 12 stream blocks (1024 m) round the place: the detail class and the water's depth on 8 m nodes, the
               imagery's colour on 32 m nodes, the roads that reach the block
  far grid     64 m nodes over +-24576 m: water or land, the imagery's colour
  woods        single trees in the land cover's tree class, off water, roads and buildings (points)

Built from ESA WorldCover classes, the hi-res pack's imagery and OpenStreetMap vectors by build(); the same input gives the
same bytes. The file (EDWS v1, little-endian) is read by src/streamworld_surface.h:
  header  64 '<4sIIIQQQQ16x'   magic, version, places, 0, places offset, credit offset, credit bytes, file bytes
  place   72 '<32siiiiIIQQ'    id, e0, n0, first block x, z, blocks a side, far nodes a side, table offset, hash
  table   24 a blob '<QIIII'   offset, packed bytes, raw bytes, CRC-32 of the raw bytes, 0: the blocks row by row (z, then
                               x), then the far grid; blobs are raw deflate behind a zlib header
  block   class u8 129 x 129, depth u8 129 x 129 (cm), colour u8 33 x 33 x 3, then u16 roads, each '<BBHH' kind, flags,
          width (cm), points and '<hh' x, z a point (1/16 m from the block's corner)
  far     water u8 n x n, then red, green, blue planes, each u8 n x n
"""
from __future__ import annotations

import math
import struct
import zlib
from dataclasses import dataclass, field

import numpy as np

import geoproj

MAGIC, VERSION = b'EDWS', 1
HEADER = struct.Struct('<4sIIIQQQQ16x')
PLACE = struct.Struct('<32siiiiIIQQ')
ENTRY = struct.Struct('<QIIII')
ROAD = struct.Struct('<BBHH')
assert (HEADER.size, PLACE.size, ENTRY.size) == (64, 72, 24)

BLOCK = 1024
NEAR_BLOCKS = 12                           # -6 .. 5: every block of the +-6000 m physics window
NEAR_FIRST = -6
NODE = 8                                   # m: class and depth
NODES = BLOCK // NODE + 1                  # 129
TINT_NODE = 32
TINT_NODES = BLOCK // TINT_NODE + 1        # 33
FAR_NODE = 64
FAR_HALF = 24576
FAR_NODES = 2 * FAR_HALF // FAR_NODE + 1   # 769
ROAD_UNIT = 16                             # points in 1/16 m
MAX_DEPTH_CM = 120                         # a soldier wades every water
DEPTH_STEPS = (40, 80, 120)                # cm, 8 m, 16 m, 24 m from the shore

# ---------------------------------------------------------------------------------------------- the detail classes
CLASSES = ('tree', 'shrub', 'grass', 'crop', 'built', 'bare', 'snow', 'water', 'wetland', 'moss', 'asphalt', 'paint')
TREE, SHRUB, GRASS, CROP, BUILT, BARE, SNOW, WATER, WETLAND, MOSS, ASPHALT, PAINT = range(12)
# ESA WorldCover v200's map codes (Product User Manual). 0 is a tile the product does not have: open sea.
COVER_CLASS = {0: WATER, 10: TREE, 20: SHRUB, 30: GRASS, 40: CROP, 50: BUILT, 60: BARE, 70: SNOW, 80: WATER, 90: WETLAND,
               95: WETLAND, 100: MOSS}

ROAD_ASPHALT, ROAD_DIRT = 0, 1
FLAG_BRIDGE, FLAG_LINE = 1, 2              # a bridge; a dashed centre line
ROAD_WIDTH = {'motorway': 11.0, 'trunk': 10.0, 'primary': 9.0, 'secondary': 8.0, 'tertiary': 7.0, 'unclassified': 5.5,
              'residential': 5.5, 'living_street': 4.5, 'pedestrian': 5.0, 'track': 3.0, 'motorway_link': 6.0,
              'trunk_link': 6.0, 'primary_link': 5.5, 'secondary_link': 5.5, 'tertiary_link': 5.0}
LINED = ('motorway', 'trunk', 'primary', 'secondary', 'tertiary')
DIRT_SURFACES = ('unpaved', 'ground', 'dirt', 'earth', 'gravel', 'fine_gravel', 'grass', 'sand', 'mud', 'compacted')
WIDTH_MIN, WIDTH_MAX = 2.5, 40.0
PAINT_ROADS_FROM = 8.0                     # m: a road this wide is its own class on the 8 m nodes too
SEGMENT_MAX = 256.0                        # m: longer segments are cut, so a block's points fit 16 bits
RIVER_WIDTH = {'river': 14.0, 'canal': 9.0}


def class_lut() -> np.ndarray:
    """256 bytes: WorldCover code -> detail class. A code the product does not define is an error (class 255)."""
    lut = np.full(256, 255, np.uint8)
    for code, cls in COVER_CLASS.items():
        lut[code] = cls
    return lut


def classify(cover: np.ndarray) -> np.ndarray:
    out = class_lut()[cover]
    if (out == 255).any():
        raise ValueError(f'land cover codes {sorted(set(np.unique(cover).tolist()) - set(COVER_CLASS))} are not WorldCover\'s')
    return out


# ------------------------------------------------------------------------------------------------------- inputs
@dataclass
class Cover:
    """WorldCover's own raster cut round the place: a[row, col], pixel centres at lat - row * step, lon + col * step."""
    a: np.ndarray
    lat: float
    lon: float
    step: float


@dataclass
class Imagery:
    """10 m pixels, row 0 the north edge; the west / north edges in the site's plane."""
    rgb: np.ndarray
    west: int
    north: int
    pixel: int = 10


@dataclass
class Road:
    pts: np.ndarray            # (n, 2) world x, z
    width: float
    kind: int = ROAD_ASPHALT
    flags: int = 0


@dataclass
class Inputs:
    lat0: float
    lon0: float
    e0: int
    n0: int
    cover: Cover
    imagery: Imagery
    roads: list[Road] = field(default_factory=list)
    water: list[list[np.ndarray]] = field(default_factory=list)   # areas: rings (x, z), outer and holes, even-odd
    rivers: list[tuple[np.ndarray, float]] = field(default_factory=list)   # lines and widths
    buildings: list[np.ndarray] = field(default_factory=list)     # outer rings


# --------------------------------------------------------------------------------------------- OpenStreetMap documents
def _num(v: object) -> float | None:
    try:
        f = float(str(v).replace(',', '.').split()[0])
    except (ValueError, IndexError):
        return None
    return f if math.isfinite(f) else None


def _line(geometry: list, lat0: float, lon0: float, e0: int, n0: int) -> np.ndarray:
    pts = [(p['lat'], p['lon']) for p in geometry if isinstance(p, dict)]
    if not pts:
        return np.zeros((0, 2))
    a = np.array(pts, np.float64)
    e, n = geoproj.geo_to_site(a[:, 0], a[:, 1], lat0, lon0)
    out = np.stack([-(np.asarray(e) - e0), np.asarray(n) - n0], axis=1)
    keep = np.ones(len(out), bool)
    keep[1:] = np.hypot(*(out[1:] - out[:-1]).T) > 1e-3
    return out[keep]


def _elements(doc: dict) -> list[dict]:
    """Ways then relations by id: the server's order is not part of the input."""
    return sorted((x for x in doc.get('elements', []) if isinstance(x, dict) and x.get('type') in ('way', 'relation')),
                  key=lambda x: (x['type'] == 'relation', x.get('id', 0)))


def _underground(tags: dict) -> bool:
    layer = _num(tags.get('layer', 0)) or 0.0
    return tags.get('tunnel') not in (None, 'no') or tags.get('covered') == 'yes' or layer < 0


def read_roads(doc: dict, lat0: float, lon0: float, e0: int, n0: int) -> list[Road]:
    out = []
    for w in _elements(doc):
        tags = w.get('tags') or {}
        kind = tags.get('highway')
        if w['type'] != 'way' or kind not in ROAD_WIDTH or _underground(tags) or tags.get('area') == 'yes':
            continue
        pts = _line(w.get('geometry') or [], lat0, lon0, e0, n0)
        if len(pts) < 2:
            continue
        width = _num(tags.get('width'))
        if width is None:
            lanes = _num(tags.get('lanes'))
            width = lanes * 3.25 + 0.5 if lanes else ROAD_WIDTH[kind]
        width = min(max(width, WIDTH_MIN), WIDTH_MAX)
        dirt = kind == 'track' or tags.get('surface') in DIRT_SURFACES
        flags = FLAG_BRIDGE if tags.get('bridge') not in (None, 'no') else 0
        if kind in LINED and not dirt and tags.get('oneway') not in ('yes', '1', '-1') and width >= 6.0:
            flags |= FLAG_LINE
        out.append(Road(pts, width, ROAD_DIRT if dirt else ROAD_ASPHALT, flags))
    return out


def join_rings(lines: list[np.ndarray]) -> list[np.ndarray]:
    """Closed rings from a multipolygon's member ways, joined end to end (an unclosed rest is left out)."""
    left = [l for l in lines if len(l) >= 2]
    out = []
    while left:
        ring = left.pop(0)
        while np.hypot(*(ring[0] - ring[-1])) > 0.01:
            for k, l in enumerate(left):
                if np.hypot(*(l[0] - ring[-1])) <= 0.01:
                    ring = np.concatenate([ring, l[1:]])
                elif np.hypot(*(l[-1] - ring[-1])) <= 0.01:
                    ring = np.concatenate([ring, l[::-1][1:]])
                else:
                    continue
                del left[k]
                break
            else:
                break
        if len(ring) >= 4 and np.hypot(*(ring[0] - ring[-1])) <= 0.01:
            out.append(ring[:-1])
    return out


def _areas(e: dict, lat0: float, lon0: float, e0: int, n0: int) -> list[np.ndarray]:
    if e['type'] == 'way':
        return join_rings([_line(e.get('geometry') or [], lat0, lon0, e0, n0)])
    return join_rings([_line(m.get('geometry') or [], lat0, lon0, e0, n0) for m in e.get('members') or []
                       if isinstance(m, dict) and m.get('type') == 'way'])


def read_water(doc: dict, lat0: float, lon0: float, e0: int, n0: int) -> tuple[list[list[np.ndarray]], list[tuple[np.ndarray, float]]]:
    areas, rivers = [], []
    for e in _elements(doc):
        tags = e.get('tags') or {}
        if _underground(tags):
            continue
        if tags.get('natural') == 'water' or tags.get('waterway') == 'riverbank':
            rings = _areas(e, lat0, lon0, e0, n0)
            if rings:
                areas.append(rings)
        elif e['type'] == 'way' and tags.get('waterway') in RIVER_WIDTH:
            pts = _line(e.get('geometry') or [], lat0, lon0, e0, n0)
            if len(pts) >= 2:
                rivers.append((pts, min(max(_num(tags.get('width')) or RIVER_WIDTH[tags['waterway']], 4.0), 400.0)))
    return areas, rivers


def read_outlines(doc: dict, lat0: float, lon0: float, e0: int, n0: int) -> list[np.ndarray]:
    return [r for e in _elements(doc) for r in _areas(e, lat0, lon0, e0, n0)]


# -------------------------------------------------------------------------------------------------- the rasters
class Lattice:
    """Nodes at x = lo + i * step, z = lo + j * step, arrays [j, i]."""

    def __init__(self, half: int, step: int):
        self.lo, self.step, self.n = -half, step, 2 * half // step + 1

    def axis(self) -> np.ndarray:
        return self.lo + self.step * np.arange(self.n, dtype=np.float64)


def fill_areas(lat: Lattice, rings: list[np.ndarray]) -> np.ndarray:
    """The nodes inside the rings together (even-odd: a hole is out)."""
    cross = np.zeros((lat.n, lat.n + 1), np.int32)
    for r in rings:
        a, b = r, np.roll(r, -1, axis=0)
        for (x0, z0), (x1, z1) in zip(a.tolist(), b.tolist()):
            if z0 == z1:
                continue
            if z0 > z1:
                x0, z0, x1, z1 = x1, z1, x0, z0
            j0, j1 = max(0, math.ceil((z0 - lat.lo) / lat.step)), min(lat.n, math.ceil((z1 - lat.lo) / lat.step))
            if j0 >= j1:
                continue
            j = np.arange(j0, j1)
            x = x0 + (lat.lo + j * lat.step - z0) * (x1 - x0) / (z1 - z0)
            i = np.clip(np.ceil((x - lat.lo) / lat.step), 0, lat.n).astype(np.int64)
            np.add.at(cross, (j, i), 1)
    return (np.cumsum(cross, axis=1)[:, :-1] & 1).astype(bool)


def near_line(lat: Lattice, pts: np.ndarray, reach: float, out: np.ndarray) -> None:
    """out |= the nodes within `reach` of the polyline."""
    for (x0, z0), (x1, z1) in zip(pts[:-1].tolist(), pts[1:].tolist()):
        i0 = max(0, math.ceil((min(x0, x1) - reach - lat.lo) / lat.step))
        i1 = min(lat.n - 1, math.floor((max(x0, x1) + reach - lat.lo) / lat.step))
        j0 = max(0, math.ceil((min(z0, z1) - reach - lat.lo) / lat.step))
        j1 = min(lat.n - 1, math.floor((max(z0, z1) + reach - lat.lo) / lat.step))
        if i0 > i1 or j0 > j1:
            continue
        x = lat.lo + lat.step * np.arange(i0, i1 + 1)[None, :] - x0
        z = lat.lo + lat.step * np.arange(j0, j1 + 1)[:, None] - z0
        dx, dz = x1 - x0, z1 - z0
        t = np.clip((x * dx + z * dz) / (dx * dx + dz * dz), 0.0, 1.0)
        out[j0:j1 + 1, i0:i1 + 1] |= (x - t * dx) ** 2 + (z - t * dz) ** 2 <= reach * reach


def erode(a: np.ndarray) -> np.ndarray:
    """The nodes whose 8 neighbours are all set (past the edge counts as set)."""
    p = np.pad(a, 1, constant_values=True)
    out = p.copy()
    for ax in (0, 1):
        out = out & np.roll(out, 1, ax) & np.roll(out, -1, ax)
    return out[1:-1, 1:-1]


def grow(a: np.ndarray) -> np.ndarray:
    return ~erode(~a)


def cover_at(c: Cover, inp: Inputs, x: np.ndarray, z: np.ndarray) -> np.ndarray:
    """The class code of the raster pixel each world point lies in."""
    lat, lon = geoproj.site_to_geo(inp.e0 - x, inp.n0 + z, inp.lat0, inp.lon0)
    r = np.floor((c.lat - np.asarray(lat)) / c.step + 0.5).astype(np.int64)
    k = np.floor((np.asarray(lon) - c.lon) / c.step + 0.5).astype(np.int64)
    if r.min() < 0 or k.min() < 0 or r.max() >= c.a.shape[0] or k.max() >= c.a.shape[1]:
        raise ValueError('the land cover does not reach the far grid\'s edge: fetch it again')
    return c.a[r, k]


def box_mean(im: Imagery, size: int, x: np.ndarray, z: np.ndarray, inp: Inputs) -> tuple[np.ndarray, np.ndarray]:
    """(the mean colour of the size x size pixels round each point, whether the point is on the imagery)."""
    h, w = im.rgb.shape[:2]
    col = np.floor((inp.e0 - x - im.west) / im.pixel).astype(np.int64)
    row = np.floor((im.north - (inp.n0 + z)) / im.pixel).astype(np.int64)
    on = (col >= 0) & (row >= 0) & (col < w) & (row < h)
    r = size // 2
    n, tot = np.zeros(col.shape, np.int64), np.zeros((*col.shape, 3), np.int64)
    for dr in range(-r, r + 1):
        for dc in range(-r, r + 1):
            i, j = row + dr, col + dc
            held = (i >= 0) & (j >= 0) & (i < h) & (j < w)
            tot[held] += im.rgb[i[held], j[held]]
            n += held
    n = np.maximum(n, 1)
    return ((tot + n[..., None] // 2) // n[..., None]).astype(np.uint8), on


# -------------------------------------------------------------------------------------------------------- the build
@dataclass
class Surface:
    """A place's data as the file holds it (arrays [z, x] over the lattices above)."""
    e0: int
    n0: int
    cls: np.ndarray            # (1537, 1537) u8, 8 m
    depth: np.ndarray          # (1537, 1537) u8, cm
    tint: np.ndarray           # (385, 385, 3) u8, 32 m
    far_water: np.ndarray      # (769, 769) u8, 64 m
    far_rgb: np.ndarray        # (769, 769, 3) u8
    roads: list[Road]


def near_lattice(step: int = NODE) -> Lattice:
    return Lattice(NEAR_BLOCKS * BLOCK // 2, step)


def water_nodes(inp: Inputs, lat: Lattice, cover: np.ndarray, bridges: np.ndarray) -> np.ndarray:
    """Water: OpenStreetMap's areas and rivers, and the land cover's water where it is more than a node or two wide (a
    building's shadow is not a pond). A bridge's road stands on a dam: the ground is one height field."""
    code = (cover == 80) | (cover == 0)
    out = grow(erode(code)) & code
    for rings in inp.water:
        out |= fill_areas(lat, rings)
    for pts, width in inp.rivers:
        near_line(lat, pts, max(width / 2.0, lat.step * 0.75), out)
    return out & ~bridges


def water_depth(water: np.ndarray) -> np.ndarray:
    depth = np.zeros(water.shape, np.uint8)
    left = water
    for cm in DEPTH_STEPS:
        depth[left] = cm
        left = left & erode(left)
    return depth


def _hash2(i: np.ndarray, j: np.ndarray, seed: int) -> np.ndarray:
    """u32 noise of two integers, the same everywhere."""
    with np.errstate(over='ignore'):
        h = (i.astype(np.int64).astype(np.uint64) * 0x27D4EB2F ^ j.astype(np.int64).astype(np.uint64) * 0x165667B1 ^ seed)
        h = h.astype(np.uint32)
        h ^= h >> np.uint32(16)
        h = (h * np.uint32(0x85EBCA6B))
        h ^= h >> np.uint32(13)
        h = (h * np.uint32(0xC2B2AE35))
        h ^= h >> np.uint32(16)
    return h


FALLBACK = np.array([[52, 66, 36], [92, 92, 58], [96, 108, 60], [122, 116, 74], [128, 124, 118], [142, 126, 100],
                     [236, 238, 242], [44, 62, 74], [84, 92, 62], [104, 104, 84], [70, 70, 72], [200, 200, 196]], np.uint8)


def cut_road(r: Road) -> Road:
    """The road simplified to 0.25 m, no segment longer than SEGMENT_MAX, on the file's 1/16 m."""
    keep = _simplify(r.pts, 0.25)
    out = [keep[0]]
    for a, b in zip(keep[:-1], keep[1:]):
        n = max(1, math.ceil(math.hypot(*(b - a)) / SEGMENT_MAX))
        out += [a + (b - a) * k / n for k in range(1, n + 1)]
    q = np.floor(np.array(out) * ROAD_UNIT + 0.5) / ROAD_UNIT
    ok = np.ones(len(q), bool)
    ok[1:] = (q[1:] != q[:-1]).any(axis=1)
    return Road(q[ok], r.width, r.kind, r.flags)


def _simplify(p: np.ndarray, tol: float) -> np.ndarray:
    keep = np.zeros(len(p), bool)
    keep[0] = keep[-1] = True
    todo = [(0, len(p) - 1)]
    while todo:
        a, b = todo.pop()
        if b - a < 2:
            continue
        d = p[b] - p[a]
        n = math.hypot(*d)
        q = p[a + 1:b] - p[a]
        dist = np.abs(q[:, 0] * d[1] - q[:, 1] * d[0]) / n if n > 1e-9 else np.hypot(q[:, 0], q[:, 1])
        k = int(np.argmax(dist))
        if dist[k] > tol:
            m = a + 1 + k
            keep[m] = True
            todo += [(a, m), (m, b)]
    return p[keep]


def build(inp: Inputs) -> Surface:
    lat = near_lattice()
    ax = lat.axis()
    x, z = np.meshgrid(ax, ax)
    cover = cover_at(inp.cover, inp, x, z)
    cls = classify(cover)
    roads = [c for c in (cut_road(r) for r in inp.roads) if len(c.pts) >= 2]
    bridges, wide = np.zeros(cls.shape, bool), np.zeros(cls.shape, bool)
    for r in roads:
        if r.flags & FLAG_BRIDGE:
            near_line(lat, r.pts, r.width / 2.0 + lat.step, bridges)
        if r.kind == ROAD_ASPHALT and r.width >= PAINT_ROADS_FROM:
            near_line(lat, r.pts, r.width / 2.0, wide)
    water = water_nodes(inp, lat, cover, bridges)
    cls[(cls == WATER) & ~water] = BUILT                 # a shadow, or the dam under a bridge
    cls[water] = WATER
    cls[wide & ~water] = ASPHALT
    depth = water_depth(water)

    t = near_lattice(TINT_NODE).axis()
    tx, tz = np.meshgrid(t, t)
    tint, on = box_mean(inp.imagery, 3, tx, tz, inp)
    if not on.all():
        raise ValueError('the imagery does not cover the near blocks')

    far = Lattice(FAR_HALF, FAR_NODE)
    fx, fz = np.meshgrid(far.axis(), far.axis())
    code = classify(cover_at(inp.cover, inp, fx, fz))
    rgb, on = box_mean(inp.imagery, 7, fx, fz, inp)
    for c in np.unique(code[~on]).tolist():              # past the imagery: the class's own mean here, a little uneven
        same = on & (code == c)
        mean = rgb[same].mean(axis=0) if same.sum() >= 16 else FALLBACK[c].astype(np.float64)
        spots = ~on & (code == c)
        jj, ii = np.nonzero(spots)
        shade = 0.92 + 0.16 * (_hash2(ii // 4, jj // 4, 77) >> np.uint32(16)).astype(np.float64) / 65535.0
        rgb[spots] = np.clip(np.floor(mean[None, :] * shade[:, None] + 0.5), 0, 255).astype(np.uint8)
    return Surface(inp.e0, inp.n0, cls, depth, tint, (code == WATER).astype(np.uint8), rgb, roads)


# ---------------------------------------------------------------------------------------------------------- the woods
WOODS_HALF = 2400.0
WOODS_CELL = 36.0
TREE_KINDS = 6             # 0..2 broadleaf, 3..5 conifer: one tree
# A clump is one object of several trees (a wood of single ones would be 1200 live objects round the player): the place of
# each in its frame, and its kind. Clump k stands in the table as kind TREE_KINDS + k.
CLUMPS = (((-7.0, -6.0, 0), (6.5, -4.5, 2), (-4.0, 7.5, 1), (7.0, 6.5, 0)),
          ((-6.5, 5.0, 2), (1.0, -7.5, 0), (8.0, 1.5, 1), (0.5, 8.5, 2)),
          ((-6.0, -6.5, 3), (5.5, -5.0, 5), (-6.5, 5.5, 4), (5.0, 7.0, 3), (0.0, 0.5, 4)),
          ((-7.0, 1.0, 4), (0.5, -7.0, 3), (7.0, 0.0, 4), (1.0, 6.5, 5), (-0.5, 0.0, 5)))
SLOPE_STEP = 0.35          # a clump model per step of the ground's slope along its local +x: 0, 1, 2 (steeper: a single tree)
SLOPES = 3
SLOPE_ARM = 9.0            # m: the slope is measured this far either way
FOOT_MISS = 2.5            # m: a trunk's foot is this far off the ground at most (it reaches further down)
CLUMP_JITTER = 12.0        # m its middle is moved at most, across: neighbours' trunks stay apart
TREE_CLEAR = 3.0           # m from a road's edge and a building's wall


def dist_to_rings(px: float, pz: float, rings: list[np.ndarray]) -> tuple[float, bool]:
    """(the distance to the nearest outline, inside any): outer rings, each by itself; they may lie over one another."""
    best, inside = math.inf, False
    for r in rings:
        a, b = r, np.roll(r, -1, axis=0)
        d = b - a
        q = np.array([px, pz]) - a
        t = np.clip((q * d).sum(1) / np.maximum((d * d).sum(1), 1e-12), 0.0, 1.0)
        best = min(best, float(np.hypot(*(q - t[:, None] * d).T).min()))
        up = (a[:, 1] > pz) != (b[:, 1] > pz)
        if up.any():
            cx = a[up, 0] + (pz - a[up, 1]) * d[up, 0] / d[up, 1]
            inside |= bool((cx > px).sum() & 1)
    return best, inside


class _Bins:
    """Things by the 64 m cells their box reaches."""

    def __init__(self) -> None:
        self.at: dict[tuple[int, int], list[int]] = {}

    def add(self, k: int, lo: np.ndarray, hi: np.ndarray) -> None:
        for i in range(math.floor(lo[0] / 64), math.floor(hi[0] / 64) + 1):
            for j in range(math.floor(lo[1] / 64), math.floor(hi[1] / 64) + 1):
                self.at.setdefault((i, j), []).append(k)

    def near(self, x: float, z: float) -> list[int]:
        return self.at.get((math.floor(x / 64), math.floor(z / 64)), [])


@dataclass(frozen=True)
class Tree:
    x: float
    z: float
    kind: int
    yaw_deg: int
    key: tuple[int, int]       # its cell of the jittered grid
    slope: int = 0             # a clump's: its feet rise SLOPE_STEP * slope a metre along its local +x


class GroundGrid:
    """A place's ground (hires_format.SiteGround) round its origin, taken once: height(x, z) as SiteGround.height, fast."""

    def __init__(self, ground, half: float):  # noqa: ANN001
        self.n = int(half // 4) + 1
        self.g = ground.grid16(-self.n, -self.n, 2 * self.n + 1, 2 * self.n + 1).astype(np.float64) / 65536.0

    def __call__(self, x: float, z: float) -> float:
        i, j = math.floor(x / 4), math.floor(z / 4)
        fx, fz = x / 4 - i, z / 4 - j
        i, j = i + self.n, j + self.n
        if not (0 <= i < 2 * self.n and 0 <= j < 2 * self.n):
            raise ValueError(f'({x}, {z}) is outside the grid')
        a, b, c, d = (float(v) for v in (self.g[j, i], self.g[j, i + 1], self.g[j + 1, i], self.g[j + 1, i + 1]))
        return a + fx * (b - a) + fz * (c - a) if fx + fz <= 1.0 else d + (1.0 - fx) * (c - d) + (1.0 - fz) * (b - d)

    def heights(self, x: np.ndarray, z: np.ndarray) -> np.ndarray:
        """The same at arrays."""
        x, z = x / 4 + self.n, z / 4 + self.n
        i, j = np.floor(x).astype(np.int64), np.floor(z).astype(np.int64)
        if not ((i >= 0) & (i < 2 * self.n) & (j >= 0) & (j < 2 * self.n)).all():
            raise ValueError('outside the grid')
        fx, fz = x - i, z - j
        a, b, c, d = self.g[j, i], self.g[j, i + 1], self.g[j + 1, i], self.g[j + 1, i + 1]
        return np.where(fx + fz <= 1.0, a + fx * (b - a) + fz * (c - a), d + (1.0 - fx) * (c - d) + (1.0 - fz) * (b - d))


def trees_of(t: Tree) -> list[tuple[float, float, int]]:
    """Its trees' trunks (world x, z) and kinds. A clump turns as the props runtime turns a model: local (x, z) to
    (c x + s z, -s x + c z)."""
    if t.kind < TREE_KINDS:
        return [(t.x, t.z, t.kind)]
    c, s = math.cos(math.radians(t.yaw_deg)), math.sin(math.radians(t.yaw_deg))
    return [(t.x + c * x + s * z, t.z - s * x + c * z, k) for x, z, k in CLUMPS[t.kind - TREE_KINDS]]


def feet(t: Tree) -> list[float]:
    """The heights of its trunks' feet over its own."""
    return [0.0] if t.kind < TREE_KINDS else [SLOPE_STEP * t.slope * x for x, _, _ in CLUMPS[t.kind - TREE_KINDS]]


def woods(s: Surface, buildings: list[np.ndarray], height, half: float = WOODS_HALF,  # noqa: ANN001 - height(x, z) -> m
          cell: float = WOODS_CELL) -> list[Tree]:
    """One object a grid cell at most, moved off the cell's middle by its own noise: a clump where every trunk of it stands on
    the tree class with no water, road or building near, a single tree where only its middle does. Conifers and broadleaves
    stand in patches. On a slope a clump is turned to face it and takes the model whose feet follow it."""
    lat = near_lattice()
    grounds = (s.cls == TREE) & ~grow(s.cls == WATER)
    roads, walls = _Bins(), _Bins()
    segs = [(r.pts[k], r.pts[k + 1], r.width / 2.0 + TREE_CLEAR) for r in s.roads for k in range(len(r.pts) - 1)]
    for k, (a, b, reach) in enumerate(segs):
        roads.add(k, np.minimum(a, b) - reach, np.maximum(a, b) + reach)
    for k, r in enumerate(buildings):
        walls.add(k, r.min(0) - TREE_CLEAR, r.max(0) + TREE_CLEAR)

    def free(x: float, z: float) -> bool:
        i, j = math.floor((x - lat.lo) / lat.step + 0.5), math.floor((z - lat.lo) / lat.step + 0.5)
        if not (0 <= i < grounds.shape[1] and 0 <= j < grounds.shape[0] and grounds[j, i]):
            return False
        for k in roads.near(x, z):
            a, b, reach = segs[k]
            dx, dz = float(b[0] - a[0]), float(b[1] - a[1])
            t = min(1.0, max(0.0, ((x - a[0]) * dx + (z - a[1]) * dz) / (dx * dx + dz * dz)))
            if (x - a[0] - t * dx) ** 2 + (z - a[1] - t * dz) ** 2 < reach * reach:
                return False
        near = [buildings[k] for k in walls.near(x, z)]
        if near:
            dist, inside = dist_to_rings(x, z, near)
            return not inside and dist >= TREE_CLEAR
        return True
    n = int(half // cell)
    gj, gi = np.meshgrid(np.arange(-n, n), np.arange(-n, n), indexing='ij')
    h1, h2 = _hash2(gi, gj, 0x7EE1), _hash2(gi, gj, 0x7EE2)
    unit = 1.0 / 65536.0
    xs = (gi + 0.5) * cell + ((h1 & np.uint32(0xFFFF)).astype(np.float64) * unit - 0.5) * CLUMP_JITTER
    zs = (gj + 0.5) * cell + ((h1 >> np.uint32(16)).astype(np.float64) * unit - 0.5) * CLUMP_JITTER
    xs, zs = np.floor(xs * 16.0) / 16.0, np.floor(zs * 16.0) / 16.0
    patch = _hash2(gi // 6, gj // 6, 0x7EE3) % np.uint32(3)
    out = []
    for r, c in np.ndindex(*xs.shape):
        x, z, v, key = float(xs[r, c]), float(zs[r, c]), int(h2[r, c]), (int(gi[r, c]), int(gj[r, c]))
        conifer = (v & 7) < (6 if patch[r, c] == 0 else 1)
        yaw = 15 * ((v >> 8) % 24)
        if not free(x, z):
            continue
        gx = (height(x + SLOPE_ARM, z) - height(x - SLOPE_ARM, z)) / (2 * SLOPE_ARM)
        gz = (height(x, z + SLOPE_ARM) - height(x, z - SLOPE_ARM)) / (2 * SLOPE_ARM)
        slope = math.floor(math.hypot(gx, gz) / SLOPE_STEP + 0.5)
        turn = 15 * math.floor(math.degrees(math.atan2(-gz, gx)) / 15.0 + 0.5) % 360 if slope else yaw   # local +x uphill
        t = Tree(x, z, TREE_KINDS + (2 if conifer else 0) + (v >> 4) % 2, turn, key, slope)
        if slope >= SLOPES or not all(free(a, b) and abs(height(a, b) - height(x, z) - up) <= FOOT_MISS
                                      for (a, b, _), up in zip(trees_of(t), feet(t))):
            t = Tree(x, z, (3 if conifer else 0) + (v >> 3) % 3, yaw, key)
        out.append(t)
    return out


# ---------------------------------------------------------------------------------------------------------- the file
def _z(b: bytes) -> bytes:
    return zlib.compress(b, 9)


def road_runs(roads: list[Road], bx: int, bz: int) -> bytes:
    """The roads of a block: each maximal run of segments that reach it, and one point more at either end (the neighbour
    segment, so both blocks cut the strip along the same mitre)."""
    x0, z0 = bx * BLOCK, bz * BLOCK
    out, count = bytearray(), 0
    for r in roads:
        m = r.width + 4.0
        p = r.pts
        lo, hi = np.minimum(p[:-1], p[1:]), np.maximum(p[:-1], p[1:])
        hit = (hi[:, 0] > x0 - m) & (lo[:, 0] < x0 + BLOCK + m) & (hi[:, 1] > z0 - m) & (lo[:, 1] < z0 + BLOCK + m)
        if not hit.any():
            continue
        k = 0
        while k < len(hit):
            if not hit[k]:
                k += 1
                continue
            e = k
            while e < len(hit) and hit[e] and e - k < 60000:
                e += 1
            pts = p[max(0, k - 1):min(len(p), e + 2)]
            q = np.rint((pts - (x0, z0)) * ROAD_UNIT)
            if np.abs(q).max() > 32767:
                raise ValueError(f'block ({bx}, {bz}): a road point past 16 bits')
            out += ROAD.pack(r.kind, r.flags, int(math.floor(r.width * 100 + 0.5)), len(q)) + q.astype('<i2').tobytes()
            count += 1
            k = e
    if count > 0xFFFF:
        raise ValueError(f'block ({bx}, {bz}): {count} roads')
    return struct.pack('<H', count) + bytes(out)


def _boxes(roads: list[Road]) -> np.ndarray:
    return np.array([[*(r.pts.min(0) - r.width - 4.0), *(r.pts.max(0) + r.width + 4.0)] for r in roads]).reshape(-1, 4)


def block_bytes(s: Surface, bx: int, bz: int, roads: list[Road]) -> bytes:
    n, t = BLOCK // NODE, BLOCK // TINT_NODE
    i, j = (bx - NEAR_FIRST) * n, (bz - NEAR_FIRST) * n
    a, b = (bx - NEAR_FIRST) * t, (bz - NEAR_FIRST) * t
    return (s.cls[j:j + n + 1, i:i + n + 1].tobytes() + s.depth[j:j + n + 1, i:i + n + 1].tobytes() +
            s.tint[b:b + t + 1, a:a + t + 1].tobytes() + road_runs(roads, bx, bz))


def far_bytes(s: Surface) -> bytes:
    return s.far_water.tobytes() + b''.join(s.far_rgb[..., k].tobytes() for k in range(3))


def blobs(s: Surface) -> list[tuple[bytes, int, int]]:
    """(packed, raw bytes, crc) of the 144 blocks and the far grid, in the table's order."""
    box = _boxes(s.roads)
    out = []
    for bz in range(NEAR_FIRST, NEAR_FIRST + NEAR_BLOCKS):
        for bx in range(NEAR_FIRST, NEAR_FIRST + NEAR_BLOCKS):
            x0, z0 = bx * BLOCK, bz * BLOCK
            hit = (box[:, 2] > x0) & (box[:, 0] < x0 + BLOCK) & (box[:, 3] > z0) & (box[:, 1] < z0 + BLOCK)
            raw = block_bytes(s, bx, bz, [s.roads[k] for k in np.nonzero(hit)[0]])
            out.append((_z(raw), len(raw), zlib.crc32(raw)))
    raw = far_bytes(s)
    return out + [(_z(raw), len(raw), zlib.crc32(raw))]


FNV_OFFSET, FNV_PRIME = 14695981039346656037, 1099511628211


def _fnv(data: bytes, v: int = FNV_OFFSET) -> int:
    for b in data:
        v = ((v ^ b) * FNV_PRIME) & 0xFFFFFFFFFFFFFFFF
    return v


def place_hash(name: str, s: Surface, parts: list[tuple[bytes, int, int]]) -> int:
    """The place's data in one number (raw sizes and checksums, not where the file has them)."""
    head = PLACE.pack(name.encode(), s.e0, s.n0, NEAR_FIRST, NEAR_FIRST, NEAR_BLOCKS, FAR_NODES, 0, 0)[:-16]
    return _fnv(b''.join(struct.pack('<II', raw, crc) for _, raw, crc in parts), _fnv(head))


def pack(places: dict[str, Surface | list], credit: str) -> bytes:
    """The file. A place is its Surface, or (Surface with the arrays gone, blobs) as pack_parts gives."""
    parts = {n: (s, blobs(s)) if isinstance(s, Surface) else s for n, s in sorted(places.items())}
    text = credit.encode('utf-8')
    table_at = HEADER.size + PLACE.size * len(parts)
    credit_at = table_at + ENTRY.size * sum(len(b) for _, b in parts.values())
    at = credit_at + len(text)
    recs, table, data = bytearray(), bytearray(), []
    for name, (s, bs) in parts.items():
        if len(name.encode()) > 31:
            raise ValueError(f'{name}: the id is too long')
        recs += PLACE.pack(name.encode(), s.e0, s.n0, NEAR_FIRST, NEAR_FIRST, NEAR_BLOCKS, FAR_NODES, table_at + len(table),
                           place_hash(name, s, bs))
        for z, raw, crc in bs:
            table += ENTRY.pack(at, len(z), raw, crc, 0)
            data.append(z)
            at += len(z)
    head = HEADER.pack(MAGIC, VERSION, len(parts), 0, HEADER.size, credit_at, len(text), at)
    return head + bytes(recs) + bytes(table) + text + b''.join(data)


@dataclass
class Block:
    cls: np.ndarray
    depth: np.ndarray
    tint: np.ndarray
    roads: list[Road]


class Pack:
    """Reads the file back (the tests, the preview)."""

    def __init__(self, data: bytes):
        self.data = data
        magic, version, n, _, places, credit, size, whole = HEADER.unpack_from(data)
        if magic != MAGIC or version != VERSION or whole != len(data):
            raise ValueError('not an EDWS v1 file')
        self.credit = data[credit:credit + size].decode('utf-8')
        self.places = {}
        for k in range(n):
            r = PLACE.unpack_from(data, places + k * PLACE.size)
            self.places[r[0].rstrip(b'\0').decode()] = r[1:]

    def _raw(self, place: str, k: int) -> bytes:
        off, size, raw, crc, _ = ENTRY.unpack_from(self.data, self.places[place][6] + k * ENTRY.size)
        out = zlib.decompress(self.data[off:off + size])
        if len(out) != raw or zlib.crc32(out) != crc:
            raise ValueError(f'{place}: blob {k} is damaged')
        return out

    def hash(self, place: str) -> int:
        return self.places[place][7]

    def block(self, place: str, bx: int, bz: int) -> Block:
        b = self._raw(place, (bz - NEAR_FIRST) * NEAR_BLOCKS + bx - NEAR_FIRST)
        n, t = NODES * NODES, TINT_NODES * TINT_NODES * 3
        roads, at = [], 2 * n + t + 2
        for _ in range(struct.unpack_from('<H', b, 2 * n + t)[0]):
            kind, flags, width, pts = ROAD.unpack_from(b, at)
            p = np.frombuffer(b, '<i2', 2 * pts, at + ROAD.size).reshape(-1, 2) / ROAD_UNIT + (bx * BLOCK, bz * BLOCK)
            roads.append(Road(p, width / 100.0, kind, flags))
            at += ROAD.size + 4 * pts
        if at != len(b):
            raise ValueError(f'{place}: block ({bx}, {bz}) has {len(b) - at} bytes over')
        return Block(np.frombuffer(b, np.uint8, n).reshape(NODES, NODES), np.frombuffer(b, np.uint8, n, n).reshape(NODES, NODES),
                     np.frombuffer(b, np.uint8, t, 2 * n).reshape(TINT_NODES, TINT_NODES, 3), roads)

    def far(self, place: str) -> tuple[np.ndarray, np.ndarray]:
        b = np.frombuffer(self._raw(place, NEAR_BLOCKS * NEAR_BLOCKS), np.uint8).reshape(4, FAR_NODES, FAR_NODES)
        return b[0], np.moveaxis(b[1:], 0, -1)


def depth_at(s: Surface, gx: np.ndarray, gz: np.ndarray) -> np.ndarray:
    """The water's depth at the world's 4 m grid points in 2^-16 m, as src/streamworld_surface.h Depth16 has it."""
    n = s.depth.shape[0]
    i, j = gx + n - 1, gz + n - 1                        # 4 m steps from the lattice's corner
    inside = (i >= 0) & (j >= 0) & (i < 2 * (n - 1)) & (j < 2 * (n - 1))
    i, j = np.clip(i, 0, 2 * (n - 1)), np.clip(j, 0, 2 * (n - 1))
    d = s.depth.astype(np.int64)
    q = d[j >> 1, i >> 1] + d[j >> 1, (i + 1) >> 1] + d[(j + 1) >> 1, i >> 1] + d[(j + 1) >> 1, (i + 1) >> 1]
    return np.where(inside, q * 16384 // 100, 0)
