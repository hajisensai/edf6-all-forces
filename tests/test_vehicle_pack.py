"""Offline checks for the public pack and its private input."""
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import vehicle_pack as vp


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
        with patch.object(vp.ship, 'plugin', return_value=b'current'), patch('land_battleship.audit'):
            vp.package(src, self.path)
            self.assertEqual(vp.read(self.path, release=True)[vp.mission.PLUGIN], b'current')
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


if __name__ == '__main__':
    unittest.main()
