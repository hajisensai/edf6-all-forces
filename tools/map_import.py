"""glTF 2.0 scenes as new EDF6 maps (docs/notes/map-import.md is the user guide; docs/plans/plan-2026-11-29-map-redesign.md layer C).

A map is a glTF file (.gltf / .glb, read by pylib/gltf.py: standard library and numpy only) and a map.json beside it.
The nodes say what each mesh becomes, by name:

  GROUND_*  (and the nodes map.json's "ground" lists)  the ground: rasterised into one height lattice, an FMB terrain piece
            (pylib/fmb_build.py) whose collision is the same lattice (render = collision, as every stock FMB piece)
  COL_*     collision only: replaces the collision of the nearest displayed ancestor (a body of that model), or, with no
            such ancestor, an extra ground body
  NOCOL_*   displayed, no collision
  SPAWN_<n> a point `n` of the map's mission RMPA (position, facing its local +Z)
  ROUTE_<n>_<k>  waypoint k of route `n` of the mission RMPA (k orders them)
  others    displayed objects: one model each (an MDB in the RAB), collision = their own triangles (pylib/hkcms_build.py)
  glTF materials named MAT_<m>  material `m` of map.json's "materials" (hardness 0-3, ground texture tile)

The output, in the model pack's `imported_maps` folder:
  <NAME>.MAC / .MAD / .RAB, <NAME>_GROUND.FMB, <NAME>.MAPINFO.JSON (the hardness table), installed into Mods/MAP with
  the donor map's weather and navigation type tables; the walking surfaces and collision obstacles come from this map
  <NAME>.MISSION.RMPA   the SPAWN / ROUTE points, for the user's own missions (not installed)
  imported_maps.json    {'version', 'maps': {NAME: {'donor', 'weathers', 'label', 'files': {file: sha256}, 'bounds',
                        'spawns', 'player_spawn', 'mission_rmpa', 'render_collision': [models]}}}

    python tools/map_import.py build SCENE.glb MAP.json [--out DIR] [--game GAME]
    python tools/map_import.py check NAME [--out DIR]          the built files read back and checked (also run by build)
    python tools/map_import.py trial NAME OUTDIR [--out DIR]   MISSION.AC / MISSION.RMPA for drive.py run ... --place
    python tools/map_import.py install GAME | remove GAME
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import re
import struct
import sys
import uuid
from dataclasses import dataclass, field
from typing import Any, Callable

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import ledger  # noqa: E402
import obj_model  # noqa: E402
from modfiles import sha256, sha256_file  # noqa: E402
from i18n import tr  # noqa: E402

OWNER = 'importmaps'      # pylib/ledger.py OWNERS
VERSION = 1               # raise when the builder's output changes
MODEL_DIR = 'imported_maps'
INDEX = 'imported_maps.json'
NAVMESH = ('NAVMESH.HKT', 'NAVMESH.NVMD', 'NAVMESH_H.HKT', 'NAVMESH_H.NVMD')
NAME_RE = re.compile(r'^[A-Z][A-Z0-9_]{2,30}$')

DEFAULT_STEP = 2.0        # metres between ground lattice vertices
DEFAULT_TILE = 10.0       # metres a ground texture repeats over
DEFAULT_HARDNESS = 1
COLOR_SIZE = 512          # the ground colour array's slice size (stock arrays: 512 / 1024)
GROUND_TOL = 0.05         # metres: FMB vertices vs the ground collision read back (both the one lattice: quantisation)
OBJECT_TOL = 0.05         # metres: a model's render vertices vs its own collision read back
MOVE_LIMIT_Y = 500.0      # the template's move_limit half height (IG_TEST_BLUEFLD, docs/re/map-edge-re.md)

say_default: Callable[[str], None] = print


class ImportError_(ValueError):
    """A scene or map.json this importer refuses (the message says what to change)."""


# ------------------------------------------------------------------------------------------------ map.json

@dataclass
class MapSpec:
    name: str
    label: str
    donor: str
    weathers: list[str]
    ground: set[str]
    step: float
    materials: dict[str, dict]
    default_hardness: int
    player_spawn: str | None

    @property
    def base(self) -> str:
        return self.name.lower()

    @property
    def piece(self) -> str:
        return f'{self.base}_ground'


def load_spec(path: str) -> MapSpec:
    with open(path, encoding='utf-8') as f:
        d = json.load(f)
    return parse_spec(d)


def parse_spec(d: dict) -> MapSpec:
    known = {'name', 'label', 'donor', 'weathers', 'ground', 'ground_step', 'materials', 'default_hardness',
             'player_spawn'}
    extra = set(d) - known
    if extra:
        raise ImportError_(f'map.json 有不认识的字段：{sorted(extra)}')
    name = d.get('name', '')
    if not isinstance(name, str) or not NAME_RE.match(name):
        raise ImportError_(f'map.json name「{name}」须是 3-31 个大写字母 / 数字 / 下划线，以字母开头')
    donor = d.get('donor', '')
    if not isinstance(donor, str) or not NAME_RE.match(donor):
        raise ImportError_('map.json donor 须是一张提供天气与 Havok 导航模板的原版地图，如 IG_HEIGEN601')
    weathers = d.get('weathers')
    if not isinstance(weathers, list) or not weathers or not all(isinstance(w, str) and w for w in weathers):
        raise ImportError_('map.json weathers 须是非空列表，如 ["FINE"]（donor 要有 <donor>_<天气>.MAE）')
    ground = d.get('ground', [])
    if not isinstance(ground, list) or not all(isinstance(g, str) for g in ground):
        raise ImportError_('map.json ground 须是节点名列表')
    step = d.get('ground_step', DEFAULT_STEP)
    if not isinstance(step, (int, float)) or not 0.25 <= step <= 16:
        raise ImportError_('map.json ground_step 须在 0.25 到 16 米之间')
    hard = d.get('default_hardness', DEFAULT_HARDNESS)
    if hard not in (0, 1, 2, 3):
        raise ImportError_('map.json default_hardness 须是 0-3')
    mats = d.get('materials', {})
    if not isinstance(mats, dict):
        raise ImportError_('map.json materials 须是 {材质名: {"hardness": 0-3, "tile": 米}}')
    out_mats = {}
    for k, v in mats.items():
        if not isinstance(v, dict) or set(v) - {'hardness', 'tile'}:
            raise ImportError_(f'map.json materials.{k} 只能有 hardness / tile')
        h = v.get('hardness', hard)
        t = v.get('tile', DEFAULT_TILE)
        if h not in (0, 1, 2, 3):
            raise ImportError_(f'map.json materials.{k}.hardness 须是 0-3')
        if not isinstance(t, (int, float)) or not 0.5 <= t <= 1000:
            raise ImportError_(f'map.json materials.{k}.tile 须在 0.5 到 1000 米之间')
        out_mats[k] = {'hardness': int(h), 'tile': float(t)}
    spawn = d.get('player_spawn')
    if spawn is not None and not isinstance(spawn, str):
        raise ImportError_('map.json player_spawn 须是 SPAWN_ 节点去掉前缀后的名字')
    return MapSpec(name, str(d.get('label', name)), donor, [w.upper() for w in weathers], set(ground), float(step),
                   out_mats, int(hard), spawn)


# ------------------------------------------------------------------------------------------------ scene

@dataclass
class Tex:
    name: str
    rgba: object        # (h, w, 4) uint8
    mode: str           # opaque / clip / blend
    cutoff: float = 0.5
    source_name: str = ''


@dataclass
class Part:
    tex: str
    pos: object
    nrm: object
    uv: object
    tris: object


@dataclass
class Model:
    name: str
    node: str                       # the first node that uses this model
    parts: list[Part]
    collision: object               # (n, 3, 3) model space, empty: none
    from_render: bool               # the collision is the model's own triangles
    hardness: int
    ground: bool = False            # an overlay's walkable floor: terrain, not scenery (pylib/city_overlay.py)


@dataclass
class Placement:
    """One mapb record of a model: nodes whose meshes are the same up to a move and a turn about +Y share a model."""
    model: str
    node: str
    pos: tuple[float, float, float]
    yaw: float                      # degrees about +Y (the mapb record's rot y)


@dataclass
class Ground:
    heights: object                 # (rows, cols)
    layer: object                   # (rows, cols) int: the layer of each vertex
    x0: float
    z0: float
    step: float
    layers: list[dict]              # {'material', 'hardness', 'tile', 'rgba'}
    filled: int                     # lattice vertices no ground triangle covers (filled from their neighbours)
    resample: dict                  # authored ground vertices vs the lattice: p50 / p95 / max |dy|


@dataclass
class Scene:
    spec: MapSpec
    models: dict[str, Model] = field(default_factory=dict)
    placements: list[Placement] = field(default_factory=list)
    textures: dict[str, Tex] = field(default_factory=dict)
    ground: Ground | None = None
    ground_bodies: list[tuple[str, object]] = field(default_factory=list)    # (body name, world triangles)
    spawns: dict[str, tuple[tuple[float, float, float], tuple[float, float, float]]] = field(default_factory=dict)
    routes: dict[str, list[tuple[float, float, float]]] = field(default_factory=dict)
    notes: list[str] = field(default_factory=list)

    @property
    def edf_name(self) -> str:
        return self.spec.name

    def placed_obstacles(self):
        """World collision triangles used by navigating agents, including independent COL_ geometry."""
        import gltf
        for _, tri in self.ground_bodies:
            if len(tri):
                yield tri
        for placement in self.placements:
            tri = self.models[placement.model].collision
            if len(tri):
                yield gltf.mul(tri, yaw_matrix(placement.yaw).T) + placement.pos

    @property
    def bounds(self) -> tuple[list[float], list[float]]:
        import numpy as np
        import gltf
        g = self.ground
        rows, cols = g.heights.shape
        lo = [g.x0, float(g.heights.min()), g.z0]
        hi = [g.x0 + (cols - 1) * g.step, float(g.heights.max()), g.z0 + (rows - 1) * g.step]
        for pl in self.placements:
            rot = yaw_matrix(pl.yaw)
            for p in self.models[pl.model].parts:
                w = gltf.mul(np.asarray(p.pos), rot.T) + np.asarray(pl.pos)
                lo = [min(a, float(b)) for a, b in zip(lo, w.min(0))]
                hi = [max(a, float(b)) for a, b in zip(hi, w.max(0))]
        return lo, hi


def yaw_matrix(deg: float):  # noqa: ANN201 - (3, 3): the mapb record's rot y (docs/notes/xmorph-maps.md: local +X -> (cos, 0, -sin))
    import numpy as np
    c, s = math.cos(math.radians(deg)), math.sin(math.radians(deg))
    return np.array([[c, 0.0, s], [0.0, 1.0, 0.0], [-s, 0.0, c]])


def yaw_of(world) -> float:  # noqa: ANN001
    """The turn about +Y a node's world matrix carries (from its local +X); what is left (tilt, scale, a mirror) is baked
    into the model, so copies that differ only by a turn come out as the same model."""
    x, z = float(world[0, 0]), float(-world[2, 0])
    return math.degrees(math.atan2(z, x)) + 0.0 if math.hypot(x, z) > 1e-6 else 0.0


def signature(parts: list, collision, from_render: bool, hardness: int) -> bytes:  # noqa: ANN001
    """What makes two models the same file: textures, vertices (1 mm / 0.01 / 0.1 mm for position / normal / uv),
    triangles, collision, its kind and hardness."""
    import hashlib
    import numpy as np
    h = hashlib.sha256()
    h.update(f'{len(parts)}|{from_render}|{hardness}|'.encode())
    for p in parts:
        h.update(p.tex.encode() + b'\0')
        for a, nd in ((p.pos, 3), (p.nrm, 2), (p.uv, 4)):
            h.update((np.round(np.asarray(a, np.float64), nd) + 0.0).astype('<f8').tobytes() + b'|')   # + 0.0: no -0.0
        h.update(np.asarray(p.tris, '<i8').tobytes() + b'|')
    h.update(b'C' + (np.round(np.asarray(collision, np.float64), 3) + 0.0).astype('<f8').tobytes())
    return h.digest()


SUFFIX = re.compile(r'\.\d{3}$')         # Blender's duplicate suffix ("Cube.001")


def _clean(name: str) -> str:
    return SUFFIX.sub('', name)


def _ident(name: str) -> str:
    """A node name as a body name's node part: [a-z0-9_]."""
    s = re.sub(r'[^a-z0-9_]', '_', _clean(name).lower()).strip('_')
    return s or 'node'


@dataclass
class NodeInfo:
    index: int          # mesh node index (pylib/gltf.py Scene.mesh)
    name: str
    cls: str            # ground / col / nocol / render / skip
    owner: int | None   # col: the mesh index of the displayed ancestor whose collision it is
    world: object


def classify(name: str, ground_names: set[str]) -> str | None:
    n = name.upper()
    if n.startswith('SPAWN_'):
        return 'spawn'
    if n.startswith('ROUTE_'):
        return 'route'
    if n.startswith('GROUND_') or name in ground_names or _clean(name) in ground_names:
        return 'ground'
    if n.startswith('NOCOL_'):
        return 'nocol'
    if n.startswith('COL_'):
        return 'col'
    if n.startswith('MAT_'):
        raise ImportError_(f'节点「{name}」：MAT_ 是材质名的前缀，不是节点名的')
    return None


def walk_nodes(g: dict, ground_names: set[str]) -> tuple[list[NodeInfo], list[tuple[str, str, object]]]:
    """Every mesh node in pylib/gltf.py's walk order (its Scene.mesh numbers) with its class, and the point nodes
    (kind 'spawn' / 'route', name, world matrix)."""
    import gltf
    import numpy as np
    meshes: list[NodeInfo] = []
    points: list[tuple[str, str, object]] = []

    def walk(i: int, parent: np.ndarray, inherited: str | None, owner: int | None) -> None:
        node = g['nodes'][i]
        name = node.get('name', f'node{i}')
        world = gltf.mul(parent, gltf.node_matrix(node))
        own = classify(name, ground_names)
        if own in ('spawn', 'route'):
            points.append((own, name, world))
            cls = 'skip'
        elif inherited == 'skip':
            cls = 'skip'
        else:
            cls = own or (inherited if inherited in ('ground', 'col', 'nocol') else 'render')
        here = owner
        if 'mesh' in node:
            k = len(meshes)
            meshes.append(NodeInfo(k, name, cls, owner if cls == 'col' else None, world))
            if cls in ('render', 'nocol'):
                here = k
        for c in node.get('children', []):
            walk(c, world, cls if cls in ('ground', 'col', 'nocol', 'skip') else None, here)

    for r in g['scenes'][g.get('scene', 0)]['nodes']:
        walk(r, np.eye(4), None, None)
    return meshes, points


def _decode_image(data: bytes, mime: str):  # noqa: ANN202 - (h, w, 4) uint8
    import numpy as np
    import texfile
    if data[:8] == b'\x89PNG\r\n\x1a\n':
        img = texfile.decode_png(data)
    elif data[:2] == b'\xff\xd8':
        img = texfile.decode_jpeg(data)
    else:
        raise ImportError_(f'贴图格式 {mime or "?"} 不支持：只读 PNG / JPEG')
    return np.frombuffer(bytes(img.rgba), np.uint8).reshape(img.height, img.width, 4).copy()


def resize(px, h: int, w: int):  # noqa: ANN001, ANN201
    """Bilinear resample of an (H, W, C) uint8 image (texel centres)."""
    import numpy as np
    sh, sw = px.shape[:2]
    if (sh, sw) == (h, w):
        return px
    f = px.astype(np.float64)
    ys = np.clip((np.arange(h) + 0.5) * sh / h - 0.5, 0, sh - 1)
    xs = np.clip((np.arange(w) + 0.5) * sw / w - 0.5, 0, sw - 1)
    y0, x0 = np.floor(ys).astype(int), np.floor(xs).astype(int)
    y1, x1 = np.minimum(y0 + 1, sh - 1), np.minimum(x0 + 1, sw - 1)
    fy, fx = (ys - y0)[:, None, None], (xs - x0)[None, :, None]
    top = f[y0][:, x0] * (1 - fx) + f[y0][:, x1] * fx
    bot = f[y1][:, x0] * (1 - fx) + f[y1][:, x1] * fx
    return np.clip(np.rint(top * (1 - fy) + bot * fy), 0, 255).astype(np.uint8)


def _pow2(n: int) -> int:
    return max(4, 1 << max(0, round(math.log2(max(n, 1)))))


def material_rgba(mat, size: int | None = None):  # noqa: ANN001, ANN201
    """A glTF material's base colour as an RGBA image: its texture times baseColorFactor (the factor is linear, the
    texture sRGB: the factor goes in as factor^(1/2.2)), a 16 x 16 swatch of the factor without a texture; resampled to
    `size` (or the nearest power of two)."""
    import numpy as np
    srgb = np.array([max(0.0, c) ** (1 / 2.2) for c in mat.base[:3]] + [mat.base[3]])
    if mat.texture is None:
        px = np.tile(np.clip(np.rint(srgb * 255), 0, 255).astype(np.uint8), (16, 16, 1))
    else:
        px = _decode_image(mat.texture, mat.texture_mime)
        if not np.allclose(srgb, 1.0):
            px = np.clip(np.rint(px * srgb), 0, 255).astype(np.uint8)
    h, w = (size, size) if size else (_pow2(px.shape[0]), _pow2(px.shape[1]))
    return np.ascontiguousarray(resize(px, h, w))


def _normals(pos, tris):  # noqa: ANN001, ANN202
    import numpy as np
    n = np.zeros_like(pos)
    face = np.cross(pos[tris[:, 1]] - pos[tris[:, 0]], pos[tris[:, 2]] - pos[tris[:, 0]])
    for k in range(3):
        np.add.at(n, tris[:, k], face)
    ln = np.linalg.norm(n, axis=1, keepdims=True)
    return np.where(ln > 1e-12, n / np.maximum(ln, 1e-12), [0.0, 1.0, 0.0])


def material_key(name: str) -> str | None:
    return name[4:] if name.upper().startswith('MAT_') else None


def hardness_of(spec: MapSpec, mat_name: str) -> tuple[int, float]:
    key = material_key(mat_name)
    if key is None:
        return spec.default_hardness, DEFAULT_TILE
    if key not in spec.materials:
        raise ImportError_(f'材质「{mat_name}」：map.json materials 里没有「{key}」')
    m = spec.materials[key]
    return m['hardness'], m['tile']


# ------------------------------------------------------------------------------------------------ ground lattice

def rasterize(tris, x0: float, z0: float, step: float, rows: int, cols: int, chunk: int = 4_000_000):  # noqa: ANN001, ANN201
    """The highest triangle under each lattice vertex (vertical ray): heights (rows, cols) NaN where none, and the index
    of that triangle (-1)."""
    import numpy as np
    heights = np.full(rows * cols, -np.inf)
    owner = np.full(rows * cols, -1, np.int64)
    x, z = tris[:, :, 0], tris[:, :, 2]
    j0 = np.clip(np.ceil((x.min(1) - x0) / step - 1e-9), 0, cols - 1).astype(np.int64)
    j1 = np.clip(np.floor((x.max(1) - x0) / step + 1e-9), -1, cols - 1).astype(np.int64)
    i0 = np.clip(np.ceil((z.min(1) - z0) / step - 1e-9), 0, rows - 1).astype(np.int64)
    i1 = np.clip(np.floor((z.max(1) - z0) / step + 1e-9), -1, rows - 1).astype(np.int64)
    w = np.maximum(j1 - j0 + 1, 0)
    n = w * np.maximum(i1 - i0 + 1, 0)
    start = 0
    while start < len(tris):
        stop = start + 1
        total = int(n[start])
        while stop < len(tris) and total + int(n[stop]) <= chunk:
            total += int(n[stop])
            stop += 1
        sel = np.arange(start, stop)
        cnt = n[sel]
        start = stop
        if not cnt.sum():
            continue
        tid = np.repeat(sel, cnt)
        local = np.arange(cnt.sum()) - np.repeat(np.cumsum(cnt) - cnt, cnt)
        ww = np.repeat(w[sel], cnt)
        jj = np.repeat(j0[sel], cnt) + local % ww
        ii = np.repeat(i0[sel], cnt) + local // ww
        px, pz = x0 + jj * step, z0 + ii * step
        T = tris[tid]
        ax, az = T[:, 0, 0], T[:, 0, 2]
        bx, bz = T[:, 1, 0] - ax, T[:, 1, 2] - az
        cx, cz = T[:, 2, 0] - ax, T[:, 2, 2] - az
        det = bx * cz - bz * cx
        good = np.abs(det) > 1e-12
        det = np.where(good, det, 1.0)
        dx, dz = px - ax, pz - az
        u = (dx * cz - dz * cx) / det
        v = (bx * dz - bz * dx) / det
        eps = 1e-7
        hit = good & (u >= -eps) & (v >= -eps) & (u + v <= 1 + eps)
        y = T[:, 0, 1] + u * (T[:, 1, 1] - T[:, 0, 1]) + v * (T[:, 2, 1] - T[:, 0, 1])
        flat = (ii * cols + jj)[hit]
        y, tid = y[hit], tid[hit]
        o = np.lexsort((-y, flat))           # per vertex the highest first
        flat, y, tid = flat[o], y[o], tid[o]
        first = np.r_[True, flat[1:] != flat[:-1]]
        flat, y, tid = flat[first], y[first], tid[first]
        better = y > heights[flat]
        heights[flat[better]] = y[better]
        owner[flat[better]] = tid[better]
    heights[~np.isfinite(heights)] = np.nan
    return heights.reshape(rows, cols), owner.reshape(rows, cols)


def fill(heights, layer):  # noqa: ANN001, ANN201
    """Vertices no triangle covers take the highest covered 4-neighbour (and its layer), ring by ring."""
    import numpy as np
    h, lay = heights.copy(), layer.copy()
    missing = np.isnan(h)
    count = int(missing.sum())
    if count == h.size:
        raise ImportError_('地面网格没有覆盖任何格点（地面太小或 ground_step 太大）')
    while missing.any():
        best = np.full(h.shape, -np.inf)
        best_l = np.full(h.shape, -1)
        for sl_to, sl_from in (((slice(1, None), slice(None)), (slice(None, -1), slice(None))),
                               ((slice(None, -1), slice(None)), (slice(1, None), slice(None))),
                               ((slice(None), slice(1, None)), (slice(None), slice(None, -1))),
                               ((slice(None), slice(None, -1)), (slice(None), slice(1, None)))):
            src = np.where(missing[sl_from], -np.inf, h[sl_from])
            take = src > best[sl_to]
            best[sl_to] = np.where(take, src, best[sl_to])
            best_l[sl_to] = np.where(take, lay[sl_from], best_l[sl_to])
        now = missing & np.isfinite(best)
        h[now], lay[now] = best[now], best_l[now]
        missing &= ~now
    return h, lay, count


def lattice_dims(lo: float, hi: float, step: float, leaf: int) -> tuple[float, int]:
    """Origin and vertex count of a lattice axis over [lo, hi] whose cell count is a multiple of `leaf`."""
    o = math.floor(lo / step + 1e-9) * step
    cells = max(1, math.ceil((hi - o) / step - 1e-9))
    cells = -(-cells // leaf) * leaf
    return o, cells + 1


def lattice_y(heights, x0: float, z0: float, step: float, x, z):  # noqa: ANN001, ANN201
    """The lattice surface's height at (x, z): the two triangles of each cell (the FMB / collision split)."""
    import numpy as np
    rows, cols = heights.shape
    fx = np.clip((np.asarray(x) - x0) / step, 0, cols - 1 - 1e-9)
    fz = np.clip((np.asarray(z) - z0) / step, 0, rows - 1 - 1e-9)
    j, i = np.floor(fx).astype(int), np.floor(fz).astype(int)
    u, v = fx - j, fz - i
    h00, h01, h10, h11 = heights[i, j], heights[i, j + 1], heights[i + 1, j], heights[i + 1, j + 1]
    # bilinear is exact on the vertices and within 1/4 of the cell's twist elsewhere: a resampling measure, not a test
    return h00 * (1 - u) * (1 - v) + h01 * u * (1 - v) + h10 * (1 - u) * v + h11 * u * v


# ------------------------------------------------------------------------------------------------ scene from glTF

def read_ground(sc, gs, infos, say):
    import numpy as np
    import fmb_build
    spec = sc.spec
    # ground: every triangle of a ground node, one layer per material
    gmask = np.isin(gs.mesh, [i.index for i in infos if i.cls == 'ground'])
    if not gmask.any():
        raise ImportError_('没有地面：至少要有一个 GROUND_ 开头的网格节点（或在 map.json ground 里列出）')
    gt = gs.positions[gs.triangles[gmask]]
    gmat = gs.material[gmask]
    used = sorted(set(int(m) for m in gmat))
    if len(used) > fmb_build.MAX_LAYERS:
        raise ImportError_(f'地面用了 {len(used)} 种材质，地形最多 {fmb_build.MAX_LAYERS} 层')
    step = spec.step
    lo, hi = gt.reshape(-1, 3).min(0), gt.reshape(-1, 3).max(0)
    x0, cols = lattice_dims(float(lo[0]), float(hi[0]), step, fmb_build.LEAF_CELLS)
    z0, rows = lattice_dims(float(lo[2]), float(hi[2]), step, fmb_build.LEAF_CELLS)
    h, tri_of = rasterize(gt, x0, z0, step, rows, cols)
    lut = np.full(int(gmat.max()) + 1, -1, np.int64)
    lut[used] = np.arange(len(used))
    lay = np.where(tri_of >= 0, lut[gmat[np.maximum(tri_of, 0)]], -1)
    h, lay, filled = fill(h, lay)
    gv = gs.positions[np.unique(gs.triangles[gmask])]
    dy = np.abs(gv[:, 1] - lattice_y(h, x0, z0, step, gv[:, 0], gv[:, 2]))
    layers = []
    for m in used:
        mat = gs.materials[m]
        hard, tile = hardness_of(spec, mat.name)
        layers.append({'material': mat.name, 'hardness': hard, 'tile': tile, 'rgba': material_rgba(mat, COLOR_SIZE)})
    sc.ground = Ground(h, lay, x0, z0, step, layers, filled,
                       {'p50': float(np.percentile(dy, 50)), 'p95': float(np.percentile(dy, 95)), 'max': float(dy.max())})
    say(f'  地面：{cols} x {rows} 格点（{step:g} 米），{len(layers)} 层；未覆盖、按邻点补的格点 {filled} 个；'
        f'原网格顶点与格网高差 p95 {sc.ground.resample["p95"]:.3f} / 最大 {sc.ground.resample["max"]:.3f} 米')
    if sc.ground.resample['max'] > step:
        sc.notes.append(f'地面原网格与 {step:g} 米格网最大高差 {sc.ground.resample["max"]:.2f} 米：'
                        '起伏比格距细，减小 ground_step 可贴得更紧')

def scene_of(gltf_path: str, spec: MapSpec, say: Callable[[str], None] = say_default, *, stock_ground=False) -> Scene:
    import gltf
    import numpy as np
    g, _ = gltf._container(gltf_path)
    gs = gltf.read(gltf_path)
    infos, points = walk_nodes(g, spec.ground)
    if gs.mesh is None or int(gs.mesh.max()) + 1 != len(infos):
        raise ImportError_('glTF 网格节点数与读入的不一致')
    sc = Scene(spec)
    normals = gs.normals
    uvs = gs.uvs if gs.uvs is not None else np.zeros((len(gs.positions), 2))
    names = {i.index: i.name for i in infos}
    for n in spec.ground:
        if not any(_clean(i.name) == n or i.name == n for i in infos):
            raise ImportError_(f'map.json ground 里的节点「{n}」不在 glTF 里（或没有网格）')

    if stock_ground:
        if any(info.cls == 'ground' for info in infos):
            raise ImportError_('stock city overlay contains replacement ground')
    else:
        read_ground(sc, gs, infos, say)

    # displayed models
    tex_of_mat: dict[int, str] = {}

    def texture(m: int) -> str:
        if m not in tex_of_mat:
            mat = gs.materials[m]
            mode = {'OPAQUE': 'opaque', 'MASK': 'clip', 'BLEND': 'blend'}[mat.alpha_mode]
            name = f'{spec.base}_t{len(tex_of_mat):04d}'
            sc.textures[name] = Tex(name, material_rgba(mat), mode, mat.alpha_cutoff, mat.name)
            tex_of_mat[m] = name
        return tex_of_mat[m]

    # one instance per displayed node, turned back to yaw 0 about its origin; the same models are merged below
    inst: list[tuple[Model, np.ndarray, float, np.ndarray]] = []       # (model, origin, yaw, R) per node
    model_of: dict[int, int] = {}
    for info in infos:
        if info.cls not in ('render', 'nocol'):
            continue
        sel = np.nonzero(gs.mesh == info.index)[0]
        origin = info.world[:3, 3].astype(np.float64)
        yaw = yaw_of(info.world)
        rot = yaw_matrix(yaw)
        name = f'{spec.base}_m{len(inst):04d}'
        parts = []
        area: dict[int, float] = {}
        for m in sorted(set(int(x) for x in gs.material[sel])):
            t = gs.triangles[sel[gs.material[sel] == m]]
            used_v, local = np.unique(t, return_inverse=True)
            local = local.reshape(-1, 3)
            pos = gltf.mul(gs.positions[used_v] - origin, rot)
            nrm = gltf.mul(normals[used_v], rot) if normals is not None else _normals(pos, local)
            parts.append(Part(texture(m), pos, nrm, uvs[used_v], local))
            p = pos[local]
            area[m] = float(np.linalg.norm(np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0]), axis=1).sum())
        dominant = max(area, key=area.get)
        col = gltf.mul(gs.positions[gs.triangles[sel]] - origin, rot) if info.cls == 'render' else np.zeros((0, 3, 3))
        inst.append((Model(name, info.name, parts, col, info.cls == 'render',
                           hardness_of(spec, gs.materials[dominant].name)[0]), origin, yaw, rot))
        model_of[info.index] = len(inst) - 1

    # collision-only nodes: their displayed ancestor's collision, else extra ground bodies
    replaced: set[str] = set()
    extra: dict[str, list] = {}
    for info in infos:
        if info.cls != 'col':
            continue
        tris = gs.positions[gs.triangles[gs.mesh == info.index]]
        if info.owner is not None and info.owner in model_of:
            m, origin, _yaw, rot = inst[model_of[info.owner]]
            if m.name not in replaced:
                m.collision, m.from_render = np.zeros((0, 3, 3)), False
                replaced.add(m.name)
            m.collision = np.concatenate([m.collision, gltf.mul(tris - origin, rot)])
        else:
            body = f'{spec.piece}.{_ident(info.name)}'
            extra.setdefault(body, []).append(tris)
    sc.ground_bodies = [(b, np.concatenate(t)) for b, t in extra.items()]
    seen: dict[bytes, str] = {}
    for m, origin, yaw, _rot in inst:
        key = signature(m.parts, m.collision, m.from_render, m.hardness)
        if key not in seen:
            m.name = seen[key] = f'{spec.base}_m{len(sc.models):04d}'
            sc.models[m.name] = m
        sc.placements.append(Placement(seen[key], m.node, tuple(float(v) for v in origin), yaw))
    skipped = [names[i.index] for i in infos if i.cls == 'skip']
    if skipped:
        sc.notes.append(f'SPAWN_ / ROUTE_ 节点下的网格不显示：{skipped}')

    # points
    route_pts: dict[str, list[tuple[int, tuple[float, float, float]]]] = {}
    for kind, name, world in points:
        pos = tuple(float(v) for v in world[:3, 3])
        if kind == 'spawn':
            key = _clean(name)[6:]
            if not key or key in sc.spawns:
                raise ImportError_(f'SPAWN 节点「{name}」：名字为空或重名')
            f = world[:3, 2]
            f = np.array([f[0], 0.0, f[2]])
            f = f / np.linalg.norm(f) if np.linalg.norm(f) > 1e-6 else np.array([0.0, 0.0, 1.0])
            sc.spawns[key] = (pos, tuple(float(a + 10.0 * b) for a, b in zip(pos, f)))
        else:
            m = re.match(r'^(.+)_(\d+)$', _clean(name)[6:])
            if not m:
                raise ImportError_(f'ROUTE 节点「{name}」须写成 ROUTE_<路线名>_<序号>')
            route_pts.setdefault(m.group(1), []).append((int(m.group(2)), pos))
    for rname, pts in route_pts.items():
        ks = [k for k, _ in pts]
        if len(set(ks)) != len(ks):
            raise ImportError_(f'路线「{rname}」有重复序号')
        sc.routes[rname] = [p for _, p in sorted(pts)]
    if spec.player_spawn is not None and spec.player_spawn not in sc.spawns:
        raise ImportError_(f'map.json player_spawn「{spec.player_spawn}」没有对应的 SPAWN_ 节点')
    say(f'  {len(sc.placements)} 个摆件共用 {len(sc.models)} 个模型、{len(sc.textures)} 张贴图、{len(sc.ground_bodies)} 个额外地面碰撞体、'
        f'{len(sc.spawns)} 个出生点、{len(sc.routes)} 条路线')
    return sc


# ------------------------------------------------------------------------------------------------ files

def color_array(slices: list) -> bytes:  # noqa: ANN001 - (S, S, 4) uint8 each
    """The terrain colour array `<map>_color.dds`: a DX10 BC1 2D array (the stock layout pylib/sk_map.py
    _color_array_layout checks), each slice with its whole mip chain, then a white identity slice (the multiplier
    every layer names: the FMB shader always multiplies)."""
    import numpy as np
    import texfile
    import texfile_accel
    size = slices[0].shape[0]
    body = bytearray()
    mips = 0
    for px in slices:
        level, mips = px, 0
        while True:
            body += texfile_accel._level(np.ascontiguousarray(level))
            mips += 1
            if level.shape[0] == 1 and level.shape[1] == 1:
                break
            level = texfile_accel._half(level)
    stride = sum(max(1, ((size >> k) + 3) // 4) ** 2 * 8 for k in range(mips))
    body += struct.pack('<HHI', 0xFFFF, 0, 0) * (stride // 8)
    head = bytearray(texfile._dx10_header(size, size, mips, 71, max(1, (size + 3) // 4) ** 2 * 8))
    struct.pack_into('<I', head, 140, len(slices) + 1)
    struct.pack_into('<I', head, 108, struct.unpack_from('<I', head, 108)[0] | 8)
    return bytes(head) + bytes(body)


def texture_dds(tex: Tex) -> bytes:
    import texfile
    import texfile_accel
    h, w = tex.rgba.shape[:2]
    img = texfile.Image(w, h, bytearray(tex.rgba.tobytes()))
    if tex.mode == 'opaque':
        return texfile_accel.bc7_dds(img)
    return texfile_accel.dxt5_dds(img, tex.cutoff if tex.mode == 'clip' else None)


def rab(sc: Scene, flat_normal: bytes, say: Callable[[str], None] = say_default, *, model_writer=None) -> bytes:
    """The map's RAB: the models' textures (HD + .lod, pylib/map_build.py's flat normal / rmo and wire texture), the
    models, and the terrain's `<map>_color.dds` / `<map>_normal.dds` (EDF6's flat normal, `flat_normal` = the stored
    member of IG_CAVE603.RAB) in TEXTURE, CMPL-compressed, the stock folder order (mdb.insert_member)."""
    import map_build
    import mdb
    import texfile
    files = map_build.TextureFiles(sc.spec.base)
    model_writer = model_writer or map_build.model_mdb
    out = mdb.Rab(272, ['TEXTURE', 'MODEL', 'HD-TEXTURE'], [])

    def add_texture(name: str, dds: bytes) -> None:
        hd, lod = texfile.texture_pair(dds)
        mdb.insert_member(out, mdb.RabFile(f'{name[:-4]}.lod.dds', 0, 0, mdb.cmpl_compress(lod)))
        mdb.insert_member(out, mdb.RabFile(name, 2, 1, mdb.cmpl_compress(hd)))

    add_texture(files.normal, texfile.solid_bc5())
    add_texture(files.rmo, texfile.solid_dxt1(map_build.FLAT_RMO, 16))
    mdb.insert_member(out, mdb.RabFile(map_build.WIRE_TEXTURE, 0, 0,
                                       mdb.cmpl_compress(texfile.solid_dxt1((40, 40, 40), 16))))
    for tex in sc.textures.values():
        add_texture(files.albedo(tex.name), texture_dds(tex))
    for m in sc.models.values():
        mdb.insert_member(out, mdb.RabFile(f'{m.name}.mdb', 1, 0, mdb.cmpl_compress(model_writer(m, sc, files))))
    if sc.ground is None:
        return mdb.rab_write(out)
    colors = color_array([layer['rgba'] for layer in sc.ground.layers])
    mdb.insert_member(out, mdb.RabFile(f'{sc.spec.base}_color.dds', 0, 0, mdb.cmpl_compress(colors)))
    mdb.insert_member(out, mdb.RabFile(f'{sc.spec.base}_normal.dds', 0, 0, flat_normal))
    say(f'  {sc.spec.name}.RAB：{len(sc.textures)} 张贴图、{len(sc.models)} 个模型、地形 {len(sc.ground.layers)} 层')
    return mdb.rab_write(out)


def fmb(sc: Scene, donor_fmb: bytes) -> bytes:
    import numpy as np
    import fmb_build
    g = sc.ground
    n = len(g.layers)
    weights = np.zeros(g.heights.shape + (n,))
    np.put_along_axis(weights, g.layer[..., None], 1.0, axis=2)
    layers = [fmb_build.Layer(k, n, layer['tile'], layer['tile']) for k, layer in enumerate(g.layers)]
    return fmb_build.build(donor_fmb, g.heights, weights, g.x0, g.z0, g.step, layers)


def mad(sc: Scene, donor_mad: bytes) -> bytes:
    """The map's MAD: the ground lattice (`<piece>.<piece>`), the top-level COL_ bodies (`<piece>.<node>`, ground
    palette) and a body `<model>.<model>` per model with collision (model space)."""
    import bigmap
    import hkcms_build
    donor = bigmap.Marc.parse(donor_mad).get('collision.hkt')
    g = sc.ground
    bodies = [hkcms_build.Body(name, tris, ground=True) for name, tris in sc.ground_bodies]
    bodies += [hkcms_build.Body(f'{m.name}.{m.name}', m.collision) for m in sc.models.values() if len(m.collision)]
    return hkcms_build.write_mad(hkcms_build.build_collision(donor, sc.spec.piece, g.heights, g.x0, g.z0, g.step, bodies))


def _template_sgo(tb) -> dict:  # noqa: ANN001 - bigmap.MapB of the template
    import bigmap
    import sgo
    k = next(k for k in range(tb.def_n) if tb.def_name(k) == 'ig_transparentfld01.mdx')
    o = tb.def_off + k * bigmap.DEF
    rel = struct.unpack_from('<i', tb.raw, o + 4)[0]
    return sgo.read(tb.raw[o + 4 + rel:])[1]


def mapb(sc: Scene, template_sgo: dict) -> bytes:
    """pylib/map_build.py's mapb layout with the ground a terrain piece: def 0 `<piece>.fmep` (type 3, the stock .fmep
    cull distances 100 / 1000) placed at the origin (the FMB holds world coordinates), then a `.mdx` def and a record
    per model at its node's position."""
    import bigmap
    import map_build
    import sk_map
    defs = [(f'{sc.spec.piece}.fmep', True)] + [(f'{m.name}.mdx', False) for m in sc.models.values()]
    index = {name: k + 1 for k, name in enumerate(sc.models)}
    recs = [(0, (0.0, 0.0, 0.0), 0.0)] + [(index[p.model], p.pos, p.yaw) for p in sc.placements]
    def_at = map_build.MAPB_HDR
    rec_at = def_at + len(defs) * bigmap.DEF
    b78 = rec_at + len(recs) * bigmap.REC
    b7c = b78 + 20
    b = bytearray(b7c + 24)
    struct.pack_into('<2i', b, b7c + 16, -4, 1)
    sgo_at = []
    for fn, ground in defs:
        map_build._align4(b)
        sgo_at.append(len(b))
        b += map_build.def_sgo(template_sgo, fn, ground)
    map_build._align4(b)
    empty_at = len(b)
    b += map_build.EMPTY_SGO * 2
    str_at = len(b)
    name_at = []
    for fn, _ in defs:
        name_at.append(len(b))
        b += fn.encode('utf-16le') + b'\0\0'
    wire_at = len(b)
    b += map_build.WIRE_NAME.encode('utf-16le') + b'\0\0'
    struct.pack_into('<i', b, b78 + 16, wire_at - (b78 + 16))
    for k, (fn, ground) in enumerate(defs):
        o = def_at + k * bigmap.DEF
        near, far = (sk_map.CULL_NEAR, sk_map.CULL_FAR) if ground else (100.0, map_build.OBJECT_FAR)
        struct.pack_into('<6i7f2i', b, o, map_build.GROUND_TYPE if ground else map_build.OBJECT_TYPE, sgo_at[k] - (o + 4),
                         0, name_at[k] - (o + 0xC), -1, 0, near, far, 0.0, 0.0, -1.0, 0.0, -1.0, 0, 0)
    for i, (k, pos, yaw) in enumerate(recs):
        o = rec_at + i * bigmap.REC
        struct.pack_into('<i3f3fi', b, o, def_at + k * bigmap.DEF - o, *pos, 0.0, yaw, 0.0, 0)
        b[o + 0x34:o + 0x44] = uuid.uuid5(uuid.NAMESPACE_OID, f'edf6-mapimport:{sc.spec.name}:{i}').bytes
    hdr = [0] * 32
    hdr[0:2] = [struct.unpack('<i', b'MAPB')[0], 2]
    hdr[2:4] = [str_at, (len(b) - str_at) // 2]
    hdr[6:10] = [def_at, len(defs), rec_at, len(recs)]
    hdr[28:32] = [empty_at, 0, b78, b7c]
    struct.pack_into('<32i', b, 0, *hdr)
    return bytes(b)


def mapo(sc: Scene) -> bytes:
    """pylib/map_build.py's mapo for the model records (1..n, one per placement: a 0x3C object struct naming its model's
    files, an int, an entry, a named entry; instances of one model repeat the struct, as the verified layout has it)
    with record 0, the terrain piece, as a stock .fmep piece's (IG_CAVE503): its entry's +0 at the empty plant pair
    {0, 8} (at the end of the file), no object struct, and its named entry."""
    import bigmap
    pls = sc.placements
    n_rec, n_obj = len(pls) + 1, len(pls)
    vec_at = 0x60
    st_at = vec_at + 12
    int_at = st_at + n_obj * 0x3C
    ent_at = int_at + n_obj * 4
    obj_at = ent_at + n_rec * bigmap.ENT
    pool_at = obj_at + n_rec * bigmap.OBJ
    texts = {str(i) for i in range(n_rec)}
    for m in sc.models.values():
        texts |= {f'{m.name}.hkt', f'{m.name}_hk.mdb', f'{m.name}.mdb'}
    pool = bytearray()
    at: dict[str, int] = {}
    for t in sorted(texts):
        at[t] = pool_at + len(pool)
        pool += t.encode('utf-16le') + b'\0\0'
    o = bytearray(pool_at) + pool
    o += bytes(-len(o) % 4)
    pair_at = len(o)
    o += struct.pack('<ii', 0, 8)
    struct.pack_into('<3if3i', o, ent_at, pair_at - ent_at, 0, 0, 0.0, 0, 0, 0)
    for k, pl in enumerate(pls):
        s = st_at + k * 0x3C
        struct.pack_into('<9i', o, s, 4, at[f'{pl.model}.hkt'] - s, 0, vec_at - s, 0, at[f'{pl.model}_hk.mdb'] - s, 0, 0,
                         at[f'{pl.model}.mdb'] - s)
        struct.pack_into('<i', o, int_at + k * 4, s - (int_at + k * 4))
        e = ent_at + (k + 1) * bigmap.ENT
        struct.pack_into('<3if3i', o, e, 0, int_at + k * 4 - e, 1, 0.0, 0, 0, 0)
    for i in range(n_rec):
        e = obj_at + i * bigmap.OBJ
        struct.pack_into('<3i', o, e, at[str(i)] - e, at[str(i)] - e, 0)
    hdr = [0] * 24
    hdr[0] = struct.unpack('<i', b'MAPO')[0]
    hdr[2:4] = [ent_at, n_rec]
    hdr[8:14] = [st_at, n_obj, int_at, n_obj, vec_at, 1]
    hdr[18:22] = [pool_at, len(pool) // 2, obj_at, n_rec]
    struct.pack_into('<24i', o, 0, *hdr)
    return bytes(o)


def _f(x: float) -> bytes:
    return struct.pack('>f', float(x))


def _vec(p) -> tuple[bytes, ...]:  # noqa: ANN001
    return tuple(_f(v) for v in p) + (_f(0.0),)


def map_rmpa(template_rmpa: bytes, sc: Scene) -> bytes:
    """The template's map.rmpa with its move_limit rectangle (centre v0, half size v1: docs/re/map-edge-re.md) over the
    ground lattice: the player cannot walk off the ground's edge."""
    import rmpa_legacy
    t, _ = rmpa_legacy.decode6(template_rmpa)
    g = sc.ground
    rows, cols = g.heights.shape
    hx, hz = (cols - 1) * g.step / 2, (rows - 1) * g.step / 2
    ylo, yhi = float(g.heights.min()), sc.bounds[1][1]
    hit = 0
    for sec in t['shapes']['list']:
        for st in sec['items']:
            for sh in st['items']:
                if sh['name'] == 'move_limit':
                    sh['data'][0]['v0'] = _vec((g.x0 + hx, (ylo + yhi) / 2, g.z0 + hz))
                    sh['data'][0]['v1'] = _vec((hx, max(MOVE_LIMIT_Y, (yhi - ylo) / 2 + 100.0), hz))
                    hit += 1
    if hit != 1:
        raise ValueError(f'the template map.rmpa has {hit} move_limit shapes')
    return rmpa_legacy.encode6(t)


def mission_rmpa(sc: Scene) -> bytes:
    """The SPAWN points (one point set per point, named as the point, as stock missions' sets hold their points) and
    ROUTE routes (each waypoint linked to the next) as an EDF6 mission RMPA (version 1, pylib/rmpa_legacy.py's
    writer), for the user's own MISSION.RMPA."""
    import rmpa_legacy
    ids = iter(range(1, 1 << 30))
    wps, routes = [], []
    for rname, pts in sc.routes.items():
        base = len(wps)
        for k, p in enumerate(pts):
            wname = f'{rname}{k + 1}'
            wps.append({'index': base + k, 'links': [base + k + 1] if k + 1 < len(pts) else [], 'id': next(ids),
                        'namelen': len(wname), 'name': wname, 'pos': _vec(p),
                        'props': {'items': [('rmpa_float_WayPointWidth', '-1')]}})
        routes.append({'i0': -1, 'namelen': len(rname), 'name': rname, 'idx': list(range(base, base + len(pts)))})
    sets = [{'i0': -1, 'namelen': len(name), 'name': name,
             'items': [{'id': next(ids), 'pos': _vec(pos), 'face': _vec(face), 'namelen': len(name), 'name': name,
                        'props': {'items': []}}]}
            for name, (pos, face) in sc.spawns.items()]
    empty = {'i0': -1, 'namelen': 0, 'name': '', 'items': []}
    t = {'version': 1, 'h28': 0, 'h2c': 0,
         'routes': {'list': [{'i0': -1, 'namelen': 0, 'name': '', 'routes': routes, 'wps': wps}]},
         'shapes': {'list': [dict(empty)]}, 'cameras': {'list': [dict(empty)]},
         'points': {'list': [dict(empty, items=sets)]}}
    return rmpa_legacy.encode6(t)


def mac(sc: Scene, template_mac: bytes) -> bytes:
    """The template's (IG_TEST_BLUEFLD) wire class, its map.rmpa with the move limit over the ground, externals.sgo
    naming the terrain piece's FMB (version 258, every stock map's), and the mapb / mapo; the stock member order."""
    import bigmap
    import sgo
    import sk_map
    t = bigmap.Marc.parse(template_mac)
    tb = bigmap.MapB(t.get('map.mapb'))
    out = bigmap.Marc(t.version, [('map.rmpa', map_rmpa(t.get('map.rmpa'), sc)),
                                  ('elec_wire_default.erb', t.get('elec_wire_default.erb')),
                                  ('externals.sgo', sgo.write_depth_first(sk_map.SGO_VERSION,
                                                                          {'resource': [f'{sc.spec.piece}.fmb']})),
                                  ('map.mapb', mapb(sc, _template_sgo(tb))),
                                  ('map.mapo', mapo(sc))])
    return out.build()


def mapinfo(sc: Scene) -> bytes:
    """<NAME>.MAPINFO.JSON: what the files cannot say (the FMB has layer weights, no material): per terrain layer
    (= colour array slice) its material and hardness 0-3, per model its hardness (its largest material's)."""
    d = {'version': 1, 'map': sc.spec.name, 'piece': sc.spec.piece, 'navigation': 'generated',
         'layers': [{'slice': k, 'material': layer['material'], 'hardness': layer['hardness']}
                    for k, layer in enumerate(sc.ground.layers)],
         'default_hardness': sc.spec.default_hardness,
         'models': {m.name: {'node': m.node, 'hardness': m.hardness,
                             'instances': sum(1 for p in sc.placements if p.model == m.name)}
                    for m in sc.models.values()}}
    return json.dumps(d, indent=1, ensure_ascii=False).encode('utf-8')


def fmb_file(spec: MapSpec) -> str:
    return f'{spec.piece.upper()}.FMB'


def build_files(sc: Scene, read: Callable[[str], bytes], say: Callable[[str], None] = say_default) -> dict[str, bytes]:
    """{file: bytes} of the map; `read` reads a stock MAP file (edf41_maps.Archives.read)."""
    import map_build
    import import_navmesh
    import mdb
    import nvmd
    import sk_map
    flat = [f for f in mdb.rab_read(read(sk_map.FLAT_NORMAL_RAB)).files if f.name == sk_map.FLAT_NORMAL]
    if len(flat) != 1:
        raise ValueError(f'{sk_map.FLAT_NORMAL} is not in {sk_map.FLAT_NORMAL_RAB}')
    name = sc.spec.name
    files = {f'{name}.MAC': mac(sc, read(map_build.TEMPLATE_MAC)),
            f'{name}.MAD': mad(sc, read(map_build.DONOR_MAD)),
            f'{name}.RAB': rab(sc, flat[0].stored, say),
            fmb_file(sc.spec): fmb(sc, read(sk_map.DONOR_FMB)),
            f'{name}.MAPINFO.JSON': mapinfo(sc)}
    import edf6native
    use_3d = edf6native.lib() is not None
    for suffix, large in (('NAVMESH', False), ('NAVMESH_H', True)):
        template_name = f'{sc.spec.donor}.{suffix}.HKT'
        try:
            template = read(template_name)
        except KeyError:
            raise ImportError_(f'原版地图没有导航模板 {template_name}') from None
        if use_3d:
            mesh = import_navmesh.bake_scene(sc, large)
            n_sec = len(mesh.sections)
            n_faces = mesh.total_faces
            n_clusters = mesh.total_clusters
        else:
            mesh = import_navmesh.geometry(sc, large)
            n_sec = 1
            n_faces = len(mesh.faces)
            n_clusters = len(mesh.centres)
        files[f'{name}.{suffix}.HKT'] = import_navmesh.hkt(template, mesh)
        files[f'{name}.{suffix}.NVMD'] = nvmd.sections(n_sec)
        say(f'  {suffix}: {n_sec} 个区块、{n_faces} 个可通行面、{n_clusters} 个寻路分区')
    return files


# ------------------------------------------------------------------------------------------------ check

def check(name: str, files: dict[str, bytes], render_collision: list[str]) -> tuple[list[str], list[str]]:
    """The built files read back (with tools/terrain_check's collision reader, ray grid and open edges): (errors, notes).

    - MAC: the members, the terrain def / record, every model def has its mdb in the RAB, externals name the FMB;
    - RAB: the terrain colour array's layout covers the FMB's slices, the normal is there, every texture an mdb names;
    - MAD: the ground body and every model's; the ground body closed inside (no open edge off its rim) and the FMB's
      vertices on it (|dy| <= GROUND_TOL); the models in `render_collision` (collision = their own triangles) with every
      upward render vertex on their collision (|dy| <= OBJECT_TOL); the other models' open collision edges as notes."""
    import numpy as np
    import bigmap
    import mdb
    import sgo
    import sk_map
    import terrain_check as ts
    errors: list[str] = []
    notes: list[str] = []
    if (any(f'{name}.{s}' in files for s in NAVMESH)
            or json.loads(files.get(f'{name}.MAPINFO.JSON', b'{}')).get('navigation') == 'generated'):
        import import_navmesh
        import nvmd
        for prefix in ('NAVMESH', 'NAVMESH_H'):
            try:
                import_navmesh.verify(files[f'{name}.{prefix}.HKT'])
                nvmd.validate(files[f'{name}.{prefix}.NVMD'])
            except (KeyError, ValueError, IndexError, struct.error) as exc:
                errors.append(f'{prefix}: {exc}')
    base = name.lower()
    piece = f'{base}_ground'
    for fn in (f'{name}.MAC', f'{name}.MAD', f'{name}.RAB', f'{piece.upper()}.FMB'):
        if fn not in files:
            return [f'缺文件 {fn}'], notes
    m = bigmap.Marc.parse(files[f'{name}.MAC'])
    members = [n for n, _ in m.files]
    if members != ['map.rmpa', 'elec_wire_default.erb', 'externals.sgo', 'map.mapb', 'map.mapo']:
        errors.append(f'MAC 成员不对：{members}')
        return errors, notes
    ext = sgo.load(data=m.get('externals.sgo'))
    if ext != {'resource': [f'{piece}.fmb']}:
        errors.append(f'externals.sgo 不对：{ext}')
    mb = bigmap.MapB(m.get('map.mapb'))
    mo = bigmap.MapO(m.get('map.mapo'))
    defs = [mb.def_name(k) for k in range(mb.def_n)]
    if defs[:1] != [f'{piece}.fmep'] or mb.pos(0) != (0.0, 0.0, 0.0) or mb.def_index(0) != 0:
        errors.append('地形块 def / 记录不对')
    if mo.ent_n != mb.rec_n or mo.obj_n != mb.rec_n:
        errors.append(f'mapo 条目 {mo.ent_n} / {mo.obj_n} 与 mapb 记录 {mb.rec_n} 不符')
    r = mdb.rab_read(files[f'{name}.RAB'])
    have = {f.name: f for f in r.files}
    folders = [f.folder for f in r.files]
    if folders != sorted(folders):
        errors.append('RAB 成员没按 TEXTURE / MODEL / HD-TEXTURE 排')
    models = [d[:-4] for d in defs[1:]]
    placed = {}
    md_of: dict[str, Any] = {}
    for i in range(mb.rec_n):
        placed.setdefault(mb.def_name(mb.def_index(i))[:-4], []).append(mb.pos(i))
    for model in models:
        if f'{model}.mdb' not in have:
            errors.append(f'RAB 缺 {model}.mdb')
            continue
        md = md_of[model] = mdb.mdb_read(have[f'{model}.mdb'].data)
        for t in md.textures:
            if t.filename not in have or (have[t.filename].folder == 2 and f'{t.filename[:-4]}.lod.dds' not in have):
                errors.append(f'{model}.mdb 用的贴图 {t.filename} 不在 RAB 里')
    color = have.get(f'{base}_color.dds')
    if color is None or f'{base}_normal.dds' not in have:
        errors.append(f'RAB 缺地形贴图 {base}_color.dds / {base}_normal.dds')
        return errors, notes
    try:
        _w, _h, _mips, slices, _stride = sk_map._color_array_layout(color.data)
    except ValueError as e:
        errors.append(f'{base}_color.dds：{e}')
        return errors, notes
    fpts = np.unique(ts.fmb_triangles(files[f'{piece.upper()}.FMB']).reshape(-1, 3), axis=0)
    col = ts.Collision(_hkt(files[f'{name}.MAD']))
    if f'{piece}.{piece}' not in col.bodies:
        errors.append(f'MAD 缺地面碰撞体 {piece}.{piece}')
        return errors, notes
    gtri = col.body_tris(f'{piece}.{piece}')
    es = _open_edges(ts, gtri)
    if es['inner']:
        errors.append(f'地面碰撞有 {es["inner"]} 条内部开口边（不闭合）')
    dy = ts.Grid(gtri).nearest_dy(fpts)
    st = _dy_stats(dy)
    if st['miss'] or st.get('max', 0.0) > GROUND_TOL:
        errors.append(f'FMB 渲染与地面碰撞高差超限：{st}')
    notes.append(f'地面：碰撞 {len(gtri)} 个三角形，渲染顶点 {len(fpts)} 个，高差最大 {st.get("max", 0.0):.4f} 米；'
                 f'贴图数组 {slices} 层')
    for body in col.bodies:
        owner = body.split('.', 1)[0]
        if owner != piece and owner not in models:
            errors.append(f'碰撞体 {body} 不属于任何模型')
    for model in models:
        body = f'{model}.{model}'
        if body not in col.bodies:
            if model in render_collision:
                errors.append(f'{model} 应有碰撞体 {body}')
            continue
        tri = col.body_tris(body)
        es = _open_edges(ts, tri)
        if model not in render_collision:
            if es['open']:
                notes.append(f'{model}（COL_ 碰撞）有 {es["open"]} 条开口边')
            continue
        if es['open']:
            notes.append(f'{model} 的网格有 {es["open"]} 条开口边（不闭合的网格，碰撞照原样）')
        up = np.unique(ts.ground_tris(ts.mdb_triangles(md_of[model])).reshape(-1, 3), axis=0)   # upward faces' vertices
        if not len(up):
            continue
        d = ts.Grid(tri).nearest_dy(up)
        s = _dy_stats(d)
        if s['miss'] or s.get('max', 0.0) > OBJECT_TOL:
            errors.append(f'{model} 渲染与碰撞高差超限：{s}')
    return errors, notes


def _open_edges(ts: Any, tri: Any) -> dict[str, int]:
    """terrain_check's open edges of `tri` (welded within its WELD): all of them and those not on the mesh's outer XZ box
    (within its RIM: the inner ones, a hole in a mesh that should be closed)."""
    import numpy as np
    flat = ts.open_edges(tri)
    if not len(flat):
        return {'open': 0, 'inner': 0}
    mid = ts.tri_edges(tri).reshape(-1, 2, 3)[flat].mean(1)
    lo, hi = tri.reshape(-1, 3).min(0), tri.reshape(-1, 3).max(0)
    rim = ((np.abs(mid[:, 0] - lo[0]) < ts.RIM) | (np.abs(mid[:, 0] - hi[0]) < ts.RIM)
           | (np.abs(mid[:, 2] - lo[2]) < ts.RIM) | (np.abs(mid[:, 2] - hi[2]) < ts.RIM))
    return {'open': int(len(flat)), 'inner': int((~rim).sum())}


def _dy_stats(dy: Any) -> dict[str, float]:
    """Render-to-collision height gaps (nan: no collision on the vertical): n, miss, and of the hits p50 / max |dy|."""
    import numpy as np
    hit = dy[~np.isnan(dy)]
    out: dict[str, float] = {'n': len(dy), 'miss': len(dy) - len(hit)}
    if len(hit):
        out.update(p50=float(np.percentile(np.abs(hit), 50)), max=float(np.abs(hit).max()))
    return out


def _hkt(mad_bytes: bytes) -> bytes:
    import bigmap
    return bigmap.Marc.parse(mad_bytes).get('collision.hkt')


# ------------------------------------------------------------------------------------------------ build

def default_out() -> str:
    return obj_model.model_roots()[0]


def build(gltf_path: str, spec_path: str, out: str, game_root: str | None = None,
          say: Callable[[str], None] = say_default) -> dict:
    """Build the map into `out`/imported_maps and record it in the index; raises ImportError_ on a scene it refuses
    and ValueError when the built files fail check()."""
    import edf41_maps
    import gamedir
    spec = load_spec(spec_path)
    root = game_root or gamedir.find()
    if root is None:
        raise ImportError_('找不到 EDF6（模板地图与天气、寻路要从原版读）：用 --game 指定游戏目录')
    e6 = edf41_maps.Archives(root)
    try:
        e6.read(f'{spec.name}.MAC')
    except KeyError:
        pass
    else:
        raise ImportError_(f'{spec.name} 是原版地图名：新地图要用新名字（不顶替原版槽位）')
    for fn in [f'{spec.donor}_{w}.{ext}' for w in spec.weathers for ext in ('MAE', 'RAB')]:
        try:
            e6.read(fn)
        except KeyError:
            raise ImportError_(f'donor {spec.donor} 没有天气文件 {fn}') from None
    say(f'{spec.name}: 读 {gltf_path} ...')
    sc = scene_of(gltf_path, spec, say)
    files = build_files(sc, e6.read, say)
    render_collision = sorted(m.name for m in sc.models.values() if m.from_render)
    errors, notes = check(spec.name, files, render_collision)
    for n in sc.notes + notes:
        say(f'  注意：{n}')
    if errors:
        raise ValueError('生成的文件没通过检查：\n  ' + '\n  '.join(errors))
    folder = os.path.join(out, MODEL_DIR)
    os.makedirs(folder, exist_ok=True)
    index_path = os.path.join(folder, INDEX)
    index = json.load(open(index_path, encoding='utf-8')) if os.path.exists(index_path) else {}
    if index.get('version') != VERSION:
        index = {'version': VERSION, 'maps': {}}
    rmpa_name = f'{spec.name}.MISSION.RMPA'
    for fn, data in list(files.items()) + [(rmpa_name, mission_rmpa(sc))]:
        with open(os.path.join(folder, fn), 'wb') as f:
            f.write(data)
        say(f'  {fn}: {len(data) / 1e6:.2f} MB')
    lo, hi = sc.bounds
    player = spec.player_spawn or next(iter(sc.spawns), None)
    index['maps'][spec.name] = {
        'donor': spec.donor, 'weathers': spec.weathers, 'label': spec.label,
        'files': {fn: hashlib.sha256(d).hexdigest() for fn, d in files.items()},
        'bounds': [[round(float(v), 2) for v in lo], [round(float(v), 2) for v in hi]],
        'spawns': {k: [round(v, 2) for v in p] for k, (p, _f) in sc.spawns.items()},
        'player_spawn': player, 'mission_rmpa': rmpa_name, 'render_collision': render_collision}
    with open(index_path, 'w', encoding='utf-8') as f:
        json.dump(index, f, indent=1, ensure_ascii=False)
    return index


# ------------------------------------------------------------------------------------------------ install

def files_of(name: str, entry: dict) -> list[str]:
    """The Mods paths map `name` installs."""
    return ([f'MAP/{fn}' for fn in entry['files']]
            + [f'MAP/{name}_{w}.{ext}' for w in entry['weathers'] for ext in ('MAE', 'RAB')]
            + [f'MAP/{name}.{n}' for n in NAVMESH if f'{name}.{n}' not in entry['files']])


def _index(folder: str | None) -> dict:
    if folder is None or not os.path.isfile(os.path.join(folder, INDEX)):
        return {}
    with open(os.path.join(folder, INDEX), encoding='utf-8') as f:
        index = json.load(f)
    return index.get('maps', {}) if index.get('version') == VERSION else {}


def install_files(name: str, entry: dict, folder: str, read: Callable[[str], bytes]) -> dict[str, bytes]:
    """Resolve one packaged map and its stock dependencies before modifying Mods."""
    files: dict[str, bytes] = {}
    donor = entry['donor']
    for w in entry['weathers']:
        for ext in ('MAE', 'RAB'):
            files[f'MAP/{name}_{w}.{ext}'] = read(f'{donor}_{w}.{ext}')
    nav_count = sum(f'{name}.{n}' in entry['files'] for n in NAVMESH)
    if nav_count == 0:
        for n in NAVMESH:
            files[f'MAP/{name}.{n}'] = read(f'{donor}.{n}')
    elif nav_count != len(NAVMESH):
        raise ValueError('导入图的导航文件不完整')
    bad = []
    for fn, sha in entry['files'].items():
        path = os.path.join(folder, fn)
        if not os.path.isfile(path):
            bad.append(fn)
            continue
        with open(path, 'rb') as f:
            data = f.read()
        if sha256(data) != sha:
            bad.append(fn)
        else:
            files[f'MAP/{fn}'] = data
    if bad:
        raise ValueError(f"导入地图的文件缺失或内容不对：{', '.join(bad)}")
    return files


def install(root: str, say: Callable[[str], None] = say_default, *,
            final_pass: bool = True) -> tuple[list[str], list[tuple[str, str]]]:
    """Every map of the model pack's imported_maps written as OWNER's; (paths written, [(map, why not)]). Whatever OWNER
    installed before and no map installs now is released. No imported map: nothing to say, nothing installed.
    Only the full installer runs a final navigation pass to recheck the new geometry."""
    import edf41_maps
    import rebuild_navigation
    led = ledger.Ledger(root)
    written: list[str] = []
    skipped: list[tuple[str, str]] = []
    wanted: set[str] = set()
    folder = obj_model.model_dir(MODEL_DIR)
    maps = _index(folder)
    e6 = None
    if maps:
        try:
            e6 = edf41_maps.Archives(root)
        except (OSError, ValueError, struct.error) as e:
            skipped += [(name, f'读不了 EDF6 的档案（借用的天气 / 寻路文件在里面）：{type(e).__name__}: {e}') for name in maps]
    for name, entry in maps.items() if e6 is not None else ():
        foreign = [rel for rel in files_of(name, entry) if led.blocked(OWNER, rel)]
        if foreign:
            skipped.append((name, f"Mods 里已有别的 MOD 的文件：{', '.join(foreign)}"))
            continue
        donor = entry['donor']
        try:
            files = install_files(name, entry, folder, e6.read)
        except KeyError as e:
            skipped.append((name, f'EDF6 里没有借用的天气 / 寻路文件 {e}'))
            continue
        except ValueError as e:
            skipped.append((name, str(e)))
            continue
        nav_note = (tr('自有导航网格', 'map-specific navigation') if f'{name}.{NAVMESH[0]}' in entry['files']
                    else tr('模板导航网格', 'donor navigation'))
        say(tr(f"  导入的地图 {name}（{entry['label']}，{donor} 天气，{nav_note}）",
               f"  Imported map {name} ({entry['label']}, {donor} weather, {nav_note})"))
        wanted.update(ledger.key(rel) for rel in files)
        mine = set(led.owned_by(OWNER))
        for rel, data in files.items():
            if ledger.key(rel) in mine and (sha256_file(led.disk(rel)) == sha256(data)
                                            or (final_pass and rebuild_navigation.finalized(led, rel))):
                continue
            led.put(OWNER, rel, data, written=written)
    led.release(OWNER, sorted(set(led.owned_by(OWNER)) - wanted))
    return written, skipped


def remove(root: str) -> tuple[list[str], list[str]]:
    led = ledger.Ledger(root)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)


# ------------------------------------------------------------------------------------------------ trial (developer)

def trial_mission(name: str, entry: dict, folder: str, game_root: str) -> dict[str, bytes]:
    """{file: bytes} of a mission that loads map `name` in its first weather with the player at its player spawn:
    tools/make_xm_maps.py's trial script (the same smallest mission) naming that point, and the map's own
    MISSION.RMPA; for tests/autopilot/drive.py run ... --place."""
    import make_xm_maps
    player = entry.get('player_spawn')
    if not player:
        raise ImportError_(f'{name} 没有 SPAWN_ 点：试跑要一个出生点')
    ac = make_xm_maps.trial_mission(name, entry, game_root)['MISSION.AC']
    stock = 'CreatePlayer("プレイヤー");'.encode('utf-8')
    if ac.count(stock) != 1:
        raise ValueError('make_xm_maps.trial_mission no longer has one CreatePlayer("プレイヤー")')
    with open(os.path.join(folder, entry['mission_rmpa']), 'rb') as f:
        points = f.read()
    return {'MISSION.AC': ac.replace(stock, f'CreatePlayer("{player}");'.encode('utf-8')), 'MISSION.RMPA': points}


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    sub = ap.add_subparsers(dest='cmd', required=True)
    b = sub.add_parser('build')
    b.add_argument('gltf')
    b.add_argument('spec')
    b.add_argument('--out', default=None)
    b.add_argument('--game', default=None)
    c = sub.add_parser('check')
    c.add_argument('map')
    c.add_argument('--out', default=None)
    t = sub.add_parser('trial')
    t.add_argument('map')
    t.add_argument('dest')
    t.add_argument('--out', default=None)
    t.add_argument('--game', default=None)
    for cmd in ('install', 'remove'):
        sub.add_parser(cmd).add_argument('game')
    a = ap.parse_args(argv)
    folder = os.path.join(a.out or default_out(), MODEL_DIR) if a.cmd in ('build', 'check', 'trial') else None
    try:
        if a.cmd == 'build':
            build(a.gltf, a.spec, a.out or default_out(), a.game)
        elif a.cmd in ('check', 'trial'):
            entry = _index(folder).get(a.map)
            if entry is None:
                print(f'{folder} 的 {INDEX} 里没有 {a.map}')
                return 2
            if a.cmd == 'check':
                files = {}
                for fn in entry['files']:
                    with open(os.path.join(folder, fn), 'rb') as f:
                        files[fn] = f.read()
                if entry.get('layout') == 'stock-city-overlay':
                    import city_overlay
                    errors = city_overlay.check(a.map, files, entry['files'], entry['overlay_models'])
                    notes = []
                else:
                    errors, notes = check(a.map, files, entry['render_collision'])
                for n in notes:
                    print('注意', n)
                for e in errors:
                    print('错误', e)
                return 1 if errors else 0
            os.makedirs(a.dest, exist_ok=True)
            import gamedir
            game = a.game or gamedir.find()
            if game is None:
                print('找不到 EDF6：用 --game 指定游戏目录')
                return 2
            for fn, data in trial_mission(a.map, entry, folder, game).items():
                with open(os.path.join(a.dest, fn), 'wb') as f:
                    f.write(data)
        elif a.cmd == 'install':
            written, skipped = install(a.game, final_pass=False)
            for p in written:
                print('写入', p)
            for n, why in skipped:
                print('跳过', n, why)
        else:
            deleted, kept = remove(a.game)
            print('删除', len(deleted), '保留', len(kept))
    except ImportError_ as e:
        print('错误：', e)
        return 2
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
