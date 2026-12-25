"""hknpHeightFieldShape in a Havok 2020 tagfile: the types, the shape, its bounding volume (map redesign A3, the ground
underlay: pylib/map_underlay.py).

EDF.dll registers the whole height field family (reflection records, EDF.dll RVAs):
  hknpHeightFieldShape            0x1FB4B70  v7, native 0xC0, parent hknpCompositeShape (v3)
  hknpHeightFieldGeometry         0x1FB4A00  v0, abstract, parent hkReferencedObject, no fields
  hknpDefaultHeightFieldGeometry  0x1FB5040  v1, native 0x50 (vtable 0x18BBB00)
  hknpHeightFieldGeometry::Fold   0x1FB4AB0  a signed 32-bit enum
  hknpHeightFieldBoundingVolume   0x1FB4950  v0, native 0x60
  hknpMinMaxQuadTree              0x1FB3BD0  v0, native 0x30 (coarseTreeData, offset, multiplier, invMultiplier)
No stock file uses them, so a map's collision.hkt lacks their tagfile types: `add_types` writes them, laid out the way
the tagfile carries the stock types (members packed at their natural alignment, an empty base 0 bytes, a struct rounded
up to its alignment, a pointer / hkArray / hkRefPtr 4 bytes; checked against hknpShape / hknpCompositeShape /
hknpShapeInstance / hkAabb of the stock files), member flags as the native fields' (0x20), the count of unserialised
native fields in the upper member-count bits (hkReferencedObject 2, hknpCompoundShape 1: hknpHeightFieldShape's
mutationSignals is its 1).

The shape as its constructor 0xDFBF80 (geometry, scale, dispatch type, bounding volume) leaves it:
  type 13, flags 4 | 8, shapeTagCodecInfo 0xFFFFFFFF, intSizeX / Z = resolution - 1, numBitsX / Z = bit length of
  intSize, numShapeKeyBits = numBitsX + numBitsZ + 2, intToFloatScale = |scale| (w 1), floatToIntScale = 1 / scale
  (w 1), aabb (0, hmin sy, 0) .. (intSizeX sx, hmax sy, intSizeZ sz), w 0. The writer reserves the editable
  floor in the initial box so an enclosing compound also covers later craters below the original minimum height.
  The reflected constructor 0xD814A0 only zeroes and has no finish step, and the tree is built by the constructor only
  when no bounding volume is given (0xE34510): the file carries the bounding volume.
The geometry (getQuad 0xDFD0F0): height(x, z) = storage[z * resX + x] * heightScale + heightOffset; a quad's shape tag
shapeTags[z * resX + x], 0xFFFF with no shapeTags. A sample cannot be a hole.

The bounding volume (0xE345A0, tree 0xEA66C0, upper levels 0xEA6A00), minLevel 2 as the constructor asks:
  L = 1 + the doublings from 4 up to max(intSizeX, intSizeZ); minLevel clamped to [1, L]; a block is 1 << minLevel
  quads; bx = ceil(intSizeX / block) made even, bz too. The tree: offset (4 x) the lowest height, multiplier
  (hi - lo) / 65535, invMultiplier its reciprocal (0 for a flat field); levels: 1 + bit length of max(bx/2, bz/2) - 1,
  level 0 bx/2 x bz/2 nodes, each next (r + 1) / 2; a node is 4 u32 (four children's 16-bit min and max).
  Level 0: block (xb, zb) = the samples [x0, x0 + block] x [z0, z0 + block] clipped to the field; quantised
  min = trunc((min - offset) inv - 1), max = trunc((max - offset) inv + 1), both clamped to [0, 65535]; a block past the
  field min 0xFFFF / max 0. Node index (zRes (xb >> 1) + (zb >> 1)) * 4, quadrant (xb & 1) + 2 (zb & 1):
  q0 min word 0 low, max word 2 low; q1 word 0 high, word 2 high; q2 word 1 high, word 3 high; q3 word 1 low, word 3 low.
  An upper node's quadrant (dx, dz) = the child node (2 px + dx, 2 pz + dz) of the level under it: min of its 4 mins,
  max of its 4 maxes (a missing child min 0xFFFF / max 0).
At run time a region of samples is changed by writing the u16 storage and calling the shape's updateRegion 0xE3C530
(shape, x0, z0, x1, z1): it rebuilds the tree over the region (offset / multiplier stay as written: a height under
the tree's offset is clamped there) and the aabb's y, then signals the change (0xDA0340 on shape + 0xB0).
"""
from __future__ import annotations

from dataclasses import dataclass

import numpy as np

import hkfile

TYPE = 13                 # hknpShapeType: height field
DISPATCH = 3              # hknpCollisionDispatchType COMPOSITE (not DISTANCE_FIELD 4: see COMPOSITE_ONLY_TYPES)
DISPATCH_CONVEX = 2       # hknpCollisionDispatchType CONVEX
DISPATCH_COMPOSITE = 3    # hknpCollisionDispatchType COMPOSITE
# Shape types whose shape-function-table entry for convertVertexIdsToVertices (call +0x68 through [0x20F1930], the
# table built by 0xD9E510) is the not-implemented assert 0xE30450: compressed mesh 8, compound 11, height field 13.
# A shape of these types must have dispatch COMPOSITE. The game merges the bodies of a placed model into one
# hknpCompoundShape at load (0x142C40 -> 0x181420), and the compound's child walk (0xDC5760, gate at 0xDC59FB
# `cmp byte [child+0x19], 3`) recurses only into a COMPOSITE child (its table call +0xD8); any other child is handed
# on as a convex leaf, the face clipper (0x15DA320) calls +0x68 on it (0x15DA40F) and Havok asserts (int3 0xE30511).
# Every slot those paths call is implemented for type 13 or shared with type 8 (docs/re/map-redesign-re-underlay-crash.md).
COMPOSITE_ONLY_TYPES = frozenset((8, 11, TYPE))
FLAGS = 4 | 8             # the composite constructor's 4, the height field's 8
MIN_LEVEL = 2             # the constructor's bounding volume (0xE34510(geometry, 2))
Q = 65535

SHAPE = 'hknpHeightFieldShape'
GEOMETRY = 'hknpDefaultHeightFieldGeometry'
VOLUME = 'hknpHeightFieldBoundingVolume'


# ------------------------------------------------------------------------------------------------ types


def _type(name: str, body: int, subtype: int, size: int, align: int, version: int = 0, parent=None,  # noqa: ANN001
          members=(), mcf: int = 0, abstract: int = 0) -> hkfile.Type:  # noqa: ANN001
    t = hkfile.Type(name)
    t.has_body = True
    t.body_flags, t.subtype_flags = body, subtype
    t.size, t.align_raw, t.version = size, align, version
    t.parent, t.abstract, t.member_count_flags = parent, abstract, mcf
    t.members = [hkfile.Member(n, 0x20, o, ty) for n, o, ty in members]
    return t


def _array(table: hkfile.TypeTable, elem: hkfile.Type) -> hkfile.Type:
    """hkArray<elem,hkContainerHeapAllocator>, the members and allocator of the table's own hkArrays."""
    alloc = table.get('hkContainerHeapAllocator')
    t = hkfile.Type('hkArray')
    t.template = [hkfile.TemplateParam('tT', elem), hkfile.TemplateParam('tAllocator', alloc)]
    got = table.find(t.full_name)
    if got is not None:
        return got
    model = next(x for x in table.types if x.name == 'hkArray' and x.has_body and x.template
                 and x.template[-1].type_value is alloc)
    t.has_body = True
    for k in ('body_flags', 'subtype_flags', 'version', 'size', 'align_raw', 'abstract', 'member_count_flags'):
        setattr(t, k, getattr(model, k))
    t.pointee = elem
    t.members = [hkfile.Member(m.name, m.flags, m.offset, m.type) for m in model.members]
    return table.add(t)


def _refptr(table: hkfile.TypeTable, target: hkfile.Type) -> hkfile.Type:
    """hkRefPtr<target>, as the table's hkRefPtr<hknpShape>."""
    model = table.get('hkRefPtr<hknpShape>')
    t = hkfile.Type('hkRefPtr')
    t.template = [hkfile.TemplateParam(model.template[0].name, target)]
    got = table.find(t.full_name)
    if got is not None:
        return got
    t.has_body = True
    for k in ('body_flags', 'subtype_flags', 'version', 'size', 'align_raw', 'abstract', 'member_count_flags'):
        setattr(t, k, getattr(model, k))
    t.pointee = target
    t.members = [hkfile.Member(m.name, m.flags, m.offset, m.type) for m in model.members]
    return table.add(t)


def add_types(tf: hkfile.Tagfile) -> None:
    """The height field types into the file's type table (nothing when they are there already). The base types they
    use are every stock collision.hkt's (a KeyError otherwise: not a map's collision file)."""
    T = tf.types
    if T.find(SHAPE) is not None:
        return
    g = T.get
    ref = g('hkReferencedObject')
    u16, u32, i32, real = g('hkUint16'), g('hkUint32'), g('hkInt32'), g('hkReal')
    vec, aabb, hkbool = g('hkVector4'), g('hkAabb'), g('hkBool')
    integer = g('int')
    rec = 0x7                                   # subtype: a record
    geom = T.add(_type('hknpHeightFieldGeometry', 0x39, rec, 1, 1, parent=ref, abstract=2))
    fold = T.add(_type('hknpHeightFieldGeometry::Fold', 0x09, 0x8204, 4, 4))
    T.add(_type(GEOMETRY, 0x2D, rec, 28, 4, version=1, parent=geom, members=(
        ('storage', 0, _array(T, u16)), ('shapeTags', 4, _array(T, u16)), ('fold', 8, fold),
        ('resX', 12, integer), ('resZ', 16, integer), ('heightScale', 20, real), ('heightOffset', 24, real))))
    level = T.add(_type('hknpMinMaxQuadTree::MinMaxLevel', 0x29, rec, 8, 4, members=(
        ('minMaxData', 0, _array(T, u32)), ('xRes', 4, u16), ('zRes', 6, u16))))
    tree = T.add(_type('hknpMinMaxQuadTree', 0x29, rec, 48, 0x10, members=(
        ('coarseTreeData', 0, _array(T, level)), ('offset', 16, vec), ('multiplier', 32, real),
        ('invMultiplier', 36, real))))
    vol = T.add(_type(VOLUME, 0x29, rec, 64, 0x10, parent=ref, members=(('minMaxTree', 0, tree), ('minLevel', 48, i32))))
    T.add(_type(SHAPE, 0x2D, rec, 128, 0x10, version=7, parent=g('hknpCompositeShape'), mcf=1, members=(
        ('geometry', 28, _refptr(T, geom)), ('boundingVolumeData', 32, _refptr(T, vol)),
        ('intSizeX', 36, integer), ('intSizeZ', 40, integer), ('numBitsX', 44, integer), ('numBitsZ', 48, integer),
        ('includeShapeKeyInSdfContacts', 52, hkbool), ('floatToIntScale', 64, vec), ('intToFloatScale', 80, vec),
        ('aabb', 96, aabb))))


def remove_types(tf: hkfile.Tagfile) -> None:
    """`add_types` undone (strip: no height field left in the file): the types from its first one on (it appends them
    in one go, the first one 'hknpHeightFieldGeometry'), and the names only they used (appended after the file's own
    when it was written)."""
    T = tf.types
    first = T.find('hknpHeightFieldGeometry')
    if first is None:
        return
    gone = T.types[T.types.index(first):]
    ids = {id(t) for t in gone}
    del T.types[T.types.index(first):]
    T.body_order = [t for t in T.body_order if id(t) not in ids]
    for t in gone:
        if T.by_name.get(t.full_name) is t:
            del T.by_name[t.full_name]
    names = {t.name for t in T.types} | {p.name for t in T.types for p in t.template}
    fields = {m.name for t in T.types for m in t.members}
    while T.type_strings and T.type_strings[-1] not in names:
        T.type_strings.pop()
    while T.field_strings and T.field_strings[-1] not in fields:
        T.field_strings.pop()


# ------------------------------------------------------------------------------------------------ the tree


def _levels(bx: int, bz: int) -> list[tuple[int, int]]:
    gx, gz = bx // 2, bz // 2
    n = 1 + (max(gx, gz) - 1).bit_length()
    out = []
    for _ in range(n):
        out.append((gx, gz))
        gx, gz = (gx + 1) // 2, (gz + 1) // 2
    return out


def block_size(int_x: int, int_z: int, min_level: int = MIN_LEVEL) -> int:
    big = max(int_x, int_z)
    levels, s = 1, 4
    while s < big:
        levels += 1
        s <<= 1
    return 1 << max(1, min(min_level, levels))


@dataclass
class Tree:
    offset: float
    multiplier: float
    inv: float
    levels: list[tuple[int, int, np.ndarray]]      # xRes, zRes, minMaxData (u32, xRes * zRes * 4)


def _pack(lo: np.ndarray, hi: np.ndarray) -> np.ndarray:
    """(gx, gz) nodes from (2 gx, 2 gz) child mins / maxes (u16 as int64): (gx * gz * 4) u32, index (zRes x + z) * 4."""
    gx, gz = lo.shape[0] // 2, lo.shape[1] // 2
    q = lambda a, dx, dz: a[dx::2, dz::2].astype(np.uint32)  # noqa: E731
    w = np.zeros((gx, gz, 4), dtype=np.uint32)
    w[..., 0] = q(lo, 0, 0) | (q(lo, 1, 0) << 16)
    w[..., 2] = q(hi, 0, 0) | (q(hi, 1, 0) << 16)
    w[..., 1] = (q(lo, 0, 1) << 16) | q(lo, 1, 1)
    w[..., 3] = (q(hi, 0, 1) << 16) | q(hi, 1, 1)
    return w.reshape(-1)


def _unpack(data: np.ndarray, gx: int, gz: int) -> tuple[np.ndarray, np.ndarray]:
    w = data.reshape(gx, gz, 4)
    lo = np.empty((2 * gx, 2 * gz), dtype=np.int64)
    hi = np.empty_like(lo)
    lo[0::2, 0::2], lo[1::2, 0::2] = w[..., 0] & 0xFFFF, w[..., 0] >> 16
    hi[0::2, 0::2], hi[1::2, 0::2] = w[..., 2] & 0xFFFF, w[..., 2] >> 16
    lo[0::2, 1::2], lo[1::2, 1::2] = w[..., 1] >> 16, w[..., 1] & 0xFFFF
    hi[0::2, 1::2], hi[1::2, 1::2] = w[..., 3] >> 16, w[..., 3] & 0xFFFF
    return lo, hi


def build_tree(h: np.ndarray, lo: float, hi: float, min_level: int = MIN_LEVEL) -> Tree:
    """The min-max tree over heights h (resX, resZ) in metres; `lo` / `hi` the range the tree covers (at most the
    lowest / at least the highest height: room for heights changed at run time)."""
    res_x, res_z = h.shape
    int_x, int_z = res_x - 1, res_z - 1
    block = block_size(int_x, int_z, min_level)
    bx, bz = -(-int_x // block), -(-int_z // block)
    bx, bz = bx + (bx & 1), bz + (bz & 1)
    mult = (hi - lo) / Q
    inv = 1.0 / mult if hi > lo else 0.0
    # block minima / maxima over samples [x0, x0 + block] (clipped), i.e. the block's quads and their far edge
    pad_x, pad_z = bx * block + 1, bz * block + 1
    hp_lo = np.full((pad_x, pad_z), np.inf)
    hp_hi = np.full((pad_x, pad_z), -np.inf)
    hp_lo[:res_x, :res_z] = h
    hp_hi[:res_x, :res_z] = h
    def reduce(a: np.ndarray, f) -> np.ndarray:  # noqa: ANN001
        body = f(a[:-1].reshape(bx, block, pad_z), axis=1)                 # rows x0 .. x0 + block - 1
        body = f(np.stack([body, a[block::block]]), axis=0)               # and row x0 + block
        body2 = f(body[:, :-1].reshape(bx, bz, block), axis=2)
        return f(np.stack([body2, body[:, block::block]]), axis=0)
    bmin, bmax = reduce(hp_lo, np.min), reduce(hp_hi, np.max)
    f32 = np.float32
    qlo = np.where(np.isfinite(bmin), np.clip(np.trunc((bmin.astype(f32) - f32(lo)) * f32(inv) - f32(1)), 0, Q), Q)
    qhi = np.where(np.isfinite(bmax), np.clip(np.trunc((bmax.astype(f32) - f32(lo)) * f32(inv) + f32(1)), 0, Q), 0)
    qlo, qhi = qlo.astype(np.int64), qhi.astype(np.int64)
    levels = []
    for k, (gx, gz) in enumerate(_levels(bx, bz)):
        if k:
            plo, phi = _unpack(levels[-1][2], *levels[-1][:2])           # children: (2 cgx, 2 cgz) of last level
            cgx, cgz = levels[-1][0], levels[-1][1]
            qlo = np.full((2 * gx, 2 * gz), Q, dtype=np.int64)
            qhi = np.zeros((2 * gx, 2 * gz), dtype=np.int64)
            qlo[:cgx, :cgz] = plo.reshape(cgx, 2, cgz, 2).min(axis=(1, 3))
            qhi[:cgx, :cgz] = phi.reshape(cgx, 2, cgz, 2).max(axis=(1, 3))
        levels.append((gx, gz, _pack(qlo, qhi)))
    return Tree(float(f32(lo)), float(f32(mult)), float(f32(inv)), levels)


def tree_bounds(tree: Tree, level: int, xb: int, zb: int) -> tuple[float, float]:
    """(min, max) metres the tree gives a level-`level` child (xb, zb)."""
    gx, gz, data = tree.levels[level]
    lo, hi = _unpack(data, gx, gz)
    return tree.offset + lo[xb, zb] * tree.multiplier, tree.offset + hi[xb, zb] * tree.multiplier


# ------------------------------------------------------------------------------------------------ the shape


@dataclass
class Field:
    """Samples in metres, h[x, z] at (x sx, z sz) of the shape's space; [floor, ceiling] the heights the field may take
    at run time too (the u16 storage's range and the tree's: a sample changed outside it is clamped)."""
    h: np.ndarray
    sx: float
    sz: float
    floor: float
    ceiling: float


def quantise(f: Field) -> tuple[np.ndarray, float, float]:
    """(u16 storage [z * resX + x], heightScale, heightOffset): every height rounded down (never over what was
    asked)."""
    top = max(float(f.h.max()), f.ceiling)
    offset = float(np.float32(f.floor))
    scale = float(np.float32(max(top - offset, 1e-3) / (Q - 1)))
    s = np.floor((f.h - offset) / scale).astype(np.int64)
    s = np.clip(s, 0, Q)
    # float32 evaluation as the game does it: step down where the rounding went over
    def height(v: np.ndarray) -> np.ndarray:
        return v.astype(np.float32) * np.float32(scale) + np.float32(offset)
    over = height(s) > f.h.astype(np.float32)
    while over.any():
        s[over] = np.maximum(s[over] - 1, 0)
        over = (height(s) > f.h.astype(np.float32)) & (s > 0)
    return s.astype(np.uint16).T.reshape(-1), scale, offset


def heights(storage: np.ndarray, res_x: int, res_z: int, scale: float, offset: float) -> np.ndarray:
    """The heights (resX, resZ) in metres of u16 `storage` [z * resX + x]: float32 as the game reads them."""
    return (storage.reshape(res_z, res_x).T.astype(np.float32) * np.float32(scale) + np.float32(offset)).astype(
        np.float64)


def stored(f: Field) -> np.ndarray:
    """The heights `write` stores for `f`, as `read` gives them back (each at most what `f` asks)."""
    storage, scale, offset = quantise(f)
    return heights(storage, *f.h.shape, scale, offset)


def write(tf: hkfile.Tagfile, f: Field) -> hkfile.Block:
    """A new hknpHeightFieldShape block (with its geometry and bounding volume) of the field."""
    add_types(tf)
    res_x, res_z = f.h.shape
    storage, scale, offset = quantise(f)
    stored = heights(storage, res_x, res_z, scale, offset)
    geom = tf.new(GEOMETRY)
    gv = geom.value
    arr = tf.new('hkUint16', len(storage), storage.astype('<u2').tobytes())
    gv['storage'].set_target(arr)
    gv['fold'].set_int(0)
    gv['resX'].set_int(res_x)
    gv['resZ'].set_int(res_z)
    gv['heightScale'].set_f32(scale)
    gv['heightOffset'].set_f32(offset)
    top = float(stored.max())
    tree = build_tree(stored, offset, max(offset + Q * scale, top))
    vol = tf.new(VOLUME)
    vv = vol.value
    tv = vv['minMaxTree']
    levels = tf.new('hknpMinMaxQuadTree::MinMaxLevel', len(tree.levels))
    for k, (gx, gz, data) in enumerate(tree.levels):
        e = levels[k]
        e['minMaxData'].set_target(tf.new('hkUint32', len(data), data.astype('<u4').tobytes()))
        e['xRes'].set_int(gx)
        e['zRes'].set_int(gz)
    tv['coarseTreeData'].set_target(levels)
    tv['offset'].set_vec((tree.offset,) * 4)
    tv['multiplier'].set_f32(tree.multiplier)
    tv['invMultiplier'].set_f32(tree.inv)
    vv['minLevel'].set_int(MIN_LEVEL)
    shape = tf.new(SHAPE)
    v = shape.value
    v['type'].set_int(TYPE)
    v['dispatchType'].set_int(DISPATCH)
    v['flags'].set_int(FLAGS)
    int_x, int_z = res_x - 1, res_z - 1
    bits_x, bits_z = int_x.bit_length(), int_z.bit_length()
    v['numShapeKeyBits'].set_int(bits_x + bits_z + 2)
    v['convexRadius'].set_f32(0.0)
    v['shapeTagCodecInfo'].set_int(0xFFFFFFFF)
    v['geometry'].set_target(geom)
    v['boundingVolumeData'].set_target(vol)
    v['intSizeX'].set_int(int_x)
    v['intSizeZ'].set_int(int_z)
    v['numBitsX'].set_int(bits_x)
    v['numBitsZ'].set_int(bits_z)
    v['includeShapeKeyInSdfContacts'].set_int(0)
    v['floatToIntScale'].set_vec((1.0 / f.sx, 1.0, 1.0 / f.sz, 1.0))
    v['intToFloatScale'].set_vec((f.sx, 1.0, f.sz, 1.0))
    # The loader builds enclosing compound BVHs from this initial box. updateRegion
    # refits the edited height field itself, not the immutable bounds in each parent.
    # Reserve the editable height range even for a flat map with no pre-existing low samples.
    v['aabb']['min'].set_vec((0.0, offset, 0.0, 0.0))
    v['aabb']['max'].set_vec((int_x * f.sx, top, int_z * f.sz, 0.0))
    return shape


# ------------------------------------------------------------------------------------------------ read back


@dataclass
class Read:
    res_x: int
    res_z: int
    sx: float
    sz: float
    h: np.ndarray            # (resX, resZ) metres
    tree: Tree
    min_level: int


def read(shape: hkfile.Block) -> Read:
    v = shape.value
    geom = v['geometry'].target
    vol = v['boundingVolumeData'].target
    if geom is None or vol is None:
        raise ValueError('height field without geometry / bounding volume')
    gv = geom.value
    rx, rz = gv['resX'].int(), gv['resZ'].int()
    st = gv['storage'].target
    s = np.frombuffer(bytes(st.data), dtype='<u2').reshape(rz, rx).T if st is not None else np.zeros((rx, rz))
    h = (s.astype(np.float32) * np.float32(gv['heightScale'].f32()) + np.float32(gv['heightOffset'].f32())).astype(
        np.float64)
    tv = vol.value['minMaxTree']
    lv = tv['coarseTreeData'].target
    levels = []
    for k in range(lv.count if lv is not None else 0):
        e = lv[k]
        d = e['minMaxData'].target
        levels.append((e['xRes'].int(), e['zRes'].int(),
                       np.frombuffer(bytes(d.data), dtype='<u4').copy() if d is not None else np.zeros(0, np.uint32)))
    tree = Tree(tv['offset'].vec(1)[0], tv['multiplier'].f32(), tv['invMultiplier'].f32(), levels)
    sc = v['intToFloatScale'].vec()
    return Read(rx, rz, sc[0], sc[2], h, tree, vol.value['minLevel'].int())


def problems(shape: hkfile.Block) -> list[str]:
    """What is wrong with a height field shape as written: the constructor's fields, the geometry's sizes, the tree's
    shape and that every node holds what is under it."""
    out: list[str] = []
    v = shape.value
    r = read(shape)
    if v['type'].int() != TYPE or v['dispatchType'].int() != DISPATCH or v['flags'].int() != FLAGS:
        out.append(f"type / dispatch / flags {v['type'].int()} / {v['dispatchType'].int()} / {v['flags'].int():#x}")
    ix, iz = v['intSizeX'].int(), v['intSizeZ'].int()
    if (ix, iz) != (r.res_x - 1, r.res_z - 1):
        out.append(f'intSize {ix} x {iz} for resolution {r.res_x} x {r.res_z}')
    bx_, bz_ = v['numBitsX'].int(), v['numBitsZ'].int()
    if (bx_, bz_) != (ix.bit_length(), iz.bit_length()) or v['numShapeKeyBits'].int() != bx_ + bz_ + 2:
        out.append('shape key bits')
    if bx_ + bz_ + 2 > 32:
        out.append('more than 32 shape key bits')
    f2i, i2f = v['floatToIntScale'].vec(), v['intToFloatScale'].vec()
    if any(abs(a * b - 1) > 1e-5 for a, b in zip(f2i, i2f)):
        out.append('floatToIntScale is not 1 / intToFloatScale')
    st = v['geometry'].target.value['storage']
    if st.count != r.res_x * r.res_z:
        out.append(f'storage {st.count} for {r.res_x} x {r.res_z}')
    lo, hi = v['aabb']['min'].vec(3), v['aabb']['max'].vec(3)
    if lo[1] > r.h.min() + 1e-3 or hi[1] < r.h.max() - 1e-3 or abs(hi[0] - ix * r.sx) > 1e-3 or abs(
            hi[2] - iz * r.sz) > 1e-3 or lo[0] != 0 or lo[2] != 0:
        out.append('aabb does not hold the field')
    want = build_tree(r.h, r.tree.offset, r.tree.offset + r.tree.multiplier * Q, r.min_level)
    if [(a, b) for a, b, _ in want.levels] != [(a, b) for a, b, _ in r.tree.levels]:
        out.append('tree levels')
        return out
    # every node bounds the samples under it (conservative), level 0 against the samples, the rest against level 0
    block = block_size(ix, iz, r.min_level)
    gx, gz, _ = r.tree.levels[0]
    qlo, qhi = _unpack(r.tree.levels[0][2], gx, gz)
    mlo = r.tree.offset + qlo * r.tree.multiplier
    mhi = r.tree.offset + qhi * r.tree.multiplier
    for xb in range(2 * gx):
        x0 = xb * block
        if x0 >= ix:
            continue
        for zb in range(2 * gz):
            z0 = zb * block
            if z0 >= iz:
                continue
            seg = r.h[x0:min(x0 + block, ix) + 1, z0:min(z0 + block, iz) + 1]
            if seg.min() < mlo[xb, zb] - 1e-4 or seg.max() > mhi[xb, zb] + 1e-4:
                out.append(f'tree level 0 block {xb},{zb} does not hold its samples')
                return out
    for k in range(1, len(r.tree.levels)):
        cgx, cgz, cd = r.tree.levels[k - 1]
        clo, chi = _unpack(cd, cgx, cgz)
        nlo = clo.reshape(cgx, 2, cgz, 2).min(axis=(1, 3))
        nhi = chi.reshape(cgx, 2, cgz, 2).max(axis=(1, 3))
        gx, gz, d = r.tree.levels[k]
        plo, phi = _unpack(d, gx, gz)
        if (plo[:cgx, :cgz] > nlo).any() or (phi[:cgx, :cgz] < nhi).any():
            out.append(f'tree level {k} does not hold level {k - 1}')
    return out


def memory(shape: hkfile.Block) -> int:
    """Run-time bytes: the shape 0xC0, the geometry 0x50 + 2 per sample (+ 2 per shape tag), the bounding volume 0x60
    + 4 per tree word + 0x18 per level, a body / broadphase entry ~0x200."""
    r = read(shape)
    words = sum(len(d) for _, _, d in r.tree.levels)
    return 0xC0 + 0x50 + 2 * r.res_x * r.res_z + 0x60 + 4 * words + 0x18 * len(r.tree.levels) + 0x200


def memory_of(res_x: int, res_z: int, min_level: int = MIN_LEVEL) -> int:
    """`memory` of the field `write` makes of res_x x res_z samples, from its size alone (the tree's shape depends on
    nothing else: build_tree): what a plan of fields costs before any is built (map_underlay._spacing)."""
    int_x, int_z = res_x - 1, res_z - 1
    block = block_size(int_x, int_z, min_level)
    bx, bz = -(-int_x // block), -(-int_z // block)
    bx, bz = bx + (bx & 1), bz + (bz & 1)
    levels = _levels(bx, bz)
    words = sum(4 * gx * gz for gx, gz in levels)
    return 0xC0 + 0x50 + 2 * res_x * res_z + 0x60 + 4 * words + 0x18 * len(levels) + 0x200

