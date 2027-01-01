"""EDF6 map collision (`collision.hkt` in <map>.MAD) written from scratch geometry: a Havok 2020.1 tagfile writer plus a
builder of static terrain / object bodies (hknpCompoundShape of hknpCompressedMeshShape tiles), in the layout the
stock EDF6 files have (docs/notes/map-collision.md; the tree rules are pylib/hkcms.py's). EDF6 has no heightfield shape the
map loader can use, so the terrain converted from EDF4.1 (pylib/sk_terrain.py) goes in as a triangle mesh like EDF6's
own ground (ig_heigen507_2).

  The tagfile itself is pylib/hkfile.py's graph (read, written back by Havok's layout rules).
  build_collision(donor, terrain_name, heights, x0, z0, step, bodies, tile_cells) -> bytes   the collision.hkt
  write_mad(hkt) -> bytes           the MAD (a MARC holding that file)

The donor is a stock EDF6 `collision.hkt` of the player's own game (IG_HEIGEN601.MAD's): its type tables, material /
motion libraries and physics system are kept, its bodies replaced. Nothing of it is stored in the repo.
"""
from __future__ import annotations

import struct
from dataclasses import dataclass, field

import numpy as np

import detmath
import hkfile
from hkfile import Block, Tagfile


# ------------------------------------------------------------------------------------------------ meshes

import hkcms  # noqa: E402  (decode_box / encode_box / the quantisation constants are its)

Q21, Q22 = hkcms.Q21, hkcms.Q22
QMAX = np.array([Q21, Q21, Q22], dtype=np.float64)
EMPTY_LO = struct.unpack('<f', struct.pack('<I', 0x7F7FFFEE))[0]    # an empty simd lane: lo = +huge, hi = -huge
EMPTY_HI = struct.unpack('<f', struct.pack('<I', 0xFF7FFFEE))[0]
MAX_PRIMS = 127          # Aabb4BytesCodec byte 3: leaf = prim << 1 (u8) and child offset = leaves of the first child << 1
MAX_VERTS = 256          # a primitive's indices are u8
MIN_EXTENT = 1e-3        # a mesh domain thinner than this on an axis is widened (the shared vertices divide by it)


def _out32(box: np.ndarray) -> np.ndarray:
    """`box` (2, 3) rounded outward to float32, as float64."""
    return hkcms._f32_out(np.asarray(box, dtype=np.float64))


@dataclass
class Mesh:
    """One hknpCompressedMeshShape's arrays (one section, every vertex shared)."""
    domain: np.ndarray           # (2, 3) float64, float32 exact
    sv: np.ndarray               # (n,) uint64 packed shared vertices
    pos: np.ndarray              # (n, 3) float64 their decoded positions
    prims: np.ndarray            # (m, 4) uint8
    values: np.ndarray           # (m,) uint16 per primitive material value (primitiveDataRuns)
    boxes: np.ndarray            # (m, 2, 3) float64 each primitive's box (decoded vertices)
    num_triangles: int
    max_key: int


def make_mesh(verts: np.ndarray, prims: np.ndarray, values: np.ndarray | None = None) -> Mesh:
    """Quantise `verts` (n, 3) over their float32 domain and describe `prims` (m, 4) (a, b, c, d; a triangle repeats c
    as d; the triangles are (a, b, c) and (a, c, d)). ValueError beyond what one section holds."""
    n, m = len(verts), len(prims)
    if not 0 < m <= MAX_PRIMS or n > MAX_VERTS:
        raise ValueError(f'a section holds at most {MAX_PRIMS} primitives / {MAX_VERTS} vertices, got {m} / {n}')
    dom = _out32(np.array([verts.min(0), verts.max(0)]))
    ext = dom[1] - dom[0]
    for k in range(3):
        if ext[k] < MIN_EXTENT:
            dom[1][k] = dom[0][k] + MIN_EXTENT
    dom = _out32(dom)
    ext = dom[1] - dom[0]
    q = np.rint((verts - dom[0]) / ext * QMAX).astype(np.uint64)
    sv = q[:, 0] | (q[:, 1] << np.uint64(21)) | (q[:, 2] << np.uint64(42))
    pos = dom[0] + q.astype(np.float64) * ext / QMAX
    idx = np.asarray(prims, dtype=np.int64)
    if ((idx[:, 0] == idx[:, 1]) | (idx[:, 1] == idx[:, 2]) | (idx[:, 2] == idx[:, 0]) | (idx[:, 1] == idx[:, 3])).any():
        raise ValueError('degenerate or folded primitive (prim[1] == prim[3] collides with Havok convex-piece sentinel)')
    pts = pos[idx]                                   # (m, 4, 3)
    boxes = np.stack([pts.min(1), pts.max(1)], 1)
    quads = int((idx[:, 2] != idx[:, 3]).sum())
    max_key = 2 * (m - 1) + (1 if idx[-1, 2] != idx[-1, 3] else 0)
    vals = np.zeros(m, dtype=np.uint16) if values is None else np.asarray(values, dtype=np.uint16)
    return Mesh(dom, sv, pos, idx.astype(np.uint8), vals, boxes, m + quads, max_key)


def _section_tree(boxes: np.ndarray, domain: np.ndarray) -> bytes:
    """The Aabb4BytesCodec tree (depth first, hkcms.py's rules) over the primitives' boxes: _section_tree_py's bytes,
    natively when native/aabb_tree.cpp's DLL is there (pylib/edf6native.py)."""
    import edf6native
    lib = edf6native.lib()
    if lib is not None and len(boxes):
        import ctypes
        b = np.ascontiguousarray(boxes, dtype=np.float64)
        d = np.ascontiguousarray(domain, dtype=np.float64)
        if b.shape[1:] == (2, 3) and d.shape == (2, 3):
            out = ctypes.create_string_buffer(4 * (2 * len(b) - 1))
            if lib.edf6_section_tree(b.ctypes.data, len(b), d.ctypes.data, out):
                return out.raw
    return _section_tree_py(boxes, domain)


def _encode_boxes(parent: np.ndarray, lo_b: np.ndarray, hi_b: np.ndarray) -> np.ndarray:
    """hkshape.encode_box for n boxes at once: parent (n, 2, 3), lo_b / hi_b (n, 3) already grown by the margin ->
    (n, 3) uint8 codes. The same double precision operations in the same order, so the same codes."""
    p0, p1 = parent[:, 0], parent[:, 1]
    ext = p1 - p0
    pos = ext > 0
    safe = np.where(pos, ext, 1.0)
    q = np.maximum(0.0, np.stack([(lo_b - p0), (p1 - hi_b)]) / safe * 226.0)       # (2, n, 3): lower code, upper code
    ac = np.minimum(15, np.floor(np.sqrt(q))).astype(np.int64)
    for _ in range(16):
        # a: p0 + a * a / 226 * ext > lo_b; c: p1 - c * c / 226 * ext < hi_b (one step down each while it holds)
        sq = ac * ac / 226.0 * ext
        bad = (ac > 0) & np.stack([(p0 + sq[0]) > lo_b, (p1 - sq[1]) < hi_b])
        if not bad.any():
            break
        ac -= bad
    return np.where(pos, ac[0] << 4 | ac[1], 0).astype(np.uint8)


def _decode_boxes(parent: np.ndarray, xyz: np.ndarray) -> np.ndarray:
    """hkshape.decode_box for n boxes at once: parent (n, 2, 3), xyz (n, 3) uint8 -> (n, 2, 3)."""
    ext = parent[:, 1] - parent[:, 0]
    ac = np.stack([xyz >> 4, xyz & 15]).astype(np.float64)
    sq = ac * ac / 226.0 * ext
    return np.stack([parent[:, 0] + sq[0], parent[:, 1] - sq[1]], axis=1)


def _section_tree_py(boxes: np.ndarray, domain: np.ndarray) -> bytes:
    """_section_tree's reference: _section_tree_ref's bytes (see _section_trees_py)."""
    return _section_trees_py([(boxes, domain)])[0]


def _section_trees_py(items: list[tuple[np.ndarray, np.ndarray]]) -> list[bytes]:
    """_section_tree_ref's bytes for every (boxes, domain) of `items`, built one tree level at a time over every node of
    that level of every tree (no recursion, one numpy call per step instead of one per node). A node of m primitives
    sorts them by the centre along its longest axis and gives the first m // 2 to the first child, which follows it
    directly (the second child comes 2 * (m // 2) nodes on)."""
    if not items:
        return []
    ns = np.array([len(b) for b, _ in items], dtype=np.int64)
    arrs = [np.asarray(b, dtype=np.float64) for b, _ in items]
    doms = [np.asarray(d, dtype=np.float64) for _, d in items]
    if ((ns == 0) | (ns > 128)).any() or any(a.shape[1:] != (2, 3) for a in arrs) or any(d.shape != (2, 3) for d in doms)             or not all(np.isfinite(a).all() for a in arrs) or not all(np.isfinite(d).all() for d in doms):
        # what the definition does with an empty / over-long / non-finite section (its ValueError), not a guess of ours
        return [_section_tree_ref(a, d) for a, d in zip(arrs, doms)]
    boxes = np.concatenate(arrs)
    first = np.cumsum(ns) - ns                       # each tree's first box (and first primitive in `order`)
    rows = 2 * ns - 1
    row0 = np.cumsum(rows) - rows                    # each tree's first row in `out`
    out = np.zeros((int(rows.sum()), 4), dtype=np.uint8)
    centres = (boxes[:, 0] + boxes[:, 1]) * 0.5
    blo, bhi = boxes[:, 0], boxes[:, 1]
    local = np.repeat(first, ns)                     # box -> its tree's first box: id << 1 is the local id
    order = np.arange(len(boxes))                    # the primitives of the level's nodes, node after node
    start = first.copy()                             # each node's first primitive in `order`
    size = ns.copy()
    at = row0.copy()                                 # each node's row in `out`
    parent = np.stack(doms)
    while True:
        lo = np.minimum.reduceat(blo[order], start, axis=0)
        hi = np.maximum.reduceat(bhi[order], start, axis=0)
        xyz = _encode_boxes(parent, lo - 1e-3, hi + 1e-3)
        out[at, :3] = xyz
        leaf = size == 1
        inner = ~leaf
        if leaf.any():
            ids = order[start[leaf]]
            out[at[leaf], 3] = (ids - local[ids]) << 1
        if not inner.any():
            break
        half = size // 2
        out[at[inner], 3] = (half[inner] << 1) | 1
        node_of = np.repeat(np.arange(len(start)), size)
        key = centres[order, np.argmax(hi - lo, axis=1)[node_of]]
        order = order[np.lexsort((key, node_of))]    # stable: ties keep the order the primitives came in
        order = order[inner[node_of]]                # the leaves are done
        me = _decode_boxes(parent, xyz)
        h, m, a = half[inner], size[inner], at[inner]
        base = np.cumsum(m) - m                      # the inner nodes' first primitives in the new `order`
        k = len(m)
        start, size, at = np.empty(2 * k, np.int64), np.empty(2 * k, np.int64), np.empty(2 * k, np.int64)
        start[0::2], start[1::2] = base, base + h
        size[0::2], size[1::2] = h, m - h
        at[0::2], at[1::2] = a + 1, a + 2 * h
        parent = np.repeat(me[inner], 2, axis=0)
    raw = out.tobytes()
    return [raw[4 * int(r0):4 * int(r0 + r)] for r0, r in zip(row0, rows)]


def section_trees(items: list[tuple[np.ndarray, np.ndarray]]) -> list[bytes]:
    """_section_tree of every (boxes, domain) of `items`: natively one by one when the DLL is there, else all together
    (_section_trees_py)."""
    import edf6native
    if edf6native.lib() is not None:
        return [_section_tree(b, d) for b, d in items]
    return _section_trees_py(items)


def _section_tree_ref(boxes: np.ndarray, domain: np.ndarray) -> bytes:
    """The recursive definition of _section_tree_py (kept for tests/test_native_helpers.py; 15k sections of a big map take
    half a minute this way)."""
    out = bytearray()
    centres = (boxes[:, 0] + boxes[:, 1]) * 0.5

    def rec(ids: np.ndarray, parent: np.ndarray) -> None:
        box = np.array([boxes[ids, 0].min(0), boxes[ids, 1].max(0)])
        xyz = hkcms.encode_box(parent, box)
        me = hkcms.decode_box(parent, xyz)
        at = len(out)
        out.extend(xyz + b'\0')
        if len(ids) == 1:
            out[at + 3] = int(ids[0]) << 1
            return
        axis = int(np.argmax(box[1] - box[0]))
        order = ids[np.argsort(centres[ids, axis], kind='stable')]
        half = len(order) // 2
        rec(order[:half], me)
        first = len(order[:half])
        out[at + 3] = (first << 1) | 1               # the second child is 2 * first nodes on
        rec(order[half:], me)
    rec(np.arange(len(boxes)), domain)
    return bytes(out)


def simd_tree(boxes: np.ndarray, data: list[int]) -> bytes:
    """simd_tree_py's bytes, natively when native/aabb_tree.cpp's DLL is there (pylib/edf6native.py)."""
    import edf6native
    lib = edf6native.lib()
    if lib is not None and len(boxes) and len(data) == len(boxes) and all(0 <= v <= 0xFFFFFFFF for v in data):
        import ctypes
        b = np.ascontiguousarray(boxes, dtype=np.float64)
        if b.shape[1:] == (2, 3):
            d = np.ascontiguousarray(data, dtype=np.uint32)
            out = ctypes.create_string_buffer(128 * lib.edf6_simd_tree_nodes(len(b)))
            if lib.edf6_simd_tree(b.ctypes.data, len(b), d.ctypes.data, out):
                return out.raw
    return simd_tree_py(boxes, data)


def simd_tree_py(boxes: np.ndarray, data: list[int]) -> bytes:
    """An hkcdSimdTree's nodes (128 bytes each) over `boxes` (n, 2, 3): node 0 an empty sentinel, node 1 the root (always
    an inner node), leaf nodes of four boxes (the last may hold fewer) whose lane data is `data[i]`, inner nodes of
    four child nodes (lane data = their node index); empty lanes +-huge (leaf data -1, inner data 0), lanes rounded
    outward to float32. The leaves follow a median split order (the stock builder's trees pack leaves the same way:
    48 primitives = 12 leaf nodes), the levels above group four neighbours. A -0.0 is written as 0.0: which of two equal
    zeros a min / max keeps is not defined (numpy's reductions and std::min differ), so no lane may depend on it."""
    boxes = np.asarray(boxes, dtype=np.float64) + 0.0    # -0.0 + 0.0 = 0.0
    n = len(boxes)
    centres = boxes[:, 0] + boxes[:, 1]
    order: list[int] = []

    def kd(ids: np.ndarray) -> None:
        if len(ids) <= 4:
            order.extend(int(i) for i in ids)
            return
        ext = boxes[ids, 1].max(0) - boxes[ids, 0].min(0)
        o = ids[np.argsort(centres[ids, int(np.argmax(ext))], kind='stable')]
        cut = 4 * ((len(o) + 7) // 8)                # a multiple of 4: the left part fills whole leaf nodes
        kd(o[:cut])
        kd(o[cut:])
    kd(np.arange(n))
    # level 0: leaf nodes; each node = (lo (4, 3), hi (4, 3), data (4), is_leaf, children)
    level = []
    for k in range(0, n, 4):
        ids = order[k:k + 4]
        lo, hi = np.full((4, 3), EMPTY_LO), np.full((4, 3), EMPTY_HI)
        d = [0xFFFFFFFF] * 4
        for lane, i in enumerate(ids):
            lo[lane], hi[lane] = boxes[i, 0], boxes[i, 1]
            d[lane] = data[i]
        level.append({'lo': lo, 'hi': hi, 'data': d, 'leaf': 1, 'kids': []})
    while len(level) > 1 or level[0]['leaf']:
        nxt = []
        for k in range(0, len(level), 4):
            kids = level[k:k + 4]
            lo, hi = np.full((4, 3), EMPTY_LO), np.full((4, 3), EMPTY_HI)
            for lane, c in enumerate(kids):
                used = c['lo'][:, 0] <= c['hi'][:, 0]
                lo[lane], hi[lane] = c['lo'][used].min(0), c['hi'][used].max(0)
            nxt.append({'lo': lo, 'hi': hi, 'data': [0] * 4, 'leaf': 0, 'kids': kids})
        level = nxt
    flat = []                                        # breadth first from the root: node numbers 1, 2, 3 ...
    queue = [level[0]]
    while queue:
        node = queue.pop(0)
        node['id'] = len(flat) + 1
        flat.append(node)
        queue += node['kids']
    for node in flat:
        for lane, c in enumerate(node['kids']):
            node['data'][lane] = c['id']
    out = bytearray()
    sentinel = {'lo': np.full((4, 3), EMPTY_LO), 'hi': np.full((4, 3), EMPTY_HI), 'data': [0] * 4, 'leaf': 0}
    for node in [sentinel] + flat:
        lo, hi = node['lo'], node['hi']
        used = lo[:, 0] <= hi[:, 0]
        lo32, hi32 = lo.astype(np.float32), hi.astype(np.float32)
        lo32 = np.where(used[:, None] & (lo32 > lo), np.nextafter(lo32, np.float32(-np.inf)), lo32)
        hi32 = np.where(used[:, None] & (hi32 < hi), np.nextafter(hi32, np.float32(np.inf)), hi32)
        f = np.stack([lo32[:, 0], hi32[:, 0], lo32[:, 1], hi32[:, 1], lo32[:, 2], hi32[:, 2]]).astype('<f4')
        out += f.tobytes() + struct.pack('<4I', *node['data']) + bytes([node['leaf']]) + bytes(15)
    return bytes(out)


# ------------------------------------------------------------------------------------------------ items

CMS = 'hknpCompressedMeshShape'
CMS_DATA = 'hknpCompressedMeshShapeData'
TREE = 'hknpCompressedMeshShapeTree'
SECTION = 'hkcdStaticMeshTree::Section'


class Builder:
    """Adds the stock layout's blocks for meshes, compounds and bodies to a donor tagfile (its own types)."""

    def __init__(self, tf: Tagfile) -> None:
        self.tf = tf

    # ---- strings and properties

    def string_object(self, text: str) -> Block:
        so = self.tf.new('hkStringObject')
        so.value['string'].set_target(self.tf.string(text))
        return so

    def prop(self, string_obj: Block) -> Block:
        p = self.tf.new('hknpShapeProperties::Property')
        p[0]['object'].set_target(string_obj)
        p[0]['key'].set_int(0xF201)
        return p

    # ---- a mesh

    def mesh(self, m: Mesh, string_obj: Block, tree: bytes | None = None) -> Block:
        """The blocks of one compressed mesh; its hknpCompressedMeshShape. `tree`: its section tree when already built
        (section_trees of all the meshes of a compound)."""
        tf = self.tf
        nm = len(m.prims)
        keys = m.max_key + 1
        bpk = keys.bit_length()
        sec_nodes = tf.new('hkcdCompressedAabbCodecs::Aabb4BytesCodec', 2 * nm - 1,
                           tree if tree is not None else _section_tree(m.boxes, m.domain))
        nodes = tf.new('hkcdCompressedAabbCodecs::Aabb5BytesCodec', 1, hkcms.encode_box(m.domain, m.domain) + b'\0\0')
        runs = _runs(m.values)
        sections = tf.new(SECTION)
        sec = sections[0]
        sec['nodes'].set_target(sec_nodes)
        sec['domain']['min'].set_vec((*m.domain[0], 1.0))
        sec['domain']['max'].set_vec((*m.domain[1], 1.0))
        struct.pack_into('<6I', sections.data, sec['codecParms'].offset, *([0x7F7FFFEE] * 3 + [0xFF800000] * 3))
        sec['numPackedVertices'].set_int(0)
        sec['numPrimitives'].set_int(nm)
        sec['numDataRuns'].set_int(len(runs))
        data = tf.new(CMS_DATA)
        d = data.value
        tree = d['meshTree']
        tree['nodes'].set_target(nodes)
        tree['domain']['min'].set_vec((*m.domain[0], 1.0))
        tree['domain']['max'].set_vec((*m.domain[1], 1.0))
        tree['numPrimitiveKeys'].set_int(m.num_triangles)
        tree['bitsPerKey'].set_int(bpk)
        tree['maxKeyValue'].set_int(m.max_key)
        tree['primitiveStoresIsFlatConvex'].set_int(255)
        tree['sections'].set_target(sections)
        tree['primitives'].set_target(tf.new('hkcdStaticMeshTree::Primitive', nm, m.prims.tobytes()))
        tree['sharedVerticesIndex'].set_target(tf.new('hkUint16', len(m.sv),
                                                      np.arange(len(m.sv), dtype='<u2').tobytes()))
        tree['sharedVertices'].set_target(tf.new('unsigned long long', len(m.sv), m.sv.astype('<u8').tobytes()))
        tree['primitiveDataRuns'].set_target(tf.new('hkcdDefaultStaticMeshTree::PrimitiveDataRun', len(runs),
                                                    b''.join(runs)))
        simd_bytes = simd_tree(m.boxes, [p << 1 for p in range(nm)])
        d['simdTree']['nodes'].set_target(tf.new('hkcdSimdTree::Node', len(simd_bytes) // 128, simd_bytes))
        d['simdTree']['isCompact'].set_int(1)
        d['hasSimdTree'].set_int(1)
        shape = tf.new(CMS)
        v = shape.value
        shape.data[0], shape.data[1] = 8, 3                  # type, dispatchType
        v['flags'].set_int(4)
        v['numShapeKeyBits'].set_int(bpk)
        v['properties']['properties'].set_target(self.prop(string_obj))
        v['shapeTagCodecInfo'].set_int(0xFFFFFFFF)
        v['data'].set_target(data)
        v['triangleIsInterior']['words'].set_target(tf.new('hkUint32', (keys + 31) // 32))   # no triangle interior
        v['triangleIsInterior']['numBits'].set_int(keys)
        v['numTriangles'].set_int(m.num_triangles)
        return shape

    # ---- a compound

    def compound(self, shapes: list[Block], domains: list[np.ndarray], bits: list[int], string_obj: Block,
                 translations: list[tuple[float, float, float]] | None = None) -> Block:
        """A compound of `shapes`, each instance unrotated and unscaled at its `translations` entry (none: the origin);
        `domains` the instances' boxes in the compound's space, `bits` their shapes' numShapeKeyBits."""
        tf = self.tf
        n = len(shapes)
        inst = tf.new('hkFreeListArrayElement<hknpShapeInstance>', n)
        for k, (e, sh) in enumerate(zip(inst, shapes)):
            e['rotation'].set_vec((0.0, 0.0, 0.0, 1.0))
            if translations is not None:
                e['translation'].set_vec(translations[k])
            e['leafIndex'].set_int(0xFFFF)
            # EDF.dll 0xDCBF89: the contact collector only applies an unrotated instance's
            # translation when bit 1 is set. Its AABB query uses the vector regardless.
            translated = translations is not None and any(translations[k])
            e['flags'].set_int(0x42 if translated else 0x40)
            e['scale'].set_vec((1.0, 1.0, 1.0))
            e['shapeTag'].set_int(0xFFFF)
            e['destructionTag'].set_int(0xFFFF)
            e['shape'].set_target(sh)
        doms = np.array(domains)
        simd_bytes = simd_tree(doms, list(range(n)))
        lo, hi = doms[:, 0].min(0), doms[:, 1].max(0)
        c = tf.new('hknpCompoundShape')
        v = c.value
        c.data[0], c.data[1] = 0x0B, 3
        v['flags'].set_int(4)
        v['numShapeKeyBits'].set_int(n.bit_length())
        v['properties']['properties'].set_target(self.prop(string_obj))
        v['shapeTagCodecInfo'].set_int(0xFFFFFFFF)
        v['instances']['elements'].set_target(inst)
        v['instances']['firstFree'].set_int(-1)
        v['instances']['numAllocated'].set_int(n)
        v['aabb']['min'].set_vec((*lo, 0.0))
        v['aabb']['max'].set_vec((*hi, 0.0))
        v['boundingRadius'].set_f32(float(np.float32(detmath.norm(hi - lo) * 0.5)))
        v['estimatedNumShapeKeys'].set_int(sum(1 << b for b in bits))
        bvd = v['boundingVolumeData']
        bvd['simdTree']['nodes'].set_target(tf.new('hkcdSimdTree::Node', len(simd_bytes) // 128, simd_bytes))
        bvd['simdTree']['isCompact'].set_int(1)
        bvd['type'].set_int(2)
        return c


def _runs(values: np.ndarray) -> list[bytes]:
    """The primitiveDataRuns of a section: (value u16, first primitive, count) for each stretch of equal values."""
    out = []
    k = 0
    while k < len(values):
        j = k
        while j < len(values) and values[j] == values[k] and j - k < 255:
            j += 1
        out.append(struct.pack('<HBB', int(values[k]), k, j - k))
        k = j
    return out


# ------------------------------------------------------------------------------------------------ the donor


@dataclass
class Body:
    """A static collision body: `triangles` (n, 3, 3) in the body's own space (the map places it with the object's
    matrix, like every EDF6 object collision); its name is '<model>.<node>' (the map loader looks it up)."""
    name: str
    triangles: np.ndarray
    ground: bool = False     # the terrain palette (the ground's material) rather than the objects'


@dataclass
class Piece:
    """A debris body of a `_hk.hkt` group (docs/re/building-collapse-re.md §6.5): a convex hull of `points` (body frame)
    rounded by `radius`, the body at `position` (model space, no rotation). Like the stock pieces it is static in the
    file (the CrashModel makes it move), has no palette variant and takes the donor's first `_hk` body as its template
    (its materialId, dragProperties, velocities)."""
    name: str
    points: np.ndarray
    position: tuple[float, float, float]
    radius: float = 0.0


@dataclass
class Donor:
    """What the builder rewrites and copies in a donor tagfile."""
    variants: Block          # the root's NamedVariant array
    system: Block            # the physics system data
    cinfos: Block            # its body cinfo array
    palette_terrain: Block | None
    palette_object: Block | None
    scene_variant: int       # the scene's own NamedVariant entry


def find_donor(tf: Tagfile) -> Donor:
    variants = tf.root.value['namedVariants'].target
    scene_k = next(k for k, e in enumerate(variants) if e['className'].string() == 'hknpPhysicsSceneData')
    system = variants[scene_k]['variant'].target.value['systemDatas'].target[0].target
    cinfos = system.value['bodyCinfos'].target
    name0 = cinfos[0]['name'].string()
    pal_t = pal_o = None
    for e in variants:
        if e['className'].string() != 'hknpMaterialPalette':
            continue
        palette = e['variant'].target
        if e['name'].string() == name0:
            pal_t = palette
        elif palette.value[palette.type.all_members()[0].name].count == 1 and pal_o is None:
            pal_o = palette
    return Donor(variants, system, cinfos, pal_t, pal_o, scene_k)


# ------------------------------------------------------------------------------------------------ geometry


def grid_tiles(heights: np.ndarray, x0: float, z0: float, step: float, tile_cells: int,
               values: np.ndarray | None) -> list[tuple[np.ndarray, np.ndarray, np.ndarray]]:
    """The lattice cut into tiles: (vertices (n, 3), quads (m, 4) indices, per-quad value) of each. Quad (i, j) has the
    corners (i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1) with x = x0 + j * step, z = z0 + i * step: that winding
    faces up (+y), the stock ground's."""
    rows, cols = heights.shape
    out = []
    for i0 in range(0, rows - 1, tile_cells):
        i1 = min(i0 + tile_cells, rows - 1)
        for j0 in range(0, cols - 1, tile_cells):
            j1 = min(j0 + tile_cells, cols - 1)
            ii, jj = np.meshgrid(np.arange(i0, i1 + 1), np.arange(j0, j1 + 1), indexing='ij')
            verts = np.stack([x0 + jj * step, heights[ii, jj], z0 + ii * step], -1).reshape(-1, 3)
            w = j1 - j0 + 1
            qi, qj = np.meshgrid(np.arange(i1 - i0), np.arange(j1 - j0), indexing='ij')
            a = (qi * w + qj).ravel()
            quads = np.stack([a, a + w, a + w + 1, a + 1], 1)
            vals = None if values is None else values[i0:i1, j0:j1].reshape(-1)
            out.append((verts, quads, vals if vals is not None else np.zeros(len(quads), dtype=np.uint8)))
    return out


def pair_triangles(t: np.ndarray, values: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """(primitives (m, 4), their material values) of the triangles `t` (n, 3) (vertex indices) with the same material
    value that share an edge joined as quads: two triangles (a, b, c) and (a, c, d) become the primitive (a, b, c, d), which
    the mesh reads as exactly those two triangles (a triangle left alone repeats c as d). A quad costs one primitive's
    tree nodes instead of two."""
    n = len(t)
    start: dict[tuple[int, int], tuple[int, int]] = {}
    for j in range(n):
        p, q, r = (int(x) for x in t[j])
        start[(p, q)] = (j, r)
        start[(q, r)] = (j, p)
        start[(r, p)] = (j, q)
    used = np.zeros(n, dtype=bool)
    prims: list[tuple[int, int, int, int]] = []
    vals: list[int] = []
    for i in range(n):
        if used[i]:
            continue
        used[i] = True
        a0, b0, c0 = (int(x) for x in t[i])
        done = False
        for a, b, c in ((a0, b0, c0), (b0, c0, a0), (c0, a0, b0)):
            hit = start.get((a, c))                  # a triangle (a, c, d) whose edge a -> c is the shared one
            if hit is not None and not used[hit[0]] and values[hit[0]] == values[i] and hit[1] != b:
                used[hit[0]] = True
                prims.append((a, b, c, hit[1]))
                done = True
                break
        if not done:
            prims.append((a0, b0, c0, c0))
        vals.append(int(values[i]))
    return np.array(prims, dtype=np.int64).reshape(-1, 4), np.array(vals, dtype=np.uint16)


def _collision_quads(parts):
    """A compressed mesh quad is one planar convex contact surface.

    Both tilers propose pairs using adjacency and material. Splitting a
    folded pair back into its original triangles is essential: decoding
    either shape returns the same soup, but Havok can miss a ray against
    the folded quad. Check both diagonals before packing the section.
    """
    out = []
    for verts, prims, vals in parts:
        paired = np.flatnonzero(prims[:, 2] != prims[:, 3])
        if not len(paired):
            out.append((verts, prims, vals))
            continue
        points = verts[prims[paired]]
        edges = np.roll(points, -1, axis=1) - points
        normals = np.cross(edges, np.roll(edges, -1, axis=1))
        lengths = np.linalg.norm(normals, axis=2)
        # Every corner must turn the same way. Bound both angular
        # disagreement and the absolute distance to the opposite plane.
        dots = (normals * normals[:, :1]).sum(axis=2)
        flat = (lengths > 1e-10) & (dots >= .999999 * lengths * lengths[:, :1])
        heights = np.abs((normals * np.roll(edges, 1, axis=1)).sum(axis=2))
        safe = np.all(flat & (heights <= .0005 * lengths), axis=1)
        split = paired[~safe]
        if not len(split):
            out.append((verts, prims, vals))
            continue
        copies = np.ones(len(prims), dtype=np.int64)
        copies[split] = 2
        idx = np.repeat(np.arange(len(prims)), copies)
        expanded = prims[idx]
        first = split + np.arange(len(split))
        expanded[first, 3] = prims[split, 2]
        expanded[first + 1, 1:3] = prims[split, 2:4]
        for start in range(0, len(expanded), MAX_PRIMS):
            rows = slice(start, start + MAX_PRIMS)
            used, local = np.unique(expanded[rows], return_inverse=True)
            out.append((verts[used], local.reshape(-1, 4), vals[idx[rows]]))
    return out


def soup_tiles(tris: np.ndarray, values: np.ndarray | None = None, quads: bool = False
               ) -> list[tuple[np.ndarray, np.ndarray, np.ndarray]]:
    """A triangle soup (n, 3, 3) cut by median splits until each part holds <= MAX_PRIMS primitives and <= MAX_VERTS
    distinct vertices: (vertices, primitives, values) each. `values` (n,): each triangle's material value (default 0),
    carried to its primitive. A triangle is a primitive of its own (c repeated as d); with `quads`, triangles of the same
    value sharing an edge are joined into quads (pair_triangles), so a part holds up to 2 * MAX_PRIMS triangles."""
    vals = np.zeros(len(tris), dtype=np.uint16) if values is None else np.asarray(values, dtype=np.uint16)
    parts = None
    if len(tris) >= 64 and isinstance(tris, np.ndarray):
        import install_tiles
        parts = install_tiles.tiles(tris, vals, quads)
    if parts is None:
        parts = _soup_tiles_py(tris, vals, quads)
    return _collision_quads(parts) if quads else parts


def _soup_tiles_py(tris, vals, quads):
    out = []

    def rec(ids: np.ndarray) -> None:
        if len(ids) > (2 if quads else 1) * MAX_PRIMS:
            split(ids)
            return
        pts = tris[ids].reshape(-1, 3)
        uniq, inv = np.unique(np.round(pts, 6), axis=0, return_inverse=True)
        t = inv.reshape(-1, 3)
        live = (t[:, 0] != t[:, 1]) & (t[:, 1] != t[:, 2]) & (t[:, 2] != t[:, 0])
        if not live.all():
            t, tv = t[live], vals[ids][live]
            if not len(t):
                return
            used_v, inv2 = np.unique(t, return_inverse=True)
            uniq = uniq[used_v]
            t = inv2.reshape(-1, 3)
        else:
            tv = vals[ids]
        if quads:
            prims, pv = pair_triangles(t, tv)
        else:
            prims, pv = np.concatenate([t, t[:, 2:3]], 1), tv
        if len(prims) <= MAX_PRIMS and len(uniq) <= MAX_VERTS or len(ids) == 1:
            out.append((uniq, prims, pv))
            return
        split(ids)

    def split(ids: np.ndarray) -> None:
        c = tris[ids].mean(1)
        axis = int(np.argmax(c.max(0) - c.min(0)))
        o = ids[np.argsort(c[:, axis], kind='stable')]
        h = len(o) // 2
        rec(o[:h])
        rec(o[h:])
    if len(tris):
        rec(np.arange(len(tris)))
    return out


def build_collision(donor: bytes, terrain_name: str, heights: np.ndarray | None, x0: float, z0: float, step: float,
                    bodies: list[Body] | None = None, tile_cells: int = 10,
                    values: np.ndarray | None = None, *, keep_bodies: bool = False,
                    pieces: list[Piece] | None = None) -> bytes:
    """The collision.hkt of a map whose ground is `heights` (rows, cols): vertex (i, j) at (x0 + j * step, h, z0 + i *
    step), a static body named f'{terrain_name}.{terrain_name}' (a compound of tile_cells x tile_cells tiles of one
    quad per cell, up to 127 quads each), plus `bodies` (static, identity transform). `values` (rows - 1, cols - 1)
    uint8 picks each quad's material of the terrain's palette (0..5, default 0). heights None: no lattice body (a map
    whose ground is meshes: its ground bodies are `bodies` with ground=True, on the terrain's palette). The donor's
    libraries and physics system are kept. keep_bodies appends to its bodies and named variants. `pieces`: debris
    bodies (Piece) after the others, each a hknpConvexShape (equal hulls share one) on the donor's first `_hk` body's
    cinfo (a donor without one is refused)."""
    if tile_cells * tile_cells > MAX_PRIMS:
        raise ValueError('a tile holds at most %d quads' % MAX_PRIMS)
    tf = hkfile.read(donor)
    don = find_donor(tf)
    b = Builder(tf)
    made: list[tuple[str, Block]] = []
    entries: list[tuple[str, Block]] = []

    def add_body(name: str, shape: Block, palette_src: Block | None) -> None:
        made.append((name, shape))
        if palette_src is not None:
            entries.append((name, hkfile.clone(palette_src)))

    def shapes_of(parts: list[tuple[np.ndarray, np.ndarray, np.ndarray]], name: str) -> Block:
        so = b.string_object('{"name": "%s",id=%d }' % (name, len(made)))
        items, doms, bits = [], [], []
        made_m = [make_mesh(verts, prims, vals) for verts, prims, vals in parts]
        trees = section_trees([(m.boxes, m.domain) for m in made_m])
        for m, t in zip(made_m, trees):
            items.append(b.mesh(m, so, t))
            doms.append(m.domain)
            bits.append((m.max_key + 1).bit_length())
        if len(items) == 1:
            return items[0]
        return b.compound(items, doms, bits, so)

    if heights is not None:
        tname = f'{terrain_name}.{terrain_name}'
        add_body(tname, shapes_of(grid_tiles(heights, x0, z0, step, tile_cells, values), tname), don.palette_terrain)
    for body in bodies or []:
        parts = soup_tiles(np.asarray(body.triangles, dtype=np.float64).reshape(-1, 3, 3))
        if parts:
            add_body(body.name, shapes_of(parts, body.name), don.palette_terrain if body.ground else don.palette_object)
    hk_template = -1
    if pieces:
        import hkshape
        hk_template = next((j for j in range(don.cinfos.count) if '_hk.' in don.cinfos[j]['name'].string().lower()), -1)
        if hk_template < 0:
            raise ValueError('the donor has no _hk body to take the pieces\' cinfo from')
    old_count = don.cinfos.count if keep_bodies else 0
    cinfos = tf.new(don.cinfos.type, old_count + len(made) + len(pieces or []))
    for k in range(old_count):
        don.cinfos.copy_element(k, cinfos, k)
    for k, (name, shape) in enumerate(made, old_count):
        don.cinfos.copy_element(0, cinfos, k)          # the donor's first body (the ground): the template of ours
        cinfos[k]['shape'].set_target(shape)
        cinfos[k]['name'].set_target(tf.string(name))
        cinfos[k]['materialId'].set_int(0)
        if keep_bodies:
            cinfos[k]['position'].set_vec((0.0, 0.0, 0.0))
            cinfos[k]['orientation'].set_vec((0.0, 0.0, 0.0, 1.0))
    shared: dict[tuple, Block] = {}     # equal hulls, one shape (a grid's inner pieces are the same box)
    for k, pc in enumerate(pieces or [], old_count + len(made)):
        don.cinfos.copy_element(hk_template, cinfos, k)      # (its dragProperties shared, read only)
        pts = np.asarray(pc.points, np.float64)
        sk = (round(float(pc.radius), 6),) + tuple(np.round(pts, 4).ravel().tolist())
        if sk not in shared:
            shared[sk] = hkshape.write_convex(tf, hkshape.convex_data(pts.tolist(), pc.radius))
        cinfos[k]['shape'].set_target(shared[sk])
        cinfos[k]['name'].set_target(tf.string(pc.name))
        cinfos[k]['position'].set_vec((float(pc.position[0]), float(pc.position[1]), float(pc.position[2]), 0.0))
        cinfos[k]['orientation'].set_vec((0.0, 0.0, 0.0, 1.0))
    don.system.value['bodyCinfos'].set_target(cinfos)
    original = range(don.variants.count) if keep_bodies else (don.scene_variant,)
    variants = tf.new(don.variants.type, len(original) + len(entries))
    for k, j in enumerate(original):
        don.variants.copy_element(j, variants, k)
    for k, (name, palette) in enumerate(entries, len(original)):
        variants[k]['name'].set_target(tf.string(name))
        variants[k]['className'].set_target(tf.string('hknpMaterialPalette'))
        variants[k]['variant'].set_target(palette)
    tf.root.value['namedVariants'].set_target(variants)
    return tf.write()


def write_mad(hkt: bytes) -> bytes:
    """The MAD: a MARC (version 5) with the single file collision.hkt."""
    import bigmap
    return bigmap.Marc(5, [('collision.hkt', hkt)]).build()


# ------------------------------------------------------------------------------------------------ checks


def walk(block: Block, path: str = '', out: list | None = None) -> list[tuple[str, str, int, Block]]:
    """(member path, type, count, block) of everything reachable from `block` through named reference members."""
    out = [] if out is None else out
    out.append((path, block.type.full_name, block.count, block))

    def rec(v: hkfile.Value, pre: str) -> None:
        for m in v.type.all_members():
            mv = v[m.name]
            if mv.type.kind in (hkfile.POINTER, hkfile.STRING) or (mv.type.kind == hkfile.ARRAY and not mv.type.is_tuple):
                t = mv.target
                if t is not None:
                    walk(t, path + '/' + pre + m.name, out)
            elif mv.type.kind == hkfile.RECORD and mv.type.all_members():
                rec(mv, pre + m.name + '.')
    rec(block.value, '')
    return out


def _first_instance(compound: Block) -> Block:
    return compound.value['instances']['elements'].target[0]['shape'].target


def selftest(donor: bytes) -> list[str]:
    """Raises AssertionError on failure; the lines say what was checked. `donor` is a stock collision.hkt with a ground
    compound of compressed meshes (IG_HEIGEN601's)."""
    import hktag as H
    log: list[str] = []
    stock = hkfile.read(donor)
    assert stock.write() == donor, 'identity round trip differs'
    log.append(f'identity: {len(stock.items) - 1} items re-emitted byte for byte ({len(donor)} bytes)')
    yy, xx = np.mgrid[0:41, 0:41]
    h = 5 * np.sin(xx / 6.0) + 3 * np.cos(yy / 5.0)
    vals = ((xx[:-1, :-1] // 8) % 6).astype(np.uint8)
    rock = np.array([[[0, 0, 0], [1, 0, 0], [0, 1, 0]], [[1, 0, 0], [1, 1, 0], [0, 1, 0]]], dtype=np.float64)
    ang = np.linspace(0, 2 * np.pi, 91)
    ring = np.array([[[np.cos(a) * 3, k, np.sin(a) * 3], [np.cos(b) * 3, k, np.sin(b) * 3],
                      [np.cos(a) * 3, k + 1, np.sin(a) * 3]] for k in range(5) for a, b in zip(ang[:-1], ang[1:])])
    out = build_collision(donor, 'sk_test01_fld2mgrid', h, -80.0, -80.0, 4.0,
                          [Body('sk_rock.node1', rock), Body('sk_ring.node1', ring)], values=vals)
    tag = H.Tag(out)
    buf = bytearray(out)
    bodies = hkcms.bodies(tag)
    assert list(bodies) == ['sk_test01_fld2mgrid.sk_test01_fld2mgrid', 'sk_rock.node1', 'sk_ring.node1'], bodies
    comp = hkcms.Compound(tag, buf, bodies['sk_test01_fld2mgrid.sk_test01_fld2mgrid'])
    assert hkcms.bound_problems(tag, out, bodies['sk_test01_fld2mgrid.sk_test01_fld2mgrid']) == []
    tris = comp.triangles()
    pts = tris.reshape(-1, 3)
    ix = np.rint((pts[:, 0] + 80) / 4).astype(int)
    iz = np.rint((pts[:, 2] + 80) / 4).astype(int)
    err = max(np.abs(pts[:, 1] - h[iz, ix]).max(), np.abs(pts[:, 0] - (-80 + ix * 4.0)).max(),
              np.abs(pts[:, 2] - (-80 + iz * 4.0)).max())
    a, b, c = tris[:, 0], tris[:, 1], tris[:, 2]
    assert err < 1e-4 and len(tris) == 2 * 40 * 40 and (np.cross(b - a, c - a)[:, 1] > 0).all()
    log.append(f'terrain: 16 tiles / {len(tris)} triangles decode within {err:.1e} m of the lattice, all face up, '
               'bound_problems == []')
    rr = hkcms.Compound(tag, buf, bodies['sk_ring.node1'])
    canon = lambda tr: sorted(tuple(sorted(map(tuple, np.round(x, 3)))) for x in tr)   # noqa: E731
    assert canon(rr.triangles()) == canon(ring)
    assert hkcms.bound_problems(tag, out, bodies['sk_ring.node1']) == []
    assert canon(hkcms.Cms(tag, buf, bodies['sk_rock.node1']).triangles()) == canon(rock)
    log.append(f'objects: {len(ring)}-triangle soup in {len(rr.instances)} meshes and a 2-triangle body '
               '(a single mesh, no compound) decode to their input, bound_problems == []')
    # the field-by-field comparison with the stock ground
    mine = hkfile.Physics.read(out)
    ground = mine.body('sk_test01_fld2mgrid.sk_test01_fld2mgrid').shape
    stock_ground = hkfile.Physics(stock).bodies()[0].shape
    wm = walk(_first_instance(ground))
    ws = walk(_first_instance(stock_ground))
    assert [x[:2] for x in wm] == [x[:2] for x in ws], 'item structure of a tile differs from the stock ground tile'
    consts = ('hknpCompressedMeshShape', 'hknpCompressedMeshShapeData', 'hkcdStaticMeshTree::Section',
              'hkcdCompressedAabbCodecs::Aabb5BytesCodec', 'hknpShapeProperties::Property')
    free = {'hknpCompressedMeshShape': {4, 20, 21, 28, 29, 32, 33, 36, 40, 41},
            'hknpCompressedMeshShapeData': set(range(0, 2)) | set(range(16, 48)) | {48, 52, 56, 64, 65, 68, 69, 72, 73,
                                                                                     80, 81, 84, 85, 96, 97},
            'hkcdStaticMeshTree::Section': {0, 1, 89, 90} | set(range(16, 48)),
            'hkcdCompressedAabbCodecs::Aabb5BytesCodec': set(), 'hknpShapeProperties::Property': {0, 1}}
    for (_, tn, _, x), (_, _, _, y) in zip(wm, ws):
        if tn in consts:
            slots = {e * x.size + off + k for e in range(x.count) for off, _ in x.slots for k in range(4)}
            diff = {k for k in range(len(x.data)) if x.data[k] != y.data[k]} - slots
            assert diff <= free[tn], (tn, sorted(diff - free[tn]))
    log.append(f'structure: a tile mesh has the stock ground tile\'s {len(wm)} items (type, member path); its '
               'shape / data / section / node / property bytes differ from the stock mesh only in data fields')
    cm, cs = ground.data, stock_ground.data
    slots = {off + k for off, _ in ground.slots for k in range(4)}
    var = {4, 36, 37, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 64, 65, 66, 67, 68, 69, 70, 71,
           72, 73, 74, 75, 80, 81, 82, 83, 88, 89}
    assert {k for k in range(128) if cm[k] != cs[k]} - slots <= var
    log.append('compound: the 128 bytes differ from the stock ground compound only where stock compounds differ among '
               'themselves (key bits, counts, aabb, radius, key estimate)')
    return log


def main(argv: list[str]) -> int:
    if len(argv) != 2 or argv[0] != 'selftest':
        print(__doc__)
        return 2
    for line in selftest(open(argv[1], 'rb').read()):
        print(line)
    print('SELFTEST OK')
    return 0


if __name__ == '__main__':
    import sys
    sys.exit(main(sys.argv[1:]))
