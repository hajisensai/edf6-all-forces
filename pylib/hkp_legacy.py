"""The ported maps' older Havok collision (EDF4.1's hk_2014 binary tagfile, EDF5's hk_2015 TAG0: hkpPhysicsData of
hkpRigidBody) read into plain bodies and written as the Havok 2020 hknp collision every stock map ships, at install time.

Why at install time: EDF.dll's map loader only takes hknp scenes (an hkp MAD crashes it, docs/re/legacy-map-collision-re.md),
and everything the dig needs is written into the 2020 file (the underlay field body, the retiled ground compound:
tools/make_map_underlay.py). Every legacy MAD is converted here; there is no runtime migration.
The game loads a 2020 file of any map the same way (0x9908A0 -> 0xF0A220 -> FindVariant 0xF09810, no branch on the map),
so converting here makes these maps like every other one. The conversion follows the migration's own rules
(docs/re/legacy-map-collision-re.md):

  body (0x160B5B0 / 0x160ABC0)  name, collisionFilterInfo (rb+0x4C) as they are; motionType fixed 5 -> 0 (static),
                                keyframed 4 -> 1, any other -> 2 (dynamic, with the hkp mass); qualityId 0xFF; position
                                and orientation from the motion state; flags / userData 0. The per-body hknpMaterial the
                                migration makes is not read (the map loader 0x17D2A0 replaces the material by the shared
                                one), so the donor's are kept and materialId is 0 like every other written map.
  shape (0x160BE90)             sphere -> hknpSphereShape; box / convex vertices / cylinder -> hknpConvexShape (the
                                vertices as they are, the hkp convex radius kept: shrinking is off, 0x160BEF3); convex
                                translate / transform: baked into the vertices; list / static compound -> hknpCompoundShape;
                                MOPP: its child; extended / compressed meshes -> hknpCompressedMeshShape with triangle
                                value 0xFFFF (no material: what the migration writes, so the loader's codec 0x11B8800
                                returns at once). No shape-name string (0xF201), no material palette: the migration
                                writes none.
  differences                   the migration has no reader for hkpTransformShape (14), hkpCompressedMeshShape (15) and
                                the height fields: it drops that body or child (EDF5's IG_DESERT508 holds 370 compressed
                                meshes). Here they are converted (the collision the source game had); a shape of another
                                type stops the conversion (ValueError), nothing is skipped silently.
                                A cylinder is the hull of a 16-gon at each end (the migration: its 18 collision spheres).

  A convex leaf Havok 2020 cannot hold (more than 252 hull vertices, 255 on a face, 65535 face indices: 22 car bodies
  of the 4.1 city maps) is cut by planes into pieces it can (split_hull: their union is the leaf); a flat convex leaf
  (zero thickness, radius 0, static: 2014 builds it, 2020's hull builder refuses it) becomes its polygon's triangles in
  the body's mesh.

  read(hkt) -> [Body]                 every rigid body: name, filter, motion type, mass, pose, leaves (body space)
  convert(hkt, donor) -> (bytes, Report)   the 2020 collision.hkt on `donor` (a stock map's, its types and system)
  convert_mad(mad, donor_mad) -> bytes     the same for whole MADs (DONOR_MAD's from the player's EDF6)
  verify(hkt, out) -> [problems]       the invariant check (tests/test_hkp_legacy.py; needs scipy):
                                       same bodies in the same order, every field above; every sphere; every
                                       convex piece inside a leaf of its radius and the pieces' volume the leaves';
                                       the same triangles (count, area, bounds to the mesh quantisation)
"""
from __future__ import annotations

import math
import struct
from dataclasses import dataclass, field

import numpy as np

import bigmap
import hk2014
import hkcms
import hkcms_build
import hkfile
import hkshape
import hktag

FILTER_KEY = 'collisionFilterInfo'
CYLINDER_SIDES = 16
MESH_VALUE = 0xFFFF                 # the migration's triangle tag: no material
QUALITY = 0xFF                      # the migration's qualityId (hknpBodyCinfo ctor 0xDA0A10 default)
MOTION = {5: 0, 4: 1}               # hkpMotion type -> hknp motion type (else 2: dynamic)


# ------------------------------------------------------------------------------------------------ plain object trees


def _plain_2014(tf: hk2014.Tagfile) -> dict:
    """The root object as plain dicts ('__type__' the class), object references resolved."""
    memo: dict[int, dict] = {}

    def obj(ref: int) -> dict | None:
        if ref == 0:
            return None
        if ref not in memo:
            o = tf.objects[ref - 1]
            d: dict = {'__type__': o.type.name}
            memo[ref] = d
            d.update(record(o))
        return memo[ref]

    def record(o: hk2014.Obj) -> dict:
        out = {}
        for name, kind, cls, _tup in o.type.members():
            if name not in o:
                continue
            out[name] = value(o[name], kind, cls)
        return out

    def value(v, kind: int, cls: str | None):  # noqa: ANN001, ANN202
        base = kind & 0xF
        if kind & (hk2014.F_ARRAY | hk2014.F_TUPLE):
            if base == hk2014.T_OBJECT:
                return [obj(r) for r in v]
            if base == hk2014.T_STRUCT:
                return [dict(record(e), __type__=cls) for e in v]
            if base == hk2014.T_BYTE:
                return np.frombuffer(bytes(v), dtype=np.uint8)
            if base in (hk2014.T_INT, hk2014.T_REAL):
                return np.asarray(v)
            if base in hk2014.VEC and kind & hk2014.F_ARRAY:
                return [tuple(e) for e in v]
            return v
        if base == hk2014.T_OBJECT:
            return obj(v)
        if base == hk2014.T_STRUCT:
            return dict(record(v), __type__=cls)
        return v

    first = next(i for i, o in enumerate(tf.objects, 1) if o.type.name == 'hkRootLevelContainer')
    return obj(first)


_INT_DT = {(1, False): '<u1', (1, True): '<i1', (2, False): '<u2', (2, True): '<i2', (4, False): '<u4', (4, True): '<i4',
           (8, False): '<u8', (8, True): '<i8'}


def _plain_tag0(tf: hkfile.Tagfile) -> dict:
    memo: dict[int, dict] = {}

    def block_obj(b: hkfile.Block | None) -> dict | None:
        if b is None:
            return None
        if id(b) not in memo:
            d: dict = {'__type__': b.type.full_name}
            memo[id(b)] = d
            d.update(value(b.value))
        return memo[id(b)]

    def array(b: hkfile.Block | None):  # noqa: ANN202
        if b is None:
            return []
        t = b.type
        k = t.kind
        if k == hkfile.INT and t.eff_size in (1, 2, 4, 8):
            return np.frombuffer(bytes(b.data[:b.count * t.eff_size]), dtype=_INT_DT[(t.eff_size, t.is_signed)])
        if k == hkfile.FLOAT and t.eff_size == 4:
            return np.frombuffer(bytes(b.data[:b.count * 4]), dtype='<f4').astype(np.float64)
        if t.is_tuple and t.eff_pointee is not None and t.eff_pointee.kind == hkfile.FLOAT:
            return [e.vec() for e in b]
        if k == hkfile.POINTER:
            return [block_obj(e.target) for e in b]
        return [value(e) for e in b]

    def value(v: hkfile.Value):  # noqa: ANN202
        t = v.type
        k = t.kind
        if k == hkfile.RECORD:
            return dict({m.name: value(v[m.name]) for m in t.all_members()}, __type__=t.full_name)
        if k == hkfile.POINTER:
            return block_obj(v.target)
        if k == hkfile.STRING:
            return v.string()
        if k == hkfile.ARRAY:
            if t.is_tuple:
                e = t.eff_pointee
                if e is not None and e.kind == hkfile.FLOAT and e.eff_size == 4:
                    return v.vec()
                return [value(v[i]) for i in range(t.tuple_count)]
            return array(v.target)
        if k in (hkfile.INT, hkfile.BOOL):
            return v.int()
        if k == hkfile.FLOAT:
            return v.f32()
        return None

    return block_obj(tf.root)


def plain(hkt: bytes) -> dict:
    fmt = hktag.havok_format(hkt)
    if fmt == '2014':
        return _plain_2014(hk2014.read(hkt))
    if fmt == '2015':
        return _plain_tag0(hkfile.read(hkt))
    raise ValueError(f'not an older Havok collision file (format {fmt})')


# ------------------------------------------------------------------------------------------------ geometry


@dataclass
class Convex:
    points: np.ndarray           # (n, 3) body space; one point: a sphere
    radius: float


@dataclass
class Leaves:
    convex: list[Convex] = field(default_factory=list)
    triangles: list[np.ndarray] = field(default_factory=list)      # (n, 3, 3) arrays, body space

    def tris(self) -> np.ndarray:
        return np.concatenate(self.triangles) if self.triangles else np.zeros((0, 3, 3))


def _quat_matrix(q) -> np.ndarray:  # noqa: ANN001 - x, y, z, w
    x, y, z, w = (float(c) for c in q[:4])
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def _floats(v) -> list[float]:  # noqa: ANN001 - a float tuple, or a record of them (2015: members in order)
    if isinstance(v, dict):
        return [f for k, x in v.items() if k != '__type__' for f in _floats(x)]
    return [float(f) for f in v]


def _qs(t) -> np.ndarray:  # noqa: ANN001 - hkQsTransform: translation, rotation, scale (4 floats each)
    t = _floats(t)
    if len(t) != 12:
        raise ValueError(f'an hkQsTransform of {len(t)} floats')
    m = np.eye(4)
    m[:3, :3] = _quat_matrix(t[4:8]) * np.asarray(t[8:11], dtype=np.float64)
    m[:3, 3] = t[0:3]
    return m


def _apply(m: np.ndarray, p: np.ndarray) -> np.ndarray:
    return p @ m[:3, :3].T + m[:3, 3]


def _vec(v, n: int = 3) -> np.ndarray:  # noqa: ANN001
    return np.asarray(v[:n], dtype=np.float64)


class _Shapes:
    """hkp shapes -> Leaves, each child's transform baked in; counts of every type met."""

    def __init__(self) -> None:
        self.types: dict[str, int] = {}
        self.dropped_by_migration = 0          # leaves the migration has no reader for (they are kept here)

    def leaves(self, s: dict, m: np.ndarray, out: Leaves) -> None:
        t = s['__type__']
        self.types[t] = self.types.get(t, 0) + 1
        r = float(s.get('radius', 0.0))
        if t == 'hkpSphereShape':
            out.convex.append(Convex(_apply(m, np.zeros((1, 3))), r))
        elif t == 'hkpCapsuleShape':
            out.convex.append(Convex(_apply(m, np.array([_vec(s['vertexA']), _vec(s['vertexB'])])), r))
        elif t == 'hkpTriangleShape':
            out.convex.append(Convex(_apply(m, np.array([_vec(s[k]) for k in ('vertexA', 'vertexB', 'vertexC')])), r))
        elif t == 'hkpBoxShape':
            h = _vec(s['halfExtents'])
            corners = np.array([[sx, sy, sz] for sx in (-1, 1) for sy in (-1, 1) for sz in (-1, 1)]) * h
            out.convex.append(Convex(_apply(m, corners), r))
        elif t == 'hkpCylinderShape':
            a, b = _vec(s['vertexA']), _vec(s['vertexB'])
            p1, p2 = _vec(s['perpendicular1']), _vec(s['perpendicular2'])
            ang = np.arange(CYLINDER_SIDES) * (2 * math.pi / CYLINDER_SIDES)
            ring = float(s['cylRadius']) * (np.cos(ang)[:, None] * p1 + np.sin(ang)[:, None] * p2)
            out.convex.append(Convex(_apply(m, np.concatenate([a + ring, b + ring])), r))
        elif t == 'hkpConvexVerticesShape':
            n = int(s['numVertices'])
            pts = []
            for g in s['rotatedVertices']:               # hkFourTransposedPoints: x0..x3, y0..y3, z0..z3
                g = np.asarray(g, dtype=np.float64).reshape(3, 4)
                pts.extend(g.T)
            out.convex.append(Convex(_apply(m, np.array(pts[:n])), r))
        elif t == 'hkpConvexTranslateShape':
            mm = np.eye(4)
            mm[:3, 3] = _vec(s['translation'])
            self.leaves(s['childShape']['childShape'], m @ mm, out)
        elif t == 'hkpConvexTransformShape':
            self.leaves(s['childShape']['childShape'], m @ _qs(s['transform']), out)
        elif t == 'hkpTransformShape':
            self.dropped_by_migration += 1
            tr = np.asarray(s['transform'], dtype=np.float64).reshape(4, 4).T    # hkTransform: 3 columns, translation
            mm = np.eye(4)
            mm[:3, :3], mm[:3, 3] = tr[:3, :3], tr[:3, 3]
            self.leaves(s['childShape']['childShape'], m @ mm, out)
        elif t == 'hkpMoppBvTreeShape':
            self.leaves(s['child']['childShape'], m, out)
        elif t == 'hkpListShape':
            for c in s['childInfo']:
                self.leaves(c['shape'], m, out)
        elif t == 'hkpStaticCompoundShape':
            for inst in s['instances']:
                self.leaves(inst['shape'], m @ _qs(inst['transform']), out)
        elif t == 'hkpStorageExtendedMeshShape':
            self._extended(s, m, out)
        elif t == 'hkpCompressedMeshShape':
            self.dropped_by_migration += 1
            self._compressed(s, m, out)
        else:
            raise ValueError(f'no conversion for {t}')

    def _extended(self, s: dict, m: np.ndarray, out: Leaves) -> None:
        subs, stores = s.get('trianglesSubparts', []), s.get('meshstorage', [])
        if len(subs) != len(stores):
            raise ValueError(f'{len(subs)} triangle subparts, {len(stores)} mesh storages')
        for sub, st in zip(subs, stores):
            verts = np.array([v[:3] for v in st['vertices']], dtype=np.float64)
            stride = int(sub['indexStriding'])
            kind = int(sub['stridingType'])
            idx = {1: st.get('indices8'), 2: st.get('indices16'), 3: st.get('indices32')}.get(kind)
            width = {1: 1, 2: 2, 3: 4}.get(kind)
            if idx is None or width is None or stride % width:
                raise ValueError(f'triangle subpart: striding type {kind}, index striding {stride}')
            idx = np.asarray(idx, dtype=np.int64)
            n = int(sub['numTriangleShapes'])
            step = stride // width
            tri_idx = np.stack([idx[np.arange(n) * step + k] for k in range(3)], 1)
            tm = m @ _qs(sub['transform']) if 'transform' in sub else m
            out.triangles.append(_apply(tm, verts[tri_idx].reshape(-1, 3)).reshape(-1, 3, 3))
        shapes = s.get('shapesSubparts', [])
        stores = s.get('shapestorage', [])
        for sub in shapes:
            mm = np.eye(4)
            mm[:3, :3] = _quat_matrix(sub.get('rotation', (0.0, 0.0, 0.0, 1.0)))
            mm[:3, 3] = _vec(sub.get('translation', (0.0, 0.0, 0.0)))
            for c in sub['childShapes']:
                self.leaves(c, m @ mm, out)

    def _compressed(self, s: dict, m: np.ndarray, out: Leaves) -> None:
        """hkpCompressedMeshShape (hk 2010-2015): chunks of quantised vertices (offset + u16 * error) and strips /
        triangles, big triangles of float vertices, convex pieces; each chunk / piece possibly moved by transforms."""
        err = float(s['error'])
        transforms = [_qs(t) for t in s.get('transforms', [])]
        bounds = s['bounds']
        lo, hi = _vec(bounds['min']) - 4 * err, _vec(bounds['max']) + 4 * err

        def own(ti: int, p: np.ndarray) -> np.ndarray:
            """`p` moved into the body's space; in the shape's own space its stored bounds must hold it (the decoding's
            own check)."""
            q = p if ti == 0xFFFF else _apply(transforms[ti], p)
            if len(q) and (np.any(q.min(0) < lo) or np.any(q.max(0) > hi)):
                raise ValueError('compressed mesh: decoded vertices outside the shape bounds')
            return _apply(m, q)

        chunks = s.get('chunks', [])
        for ch in chunks:
            src = chunks[ch['reference']] if ch['reference'] != 0xFFFF else ch
            q = np.asarray(src['vertices'], dtype=np.float64).reshape(-1, 3)
            verts = _vec(src['offset']) + q * err
            idx = np.asarray(src['indices'], dtype=np.int64)
            tris, k = [], 0
            for n in np.asarray(src['stripLengths'], dtype=np.int64):
                for j in range(n - 2):
                    a, b, c = idx[k + j], idx[k + j + 1], idx[k + j + 2]
                    tris.append((a, c, b) if j & 1 else (a, b, c))
                k += n
            rest = idx[k:]
            if len(rest) % 3:
                raise ValueError('compressed mesh chunk: index list not whole triangles')
            tris.extend(rest.reshape(-1, 3).tolist())
            if tris:
                out.triangles.append(own(int(ch['transformIndex']), verts[np.array(tris)].reshape(-1, 3))
                                     .reshape(-1, 3, 3))
        big = s.get('bigTriangles', [])
        if len(big):
            bv = np.array([v[:3] for v in s['bigVertices']], dtype=np.float64)
            for bt in big:
                tri = bv[[bt['a'], bt['b'], bt['c']]]
                out.triangles.append(own(int(bt['transformIndex']), tri)[None])
        for piece in s.get('convexPieces', []):
            q = np.asarray(piece['vertices'], dtype=np.float64).reshape(-1, 3)
            out.convex.append(Convex(own(int(piece['transformIndex']), _vec(piece['offset']) + q * err),
                                     float(s.get('radius', 0.0))))


# ------------------------------------------------------------------------------------------------ bodies


@dataclass
class Body:
    name: str
    filter_info: int
    hkp_motion: int
    mass: float                  # 0: fixed / keyframed (no inverse mass)
    rotation: np.ndarray         # (3, 3)
    position: np.ndarray         # (3,)
    leaves: Leaves | None        # None: the body has no shape (the migration skips it)

    @property
    def motion_type(self) -> int:
        return MOTION.get(self.hkp_motion, 2)


@dataclass
class Read:
    bodies: list[Body]
    types: dict[str, int]
    dropped_by_migration: int
    constraints: int = 0         # hkpConstraintInstance of the systems (the maps have none; convert refuses any)


def read(hkt: bytes) -> Read:
    root = plain(hkt)
    shapes = _Shapes()
    bodies = []
    constraints = 0
    for nv in root['namedVariants']:
        data = nv['variant']
        if data is None or data['__type__'] != 'hkpPhysicsData':
            continue
        for system in data.get('systems', []):
            constraints += len(system.get('constraints', []))
            for rb in system.get('rigidBodies', []):
                col = rb['collidable']
                motion = rb['motion']
                state = motion.get('motionState', {})
                tr = np.asarray(state.get('transform', (1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1)),
                                dtype=np.float64).reshape(4, 4).T          # hkTransform: columns
                inv = motion.get('inertiaAndMassInv', (0.0, 0.0, 0.0, 0.0))
                leaves = None
                if col.get('shape') is not None:
                    leaves = Leaves()
                    shapes.leaves(col['shape'], np.eye(4), leaves)
                bodies.append(Body(str(rb.get('name') or ''), int(col.get('broadPhaseHandle', {}).get(FILTER_KEY, 0)),
                                   int(motion.get('type', 0)), 1.0 / inv[3] if inv[3] > 0 else 0.0,
                                   tr[:3, :3].copy(), tr[:3, 3].copy(), leaves))
    return Read(bodies, shapes.types, shapes.dropped_by_migration, constraints)


# ------------------------------------------------------------------------------------------------ writing

DONOR_MAD = 'NW_SUIDEN.MAD'     # the smallest stock MAD with every type written here (convex, sphere, compound, mesh,
                                # mass properties, string object): its type tables, libraries and physics system
SPHERE_FLAGS = 0x11             # hknpShape.flags of the stock hknpSphereShape (NW_SUIDEN's)
_SPLIT = ('Havok allows', 'more than 255', 'too many face indices')     # the HullErrors a cut cures
MAX_KEY_BITS = 32               # a shape key: the compound's instance bits + its child's


@dataclass
class Report:
    bodies: int = 0
    skipped: int = 0             # bodies without a shape (the migration skips them too)
    convex: int = 0              # hknpConvexShape written
    spheres: int = 0
    split: int = 0               # hulls beyond what Havok stores (vertices, face size), cut into exact pieces
    flat: int = 0                # flat convex leaves (radius 0, static bodies) written as their polygon's triangles
    meshes: int = 0              # hknpCompressedMeshShape written
    triangles: int = 0
    dropped_by_migration: int = 0    # leaves the run time migration loses (kept here)


def split_hull(points: np.ndarray) -> list[np.ndarray]:
    """The hull of `points` as pieces Havok can store: [points] when it can; else halved at the median of its vertices
    along its longest extent, each half the hull of its vertices on that side plus the points where the hull's edges
    cross the plane, and so on. The pieces' union is the hull exactly (up to float32 rounding)."""
    try:
        hkshape.build_hull(points.tolist())
        return [points]
    except hkshape.HullError as e:
        if not any(k in str(e) for k in _SPLIT):
            raise
    pts, tris = hkshape.hull_triangles(points.tolist())
    v = np.asarray(pts, dtype=np.float64)
    used = sorted({i for t in tris for i in t})
    hv = v[used]
    axis = int(np.argmax(hv.max(0) - hv.min(0)))
    d = float(np.median(hv[:, axis]))
    edges = {(min(a, b), max(a, b)) for t in tris for a, b in zip(t, t[1:] + t[:1])}
    cut = []
    for a, b in sorted(edges):
        pa, pb = v[a, axis] - d, v[b, axis] - d
        if pa * pb < 0:
            q = v[a] + pa / (pa - pb) * (v[b] - v[a])
            q[axis] = d
            cut.append(q)
    out: list[np.ndarray] = []
    for side in (hv[hv[:, axis] <= d], hv[hv[:, axis] >= d]):
        out += split_hull(np.concatenate([side, np.asarray(cut).reshape(-1, 3)]))
    return out


def _hull2d(q: np.ndarray) -> list[int]:
    """Indices of the 2-D convex hull of `q` (n, 2), counter-clockwise (monotone chain)."""
    order = sorted(range(len(q)), key=lambda i: (q[i, 0], q[i, 1]))

    def cross(o: int, a: int, b: int) -> float:
        return float((q[a, 0] - q[o, 0]) * (q[b, 1] - q[o, 1]) - (q[a, 1] - q[o, 1]) * (q[b, 0] - q[o, 0]))
    lo: list[int] = []
    for i in order:
        while len(lo) >= 2 and cross(lo[-2], lo[-1], i) <= 0:
            lo.pop()
        lo.append(i)
    hi: list[int] = []
    for i in reversed(order):
        while len(hi) >= 2 and cross(hi[-2], hi[-1], i) <= 0:
            hi.pop()
        hi.append(i)
    return lo[:-1] + hi[:-1]


def flat_triangles(points: np.ndarray) -> np.ndarray:
    """A flat point set's convex polygon as a triangle fan (n, 3, 3); ValueError for no area (collinear points)."""
    c = points.mean(0)
    _, _, vt = np.linalg.svd(points - c)
    q = np.stack([(points - c) @ vt[0], (points - c) @ vt[1]], 1)
    loop = _hull2d(q)
    if len(loop) < 3:
        raise ValueError('a flat convex leaf without area')
    return np.array([[points[loop[0]], points[loop[k]], points[loop[k + 1]]] for k in range(1, len(loop) - 1)])


def _sphere(tf: hkfile.Tagfile, centre: np.ndarray, radius: float) -> tuple[hkfile.Block, hkshape.MassProperties]:
    """An hknpSphereShape as the stock ones: type 1, dispatch 2, flags 0x11, its centre the hull's one vertex, mass
    properties of the solid ball, maxAllowedPenetration 0.165 x the diameter."""
    shape = tf.new('hknpSphereShape')
    v = shape.value
    v['type'].set_int(1)
    v['dispatchType'].set_int(2)
    v['flags'].set_int(SPHERE_FLAGS)
    v['numShapeKeyBits'].set_int(0)
    v['convexRadius'].set_f32(radius)
    v['userData'].set_int(0)
    vol = 4.0 / 3.0 * math.pi * radius ** 3
    mass = vol * hkshape.DENSITY
    i = 0.4 * mass * radius * radius
    mp = hkshape.MassProperties(vol, mass, tuple(float(x) for x in centre), (i, i, i))     # type: ignore[arg-type]
    hkshape.write_mass(tf, shape, mp)
    a = hkshape._new_array(tf, v['hull']['vertices'], 1)      # the hull's other arrays stay empty (the stock ones')
    a.data[:] = struct.pack('<3f', *(float(x) for x in centre))   # type: ignore[union-attr]
    v['maxAllowedPenetration'].set_f32(hkshape.PENETRATION_FACTOR * 2 * radius)
    return shape, mp


def _body_shape(tf: hkfile.Tagfile, b: hkcms_build.Builder, body: Body, rep: Report) -> hkfile.Block:
    """The body's leaves as one shape: a single leaf as it is, several as an hknpCompoundShape of them (identity
    instances; the leaves are in body space already). A dynamic body's shapes carry mass properties."""
    leaves = body.leaves
    assert leaves is not None
    items: list[tuple[hkfile.Block, np.ndarray, int, hkshape.MassProperties]] = []
    tris = [leaves.tris()]
    for c in leaves.convex:
        if len(c.points) == 1:
            shape, mp = _sphere(tf, c.points[0], c.radius)
            r = c.radius
            items.append((shape, hkcms_build._out32(np.array([c.points[0] - r, c.points[0] + r])), 0, mp))
            rep.spheres += 1
            continue
        try:
            pieces = split_hull(c.points)
        except hkshape.HullError as e:
            if 'coplanar' in str(e) and c.radius == 0 and body.motion_type == 0:
                tris.append(flat_triangles(c.points))
                rep.flat += 1
                continue
            raise ValueError(f'{body.name}: {e}') from e
        rep.split += len(pieces) > 1
        for p in pieces:
            data = hkshape.convex_data(p.tolist(), c.radius)
            shape = hkshape.write_convex(tf, data)
            hv = np.asarray(data.hull.vertices, dtype=np.float64)
            items.append((shape, hkcms_build._out32(np.array([hv.min(0) - c.radius, hv.max(0) + c.radius])), 0,
                          data.mass))
            rep.convex += 1
    t = np.concatenate(tris)
    if len(t):
        for verts, prims, vals in hkcms_build.soup_tiles(t, np.full(len(t), MESH_VALUE), quads=True):
            m = hkcms_build.make_mesh(verts, prims, vals)
            shape = b.mesh(m, None)                 # type: ignore[arg-type]
            lo, hi = (tuple(float(x) for x in m.domain[k]) for k in (0, 1))
            mp = hkshape.box_mass(lo, hi, hkshape.DENSITY * float(np.prod(m.domain[1] - m.domain[0])))  # type: ignore[arg-type]
            hkshape.write_mass(tf, shape, mp if body.motion_type == 2 else None)   # no 0xF201 string (the migration's)
            items.append((shape, m.domain, (m.max_key + 1).bit_length(), mp))
            rep.meshes += 1
            rep.triangles += m.num_triangles
    if not items:
        raise ValueError(f'{body.name}: a shape without leaves')
    if len(items) == 1:
        return items[0][0]
    bits = len(items).bit_length()
    if bits + max(x[2] for x in items) > MAX_KEY_BITS:
        raise ValueError(f'{body.name}: {len(items)} leaves need more than {MAX_KEY_BITS} shape key bits')
    comp = b.compound([x[0] for x in items], [x[1] for x in items], [x[2] for x in items], None)  # type: ignore[arg-type]
    ident = (0.0, 0.0, 0.0, 1.0), (0.0, 0.0, 0.0)
    hkshape.write_mass(tf, comp, hkshape.combine([(x[3], *ident) for x in items]) if body.motion_type == 2 else None)
    return comp


def _bake_pose(body: Body) -> Body:
    """`body` with any non-identity position / rotation baked into its leaf geometry and its own pose reset to identity
    (EDF6's map loader 0x142C40 drops per-body transforms when merging a model's bodies into one compound)."""
    if body.leaves is None:
        return body
    pos = body.position
    rot = body.rotation
    if np.allclose(pos, 0.0, atol=1e-7) and np.allclose(rot, np.eye(3), atol=1e-7):
        return body
    convex = [Convex(c.points @ rot.T + pos, c.radius) for c in body.leaves.convex]
    tris = [t @ rot.T + pos for t in body.leaves.triangles]
    return Body(body.name, body.filter_info, body.hkp_motion, body.mass,
                np.eye(3, dtype=np.float64), np.zeros(3, dtype=np.float64), Leaves(convex, tris))


def convert(hkt: bytes, donor: bytes, *, bake_pose: bool = False) -> tuple[bytes, Report]:
    """The legacy collision `hkt` as the Havok 2020 collision.hkt (on `donor`, a stock map's: its type tables,
    material / motion libraries and physics system kept, its bodies, constraints and palettes dropped). ValueError for
    anything the conversion has no rule for (a constraint, a shape type, a flat leaf with thickness or of a moving body).
    `bake_pose=True` folds each body's position / rotation into its leaf vertices and writes identity body poses."""
    r = read(hkt)
    if r.constraints:
        raise ValueError(f'{r.constraints} constraints: no conversion for them')
    rep = Report(dropped_by_migration=r.dropped_by_migration)
    tf = hkfile.read(donor)
    don = hkcms_build.find_donor(tf)
    b = hkcms_build.Builder(tf)
    made: list[tuple[Body, hkfile.Block]] = []
    for body in r.bodies:
        if body.leaves is None:
            rep.skipped += 1
            continue
        if bake_pose:
            body = _bake_pose(body)
        made.append((body, _body_shape(tf, b, body, rep)))
    rep.bodies = len(made)
    cinfos = tf.new(don.cinfos.type, len(made))
    for k, (body, shape) in enumerate(made):
        don.cinfos.copy_element(0, cinfos, k)       # the donor's first (static) body: the template
        e = cinfos[k]
        e['shape'].set_target(shape)
        e['name'].set_target(tf.string(body.name))
        e['flags'].set_int(0)
        e['collisionFilterInfo'].set_int(body.filter_info)
        e['materialId'].set_int(0)
        e['qualityId'].set_int(QUALITY)
        e['userData'].set_int(0)
        e['motionType'].set_int(body.motion_type)
        e['position'].set_vec((*(float(x) for x in body.position), 0.0))
        e['orientation'].set_vec(hkshape.matrix_quat(body.rotation.tolist()))
        e['mass'].set_f32(body.mass if body.motion_type == 2 else 0.0)
        e['massDistribution'].set_target(None)
        e['motionPropertiesId'].set_int(0xFFFF)
    don.system.value['bodyCinfos'].set_target(cinfos)
    don.system.value['constraintCinfos'].set_target(None)
    variants = tf.new(don.variants.type, 1)
    don.variants.copy_element(don.scene_variant, variants, 0)
    tf.root.value['namedVariants'].set_target(variants)
    return tf.write(), rep


def is_legacy(mad: bytes) -> bool:
    """The MAD's collision.hkt is an older Havok file (2014 packfile, 2015 TAG0), not the 2020 TAG0 EDF6 ships."""
    return hktag.havok_format(bigmap.Marc.parse(mad).get('collision.hkt')) != '2020'


def convert_mad(mad: bytes, donor_mad: bytes) -> bytes:
    """A legacy map's MAD (a MARC holding collision.hkt alone, as every MAD) as EDF6's: its collision converted on
    the donor MAD's (DONOR_MAD from the player's EDF6)."""
    m = bigmap.Marc.parse(mad)
    if [n for n, _ in m.files] != ['collision.hkt']:
        raise ValueError(f'a MAD of members {[n for n, _ in m.files]} (collision.hkt alone expected)')
    out, _rep = convert(m.get('collision.hkt'), bigmap.Marc.parse(donor_mad).get('collision.hkt'))
    return hkcms_build.write_mad(out)


# ------------------------------------------------------------------------------------------------ the invariant check


@dataclass
class _Out:
    spheres: list[tuple[np.ndarray, float]] = field(default_factory=list)
    convex: list[tuple[np.ndarray, float]] = field(default_factory=list)
    triangles: list[np.ndarray] = field(default_factory=list)


def _out_leaves(tag: hktag.Tag, buf: bytearray, item: int, out: _Out) -> None:
    kind, at, _ = tag.item(item)
    if kind == 'hknpCompressedMeshShape':
        out.triangles.append(hkcms.Cms(tag, buf, item).triangles())
    elif kind == 'hknpCompoundShape':
        _, iat, n = tag.item(tag.u32(at + tag.offset(kind, 'instances')))
        size = tag.size('hknpShapeInstance')
        o_shape, o_scale = tag.offset('hknpShapeInstance', 'shape'), tag.offset('hknpShapeInstance', 'scale')
        for k in range(n):
            ia = iat + k * size
            if (struct.unpack_from('<7f', buf, ia) != (0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0)
                    or struct.unpack_from('<3f', buf, ia + o_scale) != (1.0, 1.0, 1.0)):
                raise ValueError(f'compound instance {k} is moved')
            _out_leaves(tag, buf, tag.u32(ia + o_shape), out)
    elif kind in ('hknpConvexShape', 'hknpSphereShape'):
        radius = struct.unpack_from('<f', buf, at + tag.offset(kind, 'convexRadius'))[0]
        _, vat, nv = tag.item(tag.u32(at + tag.offset(kind, 'hull') + tag.offset('hknpConvexHull', 'vertices')))
        v = np.frombuffer(bytes(buf[vat:vat + 12 * nv]), dtype='<f4').astype(np.float64).reshape(-1, 3)
        (out.spheres if kind == 'hknpSphereShape' else out.convex).append((v, radius))
    else:
        raise ValueError(f'a {kind} in the converted file')


def _volume(points: np.ndarray) -> tuple[float, float]:
    """(volume, surface area) of the hull of `points` by Qhull, independent of hkshape's hull builder that convert uses (and more
    robust: on a cloud of near-duplicate points, a piece's vertices added to its leaf's, hkshape.quickhull can return
    triangles that overlap). scipy is a check-time dependency only (the installer does not bundle it, nor run verify)."""
    from scipy.spatial import ConvexHull  # noqa: PLC0415
    h = ConvexHull(points)
    return float(h.volume), float(h.area)


ROUND = 1e-6     # verify's length tolerance (x the coordinates' size, at least 1): a few float32 steps


def _area(t: np.ndarray) -> float:
    return float(np.linalg.norm(np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]), axis=1).sum() / 2) if len(t) else 0.0


def verify(hkt: bytes, out: bytes) -> list[str]:
    """What the converted `out` does not keep of the legacy `hkt` (empty: nothing). Bodies: the same ones (those with a
    shape) in the same order with the same name, collisionFilterInfo, motion type (the migration's mapping), qualityId
    0xFF, position / orientation (float32), the hkp mass of a dynamic one. Leaves, per body: every sphere (centre,
    radius); every convex piece inside an input convex leaf of its radius, the pieces' volume the leaves' (so their
    union is the leaves); the triangles (with the fans of the flat leaves): their number, area and bounds (to the mesh
    quantisation)."""
    src = read(hkt)
    tag = hktag.Tag(out)
    buf = bytearray(out)
    B = 'hknpPhysicsSystemData::bodyCinfoWithAttachment'
    scene = tag.root_variant('hknpPhysicsSceneData')
    _, sat, ns = tag.item(tag.u32(scene + tag.offset('hknpPhysicsSceneData', 'systemDatas')))
    if ns != 1:
        return [f'{ns} physics systems']
    _, sys_at, _ = tag.item(tag.u32(sat))
    _, bat, nb = tag.item(tag.u32(sys_at + tag.offset('hknpPhysicsSystemData', 'bodyCinfos')))
    bodies = [b for b in src.bodies if b.leaves is not None]
    problems: list[str] = []
    if nb != len(bodies):
        return [f'{nb} bodies written, {len(bodies)} with a shape']
    size = tag.size(B)
    off = {m: tag.offset(B, m) for m in ('shape', 'name', 'collisionFilterInfo', 'qualityId', 'motionType', 'position',
                                         'orientation', 'mass')}
    for k, body in enumerate(bodies):
        at = bat + k * size
        bad = []
        if tag.cstr(tag.u32(at + off['name'])) != body.name:
            bad.append('name')
        if struct.unpack_from('<I', buf, at + off['collisionFilterInfo'])[0] != body.filter_info:
            bad.append('collisionFilterInfo')
        if buf[at + off['qualityId']] != QUALITY:
            bad.append('qualityId')
        if buf[at + off['motionType']] != body.motion_type:
            bad.append('motionType')
        pos = np.array(struct.unpack_from('<3f', buf, at + off['position']))
        if np.abs(pos - body.position).max() > 1e-6 * max(1.0, float(np.abs(body.position).max())):
            bad.append('position')
        rot = np.array(hkshape.quat_matrix(struct.unpack_from('<4f', buf, at + off['orientation'])))
        if np.abs(rot - body.rotation).max() > 1e-5:
            bad.append('orientation')
        mass = struct.unpack_from('<f', buf, at + off['mass'])[0]
        if body.motion_type == 2 and abs(mass - body.mass) > 1e-6 * body.mass:
            bad.append('mass')
        got = _Out()
        _out_leaves(tag, buf, tag.u32(at + off['shape']), got)
        bad += _leaf_problems(body.leaves, got, body.motion_type)      # type: ignore[arg-type]
        if bad:
            problems.append(f'{body.name}: ' + ', '.join(bad))
    return problems


def _leaf_problems(src: Leaves, got: _Out, motion: int) -> list[str]:
    bad = []
    spheres = [c for c in src.convex if len(c.points) == 1]
    if len(spheres) != len(got.spheres) or any(
            np.abs(v[0] - c.points[0]).max() > 1e-5 or abs(r - c.radius) > 1e-6
            for c, (v, r) in zip(spheres, got.spheres)):
        bad.append('spheres')
    tris = [src.tris()]
    solid: list[tuple[np.ndarray, float, float, float]] = []
    vol_in = slack = 0.0
    for c in src.convex:
        if len(c.points) == 1:
            continue
        try:
            hkshape.hull_triangles(c.points.tolist())       # HullError: flat
        except hkshape.HullError:
            if motion != 0 or c.radius != 0:
                bad.append('a flat leaf of a moving body / with radius')
            tris.append(flat_triangles(c.points))
            continue
        vol, area = _volume(c.points)
        tol = area * ROUND * max(1.0, float(np.abs(c.points).max()))     # the surface moved by float32 rounding
        solid.append((c.points, c.radius, vol, tol))
        vol_in += vol
        slack += tol
    vol_out = 0.0
    for v, r in got.convex:
        # inside a leaf: adding the piece's vertices does not grow the leaf's hull (a test of volumes, which a hull's
        # sliver triangles do not upset as a test of its planes would)
        lo, hi = v.min(0), v.max(0)
        if not any(abs(r - rr) <= 1e-6 and (p.min(0) - lo).max() <= ROUND * max(1.0, float(np.abs(p).max()))
                   and (hi - p.max(0)).max() <= ROUND * max(1.0, float(np.abs(p).max()))
                   and _volume(np.concatenate([p, v]))[0] <= vol + tol for p, rr, vol, tol in solid):
            bad.append('a convex piece outside every leaf')
            break
        vol_out += _volume(v)[0]
    else:
        if abs(vol_out - vol_in) > 2 * slack:
            bad.append(f'convex volume {vol_out:.6g} (leaves {vol_in:.6g})')
    t_in = np.concatenate(tris)
    if len(t_in):
        r = np.round(t_in, 6)
        t_in = t_in[~((r[:, 0] == r[:, 1]).all(1) | (r[:, 1] == r[:, 2]).all(1) | (r[:, 2] == r[:, 0]).all(1))]
    t_out = np.concatenate(got.triangles) if got.triangles else np.zeros((0, 3, 3))
    if len(t_in) != len(t_out):
        bad.append(f'{len(t_out)} triangles ({len(t_in)} in)')
    elif len(t_in):
        a_in, a_out = _area(t_in), _area(t_out)
        p_in, p_out = t_in.reshape(-1, 3), t_out.reshape(-1, 3)
        ext = float((p_in.max(0) - p_in.min(0)).max())
        tol = max(ext, 1.0) * 2e-6 * 4             # a few steps of the 21-bit quantisation over the domain
        if abs(a_in - a_out) > 1e-3 * a_in + tol * tol:
            bad.append(f'triangle area {a_out:.6g} (in {a_in:.6g})')
        if np.abs(p_in.min(0) - p_out.min(0)).max() > tol or np.abs(p_in.max(0) - p_out.max(0)).max() > tol:
            bad.append('triangle bounds')
    return bad
