"""Offline terrain-destruction data, one Mods/MAP/<NAME>.DESTRUCT per map (docs/plans/plan-2026-11-29-map-redesign.md layer D,
docs/re/map-redesign-re-fmbrt.md; format: docs/notes/destruct-format.md).

Per map (stock maps from the game's archives, mod maps from what the installer left in Mods/MAP, which wins over the
archives; imported maps: Mods/MAP/<NAME>.MAPINFO.JSON beside them):
  - every FMB terrain piece the map places (def type 3 '.fmep', not far-only): its name, the leaves of its AABB tree
    (chunk index, vertex count, AABB in the piece's model space) and each placing record's world transform;
  - per piece layer (FMB trailing layer table, record int 7 = colour slice) a hardness 0-3: classified from the average
    colour of that slice of the map's colour array (<map>_color.dds in <MAP>.RAB): grey/white and bright = rock /
    concrete 3, brown/yellow = soil / sand 1, green = grass 1, else 2; data/terrain_hardness.json "MAPNAME.slice"
    overrides it. Imported maps: the MAPINFO layer's hardness for that slice;
  - the hard footprints as oriented rectangles in xz (a polygon list: always far smaller than a 0.5 m grid over a map):
    the ground under them digs as hardness 3 (the hardest: a building's base can be blown open, slowly). Every placed
    object whose category is not a destructible prop (types 2 trees, 4 poles, 5 guardrails, 6 small
    objects, 8 screens), at least MIN_HEIGHT tall and not a small object (footprint < SMALL_AREA and lower than
    SMALL_HEIGHT: cars, crates), its model's AABB (mapo part models, else the def's own mdb in the map RAB) projected
    to xz and grown by GROW metres; tilted records get a conservative square of the AABB's radius; only rectangles that
    touch the dig area are kept. The only no-dig area is the map boundary ring: outside the dig rectangle, the union of
    the pieces' world xz AABBs shrunk by RING metres;
  - a city map's ground is mdx model blocks (mapb def type 3 '.mdx', not far-only, XZ area >= AREA_MIN, with a collision
    body of that name in the MAD): written as pieces of kind PIECE_MDX whose leaves are the model's meshes (MESH rows:
    object / mesh index, vertex and index counts, topology, local bounds, local -> model matrix); one material hardness per mesh;
  - per terrain piece, the ground gap of every instance of its ground compound shapes (the collision mesh parts a
    crater hands over to the underlay height field, src/terrain_destruct.cpp DisableGroundOver): the most any vertex
    or triangle centre of the instance lies above the underlay field under it (the lower of the field's two folds of
    the quad there), in metres; +inf when part of it is off the field; and its XZ box in the piece's model space (the
    grid cells of a crater it overlaps). Turning an instance off hands its whole area to the field, so the runtime only
    does that for instances that lie within GAP_MOST of it (a hump, a rock; not a cliff or a bridge deck), and only
    those whose box overlaps the cells dug. Only an underlaid MAD
    (pylib/map_underlay.py, ini MapUnderlay at install time) has a field: without one there are no gaps (and nothing is
    dug at run time: the runtime needs the field).

The data is a pure function of the installed map files, so every member of an online room with the same install holds
the same bytes; the header's FNV-1a 64 of the whole file (every byte but the hash's own 8) lets the runtime compare it
across members.

    python tools/make_destruct_data.py trial GAME OUTDIR [MAP ...]   read-only: build into OUTDIR, print time and size
    python tools/make_destruct_data.py install GAME | remove GAME
"""
from __future__ import annotations

import argparse
import json
import math
import os
import re
import struct
import sys
import time
from dataclasses import dataclass, field
from typing import Callable

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import ledger  # noqa: E402
import map_pack_index  # noqa: E402
from modfiles import sha256  # noqa: E402
from i18n import tr  # noqa: E402

OWNER = 'destruct'          # pylib/ledger.py OWNERS
DATA = sys._MEIPASS if getattr(sys, 'frozen', False) else os.path.join(HERE, '..')  # type: ignore[attr-defined]
OVERRIDES = os.path.join(DATA, 'data', 'terrain_hardness.json')

MAGIC = b'DSTR'
VERSION = 13                # each MDX mesh carries its own surface hardness
KIND_STOCK, KIND_MOD, KIND_IMPORTED = 0, 1, 2
HEADER = 0x80
SECTIONS = 11               # pieces, instances, leaves, boxes, hardness, strings, gaps, meshes, covers, props, prop keys:
                            # (count, offset)
HASH_AT = 0x10              # u64: FNV-1a 64 of [0, 0x10) + [0x18, end)
PIECE = struct.Struct('<6I6f2I4f2I')             # 0x50: ..., kind, flags, field x0 z0 sx sz, res_x res_z (0: none)
MESH = struct.Struct('<6I6f12f')                 # 0x60
INST = struct.Struct('<2I12f2I')                 # 0x40
LEAF = struct.Struct('<2I6f')                    # 0x20
BOX = struct.Struct('<6fIHH')                    # 0x20
HARD = struct.Struct('<HBB')                     # 4
PROP = struct.Struct('<4I3f3I')                  # 0x28: instance, kind, record, ordinal, anchor xyz, first key, keys, flags
NO_GAPS = 0xFFFFFFFF                             # Piece +0x14: no ground gap list
NO_COVER = 0xFFFFFFFF                            # Instance +0x3C: nothing lies over the placement's ground (pylib/dig_cover)
GAP_MOST = 2.0                                   # m: the runtime's limit (src/terrain_destruct_logic.h kGapMost, map_underlay.GAP_MOST)
EMPTY_BOX = (math.inf, math.inf, -math.inf, -math.inf)   # an empty instance's XZ box (min x, min z, max x, max z)
SRC_AUTO, SRC_OVERRIDE, SRC_MAPINFO, SRC_MODEL = 0, 1, 2, 3   # SRC_MODEL: derived from the MDB material
PIECE_FMB, PIECE_MDX = 0, 1                      # Piece kind: an FMB ground tile, an mdx model block
MDX_HARDNESS = 2                                 # unclassified model mesh
TOPO_LIST, TOPO_STRIP = 4, 5                      # Mesh topology (D3D primitive topology: list 4, strip 5)
MAX_MESH_VERTS = 65535                           # u16 indices
POS_FORMATS = {4: ('<f4', 3), 7: ('<f2', 4)}     # position element formats a dug mesh may have: float3, half4
BOX_YAW, BOX_TILTED = 0, 1
PIECE_FLAG_TILTED = 1

PROPS = frozenset({2, 4, 5, 6, 8})   # mapb def categories that are destructible props: never a hard footprint (pylib/map_underlay.PROP_TYPES)
RING = 10.0
GROW = 1.0
MIN_HEIGHT = 1.0
SMALL_AREA = 25.0
SMALL_HEIGHT = 3.0
MAX_AREA = 1e6
AREA_MIN = 2000.0                    # m^2: a model block of a city map this big gets dug (pylib/map_underlay.AREA_MIN)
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
class MeshInfo:
    """One rigid mesh of an mdx model block (a MESH row)."""
    object: int           # MDB object index
    mesh: int             # mesh index inside that object
    verts: int
    indices: int          # u16 index count
    stride: int           # vertex size
    topology: int         # 4 triangle list, 5 triangle strip (mesh flags[0] != 0)
    lo: tuple             # position bounds, mesh-local (half4 decoded exactly)
    hi: tuple
    m: tuple              # 12 floats: model = lx*m[0:3] + ly*m[3:6] + lz*m[6:9] + m[9:12] (the object's bone bind matrix)


@dataclass
class Piece:
    name: str
    leaves: list[tuple[int, int, tuple, tuple]]    # chunk, vertex count, min xyz, max xyz (model space)
    slices: list[int]                              # colour slice per layer table record
    lo: tuple
    hi: tuple
    hard: list[tuple[int, int, int]] = field(default_factory=list)   # (slice, hardness, source)
    gaps: list['GapList'] = field(default_factory=list)              # per ground compound instance count (ascending)
    kind: int = PIECE_FMB
    meshes: list['MeshInfo'] = field(default_factory=list)           # kind PIECE_MDX: the rigid meshes (instead of leaves)
    field: tuple | None = None    # its model's underlay field (ground_fields): x0, z0, sx, sz, res_x, res_z; none: not dug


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


def mdx_meshes(md) -> tuple[list[MeshInfo], dict[str, int], tuple | None]:  # noqa: ANN001
    """The meshes of an mdx model block's MDB (mdb.Mdb) a dug mesh may be (position float3 / half4, <= 65535 vertices),
    how many were left out and why (position format / too many vertices / empty), and the (lo, hi) model-space AABB of
    every kept vertex (None when none is kept). A mesh's flags[1] (skin) is not a reason: every stock ground block's
    meshes carry it (one rigid bone, blend indices into it), and the object's bone bind matrix is their model space."""
    import numpy as np
    import mdb
    world = mdb.bind_world(md)
    out: list[MeshInfo] = []
    left: dict[str, int] = {}
    lo, hi = np.full(3, np.inf), np.full(3, -np.inf)
    for oi, ob in enumerate(md.objects):
        for mi, me in enumerate(ob.meshes):
            e = next((x for x in me.elems if x.name.lower() == 'position' and x.channel == 0), None)
            if e is None or e.fmt not in POS_FORMATS:
                key = f'position format {e.fmt if e is not None else "none"}'
                left[key] = left.get(key, 0) + 1
                continue
            if not me.nverts:
                left['empty'] = left.get('empty', 0) + 1
                continue
            if me.nverts > MAX_MESH_VERTS:
                left['too many vertices'] = left.get('too many vertices', 0) + 1
                continue
            dt, n = POS_FORMATS[e.fmt]
            raw = np.frombuffer(me.vdata, np.uint8).reshape(me.nverts, me.vsize)
            p = raw[:, e.offset:e.offset + np.dtype(dt).itemsize * n].copy().view(dt).reshape(me.nverts, n)
            p = p[:, :3].astype(np.float64)
            if 0 <= ob.bone < len(world):
                m = [float(x) for x in world[ob.bone]]
                mat = tuple(m[k] for k in (0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14))
            else:
                mat = (1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0)
            out.append(MeshInfo(oi, mi, me.nverts, len(me.indices) // 2, me.vsize,
                                TOPO_STRIP if me.flags[0] else TOPO_LIST,
                                tuple(float(np.float32(x)) for x in p.min(axis=0)),
                                tuple(float(np.float32(x)) for x in p.max(axis=0)), mat))
            mm = np.asarray(mat, dtype=np.float64).reshape(4, 3)
            q = p @ mm[:3] + mm[3]
            lo, hi = np.minimum(lo, q.min(axis=0)), np.maximum(hi, q.max(axis=0))
    return out, left, ((tuple(float(x) for x in lo), tuple(float(x) for x in hi)) if out else None)


def mdx_hardness(md, mesh: MeshInfo) -> int:  # noqa: ANN001
    """Classify the actual surface, including a road marked only by its texture (NW_SINSUIKOUEN).
    A single city model contains asphalt, markings, grass and soil. Names of unrelated objects, shaders
    and the map itself must not turn a whole park into pavement."""
    index = md.objects[mesh.object].meshes[mesh.mesh].material
    if not 0 <= index < len(md.materials):
        return MDX_HARDNESS
    mat = md.materials[index]
    names = [md.names[mat.name]] if 0 <= mat.name < len(md.names) else []
    names.extend(md.textures[t.texture].filename for t in mat.textures if 0 <= t.texture < len(md.textures))
    label = ' '.join(names).lower()
    if re.search(r'asphalt|asfalt|syadou|shadou|hodou|pavement|concrete|sidewalk|kouentile|roadway|車道|歩道|舗装', label):
        return 3
    if re.search(r'grass|tuti|tsuchi|soil|dirt|sand|芝生|土砂', label):
        return 1
    return MDX_HARDNESS


def mdx_piece(name: str, data: bytes) -> tuple[Piece | None, dict[str, int]]:
    """The MDX meshes and their hardness rows share the same order, including after rejected meshes."""
    import mdb
    md = mdb.mdb_read(data)
    meshes, left, box = mdx_meshes(md)
    if box is None:
        return None, left
    hard = [(0xFFFF, mdx_hardness(md, mesh), SRC_MODEL) for mesh in meshes]
    return Piece(name, [], [], box[0], box[1], hard, kind=PIECE_MDX, meshes=meshes), left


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
    """Model-space AABB of an MDB's vertices (rigid meshes moved by their object's bone bind matrix); one per distinct
    model content in this process (pylib/mdb_bounds.py)."""
    import mdb_bounds
    return mdb_bounds.aabb(data)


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


def plant_roots(fmb: bytes, mo, record: int, pos: tuple, rot: tuple):  # noqa: ANN001, ANN201
    """World anchors of kind-1 models from the same occupied cells, jitters and mapo heights that GrowObjects reads.
    Grass cards consume a height too; they use a separate renderer. Mapo heights are already in world coordinates."""
    import bigmap
    import fmex
    import map_underlay
    import numpy as np
    ent = mo.ent_off + record * bigmap.ENT
    off = struct.unpack_from('<i', mo.raw, ent)[0]
    if not off:
        return
    pair = ent + off
    count, rel = struct.unpack_from('<Ii', mo.raw, pair)
    if not count:
        return
    h = np.frombuffer(mo.raw, '<f4', count=count, offset=pair+rel)
    groups = fmex.read_table2(fmb)
    if sum(np.count_nonzero(g.kind != 255) for g in groups) != count:
        return   # a placement without matching plant heights has no verified model anchors
    jit_at = struct.unpack_from('<I', fmb, 0x18)[0]
    jit = np.frombuffer(fmb, '<f4', count=4*fmex.JITTERS, offset=jit_at).reshape(-1, 4)
    r = map_underlay._rotation(rot)
    start = 0
    for g in groups:
        row, col = np.nonzero(g.kind != 255)
        y = h[start:start + len(row)]
        start += len(row)
        model = np.isin(g.kind[row, col], [i for i, t in enumerate(g.types) if t.kind == 1])
        if not model.any():
            continue
        row, col = row[model], col[model]
        jitter = jit[g.jitter[row, col]]
        x = (col + jitter[:, 1]) * g.cell + g.origin[0]
        z = (row + jitter[:, 2]) * g.cell + g.origin[1]
        yield np.column_stack((r[0, 0]*x + r[0, 2]*z + pos[0], y[model], r[2, 0]*x + r[2, 2]*z + pos[2]))


def rock_edges(blob: bytes):  # noqa: ANN201
    """Unique edges of a placed decorative rock model, including its disconnected stones."""
    import numpy as np
    import mdb
    model = mdb.mdb_read(blob)
    world = mdb.bind_world(model)
    for obj in model.objects:
        for mesh in obj.meshes:
            e = next((e for e in mesh.elems if e.name.lower() == 'position' and e.channel == 0), None)
            if not e or e.fmt not in (1, 4, 7) or not mesh.nverts:
                continue
            p = np.array(mdb.read_elem(mesh, e.name), dtype=np.float64)[:, :3]
            if not mesh.flags[1] and 0 <= obj.bone < len(world):
                m = np.asarray(world[obj.bone]).reshape(4, 4)
                p = p @ m[:3, :3] + m[3, :3]
            idx = np.frombuffer(mesh.indices, '<u2')
            if len(idx) < 3:
                continue
            tri = np.lib.stride_tricks.sliding_window_view(idx, 3) if mesh.flags[0] else idx[:len(idx)//3*3].reshape(-1, 3)
            tri = tri[(tri < len(p)).all(axis=1)]
            edge = np.concatenate((tri[:, :2], tri[:, 1:], tri[:, [2, 0]]))
            if len(edge):
                yield p[np.unique(np.sort(edge, axis=1), axis=0)]


# ------------------------------------------------------------------------------------------------ one map

@dataclass
class Report:
    name: str
    kind: int
    pieces: int = 0
    instances: int = 0
    leaves: int = 0
    boxes: int = 0
    gap_lists: int = 0
    unresolved: int = 0
    too_big: int = 0
    mdx_dropped: int = 0                 # qualifying-size mdx blocks without a ground body in the MAD (far scenery)
    mdx_blocks: int = 0                  # model-block pieces written
    mdx_meshes: int = 0                  # their meshes
    mdx_left: dict = field(default_factory=dict)   # meshes of kept blocks not written, by reason
    mdx_why: dict = field(default_factory=dict)    # big blocks not written: draws nothing / placed several times /
                                                   # no collision body / not retiled / no field / older Havok
    mdx_why_models: dict = field(default_factory=dict)   # the same, reason -> the blocks
    covered: int = 0                     # placements with covered field samples (pylib/dig_cover)
    covered_samples: int = 0
    props: int = 0                       # rocks and grown models a crater takes (DESTRUCT props)
    size: int = 0
    notes: list[str] = field(default_factory=list)
    native_buildings: list[str] = field(default_factory=list)   # building_geometry.encode: models left out, one line each


def _colour_array(name: str, rab) -> bytes:  # noqa: ANN001
    cols = {f.name.lower(): f for f in rab.files if f.name.lower().endswith('_color.dds')}
    want = f'{name.lower()}_color.dds'
    if want in cols:
        return cols[want].data
    if len(cols) == 1:
        return next(iter(cols.values())).data
    raise ValueError(f'{name}.RAB: no single terrain colour array ({sorted(cols)})')


def mad_body_models(mad: bytes | None) -> set[str]:
    """The model names (body name before the first '.', lower case) of the bodies of a MAD's hknp physics file; empty for
    no MAD or an older Havok one (no field to dig towards, see ground_gaps)."""
    import bigmap
    import hkfile
    if mad is None:
        return set()
    hkt = bigmap.Marc.parse(mad).get('collision.hkt')
    if hkt[4:8] != b'TAG0':                      # EDF4.1's 2014 packfile / EDF5's 2015 tagfile: no hknp bodies
        return set()
    tf = hkfile.read(hkt)
    if tf.find_root_variant('hknpPhysicsSceneData') is None:
        return set()
    return {b.name.split('.', 1)[0].lower() for b in hkfile.Physics(tf).bodies() if b.shape is not None}


def mad_dig_models(mad: bytes | None, models: set[str]) -> dict[str, str]:
    """Which of `models` (lower case) the MAD of an installed map lets the runtime dig (placed once): '' = yes, else
    why not. Dug is a model whose ground bodies (the collision bodies named after it, not the underlay's) are all compounds
    cut into cells (pylib/map_retile: every instance in one TILE_CITY cell) and which has an underlay field body
    (map_underlay.TAG in the body name). A model with no ground body is missing from the answer. No MAD: {}; an older Havok
    file: every model 'older Havok' (its classic hkp bodies are not read here; the underlay leaves such maps alone)."""
    import bigmap
    import hktag
    import hkcms
    import map_retile
    import map_underlay
    if mad is None or not models:
        return {}
    hkt = bigmap.Marc.parse(mad).get('collision.hkt')
    if hktag.havok_format(hkt) != '2020':
        return {m: 'older Havok' for m in models}       # 2014 / 2015 classic hkp physics: no hknp bodies
    tag = hktag.Tag(hkt)
    names = hkcms.bodies(tag)
    field_of = {n.split('.', 1)[0].lower() for n in names if map_underlay.TAG in n}
    ground = {m for m in {n.split('.', 1)[0].lower() for n in names if map_underlay.TAG not in n} if m in models}
    stats = map_retile.body_stats(hkt, ground)
    by_model: dict[str, list] = {}
    for n, st in stats.items():
        # its ground bodies, not its underlay body: that is a compound too (one height field instance carrying its
        # place, map_underlay.wrap), never cut into cells (IG_CAVE01's ig_cave2 was 'not retiled' for it, nothing dug)
        if map_underlay.TAG not in n:
            by_model.setdefault(n.split('.', 1)[0].lower(), []).append(st)
    out: dict[str, str] = {}
    for m in ground:
        mine = by_model.get(m, [])
        if not mine or not all(st.kind == 'compound' and st.tiled for st in mine):
            out[m] = 'not retiled'
        elif m not in field_of:
            out[m] = 'no field'
        else:
            out[m] = ''
    return out


def build(name: str, read: Reader, kind: int, overrides: dict[str, int],
          mapinfo: dict | None = None) -> tuple[bytes, Report]:
    """The <NAME>.DESTRUCT bytes of map `name` (its MAP files through `read`) and what went into it."""
    import bigmap
    import block_visibility
    import dig_cover
    import map_underlay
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
    terrain: list[tuple[str, int, tuple, tuple]] = []   # every terrain record (def type 3, not far-only): dig_cover
    others: list[int] = []
    supports = dig_cover.Supports()
    rock_recs = []
    mdx_recs: list[tuple[str, int, tuple, tuple]] = []
    for i in range(mb.rec_n):
        at = mb.rec_off + i * bigmap.REC
        if struct.unpack_from('<i', mb.raw, at + 0x44)[0]:
            continue
        k = mb.def_index(i)
        dname = mb.def_name(k).lower()
        stem, _, ext = dname.rpartition('.')
        if mb.def_type(k) == 3:
            terrain.append((stem, i, mb.pos(i), struct.unpack_from('<3f', mb.raw, at + 0x10)))
        if ext == 'fmep' and mb.def_type(k) == 3:
            blob = None
            if stem not in pieces:
                blob = read(stem.upper() + '.FMB')
                if blob is None:
                    raise ValueError(f'{stem.upper()}.FMB is missing')
                pieces[stem] = fmb_piece(stem, blob)
            insts.append((stem, i, mb.pos(i), struct.unpack_from('<3f', mb.raw, at + 0x10)))
            ent = mo.ent_off + i * bigmap.ENT
            off = struct.unpack_from('<i', mo.raw, ent)[0]
            if off and struct.unpack_from('<I', mo.raw, ent + off)[0]:
                if blob is None:
                    blob = read(stem.upper() + '.FMB')
                first = 0
                for roots in plant_roots(blob, mo, i, *insts[-1][2:]):
                    supports.roots.append((i, first, roots))
                    first += len(roots)
        elif ext == 'mdx' and mb.def_type(k) == 3:
            mdx_recs.append((stem, i, mb.pos(i), struct.unpack_from('<3f', mb.raw, at + 0x10)))
        elif ext != 'efs' and mb.def_type(k) not in PROPS:
            others.append(i)
            if mb.def_type(k) == 1 and ext == 'mdx' and map_underlay.ROCK_PROP.search(stem):
                rock_recs.append((stem, i, mb.pos(i), struct.unpack_from('<3f', mb.raw, at + 0x10)))
    rab = None
    buildings = any(mb.def_type(mb.def_index(i)) in (1, 11)
                    and mb.def_name(mb.def_index(i)).lower().endswith('.mosb') for i in others)
    if pieces or mdx_recs or buildings:
        rab_raw = read(f'{name}.RAB')
        if rab_raw is None:
            raise ValueError(f'{name}.RAB is missing')
        rab = mdb.rab_read(rab_raw)
    if mdx_recs:
        # city ground blocks: mapb type 3 .mdx, big enough (the underlay's block test, map_underlay.AREA_MIN)
        rab_mdb = {f.name.lower(): f for f in rab.files}
        places = {}
        for stem, *_ in mdx_recs:
            places[stem] = places.get(stem, 0) + 1
        mad_state: list[dict[str, str]] = []    # read on the first block big enough
        verdict: dict[str, Piece | None] = {}
        for stem, i, pos, rot in mdx_recs:
            if stem not in verdict:
                verdict[stem] = None
                f = rab_mdb.get(stem + '.mdb')
                if f is None:
                    rep.notes.append(f'{stem}.mdb is missing from {name}.RAB: model block not dug')
                else:
                    mp, left = mdx_piece(stem, f.data)
                    if mp is not None and (mp.hi[0] - mp.lo[0]) * (mp.hi[2] - mp.lo[2]) >= AREA_MIN:
                        # a model that draws nothing is an invisible wall, not ground; then no ground body (far
                        # scenery, placed once or nine times); then a model placed twice is one shared resource: a pit
                        # in one placement would be in all (not dug)
                        if not mad_state:
                            mad_state.append(mad_dig_models(read(f'{name}.MAD'), set(places)))
                        why = mad_state[0].get(stem, 'no collision body')
                        if block_visibility.invisible(rab, [stem]):
                            why = block_visibility.REASON
                        elif why not in ('no collision body', 'older Havok') and places[stem] > 1:
                            why = 'placed several times'
                        why = why or None
                        if why is not None:
                            rep.mdx_why_models.setdefault(why, []).append(stem)
                            rep.mdx_dropped += 1
                            rep.mdx_why[why] = rep.mdx_why.get(why, 0) + 1
                            continue
                        verdict[stem] = mp
                        for why, n in left.items():
                            rep.mdx_left[why] = rep.mdx_left.get(why, 0) + n
            mp = verdict[stem]
            if mp is None:
                others.append(i)
            else:
                pieces[stem] = mp
                insts.append((stem, i, pos, rot))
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
        if p.kind != PIECE_FMB:
            continue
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
    # ground gaps (the installed MAD: Mods/MAP's, underlaid at install time, wins over the archive's)
    mad = read(f'{name}.MAD') if pieces or buildings else None
    mad_tf = None
    mad_shapes = None
    if mad is not None:
        can_share = (mad[:4] == b'MARC' and ground_gaps is _REAL_GROUND_GAPS
                     and ground_fields is _REAL_GROUND_FIELDS and ground_covers is _REAL_GROUND_COVERS)
        if can_share:
            import hkfile
            import map_underlay
            mad_hkt = bigmap.Marc.parse(mad).get('collision.hkt')
            mad_tf = hkfile.read(mad_hkt)
            mad_fields = underlay_fields(mad, tf=mad_tf)
            if mad_fields:
                mad_shapes = map_underlay.Shapes(mad_hkt)
            gaps_by = ground_gaps(mad, set(pieces), fields=mad_fields, shapes=mad_shapes)
            fields_by = ground_fields(mad, set(pieces), fields=mad_fields)
        else:
            gaps_by = ground_gaps(mad, set(pieces))
            fields_by = ground_fields(mad, set(pieces))
        for stem, lists in gaps_by.items():
            pieces[stem].gaps = lists
            rep.gap_lists += len(lists)
        for stem, f in fields_by.items():
            pieces[stem].field = f
    elif pieces:
        rep.notes.append(f'{name}.MAD is missing: no ground gaps (nothing is dug on this map at run time)')
    # what lies over each placement's ground (a street block over the FMB of IG_CRATER601): not dug there
    covers: dict = {}
    props: dict = {}                # mapb record of a dug placement -> dig_cover.Prop standing on its field
    if mad is not None and insts:
        if rock_recs:
            members = {f.name.lower(): f for f in rab.files}
            edge_cache = {}
            for stem, rec, pos, rot in rock_recs:
                for model in sorted(set(mapo_models(mo, rec) or [stem + '.mdb'])):
                    if model not in members:
                        continue
                    if model not in edge_cache:
                        edge_cache[model] = list(rock_edges(members[model].data))
                    supports.rocks.extend((rec, pos, e @ map_underlay._rotation(rot).T + pos) for e in edge_cache[model])
    # hard footprints
    boxes = []
    if winst and rect[2] > rect[0]:
        rab_by = {f.name.lower(): f for f in rab.files}
        cache: dict[str, tuple | None] = {}
        has_decks = any(p.kind == PIECE_MDX for p in pieces.values()) and any(p.kind == PIECE_FMB for p in pieces.values())

        def aabb_of(model: str):  # noqa: ANN202
            if model not in cache:
                f = rab_by.get(model)
                cache[model] = mdb_aabb(f.data) if f is not None else None
            return cache[model]
        for i in others:
            pos = mb.pos(i)
            near = rect[0] - NEAR <= pos[0] <= rect[2] + NEAR and rect[1] - NEAR <= pos[2] <= rect[3] + NEAR
            if not (near or has_decks):
                continue
            k = mb.def_index(i)
            rot = struct.unpack_from('<3f', mb.raw, mb.rec_off + i * bigmap.REC + 0x10)
            models = mapo_models(mo, i) or [mb.def_name(k).lower().rpartition('.')[0] + '.mdb']
            got = [b for b in (aabb_of(m) for m in models) if b is not None]
            if not got:
                rep.unresolved += int(near)
                continue
            lo = tuple(min(b[0][a] for b in got) for a in range(3))
            hi = tuple(max(b[1][a] for b in got) for a in range(3))
            if has_decks and lo[1] < -map_underlay.BASEMENT_DEPTH:
                supports.basements.append(footprint(lo, hi, pos, rot, 0.0)[:6])
            if not near:
                continue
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
    if mad is not None and insts:
        placed: dict[str, int] = {}
        for stem, *_ in insts:
            placed[stem] = placed.get(stem, 0) + 1
        diggable = {i for stem, i, _, rot in insts if placed[stem] == 1 and not tilted(rot)}
        covers = (ground_covers(mad, terrain, diggable, supports, props, tf=mad_tf, shapes=mad_shapes)
                  if mad_tf is not None and ground_covers is _REAL_GROUND_COVERS
                  else ground_covers(mad, terrain, diggable, supports, props))
        rep.covered = len(covers)
        rep.props = sum(len(v) for v in props.values())
        rep.covered_samples = sum(c.samples for c in covers.values())
    import building_geometry
    topology = building_geometry.encode(mb, mo, rab, mad_body_models(mad), rep.native_buildings) if buildings else b''
    data = pack(kind, rect, pieces, winst, boxes, covers, topology, props)
    rep.pieces, rep.instances, rep.boxes, rep.size = len(pieces), len(winst), len(boxes), len(data)
    rep.leaves = sum(len(p.leaves) for p in pieces.values())
    rep.mdx_blocks = sum(1 for p in pieces.values() if p.kind == PIECE_MDX)
    rep.mdx_meshes = sum(len(p.meshes) for p in pieces.values())
    return data, rep


# ------------------------------------------------------------------------------------------------ format

def fnv1a64(b: bytes, h: int = 0xCBF29CE484222325) -> int:
    for x in b:
        h = ((h ^ x) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def file_hash(data: bytes) -> int:
    """The header's hash: every byte of the file but the hash's own (src/terrain_destruct_logic.h FileHash)."""
    return fnv1a64(data[HASH_AT + 8:], fnv1a64(data[:HASH_AT]))


def pack(kind: int, rect: list[float], pieces: dict[str, Piece], winst: list, boxes: list,
         covers: dict | None = None, topology: bytes = b'', props: dict | None = None) -> bytes:
    """`covers`: mapb record -> pylib/dig_cover.Cover of the placements with covered field samples; `props`: mapb
    record -> the pylib/dig_cover.Prop standing on its field."""
    order = sorted(pieces)
    index = {s: n for n, s in enumerate(order)}
    strings = bytearray()
    prec, leaves, hard, gaps, meshes = bytearray(), bytearray(), bytearray(), bytearray(), bytearray()
    nleaf = nhard = nmesh = 0
    for s in order:
        p = pieces[s]
        name_off = len(strings)
        strings += s.encode('ascii') + b'\0'
        first_gap = NO_GAPS
        if p.gaps:
            first_gap = len(gaps) // 4
            gaps += struct.pack('<I', len(p.gaps))
            for g, bx in p.gaps:
                if len(bx) != len(g):
                    raise ValueError(f'{s}: {len(g)} ground gaps, {len(bx)} boxes')
                gaps += struct.pack('<I%df' % (5 * len(g)), len(g), *g, *(v for b in bx for v in b))
        fld = p.field or (0.0, 0.0, 0.0, 0.0, 0, 0)
        if p.kind == PIECE_MDX:
            prec += PIECE.pack(name_off, nmesh, len(p.meshes), nhard, len(p.hard), first_gap, *p.lo, *p.hi, p.kind, 0,
                               *fld)
            for me in p.meshes:
                meshes += MESH.pack(me.object, me.mesh, me.verts, me.indices, me.stride, me.topology,
                                    *me.lo, *me.hi, *me.m)
            nmesh += len(p.meshes)
        else:
            prec += PIECE.pack(name_off, nleaf, len(p.leaves), nhard, len(p.hard), first_gap, *p.lo, *p.hi, p.kind, 0,
                               *fld)
            for ci, nv, mn, mx in p.leaves:
                leaves += LEAF.pack(ci, nv, *mn, *mx)
            nleaf += len(p.leaves)
        for sl, h, src in p.hard:
            hard += HARD.pack(sl, h, src)
        nhard += len(p.hard)
    inst = bytearray()
    cover = bytearray()             # u32 words; per covered placement: res_x, res_z, runs, then per run at, n, n f32
    for stem, i, pos, rot, lo, hi in winst:
        c = (covers or {}).get(i)
        at = NO_COVER
        if c is not None and c.runs:
            fld = pieces[stem].field
            if fld is None or (c.res_x, c.res_z) != tuple(fld[4:6]):
                # the runtime refuses the whole file for it (terraindig::Parse): a cover is measured on the piece's field
                raise ValueError(f'placement {i} ({stem}): cover measured on a {c.res_x}x{c.res_z} field, its piece\'s '
                                 f'field is {"none" if fld is None else "%dx%d" % tuple(fld[4:6])}')
            at = len(cover) // 4
            cover += struct.pack('<3I', c.res_x, c.res_z, len(c.runs))
            for start, ceil in c.runs:
                cover += struct.pack('<2I%df' % len(ceil), start, len(ceil), *ceil)
        inst += INST.pack(index[stem], i, *pos, *rot, *lo, *hi, PIECE_FLAG_TILTED if tilted(rot) else 0, at)
    prop, prop_keys = bytearray(), bytearray()
    for n, (stem, i, *_rest) in enumerate(winst):
        for q in (props or {}).get(i, ()):
            prop += PROP.pack(n, q.kind, q.record, q.ordinal, *q.anchor, len(prop_keys) // 4, len(q.keys), 0)
            prop_keys += struct.pack('<%dI' % len(q.keys), *q.keys)
    box = bytearray()
    for cx, cz, hx, hz, c, s, rec, cat, bk in boxes:
        box += BOX.pack(cx, cz, hx, hz, c, s, rec, cat, bk)
    body = bytearray()
    offs = []
    for blob in (prec, inst, leaves, box, hard, strings, gaps, meshes, cover, prop, prop_keys):
        offs.append(HEADER + len(body))
        body += blob
        body += b'\0' * (-len(body) % 4)
    counts = (len(order), len(winst), nleaf, len(boxes), nhard, len(strings), len(gaps) // 4, nmesh, len(cover) // 4,
              len(prop) // PROP.size, len(prop_keys) // 4)
    building_at = HEADER + len(body) if topology else 0
    head = struct.pack('<4sIIIQ4f', MAGIC, VERSION, kind, building_at, 0, *rect)
    for n, o in zip(counts, offs):
        head += struct.pack('<2I', n, o)
    head += b'\0' * (HEADER - len(head))
    out = bytearray(head + bytes(body) + topology)
    struct.pack_into('<Q', out, HASH_AT, file_hash(bytes(out)))
    return bytes(out)


def unpack(data: bytes) -> dict:
    """The DESTRUCT bytes read back (for tests and the C++ reader's reference)."""
    magic, ver, kind, flags, h, *rect = struct.unpack_from('<4sIIIQ4f', data, 0)
    if magic != MAGIC or ver != VERSION:
        raise ValueError(f'not a DESTRUCT v{VERSION}')
    secs = [struct.unpack_from('<2I', data, 0x28 + 8 * j) for j in range(SECTIONS)]
    if file_hash(data) != h:
        raise ValueError('DESTRUCT hash mismatch')

    def rows(j: int, st: struct.Struct) -> list[tuple]:
        n, o = secs[j]
        return [st.unpack_from(data, o + st.size * k) for k in range(n)]
    sn, so = secs[5]
    strings = data[so:so + sn]
    gn, go = secs[6]
    words = data[go:go + 4 * gn]
    cn, co = secs[8]
    cwords = data[co:co + 4 * cn]

    def cover_of(at: int) -> dict | None:
        if at == NO_COVER:
            return None
        rx, rz, nr = struct.unpack_from('<3I', cwords, 4 * at)
        q = 4 * at + 12
        runs = []
        for _ in range(nr):
            start, n = struct.unpack_from('<2I', cwords, q)
            runs.append((start, list(struct.unpack_from('<%df' % n, cwords, q + 8))))
            q += 8 + 4 * n
        return {'res_x': rx, 'res_z': rz, 'runs': runs}
    pieces = []
    for r in rows(0, PIECE):
        end = strings.index(b'\0', r[0])
        lists: list[list[float]] = []
        boxes: list[list[tuple]] = []
        if r[5] != NO_GAPS:
            at = 4 * r[5]
            for _ in range(struct.unpack_from('<I', words, at)[0]):
                n = struct.unpack_from('<I', words, at + 4)[0]
                lists.append(list(struct.unpack_from('<%df' % n, words, at + 8)))
                flat = struct.unpack_from('<%df' % (4 * n), words, at + 8 + 4 * n)
                boxes.append([flat[4 * k:4 * k + 4] for k in range(n)])
                at += 4 + 20 * n
        pieces.append({'name': strings[r[0]:end].decode('ascii'), 'first_leaf': r[1], 'leaf_count': r[2],
                       'hard_first': r[3], 'hard_count': r[4], 'min': r[6:9], 'max': r[9:12], 'gaps': lists,
                       'gap_boxes': boxes,
                       'kind': r[12], 'flags': r[13], 'field': (*r[14:18], *r[18:20]) if r[18] else None})
    return {'kind': kind, 'flags': flags, 'hash': h, 'rect': tuple(rect), 'pieces': pieces,
            'instances': [{'piece': r[0], 'record': r[1], 'pos': r[2:5], 'rot': r[5:8], 'min': r[8:11],
                           'max': r[11:14], 'flags': r[14], 'cover': cover_of(r[15])} for r in rows(1, INST)],
            'leaves': [{'chunk': r[0], 'verts': r[1], 'min': r[2:5], 'max': r[5:8]} for r in rows(2, LEAF)],
            'boxes': [{'c': (r[0], r[1]), 'h': (r[2], r[3]), 'cs': (r[4], r[5]), 'record': r[6], 'category': r[7],
                       'kind': r[8]} for r in rows(3, BOX)],
            'hardness': [{'slice': r[0], 'hardness': r[1], 'source': r[2]} for r in rows(4, HARD)],
            'meshes': [{'object': r[0], 'mesh': r[1], 'verts': r[2], 'indices': r[3], 'stride': r[4], 'topology': r[5],
                        'lo': r[6:9], 'hi': r[9:12], 'm': r[12:24]} for r in rows(7, MESH)],
            'props': [{'instance': r[0], 'kind': r[1], 'record': r[2], 'ordinal': r[3], 'anchor': r[4:7],
                       'keys': list(struct.unpack_from('<%dI' % r[8], data, secs[10][1] + 4 * r[7])), 'flags': r[9]}
                      for r in rows(9, PROP)]}


def no_dig(d: dict, x: float, z: float) -> bool:
    """The runtime's test: outside the dig rectangle (the boundary ring). Footprints dig (hard_footprint)."""
    r = d['rect']
    return not (r[0] <= x <= r[2] and r[1] <= z <= r[3])


def hard_footprint(d: dict, x: float, z: float) -> bool:
    """The runtime's test: world (x, z) in a footprint: the ground there digs as hardness 3."""
    for b in d['boxes']:
        dx, dz = x - b['c'][0], z - b['c'][1]
        c, s = b['cs']
        if abs(dx * c - dz * s) <= b['h'][0] and abs(dx * s + dz * c) <= b['h'][1]:
            return True
    return False


# ------------------------------------------------------------------------------------------------ ground gaps

def ground_covers(mad: bytes, terrain: list, pieces: set[int], supports=None, props: dict | None = None,
                  *, tf=None, shapes=None) -> dict:
    """Per placement (mapb record) in `pieces` of an underlaid MAD: what other ground lies over its field (pylib/dig_cover);
    `terrain` every terrain record of the map (model, record, pos, rot)."""
    import bigmap
    import dig_cover
    return dig_cover.covers(bigmap.Marc.parse(mad).get('collision.hkt'), terrain, pieces, supports, props,
                            tf=tf, shapes=shapes)


def underlay_fields(mad: bytes, *, tf=None) -> dict[str, tuple]:
    """Per model of an underlaid MAD: its underlay field (map_underlay.field_of) as (x0, z0, sx, sz, heights (res_x,
    res_z)) in the model's space. A MAD without underlay, or not an hknp one: {}."""
    import bigmap
    import hkfile
    import hkheightfield
    import map_underlay
    if tf is None:
        tf = hkfile.read(bigmap.Marc.parse(mad).get('collision.hkt'))
    if tf.find_root_variant('hknpPhysicsSceneData') is None:
        # Not an hknp (Havok 2020.1) physics file: IG_DESERT508 and NG_DLC_EDFROOM03 ship a 2015.1 classic hkp one
        # (root hkpPhysicsData, section names TSTR / TNAM / FSTR / TBOD). The underlay tool (map_underlay) only makes
        # hknp ground shapes, so such a MAD never has one: no field, the same as a MAD without underlay.
        return {}
    fields: dict[str, tuple] = {}
    for b in hkfile.Physics(tf).bodies():
        got = map_underlay.field_of(b.shape) if map_underlay.TAG in b.name else None
        if got is not None:
            r = hkheightfield.read(got[0])
            fields[b.name.split('.', 1)[0].lower()] = (got[1], got[2], r.sx, r.sz, r.h)
    return fields


def ground_fields(mad: bytes, terrain: set[str], *, fields: dict[str, tuple] | None = None) -> dict[str, tuple]:
    """Per terrain piece (model) of an underlaid MAD: what identifies its field at run time (Piece.field: x0, z0, sx,
    sz, res_x, res_z; src/terrain_destruct.cpp FindField takes the one field of the model that matches it)."""
    if fields is None:
        fields = underlay_fields(mad)
    return {m: (x0, z0, sx, sz, *h.shape) for m, (x0, z0, sx, sz, h) in fields.items() if m in terrain}


GapList = tuple[list[float], list[tuple[float, float, float, float]]]   # per instance: gap; XZ box (EMPTY_BOX: none)


def xz_box(tri) -> tuple[float, float, float, float]:
    """The XZ box (min x, min z, max x, max z) of triangles (n, 3, 3), rounded outwards to f32 (it holds every vertex
    as the runtime reads it); EMPTY_BOX for none."""
    import numpy as np
    if not len(tri):
        return EMPTY_BOX
    pts = np.asarray(tri, dtype=np.float64).reshape(-1, 3)
    lo, hi = pts[:, [0, 2]].min(0), pts[:, [0, 2]].max(0)
    lo32, hi32 = lo.astype(np.float32), hi.astype(np.float32)
    lo32 = np.where(lo32 > lo, np.nextafter(lo32, np.float32(-np.inf)), lo32)
    hi32 = np.where(hi32 < hi, np.nextafter(hi32, np.float32(np.inf)), hi32)
    return float(lo32[0]), float(lo32[1]), float(hi32[0]), float(hi32[1])


def box_union(a: tuple, b: tuple) -> tuple[float, float, float, float]:
    return min(a[0], b[0]), min(a[1], b[1]), max(a[2], b[2]), max(a[3], b[3])


def ground_gaps(mad: bytes, terrain: set[str], *, fields: dict[str, tuple] | None = None, shapes=None) -> dict[str, list[GapList]]:
    """Per terrain piece (model) of an underlaid MAD: per instance count of its ground compound shapes (ascending), the
    gap of every instance (instance_gap) and its XZ box in the piece's model space (xz_box of the same triangles);
    compounds of one count merged per index by their worst gap and the union of their boxes (the runtime tells a
    compound by its instance count). A MAD without underlay: {}."""
    import numpy as np
    import bigmap
    import map_underlay
    if fields is None:
        fields = underlay_fields(mad)
    if not fields:
        return {}
    if shapes is None:
        hkt = bigmap.Marc.parse(mad).get('collision.hkt')
        shapes = map_underlay.Shapes(hkt)
    t = shapes.tag
    out: dict[str, dict[int, GapList]] = {}
    for name, item, pos, rot in shapes.bodies:
        model = name.split('.', 1)[0].lower()
        if model not in terrain or model not in fields or map_underlay.TAG in name or not item:
            continue
        ty, at, _ = t.item(item)
        if ty != 'hknpCompoundShape':
            continue
        _, iat, n = t.item(t.u32(at + t.offset('hknpCompoundShape', 'instances')))
        moved = any(abs(v) > 1e-6 for v in pos) or abs(abs(rot[3]) - 1) > 1e-6
        gaps, boxes = [], []
        for k in range(n):
            ia = iat + k * shapes.inst
            sh = t.u32(ia + shapes.io['shape'])
            tri = shapes.shape(sh)[0] if sh else np.zeros((0, 3, 3))
            if len(tri):
                q = struct.unpack_from('<4f', shapes.buf, ia + shapes.io['rotation'])
                tr = np.array(struct.unpack_from('<3f', shapes.buf, ia + shapes.io['translation']))
                sc = np.array(struct.unpack_from('<3f', shapes.buf, ia + shapes.io['scale']))
                tri = (tri * sc) @ map_underlay._quat_mat(q).T + tr
                if moved:
                    tri = tri @ map_underlay._quat_mat(rot).T + np.array(pos)
            gaps.append(map_underlay.instance_gap(tri, *fields[model]))
            boxes.append(xz_box(tri))
        lists = out.setdefault(model, {})
        old = lists.get(n)
        lists[n] = (gaps, boxes) if old is None else ([max(a, b) for a, b in zip(old[0], gaps)],
                                                     [box_union(a, b) for a, b in zip(old[1], boxes)])
    return {m: [lists[c] for c in sorted(lists)] for m, lists in out.items()}


_REAL_GROUND_GAPS = ground_gaps
_REAL_GROUND_FIELDS = ground_fields
_REAL_GROUND_COVERS = ground_covers


# ------------------------------------------------------------------------------------------------ every map

_ARCHIVES: dict[str, tuple] = {}   # game -> (archive identities, indexed MAP members)


class MapInputs:
    """One view of the MAP folder. Read and digest resolve a member through the same case-insensitive inventory."""

    def __init__(self, game: str) -> None:
        import edf41_maps
        self.game = game
        self.mods = os.path.join(game, 'Mods')
        directory = os.path.join(self.mods, 'MAP')
        self.local = {item.upper(): os.path.join(directory, item)
                      for item in (os.listdir(directory) if os.path.isdir(directory) else [])}
        # A caller may change or add an archive before asking for the next job in this process (repair/update).
        stamps = []
        for name in edf41_maps.ARCHIVES:
            try:
                st = os.stat(os.path.join(game, name))
                stamps.append((name, st.st_size, st.st_mtime_ns, st.st_ctime_ns, st.st_ino))
            except FileNotFoundError:
                pass
        cached = _ARCHIVES.get(game)
        if cached is None or cached[0] != stamps:
            cached = _ARCHIVES[game] = stamps, edf41_maps.Archives(game)
        self.archives = cached[1]

    def __call__(self, name: str) -> bytes | None:
        import maptexpool
        key = name.upper()
        path = self.local.get(key)
        if path is not None:
            if key.endswith('.RAB'):
                return maptexpool.read_original(self.game, path)
            with open(path, 'rb') as source:
                return source.read()
        try:
            return self.archives.read(key)
        except KeyError:
            return None

    def digest(self, name: str, measured: str | None = None) -> object:
        import mapcache
        key = name.upper()
        path = self.local.get(key)
        if path is not None:
            # Includes the pool manifest in the stamp: for a pooled RAB the hash identifies its restored bytes.
            return ledger.disk_sha(self.mods, path)
        if self.archives.pack is not None or self.archives.why:
            return mapcache.UNKNOWN
        source = self.archives.at.get(key)
        if source is None:
            return None
        archive = source.cpk
        entry = archive.index[source._key('MAP', key)]
        where = [archive.base + int(entry['FileOffset']), int(entry['FileSize']), int(entry['ExtractSize'])]
        return mapcache.stock_sha(archive.path, f'MAP/{key}', where, lambda: self.archives.read(key), measured)


def maps_of(game: str, only: str | None = None) -> tuple[list[tuple[str, int, MapInputs, dict | None]], list[tuple[str, str]]]:
    """(name, kind, reader, mapinfo) of every map: the archives' MACs and Mods/MAP's (which win) but its object packs'. Mods/MAP is listed
    now: a reader sees the files there at this call (the underlay's, written as its maps finish: `job`)."""
    read = MapInputs(game)
    local = read.local
    if only is None:
        names = sorted({n[:-4] for n in (*read.archives.at, *local) if n.endswith('.MAC')}
                       - map_pack_index.packs(os.path.join(read.mods, 'MAP')))
    else:
        mac = f'{only}.MAC'
        names = [only] if mac in local or mac in read.archives.at else []
    out, bad = [], []
    for n in names:
        if n in ('AF_STREAM_RANGE', 'AF_STEELTIDE'):
            continue  # The stream pool and Steel Tide own their terrain and destruction data.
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


def plan(game: str) -> tuple[list[str], list[tuple[str, str]]]:
    """(every map's name, [(map, why not)]): what `job` builds, one map a call (tools/make_map_underlay.py runs them in
    its pool, each once the underlay of its map is written)."""
    maps, skipped = maps_of(game)
    return [n for n, *_ in maps], skipped


def _build_one(n: str, read: Reader, kind: int, overrides: dict[str, int], info: dict | None) -> bytes:
    try:
        data, rep = build(n, read, kind, overrides, info)
    except (ValueError, KeyError, struct.error, AssertionError, IndexError) as e:
        # A map this tool cannot read is a bug in the tool (or a broken install), not something to skip: a map
        # without its DESTRUCT file has no terrain destruction at run time, silently.
        raise RuntimeError(f'{n}: DESTRUCT data cannot be built: {type(e).__name__}: {e}') from e
    for line in rep.native_buildings:
        say_default(f'{n}: {line}')
    return data


def job(game: str, name: str) -> tuple[bytes, bool | str]:
    """(map `name`'s DESTRUCT, where it came from: True the installer's memo, 'site' the test site, False built here):
    built from the files as they are now, or the memo's value for the very same files read (pylib/mapcache.py: each
    file the build reads, by its bytes, the map's kind and mapinfo, the hardness overrides and this tool's code), else
    the test site's (pylib/prebuilt.py: a build of this code over the same bytes; then kept in the memo too). Built
    under `installer.py seed`, it is uploaded there."""
    import mapcache
    import prebuilt
    got = next(((kind, read, info) for n, kind, read, info in maps_of(game, only=name)[0] if n == name), None)
    if got is None:
        raise RuntimeError(f'{name}: no MAC any more (DESTRUCT)')
    kind, read, info = got
    overrides = load_overrides()
    recorder = mapcache.Recorder(read, read.digest)
    ctx = mapcache.context('destruct_data', kind=kind, info=info, overrides=overrides)
    memo = mapcache.Memo('destruct')
    hit = memo.lookup(name, ctx, recorder)
    if isinstance(hit, bytes):
        return hit, True
    rel = f'MAP/{name.upper()}.DESTRUCT'
    got = prebuilt.fetch_map('destruct', name, ctx, recorder)
    if got is not None and list(got[0]) == [rel]:
        memo.store(name, ctx, recorder.reads(), got[0][rel])
        return got[0][rel], 'site'
    data = _build_one(name, recorder, kind, overrides, info)
    if prebuilt.seeding() and not prebuilt.upload_map('destruct', name, ctx, recorder.used_reads(), {rel: data}, {}):
        prebuilt.seed_failed('destruct', name)
    reads = recorder.reads()
    # Remember stock hashes computed by this build now. Otherwise the very first warm install decompresses each FMB
    # a second time just to populate the stock-hash cache.
    for member in recorder.data:
        if member not in read.local and reads[member] is not None:
            read.digest(member, reads[member])
    memo.store(name, ctx, reads, data)
    return data, False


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
            raise RuntimeError(f'{n}: DESTRUCT data cannot be built: {type(e).__name__}: {e}') from e
        for line in rep.native_buildings:
            say(f'{n}: {line}')
        files[f'MAP/{n}.DESTRUCT'] = data
        reps.append(rep)
    return files, reps, skipped


def install(game: str, say: Callable[[str], None] = say_default) -> tuple[list[str], list[tuple[str, str]]]:
    """Every map's DESTRUCT written as OWNER's; what OWNER wrote before and no map writes now is released. A file
    another tool wrote, or changed since we wrote it, is left as it is (skipped)."""
    files, _reps, skipped = build_all(game, say=say)
    return commit(game, files, skipped)


def commit(game: str, files: dict[str, bytes], skipped: list[tuple[str, str]],
           keep: set[str] | frozenset[str] = frozenset()) -> tuple[list[str], list[tuple[str, str]]]:
    """`install`'s writing: `files` (rel -> DESTRUCT) written as OWNER's where they are not already, OWNER's others
    released; (paths written, `skipped` and the files left to another tool)."""
    led = ledger.Ledger(game)
    written = []
    mine = set(led.owned_by(OWNER))
    wanted = {ledger.key(f'MAP/{n}.DESTRUCT') for n in keep} & mine
    for rel, data in files.items():
        if led.blocked(OWNER, rel):
            skipped.append((rel, tr('Mods 里已有别的工具的同名文件', 'another tool\'s file is already there')))
            continue
        wanted.add(ledger.key(rel))
        if ledger.key(rel) in mine and ledger.disk_sha(led.mods, led.disk(rel)) == sha256(data):
            continue
        led.put(OWNER, rel, data, written=written)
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
                  f'boxes {r.boxes:5} unresolved {r.unresolved:4} too_big {r.too_big:2} '
                  f'mdx {r.mdx_blocks:2}/{r.mdx_meshes:3} dropped {r.mdx_dropped:2} '
                  f'covered {r.covered:3}/{r.covered_samples:6} {r.size:8} B'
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
