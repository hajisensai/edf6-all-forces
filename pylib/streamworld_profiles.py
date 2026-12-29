"""Build the native-to-streaming join from the installed map's actual collision.

All coordinates are in the mission's original metre frame. The streamed
surface, its playable-edge samples and its coverage mask have the same
orientation as streamworld::Edits::FinalGrid (X fastest, positive Z next).
"""
from __future__ import annotations

from dataclasses import dataclass, field
import math
import os
import struct
import zlib

import numpy as np

import bigmap
import map_underlay as underlay

CITY, PLAIN, MOUNTAIN, COAST, UNDERGROUND = range(1, 6)
CELL = 4.0
_MAX_SAMPLES = 48 * 1024 * 1024
_FLOAT = np.dtype('<f4')
_CAVES = ('IG_CAVE', 'IG_HORNETCAVE', 'IG_EDFBASEMENT', 'IG_EDFROOM', 'NG_DLC_EDFROOM',
          'EDFROOM', 'NW_TIKAKYOJU', 'NW_UNDERGROUND')
_COASTAL_CITIES = ('NW_RINKAI', 'NW_SOUKOGAI')
_COASTS = ('IG_KAIGAN', 'IG_STEEPCOAST', 'SK_KAIGAN', *_COASTAL_CITIES)
_CITIES = ('NW_', 'IG_2000MCITY', 'IG_HAIKYO', 'IG_WRECKTOWN', 'MI_MUSHROOM_DISTRICT',
           'IG_TESTLIGHTMAP', 'IG_WATERCOLLISIONTEST', 'XM_')
_HIGHLANDS = ('IG_BASE', 'IG_MOUNTAIN', 'IG_PLATEAU', 'IG_SANGAKU', 'IG_TERRACE',
              'IG_ROCKMAZE', 'IG_CRATER', 'SK_CRATER', 'SK_SANGAKU', 'SK_STEPMOUNTAIN', 'SK_VALLEY')


def _empty() -> np.ndarray:
    return np.empty(0, dtype=_FLOAT)


@dataclass
class Profile:
    kind: int = PLAIN
    seed: int = 0
    x0: float = 0.
    z0: float = 0.
    x1: float = 0.
    z1: float = 0.
    sea: float = 0.
    west: np.ndarray = field(default_factory=_empty)
    east: np.ndarray = field(default_factory=_empty)
    south: np.ndarray = field(default_factory=_empty)
    north: np.ndarray = field(default_factory=_empty)
    cols: int = 0
    rows: int = 0
    core: np.ndarray = field(default_factory=_empty)
    mask: np.ndarray = field(default_factory=lambda: np.empty(0, dtype=np.uint8))
    streamed_core: bool = False
    remove_ground: tuple[int, ...] = ()
    urban: bool = False  # City is implicit in kind=1. Set only for a coastal city (kind=4).


@dataclass(frozen=True)
class _Record:
    index: int
    model: str
    ext: str
    pos: tuple[float, float, float]
    rot: tuple[float, float, float]


def _records(mac: bytes) -> tuple[list[_Record], list[_Record]]:
    mb = bigmap.MapB(bigmap.Marc.parse(mac).get('map.mapb'))
    ground, water = [], []
    for i in range(mb.rec_n):
        d = mb.def_index(i)
        kind = mb.def_type(d)
        if kind not in (3, 10):
            continue
        k = mb.rec_off + i * bigmap.REC
        if struct.unpack_from('<i', mb.raw, k + underlay.FAR_ONLY)[0]:
            continue
        model, _, ext = mb.def_name(d).lower().rpartition('.')
        if not model or ext not in ('fmep', 'mdx'):
            continue
        pos = mb.pos(i)
        rot = struct.unpack_from('<3f', mb.raw, k + 0x10)
        if not all(map(math.isfinite, (*pos, *rot))) or pos[1] < -10000:
            continue
        item = _Record(i, model, ext, pos, rot)
        (ground if kind == 3 else water).append(item)
    return ground, water


def _native_bounds(data: bytes | None) -> tuple[set[int], tuple[float, ...] | None]:
    """DSTR is an optional index to the ground records. Use the actual
    triangles for elevation, never the lower dig layer or its inset bounds.
    Ignore absent or unrelated schema versions rather than guessing offsets.
    """
    if not data or len(data) < 128 or struct.unpack_from('<4sI', data) != (b'DSTR', 13):
        return set(), None
    count, offset = struct.unpack_from('<II', data, 0x30)
    if offset < 128 or not count or count > (len(data) - offset) // 64:
        return set(), None
    index = np.ndarray((count,), dtype='<u4', buffer=data, offset=offset + 4, strides=(64,))
    boxes = np.ndarray((count, 6), dtype=_FLOAT, buffer=data, offset=offset + 32, strides=(64, 4))
    bounds = tuple(map(float, (boxes[:, 0].min(), boxes[:, 2].min(), boxes[:, 3].max(), boxes[:, 5].max())))
    if not all(map(math.isfinite, bounds)) or bounds[0] >= bounds[2] or bounds[1] >= bounds[3]:
        return set(), None
    return set(map(int, index)), bounds


def _kind(name: str, ground: list[_Record]) -> int:
    if name.startswith(_CAVES):
        return UNDERGROUND
    if name.startswith(_COASTS):
        return COAST
    if name.startswith(_CITIES):
        return CITY
    if name.startswith(_HIGHLANDS):
        return MOUNTAIN
    if name.startswith(('IG_HEIGEN', 'SK_HEIGEN', 'IG_DESERT', 'AF_STEELTIDE')):
        return PLAIN
    # Unregistered campaigns can reuse the original cave or corridor models.
    models = {r.model for r in ground}
    if models and all(m.startswith(('ig_cave', 'ig_hornetnest_ug', 'ig_ug_', 'ig_tikakyoju',
                                     'ya_edfroom', 'ya_edf6_room', 'ig_edfroom')) for m in models):
        return UNDERGROUND
    if any(m.startswith(('fld_nw_unit', 'nw_', 'da6_nw_', 'dan_nw_')) for m in models):
        return CITY
    return PLAIN


def _select(name: str, ground: list[_Record], indexed: set[int]) -> tuple[list[_Record], bool]:
    """Only complete repeat-tiled plains transfer their floor to the pool.
    Runways, terminal buildings and other mission geometry stay placed.
    """
    plain = [r for r in ground if r.ext == 'fmep' and r.model.startswith(('ig_heigen507_2', 'ig_heigen601_enkei'))]
    full = name == 'AF_STEELTIDE' or (name == 'IG_HEIGEN601' and len(plain) > 5)
    if full:
        if not plain:
            raise ValueError(f'{name}: no repeat-tiled plain to transfer')
        return plain + [r for r in ground if r.model == 'st36_outer'], True
    chosen = [r for r in ground if r.index in indexed]
    if chosen:
        return chosen, False
    # DSTR is not present on every archive (e.g. the development test field).
    return [r for r in ground if not r.model.startswith(('ig_far', 'edf6sw_blk_', 'ig_transparentbox'))], False


def _place(tri: np.ndarray, r: _Record) -> np.ndarray:
    if any(r.rot):
        return np.asarray(tri, dtype=np.float64) @ underlay._rotation(r.rot).T + np.asarray(r.pos)
    return np.asarray(tri, dtype=np.float64) + np.asarray(r.pos)


def _water_level(shapes: underlay.Shapes, water: list[_Record]) -> float:
    """Use the upper face of the broadest ocean volume. A river in the
    same map can be a different surface. MAPB positions include the water
    object's own translation, which need not be at Y=0.
    """
    if not water:
        return 0.
    places = {r.model: r for r in water}
    best = (-1, -1.)
    level = max(water, key=lambda r: 'ocean' in r.model).pos[1]
    for k, (name, *_rest) in enumerate(shapes.bodies):
        r = places.get(name.lower().split('.', 1)[0])
        if r is None:
            continue
        tri, _ = shapes.body(k)
        if not len(tri):
            continue
        p = _place(tri, r).reshape(-1, 3)
        lo, hi = p.min(axis=0), p.max(axis=0)
        key = (int('ocean' in r.model), float((hi[0] - lo[0]) * (hi[2] - lo[2])))
        if key > best and math.isfinite(hi[1]):
            best, level = key, float(hi[1])
    return float(level)


class _Surface:
    """Highest collision triangle at each 4m streaming node, in world space.
    underlay._surface finds minima on X-major grids, so negate Y on input
    and transpose exactly once on output. Grow in slabs rather than keeping
    an entire city's triangle soup and one full raster per instance.
    """
    def __init__(self) -> None:
        self.x = self.z = 0
        self.grid = np.empty((0, 0), dtype=_FLOAT)
        self.records: set[int] = set()

    def _grow(self, x: int, z: int, nx: int, nz: int) -> np.ndarray:
        span = 128
        a, b = x // span * span, z // span * span
        c, d = (x + nx + span - 1) // span * span, (z + nz + span - 1) // span * span
        if self.grid.size:
            a, b = min(self.x, a), min(self.z, b)
            c, d = max(c, self.x + self.grid.shape[0]), max(d, self.z + self.grid.shape[1])
        if (c - a) * (d - b) > _MAX_SAMPLES:
            raise ValueError('terrain footprint too large for a streamed profile')
        if (c - a, d - b) != self.grid.shape:
            new = np.full((c - a, d - b), -np.inf, dtype=_FLOAT)
            if self.grid.size:
                i, j = self.x - a, self.z - b
                new[i:i+self.grid.shape[0], j:j+self.grid.shape[1]] = self.grid
            self.x, self.z, self.grid = a, b, new
        return self.grid[x-self.x:x-self.x+nx, z-self.z:z-self.z+nz]

    def add(self, tri: np.ndarray, r: _Record) -> None:
        placed = _place(tri, r)
        if not len(placed):
            return
        p = placed.reshape(-1, 3)
        lo, hi = p.min(axis=0), p.max(axis=0)
        if not np.isfinite(lo + hi).all():
            raise ValueError(f'non-finite mesh in {r.model}')
        x, z = math.ceil(lo[0]/CELL), math.ceil(lo[2]/CELL)
        nx, nz = math.floor(hi[0]/CELL)-x+1, math.floor(hi[2]/CELL)-z+1
        if nx < 1 or nz < 1:
            return
        if nx*nz > _MAX_SAMPLES:
            raise ValueError(f'{r.model}: terrain sample budget exceeded')
        placed[:, :, 1] *= -1
        tile = np.full((nx, nz), np.inf, dtype=np.float64)
        underlay._surface(placed, underlay.Grid(CELL*x, CELL*z, CELL, nx-1, nz-1), tile)
        if not np.isfinite(tile).any():
            return
        tile *= -1
        dst = self._grow(x, z, nx, nz)
        np.maximum(dst, tile, out=dst)
        self.records.add(r.index)

    def raster(self) -> tuple[np.ndarray, float, float]:
        good = np.isfinite(self.grid)
        u, v = np.flatnonzero(good.any(1)), np.flatnonzero(good.any(0))
        if len(u) < 2 or len(v) < 2:
            raise ValueError('no supported 2D ground in installed map')
        tile = self.grid[u[0]:u[-1]+1, v[0]:v[-1]+1].T.copy()
        return tile, float((self.x + u[0])*CELL), float((self.z + v[0])*CELL)


def _footprint(valid: np.ndarray) -> np.ndarray:
    """Leave native voids (tunnel mouths, courtyards) empty. Only samples
    connected to the exterior through a 4-neighbour path may receive new
    terrain. A padded border covers all four sides, including concavities.
    """
    air = np.pad(~valid, 1, constant_values=False)
    outside = np.zeros_like(air)
    outside[1, 1:-1] = air[1, 1:-1]
    outside[-2, 1:-1] = air[-2, 1:-1]
    outside[1:-1, 1] = air[1:-1, 1]
    outside[1:-1, -2] = air[1:-1, -2]
    edge = np.flatnonzero(outside)
    if not len(edge):
        return np.empty(0, dtype=np.uint8)
    width = air.shape[1]
    air, seen = air.ravel(), outside.ravel()
    while len(edge):
        parts = []
        for d in (-1, 1, -width, width):
            step = edge + d
            fresh = step[air[step] & ~seen[step]]
            seen[fresh] = True
            parts.append(fresh)
        edge = np.concatenate(parts)
    return np.ascontiguousarray(~outside[1:-1, 1:-1], dtype=np.uint8).ravel()


def _extend(tile: np.ndarray) -> None:
    """Move outward from measured points, averaging only neighbours of
    the previous front. No hole becomes a zero-height cliff. Authentic
    measurements, including sharp cliffs on the exterior, stay intact.
    """
    valid = np.isfinite(tile)
    if valid.all():
        return
    if not valid.any():
        raise ValueError('cannot extend absent terrain')
    samples = np.pad(tile, 1, constant_values=-np.inf)
    width = samples.shape[1]
    src = samples.ravel()
    pending = np.pad(~valid, 1, constant_values=False).ravel()
    # Find the first ring in vectorised passes. Subsequent steps only
    # examine neighbours of new samples, even for very deep concavities.
    start = np.zeros_like(valid)
    start[1:] |= valid[:-1]
    start[:-1] |= valid[1:]
    start[:, 1:] |= valid[:, :-1]
    start[:, :-1] |= valid[:, 1:]
    edge = np.flatnonzero(np.pad(start & ~valid, 1))
    pending[edge] = False
    while len(edge):
        sums = np.zeros(len(edge), dtype=np.float64)
        count = np.zeros(len(edge), dtype=np.int32)
        parts = []
        for d in (-1, 1, -width, width):
            step = edge + d
            heights = src[step]
            ok = np.isfinite(heights)
            sums[ok] += heights[ok]
            count += ok
            new = step[pending[step]]
            pending[new] = False
            parts.append(new)
        src[edge] = sums/count
        edge = np.concatenate(parts)
    tile[:] = samples[1:-1, 1:-1]


def _apron(tile: np.ndarray, mask: np.ndarray) -> None:
    """Complete broad concavities with a harmonic continuation. Nearest
    fronts from the opposite sides of a mountain pass can meet hundreds
    of metres apart in Y. Coarse levels carry the slope across the gap.
    Only exterior nodes are relaxed; the mask protects original geometry
    and enclosed voids. This runs once at install time, with no SciPy.
    """
    if not len(mask):
        return
    fixed = mask.reshape(tile.shape).astype(bool)
    if not fixed.any():
        raise ValueError('exterior continuation needs an original surface')

    def solve(a: np.ndarray, known: np.ndarray) -> np.ndarray:
        if known.all():
            return a
        rows, cols = a.shape

        def restrict(q: np.ndarray) -> np.ndarray:
            p = np.pad(q, ((0, rows % 2), (0, cols % 2)), mode='edge')
            return (p[0::2, 0::2] + p[1::2, 0::2]) + (p[0::2, 1::2] + p[1::2, 1::2])

        weight = restrict(known.astype(np.float64))
        reduced = restrict(np.where(known, a, 0.)) / np.maximum(weight, 1.)
        coarse = solve(reduced, weight > 0)
        border = np.pad(coarse, 1, mode='edge')
        fine = np.empty((2 * coarse.shape[0], 2 * coarse.shape[1]))
        # A fine cell centre lies one quarter of a coarse step from
        # its parent along both axes. Bilinear weights are 9:3:3:1.
        for row, rs in ((0, slice(None, -2)), (1, slice(2, None))):
            for col, cs in ((0, slice(None, -2)), (1, slice(2, None))):
                fine[row::2, col::2] = (9*coarse + 3*(border[rs, 1:-1] + border[1:-1, cs]) +
                                         border[rs, cs]) * (1./16)
        x = np.pad(np.where(known, a, fine[:rows, :cols]), 1, mode='edge')
        indices = np.flatnonzero(np.pad(~known, 1))
        v, width = x.ravel(), cols + 2
        for _ in range(10):
            # Match the last row at open ends (zero normal derivative).
            x[0, :], x[-1, :] = x[1, :], x[-2, :]
            x[:, 0], x[:, -1] = x[:, 1], x[:, -2]
            v[indices] = ((v[indices+1] + v[indices-1]) + (v[indices+width] + v[indices-width])) * .25
        return x[1:-1, 1:-1]

    tile[:] = solve(tile.astype(np.float64), fixed)


def _finish(p: Profile, s: _Surface, chosen: list[_Record], full: bool) -> Profile:
    tile, p.x0, p.z0 = s.raster()
    p.rows, p.cols = tile.shape
    p.x1, p.z1 = p.x0 + CELL*(p.cols-1), p.z0 + CELL*(p.rows-1)
    valid = np.isfinite(tile)
    if full:
        # Dropping a native tile is only admissible after its replacement
        # has been measured. Refuse incomplete assemblies, not just empty
        # maps. Millimetre compression cracks can still cost a few nodes.
        missing = {r.index for r in chosen} - s.records
        if missing or np.count_nonzero(~valid) > .005 * tile.size:
            raise ValueError(f'incomplete streamed core, missing records {sorted(missing)}, '
                             f'{np.count_nonzero(~valid)}/{tile.size} unmeasured')
        p.remove_ground = tuple(r.index for r in chosen)
        p.streamed_core = True
    else:
        p.mask = _footprint(valid)
    _extend(tile)
    _apron(tile, p.mask)
    p.core = tile.ravel()
    p.west, p.east = tile[:, 0].copy(), tile[:, -1].copy()
    p.south, p.north = tile[0].copy(), tile[-1].copy()
    return p


def profile(name: str, mac: bytes, mad: bytes, *, destruct: bytes | None = None, maps=None) -> Profile:
    """Outline one original or imported map. MAC and MAD must both be the
    installed variants, before adding the streaming pool. Geographical
    places use their own data packs and streaming descriptor.
    """
    key = os.path.splitext(os.path.basename(name))[0].upper()
    if key == 'AF_STREAM_RANGE' or key.startswith('AF_PLACE_'):
        raise ValueError(f'{key} already has a native streaming descriptor')
    ground, water = _records(mac)
    if any(r.model.startswith('edf6sw_blk_') for r in ground):
        raise ValueError(f'{key}: expected map before adding the streaming pool')
    p = Profile(kind=_kind(key, ground), seed=zlib.crc32(key.encode('utf8')), urban=key.startswith(_COASTAL_CITIES))
    indexed, bounds = _native_bounds(destruct)
    if p.kind == UNDERGROUND and bounds:
        p.x0, p.z0, p.x1, p.z1 = bounds
        return p
    chosen, full = _select(key, ground, indexed)
    places: dict[str, list[_Record]] = {}
    for record in chosen:
        places.setdefault(record.model, []).append(record)
    shapes = underlay.Shapes(bigmap.Marc.parse(mad).get('collision.hkt'))
    if p.kind == COAST:
        p.sea = _water_level(shapes, water)
    # In installations with the destruction layer disabled a cavern still
    # needs a bounded native space. Use its placed collision, never a raster
    # of ceiling heights which could be interpreted as an exterior surface.
    if p.kind == UNDERGROUND:
        x0 = z0 = math.inf
        x1 = z1 = -math.inf
        for k, (label, *_rest) in enumerate(shapes.bodies):
            model = label.lower().split('.', 1)[0]
            if model not in places or underlay.TAG in label.lower():
                continue
            tri, _ = shapes.body(k)
            if not len(tri):
                continue
            for r in places[model]:
                xyz = _place(tri, r).reshape(-1, 3)
                lo, hi = xyz.min(axis=0), xyz.max(axis=0)
                x0, z0 = min(x0, lo[0]), min(z0, lo[2])
                x1, z1 = max(x1, hi[0]), max(z1, hi[2])
            shapes.cache.clear()
        if not (x0 < x1 and z0 < z1 and math.isfinite(x0 + z0 + x1 + z1)):
            raise ValueError(f'{key}: no measured native underground footprint')
        p.x0, p.z0, p.x1, p.z1 = map(float, (x0, z0, x1, z1))
        return p
    surface = _Surface()
    for k, (label, *_rest) in enumerate(shapes.bodies):
        model = label.lower().split('.', 1)[0]
        if model not in places or underlay.TAG in label.lower():
            continue
        tri, mesh = shapes.body(k)
        # The invisible test floor is a thin convex; ordinary convex
        # volumes are water boxes, walls and breakables, not terrain.
        if mesh or model == 'ig_transparentfld01':
            for r in places[model]:
                surface.add(tri, r)
        shapes.cache.clear()
    return _finish(p, surface, chosen, full)
