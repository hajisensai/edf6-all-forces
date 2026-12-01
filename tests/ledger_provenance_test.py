"""pylib/ledger.py's provenance (`history`, `state`, `blocked`, `sweep`) and the writers that decide by it.

Why (2026-12-02, the player's game): an earlier `release` dropped the entries of 239 files under Mods/MAP whose bytes
were not the last ones written ("someone else changed them") and left the files; from then on every map writer took
them for another mod's and never wrote them again: DESTRUCT data of an older build, MADs whose underlay was of an old
format, a shared texture pool of 0 archives. Now an earlier product of ours (bytes one of our writers wrote there) is
overwritten as ours; a file of unknown origin is left and reported at the end of the install (never silently); a MAD
carrying an underlay that fails map_underlay.verify is rebuilt, or the install fails naming it.

Each case in a temporary game directory; nothing of the real game is read or written."""
from __future__ import annotations

import os
import sys
import tempfile
import unittest

import bigmap
import ledger
import make_destruct_data
import make_map_underlay as mmu
import map_underlay
import mapcache


def fresh(root: str) -> ledger.Ledger:
    """The ledger as another process starting now reads it."""
    ledger._SNAPSHOTS.clear()
    ledger._DISK_SHA.clear()
    return ledger.Ledger(root)


def write(path: str, data: bytes) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)


def read(path: str) -> bytes:
    with open(path, 'rb') as f:
        return f.read()


def orphan(led: ledger.Ledger, rel: str) -> None:
    """What the release before 2026-12-02 left: the entry gone, the file (bytes we wrote earlier) still there."""
    led._refresh()
    del led.files[ledger.key(rel)]
    led._save()


def mad(collision: bytes) -> bytes:
    """A map MAD (MARC) holding `collision` as its collision.hkt."""
    return bigmap.Marc(0, [('collision.hkt', collision), ('other.bin', b'x')]).build()


# an XM_STORY_HAWAII.MAD body of the underlay (2026-12-02), and a body of no underlay
MARKED, UNMARKED = mad(b'TAG0 ... xmhw_g10a_edf6underlay0 ...'), mad(b'TAG0 ... xmhw_g10a_ground0 ...')


class Base(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.root = os.path.join(self.tmp.name, 'game')
        os.makedirs(os.path.join(self.root, 'Mods', 'MAP'))
        ledger.clear_refused()

    def tearDown(self) -> None:
        ledger._SNAPSHOTS.clear()
        ledger._DISK_SHA.clear()
        ledger.clear_refused()
        self.tmp.cleanup()


class Provenance(Base):
    def test_states(self) -> None:
        led = ledger.Ledger(self.root)
        rel = 'MAP/A.DESTRUCT'
        self.assertEqual(led.state(rel), ledger.ABSENT)
        led.put('destruct', rel, b'v1')
        self.assertEqual(led.state(rel), ledger.CURRENT)
        led.put('destruct', rel, b'v2')
        write(led.disk(rel), b'v1')                  # the bytes of an earlier write of ours (a write lost since)
        self.assertEqual(fresh(self.root).state(rel), ledger.STALE)
        write(led.disk(rel), b'someone else')
        self.assertEqual(fresh(self.root).state(rel), ledger.FOREIGN)

    def test_history_outlives_the_entry_and_the_compaction(self) -> None:
        led = ledger.Ledger(self.root)
        led.put('edf5dlc', 'MAP/X.MAD', b'old')
        led.put('jets', 'OBJECT/KEEP.SGO', b'k')     # the ledger is not empty: the snapshot is rewritten, not removed
        orphan(led, 'MAP/X.MAD')
        led.compact()                                # the journal (where the entry was) is folded and goes
        led = fresh(self.root)
        self.assertNotIn('MAP/X.MAD', led.files)
        self.assertEqual(led.history('MAP/X.MAD'), {'edf5dlc': [ledger.sha256(b'old')]})
        self.assertEqual(led.state('MAP/X.MAD'), ledger.STALE)

    def test_entry_without_writers_counts_its_owners(self) -> None:
        """Entries from before `writers` was recorded: their sha is their owners' (LEGACY's is nobody's)."""
        hist: dict = {}
        ledger._remember(hist, 'K', {'owners': ['jets', ledger.LEGACY], 'sha': 's1'})
        self.assertEqual(hist, {'K': {'jets': ['s1']}})
        ledger._remember(hist, 'L', {'owners': [ledger.LEGACY], 'sha': 's2'})
        self.assertNotIn('L', hist)

    def test_history_is_bounded(self) -> None:
        hist: dict = {}
        for i in range(ledger.HISTORY_LIMIT + 5):
            ledger._remember(hist, 'K', {'owners': ['jets'], 'sha': f's{i}', 'writers': {'jets': f's{i}'}})
        self.assertEqual(len(hist['K']['jets']), ledger.HISTORY_LIMIT)
        self.assertEqual(hist['K']['jets'][-1], f's{ledger.HISTORY_LIMIT + 4}')

    def test_release_deletes_an_earlier_product_of_ours(self) -> None:
        """No more files without an owner: bytes we wrote there earlier are deleted like the last ones."""
        led = ledger.Ledger(self.root)
        led.put('edf5dlc', 'MAP/G.MAC', b'mac')
        led.put('edf5dlc', 'MAP/G.MAD', b'mad v1')
        led.put('edf5dlc', 'MAP/G.MAD', b'mad v2')
        write(led.disk('MAP/G.MAD'), b'mad v1')
        deleted, kept = fresh(self.root).release('edf5dlc')
        self.assertEqual(sorted(os.path.basename(p) for p in deleted), ['G.MAC', 'G.MAD'])
        self.assertEqual(kept, [])

    def test_release_keeps_a_file_of_unknown_origin(self) -> None:
        led = ledger.Ledger(self.root)
        led.put('edf5dlc', 'MAP/G.MAD', b'mad')
        write(led.disk('MAP/G.MAD'), b'another mod')
        deleted, kept = fresh(self.root).release('edf5dlc')
        self.assertEqual(deleted, [])
        self.assertEqual(kept, [led.disk('MAP/G.MAD')])
        self.assertEqual(read(led.disk('MAP/G.MAD')), b'another mod')

    def test_sweep(self) -> None:
        led = ledger.Ledger(self.root)
        led.put('destruct', 'MAP/OLD.DESTRUCT', b'ours')
        led.put('destruct', 'MAP/FOREIGN.DESTRUCT', b'ours too')
        led.put('destruct', 'MAP/HELD.DESTRUCT', b'held')
        orphan(led, 'MAP/OLD.DESTRUCT')
        orphan(led, 'MAP/FOREIGN.DESTRUCT')
        write(led.disk('MAP/FOREIGN.DESTRUCT'), b'not ours')
        swept = fresh(self.root).sweep()
        self.assertEqual(swept, [led.disk('MAP/OLD.DESTRUCT')])
        self.assertFalse(os.path.exists(led.disk('MAP/OLD.DESTRUCT')))
        self.assertEqual(read(led.disk('MAP/FOREIGN.DESTRUCT')), b'not ours')
        self.assertEqual(read(led.disk('MAP/HELD.DESTRUCT')), b'held')

    def test_marked_without_history(self) -> None:
        """A MAD no writer recorded, carrying our underlay's mark (an earlier release's): ours, overwritten and swept;
        one without the mark stays of unknown origin."""
        self.assertEqual(ledger.UNDERLAY_TAG, map_underlay.TAG)
        led = ledger.Ledger(self.root)
        led.put('jets', 'OBJECT/KEEP.SGO', b'k')
        write(led.disk('MAP/XM_STORY_HAWAII.MAD'), MARKED)
        write(led.disk('MAP/XM_ALIEN.MAD'), UNMARKED)
        write(led.disk('MAP/XM_ALIEN.MAC'), MARKED)     # the mark is a MAD's: any other file is not claimed by it
        led = fresh(self.root)
        self.assertEqual(led.history('MAP/XM_STORY_HAWAII.MAD'), {})
        self.assertEqual(led.state('MAP/XM_STORY_HAWAII.MAD'), ledger.STALE)
        self.assertFalse(led.blocked('xmmaps', 'MAP/XM_STORY_HAWAII.MAD'))
        self.assertEqual(led.state('MAP/XM_ALIEN.MAD'), ledger.FOREIGN)
        self.assertEqual(led.state('MAP/XM_ALIEN.MAC'), ledger.FOREIGN)
        self.assertEqual(ledger.refused(), [])
        self.assertTrue(led.blocked('xmmaps', 'MAP/XM_ALIEN.MAD'))
        self.assertEqual(ledger.refused(), [('MAP/XM_ALIEN.MAD', ['xmmaps'])])
        self.assertEqual(fresh(self.root).sweep(), [led.disk('MAP/XM_STORY_HAWAII.MAD')])
        self.assertEqual(read(led.disk('MAP/XM_ALIEN.MAD')), UNMARKED)
        self.assertEqual(read(led.disk('MAP/XM_ALIEN.MAC')), MARKED)

    def test_blocked(self) -> None:
        led = ledger.Ledger(self.root)
        self.assertFalse(led.blocked('xmmaps', 'MAP/NONE.MAD'), 'absent')
        led.put('xmmaps', 'MAP/MINE.MAD', b'm')
        self.assertFalse(led.blocked('xmmaps', 'MAP/MINE.MAD'), 'ours, as written')
        led.put('edf41maps', 'MAP/THEIRS.MAD', b't')
        self.assertTrue(led.blocked('xmmaps', 'MAP/THEIRS.MAD'), "another step's current file")
        led.put('xmmaps', 'MAP/STALE.MAD', b'v1')
        led.put('xmmaps', 'MAP/STALE.MAD', b'v2')
        orphan(led, 'MAP/STALE.MAD')
        write(led.disk('MAP/STALE.MAD'), b'v1')
        self.assertFalse(fresh(self.root).blocked('xmmaps', 'MAP/STALE.MAD'), 'an earlier product of ours')
        self.assertEqual(ledger.refused(), [])
        write(led.disk('MAP/ALIEN.MAD'), b'alien')
        self.assertTrue(fresh(self.root).blocked('xmmaps', 'MAP/ALIEN.MAD'))
        self.assertEqual(ledger.refused(), [('MAP/ALIEN.MAD', ['xmmaps'])])


class DestructCommit(Base):
    """make_destruct_data.commit (DESTRUCT written by the installer's underlay step): the first two cases of the task."""

    def test_earlier_product_without_entry_is_overwritten(self) -> None:
        led = ledger.Ledger(self.root)
        rel = 'MAP/IG_DESERT508.DESTRUCT'
        led.put(make_destruct_data.OWNER, rel, b'build 1')
        led.put(make_destruct_data.OWNER, rel, b'build 2')
        led.put('jets', 'OBJECT/KEEP.SGO', b'k')     # not an empty ledger (that one is removed, its history with it)
        write(led.disk(rel), b'build 1')             # the journal says build 2; the disk holds build 1
        orphan(led, rel)
        ledger._SNAPSHOTS.clear()
        written, skipped = make_destruct_data.commit(self.root, {rel: b'build 3'}, [])
        self.assertEqual(written, [led.disk(rel)])
        self.assertEqual(skipped, [])
        self.assertEqual(read(led.disk(rel)), b'build 3')
        led = fresh(self.root)
        self.assertEqual(led.owners(rel), [make_destruct_data.OWNER])
        self.assertEqual(led.state(rel), ledger.CURRENT)
        self.assertEqual(ledger.refused(), [])

    def test_file_of_unknown_origin_is_left_and_reported(self) -> None:
        rel = 'MAP/NW_EUROPE01.DESTRUCT'
        path = os.path.join(self.root, 'Mods', 'MAP', 'NW_EUROPE01.DESTRUCT')
        write(path, b'another mod')
        written, skipped = make_destruct_data.commit(self.root, {rel: b'ours'}, [])
        self.assertEqual(written, [])
        self.assertEqual([r for r, _ in skipped], [rel])
        self.assertEqual(read(path), b'another mod')
        self.assertEqual(ledger.refused(), [('MAP/NW_EUROPE01.DESTRUCT', [make_destruct_data.OWNER])])
        import installer
        with self.assertRaises(SystemExit) as e:     # the install's end: the list, and the install fails
            installer.finish_ledger(self.root)
        self.assertIn('Mods/MAP/NW_EUROPE01.DESTRUCT', str(e.exception.code))
        self.assertEqual(read(path), b'another mod')

    def test_finish_sweeps_and_passes(self) -> None:
        led = ledger.Ledger(self.root)
        led.put(make_destruct_data.OWNER, 'MAP/GONE.DESTRUCT', b'x')
        led.put('jets', 'OBJECT/KEEP.SGO', b'k')
        orphan(led, 'MAP/GONE.DESTRUCT')
        import installer
        installer.finish_ledger(self.root)
        self.assertFalse(os.path.exists(led.disk('MAP/GONE.DESTRUCT')))


# The underlay's formats, stood in for by markers (the real ones need the game's maps: tests/test_map_underlay.py
# test_stale_underlay_rebuilt checks verify on an old-format MAD of a stock map).
OLD, NEW = b'MARC old underlay', b'MARC new underlay'


class ModsOnly(mmu.Maps):
    """Mods/MAP alone (no Chunk02.cpk)."""

    def __init__(self, root: str) -> None:
        self.root = root
        self.mods = os.path.join(root, 'Mods', 'MAP')
        self.stock: dict = {}


class Underlay(Base):
    """tools/make_map_underlay.py: the third case of the task: a MAD with an underlay of an old format is rebuilt, or
    the install fails naming it."""

    def setUp(self) -> None:
        super().setUp()
        names = ('build_map', 'workers', 'Maps', 'havok2020')
        self.saved = {n: getattr(mmu, n) for n in names}
        self.saved_mu = {n: getattr(map_underlay, n) for n in ('underlaid', 'verify')}
        self.built: list[str] = []

        def build_map(maps, name, stats=False, clone=None, read=None):  # noqa: ANN001, ANN202
            self.built.append(name)
            return OLD, NEW, map_underlay.Report()

        mmu.build_map = build_map
        mmu.workers = lambda jobs: 1     # in this process: the stubs reach the job
        mmu.Maps = ModsOnly
        mmu.havok2020 = lambda mad: True
        map_underlay.underlaid = lambda mad: b'underlay' in mad
        map_underlay.verify = lambda mad: ([] if mad == NEW else ['dispatch type 4 (an old format)'], {})
        self.memo = tempfile.TemporaryDirectory()
        self.saved_env = os.environ.get(mapcache.ENV)
        os.environ[mapcache.ENV] = self.memo.name

    def tearDown(self) -> None:
        for n, v in self.saved.items():
            setattr(mmu, n, v)
        for n, v in self.saved_mu.items():
            setattr(map_underlay, n, v)
        mmu._MAPS.clear()
        if self.saved_env is None:
            os.environ.pop(mapcache.ENV, None)
        else:
            os.environ[mapcache.ENV] = self.saved_env
        self.memo.cleanup()
        super().tearDown()

    def test_old_format_of_ours_is_rebuilt(self) -> None:
        led = ledger.Ledger(self.root)
        for ext in ('MAC', 'MAD'):
            led.put(mmu.OWNER, f'MAP/NW_STALE.{ext}', OLD if ext == 'MAD' else b'mac')
        orphan(led, 'MAP/NW_STALE.MAD')                # left by the old release: the writers took it for another mod's
        ledger._SNAPSHOTS.clear()
        written, skipped = mmu.install(self.root)
        self.assertEqual(self.built, ['NW_STALE'])
        self.assertEqual(skipped, [])
        self.assertIn(led.disk('MAP/NW_STALE.MAD'), written)
        self.assertEqual(read(led.disk('MAP/NW_STALE.MAD')), NEW)
        self.assertEqual(fresh(self.root).owners('MAP/NW_STALE.MAD'), [mmu.OWNER])

    def test_another_steps_map_underlaid_once(self) -> None:
        """Another step's map (EDF4.1's): that step leaves its file, underlaid, as it is; the next install reads the
        underlay's own result and takes it from the memo (mapcache `settled`), not building it again at every install
        (2026-12-02: the four EDF4.1 maps and their DESTRUCT)."""
        led = ledger.Ledger(self.root)
        led.put('edf41maps', 'MAP/E41_MAP.MAD', b'edf41 map')
        led.put('edf41maps', 'MAP/E41_MAP.MAC', b'mac')
        written, _skipped = mmu.install(self.root)
        self.assertEqual(self.built, ['E41_MAP'])
        self.assertIn(led.disk('MAP/E41_MAP.MAD'), written)
        self.assertEqual(fresh(self.root).owners('MAP/E41_MAP.MAD'), ['edf41maps'])
        written, skipped = mmu.install(self.root)
        self.assertEqual(self.built, ['E41_MAP'])
        self.assertEqual((written, skipped), ([], []))
        self.assertEqual(read(led.disk('MAP/E41_MAP.MAD')), NEW)

    def test_marked_without_entry_is_rebuilt(self) -> None:
        """No entry, no history, but our underlay's mark in the MAD (2026-12-02, XM_STORY_HAWAII.MAD): rebuilt as ours."""
        write(os.path.join(self.root, 'Mods', 'MAP', 'NW_MARKED.MAD'), MARKED)
        written, skipped = mmu.install(self.root)
        path = os.path.join(self.root, 'Mods', 'MAP', 'NW_MARKED.MAD')
        self.assertEqual(self.built, ['NW_MARKED'])
        self.assertEqual(skipped, [])
        self.assertIn(path, written)
        self.assertEqual(read(path), NEW)
        self.assertEqual(fresh(self.root).owners('MAP/NW_MARKED.MAD'), [mmu.OWNER])
        self.assertEqual(ledger.refused(), [])

    def test_unmarked_without_entry_is_refused(self) -> None:
        """The same without the mark: of unknown origin, left as it is and reported."""
        path = os.path.join(self.root, 'Mods', 'MAP', 'NW_OTHER.MAD')
        write(path, UNMARKED)
        _written, skipped = mmu.install(self.root)
        self.assertEqual(self.built, [])
        self.assertEqual([n for n, _ in skipped], ['NW_OTHER'])
        self.assertEqual(read(path), UNMARKED)
        self.assertEqual(ledger.refused(), [('MAP/NW_OTHER.MAD', [mmu.OWNER])])

    def test_old_format_left_fails_the_install(self) -> None:
        path = os.path.join(self.root, 'Mods', 'MAP', 'NW_ALIEN.MAD')
        write(path, OLD)                               # bytes no writer of ours wrote: not rebuilt
        write(os.path.join(self.root, 'Mods', 'MAP', 'NW_ALIEN.MAC'), b'mac')
        with self.assertRaises(SystemExit) as e:
            mmu.install(self.root)
        self.assertIn('NW_ALIEN', str(e.exception.code))
        self.assertEqual(self.built, [])
        self.assertEqual(read(path), OLD)
        self.assertEqual(ledger.refused(), [('MAP/NW_ALIEN.MAD', [mmu.OWNER])])

    def test_current_format_left_passes(self) -> None:
        write(os.path.join(self.root, 'Mods', 'MAP', 'NW_OK.MAD'), NEW)
        _written, skipped = mmu.install(self.root)
        self.assertEqual([n for n, _ in skipped], ['NW_OK'])


if __name__ == '__main__':
    sys.exit(0 if unittest.main(exit=False).result.wasSuccessful() else 1)
