"""Exercise the exact sidecar GitHub publishes and Cloudflare mirrors, including oversized release bundles."""
import hashlib
import io
import json
from pathlib import Path
import shutil
import tempfile
import types
import unittest
from unittest.mock import patch
import zipfile

import mirror_installer as mirror
import release_index


def release_zip(path: Path) -> int:
    """A stored release ZIP with its file index as the last member, as tools/build_release.py writes it."""
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_STORED) as z:
        z.writestr('EDF6VehicleCrew安装器.exe', bytes(range(256)) * 3)
        z.writestr('models/a.txt', b'model')
    release_index.append(path)
    return path.stat().st_size


class StableMirrorTest(unittest.TestCase):
    def test_standalone_entry_uses_only_stdlib(self):
        import subprocess
        import sys
        subprocess.run([sys.executable, '-E', '-S', mirror.__file__, '--help'],
                       stdout=subprocess.DEVNULL, check=True)

    tag = 'v2.10.3'
    version = '2.10.3'

    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.zip = self.root / 'EDF6VehicleCrew-2.10.3.zip'
        self.exe = self.root / mirror.SETUP
        self.size = release_zip(self.zip)
        self.exe.write_bytes(b'MZ exe')
        self.out = self.root / 'assets'
        self.hub = types.SimpleNamespace(site='https://edf6.test')
        self.enterContext(patch.object(mirror.testhub, 'SHARE_PART', 256))

    def prepare(self):
        mirror.prepare(self.tag, self.zip, self.exe, self.out)
        assets = [{'name': p.name, 'state': 'uploaded', 'size': p.stat().st_size,
                   'digest': 'sha256:' + hashlib.sha256(p.read_bytes()).hexdigest()} for p in self.out.iterdir()]
        return {'id': 42, 'tag_name': self.tag, 'draft': False, 'prerelease': False, 'assets': assets}

    def download(self, args, check):
        self.assertTrue(check)
        self.assertEqual(args[:7], ['gh', 'release', 'download', self.tag, '--repo', 'owner/repo', '--pattern'])
        shutil.copyfile(self.out / args[7], Path(args[-1], args[7]))

    def test_sidecar_and_mirror_for_small_and_multipart_github_assets(self):
        for limit in (1 << 20, self.size):
            with self.subTest(limit=limit), patch.object(mirror, 'ASSET_LIMIT', limit):
                release = self.prepare()
                manifest = json.loads((self.out / mirror.SIDECAR).read_bytes())
                parts = manifest['files'][0]['parts']
                self.assertEqual([p['offset'] for p in parts], list(range(0, self.size, 256)))
                self.assertEqual(manifest['index'], release_index.locate(self.zip))
                for p in parts:
                    data = self.zip.read_bytes()[p['offset']:p['offset'] + p['length']]
                    self.assertEqual(p['sha256'], hashlib.sha256(data).hexdigest())
                    if limit == self.size:
                        self.assertEqual((self.out / f"{self.zip.name}.{p['name']}").read_bytes(), data)
                self.assertEqual((self.out / self.zip.name).exists(), limit > self.size)
                uploads, checks = [], []

                def upload(client, paths, slot, version, notes, part_size, index):
                    self.assertIs(client, self.hub)
                    self.assertEqual((slot, version, part_size, index), ('installer', self.version, 256, manifest['index']))
                    self.assertEqual([Path(p).read_bytes() for p in paths], [self.zip.read_bytes(), self.exe.read_bytes()])
                    uploads.append(version)
                    if len(uploads) == 1:
                        raise mirror.testhub.HubUnavailable('HTTP 503')

                def anonymous(request, timeout):
                    self.assertIsNone(request.get_header('Authorization'))
                    self.assertEqual(request.get_header('User-agent'), 'EDF6-release-CI')
                    checks.append((request.get_method(), request.full_url))
                    if request.get_method() == 'GET':
                        return io.BytesIO(json.dumps(manifest).encode())
                    size = 6 if request.full_url.endswith('installer.exe') else self.size
                    response = io.BytesIO()
                    response.headers = {'Content-Length': str(size)}
                    return response

                with (patch.object(mirror, 'latest_release', return_value=release),
                      patch.object(mirror.testhub, 'hub_for_dev', return_value=self.hub),
                      patch.object(mirror.subprocess, 'run', self.download), patch.object(mirror.testhub, '_share', upload),
                      patch.object(mirror.testhub, '_open', anonymous), patch.object(mirror.time, 'sleep')):
                    mirror.mirror('owner/repo', self.tag)
                    self.assertEqual(uploads, [self.version] * 2)
                    self.assertEqual(checks, [('GET', self.hub.site + '/share/installer/manifest.json'),
                                              ('HEAD', self.hub.site + manifest['files'][0]['url']),
                                              ('HEAD', self.hub.site + '/download/installer.exe')])
                shutil.rmtree(self.out)

    def test_invalid_tags_and_newer_latest_are_not_published(self):
        for tag in ('v1.2', 'v01.2.3', 'nightly', 'v1.2.3-rc.1'):
            with self.assertRaises(ValueError):
                mirror.version_of(tag)
        release = self.prepare()
        with patch.object(mirror, 'latest_release', return_value=release), patch.object(mirror.testhub, 'hub_for_dev') as auth:
            mirror.mirror('owner/repo', 'v1.2.3')
            auth.assert_not_called()

    def test_reject_bad_github_asset_or_inconsistent_sidecar_before_upload(self):
        release = self.prepare()
        for mismatch in ('digest', 'sidecar'):
            with self.subTest(mismatch=mismatch), tempfile.TemporaryDirectory() as scratch:
                if mismatch == 'digest':
                    self.zip.replace(self.out / self.zip.name)
                    (self.out / self.zip.name).write_bytes(b'wrong')
                else:
                    # GitHub correctly attests this ZIP, but its ranges differ from the sidecar.
                    for a in release['assets']:
                        if a['name'] == self.zip.name:
                            a.update(size=5, digest='sha256:' + hashlib.sha256(b'wrong').hexdigest())
                with patch.object(mirror.subprocess, 'run', self.download), self.assertRaisesRegex(ValueError, 'SHA-256'):
                    mirror.fetch_package('owner/repo', release, Path(scratch), self.version)

    def test_prepare_and_publish_debug_channel(self):
        debug_ver = '2.10.3-build.914b5e4'
        debug_zip = self.root / f'EDF6VehicleCrew-{debug_ver}.zip'
        release_zip(debug_zip)
        manifest = mirror.prepare_debug(debug_ver, debug_zip, self.exe, self.out)
        self.assertEqual(manifest['slot'], 'installer-debug')
        self.assertEqual(manifest['version'], debug_ver)
        self.assertEqual(manifest['files'][0]['url'], f'/share/installer-debug/{debug_ver}/0/file')
        self.assertEqual(manifest['index'], release_index.locate(debug_zip))
        self.assertEqual(json.loads((self.out / mirror.SIDECAR).read_bytes()), manifest)
        for bad in ('2.10.3', 'v2.10.3-build.914b5e4', '2.10.3-build.123', 'nightly'):
            with self.assertRaises(ValueError):
                mirror.debug_version_of(bad)
        checks = []

        def upload(client, paths, slot, version, notes, part_size, index):
            self.assertEqual((slot, version, notes, part_size, index),
                             ('installer-debug', debug_ver, 'push msg', 256, manifest['index']))
            self.assertEqual([Path(p).read_bytes() for p in paths], [debug_zip.read_bytes(), self.exe.read_bytes()])

        def anonymous(request, timeout):
            checks.append((request.get_method(), request.full_url))
            if request.get_method() == 'GET':
                return io.BytesIO(json.dumps(manifest).encode())
            size = 6 if request.full_url.endswith('installer-debug.exe') else self.size
            response = io.BytesIO()
            response.headers = {'Content-Length': str(size)}
            return response

        with (patch.object(mirror.testhub, 'hub_for_dev', return_value=self.hub),
              patch.object(mirror.testhub, '_share', upload),
              patch.object(mirror.testhub, '_open', anonymous)):
            mirror.publish_debug(debug_ver, debug_zip, self.exe, 'push msg')
        self.assertEqual(checks, [('GET', self.hub.site + '/share/installer-debug/manifest.json'),
                                  ('HEAD', self.hub.site + manifest['files'][0]['url']),
                                  ('HEAD', self.hub.site + '/download/installer-debug.exe')])


class ReleaseIndexTest(unittest.TestCase):
    def test_chunks_follow_content_and_index_points_at_stored_member(self):
        import os
        with tempfile.TemporaryDirectory() as scratch:
            body = os.urandom(6 << 20)
            old, new = Path(scratch, 'old.zip'), Path(scratch, 'new.zip')
            for path, data in ((old, body), (new, os.urandom(1000) + body[:3 << 20] + b'patched' + body[3 << 20:])):
                with zipfile.ZipFile(path, 'w', zipfile.ZIP_STORED) as z:
                    z.writestr('big.bin', data)
                    z.writestr('empty.txt', b'')
                pointer = release_index.append(path)
                raw = path.read_bytes()
                index = json.loads(raw[pointer['offset']:pointer['offset'] + pointer['size']])
                self.assertEqual(hashlib.sha256(raw[pointer['offset']:pointer['offset'] + pointer['size']]).hexdigest(),
                                 pointer['sha256'])
                big, empty = index['members']
                self.assertEqual((empty['size'], empty['chunks']), (0, []))
                self.assertEqual(raw[big['offset']:big['offset'] + big['size']], data)
                self.assertEqual(sum(c['length'] for c in big['chunks']), big['size'])
                self.assertTrue(all(c['length'] <= release_index.MAX_CHUNK for c in big['chunks']))
                if path == old:
                    before = {c['sha256'] for c in big['chunks']}
            # An insertion at the front and an edit in the middle leave most chunks byte-identical.
            changed = sum(c['length'] for c in big['chunks'] if c['sha256'] not in before)
            self.assertLess(changed, 3 * release_index.MAX_CHUNK)
            with zipfile.ZipFile(new, 'w', zipfile.ZIP_DEFLATED) as z:
                z.writestr('big.bin', body)
            with self.assertRaisesRegex(ValueError, 'uncompressed'):
                release_index.append(new)


if __name__ == '__main__':
    unittest.main()
