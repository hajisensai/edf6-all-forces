"""Phase 0 / colerr: offline measurement of map collision vs rendered terrain (no reverse engineering, no game run).

For every map: the collision.hkt in <map>.MAD (Havok 2020 tagfile, pylib/hktag.py + hkcms.py's compressed-mesh
decode, vectorised here) -> triangle count, mean edge length, open edges; then for every terrain piece (mapb def type 3,
not far-only) the render mesh (<PIECE>.FMB, else <piece>.mdb in the map's RAB) is sampled at its vertices and a vertical
ray through each vertex finds the piece's collision surface nearest to the render height: dy = render_y - collision_y
(dy > 0: the rendered ground is above the collision, units stand "sunk" into it).

Stock maps are read from the game's Chunk02.cpk only (never Mods/, which holds modified copies of some of them); mod maps
(EDF4.1 / X-Morph conversions) from Mods/MAP. Run:  py -3.12 -I tools/terrain_survey.py [MAP ...]  > out.txt
"""
from __future__ import annotations

import os
import struct
import sys
import time

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'pylib'))

import bigmap  # noqa: E402
import cpk  # noqa: E402
import crilayla  # noqa: E402
import fmb  # noqa: E402
import hkcms  # noqa: E402
import hktag  # noqa: E402
import mdb  # noqa: E402

GAME = r'D:\Steam\steamapps\common\EARTH DEFENSE FORCE 6'
MODS = os.path.join(GAME, 'Mods', 'MAP')

STOCK = ['IG_HEIGEN601', 'IG_HEIGEN507', 'IG_SANGAKU506', 'IG_TERRACEMOUNTAIN', 'IG_MOUNTAINVILLAGE',
         'NW_DANTI01', 'NW_KOUSOUBLD601']
MOD41 = ['SK_HEIGEN02', 'SK_SANGAKU01', 'NW_KASENJIKI01']
MODXM = ['XM_DLC_FRANCE', 'XM_STORY_JAPAN']
MAX_SAMPLES = 400_000
UP_NY = 0.3          # render vertices whose normal y is below this (walls, cliffs) are not "ground"
SEED = 1

_cpk: cpk.Cpk | None = None


def stock(name: str) -> bytes | None:
    global _cpk
    if _cpk is None:
        _cpk = cpk.Cpk(os.path.join(GAME, 'Chunk02.cpk'))
    e = _cpk.index.get(('MAP', name))
    if e is None:
        return None
    with open(_cpk.path, 'rb') as h:
        h.seek(_cpk.base + int(e['FileOffset']))
        d = h.read(int(e['FileSize']))
    return crilayla.decompress(d) if int(e['ExtractSize']) != int(e['FileSize']) else d


def mod(name: str) -> bytes | None:
    p = os.path.join(MODS, name)
    return open(p, 'rb').read() if os.path.isfile(p) else None


# ------------------------------------------------------------------------------------------------ collision


def quat_mat(q) -> np.ndarray:  # noqa: ANN001  (x, y, z, w)
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


DEAD = [0]


def cms_triangles(c: hkcms.Cms) -> np.ndarray:
    """hkcms.Cms.triangles, vectorised (same rules: index < numPacked = packed vertex, else shared via svi)."""
    sp = c.shared_positions()
    out = []
    for s in c.sections:
        pr = c.prims[s.first_prim:s.first_prim + s.num_prims].astype(np.int64)
        if not len(pr):
            continue
        pp = c.packed_positions(s)
        nsh = int(pr.max()) - s.num_packed + 1
        sh = sp[c.svi[s.first_shared:s.first_shared + max(nsh, 0)]] if nsh > 0 else np.zeros((0, 3))
        V = np.concatenate([pp, sh]) if len(sh) else pp
        okp = (pr < len(V)).all(1)       # (0xDE, 0xAD, 0xDE, 0xAD) = an unused primitive slot (IG_SANGAKU506: 14 of 1.5 M)
        DEAD[0] += int((~okp).sum())
        pr = pr[okp]
        a, b, cc, d = pr.T
        out.append(np.stack([V[a], V[b], V[cc]], 1))
        q = cc != d
        if q.any():
            out.append(np.stack([V[a[q]], V[cc[q]], V[d[q]]], 1))
    return np.concatenate(out) if out else np.zeros((0, 3, 3))


class Collision:
    def __init__(self, hkt: bytes) -> None:
        self.tag = t = hktag.Tag(hkt)
        self.buf = bytearray(hkt)
        self.bodies = hkcms.bodies(t)
        self.other: dict[str, int] = {}          # non-mesh shape type -> count (boxes, convex hulls ...)
        self.body_xform = 0                      # bodies with a non-identity bodyCinfo position / orientation
        B = 'hknpPhysicsSystemData::bodyCinfoWithAttachment'
        self._pos = {}
        scene = t.root_variant('hknpPhysicsSceneData')
        _, sat, ns = t.item(t.u32(scene + t.offset('hknpPhysicsSceneData', 'systemDatas')))
        bsize, o_name = t.size(B), t.offset(B, 'name')
        o_pos, o_rot = t.offset(B, 'position'), t.offset(B, 'orientation')
        for k in range(ns):
            _, sys_at, _ = t.item(t.u32(sat + 4 * k))
            bi = t.u32(sys_at + t.offset('hknpPhysicsSystemData', 'bodyCinfos'))
            if not bi:
                continue
            _, bat, nb = t.item(bi)
            for j in range(nb):
                at = bat + j * bsize
                pos = struct.unpack_from('<3f', hkt, at + o_pos)
                rot = struct.unpack_from('<4f', hkt, at + o_rot)
                self._pos[t.cstr(t.u32(at + o_name))] = (pos, rot)
        self.inst = t.size('hknpShapeInstance')
        self.io = {m: t.offset('hknpShapeInstance', m) for m in ('rotation', 'translation', 'scale', 'shape')}

    def shape_tris(self, item: int) -> np.ndarray:
        t = self.tag
        ty = t.item(item)[0]
        if ty == 'hknpCompressedMeshShape':
            return cms_triangles(hkcms.Cms(t, self.buf, item))
        if ty == 'hknpCompoundShape':
            _, at, _ = t.item(item)
            _, iat, n = t.item(t.u32(at + t.offset('hknpCompoundShape', 'instances')))
            out = []
            for k in range(n):
                ia = iat + k * self.inst
                sh = t.u32(ia + self.io['shape'])
                if not sh:
                    continue
                tri = self.shape_tris(sh)
                if not len(tri):
                    continue
                q = struct.unpack_from('<4f', self.buf, ia + self.io['rotation'])
                tr = np.array(struct.unpack_from('<3f', self.buf, ia + self.io['translation']))
                sc = np.array(struct.unpack_from('<3f', self.buf, ia + self.io['scale']))
                out.append((tri * sc) @ quat_mat(q).T + tr)
            return np.concatenate(out) if out else np.zeros((0, 3, 3))
        self.other[ty] = self.other.get(ty, 0) + 1
        return np.zeros((0, 3, 3))

    def body_tris(self, name: str) -> np.ndarray:
        tri = self.shape_tris(self.bodies[name])
        pos, rot = self._pos.get(name, ((0, 0, 0), (0, 0, 0, 1)))
        if any(abs(v) > 1e-6 for v in pos) or abs(rot[3] - 1) > 1e-6 and abs(rot[3] + 1) > 1e-6:
            self.body_xform += 1
            tri = tri @ quat_mat(rot).T + np.array(pos)
        return tri


def edge_stats(tri: np.ndarray, weld: float = 0.01, all_open: bool = False) -> dict:
    """Mean edge length, open edges (used by one triangle after welding vertices on a `weld` grid), non-manifold
    edges (> 2), and how many open edges lie on the mesh's outer XZ box (within 0.5 m)."""
    if not len(tri):
        return dict(edges=0, mean_len=0.0, open=0, open_rim=0, nonmanifold=0, inner_open=np.zeros((0, 2, 3)),
                    all_open=np.zeros((0, 2, 3)))
    e = np.stack([tri[:, [0, 1]], tri[:, [1, 2]], tri[:, [2, 0]]], 1).reshape(-1, 2, 3)
    ln = np.linalg.norm(e[:, 0] - e[:, 1], axis=1)
    q = np.round(e / weld).astype(np.int64)
    # vertex ids
    flat = q.reshape(-1, 3)
    _, vid = np.unique(flat, axis=0, return_inverse=True)
    vid = vid.reshape(-1, 2)
    vid.sort(1)
    keep = vid[:, 0] != vid[:, 1]
    k = vid[keep]
    key = k[:, 0].astype(np.int64) * (int(vid.max()) + 1) + k[:, 1]
    uk, inv, cnt = np.unique(key, return_inverse=True, return_counts=True)
    open_mask = cnt[inv] == 1
    ek = e[keep][open_mask]
    lo = tri.reshape(-1, 3).min(0)
    hi = tri.reshape(-1, 3).max(0)
    mid = ek.mean(1)
    rim = ((np.abs(mid[:, 0] - lo[0]) < 0.5) | (np.abs(mid[:, 0] - hi[0]) < 0.5)
           | (np.abs(mid[:, 2] - lo[2]) < 0.5) | (np.abs(mid[:, 2] - hi[2]) < 0.5))
    return dict(edges=int(len(uk)), mean_len=float(ln.mean()), open=int((cnt == 1).sum()),
                open_rim=int(rim.sum()), nonmanifold=int((cnt > 2).sum()), degenerate=int((~keep).sum()),
                inner_open=ek[~rim], **({'all_open': ek} if all_open else {}))


def crack_test(grid: 'Grid', ek: np.ndarray, off: float = 0.1, step: float = 0.1) -> dict:
    """Interior open edges (not on the mesh's XZ rim): probe 0.1 m to each side (in XZ) of the edge's midpoint with a
    vertical ray at the midpoint's height. Both sides on a surface within `step` m = a T-junction / seam that closes
    (harmless); one side with no surface at all = a hole in the ground cover; both hit but one off by > step = a step /
    overlap (the seam does not meet)."""
    if not len(ek):
        return dict(n=0, hole=0, gap=0)
    mid = ek.mean(1)
    d = ek[:, 1] - ek[:, 0]
    nx, nz = -d[:, 2], d[:, 0]
    ln = np.hypot(nx, nz)
    ok = ln > 1e-6
    mid, nx, nz, ln = mid[ok], nx[ok], nz[ok], ln[ok]
    nrm = np.stack([nx / ln, np.zeros_like(ln), nz / ln], 1)
    a = grid.nearest_dy(mid + off * nrm)
    b = grid.nearest_dy(mid - off * nrm)
    hole = np.isnan(a) | np.isnan(b)
    gap = ~hole & ((np.abs(a) > step) | (np.abs(b) > step))
    return dict(n=int(len(mid)), hole=int(hole.sum()), gap=int(gap.sum()))


# ------------------------------------------------------------------------------------------------ ray query


class Grid:
    def __init__(self, tri: np.ndarray) -> None:
        self.tri = tri
        x, z = tri[:, :, 0], tri[:, :, 2]
        lo = np.stack([x.min(1), z.min(1)], 1)
        hi = np.stack([x.max(1), z.max(1)], 1)
        cs = float(np.clip(np.median((hi - lo).max(1)), 0.5, 300.0))
        while True:
            i0 = np.floor(lo / cs).astype(np.int64)
            i1 = np.floor(hi / cs).astype(np.int64)
            n = (i1 - i0 + 1).prod(1)
            if n.sum() < 4e7:
                break
            cs *= 2
        self.cs = cs
        tid = np.repeat(np.arange(len(tri)), n)
        start = np.cumsum(n) - n
        local = np.arange(n.sum()) - np.repeat(start, n)
        w = np.repeat(i1[:, 1] - i0[:, 1] + 1, n)
        cx = np.repeat(i0[:, 0], n) + local // w
        cz = np.repeat(i0[:, 1], n) + local % w
        key = self._key(cx, cz)
        o = np.argsort(key, kind='stable')
        key, self.tid = key[o], tid[o]
        self.keys, self.first, self.cnt = np.unique(key, return_index=True, return_counts=True)

    @staticmethod
    def _key(cx: np.ndarray, cz: np.ndarray) -> np.ndarray:
        return (cx + (1 << 30)) * (1 << 31) + (cz + (1 << 30))

    def nearest_dy(self, p: np.ndarray, chunk: int = 40_000) -> np.ndarray:
        """render_y - collision_y of the collision surface nearest in y on the vertical through each point; nan when the
        vertical through it hits nothing."""
        out = np.full(len(p), np.nan)
        cs = self.cs
        for s in range(0, len(p), chunk):
            q = p[s:s + chunk]
            k = self._key(np.floor(q[:, 0] / cs).astype(np.int64), np.floor(q[:, 2] / cs).astype(np.int64))
            j = np.searchsorted(self.keys, k)
            j = np.clip(j, 0, len(self.keys) - 1)
            ok = self.keys[j] == k
            n = np.where(ok, self.cnt[j], 0)
            if not n.sum():
                continue
            pid = np.repeat(np.arange(len(q)), n)
            st = np.repeat(self.first[j] - (np.cumsum(n) - n), n)
            t = self.tid[st + np.arange(n.sum())]
            T = self.tri[t]
            px, pz = q[pid, 0], q[pid, 2]
            ax, az = T[:, 0, 0], T[:, 0, 2]
            bx, bz = T[:, 1, 0] - ax, T[:, 1, 2] - az
            cx, cz = T[:, 2, 0] - ax, T[:, 2, 2] - az
            det = bx * cz - bz * cx
            good = np.abs(det) > 1e-9
            det = np.where(good, det, 1.0)
            dx, dz = px - ax, pz - az
            u = (dx * cz - dz * cx) / det
            v = (bx * dz - bz * dx) / det
            eps = 1e-6
            hit = good & (u >= -eps) & (v >= -eps) & (u + v <= 1 + eps)
            y = T[:, 0, 1] + u * (T[:, 1, 1] - T[:, 0, 1]) + v * (T[:, 2, 1] - T[:, 0, 1])
            dy = q[pid, 1] - y
            ady = np.where(hit, np.abs(dy), np.inf)
            best = np.full(len(q), np.inf)
            np.minimum.at(best, pid, ady)
            sel = hit & (ady == best[pid])
            res = np.full(len(q), np.nan)
            res[pid[sel]] = dy[sel]
            out[s:s + chunk] = res
        return out


# ------------------------------------------------------------------------------------------------ render


def fmb_points(data: bytes) -> np.ndarray:
    f = fmb.parse(data)
    v = np.array([vv for i in sorted(f.leaves) for vv in f.leaves[i].verts], dtype=np.float64)
    return v  # x y z nx ny nz


def mdb_points(data: bytes) -> np.ndarray:
    md = mdb.mdb_read(data)
    out = []
    for o in md.objects:
        for me in o.meshes:
            names = {e.name.lower(): e.name for e in me.elems}     # stock files say POSITION, ours position
            p = mdb.read_elem(me, names['position']) if 'position' in names else None
            nn = mdb.read_elem(me, names['normal']) if 'normal' in names else None
            if p is None:
                continue
            p = np.array(p, dtype=np.float64)[:, :3]
            nn = np.array(nn, dtype=np.float64)[:, :3] if nn is not None else np.tile([0, 1, 0], (len(p), 1))
            out.append(np.concatenate([p, nn], 1))
    return np.concatenate(out) if out else np.zeros((0, 6))


def sample(v: np.ndarray) -> tuple[np.ndarray, int, int]:
    """Unique render vertices (1 cm), the upward-facing ones, at most MAX_SAMPLES of them."""
    _, idx = np.unique(np.round(v[:, :3] * 100).astype(np.int64), axis=0, return_index=True)
    u = v[np.sort(idx)]
    n_all = len(u)
    nrm = u[:, 3:6]
    ln = np.linalg.norm(nrm, axis=1)
    ny = np.where(ln > 0, nrm[:, 1] / np.where(ln > 0, ln, 1), 1.0)
    up = u[ny >= UP_NY]
    if len(up) > MAX_SAMPLES:
        up = up[np.random.default_rng(SEED).choice(len(up), MAX_SAMPLES, replace=False)]
    return up[:, :3], n_all, len(up)


def stats(dy: np.ndarray) -> dict:
    hit = ~np.isnan(dy)
    d = dy[hit]
    a = np.abs(d)
    if not len(d):
        return dict(n=len(dy), miss=int((~hit).sum()))
    return dict(n=len(dy), miss=int((~hit).sum()), p50=float(np.percentile(a, 50)), p95=float(np.percentile(a, 95)),
                max=float(a.max()), above05=float((d > 0.5).mean()), below05=float((d < -0.5).mean()),
                above1=float((d > 1.0).mean()), mean=float(d.mean()))


# ------------------------------------------------------------------------------------------------ per map


def terrain_pieces(mac: bytes) -> dict[str, list[tuple[tuple, tuple]]]:
    """Terrain pieces (def type 3, not far-only) -> their records' (position, rotation in degrees)."""
    mb = bigmap.MapB(bigmap.Marc.parse(mac).get('map.mapb'))
    out: dict[str, list] = {}
    for i in range(mb.rec_n):
        k = mb.def_index(i)
        if mb.def_type(k) != 3:
            continue
        at = mb.rec_off + i * bigmap.REC
        if struct.unpack_from('<i', mb.raw, at + 0x44)[0]:
            continue
        stem = mb.def_name(k).rsplit('.', 1)[0].lower()
        out.setdefault(stem, []).append((struct.unpack_from('<3f', mb.raw, at + 4), struct.unpack_from('<3f', mb.raw, at + 0x10)))
    return out


def measure_2014(hkt: bytes) -> list[str]:
    """EDF4.1's own collision (Havok 2014 binary tagfile, migrated by the plugin at load, src/legacymap.cpp): mesh
    triangles only from hkpStorageExtendedMeshShapeMeshSubpartStorage (vertices + indices32, 4 ints per triangle),
    each storage in its own shape space; boxes / convex shapes counted, not triangulated."""
    import hk2014
    tf = hk2014.read(hkt)
    kinds: dict[str, int] = {}
    alltri = []
    tot_open = tot_rim = tot_nm = 0
    for o in tf.objects:
        n = o.type.name
        if n.endswith('Shape') and 'Mesh' not in n and 'Mopp' not in n and 'List' not in n:
            kinds[n] = kinds.get(n, 0) + 1
        if n != 'hkpStorageExtendedMeshShapeMeshSubpartStorage':
            continue
        v = np.array(o.get('vertices') or [], dtype=np.float64)[:, :3]
        if 'indices32' in o and o['indices32']:
            ix = np.array(o['indices32'], dtype=np.int64)
        elif 'indices16' in o and o['indices16']:
            ix = np.array(o['indices16'], dtype=np.int64)
        else:
            continue
        ix = ix[:len(ix) // 4 * 4].reshape(-1, 4)[:, :3]
        tri = v[ix]
        es = edge_stats(tri)
        tot_open += es['open']
        tot_rim += es['open_rim']
        tot_nm += es['nonmanifold']
        alltri.append(tri)
    allt = np.concatenate(alltri) if alltri else np.zeros((0, 3, 3))
    es = edge_stats(allt)
    return [f'  Havok 2014 tagfile (EDF4.1 original collision); mesh storages {len(alltri)}, mesh triangles {len(allt)}, '
            f'non-mesh shapes {dict(sorted(kinds.items()))}',
            f'  ALL  mean edge {es["mean_len"]:.2f} m; open edges (per storage, summed) {tot_open} (on storage XZ rim {tot_rim}), '
            f'non-manifold {tot_nm}',
            '  terrain vs render: not measured (4.1 NW ground is an MDB in the RAB; shape -> body -> placement chain of the '
            '2014 file not walked here)']


def measure(name: str, is_stock: bool) -> list[str]:
    rd = stock if is_stock else mod
    lines = []
    t0 = time.time()
    mad = rd(name + '.MAD')
    mac = rd(name + '.MAC')
    if mad is None:
        return [f'## {name}: MAD missing']
    hkt = bigmap.Marc.parse(mad).get('collision.hkt')
    lines.append(f'## {name} ({"stock Chunk02.cpk" if is_stock else "Mods/MAP"})  MAD {len(mad) / 1e6:.1f} MB')
    if hkt[4:8] != b'TAG0':
        lines += measure_2014(hkt)
        lines.append(f'  ({time.time() - t0:.0f} s)')
        return lines
    col = Collision(hkt)
    DEAD[0] = 0
    alltri = []
    tot_open = tot_rim = tot_nm = 0
    for b in col.bodies:
        tri = col.body_tris(b)
        if len(tri):
            es = edge_stats(tri)
            tot_open += es['open']
            tot_rim += es['open_rim']
            tot_nm += es['nonmanifold']
            alltri.append(tri)
    allt = np.concatenate(alltri) if alltri else np.zeros((0, 3, 3))
    es_all = edge_stats(allt) if len(allt) else {}
    lines.append(f'  bodies {len(col.bodies)}, mesh triangles {len(allt)}, skipped DEAD primitives {DEAD[0]}, non-mesh shapes {dict(sorted(col.other.items()))}, '
                 f'bodies with own transform {col.body_xform}')
    lines.append(f'  ALL  mean edge {es_all.get("mean_len", 0):.2f} m; open edges (per body, summed) {tot_open} '
                 f'(on body XZ rim {tot_rim}), non-manifold {tot_nm}')
    rab = None
    pieces = terrain_pieces(mac) if mac else {}
    world_tri, world_open, unplaced = [], [], []
    for stem, recs in pieces.items():
        bnames = [b for b in col.bodies if b.lower().split('.', 1)[0] == stem]
        if not bnames:
            lines.append(f'  piece {stem}: no collision body')
            continue
        tri = np.concatenate([col.body_tris(b) for b in bnames])
        if not len(tri):
            lines.append(f'  piece {stem}: bodies {bnames} have no mesh triangles')
            continue
        es = edge_stats(tri)
        es5 = edge_stats(tri, 0.05)
        src = None
        f = rd(stem.upper() + '.FMB')
        if f is not None:
            v, src = fmb_points(f), 'FMB'
        else:
            if rab is None:
                rb = rd(name + '.RAB')
                rab = {x.name.lower(): x for x in mdb.rab_read(rb).files} if rb else {}
            m = rab.get(stem + '.mdb')
            if m is not None:
                v, src = mdb_points(m.data), 'MDB'
        ext = tri.reshape(-1, 3)
        head = (f'  piece {stem}: tris {len(tri)}, mean edge {es["mean_len"]:.2f} m, open edges {es["open"]} '
                f'(rim {es["open_rim"]}; 5 cm weld {es5["open"]}), non-manifold {es["nonmanifold"]}, '
                f'X {ext[:, 0].min():.0f}..{ext[:, 0].max():.0f} Z {ext[:, 2].min():.0f}..{ext[:, 2].max():.0f} '
                f'Y {ext[:, 1].min():.1f}..{ext[:, 1].max():.1f}')
        lines.append(head)
        for pos, rot in recs:
            if any(abs(r) > 1e-4 for r in rot):
                unplaced.append(stem)
                continue
            world_tri.append(tri + np.array(pos))
            e5 = edge_stats(tri, 0.05, all_open=True)['all_open']
            world_open.append(e5 + np.array(pos))
        ct = crack_test(Grid(tri), es5['inner_open'])
        lines.append(f'    interior open edges (5 cm weld) {ct["n"]}: hole on one side {ct["hole"]}, '
                     f'step > 0.1 m {ct["gap"]}, closing seams {ct["n"] - ct["hole"] - ct["gap"]}')
        if src is None:
            lines.append('    render: neither FMB nor MDB found')
            continue
        pts, n_all, n_up = sample(v)
        grid = Grid(tri)
        dy = grid.nearest_dy(pts)
        s = stats(dy)
        if 'p50' in s:
            lines.append(f'    render {src}: {n_all} unique verts, {n_up} up-facing sampled {len(pts)}, no collision under/over '
                         f'{s["miss"]}; |dy| p50 {s["p50"]:.3f} p95 {s["p95"]:.3f} max {s["max"]:.2f} m; mean dy {s["mean"]:+.3f}; '
                         f'render>coll+0.5 {s["above05"] * 100:.1f}% (+1m {s["above1"] * 100:.1f}%), render<coll-0.5 '
                         f'{s["below05"] * 100:.1f}%')
        else:
            lines.append(f'    render {src}: {n_all} verts, no hits ({s})')
    if world_tri:
        wt = np.concatenate(world_tri)
        wo = np.concatenate(world_open)
        lo, hi = wt.reshape(-1, 3).min(0), wt.reshape(-1, 3).max(0)
        mid = wo.mean(1)
        rim = ((np.abs(mid[:, 0] - lo[0]) < 0.5) | (np.abs(mid[:, 0] - hi[0]) < 0.5)
               | (np.abs(mid[:, 2] - lo[2]) < 0.5) | (np.abs(mid[:, 2] - hi[2]) < 0.5))
        ct = crack_test(Grid(wt), wo[~rim])
        lines.append(f'  TERRAIN UNION (all near pieces placed by their records; rotated records skipped: {sorted(set(unplaced))}): '
                     f'tris {len(wt)}, open edges (5 cm weld, per piece) {len(wo)}, on the union XZ rim {int(rim.sum())}; '
                     f'inside: {ct["n"]}: hole on one side {ct["hole"]}, step > 0.1 m {ct["gap"]}, '
                     f'closing {ct["n"] - ct["hole"] - ct["gap"]}')
    lines.append(f'  ({time.time() - t0:.0f} s)')
    return lines


def main(argv: list[str]) -> int:
    names = argv or STOCK + MOD41 + MODXM
    for n in names:
        is_stock = n in STOCK or (n not in MOD41 + MODXM and stock(n + '.MAD') is not None)
        try:
            out = measure(n, is_stock)
        except Exception as ex:  # report and go on with the next map
            import traceback
            out = [f'## {n}: ERROR {type(ex).__name__}: {ex}', traceback.format_exc()]
        print('\n'.join(out), flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
