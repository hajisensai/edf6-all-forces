"""A generated building's prefractured debris: the `_hk` pieces the stock destruction breaks a building into
(docs/notes/streamworld-buildings.md "破坏", docs/re/building-collapse-re.md §1, §6.5).

The building (building_gen.Shape) is cut into storey slabs (STOREYS_PER_PIECE storeys each) and, across, a grid of
CELL_M cells in its rectangle frame; a piece is the footprint (holes kept) inside one cell, extruded through one slab.
Too many pieces (> MOST_PIECES): the cells grow, then the slabs. CELL_M is infinite: a piece is a whole storey (the
unit the storey-by-storey collapse drops, docs/re/building-collapse-re.md §6.6), and the pack stays near v1's size
(a 5 m grid made the `_hk` set 2.5 times the rest of the pack, docs/notes/streamworld-buildings.md). Every piece is
  * a bone of `<stem>_hk.mdb` (each cell's outline re-chained from the cut triangles and ear-clipped again: one cap and
    one wall quad per straight side, not one per footprint triangle) (the stock form, read from NW_KOUSOUBLD601 ksm_ym_parkbridge01_hk.mdb: a kind-0 root
    `<stem>_hk`, a kind-2 bounded bone per piece at its body's position (local; inverse bind the inverse: the CrashModel puts
    the piece's rigid body at that local transform, 0x12F330, and never reads the body cinfo's position), its bounds in
    model space, one object on the first piece's
    bone and named after it, a mesh per material, vertices in model space skinned to their piece by BLENDINDICES column 0);
    outside walls carry the building's own facade, the top slab's top its roof; the broken faces carry the same
    textures darkened (building_gen.cut_tex): a cut wall the facade's (laid out as the facade, a storey a texture
    row), a slab's floor / ceiling the roof's;
    a pitched roof is left out (the pieces stop at the eaves);
  * a body `<stem>_hk.<stem>_hk_col|<bone>` of the `<stem>_hk.hkt` group: a convex hull of the piece's box at the
    piece's centre (hkcms_build.Piece);
  * a child `<bone>` (lower case) of the map.mapo +0x58 entry `<stem>_hk.hkt` (pylib/mapo_hk.py: the six support
    points and the half diagonal the game would compute itself; the table is a cache).

    pieces(shape, stem) -> Debris          the mesh parts (with bones), the bodies, the mapo children
    debris_mdb(debris, scene, files) -> bytes
"""
from __future__ import annotations

import math
from dataclasses import dataclass, field, replace
from types import SimpleNamespace

import numpy as np

import detmath
import graft_pure
import hkcms_build
import map_build
import mapo_hk
import mdb

CELL_M = math.inf             # m: the cells across (grown until the pieces fit); infinite: one piece a storey
STOREYS_PER_PIECE = 1         # grown (after the cells) until the pieces fit
DEBRIS_TOL = 0.5              # m: the pieces' outline simplified this far (they only show falling; half the vertices)
MOST_PIECES = 12              # per building (storeys merge above): the pack size, and the stock CrashModel budget 260-300 per tier (§2.2)
BOX_RADIUS = 0.01             # m: the bodies' convex radius (the hull shrunk by it)
KEY = 1e-6


@dataclass
class _Acc:
    tex: str
    pos: list = field(default_factory=list)
    nrm: list = field(default_factory=list)
    uv: list = field(default_factory=list)
    bone: list = field(default_factory=list)
    tris: list = field(default_factory=list)

    def poly(self, pts: np.ndarray, n: np.ndarray, uv: np.ndarray, bone: int) -> None:
        """A convex polygon (k, 3) wound counter-clockwise seen along -n (cross(b - a, c - a) along n), fanned."""
        k0 = len(self.pos)
        self.pos += list(pts)
        self.nrm += [n] * len(pts)
        self.uv += list(uv)
        self.bone += [bone] * len(pts)
        self.tris += [(k0, k0 + i, k0 + i + 1) for i in range(1, len(pts) - 1)]

    def mesh(self, pts: np.ndarray, n: np.ndarray, uv: np.ndarray, tris: list[tuple[int, int, int]], bone: int) -> None:
        """Triangles over shared vertices `pts` (k, 3), wound as poly's."""
        k0 = len(self.pos)
        self.pos += list(pts)
        self.nrm += [n] * len(pts)
        self.uv += list(uv)
        self.bone += [bone] * len(pts)
        self.tris += [(k0 + a, k0 + b, k0 + c) for a, b, c in tris]

    def arrays(self) -> SimpleNamespace:
        return SimpleNamespace(tex=self.tex, pos=np.array(self.pos, np.float32).reshape(-1, 3),
                               nrm=np.array(self.nrm, np.float32).reshape(-1, 3),
                               uv=np.array(self.uv, np.float32).reshape(-1, 2), bone=np.array(self.bone, np.int64),
                               tris=np.array(self.tris, np.int64).reshape(-1, 3))


@dataclass
class Debris:
    name: str                                  # `<stem>_hk`: the mdb's stem and the hkt's collision key
    bones: list[str]                           # piece bone names, bone k + 1
    parts: list[SimpleNamespace]               # building_gen parts + `bone` (per vertex, 1-based)
    bodies: list[hkcms_build.Piece]
    mapo: tuple[str, list[tuple[str, int, bytes, bytes]]]   # the +0x58 entry (mapo_hk.write)
    cells: tuple[int, int]
    slabs: int
    ys: list[float] = field(default_factory=list)   # the slab boundaries (slabs + 1 heights, 0 .. the wall height)


def clip(poly: np.ndarray, axis: int, value: float, keep_above: bool) -> np.ndarray:
    """Sutherland-Hodgman against one axis line; an edge's crossing is computed from its endpoints in sorted order
    (both triangles of a shared edge get the bit-identical point) and lies exactly on the line."""
    out = []
    n = len(poly)
    for i in range(n):
        p, q = poly[i], poly[(i + 1) % n]
        pin = (p[axis] >= value) if keep_above else (p[axis] <= value)
        qin = (q[axis] >= value) if keep_above else (q[axis] <= value)
        if pin:
            out.append(p)
        if pin != qin:
            a, b = (p, q) if tuple(p) <= tuple(q) else (q, p)
            t = (value - a[axis]) / (b[axis] - a[axis])
            c = a + t * (b - a)
            c[axis] = value
            out.append(c)
    return np.array(out, np.float64).reshape(-1, 2)


def _area(p: np.ndarray) -> float:
    x, y = p[:, 0], p[:, 1]
    return 0.5 * float((x * np.roll(y, -1) - y * np.roll(x, -1)).sum())


def _cells(lo: float, hi: float, size: float) -> np.ndarray:
    n = max(1, math.ceil((hi - lo) / size - 1e-6))
    return np.linspace(lo, hi, n + 1)


def cell_polys(tris: np.ndarray, xs: np.ndarray, zs: np.ndarray) -> dict[tuple[int, int], list[np.ndarray]]:
    """The footprint triangles (n, 3, 2) cut by the grid lines: {(i, j): convex polygons}."""
    out: dict[tuple[int, int], list[np.ndarray]] = {}
    for t in tris:
        for i in range(len(xs) - 1):
            a = clip(clip(np.asarray(t, np.float64), 0, xs[i], True), 0, xs[i + 1], False)
            if len(a) < 3:
                continue
            for j in range(len(zs) - 1):
                b = clip(clip(a, 1, zs[j], True), 1, zs[j + 1], False)
                if len(b) >= 3 and _area(b) > 1e-6:
                    out.setdefault((i, j), []).append(b)
    return out


def boundary(polys: list[np.ndarray]) -> list[tuple[np.ndarray, np.ndarray]]:
    """The directed edges (counter-clockwise) of the polygons' union that no other polygon shares reversed."""
    def key(p: np.ndarray) -> tuple:
        return (round(float(p[0]) / KEY), round(float(p[1]) / KEY))
    edges: dict[tuple, tuple[np.ndarray, np.ndarray]] = {}
    for poly in polys:
        for k in range(len(poly)):
            p, q = poly[k], poly[(k + 1) % len(poly)]
            kp, kq = key(p), key(q)
            if kp == kq:
                continue
            if (kq, kp) in edges:
                del edges[(kq, kp)]
            else:
                edges[(kp, kq)] = (p, q)
    return list(edges.values())


def loops(edges: list[tuple[np.ndarray, np.ndarray]]) -> list[np.ndarray]:
    """The boundary edges chained into closed rings, collinear corners dropped (a straight side split where the cut
    triangles met it is one side again): counter-clockwise outlines, clockwise holes."""
    def key(p: np.ndarray) -> tuple:
        return (round(float(p[0]) / KEY), round(float(p[1]) / KEY))
    nxt: dict[tuple, list[tuple[np.ndarray, np.ndarray]]] = {}
    for p, q in edges:
        nxt.setdefault(key(p), []).append((p, q))
    out = []
    while nxt:
        k = next(iter(nxt))
        ring = []
        while k in nxt:
            p, q = nxt[k].pop()
            if not nxt[k]:
                del nxt[k]
            ring.append(p)
            k = key(q)
        r = np.array(ring, np.float64)
        keep = []
        for i in range(len(r)):
            a, b, c = r[i - 1], r[i], r[(i + 1) % len(r)]
            if abs((b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0])) > 1e-9:
                keep.append(i)
        if len(keep) >= 3:
            out.append(r[keep])
    return out


def _inside(p: np.ndarray, ring: np.ndarray) -> bool:
    x, y = float(p[0]), float(p[1])
    hit = False
    for i in range(len(ring)):
        a, b = ring[i - 1], ring[i]
        if (a[1] > y) != (b[1] > y) and x < a[0] + (y - a[1]) * (b[0] - a[0]) / (b[1] - a[1]):
            hit = not hit
    return hit


def caps(rings: list[np.ndarray]) -> list[np.ndarray]:
    """Counter-clockwise triangles (k, 3, 2) of the region the rings bound (each hole under the outline holding it)."""
    import building_gen as bg
    outs = [r for r in rings if _area(r) > 0]
    holes = [r for r in rings if _area(r) <= 0]
    out = []
    for o in outs:
        mine = [h for h in holes if _inside(h.mean(0), o)]
        out += list(bg.triangulate(o, mine))
    return out


def _p3(a: float, y: float, b: float) -> np.ndarray:
    return np.array([a, y, -b])                # building_gen._p3: model local (a, b) -> (x, z) = (a, -b)


def debris_rings(shape, tol: float = DEBRIS_TOL) -> tuple[np.ndarray, list[np.ndarray]]:  # noqa: ANN001 - Shape
    """The outline the pieces are cut from: the shape's rings simplified by `tol` (a ring that would degenerate kept
    as it is; a hole that would, dropped)."""
    import building_footprints as bf

    def simple(r: np.ndarray) -> np.ndarray | None:
        q = bf.clean_ring(bf.simplify(r, tol))
        return q if len(q) >= 3 and abs(bf.area(q)) > 0 else None
    outer = shape.outer()
    o = simple(outer)
    holes = [h for h in (simple(h) for h in shape.holes()) if h is not None]
    return (outer if o is None else o), holes


def pieces(shape, stem: str, cell_m: float = CELL_M, storeys_per: int = STOREYS_PER_PIECE,  # noqa: ANN001 - Shape
           most: int = MOST_PIECES) -> Debris:
    import building_gen as bg
    outer, holes = debris_rings(shape)
    tris = bg.triangulate(outer, holes)
    storeys = max(1, round(shape.height / bg.STOREY_M))
    sh = shape.height / storeys
    lo, hi = outer.min(0), outer.max(0)
    while True:
        xs, zs = _cells(lo[0], hi[0], cell_m), _cells(lo[1], hi[1], cell_m)
        cells = cell_polys(tris, xs, zs)
        slabs = math.ceil(storeys / storeys_per)
        if len(cells) * slabs <= most:
            break
        if len(cells) > 1 and len(cells) >= slabs:
            cell_m *= 1.5
        else:
            storeys_per += 1
    ys = [min(k * storeys_per, storeys) * sh for k in range(slabs + 1)]
    inner_x, inner_z = set(xs[1:-1].tolist()), set(zs[1:-1].tolist())

    def v_of(y: float) -> float:
        return (shape.height - y) / sh
    facade, roof = _Acc(bg.facade_tex(shape)), _Acc(shape.roof_tex)
    cut_wall, cut_slab = _Acc(bg.cut_tex(bg.facade_tex(shape))), _Acc(bg.cut_tex(shape.roof_tex))
    name = f'{stem}_hk'
    bones: list[str] = []
    bodies: list[hkcms_build.Piece] = []
    children: list[tuple[str, int, bytes, bytes]] = []
    up, down = np.array([0.0, 1.0, 0.0]), np.array([0.0, -1.0, 0.0])
    for (i, j), polys in sorted(cells.items()):
        rings = loops(boundary(polys))
        cap = caps(rings)
        cap_pts: dict[tuple, int] = {}
        for t in cap:
            for q in t:
                cap_pts.setdefault((float(q[0]), float(q[1])), len(cap_pts))
        flat2 = np.array(list(cap_pts), np.float64).reshape(-1, 2)
        cap_tris = [tuple(cap_pts[(float(q[0]), float(q[1]))] for q in t) for t in cap]
        edges = [(r[k], r[(k + 1) % len(r)]) for r in rings for k in range(len(r))]
        for s in range(slabs):
            y0, y1 = ys[s], ys[s + 1]
            bone = len(bones) + 1
            bname = f'{name}{len(bones):03d}'
            bones.append(bname)
            top = roof if s == slabs - 1 else cut_slab
            top.mesh(np.array([_p3(a, y1, b) for a, b in flat2]), up, flat2 / 8.0, cap_tris, bone)
            cut_slab.mesh(np.array([_p3(a, y0, b) for a, b in flat2]), down, flat2 / 8.0, [t[::-1] for t in cap_tris], bone)
            for p, q in edges:
                d = q - p
                ln = detmath.length(*d)
                n = _p3(d[1] / ln, 0.0, -d[0] / ln)          # outward: right of the counter-clockwise edge
                cut = (p[0] == q[0] and float(p[0]) in inner_x) or (p[1] == q[1] and float(p[1]) in inner_z)
                # (a merged side keeps its kind: its corners were collinear, so a cut side stays on its grid line)
                quad = np.array([_p3(p[0], y0, p[1]), _p3(q[0], y0, q[1]), _p3(q[0], y1, q[1]), _p3(p[0], y1, p[1])])
                u = (d / ln)
                up_, uq = detmath.dot(p, u), detmath.dot(q, u)
                uv = np.array([[up_ / bg.BAY_M, v_of(y0)], [uq / bg.BAY_M, v_of(y0)], [uq / bg.BAY_M, v_of(y1)],
                               [up_ / bg.BAY_M, v_of(y1)]])
                (cut_wall if cut else facade).poly(quad, n, uv, bone)
            flat = np.concatenate(polys)
            plo, phi = flat.min(0), flat.max(0)
            box_lo, box_hi = _p3(plo[0], y0, phi[1]), _p3(phi[0], y1, plo[1])
            centre = (box_lo + box_hi) / 2
            half = np.maximum((box_hi - box_lo) / 2 - BOX_RADIUS, BOX_RADIUS)
            corners = np.array([[sx, sy, sz] for sx in (-1, 1) for sy in (-1, 1) for sz in (-1, 1)]) * half
            bodies.append(hkcms_build.Piece(f'{name}.{name}_col|{bname}', corners, tuple(centre.tolist()), BOX_RADIUS))
            pts, value = mapo_hk.support_points(corners, BOX_RADIUS)
            rec, tail = mapo_hk.child_bytes(pts, value)
            children.append((bname.lower(), len(pts), rec, tail))
    parts = [a.arrays() for a in (facade, roof, cut_wall, cut_slab) if a.tris]
    return Debris(name, bones, parts, bodies, (f'{name}.hkt', children), (len(xs) - 1, len(zs) - 1), slabs, ys)


def part_stem(stem: str, k: int) -> str:
    """The stem of the template part holding slab k (docs/notes/streamworld-buildings.md "部件"): its model `<it>.mdb`, its
    collision key `<it>.hkt`, its debris `<it>_hk.mdb` / `<it>_hk.hkt`."""
    return f'{stem}_s{k}'


def slab_debris(d: Debris, stem: str) -> list[Debris]:
    """`d` (one piece a slab: cells (1, 1)) cut into one Debris per slab, named `<stem>_s<k>_hk`: the piece alone as bone
    `<name>000` (bone 1), its body `<name>.<name>_col|<bone>` and its own map.mapo +0x58 entry, so every template part
    has its own `_hk` pair and the stock CrashModel breaks that slab only."""
    if d.cells != (1, 1) or len(d.bones) != d.slabs:
        raise ValueError(f'{d.name}: {len(d.bones)} pieces over {d.slabs} slabs in {d.cells} cells: not a piece a slab')
    out: list[Debris] = []
    for k in range(d.slabs):
        name = f'{part_stem(stem, k)}_hk'
        bone = f'{name}000'
        parts = []
        for pt in d.parts:
            mine = pt.bone == k + 1                         # a piece's vertices are its own (no sharing across pieces)
            keep = mine[pt.tris].all(axis=1)
            if not keep.any():
                continue
            used = np.flatnonzero(mine)
            remap = np.full(len(mine), -1, np.int64)
            remap[used] = np.arange(len(used))
            parts.append(SimpleNamespace(tex=pt.tex, pos=pt.pos[used], nrm=pt.nrm[used], uv=pt.uv[used],
                                         bone=np.ones(len(used), np.int64), tris=remap[pt.tris[keep]]))
        b = d.bodies[k]
        body = hkcms_build.Piece(f'{name}.{name}_col|{bone}', b.points, b.position, b.radius)
        _, n_pts, rec, tail = d.mapo[1][k]
        child = (bone.lower(), n_pts, rec, tail)
        out.append(Debris(name, [bone], parts, [body], (f'{name}.hkt', [child]), (1, 1), 1, [d.ys[k], d.ys[k + 1]]))
    return out


IDENT = [1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0]


def debris_mdb(d: Debris, scene, files: map_build.TextureFiles) -> bytes:  # noqa: ANN001 - scene: textures by name
    """`<stem>_hk.mdb` in the stock form (module docstring)."""
    names: list[str | None] = [d.name] + list(d.bones)
    textures = [mdb.Texture(0, files.normal[:-4], files.normal, 0), mdb.Texture(1, files.rmo[:-4], files.rmo, 0)]
    materials: list[mdb.Material] = []
    meshes: list[mdb.Mesh] = []
    for part in d.parts:
        tex = scene.textures[part.tex]
        ti = len(textures)
        fn = files.albedo(tex.name)
        textures.append(mdb.Texture(ti, fn[:-4], fn, 0))
        names.append(f'{tex.name}_mat')
        mi = len(materials)
        materials.append(mdb.Material(mi, 0, map_build.B3[tex.mode], len(names) - 1, map_build.SHADERS[tex.mode],
                                      map_build._params(tex.mode),
                                      [mdb.MatTex(ti, 'albedo', (0, 0, 0, 0, 0)), mdb.MatTex(0, 'normal', (0, 0, 0, 0, 0)),
                                       mdb.MatTex(1, 'param_r_m_xxx_hr', (0, 0, 0, 0, 0))], 3))
        for used, local in map_build._chunks(part.tris):
            v = np.frombuffer(map_build._vertices(part.pos[used], part.nrm[used], part.uv[used]), map_build.VERTEX).copy()
            v['index'][:, 0] = part.bone[used]
            meshes.append(mdb.Mesh(bytes((0, 1, 1, 0)), mi, 0, map_build.VERTEX.itemsize, list(map_build.ELEMS),
                                   len(meshes), v.tobytes(), local.astype('<u2').tobytes()))
    zero = [0.0, 0.0, 0.0, 1.0]
    bones = [mdb.Bone(0, -1, -1, -1, 0, 0, 0, 0, 0, 0, 0, list(IDENT), list(IDENT), list(zero), list(zero))]
    bones += [mdb.Bone(k, 0, -1, -1, k, 0, 2, 0, 1, 0, 0, list(IDENT), list(IDENT), list(zero), list(zero))
              for k in range(1, len(d.bones) + 1)]
    md = mdb.Mdb(map_build.MDB_VERSION, names, bones, [mdb.Object(1, 1, meshes)], materials, textures)
    md = graft_pure.recompute_bounds(graft_pure.relink(md))      # with the identity bind pose: the bounds in model space
    placed = [replace(b, local=_at(body.position, 1.0), inv_bind=_at(body.position, -1.0))
              for b, body in zip(md.bones[1:], d.bodies, strict=True)]
    return mdb.mdb_write(replace(md, bones=md.bones[:1] + placed))


def _at(p, sign: float) -> list[float]:  # noqa: ANN001 - 3 floats
    """The 4x4 (row vectors) moving by sign * p."""
    return [*IDENT[:12], *(sign * float(v) for v in p), 1.0]


def problems(where: str, m: mdb.Mdb, bodies: list, children: list[str] | None) -> list[str]:  # noqa: ANN001 - hkfile.Body
    """A `_hk` set's problems: the mdb in the stock form (a kind-0 root, kind-2 bounded pieces, one object on bone 1,
    every vertex skinned to a piece), a body per piece named `...|<bone>`, each bone at its body's position (else the
    pieces' rigid bodies start elsewhere than they are drawn) and the mapo entry naming them (lower case)."""
    out: list[str] = []
    if not m.bones or m.bones[0].kind != 0 or any(b.kind != 2 or not b.bounded or b.parent != 0 for b in m.bones[1:]):
        out.append(f'{where}: bones not a kind-0 root over kind-2 pieces')
    if len(m.objects) != 1 or m.objects[0].bone != 1 or not m.objects[0].meshes:
        out.append(f'{where}: not one object on the first piece')
    bones = [m.names[b.name] for b in m.bones[1:]]
    used = set()
    for o in m.objects:
        for me in o.meshes:
            bi, _ = graft_pure.skin_columns(me)
            used |= {int(i[0]) for i in bi}
    if used != set(range(1, len(m.bones))):
        out.append(f'{where}: vertices on bones {sorted(used)[:8]}, not every piece')
    names = [b.name.rpartition('|')[2] for b in bodies]
    if names != bones:
        out.append(f'{where}: bodies {names[:4]}... are not the bones {bones[:4]}...')
    else:
        off = [bones[k] for k, (b, body) in enumerate(zip(m.bones[1:], bodies))
               if not (np.allclose(b.local, _at(body.position, 1.0), atol=1e-3) and
                       np.allclose(b.inv_bind, _at(body.position, -1.0), atol=1e-3))]
        if off:
            out.append(f'{where}: bones {off[:4]} are not at their bodies')
    if children != [n.lower() for n in bones]:
        out.append(f'{where}: map.mapo +0x58 entry {None if children is None else children[:4]} is not the pieces')
    return out
