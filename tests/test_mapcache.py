"""pylib/mapcache.py, the installer's per-map memo of the underlay and DESTRUCT steps: a hit is only ever the value
recorded for the very bytes read now under the same code; anything else (a file changed, appeared or went away,
another context, a torn blob) is a miss. And tools/make_map_underlay.py's use of it: OWNER's own files are read from
stock (stock_basis), a hit whose result is known only by its hash needs Mods to hold exactly that file. No game."""
from __future__ import annotations

import os
import sys
import tempfile
import unittest
from pathlib import Path

import coderecipe
import ledger
import mapcache
import make_map_underlay as mmu
from modfiles import sha256


class Memo(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.memo = mapcache.Memo('t', Path(self.tmp.name))
        self.files: dict[str, bytes | None] = {'M.MAD': b'mad', 'M.MAC': b'mac', 'M.RAB': None}
        self.ctx = {'version': 1, 'generator': 'g', 'recipe': 'r'}

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def recorder(self) -> mapcache.Recorder:
        return mapcache.Recorder(lambda n: self.files.get(n.upper()))

    def record(self, value: object, outs: dict[str, str] | None = None) -> None:
        read = self.recorder()
        for n in ('M.MAD', 'M.MAC', 'M.RAB'):
            read(n)
        self.memo.store('M', self.ctx, read.reads(), value, outs)

    def test_settled_is_the_value_whose_result_the_files_hold(self) -> None:
        """A build that wrote its result over a file it read (another step's map, underlaid): the next install reads
        that result; the entry is then the one whose result is on disk, nothing to build (a build of its own result is
        not always the same bytes: the key would never settle)."""
        self.record(b'x', {'M.MAD': sha256(b'mad underlaid')})
        self.files['M.MAD'] = b'mad underlaid'
        self.assertIsNone(self.memo.lookup('M', self.ctx, self.recorder()))
        self.assertEqual(self.memo.settled('M', self.ctx, self.recorder()), b'x')
        self.assertIsNone(self.memo.settled('M', {**self.ctx, 'recipe': 'r2'}, self.recorder()))
        self.files['M.MAC'] = b'mac2'       # another file than the result's changed since: built again
        self.assertIsNone(self.memo.settled('M', self.ctx, self.recorder()))
        self.files['M.MAC'] = b'mac'
        self.files['M.MAD'] = b'mad underlaid twice'
        self.assertIsNone(self.memo.settled('M', self.ctx, self.recorder()))

    def test_no_outs_never_settled(self) -> None:
        self.record(b'x')
        self.assertIsNone(self.memo.settled('M', self.ctx, self.recorder()))
        self.assertEqual(self.memo.lookup('M', self.ctx, self.recorder()), b'x')

    def test_hit_is_the_recorded_value_of_the_same_bytes(self) -> None:
        self.record({'out': b'x'})
        self.assertEqual(self.memo.lookup('M', self.ctx, self.recorder()), {'out': b'x'})

    def test_a_changed_appeared_or_missing_file_misses(self) -> None:
        self.record(b'x')
        for name, data in (('M.MAD', b'mad2'), ('M.RAB', b'rab'), ('M.MAC', None)):
            saved = self.files[name]
            self.files[name] = data
            self.assertIsNone(self.memo.lookup('M', self.ctx, self.recorder()), name)
            self.files[name] = saved
        self.assertEqual(self.memo.lookup('M', self.ctx, self.recorder()), b'x')

    def test_another_context_misses(self) -> None:
        self.record(b'x')
        self.assertIsNone(self.memo.lookup('M', {**self.ctx, 'recipe': 'r2'}, self.recorder()))
        self.assertIsNone(self.memo.lookup('M', {**self.ctx, 'clone': True}, self.recorder()))

    def test_each_input_set_keeps_its_own_value(self) -> None:
        self.record(b'one')
        self.files['M.MAD'] = b'other'
        self.record(b'two')
        self.assertEqual(self.memo.lookup('M', self.ctx, self.recorder()), b'two')
        self.files['M.MAD'] = b'mad'
        self.assertEqual(self.memo.lookup('M', self.ctx, self.recorder()), b'one')

    def test_a_torn_or_foreign_blob_misses(self) -> None:
        self.record(b'x')
        blob = next(Path(self.tmp.name, 't').glob('*.bin'))
        data = blob.read_bytes()
        blob.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
        self.assertIsNone(self.memo.lookup('M', self.ctx, self.recorder()))
        blob.write_bytes(data)
        self.assertEqual(self.memo.lookup('M', self.ctx, self.recorder()), b'x')

    def test_old_entries_and_their_blobs_go(self) -> None:
        for k in range(mapcache.KEEP + 2):
            self.files['M.MAD'] = b'mad%d' % k
            self.record(b'v%d' % k)
        self.assertEqual(len(list(Path(self.tmp.name, 't').glob('*.bin'))), mapcache.KEEP)
        self.files['M.MAD'] = b'mad0'
        self.assertIsNone(self.memo.lookup('M', self.ctx, self.recorder()))

    def test_recorder_reads_each_file_once(self) -> None:
        calls = []
        read = mapcache.Recorder(lambda n: calls.append(n) or b'd')
        read('a.mad')
        read('A.MAD')
        self.assertEqual(calls, ['a.mad'])
        self.assertEqual(read.reads(), {'A.MAD': sha256(b'd')})

    def test_a_digest_names_a_file_without_its_bytes(self) -> None:
        """A lookup asks only the hashes: a file `digest` names is not read for a hit (a pooled map archive's
        restore), only for the build, which then records the same hash; UNKNOWN reads the bytes."""
        calls = []
        read = mapcache.Recorder(lambda n: calls.append(n) or b'orig',
                                 lambda n: sha256(b'orig') if n.endswith('.RAB') else mapcache.UNKNOWN)
        self.assertEqual(read.sha('M.RAB'), sha256(b'orig'))
        self.assertEqual(calls, [])
        self.assertEqual(read.sha('M.MAD'), sha256(b'orig'))
        self.assertEqual(calls, ['M.MAD'])
        read('M.RAB')
        self.assertEqual(read.reads(), {'M.MAD': sha256(b'orig'), 'M.RAB': sha256(b'orig')})

    def test_a_hit_by_digest(self) -> None:
        self.record(b'x')
        calls = []
        rec = mapcache.Recorder(lambda n: calls.append(n) or self.files.get(n.upper()),
                                lambda n: sha256(self.files['M.MAC']) if n == 'M.MAC' else mapcache.UNKNOWN)
        self.assertEqual(self.memo.lookup('M', self.ctx, rec), b'x')
        self.assertNotIn('M.MAC', calls)


class Context(unittest.TestCase):
    def test_recipe_is_the_release_one(self) -> None:
        """mapcache reads the recipe from coderecipe (not buildcache, which reaches every generator): the same digest
        buildcache ships in the release's asset_recipes.json for the frozen installer."""
        import buildcache
        shipped = buildcache.source_recipes(coderecipe.ROOT)
        for generator in buildcache.RECIPE_ONLY:
            if generator not in buildcache.RECIPE_MODULES:
                self.assertEqual(mapcache.context(generator)['recipe'], shipped[generator], generator)

    def test_texture_pool_memo_recipe_is_the_release_one(self) -> None:
        """pylib/maptexpool.py's Memo keys what it remembers by its own recipe: the one the release ships too."""
        import buildcache
        import maptexpool
        shipped = buildcache.source_recipes(coderecipe.ROOT)
        with tempfile.TemporaryDirectory() as folder:
            memo = maptexpool.Memo(os.path.join(folder, maptexpool.MEMO))
        self.assertEqual(memo.recipe, shipped[maptexpool.RECIPE_KEY])


class StockBasis(unittest.TestCase):
    """OWNER's own files (an earlier install's underlay or clones) are not the build's input; another step's are."""

    def test_owner_files_read_from_stock(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            led = ledger.Ledger(root)
            led.put(mmu.OWNER, 'MAP/S.MAD', b'mad')
            led.put(mmu.OWNER, 'MAP/S.MAC', b'mac')
            led.put('edf41maps', 'MAP/E.MAD', b'mad')
            self.assertEqual(mmu.stock_basis(led, 'E'), ('MAC', 'RAB'))   # its MAD is the step's
            # a file Mods does not hold is read from stock either way: the key is the same before and after `sweep`
            self.assertEqual(mmu.stock_basis(led, 'NONE'), ('MAD', 'MAC', 'RAB'))
            self.assertEqual(mmu.stock_basis(led, 'S'), ('MAD', 'MAC', 'RAB'))


class Writes(unittest.TestCase):
    """_writes: a result known by its bytes is compared with Mods; one known by its hash only is a hit only when Mods
    holds exactly it (else the map is built again: never an older result)."""

    def test_writes(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            os.makedirs(os.path.join(root, 'Mods', 'MAP'))
            with open(os.path.join(root, 'Mods', 'MAP', 'M.MAD'), 'wb') as f:
                f.write(b'old')
            self.assertEqual(mmu._writes(root, 'M', {'MAD': ('data', b'new')}), {'MAD': b'new'})
            self.assertEqual(mmu._writes(root, 'M', {'MAD': ('data', b'old')}), {'MAD': None})
            self.assertEqual(mmu._writes(root, 'M', {'MAD': ('sha', sha256(b'old'))}), {'MAD': None})
            self.assertIsNone(mmu._writes(root, 'M', {'MAD': ('sha', sha256(b'new'))}))
            self.assertIsNone(mmu._writes(root, 'M', {'MAC': ('sha', sha256(b'new'))}))


class StockSha(unittest.TestCase):
    """mapcache.stock_sha: a stock file's hash remembered under its archive's identity (path, size, mtime, ctime) and its
    place there: the same archive is a hit without reading the file; another archive (a game update) or another place
    is read and hashed again."""

    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.saved = os.environ.get(mapcache.ENV)
        os.environ[mapcache.ENV] = os.path.join(self.tmp.name, 'cache')
        self.archive = os.path.join(self.tmp.name, 'Chunk02.cpk')
        with open(self.archive, 'wb') as f:
            f.write(b'archive one')
        self.reads = 0

    def tearDown(self) -> None:
        if self.saved is None:
            os.environ.pop(mapcache.ENV, None)
        else:
            os.environ[mapcache.ENV] = self.saved
        self.tmp.cleanup()

    def read(self, data: bytes | None):  # noqa: ANN201
        def go() -> bytes | None:
            self.reads += 1
            return data
        return go

    def test_hit_by_archive_identity_miss_after_it_changes(self) -> None:
        sha = mapcache.stock_sha(self.archive, 'MAP/M.MAD', [16, 3, 3], self.read(b'mad'))
        self.assertEqual((sha, self.reads), (sha256(b'mad'), 1))
        self.assertEqual(mapcache.stock_sha(self.archive, 'MAP/M.MAD', [16, 3, 3], self.read(b'other')), sha256(b'mad'))
        self.assertEqual(self.reads, 1)                                    # the same archive: not read again
        self.assertEqual(mapcache.stock_sha(self.archive, 'MAP/M.MAD', [32, 3, 3], self.read(b'moved')),
                         sha256(b'moved'))                                 # another place in it: read
        self.assertEqual(mapcache.stock_sha(self.archive, 'MAP/M.MAC', [16, 3, 3], self.read(b'mac')), sha256(b'mac'))
        st = os.stat(self.archive)
        with open(self.archive, 'wb') as f:
            f.write(b'archive two!')                                       # a game update
        os.utime(self.archive, ns=(st.st_atime_ns, st.st_mtime_ns + 10**9))
        self.assertEqual(mapcache.stock_sha(self.archive, 'MAP/M.MAD', [16, 3, 3], self.read(b'new')), sha256(b'new'))
        self.assertEqual(self.reads, 4)

    def test_not_in_stock_is_none_and_not_remembered(self) -> None:
        self.assertIsNone(mapcache.stock_sha(self.archive, 'MAP/X.MAD', [0, 0, 0], self.read(None)))
        self.assertEqual(mapcache.stock_sha(self.archive, 'MAP/X.MAD', [0, 0, 0], self.read(b'x')), sha256(b'x'))
        self.assertEqual(self.reads, 2)

    def test_hash_from_cold_destruct_build_warms_first_reinstall(self) -> None:
        data = sha256(b'cold FMB')
        self.assertEqual(mapcache.stock_sha(self.archive, 'MAP/A.FMB', [16, 8, 8], self.read(None), data), data)
        self.assertEqual(mapcache.stock_sha(self.archive, 'MAP/A.FMB', [16, 8, 8], self.read(None)), data)
        self.assertEqual(self.reads, 0)

    def test_torn_entry_is_a_miss(self) -> None:
        mapcache.stock_sha(self.archive, 'MAP/M.MAD', [16, 3, 3], self.read(b'mad'))
        for f in Path(os.environ[mapcache.ENV], 'stock').glob('*.json'):
            f.write_bytes(b'{"key"')
        self.assertEqual(mapcache.stock_sha(self.archive, 'MAP/M.MAD', [16, 3, 3], self.read(b'mad')), sha256(b'mad'))
        self.assertEqual(self.reads, 2)


class DiskSha(unittest.TestCase):
    """pylib/ledger.py disk_sha / measured / seed / known_sha: a Mods file's hash taken once per state of the file; a
    worker seeded with the caller's hashes (`Spec.known`) does not read the file; a changed file is hashed again."""

    def setUp(self) -> None:
        self.saved = dict(ledger._DISK_SHA)
        ledger._DISK_SHA.clear()
        self.tmp = tempfile.TemporaryDirectory()
        self.mods = os.path.join(self.tmp.name, 'Mods')
        os.makedirs(os.path.join(self.mods, 'MAP'))
        self.path = os.path.join(self.mods, 'MAP', 'M.MAD')
        with open(self.path, 'wb') as f:
            f.write(b'mad')
        self.real = ledger.sha256_file
        self.hashed: list[str] = []

        def counted(path: str) -> str | None:
            self.hashed.append(path)
            return self.real(path)
        ledger.sha256_file = counted

    def tearDown(self) -> None:
        ledger.sha256_file = self.real
        ledger._DISK_SHA.clear()
        ledger._DISK_SHA.update(self.saved)
        mmu._MAPS.clear()
        self.tmp.cleanup()

    def rewrite(self, data: bytes) -> None:
        st = os.stat(self.path)
        with open(self.path, 'wb') as f:
            f.write(data)
        os.utime(self.path, ns=(st.st_atime_ns, st.st_mtime_ns + 10**9))

    def test_large_files_use_the_same_digest_and_pool_identity(self) -> None:
        import modfiles
        import json
        physical = os.path.join(self.mods, 'MAP', 'M.RAB')
        for payload in (b'', b'a' * (1 << 20), b'z' * (2 << 20) + b'end'):
            with open(physical, 'wb') as f:
                f.write(payload)
            self.assertEqual(modfiles.disk_digest(physical), sha256(payload))
        original = sha256(b'original')
        with open(os.path.join(self.mods, modfiles.MAP_POOL_MANIFEST), 'w', encoding='utf-8') as out:
            json.dump({'archives': {'M.RAB': {'sha': original, 'pooled': [{'sha': sha256(payload)}]}}}, out)
        self.assertEqual(modfiles.sha256_file(physical), original)
        self.assertEqual(modfiles.disk_digest(physical), sha256(payload))

    def test_hashed_once_per_state(self) -> None:
        self.assertEqual(ledger.known_sha(self.mods, self.path), (False, None))
        self.assertEqual(ledger.disk_sha(self.mods, self.path), sha256(b'mad'))
        self.assertEqual(ledger.disk_sha(self.mods, self.path), sha256(b'mad'))
        self.assertEqual(len(self.hashed), 1)
        self.assertEqual(ledger.known_sha(self.mods, self.path), (True, sha256(b'mad')))
        self.rewrite(b'mad2')
        self.assertEqual(ledger.known_sha(self.mods, self.path), (False, None))
        self.assertEqual(ledger.disk_sha(self.mods, self.path), sha256(b'mad2'))
        self.assertEqual(len(self.hashed), 2)
        self.assertEqual(ledger.known_sha(self.mods, os.path.join(self.mods, 'MAP', 'NONE.MAD')), (True, None))

    def test_ledger_hash_ahead_is_disk_sha(self) -> None:
        led = ledger.Ledger(self.tmp.name)
        led.hash_ahead(['MAP/M.MAD', 'MAP/NONE.MAC'], 2)
        self.assertEqual(ledger.known_sha(self.mods, self.path), (True, sha256(b'mad')))
        self.assertEqual(len(self.hashed), 1)

    def test_seeded_worker_does_not_read(self) -> None:
        ledger.disk_sha(self.mods, self.path)
        known = ledger.measured(self.mods, [self.path, os.path.join(self.mods, 'MAP', 'M.MAC')])
        self.assertEqual(len(known), 1)
        ledger._DISK_SHA.clear()                                           # a worker process: nothing hashed yet
        ledger.seed(known)
        maps = _ModsOnly(self.tmp.name)
        self.assertEqual(maps.digest('M.MAD'), sha256(b'mad'))
        self.assertEqual(len(self.hashed), 1)                              # the caller's one hash, no read here
        self.assertIsNone(maps.digest('M.MAC'))                            # neither in Mods nor in stock
        self.rewrite(b'mad3')                                              # changed since: not the seeded hash
        self.assertIs(maps.digest('M.MAD'), mapcache.UNKNOWN)
        self.assertEqual(mapcache.Recorder(maps.read, maps.digest).sha('M.MAD'), sha256(b'mad3'))


class _ModsOnly(mmu.Maps):
    """Mods/MAP alone (no Chunk02.cpk)."""

    def __init__(self, root: str) -> None:
        self.root = root
        self.mods = os.path.join(root, 'Mods', 'MAP')
        self.stock: dict = {}


if __name__ == '__main__':
    sys.exit(0 if unittest.main(exit=False).result.wasSuccessful() else 1)
