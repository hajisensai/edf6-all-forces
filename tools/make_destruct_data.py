"""Offline terrain-destruction data, one Mods/MAP/<NAME>.DESTRUCT per map (docs/plan-2026-11-29-map-redesign.md layer D,
docs/map-redesign-re-fmbrt.md; format: docs/destruct-format.md).

Per map (stock maps from the game's archives, mod maps from what the installer left in Mods/MAP, which wins over the
archives; imported maps: Mods/MAP/<NAME>.MAPINFO.JSON beside them):
  - every FMB terrain piece the map places (def type 3 '.fmep', not far-only): its name, the leaves of its AABB tree
    (chunk index, vertex count, AABB in the piece's model space) and each placing record's world transform;
  - per piece layer (FMB trailing layer table, record int 7 = colour slice) a hardness 0-3: classified from the average
    colour of that slice of the map's colour array (<map>_color.dds in <MAP>.RAB): grey/white and bright = rock /
    concrete 3, brown/yellow = soil / sand 1, green = grass 1, else 2; data/terrain_hardness.json "MAPNAME.slice"
    overrides it. Imported maps: the MAPINFO layer's hardness for that slice;
  - the no-dig mask as oriented rectangles in xz (a polygon list: always far smaller than a 0.5 m grid over a map):
    every placed object whose category is not a destructible prop (types 2 trees, 4 poles, 5 guardrails, 6 small
    objects, 8 screens), at least MIN_HEIGHT tall and not a small object (footprint < SMALL_AREA and lower than
    SMALL_HEIGHT: cars, crates), its model's AABB (mapo part models, else the def's own mdb in the map RAB) projected
    to xz and grown by GROW metres; tilted records get a conservative square of the AABB's radius; only rectangles that
    touch the dig area are kept. The map boundary ring is the dig rectangle: the union of the pieces' world xz AABBs
    shrunk by RING metres.

The data is a pure function of the installed map files, so every member of an online room with the same install holds
the same bytes; the header's FNV-1a 64 of the payload lets the runtime compare it across members.

    python tools/make_destruct_data.py trial GAME OUTDIR [MAP ...]   read-only: build into OUTDIR, print time and size
    python tools/make_destruct_data.py install GAME | remove GAME
"""
from __future__ import annotations

import argparse
import json
import math
import os
import struct
import sys
import time
from dataclasses import dataclass, field
from typing import Callable

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'pylib'))
import ledger  # noqa: E402
from modfiles import sha256, sha256_file  # noqa: E402
from i18n import tr  # noqa: E402

OWNER = 'destruct'          # pylib/ledger.py OWNERS
DATA = sys._MEIPASS if getattr(sys, 'frozen', False) else os.path.join(HERE, '..')  # type: ignore[attr-defined]
OVERRIDES = os.path.join(DATA, 'data', 'terrain_hardness.json')

MAGIC = b'DSTR'
VERSION = 1
KIND_STOCK, KIND_MOD, KIND_IMPORTED = 0, 1, 2
HEADER = 0x60
PIECE = struct.Struct('<6I6f')                   # 0x30
INST = struct.Struct('<2I12f2I')                 # 0x40
LEAF = struct.Struct('<2I6f')                    # 0x20
BOX = struct.Struct('<6fIHH')                    # 0x20
HARD = struct.Struct('<HBB')                     # 4
SRC_AUTO, SRC_OVERRIDE, SRC_MAPINFO = 0, 1, 2
BOX_YAW, BOX_TILTED = 0, 1
PIECE_FLAG_TILTED = 1

PROPS = frozenset({2, 4, 5, 6, 8})   # mapb def categories that are destructible props: never a no-dig footprint
RING = 10.0
GROW = 1.0
MIN_HEIGHT = 1.0
SMALL_AREA = 25.0
SMALL_HEIGHT = 3.0
MAX_AREA = 1e6
NEAR = 300.0                         # records farther than this outside the dig rectangle are not resolved
LAYER_REC = 0x50
COLOR_INT = 7

say_default: Callable[[str], None] = print
Reader = Callable[[str], 'bytes | None']


# ------------------------------------------------------------------------------------------------ hardness

def classify(rgb: tuple[float, float, float]) -> int:
    """Hardness of an average colour (0..255): grey / white and bright 3, brown / yellow 1, green 1, else 2."""
    r, g, b = (max(0.0, min(255.0, c)) / 255.0 for c in rgb)
    mx, mn = max(r, g, b), min(r, g, b)
    v = mx
    s = 0.0 if mx <= 0 else (mx - mn) / mx
    if s < 0.15:
        return 3 if v > 0.55 else 2
    if mx == mn:
        h = 0.0
    elif mx == r:
        h = (60.0 * (g - b) / (mx - mn)) % 360.0
    elif mx == g:
        h = 60.0 * (b - r) / (mx - mn) + 120.0
    else:
        h = 60.0 * (r - g) / (mx - mn) + 240.0
    if 20.0 <= h < 60.0:
        return 1
    if 60.0 <= h < 170.0 and s >= 0.12:
        return 1
    return 2


def slice_colours(dds: bytes, slices: set[int]) -> dict[int, tuple[float, float, float]]:
    """Average RGB of each wanted slice of a DX10 BC1 colour array (its mip of at most 64 texels a side)."""
    import numpy as np
    import sk_map
    import texfile_accel
    w, h, mips, count, stride = sk_map._color_array_layout(dds)
    level, off = 0, 0
    while level + 1 < mips and max(w >> level, h >> level) > 64:
        off += max(1, ((w >> level) + 3) // 4) * max(1, ((h >> level) + 3) // 4) * 8
        level += 1
    lw, lh = max(1, w >> level), max(1, h >> level)
    size = max(1, (lw + 3) // 4) * max(1, (lh + 3) // 4) * 8
    out = {}
    for k in sorted(slices):
        if not 0 <= k < count:
            raise ValueError(f'colour slice {k} is outside the array ({count} slices)')
        at = 148 + k * stride + off
        px = texfile_accel.decode_dxt1(dds[at:at + size], lw, lh)
        m = np.asarray(px, dtype=np.float64).reshape(-1, 3).mean(axis=0)
        out[k] = (float(m[0]), float(m[1]), float(m[2]))
    return out


def load_overrides(path: str = OVERRIDES) -> dict[str, int]:
    with open(path, encoding='utf-8') as f:
        d = json.load(f)
    if d.get('version') != 1:
        raise ValueError(f'{path}: version must be 1')
    out = {}
    for k, v in d.get('overrides', {}).items():
        name, _, sl = k.rpartition('.')
        if not name or not sl.isdigit() or not isinstance(v, int) or not 0 <= v <= 3:
            raise ValueError(f'{path}: bad override {k!r}: {v!r}')
        out[f'{name.upper()}.{int(sl)}'] = v
    return out


# ------------------------------------------------------------------------------------------------ FMB

@dataclass
class Piece:
    name: str
    leaves: list[tuple[int, int, tuple, tuple]]    # chunk, vertex count, min xyz, max xyz (model space)
    slices: list[int]                              # colour slice per layer table record
    lo: tuple
    hi: tuple
    hard: list[tuple[int, int, int]] = field(default_factory=list)   # (slice, hardness, source)


def fmb_piece(name: str, data: bytes) -> Piece:
    """The piece's leaves (chunk index, vertex count, vertex AABB) and its layers' colour slices. Reads only the chunk
    table and the leaves' vertex arrays (pylib/fmb.py's layout; CMPL through mdb.cmpl_decompress, native when built)."""
    import numpy as np
    import fmb
    import mdb
    if data[:4] != fmb.MAGIC or struct.unpack_from('<I', data, 4)[0] != fmb.VERSION:
        raise ValueError(f'{name}: not an FMB v0x110')
    count, table_off = struct.unpack_from('<Ii', data, 8)
    offs = struct.unpack_from('<%dI' % count, data, table_off)
    leaves = []
    lo, hi = np.full(3, np.inf), np.full(3, -np.inf)
    for i, o in enumerate(offs):
        kind = struct.unpack_from('<i', data, o)[0]
        if kind == fmb.KIND_NODE:
            continue
        if kind == fmb.KIND_LEAF_CMPL:
            rel, size = struct.unpack_from('<iI', data, o + 0x1C)
            blob = mdb.cmpl_decompress(data[o + rel:o + rel + size])
            base = 0
        elif kind == fmb.KIND_LEAF_RAW:
            blob, base = data, o
        else:
            raise ValueError(f'{name}: chunk {i}: unknown kind {kind:#x}')
        nv, voff = struct.unpack_from('<Ii', blob, base + 0x20)
        if not nv:
            continue
        v = np.frombuffer(blob, '<f4', count=6 * nv, offset=base + voff).reshape(nv, 6)[:, :3].astype(np.float64)
        mn, mx = v.min(axis=0), v.max(axis=0)
        leaves.append((i, nv, tuple(float(x) for x in mn), tuple(float(x) for x in mx)))
        lo, hi = np.minimum(lo, mn), np.maximum(hi, mx)
    t = struct.unpack_from('<I', data, 0x10)[0]
    n, rec, _m, _off = struct.unpack_from('<4I', data, t)
    if rec != 16 or t + 16 + n * LAYER_REC > len(data):
        raise ValueError(f'{name}: unexpected FMB layer table head')
    slices = [struct.unpack_from('<20i', data, t + 16 + j * LAYER_REC)[COLOR_INT] for j in range(n)]
    if not leaves:
        return Piece(name, leaves, slices, (0.0,) * 3, (0.0,) * 3)
    return Piece(name, leaves, slices, tuple(float(x) for x in lo), tuple(float(x) for x in hi))


# ------------------------------------------------------------------------------------------------ geometry

def tilted(rot: tuple) -> bool:
    return abs(rot[0]) > 1e-4 or abs(rot[2]) > 1e-4


def yaw_cs(rot: tuple) -> tuple[float, float]:
    a = math.radians(rot[1])
    return math.cos(a), math.sin(a)


def world_aabb(lo: tuple, hi: tuple, pos: tuple, rot: tuple) -> tuple[tuple, tuple]:
    """World AABB of a model-space box placed by a record (yaw as terrain_check.place; tilted: the bounding sphere)."""
    if tilted(rot):
        c = [(lo[a] + hi[a]) / 2 for a in range(3)]
        r = math.dist(lo, hi) / 2 + math.hypot(*c)   # any rotation keeps the box inside this sphere about the origin
        return tuple(pos[a] - r for a in range(3)), tuple(pos[a] + r for a in range(3))
    c, s = yaw_cs(rot)
    xs, zs = [], []
    for x in (lo[0], hi[0]):
        for z in (lo[2], hi[2]):
            xs.append(c * x + s * z)
            zs.append(-s * x + c * z)
    return ((min(xs) + pos[0], lo[1] + pos[1], min(zs) + pos[2]),
            (max(xs) + pos[0], hi[1] + pos[1], max(zs) + pos[2]))


def footprint(lo: tuple, hi: tuple, pos: tuple, rot: tuple, grow: float) -> tuple:
    """(cx, cz, hx, hz, cos, sin, kind) of a model box's xz footprint, grown by `grow`. Inside test for a point:
    dx, dz = x - cx, z - cz; u = dx*cos - dz*sin; v = dx*sin + dz*cos; |u| <= hx and |v| <= hz."""
    if tilted(rot):
        (a, _, b), (c2, _, d) = world_aabb(lo, hi, pos, rot)
        return ((a + c2) / 2, (b + d) / 2, (c2 - a) / 2 + grow, (d - b) / 2 + grow, 1.0, 0.0, BOX_TILTED)
    c, s = yaw_cs(rot)
    ux, uz = (lo[0] + hi[0]) / 2, (lo[2] + hi[2]) / 2
    return (c * ux + s * uz + pos[0], -s * ux + c * uz + pos[2],
            (hi[0] - lo[0]) / 2 + grow, (hi[2] - lo[2]) / 2 + grow, c, s, BOX_YAW)


def box_hits_rect(box: tuple, rect: tuple) -> bool:
    cx, cz, hx, hz, c, s, _ = box
    ex = abs(c) * hx + abs(s) * hz
    ez = abs(s) * hx + abs(c) * hz
    return cx + ex >= rect[0] and cx - ex <= rect[2] and cz + ez >= rect[1] and cz - ez <= rect[3]


# ------------------------------------------------------------------------------------------------ models

def mdb_aabb(data: bytes) -> tuple[tuple, tuple] | None:
    """Model-space AABB of an MDB's vertices (rigid meshes moved by their object's bone bind matrix)."""
    import numpy as np
    import mdb
    md = mdb.mdb_read(data)
    world = mdb.bind_world(md)
    lo, hi = np.full(3, np.inf), np.full(3, -np.inf)
    fmts = {1: ('<f4', 4), 4: ('<f4', 3), 7: ('<f2', 4)}
    for ob in md.objects:
        for me in ob.meshes:
            e = next((x for x in me.elems if x.name.lower() == 'position' and x.channel == 0), None)
            if e is None or e.fmt not in fmts or not me.nverts:
                continue
            dt, n = fmts[e.fmt]
            raw = np.frombuffer(me.vdata, np.uint8).reshape(me.nverts, me.vsize)
            p = raw[:, e.offset:e.offset + np.dtype(dt).itemsize * n].copy().view(dt).reshape(me.nverts, n)
            p = p[:, :3].astype(np.float64)
            if not me.flags[1] and 0 <= ob.bone < len(world):
                m = np.asarray(world[ob.bone], dtype=np.float64).reshape(4, 4)
                p = p @ m[:3, :3] + m[3, :3]
            lo = np.minimum(lo, p.min(axis=0))
            hi = np.maximum(hi, p.max(axis=0))
    if not np.isfinite(lo).all():
        return None
    return tuple(float(x) for x in lo), tuple(float(x) for x in hi)


def mapo_models(mo, i: int) -> list[str]:  # noqa: ANN001
    """Model names a mapo entry gives record `i`: its part structs' main mdb (else their _hk mdb), and its +0x10 mdb."""
    import bigmap
    raw = mo.raw
    out = []
    e = mo.ent_off + i * bigmap.ENT
    rel, cnt = struct.unpack_from('<ii', raw, e + 4)   # +0x04: entry-base relative (bigmap.ENT_OFFSET_FIELDS)
    if rel and cnt > 0:
        a = e + rel
        if not 0 <= a <= len(raw) - 4 * cnt:
            raise ValueError(f'mapo entry {i}: part list outside the file')
        for j in range(cnt):
            p = a + 4 * j
            so = p + struct.unpack_from('<i', raw, p)[0]   # self-relative pointer to a 0x3C part struct
            if not 0 <= so <= len(raw) - 0x3C:
                raise ValueError(f'mapo entry {i}: part {j} outside the file')
            for fo in (0x20, 0x14):                         # struct-base relative strings in the string pool
                v = struct.unpack_from('<i', raw, so + fo)[0]
                if v and so + v >= mo.pool_off:
                    name = bigmap._wstr(raw, so + v)
                    if name.lower().endswith('.mdb'):
                        out.append(name.lower())
                        break
    n = mo.ent_str(i, 0x10)
    if n and n.lower().endswith('.mdb'):
        out.append(n.lower())
    return out


# ------------------------------------------------------------------------------------------------ one map

@dataclass
class Report:
    name: str
    kind: int
    pieces: int = 0
    instances: int = 0
    leaves: int = 0
    boxes: int = 0
    unresolved: int = 0
    too_big: int = 0
    size: int = 0
    notes: list[str] = field(default_factory=list)


def _colour_array(name: str, rab) -> bytes:  # noqa: ANN001
    cols = {f.name.lower(): f for f in rab.files if f.name.lower().endswith('_color.dds')}
    want = f'{name.lower()}_color.dds'
    if want in cols:
        return cols[want].data
    if len(cols) == 1:
        return next(iter(cols.values())).data
    raise ValueError(f'{name}.RAB: no single terrain colour array ({sorted(cols)})')


def build(name: str, read: Reader, kind: int, overrides: dict[str, int],
          mapinfo: dict | None = None) -> tuple[bytes, Report]:
    """The <NAME>.DESTRUCT bytes of map `name` (its MAP files through `read`) and what went into it."""
    import bigmap
    import mdb
    rep = Report(name, kind)
    mac_raw = read(f'{name}.MAC')
    if mac_raw is None:
        raise ValueError(f'{name}.MAC is missing')
    mac = bigmap.Marc.parse(mac_raw)
    mb = bigmap.MapB(mac.get('map.mapb'))
    mo = bigmap.MapO(mac.get('map.mapo'))
    pieces: dict[str, Piece] = {}
    insts: list[tuple[str, int, tuple, tuple]] = []
    others: list[int] = []
    for i in range(mb.rec_n):
        at = mb.rec_off + i * bigmap.REC
        if struct.unpack_from('<i', mb.raw, at + 0x44)[0]:
            continue
        k = mb.def_index(i)
        dname = mb.def_name(k).lower()
        stem, _, ext = dname.rpartition('.')
        if ext == 'fmep' and mb.def_type(k) == 3:
            if stem not in pieces:
                data = read(stem.upper() + '.FMB')
                if data is None:
                    raise ValueError(f'{stem.upper()}.FMB is missing')
                pieces[stem] = fmb_piece(stem, data)
            insts.append((stem, i, mb.pos(i), struct.unpack_from('<3f', mb.raw, at + 0x10)))
        elif ext != 'efs' and mb.def_type(k) not in PROPS:
            others.append(i)
    rab = None
    if pieces:
        rab_raw = read(f'{name}.RAB')
        if rab_raw is None:
            raise ValueError(f'{name}.RAB is missing')
        rab = mdb.rab_read(rab_raw)
    # hardness per slice
    want = {s for p in pieces.values() for s in p.slices if s >= 0}
    hard_of: dict[int, tuple[int, int]] = {}
    if want and mapinfo is not None:
        by = {int(layer['slice']): int(layer['hardness']) for layer in mapinfo.get('layers', [])}
        dflt = int(mapinfo.get('default_hardness', 2))
        hard_of = {s: (by.get(s, dflt), SRC_MAPINFO) for s in want}
    elif want:
        cols = slice_colours(_colour_array(name, rab), want)
        for s in want:
            o = overrides.get(f'{name.upper()}.{s}')
            hard_of[s] = (o, SRC_OVERRIDE) if o is not None else (classify(cols[s]), SRC_AUTO)
    for p in pieces.values():
        p.hard = [(s if s >= 0 else 0xFFFF, *(hard_of.get(s, (2, SRC_AUTO)) if s >= 0 else (2, SRC_AUTO)))
                  for s in p.slices]
    # world AABBs and the dig rectangle
    winst = []
    rect = [math.inf, math.inf, -math.inf, -math.inf]
    for stem, i, pos, rot in insts:
        p = pieces[stem]
        lo, hi = world_aabb(p.lo, p.hi, pos, rot)
        winst.append((stem, i, pos, rot, lo, hi))
        rect = [min(rect[0], lo[0]), min(rect[1], lo[2]), max(rect[2], hi[0]), max(rect[3], hi[2])]
    if winst:
        rect = [rect[0] + RING, rect[1] + RING, rect[2] - RING, rect[3] - RING]
        if rect[0] > rect[2] or rect[1] > rect[3]:
            rect = [0.0, 0.0, 0.0, 0.0]
    else:
        rect = [0.0, 0.0, 0.0, 0.0]
    # no-dig footprints
    boxes = []
    if winst and rect[2] > rect[0]:
        rab_by = {f.name.lower(): f for f in rab.files}
        cache: dict[str, tuple | None] = {}

        def aabb_of(model: str):  # noqa: ANN202
            if model not in cache:
                f = rab_by.get(model)
                try:
                    cache[model] = mdb_aabb(f.data) if f is not None else None
                except (ValueError, struct.error, AssertionError, KeyError, IndexError) as e:
                    rep.notes.append(f'{model}: {type(e).__name__}: {e}')
                    cache[model] = None
            return cache[model]
        for i in others:
            pos = mb.pos(i)
            if not (rect[0] - NEAR <= pos[0] <= rect[2] + NEAR and rect[1] - NEAR <= pos[2] <= rect[3] + NEAR):
                continue
            k = mb.def_index(i)
            rot = struct.unpack_from('<3f', mb.raw, mb.rec_off + i * bigmap.REC + 0x10)
            models = mapo_models(mo, i) or [mb.def_name(k).lower().rpartition('.')[0] + '.mdb']
            got = [b for b in (aabb_of(m) for m in models) if b is not None]
            if not got:
                rep.unresolved += 1
                continue
            lo = tuple(min(b[0][a] for b in got) for a in range(3))
            hi = tuple(max(b[1][a] for b in got) for a in range(3))
            height = hi[1] - lo[1]
            area = (hi[0] - lo[0]) * (hi[2] - lo[2])
            if height < MIN_HEIGHT or (area < SMALL_AREA and height < SMALL_HEIGHT):
                continue
            box = footprint(lo, hi, pos, rot, GROW)
            if 4 * box[2] * box[3] > MAX_AREA:
                rep.too_big += 1
                continue
            if box_hits_rect(box, rect):
                boxes.append((*box[:6], i, mb.def_type(k), box[6]))
    data = pack(kind, rect, pieces, winst, boxes)
    rep.pieces, rep.instances, rep.boxes, rep.size = len(pieces), len(winst), len(boxes), len(data)
    rep.leaves = sum(len(p.leaves) for p in pieces.values())
    return data, rep


# ------------------------------------------------------------------------------------------------ format

def fnv1a64(b: bytes) -> int:
    h = 0xCBF29CE484222325
    for x in b:
        h = ((h ^ x) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def pack(kind: int, rect: list[float], pieces: dict[str, Piece], winst: list, boxes: list) -> bytes:
    order = sorted(pieces)
    index = {s: n for n, s in enumerate(order)}
    strings = bytearray()
    prec, leaves, hard = bytearray(), bytearray(), bytearray()
    nleaf = nhard = 0
    for s in order:
        p = pieces[s]
        name_off = len(strings)
        strings += s.encode('ascii') + b'\0'
        prec += PIECE.pack(name_off, nleaf, len(p.leaves), nhard, len(p.hard), 0, *p.lo, *p.hi)
        for ci, nv, mn, mx in p.leaves:
            leaves += LEAF.pack(ci, nv, *mn, *mx)
        for sl, h, src in p.hard:
            hard += HARD.pack(sl, h, src)
        nleaf += len(p.leaves)
        nhard += len(p.hard)
    inst = bytearray()
    for stem, i, pos, rot, lo, hi in winst:
        inst += INST.pack(index[stem], i, *pos, *rot, *lo, *hi, PIECE_FLAG_TILTED if tilted(rot) else 0, 0)
    box = bytearray()
    for cx, cz, hx, hz, c, s, rec, cat, bk in boxes:
        box += BOX.pack(cx, cz, hx, hz, c, s, rec, cat, bk)
    body = bytearray()
    offs = []
    for blob in (prec, inst, leaves, box, hard, strings):
        offs.append(HEADER + len(body))
        body += blob
        body += b'\0' * (-len(body) % 4)
    counts = (len(order), len(winst), nleaf, len(boxes), nhard, len(strings))
    head = struct.pack('<4sIIIQ4f', MAGIC, VERSION, kind, 0, fnv1a64(bytes(body)), *rect)
    for n, o in zip(counts, offs):
        head += struct.pack('<2I', n, o)
    head += b'\0' * (HEADER - len(head))
    return head + bytes(body)


def unpack(data: bytes) -> dict:
    """The DESTRUCT bytes read back (for tests and the C++ reader's reference)."""
    magic, ver, kind, flags, h, *rect = struct.unpack_from('<4sIIIQ4f', data, 0)
    if magic != MAGIC or ver != VERSION:
        raise ValueError('not a DESTRUCT v1')
    secs = [struct.unpack_from('<2I', data, 0x28 + 8 * j) for j in range(6)]
    if fnv1a64(data[HEADER:]) != h:
        raise ValueError('DESTRUCT payload hash mismatch')

    def rows(j: int, st: struct.Struct) -> list[tuple]:
        n, o = secs[j]
        return [st.unpack_from(data, o + st.size * k) for k in range(n)]
    sn, so = secs[5]
    strings = data[so:so + sn]
    pieces = []
    for r in rows(0, PIECE):
        end = strings.index(b'\0', r[0])
        pieces.append({'name': strings[r[0]:end].decode('ascii'), 'first_leaf': r[1], 'leaf_count': r[2],
                       'hard_first': r[3], 'hard_count': r[4], 'min': r[6:9], 'max': r[9:12]})
    return {'kind': kind, 'flags': flags, 'hash': h, 'rect': tuple(rect), 'pieces': pieces,
            'instances': [{'piece': r[0], 'record': r[1], 'pos': r[2:5], 'rot': r[5:8], 'min': r[8:11],
                           'max': r[11:14], 'flags': r[14]} for r in rows(1, INST)],
            'leaves': [{'chunk': r[0], 'verts': r[1], 'min': r[2:5], 'max': r[5:8]} for r in rows(2, LEAF)],
            'boxes': [{'c': (r[0], r[1]), 'h': (r[2], r[3]), 'cs': (r[4], r[5]), 'record': r[6], 'category': r[7],
                       'kind': r[8]} for r in rows(3, BOX)],
            'hardness': [{'slice': r[0], 'hardness': r[1], 'source': r[2]} for r in rows(4, HARD)]}


def no_dig(d: dict, x: float, z: float) -> bool:
    """The runtime's test: outside the dig rectangle (the boundary ring) or inside a footprint."""
    r = d['rect']
    if not (r[0] <= x <= r[2] and r[1] <= z <= r[3]):
        return True
    for b in d['boxes']:
        dx, dz = x - b['c'][0], z - b['c'][1]
        c, s = b['cs']
        if abs(dx * c - dz * s) <= b['h'][0] and abs(dx * s + dz * c) <= b['h'][1]:
            return True
    return False


# ------------------------------------------------------------------------------------------------ every map

def maps_of(game: str) -> tuple[list[tuple[str, int, Reader, dict | None]], list[tuple[str, str]]]:
    """(name, kind, reader, mapinfo) of every map: the archives' MACs and Mods/MAP's (which win)."""
    import edf41_maps
    mods = os.path.join(game, 'Mods', 'MAP')
    local = {n.upper(): os.path.join(mods, n) for n in (os.listdir(mods) if os.path.isdir(mods) else [])}
    ar = edf41_maps.Archives(game)

    def read(name: str) -> bytes | None:
        p = local.get(name.upper())
        if p is not None:
            with open(p, 'rb') as f:
                return f.read()
        try:
            return ar.read(name)
        except KeyError:
            return None
    names = sorted({n[:-4] for n in (*ar.at, *local) if n.endswith('.MAC')})
    out, bad = [], []
    for n in names:
        info = None
        if f'{n}.MAPINFO.JSON' in local:
            try:
                with open(local[f'{n}.MAPINFO.JSON'], encoding='utf-8') as f:
                    info = json.load(f)
            except (OSError, ValueError) as e:
                bad.append((n, f'MAPINFO.JSON: {e}'))
                continue
        kind = KIND_IMPORTED if info is not None else KIND_MOD if f'{n}.MAC' in local else KIND_STOCK
        out.append((n, kind, read, info))
    return out, bad


def build_all(game: str, names: list[str] | None = None,
              say: Callable[[str], None] = say_default) -> tuple[dict[str, bytes], list[Report], list[tuple[str, str]]]:
    overrides = load_overrides()
    maps, skipped = maps_of(game)
    files: dict[str, bytes] = {}
    reps = []
    for n, kind, read, info in maps:
        if names and n not in names:
            continue
        try:
            data, rep = build(n, read, kind, overrides, info)
        except (ValueError, KeyError, struct.error, AssertionError, IndexError) as e:
            skipped.append((n, f'{type(e).__name__}: {e}'))
            continue
        files[f'MAP/{n}.DESTRUCT'] = data
        reps.append(rep)
    return files, reps, skipped


def install(game: str, say: Callable[[str], None] = say_default) -> tuple[list[str], list[tuple[str, str]]]:
    """Every map's DESTRUCT written as OWNER's; what OWNER wrote before and no map writes now is released. A file
    another tool wrote, or changed since we wrote it, is left as it is (skipped)."""
    led = ledger.Ledger(game)
    files, _reps, skipped = build_all(game, say=say)
    written = []
    mine = set(led.owned_by(OWNER))
    wanted = set()
    for rel, data in files.items():
        if os.path.exists(led.disk(rel)) and (any(o != OWNER for o in led.owners(rel)) or not led.owners(rel)
                                               or led.changed(rel)):
            skipped.append((rel, tr('Mods 里已有别的工具的同名文件', 'another tool\'s file is already there')))
            continue
        wanted.add(ledger.key(rel))
        if ledger.key(rel) in mine and sha256_file(led.disk(rel)) == sha256(data):
            continue
        written.append(led.put(OWNER, rel, data))
    led.release(OWNER, sorted(mine - wanted))
    return written, skipped


def remove(game: str) -> tuple[list[str], list[str]]:
    led = ledger.Ledger(game)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    t = sub.add_parser('trial')
    t.add_argument('game')
    t.add_argument('out')
    t.add_argument('maps', nargs='*')
    for c in ('install', 'remove'):
        sub.add_parser(c).add_argument('game')
    a = ap.parse_args(argv)
    if a.cmd == 'trial':
        t0 = time.perf_counter()
        files, reps, skipped = build_all(a.game, [m.upper() for m in a.maps] or None)
        dt = time.perf_counter() - t0
        os.makedirs(a.out, exist_ok=True)
        for rel, data in files.items():
            with open(os.path.join(a.out, rel.split('/')[-1]), 'wb') as f:
                f.write(data)
        for r in reps:
            print(f'{r.name:28} kind {r.kind} pieces {r.pieces:2} inst {r.instances:3} leaves {r.leaves:5} '
                  f'boxes {r.boxes:5} unresolved {r.unresolved:4} too_big {r.too_big:2} {r.size:8} B'
                  + (f'  notes {len(r.notes)}' if r.notes else ''))
        for n, why in skipped:
            print('SKIPPED', n, why)
        print(f'maps {len(reps)} skipped {len(skipped)} total {sum(r.size for r in reps)} B time {dt:.1f} s')
        return 0
    if a.cmd == 'install':
        written, skipped = install(a.game)
        for p in written:
            print('wrote', p)
        for n, why in skipped:
            print('skipped', n, why)
        return 0
    deleted, kept = remove(a.game)
    for p in deleted:
        print('deleted', p)
    for p in kept:
        print('kept', p)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
