"""All of the stock's buildings as voxels, in one file (docs/plan-2026-12-22-voxel-buildings.md §4): what the installer bakes.

    placed_in(game, archive, map)                               a stock map's buildings and their models
    write(path, bake_all(placements, models, workers), ...)     every placement's voxels, each different building worked out once
    Reader(path)                                                the file again; made(path, i): a building as the game has it

Most placements are of a few hundred models with other signs on them, so those of one body (voxel_bake._Body) go to one worker
together and share what they have in common. In the file every different grid is there once, and every model.

How much of a cell there is (src/voxel_forms.h) is not in it: all of that together would be some fifty times the grids. The game
makes it of the grid and the model's own surfaces when it takes a building up (src/voxel_stock.h); what takes most of that time, which
of it one sees from outside, is worked out here and is in the file (`known`: FormsOf's), with the hash of what has to come of it.

A building stands in it by its number in its map, the MAPB record's. The game finds the record's placement in the map's table
and works `check` out of the record and the parts it has itself: where another mod has put another building there, that one has
no voxels, whatever its number.

The file (little endian): 'VXST', u32 version, u32 lots, u32 blobs, u32 models, u32 placements, u32 modes, u32 maps, u32 rows,
u32 0, u8 digest[8] of all that is in it, however it is packed (the room's machines are to have the same: src/map_data_fingerprint.h;
another Windows may pack otherwise); then the tables
    lots        {u64 at, u32 packed, u32 plain}
    blobs       {u32 lot, u32 at, u32 bytes}
    models      {u32 blob}
    placements  {u32 grid, u32 own, u32 rest, u32 known (blobs, all four -1: none), i32 low[3], i32 high[3], i32 bottom, u32 modes, u32 parts}:
                the box of its matter and the floor of its grid, 1/256 m of the building's frame; where its parts' modes are
    modes       {u16}: a part's, as the map has it (src/building_parts.h BodyMode), padded with one to an even number
    maps        {u8 name[56] (upper case, 0 filled), u32 first, u32 count}: by name; which of the rows
    rows        {u32 record, u32 placement, u64 check}: by record in each map
and the lots. A grid is as voxel_recipe.encode writes it; a model, nine f64 a triangle (voxel_bake.triangles); `own`, what of the
placement the grid stands for: {u32 part in the placement, u32 model, f64 position[3], f64 turn[4]} each; `rest`, the other
parts, which stay the stock's: {u32 part, i32 low[3], i32 high[3]} each, the box of what is drawn (low over high: nothing is). The
signs of the entry's other list (voxel_bake.signs) are numbered after its parts and are always among those.
A lot is packed as a whole, with Windows' own LZMS (compressapi.h, in the game as well as here): a model, or some grids of one
body, which are much alike.
"""
from __future__ import annotations

import collections
import ctypes
import hashlib
import math
import multiprocessing as mp
import struct
from collections.abc import Iterable, Sequence
from ctypes import wintypes
from dataclasses import dataclass

import numpy as np

import bigmap
import edf6native
import mdb
import procpriority
import rootcpk
import voxel_bake as vb
import voxel_recipe as vr
import voxel_unfit

MAGIC, VERSION, NONE = b'VXST', 4, 0xFFFFFFFF
HEAD = 48                               # bytes before the tables
TABLES = tuple(struct.Struct('<' + f) for f in ('QII', 'III', 'I', '4I7i2I', 'H', '56sII', 'IIQ'))
ARCHIVES = ('Root.cpk', 'Chunk01.cpk', 'Chunk02.cpk')
TYPES = (1, 11)                         # MAPB definitions: buildings
LEAN_DEG = 3.                           # a building that leans further has no voxels
LOOSE = 'loose pieces that nothing would stop at'
LZMS = 5                                # COMPRESS_ALGORITHM_LZMS
BATCH = 24                              # placements of one body a worker takes at a time, so that the last ones end together
LOT = 1 << 21                           # bytes packed together at the most: one is unpacked whole to get at a building


def _packer(name: str):  # noqa: ANN202
    lib = ctypes.WinDLL('cabinet', use_last_error=True)
    make, run, close = getattr(lib, f'Create{name}or'), getattr(lib, name), getattr(lib, f'Close{name}or')
    make.argtypes = wintypes.DWORD, ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)
    run.argtypes = ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)
    close.argtypes = ctypes.c_void_p,
    for f in (make, run, close):
        f.restype = wintypes.BOOL
    return make, run, close


def _through(name: str, data: bytes, room: int) -> bytes:
    make, run, close = _packer(name)
    handle, size, out = ctypes.c_void_p(), ctypes.c_size_t(), ctypes.create_string_buffer(max(1, room))
    if not make(LZMS, None, ctypes.byref(handle)):
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        if not run(handle, data, len(data), out, room, ctypes.byref(size)):
            raise ctypes.WinError(ctypes.get_last_error())
    finally:
        close(handle)
    return out.raw[:size.value]


def pack(data: bytes) -> bytes:
    return _through('Compress', data, len(data) + (len(data) >> 4) + 1024)


def unpack(data: bytes, size: int) -> bytes:
    out = _through('Decompress', data, size)
    if len(out) != size:
        raise ValueError('a lot of another length')
    return out


# ------------------------------------------------------------------------------------------------ the maps
@dataclass
class Placed:
    """One building of a map."""
    record: int                 # which of the MAPB's
    name: str                   # its definition
    parts: tuple                # voxel_bake.parts, each by its model's name in `placed_in`'s models
    modes: tuple[int, ...]      # of the parts
    check: int                  # of the record, the parts and the signs as the map has them
    upright: bool
    signs: tuple = ()           # the boxes of its voxel_bake.signs


def _fold(h: int, data: bytes) -> int:
    for (word,) in struct.iter_unpack('<I', data):      # FNV-1a, a word at a time (src/voxel_stock.cpp Fold)
        h = (h ^ word) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return h


def parts_check(parts: Sequence, signs: Sequence = ()) -> int:
    """The parts' share of `check`: how many, and of each its place, its turn and its model's name (low case, UTF-16, a zero
    after it and as many as make whole words). The signs the same after them, if there are any."""
    h = 0xCBF29CE484222325
    for some in (parts, signs) if signs else (parts,):
        h = _fold(h, struct.pack('<I', len(some)))
        for name, pos, turn in some:
            wide = (name + '\0').encode('utf-16-le')
            h = _fold(h, struct.pack('<7f', *pos, *turn) + wide + bytes(-len(wide) % 4))
    return h


def modes_of(mo: bigmap.MapO, index: int, count: int) -> tuple[int, ...]:
    entry = mo.ent_off + index * bigmap.ENT
    at = entry + struct.unpack_from('<i', mo.raw, entry + 4)[0]
    return tuple(struct.unpack_from('<H', mo.raw, ref + struct.unpack_from('<i', mo.raw, ref)[0])[0] for ref in range(at, at + 4 * count, 4))


def stock_maps(game: str) -> list[tuple[str, str]]:
    return [(archive, n[:-4]) for archive in ARCHIVES for n in rootcpk.Game(game, archive).names('MAP') if n.upper().endswith('.MAC')]


def upright(turn: tuple[float, float, float]) -> bool:
    """Whether a record's turn (degrees x, y, z, as 0x1169B0 makes a matrix of them) leaves the building standing, whichever way it says
    so: half a turn about x and about z is one about y. What holds is worked out along the building's own height."""
    x, y, z = map(math.radians, turn)
    return math.sin(z) * math.sin(y) * math.sin(x) + math.cos(z) * math.cos(x) >= math.cos(math.radians(LEAN_DEG))


def placed_in(game: str, archive: str, stem: str) -> tuple[list[Placed], dict[str, np.ndarray]]:
    """The buildings of a map of the game's own, and the triangles of their models by name; the same name in another map may be
    another model, so what it is made of is in it. Of the signs only where they are."""
    g = rootcpk.Game(game, archive)
    m = bigmap.Marc.parse(g.read('MAP', stem + '.MAC'))
    mb, mo = bigmap.MapB(m.get('map.mapb')), bigmap.MapO(m.get('map.mapo'))
    at = [(mb.def_name(mb.def_index(i)).lower(), i) for i in range(mb.rec_n) if mb.def_type(mb.def_index(i)) in TYPES]
    some = [(i, name, vb.parts(mo, i), vb.signs(mo, i)) for name, i in at if name.endswith('.mosb')]
    some = [(i, name, parts, signs) if signs is not None else (i, name, (), ()) for i, name, parts, signs in some]
    if not some:
        return [], {}
    files = {f.name.lower(): f for f in mdb.rab_read(g.read('MAP', stem + '.RAB')).files}
    models, names = {}, {}
    for n in sorted({p[0] for _, _, parts, _ in some for p in parts}):
        if n in files:
            tri = vb.triangles(mdb.mdb_read(files[n].data))
            names[n] = f'{n}#{hashlib.sha1(tri.tobytes()).hexdigest()[:12]}'
            models[names[n]] = tri
    shapes = {n: vb.triangles(mdb.mdb_read(files[n].data)) if n in files else () for n in {p[0] for *_, signs in some for p in signs}}
    boxes: dict = {}
    checks: dict = {}
    out = []
    for i, name, parts, signs in some:
        if (parts, signs) not in checks:
            checks[parts, signs] = parts_check(parts, signs)
        out.append(Placed(i, name, tuple((names.get(p[0], p[0]), *p[1:]) for p in parts), modes_of(mo, i, len(parts)),
                          _fold(checks[parts, signs], mb.record(i)[4:28]), upright(struct.unpack_from('<3f', mb.record(i), 0x10)),
                          tuple(_bounds(p, shapes[p[0]], boxes) for p in signs)))
    return out, models


# ------------------------------------------------------------------------------------------------ the baking
@dataclass
class Made:
    """What came of one placement."""
    index: int                  # in the order they were given
    baked: vb.Baked             # without its grid
    grid: bytes = b''           # the digests of its blobs
    own: bytes = b''
    rest: bytes = b''
    known: bytes = b''
    box: tuple[int, ...] = (0,) * 7


def bodies(placements, models: dict[str, np.ndarray]) -> list[list[int]]:  # noqa: ANN001
    """The placements by what they would be without their signs, the biggest first; `placements`: as bake_all's."""
    bounds: dict = {}
    by = collections.defaultdict(list)
    for i, (name, group, *_) in enumerate(placements):
        drawn = [p for p in group if len(models.get(p[0], ()))]
        for p in drawn:
            if p not in bounds:
                at = vb.placed(models[p[0]], p[1], p[2]).reshape(-1, 3)
                bounds[p] = at.min(0), at.max(0)
        kind = vb.kind_of(name)
        if drawn and kind == vb.BUILDING:
            pick = vb.structural(*(np.array([bounds[p][k] for p in drawn]) for k in (0, 1)))
            drawn = [p for p, some in zip(drawn, pick) if some]
        by[kind, tuple(drawn)].append(i)

    def work(key) -> int:  # noqa: ANN001
        return sum(len(models[p[0]]) for p in key[1])
    return [by[key] for key in sorted(by, key=lambda k: (-work(k), by[k][0]))]


_MODELS: dict[str, np.ndarray] = {}
_NUMBERS: dict[str, int] = {}


def _worker(models: dict[str, np.ndarray]) -> None:
    procpriority.below_normal()
    _begin(models)


def _begin(models: dict[str, np.ndarray]) -> None:
    _MODELS.clear()
    _MODELS.update(models)
    _NUMBERS.clear()
    _NUMBERS.update((name, i) for i, name in enumerate(numbered(models)))


def numbered(models: dict[str, np.ndarray]) -> list[str]:
    """The models' names as the file numbers them."""
    return sorted(name for name, tri in models.items() if len(tri))


def _own(b: vb.Baked, group) -> bytes:  # noqa: ANN001
    return b''.join(struct.pack('<2I7d', k, _NUMBERS[group[k][0]], *group[k][1], *group[k][2]) for k in b.parts)


def _known(b: vb.Baked, group, known: dict) -> bytes:  # noqa: ANN001
    """What the game makes its forms again of (voxel_bake.forms_of); empty: there are none."""
    own = np.concatenate([vb.placed(_MODELS[group[k][0]], *group[k][1:]) for k in b.parts])          # as src/voxel_stock.cpp Made has them
    key = 'known', *vb.forms_key(b.grid, own)
    if key not in known:
        known[key] = vb.forms_of(b.grid, own, known=True)
    return known[key]


def _bounds(part, tri, known: dict) -> tuple[int, ...]:  # noqa: ANN001
    """The box of what is drawn of a part, 1/256 m of the building's frame."""
    if part not in known:
        at = vb.placed(tri, part[1], part[2]).reshape(-1, 3) if len(tri) else None
        known[part] = tuple(int(v) for v in (*at.min(0), *at.max(0))) if at is not None else (0, 0, 0, -1, -1, -1)
    return known[part]


def _rest(b: vb.Baked, group, signs, bounds: dict) -> bytes:  # noqa: ANN001
    out = [(k, _bounds(group[k], _MODELS.get(group[k][0], ()), bounds)) for k in sorted({*range(len(group))} - {*b.parts})]
    return b''.join(struct.pack('<I6i', k, *box) for k, box in (*out, *enumerate(signs, len(group))))


def _box(grid: vr.Grid) -> tuple[int, ...]:
    """Lowest and highest corner of what is solid, and the grid's own floor."""
    solid = grid.cells & 15 != 0
    ends = [np.flatnonzero(solid.any(tuple(a for a in range(3) if a != axis))) for axis in (2, 0, 1)]        # cells[y, z, x]
    low = [int(grid.origin[k]) + int(e[0]) * int(grid.cell[k]) for k, e in enumerate(ends)]
    high = [int(grid.origin[k]) + (int(e[-1]) + 1) * int(grid.cell[k]) for k, e in enumerate(ends)]
    return (*low, *high, int(grid.origin[1]))


def _digest(data: bytes) -> bytes:
    return hashlib.blake2b(data, digest_size=16).digest()


def _model(name: str) -> tuple[bytes, bytes, int]:
    data = _MODELS[name].astype('<f8').tobytes()
    return _digest(data), pack(data), len(data)


def _lot(job) -> tuple[list[Made], list[tuple[bytes, int]], list[tuple[bytes, int]]]:  # noqa: ANN001
    """The placements of one body: what came of each, the blobs, (digest, length), and the lots they are in, packed."""
    known: dict = {}
    bounds: dict = {}
    made, blobs = [], collections.OrderedDict()
    for index, name, group, *signs in job:
        b = vb.bake(group, _MODELS, vb.kind_of(name), known, forms=False)
        grid = vb.encoded(b.grid) if b.grid is not None else b''
        if why := voxel_unfit.UNFIT.get(_digest(grid).hex()):
            b = vb.Baked(None, why=why)
        if b.crumbs:                    # the grid would draw them, and nothing would stop there
            b = vb.Baked(None, why=LOOSE)
        how = _known(b, group, known) if b.grid is not None else b''
        if b.grid is not None and not how:
            b = vb.Baked(None, why=vb.TOO_MUCH)
        out = Made(index, b)
        if b.grid is not None:
            for what, data in (('grid', grid), ('own', _own(b, group)), ('rest', _rest(b, group, signs[0] if signs else (), bounds)), ('known', how)):
                digest = _digest(data)
                blobs.setdefault(digest, data)
                setattr(out, what, digest)
            out.box = _box(b.grid)
            b.grid = None
        made.append(out)
    lots, last = [], b''
    for data in blobs.values():
        if last and len(last) + len(data) > LOT:
            lots.append((pack(last), len(last)))
            last = b''
        last += data
    if last:
        lots.append((pack(last), len(last)))
    return made, [(k, len(v)) for k, v in blobs.items()], lots


def bake_all(placements, models: dict[str, np.ndarray], workers: int):  # noqa: ANN001, ANN201
    """What write() takes, the same however many workers there are: what _model gives for every model, then what _lot does, a
    batch at a time. `placements`: a list of (definition, parts) or (definition, parts, signs); a part: (model, position, turn);
    a sign: its box, low and high."""
    jobs = [[(i, *placements[i]) for i in some[k:k + BATCH]] for some in bodies(placements, models) for k in range(0, len(some), BATCH)]
    if workers < 2:
        _begin(models)
        yield map(_model, numbered(models))
        yield from map(_lot, jobs)
        return
    with mp.get_context('spawn').Pool(workers, _worker, (models,)) as pool:
        some = pool.imap(_lot, jobs, 1)                         # the long ones first: the models fill the gaps
        yield pool.imap(_model, numbered(models), 4)
        yield from some


# ------------------------------------------------------------------------------------------------ the file
def write(path: str, batches, modes: Sequence[Sequence[int]], maps: dict[str, Iterable[tuple[int, int, int]]]) -> list[vb.Baked]:  # noqa: ANN001
    """What bake_all gives, as a file; every placement's Baked, without its grid. `modes`: for each placement, its parts';
    `maps`: of each its buildings, (record, placement, check)."""
    count = len(modes)
    lots, blobs, number, bodies_, shapes = [], [], {}, [], []
    batches = iter(batches)
    for digest, data, plain in next(batches):
        if digest not in number:
            number[digest] = len(blobs)
            blobs.append((len(lots), 0, plain))
            lots.append((len(data), plain))
            bodies_.append(data)
        shapes.append(number[digest])
    placed: list = [None] * count
    baked: list = [None] * count
    for made, some, packed in batches:
        at, lot = 0, 0
        for digest, size in some:
            if at and at + size > LOT:
                lot, at = lot + 1, 0
            if digest not in number:
                number[digest] = len(blobs)
                blobs.append((len(lots) + lot, at, size))
            at += size
        for data, plain in packed:
            lots.append((len(data), plain))
            bodies_.append(data)
        for m in made:
            baked[m.index] = m.baked
            placed[m.index] = tuple(number[d] if d else NONE for d in (m.grid, m.own, m.rest, m.known)) + m.box
    said, known = [], {}                                        # the modes, each different run of them once
    for k, some in enumerate(modes):
        some = tuple(some)
        if some not in known:
            known[some] = len(said)
            said += some
        placed[k] += known[some], len(some)
    said += [0] * (len(said) % 2)
    names, rows = [], []
    for name in sorted(maps):
        some = sorted(maps[name])
        names.append((name.upper().encode('ascii').ljust(56, b'\0'), len(rows), len(some)))
        rows += some
    digest = hashlib.blake2b(digest_size=8)
    for blob, (_, _, size) in zip(number, blobs):               # in the order they were numbered
        digest.update(blob + struct.pack('<I', size))
    for some in (shapes, *placed, said, *names, *rows):
        digest.update(repr(tuple(some)).encode())
    tables = [lots, blobs, [(v,) for v in shapes], placed, [(v,) for v in said], names, rows]
    head = HEAD + sum(len(t) * row.size for t, row in zip(tables, TABLES))
    tables[0] = []
    for size, plain in lots:
        tables[0].append((head, size, plain))
        head += size
    data = [row.pack(*v) for t, row in zip(tables, TABLES) for v in t] + bodies_
    with open(path, 'wb') as f:
        f.write(MAGIC + struct.pack('<9I', VERSION, *map(len, tables), 0) + digest.digest())
        f.writelines(data)
    return baked


class Reader:
    def __init__(self, path: str) -> None:
        with open(path, 'rb') as f:
            self.data = f.read()
        if self.data[:4] != MAGIC:
            raise ValueError('no VXST file')
        if len(self.data) < HEAD:
            raise ValueError('too short')
        version, *counts, _ = struct.unpack_from('<9I', self.data, 4)
        if version != VERSION:
            raise ValueError(f'VXST {version}')
        at, tables = HEAD, []
        for n, row in zip(counts, TABLES):
            tables.append(list(row.iter_unpack(self.data[at:at + n * row.size])))
            at += n * row.size
        self.lots, self.blobs, self.models, self.placements, self.modes, maps, rows = tables
        self.maps = {name.rstrip(b'\0').decode(): rows[first:first + n] for name, first, n in maps}

    def blob(self, i: int) -> bytes:
        lot, at, size = self.blobs[i]
        start, packed, plain = self.lots[lot]
        return unpack(self.data[start:start + packed], plain)[at:at + size]

    def grid(self, placement: int) -> bytes:
        """The encoded grid; empty: it has none and falls as the stock's do."""
        i = self.placements[placement][0]
        return b'' if i == NONE else self.blob(i)


def made(path: str, placement: int) -> tuple[bytes, bytes, str]:
    """A building as the game makes it of the file (src/voxel_stock.h Make): its grid and its forms, encoded; or neither, and why."""
    out, grids, why = np.empty(1 << 23, np.uint8), ctypes.c_size_t(), ctypes.create_string_buffer(64)
    while True:
        n = edf6native.lib().edf6_voxel_stock(path, placement, out.ctypes.data, len(out), ctypes.byref(grids), why)
        if n < 0:
            raise MemoryError
        if n <= len(out):
            return out[:grids.value if n else 0].tobytes(), out[grids.value:n].tobytes() if n else b'', why.value.decode()
        out = np.empty(n, np.uint8)


def check_package() -> None:
    """A made-up house through all of it, without the game (tools/installer.py check_package)."""
    import os
    import tempfile
    box = [[[x, y, z] for x, y, z in f] for f in _house(12., 10.5, 12.)]
    parts = tuple(('h', (0., y, 0.), (0., 0., 0., 1.)) for y in (0., 3.5, 7.))
    models = {'h': np.array(box, np.float64)}
    with tempfile.TemporaryDirectory() as at:
        path = os.path.join(at, 'x.vxst')
        baked = write(path, bake_all([('h.mosb', parts)], models, 1), [(2,) * 3], {'M': [(0, 0, 1)]})
        grid, _, why = made(path, 0)
    if not grid:
        raise RuntimeError(f'voxel buildings cannot be baked: {baked[0].why or why}')


def _house(x: float, y: float, z: float) -> list:
    c = [(a * x / 2, b * y / 3, d * z / 2) for a in (-1, 1) for b in (0, 1) for d in (-1, 1)]
    quads = (0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)
    return [[c[q[i]] for i in t] for q in quads for t in ((0, 1, 2), (0, 2, 3))]
