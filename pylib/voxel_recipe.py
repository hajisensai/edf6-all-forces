"""A generated building's voxel recipe (src/voxel_source.h Recipe; docs/plan-2026-12-22-voxel-buildings.md §4): what the
installer stores of a building_gen.Shape instead of its cells, and the cells themselves.

    of_shape(shape) -> Recipe       the same rings, heights and roof triangles the model is made of
    pack(recipe) -> bytes           what ReadRecipe (src/voxel_source.cpp) reads
    build(recipe) -> Grid | None    src/voxel_source.cpp Build in Python, the same bytes: the offline checks' and the tests'
                                    (the game makes the cells itself). Every rule stands there under the same name; change
                                    both or tests/test_voxel_bake.py fails.

Lengths are whole numbers of 1/256 m in the building's frame (x = a, z = -b of the model's outline; y 0 the ground).
"""
from __future__ import annotations

import math
import struct
from dataclasses import dataclass, field

import numpy as np

UNIT = 256
MARGIN = 2
LEAST_CELL, MOST_CELL = UNIT // 2, UNIT * 2
MOST_CELLS = 1 << 20
NONE, CURTAIN, MASONRY, SLAB, CONCRETE, COLUMN, RUBBLE, GIRDER = range(8)       # Material
OUTSIDE, INSIDE, CARVED = 0x00, 0x10, 0x20                              # an empty cell, by its Void
ANCHORED, SHELL, MATERIAL = 0x40, 0x80, 0x0F
WHOLE = 255
HOUSE, APARTMENT, OFFICE, TOWER, HALL = range(5)                        # Style
TOWER_STOREYS = 20

PITCH, REACH, EAVES = 6 * UNIT, UNIT * 13 // 2, UNIT * 5 // 2
DOOR_WIDE, DOOR_HIGH = UNIT, UNIT * 9 // 4
MOST_SIDE = UNIT * 2048
MOST_RINGS, MOST_CORNERS, MOST_PITCHES, MOST_ROOFING = 256, 4096, 4096, 64
# wall, core, partitions of a hundred bays; by Style
LOOKS = ((MASONRY, False, 60), (CONCRETE, True, 70), (CURTAIN, True, 25), (CURTAIN, True, 20), (MASONRY, False, 0))
U_OUTSIDE, U_ROOM, U_WALL, U_COLUMN, U_CORE, U_DOOR, U_PARTITION, U_OPENING = range(8)


@dataclass
class Recipe:
    rings: list[list[tuple[int, int]]]
    bottom: int
    ground: int
    storey: int
    storeys: int
    roof: int = 0                       # the walls' top is `over` higher than the storeys (src/voxel_source.h)
    pitches: list[tuple[tuple[int, int, int], ...]] = field(default_factory=list)
    style: int = APARTMENT
    seed: int = 0
    over: int = 0


@dataclass
class Grid:
    """src/voxel_types.h Grid: `cells` and `health` are uint8 arrays [y, z, x]."""
    cell: tuple[int, int, int]
    origin: tuple[int, int, int]
    cells: np.ndarray
    health: np.ndarray
    version: int = 0
    forms: bytes = b''              # src/voxel_forms.h EncodeForms: how much of a cell there is, where that is not all of it

    @property
    def size(self) -> tuple[int, int, int]:
        y, z, x = self.cells.shape
        return x, y, z

    def forms_hash(self) -> int:
        """src/voxel_types.h Forms::hash; 0: every cell is whole."""
        if not self.forms:
            return 0
        import edf6native                       # they are its own make: there are none without it
        return edf6native.lib().edf6_voxel_forms_hash(self.forms, len(self.forms))


# ------------------------------------------------------------------------------------------------ from a model's Shape
def _style(shape, storeys: int) -> int:  # noqa: ANN001 - building_gen.Shape
    if shape.style == 'office' and storeys >= TOWER_STOREYS:
        return TOWER
    return {'house': HOUSE, 'apartment': APARTMENT, 'old_eu': APARTMENT, 'office': OFFICE, 'industrial': HALL}[shape.style]


def of_shape(shape) -> Recipe:  # noqa: ANN001 - building_gen.Shape
    import building_gen as bg

    def whole(v: float) -> int:
        return math.floor(float(v) * UNIT + 0.5)
    rings = [[(whole(a * shape.unit), -whole(b * shape.unit)) for a, b in ring] for ring in shape.rings]
    height = whole(shape.height)
    storeys = max(1, round(shape.height / bg.STOREY_M))                 # building_gen.model_parts' facade rows
    pitches = []
    if shape.roof != 'flat':                                            # the very triangles the model gets
        roof = bg.Part('roof')
        bg._roof(roof, bg.Part('facade'), shape, shape.outer(), lambda y: 0.0)
        pitches = [tuple((whole(roof.pos[k][0]), whole(roof.pos[k][1] - shape.height), whole(roof.pos[k][2])) for k in t)
                   for t in roof.tris]
    rise = max((c[1] for p in pitches for c in p), default=0)
    storey = _round(height, storeys)
    return Recipe(rings, -whole(shape.skirt), 0, storey, storeys, rise, pitches, _style(shape, storeys),
                  int(shape.key()[:8], 16), height - storey * storeys)


def pack(r: Recipe) -> bytes:
    out = bytearray(struct.pack('<BBH5iI2H', 2, r.style, r.storeys, r.bottom, r.ground, r.storey, r.over, r.roof, r.seed,
                                len(r.rings), len(r.pitches)))
    for ring in r.rings:
        out += struct.pack('<H', len(ring)) + b''.join(struct.pack('<2i', *c) for c in ring)
    for p in r.pitches:
        out += b''.join(struct.pack('<3i', *c) for c in p)
    return bytes(out)


def encode(g: Grid) -> bytes:
    """src/voxel_codec.cpp Encode: a header, then runs of equal (cell, health)."""
    pair = g.cells.ravel().astype(np.uint16) << 8 | g.health.ravel()
    start = np.flatnonzero(np.r_[True, pair[1:] != pair[:-1]])
    out = bytearray(struct.pack('<I9iIQ3i', 0x32475856, *g.size, *g.cell, *g.origin, g.version, g.forms_hash(), 0, 0, 0))
    for v, n in zip(pair[start].tolist(), np.diff(np.r_[start, len(pair)]).tolist()):
        out += bytes((v >> 8, v & 255))
        while n >= 0x80:
            out.append(n & 0x7F | 0x80)
            n >>= 7
        out.append(n)
    return bytes(out)


# ------------------------------------------------------------------------------------------------ the cells
def _round(a: int, b: int) -> int:
    return (2 * a + b) // (2 * b)


def _mix(h: int, v: int) -> int:
    h = ((h ^ v) * 0x01000193) & 0xFFFFFFFF
    h ^= h >> 15
    h = (h * 0x85EBCA6B) & 0xFFFFFFFF
    return h ^ h >> 13


def cell_count(size) -> int:  # noqa: ANN001
    x, y, z = size
    return x * y * z if min(size) > 0 and max(size) <= 4096 and x * y * z <= MOST_CELLS else 0


def fit_side(side: int, base: int) -> int:
    best, least = base, 1 << 31
    for c in range(base, min(MOST_CELL, base + base // 2) + 1):
        off = abs(max(1, _round(side, c)) * c - side)
        if off < least:
            least, best = off, c
        if off <= UNIT // 64:
            break
    return best


def fit_storey(storey: int, base: int) -> int:
    best, least = 0, 1 << 31
    n = max(2, storey // base)
    while n >= 2 and (best == 0 or storey // n <= base + base // 4):
        c = _round(storey, n)
        off = abs(n * c - storey)
        if off < least:
            least, best = off, c
        n -= 1
    return best


def _bases():  # noqa: ANN202
    base = LEAST_CELL
    while base < MOST_CELL:
        yield base
        base += base // 16
    yield MOST_CELL


def _across(extent: int, cell: int) -> int:
    return max(1, _round(extent, cell)) + 2 * MARGIN


def cell_for(extent, storey: int) -> tuple[int, int, int] | None:  # noqa: ANN001
    if min(extent) <= 0 or not UNIT <= storey <= MOST_SIDE or max(extent) > 2 * MOST_SIDE:
        return None
    for base in _bases():
        x, y, z = fit_side(extent[0], base), fit_storey(storey, base), fit_side(extent[2], base)
        if cell_count((_across(extent[0], x), max(1, _round(extent[1], y)) + 1, _across(extent[2], z))):
            return x, y, z
    return None


def _edges(r: Recipe) -> list | None:
    """Every ring's edges, or None: a ring the wrong way round, of no area, or crossing itself or another."""
    from building_footprints import first_crossing
    edges = []
    if len(r.rings) > MOST_RINGS or sum(map(len, r.rings)) > MOST_CORNERS:
        return None
    for k, ring in enumerate(r.rings):
        if len(ring) < 3 or max(max(abs(x), abs(z)) for x, z in ring) > MOST_SIDE:
            return None
        pairs = list(zip(ring, ring[1:] + ring[:1]))
        area = sum(a[0] * b[1] - b[0] * a[1] for a, b in pairs)
        if area == 0 or (area < 0) != (k == 0):
            return None
        edges += [(*p, k) for p in pairs]
    return edges if edges and first_crossing([e[0] for e in edges], [e[1] for e in edges]) is None else None


def _lines(n: int, pitch: int) -> list[int]:
    if n < 2:
        return [0]
    bays = (n - 1 + pitch - 1) // pitch
    return [(2 * k * (n - 1) + bays) // (2 * bays) for k in range(bays + 1)]


FREE = (1 << 31) - 1


def _spread(inside: list[bool], row: int, now: list[int], steps: list[int], reach: int, may) -> None:  # noqa: ANN001
    for i in now:
        steps[i] = 0
    step = 0
    while now and step < reach:
        step += 1
        after = []
        for i in now:
            for n in (i - 1, i + 1, i - row, i + row):
                if inside[n] and steps[n] > step and may(i, n):
                    steps[n] = step
                    after.append(n)
        now = after


def _hold(inside: list[bool], row: int, held: list[bool], reach: int, may) -> None:  # noqa: ANN001
    steps = [FREE] * len(inside)
    _spread(inside, row, [i for i, h in enumerate(held) if h], steps, reach, may)
    for i, within in enumerate(inside):
        if within and steps[i] == FREE:
            held[i] = True
            _spread(inside, row, [i], steps, reach, may)


def _within(edges: list, origin, cell, nx: int, nz: int) -> tuple[np.ndarray, np.ndarray]:  # noqa: ANN001
    """The whole plan, margins too: what is the building, and the walls of slits in it narrower than a cell."""
    m = MARGIN
    x, z = nx + 2 * m, nz + 2 * m
    odd = np.zeros((edges[-1][2] + 1, z, x), bool)
    cx = 2 * origin[0] + (2 * np.arange(m, m + nx, dtype=np.int64) + 1) * cell[0]
    for (ax, az), (bx, bz), ring in edges:
        ax, az, bx, bz = 2 * ax, 2 * az, 2 * bx, 2 * bz
        up = 1 if bz > az else -1
        for j in range(m, m + nz):
            cz = 2 * origin[2] + (2 * j + 1) * cell[2]
            if (az > cz) != (bz > cz):
                odd[ring, j, m:m + nx] ^= cx * (up * (bz - az)) < up * (ax * (bz - az) + (cz - az) * (bx - ax))
    out = odd[0] & ~odd[1:].any(0)
    count = np.zeros((z + 2, x + 2), np.uint8)                  # how many cells of the building are beside or in a cell
    for dz in range(3):
        for dx in range(3):
            count[dz:z + dz, dx:x + dx] += out
    count = count[1:-1, 1:-1]
    slit = np.zeros_like(out)
    for (ax, az), (bx, bz), _ in edges:
        dx, dz = bx - ax, bz - az
        n = max(abs(dx) * 4 // cell[0], abs(dz) * 4 // cell[2]) + 1
        k = np.arange(n, dtype=np.int64)
        # the plan is whole cells: up to half a cell of the outline may be past its last one, over the margin
        i, j = (ax + dx * k // n - origin[0]) // cell[0], (az + dz * k // n - origin[2]) // cell[2]
        bare, whole = count[j, i] == 0, count[j, i] == 9
        out[np.clip(j[bare], m, m + nz - 1), np.clip(i[bare], m, m + nx - 1)] = True
        slit[j[whole], i[whole]] = True
    return out, slit


def plan(inside: np.ndarray, cell, style: int, storeys: int, seed: int, slit: np.ndarray | None = None) -> np.ndarray:  # noqa: ANN001
    """What stands in each column of cells of a storey whose plan is `inside` ([z, x], MARGIN empty round it; `slit`: walls
    within it): U_*.
    pylib/voxel_bake.py furnishes the stock's buildings with it too."""
    m = MARGIN
    nx, nz = inside.shape[1] - 2 * m, inside.shape[0] - 2 * m
    use = np.where(inside, U_ROOM, U_OUTSIDE).astype(np.uint8)
    out_z = np.zeros_like(inside)
    out_x = np.zeros_like(inside)
    out_z[1:-1] = ~inside[:-2] | ~inside[2:]
    out_x[:, 1:-1] = ~inside[:, :-2] | ~inside[:, 2:]
    use[inside & (out_x | out_z)] = U_WALL
    if slit is not None:
        use[slit] = U_WALL
    xs, zs = _lines(nx, max(2, PITCH // cell[0])), _lines(nz, max(2, PITCH // cell[2]))
    wall, core, partitions = LOOKS[style]

    if core and storeys >= 4 and nx * cell[0] >= 10 * UNIT and nz * cell[2] >= 10 * UNIT:
        w, d = max(3, 5 * UNIT // cell[0]), max(3, 4 * UNIT // cell[2])
        h = _mix(seed, 0x636F7265)
        for t in range(24):
            i0, j0 = m + (nx - w) // 2, m + (nz - d) // 2
            if t:
                h = _mix(h, 1)
                i0 = m + h % (nx - w + 1)
                h = _mix(h, 2)
                j0 = m + h % (nz - d + 1)
            box = use[j0:j0 + d, i0:i0 + w]
            if not (box == U_ROOM).all():
                continue
            box[0], box[-1], box[:, 0], box[:, -1] = U_CORE, U_CORE, U_CORE, U_CORE
            wide = min(w - 2, max(1, _round(DOOR_WIDE, cell[0])))
            box[0 if _mix(h, 3) & 1 else -1, (w - wide) // 2:(w - wide) // 2 + wide] = U_DOOR
            break

    on_x, on_z = np.zeros(use.shape[1], bool), np.zeros(use.shape[0], bool)
    on_x[[m + i for i in xs]] = True
    on_z[[m + j for j in zs]] = True
    column = inside & (on_x[None] & on_z[:, None] | on_x[None] & out_z | on_z[:, None] & out_x)
    frame = inside & (column | (use == U_CORE) | (use == U_WALL) & (wall == CONCRETE))
    held = frame.ravel().tolist()
    _hold(inside.ravel().tolist(), use.shape[1], held, max(1, REACH // max(cell[0], cell[2])), lambda a, b: True)
    column |= np.array(held).reshape(use.shape) & ~frame
    thick = UNIT // 2 * (1 + storeys // 20)
    tx, tz = max(1, _round(thick, cell[0])), max(1, _round(thick, cell[2]))
    for j, i in np.argwhere(column).tolist():
        box = use[j:min(m + nz, j + tz), i:min(m + nx, i + tx)]
        box[(box == U_ROOM) | (box == U_WALL)] = U_COLUMN

    def partition(lines: list[int], bays: list[int], side: int, along: np.ndarray, axis: int) -> None:
        for k in range(1, len(lines) - 1):
            for b in range(len(bays) - 1):
                h = _mix(_mix(_mix(seed, axis), k), b)
                if h % 100 >= partitions:
                    continue
                first, last, wide = bays[b] + 1, bays[b + 1], max(1, _round(DOOR_WIDE, side))
                slack = last - first - wide
                door = first + _mix(h, 3) % (slack + 1) if slack > 0 else first
                for c in range(first, last):
                    if along[m + lines[k], m + c] == U_ROOM:
                        along[m + lines[k], m + c] = U_OPENING if door <= c < door + wide else U_PARTITION
    partition(zs, xs, cell[0], use, 1)
    partition(xs, zs, cell[2], use.T, 2)
    return use


def _peaks(r: Recipe, inside: np.ndarray, origin, cell) -> np.ndarray:  # noqa: ANN001
    """The row the highest corner or side of the roof's faces is in, by cell: a slope is the highest at one of its sides, and
    a side at its ends or where it goes into the next cell."""
    peaks = np.zeros(inside.shape, np.int64)
    walls = r.storey * r.storeys                                # the first row is the one nearest to their top

    def put(j: int, i: int, y: int) -> None:
        if 0 <= j < inside.shape[0] and 0 <= i < inside.shape[1] and inside[j, i]:
            peaks[j, i] = max(peaks[j, i], (walls + y) // cell[1] - _round(walls, cell[1]))
    # each side once: of two faces both
    for a, b in {tuple(sorted((p[k], p[k - 1]))) for p in r.pitches for k in range(3)}:
        for x, y, z in (a, b):
            put((z - origin[2]) // cell[2], (x - origin[0]) // cell[0], y)
        for u, v in ((0, 2), (2, 0)):
            p, q = (a, b) if a[u] < b[u] else (b, a)
            whole = q[u] - p[u]
            for n in range((p[u] - origin[u]) // cell[u] + 1, -(-(q[u] - origin[u]) // cell[u])):
                way = n * cell[u] + origin[u] - p[u]
                m, y = (p[v] + (q[v] - p[v]) * way // whole - origin[v]) // cell[v], p[1] + (q[1] - p[1]) * way // whole
                for k in (n - 1, n):
                    put(*((m, k) if u == 0 else (k, m)), y)
    return peaks


def _tops(r: Recipe, inside: np.ndarray, origin, cell) -> np.ndarray:  # noqa: ANN001
    tops, peaks = np.zeros(inside.shape, np.int64), _peaks(r, inside, origin, cell)
    for a, b, c in r.pitches:
        whole = (b[0] - a[0]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[0] - a[0])
        if whole == 0:
            continue
        if whole < 0:
            b, c, whole = c, b, -whole

        def span(k: int, n: int) -> tuple[int, int]:
            v = (a[k], b[k], c[k])
            return max(0, (min(v) - origin[k]) // cell[k]), min(n - 1, (max(v) - origin[k]) // cell[k])
        (i0, i1), (j0, j1) = span(0, inside.shape[1]), span(2, inside.shape[0])
        if i1 < i0 or j1 < j0:
            continue
        x = (2 * origin[0] + (2 * np.arange(i0, i1 + 1, dtype=np.int64) + 1) * cell[0])[None]
        z = (2 * origin[2] + (2 * np.arange(j0, j1 + 1, dtype=np.int64) + 1) * cell[2])[:, None]

        def over(s, t) -> np.ndarray:  # noqa: ANN001
            return (t[0] - s[0]) * (z - 2 * s[2]) - (t[2] - s[2]) * (x - 2 * s[0])
        wc, wa, wb = over(a, b), over(b, c), over(c, a)
        rows = _round((wa * a[1] + wb * b[1] + wc * c[1]) // (2 * whole), cell[1])
        here = inside[j0:j1 + 1, i0:i1 + 1] & (wa >= 0) & (wb >= 0) & (wc >= 0)
        part = tops[j0:j1 + 1, i0:i1 + 1]
        part[here] = np.maximum(part[here], rows[here])
    # the ridge of a steep roof between two centres is more than a row over both: matter goes up to within one of what is drawn
    by = np.zeros_like(tops)
    by[1:-1, 1:-1] = np.lib.stride_tricks.sliding_window_view(tops, (3, 3)).max((2, 3))
    return np.where(by < peaks, peaks, tops)


def mark_shell(cells: np.ndarray) -> None:
    """kShell on every solid cell with a side or its top on the outside (past the array is outside), and with its
    underside there unless it is anchored."""
    out = np.pad(cells == OUTSIDE, 1, constant_values=True)
    shown = out[2:, 1:-1, 1:-1] | out[1:-1, :-2, 1:-1] | out[1:-1, 2:, 1:-1] | out[1:-1, 1:-1, :-2] | out[1:-1, 1:-1, 2:]
    shown |= out[:-2, 1:-1, 1:-1] & (cells & ANCHORED == 0)
    cells[shown & (cells & MATERIAL != 0)] |= SHELL


def build(r: Recipe) -> Grid | None:
    if not r.rings or not r.storeys or not 0 <= r.style < len(LOOKS):
        return None
    edges = _edges(r)
    if edges is None or abs(r.over) > r.storeys or r.bottom >= r.ground or r.roof < 0 or (r.roof == 0) != (not r.pitches) or len(r.pitches) > MOST_PITCHES:
        return None
    if r.bottom < -MOST_SIDE or r.ground > MOST_SIDE or not UNIT <= r.storey <= MOST_SIDE:
        return None
    if any(not 0 <= y <= r.roof or max(abs(x), abs(z)) > MOST_SIDE for p in r.pitches for x, y, z in p):
        return None
    walls = r.storey * r.storeys
    if walls + r.roof > MOST_SIDE:
        return None
    lx, lz = (min(c[k] for c in r.rings[0]) for k in (0, 1))
    ex, ez = max(c[0] for c in r.rings[0]) - lx, max(c[1] for c in r.rings[0]) - lz
    if ex == 0 or ez == 0:
        return None
    for base in _bases():
        cell = fit_side(ex, base), fit_storey(r.storey, base), fit_side(ez, base)
        under = max(1, _round(r.ground - r.bottom, cell[1]))
        top = under + _round(walls, cell[1])
        if cell_count((_across(ex, cell[0]), top + (_round(r.roof, cell[1]) + 2 if r.roof else 1), _across(ez, cell[2]))):
            break
    else:
        return None
    nx, nz = _across(ex, cell[0]) - 2 * MARGIN, _across(ez, cell[2]) - 2 * MARGIN
    floor = [under + _round(k * r.storey, cell[1]) for k in range(r.storeys + 1)]
    origin = (lx - MARGIN * cell[0] - (nx * cell[0] - ex) // 2, r.ground - under * cell[1],
              lz - MARGIN * cell[2] - (nz * cell[2] - ez) // 2)
    if sum(((max(c[0] for c in p) - min(c[0] for c in p)) // cell[0] + 1) * ((max(c[2] for c in p) - min(c[2] for c in p)) // cell[2] + 1)
           for p in r.pitches) > MOST_ROOFING * (nx + 2 * MARGIN) * (nz + 2 * MARGIN):
        return None
    inside, slit = _within(edges, origin, cell, nx, nz)
    use = plan(inside, cell, r.style, r.storeys, r.seed, slit)
    inside = use != U_OUTSIDE
    if not inside.any():
        return None
    tops = _tops(r, inside, origin, cell)
    size = (nx + 2 * MARGIN, top + int(tops.max()) + 1, nz + 2 * MARGIN)
    wall = LOOKS[r.style][0]
    # what each use is made of, by row: footing, cellar, slab, room, lintel; NONE: the inside's air
    made = np.array([[NONE] * 5, [NONE, SLAB, SLAB, NONE, NONE],
                     [CONCRETE, CONCRETE, wall if wall == CONCRETE else SLAB, wall, wall], [COLUMN] * 5, [CONCRETE] * 5,
                     [CONCRETE, CONCRETE, CONCRETE, NONE, CONCRETE], [NONE, SLAB, SLAB, MASONRY, MASONRY],
                     [NONE, SLAB, SLAB, NONE, MASONRY]], np.uint8)
    layers = made[use].transpose(2, 0, 1)
    layers = np.where(inside[None] & (layers == NONE), INSIDE, layers).astype(np.uint8)
    cells = np.zeros((size[1], size[2], size[0]), np.uint8)
    cells[:under] = layers[0]
    cells[under - 1::-(floor[1] - under)] = layers[1]
    door = (DOOR_HIGH + cell[1] - 1) // cell[1]
    for a, b in zip(floor, floor[1:]):
        cells[a:min(a + door, b - 1)] = layers[3]
        cells[min(a + door, b - 1):b - 1] = layers[4]
        cells[b - 1] = layers[2]
    if r.pitches:
        reach = max(1, EAVES // max(cell[0], cell[2]))
        stands = (use == U_COLUMN) | (use == U_CORE)
        posts = inside & (tops == 0)
        posts[MARGIN::reach + 1, MARGIN::reach + 1] = True
        posts = posts & inside | stands
        held, high = posts.ravel().tolist(), tops.ravel().tolist()
        _hold(inside.ravel().tolist(), size[0], held, reach, lambda a, b: held[a] or high[b] >= high[a])
        posts = np.array(held).reshape(posts.shape)
        least = np.zeros_like(tops)
        least[1:-1, 1:-1] = np.minimum.reduce([tops[1:-1, :-2], tops[1:-1, 2:], tops[:-2, 1:-1], tops[2:, 1:-1]])
        first = np.where(posts, 0, np.maximum(0, np.minimum(least, tops) - 1))
        y = np.arange(size[1] - top)[:, None, None]
        attic = cells[top:]
        attic[inside[None] & (y < tops) & (y < first)] = INSIDE
        roof = inside[None] & (y < tops) & (y >= first)
        attic[roof] = MASONRY
        attic[roof & posts] = COLUMN
        rise = under + _round((r.storeys + 1) * r.storey, cell[1]) - top
        within = inside.ravel().tolist()
        for level in range(rise - 1, len(attic), rise):
            steps = [FREE] * inside.size
            may = ((level < first) | posts & (level < tops)).ravel().tolist()
            _spread(within, size[0], np.flatnonzero(stands & (level < tops)).tolist(), steps,
                    max(1, REACH // max(cell[0], cell[2])), lambda a, b: may[b])  # noqa: B023 - called here
            steps = np.array(steps).reshape(posts.shape)
            attic[level][(steps != FREE) & (level < first)] = SLAB
    solid = cells & MATERIAL != 0
    cells[0][solid[0]] |= ANCHORED
    mark_shell(cells)
    return Grid(cell, origin, cells, np.where(solid, WHOLE, 0).astype(np.uint8))
