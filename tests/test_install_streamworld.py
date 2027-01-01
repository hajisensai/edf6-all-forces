"""The map overlay uses real file, ownership, manifest and recovery code."""
from __future__ import annotations

from contextlib import ExitStack
import json
from pathlib import Path
import shutil
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import install_streamworld as sw
import ledger
import make_map_underlay as underlay
from modfiles import atomic_write, sha256
import streamworld
import streamworld_atlas
import streamworld_extend
import streamworld_fringe_props
import streamworld_profiles


class Maps(underlay.Maps):
    def __init__(self, root):
        self.root = root
        self.mods = str(Path(root) / 'Mods/MAP')
        self.stock = {f'{stem}.{ext}': (stem + ext).encode() for stem in
                      ('IG_HEIGEN601', 'IG_CAVE501', 'NW_DANTI01') for ext in ('MAC', 'MAD')}

    def read_stock(self, name):
        return self.stock.get(name)


def profile(name, mac, mad, *, destruct, maps):
    if mac.startswith(b'extended') or mad.startswith(b'extended'):
        raise AssertionError('an already extended file was reused as source')
    full = name in ('AF_STEELTIDE', 'IG_HEIGEN601')
    points = [1., 2.]
    return SimpleNamespace(kind=5 if name == 'IG_CAVE501' else 1, x0=0, x1=100, z0=0, z1=100,
                           sea=0., seed=42, streamed_core=full, remove_ground=(7,) if full else (),
                           west=points, east=points, south=points, north=points,
                           cols=2, rows=2, core=points * 2)


def extend(mac, mad, *, donor, remove_ground, pool_count, fingerprints=None):
    if 'HEIGEN601' in mac.decode() or 'STEELTIDE' in mac.decode():
        assert remove_ground == (7,)
    else:
        assert not remove_ground
    suffix = b'.144' if pool_count == 144 else b''
    return SimpleNamespace(mac=b'extended' + mac + suffix, mad=b'extended' + mad + suffix, pool_count=pool_count)


def quiet(_):
    pass


class PreStream(unittest.TestCase):
    name = 'NW_DANTI01'
    rel = 'MAP/NW_DANTI01.MAC'

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.mods = Path(temp.name) / 'Mods'
        self.live = self.mods / self.rel
        self.live.parent.mkdir(parents=True)
        self.live.write_bytes(b'extended')
        self.old = self.mods / sw._backup(self.name, self.rel)
        self.old.parent.mkdir(parents=True)
        self.maps = SimpleNamespace(read={'NW_DANTI01.MAC': b'effective'}.get,
                                    read_stock={'NW_DANTI01.MAC': b'stock'}.get)

    def source(self, owner=None):
        if owner is not None:
            before = None if owner == sw.OWNER else sha256(b'original')
            row = dict(owner=owner, before=before, after=sha256(b'extended'))
            (self.mods / sw._record(self.name)).write_text(json.dumps({'files': {self.rel: row}}), encoding='utf8')
        prior = sw.receipt_files(self.mods, self.name)
        return sw.pre_stream(self.maps, self.mods, self.name, 'MAC', prior)

    def test_no_receipt_reads_effective_map(self):
        self.assertEqual(self.source(), (b'effective', False))

    def test_stream_owned_reads_stock_despite_installed_file(self):
        self.assertEqual(self.source(sw.OWNER), (b'stock', True))

    def test_backup_precedes_installed_file(self):
        self.old.write_bytes(b'original')
        self.assertEqual(self.source('bigmap'), (b'original', False))

    def test_changed_backup_is_rejected_even_if_installed_file_matches(self):
        self.old.write_bytes(b'changed')
        self.live.write_bytes(b'original')
        with self.assertRaisesRegex(ValueError, '^NW_DANTI01: original MAC checksum mismatch$'):
            self.source('bigmap')

    def test_no_backup_requires_original_installed_file(self):
        self.live.write_bytes(b'original')
        self.assertEqual(self.source('bigmap'), (b'original', False))
        self.live.write_bytes(b'extended')
        with self.assertRaisesRegex(ValueError, '^NW_DANTI01: original MAC checksum mismatch$'):
            self.source('bigmap')


class Overlay(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        # Publish the 100 common blocks and their owners once. Each scenario
        # reopens its own copy of the entire tree, including the real journal.
        # No installed overlay, staging directory or failure state is shared.
        seed = tempfile.TemporaryDirectory()
        cls.addClassCleanup(seed.cleanup)
        cls.seed = Path(seed.name) / 'game'
        book = ledger.Ledger(cls.seed)
        for i in range(streamworld.POOL):
            book.put(streamworld.OWNER, 'MAP/' + streamworld.file_name(i), b'block')
        book.put('bigmap', 'MAP/IG_HEIGEN601.MAC', b'bigmap HEIGEN601')
        book.put('mapunderlay', 'MAP/NW_DANTI01.MAD', b'city-underlay')
        book.put('destruct', 'MAP/NW_DANTI01.DESTRUCT', b'city destruct')
        book.put('navigation', 'MAP/NW_DANTI01.NAVMESH.HKT', b'city nav')
        book.put('streamworld', 'MAP/AF_STREAM_RANGE.MAC', b'base')
        book.put('streamworld', 'MAP/AF_STREAM_RANGE.MAD', b'base')
        book.put('worldhires', 'MAP/AF_PLACE_TEST.STREAM', b'place')
        cls.ship_record = sw._inventories()['land-battleship']
        digests = {}
        for ext in ('MAC', 'MAD', 'NAVMESH.HKT'):
            rel = f'MAP/AF_STEELTIDE.{ext}'
            data = rel.encode()
            book.put('land-battleship', rel, data)
            digests[rel] = sha256(data)
        book.put('land-battleship', cls.ship_record, json.dumps({'revision': 'demo', 'files': digests}).encode())

    def setUp(self):
        self.scope = ExitStack()
        self.addCleanup(self.scope.close)
        self.top = Path(self.scope.enter_context(tempfile.TemporaryDirectory()))
        self.root = self.top / 'game'
        self.mods = self.root / 'Mods'
        self.stage = self.top / 'stage'
        shutil.copytree(self.seed, self.root, copy_function=shutil.copyfile)
        self.book = ledger.Ledger(self.root)
        self.scope.enter_context(patch.object(underlay, 'Maps', Maps))
        self.scope.enter_context(patch.object(streamworld, 'range_problem', return_value=None))
        self.digests = {'ig_heigen507_2.fmb': '1' * 64}
        self.scope.enter_context(patch.object(sw, 'plain_fingerprints', return_value=self.digests))
        self.scope.enter_context(patch.object(streamworld_extend, 'template', return_value=True))
        self.scope.enter_context(patch.object(streamworld_extend, 'extend', side_effect=extend))
        self.scope.enter_context(patch.object(streamworld_profiles, 'profile', side_effect=profile))
        self.scope.enter_context(patch.object(streamworld_atlas, 'build', return_value={sw.ATLAS: b'private atlas'}))
        props = {f'AF_FRINGE_HOUSES.{ext}': b'asset' for ext in ('IDX', 'MAC', 'MAD', 'RAB')}
        props['AF_FRINGE.PROPS'] = b'props'
        self.scope.enter_context(patch.object(streamworld_fringe_props, 'build', return_value=props))
        self.base = self.snapshot()

    def test_baseline_replays_a_private_copy_of_every_file(self):
        source = ledger.Ledger(self.seed)
        self.assertEqual(len(self.base), streamworld.POOL + 11)
        self.assertEqual(self.book.files, source.files)
        self.assertEqual({p.relative_to(self.root) for p in self.root.rglob('*') if p.is_file()},
                         {p.relative_to(self.seed) for p in self.seed.rglob('*') if p.is_file()})
        for path in self.seed.rglob('*'):
            if path.is_file():
                copy = self.root / path.relative_to(self.seed)
                self.assertFalse(path.samefile(copy), path)
                self.assertEqual(copy.read_bytes(), path.read_bytes(), path)

    def snapshot(self):
        book = ledger.Ledger(self.root)
        return {k: (e['owners'], e['sha'], Path(book.disk(k)).read_bytes())
                for k, e in book.files.items()}

    def install(self, **kwargs):
        return sw.install(self.root, say=quiet, **kwargs)

    def test_rebake_rejects_changed_geometry_before_caching(self):
        import rebuild_navigation as nav
        maps = SimpleNamespace(read=lambda name: (b'mac', b'mad'), key=lambda name: 'changed')
        with patch.object(nav, '_worker_maps', return_value=maps), patch.object(nav.mapcache, 'Memo') as memo:
            memo.return_value.lookup.return_value = None
            with self.assertRaisesRegex(ValueError, 'changed while queued'):
                nav._bake(str(self.root), 'NW_DANTI01', 'old')
            memo.return_value.store.assert_not_called()

    def test_navigation_requires_mount_ownership_even_for_unchanged_bytes(self):
        name = 'NW_DANTI01'
        self.install()
        book = ledger.Ledger(self.root)
        record = sw._record(name)
        live = f'MAP/{name}.MAD'
        for rel in (record, live, sw._backup(name, live)):
            row = book.files[ledger.key(rel)]
            with patch.dict(row, owners=['navigation']):
                with self.assertRaises(ValueError, msg=rel):
                    sw.navigation_sources(book, name)
        Path(book.disk(record)).unlink()
        with self.assertRaises(ValueError):
            sw.navigation_sources(book, name)
        del book.files[ledger.key(record)]
        with self.assertRaises(ValueError):
            sw.navigation_sources(book, name)

    def test_navigation_before_and_after_mount(self):
        import nav_geometry
        import modfiles

        name = 'NW_DANTI01'
        stock = Maps(self.root)
        archive = SimpleNamespace(path='Root.cpk', base=0)
        entry = dict(FileOffset=10, FileSize=10, ExtractSize=10)
        stock._entry = lambda file: (archive, entry)
        stock.names = lambda: [name]
        self.scope.enter_context(patch.object(nav_geometry.rootcpk, 'MapOverlay', return_value=stock))
        self.scope.enter_context(patch.object(nav_geometry.mapcache, 'stock_sha',
                                              side_effect=lambda _a, _r, _w, read: sha256(read())))

        def geometry():
            maps = nav_geometry.Maps(self.root)
            maps.e6 = SimpleNamespace(fingerprint=lambda file: [10, 42])
            return maps

        original = geometry()
        key = original.key(name)
        pair = (stock.stock[name + '.MAC'], b'city-underlay')
        self.assertEqual(original.read(name), pair)
        self.install()
        for folder in (self.mods, self.root / modfiles.AF_DIR):
            if folder != self.mods:
                self.mods.rename(folder)
            mounted = geometry()
            self.assertEqual(mounted.key(name), key)
            self.assertEqual(mounted.read(name), pair)
            for rel in (sw._record(name), 'MAP/' + name + '.MAC', 'MAP/' + name + '.MAD',
                        sw._backup(name, 'MAP/' + name + '.MAD')):
                path = folder / rel
                data = path.read_bytes()
                path.write_bytes(b'changed')
                for fn in (mounted.read, mounted.key):
                    with self.assertRaises(ValueError, msg=rel):
                        fn(name)
                path.write_bytes(data)
            self.assertEqual(mounted.key(name), key)
        stock.stock[name + '.MAC'] = b'new archive'
        for fn in (mounted.read, mounted.key):
            with self.assertRaises(ValueError):
                fn(name)

    def test_read_only_plan_all_maps_and_aliases(self):
        self.assertEqual(sw.enumerate_maps(self.root), ('AF_STEELTIDE', 'IG_CAVE501', 'IG_HEIGEN601', 'NW_DANTI01'))
        self.assertEqual(set(sw.prepare(self.root, 'IG_CAVE501')), {'MAP/IG_CAVE501.FRINGE'})
        for name in ('AF_STREAM_RANGE', 'AF_PLACE_TEST', '../IG_HEIGEN601'):
            with self.assertRaises(ValueError):
                sw.prepare(self.root, name)
        self.assertEqual(self.snapshot(), self.base)
        self.mods.rename(self.root / 'Mods-AllForces')
        city = sw.prepare(self.root, 'NW_DANTI01', mods='Mods-AllForces')
        self.assertEqual(city['MAP/NW_DANTI01.MAD'], b'extendedcity-underlay')
        self.assertFalse(self.mods.exists())

    def test_roundtrip_and_no_second_extension(self):
        self.assertTrue(self.install())
        self.assertEqual((self.mods / 'MAP/NW_DANTI01.MAC').read_bytes(), b'extendedNW_DANTI01MAC')
        self.assertFalse((self.mods / 'MAP/IG_CAVE501.STREAM').exists())
        state = self.snapshot()
        self.assertEqual(state['MAP/AF_STEELTIDE.MAC'][0], ['land-battleship'])
        self.assertEqual(state['MAP/NW_DANTI01.MAD'][0], ['mapunderlay'])
        self.assertEqual(state['MAP/NW_DANTI01.MAC'][0], [sw.OWNER])
        self.assertEqual(state['MAP/NW_DANTI01.NAVMESH.HKT'], self.base['MAP/NW_DANTI01.NAVMESH.HKT'])
        for rel, digest in json.loads(state[self.ship_record][2])['files'].items():
            self.assertEqual(state[rel][1], digest)
        self.assertEqual(sw.prepare(self.root, 'NW_DANTI01')['MAP/NW_DANTI01.MAD'], b'extendedcity-underlay')
        self.assertEqual(self.install(), [])
        self.assertEqual(self.snapshot(), state)
        sw.remove(self.root)
        self.assertEqual(self.snapshot(), self.base)
        self.assertFalse((self.mods / 'MAP/NW_DANTI01.MAC').exists())
        self.assertEqual(sw.remove(self.root), ([], []))

    def stage_all(self):
        ctx = sw.Context(self.root)
        ctx.stage_common(self.stage)
        for name in ctx.names():
            ctx.stage(name, self.stage)

    def test_staged_install_and_bad_sources(self):
        self.stage_all()
        with patch.object(streamworld_extend, 'extend', side_effect=AssertionError('expensive build ran twice')):
            self.install(prepared=self.stage)
            self.assertEqual(self.install(prepared=self.stage), [])
        sw.remove(self.root)
        self.assertEqual(self.snapshot(), self.base)
        self.book.put('destruct', 'MAP/NW_DANTI01.DESTRUCT', b'updated')
        original = self.snapshot()
        with self.assertRaisesRegex(ValueError, 'source'):
            self.install(prepared=self.stage)
        self.assertEqual(self.snapshot(), original)

    def test_changed_plant_data_invalidates_staged_terrain(self):
        self.stage_all()
        self.digests['ig_heigen507_2.fmb'] = '2' * 64
        with self.assertRaisesRegex(ValueError, 'source'):
            self.install(prepared=self.stage)
        self.assertEqual(self.snapshot(), self.base)

    def test_staged_binding(self):
        self.stage_all()
        path = self.stage / 'MAP/NW_DANTI01.FRINGE'
        data = path.read_bytes()[:-1] + b'!'
        path.write_bytes(data)
        with self.assertRaisesRegex(ValueError, 'staging'):
            self.install(prepared=self.stage)
        self.assertEqual(self.snapshot(), self.base)

    def test_changed_destruction_data_rebuilds_the_bound_profile(self):
        self.install()
        self.book.put('destruct', 'MAP/NW_DANTI01.DESTRUCT', b'new collision cuts')
        with patch.object(streamworld_profiles, 'profile', side_effect=profile) as rebuild:
            self.assertTrue(self.install())
        city = next(c for c in rebuild.call_args_list if c.args[0] == 'NW_DANTI01')
        self.assertEqual(city.kwargs['destruct'], b'new collision cuts')
        self.assertEqual(self.install(), [])
        sw.remove(self.root)
        self.assertEqual((self.mods / 'MAP/NW_DANTI01.DESTRUCT').read_bytes(), b'new collision cuts')

    def test_bounded_worker_path_and_ordinal_assembly(self):
        import model_workers
        observed = []

        def jobs(todo, workers):
            self.assertEqual(workers, 3)
            for fn, args, name in todo:
                observed.append(name)
                yield fn(*args)

        self.addCleanup(sw._worker_context.cache_clear)
        with patch.object(model_workers, 'ordered_jobs', side_effect=jobs):
            self.install(workers=3)
        self.assertEqual(tuple(observed), sw.enumerate_maps(self.root))
        sw.remove(self.root)
        self.assertEqual(self.snapshot(), self.base)

    def test_missing_template_or_unknown_file(self):
        block = self.mods / 'MAP' / streamworld.file_name(1)
        block.write_bytes(b'wrong')
        with self.assertRaisesRegex(ValueError, 'edited'):
            self.install()
        block.write_bytes(b'block')
        target = self.mods / 'MAP/NW_DANTI01.MAC'
        target.write_bytes(b'foreign')
        with self.assertRaisesRegex(FileExistsError, 'edited'):
            self.install()
        self.assertEqual(target.read_bytes(), b'foreign')
        self.assertEqual(self.snapshot(), self.base)

    def test_interrupted_publication_before_ledger_update(self):
        # The filesystem replacement can precede its journal entry. Test
        # against both a new CPK override and a previously owned MAD.
        original_put = ledger.Ledger.put
        for trigger in ('MAP/NW_DANTI01.MAD', 'MAP/NW_DANTI01.MAC', 'MAP/NW_DANTI01.STREAM'):
            fired = []

            def fail_once(book, owner, rel, data, **kw):
                if not fired and rel == trigger:
                    fired.append(rel)
                    atomic_write(book.disk(rel), data)
                    raise OSError('simulated outage')
                return original_put(book, owner, rel, data, **kw)
            with patch.object(ledger.Ledger, 'put', fail_once):
                with self.assertRaisesRegex(OSError, 'outage'):
                    self.install()
            self.assertTrue(fired)
            self.assertEqual(self.snapshot(), self.base)
            self.assertFalse((self.mods / 'MAP/NW_DANTI01.MAC').exists())

    def test_manual_edit_blocks_destructive_undo(self):
        self.install()
        target = self.mods / 'MAP/NW_DANTI01.MAD'
        target.write_bytes(b'new mod geometry')
        with self.assertRaisesRegex(ValueError, 'changed'):
            sw.remove(self.root)
        self.assertEqual(target.read_bytes(), b'new mod geometry')
        self.assertTrue((self.mods / sw._backup('NW_DANTI01', 'MAP/NW_DANTI01.MAD')).is_file())

    def test_preparation_must_not_overwrite_installed_files(self):
        ctx = sw.Context(self.root)
        for target in (self.root, self.mods, self.mods / 'MAP'):
            with self.assertRaisesRegex(ValueError, 'staging directory'):
                ctx.stage('AF_STEELTIDE', target)
        self.assertEqual(self.snapshot(), self.base)

    def test_interrupted_receipt_and_backup_can_resume(self):
        original_put = ledger.Ledger.put
        for trigger in (sw._record('AF_STEELTIDE'), sw._backup('NW_DANTI01', 'MAP/NW_DANTI01.MAD')):
            def writing_private(book, owner, rel, data, **kw):
                if rel == trigger:
                    atomic_write(book.disk(rel), data)
                    raise OSError('interrupted undo write')
                return original_put(book, owner, rel, data, **kw)

            with patch.object(ledger.Ledger, 'put', writing_private):
                with self.assertRaisesRegex(OSError, 'interrupted'):
                    self.install()
            self.assertEqual(self.snapshot(), self.base)
            self.assertTrue(self.install())
            sw.remove(self.root)
            self.assertEqual(self.snapshot(), self.base)

    def test_missing_live_receipt_is_not_assumed_retired(self):
        self.install()
        (self.mods / sw._record('NW_DANTI01')).unlink()
        with self.assertRaisesRegex(ValueError, 'receipt'):
            sw.remove(self.root)
        self.assertTrue((self.mods / 'MAP/NW_DANTI01.STREAM').exists())

    def test_retired_receipt_survives_interrupted_uninstall(self):
        self.install()
        original_release = ledger.Ledger.release

        def dropping(book, owner, rels, **kw):
            if rels == [sw._record('NW_DANTI01')]:
                Path(book.disk(rels[0])).unlink()
                raise OSError('receipt removed before journal')
            return original_release(book, owner, rels, **kw)

        with patch.object(ledger.Ledger, 'release', dropping):
            with self.assertRaisesRegex(OSError, 'journal'):
                sw.remove(self.root)
        sw.remove(self.root)
        self.assertEqual(self.snapshot(), self.base)

    def test_source_inventory_adopts_only_its_own_geometry(self):
        marker = sw._inventories()['mushroom_district']
        rels = ('MAP/MI_MUSHROOM_DISTRICT.MAC', 'MAP/MI_MUSHROOM_DISTRICT.MAD')
        for rel in rels:
            self.book.put('mushroom_district', rel, b'original')
        self.book.put('mushroom_district', marker, json.dumps({r: sha256(b'original') for r in rels}).encode())
        before = self.snapshot()
        self.install()
        hashes = json.loads((self.mods / marker).read_bytes())
        self.assertEqual(hashes, {r: sha256((self.mods / r).read_bytes()) for r in rels})
        sw.remove(self.root)
        self.assertEqual(self.snapshot(), before)

    def _hundred(self):
        # A deployed version used a shared 100-slot pool for this mission too.
        with patch.object(streamworld, 'STEEL_POOL', streamworld.POOL):
            self.install()
        path = sw._record(sw.STEEL)
        old = json.loads((self.mods / path).read_bytes())
        old.pop('sources', None)
        self.book.put(sw.OWNER, path, sw._encode(old))
        self.assertFalse((self.mods / 'MAP/EDF6SW_BLK_100.FMB').exists())
        return self.snapshot()

    def test_steel_only_upgrade_preserves_all_other_maps_and_rolls_back(self):
        baseline = self._hundred()
        ctx = sw.Context(self.root)
        ctx.stage(sw.STEEL, self.stage)
        before = (self.mods / 'MAP/NW_DANTI01.MAC').stat().st_mtime_ns
        written = sw.install_map(self.root, prepared=self.stage)
        self.assertEqual(len([p for p in written if p.endswith('.FMB')]), 44)
        self.assertEqual(streamworld.HEAD.unpack_from((self.mods / 'MAP/AF_STEELTIDE.STREAM').read_bytes())[2], 144)
        self.assertEqual(streamworld.HEAD.unpack_from((self.mods / 'MAP/NW_DANTI01.STREAM').read_bytes())[2], 100)
        for path in sw._extra(sw.STEEL):
            self.assertEqual((self.mods / path).read_bytes(), b'block')
        self.assertEqual(sw.install_map(self.root, prepared=self.stage), [])
        self.assertEqual((self.mods / 'MAP/NW_DANTI01.MAC').stat().st_mtime_ns, before)
        for rel, digest in json.loads((self.mods / self.ship_record).read_bytes())['files'].items():
            self.assertEqual(digest, sha256((self.mods / rel).read_bytes()))
        self.assertTrue(sw.rollback_map(self.root))
        self.assertEqual(self.snapshot(), baseline)
        self.assertFalse((self.mods / 'MAP/EDF6SW_BLK_143.FMB').exists())
        sw.remove(self.root)
        self.assertEqual(self.snapshot(), self.base)

    def test_upgrade_blocks_missing_or_tampered_fmb(self):
        baseline = self._hundred()
        ctx = sw.Context(self.root)
        ctx.stage(sw.STEEL, self.stage)
        (self.stage / 'MAP/EDF6SW_BLK_113.FMB').write_bytes(b'not the template')
        with self.assertRaisesRegex(ValueError, 'staging'):
            sw.install_map(self.root, prepared=self.stage)
        self.assertEqual(self.snapshot(), baseline)
        stamp = self.stage / sw._record(sw.STEEL)
        bad = json.loads(stamp.read_bytes())
        bad['outputs']['MAP/EDF6SW_BLK_113.FMB'] = sha256(b'not the template')
        stamp.write_bytes(sw._encode(bad))
        with self.assertRaisesRegex(ValueError, 'common pool'):
            sw.install_map(self.root, prepared=self.stage)
        self.assertEqual(self.snapshot(), baseline)
        path = self.mods / 'MAP/EDF6SW_BLK_128.FMB'
        path.write_bytes(b'foreign')
        with self.assertRaises(FileExistsError):
            sw.install_map(self.root)
        self.assertEqual(path.read_bytes(), b'foreign')
        self.assertEqual(self.snapshot(), baseline)

    def test_interrupted_steel_upgrade_restores_entire_previous_deployment(self):
        baseline = self._hundred()
        original = ledger.Ledger.put
        for trigger in ('MAP/EDF6SW_BLK_121.FMB', 'MAP/AF_STEELTIDE.MAC', sw._record(sw.STEEL)):
            errors = []

            def fail_once(book, owner, rel, data, **kw):
                if rel == trigger and not errors:
                    atomic_write(book.disk(rel), data)
                    errors.append(rel)
                    raise OSError('power loss before ledger')
                return original(book, owner, rel, data, **kw)

            with patch.object(ledger.Ledger, 'put', fail_once):
                with self.assertRaisesRegex(OSError, 'power loss'):
                    sw.install_map(self.root)
            self.assertEqual(errors, [trigger])
            self.assertEqual(self.snapshot(), baseline)
            self.assertFalse((self.mods / 'MAP/EDF6SW_BLK_121.FMB').exists())

    def test_no_steel_no_extra_blocks_and_direct_uninstall(self):
        self.book.release('land-battleship')
        baseline = self.snapshot()
        self.install()
        self.assertFalse((self.mods / 'MAP/EDF6SW_BLK_100.FMB').exists())
        self.assertFalse((self.mods / sw._record(sw.STEEL)).exists())
        sw.remove(self.root)
        self.assertEqual(self.snapshot(), baseline)

    def test_uninstall_after_successful_upgrade(self):
        self._hundred()
        sw.install_map(self.root)
        sw.remove(self.root)
        self.assertEqual(self.snapshot(), self.base)

    def test_checkpoint_retirement_interruption(self):
        baseline = self._hundred()
        sw.install_map(self.root)
        original_release = ledger.Ledger.release

        def fail_at_retirement(book, owner, rels, **kw):
            if rels == [sw._CHECKPOINT]:
                Path(book.disk(sw._CHECKPOINT)).unlink()
                raise OSError('power loss after checkpoint unlink')
            return original_release(book, owner, rels, **kw)

        with patch.object(ledger.Ledger, 'release', fail_at_retirement):
            with self.assertRaisesRegex(OSError, 'power loss'):
                sw.rollback_map(self.root)
        sw.rollback_map(self.root)
        self.assertEqual(self.snapshot(), baseline)

    def test_corrupt_backup_is_detected_before_removal(self):
        self.install()
        original = self.mods / sw._backup('NW_DANTI01', 'MAP/NW_DANTI01.MAD')
        original.write_bytes(b'corrupt')
        with self.assertRaisesRegex(ValueError, 'original missing'):
            sw.remove(self.root)
        self.assertTrue((self.mods / 'MAP/AF_STEELTIDE.STREAM').is_file())
        self.assertTrue((self.mods / sw.PROPS).is_file())


if __name__ == '__main__':
    unittest.main()
