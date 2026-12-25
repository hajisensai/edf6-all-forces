"""The ground collision of a city map's ground block cut into cells (map redesign, docs/plans/plan-2026-11-29-map-redesign.md,
"层 D 补充"; the dig of a model block at run time).

A city map's ground is one hknpCompressedMeshShape per ground body of a big mdx block (tens of thousands of triangles in
a few hundred sections). A pit dug at run time closes the collision above it by switching off whole instances of a
compound (hknpShapeInstance flag bit 0x40, the way the FMB ground's tiles are closed), and a single mesh has nothing to
switch off. `retile` replaces each such body's shape by an hknpCompoundShape of compressed meshes, one XZ cell of
TILE_CITY metres (cell (i, k) is [i * T, (i + 1) * T) x [k * T, (k + 1) * T) in the body's own space) per mesh:

  * Every triangle is polygon-clipped at the cell boundaries (not assigned by its centroid) and the pieces are fan-
    triangulated: a triangle across a boundary becomes up to 3 pieces, each with its parent's material value (the
    primitiveDataRuns value, an index into the body's hknpMaterialPalette, which is keyed by the body's name: the name
    and the cinfo stay as they were, only the shape is replaced).
  * A cell holding more than one section's limit (hkcms_build.MAX_PRIMS primitives / MAX_VERTS vertices) is split again
    (hkcms_build.soup_tiles): several meshes of one cell; every mesh is a direct instance of the compound (flags 0x40).
  * Bodies that are not a single compressed mesh are left as they are: a body already a compound (an earlier `retile`,
    a stock ground made of tiles), the convex bodies. So `retile` of its own result changes nothing, and the pipeline
    (strip / build) is stable without any bookkeeping in the file.

`body_stats` reads a collision.hkt back (XZ area, area per material value, instances, cells) and `compare` says what a
retile may not have changed: the XZ coverage (within AREA_TOLERANCE) and the distribution of the material values.
"""
from __future__ import annotations

import contextlib
import hashlib
from dataclasses import dataclass, field
from typing import Iterator

import numpy as np

import hkcms
import hkcms_build
import hkfile
import hktag

TILE_CITY = 32.0            # m: the XZ cell of a retiled ground body
AREA_TOLERANCE = 1e-3       # of a body's XZ area: what `compare` lets coverage and each material's area move by
CELL_EPS = 1e-3             # m: a mesh's vertices may lie this far outside its cell (the mesh codec's quantisation)
MIN_AREA = 1e-9             # m^2: pieces of a clipped triangle below this are dropped (a vertex on a boundary)
MAX_INSTANCES = 1 << 20     # a compound's instances (its shape key's bits)


# ------------------------------------------------------------------------------------------------ cutting


def _clip(tri: np.ndarray, val: np.ndarray, axis: int, b: np.ndarray, low: bool) -> tuple[np.ndarray, np.ndarray]:
    """The part of triangles `tri` (n, 3, 3) with coordinate `axis` <= b[i] (low) or >= b[i], as triangles (a fan of the
    clipped polygon, the winding kept), and each piece's value."""
    s = (b[:, None] - tri[:, :, axis]) if low else (tri[:, :, axis] - b[:, None])      # >= 0: the kept side
    inside = s >= 0
    count = inside.sum(1)
    out_t, out_v = [], []

    def cross(sel: np.ndarray, i: int, j: int) -> np.ndarray:
        """Where the edge from vertex i to vertex j of the triangles `sel` meets the boundary."""
        p, q = tri[sel, i], tri[sel, j]
        sp, sq = s[sel, i], s[sel, j]
        pt = p + (sp / (sp - sq))[:, None] * (q - p)
        pt[:, axis] = b[sel]
        return pt

    whole = count == 3
    out_t.append(tri[whole])
    out_v.append(val[whole])
    for r in range(3):
        one = (count == 1) & inside[:, r]
        if one.any():
            out_t.append(np.stack([tri[one, r], cross(one, r, (r + 1) % 3), cross(one, (r + 2) % 3, r)], 1))
            out_v.append(val[one])
        two = (count == 2) & ~inside[:, r]
        if two.any():
            r1, r2 = (r + 1) % 3, (r + 2) % 3
            p2, p1 = cross(two, r2, r), cross(two, r, r1)
            out_t.append(np.stack([tri[two, r1], tri[two, r2], p2], 1))
            out_t.append(np.stack([tri[two, r1], p2, p1], 1))
            out_v.append(val[two])
            out_v.append(val[two])
    t, v = np.concatenate(out_t), np.concatenate(out_v)
    area = np.linalg.norm(np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]), axis=1) * 0.5
    keep = area >= MIN_AREA
    return t[keep], v[keep]


def cut_axis(tri: np.ndarray, val: np.ndarray, axis: int, size: float) -> tuple[np.ndarray, np.ndarray]:
    """Triangles (n, 3, 3) cut at every multiple of `size` of coordinate `axis`: each piece lies between two neighbouring
    multiples. Values (n,) go with the pieces. Each round cuts what still spans several cells at the first boundary past
    its lowest vertex: the low side is final, the high side (every vertex at or past the boundary, so it starts in a
    later cell) goes on."""
    done_t, done_v = [], []
    cur, cv = tri, val
    while len(cur):
        c0 = np.floor(cur[:, :, axis].min(1) / size + 1e-9)
        c1 = np.maximum(np.ceil(cur[:, :, axis].max(1) / size - 1e-9) - 1, c0)
        one = c0 == c1
        done_t.append(cur[one])
        done_v.append(cv[one])
        many = ~one
        if not many.any():
            break
        t, v, b = cur[many], cv[many], (c0[many] + 1) * size
        lo, lv = _clip(t, v, axis, b, True)
        done_t.append(lo)
        done_v.append(lv)
        cur, cv = _clip(t, v, axis, b, False)
    if not done_t:
        return np.zeros((0, 3, 3)), np.zeros(0, dtype=np.uint16)
    return np.concatenate(done_t), np.concatenate(done_v)


def cut_cells(tri: np.ndarray, val: np.ndarray, size: float = TILE_CITY) -> tuple[np.ndarray, np.ndarray]:
    """`tri` cut at the multiples of `size` along x, then along z: every piece lies in one XZ cell."""
    tri, val = cut_axis(np.asarray(tri, dtype=np.float64), np.asarray(val, dtype=np.uint16), 0, size)
    return cut_axis(tri, val, 2, size)


def cell_of(tri: np.ndarray, size: float = TILE_CITY) -> np.ndarray:
    """(n, 2) integer cell (i, k) of each piece (the cell of its centroid: a piece lies inside one)."""
    c = tri.mean(1)
    return np.floor(np.stack([c[:, 0], c[:, 2]], 1) / size).astype(np.int64)


def xz_area(tri: np.ndarray) -> np.ndarray:
    """The area of each triangle's projection on the XZ plane."""
    a, b, c = tri[:, 0], tri[:, 1], tri[:, 2]
    return np.abs((b[:, 0] - a[:, 0]) * (c[:, 2] - a[:, 2]) - (c[:, 0] - a[:, 0]) * (b[:, 2] - a[:, 2])) * 0.5


def area_by_value(tri: np.ndarray, val: np.ndarray) -> dict[int, float]:
    """XZ area of each material value."""
    if not len(tri):
        return {}
    a = xz_area(tri)
    return {int(v): float(a[val == v].sum()) for v in np.unique(val)}


# ------------------------------------------------------------------------------------------------ the compound


def cells_of(tri: np.ndarray, val: np.ndarray, size: float = TILE_CITY
             ) -> list[tuple[tuple[int, int], np.ndarray, np.ndarray]]:
    """[(cell, triangles, values)] of triangles already cut by `cut_cells`, cells in (i, k) order."""
    if not len(tri):
        return []
    cell = cell_of(tri, size)
    order = np.lexsort((cell[:, 1], cell[:, 0]))
    cell, tri, val = cell[order], tri[order], val[order]
    cut = np.flatnonzero(np.any(cell[1:] != cell[:-1], axis=1)) + 1
    starts = np.concatenate([[0], cut])
    ends = np.concatenate([cut, [len(cell)]])
    return [((int(cell[a, 0]), int(cell[a, 1])), tri[a:e], val[a:e]) for a, e in zip(starts, ends)]


def ground_compound(b: hkcms_build.Builder, tri: np.ndarray, val: np.ndarray, text: str, size: float = TILE_CITY
                    ) -> tuple[hkfile.Block, int, int, int]:
    """(an hknpCompoundShape of one compressed mesh per cell of the triangles `tri` (n, 3, 3) with material values `val`
    (a cell over one section's limit: several meshes), cells, meshes, triangles after the cut). Always a compound, even
    of one mesh: the run time closes its instances."""
    cut_t, cut_v = cut_cells(tri, val, size)
    meshes, cells = [], 0
    for _cell, t, v in cells_of(cut_t, cut_v, size):
        cells += 1
        meshes += _meshes(t, v)
    return _compound(b, meshes, text), cells, len(meshes), len(cut_t)


_MADE: dict[bytes, list[hkcms_build.Mesh]] | None = None    # within `made`: a soup's content -> its meshes


@contextlib.contextmanager
def made() -> Iterator[None]:
    """Within it, `_meshes` of a soup of the same content (its triangles' and values' bytes) is made once: a map's
    underlay retiles and splits its blocks again in every pass (map_underlay.build: IG_CRATER601 made 55 352 soups, 11 975
    of them different). The meshes are shared (their arrays read-only), freed on leaving."""
    global _MADE
    outer = _MADE
    if outer is None:
        _MADE = {}
    try:
        yield
    finally:
        _MADE = outer


def _meshes(tri: np.ndarray, val: np.ndarray) -> list[hkcms_build.Mesh]:
    """The compressed meshes of a triangle soup (several when it is over one section's limit)."""
    if _MADE is None:
        return _make_meshes(tri, val)
    h = hashlib.sha256(repr((tri.dtype.str, tri.shape, val.dtype.str, val.shape)).encode())
    h.update(np.ascontiguousarray(tri).tobytes())
    h.update(np.ascontiguousarray(val).tobytes())
    key = h.digest()
    if key not in _MADE:
        got = _make_meshes(tri, val)
        for m in got:
            for a in (m.domain, m.sv, m.pos, m.prims, m.values, m.boxes):
                a.setflags(write=False)
        _MADE[key] = got
    return list(_MADE[key])


def _make_meshes(tri: np.ndarray, val: np.ndarray) -> list[hkcms_build.Mesh]:
    return [hkcms_build.make_mesh(verts, prims, vals) for verts, prims, vals in hkcms_build.soup_tiles(tri, val, quads=True)]


def _compound(b: hkcms_build.Builder, meshes: list[hkcms_build.Mesh], text: str) -> hkfile.Block:
    """An hknpCompoundShape of one instance per mesh, in order."""
    if not meshes:
        raise ValueError('no triangles')
    if len(meshes) >= MAX_INSTANCES:
        raise ValueError(f'{len(meshes)} meshes in one compound')
    so = b.string_object(text)
    trees = hkcms_build.section_trees([(m.boxes, m.domain) for m in meshes])
    shapes = [b.mesh(m, so, t) for m, t in zip(meshes, trees)]
    return b.compound(shapes, [m.domain for m in meshes], [(m.max_key + 1).bit_length() for m in meshes], so)


# ------------------------------------------------------------------------------------------------ read back


@dataclass
class BodyStat:
    """What a body's collision is: triangles, XZ area, XZ area of each material value, and for a compound its instances
    and the XZ cells they lie in."""
    name: str
    kind: str                                  # 'mesh' | 'compound' | other shape type
    triangles: int = 0
    area: float = 0.0
    by_value: dict[int, float] = field(default_factory=dict)
    instances: int = 0
    cells: int = 0
    tiled: bool = False                        # a compound whose every instance lies in one cell of TILE_CITY


def stat_of(name: str, tri: np.ndarray, val: np.ndarray, kind: str, boxes: list[tuple[np.ndarray, np.ndarray]] | None = None,
            size: float = TILE_CITY) -> BodyStat:
    st = BodyStat(name, kind, len(tri), float(xz_area(tri).sum()) if len(tri) else 0.0, area_by_value(tri, val))
    if boxes is not None:
        st.instances = len(boxes)
        ids = set()
        tiled = bool(boxes)
        for lo, hi in boxes:                    # each instance's XZ extent
            c = np.floor((lo + hi) * 0.5 / size).astype(np.int64)
            ids.add((int(c[0]), int(c[1])))
            if np.any(lo < c * size - CELL_EPS) or np.any(hi > (c + 1) * size + CELL_EPS):
                tiled = False
        st.cells, st.tiled = len(ids), tiled
    return st


def body_stats(hkt: bytes, models: set[str] | None = None) -> dict[str, BodyStat]:
    """Every mesh / compound body of the file (those of `models`: the part of the name before its first '.', lower case;
    None: all) read back."""
    tag = hktag.Tag(hkt)
    buf = bytearray(hkt)
    out: dict[str, BodyStat] = {}
    for name, item in hkcms.bodies(tag).items():
        if models is not None and name.split('.', 1)[0].lower() not in models:
            continue
        kind = tag.item(item)[0]
        if kind == 'hknpCompressedMeshShape':
            c = hkcms.Cms(tag, buf, item)
            out[name] = stat_of(name, c.triangles(), c.triangle_values(), 'mesh')
        elif kind == 'hknpCompoundShape':
            if hkcms.compound_unsupported(tag, buf, item) is not None:
                out[name] = BodyStat(name, 'compound')
                continue
            comp = hkcms.Compound(tag, buf, item)
            tris = [c.triangles() for c in comp.instances]
            vals = [c.triangle_values() for c in comp.instances]
            boxes = []
            for t in tris:
                p = t.reshape(-1, 3)
                boxes.append((np.array([p[:, 0].min(), p[:, 2].min()]), np.array([p[:, 0].max(), p[:, 2].max()]))
                             if len(p) else (np.zeros(2), np.zeros(2)))
            allt = np.concatenate(tris) if tris else np.zeros((0, 3, 3))
            allv = np.concatenate(vals) if vals else np.zeros(0, dtype=np.uint16)
            out[name] = stat_of(name, allt, allv, 'compound', boxes)
    return out


def compare(before: dict[str, BodyStat], after: dict[str, BodyStat]) -> list[str]:
    """What a retile may not have changed, for each body of `before` that became a compound: the XZ area within
    AREA_TOLERANCE of it, the area of every material value within AREA_TOLERANCE of the body's area (so no value gained or
    lost), every instance within one cell. A body whose kind did not change must be as it was."""
    out: list[str] = []
    for name, b in before.items():
        a = after.get(name)
        if a is None:
            out.append(f'{name}: gone')
            continue
        if b.kind == a.kind and b.tiled == a.tiled:
            if (b.triangles, round(b.area, 3)) != (a.triangles, round(a.area, 3)):
                out.append(f'{name}: changed although it is not retiled')
            continue
        tol = AREA_TOLERANCE * max(b.area, 1.0)
        if abs(a.area - b.area) > tol:
            out.append(f'{name}: XZ area {b.area:.1f} -> {a.area:.1f} m2 ({(a.area - b.area) / max(b.area, 1e-9):+.4%})')
        for v in sorted(set(b.by_value) | set(a.by_value)):
            x, y = b.by_value.get(v, 0.0), a.by_value.get(v, 0.0)
            if abs(x - y) > tol:
                out.append(f'{name}: material value {v}: XZ area {x:.1f} -> {y:.1f} m2')
        if not a.tiled:
            out.append(f'{name}: not tiled (an instance is not within one {TILE_CITY:g} m cell)')
    return out


# ------------------------------------------------------------------------------------------------ retile


@dataclass
class Retiled:
    name: str
    triangles_before: int
    triangles_after: int
    cells: int
    instances: int


def _boxes(comp: hkcms.Compound) -> list[tuple[np.ndarray, np.ndarray]]:
    """The XZ extent (lo, hi) of every instance of a compound."""
    out = []
    for c in comp.instances:
        p = c.triangles().reshape(-1, 3)
        out.append((np.array([p[:, 0].min(), p[:, 2].min()]), np.array([p[:, 0].max(), p[:, 2].max()]))
                   if len(p) else (np.zeros(2), np.zeros(2)))
    return out


def _is_tiled(boxes: list[tuple[np.ndarray, np.ndarray]], size: float) -> bool:
    for lo, hi in boxes:
        c = np.floor((lo + hi) * 0.5 / size).astype(np.int64)
        if np.any(lo < c * size - CELL_EPS) or np.any(hi > (c + 1) * size + CELL_EPS):
            return False
    return bool(boxes)


def targets(hkt: bytes, models: set[str], size: float = TILE_CITY) -> list[str]:
    """The names of the bodies of `models` that `retile` replaces: those whose shape is one compressed mesh, and those
    compounds of plain compressed meshes (no instance transform) that are not tiled yet (an instance reaches over a cell
    of `size`: a stock ground piece)."""
    tag = hktag.Tag(hkt)
    buf = bytearray(hkt)
    out = []
    for n, item in hkcms.bodies(tag).items():
        if n.split('.', 1)[0].lower() not in models:
            continue
        kind = tag.item(item)[0]
        if kind == 'hknpCompressedMeshShape':
            out.append(n)
        elif kind == 'hknpCompoundShape':
            if hkcms.compound_unsupported(tag, buf, item) is not None:
                continue
            if not _is_tiled(_boxes(hkcms.Compound(tag, buf, item)), size):
                out.append(n)
    return out


def untiled(hkt: bytes, models: set[str], size: float = TILE_CITY) -> dict[str, list[str]]:
    """model -> why its ground cannot be closed cell by cell, for the models of `models` that have a collision mesh body
    which is not a compound of cells (a compound with an instance transform / of other shapes, an instance over a cell):
    the run time closes a pit's cells in a compound, so such a block's field may not lie on its ground."""
    tag = hktag.Tag(hkt)
    buf = bytearray(hkt)
    out: dict[str, list[str]] = {}
    for n, item in hkcms.bodies(tag).items():
        m = n.split('.', 1)[0].lower()
        if m not in models:
            continue
        kind = tag.item(item)[0]
        if kind == 'hknpCompressedMeshShape':
            out.setdefault(m, []).append(f'{n}: a single mesh')
        elif kind == 'hknpCompoundShape':
            why = hkcms.compound_unsupported(tag, buf, item)
            if why is not None:
                out.setdefault(m, []).append(f'{n}: {why}')
                continue
            if not _is_tiled(_boxes(hkcms.Compound(tag, buf, item)), size):
                out.setdefault(m, []).append(f'{n}: an instance is over a {size:g} m cell')
    return out


def retile(hkt: bytes, models: set[str], size: float = TILE_CITY) -> tuple[hkfile.Tagfile | None, list[Retiled]]:
    """(the file's tagfile with every body of `targets` replaced by a compound of its XZ cells (same name, same cinfo,
    same material values), what was done). (None, []) when no body qualifies."""
    names = set(targets(hkt, models, size))
    if not names:
        return None, []
    tag = hktag.Tag(hkt)
    buf = bytearray(hkt)
    items = hkcms.bodies(tag)
    tf = hkfile.read(hkt)
    b = hkcms_build.Builder(tf)
    done: list[Retiled] = []
    for k, body in enumerate(hkfile.Physics(tf).bodies()):
        name = body.name
        if name not in names:
            continue
        kind = tag.item(items[name])[0]
        src = hkcms.Cms(tag, buf, items[name]) if kind == 'hknpCompressedMeshShape'             else hkcms.Compound(tag, buf, items[name])
        tri, val = src.triangles(), src.triangle_values()
        if not len(tri):
            continue
        comp, cells, n, after = ground_compound(b, tri, val, _text_of(body, name, k), size)
        body.set_shape(comp)
        done.append(Retiled(name, len(tri), after, cells, n))
    return tf, done


@dataclass
class Split:
    name: str
    instances_before: int
    instances_after: int
    split: int                   # instances cut in two (on the field / off it)


def split(hkt: bytes, on: dict[str, list[np.ndarray | None]]) -> tuple[hkfile.Tagfile, list[Split]]:
    """(the file's tagfile with the compound of cells of every body of `on` rebuilt: an instance whose entry is a bool
    per triangle (hkcms.Compound's instances, Cms.triangles' order) becomes two meshes, the triangles marked first, then the rest; one whose
    entry is None stays one mesh. Same name, cinfo, material values; every instance still inside its cell. What was
    done.) The run time closes a compound's instances one at a time: a cell holding ground lying on the underlay field
    and ground standing off it (a kerb, the roof of a basement) is cut so the part on the field can be closed."""
    tag = hktag.Tag(hkt)
    buf = bytearray(hkt)
    items = hkcms.bodies(tag)
    tf = hkfile.read(hkt)
    b = hkcms_build.Builder(tf)
    done: list[Split] = []
    for k, body in enumerate(hkfile.Physics(tf).bodies()):
        name = body.name
        if name not in on:
            continue
        comp = hkcms.Compound(tag, buf, items[name])
        marks = on[name]
        if len(marks) != len(comp.instances):
            raise ValueError(f'{name}: {len(marks)} instance marks for {len(comp.instances)} instances')
        original = body.shape.value['instances']['elements'].target
        so = b.string_object(_text_of(body, name, k))
        shapes, domains, bits, sources = [], [], [], []
        cut = 0
        for i, (c, mark) in enumerate(zip(comp.instances, marks)):
            if mark is None:
                sh = original[i]['shape'].target
                shapes.append(sh)
                domains.append(c.domain)
                bits.append(sh.value['numShapeKeyBits'].int())
                sources.append(i)
                continue
            tri, val = c.triangles(), c.triangle_values()
            if len(mark) != len(tri):
                raise ValueError(f'{name}: {len(mark)} triangle marks for {len(tri)} triangles')
            if not mark.any() or mark.all():
                raise ValueError(f'{name}: an instance to cut is all on one side')
            cut += 1
            meshes = _meshes(tri[mark], val[mark]) + _meshes(tri[~mark], val[~mark])
            trees = hkcms_build.section_trees([(m.boxes, m.domain) for m in meshes])
            for m, tree in zip(meshes, trees):
                shapes.append(b.mesh(m, so, tree))
                domains.append(m.domain)
                bits.append((m.max_key + 1).bit_length())
                sources.append(i)
        if not 0 < len(shapes) < MAX_INSTANCES:
            raise ValueError(f'{name}: {len(shapes)} instances after splitting')
        compound = b.compound(shapes, domains, bits, so)
        elements = compound.value['instances']['elements'].target
        for i, source in enumerate(sources):
            # Keep the stock instance's tags, enable/filter flags and transform. Its index
            # in the new compound's acceleration tree belongs to the newly built layout.
            original.copy_element(source, elements, i)
            elements[i]['shape'].set_target(shapes[i])
            elements[i]['leafIndex'].set_int(0xFFFF)
        body.set_shape(compound)
        done.append(Split(name, len(comp.instances), len(shapes), cut))
    return tf, done


def _text_of(body, name: str, k: int) -> str:  # noqa: ANN001
    """The body's own shape-properties string (the stock '{"name": ..., id=N }'), else one in its form."""
    arr = body.shape.value['properties']['properties'].target      # hknpShapeProperties' array (null: none)
    obj = arr[0]['object'].target if arr is not None and arr.count else None
    if obj is not None and obj.value.has('string'):
        return obj.value['string'].string()
    return '{"name": "%s",id=%d }' % (name, k)
