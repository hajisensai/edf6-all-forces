"""Offline checks for the public pack and its private input."""
from pathlib import Path
import os
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import vehicle_pack as vp
import install_landship


class PackTest(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.path = Path(d.name) / 'pack.zip'
        self.objects = {name: name.encode() for name in vp.mission.OBJECT_FILES}

    def test_seed_excludes_everything_else(self):
        with patch.object(vp.mission, 'read_ship', return_value={
                **self.objects, vp.mission.PLUGIN: b'old', 'private.ini': b'secret'}), \
                patch('land_battleship.audit'):
            vp.seed(Path('.'), self.path)
        self.assertEqual(vp.read(self.path, release=False), self.objects)
        with self.assertRaises(ValueError):
            vp.read(self.path, release=True)

    def test_pack_replaces_and_checks_plugin(self):
        src = self.path.with_name('source.zip')
        vp.write(src, self.objects, release=False)
        dll = f'LANDSHIP_REVISION={vp.landship_revision.REVISION}\0'.encode()
        with patch.object(vp.ship, 'plugin', return_value=dll), patch('land_battleship.audit'):
            vp.package(src, self.path)
            self.assertEqual(vp.read(self.path, release=True)[vp.mission.PLUGIN], dll)
        with patch.object(vp.ship, 'plugin', return_value=b'other'), self.assertRaises(ValueError):
            vp.read(self.path, release=True)

    def test_damage_revision_and_foreign_files(self):
        for fault in ('stale', 'damage', 'missing', 'foreign'):
            payload = self.objects.copy()
            if fault == 'missing':
                payload.pop(next(iter(payload)))
            elif fault == 'damage':
                payload[next(iter(payload))] = b'wrong'
            elif fault == 'foreign':
                payload['../other'] = b'wrong'
            with zipfile.ZipFile(self.path, 'w') as z:
                for name, raw in payload.items():
                    z.writestr(name, raw)
                z.writestr(vp.RECORD, b'{}' if fault == 'stale' else vp.record(self.objects))
            with self.subTest(fault=fault), self.assertRaises(ValueError):
                vp.read(self.path, release=False)

    def test_pin(self):
        for pin in ('', 'https://example.com', '12:abc', '300000001:'+'f'*64):
            with self.assertRaises(ValueError):
                vp.ci(pin, self.path)
        with patch('hydrate_release_models.fetch') as get, patch.object(vp, 'package') as pack:
            vp.ci('12:'+'f'*64, self.path)
            self.assertTrue(get.call_args.kwargs['private'])
            self.assertEqual(get.call_args.args[0], '/api/ci/release-models/'+'f'*64+'.zip')
            self.assertEqual(pack.call_args.args[0], get.call_args.args[1])

    def test_published_input(self):
        # Exercise the real pin on PRs, before a release gets access to private inputs.
        path = Path(__file__).resolve().parents[1] / 'data/landship-release-input.txt'
        pin = path.read_text(encoding='ascii').strip()
        with patch('hydrate_release_models.fetch') as get, patch.object(vp, 'package') as pack:
            vp.ci(pin, self.path)
        size, digest = pin.split(':')
        get.assert_called_once_with(f'/api/ci/release-models/{digest}.zip',
                                    get.call_args.args[1], int(size), digest, private=True)
        pack.assert_called_once_with(get.call_args.args[1], self.path)

    def test_normal_installer_resource(self):
        import build_release
        import install_assets
        dll = f'LANDSHIP_REVISION={vp.landship_revision.REVISION}\0'.encode()
        files = {**self.objects, vp.mission.PLUGIN: dll}
        with patch.object(vp.ship, 'plugin', return_value=dll):
            vp.write(self.path, files, release=True)
            with patch.object(build_release, 'ROOT', str(self.path.parent)), \
                    patch.object(build_release, 'WORK', str(self.path.parent)), \
                    patch.object(build_release.wt_sound, 'out_names', return_value=[]), \
                    patch.dict(os.environ, EDF6VC_MODELS='release', EDF6VC_VEHICLES=str(self.path)):
                build_release.pack_assets()
        self.path.unlink()
        with zipfile.ZipFile(self.path.parent / 'installer-assets.zip') as assets, \
                patch.object(install_assets, 'archive', return_value=assets), \
                patch.object(sys, 'frozen', True, create=True), \
                patch.object(vp.ship, 'plugin', side_effect=AssertionError('runtime read a build tool')):
            self.assertTrue(install_landship.supplied())
            self.assertEqual(install_landship.payload(), files)

    def test_existing_install_and_foreign_file(self):
        import ledger
        game = str(self.path.parent)
        book = ledger.Ledger(game)
        dll = vp.mission.PLUGIN
        untouched = 'OBJECT/UNRELATED.SGO'
        book.put(vp.mission.OWNER, dll, b'prior version')
        book.put(vp.mission.OWNER, untouched, b'other writer')
        install_landship.preflight(game)
        disk = Path(book.disk(dll))
        disk.write_bytes(b'player edit')
        with self.assertRaises(FileExistsError):
            install_landship.preflight(game)
        _, kept = install_landship.remove(game)
        self.assertIn(str(disk).lower(), [p.lower() for p in kept])
        self.assertEqual(disk.read_bytes(), b'player edit')
        self.assertEqual(Path(book.disk(untouched)).read_bytes(), b'other writer')
        disk.unlink()
        ledger.Ledger(game).put(vp.mission.OWNER, dll, b'new version')
        install_landship.remove(game)
        self.assertFalse(disk.exists())

    def test_bad_plugin_revision(self):
        raw = {**self.objects, vp.mission.PLUGIN: b'LANDSHIP_REVISION=1\0'}
        with zipfile.ZipFile(self.path, 'w') as z:
            for name, value in raw.items():
                z.writestr(name, value)
            z.writestr(vp.RECORD, vp.record(raw))
        with self.assertRaisesRegex(ValueError, 'revision mismatch'):
            vp.read_payload(self.path, release=True)


if __name__ == '__main__':
    unittest.main()
