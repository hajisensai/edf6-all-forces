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


# Contact kinds (DSTR v10; src/building_structure_data.h ContactKind). A bearing contact carries one part's weight down
# to the other, which begins lower: the supported part's downward-facing surface (a horizontal interface: the bottoms
# of its voxel columns) lies on it, or the supported part hangs under one of its downward-facing surfaces (an
# insulator under a pole's arm). A part enclosed in another without touching it (a hidden dummy inside a house) rides
# on the part around it. Every other contact is a side contact. An attachment hangs a visual part which touches no
# solid part on the nearest solid part not above it.
SIDE, A_CARRIES_B, B_CARRIES_A, ATTACHED = 0, 1, 2, 3
GROUND = 0.25               # m: a part rests on the ground when its actual lowest surface is this close to it
STACKED = 0.125             # m: a surface sample this far into the part below still rests on it (samples are 1/16 m)
_BIAS = 1 << 20             # voxel coordinates packed into one int64, 21 bits each
_UP = 1 << 21               # one voxel up in that packing


def _keys(vox):
    v = vox.astype(np.int64) + _BIAS
    return (v[:, 0] << 42) | (v[:, 1] << 21) | v[:, 2]


def _within(keys, sorted_keys):
    if not len(sorted_keys):
        return np.zeros(len(keys), dtype=bool)
    at = np.minimum(np.searchsorted(sorted_keys, keys), len(sorted_keys) - 1)
    return sorted_keys[at] == keys


def bears(lower, upper_bottoms):
    """How many column bottoms of the upper part (its voxels with none of its own just below) rest on `lower`, which
    fills that voxel, the one below it or the one above it: the interface is a voxel either way, and a part sunk a few
    centimetres into a deck whose surface lies just above a voxel boundary begins one voxel under it. A slab framed
    into a wall that reaches lower rests on it too."""
    return int(np.count_nonzero(_within(upper_bottoms - _UP, lower) | _within(upper_bottoms, lower)
                                | _within(upper_bottoms + _UP, lower)))


def _column_keys(points, width):
    cell = np.floor(points[:, (0, 2)] / width + 1e-5).astype(np.int64) + _BIAS
    return cell[:, 0] << 21 | cell[:, 1]


def _columns(points, width, top):
    """Lowest and highest surface sample of each `width` column of `points`, of those not above `top`."""
    points = points[points[:, 1] <= top]
    if not len(points):
        return np.zeros(0, dtype=np.int64), np.zeros(0), np.zeros(0)
    keys = _column_keys(points, width)
    order = np.argsort(keys, kind='stable')
    keys, y = keys[order], points[order, 1]
    start = np.flatnonzero(np.r_[True, keys[1:] != keys[:-1]])
    return keys[start], np.minimum.reduceat(y, start), np.maximum.reduceat(y, start)


def stacked(lower, upper, width, top):
    """How many shared columns, near the level where two parts both begin (up to `top`), hold the upper part's lowest
    surface on the lower part: on its top surface there (a tank on a roof deck), or on a ledge of a lower part that
    begins further down and reaches higher there (a panel laid between two girders on their bottom flanges). A voxel
    is too coarse for two parts beginning in the same one."""
    lk, llow, lhigh = _columns(lower, width, top)
    uk, ulow, _ = _columns(upper, width, top)
    shared, li, ui = np.intersect1d(lk, uk, assume_unique=True, return_indices=True)
    held = np.abs(ulow[ui] - lhigh[li]) <= STACKED
    points = lower[lower[:, 1] <= top]
    if len(shared) and len(points):
        at = np.minimum(np.searchsorted(shared, _column_keys(points, width)), len(shared) - 1)
        near = (shared[at] == _column_keys(points, width)) & (np.abs(points[:, 1] - ulow[ui][at]) <= STACKED)
        ledge = np.zeros(len(shared), dtype=bool)
        ledge[at[near]] = True
        held |= ledge & (llow[li] < ulow[ui] - STACKED)
    return int(np.count_nonzero(held))


def bearing_kind(a_under_b, b_under_a, low_a, low_b, width):
    """The kind of the contact from part a to part b. Of two parts beginning at least half a voxel apart, the lower
    one carries the other when any column bottom of the other rests on it, or when the other hangs under it (a column
    bottom of the lower one rests on the other); of two beginning at the same level, the one under more shared columns
    of the other (`stacked`)."""
    if abs(low_a - low_b) >= width / 2:
        touching = bool(a_under_b or b_under_a)
        return (A_CARRIES_B if touching else SIDE) if low_a < low_b else (B_CARRIES_A if touching else SIDE)
    if a_under_b != b_under_a:
        return A_CARRIES_B if a_under_b > b_under_a else B_CARRIES_A
    return SIDE


def unsupported(n, solid, anchored, links):
    """Solid parts of an intact building with no chain of bearing contacts down to a grounded part."""
    up = [[] for _ in range(n)]
    for a, b, *_, kind, _area in links:
        if solid[a] and solid[b]:
            if kind == A_CARRIES_B:
                up[a].append(b)
            elif kind == B_CARRIES_A:
                up[b].append(a)
    reached = [bool(x) for x in anchored]
    stack = [i for i in range(n) if reached[i]]
    while stack:
        for j in up[stack.pop()]:
            if not reached[j]:
                reached[j] = True
                stack.append(j)
    return [i for i in range(n) if solid[i] and not reached[i]]


def enclosures(low, high, solid, touched, clouds, width):
    """(part, carrier) for each solid part touching no other part that lies inside another solid part: the innermost
    one whose surface passes both under and over every column of it."""
    out = []
    for i in range(len(solid)):
        if not solid[i] or i in touched:
            continue
        inner, _, _ = _columns(clouds[i], width, high[i,1])
        best = None
        for j in range(len(solid)):
            if j == i or not solid[j] or np.any(low[j] > low[i]) or np.any(high[j] < high[i]):
                continue
            pts = clouds[j]
            keys = _column_keys(pts, width)
            below, above = keys[pts[:,1] <= low[i,1]], keys[pts[:,1] >= high[i,1]]
            if np.all(np.isin(inner, below)) and np.all(np.isin(inner, above)):
                volume = float(np.prod(high[j] - low[j]))
                best = (volume, j) if best is None or volume < best[0] else best
        if best is not None:
            out.append((i, best[1]))
    return out


def attachments(low, high, solid, links, width):
    """(visual, solid) for each visual part without an actual solid contact: the nearest solid part not above it."""
    n = len(solid)
    touching = {a if solid[b] else b for a, b, *_ in links if solid[a] != solid[b]}
    out = []
    for v in range(n):
        if solid[v] or v in touching:
            continue
        best = None
        for s in range(n):
            if not solid[s] or low[s, 1] > low[v, 1] + width:
                continue
            gap = np.maximum(0., np.maximum(low[s] - high[v], low[v] - high[s]))
            score = (float(np.linalg.norm(gap)), float(max(0., low[v, 1] - high[s, 1])), s)
            best = score if best is None or score < best else best
        out.append((v, None if best is None else best[2]))
    return out


def encode(mb, mo, rab, available, rejected=None):
    """Compact DSTR extension: ordered placement pairs, then unique models and their local contacts.

    A model whose intact solid parts do not all bear down onto grounded parts, or with a visual part that no solid part
    can carry, is left out (the building stays native); `rejected` (a list) receives one line for it."""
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
        return set(map(tuple, vox.tolist())), centre, len(vox)*width**3, np.sort(_keys(vox))

    neighbours = ((0,0,0), (0,1,0), (0,-1,0), (1,0,0), (-1,0,0), (0,0,1), (0,0,-1))

    @lru_cache(maxsize=8192)
    def bottoms(key, width):
        keys = occupancy(key, width)[3]
        return keys[~_within(keys - _UP, keys)]

    @lru_cache(maxsize=8192)
    def contact(a, b, width):
        low_a, low_b = geometry(a)[1][1], geometry(b)[1][1]
        left, _, _, keys_a = occupancy(a, width)
        right, _, _, keys_b = occupancy(b, width)
        if len(right) < len(left):
            left, right = right, left
        hits = [(x,y,z) for x,y,z in left if any((x+dx,y+dy,z+dz) in right for dx,dy,dz in neighbours)]
        if not hits:
            return None
        cells = np.asarray(hits)
        if abs(low_a - low_b) < width / 2:
            top = min(low_a, low_b) + 2 * width
            a_under_b = stacked(geometry(a)[0], geometry(b)[0], width, top)
            b_under_a = stacked(geometry(b)[0], geometry(a)[0], width, top)
        else:
            a_under_b, b_under_a = bears(keys_a, bottoms(b, width)), bears(keys_b, bottoms(a, width))
        # A side contact's area: its cells seen across their thinnest extent.
        side = len(np.unique(np.delete(cells, int(np.argmin(np.ptp(cells, axis=0))), axis=1), axis=0)) * width**2
        return (cells + .5).mean(axis=0) * width, footprint(hits, width), a_under_b, b_under_a, float(side)

    def topology(keys, modes):
        data = [geometry(k) for k in keys]
        if any(g is None for g in data):
            return None, ''     # far scenery whose parts the map does not carry, as before v10
        low = np.array([g[1] for g in data])
        high = np.array([g[2] for g in data])
        solid = np.array([mode < 0x10000 for mode in modes])
        bottom = low[solid].min(axis=0)
        # The ground is the placement's own level, or the building's base when that is raised above it.
        ground = max(float(bottom[1]), 0.)
        # Stock buildings are variants assembled from repeating parts. Use the same
        # origin and power-of-two pitch across variants to reuse their voxel contacts.
        span = float((high[solid].max(axis=0) - bottom).max())
        width = 2.**np.ceil(np.log2(max(1., span / 96.)))
        parts, links, points, anchors = [], [], [], []
        grounded = []
        for i, key in enumerate(keys):
            _, centre, mass, _ = occupancy(key, width)
            anchored = bool(solid[i]) and low[i,1] <= ground + GROUND
            grounded.append(anchored)
            parts.append((*low[i], *high[i], *centre, mass if solid[i] else 0., int(anchored)))
            if anchored:
                anchors.extend((i,*p) for p in ground_contacts(data[i][0],width))
            close = np.flatnonzero(np.all(high[:i] + width >= low[i], axis=1)
                                  & np.all(high[i] + width >= low[:i], axis=1))
            for j in close:
                hit = contact(keys[j], key, width)
                if hit is not None:
                    spot, hull, j_under_i, i_under_j, side = hit
                    kind = bearing_kind(j_under_i, i_under_j, low[j,1], low[i,1], width)
                    # A bearing contact's area: the carried part's column bottoms resting on the other, or for a
                    # part hanging under the carrier, the carrier's column bottoms resting on it.
                    on, under = (j_under_i, i_under_j) if kind == A_CARRIES_B else (i_under_j, j_under_i)
                    area = side if kind == SIDE else (on or under) * width**2
                    links.append((j, i, *spot, len(points), len(hull), kind, area))
                    points.extend(hull)
        touched = {x for a, b, *_ in links for x in (a, b)}
        for i, j in enclosures(low, high, solid, touched, [d[0] for d in data], width):
            cells = bottoms(keys[i], width)
            hull = footprint([((k >> 42) - _BIAS, 0, (k & (_UP - 1)) - _BIAS) for k in cells.tolist()], width)
            spot = ((low[i,0]+high[i,0])*.5, low[i,1], (low[i,2]+high[i,2])*.5)
            kind = A_CARRIES_B if j < i else B_CARRIES_A
            links.append((min(i, j), max(i, j), *spot, len(points), len(hull), kind, len(cells) * width**2))
            points.extend(hull)
        for v, s in attachments(low, high, solid, links, width):
            if s is None:
                return None, f'visual part {v} ({keys[v][0]}) has no solid part beside or below it'
            spot = ((low[v,0]+high[v,0])*.5, low[v,1], (low[v,2]+high[v,2])*.5)
            links.append((min(v, s), max(v, s), *spot, 0, 0, ATTACHED, 0.))
        loose = unsupported(len(keys), solid, grounded, links)
        if loose:
            names = ', '.join(f'{i} ({keys[i][0]})' for i in loose[:4]) + (' ...' if len(loose) > 4 else '')
            return None, f'{len(loose)} solid part(s) bear on nothing grounded: {names}'
        return (parts, links, points, anchors), ''

    aliases, models, records = {}, [], []
    for i, modes in native_modes(mb, mo, available).items():
        key = descriptors(mo, i)
        if not key:
            continue
        binding = (key, modes)
        if binding not in aliases:
            aliases[binding] = None
            model, why = topology(key, modes)
            if model is not None:
                aliases[binding] = len(models)
                models.append((model, modes))
            elif why and rejected is not None:
                rejected.append(f'building record {i} ({mb.def_name(mb.def_index(i))}) left native: {why}')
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
            out.extend(struct.pack('<II3fIIIf', *link))
        for point in points:
            out.extend(struct.pack('<2f', *point))
        for anchor in anchors:
            out.extend(struct.pack('<I3f', *anchor))
    return bytes(out)
