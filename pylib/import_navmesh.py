"""EDF6 navigation for imported height lattices. Face winding and opposite-edge keys match hkaiNavMesh."""
from __future__ import annotations

from dataclasses import dataclass
import struct

import numpy as np


@dataclass
class Mesh:
    vertices: np.ndarray
    faces: np.ndarray
    opposite: np.ndarray     # flat edge index in the section, -1 at its boundary
    cluster: np.ndarray
    centres: np.ndarray
    links: np.ndarray       # sorted (cluster, neighbouring cluster)


def closed_shell(tri: np.ndarray) -> bool:
    """Only closed triangle shells define an inside; an authored single plane is just a surface."""
    if len(tri) < 4:
        return False
    _, idx = np.unique(tri.reshape(-1, 3), axis=0, return_inverse=True)
    f = idx.reshape(-1, 3)
    e = np.stack((f, np.roll(f, -1, axis=1)), axis=-1).reshape(-1, 2)
    _, count = np.unique(np.sort(e, axis=1), axis=0, return_counts=True)
    return bool(np.all(count == 2))


def inside_cells(tri, owner, cells, x, y, z, owners):
    """Cell centres inside any one closed collider. A half-open edge rule counts a shared diagonal once."""
    t = tri.copy()
    a, b, c = t[:, 0], t[:, 1], t[:, 2]
    def side(a, b, px, pz):
        return (b[:, 0]-a[:, 0])*(pz-a[:, 2]) - (b[:, 2]-a[:, 2])*(px-a[:, 0])
    area = side(a, b, c[:, 0], c[:, 2])
    flip = area < 0
    t[flip, 1], t[flip, 2] = t[flip, 2].copy(), t[flip, 1].copy()
    area = np.abs(area)
    hit = area > 0
    height = np.zeros(len(cells))
    for first, second, third in ((a,b,c), (b,c,a), (c,a,b)):
        dist = side(first, second, x, z)
        inclusive = ((second[:,2] > first[:,2]) |
                     ((second[:,2] == first[:,2]) & (second[:,0] < first[:,0])))
        hit &= (dist > 0) | ((dist == 0) & inclusive)
        height += third[:,1]*dist
    hit &= height > y*area
    key, count = np.unique(cells[hit]*owners + owner[hit], return_counts=True)
    return key[count % 2 == 1] // owners


def walkable(scene, large: bool) -> np.ndarray:
    """Walkable lattice squares. Exclude intersections with solid geometry in the walking height interval,
    including vertical COL_ walls and rotated instances; NOCOL models and overhead bridges leave it open."""
    import shapely
    from scipy.ndimage import binary_dilation, distance_transform_edt
    ground = scene.ground
    h = ground.heights
    step = ground.step
    a, b, c, d = h[:-1, :-1], h[1:, :-1], h[1:, 1:], h[:-1, 1:]
    low, high = np.minimum.reduce([a, b, c, d]), np.maximum.reduce([a, b, c, d])
    # Both ground triangles must have a grade of at most 1 (45 degrees).
    blocked = np.maximum(np.hypot(b-a, c-b), np.hypot(d-a, c-d)) > step
    obstacles = list(scene.placed_obstacles())
    if obstacles:
        tri = np.concatenate(obstacles)
        owner = np.repeat(np.arange(len(obstacles)), [len(t) for t in obstacles])
        closed = np.array([closed_shell(t) for t in obstacles])
        p = tri[:, :, [0, 2]]
        shapes = shapely.polygons(p)
        # Vertical triangles have a line or a point as their projection.
        line = shapely.area(shapes) == 0
        shapes[line] = shapely.linestrings(p[line])
        tree = shapely.STRtree(shapes)
        ymin, ymax = tri[:, :, 1].min(1), tri[:, :, 1].max(1)
        cols = low.shape[1]
        for start in range(0, low.size, 4096):
            cells = np.arange(start, min(start+4096, low.size))
            z, x = np.divmod(cells, cols)
            wx, wz = ground.x0 + x*step, ground.z0 + z*step
            cell, ob = tree.query(shapely.box(wx, wz, wx+step, wz+step), predicate='intersects')
            touched = cells[cell]
            intersects = (ymax[ob] > low.flat[touched] + .1) & (ymin[ob] < high.flat[touched] + (5. if large else 2.))
            blocked.flat[touched[intersects]] = True
            solid = closed[owner[ob]] & ~blocked.flat[touched]
            if solid.any():
                within = cell[solid]
                indices = ob[solid]
                inside = inside_cells(tri[indices], owner[indices], cells[within], wx[within]+.5*step,
                                      .5*(a.flat[touched[solid]]+c.flat[touched[solid]])+.05,
                                      wz[within]+.5*step, len(obstacles))
                blocked.flat[inside] = True
    # Leave additional room around blocked cells and map edges for the large-body agent.
    margin = 2.5 if large else .5
    # Distance between whole cells, including diagonally touching corners. Subtracting just one
    # cell width from the centre-to-centre Euclidean distance would leave those corners open.
    touching = binary_dilation(blocked, structure=np.ones((3, 3), bool), border_value=1)
    return distance_transform_edt(~touching) * step >= margin


def geometry(scene, large: bool) -> Mesh:
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components
    g = scene.ground
    fine = walkable(scene, large)
    h = np.asarray(g.heights)
    rows, cols = h.shape
    zi, xi = np.arange(rows), np.arange(cols)
    allowed = fine
    # The static query tree stores its node count in an hkRelArray (u16). Simplify the navigation lattice
    # independently of the map's render/collision lattice. A coarse square must be passable everywhere and
    # both of its interpolation triangles must stay within a walking step of the original ground.
    stride = 1
    while np.count_nonzero(allowed) > 16384:
        stride *= 2
        zi = np.r_[np.arange(0, rows-1, stride), rows-1]
        xi = np.r_[np.arange(0, cols-1, stride), cols-1]
        iz = np.minimum(np.arange(rows)//stride, len(zi)-2)
        ix = np.minimum(np.arange(cols)//stride, len(xi)-2)
        u = (np.arange(cols)-xi[ix])/np.diff(xi)[ix]
        v = ((np.arange(rows)-zi[iz])/np.diff(zi)[iz])[:, None]
        sub = h[np.ix_(zi, xi)]
        def corner(dz, dx):
            return sub[np.ix_(iz+dz, ix+dx)]
        coarse_h = (corner(0,0)*(1-np.maximum(u,v)) + corner(0,1)*np.maximum(u-v,0)
                    + corner(1,0)*np.maximum(v-u,0) + corner(1,1)*np.minimum(u,v))
        close = np.abs(coarse_h - h) <= .25
        ok = fine & close[:-1,:-1] & close[1:,:-1] & close[:-1,1:] & close[1:,1:]
        allowed = np.logical_and.reduceat(np.logical_and.reduceat(ok, zi[:-1], axis=0), xi[:-1], axis=1)
    cols = len(xi)
    z, x = np.nonzero(allowed)
    if not len(x):
        raise ValueError('imported map has no walkable ground for the requested agent size')
    a = z*cols + x
    faces = np.stack([a, a+cols, a+cols+1, a, a+cols+1, a+1], axis=1).reshape(-1, 3)
    used, idx = np.unique(faces, return_inverse=True)
    faces = idx.reshape(-1, 3)
    vz, vx = np.divmod(used, cols)
    vx, vz = xi[vx], zi[vz]
    vertices = np.column_stack((g.x0 + vx*g.step, h[vz, vx], g.z0 + vz*g.step)).astype('<f4')
    edge_a, edge_b = faces.ravel(), np.roll(faces, -1, axis=1).ravel()
    key = np.minimum(edge_a, edge_b) * np.int64(len(used)) + np.maximum(edge_a, edge_b)
    order = np.argsort(key, kind='stable')
    same = key[order[1:]] == key[order[:-1]]
    left, right = order[:-1][same], order[1:][same]
    opposite = np.full(len(edge_a), -1, dtype='<i4')
    opposite[left], opposite[right] = right, left
    # Connected patches inside each 8x8 group of lattice cells; a wall can split one group into two clusters.
    tile = np.repeat((z//8)*((cols+7)//8) + x//8, 2)
    l, r = left//3, right//3
    inside = tile[l] == tile[r]
    graph = coo_matrix((np.ones(inside.sum(), np.uint8), (l[inside], r[inside])), shape=(len(faces), len(faces)))
    n, cluster = connected_components(graph, directed=False)
    if n > 32768 or 2*len(faces)-1 > 65535:  # static tree's hkRelArray size is a u16
        raise ValueError('imported navigation exceeds one Havok section; use a coarser ground_step')
    centres = np.zeros((n, 3))
    np.add.at(centres, cluster, vertices[faces].mean(axis=1))
    centres /= np.bincount(cluster)[:, None]
    between = ~inside
    links = np.column_stack((cluster[l[between]], cluster[r[between]]))
    links = np.unique(np.vstack((links, links[:, ::-1])), axis=0)
    return Mesh(vertices, faces, opposite, cluster, centres, links)


def tree6(boxes):
    """Aabb6BytesCodec BVH of the faces. Branch payload = offset of right child / 2, leaves carry face indices."""
    import hkshape
    data = bytearray()
    centres = boxes.mean(axis=1)
    domain = np.stack([boxes[:, 0].min(axis=0), boxes[:, 1].max(axis=0)])

    def node(ids, parent):
        lo, hi = boxes[ids, 0].min(axis=0), boxes[ids, 1].max(axis=0)
        xyz = hkshape.encode_box(parent, (lo, hi))
        split = len(ids)//2
        value = split if split else int(ids[0])
        data.extend(xyz + struct.pack('<BH', (0x80 if split else 0) | (value >> 16), value & 0xffff))
        if split:
            axis = int((hi-lo).argmax())
            order = ids[np.argsort(centres[ids, axis], kind='stable')]
            box = hkshape.decode_box(parent, xyz)
            node(order[:split], box)
            node(order[split:], box)
    node(np.arange(len(boxes)), domain)
    return domain, bytes(data)


def hkt(template: bytes, mesh: Mesh) -> bytes:
    """Write one named NavMesh0 / Graph0 pair in the donor's actual Havok type table, with no links to donor tiles."""
    import hkfile
    tf = hkfile.read(template)
    variants = tf.root.value['namedVariants']
    original = variants.target
    if original is None or original.count < 3 or [original[i]['name'].target.text() for i in range(3)] != [
            'NavMesh0', 'Graph0', 'Mediator0']:
        raise ValueError('unsupported Havok navigation template')
    keep = original.resized(3)
    variants.set_target(keep)
    nav, graph = (keep[i]['variant'].target.value for i in (0, 1))
    if keep[2]['variant'].target is not None:
        raise ValueError('unsupported Havok template with an external query mediator')

    def array(owner, member, type_name, values):
        b = values if isinstance(values, bytes) else values.tobytes()
        ty = tf.types.get(type_name)
        owner[member].set_target(tf.new(ty, len(b)//ty.eff_size, b) if b else None)

    def vectors(values):
        return np.column_stack((values, np.zeros(len(values)))).astype('<f4')

    nf = len(mesh.faces)
    # Face: first edge, no user edges, three edges, cluster. Edge: a/b, opposite edge/face, traversable flags.
    face = np.zeros(nf, dtype=[('start','<i4'), ('user','<i4'), ('n','<i2'), ('nu','<i2'), ('c','<i2'), ('pad','<u2')])
    face['start'], face['user'], face['n'], face['c'] = np.arange(nf)*3, -1, 3, mesh.cluster
    edge = np.column_stack((mesh.faces.ravel(), np.roll(mesh.faces, -1, axis=1).ravel(), mesh.opposite,
                            mesh.opposite//3, np.full(nf*3, 4))).astype('<i4')
    array(nav, 'faces', 'hkaiNavMesh::Face', face)
    array(nav, 'edges', 'hkaiNavMesh::Edge', edge)
    array(nav, 'vertices', 'hkVector4', vectors(mesh.vertices))
    nav['faceDataStriding'].set_int(1)
    nav['edgeDataStriding'].set_int(1)
    array(nav, 'faceData', 'hkInt32', np.ones(nf, dtype='<i4'))
    array(nav, 'edgeData', 'hkInt32', np.zeros(nf*3, dtype='<i4'))
    nav['streamingSets'].set_target(None)
    graph['streamingSets'].set_target(None)

    array(graph, 'positions', 'hkVector4', vectors(mesh.centres))
    counts = np.bincount(mesh.links[:, 0], minlength=len(mesh.centres))
    array(graph, 'nodes', 'hkaiDirectedGraphExplicitCost::Node', np.column_stack((counts.cumsum()-counts, counts)).astype('<i4'))
    lengths = np.linalg.norm(mesh.centres[mesh.links[:, 0]] - mesh.centres[mesh.links[:, 1]], axis=1).astype('<f4')
    gedge = np.zeros(len(lengths), dtype=[('cost','<u2'), ('flags','<u2'), ('target','<i4')])
    # hkHalf16 takes the upper 16 bits of float32 (hkfile.Value.set_f32).
    gedge['cost'] = lengths.view('<u4') >> 16
    gedge['target'] = mesh.links[:, 1]
    array(graph, 'edges', 'hkaiDirectedGraphExplicitCost::Edge', gedge)
    for field in ('nodeData', 'edgeData'):
        graph[field].set_target(None)
        graph[field+'Striding'].set_int(0)

    triangles = mesh.vertices[mesh.faces]
    domain, nodes = tree6(np.stack((triangles.min(axis=1), triangles.max(axis=1)), axis=1))
    tree = nav['cachedFaceIterator'].target.value['tree'].target.value['treePtr'].target.value['tree']
    array(tree, 'nodes', 'hkcdCompressedAabbCodecs::Aabb6BytesCodec', nodes)
    # EDF.dll 0xB871F0 / 0xB87330 initializes a cache for each registered agent profile from this mesh
    # (0xBD9C40); only a non-null seed overlays precomputed clearances (0xBD1EB0).
    nav['clearanceCacheSeedingDataSet'].set_target(None)
    # The mesh AABB includes the donor profile's margin; the tree encloses the actual vertices.
    for side, name in enumerate(('min', 'max')):
        old_edge = nav['aabb'][name].vec()
        old_surface = tree['domain'][name].vec()
        margin = np.maximum(0, (np.asarray(old_edge[:3])-old_surface[:3])*(2*side-1))
        nav['aabb'][name].set_vec([*(domain[side] + margin*(2*side-1)), old_edge[3]])
        tree['domain'][name].set_vec([*domain[side], 0.])
    return tf.write()


def verify(blob: bytes) -> int:
    """Read the serialized geometry and cluster graph back, including the face bounding volumes."""
    import hkfile
    import hkshape
    tf = hkfile.read(blob)
    variants = tf.root.value['namedVariants'].target
    if variants is None or variants.count != 3:
        raise ValueError('navigation file must contain one section')
    nav, graph = (variants[i]['variant'].target.value for i in (0, 1))
    if nav['clearanceCacheSeedingDataSet'].target or nav['streamingSets'].count or graph['streamingSets'].count:
        raise ValueError('generated single-section navigation retains donor clearance or streaming data')
    vs = np.frombuffer(nav['vertices'].target.data, '<f4').reshape(-1, 4)[:, :3]
    f = np.frombuffer(nav['faces'].target.data, '<i4').reshape(-1, 4)
    es = np.frombuffer(nav['edges'].target.data, '<i4').reshape(-1, 5)
    n = len(f)
    if not n or len(es) != 3*n or not np.array_equal(f[:, 0], np.arange(n)*3) or not np.all(f[:, 2] == 3):
        raise ValueError('invalid navigation face ranges')
    ends = es[:, :2].reshape(-1, 3, 2)
    if np.any((ends < 0) | (ends >= len(vs))) or not np.array_equal(ends[:, :, 1], np.roll(ends[:, :, 0], -1, axis=1)):
        raise ValueError('navigation face loop is open')
    op = es[:, 2]
    interior = np.flatnonzero(op != -1)
    if (np.any(op[interior] < 0) or np.any(op[interior] >= len(es)) or not np.array_equal(es[:, 3], op//3)
            or not np.array_equal(op[op[interior]], interior)
            or not np.array_equal(es[interior, :2], es[op[interior], :2][:, ::-1])):
        raise ValueError('navigation edges are not reciprocal')
    cluster = f[:, 3] & 0xffff
    graph_nodes = np.frombuffer(graph['nodes'].target.data, '<i4').reshape(-1, 2)
    if np.any(cluster >= len(graph_nodes)) or graph['positions'].count != len(graph_nodes):
        raise ValueError('invalid navigation cluster')
    edges = graph['edges'].target
    targets = np.frombuffer(edges.data, '<i4').reshape(-1, 2)[:, 1] if edges else []
    if (np.any(graph_nodes[:, 1] < 0) or not np.array_equal(graph_nodes[:, 0], graph_nodes[:, 1].cumsum()-graph_nodes[:, 1])
            or graph_nodes[:, 1].sum() != len(targets)):
        raise ValueError('invalid navigation graph edge ranges')
    across = set(zip(cluster[interior//3], cluster[op[interior]//3]))
    if {(a,b) for a,b in across if a != b} != set(zip(np.repeat(np.arange(len(graph_nodes)),graph_nodes[:,1]),targets)):
        raise ValueError('navigation cluster links disagree with face adjacency')
    tree = nav['cachedFaceIterator'].target.value['tree'].target.value['treePtr'].target.value['tree']
    nodes = tree['nodes'].target
    if not nodes or nodes.count != 2*n-1:
        raise ValueError('wrong navigation BVH size')
    dom = np.array([tree['domain'][k].vec(3) for k in ('min','max')])
    seen = set()
    pending = [(0, dom)]
    while pending:
        i, parent = pending.pop()
        if i >= nodes.count:
            raise ValueError('invalid BVH child')
        off = 6*i
        box = hkshape.decode_box(parent, nodes.data[off:off+3])
        hi, lo = struct.unpack_from('<BH', nodes.data, off+3)
        payload = ((hi & 127) << 16) | lo
        if hi & 128:
            if payload == 0:
                raise ValueError('invalid BVH branch')
            pending.extend([(i+1,box), (i+2*payload,box)])
        else:
            if payload >= n or payload in seen:
                raise ValueError('invalid BVH face')
            seen.add(payload)
            tri = vs[ends[payload, :, 0]]
            if np.any(tri < box[0]-1e-4) or np.any(tri > box[1]+1e-4):
                raise ValueError('navigation BVH misses its face')
    if len(seen) != n:
        raise ValueError('missing navigation BVH faces')
    return n
