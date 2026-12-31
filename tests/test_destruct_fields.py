"""Real maps (read-only, with MAC/MAD from before streaming), underlaid and built into a
DESTRUCT here the way an install does: each map digs something, each dug placement finds exactly one height field the
way the runtime does (src/terrain_destruct.cpp FindField: every placed underlay field whose axes are the placement's,
its first sample within kFieldAt, its steps / samples the same: terraindig::FieldIs), and each placement's cover is
measured on that field (its res is the field's, else terraindig::Parse refuses the file). Live round 4 (2026-12-01):
IG_CRATER601 and NW_KOUSOUBLD01 took the first field found (19x19 / 961x962) while the cover was measured on another
(697x697 / 410x410) and dug nothing; IG_CAVE01's block must stay dug with the underlay a compound (map_underlay.wrap).
IG_CRATER601 is built here too (about 2 min on one core: past 40 min before the native kernels and the culling of
pylib/map_underlay.py, 2026-12-01); NW_KOUSOUBLD01 (42 s) has the same several fields of different samples in one world.

Live round 5 (2026-12-02) dug nothing on two more maps, checked here on the same build:
- the field must lie under the ground the runtime digs: the LOWEST render triangle over each sample (terraindig::
  SurfaceIndex::At), never over it, and within kFieldMismatch of it on most samples. IG_CAVE01's block has up to four
  layers over one point (floor, ledges, ceiling); the runtime took the highest and found it 62..78 m off the field.
- an Fmex's piece is told by its chunks (terraindig::FmbIsPiece), not by its position: IG_HEIGEN507's five FMBs are
  all placed at 0 0 0 and the first took every Fmex. No other FMB placed at the same position may pass for a piece."""
from __future__ import annotations

import struct
import unittest
from pathlib import Path
from typing import Callable

import numpy as np

import gamedir
import hkfile
import hkheightfield
from install_streamworld import pre_stream, receipt_files
import make_destruct_data as dd  # its _paths puts pylib on the path
import fmb  # noqa: E402
import mdb  # noqa: E402
import make_map_underlay as mmu
import bigmap
import map_underlay
from modfiles import sha256_file

GAME = gamedir.find()
FIELD_AT, FIELD_STEP = 0.05, 1e-4          # src/terrain_destruct_logic.h kFieldAt / kFieldStep
FIELD_MISMATCH = 0.5                       # src/terrain_destruct.cpp kFieldMismatch: a sample further off is not dug
OVER = 0.01                                # m the field may lie over the lowest render surface (float rounding)
# The pieces whose field must lie on their render ground (most samples within FIELD_MISMATCH: dug), per map (None: every
# piece). IG_CRATER601's continuous streets have a surface of their own over the crater slope.
FIT = {'NW_KOUSOUBLD01': None, 'IG_CAVE01': None, 'IG_HEIGEN507': None,
       'IG_CRATER601': None}
PLACED_AT = 0.05                           # m src/terrain_destruct.cpp AttachHook: an Fmex at an instance's position


def _fields(mad: bytes, decks: set[str] | None = None) -> dict[str, list[tuple]]:
    """Per model: every underlay field of its bodies (x0, z0, sx, sz, res_x, res_z) in the model's space."""
    out: dict[str, list[tuple]] = {}
    for b in hkfile.Physics(hkfile.read(bigmap.Marc.parse(mad).get('collision.hkt'))).bodies():
        got = map_underlay.field_of(b.shape) if map_underlay.TAG in b.name else None
        if got is not None:
            r = hkheightfield.read(got[0])
            model = b.name.split('.', 1)[0].lower()
            out.setdefault(model, []).append((got[1], got[2], r.sx, r.sz, *r.h.shape))
            if decks is not None and map_underlay.DECK_TAG in b.name:
                decks.add(model)
    return out


def fmb_chunks(data: bytes) -> dict[int, tuple[np.ndarray, list[np.ndarray]]]:
    """An FMB's leaf chunks as the runtime copies them when the game builds them (CopyLeaf): chunk index -> (positions
    (n, 3), each mesh's u16 triangle list)."""
    count, table_off = struct.unpack_from('<Ii', data, 8)
    out = {}
    for i, o in enumerate(struct.unpack_from('<%dI' % count, data, table_off)):
        kind = struct.unpack_from('<i', data, o)[0]
        if kind == fmb.KIND_LEAF_CMPL:
            rel, size = struct.unpack_from('<iI', data, o + 0x1C)
            blob, base = mdb.cmpl_decompress(data[o + rel:o + rel + size]), 0
        elif kind == fmb.KIND_LEAF_RAW:
            blob, base = data, o
        else:
            continue
        nv, voff, nm, moff = struct.unpack_from('<IiIi', blob, base + 0x20)
        if not nv:
            continue
        v = np.frombuffer(blob, '<f4', count=6 * nv, offset=base + voff).reshape(nv, 6)[:, :3].astype(np.float64)
        meshes = []
        for k in range(nm):
            rec = base + moff + k * 0x3C
            n, at = struct.unpack_from('<Ii', blob, rec + 4)
            meshes.append(np.frombuffer(blob, '<u2', count=n, offset=rec + at).astype(np.int64))
        out[i] = (v, meshes)
    return out


def mdx_triangles(data: bytes) -> np.ndarray:
    """A model block's dug meshes' triangles (the DESTRUCT's MeshLeaf rows, triangle lists: the runtime skips strips)
    in the model's space, (n, 3, 3)."""
    md = mdb.mdb_read(data)
    out = []
    for mi in dd.mdx_meshes(md)[0]:
        if mi.topology != dd.TOPO_LIST:
            continue
        me = md.objects[mi.object].meshes[mi.mesh]
        e = next(x for x in me.elems if x.name.lower() == 'position' and x.channel == 0)
        dt, n = dd.POS_FORMATS[e.fmt]
        raw = np.frombuffer(me.vdata, np.uint8).reshape(me.nverts, me.vsize)
        p = raw[:, e.offset:e.offset + np.dtype(dt).itemsize * n].copy().view(dt).reshape(me.nverts, n)[:, :3]
        m = np.asarray(mi.m, dtype=np.float64).reshape(4, 3)
        q = p.astype(np.float32).astype(np.float64) @ m[:3] + m[3]
        ix = np.frombuffer(me.indices, '<u2').astype(np.int64)
        out.append(q[ix[:len(ix) // 3 * 3].reshape(-1, 3)])
    return np.concatenate(out) if out else np.zeros((0, 3, 3))


def lowest(tri: np.ndarray, x0: float, z0: float, sx: float, sz: float, rx: int, rz: int) -> np.ndarray:
    """Per field sample (res_x, res_z): the lowest triangle's height over it (inf: none), terraindig::OnTriangle's
    test (1e-5 of the triangle past its edges)."""
    lo = np.full((rx, rz), np.inf)
    if not len(tri):
        return lo
    a, b, c = tri[:, 0], tri[:, 1], tri[:, 2]
    d = (b[:, 0] - a[:, 0]) * (c[:, 2] - a[:, 2]) - (c[:, 0] - a[:, 0]) * (b[:, 2] - a[:, 2])
    valid = np.abs(d) > 1e-12
    tri, d = tri[valid], d[valid]
    xs, zs = tri[:, :, 0], tri[:, :, 2]
    if not np.isfinite(xs).all() or not np.isfinite(zs).all():
        raise ValueError('non-finite triangle bounds')
    i0 = np.clip(np.ceil((xs.min(axis=1) - x0) / sx - 1e-6), 0, rx).astype(np.int64)
    i1 = np.clip(np.floor((xs.max(axis=1) - x0) / sx + 1e-6), -1, rx - 1).astype(np.int64)
    j0 = np.clip(np.ceil((zs.min(axis=1) - z0) / sz - 1e-6), 0, rz).astype(np.int64)
    j1 = np.clip(np.floor((zs.max(axis=1) - z0) / sz + 1e-6), -1, rz - 1).astype(np.int64)

    # Concatenate the integer bounding rectangles in triangle order. An offset in this
    # stream identifies its triangle and the very same (i, j) the per-triangle grid visits.
    # Chunk the stream so even overlapping full-field triangles use bounded working space.
    widths = np.maximum(0, j1 - j0 + 1)
    counts = np.maximum(0, i1 - i0 + 1) * widths
    ends = np.cumsum(counts)
    starts = ends - counts
    total = int(counts.sum())
    batch = 65536
    for start in range(0, total, batch):
        index = np.arange(start, min(start + batch, total), dtype=np.int64)
        t = np.searchsorted(ends, index, side='right')
        di, dj = np.divmod(index - starts[t], widths[t])
        i, j = i0[t] + di, j0[t] + dj
        x, z = x0 + i * sx, z0 + j * sz
        pa, pb, pc = tri[t].transpose(1, 2, 0)
        u = ((x - pa[0]) * (pc[2] - pa[2]) - (pc[0] - pa[0]) * (z - pa[2])) / d[t]
        w = ((pb[0] - pa[0]) * (z - pa[2]) - (x - pa[0]) * (pb[2] - pa[2])) / d[t]
        on = (u >= -1e-5) & (w >= -1e-5) & (u + w <= 1 + 1e-5)
        np.minimum.at(lo, (i[on], j[on]), (pa[1] + u * (pb[1] - pa[1]) + w * (pc[1] - pa[1]))[on])
    return lo


def fmb_is_piece(leaves: list[dict], chunks: dict[int, tuple]) -> bool:
    """terraindig::FmbIsPiece: every leaf's chunk is one of the FMB's, of its vertex count and box (within 1 cm)."""
    for leaf in leaves:
        got = chunks.get(leaf['chunk'])
        if got is None or len(got[0]) != leaf['verts']:
            return False
        box = (*got[0].min(axis=0), *got[0].max(axis=0))
        if any(abs(x - y) > 1e-2 for x, y in zip(box, (*leaf['min'], *leaf['max']))):
            return False
    return bool(leaves)


def window(tri: np.ndarray, x0: float, z0: float, sx: float, sz: float, rx: int, rz: int,
           most: int = 256) -> tuple[np.ndarray, int, int, int, int]:
    """A block of at most most x most of the field's samples around its ground's middle triangle (a margin field's
    middle is a hole), and the triangles over it: IG_HEIGEN507's ground has two million (minutes for the whole
    field). -> (triangles, first i, first j, res_x, res_z)."""
    nx, nz = min(rx, most), min(rz, most)
    if len(tri):
        mid = tri[len(tri) // 2].mean(axis=0)
        i0 = int(np.clip(round((mid[0] - x0) / sx) - nx // 2, 0, rx - nx))
        j0 = int(np.clip(round((mid[2] - z0) / sz) - nz // 2, 0, rz - nz))
    else:
        i0 = j0 = 0
    xa, za = x0 + i0 * sx, z0 + j0 * sz
    xb, zb = xa + (nx - 1) * sx, za + (nz - 1) * sz
    keep = ((tri[:, :, 0].max(axis=1) >= xa) & (tri[:, :, 0].min(axis=1) <= xb) &
            (tri[:, :, 2].max(axis=1) >= za) & (tri[:, :, 2].min(axis=1) <= zb))
    return tri[keep], i0, j0, nx, nz


@unittest.skipUnless(GAME, 'needs the game (Root.cpk / Chunk02.cpk, only read)')
class DugFields(unittest.TestCase):
    maps: mmu.Maps
    found: dict

    @classmethod
    def setUpClass(cls) -> None:
        cls.maps = mmu.Maps(GAME)
        cls.found = {n: (kind, read, info) for n, kind, read, info in dd.maps_of(GAME)[0]}

    def check(self, name: str) -> None:
        """Rebuild the underlay and DESTRUCT from the pre-stream MAC/MAD. The installer builds DESTRUCT
        before streaming adds parked blocks, so those blocks must not enter either build here."""
        mods = Path(self.maps.mods).parent
        prior = receipt_files(mods, name)
        for ext in ('MAC', 'MAD'):
            rel = f'MAP/{name}.{ext}'
            if rel in prior and sha256_file(str(mods / rel)) != prior[rel]['after']:
                self.fail(f'{rel} 安装不一致')
        if name not in self.found:
            self.skipTest(f'{name} is not installed')
        kind, read, info = self.found[name]
        inputs: dict[str, bytes] = {}
        for ext in ('MAC', 'MAD'):
            data, stock = pre_stream(self.maps, mods, name, ext, prior)
            if data is None:
                self.fail(f'Missing {name}.{ext}')
            inputs[f'{name}.{ext}'.upper()] = data
            if ext == 'MAC' and stock:
                kind = dd.KIND_STOCK

        def underlay_input(n: str) -> bytes | None:
            key = n.upper()
            if key not in inputs:
                data = self.maps.read(n)
                if data is None:
                    return None
                inputs[key] = data
            return inputs[key]

        mad0, mad, rep = mmu.build_map(self.maps, name, read=underlay_input)
        self.assertIsNotNone(mad0, mad)
        # Publish the underlay's new files over the inputs it read. The DESTRUCT and
        # ground checks can reuse a map RAB even when the underlay left it untouched.
        inputs[f'{name}.MAD'] = mad
        inputs.update({f'{name}.{k}': v for k, v in rep.files.items()})

        def read_now(n: str) -> bytes:
            # each file read once: the build and the ground check both read the map's RAB (out of a CPK: minutes)
            if n.upper() not in inputs:
                inputs[n.upper()] = read(n)
            return inputs[n.upper()]
        data, _ = dd.build(name, read_now, kind, dd.load_overrides(), info)
        d = dd.unpack(data)
        decks: set[str] = set()
        fields = _fields(mad, decks)
        for m, fs in fields.items():
            self.assertEqual(len(fs), 1, f'{name}: {m} has {len(fs)} underlay fields')
        pieces = d['pieces']
        dug = [k for k, p in enumerate(pieces) if p['field'] is not None]
        self.assertTrue(dug, f'{name}: no piece has a field (nothing dug)')
        # every placed underlay field in the world: (rotation, corner) per placement of a model with a field
        placed = []
        for inst in d['instances']:
            m = pieces[inst['piece']]['name'].lower()
            if m in fields:
                r = map_underlay._rotation(inst['rot'])
                x0, z0, sx, sz, rx, rz = fields[m][0]
                placed.append((r, r @ np.array([x0, 0.0, z0]) + np.array(inst['pos']), sx, sz, rx, rz))
        seen = 0
        for inst in d['instances']:
            want = pieces[inst['piece']]['field']
            if want is None:
                continue
            seen += 1
            r_p, pos_p = map_underlay._rotation(inst['rot']), np.array(inst['pos'])
            match = 0
            for r, at, sx, sz, rx, rz in placed:
                if np.abs(r - r_p).max() >= 1e-3:
                    continue
                local = r_p.T @ (at - pos_p)
                if abs(local[1]) > 1.0:
                    continue
                if ((rx, rz) == tuple(want[4:6]) and abs(local[0] - want[0]) <= FIELD_AT and
                        abs(local[2] - want[1]) <= FIELD_AT and abs(sx - want[2]) <= FIELD_STEP and
                        abs(sz - want[3]) <= FIELD_STEP):
                    match += 1
            self.assertEqual(match, 1, f'{name}: record {inst["record"]} matches {match} fields')
            c = inst['cover']
            if c is not None:
                self.assertEqual((c['res_x'], c['res_z']), tuple(want[4:6]),
                                 f'{name}: record {inst["record"]} cover on another field')
        self.assertGreater(seen, 0)
        if name == 'IG_CRATER601':
            self.assertGreaterEqual(len(decks), 127, 'the crater slope must retain its street pieces')
            lookup = map_underlay.MapLookup.from_mac(read_now(f'{name}.MAC'))
            mmu.basements(name, read_now(f'{name}.MAC'), read_now(f'{name}.RAB'), lookup)
            footprints = np.array(lookup.basements)
            protected = open_ground = 0
            for inst in d['instances']:
                p = pieces[inst['piece']]
                if p['name'].lower() not in decks:
                    continue
                x, z, step, _, nx, nz = p['field']
                cells = map_underlay.footprint_mask(map_underlay.Grid(x, z, step, nx-1, nz-1), footprints,
                                                    inst['pos'], inst['rot'])
                pins = np.zeros(nx * nz, dtype=bool)
                if inst['cover']:
                    for start, run in inst['cover']['runs']:
                        pins[start:start+len(run)] = np.array(run) == np.finfo(np.float32).min
                pins = pins.reshape(nz, nx).T
                held = pins[:-1, :-1] & pins[1:, :-1] & pins[:-1, 1:] & pins[1:, 1:]
                self.assertFalse((cells & ~held).any(), f'{p["name"]} has an unprotected basement roof')
                protected += int(cells.sum())
                open_ground += int((~pins).sum())
            self.assertGreater(protected, 0)
            self.assertGreater(open_ground, 0)
        self.ground(name, d, mad, read_now)
        self.identity(name, d, read_now)

    def ground(self, name: str, d: dict, mad: bytes, read: Callable[[str], bytes]) -> None:
        """Each field lies under the lowest render triangle over it (the ground the runtime digs and redraws), never
        over it by more than OVER; FIT's on most samples within FIELD_MISMATCH of it (the rest is lowered by the steep
        rule next to walls and stays undug)."""
        heights = dd.underlay_fields(mad)
        rab = None
        done = set()
        for want in FIT[name] or ():
            self.assertIn(want, heights, f'{name}: {want} has no field')
        for p in d['pieces']:
            m = p['name'].lower()
            if p['field'] is None or m in done:
                continue
            done.add(m)
            if p['kind'] == 0:
                tri = np.concatenate([v[ix[:len(ix) // 3 * 3].reshape(-1, 3)]
                                      for v, meshes in fmb_chunks(read(f'{p["name"].upper()}.FMB')).values()
                                      for ix in meshes])
            else:
                if rab is None:
                    rab = {f.name.lower(): f for f in mdb.rab_read(read(f'{name}.RAB')).files}  # members' bytes as needed
                tri = mdx_triangles(rab[f'{m}.mdb'].data)
            x0, z0, sx, sz, h = heights[m]
            # Check the sparse cave floor in full: changing its spacing changes the area of a fixed-size window.
            most = max(h.shape) if name == 'IG_CAVE01' else 256
            tri, i0, j0, nx, nz = window(tri, x0, z0, sx, sz, *h.shape, most=most)
            lo = lowest(tri, x0 + i0 * sx, z0 + j0 * sz, sx, sz, nx, nz)
            on = np.isfinite(lo)
            off = (lo - h[i0:i0 + nx, j0:j0 + nz])[on]
            self.assertGreater(len(off), 0, f'{name}: {m} has no ground over its field')
            self.assertEqual(int((off < -OVER).sum()), 0,
                             f'{name}: {m} field over its lowest ground by up to {-off.min():.2f} m')
            near = float((off <= FIELD_MISMATCH).mean())
            if FIT[name] is not None and m not in FIT[name]:
                continue
            minimum_fit = 0.90 if name == 'IG_CAVE01' else 0.60
            self.assertGreaterEqual(near, minimum_fit, f'{name}: {m} only {near:.0%} of the field within '
                                    f'{FIELD_MISMATCH} m of the ground (median {np.median(off):.2f} m)')

    def identity(self, name: str, d: dict, read: Callable[[str], bytes]) -> None:
        """An FMB placed where other FMBs are placed too is told from them by its chunks: its own piece's leaves are
        its chunks, no other piece's are (AttachHook places an Fmex only on the one instance that passes)."""
        pieces, leaves = d['pieces'], d['leaves']
        fmbs = [(k, np.array(inst['pos'])) for k, inst in enumerate(d['instances'])
                if pieces[inst['piece']]['kind'] == 0]
        chunks: dict[str, dict] = {}
        for k, pos in fmbs:
            own = pieces[d['instances'][k]['piece']]
            if own['name'].upper() not in chunks:
                chunks[own['name'].upper()] = fmb_chunks(read(f'{own["name"].upper()}.FMB'))
            mine = chunks[own['name'].upper()]
            there = [pieces[d['instances'][j]['piece']] for j, at in fmbs if np.abs(at - pos).max() <= PLACED_AT]
            passing = [c['name'] for c in there
                       if fmb_is_piece(leaves[c['first_leaf']:c['first_leaf'] + c['leaf_count']], mine)]
            self.assertEqual(passing, [own['name']],
                             f'{name}: {own["name"]}.FMB at {pos} passes for {passing} of {[c["name"] for c in there]}')

    def test_nw_kousoubld01(self) -> None:
        self.check('NW_KOUSOUBLD01')

    def test_ig_cave01(self) -> None:
        self.check('IG_CAVE01')

    def test_ig_crater601(self) -> None:
        self.check('IG_CRATER601')

    def test_ig_heigen507(self) -> None:
        self.check('IG_HEIGEN507')


if __name__ == '__main__':
    unittest.main()
