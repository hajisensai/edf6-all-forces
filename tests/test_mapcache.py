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


if __name__ == '__main__':
    sys.exit(0 if unittest.main(exit=False).result.wasSuccessful() else 1)
