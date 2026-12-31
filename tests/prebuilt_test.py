"""pylib/prebuilt.py: the key is the same on every machine and changes with what the files depend on; an upload and a
download through a stand-in for the test site give back the very files; a torn or foreign file is a miss. The maps'
results (tools/make_map_underlay.py _job, tools/make_destruct_data.py job): a seed's build uploaded, a player's install
downloads it (and keeps it in its memo), never unpickles anything from the site, and builds when the site has nothing."""
from __future__ import annotations

import contextlib
import http.server
import io
import json
import os
from pathlib import Path
import pickle
import tempfile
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
    prebuilt._ANSWERED.clear()
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Site)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = f'http://127.0.0.1:{server.server_address[1]}'
    try:
        with patch.object(prebuilt, 'SITE', url), patch.object(prebuilt, 'PAUSE', 0), \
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

    def test_edf5_converted_collision_is_pinned_and_reused(self):
        import edf5_dlc as dlc
        from modfiles import sha256
        rel = 'MAP/TEST.MAD'
        body = b'converted collision bytes'
        entry = dict(sha=sha256(body), size=len(body), kind='havok')
        files = dlc.Files('G', [rel], {'files': {rel: entry}, 'blobs': {}})
        with site(), patch.object(prebuilt, 'enabled', return_value=True), patch.object(
                dlc.Files, '__getitem__', return_value=body) as build:
            with patch.object(prebuilt, 'seeding', return_value=True):
                self.assertEqual(files.for_install(rel), body)
            self.assertEqual(files.for_install(rel), body)
            self.assertEqual(build.call_count, 1)
            # A tampered index cannot ask the player to fetch an extra file or a forged size.
            path = next(k for k in Site.store if k.endswith('.json'))
            index = json.loads(Site.store[path])
            index['files'][0][2] += 1
            Site.store[path] = json.dumps(index).encode()
            with patch.object(prebuilt, 'blob', side_effect=AssertionError('unverified file requested')):
                self.assertEqual(files.for_install(rel), body)
            self.assertEqual(build.call_count, 2)
            entry['kind'] = 'edf6'
            with patch.object(prebuilt, 'fetch', side_effect=AssertionError('raw game file requested')):
                self.assertEqual(files.for_install(rel), body)

    def test_big_file_goes_in_parts(self):
        import os
        big = {'OBJECT/BIG.MRAB': os.urandom(2500)}
        with site(), patch.object(prebuilt, 'PART', 1000):
            self.assertTrue(prebuilt.upload('jets', '7' * 64, big))
            record = json.loads(Site.store[f'/prebuilt/{"7" * 64}.json'])
            self.assertEqual(len(record['files'][0][3]), 3)
            self.assertEqual(prebuilt.fetch('jets', '7' * 64), big)
            part = f'/prebuilt/blob/{record["files"][0][3][1]}'
            Site.store[part] = b'x' * 10      # a torn part: a miss
            self.assertIsNone(prebuilt.fetch('jets', '7' * 64))

    def test_parts_seeded_bigger_still_read(self):
        import os
        big = {'OBJECT/BIG.MRAB': os.urandom(5000)}
        with site():
            with patch.object(prebuilt, 'PART', 2000):   # seeded when parts were bigger
                self.assertTrue(prebuilt.upload('jets', '6' * 64, big))
            with patch.object(prebuilt, 'PART', 1000):
                self.assertEqual(prebuilt.fetch('jets', '6' * 64), big)

    def test_what_players_refuse_is_not_uploaded(self):
        with site():
            files = {'Plugins/EDF6VehicleCrew_doll/a.wav': b'w', 'OBJECT/A.MRAB': b'a'}
            self.assertIsNone(prebuilt.upload('dolls', '5' * 64, files))
            self.assertEqual(Site.store, {})

    def test_dropped_connection_is_asked_again(self):
        import ssl
        import urllib.error
        with site():
            prebuilt.upload('jets', '6' * 64, self.FILES)
            real = prebuilt.urllib.request.urlopen
            calls = []

            def flaky(*a, **k):
                calls.append(1)
                if len(calls) == 1:
                    raise urllib.error.URLError(ssl.SSLEOFError(8, 'EOF occurred in violation of protocol'))
                return real(*a, **k)
            with patch.object(prebuilt.urllib.request, 'urlopen', flaky):
                self.assertEqual(prebuilt.fetch('jets', '6' * 64), self.FILES)
            self.assertFalse(prebuilt._DOWN)

    def test_dropped_upload_is_sent_again(self):
        with site():
            real = testhub.Hub.request
            drops = []

            def flaky(hub, method, path, *a, **k):
                if not drops:
                    drops.append(path)
                    raise testhub.HubUnreachable('dropped')
                return real(hub, method, path, *a, **k)
            with patch.object(testhub.Hub, 'request', flaky):
                self.assertTrue(prebuilt.upload('jets', '5' * 64, self.FILES))
            self.assertEqual(len(drops), 1)
            self.assertEqual(prebuilt.fetch('jets', '5' * 64), self.FILES)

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

    def test_a_miss_says_why(self):
        missed: dict = {}
        with site():
            prebuilt.upload('jets', '2' * 64, self.FILES)
            Site.store[next(p for p in Site.store if p.startswith('/prebuilt/blob/'))] = b'torn'
            self.assertIsNone(prebuilt.fetch('sub', '3' * 64, missed=missed))
            self.assertIsNone(prebuilt.fetch('jets', '2' * 64, missed=missed))
        with patch.object(prebuilt, 'SITE', 'http://127.0.0.1:9'):
            self.assertIsNone(prebuilt.fetch('chute', '4' * 64, missed=missed))
            self.assertIsNone(prebuilt.fetch('drill', '5' * 64, missed=missed))   # not asked again: the same reason
        self.assertEqual({group: kind for group, (kind, _) in missed.items()},
                         {'sub': prebuilt.ABSENT, 'jets': prebuilt.DAMAGED, 'chute': prebuilt.OFFLINE,
                          'drill': prebuilt.OFFLINE})
        self.assertTrue(missed['chute'][1])
        self.assertEqual(missed['chute'], missed['drill'])
        prebuilt._DOWN.clear()
        import installer
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            installer.say_missed(missed)
        lines = said.getvalue().splitlines()
        self.assertEqual(len(lines), 3)
        for line, words in zip(lines, (['sub'], ['chute, drill', missed['chute'][1]], ['jets', 'blob'])):
            for word in words:
                self.assertIn(word, line)

    def test_a_stall_after_an_answer_is_asked_again(self):
        with site():
            prebuilt.upload('jets', '6' * 64, self.FILES)
            answer = Site.do_GET
            stalls = [1]

            def stalling(handler):
                if handler.path.startswith('/prebuilt/blob/') and stalls:
                    stalls.pop()
                    stalled.wait(5)   # longer than TIMEOUT below: the client has gone by then
                    return
                answer(handler)
            stalled = threading.Event()
            with patch.object(prebuilt, 'TIMEOUT', 0.5), patch.object(Site, 'do_GET', stalling):
                prebuilt._TLS.conns = {}
                self.assertEqual(prebuilt.fetch('jets', '6' * 64), self.FILES)
                stalled.set()
            self.assertFalse(stalls)
            self.assertFalse(prebuilt._DOWN)

    def test_hostile_blobs_and_bodies_are_misses(self):
        data = b'x' * 1000
        digest = prebuilt.hashlib.sha256(data).hexdigest()
        with site():
            k = '7' * 64
            prebuilt.upload('jets', k, {'OBJECT/A.MRAB': data})
            # a decompression bomb: 64 MB of zeros under a 1000-byte entry, inflated no further than 1001 bytes
            Site.store[f'/prebuilt/blob/{digest}'] = zlib.compress(bytes(64 << 20), 9)
            with patch.object(zlib, 'decompress', side_effect=AssertionError('inflated whole')):
                self.assertIsNone(prebuilt.fetch('jets', k))
            index = json.loads(Site.store[f'/prebuilt/{k}.json'])
            for size in (-1, prebuilt.FILE_MAX + 1, True):
                index['files'][0][2] = size
                Site.store[f'/prebuilt/{k}.json'] = json.dumps(index).encode()
                self.assertIsNone(prebuilt.fetch('jets', k))
            Site.store[f'/prebuilt/{k}.json'] = b' ' * (prebuilt.INDEX_MAX + 1)   # an index over its limit
            self.assertIsNone(prebuilt.fetch('jets', k))
            with patch.object(prebuilt, 'blob', side_effect=MemoryError):
                Site.store[f'/prebuilt/{k}.json'] = json.dumps({**index, 'files': [['OBJECT/A.MRAB', digest, 1000]]}).encode()
                self.assertIsNone(prebuilt.fetch('jets', k))

    def test_present_offline_is_offline(self):
        prebuilt._DOWN.clear()
        with patch.object(prebuilt, 'SITE', 'http://127.0.0.1:9'):
            with self.assertRaises(prebuilt.Offline):
                prebuilt.present('8' * 64)
            with patch.object(prebuilt.urllib.request, 'urlopen', side_effect=AssertionError('asked')),                     self.assertRaises(prebuilt.Offline):
                prebuilt.present('9' * 64)
        prebuilt._DOWN.clear()


class Seed(unittest.TestCase):
    """installer.seed_maps: a whole install into a scratch copy of the game folder (every file but Mods hard-linked:
    the install reads SOUND/PC too), removed after; installer.seed refuses while the game runs."""

    def test_scratch_copy_links_every_file_but_mods(self):
        import installer
        with tempfile.TemporaryDirectory() as tmp:
            game = Path(tmp, 'game')
            for rel, data in (('Root.cpk', b'r'), ('EDF.dll', b'd'), ('SOUND/PC/a.acb', b's'), ('Mods/x.sgo', b'm')):
                (game / rel).parent.mkdir(parents=True, exist_ok=True)
                (game / rel).write_bytes(data)
            seen = {}

            def install(copy):
                seen['files'] = sorted(p.relative_to(copy).as_posix() for p in Path(copy).rglob('*') if p.is_file())
                seen['linked'] = os.stat(Path(copy, 'SOUND/PC/a.acb')).st_nlink
                seen['seed'] = os.environ.get(prebuilt.ENV_SEED)
                raise RuntimeError('the install failed')
            with patch.object(installer, 'install', install), self.assertRaisesRegex(RuntimeError, 'the install failed'):
                installer.seed_maps(str(game))
            self.assertEqual(seen['files'], ['EDF.dll', 'Root.cpk', 'SOUND/PC/a.acb'])
            self.assertEqual(seen['linked'], 2)
            self.assertEqual(seen['seed'], '1')
            self.assertIsNone(os.environ.get(prebuilt.ENV_SEED))
            self.assertFalse(Path(tmp, installer.SEED_SCRATCH).exists())
            self.assertEqual((game / 'SOUND/PC/a.acb').read_bytes(), b's')

    def test_scratch_left_does_not_hide_the_error(self):
        import installer
        import shutil
        with tempfile.TemporaryDirectory() as tmp:
            game = Path(tmp, 'game')
            game.mkdir()
            (game / 'Root.cpk').write_bytes(b'r')
            real = shutil.rmtree
            calls = []

            def rmtree(path, *a, **k):
                calls.append(path)
                if Path(path).exists():
                    raise PermissionError('in use')
                return real(path, *a, **k)
            with patch.object(installer, 'install', side_effect=RuntimeError('the install failed')),                     patch.object(shutil, 'rmtree', rmtree), self.assertRaisesRegex(RuntimeError, 'the install failed'):
                installer.seed_maps(str(game))

    def test_seed_refused_while_the_game_runs(self):
        import installer
        with patch.object(installer.modfiles, 'game_running', lambda: True),                 patch.object(installer, 'seed_maps', side_effect=AssertionError('seeded')):
            self.assertEqual(installer.seed('G'), 1)


class SharedDown(unittest.TestCase):
    def test_one_process_down_stops_the_others(self):
        event = threading.Event()
        prebuilt._DOWN.clear()
        try:
            prebuilt.share_down(event)
            with patch.object(prebuilt, 'SITE', 'http://127.0.0.1:9'):
                self.assertIsNone(prebuilt.fetch('jets', '5' * 64))
            self.assertTrue(event.is_set())
            prebuilt._DOWN.clear()   # another process of the pool: its own _DOWN, the shared flag
            with patch.object(prebuilt.urllib.request, 'urlopen', side_effect=AssertionError('asked')):
                self.assertIsNone(prebuilt.fetch('jets', '6' * 64))
        finally:
            prebuilt.share_down(None)
            prebuilt._DOWN.clear()


class MapResults(unittest.TestCase):
    """The maps' results through the stand-in site: a map job with the build stubbed (it records its calls) over a
    stand-in Mods/MAP (no archives), each install with a memo of its own."""

    MAD = b'MARC mad of A'
    MAC = b'MARC mac of A'

    def setUp(self):
        import make_map_underlay as mmu
        import map_underlay
        self.mmu, self.mu = mmu, map_underlay
        self.tmp = tempfile.TemporaryDirectory()
        self.root = self.tmp.name
        folder = Path(self.root, 'Mods', 'MAP')
        folder.mkdir(parents=True)
        (folder / 'A.MAD').write_bytes(self.MAD)
        (folder / 'A.MAC').write_bytes(self.MAC)
        self.builds = []
        self.memos = 0

        class ModsOnly(mmu.Maps):
            def __init__(self, root):
                self.root = root
                self.mods = os.path.join(root, 'Mods', 'MAP')
                self.stock = {}
        mmu._MAPS[self.root] = ModsOnly(self.root)
        self.addCleanup(mmu._MAPS.clear)
        self.addCleanup(self.tmp.cleanup)

    def build_map(self, maps, name, stats=False, clone=None, read=None):
        self.builds.append(name)
        mad, mac = read(f'{name}.MAD'), read(f'{name}.MAC')
        rep = self.mu.Report(pieces=[self.mu.PieceReport('m1', samples=3, memory=4096, note='a note'),
                                     self.mu.PieceReport('m2', samples=5, memory=8)],
                             bodies_before=1, bodies_after=2, clones={'blk': 2}, clone_bytes=7,
                             files={'MAC': mac + b' cloned'})
        return mad, mad + b' underlaid', rep

    def job(self, seed=False, build=True):
        """One install's _job of map A: a memo of its own (the first one of an install, `memos`)."""
        memo = os.path.join(self.root, f'memo{self.memos}')
        stub = self.build_map if build else lambda *a, **k: self.fail('built')
        with patch.dict(os.environ, {'EDF6_INSTALL_CACHE': memo}), patch.object(prebuilt, 'enabled', lambda: True), \
                patch.object(prebuilt, 'seeding', lambda: seed), patch.object(self.mmu, 'build_map', stub):
            return self.mmu._job(self.root, 'A', self.mmu.Spec(True, keep=True), False)   # another step's map: its memo keeps the bytes

    def test_underlay_never_asks_the_site(self):
        with site():
            name, _, why, _, writes, cached = self.job(seed=True)
            self.assertEqual((name, why, cached), ('A', None, False))
            self.assertEqual(writes, {'MAD': self.MAD + b' underlaid', 'MAC': self.MAC + b' cloned'})
            self.assertEqual(Site.store, {})   # GBs over the maps: never uploaded, never downloaded
            self.memos += 1
            self.assertIs(self.job()[5], False)
        self.assertEqual(self.builds, ['A', 'A'])

    def dd_job(self, memo, seed=False):
        """One install's make_destruct_data.job of map A (its build stubbed: A.MAC and EXTRA.FMB when there)."""
        import make_destruct_data as dd

        def build_one(name, read, *_args):
            self.builds.append(name)
            return read(f'{name}.MAC') + (read('EXTRA.FMB') or b'')
        with patch.dict(os.environ, {'EDF6_INSTALL_CACHE': os.path.join(self.root, memo)}),                 patch.object(prebuilt, 'enabled', lambda: True), patch.object(prebuilt, 'seeding', lambda: seed),                 patch.object(dd, '_build_one', side_effect=build_one):
            return dd.job(self.root, 'A')

    def test_destruct_round_trip(self):
        with site():
            self.assertEqual(self.dd_job('m1', seed=True), (self.MAC, False))
            self.assertEqual(sum(p.endswith('.json') for p in Site.store), 2)   # its file names and its result
            self.assertEqual(self.dd_job('m2'), (self.MAC, 'site'))
            Site.store.clear()
            self.assertEqual(self.dd_job('m2'), (self.MAC, True))   # kept in its memo
            self.assertEqual(self.dd_job('m3'), (self.MAC, False))   # the site has nothing: built
        self.assertEqual(self.builds, ['A', 'A'])

    def test_site_changed_input_is_a_miss(self):
        with site():
            self.dd_job('m1', seed=True)
            Path(self.root, 'Mods', 'MAP', 'A.MAC').write_bytes(b'MARC another mac')
            self.assertEqual(self.dd_job('m2'), (b'MARC another mac', False))
        self.assertEqual(self.builds, ['A', 'A'])

    def test_no_pickle_is_read_from_the_site(self):
        with site():
            self.dd_job('m1', seed=True)
            with patch.object(pickle, 'loads', side_effect=AssertionError('unpickled')),                     patch.object(pickle, 'load', side_effect=AssertionError('unpickled')):
                self.assertEqual(self.dd_job('m2')[1], 'site')
            # a record that is a pickle (not JSON): a miss, never loaded
            for path in [p for p in Site.store if p.endswith('.json')]:
                Site.store[path] = pickle.dumps({'version': 1})
            with patch.object(pickle, 'loads', side_effect=AssertionError('unpickled')):
                self.assertIs(self.dd_job('m3')[1], False)

    def test_result_not_stored_writes_no_names(self):
        with site(), patch.object(prebuilt, 'FILE_MAX', 1):   # every file over the limit: nothing stored by design
            self.assertIs(self.dd_job('m1', seed=True)[1], False)
            self.assertEqual(Site.store, {})

    def test_bad_record_is_a_miss(self):
        with site():
            self.dd_job('m1', seed=True)
            path = next(p for p in Site.store if p.endswith('.json') and b'"files"' in Site.store[p])
            record = json.loads(Site.store[path])
            record['files'][0][0] = 'MAP/B.DESTRUCT'   # another map's file
            Site.store[path] = json.dumps(record).encode()
            self.assertIs(self.dd_job('m2')[1], False)

    def test_miss_and_offline_build(self):
        with site():
            self.assertIs(self.dd_job('m1')[1], False)   # nothing there, not seeding: built, nothing uploaded
            self.assertEqual(Site.store, {})
        prebuilt._DOWN.clear()
        with patch.object(prebuilt, 'SITE', 'http://127.0.0.1:9'):
            self.assertIs(self.dd_job('m2')[1], False)
        self.assertTrue(prebuilt._DOWN)
        prebuilt._DOWN.clear()
        self.assertEqual(self.builds, ['A', 'A'])


class RangeGroundSgo(unittest.TestCase):
    """testrange/gen.py _site_or_build: a seed's ground SGO uploaded, a player's install downloads it instead of the
    whole tracked build, and builds when the site has nothing or downloads are off."""

    def run_one(self, seed=False, on=True):
        import derivedcache
        import gen
        built = []

        def build():
            built.append(1)
            return b'SGO bytes'
        game = gen.Game.__new__(gen.Game)
        game.root = 'G'
        with patch.object(prebuilt, 'enabled', lambda: on), patch.object(prebuilt, 'seeding', lambda: seed),                 patch.object(prebuilt, 'game_identity', lambda _g: IDENTITY),                 patch.object(derivedcache, 'group_key', lambda _r, g: {'recipe': 'r', 'inputs': {'model': 'm'}}):
            data = gen._site_or_build(game, 'edf6tr_bmpt_mission', 'bmpt', {'sgo': 'edf6tr_bmpt_mission'}, build)
        return data, len(built)

    def test_seeded_then_downloaded(self):
        with site():
            self.assertEqual(self.run_one(seed=True), (b'SGO bytes', 1))
            self.assertEqual(sum(p.endswith('.json') for p in Site.store), 1)
            self.assertEqual(self.run_one(), (b'SGO bytes', 0))   # another machine: no tracked build
            Site.store.clear()
            self.assertEqual(self.run_one(), (b'SGO bytes', 1))   # the site has nothing: built

    def test_off_builds_and_never_asks(self):
        with patch.object(prebuilt, '_get', side_effect=AssertionError('asked the site')):
            self.assertEqual(self.run_one(on=False), (b'SGO bytes', 1))


if __name__ == '__main__':
    unittest.main()
