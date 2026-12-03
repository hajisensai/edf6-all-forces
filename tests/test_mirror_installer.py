"""The stable mirror uses the published asset bytes and checks the same public feed as the installer."""
import hashlib
import io
import json
from pathlib import Path
import types
import unittest
from unittest.mock import patch

import mirror_installer as mirror


class StableMirrorTest(unittest.TestCase):
    version = '2.10.3'
    blob = b'example release asset'
    digest = hashlib.sha256(blob).hexdigest()

    def release(self):
        return {'id': 42, 'tag_name': 'v' + self.version, 'draft': False, 'prerelease': False,
                'assets': [{'name': 'EDF6VehicleCrew-' + self.version + '.zip', 'state': 'uploaded',
                            'size': len(self.blob), 'digest': 'sha256:' + self.digest}]}

    def test_stable_tag_and_matching_uploaded_installer_required(self):
        for overrides in ({'draft': True}, {'prerelease': True}, {'tag_name': 'nightly'},
                          {'tag_name': 'v2.10.3-rc.1'}, {'tag_name': 'v2.10.03'}, {'assets': []}):
            with self.subTest(overrides=overrides), self.assertRaises(ValueError):
                mirror.installer_asset(self.release() | overrides)
        release = self.release()
        release['assets'][0]['digest'] = None
        with self.assertRaises(ValueError):
            mirror.installer_asset(release)

    def test_superseded_release_does_not_upload(self):
        with patch.object(mirror, 'latest_release', return_value=self.release()), patch.object(mirror.testhub, 'hub_for_dev') as auth:
            mirror.mirror('owner/repo', 'v1.2.3')
            auth.assert_not_called()

    def test_retry_still_ships_exact_asset_and_checks_anonymous_download(self):
        release = self.release()
        asset = release['assets'][0]
        hub = types.SimpleNamespace(site='https://edf6.test')
        verified = []
        uploads = []

        def download(args, check):
            self.assertTrue(check)
            self.assertEqual(args[:7], ['gh', 'release', 'download', release['tag_name'], '--repo', 'owner/repo', '--pattern'])
            Path(args[-1], args[7]).write_bytes(self.blob)

        def upload(client, paths, slot, version, notes):
            self.assertIs(client, hub)
            self.assertEqual(slot, 'installer')
            self.assertEqual(version, self.version)
            uploads.append(Path(paths[0]).read_bytes())
            if len(uploads) == 1:
                raise mirror.testhub.HubUnavailable('HTTP 503')

        url = '/share/installer/' + self.version + '/0/file'
        def anonymous(request, timeout):
            self.assertIsNone(request.get_header('Authorization'))
            verified.append((request.get_method(), request.full_url))
            if request.get_method() == 'GET':
                return io.BytesIO(json.dumps({'slot': 'installer', 'version': self.version, 'files': [{
                    'name': asset['name'], 'sha256': self.digest, 'size_bytes': len(self.blob), 'url': url,
                }]}).encode())
            response = io.BytesIO()
            response.headers = {'Content-Length': str(len(self.blob))}
            return response

        with (patch.object(mirror, 'latest_release', return_value=release), patch.object(mirror.subprocess, 'run', download),
              patch.object(mirror.testhub, 'hub_for_dev', return_value=hub), patch.object(mirror.testhub, '_share', upload),
              patch.object(mirror.testhub, '_open', anonymous), patch.object(mirror.time, 'sleep')):
            mirror.mirror('owner/repo', release['tag_name'])
            self.assertEqual(uploads, [self.blob, self.blob])
            self.assertEqual(verified, [('GET', hub.site + '/share/installer/manifest.json'), ('HEAD', hub.site + url)])
            asset['digest'] = 'sha256:' + '0' * 64
            with self.assertRaisesRegex(ValueError, 'SHA-256'):
                mirror.mirror('owner/repo')
            self.assertEqual(len(uploads), 2)


if __name__ == '__main__':
    unittest.main()
