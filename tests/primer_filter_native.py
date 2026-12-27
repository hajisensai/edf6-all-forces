"""Independent checks of model ancestry, convex overlap and EDF6 group filtering."""
from __future__ import annotations

import ctypes as c
import hashlib
from itertools import combinations
import struct

import hkshape
import ragdoll_fit
import sgo


def ancestors(md, binding, bodies):
    """Nearest distinct proxy above each mapped model bone (EDF+0x6E8280)."""
    by_name = {md.name_of(b.name): b for b in md.bones}
    index = {b.name: b.index for b in bodies}
    links = ragdoll_fit.links(sgo.read(binding)[1], 'animation_from_ragdoll')
    driver = {link.dst: index[link.src] for link in links}
    edges = set()
    for link in links:
        child = index[link.src]
        bone = by_name[link.dst]
        while bone.parent >= 0:
            bone = md.bones[bone.parent]
            parent = driver.get(md.name_of(bone.name))
            if parent is not None and parent != child:
                edges.add((child, parent))
                break
    return edges


def overlap_depths(bodies):
    """Signed distance from zero to A-B, including both convex radii."""
    import numpy as np
    from scipy.spatial import ConvexHull

    def leaves(body):
        for rotation, offset, scale, shape in hkshape.instances(body.shape):
            radius, verts, _ = hkshape.convex_hull(shape)
            if tuple(scale) != (1., 1., 1.):
                raise ValueError('unexpected non-unit collision scale')
            pts = np.array([hkshape.rotate(rotation, v) for v in verts]) + offset
            pts = np.array([hkshape.rotate(body.orientation, v) for v in pts]) + body.position
            yield pts, radius, pts.min(axis=0)-radius, pts.max(axis=0)+radius

    def distance(cloud):
        rank = np.linalg.matrix_rank(cloud - cloud[0], tol=1e-10)
        if rank < 3:
            # Minkowski sums of two segments can be planar. Test the
            # projection onto each possible simplex of their four points.
            if len(cloud) > 4:
                raise ValueError('unexpected degenerate convex hull')
            best = np.linalg.norm(cloud, axis=1).min()
            for size in range(2, rank+2):
                for comb in combinations(cloud, size):
                    sub = np.array(comb)
                    basis = (sub[1:] - sub[0]).T
                    w = np.linalg.lstsq(basis, -sub[0], rcond=1e-12)[0]
                    if min(w) >= -1e-9 and sum(w) <= 1+1e-9:
                        best = min(best, np.linalg.norm(sub[0] + basis @ w))
            return best
        hull = ConvexHull(cloud)
        normals, offsets = hull.equations[:, :3], hull.equations[:, 3]
        if offsets.max() <= 0:
            return offsets.max()
        a, b, c_ = [cloud[k] for k in hull.simplices.T]
        projection = -normals * offsets[:, None]
        signs, best = [], float('inf')
        for start, end in ((a, b), (b, c_), (c_, a)):
            edge = end - start
            t = np.clip(-np.sum(start * edge, axis=1) / np.sum(edge * edge, axis=1), 0, 1)
            best = min(best, np.linalg.norm(start + edge * t[:, None], axis=1).min())
            signs.append(np.sum(np.cross(edge, projection - start) * normals, axis=1))
        interior = (np.min(signs, axis=0) >= -1e-10) | (np.max(signs, axis=0) <= 1e-10)
        return min(best, np.abs(offsets[interior]).min()) if np.any(interior) else best

    shapes = [list(leaves(body)) for body in bodies]
    overlaps = {}
    for i, j in combinations(range(len(shapes)), 2):
        for a, ra, la, ha in shapes[i]:
            for b, rb, lb, hb in shapes[j]:
                if (la > hb).any() or (lb > ha).any():
                    continue
                depth = ra + rb - distance((a[:, None, :] - b[None, :, :]).reshape(-1, 3))
                if depth > 1e-6:
                    overlaps.setdefault((i, j), []).append(float(depth))
    return overlaps


def group_filter(test, dll, system):
    """Call EDF's batch pair filter with the same bodies and independent group layouts."""
    kernel = c.WinDLL('kernel32')
    ptr = c.c_void_p
    kernel.LoadLibraryExW.argtypes = [c.c_wchar_p, ptr, c.c_uint32]
    kernel.LoadLibraryExW.restype = ptr
    kernel.FreeLibrary.argtypes = [ptr]
    image = kernel.LoadLibraryExW(str(dll.resolve()), None, 1)
    test.assertTrue(image)
    try:
        nt = struct.unpack('<I', c.string_at(image + 0x3C, 4))[0]
        test.assertEqual(struct.unpack('<I', c.string_at(image + nt + 8, 4))[0], 0x678CCB46)
        test.assertEqual(struct.unpack('<I', c.string_at(image + nt + 80, 4))[0], 0x22CE000)
        rva = 0xD93250
        test.assertEqual(hashlib.sha256(c.string_at(image + rva, 0xD9331C - rva)).hexdigest(),
                         '65be1d103a386a19cf6676a69aa67aea9f3752cfa2d67b8e323388583e328445')
        native = c.CFUNCTYPE(c.c_uint, ptr, ptr, ptr, c.c_uint)(image + rva)
        world, bodies, table = c.create_string_buffer(64), c.create_string_buffer(72*0xB0), c.create_string_buffer(0xB0)
        struct.pack_into('<Q', world, 0x38, c.addressof(bodies))
        for i in range(32):
            struct.pack_into('<I', table, 0x24+i*4, 0x55555555 if i%2 else 0xAAAAAAAA)
        pairs = set(combinations(range(8), 2))
        external = [(i, j) for i in range(8) for j in range(8, 72)]

        def selected(filters, entries):
            extended = [*filters, *range(32), *(i | (3 << 15) for i in range(32))]
            for index, value in enumerate(extended):
                struct.pack_into('<I', bodies, index*0xB0 + 0x8C, value)
            values = (c.c_uint * (2*len(entries)))(*(v for pair in entries for v in pair))
            size = native(table, world, values, len(entries))
            return set(zip(values[:2*size:2], values[1:2*size:2]))

        source = [b.filter_info for b in system.bodies]
        edges = {(j.body_b, j.body_a) for j in system.joints}
        flat = [0x10006 | ((i+1) << 5) for i in range(8)]
        fixed = flat.copy()
        for parent, child in edges:
            fixed[child] |= (parent+1) << 10
        test.assertEqual(pairs - selected(source, pairs), edges)
        test.assertEqual(selected(flat, pairs), pairs)
        test.assertEqual(pairs - selected(fixed, pairs), edges)
        test.assertEqual(len(selected(fixed, pairs)), 21)
        test.assertEqual(selected(flat, external), selected(fixed, external))
        test.assertEqual(len(selected(fixed, external)), 256)
    finally:
        kernel.FreeLibrary(image)
