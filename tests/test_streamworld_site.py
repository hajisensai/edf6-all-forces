"""The real places' ground: the plugin's reader (src/streamworld_site.h, through tools/streamworld_site_check.cpp) against the
Python reference (pylib/hires_format.py SiteGround), bit for bit.

  python tests/test_streamworld_site.py build/streamworld_site_check.exe

The pack is made here: one site of 2 x 1 blocks with rough heights, a coarse world with a slope and a sea. Then the same over
the developer's packed places (prague, sakae, sendai) where they are on this machine (EDF6_WORLDHIRES or the model roots)."""
from __future__ import annotations

import math
import os
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

import numpy as np

sys.dont_write_bytecode = True

import geoproj  # noqa: E402
import hires_format as hf  # noqa: E402
import obj_model  # noqa: E402
import streamworld as sw  # noqa: E402
import worldhires_pack  # noqa: E402
import worldmap  # noqa: E402

EXE = ''
LAT0, LON0 = 35.170, 136.908


def run(*args) -> subprocess.CompletedProcess:
    return subprocess.run([EXE, *map(str, args)], capture_output=True, text=True)   # a loop without end is ctest's own limit to stop: a busy machine is not one


def coarse_world(chunk) -> hf.Coarse:
    """The whole world's 60 arc-second grid, its chunks round Nagoya made by chunk(), every other one empty (nothing reads it)."""
    c = hf.Coarse(21600, 10800, 60, {})
    c.chunks = {(cx, cy): hf.encode_coarse(chunk().astype(np.int16)) if 72 <= cx <= 76 and 11 <= cy <= 14 else b'' for cx, cy in hf.coarse_grid(c)}
    return c


def synthetic(rng_seed: int = 5, rough: bool = True, global_grid: bool = False) -> bytes:
    """A 2 x 1 block site with two places over a rough coarse world with a sea."""
    rng = np.random.default_rng(rng_seed)
    nx, ny = 2, 1
    q = np.zeros((ny * 160 + 3, nx * 160 + 3), np.int64)
    y, x = np.mgrid[0:q.shape[0], 0:q.shape[1]]
    q[:] = 2400 + 60 * np.sin(x / 9.0) + 40 * np.cos(y / 13.0) + (rng.integers(-40, 41, q.shape) if rough else 0)
    if rough:
        q[20:24, 30:34] = 65535          # the clamp's top
        q[60:64, 30:34] = 0              # and its bottom
    q = q.astype(np.uint16)
    members = [hf.Member('alpha', LAT0, LON0, 0.0, 0.0), hf.Member('beta', LAT0, LON0 + 0.02, 1821.3, -601.8)]
    plan = hf.SitePlan('alpha', LAT0, LON0, -5120, -2560, nx, ny, members)
    hgt = {(bx, 0): hf.encode_heights(q[0:163, bx * 160:bx * 160 + 163]) for bx in range(nx)}
    img = {(bx, 0): b'jpeg' for bx in range(nx)}
    coarse = coarse_world(lambda: (np.arange(256)[None, :] * 3 + np.arange(256)[:, None] * 2 + rng.integers(-30, 200, (256, 256)) - 200))
    if global_grid:
        flat = {(w,h):hf.encode_coarse(np.zeros((h,w),np.int16)) for w in (96,256) for h in (48,256)}
        for (cx,cy),data in coarse.chunks.items():
            if not data:
                coarse.chunks[cx,cy] = flat[min(256,21600-256*cx),min(256,10800-256*cy)]
    return hf.pack([hf.SiteData(plan, img, hgt, rim_bias_q=37)], coarse, 'credit')


class Synthetic(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.tmp = tempfile.TemporaryDirectory()
        cls.dir = cls.tmp.name
        cls.pack_path = os.path.join(cls.dir, 'x.bin')
        with open(cls.pack_path, 'wb') as f:
            f.write(synthetic())
        cls.pack = hf.Pack(cls.pack_path)
        cls.site, cls.e0, cls.n0 = hf.place_origin(cls.pack, 'beta')
        cls.g = hf.SiteGround(cls.pack, cls.site, cls.e0, cls.n0)
        cls.place = sw.Place(sw.RANGE_MAP, 'alpha', 'beta', cls.e0, cls.n0, 130.0, cls.g.hash, tuple(cls.g.col), tuple(cls.g.row))
        cls.stream = cls.write('beta.STREAM', sw.pack_place(cls.place))

    @classmethod
    def tearDownClass(cls) -> None:
        cls.pack.close()
        cls.tmp.cleanup()

    @classmethod
    def write(cls, name: str, data: bytes) -> str:
        path = os.path.join(cls.dir, name)
        with open(path, 'wb') as f:
            f.write(data)
        return path

    def grid(self, stream: str, g: hf.SiteGround, gx: int, gz: int, nx: int, nz: int, step: int = 1, pack: str | None = None) -> np.ndarray:
        out = os.path.join(self.dir, 'grid.bin')
        r = run('grid', pack or self.pack_path, stream, gx, gz, nx, nz, step, out)
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertEqual(int(r.stdout.split()[2], 16), g.hash)
        got = np.fromfile(out, '<i8').reshape(nz, nx)
        want = g.grid16(gx, gz, (nx - 1) * step + 1, (nz - 1) * step + 1)[::step, ::step]
        self.assertTrue((got == want).all(), f'{(got != want).sum()} of {got.size} differ, by at most {np.abs(got - want).max()}')
        return got

    def test_whole_site_and_past_it_is_bit_identical(self) -> None:
        # the rectangle is 2560 x 1280 steps; 300 more on every side is the pure coarse world
        px, py = (self.e0 + 5120) // 4, (2560 - self.n0) // 4
        x0, z0 = px - 2560 - 300, py - 1280 - 300
        got = self.grid(self.stream, self.g, x0, z0, 2560 + 601, 1280 + 601)
        self.assertGreater(int(np.ptp(got)), 1 << 20)

    def test_feather(self) -> None:
        """On the rim and past it the coarse world, FEATHER_M in the site's own heights, and no step between them."""
        data = synthetic(rough=False)
        path = self.write('smooth.bin', data)
        pack = hf.Pack(path)
        self.addCleanup(pack.close)
        g = hf.SiteGround(pack, 0, 0, 0)
        stream = self.write('smooth.STREAM', sw.pack_place(sw.Place(sw.RANGE_MAP, 'alpha', 'alpha', 0, 0, 0.0, g.hash, tuple(g.col), tuple(g.row))))
        gz = 0                                             # the middle row: only the west and east rims are near
        row = self.grid(stream, g, -1400, gz, 2801, 1, pack=path)[0]
        px = (0 + 5120) // 4 - np.arange(-1400, 1401)
        coarse = g.coarse16(-5120 + 4 * px, np.full(px.shape, 0))
        rim = (px <= 0) | (px >= 2560)
        self.assertTrue((row[rim] == coarse[rim]).all())
        fine = hf.upsample16(g.q, 8, 640 + 8, 2561, 1)[0]
        deep = (px >= 640) & (px <= 1920)                  # 2560 m in
        self.assertTrue((row[deep] == fine[px[deep]]).all())
        band = (px > 0) & (px < 640)
        self.assertTrue(((row[band] >= np.minimum(coarse[band], fine[px[band]]) - 1) & (row[band] <= np.maximum(coarse[band], fine[px[band]]) + 1)).all())
        # continuous: a 4 m step never moves more than the two surfaces' own steps plus the weight's (1.5 / 640 of their gap)
        gap = int(np.abs(coarse[band] - fine[px[band]]).max())
        most = int(max(np.abs(np.diff(coarse)).max(), np.abs(np.diff(fine)).max())) + gap * 1.5 / 640 + 2
        self.assertLessEqual(int(np.abs(np.diff(row)).max()), most)

    def test_blocks_share_their_edges_exactly(self) -> None:
        for bx, bz in ((0, 0), (-1, -1), (1, 0), (-3, 0)):
            r = run('seams', self.pack_path, self.stream, bx, bz)
            self.assertEqual(r.returncode, 0, r.stdout)
            self.assertEqual(r.stdout.split()[:2], ['seam', '0'], r.stdout)

    def test_pool_altitude_does_not_move_mission_points(self) -> None:
        # A high-altitude start used to push a coastal cell below the
        # representable range. A low start could just as easily clip a peak.
        for origin in (12., 2965.):
            p = sw.Place(**{**self.place.__dict__, 'origin_y': origin})
            stream = self.write('altitude.STREAM', sw.pack_place(p))
            r = run('seams', self.pack_path, stream, 0, 0)
            self.assertEqual(r.returncode, 0, r.stdout)
            self.assertEqual(r.stdout.split()[:4], ['seam', '0', 'clamped', '0'], r.stdout)
            self.assertLess(float(r.stdout.split()[5]), .031)
            self.grid(stream, self.g, -8, -8, 17, 17)

    def test_distant_tile_from_the_same_site_and_its_halo(self) -> None:
        # The westernmost tile is outside the 8 km warm area. Its shared
        # rows and columns must agree with the next tile on first use.
        plan = hf.SitePlan('outer', LAT0, LON0, -20480, -5120, 8, 2, [hf.Member('outer', LAT0, LON0, 0., 0.)])
        samples = np.random.default_rng(391).integers(1990, 2650, size=(323, 1283), dtype=np.uint16)
        heights = {(x, y): hf.encode_heights(samples[y*160:y*160+163, x*160:x*160+163])
                   for y in range(2) for x in range(8)}
        site = hf.SiteData(plan, {key: b'jpeg' for key in heights}, heights)
        coarse = coarse_world(lambda: np.full((256, 256), 35, np.int16))
        path = self.write('remote.bin', hf.pack([site], coarse, 'credit'))
        pack = hf.Pack(path)
        self.addCleanup(pack.close)
        g = hf.SiteGround(pack, 0, 0, 0)
        place = sw.Place(sw.RANGE_MAP, 'outer', 'outer', 0, 0, 0., g.hash, tuple(g.col), tuple(g.row))
        stream = self.write('outer.STREAM', sw.pack_place(place))
        r = run('tiles', path, stream)
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertEqual(r.stdout.split()[:4], ['tiles', '16', 'warm', '8'])
        self.grid(stream, g, 3820, -20, 41, 41, pack=path)
        # A corrupt *cold* tile must be rejected before any terrain is
        # published, even though none of its vertices has been requested.
        with open(path, 'rb') as src:
            broken = bytearray(src.read())
        offset, size = pack._index(pack.sites[0]['hgt_off'], 1)[0]
        broken[offset + size // 2] ^= 4
        self.refused(self.write('bad-cold.bin', bytes(broken)), stream, 'two installs')

    def test_between_the_samples_the_height_fields_fold(self) -> None:
        rng = np.random.default_rng(3)
        pts = [(float(x), float(z)) for x, z in rng.uniform(-900, 900, (60, 2))]
        r = run('at', self.pack_path, self.stream, *[f'{v!r}' for p in pts for v in p])
        self.assertEqual([float(v) for v in r.stdout.split()], [self.g.height(*p) for p in pts])

    def test_upsample_u16_is_the_pinned_one(self) -> None:
        q = np.random.default_rng(2026).integers(0, 65536, (20, 20), dtype=np.int64).astype(np.uint16)
        out = os.path.join(self.dir, 'up.bin')
        self.assertEqual(run('up', self.write('q.bin', q.astype('<u2').tobytes()), 20, 20, 3, 5, 100, 90, out).returncode, 0)
        self.assertTrue((np.fromfile(out, '<u2').reshape(90, 100) == hf.upsample(q, 3, 5, 100, 90)).all())

    def test_inflate(self) -> None:
        rng = np.random.default_rng(1)
        texts = [b'', b'a', b'abc' * 5000, bytes(70000), rng.integers(0, 256, 70000, dtype=np.uint8).tobytes(),
                 (np.cumsum(rng.integers(-3, 4, 40000)) % 256).astype(np.uint8).tobytes()]
        out = os.path.join(self.dir, 'z.out')
        for k, t in enumerate(texts):
            for level, strategy in ((0, 0), (1, 0), (9, 0), (9, zlib.Z_FIXED), (9, zlib.Z_HUFFMAN_ONLY)):
                c = zlib.compressobj(level, zlib.DEFLATED, 15, 8, strategy)
                z = c.compress(t) + c.flush()
                src = self.write('z.in', z)
                self.assertEqual(run('inflate', src, len(t), out).returncode, 0, (k, level, strategy))
                with open(out, 'rb') as f:
                    self.assertEqual(f.read(), t)
                for bad in (z[:-1], z[:-1] + bytes([z[-1] ^ 1]), z[:len(z) // 2], z + bytes(1)):
                    self.assertEqual(run('inflate', self.write('z.bad', bad), len(t), out).returncode, 1)
                self.assertEqual(run('inflate', src, len(t) + 1, out).returncode, 1)

    def refused(self, pack: str, stream: str, why: str) -> None:
        r = run('at', pack, stream, 0, 0)
        self.assertEqual(r.returncode, 1, r.stdout)
        self.assertIn(why, r.stdout)

    def test_other_data_is_refused(self) -> None:
        with open(self.pack_path, 'rb') as f:
            data = bytearray(f.read())
        # another machine's site: the same layout, other heights
        self.refused(self.write('other.bin', synthetic(rng_seed=6)), self.stream, 'two installs')
        # the rim bias is part of the ground
        bias = bytearray(data)
        struct.pack_into('<i', bias, hf.HEADER.size + 80, 38)
        self.refused(self.write('bias.bin', bytes(bias)), self.stream, 'two installs')
        # a missing block, a broken one, a cut file
        s = self.pack.sites[0]
        gone = bytearray(data)
        gone[s['hgt_off'] + 8:s['hgt_off'] + 12] = bytes(4)
        self.refused(self.write('gone.bin', bytes(gone)), self.stream, 'is missing')
        off, size = self.pack._index(s['hgt_off'], 1)[0]
        torn = bytearray(data)
        torn[off + size // 2] ^= 0x10
        self.refused(self.write('torn.bin', bytes(torn)), self.stream, 'height block (0, 0)')
        self.refused(self.write('cut.bin', bytes(data[:40])), self.stream, 'not an EDWH')
        self.refused(self.write('nothere.bin', b''), self.stream, 'not an EDWH')
        for field, value, why in (('site', 'gamma', 'no site gamma'), ('data_hash', 1, 'two installs'), ('e0', self.e0 + 1, '4 m grid')):
            p = sw.Place(**{**self.place.__dict__, field: value})
            self.refused(self.pack_path, self.write('p.STREAM', sw.pack_place(p)), why)

    def test_fingerprint_sees_other_tables(self) -> None:
        a = run('fingerprint', self.pack_path).stdout
        self.assertEqual(a, run('fingerprint', self.pack_path).stdout)
        # Every EDWH place, including the final projected northing.
        with open(self.pack_path, 'rb') as src:
            changed = bytearray(src.read())
        _, _, _, count, _, _, _, offset, *_ = hf.HEADER.unpack_from(changed)
        changed[offset + count * hf.PLACE.size - 1] ^= 1
        self.assertNotEqual(a, run('fingerprint', self.write('north.bin', bytes(changed))).stdout)
        self.assertEqual(len(a.strip()), 16)
        self.assertNotEqual(a, run('fingerprint', self.write('other.bin', synthetic(rng_seed=6))).stdout)
        self.assertEqual(run('fingerprint', self.write('no.bin', b'EDWH')).returncode, 1)

    def test_global_index_and_unseen_height_corruption(self) -> None:
        raw = bytearray()
        with open(self.pack_path, 'rb') as file:
            raw.extend(file.read())
        # Regional fixtures deliberately lack the rest of the world. A
        # missing tile is distinct from a record pointing into another
        # cell, a truncated file, or a pointer into a metadata section.
        table = hf.HEADER.unpack_from(raw)[8] + hf.COARSE.size
        index = next(i for i,(_,n) in enumerate(self.pack.coarse['index']) if n)
        first, count = self.pack.coarse['index'][index]
        for bad in (0,first,first+count-1,len(raw)-2):
            damaged = bytearray(raw)
            hf.INDEX.pack_into(damaged,table+(index+1)*hf.INDEX.size,bad,count)
            self.refused(self.write('damaged-index.bin',bytes(damaged)),self.stream,'invalid Earth payload boundaries')
        # A full-world starting point cannot bind an incomplete regional archive.
        self.assertEqual(run("origin",self.pack_path,LAT0,LON0).returncode,1)
        index, _ = self.pack._index(self.pack.sites[0]['hgt_off'], 1)[0]
        raw[index+2] ^= 0x01
        self.assertNotEqual(run('fingerprint',self.pack_path).stdout,
                            run('fingerprint',self.write('changed-survey.bin',bytes(raw))).stdout)

    def test_free_coordinate_refuses_neighbouring_tile_aliases(self):
        data = synthetic(global_grid=True)
        header = hf.HEADER.unpack_from(data)
        image_index,height_index = hf.SITE.unpack_from(data,header[6])[-2:]
        original = run("origin",self.write("globe.bin",data),LAT0,LON0)
        self.assertEqual(original.returncode,0,original.stdout)
        for index in (image_index,height_index):
            first = hf.INDEX.unpack_from(data,index)
            for offset,count in (first,(header[6],first[1]),(index,first[1]),(len(data)-1,first[1])):
                changed = bytearray(data)
                hf.INDEX.pack_into(changed,index+hf.INDEX.size,offset,count)
                bad = run("origin",self.write("wrong-tile.bin",bytes(changed)),LAT0,LON0)
                self.assertEqual(bad.returncode,1)
        # A remote, not-yet-requested survey cannot name a coarse tile.
        changed = bytearray(data)
        coarse = hf.INDEX.unpack_from(data,header[8]+hf.COARSE.size)
        hf.INDEX.pack_into(changed,height_index,*coarse)
        self.assertEqual(run("origin",self.write("coarse-alias.bin",bytes(changed)),0,0).returncode,1)

    def test_room_fingerprint_includes_exterior_payloads(self) -> None:
        # Same offset, size and header. This neighbour is outside the
        # original site's digest but part of the regional terrain data.
        col = int((LON0 + 180.) * 60) // 256 + 1
        row = int((90. - LAT0) * 60) // 256
        self.assertGreater(col, self.g.rect[2])
        offset, size = self.pack.coarse['index'][row * 85 + col]
        self.assertGreater(size, 0)
        with open(self.pack_path, 'rb') as src:
            changed = bytearray(src.read())
        changed[offset + size // 2] ^= 1
        before = run('fingerprint', self.pack_path)
        after = run('fingerprint', self.write('outside.bin', bytes(changed)))
        self.assertEqual((before.returncode, after.returncode), (0, 0))
        self.assertNotEqual(before.stdout, after.stdout)


class IncrementalDelta(unittest.TestCase):
    """EDWG is optional. Build small independent archives without the network or any external maps."""

    head = struct.Struct('<4s7IQQIIII')
    entry = struct.Struct('<IIQII')
    side = 225

    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.root = tmp.name
        cls.pack = os.path.join(tmp.name,'globe.bin')
        with open(cls.pack,'wb') as f:
            f.write(synthetic(global_grid=True))

    @classmethod
    def block(cls, value):
        array = np.broadcast_to(np.asarray(value),(cls.side,cls.side))
        return zlib.compress(np.floor((array+500.)*4+.5).astype('<u2').tobytes())

    @classmethod
    def archive(cls, entries):
        note = b'{"attribution":"offline test grid"}'
        table,body = bytearray(),bytearray()
        start = cls.head.size + len(entries)*cls.entry.size + len(note)
        for x,y,data in entries:
            table += cls.entry.pack(x,y,start+len(body),len(data),zlib.crc32(data))
            body += data
        return bytearray(cls.head.pack(b'EDWG',1,225,3600,4,len(entries),24,len(note),64,start+len(body),
                                       zlib.crc32(table),zlib.crc32(note),500,0)+table+note+body)

    @classmethod
    def delta(cls, *entries):
        path = os.path.join(cls.root,'overlay.bin')
        with open(path,'wb') as stream:
            stream.write(cls.archive(entries))
        return path

    @staticmethod
    def geo(bx,by,x=112,y=112):
        return 90-(225*by+y)/3600.,(225*bx+x)/3600.-180

    @staticmethod
    def fields(line):
        return {k:float(v) for k,v in (entry.split('=',1) for entry in line.split() if '=' in entry)}

    def samples(self, path, *points):
        result = run('dem',self.pack,path,*(n for p in points for n in p))
        self.assertEqual(result.returncode,0,result.stdout)
        rows = [self.fields(line) for line in result.stdout.splitlines()]
        self.assertEqual(len(rows),len(points))
        for row in rows:
            self.assertLess(abs(row['collision']-row['ground']),.032,row)
        return rows

    def test_southern_and_high_latitude_node_registration(self):
        y,x = np.mgrid[0:225,0:225]
        tile = self.block(100.+x*.25+y*.5)
        path = self.delta((2380,2,tile),(3174,1983,tile),(438,2877,tile))
        for bx,by in ((3174,1983),(2380,2),(438,2877)):
            a,b = self.samples(path,self.geo(bx,by,35.25,129.5),self.geo(bx,by,201.75,64.125))
            for row,expected in ((a,100+35.25*.25+129.5*.5),(b,100+201.75*.25+64.125*.5)):
                self.assertEqual((row['bad'],row['full'],row['effective']),(0.,1.,1.))
                self.assertAlmostEqual(row['ground'],expected,delta=.00003)

    def test_date_line_and_four_real_neighbours(self):
        # x=5759 and x=0 are the geographically adjacent columns, even
        # though the directory is in increasing numeric order.
        path = self.delta((0,2000,self.block(200)),(5759,2000,self.block(100)),
                          (0,2001,self.block(400)),(5759,2001,self.block(300)))
        lat,_ = self.geo(5759,2000,224.5,224.5)
        west,east,middle,adjacent = self.samples(path,(lat,-180),(lat,180),
                                                (lat,180-.5/3600),(lat,-180+.5/3600))
        self.assertEqual(west['ground'],east['ground'])
        self.assertEqual(west['ground'],300.)
        self.assertEqual(middle['ground'],250.)
        self.assertEqual(adjacent['ground'],300.)
        self.assertTrue(all(p['effective']==1 for p in (west,east,middle,adjacent)))
        self.assertEqual(middle['loaded'],4)
        result = run('demblock',self.pack,path,lat,180,0,0)
        self.assertEqual(result.returncode,0,result.stdout)
        stats = self.fields(result.stdout.splitlines()[1])
        self.assertEqual((stats['clipped'],stats['bad']),(0.,0.))
        self.assertLess(stats['seam'],.001)

    def test_missing_cardinal_and_diagonal_fade_to_coarse(self):
        path = self.delta((400,1800,self.block(200)),(401,1800,self.block(200)),
                          (400,1801,self.block(200)))
        core,edge,half,corner,hole,last = self.samples(path,self.geo(400,1800,16),
            self.geo(400,1800,0), self.geo(400,1800,8), self.geo(400,1800,217,217),
            self.geo(401,1801,0,0),self.geo(400,1800,224.5,224.5))
        self.assertEqual([r['weight'] for r in (core,edge,half,corner,hole)],[1.,0.,.5,.75,0.])
        self.assertEqual([r['ground'] for r in (core,edge,half,corner,hole)],[200.,0.,100.,150.,0.])
        self.assertEqual((hole['covered'],hole['bad']),(0.,0.))
        self.assertEqual(last['raw'],200.)  # renormalised three actual corners
        self.assertLess(last['ground'],2.)
        # Independent samples on opposite sides of a complete seam abut
        # the same missing diagonal and must agree at the handover.
        a,b = self.samples(path,self.geo(400,1800,224.9999,217),self.geo(401,1800,.0001,217))
        self.assertAlmostEqual(a['ground'],b['ground'],delta=.01)

    def test_no_wrap_over_a_pole_and_no_cross_region_contamination(self):
        path = self.delta((700,0,self.block(900)),(700,2879,self.block(-430)))
        nlat,lon = self.geo(700,0,112,8)
        slat,_ = self.geo(700,2879,112,217)
        north,south,n,s,ocean = self.samples(path,(90,lon),(-90,lon),(nlat,lon),(slat,lon),(0,180))
        self.assertTrue(all(row['ground']==row['original']==0 for row in (north,south,ocean)))
        self.assertEqual((n['ground'],s['ground']),(450.,-215.))
        self.assertEqual((n['weight'],s['weight']),(.5,.5))

    def test_travel_around_date_line_through_uncovered_terrain_and_back(self):
        path = self.delta((0,2000,self.block(300.)),(5759,2000,self.block(300.)))
        lat,_ = self.geo(5759,2000)
        xs = [0,-128,-1024,-4096,-8192,-1024,0,1024,4096,8192,40030228,-40030228,0]
        result = run("demtrace",self.pack,path,lat,179.999,*(v for x in xs for v in (x,0)))
        self.assertEqual(result.returncode,0,result.stdout)
        rows = [self.fields(line) for line in result.stdout.splitlines()]
        self.assertEqual(len(rows),len(xs))
        self.assertGreater(rows[0]["lon"],179.)
        self.assertLess(rows[1]["lon"],-179.)
        for x,row in zip(xs,rows):
            self.assertEqual(row["x"],x)
            self.assertEqual(row["ground"],0. if abs(x)==8192 else 300.,row)
            self.assertEqual(row["weight"],0. if abs(x)==8192 else 1.)
            self.assertLess(abs(row["collision"]-row["ground"]),.032)
            self.assertEqual(row["bad"],0)
        self.assertEqual(rows[0],rows[-1])

    def test_negative_ground_has_storage_headroom_and_consistent_edges(self):
        path = self.delta((1011,2000,self.block(-430.25)))
        lat,lon = self.geo(1011,2000)
        result = run('demblock',self.pack,path,lat,lon,0,0)
        self.assertEqual(result.returncode,0,result.stdout)
        row,block = map(self.fields,result.stdout.splitlines())
        self.assertEqual((row['ground'],row['original']),(-430.25,0.))
        self.assertEqual(block['clipped'],0)
        self.assertLess(block['error'],.032)
        self.assertLess(block['seam'],.001)

    def test_depression_inside_one_quadrant_does_not_clip_between_the_probes(self):
        # Only 120 m across, inside a single 512 m quadrant. Heights at
        # the centre, corners and side midpoints are all exactly zero.
        dem = np.zeros((225,225))
        dem[102:106,102:106] = -430.
        path = self.delta((2880,1440,self.block(dem)))
        lat,lon = self.geo(2880,1440)
        result = run('demblock',self.pack,path,lat,lon,0,0)
        self.assertEqual(result.returncode,0,result.stdout)
        row,block = map(self.fields,result.stdout.splitlines())
        self.assertEqual(row['ground'],0)
        self.assertEqual(block['clipped'],0)
        self.assertLess(block['error'],.032)
        self.assertLess(block['seam'],.001)

    def test_edwh_survey_precedes_a_conflicting_increment(self):
        x,y = math.floor((LON0+180)*16),math.floor((90-LAT0)*16)
        path = self.delta(*[(a,b,self.block(700.)) for b in range(y-1,y+2) for a in range(x-1,x+2)])
        middle = self.samples(path,(LAT0,LON0))[0]
        self.assertEqual((middle['raw'],middle['full'],middle['effective']),(700.,1.,0.))
        self.assertEqual(middle['ground'],middle['original'])
        self.assertGreater(abs(middle['ground']-middle['raw']),100.)
        lat,lon = geoproj.tm_inverse(3840.,0.,LAT0,LON0)
        rim = self.samples(path,(lat,lon))[0]
        self.assertAlmostEqual(rim['effective'],.5,delta=.0001)
        self.assertAlmostEqual(rim['ground'],rim['original']+(700.-rim['etopo'])*rim['effective'],delta=.002)

    def test_bad_tile_never_blends_as_a_false_zero(self):
        good = self.block(250.)
        point = self.geo(200,1600)
        for damaged in [zlib.compress(b'a'),zlib.compress(b'\xff\xff'*(225*225)),
                        self.block(10000.25),good[:-1],good+b'x']:
            path = self.delta((200,1600,damaged),(201,1600,good))
            bad,repeat,other,rim = self.samples(path,point,point,self.geo(201,1600),self.geo(201,1600,8))
            self.assertEqual((bad['ready'],bad['covered'],bad['bad'],repeat['bad']),(1,0,1,1))
            self.assertEqual(bad['ground'],bad['original'])
            self.assertEqual((other['ground'],rim['ground']),(250.,125.))
        # Correct zlib body but a stale CRC in an otherwise valid directory.
        raw = self.archive([(200,1600,good)])
        raw[64+20] ^= 1
        struct.pack_into('<I',raw,48,zlib.crc32(raw[64:88]))
        with open(path,'wb') as stream:
            stream.write(raw)
        self.assertEqual(self.samples(path,point)[0]['bad'],1)

    def test_incomplete_alias_and_invalid_index_preserve_the_old_world(self):
        tile = self.block(500.)
        original = self.archive([(200,1600,tile),(201,1600,tile)])
        variants = [original[:-1]]
        for pos in (0,4,8,12,16,20,24,28,32,40,48,52,56,60,112):
            data = original.copy()
            data[pos] ^= 1
            variants.append(data)
        for pos,fmt,value in ((64,'I',5760),(68,'I',2880),(88,'I',200),(88,'I',199),
                              (96,'Q',113),(72,'Q',64),(80,'I',0)):
            data = original.copy()
            struct.pack_into('<'+fmt,data,pos,value)
            struct.pack_into('<I',data,48,zlib.crc32(data[64:112]))
            variants.append(data)
        path = os.path.join(self.root,'invalid.bin')
        for data in variants:
            with open(path,'wb') as stream:
                stream.write(data)
            row, = self.samples(path,self.geo(200,1600))
            self.assertEqual((row['ready'],row['bad'],row['covered']),(0,1,0),row)
            self.assertEqual(row['ground'],row['original'])
        absent, = self.samples(os.path.join(self.root,'missing.bin'),self.geo(200,1600))
        self.assertEqual((absent['ready'],absent['bad']),(0,0))

    def test_only_touched_pages_are_decoded_and_eviction_preserves_values(self):
        a,b = self.block(10.),self.block(20.)
        path = self.delta(*[(i,2100,b if i%2 else a) for i in range(2050)])
        indices = [0,256,512,768,1024,1280,1536,1792,2048,2049,*range(1,20),0]
        rows = self.samples(path,*(self.geo(i,2100) for i in indices))
        self.assertEqual(rows[0]['loaded'],1)
        self.assertEqual(rows[-1]['tiles'],2050)
        self.assertLessEqual(rows[-1]['loaded'],len(indices))
        self.assertTrue(all(not row['bad'] and row['ground']==(20 if i%2 else 10)
                            for row,i in zip(rows,indices)))


class Frame(unittest.TestCase):
    """The world frame against the base map (pylib/worldmap.py project: u east, v south) and the game's own compass
    (src/combined_arms_logic.h, src/hud_map.cpp: north +z, east -x)."""

    def test_north_is_plus_z_and_east_minus_x(self) -> None:
        # a hill 2 km north-east of the place, nothing else
        plan = hf.SitePlan('hill', LAT0, LON0, -5120, -5120, 2, 2, [hf.Member('hill', LAT0, LON0, 0.0, 0.0)])
        q = np.full((323, 323), 2000, np.uint16)
        lat, lon = LAT0 + 2000 / 110940.0, LON0 + 2000 / (111320.0 * math.cos(math.radians(LAT0)))
        e, n = geoproj.geo_to_site(lat, lon, LAT0, LON0)
        r, c = round((5120 - float(n)) / 32) + 1, round((float(e) + 5120) / 32) + 1
        q[r - 2:r + 3, c - 2:c + 3] = 2800
        hgt = {(bx, by): hf.encode_heights(q[by * 160:by * 160 + 163, bx * 160:bx * 160 + 163]) for by in range(2) for bx in range(2)}
        coarse = coarse_world(lambda: np.zeros((256, 256)))
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, 'hill.bin')
            with open(path, 'wb') as f:
                f.write(hf.pack([hf.SiteData(plan, {}, hgt)], coarse, 'c'))
            pack = hf.Pack(path)
            try:
                g = hf.SiteGround(pack, 0, 0, 0)
                stream = os.path.join(d, 'hill.STREAM')
                with open(stream, 'wb') as f:
                    f.write(sw.pack_place(sw.Place(sw.RANGE_MAP, 'hill', 'hill', 0, 0, 0.0, g.hash, tuple(g.col), tuple(g.row))))
                h = {}
                for name, x, z in (('NE', -2000, 2000), ('NW', 2000, 2000), ('SE', -2000, -2000), ('SW', 2000, -2000)):
                    h[name] = float(run('at', path, stream, x, z).stdout)
                    self.assertEqual(h[name], g.height(x, z))
            finally:
                pack.close()
        self.assertGreater(h['NE'], 150.0)
        self.assertEqual([h[k] for k in ('NW', 'SE', 'SW')], [0.0] * 3)
        u0, v0 = worldmap.project(LAT0, LON0)
        u1, v1 = worldmap.project(lat, lon)
        self.assertTrue(u1 > u0 and v1 < v0)          # right and up on the base map: -x and +z in the world


def real_folder() -> str | None:
    return os.environ.get('EDF6_WORLDHIRES') or obj_model.model_dir(worldhires_pack.MODEL_DIR)


@unittest.skipUnless(real_folder(), 'the developer\'s hi-res pack is not on this machine')
class Real(unittest.TestCase):
    def test_global_elevation_and_collision(self) -> None:
        folder = real_folder()
        path = os.path.join(folder, worldhires_pack.PACK_FILE)
        stream = os.path.join(folder, sw.place_map("shinjuku") + ".STREAM")
        pack = hf.Pack(path)
        try:
            def cell(x, y):
                x %= 21600
                y = min(10799, max(0, y))
                return max(0, int(pack.coarse_chunk(x // 256, y // 256)[y % 256, x % 256]))

            def reference(lat, lon):
                u = ((lon + 180.) * 60 - .5) % 21600
                v = max(0., min(10799., (90. - lat) * 60 - .5))
                x, y = int(u), int(v)
                a, b = int((u-x)*65536), int((v-y)*65536)
                low = cell(x,y)*(65536-a) + cell(x+1,y)*a
                high = cell(x,y+1)*(65536-a) + cell(x+1,y+1)*a
                return (low*(65536-b) + high*b) >> 16

            for lat, lon in [(90,180),(-90,-180),(0,-180),(0,180),(27.9881,86.925),
                             (-23.5,-46.6),(-33,151),(-1.2,36.7),(90-256/60,256/60-180)]:
                row = run('earth', path, stream, lat, lon)
                self.assertEqual(row.returncode, 0, row.stdout)
                self.assertEqual(int(row.stdout), reference(lat,lon))
                origin = run('origin', path, lat, lon)
                self.assertEqual(origin.returncode, 0, origin.stdout)
                self.assertAlmostEqual(float(origin.stdout.split()[0]),reference(lat,lon)/65536,delta=.001)
            for lat, lon in [(91,0),(0,-181),('nan',0)]:
                self.assertEqual(run('earth', path, stream, lat, lon).returncode, 1)
            # World grid points at the Himalayas, Brazil, Australia, near
            # the pole and the date line. Check both height representations.
            for x,z in [(4982948,440956),(-19359652,1327992),(-2796356,-7476480),
                        (1584,6038924),(-5141668,-2937432)]:
                row = run('travel', path, stream, x, z)
                self.assertEqual(row.returncode, 0, row.stdout)
                lat, lon, raw, collision, queried = map(float, row.stdout.split())
                self.assertAlmostEqual(raw, reference(lat, lon)/65536, delta=.01)
                self.assertAlmostEqual(collision, queried, delta=.001)
                self.assertAlmostEqual(collision, raw, delta=.032)
                if x == 4982948:
                    self.assertGreater(collision, 7800)
                    self.assertAlmostEqual(lat, 27.9881, delta=.0001)
                    self.assertAlmostEqual(lon, 86.925, delta=.0001)
                    edges = run('seams', path, stream, x//1024, z//1024)
                    self.assertEqual(edges.stdout.split()[:4], ['seam','0','clamped','0'], edges.stdout)
        finally:
            pack.close()

    def test_peaks_and_low_valleys_use_the_same_physical_sample(self) -> None:
        folder = real_folder()
        pack = os.path.join(folder, worldhires_pack.PACK_FILE)
        # Fuji's peak in the Gotemba mission and a low point on a mission
        # starting high in the Southern Alps are >2 km above/below spawn.
        for name, bx, bz in (('gotemba', 18, 5), ('minamialps', -20, -20), ('shirakawago', 11, -12)):
            stream = os.path.join(folder, sw.place_map(name) + '.STREAM')
            r = run('seams', pack, stream, bx, bz)
            self.assertEqual(r.returncode, 0, r.stdout)
            self.assertEqual(r.stdout.split()[:4], ['seam', '0', 'clamped', '0'], r.stdout)
            self.assertLess(float(r.stdout.split()[5]), .031)

    def test_extended_region_across_earth_tiles(self) -> None:
        folder = real_folder()
        path = os.path.join(folder, worldhires_pack.PACK_FILE)
        pack = hf.Pack(path)
        self.addCleanup(pack.close)
        for name in ('akiyoshi', 'aso', 'sendai', 'tojinbo'):
            stream = os.path.join(folder, sw.place_map(name) + '.STREAM')
            with open(stream, 'rb') as src:
                p = sw.parse_place(src.read())
            site, east, north = hf.place_origin(pack, name)
            g = hf.SiteGround(pack, site, east, north, (p.col, p.row))
            self.assertEqual(g.hash, p.data_hash)
            self.assertNotEqual(g.loaded_rect, g.rect)
            points = [(x, z) for x in (-81920, -61440, 0, 61440, 81920) for z in (-81920, -61440, 0, 61440, 81920)]
            actual = run('at', path, stream, *(n for pt in points for n in pt))
            self.assertEqual(actual.returncode, 0, actual.stdout)
            regional = run('regional', path, stream, *(n for pt in points for n in pt))
            self.assertEqual(regional.returncode, 0, regional.stdout)
            # Keep checking each historical coarse value exactly, including
            # the nodes now covered by a neighbouring measured DEM.
            self.assertEqual(list(map(int, regional.stdout.split())), [int(g.coarse16(east-x, north+z)) for x,z in points])
            expected = [g.height(*pt) for pt in points]
            # Both the Fukuoka and Shirakawago surveys are reached before
            # the end of another mission's regional projection. Independently
            # project those nodes into the archive and check the full value.
            other = {'akiyoshi':'fukuoka', 'aso':'fukuoka', 'tojinbo':'shirakawago'}.get(name)
            count = 0
            if other:
                index = next(i for i, s in enumerate(pack.sites) if s['id']==other)
                s = pack.sites[index]
                neighbour = hf.SiteGround(pack,index,0,0)
                for i,(x,z) in enumerate(points):
                    e,n = east-x,north+z
                    lat = 90.-(hf.eval_geo(p.row,e,n)+.5)/60.
                    lon = (hf.eval_geo(p.col,e,n)+.5)/60.-180.
                    u,v = geoproj.tm_forward(lat,lon,s['lat0'],s['lon0'])
                    edge = min(u-s['e_min'],s['e_min']+s['nx']*hf.BLOCK_M-u,
                               v-s['n_min'],s['n_min']+s['ny']*hf.BLOCK_M-v)
                    if edge<=0:
                        continue
                    self.assertGreater(edge,s['feather_m'])
                    value = neighbour.height(-round(float(u)*256)/256,round(float(v)*256)/256)
                    expected[i] = math.floor(value*65536)/65536
                    count += 1
            self.assertEqual(count,dict(akiyoshi=2,aso=4,tojinbo=2,sendai=0)[name])
            self.assertEqual(list(map(float,actual.stdout.split())),expected,name)

    def test_places(self) -> None:
        folder = real_folder()
        path = os.path.join(folder, worldhires_pack.PACK_FILE)
        pack = hf.Pack(path)
        try:
            with tempfile.TemporaryDirectory() as d:
                for name in ('prague', 'sakae', 'sendai'):
                    stream = os.path.join(folder, sw.place_map(name) + '.STREAM')
                    with open(stream, 'rb') as f:
                        place = sw.parse_place(f.read())
                    site, e0, n0 = hf.place_origin(pack, name)
                    self.assertEqual((place.site, place.e0, place.n0), (pack.sites[site]['id'], e0, n0))
                    g = hf.SiteGround(pack, site, e0, n0, (list(place.col), list(place.row)))
                    self.assertEqual(g.hash, place.data_hash)
                    # the window whole at 12 m steps, one block whole, and a coarse sweep over the whole site and past its rim
                    for gx, gz, n, step in ((-1500, -1500, 1001, 3), (0, 0, 257, 1), (-8000, -8000, 401, 40)):
                        out = os.path.join(d, 'g.bin')
                        r = run('grid', path, stream, gx, gz, n, n, step, out)
                        self.assertEqual(r.returncode, 0, r.stdout)
                        want = np.stack([g.grid16(gx, gz + j * step, (n - 1) * step + 1, 1)[0, ::step] for j in range(n)])
                        self.assertTrue((np.fromfile(out, '<i8').reshape(n, n) == want).all(), (name, gx, step))
                    for bx, bz in ((0, 0), (-6, -6), (4, 4)):
                        r = run('seams', path, stream, bx, bz)
                        self.assertEqual(r.stdout.split()[:4], ['seam', '0', 'clamped', '0'], r.stdout)
                        print(f'{name} ({bx}, {bz}): {r.stdout.strip()}; origin y {place.origin_y:.0f}, load {run("grid", path, stream, 0, 0, 1, 1, 1, out).stdout.strip()}')
        finally:
            pack.close()

    def test_every_place_file_is_this_packs(self) -> None:
        folder = real_folder()
        pack = hf.Pack(os.path.join(folder, worldhires_pack.PACK_FILE))
        try:
            self.assertEqual(sorted(pack.places), sorted(worldmap.PLACES))
            for name in pack.places:
                with open(os.path.join(folder, sw.place_map(name) + '.STREAM'), 'rb') as f:
                    p = sw.parse_place(f.read())
                self.assertEqual((p.base, p.place), (sw.RANGE_MAP, name))
        finally:
            pack.close()


if __name__ == '__main__':
    EXE = os.path.abspath(sys.argv.pop(1))
    unittest.main()
