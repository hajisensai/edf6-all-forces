"""Clean-runner stable model hydration, public ZIP parts, private overlay and package verification."""
from __future__ import annotations

import contextlib
import copy
import hashlib
import http.server
import io
import json
import os
from pathlib import Path
import tempfile
import threading
import unittest
from unittest.mock import patch
import zipfile

import hydrate_release_models as hydrate


class ReleaseInventory(unittest.TestCase):
    def test_pinned_inputs_cover_the_packager_and_checkout(self):
        import build_release
        spec = json.loads(hydrate.SPEC.read_bytes())
        hydrate.validate(spec)
        self.assertEqual({r['path'].split('/')[1] for r in spec['files']}, set(build_release.RELEASE_MODELS))
        for row in spec['files']:
            if row['source'] == 'repo':
                with self.subTest(path=row['path']), (hydrate.ROOT / row['path']).open('rb') as src:
                    hydrate.check_file(src, row['size_bytes'], row['sha256'])


def archive(rows):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w') as z:
        for key, value in rows.items():
            z.writestr(key, value)
    return buf.getvalue()


def fingerprint(data):
    return {'size_bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()}


class Models(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.rows = {'models/a/repo': b'checked in', 'models/b/base': b'shared', 'models/c/extra': b'last'}
        self.base = archive({'unused.bin': b'x' * 32768, 'bundle/models/b/base': self.rows['models/b/base']})
        self.overlay = archive({'models/c/extra': self.rows['models/c/extra']})
        self.chunk = 1024
        chunks = [self.base[i:i+self.chunk] for i in range(0, len(self.base), self.chunk)]
        self.base_url = '/share/models/abcd/0'
        self.private = '/api/ci/release-models/' + fingerprint(self.overlay)['sha256'] + '.zip'
        self.parts = {self.base_url + f'/part-{i:03d}': data for i, data in enumerate(chunks)}
        parts = [{'name': f'part-{i:03d}', 'offset': i*self.chunk, 'length': len(data),
                  'sha256': fingerprint(data)['sha256']} for i, data in enumerate(chunks)]
        src = [{'source': 'repo'}, {'source': 'shared', 'archive': 0, 'entry': 'bundle/models/b/base'}, {'source': 'overlay'}]
        self.spec = {'schema': 1, 'base_version': 'abcd',
                     'archives': [{'name': 'base.zip', 'parts': parts, 'part_base_urls': [self.base_url],
                                   **fingerprint(self.base)}],
                     'overlay': {'url': self.private, **fingerprint(self.overlay)},
                     'files': [{'path': key, **fingerprint(value), **source} for (key,value),source in zip(self.rows.items(),src)]}
        repo = self.root / 'models/a/repo'
        repo.parent.mkdir(parents=True)
        repo.write_bytes(self.rows['models/a/repo'])
        (self.root / 'base.zip').write_bytes(self.base)
        self.local_overlay = self.root / 'extra.zip'
        self.local_overlay.write_bytes(self.overlay)
        self.output = self.root / 'build/models'

    def test_public_parts_and_private_scope(self):
        calls = []
        routes = {**self.parts, self.private: self.overlay}
        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(req):
                calls.append((req.path, req.headers.get('Authorization')))
                if req.path not in routes:
                    req.send_error(404)
                    return
                payload = routes[req.path]
                req.send_response(200)
                req.send_header('Content-Length', str(len(payload)))
                req.end_headers()
                req.wfile.write(payload)

            def log_message(self, *args):
                pass
        with http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server, contextlib.ExitStack() as stack:
            thread = threading.Thread(target=server.serve_forever)
            thread.start()
            stack.callback(thread.join)
            stack.callback(server.shutdown)
            stack.enter_context(patch.dict(os.environ, EDF6_MODEL_INPUT_TOKEN='fixture'))
            stack.enter_context(patch.object(hydrate, 'SITE', f'http://127.0.0.1:{server.server_port}'))
            hydrate.hydrate(self.spec, self.root, self.output)
        for name, data in self.rows.items():
            self.assertEqual((self.output.parent / name).read_bytes(), data)
        self.assertEqual([p for p, auth in calls if auth], [self.private])
        self.assertIn((self.private, 'Bearer fixture'), calls)
        self.assertGreater(len(calls), 1)
        self.assertLess(len(calls), len(self.parts))

    def test_tampered_input_leaves_no_partial_tree(self):
        self.local_overlay.write_bytes(self.overlay + b'corrupt')
        with self.assertRaises(ValueError):
            hydrate.hydrate(self.spec, self.root, self.output, self.root, self.local_overlay)
        self.assertFalse(self.output.exists())
        self.local_overlay.write_bytes(self.overlay)
        hydrate.hydrate(self.spec, self.root, self.output, self.root, self.local_overlay)
        self.assertTrue((self.output / 'c/extra').is_file())

    def test_public_part_corruption_is_detected_before_zip_parsing(self):
        local = self.root / 'parts'
        last = dict(self.spec['archives'][0]['parts'][-1])
        def broken(url, path, length, digest):
            self.assertEqual(digest, last['sha256'])
            with io.BytesIO(b'?' * length) as value, path.open('wb') as target:
                hydrate.check_file(value, length, digest, target)
        with hydrate.PinnedZip(self.spec['archives'][0], self.base_url, local) as stream, \
                patch.object(hydrate, 'fetch', side_effect=broken):
            stream.seek(-22, 2)
            with self.assertRaisesRegex(ValueError, 'SHA-256'):
                stream.read()
            self.assertFalse((local / last['name']).exists())

    def test_rejects_unexpected_source_paths(self):
        for field in ('path', 'entry'):
            bad = copy.deepcopy(self.spec)
            bad['files'][1][field] = '../outside'
            with self.assertRaises(ValueError):
                hydrate.validate(bad)
        bad = copy.deepcopy(self.spec)
        bad['overlay']['url'] = 'https://other.invalid/private'
        with self.assertRaises(ValueError):
            hydrate.validate(bad)

    def test_final_package_requires_exact_names_and_bytes(self):
        release = self.root / 'release.zip'
        release.write_bytes(archive({'setup.exe': b'exe', **self.rows}))
        hydrate.check_zip(self.spec, release)
        for modified in ({**self.rows, 'models/z/bad': b''}, {**self.rows, 'models/a/repo': b'bad'},
                         {'models/c/extra': self.rows['models/c/extra']}):
            release.write_bytes(archive(modified))
            with self.assertRaises(ValueError):
                hydrate.check_zip(self.spec, release)


if __name__ == '__main__':
    unittest.main()
