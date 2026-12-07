"""pylib/prebuilt.py: the key is the same on every machine and changes with what the files depend on; an upload and a
download through a stand-in for the test site give back the very files; a torn or foreign file is a miss."""
from __future__ import annotations

import contextlib
import http.server
import threading
import unittest
from unittest.mock import patch
import zlib

import prebuilt
import testhub

IDENTITY = {'edf_stamp': 0x678CCB46, 'Root.cpk': 1, 'Chunk01.cpk': 2, 'Chunk02.cpk': 3}
ENV = {'python': [3, 12, 0], 'numpy': '2', 'native': 'ab'}


def key(inputs, settings=None, recipe='r', env=ENV):
    return prebuilt.key('G', 'jets', recipe, inputs, settings, env, IDENTITY)


class Key(unittest.TestCase):
    def test_machine_identities_do_not_count(self):
        a = {'archive': ['C:/a/Root.cpk', 1, 10, 11], 'model': {'x.obj': 'h'},
             'external': {'C:\\work\\a\\tex.png': None, 'C:\\work\\a\\here.png': 'aa'}}
        b = {'archive': ['D:/b/Root.cpk', 1, 99, 98], 'model': {'x.obj': 'h'},
             'external': {'E:\\other\\tex.png': None, 'E:\\other\\here.png': 'aa'}}
        self.assertEqual(key(a), key(b))

    def test_what_the_files_depend_on_counts(self):
        base = {'model': {'x.obj': 'h'}, 'external': {}}
        k = key(base)
        self.assertNotEqual(k, key({'model': {'x.obj': 'other'}, 'external': {}}))
        self.assertNotEqual(k, key({**base, 'external': {'C:/t.png': 'bb'}}))   # a texture only one machine has
        self.assertNotEqual(k, key(base, settings={'hangars': '1'}))
        self.assertNotEqual(k, key(base, recipe='r2'))
        self.assertNotEqual(k, key(base, env={**ENV, 'native': 'cd'}))
        self.assertNotEqual(k, prebuilt.key('G', 'jets', 'r', base, None, ENV, {**IDENTITY, 'Root.cpk': 5}))


class Files(unittest.TestCase):
    def test_bigmap_round_trip(self):
        import make_bigmap
        built = (b'mac', {'A.MAP': b'1', 'B.MAP': b'2'})
        files = prebuilt.to_files('bigmap', built)
        self.assertEqual(files[f'MAP/{make_bigmap.MAP_FILE}'], b'mac')
        self.assertEqual(prebuilt.from_files('bigmap', files), built)

    def test_index_refuses_unsafe_paths(self):
        for rel in ('../x', '/x', 'C:/x', 'a\\..\\b', 'Plugins/x.dll', 'OBJECT/x.DLL', 'WEAPON/a.ini', 'loose.SGO'):
            with self.subTest(rel=rel), self.assertRaises(prebuilt.Bad):
                prebuilt.check_index('g', {'version': 1, 'group': 'g', 'files': [[rel, '0' * 64, 1]]})
        with self.assertRaises(prebuilt.Bad):
            prebuilt.check_index('g', {'version': 1, 'group': 'other', 'files': [['a', '0' * 64, 1]]})


class Site(http.server.BaseHTTPRequestHandler):
    store: dict[str, bytes] = {}

    def log_message(self, *args):
        pass

    def _path(self):
        return self.path.replace('/api/prebuilt/', '/prebuilt/')

    def do_HEAD(self):
        self.send_response(200 if self._path() in self.store else 404)
        self.end_headers()

    def do_GET(self):
        body = self.store.get(self._path())
        self.send_response(200 if body is not None else 404)
        self.end_headers()
        if body is not None:
            self.wfile.write(body)

    def do_PUT(self):
        assert self.path.startswith('/api/prebuilt/') and self.headers['Authorization'], self.path
        self.store.setdefault(self._path(), self.rfile.read(int(self.headers['Content-Length'])))
        self.send_response(200)
        self.send_header('Content-Type', 'application/json')
        self.end_headers()
        self.wfile.write(b'{}')


@contextlib.contextmanager
def site():
    Site.store = {}
    prebuilt._DOWN.clear()
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Site)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f'http://127.0.0.1:{server.server_address[1]}'
    try:
        with patch.object(prebuilt, 'SITE', url), \
                patch.object(testhub, 'hub_for_dev', lambda: testhub.Hub('u', 'p', site=url)):
            yield
    finally:
        server.shutdown()
        server.server_close()


class Store(unittest.TestCase):
    FILES = {'OBJECT/A.MRAB': b'a' * 1000, 'WEAPON/B.SGO': b'b', 'OBJECT/C.MRAB': b'a' * 1000}

    def test_upload_then_download(self):
        with site():
            k = '1' * 64
            self.assertIsNone(prebuilt.fetch('jets', k))
            self.assertFalse(prebuilt.present(k))
            self.assertTrue(prebuilt.upload('jets', k, self.FILES))
            self.assertTrue(prebuilt.present(k))
            self.assertEqual(prebuilt.fetch('jets', k), self.FILES)
            self.assertEqual(sum(p.startswith('/prebuilt/blob/') for p in Site.store), 2)   # A and C: one blob
            self.assertIsNone(prebuilt.fetch('sub', k))   # another group's key: refused

    def test_torn_blob_is_a_miss(self):
        with site():
            k = '2' * 64
            prebuilt.upload('jets', k, self.FILES)
            blob = next(p for p in Site.store if p.startswith('/prebuilt/blob/'))
            Site.store[blob] = zlib.compress(b'other bytes')
            self.assertIsNone(prebuilt.fetch('jets', k))

    def test_unreachable_site_is_a_miss_and_asked_once(self):
        prebuilt._DOWN.clear()
        calls = []
        real = prebuilt.urllib.request.urlopen
        with patch.object(prebuilt, 'SITE', 'http://127.0.0.1:9'),                 patch.object(prebuilt.urllib.request, 'urlopen', lambda *a, **k: calls.append(1) or real(*a, **k)):
            self.assertIsNone(prebuilt.fetch('jets', '3' * 64))
            self.assertIsNone(prebuilt.fetch('sub', '4' * 64))
        self.assertEqual(len(calls), 1)
        prebuilt._DOWN.clear()


if __name__ == '__main__':
    unittest.main()
