"""hknpCompressedMeshShape (the terrain collision in <map>.MAD) decoded and its vertex heights edited in place.
Format notes: docs/notes/map-collision.md. Every rule below was checked against all 995 compressed meshes of
IG_HEIGEN601.MAD (selftest in tools/make_bigmap.py --check).

Compact layouts used (pylib/hktag.py reads them from TBDY; the offsets are looked up, not hard coded):
  hknpCompressedMeshShape   +28 data -> hknpCompressedMeshShapeData
  hknpCompressedMeshShapeData: meshTree (hknpCompressedMeshShapeTree) at 0, simdTree (hkcdSimdTree) after it
  meshTree: nodes (Aabb5BytesCodec), domain (hkAabb), sections, primitives, sharedVerticesIndex, packedVertices,
            sharedVertices, primitiveDataRuns
  Section: nodes (Aabb4BytesCodec), domain, codecParms[6], firstPackedVertexIndex, firstSharedVertexIndex,
           firstPrimitiveIndex, ..., numPackedVertices, numPrimitives

Vertices: a primitive is 4 u8 indices (a triangle when the last two are equal). An index below the section's
numPackedVertices is a packed vertex (u32: x 11 bits, y 11, z 10; pos = parms[0:3] + q * parms[3:6]); above it,
sharedVerticesIndex[firstShared + i - numPacked] picks a shared vertex (u64: x 21 bits, y 21, z 22, quantized over
the meshTree domain: pos = lo + q * (hi - lo) / (2^bits - 1)).

AABB trees (hkcdStaticTree): nodes in depth-first order, the root's box is coded against the tree's domain and each
child's against its parent's decoded box: per axis one byte, high nibble a, low nibble b,
min = parent.min + a^2 / 226 * extent, max = parent.max - b^2 / 226 * extent. Aabb4BytesCodec's 4th byte: even =
leaf of primitive (byte >> 1), odd = inner node, children at i + 1 and i + 2 * (byte >> 1).
hkcdSimdTree (a mesh's primitives, a compound's instances): 4-wide float boxes; node 0 is an empty sentinel, an
inner lane's box is the union of its child node's lanes (data = child node), a leaf lane's box is the object's
(data = primitive key = primitive index << 1 in a one-section mesh / instance index); empty lanes are inverted
(+FLT_MAX / -FLT_MAX).
"""
from __future__ import annotations

import struct
from dataclasses import dataclass
from typing import Callable

import numpy as np

import hkshape
from hktag import Tag

Q21 = (1 << 21) - 1
Q22 = (1 << 22) - 1
FLT_MAX = 3.4028234663852886e38
DEAD_PRIM = (0xDE, 0xAD, 0xDE, 0xAD)   # an empty primitive slot (stock NW_HAIKYO602 / NW_DANTI01 / NW_SUIDEN): no triangle


def _aabb(b: bytes | bytearray, at: int) -> np.ndarray:
    v = struct.unpack_from('<8f', b, at)
    return np.array([v[0:3], v[4:7]], dtype=np.float64)


def _f32_out(box: np.ndarray) -> np.ndarray:
    """`box` rounded outward to float32 (what the game reads must still contain it)."""
    lo = np.asarray(box[0], dtype=np.float32)
    hi = np.asarray(box[1], dtype=np.float32)
    lo = np.where(lo > box[0], np.nextafter(lo, np.float32(-np.inf)), lo)
    hi = np.where(hi < box[1], np.nextafter(hi, np.float32(np.inf)), hi)
    return np.array([lo, hi], dtype=np.float64)


def _put_aabb(b: bytearray, at: int, box: np.ndarray) -> None:
    lo, hi = _f32_out(box)
    w_lo = struct.unpack_from('<f', b, at + 12)[0]
    w_hi = struct.unpack_from('<f', b, at + 28)[0]
    struct.pack_into('<8f', b, at, lo[0], lo[1], lo[2], w_lo, hi[0], hi[1], hi[2], w_hi)


# the 4-byte AABB codec: one implementation, pylib/hkshape.py's
decode_box = hkshape.decode_box
encode_box = hkshape.encode_box


@dataclass
class Section:
    at: int              # absolute offset of the Section record
    nodes: int           # item index of its Aabb4BytesCodec array
    domain: np.ndarray
    parms: np.ndarray
    first_packed: int
    first_shared: int
    first_prim: int
    num_packed: int
    num_prims: int
    first_run: int = 0   # its slice of the meshTree's primitiveDataRuns
    num_runs: int = 0


def _tag_layout(tag: Tag) -> tuple:
    """Cache hknpCompressedMeshShape / Section field offsets once per Tag instance."""
    got = getattr(tag, '_cms_layout', None)
    if got is None:
        T = 'hknpCompressedMeshShapeTree'
        S = 'hkcdStaticMeshTree::Section'
        got = (
            tag.offset('hknpCompressedMeshShape', 'data'),
            {m: tag.offset(T, m) for m in ('nodes', 'domain', 'sections', 'primitives', 'sharedVerticesIndex',
                                           'packedVertices', 'sharedVertices', 'primitiveDataRuns')},
            tag.offset('hknpCompressedMeshShapeData', 'simdTree') + tag.offset('hkcdSimdTree', 'nodes'),
            {m: tag.offset(S, m) for m in ('nodes', 'domain', 'codecParms', 'firstPackedVertexIndex',
                                           'firstSharedVertexIndex', 'firstPrimitiveIndex', 'firstDataRunIndex',
                                           'numPackedVertices', 'numPrimitives', 'numDataRuns')},
            tag.size(S),
        )
        tag._cms_layout = got
    return got


class Cms:
    """One hknpCompressedMeshShape inside `buf` (the tagfile bytes, edited in place)."""

    def __init__(self, tag: Tag, buf: bytearray, shape_item: int) -> None:
        self.tag, self.buf = tag, buf
        data_off, off, simd_off, so, ssize = _tag_layout(tag)
        _, shape_at, _ = tag.item(shape_item)
        self.data_item = tag.u32(shape_at + data_off)
        _, self.data_at, _ = tag.item(self.data_item)
        d = self.data_at
        self.tree_nodes = tag.u32(d + off['nodes'])
        self.domain_at = d + off['domain']
        self.domain = _aabb(buf, self.domain_at)
        self.simd_item = tag.u32(d + simd_off)
        self.prims = self._arr(tag.u32(d + off['primitives']), 'u1').reshape(-1, 4)
        self.svi = self._arr(tag.u32(d + off['sharedVerticesIndex']), '<u2')
        self.pv_item = tag.u32(d + off['packedVertices'])
        self.sv_item = tag.u32(d + off['sharedVertices'])
        self.runs_item = tag.u32(d + off['primitiveDataRuns'])
        self.runs = self._arr(self.runs_item, 'u1').reshape(-1, 4)    # PrimitiveDataRun: value (u16), index, count
        self.pv = self._arr(self.pv_item, '<u4')
        self.sv = self._arr(self.sv_item, '<u8')
        sec_item = tag.u32(d + off['sections'])
        self.sections: list[Section] = []
        if sec_item:
            _, sat, n = tag.item(sec_item)
            o_nodes, o_dom, o_parms = so['nodes'], so['domain'], so['codecParms']
            o_fp, o_fs, o_fpr, o_frun = so['firstPackedVertexIndex'], so['firstSharedVertexIndex'], so['firstPrimitiveIndex'], so['firstDataRunIndex']
            o_npk, o_npr, o_nrun = so['numPackedVertices'], so['numPrimitives'], so['numDataRuns']
            for k in range(n):
                at = sat + k * ssize
                self.sections.append(Section(
                    at, tag.u32(at + o_nodes), _aabb(buf, at + o_dom),
                    np.array(struct.unpack_from('<6f', buf, at + o_parms), dtype=np.float64),
                    tag.u32(at + o_fp), tag.u32(at + o_fs) & 0xFFFFFF,
                    tag.u32(at + o_fpr), buf[at + o_npk],
                    buf[at + o_npr], tag.u32(at + o_frun),
                    buf[at + o_nrun]))
        self._sec_domain_off = so['domain']

    @classmethod
    def fast_triangles(cls, tag: Tag, buf: bytes | bytearray, shape_item: int) -> np.ndarray:
        """Zero-copy native triangle decode directly from tagfile bytes; falls back to Cms.triangles()."""
        import edf6native
        lib = edf6native.lib()
        if lib is None:
            return cls(tag, buf, shape_item).triangles()  # type: ignore[arg-type]
        data_off, off, _simd_off, so, ssize = _tag_layout(tag)
        _, shape_at, _ = tag.item(shape_item)
        _, d, _ = tag.item(tag.u32(shape_at + data_off))
        sec_item = tag.u32(d + off['sections'])
        if not sec_item:
            return np.zeros((0, 3, 3), dtype=np.float64)
        _, sat, sec_count = tag.item(sec_item)
        if not sec_count:
            return np.zeros((0, 3, 3), dtype=np.float64)
        raw = getattr(tag, '_raw_u8', None)
        if raw is None or len(raw) != len(buf):
            raw = np.frombuffer(buf, dtype=np.uint8)
            tag._raw_u8 = raw
        base = raw.ctypes.data
        dom = _aabb(buf, d + off['domain'])
        lo = np.ascontiguousarray(dom[0], dtype=np.float64)
        hi = np.ascontiguousarray(dom[1], dtype=np.float64)

        def ptr_and_len(item_idx: int) -> tuple[int, int]:
            if not item_idx:
                return 0, 0
            _, at, cnt = tag.item(item_idx)
            return (base + at) if cnt else 0, cnt

        p_prims, n_prims = ptr_and_len(tag.u32(d + off['primitives']))
        p_svi, n_svi = ptr_and_len(tag.u32(d + off['sharedVerticesIndex']))
        p_pv, n_pv = ptr_and_len(tag.u32(d + off['packedVertices']))
        p_sv, n_sv = ptr_and_len(tag.u32(d + off['sharedVertices']))
        o_npr = so['numPrimitives']
        max_prims = sum(buf[sat + k * ssize + o_npr] for k in range(sec_count))
        if max_prims == 0:
            return np.zeros((0, 3, 3), dtype=np.float64)
        max_tris = 2 * max_prims
        out = np.empty((max_tris, 3, 3), dtype=np.float64)
        got = lib.edf6_hkcms_triangles(
            lo.ctypes.data, hi.ctypes.data,
            base + sat, sec_count, ssize,
            so['codecParms'], so['firstPackedVertexIndex'], so['firstSharedVertexIndex'],
            so['firstPrimitiveIndex'], so['numPackedVertices'], o_npr,
            p_prims, n_prims, p_svi, n_svi, p_pv, n_pv, p_sv, n_sv,
            out.ctypes.data, max_tris,
        )
        if got < 0:
            return cls(tag, buf, shape_item).triangles()  # type: ignore[arg-type]
        return out[:got]

    @staticmethod
    def content(tag: Tag, buf: bytes | bytearray, shape_item: int) -> bytes:
        """Every byte `triangles()` reads of the shape `shape_item`: its domain, its sections (but their `nodes`, an item
        reference, which a rewrite of the file renumbers) and its primitive / vertex arrays, each with its length. Two
        shapes with the same content have the same triangles, wherever they lie in whichever tagfile."""
        _, shape_at, _ = tag.item(shape_item)
        _, d, _ = tag.item(tag.u32(shape_at + tag.offset('hknpCompressedMeshShape', 'data')))
        T = 'hknpCompressedMeshShapeTree'
        parts = [bytes(buf[d + tag.offset(T, 'domain'):d + tag.offset(T, 'domain') + 32])]
        for m, size in (('primitives', 4), ('sharedVerticesIndex', 2), ('packedVertices', 4), ('sharedVertices', 8)):
            idx = tag.u32(d + tag.offset(T, m))
            n, at = (tag.item(idx)[2], tag.item(idx)[1]) if idx else (0, 0)
            parts += [struct.pack('<I', n), bytes(buf[at:at + n * size])]
        sec = tag.u32(d + tag.offset(T, 'sections'))
        if sec:
            S = 'hkcdStaticMeshTree::Section'
            _, at, n = tag.item(sec)
            size, nodes = tag.size(S), tag.offset(S, 'nodes')
            rows = np.frombuffer(bytes(buf[at:at + n * size]), dtype=np.uint8).reshape(n, size).copy()
            rows[:, nodes:nodes + 4] = 0
            parts += [struct.pack('<I', n), rows.tobytes()]
        else:
            parts.append(struct.pack('<I', 0))
        return b''.join(parts)

    def _arr(self, idx: int, dt: str) -> np.ndarray:
        if not idx:
            return np.zeros(0, dtype=dt)
        _, at, n = self.tag.item(idx)
        size = np.dtype(dt).itemsize
        k = 4 if dt == 'u1' else 1
        return np.frombuffer(memoryview(self.buf)[at:at + n * size * k], dtype=dt).copy()

    # ------------------------------------------------------------------ decode

    def shared_positions(self) -> np.ndarray:
        v = self.sv.astype(np.uint64)
        q = np.stack([v & Q21, (v >> np.uint64(21)) & Q21, v >> np.uint64(42)], 1).astype(np.float64)
        lo, hi = self.domain
        return lo + q * (hi - lo) / np.array([Q21, Q21, Q22], dtype=np.float64)

    def packed_positions(self, s: Section) -> np.ndarray:
        v = self.pv[s.first_packed:s.first_packed + s.num_packed].astype(np.int64)
        q = np.stack([v & 0x7FF, (v >> 11) & 0x7FF, v >> 22], 1).astype(np.float64)
        return s.parms[:3] + q * s.parms[3:]

    def section_vertices(self, s: Section) -> list[tuple[str, int]]:
        """('p', packed index) / ('s', shared index) of every vertex the section's primitives use."""
        out = []
        for pr in self.prims[s.first_prim:s.first_prim + s.num_prims]:
            if tuple(int(x) for x in pr) == DEAD_PRIM:
                continue
            for i in {int(x) for x in pr}:
                out.append(('p', s.first_packed + i) if i < s.num_packed
                           else ('s', int(self.svi[s.first_shared + i - s.num_packed])))
        return sorted(set(out))

    def triangles(self) -> np.ndarray:
        """Every triangle (n, 3, 3), section by section, primitive by primitive (a quad's second triangle a, c, d
        after its first a, b, c), empty primitives (DEAD_PRIM) skipped. Vectorised: a big map's ground has a million
        primitives."""
        if not self.sections:
            return np.zeros((0, 3, 3))
        S = self.sections
        npk = np.array([s.num_packed for s in S], dtype=np.int64)
        npr = np.array([s.num_prims for s in S], dtype=np.int64)
        fp = np.array([s.first_packed for s in S], dtype=np.int64)
        fs = np.array([s.first_shared for s in S], dtype=np.int64)
        fpr = np.array([s.first_prim for s in S], dtype=np.int64)
        parms = np.array([s.parms for s in S], dtype=np.float64)
        sec = np.repeat(np.arange(len(S)), npr)                            # each primitive's section
        start = np.repeat(np.cumsum(npr) - npr, npr)
        prim = self.prims[fpr[sec] + np.arange(len(sec)) - start].astype(np.int64)
        live = ~np.all(prim == np.array(DEAD_PRIM), axis=1)
        prim, sec = prim[live], sec[live]
        packed = prim < npk[sec, None]
        pidx = np.where(packed, fp[sec, None] + prim, 0)
        v = self.pv[pidx].astype(np.int64) if len(self.pv) else np.zeros(prim.shape, np.int64)
        q = np.stack([v & 0x7FF, (v >> 11) & 0x7FF, v >> 22], -1).astype(np.float64)
        with np.errstate(invalid='ignore', over='ignore'):     # the parms of a section without packed vertices
            pos_p = parms[sec, None, :3] + q * parms[sec, None, 3:]
        sidx = np.where(packed, 0, fs[sec, None] + prim - npk[sec, None])
        sp = self.shared_positions()
        pos_s = sp[self.svi[sidx].astype(np.int64)] if len(sp) else np.zeros_like(pos_p)
        pos = np.where(packed[..., None], pos_p, pos_s)                    # (n, 4, 3): a, b, c, d
        two = np.stack([pos[:, [0, 1, 2]], pos[:, [0, 2, 3]]], 1)          # (n, 2, 3, 3)
        keep = np.stack([np.ones(len(prim), bool), prim[:, 2] != prim[:, 3]], 1)
        return two[keep].reshape(-1, 3, 3)

    def triangle_values(self) -> np.ndarray:
        """The material value (u16, the primitiveDataRuns' `value`: an index into the body's hknpMaterialPalette) of
        every triangle, in the order of `triangles()` (a quad's two triangles share its primitive's value; a primitive
        no run covers has value 0). Each section's runs are (value, first primitive of the section, count)."""
        if not self.sections:
            return np.zeros(0, dtype=np.uint16)
        S = self.sections
        npr = np.array([s.num_prims for s in S], dtype=np.int64)
        fpr = np.array([s.first_prim for s in S], dtype=np.int64)
        nrun = np.array([s.num_runs for s in S], dtype=np.int64)
        frun = np.array([s.first_run for s in S], dtype=np.int64)
        start = np.cumsum(npr) - npr                                       # each section's first global primitive
        val = np.zeros(int(npr.sum()), dtype=np.uint16)
        if len(self.runs) and nrun.any():
            sec_of = np.repeat(np.arange(len(S)), nrun)
            row = np.repeat(frun, nrun) + np.arange(len(sec_of)) - np.repeat(np.cumsum(nrun) - nrun, nrun)
            row = np.minimum(row, len(self.runs) - 1)
            r = self.runs[row].astype(np.int64)
            first = start[sec_of] + r[:, 2]
            count = np.minimum(r[:, 3], np.maximum(npr[sec_of] - r[:, 2], 0))
            at = np.repeat(first, count) + np.arange(int(count.sum())) - np.repeat(np.cumsum(count) - count, count)
            val[at] = np.repeat(r[:, 0] | (r[:, 1] << 8), count).astype(np.uint16)
        sec = np.repeat(np.arange(len(S)), npr)
        prim = self.prims[fpr[sec] + np.arange(len(sec)) - np.repeat(start, npr)].astype(np.int64)
        live = ~np.all(prim == np.array(DEAD_PRIM), axis=1)
        prim, val = prim[live], val[live]
        return np.repeat(val, 1 + (prim[:, 2] != prim[:, 3]))

    # -------------------------------------------------------------------- edit

    def set_heights(self, fn: Callable[[np.ndarray], np.ndarray]) -> bool:
        """y := fn(positions (n, 3)) for every vertex; returns whether anything changed. Refreshes the mesh's
        domains, its section trees and its simd tree; the caller refreshes the compound holding it."""
        changed = False
        sp = self.shared_positions()
        new_sy = fn(sp) if len(sp) else np.zeros(0)
        packed_new: dict[int, np.ndarray] = {}
        for k, s in enumerate(self.sections):
            pp = self.packed_positions(s)
            if len(pp):
                packed_new[k] = fn(pp)
        if len(sp) and np.abs(new_sy - sp[:, 1]).max() > 1e-4:
            changed = True
        if any(np.abs(packed_new[k] - self.packed_positions(self.sections[k])[:, 1]).max() > 1e-4 for k in packed_new):
            changed = True
        if not changed:
            return False
        all_y = np.concatenate([new_sy] + list(packed_new.values()))
        if len(sp):
            self._requantize_shared(new_sy, float(all_y.min()), float(all_y.max()))
        for k, ny in packed_new.items():
            self._requantize_packed(self.sections[k], ny)
        self._refresh_bounds()
        return True

    def _requantize_shared(self, ny: np.ndarray, ylo: float, yhi: float) -> None:
        """Shared vertices re-quantized over a domain whose y is [ylo, yhi]: the range of *every* new vertex of
        the mesh, shared and packed, so the domain never has to grow afterwards (that would move them all)."""
        lo, hi = self.domain.copy()
        lo[1], hi[1] = ylo, yhi + 1e-3
        lo, hi = _f32_out(np.array([lo, hi]))
        ylo, yhi = lo[1], hi[1]
        v = self.sv.astype(np.uint64)
        qy = np.rint((ny - ylo) / (yhi - ylo) * Q21).astype(np.uint64)
        v = (v & ~(np.uint64(Q21) << np.uint64(21))) | (qy << np.uint64(21))
        self.sv = v.astype('<u8')
        _, at, n = self.tag.item(self.sv_item)
        self.buf[at:at + 8 * n] = self.sv.tobytes()
        self.domain = np.array([lo, hi])
        _put_aabb(self.buf, self.domain_at, self.domain)

    def _requantize_packed(self, s: Section, ny: np.ndarray) -> None:
        ylo, yhi = float(ny.min()), float(ny.max())
        scale = max((yhi - ylo) / 0x7FF, 1e-7)
        parms = s.parms.copy()
        parms[1], parms[4] = ylo, scale
        v = self.pv[s.first_packed:s.first_packed + s.num_packed].astype(np.int64)
        qy = np.clip(np.rint((ny - ylo) / scale), 0, 0x7FF).astype(np.int64)
        v = (v & ~(0x7FF << 11)) | (qy << 11)
        self.pv[s.first_packed:s.first_packed + s.num_packed] = v.astype('<u4')
        _, at, _ = self.tag.item(self.pv_item)
        o = at + 4 * s.first_packed
        self.buf[o:o + 4 * s.num_packed] = self.pv[s.first_packed:s.first_packed + s.num_packed].tobytes()
        s.parms = parms.astype(np.float32).astype(np.float64)
        struct.pack_into('<6f', self.buf, s.at + self.tag.offset('hkcdStaticMeshTree::Section', 'codecParms'),
                         *parms)

    def _prim_box(self, s: Section, sp: np.ndarray, pp: np.ndarray, p: int) -> np.ndarray:
        idx = {int(x) for x in self.prims[s.first_prim + p]}
        pts = np.array([pp[i] if i < s.num_packed else sp[self.svi[s.first_shared + i - s.num_packed]] for i in idx])
        return np.array([pts.min(0), pts.max(0)])

    def _refresh_bounds(self) -> None:
        sp = self.shared_positions()
        boxes = []
        prim_boxes: list[np.ndarray] = []
        for s in self.sections:
            pp = self.packed_positions(s)
            pb = [self._prim_box(s, sp, pp, p) for p in range(s.num_prims)]
            prim_boxes += pb
            box = np.array([np.min([b[0] for b in pb], 0), np.max([b[1] for b in pb], 0)])
            # x / z of the section domain stay (the packed codec and the stock data use them); y covers the new ones
            dom = s.domain.copy()
            dom[0][1], dom[1][1] = box[0][1], box[1][1]
            dom[0] = np.minimum(dom[0], box[0])
            dom[1] = np.maximum(dom[1], box[1])
            s.domain = dom
            _put_aabb(self.buf, s.at + self._sec_domain_off, dom)
            self._encode_section_tree(s, pb)
            boxes.append(dom)
        grown = np.array([np.minimum(self.domain[0], np.min([b[0] for b in boxes], 0)),
                          np.maximum(self.domain[1], np.max([b[1] for b in boxes], 0))])
        if self.sv.size and not np.array_equal(grown, self.domain):
            # the shared vertices are quantized over the domain: growing it now would move every one of them
            raise ValueError('a section outgrew the mesh domain its shared vertices were quantized over')
        self.domain = grown
        _put_aabb(self.buf, self.domain_at, self.domain)
        self._encode_mesh_tree()
        refresh_simd(self.tag, self.buf, self.simd_item, lambda key: prim_boxes[key >> 1])

    def _encode_section_tree(self, s: Section, prim_boxes: list[np.ndarray]) -> None:
        _, at, n = self.tag.item(s.nodes)

        def subtree(i: int) -> np.ndarray:
            d = self.buf[at + 4 * i + 3]
            if d & 1:
                a, b = subtree(i + 1), subtree(i + 2 * (d >> 1))
                return np.array([np.minimum(a[0], b[0]), np.maximum(a[1], b[1])])
            return prim_boxes[d >> 1]

        def code(i: int, parent: np.ndarray) -> None:
            box = subtree(i)
            xyz = encode_box(parent, box)
            self.buf[at + 4 * i:at + 4 * i + 3] = xyz
            dec = decode_box(parent, xyz)
            d = self.buf[at + 4 * i + 3]
            if d & 1:
                code(i + 1, dec)
                code(i + 2 * (d >> 1), dec)
        if n:
            code(0, s.domain)

    def _encode_mesh_tree(self) -> None:
        if not self.tree_nodes:
            return
        _, at, n = self.tag.item(self.tree_nodes)
        if n != 1 or len(self.sections) != 1:
            raise NotImplementedError('mesh tree with %d nodes / %d sections' % (n, len(self.sections)))
        self.buf[at:at + 3] = encode_box(self.domain, self.sections[0].domain)


def refresh_simd(tag: Tag, buf: bytearray, simd_item: int,
                 leaf_box: Callable[[int], np.ndarray]) -> np.ndarray | None:
    """Leaf lanes := their object's box, inner lanes := union of their child; returns the root union."""
    if not simd_item:
        return None
    _, at, n = tag.item(simd_item)
    N = 'hkcdSimdTree::Node'
    o_data = tag.offset(N, 'data')
    o_leaf = tag.offset(N, 'isLeaf')
    size = tag.size(N)

    def lanes(k: int) -> tuple[np.ndarray, np.ndarray]:
        f = np.frombuffer(bytes(buf[at + size * k:at + size * k + 96]), '<f4').reshape(6, 4).astype(np.float64)
        return np.stack([f[0], f[2], f[4]], 1), np.stack([f[1], f[3], f[5]], 1)

    def write(k: int, lo: np.ndarray, hi: np.ndarray) -> None:
        f = np.stack([lo[:, 0], hi[:, 0], lo[:, 1], hi[:, 1], lo[:, 2], hi[:, 2]]).astype('<f4')
        buf[at + size * k:at + size * k + 96] = f.tobytes()

    def node(k: int) -> np.ndarray:
        lo, hi = lanes(k)
        data = struct.unpack_from('<4I', buf, at + size * k + o_data)
        leaf = buf[at + size * k + o_leaf]
        for l in range(4):
            if lo[l, 0] > hi[l, 0]:
                continue
            box = leaf_box(data[l]) if leaf else node(data[l])
            lo[l], hi[l] = box[0], box[1]
        write(k, lo, hi)
        used = lo[:, 0] <= hi[:, 0]
        return np.array([lo[used].min(0), hi[used].max(0)])
    if n < 2:
        return None
    return node(1)


@dataclass(frozen=True)
class Transform:
    """An hknpShapeInstance's placement of its shape in the compound's space: p = rot @ (scale * v) + translation.

    Compact layout (TBDY, the same 64 bytes as the native record): rotation (hkQuaternion x, y, z, w) +0, translation
    (vec3) +16 (its w slot holds leafIndex +28 and flags +30), scale (vec3) +32 (w: shapeTag +44, destructionTag +46),
    shape +48. The order is EDF.dll's 0xDCBD30 (the compound's child query: it composes the instance into the parent
    context): the instance translation is multiplied by the parent's scale (+0x170) and turned by the parent's rotation
    before it is added (0xDCBFA3 / 0xDCBFD2..), the instance rotation is the quaternion at +0 turned into a matrix
    (0x98F400), and the context's scale becomes parent scale * instance scale (0xDCC013..0xDCC052), applied to the
    child's own vertices: a vertex of the child lands at rot @ (scale * v) + translation in the compound. The flags
    byte: bit 2 (0x04) rotated, bit 1 (0x02) translated; the contact collector skips what its bit does not announce
    (docs/notes/destruct-format.md, the builder sets them), the AABB / ray queries use the vectors regardless: here the
    geometry is the vectors'."""
    rot: np.ndarray            # (3, 3)
    translation: np.ndarray    # (3,)
    scale: np.ndarray          # (3,)
    flags: int

    @property
    def identity(self) -> bool:
        return (np.array_equal(self.rot, np.eye(3)) and not self.translation.any()
                and np.array_equal(self.scale, np.ones(3)))

    def apply(self, pts: np.ndarray) -> np.ndarray:
        """`pts` (..., 3) of the child -> the compound's space."""
        return (np.asarray(pts, np.float64) * self.scale) @ self.rot.T + self.translation


def quat_matrix(q: tuple[float, float, float, float]) -> np.ndarray:
    """The rotation matrix of a unit quaternion (x, y, z, w) (columns = the turned axes; pylib/hkshape.py's)."""
    return np.array(hkshape.quat_matrix(tuple(float(v) for v in q)), dtype=np.float64)


def instance_transform(tag: Tag, buf: bytes | bytearray, at: int) -> Transform:
    """The Transform of the hknpShapeInstance record at `at`."""
    I = 'hknpShapeInstance'  # noqa: E741
    q = struct.unpack_from('<4f', buf, at + tag.offset(I, 'rotation'))
    t = struct.unpack_from('<3f', buf, at + tag.offset(I, 'translation'))
    s = struct.unpack_from('<3f', buf, at + tag.offset(I, 'scale'))
    rot = np.eye(3) if q == (0.0, 0.0, 0.0, 1.0) else quat_matrix(q)
    return Transform(rot, np.array(t, np.float64), np.array(s, np.float64), buf[at + tag.offset(I, 'flags')])


def compound_instances(tag: Tag, buf: bytes | bytearray, shape_item: int) -> list[tuple[int, Transform]]:
    """(shape item, Transform) of every instance slot of the hknpCompoundShape `shape_item`, in slot order (the simd
    tree's leaf data); a free slot has shape item 0."""
    _, at, _ = tag.item(shape_item)
    inst = tag.u32(at + tag.offset('hknpCompoundShape', 'instances'))
    if not inst:
        return []
    _, iat, n = tag.item(inst)
    isz, o_shape = tag.size('hknpShapeInstance'), tag.offset('hknpShapeInstance', 'shape')
    return [(tag.u32(iat + k * isz + o_shape), instance_transform(tag, buf, iat + k * isz)) for k in range(n)]


def _compound_instances(tag: Tag, buf: bytearray, shape_item: int) -> tuple[list[tuple[int, Transform]], str | None]:
    """(each instance's shape item and transform, why it is not a compound of compressed meshes: None = it is)."""
    out = compound_instances(tag, buf, shape_item)
    for k, (sh, _) in enumerate(out):
        if not sh or tag.item(sh)[0] != 'hknpCompressedMeshShape':
            return out, 'compound instance %d is a %s' % (k, tag.item(sh)[0])
    return out, None


def compound_unsupported(tag: Tag, buf: bytearray, shape_item: int) -> str | None:
    """Why the in-place editors (set_heights, the retile / underlay / split passes that work on `Compound.instances`
    in the compound's space) cannot take this hknpCompoundShape: an instance of another shape, or one with a transform
    (its mesh's own space is not the compound's). None if they can. Compound itself reads transformed instances."""
    shapes, why = _compound_instances(tag, buf, shape_item)
    if why is not None:
        return why
    for k, (_, tr) in enumerate(shapes):
        if not tr.identity:
            return 'compound instance %d has a transform' % k
    return None


class Compound:
    """A body's hknpCompoundShape of compressed meshes (the terrain pieces, a big building). Every instance's mesh is
    `instances[k]` in its own space, placed by `transforms[k]`; `triangles()` is in the compound's space. A compound
    with an instance of another shape raises NotImplementedError (shape_triangles reads any). The editors need
    untransformed instances (compound_unsupported); set_heights refuses the others."""

    def __init__(self, tag: Tag, buf: bytearray, shape_item: int) -> None:
        self.tag, self.buf = tag, buf
        C = 'hknpCompoundShape'
        _, self.at, _ = tag.item(shape_item)
        shapes, why = _compound_instances(tag, buf, shape_item)
        if why is not None:
            raise NotImplementedError(why)
        self.instances: list[Cms] = [Cms(tag, buf, sh) for sh, _ in shapes]
        self.transforms: list[Transform] = [tr for _, tr in shapes]
        bvd = self.at + tag.offset(C, 'boundingVolumeData')
        self.simd_item = tag.u32(bvd + tag.offset('hknpCompoundShapeData', 'simdTree')
                                 + tag.offset('hkcdSimdTree', 'nodes'))
        self.aabb_at = self.at + tag.offset(C, 'aabb')

    @property
    def transformed(self) -> bool:
        return not all(tr.identity for tr in self.transforms)

    def set_heights(self, fn: Callable[[np.ndarray], np.ndarray]) -> int:
        if self.transformed:
            raise NotImplementedError('set_heights on a compound with transformed instances')
        n = sum(1 for c in self.instances if c.set_heights(fn))
        if n:
            root = refresh_simd(self.tag, self.buf, self.simd_item, lambda k: self.instances[k].domain)
            box = _aabb(self.buf, self.aabb_at)
            if root is not None:
                box = np.array([np.minimum(box[0], root[0]), np.maximum(box[1], root[1])])
                box[0][1], box[1][1] = root[0][1], root[1][1]
            _put_aabb(self.buf, self.aabb_at, box)
        return n

    def triangles(self) -> np.ndarray:
        """Every instance's triangles placed by its transform (the compound's space), instance by instance."""
        if not self.instances:
            return np.zeros((0, 3, 3))
        return np.concatenate([c.triangles() if tr.identity else tr.apply(c.triangles())
                               for c, tr in zip(self.instances, self.transforms)])

    def triangle_values(self) -> np.ndarray:
        """Each triangle's material value, in the order of `triangles()` (Cms.triangle_values of every instance)."""
        if not self.instances:
            return np.zeros(0, dtype=np.uint16)
        return np.concatenate([c.triangle_values() for c in self.instances])


def convex_triangles(tag: Tag, buf: bytes | bytearray, shape_item: int) -> np.ndarray | None:
    """The hull faces (fanned, (n, 3, 3), the shape's space) of a convex shape (hknpConvexShape and its kin: anything
    with a `hull`), None for a shape without one. The convex radius is not added (the faces are the core hull's)."""
    ty, at, _ = tag.item(shape_item)
    if 'hull' not in tag.members(tag.type_index(ty)):
        return None
    hull = at + tag.offset(ty, 'hull')
    H = 'hknpConvexHull'
    vi, fi, ii = (tag.u32(hull + tag.offset(H, m)) for m in ('vertices', 'faces', 'indices'))
    if not vi or not fi or not ii:
        return np.zeros((0, 3, 3))
    vty, vat, nv = tag.item(vi)
    vsz = tag.size(vty)
    verts = np.array([struct.unpack_from('<3f', buf, vat + k * vsz) for k in range(nv)], np.float64)
    fty, fat, nf = tag.item(fi)
    fsz = tag.size(fty)
    _, iat, ni = tag.item(ii)
    idx = bytes(buf[iat:iat + ni])
    of, on = tag.offset(fty, 'firstIndex'), tag.offset(fty, 'numIndices')
    out = []
    for k in range(nf):
        first = struct.unpack_from('<H', buf, fat + k * fsz + of)[0]
        loop = idx[first:first + buf[fat + k * fsz + on]]
        out += [(verts[loop[0]], verts[loop[j]], verts[loop[j + 1]]) for j in range(1, len(loop) - 1)]
    return np.array(out, np.float64).reshape(-1, 3, 3)


def shape_triangles(tag: Tag, buf: bytearray, shape_item: int,
                    unknown: dict[str, int] | None = None) -> np.ndarray:
    """The triangles (n, 3, 3) of any shape in its own space, picked by its type (never by trying one reader after
    another): a compressed mesh's, a compound's instances placed by their transforms (each instance any shape, read
    the same way), a convex shape's hull faces. A shape of another type counts in `unknown` and has none."""
    ty = tag.item(shape_item)[0]
    if ty == 'hknpCompressedMeshShape':
        return Cms(tag, buf, shape_item).triangles()
    if ty == 'hknpCompoundShape':
        out = [tr.apply(shape_triangles(tag, buf, sh, unknown)) for sh, tr in compound_instances(tag, buf, shape_item)
               if sh]
        out = [t for t in out if len(t)]
        return np.concatenate(out) if out else np.zeros((0, 3, 3))
    tri = convex_triangles(tag, buf, shape_item)
    if tri is None:
        if unknown is not None:
            unknown[ty] = unknown.get(ty, 0) + 1
        return np.zeros((0, 3, 3))
    return tri


def body_poses(tag: Tag) -> dict[str, tuple[np.ndarray, tuple[float, float, float, float]]]:
    """Body name -> (position (3,), orientation quaternion (x, y, z, w)) of its cinfo: where the body's shape space
    sits in the model (the debris pieces of a `_hk.hkt` stand at their piece's centre)."""
    scene = tag.root_variant('hknpPhysicsSceneData')
    out: dict[str, tuple[np.ndarray, tuple[float, float, float, float]]] = {}
    _, sat, ns = tag.item(tag.u32(scene + tag.offset('hknpPhysicsSceneData', 'systemDatas')))
    B = 'hknpPhysicsSystemData::bodyCinfoWithAttachment'
    bsize = tag.size(B)
    o_name, o_pos, o_rot = tag.offset(B, 'name'), tag.offset(B, 'position'), tag.offset(B, 'orientation')
    for k in range(ns):
        _, sys_at, _ = tag.item(tag.u32(sat + 4 * k))
        bi = tag.u32(sys_at + tag.offset('hknpPhysicsSystemData', 'bodyCinfos'))
        if not bi:
            continue
        _, bat, nb = tag.item(bi)
        for j in range(nb):
            at = bat + j * bsize
            out[tag.cstr(tag.u32(at + o_name))] = (np.array(struct.unpack_from('<3f', tag.b, at + o_pos), np.float64),
                                                   struct.unpack_from('<4f', tag.b, at + o_rot))
    return out


def body_triangles(tag: Tag, buf: bytearray, name: str, shape_item: int,
                   poses: dict[str, tuple[np.ndarray, tuple[float, float, float, float]]] | None = None,
                   unknown: dict[str, int] | None = None) -> np.ndarray:
    """The body's triangles in the model's space: shape_triangles turned by the cinfo orientation and moved to its
    position (body_poses; pass it in for many bodies)."""
    tri = shape_triangles(tag, buf, shape_item, unknown)
    pos, rot = (poses if poses is not None else body_poses(tag)).get(name, (np.zeros(3), (0.0, 0.0, 0.0, 1.0)))
    if len(tri) and (pos.any() or tuple(rot) != (0.0, 0.0, 0.0, 1.0)):
        tri = tri @ quat_matrix(rot).T + pos
    return tri


def bodies(tag: Tag) -> dict[str, int]:
    """Body name -> its shape item, for every body of every system in the scene."""
    scene = tag.root_variant('hknpPhysicsSceneData')
    out: dict[str, int] = {}
    _, sat, ns = tag.item(tag.u32(scene + tag.offset('hknpPhysicsSceneData', 'systemDatas')))
    B = 'hknpPhysicsSystemData::bodyCinfoWithAttachment'
    bsize = tag.size(B)
    o_shape, o_name = tag.offset(B, 'shape'), tag.offset(B, 'name')
    for k in range(ns):
        _, sys_at, _ = tag.item(tag.u32(sat + 4 * k))
        bi = tag.u32(sys_at + tag.offset('hknpPhysicsSystemData', 'bodyCinfos'))
        if not bi:
            continue
        _, bat, nb = tag.item(bi)
        for j in range(nb):
            at = bat + j * bsize
            out[tag.cstr(tag.u32(at + o_name))] = tag.u32(at + o_shape)
    return out


def bound_problems(tag: Tag, buf: bytes | bytearray, compound_item: int) -> list[str]:
    """Every box of a compound of compressed meshes that does not contain what it should (empty = sound): the
    compound's aabb and simd tree, each mesh's domain, section domains, section trees and simd tree."""
    out: list[str] = []
    comp = Compound(tag, bytearray(buf), compound_item)
    N = 'hkcdSimdTree::Node'
    size, o_data, o_leaf = tag.size(N), tag.offset(N, 'data'), tag.offset(N, 'isLeaf')
    cbox = _aabb(buf, comp.aabb_at)

    def inside(p: np.ndarray, box: np.ndarray) -> bool:
        p = np.asarray(p, dtype=np.float32).astype(np.float64)
        return bool((p >= box[0]).all() and (p <= box[1]).all())

    def simd(item_idx: int, leaf_pts: Callable[[int], np.ndarray], what: str) -> None:
        _, at, n = tag.item(item_idx)
        for k in range(1, n):
            o = at + size * k
            f = np.frombuffer(bytes(buf[o:o + 96]), '<f4').reshape(6, 4).astype(np.float64)
            lo, hi = np.stack([f[0], f[2], f[4]], 1), np.stack([f[1], f[3], f[5]], 1)
            if not buf[o + o_leaf]:
                continue
            data = struct.unpack_from('<4I', buf, o + o_data)
            for l in range(4):
                if lo[l, 0] <= hi[l, 0] and not inside(leaf_pts(data[l]), np.array([lo[l], hi[l]])):
                    out.append('%s simd node %d lane %d' % (what, k, l))
    for ci, c in enumerate(comp.instances):
        tris = c.triangles().reshape(-1, 3)
        if not inside(tris, c.domain) or not inside(comp.transforms[ci].apply(tris), cbox):
            out.append('mesh %d outside its domain / the compound aabb' % ci)
        sp = c.shared_positions()
        prim_pts: list[np.ndarray] = []
        for s in c.sections:
            pp = c.packed_positions(s)

            def pts(p: int, s: Section = s, pp: np.ndarray = pp) -> np.ndarray:
                idx = {int(x) for x in c.prims[s.first_prim + p]}
                return np.array([pp[i] if i < s.num_packed else sp[c.svi[s.first_shared + i - s.num_packed]]
                                 for i in idx])
            allp = np.concatenate([pts(p) for p in range(s.num_prims)])
            if not inside(allp, s.domain):
                out.append('mesh %d section outside its domain' % ci)
            _, at, n = tag.item(s.nodes)

            def walk(i: int, parent: np.ndarray) -> None:
                box = decode_box(parent, bytes(buf[at + 4 * i:at + 4 * i + 3]))
                d = buf[at + 4 * i + 3]
                if d & 1:
                    walk(i + 1, box)
                    walk(i + 2 * (d >> 1), box)
                elif not inside(pts(d >> 1), box):
                    out.append('mesh %d section tree node %d' % (ci, i))
            if n:
                walk(0, s.domain)
            prim_pts += [pts(p) for p in range(s.num_prims)]
        simd(c.simd_item, lambda key: prim_pts[key >> 1], 'mesh %d' % ci)
    simd(comp.simd_item, lambda k: comp.transforms[k].apply(comp.instances[k].triangles().reshape(-1, 3)), 'compound')
    return out
