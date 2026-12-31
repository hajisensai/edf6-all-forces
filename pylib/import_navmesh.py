"""EDF6 navigation mesh generation and Havok hkaiNavMesh (.HKT) serialization.

Supports both:
- Legacy single-section height-lattice generation (`walkable`, `geometry`) as a pure-Python fallback.
- Full 3D tiled Recast baking (`bake_triangles`, `bake_scene`, `bake_map`) for arbitrary 3D collision
  geometry (multi-story interiors, stairs, walkable bridges, scaled/large maps) serialized into
  single- or multi-section Havok hkaiNavMesh + Graph + hkaiStreamingSet .HKT files.
"""
from __future__ import annotations

import ctypes
from dataclasses import dataclass, field
import itertools
import struct
from typing import NamedTuple

import numpy as np
import nvmd

# Every mesh is made of faces of few sides, on ground that costs what the search takes it to (nvmd.GROUND): a search looks at up
# to 10000 faces, and each costs it about the square of its sides (docs/re/npc-navmesh-re.md section 8).
MAX_EDGES = 8                # the stock cities' faces have 3 to 5 sides, 13 at the 99th percentile
THIN = 0.1                   # m: no face is cut into a piece thinner than this


@dataclass
class Mesh:
    vertices: np.ndarray
    faces: np.ndarray
    opposite: np.ndarray     # flat edge index in the section, -1 at its boundary
    cluster: np.ndarray
    centres: np.ndarray
    links: np.ndarray        # sorted (cluster, neighbouring cluster)


@dataclass
class Section:
    """One Havok NavMeshK / GraphK section supporting arbitrary convex polygons (n >= 3)."""
    tx: int
    tz: int
    vertices: np.ndarray     # (V, 3) float32
    poly_starts: np.ndarray  # (F,) int32
    poly_nverts: np.ndarray  # (F,) int16
    edge_a: np.ndarray       # (E,) int32
    edge_b: np.ndarray       # (E,) int32
    edge_face: np.ndarray    # (E,) int32
    opposite: np.ndarray     # (E,) int32, -1 at section boundary / cross-section
    cluster: np.ndarray      # (F,) int16
    centres: np.ndarray      # (C, 3) float32
    links: np.ndarray        # (L, 2) int32, sorted within-section cluster pairs
    bmin: np.ndarray         # (3,) float32
    bmax: np.ndarray         # (3,) float32
    face_data: np.ndarray | None = None

    @property
    def nfaces(self) -> int:
        return len(self.poly_nverts)


@dataclass
class TiledNavMesh:
    """One or more Havok sections plus cross-section streamingSet connections."""
    sections: list[Section]
    # (a_sec, b_sec) with a_sec < b_sec -> list of (a_face, a_edge, b_face, b_edge)
    mesh_connections: dict[tuple[int, int], list[tuple[int, int, int, int]]] = field(default_factory=dict)
    # (a_sec, b_sec) with a_sec < b_sec -> list of (a_node, b_node, cost)
    graph_connections: dict[tuple[int, int], list[tuple[int, int, float]]] = field(default_factory=dict)

    @property
    def total_faces(self) -> int:
        return sum(s.nfaces for s in self.sections)

    @property
    def total_clusters(self) -> int:
        return sum(len(s.centres) for s in self.sections)


@dataclass(frozen=True)
class BakeConfig:
    large: bool = False
    cell_size: float | None = None
    cell_height: float = 0.2
    agent_height: float | None = None
    agent_radius: float | None = None
    agent_max_climb: float | None = None
    agent_max_slope: float = 45.0
    tile_size_m: float = 128.0
    max_verts_per_poly: int = 6
    region_min_area: int = 8
    region_merge_area: int = 20
    edge_max_len: float = 16.0
    edge_max_error: float = 1.3
    max_threads: int = 0

    def resolved(self, world_span_xz: float = 0.0) -> 'BakeConfig':
        cs = self.cell_size
        if cs is None:
            cs = 0.6 if self.large else 0.35
            if world_span_xz > 3000.0:
                cs = max(cs, 0.8 if self.large else 0.5)
        tile_m = self.tile_size_m
        if world_span_xz > 3000.0:
            tile_m = max(tile_m, 256.0)
        return BakeConfig(
            large=self.large,
            cell_size=cs,
            cell_height=self.cell_height,
            agent_height=(5.0 if self.large else 2.0) if self.agent_height is None else self.agent_height,
            # 0.30 m human radius keeps Recast walkableRadius = ceil(0.30 / 0.35) = 1 cell (0.35 m/side),
            # preserving EDF6's 1.68 m indoor bulkhead doorways (IG_EDFBASEMENT01, IG_BASE502) that 0.5 m sealed shut.
            agent_radius=(2.5 if self.large else 0.30) if self.agent_radius is None else self.agent_radius,
            agent_max_climb=(1.0 if self.large else 0.6) if self.agent_max_climb is None else self.agent_max_climb,
            agent_max_slope=self.agent_max_slope,
            tile_size_m=tile_m,
            max_verts_per_poly=self.max_verts_per_poly,
            region_min_area=self.region_min_area,
            region_merge_area=self.region_merge_area,
            edge_max_len=self.edge_max_len,
            edge_max_error=self.edge_max_error,
            max_threads=self.max_threads,
        )


class _CNavBakeParams(ctypes.Structure):
    _fields_ = [
        ('cell_size', ctypes.c_float),
        ('cell_height', ctypes.c_float),
        ('agent_height', ctypes.c_float),
        ('agent_radius', ctypes.c_float),
        ('agent_max_climb', ctypes.c_float),
        ('agent_max_slope', ctypes.c_float),
        ('tile_size_m', ctypes.c_float),
        ('max_verts_per_poly', ctypes.c_int32),
        ('region_min_area', ctypes.c_int32),
        ('region_merge_area', ctypes.c_int32),
        ('edge_max_len', ctypes.c_float),
        ('edge_max_error', ctypes.c_float),
        ('max_threads', ctypes.c_int32),
    ]


# ----------------------------------------------------------------------------- Legacy 2D height-lattice generator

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


def _mesh_to_tiled(mesh: Mesh) -> TiledNavMesh:
    nf = len(mesh.faces)
    edge_a = mesh.faces.ravel().astype('<i4')
    edge_b = np.roll(mesh.faces, -1, axis=1).ravel().astype('<i4')
    edge_face = np.repeat(np.arange(nf, dtype='<i4'), 3)
    sec = Section(
        tx=0, tz=0,
        vertices=np.asarray(mesh.vertices, '<f4'),
        poly_starts=(np.arange(nf, dtype='<i4') * 3),
        poly_nverts=np.full(nf, 3, dtype='<i2'),
        edge_a=edge_a,
        edge_b=edge_b,
        edge_face=edge_face,
        opposite=np.asarray(mesh.opposite, '<i4'),
        cluster=np.asarray(mesh.cluster, '<i2'),
        centres=np.asarray(mesh.centres, '<f4'),
        links=np.asarray(mesh.links, '<i4').reshape(-1, 2),
        bmin=mesh.vertices.min(axis=0).astype('<f4'),
        bmax=mesh.vertices.max(axis=0).astype('<f4'),
    )
    return TiledNavMesh(sections=[sec])


# ----------------------------------------------------------------------------- 3D Tiled Recast Baker

def _parse_nvbk(raw: bytes) -> list[dict]:
    off = 0
    magic, ntiles = struct.unpack_from('<2I', raw, off)
    off += 8
    if magic != 0x4B42564E:
        raise ValueError(f'bad NVBK magic: {magic:#x}')
    off += 24  # global bmin/bmax
    tiles = []
    for _ in range(ntiles):
        tx, tz = struct.unpack_from('<2i', raw, off)
        off += 8
        bmin = np.array(struct.unpack_from('<3f', raw, off), dtype='<f4')
        off += 12
        bmax = np.array(struct.unpack_from('<3f', raw, off), dtype='<f4')
        off += 12
        nv, npolys, total_pv = struct.unpack_from('<3I', raw, off)
        off += 12
        vbytes = nv * 12
        verts = np.frombuffer(raw, '<f4', count=nv * 3, offset=off).reshape(nv, 3).copy()
        off += vbytes
        pnv = np.frombuffer(raw, '<u2', count=npolys, offset=off).copy()
        off += npolys * 2
        pv = np.frombuffer(raw, '<u4', count=total_pv, offset=off).copy()
        off += total_pv * 4
        polys: list[list[int]] = []
        cursor = 0
        for k in pnv:
            polys.append(pv[cursor:cursor + int(k)].tolist())
            cursor += int(k)
        tiles.append({'tx': tx, 'tz': tz, 'bmin': bmin, 'bmax': bmax, 'verts': verts, 'polys': polys})
    return tiles


def _build_section_edges(polys: list[list[int]], nverts: int) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    nf = len(polys)
    nverts_arr = np.fromiter(map(len, polys), dtype='<i2', count=nf)
    counts = nverts_arr.astype(np.int64)
    total = int(counts.sum())
    starts = np.empty(nf, dtype='<i4')
    if nf:
        starts[0] = 0
        if nf > 1:
            np.cumsum(counts[:-1], out=starts[1:])
    edge_a = np.fromiter(itertools.chain.from_iterable(polys), dtype='<i4', count=total)
    if total:
        edge_b = np.roll(edge_a, -1)
        edge_b[starts + counts - 1] = edge_a[starts]
        edge_face = np.repeat(np.arange(nf, dtype='<i4'), counts)
    else:
        edge_b = np.empty(0, dtype='<i4')
        edge_face = np.empty(0, dtype='<i4')
    opposite = np.full(len(edge_a), -1, dtype='<i4')
    if len(edge_a):
        # Directed half-edge matching: opposite of (u -> v) is (v -> u).
        stride = np.int64(max(nverts, 1))
        fwd = edge_a.astype(np.int64) * stride + edge_b.astype(np.int64)
        rev = edge_b.astype(np.int64) * stride + edge_a.astype(np.int64)
        # Map unique directed edges -> edge index (first occurrence if duplicate).
        order = np.argsort(fwd, kind='stable')
        sorted_fwd = fwd[order]
        pos = np.searchsorted(sorted_fwd, rev)
        in_range = pos < len(sorted_fwd)
        matched = np.zeros(len(edge_a), dtype=bool)
        matched[in_range] = sorted_fwd[pos[in_range]] == rev[in_range]
        cand = np.where(matched, order[np.minimum(pos, len(order) - 1)], -1)
        # Only accept symmetric pairs (and never self-edges).
        valid = matched & (cand != np.arange(len(edge_a)))
        if valid.any():
            idx = np.flatnonzero(valid)
            partner = cand[idx]
            sym = cand[partner] == idx
            opposite[idx[sym]] = partner[sym]
    return starts, nverts_arr, edge_a, edge_b, edge_face, opposite


def _boundary_edges(tile: dict, axis: int, plane_val: float,
                    plane_tol: float) -> list[tuple[int, int, int, int, float, float, float, float]]:
    """`tile`'s open edges lying on the plane `coord[axis] == plane_val`:
    (face, local edge position, u, v, tangent at u, tangent at v, y at u, y at v)."""
    tan = 2 if axis == 0 else 0  # tangent axis: Z for X-border, X for Z-border
    verts = tile['verts']
    polys = tile['polys']
    if not polys:
        return []
    # Few edges are on the plane, and an edge's reverse is on it with it: only those are looked at.
    on = np.abs(np.asarray(verts)[:, axis].astype(np.float64) - plane_val) <= plane_tol
    counts = np.fromiter(map(len, polys), np.int64, len(polys))
    flat = np.fromiter(itertools.chain.from_iterable(polys), np.int64, int(counts.sum()))
    starts = np.cumsum(counts) - counts
    after = np.roll(flat, -1)
    after[starts + counts - 1] = flat[starts]
    at = np.flatnonzero(on[flat] & on[after])
    face = np.searchsorted(starts, at, side='right') - 1
    edges = list(zip(face.tolist(), (at - starts[face]).tolist(), flat[at].tolist(), after[at].tolist()))
    directed = {(u, v) for _, _, u, v in edges}
    out = []
    for fi, j, u, v in edges:
        if (v, u) in directed:
            continue
        pu, pv = verts[u], verts[v]
        t0, t1 = float(pu[tan]), float(pv[tan])
        if abs(t1 - t0) > 1e-4:
            out.append((fi, j, u, v, t0, t1, float(pu[1]), float(pv[1])))
    return out


def _split_tile_pair(tile_a: dict, tile_b: dict, axis: int, plane_val: float, plane_tol: float,
                     climb_tol: float) -> None:
    """Insert T-junction vertices on both tiles' boundary edges on the shared plane `coord[axis] == plane_val`, so
    overlapping edges share endpoints. Changes the tiles' verts and polys (a face's edge positions shift): every pair
    is split before any is matched (_match_tile_pair), or a later split would move an earlier match's edge."""
    tan = 2 if axis == 0 else 0

    def boundary_edges(tile: dict):
        return _boundary_edges(tile, axis, plane_val, plane_tol)

    for _pass in range(2):
        ea = boundary_edges(tile_a)
        eb = boundary_edges(tile_b)
        if not ea or not eb:
            return
        splits_a: dict[tuple[int, int, int], list[tuple[float, np.ndarray]]] = {}
        splits_b: dict[tuple[int, int, int], list[tuple[float, np.ndarray]]] = {}
        va, vb = tile_a['verts'], tile_b['verts']
        for fa, ja, ua, va_idx, ta0, ta1, ya0, ya1 in ea:
            alo, ahi = (ta0, ta1) if ta0 < ta1 else (ta1, ta0)
            for fb, jb, ub, vb_idx, tb0, tb1, yb0, yb1 in eb:
                # Opposite winding on shared plane: (ta1 - ta0) and (tb1 - tb0) have opposite signs.
                if (ta1 - ta0) * (tb1 - tb0) >= 0:
                    continue
                blo, bhi = (tb0, tb1) if tb0 < tb1 else (tb1, tb0)
                ov_lo, ov_hi = max(alo, blo), min(ahi, bhi)
                eps = 0.001 if plane_tol <= 0.001 else 0.02
                if ov_hi - ov_lo < eps:
                    continue
                # Check vertical overlap at overlap midpoint.
                mid = 0.5 * (ov_lo + ov_hi)
                ym_a = ya0 + (ya1 - ya0) * ((mid - ta0) / (ta1 - ta0))
                ym_b = yb0 + (yb1 - yb0) * ((mid - tb0) / (tb1 - tb0))
                if abs(ym_a - ym_b) > climb_tol:
                    continue
                # Insert B's interior endpoints into A's edge if strictly inside (alo, ahi).
                for pt_t, pt_v in ((tb0, vb[ub]), (tb1, vb[vb_idx])):
                    if alo + eps < pt_t < ahi - eps:
                        s = (pt_t - ta0) / (ta1 - ta0)
                        p = va[ua] * (1.0 - s) + va[va_idx] * s
                        p[axis] = plane_val
                        p[tan] = pt_t
                        splits_a.setdefault((fa, ua, va_idx), []).append((s, p))
                # Insert A's interior endpoints into B's edge if strictly inside (blo, bhi).
                for pt_t, pt_v in ((ta0, va[ua]), (ta1, va[va_idx])):
                    if blo + eps < pt_t < bhi - eps:
                        s = (pt_t - tb0) / (tb1 - tb0)
                        p = vb[ub] * (1.0 - s) + vb[vb_idx] * s
                        p[axis] = plane_val
                        p[tan] = pt_t
                        splits_b.setdefault((fb, ub, vb_idx), []).append((s, p))

        def apply_splits(tile: dict, splits: dict[tuple[int, int, int], list[tuple[float, np.ndarray]]]) -> bool:
            if not splits:
                return False
            new_verts = list(tile['verts'])
            changed = False
            for (fi, u, v), pts in splits.items():
                loop = tile['polys'][fi]
                # Locate edge (u -> v) in loop.
                k = len(loop)
                pos = None
                for j in range(k):
                    if loop[j] == u and loop[(j + 1) % k] == v:
                        pos = j
                        break
                if pos is None:
                    continue
                pts.sort(key=lambda item: item[0])
                dedup: list[int] = []
                last_s = 0.0
                for s, coord in pts:
                    tol = (0.001 / max(0.001, abs(float(tile['verts'][u, 2-axis] - tile['verts'][v, 2-axis])))
                           if plane_tol <= 0.001 else 1e-3)
                    if s - last_s < tol or 1.0 - s < tol:
                        continue
                    last_s = s
                    vid = len(new_verts)
                    new_verts.append(coord.astype('<f4'))
                    dedup.append(vid)
                if dedup:
                    loop[pos + 1:pos + 1] = dedup
                    changed = True
            if changed:
                tile['verts'] = np.asarray(new_verts, dtype='<f4')
            return changed

        ca = apply_splits(tile_a, splits_a)
        cb = apply_splits(tile_b, splits_b)
        if not ca and not cb:
            break


def _match_tile_pair(tile_a: dict, tile_b: dict, axis: int, plane_val: float, plane_tol: float,
                     climb_tol: float) -> tuple[list[tuple[int, int, int, int]], list[tuple[int, int]]]:
    """The opposite boundary edges of two split tiles on the plane `coord[axis] == plane_val`: their
    `(a_face, a_edge_local_pos, b_face, b_edge_local_pos)` pairs and the `(a_vertex, b_vertex)` endpoints each match
    makes one point (_snap_matched aligns them once every pair is matched: a corner vertex is in two pairs)."""
    ea = _boundary_edges(tile_a, axis, plane_val, plane_tol)
    eb = _boundary_edges(tile_b, axis, plane_val, plane_tol)
    tangent_tol = 0.001 if plane_tol <= 0.001 else 0.05
    used_b: set[int] = set()
    matches: list[tuple[int, int, int, int]] = []
    joined: list[tuple[int, int]] = []
    for fa, ja, ua, va_idx, ta0, ta1, ya0, ya1 in ea:
        best_idx = -1
        best_err = 1e9
        for bi, (fb, jb, ub, vb_idx, tb0, tb1, yb0, yb1) in enumerate(eb):
            if bi in used_b:
                continue
            if (ta1 - ta0) * (tb1 - tb0) >= 0:
                continue
            # Opposite vertices: ua <-> vb_idx and va_idx <-> ub.
            dt0 = abs(ta0 - tb1)
            dt1 = abs(ta1 - tb0)
            dy0 = abs(ya0 - yb1)
            dy1 = abs(ya1 - yb0)
            if dt0 <= tangent_tol and dt1 <= tangent_tol and dy0 <= climb_tol and dy1 <= climb_tol:
                err = dt0 + dt1 + dy0 + dy1
                if err < best_err:
                    best_err = err
                    best_idx = bi
        if best_idx >= 0:
            used_b.add(best_idx)
            fb, jb, ub, vb_idx, *_ = eb[best_idx]
            matches.append((fa, ja, fb, jb))
            joined += [(ua, vb_idx), (va_idx, ub)]   # opposite winding: a's start is b's end
    return matches, joined


def _snap_matched(tiles: list[dict], joined: list[tuple[int, int, int, int, int, float]]) -> None:
    """Move every group of matched vertices (`(tile_a, vertex_a, tile_b, vertex_b, axis, plane_val)` links, chained
    through corners shared by several tile pairs) to one point: their mean, on each plane one of its links lies on.
    Havok's streamingSet connections need both sides' edge endpoints equal."""
    if not joined:
        return
    base = np.cumsum([0] + [len(t['verts']) for t in tiles])
    link = np.asarray([(base[ta] + a, base[tb] + b) for ta, a, tb, b, _, _ in joined], dtype=np.int64)
    _, group = components(int(base[-1]), link[:, 0], link[:, 1])
    nodes = np.unique(link)
    tile_of = np.searchsorted(base, nodes, side='right') - 1
    pos = np.stack([tiles[t]['verts'][n - base[t]].astype(np.float64) for t, n in zip(tile_of, nodes)])
    g = group[nodes]
    _, gi = np.unique(g, return_inverse=True)
    mean = np.zeros((gi.max() + 1, 3))
    np.add.at(mean, gi, pos)
    mean /= np.bincount(gi)[:, None]
    where = {int(n): k for k, n in enumerate(nodes)}
    for ta, a, _, _, axis, plane_val in joined:
        mean[gi[where[int(base[ta] + a)]], axis] = plane_val
    for k, (t, n) in enumerate(zip(tile_of, nodes)):
        tiles[t]['verts'][n - base[t]] = mean[gi[k]].astype('<f4')


def components(n: int, a: np.ndarray, b: np.ndarray) -> tuple[int, np.ndarray]:
    """The connected components of n nodes joined by the undirected edges a[i] - b[i]: (count, each node's label), the
    labels numbered by each component's lowest node as scipy.sparse.csgraph.connected_components numbers them. numpy
    only: the installer bakes the big map's navmesh (make_bigmap.build_navmesh) and bundles no scipy."""
    parent = np.arange(n, dtype=np.int64)
    a = np.asarray(a, dtype=np.int64)
    b = np.asarray(b, dtype=np.int64)
    while True:
        # each edge hooks its ends' larger root under the smaller: parent[i] <= i always, so a component's one root
        # left at the end is its lowest node
        ra, rb = parent[a], parent[b]
        np.minimum.at(parent, np.maximum(ra, rb), np.minimum(ra, rb))
        while True:   # pointer jumping: every node straight to its root
            up = parent[parent]
            if np.array_equal(up, parent):
                break
            parent = up
        if np.array_equal(parent[a], parent[b]):
            break
    roots, label = np.unique(parent, return_inverse=True)
    return len(roots), label.astype(np.int32)


def _finalize_section(tile: dict, cluster_xy: float = 16.0, cluster_y: float = 8.0) -> Section:
    verts = tile['verts']
    polys = tile['polys']
    starts, nverts_arr, edge_a, edge_b, edge_face, opposite = _build_section_edges(polys, len(verts))
    nf = len(polys)
    data = tile.get('face_data')
    if data is not None:
        data = np.asarray(data)
        if (data.shape != (nf,) or data.dtype.kind not in 'iu' or np.any(data < 1)
                or np.any(data > 0x7fffffff)):
            raise ValueError('invalid navigation face states')
        data = np.ascontiguousarray(data, dtype='<i4')
    if 2 * nf - 1 > 65535:
        raise ValueError(f'tile ({tile["tx"]}, {tile["tz"]}) has {nf} faces, exceeding Havok u16 BVH limit (32768); reduce tile_size_m or increase cell_size')

    # Face centroids for 3D spatial clustering (keeps multi-story floors in distinct clusters).
    if nf:
        fcentres = (np.add.reduceat(verts[edge_a], starts, axis=0) / nverts_arr[:, None].astype('<f4')).astype('<f4')
    else:
        fcentres = np.empty((0, 3), dtype='<f4')

    bx = np.floor((fcentres[:, 0] - tile['bmin'][0]) / cluster_xy).astype(np.int64)
    by = np.floor((fcentres[:, 1] - tile['bmin'][1]) / cluster_y).astype(np.int64)
    bz = np.floor((fcentres[:, 2] - tile['bmin'][2]) / cluster_xy).astype(np.int64)
    bucket = (by * 100003 + bz) * 100003 + bx

    interior = np.flatnonzero(opposite >= 0)
    if len(interior):
        lf = edge_face[interior]
        rf = edge_face[opposite[interior]]
        same_bucket = bucket[lf] == bucket[rf]
        nclust, cluster = components(nf, lf[same_bucket], rf[same_bucket])
    else:
        nclust = nf
        cluster = np.arange(nf, dtype=np.int32)

    if nclust > 32768:
        raise ValueError(f'tile ({tile["tx"]}, {tile["tz"]}) has {nclust} clusters, exceeding Havok limit')

    centres = np.zeros((nclust, 3), dtype='<f4')
    np.add.at(centres, cluster, fcentres)
    centres /= np.bincount(cluster, minlength=nclust)[:, None].astype('<f4')

    if len(interior):
        lf = edge_face[interior]
        rf = edge_face[opposite[interior]]
        ca, cb = cluster[lf], cluster[rf]
        diff = ca != cb
        if diff.any():
            pairs = np.column_stack((ca[diff], cb[diff]))
            links = np.unique(np.vstack((pairs, pairs[:, ::-1])), axis=0).astype('<i4')
        else:
            links = np.zeros((0, 2), dtype='<i4')
    else:
        links = np.zeros((0, 2), dtype='<i4')

    return Section(
        tx=tile['tx'],
        tz=tile['tz'],
        vertices=verts.astype('<f4'),
        poly_starts=starts,
        poly_nverts=nverts_arr,
        edge_a=edge_a,
        edge_b=edge_b,
        edge_face=edge_face,
        opposite=opposite,
        cluster=cluster.astype('<i2'),
        centres=centres,
        links=links,
        bmin=verts.min(axis=0).astype('<f4'),
        bmax=verts.max(axis=0).astype('<f4'),
        face_data=data,
    )


def bake_triangles(
    verts: np.ndarray,
    tris: np.ndarray,
    *,
    large: bool = False,
    config: BakeConfig | None = None,
    partition=None,
) -> TiledNavMesh:
    """Bake an arbitrary 3D triangle mesh (multi-story interiors, stairs, bridges, scaled maps)
    into a tiled multi-section Havok NavMesh using the native Recast baker."""
    import edf6native

    lib = edf6native.lib()
    if lib is None:
        raise RuntimeError('edf6cmpl.dll is not built; run build.cmd to enable 3D Recast NavMesh baking')

    v = np.ascontiguousarray(verts, dtype=np.float32).reshape(-1, 3)
    indices = np.asarray(tris)
    if (not np.isfinite(v).all() or indices.dtype.kind not in 'iu' or np.any(indices < 0)
            or np.any(indices >= len(v)) or len(v) > 0x7fffffff):
        raise ValueError('invalid navigation vertices or triangle indices')
    t = np.ascontiguousarray(indices, dtype=np.int32).reshape(-1, 3)
    if len(v) < 3 or len(t) < 1:
        raise ValueError('input mesh has no triangles')

    span_xz = float(max(v[:, 0].max() - v[:, 0].min(), v[:, 2].max() - v[:, 2].min()))
    cfg = (config or BakeConfig(large=large)).resolved(span_xz)
    cparams = _CNavBakeParams(
        cell_size=float(cfg.cell_size),
        cell_height=float(cfg.cell_height),
        agent_height=float(cfg.agent_height),
        agent_radius=float(cfg.agent_radius),
        agent_max_climb=float(cfg.agent_max_climb),
        agent_max_slope=float(cfg.agent_max_slope),
        tile_size_m=float(cfg.tile_size_m),
        max_verts_per_poly=int(cfg.max_verts_per_poly),
        region_min_area=int(cfg.region_min_area),
        region_merge_area=int(cfg.region_merge_area),
        edge_max_len=float(cfg.edge_max_len),
        edge_max_error=float(cfg.edge_max_error),
        max_threads=int(cfg.max_threads),
    )

    out_size = ctypes.c_size_t(0)
    ptr = lib.edf6_navbake_tiles(
        v.ctypes.data, ctypes.c_int32(len(v)),
        t.ctypes.data, ctypes.c_int32(len(t)),
        ctypes.byref(cparams), ctypes.byref(out_size),
    )
    if not ptr or out_size.value == 0:
        raise ValueError('3D NavMesh baker produced no output')
    try:
        raw = ctypes.string_at(ptr, out_size.value)
    finally:
        lib.edf6_navbake_free(ptr)

    tiles = _parse_nvbk(raw)
    if not tiles:
        raise ValueError('input 3D mesh has no walkable surfaces for the requested agent size')
    if partition is not None:
        partition(tiles, cfg)
    return assemble_tiles(tiles, cfg)


def divided(ring: np.ndarray, most: int = MAX_EDGES) -> list[list[int]]:
    """A convex ring (x, z), points along its sides allowed, as rings of `most` points at most: cut across from point to point, the
    shortest way that leaves neither part with over three quarters of them. A part no cut goes through without leaving a sliver
    stays as it is. Places in `ring`; a ring keeps its winding."""
    n = len(ring)
    if n <= most:
        return [list(range(n))]
    import edf6native
    lib = edf6native.lib()
    if lib is not None:
        xz = np.ascontiguousarray(ring, dtype=np.float64)
        max_polys = max(4, n)
        max_verts = max(32, 3 * n)
        out_verts = np.empty(max_verts, dtype='<i4')
        out_counts = np.empty(max_polys, dtype='<i4')
        got = lib.edf6_nav_divide_ring(
            xz.ctypes.data, ctypes.c_int32(n), ctypes.c_int32(most), ctypes.c_double(THIN),
            out_verts.ctypes.data, out_counts.ctypes.data,
            ctypes.c_int32(max_verts), ctypes.c_int32(max_polys),
        )
        if got > 0:
            res: list[list[int]] = []
            cur = 0
            for c in out_counts[:got].tolist():
                res.append(out_verts[cur:cur + c].tolist())
                cur += c
            return res
    out, todo = [], [list(range(n))]
    while todo:
        p = todo.pop()
        k = len(p)
        if k <= most:
            out.append(p)
            continue
        x, z = ring[p].astype(np.float64).T
        turned = np.concatenate([[0.0], np.cumsum(x * np.roll(z, -1) - z * np.roll(x, -1))])
        i, j = np.triu_indices(k, 2)
        area = turned[j] - turned[i] + x[j] * z[i] - z[j] * x[i]              # twice that of i .. j
        length = np.hypot(x[i] - x[j], z[i] - z[j])
        sign = np.sign(turned[-1])
        ok = np.minimum(area * sign, (turned[-1] - area) * sign) > THIN * np.maximum(length, 1e-6)
        if not ok.any():
            out.append(p)
            continue
        larger = np.maximum(j - i + 1, k - (j - i) + 1)
        at = np.lexsort((length, np.where(larger > 0.75 * k, larger, 0), ~ok))[0]
        a, b = int(i[at]), int(j[at])
        todo += [p[a:b + 1], p[b:] + p[:a + 1]]
    return out


def divide(tile: dict) -> None:
    """The tile's faces, and the states they are in, with MAX_EDGES sides."""
    states = tile.get('face_data')
    verts = np.asarray(tile['verts'])
    polys, owners = [], []
    changed = False
    for f, loop in enumerate(tile['polys']):
        if len(loop) <= MAX_EDGES:
            polys.append(loop)
            owners.append(f)
            continue
        changed = True
        for part in divided(verts[loop][:, [0, 2]]):
            polys.append([loop[k] for k in part])
            owners.append(f)
    if not changed:
        return
    tile['polys'] = polys
    if states is not None:
        tile['face_data'] = np.asarray(states)[owners]


def split_borders(tiles: list[dict], cfg: BakeConfig) -> tuple[list[tuple[int, int, int, float]], float, float]:
    """The tiles' faces given their neighbours' points along the shared borders; (a, b, axis, plane) of every pair, and how far off the
    plane and how far in height a border's points may be."""
    # Map (tx, tz) -> section index for neighbor lookup.
    by_coord = {(tile['tx'], tile['tz']): idx for idx, tile in enumerate(tiles)}
    # Recast vertices are cell-spaced, but clipped lots can be millimetres
    # from a tile edge. Snapping nearby interior edges can turn a face inside out.
    plane_tol = 0.001 if any('face_data' in t or 'records' in t for t in tiles) else float(cfg.cell_size) * 0.5 + 0.02
    climb_tol = float(cfg.agent_max_climb) + float(cfg.cell_height) + 0.05

    # Adjacent tile pairs (X+ and Z+), before the flat edge indices are final.
    pairs: list[tuple[int, int, int, float]] = []
    for idx_a, tile_a in enumerate(tiles):
        tx, tz = tile_a['tx'], tile_a['tz']
        for dtx, dtz, axis in ((1, 0, 0), (0, 1, 2)):
            idx_b = by_coord.get((tx + dtx, tz + dtz))
            if idx_b is None:
                continue
            plane_val = float(tile_a['bmax'][axis])
            # Always orient key as (min_idx, max_idx) to match Havok convention.
            pairs.append((min(idx_a, idx_b), max(idx_a, idx_b), axis, plane_val))
    for a, b, axis, plane_val in pairs:
        _split_tile_pair(tiles[a], tiles[b], axis, plane_val, plane_tol, climb_tol)
    return pairs, plane_tol, climb_tol


class _SectionBase(NamedTuple):
    section: int
    face: int
    edge: int
    cluster: int


def _layout(coords: list[tuple[int, int]], limit: int) -> list[tuple[int, int]]:
    """Keep Recast's resolution and align groups to its actual tile lattice."""
    if len(coords) <= limit:
        return coords
    x, z = zip(*coords)
    x0, z0 = min(x), min(z)
    width, depth = max(x) - x0 + 1, max(z) - z0 + 1
    step_x = step_z = 1
    while True:
        if width * step_z >= depth * step_x:
            step_x *= 2
        else:
            step_z *= 2
        layout = [((a - x0) // step_x, (b - z0) // step_z) for a, b in coords]
        if len(set(layout)) <= limit:
            return layout


def section_count(tiles: list[dict]) -> int:
    """The same layout the paired HKT will use, before assigning face data."""
    if len(tiles) <= nvmd.MAX_SECTIONS:
        return len(tiles)
    return len(set(_layout([(t['tx'], t['tz']) for t in tiles], nvmd.MAX_SECTIONS)))


def compact_sections(tiled: TiledNavMesh, limit: int = nvmd.MAX_SECTIONS) -> TiledNavMesh:
    """Coalesce neighbouring sections without rasterising or simplifying anything.

    Face loops and cluster membership stay as baked. A portal that becomes
    internal is a pair of reciprocal edges sharing *only* its matched endpoints.
    Separate floors with coincident vertices must not become connected.
    """
    limit = nvmd.check_sections(limit)
    sections = tiled.sections
    if len(sections) <= limit:
        return tiled
    groups: dict[tuple[int, int], list[int]] = {}
    for i, key in enumerate(_layout([(s.tx, s.tz) for s in sections], limit)):
        groups.setdefault(key, []).append(i)
    # Original section -> destination section, face, edge and cluster bases.
    bases = {}
    for k, members in enumerate(groups.values()):
        nf = ne = nc = 0
        for i in members:
            bases[i] = _SectionBase(k, nf, ne, nc)
            nf += sections[i].nfaces
            ne += len(sections[i].edge_a)
            nc += len(sections[i].centres)
        if nf > 32768 or nc > 32768 or ne >= 1 << 22:
            raise ValueError(f'packed navigation section {k} exceeds Havok face, edge or cluster capacity')

    result = TiledNavMesh([])
    portals: list[list[tuple[int, int]]] = [[] for _ in groups]
    contacts: list[list[tuple[int, int]]] = [[] for _ in groups]
    for (a, b), pairs in tiled.mesh_connections.items():
        ka, fa, ea, _ = bases[a]
        kb, fb, eb, _ = bases[b]
        for f, e, g, h in pairs:
            if ka == kb:
                portals[ka].append((e + ea, h + eb))
            elif ka < kb:
                result.mesh_connections.setdefault((ka, kb), []).append((f + fa, e + ea, g + fb, h + eb))
            else:
                result.mesh_connections.setdefault((kb, ka), []).append((g + fb, h + eb, f + fa, e + ea))
    for (a, b), pairs in tiled.graph_connections.items():
        ka, _, _, ca = bases[a]
        kb, _, _, cb = bases[b]
        for left, right, cost in pairs:
            u, v = left + ca, right + cb
            if ka == kb:
                contacts[ka].extend(((u, v), (v, u)))
            elif ka < kb:
                result.graph_connections.setdefault((ka, kb), []).append((u, v, cost))
            else:
                result.graph_connections.setdefault((kb, ka), []).append((v, u, cost))

    for k, ((tx, tz), members) in enumerate(groups.items()):
        group = [sections[i] for i in members]
        offsets = [bases[i] for i in members]
        vertices = np.concatenate([s.vertices for s in group])
        vb = np.cumsum([0] + [len(s.vertices) for s in group[:-1]], dtype='<i4')
        starts = np.concatenate([s.poly_starts + p.edge for s, p in zip(group, offsets)])
        counts = np.concatenate([s.poly_nverts for s in group])
        a = np.concatenate([s.edge_a + base for s, base in zip(group, vb)])
        b = np.concatenate([s.edge_b + base for s, base in zip(group, vb)])
        faces = np.concatenate([s.edge_face + p.face for s, p in zip(group, offsets)])
        opp = np.concatenate([np.where(s.opposite >= 0, s.opposite + p.edge, -1) for s, p in zip(group, offsets)])
        cluster = np.concatenate([s.cluster.astype('<i4') + p.cluster for s, p in zip(group, offsets)]).astype('<i2')
        centres = np.concatenate([s.centres for s in group])
        links = np.concatenate([s.links + p.cluster for s, p in zip(group, offsets)] +
                               [np.asarray(contacts[k], dtype='<i4').reshape(-1, 2)])
        if len(links):
            links = links[np.lexsort((links[:, 1], links[:, 0]))]
        data = None
        if any(s.face_data is not None for s in group):
            data = np.concatenate([s.face_data if s.face_data is not None else np.ones(s.nfaces, dtype='<i4')
                                   for s in group])
        if portals[k]:
            parent = np.arange(len(vertices), dtype='<i4')

            def root(i):
                while parent[i] != i:
                    i = parent[i]
                return i

            for left, right in portals[k]:
                if opp[left] != -1 or opp[right] != -1:
                    raise ValueError('navigation portal was already connected')
                opp[left], opp[right] = right, left
                for u, v in ((a[left], b[right]), (b[left], a[right])):
                    if not np.array_equal(vertices[u], vertices[v]):
                        raise ValueError('navigation portal endpoints differ after stitching')
                    parent[root(v)] = root(u)
            while not np.array_equal(parent, parent[parent]):
                parent = parent[parent]
            keep, remap = np.unique(parent, return_inverse=True)
            vertices = vertices[keep]
            a, b = remap[a].astype('<i4'), remap[b].astype('<i4')
        result.sections.append(Section(tx, tz, vertices, starts, counts, a, b, faces, opp, cluster, centres, links,
                                       vertices.min(axis=0), vertices.max(axis=0), data))
    return result


def assemble_tiles(tiles: list[dict], cfg: BakeConfig) -> TiledNavMesh:
    """The baker's tiles (_parse_nvbk: verts, polys, tx, tz, bmin, bmax) stitched across their shared borders into
    sections and their streamingSet connections."""
    # every pair split, then the faces divided, then every pair matched, then the matched vertices snapped (each step changes what the next one's edges and
    # vertices are)
    pairs, plane_tol, climb_tol = split_borders(tiles, cfg)
    for tile in tiles:      # only now: a wide face takes a point from every face across the tile's side, hundreds along a town
        divide(tile)
    raw_matches: dict[tuple[int, int], list[tuple[int, int, int, int]]] = {}
    joined: list[tuple[int, int, int, int, int, float]] = []
    for a, b, axis, plane_val in pairs:
        m, ends = _match_tile_pair(tiles[a], tiles[b], axis, plane_val, plane_tol, climb_tol)
        if m:
            raw_matches[(a, b)] = m
            joined += [(a, u, b, v, axis, plane_val) for u, v in ends]
    _snap_matched(tiles, joined)

    sections = [_finalize_section(tile) for tile in tiles]

    # Convert local edge positions to flat edge indices and build cross-section graph links.
    mesh_connections: dict[tuple[int, int], list[tuple[int, int, int, int]]] = {}
    graph_connections: dict[tuple[int, int], list[tuple[int, int, float]]] = {}
    for (a_sec, b_sec), pairs in sorted(raw_matches.items()):
        sa, sb = sections[a_sec], sections[b_sec]
        mconns: list[tuple[int, int, int, int]] = []
        gset: set[tuple[int, int]] = set()
        for fa, ja, fb, jb in pairs:
            ae = int(sa.poly_starts[fa]) + ja
            be = int(sb.poly_starts[fb]) + jb
            # Only connect open boundary edges (not already paired internally).
            if sa.opposite[ae] == -1 and sb.opposite[be] == -1:
                mconns.append((fa, ae, fb, be))
                gset.add((int(sa.cluster[fa]), int(sb.cluster[fb])))
        if mconns:
            mesh_connections[(a_sec, b_sec)] = mconns
            gconns = []
            for ca, cb in sorted(gset):
                dist = float(np.linalg.norm(sa.centres[ca] - sb.centres[cb]))
                gconns.append((ca, cb, dist))
            graph_connections[(a_sec, b_sec)] = gconns

    return compact_sections(TiledNavMesh(sections=sections, mesh_connections=mesh_connections,
                                         graph_connections=graph_connections))


def scene_triangles(scene) -> tuple[np.ndarray, np.ndarray]:
    """Gather all world-space collision triangles from a map_import.Scene (ground + obstacles)."""
    parts_v: list[np.ndarray] = []
    parts_t: list[np.ndarray] = []
    v_offset = 0

    if scene.ground is not None:
        g = scene.ground
        h = np.asarray(g.heights, dtype=np.float32)
        rows, cols = h.shape
        xs = g.x0 + np.arange(cols, dtype=np.float32) * g.step
        zs = g.z0 + np.arange(rows, dtype=np.float32) * g.step
        gx, gz = np.meshgrid(xs, zs)
        gv = np.column_stack((gx.ravel(), h.ravel(), gz.ravel())).astype(np.float32)
        rr, cc = np.meshgrid(np.arange(rows - 1, dtype=np.int32), np.arange(cols - 1, dtype=np.int32), indexing='ij')
        a = (rr * cols + cc).ravel()
        gt = np.stack([a, a + cols, a + cols + 1, a, a + cols + 1, a + 1], axis=1).reshape(-1, 3)
        parts_v.append(gv)
        parts_t.append(gt)
        v_offset += len(gv)

    for tri in scene.placed_obstacles():
        t_arr = np.asarray(tri, dtype=np.float32).reshape(-1, 3, 3)
        if not len(t_arr):
            continue
        nv = len(t_arr) * 3
        parts_v.append(t_arr.reshape(nv, 3))
        parts_t.append(np.arange(v_offset, v_offset + nv, dtype=np.int32).reshape(-1, 3))
        v_offset += nv

    if not parts_v:
        raise ValueError('scene has no geometry to bake')
    return np.concatenate(parts_v, axis=0), np.concatenate(parts_t, axis=0)


def bake_scene(scene, large: bool = False, config: BakeConfig | None = None) -> TiledNavMesh:
    """Bake a full 3D multi-section NavMesh from a map_import.Scene."""
    verts, tris = scene_triangles(scene)
    return bake_triangles(verts, tris, large=large, config=config)


def map_triangles(mac_bytes: bytes, mad_bytes: bytes, *, blockers: set[int] | None = None) -> tuple[np.ndarray, np.ndarray]:
    """Extract all placed world-space collision triangles from an EDF6 .MAC + .MAD pair."""
    import bigmap
    import map_underlay

    if blockers is None:
        placements = map_underlay.MapLookup.from_mac(mac_bytes).placements
    else:
        # A few MOSB names are also MAD body names. A destructible footprint
        # baked into the floor as a static obstacle could never open again.
        mb = bigmap.MapB(bigmap.Marc.parse(mac_bytes).get('map.mapb'))
        placements = {}
        for i in range(mb.rec_n):
            at = mb.rec_off + i * bigmap.REC
            if i in blockers or struct.unpack_from('<i', mb.raw, at + map_underlay.FAR_ONLY)[0]:
                continue
            stem = mb.def_name(mb.def_index(i)).lower().rpartition('.')[0]
            placements.setdefault(stem, []).append((mb.pos(i), struct.unpack_from('<3f', mb.raw, at + 0x10)))
    mad = bigmap.Marc.parse(mad_bytes)
    shapes = map_underlay.Shapes(mad.get('collision.hkt'))

    parts: list[np.ndarray] = []
    for k, (bname, *_rest) in enumerate(shapes.bodies):
        model = bname.split('.', 1)[0].lower()
        placed = placements.get(model)
        if not placed:
            continue
        tri, _ = shapes.body(k)
        if not len(tri):
            continue
        tri32 = np.asarray(tri, dtype=np.float32)
        for pos, rot in placed:
            rmat = map_underlay._rotation(rot).astype(np.float32)
            pvec = np.asarray(pos, dtype=np.float32)
            parts.append(tri32 @ rmat.T + pvec)

    # Underground corridors can consist entirely of type 3 MOSB composites.
    # Their placed sub-bodies are named in MAPO, not after the MAPB model.
    import nav_buildings
    parts.extend(nav_buildings.static_triangles(mac_bytes, mad_bytes))
    if not parts:
        raise ValueError('no placed collision bodies found in MAC/MAD')
    all_tris = np.concatenate(parts, axis=0)
    verts = all_tris.reshape(-1, 3)
    tris = np.arange(len(verts), dtype=np.int32).reshape(-1, 3)
    return verts, tris


def bake_map(mac_bytes: bytes, mad_bytes: bytes, *, large: bool = False, config: BakeConfig | None = None) -> TiledNavMesh:
    """Rebake a full 3D multi-section NavMesh directly from an EDF6 .MAC + .MAD pair."""
    verts, tris = map_triangles(mac_bytes, mad_bytes)
    return bake_triangles(verts, tris, large=large, config=config)


def export_obj(nav: TiledNavMesh | Mesh, path: str) -> None:
    """Export a NavMesh to Wavefront OBJ for visual inspection in Blender or any 3D viewer."""
    tiled = _mesh_to_tiled(nav) if isinstance(nav, Mesh) else nav
    with open(path, 'w', encoding='utf-8') as f:
        v_base = 1
        for si, sec in enumerate(tiled.sections):
            f.write(f'g section_{si}_t{sec.tx}_{sec.tz}\n')
            for vx, vy, vz in sec.vertices:
                f.write(f'v {vx:.4f} {vy:.4f} {vz:.4f}\n')
            for fi in range(sec.nfaces):
                st = int(sec.poly_starts[fi])
                k = int(sec.poly_nverts[fi])
                idxs = ' '.join(str(int(sec.edge_a[st + j]) + v_base) for j in range(k))
                f.write(f'f {idxs}\n')
            v_base += len(sec.vertices)


# ----------------------------------------------------------------------------- Havok BVH & HKT Serializer

def _decode_boxes(low, high, codes):
    """hkshape.decode_box of many: the boxes (N, 3) under their parents'."""
    a, c = (codes >> 4).astype(np.float64), (codes & 15).astype(np.float64)
    size = high - low
    return low + a * a / 226.0 * size, high - c * c / 226.0 * size


def tree6(boxes):
    """Aabb6BytesCodec BVH of the faces. Branch payload = offset of right child / 2, leaves carry face indices.
    A level at a time: hkshape.encode_box / decode_box on all its nodes at once, in their very precision."""
    margin = 1e-3                                                         # hkshape.encode_box's
    centres = boxes.mean(axis=1)
    domain = np.stack([boxes[:, 0].min(axis=0), boxes[:, 1].max(axis=0)])
    data = np.zeros((2 * len(boxes) - 1, 6), np.uint8)
    ids, count, place = np.arange(len(boxes)), np.array([len(boxes)]), np.array([0])     # the level's nodes: their faces end to end
    low, high = domain[:1], domain[1:]
    while len(count):
        start = np.cumsum(count) - count
        lo, hi = np.minimum.reduceat(boxes[ids, 0], start), np.maximum.reduceat(boxes[ids, 1], start)
        p0, p1 = low.astype(np.float64), high.astype(np.float64)
        size = p1 - p0
        flat = size <= 0
        codes = np.zeros((len(count), 3), np.uint8)
        with np.errstate(divide='ignore', invalid='ignore'):
            for shift, edge, base, sign in ((4, lo - margin, p0, 1.0), (0, hi + margin, p1, -1.0)):
                base32, size32 = base.astype(edge.dtype), size.astype(edge.dtype)
                room = ((edge - base32) if sign > 0 else (base32 - edge)) / size32 * edge.dtype.type(226.0)
                q = np.minimum(15.0, np.floor(np.sqrt(np.where(room > 0, room, 0).astype(np.float64))))
                q[flat] = 0
                while True:
                    at = (base + sign * (q * q / 226.0 * size)).astype(edge.dtype)
                    over = (q > 0) & ((at > edge) if sign > 0 else (at < edge))
                    if not over.any():
                        break
                    q[over] -= 1
                codes |= q.astype(np.uint8) << shift
        split = count // 2
        value = np.where(split > 0, split, ids[start])
        data[place, :3] = codes
        data[place, 3] = np.where(split > 0, 0x80, 0) | (value >> 16)
        data[place, 4], data[place, 5] = value & 255, value >> 8 & 255
        branch = split > 0
        axis = np.repeat((hi - lo).argmax(axis=1), count)
        inside = np.repeat(branch, count)
        node = np.repeat(np.arange(len(count)), count)[inside]
        ids, axis = ids[inside], axis[inside]
        ids = ids[np.lexsort((centres[ids, axis], node))]
        low, high = (np.repeat(v[branch], 2, axis=0) for v in _decode_boxes(low, high, codes))
        half, whole, place = split[branch], count[branch], place[branch]
        count = np.stack([half, whole - half], 1).ravel()
        place = np.stack([place + 1, place + 2 * half], 1).ravel()
    return domain, data.tobytes()


def _float_to_half16(val: float) -> int:
    return int(np.array([val], dtype='<f4').view('<u4')[0] >> 16)


def _populate_section(tf, nav, graph, sec: Section, old_margin: tuple[np.ndarray, np.ndarray, float, float]) -> None:
    def array(owner, member, type_name, values):
        b = values if isinstance(values, bytes) else values.tobytes()
        ty = tf.types.get(type_name)
        owner[member].set_target(tf.new(ty, len(b)//ty.eff_size, b) if b else None)

    def vectors(values):
        return np.column_stack((values, np.zeros(len(values), dtype='<f4'))).astype('<f4')

    nf = sec.nfaces
    ne = len(sec.edge_a)
    face = np.zeros(nf, dtype=[('start', '<i4'), ('user', '<i4'), ('n', '<i2'), ('nu', '<i2'), ('c', '<i2'), ('pad', '<u2')])
    face['start'] = sec.poly_starts
    face['user'] = -1
    face['n'] = sec.poly_nverts
    face['c'] = sec.cluster
    opp_face = np.where(sec.opposite >= 0, sec.edge_face[np.maximum(sec.opposite, 0)], -1).astype('<i4')
    edge = np.column_stack((sec.edge_a, sec.edge_b, sec.opposite, opp_face, np.full(ne, 4, dtype='<i4'))).astype('<i4')

    array(nav, 'faces', 'hkaiNavMesh::Face', face)
    array(nav, 'edges', 'hkaiNavMesh::Edge', edge)
    array(nav, 'vertices', 'hkVector4', vectors(sec.vertices))
    nav['faceDataStriding'].set_int(1)
    nav['edgeDataStriding'].set_int(1)
    array(nav, 'faceData', 'hkInt32', sec.face_data if sec.face_data is not None else np.ones(nf, dtype='<i4'))
    array(nav, 'edgeData', 'hkInt32', np.zeros(ne, dtype='<i4'))
    nav['streamingSets'].set_target(None)
    graph['streamingSets'].set_target(None)

    nc = len(sec.centres)
    array(graph, 'positions', 'hkVector4', vectors(sec.centres))
    if len(sec.links):
        counts = np.bincount(sec.links[:, 0], minlength=nc)
        lengths = np.linalg.norm(sec.centres[sec.links[:, 0]] - sec.centres[sec.links[:, 1]], axis=1).astype('<f4')
        gedge = np.zeros(len(lengths), dtype=[('cost', '<u2'), ('flags', '<u2'), ('target', '<i4')])
        gedge['cost'] = lengths.view('<u4') >> 16
        gedge['target'] = sec.links[:, 1]
    else:
        counts = np.zeros(nc, dtype=np.int64)
        gedge = np.zeros(0, dtype=[('cost', '<u2'), ('flags', '<u2'), ('target', '<i4')])
    array(graph, 'nodes', 'hkaiDirectedGraphExplicitCost::Node',
          np.column_stack((counts.cumsum() - counts, counts)).astype('<i4'))
    array(graph, 'edges', 'hkaiDirectedGraphExplicitCost::Edge', gedge)
    for field_name in ('nodeData', 'edgeData'):
        graph[field_name].set_target(None)
        graph[field_name + 'Striding'].set_int(0)

    # Per-face AABBs for arbitrary convex polygons.
    boxes = np.empty((nf, 2, 3), dtype='<f4')
    for fi in range(nf):
        st = int(sec.poly_starts[fi])
        k = int(sec.poly_nverts[fi])
        pts = sec.vertices[sec.edge_a[st:st + k]]
        boxes[fi, 0] = pts.min(axis=0)
        boxes[fi, 1] = pts.max(axis=0)
    domain, nodes = tree6(boxes)
    tree = nav['cachedFaceIterator'].target.value['tree'].target.value['treePtr'].target.value['tree']
    array(tree, 'nodes', 'hkcdCompressedAabbCodecs::Aabb6BytesCodec', nodes)
    nav['clearanceCacheSeedingDataSet'].set_target(None)

    margin_min, margin_max, w_min, w_max = old_margin
    nav['aabb']['min'].set_vec([*(domain[0] - margin_min), w_min])
    nav['aabb']['max'].set_vec([*(domain[1] + margin_max), w_max])
    tree['domain']['min'].set_vec([*domain[0], 0.0])
    tree['domain']['max'].set_vec([*domain[1], 0.0])


def hkt(template: bytes, mesh: Mesh | TiledNavMesh) -> bytes:
    """Write one or more named NavMeshK / GraphK pairs with streamingSets in the donor's Havok type table."""
    import hkfile

    tiled = _mesh_to_tiled(mesh) if isinstance(mesh, Mesh) else mesh
    n_sec = len(tiled.sections)
    nvmd.check_sections(n_sec)

    tf = hkfile.read(template)
    variants = tf.root.value['namedVariants']
    original = variants.target
    if original is None or original.count < 3 or [original[i]['name'].target.text() for i in range(3)] != [
            'NavMesh0', 'Graph0', 'Mediator0']:
        raise ValueError('unsupported Havok navigation template')
    if original[2]['variant'].target is not None:
        raise ValueError('unsupported Havok template with an external query mediator')

    proto_nav_blk = original[0]['variant'].target
    proto_graph_blk = original[1]['variant'].target
    proto_nav = proto_nav_blk.value
    proto_tree = proto_nav['cachedFaceIterator'].target.value['tree'].target.value['treePtr'].target.value['tree']
    old_min = proto_nav['aabb']['min'].vec()
    old_max = proto_nav['aabb']['max'].vec()
    old_smin = proto_tree['domain']['min'].vec()
    old_smax = proto_tree['domain']['max'].vec()
    old_margin = (
        np.maximum(0.0, np.asarray(old_smin[:3]) - np.asarray(old_min[:3])),
        np.maximum(0.0, np.asarray(old_max[:3]) - np.asarray(old_smax[:3])),
        float(old_min[3]),
        float(old_max[3]),
    )

    # Clear donor streamingSets on the prototypes before cloning so clones stay lightweight.
    proto_nav['streamingSets'].set_target(None)
    proto_graph_blk.value['streamingSets'].set_target(None)

    nav_class = original[0]['className'].target
    graph_class = original[1]['className'].target
    med_class = original[2]['className'].target

    keep = original.resized(3 * n_sec)
    variants.set_target(keep)

    nav_objs = []
    graph_objs = []
    for k, sec in enumerate(tiled.sections):
        nav_blk = proto_nav_blk if k == 0 else hkfile.clone(proto_nav_blk)
        graph_blk = proto_graph_blk if k == 0 else hkfile.clone(proto_graph_blk)
        base = 3 * k
        keep[base + 0]['name'].set_target(tf.string(f'NavMesh{k}'))
        keep[base + 0]['className'].set_target(nav_class)
        keep[base + 0]['variant'].set_target(nav_blk)
        keep[base + 1]['name'].set_target(tf.string(f'Graph{k}'))
        keep[base + 1]['className'].set_target(graph_class)
        keep[base + 1]['variant'].set_target(graph_blk)
        keep[base + 2]['name'].set_target(tf.string(f'Mediator{k}'))
        keep[base + 2]['className'].set_target(med_class)
        keep[base + 2]['variant'].set_target(None)
        _populate_section(tf, nav_blk.value, graph_blk.value, sec, old_margin)
        nav_objs.append(nav_blk.value)
        graph_objs.append(graph_blk.value)

    # Wire cross-section hkaiStreamingSet objects (shared between section A side=0 and section B side=1).
    nav_ann: list[list[tuple[int, object]]] = [[] for _ in range(n_sec)]
    graph_ann: list[list[tuple[int, object]]] = [[] for _ in range(n_sec)]

    for (a_sec, b_sec), conns in sorted(tiled.mesh_connections.items()):
        if not conns:
            continue
        sa, sb = tiled.sections[a_sec], tiled.sections[b_sec]
        ss_blk = tf.new('hkaiStreamingSet', 1)
        ss = ss_blk.value
        ss['aSectionUid'].set_int(a_sec)
        ss['bSectionUid'].set_int(b_sec)

        mc_arr = np.zeros(len(conns), dtype=[('af', '<u4'), ('ae', '<u4'), ('bf', '<u4'), ('be', '<u4')])
        aa_arr = np.zeros((len(conns), 8), dtype='<f4')
        ba_arr = np.zeros((len(conns), 8), dtype='<f4')
        for idx, (af, ae, bf, be) in enumerate(conns):
            mc_arr[idx] = (af, ae, bf, be)
            pa0, pa1 = sa.vertices[sa.edge_a[ae]], sa.vertices[sa.edge_b[ae]]
            pb0, pb1 = sb.vertices[sb.edge_a[be]], sb.vertices[sb.edge_b[be]]
            aa_arr[idx, :3] = np.minimum(pa0, pa1)
            aa_arr[idx, 4:7] = np.maximum(pa0, pa1)
            ba_arr[idx, :3] = np.minimum(pb0, pb1)
            ba_arr[idx, 4:7] = np.maximum(pb0, pb1)

        ss['meshConnections'].set_target(tf.new('hkaiStreamingSet::NavMeshConnection', len(conns), mc_arr.tobytes()))
        ss['aConnectionAabbs'].set_target(tf.new('hkAabb', len(conns), aa_arr.tobytes()))
        ss['bConnectionAabbs'].set_target(tf.new('hkAabb', len(conns), ba_arr.tobytes()))
        nav_ann[a_sec].append((0, ss_blk))
        nav_ann[b_sec].append((1, ss_blk))

    for (a_sec, b_sec), gconns in sorted(tiled.graph_connections.items()):
        if not gconns:
            continue
        gss_blk = tf.new('hkaiStreamingSet', 1)
        gss = gss_blk.value
        gss['aSectionUid'].set_int(a_sec)
        gss['bSectionUid'].set_int(b_sec)

        gc_arr = np.zeros(len(gconns), dtype=[
            ('an', '<i4'), ('bn', '<i4'), ('ad', '<u4'), ('bd', '<u4'), ('ac', '<u2'), ('bc', '<u2'),
        ])
        for idx, (an, bn, dist) in enumerate(gconns):
            h16 = _float_to_half16(dist)
            gc_arr[idx] = (an, bn, 0, 0, h16, h16)
        gss['graphConnections'].set_target(tf.new('hkaiStreamingSet::GraphConnection', len(gconns), gc_arr.tobytes()))
        graph_ann[a_sec].append((0, gss_blk))
        graph_ann[b_sec].append((1, gss_blk))

    for k in range(n_sec):
        if nav_ann[k]:
            ann_blk = tf.new('hkaiAnnotatedStreamingSet', len(nav_ann[k]))
            for j, (side, ss_blk) in enumerate(nav_ann[k]):
                ann_blk[j]['side'].set_int(side)
                ann_blk[j]['streamingSet'].set_target(ss_blk)
            nav_objs[k]['streamingSets'].set_target(ann_blk)
        if graph_ann[k]:
            gann_blk = tf.new('hkaiAnnotatedStreamingSet', len(graph_ann[k]))
            for j, (side, gss_blk) in enumerate(graph_ann[k]):
                gann_blk[j]['side'].set_int(side)
                gann_blk[j]['streamingSet'].set_target(gss_blk)
            graph_objs[k]['streamingSets'].set_target(gann_blk)

    return tf.write()


def verify(blob: bytes) -> int:
    """Read serialized single- or multi-section geometry, cluster graphs, BVHs, and streamingSets back."""
    import hkfile

    tf = hkfile.read(blob)
    variants = tf.root.value['namedVariants'].target
    if variants is None or variants.count < 3 or variants.count % 3 != 0:
        raise ValueError('navigation file must contain 3*N named variants (NavMesh/Graph/Mediator)')
    n_sec = nvmd.check_sections(variants.count // 3)

    sec_verts: list[np.ndarray] = []
    sec_edges: list[np.ndarray] = []
    sec_faces: list[np.ndarray] = []
    sec_nnodes: list[int] = []
    total_faces = 0

    for k in range(n_sec):
        names = [variants[3 * k + j]['name'].target.text() for j in range(3)]
        if names != [f'NavMesh{k}', f'Graph{k}', f'Mediator{k}']:
            raise ValueError(f'unexpected section {k} variant names: {names}')
        nav = variants[3 * k + 0]['variant'].target.value
        graph = variants[3 * k + 1]['variant'].target.value
        if variants[3 * k + 2]['variant'].target is not None:
            raise ValueError(f'section {k} has unexpected external mediator')
        if nav['clearanceCacheSeedingDataSet'].target:
            raise ValueError(f'section {k} retains donor clearance cache')

        vs = np.frombuffer(nav['vertices'].target.data, '<f4').reshape(-1, 4)[:, :3]
        f = np.frombuffer(nav['faces'].target.data, '<i4').reshape(-1, 4)
        es = np.frombuffer(nav['edges'].target.data, '<i4').reshape(-1, 5)
        n = len(f)
        if not n:
            raise ValueError(f'section {k} has no faces')
        starts = f[:, 0]
        counts = f[:, 2] & 0xffff
        if np.any(counts < 3) or int(counts.sum()) != len(es):
            raise ValueError(f'section {k} invalid navigation face ranges')
        expected_starts = np.cumsum(counts) - counts
        if not np.array_equal(starts, expected_starts):
            raise ValueError(f'section {k} non-contiguous face edge starts')

        edge_face = np.repeat(np.arange(n, dtype='<i4'), counts)
        if np.any(es[:, :2] < 0) or np.any(es[:, :2] >= len(vs)):
            raise ValueError(f'section {k} vertex index out of range')
        # Use double precision: a narrow urban lot may be kilometres from the origin.
        a, b = (vs[es[:, i]].astype(np.float64) for i in (0, 1))
        areas = np.add.reduceat(a[:, 2]*b[:, 0] - a[:, 0]*b[:, 2], starts)
        if not np.isfinite(vs).all() or not np.all(areas > 0) or np.any(np.sum((a-b)**2, axis=1) < 0.0002**2):
            raise ValueError(f'section {k} collapsed edge or non-positive navigation face')
        # Every face's edge loop must close: edge[j].b == edge[(j+1)%k].a.
        after = np.roll(es[:, 0], -1)
        after[starts + counts - 1] = es[starts, 0]
        if len(open_ := np.flatnonzero(es[:, 1] != after)):
            raise ValueError(f'section {k} face {edge_face[open_[0]]} loop is open')

        op = es[:, 2]
        interior = np.flatnonzero(op != -1)
        if len(interior):
            if (np.any(op[interior] < 0) or np.any(op[interior] >= len(es))
                    or not np.array_equal(es[interior, 3], edge_face[op[interior]])
                    or not np.array_equal(op[op[interior]], interior)
                    or not np.array_equal(es[interior, :2], es[op[interior], :2][:, ::-1])):
                raise ValueError(f'section {k} navigation edges are not reciprocal')
        if np.any(es[op == -1, 3] != -1):
            raise ValueError(f'section {k} boundary edge has non -1 opposite face')

        cluster = f[:, 3] & 0xffff
        graph_nodes = np.frombuffer(graph['nodes'].target.data, '<i4').reshape(-1, 2)
        if np.any(cluster >= len(graph_nodes)) or graph['positions'].count != len(graph_nodes):
            raise ValueError(f'section {k} invalid navigation cluster')
        edges_blk = graph['edges'].target
        targets = np.frombuffer(edges_blk.data, '<i4').reshape(-1, 2)[:, 1] if edges_blk else np.zeros(0, dtype='<i4')
        if (np.any(graph_nodes[:, 1] < 0)
                or not np.array_equal(graph_nodes[:, 0], graph_nodes[:, 1].cumsum() - graph_nodes[:, 1])
                or int(graph_nodes[:, 1].sum()) != len(targets)):
            raise ValueError(f'section {k} invalid navigation graph edge ranges')
        across = set(zip(cluster[edge_face[interior]], cluster[edge_face[op[interior]]]))
        expected_links = {(a, b) for a, b in across if a != b}
        actual_links = set(zip(np.repeat(np.arange(len(graph_nodes)), graph_nodes[:, 1]), targets))
        if expected_links != actual_links:
            raise ValueError(f'section {k} cluster links disagree with face adjacency')

        tree = nav['cachedFaceIterator'].target.value['tree'].target.value['treePtr'].target.value['tree']
        nodes = tree['nodes'].target
        if not nodes or nodes.count != 2 * n - 1:
            raise ValueError(f'section {k} wrong navigation BVH size')
        dom = np.array([tree['domain'][key].vec(3) for key in ('min', 'max')])
        raw = np.frombuffer(nodes.data, np.uint8).reshape(-1, 6)
        corners = vs[es[:, 0]]
        face_lo, face_hi = np.minimum.reduceat(corners, starts), np.maximum.reduceat(corners, starts)
        reached = np.zeros(n, np.int64)
        at, low, high = np.array([0]), dom[:1], dom[1:]
        while len(at):                                                    # a level of the tree at a time
            if np.any(at >= nodes.count):
                raise ValueError(f'section {k} invalid BVH child')
            low, high = _decode_boxes(low, high, raw[at, :3])
            branch = raw[at, 3] >= 128
            payload = (raw[at, 3].astype(np.int64) & 127) << 16 | raw[at, 5].astype(np.int64) << 8 | raw[at, 4]
            if np.any(payload[branch] == 0):
                raise ValueError(f'section {k} invalid BVH branch')
            faces = payload[~branch]
            if np.any(faces >= n):
                raise ValueError(f'section {k} invalid BVH face')
            np.add.at(reached, faces, 1)
            if np.any(reached > 1):
                raise ValueError(f'section {k} invalid BVH face')
            missed = np.any((face_lo[faces] < low[~branch] - 1e-4) | (face_hi[faces] > high[~branch] + 1e-4), axis=1)
            if missed.any():
                raise ValueError(f'section {k} navigation BVH misses its face {faces[missed][0]}')
            at = np.stack([at[branch] + 1, at[branch] + 2 * payload[branch]], 1).ravel()
            low, high = np.repeat(low[branch], 2, axis=0), np.repeat(high[branch], 2, axis=0)
        if not reached.all():
            raise ValueError(f'section {k} missing navigation BVH faces')

        sec_verts.append(vs)
        sec_edges.append(es)
        sec_faces.append(f)
        sec_nnodes.append(len(graph_nodes))
        total_faces += n

    # Verify streamingSets on multi-section files (and ensure 1-section files have none).
    for k in range(n_sec):
        nav = variants[3 * k + 0]['variant'].target.value
        graph = variants[3 * k + 1]['variant'].target.value
        ss_arr = nav['streamingSets'].target
        if n_sec == 1 and ss_arr and ss_arr.count:
            raise ValueError('single-section navigation retains streamingSets')
        if ss_arr:
            for j in range(ss_arr.count):
                side = ss_arr[j]['side'].int()
                s = ss_arr[j]['streamingSet'].target.value
                au, bu = s['aSectionUid'].int(), s['bSectionUid'].int()
                if not (0 <= au < n_sec and 0 <= bu < n_sec and au != bu):
                    raise ValueError(f'section {k} streamingSet invalid UIDs ({au}, {bu})')
                if (side == 0 and au != k) or (side == 1 and bu != k) or side not in (0, 1):
                    raise ValueError(f'section {k} streamingSet side mismatch')
                if side == 0:
                    mc = s['meshConnections'].target
                    aa = s['aConnectionAabbs'].target
                    ba = s['bConnectionAabbs'].target
                    if not mc or not aa or not ba or not (mc.count == aa.count == ba.count):
                        raise ValueError(f'section {k} streamingSet missing meshConnections or AABBs')
                    for ci in range(mc.count):
                        af = mc[ci]['aFaceEdgeIndex']['faceIndex'].int()
                        ae = mc[ci]['aFaceEdgeIndex']['edgeIndex'].int()
                        bf = mc[ci]['bFaceEdgeIndex']['faceIndex'].int()
                        be = mc[ci]['bFaceEdgeIndex']['edgeIndex'].int()
                        if af >= len(sec_faces[au]) or ae >= len(sec_edges[au]):
                            raise ValueError(f'streamingSet ({au},{bu}) A index out of range')
                        if bf >= len(sec_faces[bu]) or be >= len(sec_edges[bu]):
                            raise ValueError(f'streamingSet ({au},{bu}) B index out of range')
                        pa0, pa1 = sec_verts[au][sec_edges[au][ae, 0]], sec_verts[au][sec_edges[au][ae, 1]]
                        pb0, pb1 = sec_verts[bu][sec_edges[bu][be, 0]], sec_verts[bu][sec_edges[bu][be, 1]]
                        if np.linalg.norm(pa0 - pb1) > 1e-2 or np.linalg.norm(pa1 - pb0) > 1e-2:
                            raise ValueError(f'streamingSet ({au},{bu}) connection {ci} vertices mismatch')
        gss_arr = graph['streamingSets'].target
        if n_sec == 1 and gss_arr and gss_arr.count:
            raise ValueError('single-section graph retains streamingSets')
        if gss_arr:
            for j in range(gss_arr.count):
                side = gss_arr[j]['side'].int()
                s = gss_arr[j]['streamingSet'].target.value
                au, bu = s['aSectionUid'].int(), s['bSectionUid'].int()
                if (side == 0 and au != k) or (side == 1 and bu != k) or side not in (0, 1):
                    raise ValueError(f'section {k} graph streamingSet side mismatch')
                if side == 0:
                    gc = s['graphConnections'].target
                    if not gc:
                        raise ValueError(f'section {k} graph streamingSet empty')
                    for ci in range(gc.count):
                        an = gc[ci]['aNodeIndex'].int()
                        bn = gc[ci]['bNodeIndex'].int()
                        if not (0 <= an < sec_nnodes[au] and 0 <= bn < sec_nnodes[bu]):
                            raise ValueError(f'graph streamingSet ({au},{bu}) node index out of range')

    return total_faces


# (file stem, BakeConfig.large). EDF.dll+0x122A76 registers NAVMESH as
# world 1, +0x122ABE registers NAVMESH_H as world 0. SoldierBase and
# RouteGuide request 0. Preserve the filename and metadata pairing.
AGENT_MESHES = (('NAVMESH', True), ('NAVMESH_H', False))
NAVMESH = tuple(f'{stem}.{ext}' for stem, _ in AGENT_MESHES for ext in ('HKT', 'NVMD'))


def bake_map_navigation(mac: bytes, mad: bytes, donor: str, e6, *, max_threads: int = 3) -> dict[str, bytes]:
    """Bake the same geometry for both agent sizes, including bridges and cave floors at different Y."""
    import nav_buildings
    import nav_obstacles
    import nvmd
    buildings = nav_buildings.extract(mac, mad)
    vertices, triangles = map_triangles(mac, mad, blockers={b.record for b in buildings if b.hulls})
    # Recast's greedy polygon merge compares every remaining pair on every step.
    # A dense, wide mountain can have enormous contours. Keep its triangulation.
    dense = len(triangles) > 2_500_000 and max(np.ptp(vertices[:, 0]), np.ptp(vertices[:, 2])) > 3000
    heights = {b.record: b.height for b in buildings}
    metadata = b''

    def partition(tiles, cfg):
        nonlocal metadata
        nav_obstacles.partition(tiles, buildings, cfg.agent_radius)
        used = {int(v) for t in tiles if 'records' in t for v in np.unique(t['records']) if v >= 0}
        metadata, states = nvmd.obstacles(section_count(tiles), {i: heights[i] for i in used})
        for t in tiles:
            records = t.pop('records', None)
            if records is not None:
                t['face_data'] = np.array([states.get(int(v), 1) for v in records], dtype='<i4')

    files = {}
    for suffix, large in AGENT_MESHES:
        # Map conversions are themselves parallel. Bound each worker's concurrent Recast tiles.
        cfg = BakeConfig(large=large, max_threads=max_threads, max_verts_per_poly=3 if dense else 6)
        mesh = bake_triangles(vertices, triangles, large=large, config=cfg, partition=partition)
        hkt_bytes = hkt(e6.read(f'{donor}.{suffix}.HKT'), mesh)
        if verify(hkt_bytes) != mesh.total_faces or nvmd.verify_pair(hkt_bytes, metadata) != mesh.total_faces:
            raise ValueError(f'{suffix}: navigation face count changed during serialization')
        nvmd.validate(metadata, expected_sections=len(mesh.sections))
        files[f'{suffix}.HKT'] = hkt_bytes
        files[f'{suffix}.NVMD'] = metadata
    return files
