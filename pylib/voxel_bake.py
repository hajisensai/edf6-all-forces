"""The stock cities' buildings as voxels (docs/plan-2026-12-22-voxel-buildings.md §4), baked at install from the map's own
MDB triangles and MAPO part placements: nothing of them ships with the mod.

    parts(mapo, i)                  the parts of placement i: ((model, position, quaternion), ...)
    kind_of(definition)             BUILDING, FRAME or MASS: what the stock's model is
    bake(parts, triangles, kind)    Baked: the grid and the parts it stands for, or why there is none

A model is a shell of surfaces without an inside. A cell is solid where a surface passes through it. Somebody walks in from
outside, as far as every part drawn there lets them: a porch, an arcade, an open ground floor are outside, and nothing is put
there that is not drawn. What they do not get into is a room, and there the plan of the generated buildings
(voxel_recipe.plan) goes in: floors at the levels where the parts meet, columns, a core, partitions. So the inside is worked
out, not restored.

Signs, air conditioners, window frames and the like are parts too, and stay the stock's: the grid stands for `Baked.parts`
alone. What holds and what does not is the game's own judgement (native/voxel_bake.cpp: Solve and Sound). No cell of the
model is ever taken out to please it, and none is drawn without matter in it or in the 26 round it: what hangs is joined to
what stands by it, gets a column in the rooms under it, walls that bear, or what else the model draws there. A part that then still hangs stays the stock's as
a whole (Baked.left), if such are few; else the building has no grid.

From the parts' vertices on (rounded to 1/256 m) all is whole numbers, and up to there one IEEE operation at a time: no
matrix product, whose rounding is the processor's. Every machine of a room bakes the same bytes.
"""
from __future__ import annotations

import collections
import ctypes
import hashlib
import struct
import zlib
from collections.abc import Iterable
from dataclasses import dataclass, replace

import numpy as np

import bigmap
import edf6native
import mdb
import voxel_recipe as vr
from building_geometry import _pool_string

BUILDING, FRAME, MASS = 'building', 'frame', 'mass'
# Stock placements of the buildings' types (1, 11) that have no storeys: open work, of which only the solid counts ...
FRAMES = ('soudentettou', 'soudengate', 'towercrane', 'windturbine', 'highwayst', 'monorailrst', 'monorailrcv', 'pbridge',
          'kansenkoukast', 'kousokuhijyou', 'hatake01vh', 'sou_gate', 'centrenraku', 'kensetu4030', 'bd3020za_down')
# ... and what is massive, or full.
MASSES = ('sk_rock', 'ym_tank', 'ug6_nw_hottate')
STOREY = vr.UNIT * 7 // 2           # the stock's usual one: 3.5 m
LEAST_STOREY, MOST_STOREY = vr.UNIT * 9 // 4, vr.UNIT * 13 // 2
SKIN = 5                            # 1/256 m a surface is moved inwards, so that one on two cells' border is the inner one's
LEAVES = 10                         # one solid cell of so many may be of parts that hang: they stay the stock's, whole
CRUMBS = 40                         # ... and of loose pieces within the parts
SPAN = 14                           # cells: a floor that holds is no further than this from the frame, a post (voxel_structure.cpp)
OFF = 'its collision would be off what is seen'
TOO_MUCH = 'too much in one place for its collision'
WAYSIDE, WAY, CORNER, ROOM = range(4)   # native/voxel_bake.cpp edf6_voxel_open


@dataclass
class Baked:
    grid: vr.Grid | None
    parts: tuple[int, ...] = ()     # the placement's parts the grid stands for
    why: str = ''                   # grid None: the reason
    left: tuple[int, ...] = ()      # the parts of the building itself that hang on nothing and stay the stock's
    crumbs: tuple[tuple[int, np.ndarray], ...] = ()     # so do these triangles of its parts: (part, which of its model's)
    steel: int = 0                  # cells of the model's own made steel at a floor's end (_beam)
    narrowed: int = 0               # cells of matter put where somebody passes by, on a surface drawn there (_fill)


def _native() -> ctypes.CDLL:
    lib = edf6native.lib()
    if lib is None:
        raise RuntimeError('edf6cmpl.dll is not built; run build.cmd to bake voxel buildings')
    return lib


def judge(grid: vr.Grid) -> tuple[bool, str, bool, np.ndarray]:
    """Whether the game will take the grid, else why not; whether all of it is held; the cells that are not, else the
    overloaded ones."""
    data, count, held, why = vr.encode(grid), ctypes.c_size_t(), ctypes.c_int(), ctypes.create_string_buffer(64)
    cells = np.zeros(grid.cells.size, np.uint32)
    ok = _native().edf6_voxel_sound(data, len(data), cells.ctypes.data, len(cells), ctypes.byref(count), ctypes.byref(held), why)
    if ok < 0:
        raise ValueError('the encoded grid does not decode')
    return ok == 1, why.value.decode(), bool(held.value), cells[:count.value]


def kind_of(definition: str) -> str:
    name = definition.lower()
    return MASS if any(s in name for s in MASSES) else FRAME if any(s in name for s in FRAMES) else BUILDING


def misnamed(definitions: Iterable[str]) -> list[str]:
    """What is wrong with FRAMES and MASSES for these definitions (all of the stock's): a name none has, one two lists have."""
    names = [d.lower() for d in definitions]
    out = [f'{s}: no such definition' for s in (*FRAMES, *MASSES) if not any(s in n for n in names)]
    return out + [f'{n}: a frame and a mass' for n in sorted(set(names)) if any(s in n for s in FRAMES) and any(s in n for s in MASSES)]


def refusals(baked: Iterable[tuple[str, str, int, Baked]]) -> list[str]:
    """For the installer's log: a line for each definition and reason without voxels (they fall as the stock's do), the most
    first; then one for each with parts that stay the stock's. `baked`: (map, definition, placement, what bake gave)."""
    none: dict = collections.defaultdict(lambda: collections.defaultdict(list))
    some: dict = collections.defaultdict(lambda: collections.defaultdict(list))
    for stem, definition, index, b in baked:
        if b.why:                           # not by its grid: who bakes all of them keeps none
            none[definition, b.why][stem].append(index)
        elif b.left or b.crumbs:
            some[definition, 'parts stay the stock\'s'][stem].append(index)
    out = []
    for what, by in (('no voxels', none), ('voxels', some)):
        for (definition, why), maps in sorted(by.items(), key=lambda v: (-sum(map(len, v[1].values())), v[0])):
            where = '; '.join(f'{stem} {" ".join(map(str, sorted(at)))}' for stem, at in sorted(maps.items()))
            out.append(f'{what}: {definition} x{sum(map(len, maps.values()))}: {why} ({where})')
    return out


def parts(mo, index: int) -> tuple:  # noqa: ANN001 - bigmap.MapO
    entry = mo.ent_off + index * bigmap.ENT
    return _listed(mo, entry, entry + 4)


def signs(mo, index: int) -> tuple | None:  # noqa: ANN001
    """The entry's other list (+0x18; the game walks both, 0x156E40): the shop signs that stick out of a wall, each a body of its own.
    As `parts`; empty: it has none. None: not as it should be."""
    entry = mo.ent_off + index * bigmap.ENT
    rel, = struct.unpack_from('<i', mo.raw, entry + 0x18)
    if not rel:
        return ()
    if not 0 <= entry + rel <= len(mo.raw) - 8:
        return None
    return () if struct.unpack_from('<i', mo.raw, entry + rel + 4)[0] == 0 else _listed(mo, entry + rel, entry + rel) or None


def _listed(mo, base: int, head: int) -> tuple:  # noqa: ANN001 - head: {i32 where, from base, i32 count}
    raw = mo.raw
    rel, n = struct.unpack_from('<ii', raw, head)
    at = base + rel
    if not rel or not 1 <= n <= 4096 or not 0 <= at <= len(raw) - 4 * n:
        return ()
    out = []
    for ref in range(at, at + 4 * n, 4):
        part = ref + struct.unpack_from('<i', raw, ref)[0]
        if not 0 <= part <= len(raw) - 0x3C:
            return ()
        rot, pos, name = (part + v if v else None for v in
                          (struct.unpack_from('<i', raw, part + o)[0] for o in (8, 12, 0x20)))
        file = _pool_string(mo, name) if name is not None else ''
        if not file or pos is not None and not 0 <= pos <= len(raw) - 12 or rot is not None and not 0 <= rot <= len(raw) - 16:
            return ()
        out.append((file.lower(), struct.unpack_from('<3f', raw, pos) if pos is not None else (0., 0., 0.),
                    struct.unpack_from('<4f', raw, rot) if rot is not None else (0., 0., 0., 1.)))
    return tuple(out)


def _turned(p: np.ndarray, rows, offset) -> np.ndarray:  # noqa: ANN001 - p x rows + offset, an operation at a time
    x, y, z = p[..., 0], p[..., 1], p[..., 2]
    return np.stack([((x * rows[0][k] + y * rows[1][k]) + z * rows[2][k]) + offset[k] for k in range(3)], axis=-1)


def triangles(model) -> np.ndarray:  # noqa: ANN001 - mdb.Mdb
    """Every triangle of a model in its own space, float64 [n, 3, 3], the front counter-clockwise as it was made."""
    world, out = mdb.bind_world(model), [np.zeros((0, 3, 3))]
    for ob in model.objects:
        for mesh in ob.meshes:
            e = next((v for v in mesh.elems if v.name.lower() == 'position' and v.channel == 0 and v.fmt in (1, 4, 7)), None)
            points = mdb.read_elem(mesh, e.name) if e is not None else None
            if not points:
                continue
            points = np.asarray(points, np.float64)[:, :3]
            if not mesh.flags[1] and 0 <= ob.bone < len(world):         # skinned vertices are in the model's space already
                bind = np.asarray(world[ob.bone], np.float64).reshape(4, 4)
                points = _turned(points, bind[:3, :3], bind[3, :3])
            ids = np.frombuffer(mesh.indices, '<u2')
            if mesh.flags[0]:
                if len(ids) < 3:
                    continue
                tri = np.column_stack((ids[:-2], ids[1:-1], ids[2:]))
                start = np.maximum.accumulate(np.where(ids == 65535, np.arange(len(ids)) + 1, 0))   # parity from each restart
                odd = (np.arange(len(tri)) - start[:-2]) % 2 == 1
                tri[odd] = tri[odd][:, (1, 0, 2)]
                tri = tri[(tri != 65535).all(axis=1)]
            else:
                tri = ids[:len(ids) // 3 * 3].reshape(-1, 3)
            if len(tri) and int(tri.max()) < len(points) and np.isfinite(points).all():
                out.append(points[tri])
    return np.concatenate(out)


def placed(tri: np.ndarray, pos, q) -> np.ndarray:  # noqa: ANN001
    """The triangles where the part stands, int64 1/256 m of the building's frame."""
    x, y, z, w = (float(v) for v in q)
    n = x * x + y * y + z * z + w * w
    if not np.isfinite([n, *pos]).all() or n < 1e-10:
        raise ValueError('a part without a place')
    s = 2. / n
    rows = ((1 - s * (y * y + z * z), s * (x * y + z * w), s * (x * z - y * w)),
            (s * (x * y - z * w), 1 - s * (x * x + z * z), s * (y * z + x * w)),
            (s * (x * z + y * w), s * (y * z - x * w), 1 - s * (x * x + y * y)))
    return np.floor(_turned(tri, rows, [float(v) for v in pos]) * vr.UNIT + .5).astype(np.int64)


def structural(low: np.ndarray, high: np.ndarray) -> np.ndarray:
    """Of the parts' bounds: the building itself, not what hangs on it. A tenth of the plan, or three metres wide and three
    tenths of the height (a settlement's houses); and whatever is lower than all of those: what they stand on."""
    size = high - low
    whole = high.max(0) - low.min(0)
    area = size[:, 0] * size[:, 2]
    main = (area * 10 >= whole[0] * whole[2]) | ((size[:, (0, 2)].min(1) >= 3 * vr.UNIT) & (size[:, 1] * 10 >= 3 * whole[1]))
    return main | (low[:, 1] < np.where(main, low[:, 1], low[:, 1].max()).min() - vr.UNIT)


def _faced(tri: np.ndarray, low: np.ndarray, high: np.ndarray) -> np.ndarray:
    """One part's triangles moved SKIN towards their back: a surface on two cells' border is the inner one's. Of a triangle
    drawn from both sides one is left, facing up or away from the part's middle; none leaves the part's bounds, so what faces
    the wrong way at its top or its side does not take the row beyond."""
    order = np.lexsort((tri[..., 2], tri[..., 1], tri[..., 0]), axis=1)
    same = np.take_along_axis(tri, order[..., None], 1).reshape(-1, 9)
    a, b, c = (tri[:, k] - low for k in range(3))
    n = np.cross(b - a, c - a)                                  # whole numbers
    some = n.any(1)
    size = np.abs(n)
    flat = size[:, 1] > size[:, (0, 2)].max(1)
    out = ((a + b + c) * 2 - (high - low) * 3)
    away = np.where(flat, n[:, 1], np.sign(n[:, 0]) * out[:, 0] * size[:, 0] // 256 + np.sign(n[:, 2]) * out[:, 2] * size[:, 2] // 256)
    _, first = np.unique(np.column_stack((same, away > 0))[some], axis=0, return_index=True)
    keep = np.flatnonzero(some)[first]                          # one of each place and side, in the places' order
    twin = (same[keep][1:] == same[keep][:-1]).all(1)
    keep = keep[np.r_[~twin, True]] if len(keep) else keep      # the one that faces away sorts last
    tri, n = tri[keep], n[keep].astype(np.float64)
    length = np.sqrt(n[:, 0] * n[:, 0] + n[:, 1] * n[:, 1] + n[:, 2] * n[:, 2])
    tri = tri - np.floor(n * SKIN / length[:, None] + .5).astype(np.int64)[:, None]
    skin = np.where(high - low >= 2 * SKIN, SKIN, 0)
    return np.clip(tri, low + skin, np.maximum(high - skin, low + skin))


def _touched(tri: np.ndarray, origin: np.ndarray, cell: np.ndarray, size: tuple, parts: int) -> np.ndarray:
    """The boxes the triangles pass through, `parts` to a cell's side ([y, z, x] of so many times the grid)."""
    out = np.zeros(tuple(parts * v for v in size), np.uint8)
    tri = np.ascontiguousarray((tri - origin) * parts)          # a cell's part is a whole number then
    dims, box = np.array((parts * size[2], parts * size[0], parts * size[1]), np.int32), np.array(cell, np.int32)
    if _native().edf6_voxel_touch(tri.ctypes.data, len(tri), box.ctypes.data, dims.ctypes.data, out.ctypes.data):
        raise ValueError('too wide for whole numbers')
    return out


def _within(tri: np.ndarray, origin: np.ndarray, cell: np.ndarray, size: tuple) -> np.ndarray:
    """The triangles that may have something in the grid (its far sides are its last cells')."""
    over = origin + cell * np.array((size[2], size[0], size[1]))
    return tri[((tri.max(1) >= origin) & (tri.min(1) <= over)).all(1)]


def _halves(tri: np.ndarray, origin: np.ndarray, cell: np.ndarray, size: tuple) -> np.ndarray:
    """How many of each cell's eight halves the triangles pass through."""
    out, tri = np.empty(size, np.uint8), np.ascontiguousarray((tri - origin) * 2)
    dims, box = np.array((size[2], size[0], size[1]), np.int32), np.array(cell, np.int32)
    if _native().edf6_voxel_halves(tri.ctypes.data, len(tri), box.ctypes.data, dims.ctypes.data, out.ctypes.data):
        raise ValueError('too wide for whole numbers')
    return out


def _beside(at: np.ndarray) -> np.ndarray:
    """The cells with one of `at` at one of their six sides."""
    out = np.zeros_like(at)
    for k in range(3):
        a, b = np.moveaxis(at, k, 0), np.moveaxis(out, k, 0)
        b[1:] |= a[:-1]
        b[:-1] |= a[1:]
    return out


def _around(at: np.ndarray) -> np.ndarray:
    """The cells of `at` and the 26 round each."""
    out = at.copy()
    for k in range(3):
        a, b = np.moveaxis(out.copy(), k, 0), np.moveaxis(out, k, 0)
        b[1:] |= a[:-1]
        b[:-1] |= a[1:]
    return out


def passage(cell, extent: int) -> tuple[int, int, int]:  # noqa: ANN001
    """Into how many parts a cell is divided to look for ways (a quarter of a metre or less each, while the products fit), and
    how many parts in a row are free, at the least, where somebody 1 m wide and 1.75 m high (a player with their arms)
    comes through: the parts at both ends may have a surface in them."""
    parts = min(max(2, -(-max(cell) * 4 // vr.UNIT)), max(2, (1 << 19) // (extent + 8 * max(cell))))
    return parts, max(1, vr.UNIT * parts // max(cell[0], cell[2]) - 1), max(1, 7 * vr.UNIT * parts // (4 * cell[1]) - 1)


def _open(tris: np.ndarray, others: np.ndarray, solid: np.ndarray, origin: np.ndarray, cell: np.ndarray) -> np.ndarray:
    """Every cell's WAY, WAYSIDE, ROOM or CORNER (native/voxel_bake.cpp edf6_voxel_open)."""
    parts, wide, high = passage(tuple(int(v) for v in cell), int((cell * (solid.shape[2], solid.shape[0], solid.shape[1])).max()))
    own, rest = (np.ascontiguousarray((t - origin) * parts) for t in (tris, _within(others, origin, cell, solid.shape)))
    solid, out = np.ascontiguousarray(solid), np.zeros(solid.shape, np.uint8)
    size, box = np.array((solid.shape[2], solid.shape[0], solid.shape[1]), np.int32), np.array(cell, np.int32)
    bad = _native().edf6_voxel_open(own.ctypes.data, len(own), rest.ctypes.data, len(rest), box.ctypes.data,
                                    solid.ctypes.data, size.ctypes.data, parts, wide, high, out.ctypes.data)
    if bad == -1:
        raise MemoryError
    if bad:
        raise ValueError('too wide for whole numbers')
    return out


def built(recipe: vr.Recipe | bytes) -> tuple[bytes, bytes]:
    """A recipe's (packed or not) grid and its forms as the game makes them (src/voxel_source.h Build), encoded; empty: no building."""
    data, grids = recipe if isinstance(recipe, bytes) else vr.pack(recipe), ctypes.c_size_t()
    out = np.empty(1 << 23, np.uint8)
    while True:
        n = _native().edf6_voxel_build(data, len(data), out.ctypes.data, len(out), ctypes.byref(grids))
        if n <= len(out):
            return out[:grids.value].tobytes(), out[grids.value:n].tobytes()
        out = np.empty(n, np.uint8)


def encoded(g: vr.Grid) -> bytes:
    """voxel_recipe.encode, by the game's own."""
    cells, health, head = np.ascontiguousarray(g.cells), np.ascontiguousarray(g.health), np.array((*g.size, *g.cell, *g.origin), np.int32)
    out = np.empty(1 << 18, np.uint8)
    while True:
        n = _native().edf6_voxel_encode(cells.ctypes.data, health.ctypes.data, head.ctypes.data, g.version, g.forms_hash(), out.ctypes.data, len(out))
        if n < 0:
            raise MemoryError
        if n <= len(out):
            return out[:n].tobytes()
        out = np.empty(n, np.uint8)


def forms_of(grid: vr.Grid, own: np.ndarray, known: bool = False) -> bytes:
    """How much of each cell the model fills (src/voxel_forms.h): of the grid without them. Empty: a chunk of it would take
    longer to make than there is (voxel_core.h kMakingMost). `known`: not that itself, but what the game makes the same of in a
    third of the time (FormsKnown), out of these triangles in this order."""
    data, own = encoded(grid), np.ascontiguousarray(own, np.int64)
    out = np.empty(1 << 23, np.uint8)               # it is all done again when that is too little
    while True:
        n = _native().edf6_voxel_forms(data, len(data), own.ctypes.data, len(own), int(known), out.ctypes.data, len(out))
        if n < 0:
            raise MemoryError
        if n == 0:
            return b''
        if n <= len(out):
            return out[:n].tobytes()
        out = np.empty(n, np.uint8)


def solids(grid: vr.Grid) -> tuple[np.ndarray, np.ndarray]:
    """What the collision is made of (src/voxel_core.h Solids), int32, 1/256 m: the boxes, [n, 7], the chunk, low x y z, high
    x y z; the slabs, [n, 28], the chunk, axis, corners, depth, eight corners x y z."""
    return solids_of(vr.encode(grid), grid.forms)


def solids_of(data: bytes, forms: bytes) -> tuple[np.ndarray, np.ndarray]:
    out, boxes = np.zeros((1 << 14, 7), np.int32), ctypes.c_size_t()
    while True:
        n = _native().edf6_voxel_solids(data, len(data), forms, len(forms), out.ctypes.data, len(out), ctypes.byref(boxes))
        if n == -2:
            raise MemoryError
        if n < 0:
            raise ValueError('the forms are not the grid\'s')
        if n <= len(out):
            return out[:boxes.value], out[boxes.value:n].reshape(-1, 28)
        out = np.zeros((n, 7), np.int32)


def _hollows(cells: np.ndarray, high: int) -> np.ndarray:
    """The outside's cells of hollows nobody gets into by whole cells (src/voxel_source.h Hollows, which Sound refuses)."""
    cells, out = np.ascontiguousarray(cells), np.zeros(cells.shape, np.uint8)
    size = np.array((cells.shape[2], cells.shape[0], cells.shape[1]), np.int32)
    if _native().edf6_voxel_hollows(cells.ctypes.data, size.ctypes.data, high, out.ctypes.data):
        raise MemoryError
    return out != 0


def _levels(low: np.ndarray, high: np.ndarray, ground: int, top: int) -> list[int]:
    """The heights a floor's top lies at: where the wide parts begin, a high gap divided, none within a storey of the next."""
    whole = high.max(0) - low.min(0)
    size = high - low
    wide = size[:, 0] * size[:, 2] * 4 >= whole[0] * whole[2]
    marks = [ground]
    for y in sorted({int(v) for v in np.r_[low[wide, 1], high[wide, 1]]}):
        if y >= marks[-1] + LEAST_STOREY and y <= top:
            marks.append(y)
    if top - marks[-1] >= LEAST_STOREY:
        marks.append(top)
    out = marks[:1]
    for a, b in zip(marks, marks[1:]):
        n = max(1, -(-(b - a) // MOST_STOREY) if b - a > MOST_STOREY else 1)
        n = max(n, vr._round(b - a, STOREY)) if n > 1 else 1
        out += [a + vr._round((b - a) * k, n) for k in range(1, n + 1)]
    return out


def bake(group, models: dict[str, np.ndarray], kind: str = BUILDING, known: dict | None = None, forms: bool = True) -> Baked:  # noqa: ANN001
    """The voxels of the placement whose parts are `group`; `models`: triangles() by name (a part without: not drawn).
    `known`: what earlier ones came to, for one that is the same but for its signs, or stands elsewhere; the same for all of a
    batch, or none. The voxels do not depend on it. `forms`: with how much of each cell there is; without, the grid is as good, and whether
    its collision is too much in one place is not known yet."""
    known = {} if known is None else known
    at = [k for k, p in enumerate(group) if len(models.get(p[0], ()))]
    if not at:
        return Baked(None, why='no surface')
    tris = [placed(models[group[k][0]], group[k][1], group[k][2]) for k in at]
    low, high = (np.array([f(t.reshape(-1, 3), 0) for t in tris]) for f in (np.min, np.max))
    pick = np.flatnonzero(structural(low, high) if kind == BUILDING else np.ones(len(at), bool))
    left: list[int] = []
    crumbs = [np.zeros(len(t), bool) for t in tris]     # the triangles of each that stay the stock's

    def done(out: Baked) -> Baked:
        return with_forms(out, one.body.all, known) if forms and out.grid is not None else out

    tips = False
    while True:
        rest = [k for k in range(len(tris)) if k not in pick]
        others = np.concatenate([tris[k] for k in rest] + [tris[k][crumbs[k]] for k in pick])
        own = [tris[k][~crumbs[k]] if crumbs[k].any() else tris[k] for k in pick]
        body = _Body(own, *(np.array([f(t.reshape(-1, 3), 0) for t in own]) for f in (np.min, np.max)), kind)
        body = known.setdefault(body.key, body)
        one, out, loose = body.run(others, known, tips)
        tips = False
        out.parts, out.left = tuple(at[k] for k in pick), tuple(left)
        out.crumbs = tuple((at[k], np.flatnonzero(crumbs[k])) for k in pick if crumbs[k].any())
        if loose is None:
            # a post among the rest whose hollow our column stands in is what carries here: the building's, not the column
            carry = [k for k in rest if at[k] not in left and one.fills(low[k], high[k])] if out.grid else []
            if not carry:
                return done(out)
            pick = np.sort(np.r_[pick, carry])
            continue
        # a post under it that did not count as the building (as a sign does not) carries it, so it is: with that, again
        carry = [k for k in rest if at[k] not in left and one.carries(tris[k], low[k], high[k], loose)]
        if carry:
            pick = np.sort(np.r_[pick, carry])
            continue
        if one.few(loose):
            tips = True
            continue
        hangs = one.hanging(loose)
        if not hangs or len(hangs) == len(pick):
            more = one.crumbs(loose)
            if not more:
                return done(out)
            for k, some in more:
                crumbs[pick[k]][np.flatnonzero(~crumbs[pick[k]])[some]] = True
            gone = [i for i, k in enumerate(pick) if crumbs[k].all()]           # nothing but such: it stays whole
            left = sorted(left + [at[pick[i]] for i in gone])
            pick = np.delete(pick, gone)
            continue
        left = sorted(left + [at[pick[k]] for k in hangs])
        pick = np.delete(pick, hangs)


def forms_key(grid: vr.Grid, own: np.ndarray) -> tuple:
    """What the forms are told by: of the grid no more than what is matter and what a room (src/voxel_forms.h FormsOf)."""
    cells = grid.cells
    sort = np.where(cells & vr.MATERIAL != 0, 1, np.where(cells == vr.OUTSIDE, 0, 2)).astype(np.uint8)
    return *grid.size, *grid.cell, *grid.origin, hashlib.blake2b(np.ascontiguousarray(own)).digest(), hashlib.blake2b(sort).digest()


def with_forms(b: Baked, own: np.ndarray, known: dict) -> Baked:
    """A baked one with how much of each cell there is, or why it cannot be had; `own`: the triangles its grid stands for."""
    key = 'forms', *forms_key(b.grid, own)
    if key not in known:
        known[key] = forms_of(replace(b.grid, forms=b''), own)
    b.grid.forms = known[key]
    return b if known[key] else Baked(None, why=TOO_MUCH)


def stands_for(b: Baked, group, models: dict[str, np.ndarray]) -> tuple[np.ndarray, np.ndarray]:  # noqa: ANN001
    """The placement's triangles the grid stands for, and those that stay the stock's."""
    crumbs, mine, rest = dict(b.crumbs), [], [np.zeros((0, 3, 3), np.int64)]
    for k, p in enumerate(group):
        if len(models.get(p[0], ())):
            tri = placed(models[p[0]], p[1], p[2])
            stays = np.zeros(len(tri), bool)
            stays[crumbs.get(k, slice(None) if k not in b.parts else [])] = True
            mine.append(tri[~stays])
            rest.append(tri[stays])
    return np.concatenate(mine), np.concatenate(rest)


class _Body:
    """One choice of a placement's parts: what is told by them alone, whatever stands there besides."""

    def __init__(self, tris, low, high, kind: str) -> None:  # noqa: ANN001
        self.tris, self.low, self.high, self.kind, self.all = tris, low, high, kind, np.concatenate(tris)
        self.key = kind, tuple(len(t) for t in tris), hashlib.blake2b(np.ascontiguousarray(self.all)).digest()
        self.seed = zlib.crc32(self.all)
        self.why = None

    def _begin(self) -> str:
        """The grid's place and the solid cells; the reason if there are none."""
        low, high = self.low, self.high
        self.base = base = low.min(0)
        self.extent = extent = np.maximum(high.max(0) - base, 1)
        for side in vr._bases():
            cell = side, vr.fit_storey(STOREY, side), side
            n = [-(-int(extent[k]) // cell[k]) for k in range(3)]
            size = n[1] + 1, n[2] + 2 * vr.MARGIN, n[0] + 2 * vr.MARGIN          # y z x
            if vr.cell_count((size[2], size[0], size[1])):
                break
        else:
            return 'too big'
        c3 = np.array(cell, np.int64)
        origin = base - np.array([vr.MARGIN, 0, vr.MARGIN]) * c3 - (np.array(n) * c3 - extent) // 2 * np.array([1, 0, 1])
        self.cell, self.origin, self.size = cell, origin, size
        self.faced = [_faced(t, a, b) for t, a, b in zip(self.tris, low, high)]
        # In half cells: a wall passes through four of a cell's eight, a rail or a cornice through two. What is thinner yet
        # has its own cells where no other matter is beside them: nothing is drawn that has none.
        count = _halves(np.concatenate(self.faced), origin, c3, size)
        self.drawn = (count > 0) | (_halves(self.all, origin, c3, size) > 0)
        self.solid = count >= (3 if self.kind == BUILDING else 2)
        self.solid |= self.drawn & ~_around(self.solid)
        return '' if self.solid.any() else 'no surface'

    def run(self, others: np.ndarray, known: dict, tips: bool = False) -> tuple[_Bake | None, Baked, np.ndarray | None]:
        """The go with what else stands there (`tips`: _Bake), and what comes of it: the grid, or why there is none and, if it is that, which
        of the model's own cells nothing holds."""
        if self.why is None:
            self.why = self._begin()
        if self.why:
            return None, Baked(None, why=self.why), None
        # Whoever comes from outside finds what the model has there and nothing else; a room is what they do not get into. The
        # parts that stay the stock's stop them as well: a shop's front is one, and the shop behind it no porch.
        way = _open(self.all, others, self.solid, self.origin, np.array(self.cell, np.int64))
        key = self.key, tips, hashlib.blake2b(np.minimum(way, CORNER)).digest()
        if key not in known:
            one = _Bake(self, tips)
            known[key] = one, *one.run(way)
        one, out, loose = known[key]
        return one, replace(out, grid=out.grid and replace(out.grid)), loose


class _Bake:
    """One go at a placement: a choice of parts, and what is open; `tips`: what hangs at last may be a girder's steel."""

    def __init__(self, body: _Body, tips: bool = False) -> None:
        self.body, self.kind, self.tips = body, body.kind, tips
        self.faced, self.drawn, self.cell, self.origin, self.size = body.faced, body.drawn, body.cell, body.origin, body.size

    def run(self, way: np.ndarray) -> tuple[Baked, np.ndarray | None]:
        body, kind, cell, origin, size = self.body, self.kind, self.cell, self.origin, self.size
        solid = body.solid.copy()
        inside = (way >= CORNER) & ~solid
        # Nobody gets in there either: a hollow whose only gaps are narrower than a person, a rail's or a pipe's half cells in it.
        inside |= _hollows(np.where(solid, vr.MASONRY, np.where(inside, vr.INSIDE, vr.OUTSIDE)).astype(np.uint8), cell[1]) & (way != WAY)
        if kind != BUILDING:                                    # a pier, a girder, a tank: full
            solid |= inside
            inside = np.zeros_like(solid)
        elif not inside.any():
            return Baked(None, why='no inside: open on every side'), None
        self.solid, self.inside = solid, inside
        self.free = way == WAY                                  # nothing is put here that is not drawn here
        self.cells = cells = np.full(size, vr.OUTSIDE, np.uint8)
        # what lies (a floor, a roof, a deck) is slab, what stands is wall; a low house's roof lies on masonry, and is that too
        stands = solid.copy()
        stands[1:-1] = solid[1:-1] & (solid[:-2] | solid[2:]) if kind == BUILDING else True
        low_house = body.extent[1] <= 12 * vr.UNIT
        wall = vr.MASONRY if kind == BUILDING else vr.CONCRETE
        cells[solid] = wall if low_house else vr.SLAB
        cells[solid & stands] = wall
        ground = max(0, int(body.base[1]))
        if inside.any():
            _furnish(cells, inside, cell, origin, body.low, body.high, ground, body.seed)
        # On the ground: at the placement's own level or under it, nothing solid beneath. (A building that begins higher: its foot.)
        self.row = max(0, (ground - int(origin[1]) + cell[1] - 1) // cell[1])
        if not (cells[:self.row + 1] & vr.MATERIAL).any():
            return Baked(None, why='nothing on the ground'), None
        return self._hold()

    def _hold(self) -> tuple[Baked, np.ndarray | None]:
        """Until the game's Solve holds all of it (native/voxel_hold.cpp; rule by rule in Python: tests/voxel_hold_ref.py): what
        hangs is joined to what stands beside it, posts go under it in the rooms, walls are stiffened. The model's own cells
        stay, all of them; of the furnishing what nothing holds goes."""
        size, cell = np.array((self.size[2], self.size[0], self.size[1]), np.int32), np.array(self.cell, np.int32)
        loose, why = np.zeros(self.size, np.uint8), ctypes.create_string_buffer(64)
        some, steel, narrowed = ctypes.c_size_t(), ctypes.c_size_t(), ctypes.c_size_t()
        self.solid, self.inside = np.ascontiguousarray(self.solid), np.ascontiguousarray(self.inside)
        free, drawn = np.ascontiguousarray(self.free), np.ascontiguousarray(self.drawn)
        ok = _native().edf6_voxel_hold(self.cells.ctypes.data, self.solid.ctypes.data, self.inside.ctypes.data, free.ctypes.data, drawn.ctypes.data,
                                       size.ctypes.data, cell.ctypes.data, self.row, self.kind == BUILDING, self.tips, loose.ctypes.data,
                                       ctypes.byref(some), ctypes.byref(steel), ctypes.byref(narrowed), why)
        if ok < 0:
            raise MemoryError
        if ok:
            return Baked(self._grid(), steel=steel.value, narrowed=narrowed.value), None
        return Baked(None, why=why.value.decode()), loose != 0 if some.value else None

    def _grid(self) -> vr.Grid:
        return vr.Grid(self.cell, tuple(int(v) for v in self.origin), self.cells, np.where(self.cells & vr.MATERIAL != 0, vr.WHOLE, 0).astype(np.uint8))

    def _cells_of(self, tri: np.ndarray) -> np.ndarray:
        return _halves(tri, self.origin, np.array(self.cell, np.int64), self.size)

    def few(self, loose: np.ndarray) -> bool:
        """Whether what hangs is no more than the tips of a ruin's slabs, which its bars hold: a house's floor is no bridge."""
        return self.kind == BUILDING and not self.tips and np.count_nonzero(loose) * CRUMBS <= np.count_nonzero(self.solid)

    def carries(self, tri: np.ndarray, low: np.ndarray, high: np.ndarray, loose: np.ndarray) -> bool:
        """Whether another part stands on the building or its ground and meets what hangs, or what of the building is
        beside that within a floor's span."""
        held = (self.cells & vr.MATERIAL != 0) & ~loose
        at = loose
        for _ in range(SPAN):
            at = at | _beside(at) & held
        mine = self._cells_of(_within(_faced(tri, low, high), self.origin, np.array(self.cell), self.size)) > 0
        if not (mine & _around(at)).any():
            return False
        foot = int(np.flatnonzero(mine.any((1, 2)))[0])
        return foot < int(np.flatnonzero(loose.any((1, 2)))[-1]) and (foot <= self.row or bool((mine[foot] & (held[foot] | held[foot - 1])).any()))

    def fills(self, low: np.ndarray, high: np.ndarray) -> bool:
        """Whether a part that stands on the ground, a post by its width, has columns within it that the model does not."""
        cell = np.array(self.cell, np.int64)
        if (high - low)[[0, 2]].max() > 3 * vr.UNIT or high[1] - low[1] < 2 * vr.UNIT or (low[1] - self.origin[1]) // cell[1] > self.row:
            return False
        a, b = (low - self.origin + cell // 2) // cell, (high - self.origin + cell // 2) // cell      # whose middle is in it
        y = int(((low + high) // 2 - self.origin)[1] // cell[1])
        if min(a[0], a[2], y) < 0 or y >= self.size[0]:
            return False
        at = np.s_[y, a[2]:b[2], a[0]:b[0]]
        return bool(((self.cells[at] & vr.MATERIAL == vr.COLUMN) & ~self.solid[at]).any())

    def hanging(self, loose: np.ndarray) -> list[int]:
        """The parts that hang, all of them or nearly: each as a whole stays the stock's then, if they are few."""
        out, cells = [], 0
        for k, tri in enumerate(self.faced):
            mine = (self._cells_of(tri) > 0) & self.solid
            if 2 * np.count_nonzero(mine & loose) > np.count_nonzero(mine):
                out.append(k)
                cells += np.count_nonzero(mine)
        return out if cells * LEAVES <= np.count_nonzero(self.solid) else []

    def crumbs(self, loose: np.ndarray) -> list[tuple[int, np.ndarray]]:
        """The pieces of the parts' models that hang: a ruin is full of slabs that lie on each other and on nothing. (part,
        which triangles); none unless each is a piece by itself, joined to no other triangle, and all together are few."""
        cell, near = np.array(self.cell, np.int64), _around(loose)
        out, whole = [], np.zeros(loose.shape, bool)
        for k, tri in enumerate(self.body.tris):
            low, high = (tri.min(1) - self.origin) // cell, (tri.max(1) - self.origin) // cell
            by = np.flatnonzero([near[a[1]:b[1] + 1, a[2]:b[2] + 1, a[0]:b[0] + 1].any() for a, b in zip(low, high)])
            if not len(by):
                continue
            island, some = _islands(tri), []
            for i in np.unique(island[by]):
                mine = (_touched(tri[island == i], self.origin, cell, self.size, 1) > 0) & self.solid
                if (mine & loose).any():
                    some.append(i)
                    whole |= mine
            if some:
                out.append((k, np.flatnonzero(np.isin(island, some))))
        return out if np.count_nonzero(whole) * CRUMBS <= np.count_nonzero(self.solid) else []


def _islands(tri: np.ndarray) -> np.ndarray:
    """A number for each triangle, the same for those that hang together by their corners."""
    tri, out = np.ascontiguousarray(tri), np.empty(len(tri), np.uint32)
    if _native().edf6_voxel_islands(tri.ctypes.data, len(tri), out.ctypes.data) < 0:
        raise MemoryError
    return out


def _furnish(cells, inside, cell, origin, low, high, ground: int, seed: int) -> None:  # noqa: ANN001
    """Floors, columns, a core and partitions into the inside's cells, and through what the model has between them."""
    solid = cells & vr.MATERIAL != 0
    cells[inside] = vr.INSIDE
    levels = _levels(low, high, ground, int(high[:, 1].max()))
    rows = sorted({max(0, vr._round(y - int(origin[1]), cell[1])) for y in levels})
    storeys = max(1, len(rows) - 1)
    style = vr.HOUSE if high[:, 1].max() - ground <= 12 * vr.UNIT else vr.OFFICE
    use = vr.plan(inside.any(0), cell, style, storeys, seed)
    door = (vr.DOOR_HIGH + cell[1] - 1) // cell[1]
    column, core, gap, partition, opening = (use == u for u in (vr.U_COLUMN, vr.U_CORE, vr.U_DOOR, vr.U_PARTITION, vr.U_OPENING))
    # `within`: from the lowest to the highest room of a column of cells, the model's own floors and walls in it too
    within = np.logical_or.accumulate(inside, 0) & np.flip(np.logical_or.accumulate(np.flip(inside, 0), 0), 0) & (inside | solid)
    beside = np.zeros_like(inside)                              # a wall of a room: a floor lies in it, as in the rooms'
    beside[:, 1:] |= inside[:, :-1]
    beside[:, :-1] |= inside[:, 1:]
    beside[:, :, 1:] |= inside[:, :, :-1]
    beside[:, :, :-1] |= inside[:, :, 1:]
    flat = np.zeros_like(inside)                                # the model's floors: nothing solid over or under them
    flat[1:-1] = solid[1:-1] & ~solid[:-2] & ~solid[2:]
    cells[within & flat] = vr.SLAB
    since = 0
    for y in range(len(cells)):
        here = inside[y]
        if y in rows:
            since = 0
        if y + 1 in rows:
            near = flat[max(0, y - 1):y + 2].any(0)             # the model has its own there
            cells[y][here & ~near | solid[y] & (beside[y] | within[y])] = vr.SLAB
        elif rows[0] <= y < rows[-1]:
            cells[y][here & (partition | opening & (since >= door))] = vr.MASONRY
        cells[y][within[y] & core | here & gap & (since >= door or y + 1 in rows)] = vr.CONCRETE
        cells[y][within[y] & column] = vr.COLUMN
        since += 1
    # a room one cell high is none
    shut = np.zeros_like(inside)
    full = cells & vr.MATERIAL != 0
    shut[1:-1] = inside[1:-1] & ~full[1:-1] & full[:-2] & full[2:]
    cells[shut] = vr.SLAB
