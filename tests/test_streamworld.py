"""pylib/streamworld.py (streamed terrain, install side; docs/re/streamworld-re.md "安装数据格式").
The first classes need no game files: the STREAM file round trip and its refusals, the parking layout (inside the
physics world, a gapless 5 x 5 ring), the render lattice's fold against the height field's fold 0 on a rough surface,
the grid against the plugin's constants (tests/streamworld_guard.py reads the header), and the ledger side (the range's
private map registered, a file dropped from the set released, a changed one kept). The last needs the player's game (skipped without it): the
whole pool built from the stock map and read back, tampering found, the underlay's strip leaving the pool alone."""
from __future__ import annotations

import hashlib
import os
from pathlib import Path
import struct
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import patch

import numpy as np

import bigmap
import fmb
import fmb_build
import gamedir
import ledger
import make_bigmap
import map_build
import map_clone
import map_resources
import map_underlay
import sgo
import stage_steel_terrain as steel_stage
import streamworld as sw
import streamworld_extend as ext
import streamworld_manifest as manifest

GAME = gamedir.find()
LAYER = fmb_build.Layer(color=0, multip=1, tile_color=8.0, tile_multip=128.0)


def fake_files() -> dict[str, bytes]:
    files = {f'MAP/{sw.RANGE_MAP}.{ext}': ext.encode() for ext in ('MAC', 'MAD', 'STREAM')}
    for k in range(sw.POOL):
        files['MAP/' + sw.file_name(k)] = b'fmb%d' % k
    return files


class Stream(unittest.TestCase):
    def test_steel_expands_only_its_own_v3_pool(self):
        before = sw.pack_stream()
        self.assertEqual(sw.pool_count('af_steeltide'), 144)
        for other in (sw.RANGE_MAP, 'IG_HEIGEN601', 'AF_PLACE_SHINJUKU', 'AF_STEELTIDE_TEST', 'NW_DANTI01'):
            self.assertEqual(sw.pool_count(other), 100)
        extra = sw.default_stream(sw.STEEL_POOL)
        data = sw.pack_stream(extra)
        self.assertEqual(sw.parse_stream(data), extra)
        self.assertEqual((extra.count, extra.ring, extra.count - 5), (144, 25, 139))
        self.assertEqual(len(data) - len(before), 44 * sw.ENTRY.size)
        self.assertEqual(before[:8], data[:8])
        self.assertEqual(before[12:], data[12:len(before)])
        self.assertEqual(len({s.model for s in extra.slots}), 144)
        self.assertEqual(len({s.body for s in extra.slots}), 144)
        self.assertEqual(len({(s.x, s.y, s.z) for s in extra.slots}), 144)
        for i, slot in enumerate(extra.slots[sw.POOL:], sw.POOL):
            self.assertEqual(slot.model, f'edf6sw_blk_{i}')
            self.assertEqual(sw.file_name(i), f'EDF6SW_BLK_{i}.FMB')
            self.assertEqual(slot.body, f'{slot.model}.{slot.model}_edf6underlay0')
            self.assertLess(len(slot.body), sw.NAME_BODY)
            self.assertEqual(slot.y, -2200. if i < 125 else -1800.)
            self.assertGreaterEqual(slot.y + sw.HEIGHT_MIN, -sw.WORLD_HALF)
            self.assertLessEqual(slot.y + sw.HEIGHT_MAX, sw.WORLD_HALF)
            self.assertLess(slot.y, sw.SPAWN_RAY_END)
            for n in (slot.x, slot.z):
                self.assertLessEqual(-sw.WORLD_HALF, n)
                self.assertLessEqual(n + sw.BLOCK, sw.WORLD_HALF)
            for s in extra.slots[:i]:
                if (s.x, s.z) == (slot.x, slot.z):
                    self.assertGreaterEqual(abs(s.y - slot.y), 200.)
        with self.assertRaises(IndexError):
            sw.parking(144, sw.STEEL_POOL)
        for count in (99, 101, 143, 145):
            with self.assertRaises(ValueError):
                sw.default_stream(count)
            with self.assertRaises(ValueError):
                ext.extend(b'', b'', donor=None, pool_count=count)

    def test_bound_profile_checks_slots_and_geometry(self):
        rim = [0] * 3
        profile = SimpleNamespace(kind=2, streamed_core=True, seed=1, x0=-4., x1=4., z0=-4., z1=4., sea=0.,
                                  west=rim, east=rim, south=rim, north=rim, cols=3, rows=3, core=[0] * 9, mask=None)
        small, big = sw.pack_stream(), sw.pack_stream(sw.default_stream(sw.STEEL_POOL))
        for name, valid, wrong in ((sw.STEEL_MAP, big, small), ('IG_HEIGEN601', small, big)):
            raw = manifest.pack(name, profile)
            data = manifest.bind_pool(valid, raw)
            self.assertEqual(data[:-manifest.TRAILER.size], valid)
            self.assertEqual(data[-8:], raw[-8:])
            tampered = bytearray(valid)
            tampered[-8] ^= 1
            for bad in (wrong, tampered, valid[:-1]):
                with self.assertRaises(ValueError):
                    manifest.bind_pool(bad, raw)

    def test_round_trip(self) -> None:
        s = sw.default_stream()
        data = sw.pack_stream(s)
        self.assertEqual(len(data), sw.HEAD.size + sw.POOL * sw.ENTRY.size)
        self.assertEqual(sw.parse_stream(data), s)
        self.assertEqual(sw.pack_stream(sw.parse_stream(data)), data)
        self.assertEqual(s.count, 100)
        self.assertEqual((s.block, s.cell, s.samples, s.offset), (1024.0, 4.0, 257, -500.0))
        self.assertEqual(s.scale, float(np.float32(4000.0) / np.float32(65535.0)))
        self.assertEqual(s.flat_q, sw.quantize(0.0))

    def test_fixed_layout(self) -> None:
        data = sw.pack_stream()
        self.assertEqual(data[:4], b'EDSW')
        self.assertEqual(struct.unpack_from('<I', data, 4)[0], sw.VERSION)
        self.assertEqual(struct.unpack_from('<2I', data, 8), (sw.POOL, 25))
        first = data[sw.HEAD.size:sw.HEAD.size + sw.ENTRY.size]
        self.assertTrue(first.startswith(b'edf6sw_blk_00\0'))
        self.assertEqual(first[32:32 + 12], b'edf6sw_blk_0')
        self.assertEqual(struct.unpack_from('<3f', first, 96), sw.parking(0))

    def test_refusals(self) -> None:
        data = sw.pack_stream()
        for bad in (b'XXXX' + data[4:], data[:4] + struct.pack('<I', 1) + data[8:], data[:-1], data + b'\0',
                    data[:sw.HEAD.size - 1], data[:sw.HEAD.size - 2] + struct.pack('<H', 7) + data[sw.HEAD.size:]):
            with self.assertRaises(ValueError):
                sw.parse_stream(bad)


class PlaceFile(unittest.TestCase):
    PLACE = sw.Place(sw.RANGE_MAP, 'chiyoda', 'shinjuku', -4096, 128, 41.0, 0xFEDCBA9876543210,
                     tuple(k / 8 for k in range(15)), tuple(-k / 4 for k in range(15)))

    def test_round_trip_and_size(self) -> None:
        data = sw.pack_place(self.PLACE)
        self.assertEqual(len(data), 400)
        self.assertEqual(sw.parse_place(data), self.PLACE)
        self.assertEqual(struct.unpack_from('<2H', data, 36), (sw.FLAT_Q, sw.KIND_PLACE))

    def test_the_released_packs_version(self) -> None:
        """The model pack's place files are of version 2 (data/release-model-inputs.json pins their bytes). A new number here refuses
        all of them: only with a new pack. The pool's number is its own: it is made on the player's machine by every install."""
        data = sw.pack_place(self.PLACE)
        self.assertEqual(struct.unpack_from('<I', data, 4)[0], 2)
        for other in (1, sw.VERSION):
            with self.assertRaises(ValueError):
                sw.parse_place(data[:4] + struct.pack('<I', other) + data[8:])

    def test_neither_kind_reads_as_the_other(self) -> None:
        with self.assertRaises(ValueError):
            sw.parse_stream(sw.pack_place(self.PLACE))
        with self.assertRaises(ValueError):
            sw.parse_place(sw.pack_stream())

    def test_a_script_names_the_places_own_map(self) -> None:
        self.assertEqual(sw.place_path('shinjuku'), 'app:/Map/AF_PLACE_SHINJUKU.mac')


class Layout(unittest.TestCase):
    def test_parking_inside_the_world(self) -> None:
        seen = set()
        for k in range(sw.POOL):
            x, y, z = sw.parking(k)
            self.assertNotIn((x, y, z), seen)
            seen.add((x, y, z))
            self.assertGreaterEqual(x, -sw.WORLD_HALF)
            self.assertLessEqual(x + sw.BLOCK, sw.WORLD_HALF)
            self.assertGreaterEqual(z, -sw.WORLD_HALF)
            self.assertLessEqual(z + sw.BLOCK, sw.WORLD_HALF)
            self.assertGreaterEqual(y + sw.HEIGHT_MIN, -sw.WORLD_HALF)       # the whole initial box
            self.assertLessEqual(y + sw.HEIGHT_MAX, sw.WORLD_HALF)
            self.assertLess(y + max(sw.FLAT_H, 0.0), sw.SPAWN_RAY_END, 'the game stands the player on it')
        with self.assertRaises(IndexError):
            sw.parking(sw.POOL)

    def test_ring_is_gapless(self) -> None:
        pos = {divmod(k, 5): sw.parking(k) for k in range(sw.RING)}
        for (a, b), (x, y, z) in pos.items():
            if a < 4:   # the neighbour in +x starts where this block ends: one shared edge, no gap, no overlap
                self.assertEqual(pos[(a + 1, b)][0], x + sw.BLOCK)
                self.assertEqual((pos[(a + 1, b)][1], pos[(a + 1, b)][2]), (y, z))
            if b < 4:
                self.assertEqual(pos[(a, b + 1)][2], z + sw.BLOCK)
                self.assertEqual((pos[(a, b + 1)][0], pos[(a, b + 1)][1]), (x, y))

    def test_names(self) -> None:
        for k in range(sw.POOL):
            self.assertEqual(sw.model_name(k), f'edf6sw_blk_{k:02d}')
            self.assertEqual(sw.file_name(k), f'EDF6SW_BLK_{k:02d}.FMB')
            self.assertEqual(sw.body_name(k), f'edf6sw_blk_{k:02d}.edf6sw_blk_{k:02d}{map_underlay.TAG}0')
            self.assertTrue(sw.is_pool_body(sw.body_name(k)))
            self.assertLess(len(sw.body_name(k)), sw.NAME_BODY)
        self.assertFalse(sw.is_pool_body('ig_heigen507_2.ig_Heigen507_2_edf6underlay0'))

    def test_flat_level(self) -> None:
        self.assertEqual(sw.FLAT_Q, 8191)
        self.assertLessEqual(sw.FLAT_H, 0.0)
        self.assertGreater(sw.FLAT_H, -sw.HEIGHT_SCALE)      # floored: under 0 by less than one sample step
        self.assertEqual(sw.parse_stream(sw.pack_stream()).flat_q, sw.FLAT_Q)


class Fold(unittest.TestCase):
    """The render lattice cuts every quad as the height field's fold 0 (a (00, 10, 01) and a (11, 01, 10) triangle)."""

    @staticmethod
    def field(h: np.ndarray, x: float, z: float) -> float:
        i, j = min(int(x // 4), h.shape[1] - 2), min(int(z // 4), h.shape[0] - 2)
        u, v = x / 4 - i, z / 4 - j
        h00, h10, h01, h11 = h[j, i], h[j, i + 1], h[j + 1, i], h[j + 1, i + 1]
        if u + v <= 1.0:
            return h00 + u * (h10 - h00) + v * (h01 - h00)
        return h11 + (1 - u) * (h01 - h11) + (1 - v) * (h10 - h11)

    def test_surface_equals_the_height_field(self) -> None:
        rng = np.random.default_rng(7)
        n = sw.LEAF_CELLS + 1
        h = rng.uniform(-30, 90, (n, n))
        normals = fmb_build.lattice_normals(h, sw.CELL)
        w = np.ones((n, n, 1))
        blob, _ = fmb_build.leaf_blob(h, normals, w, 0.0, 0.0, sw.CELL, 0, 0, (sw.LEAF_CELLS, sw.LEAF_CELLS),
                                      [LAYER], [0], fold_bc=True)
        leaf = fmb._parse_leaf_blob(0, blob)
        v = np.array(leaf.verts, dtype=np.float64)
        tris = np.array(leaf.meshes[0].indices).reshape(-1, 3)
        self.assertEqual(len(tris), 2 * sw.LEAF_CELLS ** 2)
        for t in tris:   # each triangle's plane, sampled at its centroid, is the field's surface there
            p = v[t]
            c = p.mean(0)
            self.assertAlmostEqual(c[1], self.field(h, c[0], c[2]), places=3)
        # every point of the leaf, on whichever triangle holds it
        for _ in range(400):
            x, z = rng.uniform(0, sw.LEAF_CELLS * sw.CELL - 1e-3, 2)
            for t in tris:
                a, b, c = v[t]
                d = (b[0] - a[0]) * (c[2] - a[2]) - (c[0] - a[0]) * (b[2] - a[2])
                l1 = ((x - a[0]) * (c[2] - a[2]) - (c[0] - a[0]) * (z - a[2])) / d
                l2 = ((b[0] - a[0]) * (z - a[2]) - (x - a[0]) * (b[2] - a[2])) / d
                if l1 >= -1e-9 and l2 >= -1e-9 and l1 + l2 <= 1 + 1e-9:
                    y = a[1] + l1 * (b[1] - a[1]) + l2 * (c[1] - a[1])
                    self.assertAlmostEqual(y, self.field(h, x, z), places=3)
                    break
            else:
                self.fail(f'no triangle holds ({x}, {z})')

    def test_the_other_fold_is_not_it(self) -> None:
        n = 5
        h = np.zeros((n, n))
        h[2, 1] = 10.0
        blob = fmb_build.leaf_blob(h, fmb_build.lattice_normals(h, 4.0), np.ones((n, n, 1)), 0.0, 0.0, 4.0, 0, 0, (4, 4),
                                   [LAYER], [0])[0]
        tris = np.array(fmb._parse_leaf_blob(0, blob).meshes[0].indices).reshape(-1, 6)
        self.assertEqual(tuple(tris[0]), (0, 1, 6, 0, 6, 5))      # the default (SK maps): A B D, A D C
        blob = fmb_build.leaf_blob(h, fmb_build.lattice_normals(h, 4.0), np.ones((n, n, 1)), 0.0, 0.0, 4.0, 0, 0, (4, 4),
                                   [LAYER], [0], fold_bc=True)[0]
        tris = np.array(fmb._parse_leaf_blob(0, blob).meshes[0].indices).reshape(-1, 6)
        self.assertEqual(tuple(tris[0]), (0, 1, 5, 6, 5, 1))      # A B C, D C B


class Installed(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.root = self.tmp.name
        os.makedirs(os.path.join(self.root, 'Mods', 'MAP'))

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def put(self, files: dict[str, bytes]) -> list[str]:
        with patch.object(sw, 'range_assets', return_value=files):
            return sw.install_range(self.root)

    def test_register_and_release(self) -> None:
        files = fake_files()
        self.assertEqual(len(self.put(files)), len(files))
        led = ledger.Ledger(self.root)
        self.assertEqual(sorted(led.owned_by(sw.OWNER)), sorted(ledger.key(n) for n in files))
        for name, data in files.items():
            with open(os.path.join(self.root, 'Mods', *name.split('/')), 'rb') as f:
                self.assertEqual(f.read(), data)
        self.assertEqual(self.put(files), [])           # unchanged: nothing written again
        fewer = dict(files)
        gone = 'MAP/' + sw.file_name(sw.POOL - 1)
        del fewer[gone]
        self.put(fewer)
        self.assertFalse(os.path.exists(os.path.join(self.root, 'Mods', *gone.split('/'))))
        led = ledger.Ledger(self.root)
        deleted, kept = led.release(sw.OWNER, sorted(led.owned_by(sw.OWNER)), writer=True)
        self.assertEqual((len(deleted), kept), (len(fewer), []))
        self.assertEqual(os.listdir(os.path.join(self.root, 'Mods', 'MAP')), [])

    def test_a_changed_file_is_kept(self) -> None:
        self.put(fake_files())
        path = os.path.join(self.root, 'Mods', 'MAP', sw.RANGE_MAP + '.STREAM')
        with open(path, 'wb') as f:
            f.write(b'somebody else')
        led = ledger.Ledger(self.root)
        _, kept = led.release(sw.OWNER, sorted(led.owned_by(sw.OWNER)), writer=True)
        self.assertEqual(kept, [path])

    def test_range_problem(self) -> None:
        path = os.path.join(self.root, 'Mods', 'MAP', sw.RANGE_MAP + '.STREAM')
        self.assertIsNotNone(sw.range_problem(self.root))
        with open(path, 'wb') as f:
            f.write(sw.pack_stream())
        self.assertIsNone(sw.range_problem(self.root))

    def test_owner_is_known(self) -> None:
        self.assertIn(sw.OWNER, ledger.OWNERS)


class ExtendedTables(unittest.TestCase):
    @staticmethod
    def scene(*names):
        return SimpleNamespace(edf_name='test', models={n: SimpleNamespace(name=n, ground=True) for n in names},
                               placements=[SimpleNamespace(model=n, pos=(i * 10., 2., 8.), yaw=.15)
                                           for i, n in enumerate(names)])

    def test_model_only_city_retains_original_records_and_resource_links(self):
        scene = self.scene('street', 'house', 'street')
        old = bigmap.Marc(1, [('map.mapb', map_build.mapb(scene, {})), ('map.mapo', map_build.mapo(scene)),
                              ('map.rmpa', b'mission boundaries')])
        src = bigmap.MapB(old.get('map.mapb'))
        mo = bigmap.MapO(old.get('map.mapo'))
        template = ext.Template(src.raw[src.def_off:src.def_off + bigmap.DEF], sgo.write(258, {}), b'')
        with patch.object(ext, '_append_mad', return_value=(b'dummy', 2, 0)):
            result = ext.extend(old.build(), b'dummy', donor=template)
        self.assertFalse(result.replaced_records)
        self.assertEqual((result.first_slot, result.pool_count), (3, sw.POOL))
        self.assertEqual(bigmap.verify(result.mac), [])
        after = bigmap.Marc.parse(result.mac)
        self.assertEqual(after.get('map.rmpa'), b'mission boundaries')
        self.assertEqual(sgo.load(data=after.get('externals.sgo'))['resource'],
                         [sw.file_name(k).lower() for k in range(sw.POOL)])
        self.assertEqual(map_resources.unresolved_resources(result.mac, {'street.mdb', 'house.mdb'},
                                                            {'street.hkt': [], 'house.hkt': []}), [])
        mb = bigmap.MapB(after.get('map.mapb'))
        new = bigmap.MapO(after.get('map.mapo'))
        for i in range(src.rec_n):
            self.assertEqual((mb.def_index(i), mb.pos(i), mb.guid(i)), (src.def_index(i), src.pos(i), src.guid(i)))
            self.assertEqual(map_resources._parts(mo, i), map_resources._parts(new, i))
        for k in range(sw.POOL):
            i = k + result.first_slot
            self.assertEqual(mb.def_name(mb.def_index(i)), sw.model_name(k) + '.fmep')
            self.assertEqual(mb.pos(i), sw.parking(k))
            self.assertEqual(new.ent(i)[4:], bytes(bigmap.ENT - 4))
            e = new.ent_off + i * bigmap.ENT
            self.assertEqual(struct.unpack_from('<ii', new.raw, e + bigmap._i32(new.raw, e)), (0, 8))
        with self.assertRaisesRegex(ValueError, 'already declares'):
            ext.extend(result.mac, b'', donor=template)
        with self.assertRaisesRegex(ValueError, 'not terrain'):
            ext.extend(old.build(), b'', donor=template, remove_ground=(1,))

    def _retired_plain(self):
        names = [n for n in sw.TERRAIN_DEFS if n.endswith('.fmep')]
        names.extend(('ig_heigen507_2_edf6dig1.fmep', 'ig_heigen601_enkeiup_edf6dig1.fmep',
                      'ig_heigen507_2_edf6dig2.fmep'))
        scene = self.scene(*(['field'] * len(names)), 'runway', 'building')
        raw = map_clone.clone_mapb(map_build.mapb(scene, {}), dict(enumerate(names)))
        resources = ['other_mod.sgo', 'ig_heigen507_2.FMB', 'other_mod.fmb', 'ig_heigen601_enkeiright.fmb']
        externals = sgo.write_depth_first(258, {'resource': resources, 'keep': ['unrelated', 42]})
        src = bigmap.Marc(1, [('map.mapb', raw), ('map.mapo', map_build.mapo(scene)),
                              ('externals.sgo', externals)]).build()
        mb = bigmap.MapB(raw)
        donor = ext.Template(mb.raw[mb.def_off:mb.def_off + bigmap.DEF], sgo.write(258, {}), b'')
        # The airport's clone has the same size and geometry but one changed plant byte.
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            for fmb, base in ext.plain_copies(bigmap.Marc.parse(src)).items():
                tail = b'Y' if fmb.endswith('dig2.fmb') else b'X'
                (folder / fmb.upper()).write_bytes(base.encode() + b'geometry' + tail)
            digests = steel_stage.install_streamworld.plain_fingerprints(src, folder, folder)
        self.assertEqual(digests['ig_heigen507_2.fmb'], hashlib.sha256(b'ig_heigen507_2geometryX').hexdigest())
        args = dict(donor=donor, remove_ground=range(len(names)), pool_count=sw.STEEL_POOL, fingerprints=digests)
        with patch.object(ext, '_append_mad', return_value=(b'dummy', len(names), len(names))):
            with patch.object(ext, 'share_retired_plain', return_value=()):
                old = ext.extend(src, b'dummy', **args).mac
            new = ext.extend(src, b'dummy', **args).mac
        return names, old, new, digests

    def test_share_only_retired_plain_and_keep_loader_order(self):
        names, before, after, hashes = self._retired_plain()
        old, new = map(bigmap.Marc.parse, (before, after))
        mb, compact = (bigmap.MapB(m.get('map.mapb')) for m in (old, new))
        self.assertEqual(bigmap.verify(after), [])
        self.assertEqual(map_resources.unresolved_resources(after), [])
        self.assertEqual(old.get('map.mapo'), new.get('map.mapo'))
        self.assertEqual(mb.raw[mb.rec_off:], compact.raw[mb.rec_off:])
        for i in range(mb.rec_n):
            k = mb.def_index(i)
            original = mb.def_name(k)
            self.assertEqual(compact.def_name(k), original.replace('_edf6dig1.', '.'))
        self.assertEqual(sgo.read(new.get('externals.sgo')), (258, {
            'resource': ['other_mod.sgo', 'ig_heigen507_2.FMB', 'other_mod.fmb', 'ig_heigen601_enkeiright.fmb',
                         'ig_heigen601_enkeiup.fmb', 'ig_heigen601_enkeibottom.fmb', 'ig_heigen601_enkeileft.fmb',
                         'ig_heigen507_2_edf6dig2.fmb'] +
                        [sw.file_name(k).lower() for k in range(sw.STEEL_POOL)],
            'keep': ['unrelated', 42]}))
        groups = {sw.fmex_key(n) for n in names}
        self.assertFalse(ext.share_retired_plain(new, set(range(len(names))), groups, hashes))
        self.assertEqual(new.build(), after)

    def test_partial_ground_live_or_unverified_cannot_share(self):
        names, before, _, hashes = self._retired_plain()
        records = set(range(len(names)))
        keys = {sw.fmex_key(n) for n in names}
        for mode in ('partial', 'collision', 'active', 'nan', 'lod', 'not_ground', 'unknown_content'):
            with self.subTest(mode=mode):
                source = bigmap.Marc.parse(before)
                picked, groups = set(records), set(keys)
                verified = hashes
                if mode == 'unknown_content':
                    verified = {}
                elif mode == 'partial':
                    picked.remove(0)
                elif mode == 'collision':
                    groups.remove(sw.fmex_key(names[0]))
                else:
                    raw = bytearray(source.get('map.mapb'))
                    mb = bigmap.MapB(raw)
                    start = mb.def_off + mb.def_index(0) * bigmap.DEF
                    if mode in ('active', 'nan'):
                        struct.pack_into('<f', raw, mb.rec_off + 8, 0 if mode == 'active' else float('nan'))
                    else:
                        bigmap._put(raw, start + (0x24 if mode == 'lod' else 0), 1)
                    source.put('map.mapb', bytes(raw))
                original = list(source.files)
                self.assertFalse(ext.share_retired_plain(source, picked, groups, verified))
                self.assertEqual(source.files, original)

    def test_steel_stage_matches_fresh_install_and_requires_live_pool(self):
        names, before, after, hashes = self._retired_plain()
        rim = [0.] * 3
        profile = SimpleNamespace(kind=2, streamed_core=True, seed=19, x0=-4., x1=4., z0=-4., z1=4., sea=0.,
                                  west=rim, east=rim, south=rim, north=rim, cols=3, rows=3, core=[0.] * 9, mask=None)
        fringe = manifest.pack(sw.STEEL_MAP, profile)
        pool = sw.default_stream(sw.STEEL_POOL)
        stream = manifest.bind_pool(sw.pack_stream(pool), fringe)
        bodies = {slot.model + '.hkt': [SimpleNamespace(name=slot.body)] for slot in pool.slots}
        data, report = steel_stage.candidate(before, bodies, stream, fringe, hashes)
        self.assertEqual(data, after)
        self.assertEqual(report['definitions'], 2)
        self.assertNotIn('ig_heigen507_2_edf6dig2.fmb', report['removed'])
        self.assertEqual(report['slots'], sw.STEEL_POOL)
        for collision, binding, manifest_data in (
                ({**bodies, sw.fmex_key(names[0]): [SimpleNamespace(name='old')]}, stream, fringe),
                ({}, stream, fringe), (bodies, stream[:-1], fringe), (bodies, stream, fringe[:-1])):
            with self.assertRaises(ValueError):
                steel_stage.candidate(before, collision, binding, manifest_data, hashes)

    def test_wide_annulus_requires_replacing_the_whole_plane(self):
        # Make a group of two FMEX placements and two real model records.
        scene = self.scene('ig_heigen507_2', 'ig_heigen507_2', 'st36_outer', 'st36_forward')
        b = bytearray(map_build.mapb(scene, {}))
        field = bigmap.MapB(b).def_off
        struct.pack_into('<i', b, field + 12, len(b) - field - 12)
        b += (sw.GROUND_MODEL + '.fmep\0').encode('utf-16le')
        mb = bigmap.MapB(bytes(b))
        for ids in ((0,), (2,), (0, 1, 3), (4,)):
            with self.assertRaises(ValueError):
                ext._replacement(mb, ids)
        removed, groups, redirect = ext._replacement(mb, (0, 1, 2))
        self.assertEqual(removed, {0, 1, 2})
        self.assertEqual(groups, {'ig_heigen507_2.hkt', 'st36_outer.hkt'})
        self.assertEqual(redirect, {2: 0})
        empty = ext.Template(b[field:field + bigmap.DEF], sgo.write(258, {}), b'')
        after = bigmap.MapB(ext._append_mapb(mb, empty, removed, redirect))
        self.assertEqual(after.def_index(2), 0)
        self.assertEqual(after.pos(3), mb.pos(3))
        mo = bigmap.MapO(ext._append_mapo(bigmap.MapO(map_build.mapo(scene)), 4, redirect))
        self.assertEqual(map_resources._parts(mo, 2), [])
        self.assertEqual(len(map_resources._parts(mo, 3)), 1)


@unittest.skipUnless(GAME, 'needs the game (Chunk02.cpk)')
class Stock(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.mac = make_bigmap.stock_file(GAME, sw.MAP_FILE)
        cls.mad = make_bigmap.stock_file(GAME, sw.COLLISION_FILE)
        cls.files = sw.build(cls.mac, cls.mad, make_bigmap.stock_file(GAME, sw.DONOR_FMB))

    def test_check_passes(self) -> None:
        self.assertEqual(sw.problems(self.files), [])
        self.assertEqual(len(self.files), sw.POOL + 3)

    def test_steel_extra_slots_resolve_their_own_collision_and_shared_file(self):
        donor = ext.template(self.mac, self.mad)
        mb = bigmap.MapB(bigmap.Marc.parse(self.mac).get('map.mapb'))
        terrain = [i for i in range(mb.rec_n) if mb.def_name(mb.def_index(i)).endswith('.fmep')]
        small, big = (ext.extend(self.mac, self.mad, donor=donor, remove_ground=terrain, pool_count=n)
                      for n in (sw.POOL, sw.STEEL_POOL))
        self.assertEqual((small.pool_count, big.pool_count), (100, 144))
        self.assertEqual(small.replaced_records, big.replaced_records)
        old = bigmap.MapB(bigmap.Marc.parse(small.mac).get('map.mapb'))
        arc = bigmap.Marc.parse(big.mac)
        new = bigmap.MapB(arc.get('map.mapb'))
        self.assertEqual(new.rec_n - old.rec_n, 44)
        self.assertEqual(bigmap.verify(big.mac), [])
        for i in range(old.rec_n):
            self.assertEqual((old.guid(i), old.pos(i), old.def_index(i)), (new.guid(i), new.pos(i), new.def_index(i)))
        groups = sw.collision_groups(big.mad)
        self.assertEqual(map_resources.unresolved_resources(big.mac, mad=groups), [])
        filenames = set(map_resources._externals(arc))
        buffers = set()
        for k, slot in enumerate(sw.default_stream(sw.STEEL_POOL).slots):
            index = big.first_slot + k
            self.assertIn(sw.file_name(k).lower(), filenames)
            self.assertEqual(new.pos(index), (slot.x, slot.y, slot.z))
            definition = new.def_name(new.def_index(index))
            self.assertEqual(definition, slot.model + '.fmep')
            body, = groups[sw.fmex_key(definition)]
            self.assertEqual(body.name, slot.body)
            field, x, z = map_underlay.field_of(body.shape)
            self.assertEqual((x, z), (0., 0.))
            buffers.add(field.value['geometry'].target.value['storage'].target)
        self.assertEqual(len(buffers), sw.STEEL_POOL)

    def test_extension_keeps_or_explicitly_replaces_original_ground(self):
        import hkfile
        donor = ext.template(self.mac, self.mad)
        original = bigmap.MapB(bigmap.Marc.parse(self.mac).get('map.mapb'))
        grounds = [i for i in range(original.rec_n) if original.def_name(original.def_index(i)).endswith('.fmep')]
        old_bodies = [b.name for b in hkfile.Physics(hkfile.read(bigmap.Marc.parse(self.mad).get('collision.hkt'))).bodies()]
        for replace in (False, True):
            result = ext.extend(self.mac, self.mad, donor=donor, remove_ground=grounds if replace else ())
            self.assertEqual(bigmap.verify(result.mac), [])
            self.assertEqual(map_resources.unresolved_resources(result.mac, mad=result.mad), [])
            self.assertEqual(result.removed_bodies, len(grounds) if replace else 0)
            self.assertEqual(len(result.replaced_records), len(sw.TERRAIN_DEFS) if replace else 0)
            mb = bigmap.MapB(bigmap.Marc.parse(result.mac).get('map.mapb'))
            for i in range(original.rec_n):
                self.assertEqual(mb.guid(i), original.guid(i))
                self.assertEqual(bigmap.children(mb, i), bigmap.children(original, i))
                if i in result.replaced_records:
                    self.assertLessEqual(mb.pos(i)[1], sw.SINK_FAR)
                else:
                    self.assertEqual(mb.pos(i), original.pos(i))
            tf = hkfile.read(bigmap.Marc.parse(result.mad).get('collision.hkt'))
            bodies = list(hkfile.Physics(tf).bodies())
            keep = [name for name in old_bodies if not replace or not name.lower().startswith(sw.TERRAIN_BODY_PREFIXES)]
            self.assertEqual([b.name for b in bodies], keep + [sw.body_name(k) for k in range(sw.POOL)])
            storage = set()
            for b in bodies[len(keep):]:
                self.assertEqual((b.filter_info, b.motion_type), (map_underlay.FILTER_INFO, 0))
                field, x, z = map_underlay.field_of(b.shape)
                self.assertEqual((x, z), (0., 0.))
                storage.add(field.value['geometry'].target.value['storage'].target)
            self.assertEqual(len(storage), sw.POOL)
            with self.assertRaisesRegex(ValueError, 'already declares'):
                ext.extend(self.mac, result.mad, donor=donor)

    def test_every_block_is_one_flat_surface_and_the_ring_has_no_seam(self) -> None:
        import hkfile
        first = fmb.parse(self.files[sw.file_name(0)])
        edge = {}
        for lf in first.leaves.values():
            for x, y, z, *_ in lf.verts:
                edge.setdefault((x, z), set()).add(y)
        self.assertEqual(len(edge), sw.SAMPLES ** 2)
        self.assertTrue(all(len(v) == 1 and abs(next(iter(v)) - sw.FLAT_H) < 1e-6 for v in edge.values()))
        # the fields: the east column of every block is the west column of its neighbour (flat: the same samples)
        tf = hkfile.read(bigmap.Marc.parse(self.files[sw.COLLISION_FILE]).get('collision.hkt'))
        cols = {}
        for b in hkfile.Physics(tf).bodies():
            if sw.is_pool_body(b.name):
                sh = map_underlay.field_of(b.shape)[0]
                st = np.frombuffer(bytes(sh.value['geometry'].target.value['storage'].target.data), dtype='<u2')
                grid = st.reshape(sw.SAMPLES, sw.SAMPLES)       # [z, x]
                cols[b.name] = (grid[:, 0].copy(), grid[:, -1].copy(), grid[0].copy(), grid[-1].copy())
        self.assertEqual(len(cols), sw.POOL)
        for k in range(sw.RING):
            a, b = divmod(k, 5)
            if a < 4:
                self.assertTrue((cols[sw.body_name(k)][1] == cols[sw.body_name(k + 5)][0]).all())
            if b < 4:
                self.assertTrue((cols[sw.body_name(k)][3] == cols[sw.body_name(k + 1)][2]).all())

    def test_tampering_is_found(self) -> None:
        bad = dict(self.files)
        bad[sw.file_name(3)] = self.files[sw.file_name(3)] + b'\0\0\0\0'
        self.assertTrue(any('differs' in p for p in sw.problems(bad)))
        bad = dict(self.files)
        bad[sw.STREAM_FILE] = sw.pack_stream(sw.Stream(sw.POOL, 25, 1024.0, 4.0, 257, -500.0, 1.0, 8191, sw.default_stream().slots))
        self.assertTrue(sw.problems(bad))
        bad = dict(self.files)
        bad[sw.COLLISION_FILE] = self.mad                  # no pool bodies
        self.assertTrue(any('not in the MAD' in p for p in sw.problems(bad)))

    def test_built_twice_is_refused_and_the_stock_is_untouched(self) -> None:
        with self.assertRaises(ValueError):
            sw.build(self.files[sw.MAP_FILE], self.mad, make_bigmap.stock_file(GAME, sw.DONOR_FMB))
        with self.assertRaises(ValueError):
            sw.build(self.mac, self.files[sw.COLLISION_FILE], make_bigmap.stock_file(GAME, sw.DONOR_FMB))
        self.assertEqual(sw.pool_bodies(self.mad), [])

    def test_the_underlay_strip_keeps_the_pool(self) -> None:
        mad = self.files[sw.COLLISION_FILE]
        self.assertEqual(len(sw.pool_bodies(map_underlay.strip(mad))), sw.POOL)
        self.assertEqual(map_underlay.strip(mad), mad)       # nothing but the pool's fields: unchanged

    def test_the_stock_ground_is_gone(self) -> None:
        """No stock ground left to collide with or to draw: its bodies are not in the MAD, its records are sunk (the
        far pieces out of the far camera, the rest inside the physics world), nothing else of a record changed."""
        mb = bigmap.MapB(bigmap.Marc.parse(self.files[sw.MAP_FILE]).get('map.mapb'))
        old = bigmap.MapB(bigmap.Marc.parse(self.mac).get('map.mapb'))
        self.assertEqual(mb.rec_n, old.rec_n + sw.POOL)
        sunk_far = 0
        for i in range(old.rec_n):
            name = old.def_name(old.def_index(i)).lower()
            self.assertEqual(mb.def_name(mb.def_index(i)).lower(), name)
            self.assertEqual((mb.guid(i), bigmap.children(mb, i)), (old.guid(i), bigmap.children(old, i)))
            far = name in sw.TERRAIN_DEFS
            sunk_far += far
            dy = sw.SINK_FAR if far else sw.SINK_NEAR
            for a, b, c in zip(mb.pos(i), old.pos(i), (0.0, dy, 0.0)):
                self.assertAlmostEqual(a, b + c, delta=0.5)
            if not far:    # the body of every sunk record stays inside the physics world
                self.assertGreater(mb.pos(i)[1] - 100.0, -sw.WORLD_HALF)
        self.assertEqual(sunk_far, len(sw.TERRAIN_DEFS))
        names = [n for n, *_ in map_underlay.Shapes(bigmap.Marc.parse(self.files[sw.COLLISION_FILE]).get('collision.hkt')).bodies]
        old_names = [n for n, *_ in map_underlay.Shapes(bigmap.Marc.parse(self.mad).get('collision.hkt')).bodies]
        gone = [n for n in old_names if n.lower().startswith(sw.TERRAIN_BODY_PREFIXES)]
        self.assertEqual(len(gone), 5)
        self.assertEqual([n for n in names if n.lower().startswith(sw.TERRAIN_BODY_PREFIXES)], [])
        self.assertEqual([n for n in names if not sw.is_pool_body(n)], [n for n in old_names if n not in gone])

    def test_underlay_has_nothing_of_the_stock_ground_to_do(self) -> None:
        import make_map_underlay as mmu

        class Maps(mmu.Maps):
            def read(inner, name, stock=False):    # noqa: N805
                return self.files[name] if not stock and name in self.files else super().read(name, stock)
        base, out, rep = mmu.build_map(Maps(GAME), 'IG_HEIGEN601', clone=False)
        self.assertEqual(len(sw.pool_bodies(out)), sw.POOL)
        self.assertEqual(sw.problems({**self.files, sw.COLLISION_FILE: out}), [])

    def test_a_ground_body_back_or_a_record_up_is_found(self) -> None:
        bad = {**self.files, sw.COLLISION_FILE: self.mad}
        self.assertTrue(any('stock ground' in p for p in sw.problems(bad)))
        bad = {**self.files, sw.MAP_FILE: self.mac}
        self.assertTrue(any('not sunk' in p for p in sw.problems(bad)))

    def test_every_fmep_finds_its_fmb(self) -> None:
        """The 2026-12-14 load crash (EDF.dll+0x1170B7): 0x1169B0 looks a `.fmep` record's `<stem>.fmb` up among the FMBs
        externals.sgo names, then among the MAC's members, and reads +4 of what it gets unchecked. No hand list: the
        built MAC's externals.sgo is completed from its records (bigmap.Marc.build -> map_resources.completed), the stock
        entries first and as they were, the pool's FMBs after them; nothing it needs is unresolved (the MAD's collision
        keys too). With the stock externals.sgo put back and written as it is, the pool's defs are found unresolved
        and problems() says so; built normally the same MAC comes back whole."""
        import map_resources as mr
        mac = self.files[sw.MAP_FILE]
        self.assertEqual(mr.unresolved_resources(mac, mad=self.files[sw.COLLISION_FILE]), [])
        self.assertEqual(mr.unresolved_resources(self.mac), [])
        marc = bigmap.Marc.parse(mac)
        ext = sgo.load(data=marc.get('externals.sgo'))['resource']
        stock = sgo.load(data=bigmap.Marc.parse(self.mac).get('externals.sgo'))['resource']
        self.assertEqual(ext[:len(stock)], stock)
        self.assertEqual(sorted(n.lower() for n in ext[len(stock):]), sorted(sw.file_name(k).lower() for k in range(sw.POOL)))
        for k in range(sw.POOL):
            self.assertIn(sw.file_name(k), self.files)
        marc.put('externals.sgo', bigmap.Marc.parse(self.mac).get('externals.sgo'))
        bad = marc.build(complete=False)
        self.assertEqual(sorted(n.def_name for n in mr.unresolved_resources(bad)),
                         sorted(sw.model_name(k) + '.fmep' for k in range(sw.POOL)))
        self.assertTrue(any('fmep.fmb' in p for p in sw.problems({**self.files, sw.MAP_FILE: bad})))
        self.assertEqual(mr.unresolved_resources(marc.build()), [])

    def test_every_fmep_finds_one_body_by_the_games_key(self) -> None:
        """The 2026-12-14 second run's refusal ("not exactly one body"): a `.fmep` record's collision is the MAD's group
        under `<def name to its last '.'>.hkt`, a body's group `<name to its first '.'>.hkt` (0x152A14 / 0x18C5E0, case
        counts). Each stock ground def finds its one body by that rule; each pool def finds exactly its own body; a pool
        body whose name no longer gives its def's key (another case) leaves its def with none, and problems() says so."""
        import hkfile
        groups = sw.collision_groups(self.mad)
        mb = bigmap.MapB(bigmap.Marc.parse(self.mac).get('map.mapb'))
        stock = [mb.def_name(k) for k in range(mb.def_n) if mb.def_name(k).endswith('.fmep')]
        self.assertEqual(len(stock), 5)
        for d in stock:
            self.assertEqual(len(groups.get(sw.fmex_key(d), [])), 1, d)
        groups = sw.collision_groups(self.files[sw.COLLISION_FILE])
        for k in range(sw.POOL):
            got = groups.get(sw.fmex_key(sw.model_name(k) + '.fmep'), [])
            self.assertEqual([b.name for b in got], [sw.body_name(k)])
        marc = bigmap.Marc.parse(self.files[sw.COLLISION_FILE])
        tf = hkfile.read(marc.get('collision.hkt'))
        body = next(b for b in hkfile.Physics(tf).bodies() if b.name == sw.body_name(7))
        body.value['name'].set_target(tf.string(sw.body_name(7).upper()))
        marc.put('collision.hkt', tf.write())
        found = sw.problems({**self.files, sw.COLLISION_FILE: marc.build()})
        self.assertTrue(any(p.startswith(sw.model_name(7) + '.fmep: its collision key') and 'finds 0 bodies' in p for p in found), found)


if __name__ == '__main__':
    unittest.main()
