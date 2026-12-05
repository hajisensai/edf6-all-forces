"""Build the game building part-contact graph from MAPO placements and their actual MDB surfaces."""
from __future__ import annotations

from functools import lru_cache
import struct

import numpy as np

import bigmap
import mdb


def _pool_string(mo, offset):
    end = min(len(mo.raw), mo.pool_off + 2 * mo.pool_n)
    if offset < mo.pool_off or offset % 2:
        return ''
    for at in range(offset, end - 1, 2):
        if mo.raw[at:at + 2] == b'\0\0':
            try:
                return mo.raw[offset:at].decode('utf-16-le')
            except UnicodeDecodeError:
                return ''
    return ''


def descriptors(mo, index):
    raw = mo.raw
    entry = mo.ent_off + index * bigmap.ENT
    rel, n = struct.unpack_from('<ii', raw, entry + 4)
    at = entry + rel
    if not rel or not 2 <= n <= 4096 or not 0 <= at <= len(raw) - 4 * n:
        return ()
    result = []
    for i in range(n):
        ref = at + 4 * i
        part = ref + struct.unpack_from('<i', raw, ref)[0]
        if not 0 <= part <= len(raw) - 0x3c:
            return ()
        def pointer(offset):
            value = struct.unpack_from('<i', raw, part + offset)[0]
            return part + value if value else None
        pos, rot, name = pointer(12), pointer(8), pointer(0x20)
        filename = _pool_string(mo, name) if name is not None else ''
        if not filename:
            return ()
        if pos is not None and not 0 <= pos <= len(raw) - 12 or rot is not None and not 0 <= rot <= len(raw) - 16:
            return ()
        result.append((filename.lower(),
                       struct.unpack_from('<3f', raw, pos) if pos is not None else (0., 0., 0.),
                       struct.unpack_from('<4f', raw, rot) if rot is not None else (0., 0., 0., 1.)))
    return tuple(result)


def surface_samples(model):
    """Sample faces as well as vertices: a large un-subdivided floor still supports objects in its middle."""
    pos = []
    world = mdb.bind_world(model)
    for obj in model.objects:
        for mesh in obj.meshes:
            e = next((v for v in mesh.elems if v.name.lower() == 'position' and v.channel == 0
                      and v.fmt in (1, 4, 7)), None)
            vertices = mdb.read_elem(mesh, e.name) if e is not None else None
            if not vertices:
                continue
            points = np.asarray(vertices, dtype=np.float64)[:, :3]
            # Skinned positions already occupy model space in the stock bind pose.
            if not mesh.flags[1] and 0 <= obj.bone < len(world):
                bind = np.asarray(world[obj.bone]).reshape(4, 4)
                points = points @ bind[:3, :3] + bind[3, :3]
            index = np.frombuffer(mesh.indices, '<u2')
            if mesh.flags[0]:
                if len(index) < 3:
                    continue
                ix = np.column_stack((index[:-2], index[1:-1], index[2:]))
                ix = ix[(ix != 65535).all(axis=1) & (ix[:,0] != ix[:,1])
                        & (ix[:,1] != ix[:,2]) & (ix[:,0] != ix[:,2])]
            else:
                if len(index) % 3:
                    continue
                ix = index.reshape(-1, 3)
            if not len(ix) or int(ix.max()) >= len(points) or not np.isfinite(points).all():
                continue
            tri = points[ix]
            pos.append(tri)
    if not pos:
        return None
    tri = np.concatenate(pos)
    spacing = max(0.65, np.ptp(tri.reshape(-1, 3), axis=0).max() / 48)
    edges = np.linalg.norm(tri - np.roll(tri, 1, axis=1), axis=2).max(axis=1)
    steps = np.minimum(64, np.maximum(1, np.ceil(edges / spacing).astype(int)))
    samples = []
    for step in np.unique(steps):
        face = tri[steps == step]
        ij = np.asarray([(i, j) for i in range(step + 1) for j in range(step + 1 - i)]) / step
        # Bound temporary memory even for repeated large faces in complex assets.
        for start in range(0, len(face), 128):
            a, b, c = np.moveaxis(face[start:start + 128], 1, 0)
            pts = a[:, None] + (b-a)[:, None] * ij[None, :, :1] + (c-a)[:, None] * ij[None, :, 1:]
            samples.append(np.unique(np.rint(pts.reshape(-1, 3) * 16).astype(np.int32), axis=0))
    return np.unique(np.concatenate(samples), axis=0).astype(np.float32) / 16


def placed(points, pos, rotation):
    q = np.asarray(rotation, dtype=np.float64)
    norm = np.linalg.norm(q)
    if not np.isfinite(norm) or norm < 1e-5 or not np.isfinite(pos).all():
        raise ValueError('invalid MAPO part transform')
    x, y, z, w = q / norm
    rot = np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
                    [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                    [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]])
    return points @ rot.T + pos


def footprint(hits, width):
    """Convex support polygon around occupied contact cells; preserve the open corners of diagonal contacts."""
    points = sorted({(x+dx, z+dz) for x, _, z in hits for dx in (0, 1) for dz in (0, 1)})
    def chain(seq):
        edge = []
        for p in seq:
            while len(edge) >= 2:
                a, b = edge[-2:]
                if (b[0]-a[0])*(p[1]-a[1]) > (b[1]-a[1])*(p[0]-a[0]):
                    break
                edge.pop()
            edge.append(p)
        return edge[:-1]
    return [(x*width, z*width) for x, z in chain(points) + chain(reversed(points))]


def ground_contacts(cloud, width):
    """Lowest actual surface sample per footprint bin, restricted to the part's bearing level."""
    bottom = cloud.min(axis=0)
    low = cloud[cloud[:,1] <= bottom[1]+0.2]
    # Cap a large foundation at roughly 9 x 9 representative columns. The sample inside each selected
    # bin is a real point of the mesh, so an empty courtyard does not acquire a support at its centre.
    pitch = max(width, float(np.ptp(low[:, (0,2)], axis=0).max()) / 8)
    origin = low[:, (0,2)].min(axis=0)
    col = np.floor((low[:, (0,2)]-origin) / pitch + 1e-6).astype(np.int64)
    mid = origin + (col + .5)*pitch
    offset = ((low[:, (0,2)] - mid)**2).sum(axis=1)
    ids = np.lexsort((low[:,2],low[:,0],offset,low[:,1],col[:,1],col[:,0]))
    first = np.r_[True, np.any(col[ids[1:]] != col[ids[:-1]], axis=1)]
    return low[ids[first]]


def native_modes(mb, mo, available):
    """Eligible intact MAPO parts and their stock grouping, in native ordinal order.

    Keep the on-disk MAPO usable by the unmodified game. At preload a managed placement
    can give each existing HKT its own hknp body and render record. The installed MAD
    identifies which descriptors have real collision. Meshes without a body are visual
    attachments: their geometric contacts are retained without providing support.
    """
    if not available or mb.rec_n != mo.ent_n:
        return {}
    raw = mo.raw
    def indices(base, offset, count):
        start = base + offset
        if not offset or not 0 <= count <= 4096 or not 0 <= start <= len(raw) - 4 * count:
            return ()
        out = []
        for slot in range(start, start + 4 * count, 4):
            rel, = struct.unpack_from('<i', raw, slot)
            if not rel or not 0 <= slot + rel <= len(raw) - 60:
                return ()
            out.append(slot + rel)
        return tuple(out)

    protected = set()
    candidates = []
    for i in range(mb.rec_n):
        ent = mo.ent_off + i * bigmap.ENT
        parts = indices(ent, *struct.unpack_from('<ii', raw, ent + 4))
        extra, = struct.unpack_from('<i', raw, ent + 0x18)
        if extra and 0 <= ent + extra <= len(raw) - 8:
            header = ent + extra
            protected.update(indices(header, *struct.unpack_from('<ii', raw, header)))
        def_index = mb.def_index(i)
        far_only, = struct.unpack_from('<i', mb.raw, mb.rec_off + i * bigmap.REC + 0x44)
        if (len(parts) < 2 or far_only or extra or mb.def_type(def_index) not in (1, 11)
                or not mb.def_name(def_index).lower().endswith('.mosb')):
            protected.update(parts)
            continue
        modes = []
        for part in parts:
            collision, = struct.unpack_from('<i', raw, part + 4)
            mesh, = struct.unpack_from('<i', raw, part + 0x20)
            if (not mesh or collision and not mo.pool_off <= part + collision < len(raw)
                    or not mo.pool_off <= part + mesh < len(raw) or raw[part] > 3):
                break
            # Without an explicit HKT, the native loader looks up the MDB's stem.
            name = _pool_string(mo, part + (collision or mesh))
            if not name:
                break
            shape = name.rsplit('.', 1)[0].lower()
            mode, = struct.unpack_from('<H', raw, part)
            modes.append(mode | (int(shape not in available) << 16))
        if len(modes) == len(parts) and any(mode < 0x10000 for mode in modes):
            candidates.append((i, parts, tuple(modes)))
        else:
            protected.update(parts)
    eligible = candidates
    # Several placements can refer to the same descriptor. A group sharing any
    # pointer with an excluded group must remain completely native as well.
    while True:
        kept = []
        for i, parts, modes in eligible:
            if protected.isdisjoint(parts):
                kept.append((i, parts, modes))
            else:
                protected.update(parts)
        if len(kept) == len(eligible):
            break
        eligible = kept
    return {i: modes for i, _, modes in eligible}


def encode(mb, mo, rab, available):
    """Compact DSTR extension: ordered placement pairs, then unique models and their local contacts."""
    if rab is None:
        return b''
    files = {f.name.lower(): f for f in rab.files}

    @lru_cache(maxsize=256)
    def samples(name):
        f = files.get(name)
        return surface_samples(mdb.mdb_read(f.data)) if f is not None else None

    @lru_cache(maxsize=256)
    def geometry(key):
        name, pos, q = key
        source = samples(name)
        if source is None:
            return None
        pts = placed(source, pos, q)
        return pts, pts.min(axis=0), pts.max(axis=0)

    @lru_cache(maxsize=256)
    def occupancy(key, width):
        pts, lo, hi = geometry(key)
        vox = np.unique(np.floor(pts/width + 1e-5).astype(np.int32), axis=0)
        centre = np.clip((vox.mean(axis=0) + .5) * width, lo, hi)
        return set(map(tuple, vox.tolist())), centre, len(vox)*width**3

    neighbours = ((0,0,0), (0,1,0), (0,-1,0), (1,0,0), (-1,0,0), (0,0,1), (0,0,-1))

    @lru_cache(maxsize=8192)
    def contact(a, b, width):
        left = occupancy(a, width)[0]
        right = occupancy(b, width)[0]
        if len(right) < len(left):
            left, right = right, left
        hits = [(x,y,z) for x,y,z in left if any((x+dx,y+dy,z+dz) in right for dx,dy,dz in neighbours)]
        if not hits:
            return None
        positions = (np.asarray(hits) + .5) * width
        return positions.mean(axis=0), footprint(hits, width)

    def topology(keys, modes):
        data = [geometry(k) for k in keys]
        if any(g is None for g in data):
            return None
        low = np.array([g[1] for g in data])
        high = np.array([g[2] for g in data])
        solid = np.array([mode < 0x10000 for mode in modes])
        bottom = low[solid].min(axis=0)
        # Stock buildings are variants assembled from repeating parts. Use the same
        # origin and power-of-two pitch across variants to reuse their voxel contacts.
        span = float((high[solid].max(axis=0) - bottom).max())
        width = 2.**np.ceil(np.log2(max(1., span / 96.)))
        parts, links, points, anchors = [], [], [], []
        for i, key in enumerate(keys):
            _, centre, mass = occupancy(key, width)
            anchored = solid[i] and (low[i,1] <= bottom[1] + width or low[i,1] <= .15 <= high[i,1])
            parts.append((*low[i], *high[i], *centre, mass if solid[i] else 0., int(anchored)))
            if anchored:
                anchors.extend((i,*p) for p in ground_contacts(data[i][0],width))
            close = np.flatnonzero(np.all(high[:i] + width >= low[i], axis=1)
                                  & np.all(high[i] + width >= low[:i], axis=1))
            for j in close:
                if not solid[i] and not solid[j]:
                    continue
                hit = contact(keys[j], key, width)
                if hit is not None:
                    spot, hull = hit
                    links.append((j, i, *spot, len(points), len(hull)))
                    points.extend(hull)
        return parts, links, points, anchors

    aliases, models, records = {}, [], []
    for i, modes in native_modes(mb, mo, available).items():
        key = descriptors(mo, i)
        if not key:
            continue
        binding = (key, modes)
        if binding not in aliases:
            aliases[binding] = None
            model = topology(key, modes)
            if model is not None:
                aliases[binding] = len(models)
                models.append((model, modes))
        if aliases[binding] is not None:
            at = mb.rec_off + i*bigmap.REC
            records.append((i, aliases[binding], *mb.pos(i), *struct.unpack_from('<3f', mb.raw, at+0x10)))
    if not records:
        return b''
    out = bytearray(struct.pack('<II', len(records), len(models)))
    for pair in records:
        out.extend(struct.pack('<II6f', *pair))
    for (parts, links, points, anchors), modes in models:
        out.extend(struct.pack('<IIII', len(parts), len(links), len(points), len(anchors)))
        for part, mode in zip(parts, modes, strict=True):
            support = 2 if mode >= 0x10000 else part[-1]
            out.extend(struct.pack('<10fI', *part[:-1], support | ((mode & 0xffff) << 8)))
        for link in links:
            out.extend(struct.pack('<II3fII', *link))
        for point in points:
            out.extend(struct.pack('<2f', *point))
        for anchor in anchors:
            out.extend(struct.pack('<I3f', *anchor))
    return bytes(out)
