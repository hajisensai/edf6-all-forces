"""The woods of a real place as map packs and props (pylib/worldsurface.py woods; docs/notes/streamworld-data.md section 10).

Every tree here is made by this file (no downloaded model). One pack for all places, TREES_PACK, holds the near models: six single
trees and the clumps, one a slope step. An object is one part: its trunks are the collision, its hull (the AI's obstacle and the
near distance's box) the trunk's or the clump's box, its `_hk` debris a piece a tree. A place has its own packs of far models:
the woods of a 160 m cell merged into one low mesh (pylib/building_far.py's groups), no collision.

The table is the buildings' (pylib/building_gen.py FORMAT / VERSION), so tools/streamworld_props_buildings.py turns it into props
and `merged` puts a place's buildings and trees into the one .PROPS a map has.
"""
from __future__ import annotations

import json
import math
from functools import lru_cache
from types import SimpleNamespace

import numpy as np

import building_far
import building_gen as bg
import building_hk
import hkcms_build
import mapo_hk
import streamworld_layers as sl
import texfile
import texfile_accel
import worldsurface as ws

TREES_PACK = 'EDF6WOOD_TREES'
STEM = 'edf6wood'
TREE_ID_BASE = 0x20000000        # object ids: bg.stable_id(cx, cz, TREE_ID_BASE + k), apart from the buildings' and the far groups'
WOOD_FAR_BASE = 0x60000000       # the far groups' of trees
FAR_PACK_BYTES = 6_000_000       # a far pack is closed at the first block past this (its models, uncompressed)
ROOT = 3.0                       # m a trunk reaches under its foot (over ws.FOOT_MISS)
TEX = 128
# (height, trunk radius, crown radius, crown's bottom as a part of the height)
SIZES = ((11.0, 0.32, 4.0, 0.30), (14.0, 0.42, 4.8, 0.34), (8.5, 0.24, 3.2, 0.28),
         (15.0, 0.30, 3.0, 0.14), (19.0, 0.38, 3.5, 0.20), (11.0, 0.24, 2.4, 0.10))
LEAF = ('leaf_a', 'leaf_b', 'leaf_a', 'needle', 'needle', 'needle')
# albedo: about 0.45 of the colour meant on screen (the building textures' gains, docs/notes/streamworld-buildings.md)
COLOURS = {'leaf_a': (40, 53, 24), 'leaf_b': (32, 46, 22), 'needle': (24, 38, 23), 'bark': (46, 38, 30)}
DUR_TREE = 60.0                  # the durability of one tree; a clump has it once a tree


# ------------------------------------------------------------------------------------------------ textures and shapes
def _level(a: np.ndarray) -> np.ndarray:
    return a - a.mean()


@lru_cache(maxsize=None)
def texture_pixels(name: str) -> np.ndarray:
    seed = sorted(COLOURS).index(name) + 0x7E0
    if name == 'bark':
        v = 1.0 + 0.32 * _level(sl.fractal(TEX, 4, 4, seed, 0.6, 4))
    else:                                                     # bunches of leaves with dark gaps between them
        v = 1.0 + 0.42 * _level(sl.fractal(TEX, 8, 4, seed, 0.8)) + 0.16 * _level(sl.fractal(TEX, 3, 2, seed + 50))
    rgb = np.array(COLOURS[name], np.float64)[None, None, :] * v[..., None]
    return np.clip(np.floor(rgb + 0.5), 0, 255).astype(np.uint8)


def texture_dds(name: str) -> bytes:
    rgba = np.concatenate([texture_pixels(name), np.full((TEX, TEX, 1), 255, np.uint8)], axis=2)
    return texfile_accel.bc7_dds(texfile.Image(TEX, TEX, bytearray(rgba.tobytes())))


@lru_cache(maxsize=None)
def _ball(fine: bool) -> tuple[np.ndarray, np.ndarray]:
    """A unit ball's vertices and triangles, counter-clockwise from outside: 42 / 80, or the octahedron."""
    if not fine:
        v = np.array([[1, 0, 0], [0, 0, 1], [-1, 0, 0], [0, 0, -1], [0, 1, 0], [0, -1, 0]], np.float64)
        t = [(k, 4, (k + 1) % 4) for k in range(4)] + [(k, (k + 1) % 4, 5) for k in range(4)]
        return v, np.array(t, np.int64)
    g = (1 + math.sqrt(5)) / 2
    v = [(-1, g, 0), (1, g, 0), (-1, -g, 0), (1, -g, 0), (0, -1, g), (0, 1, g), (0, -1, -g), (0, 1, -g), (g, 0, -1), (g, 0, 1),
         (-g, 0, -1), (-g, 0, 1)]
    t = [(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4), (11, 10, 2), (10, 7, 6), (7, 1, 8),
         (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9), (4, 9, 5), (2, 4, 11), (6, 2, 10), (8, 6, 7), (9, 8, 1)]
    pts = [np.array(p, np.float64) / math.hypot(1, g) for p in v]
    mid: dict[tuple[int, int], int] = {}

    def half(a: int, b: int) -> int:
        k = (min(a, b), max(a, b))
        if k not in mid:
            m = pts[a] + pts[b]
            mid[k] = len(pts)
            pts.append(m / np.linalg.norm(m))
        return mid[k]
    out = []
    for a, b, c in t:
        ab, bc, ca = half(a, b), half(b, c), half(c, a)
        out += [(a, ab, ca), (b, bc, ab), (c, ca, bc), (ab, bc, ca)]
    return np.array(pts), np.array(out, np.int64)


def _part(tex: str, pos: np.ndarray, nrm: np.ndarray, uv: np.ndarray, tris: np.ndarray) -> SimpleNamespace:
    return SimpleNamespace(tex=tex, pos=pos.astype(np.float32), nrm=nrm.astype(np.float32), uv=uv.astype(np.float32),
                           tris=np.asarray(tris, np.int64))


def _blob(tex: str, centre: tuple[float, float, float], size: tuple[float, float], seed: int, fine: bool) -> SimpleNamespace:
    """A lumpy ball, `size` its radius across and up."""
    v, t = _ball(fine)
    k = np.arange(len(v))
    lump = 0.84 + 0.32 * (ws._hash2(k, k * 7 + 3, seed) >> np.uint32(16)).astype(np.float64) / 65535.0 if fine else np.ones(len(v))
    d = v * np.array([size[0], size[1], size[0]])
    pos = d * lump[:, None] + np.array(centre)
    nrm = v / np.array([size[0], size[1], size[0]])
    nrm = nrm / np.linalg.norm(nrm, axis=1, keepdims=True)
    nrm = nrm + np.array([0.0, 0.35, 0.0])                    # leaves face the sky more than the ball does
    nrm /= np.linalg.norm(nrm, axis=1, keepdims=True)
    uv = np.stack([d[:, 0] + 0.35 * d[:, 1], d[:, 2] + 0.6 * d[:, 1]], 1) / 4.0
    return _part(tex, pos, nrm, uv, t)


def _cone(tex: str, y0: float, y1: float, r0: float, r1: float, sides: int, turn: float = 0.0, cap: bool = False) -> SimpleNamespace:
    """A (cut) cone round the y axis; r1 = 0: a point. `cap`: its bottom closed."""
    a = turn + np.arange(sides + 1) * (2 * math.pi / sides)
    c, s = np.cos(a), np.sin(a)
    up = (r0 - r1) / (y1 - y0)
    n = np.stack([c, np.full_like(c, up), s], 1) / math.hypot(1.0, up)
    low, top = np.stack([r0 * c, np.full_like(c, y0), r0 * s], 1), np.stack([r1 * c, np.full_like(c, y1), r1 * s], 1)
    u = np.arange(sides + 1) * (max(1.0, round(2 * math.pi * r0 / 2.0)) / sides)
    uv = np.concatenate([np.stack([u, np.full_like(u, y0 / 2.0)], 1), np.stack([u, np.full_like(u, y1 / 2.0)], 1)])
    k, m = np.arange(sides), sides + 1
    tris = [np.stack([k, k + m, k + 1], 1)]
    if r1 > 0:
        tris.append(np.stack([k + 1, k + m, k + m + 1], 1))
    pos, nrm = np.concatenate([low, top]), np.concatenate([n, n])
    if cap:
        b = len(pos)
        pos, nrm = np.concatenate([pos, low[:-1]]), np.concatenate([nrm, np.tile([0.0, -1.0, 0.0], (sides, 1))])
        uv = np.concatenate([uv, low[:-1][:, [0, 2]] / 4.0])
        tris.append(np.stack([np.full(sides - 2, b), b + np.arange(1, sides - 1), b + np.arange(2, sides)], 1))
    return _part(tex, pos, nrm, uv, np.concatenate(tris))


def trunk(kind: int) -> SimpleNamespace:
    h, r, _, low = SIZES[kind]
    top = h * (0.62 if kind < 3 else 0.80)
    return _cone('bark', -ROOT, top, r, r * 0.45, 6, cap=True)


@lru_cache(maxsize=None)
def tree_parts(kind: int, near: bool) -> tuple[SimpleNamespace, ...]:
    """One tree, its foot at the origin. Not near: the crown alone, on the ground's side a stub under it."""
    h, r, w, low = SIZES[kind]
    y0, tex = h * low, LEAF[kind]
    if not near:
        if kind < 3:
            return (_blob(tex, (0.0, (y0 * 0.6 + h) / 2, 0.0), (w, (h - y0 * 0.6) / 2), kind, False),)
        return (_cone(tex, y0 * 0.6, h, w, 0.0, 4, kind * 0.5),)
    if kind < 3:
        mid = (y0 + h) / 2
        crown = [_blob(tex, (0.0, mid + 0.08 * h, 0.0), (w * 0.72, (h - y0) * 0.46), 11 + kind, True)]
        for k in range(3):
            a = kind + k * 2 * math.pi / 3
            crown.append(_blob(tex, (0.46 * w * math.cos(a), mid - (0.10 - 0.05 * k) * (h - y0), 0.46 * w * math.sin(a)),
                               (w * 0.56, (h - y0) * 0.33), 31 + 7 * kind + k, True))
    else:
        tiers, crown = 4, []
        for k in range(tiers):
            a, b = k / tiers, min(1.0, (k + 1.7) / tiers)
            crown.append(_cone(tex, y0 + (h - y0) * a, y0 + (h - y0) * b, w * (1.0 - 0.78 * a), 0.0, 9, 0.35 * k + kind, cap=True))
    return (trunk(kind), *crown)


def _moved(p: SimpleNamespace, off: tuple[float, float, float]) -> SimpleNamespace:
    return SimpleNamespace(**{**p.__dict__, 'pos': (p.pos.astype(np.float64) + np.array(off)).astype(np.float32)})


def _joined(parts: list[SimpleNamespace]) -> list[SimpleNamespace]:
    """One part a texture; `bone` (per vertex) kept where the parts have it."""
    out = []
    for tex in sorted({p.tex for p in parts}):
        ps = [p for p in parts if p.tex == tex]
        base = np.cumsum([0] + [len(p.pos) for p in ps[:-1]])
        j = SimpleNamespace(tex=tex, **{f: np.concatenate([getattr(p, f) for p in ps]) for f in ('pos', 'nrm', 'uv')},
                            tris=np.concatenate([p.tris + b for p, b in zip(ps, base)]))
        if hasattr(ps[0], 'bone'):
            j.bone = np.concatenate([p.bone for p in ps])
        out.append(j)
    return out


# ------------------------------------------------------------------------------------------------ the near models
def variants() -> list[tuple[int, int]]:
    """Every near model's (kind, slope)."""
    return [(k, 0) for k in range(ws.TREE_KINDS)] + [(ws.TREE_KINDS + c, s) for c in range(len(ws.CLUMPS)) for s in range(ws.SLOPES)]


def stem_of(kind: int, slope: int) -> str:
    return f'{STEM}_{kind:02d}{slope}'


def members(kind: int, slope: int) -> list[tuple[tuple[float, float, float], int]]:
    """The model's trees: (foot, single kind) in its frame."""
    t = ws.Tree(0.0, 0.0, kind, 0, (0, 0), slope)
    return [((x, y, z), k) for (x, z, k), y in zip(ws.trees_of(t), ws.feet(t))]


def size_of(kind: int, slope: int) -> list[float]:
    """The hull's box, round the frame's origin: a single tree's trunk with some room, a clump's trunks'."""
    ms = members(kind, slope)
    if len(ms) == 1:
        return [1.4, SIZES[kind][0], 1.4]
    return [round(2 * max(abs(f[i]) for f, _ in ms) + 1.4, 2) if i != 1 else round(max(f[1] + SIZES[k][0] for f, k in ms), 2)
            for i in range(3)]


def durability(kind: int) -> float:
    return DUR_TREE * len(members(kind, 0))


def _debris(kind: int, slope: int, *, stem: str | None = None) -> building_hk.Debris:
    """A piece a tree, its body the box of the trunk and the crown's core."""
    name = f'{building_hk.part_stem(stem or stem_of(kind, slope))}_hk'
    bones, bodies, children, parts = [], [], [], []
    for k, (foot, one) in enumerate(members(kind, slope)):
        bone = f'{name}{k:03d}'
        bones.append(bone)
        for p in tree_parts(one, True):
            q = _moved(p, foot)
            q.bone = np.full(len(q.pos), k + 1, np.int64)
            parts.append(q)
        h, _, w, _ = SIZES[one]
        half = np.array([0.35 * w, h / 2, 0.35 * w]) - building_hk.BOX_RADIUS
        corners = np.array([[a, b, c] for a in (-1, 1) for b in (-1, 1) for c in (-1, 1)]) * half
        centre = (foot[0], foot[1] + h / 2, foot[2])
        bodies.append(hkcms_build.Piece(f'{name}.{name}_col|{bone}', corners, centre, building_hk.BOX_RADIUS))
        pts, value = mapo_hk.support_points(corners, building_hk.BOX_RADIUS)
        children.append((bone.lower(), len(pts), *mapo_hk.child_bytes(pts, value)))
    return building_hk.Debris(name, bones, _joined(parts), bodies, (f'{name}.hkt', children), (1, 1), 1)


def _pack(name: str, files: tuple, models: dict[str, object], count: int, tris: int) -> bg.Pack:
    data, used, resident = files
    return bg.Pack(name, bg._prefix(name), data, models, used, resident, count, tris)


def trees_pack(donor_mad: bytes) -> bg.Pack:
    """TREES_PACK: the same bytes for every place."""
    meshes, bodies, debris, models = [], [], [], {}
    for kind, slope in variants():
        ps = building_hk.part_stem(stem_of(kind, slope))
        ms = members(kind, slope)
        parts = _joined([_moved(p, foot) for foot, one in ms for p in tree_parts(one, True)])
        trunks = [_moved(trunk(one), foot) for foot, one in ms]
        meshes.append((ps, parts))
        bodies.append(hkcms_build.Body(f'{ps}.{ps}', bg.collision_triangles(trunks)))
        debris.append(_debris(kind, slope))
        models[stem_of(kind, slope)] = (kind, slope)
    tris = sum(len(p.tris) for _, parts in meshes for p in parts)
    return _pack(TREES_PACK, bg.pack_files(TREES_PACK, meshes, bodies, debris, donor_mad, texture_dds), models, 0, tris)


def model_rows() -> dict[str, dict]:
    """TREES_PACK's models in the table."""
    out = {}
    for kind, slope in variants():
        stem, size = stem_of(kind, slope), size_of(kind, slope)
        ps = building_hk.part_stem(stem)
        # `structure` and y0 / y1: nothing reads them, the model pack's .WOODS tables hold them (with_trunks compares)
        out[stem] = {'pack': TREES_PACK, 'lod': '', 'structure': None, 'size': size, 'small': True,
                     'parts': [{'mdb': f'{ps}.mdb', 'hkt': f'{ps}.hkt', 'hk_mdb': f'{ps}_hk.mdb', 'hk_hkt': f'{ps}_hk.hkt',
                                'y0': 0.0, 'y1': size[1]}]}
    return out


# ------------------------------------------------------------------------------------------------ a place's woods
class _Object:
    """A tree object as building_far wants its members (building_gen.Placed)."""

    def __init__(self, t: ws.Tree, y: float):
        self.t, self.y, self.source = t, y, f'{t.key[1]:+06d}{t.key[0]:+06d}'
        self.angle = math.radians(t.yaw_deg)
        size = size_of(t.kind, t.slope)
        self.shape = SimpleNamespace(outer=lambda: np.array([[a * size[0] / 2, b * size[2] / 2]
                                                             for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1))]))

    def pos(self) -> tuple[float, float, float]:
        return self.t.x, self.y, self.t.z

    def yaw_deg(self) -> float:
        return float(self.t.yaw_deg)


def far_mesh(group: SimpleNamespace, height) -> list[SimpleNamespace]:  # noqa: ANN001
    """The group's crowns, each standing on its own ground."""
    gx, gy, gz = group.pos
    parts = []
    for m in group.members:
        for x, z, one in ws.trees_of(m.t):
            parts += [_moved(p, (x - gx, height(x, z) - gy, z - gz)) for p in tree_parts(one, False)]
    return _joined(parts)


def place_woods(place: str, trees: list[ws.Tree], height, donor_mad: bytes,  # noqa: ANN001
                bed=None) -> tuple[list[bg.Pack], dict]:  # noqa: ANN001
    """(the place's far packs, its table); the near models are trees_pack's. height(x, z): the ground's metres in the frame; bed(x, z):
    the same with the water's bed under the water, what the runtime stands a far group on."""
    bed = bed or height
    objs = [_Object(t, height(t.x, t.z)) for t in sorted(trees, key=lambda t: (t.key[1], t.key[0]))]
    blocks: dict[tuple[int, int], list[dict]] = {}
    oid: dict[int, str] = {}
    for o in objs:
        rows = blocks.setdefault(bg.block_of(o), [])
        oid[id(o)] = f'{bg.stable_id(*bg.block_of(o), TREE_ID_BASE + len(rows)):016x}'
        rows.append({'id': oid[id(o)], 'model': stem_of(o.t.kind, o.t.slope), 'pack': TREES_PACK,
                     'pos': [o.t.x, round(o.y, 3), o.t.z], 'yaw_deg': o.yaw_deg(), 'dy': 0.0, 'durability': durability(o.t.kind),
                     'source': f'wood {o.source}'})
    models = {s: r for s, r in model_rows().items() if any(o['model'] == s for rows in blocks.values() for o in rows)}
    packs: list[bg.Pack] = []
    far: list[dict] = []
    waiting: list[tuple[str, list[SimpleNamespace]]] = []
    held, at = 0, None

    def close() -> None:
        nonlocal waiting, held
        if waiting:
            name = f'EDF6WOOD_{place.upper()}_{len(packs):02d}'
            packs.append(_pack(name, bg.pack_files(name, waiting, [], [], donor_mad, texture_dds), {}, 0,
                               sum(len(p.tris) for _, ps in waiting for p in ps)))
            waiting, held = [], 0
    index: dict[tuple[int, int], int] = {}
    for g in building_far.groups(objs, bg.block_of, lambda e, n: np.array([bed(-float(e[0]), float(n[0]))])):
        if g.block != at and held > FAR_PACK_BYTES:
            close()
        at = g.block
        parts = far_mesh(g, height)
        name = f'EDF6WOOD_{place.upper()}_{len(packs):02d}'
        stem = f'{bg._prefix(name)}_f{len(waiting):03d}'
        waiting.append((stem, parts))
        held += sum(64 * len(p.pos) + 6 * len(p.tris) for p in parts)
        models[stem] = {'pack': name, 'mdb': f'{stem}.mdb', 'lod': '', 'hkt': ''}
        k = index[at] = index.get(at, -1) + 1
        far.append({'id': f'{bg.stable_id(*at, WOOD_FAR_BASE + k):016x}', 'model': stem, 'pos': [round(v, 3) for v in g.pos],
                    'yaw_deg': 0.0, 'dy': g.dy, 'members': [oid[id(m)] for m in g.members]})
    close()
    table = {'format': bg.FORMAT, 'version': bg.VERSION, 'data_version': bg.DATA_VERSION, 'site': place, 'block_m': bg.BLOCK,
             'packs': sorted({TREES_PACK, *(p.name for p in packs)}), 'models': models,
             'blocks': [{'cx': cx, 'cz': cz, 'objects': rows} for (cx, cz), rows in sorted(blocks.items())], 'far': far}
    return packs, table


def with_trunks(table: dict) -> dict:
    """A .WOODS table with each near model's trunks (x, z, radius in its frame). The model pack's tables have no such field: the
    shapes are this file's, so the trunks are too, and a row that is not this file's own is refused."""
    of = {stem_of(kind, slope): (kind, slope) for kind, slope in variants()}
    own = json.loads(json.dumps(model_rows()))
    models = dict(table['models'])
    for stem, row in models.items():
        if row.get('small'):
            if json.loads(json.dumps(row)) != own.get(stem):
                raise ValueError(f'model {stem}: not the trees of this version')
            models[stem] = {**row, 'trunks': [[f[0], f[2], SIZES[k][1]] for f, k in members(*of[stem])]}
    return {**table, 'models': models}


def trunks(table: dict) -> list[tuple[float, float]]:
    """Every trunk's world (x, z) of a place's table: a clump's stand up to several metres off the clump's own middle."""
    of = {stem_of(kind, slope): (kind, slope) for kind, slope in variants()}
    return [(x, z) for b in table['blocks'] for o in b['objects']
            for x, z, _ in ws.trees_of(ws.Tree(o['pos'][0], o['pos'][2], of[o['model']][0], int(o['yaw_deg']), (0, 0), of[o['model']][1]))]


def merged(a: dict, b: dict) -> dict:
    """Two tables of one place (its buildings, its trees) as one."""
    for f in ('format', 'version', 'data_version', 'block_m'):
        if a[f] != b[f]:
            raise ValueError(f'the tables differ in {f}: {a[f]!r}, {b[f]!r}')
    if set(a['models']) & set(b['models']):
        raise ValueError(f'a model in both tables: {sorted(set(a["models"]) & set(b["models"]))[:3]}')
    blocks: dict[tuple[int, int], list[dict]] = {}
    for t in (a, b):
        for blk in t['blocks']:
            blocks.setdefault((blk['cx'], blk['cz']), []).extend(blk['objects'])
    return {**a, 'packs': sorted({*a['packs'], *b['packs']}), 'models': {**a['models'], **b['models']},
            'blocks': [{'cx': cx, 'cz': cz, 'objects': rows} for (cx, cz), rows in sorted(blocks.items())],
            'far': [*a.get('far', ()), *b.get('far', ())]}
