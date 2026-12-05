"""tools/make_map_underlay.py: a map job (_job, run in worker processes by _each) never opens the ledger
Mods/.edf6vc_files.json; whether a map's clone pass runs is decided by the caller from the ledger it holds.

Why (2026-12-01, a first install): install saves the ledger (pylib/modfiles.atomic_write: os.replace) for each map as
the workers finish, while the other workers are still running; a worker that built its own ledger.Ledger had the file
open (Python's open: no FILE_SHARE_DELETE), and Windows refuses a replace over a file another process has open with
WinError 5 (access denied), whatever share mode the reader asks for. Without the game: the maps are a stand-in Mods/MAP,
the map build is stubbed (it records what it was given)."""
from __future__ import annotations

import inspect
import os
import sys
import tempfile
import unittest

import ledger
import mapcache
import make_map_underlay as mmu


class ModsOnly(mmu.Maps):
    """Mods/MAP alone (no Chunk02.cpk)."""

    def __init__(self, root: str) -> None:
        self.root = root
        self.mods = os.path.join(root, 'Mods', 'MAP')
        self.stock: dict = {}


class WorkerLedger(unittest.TestCase):
    def setUp(self) -> None:
        self.saved = {n: getattr(mmu, n) for n in ('build_map', 'workers', 'Maps')}
        self.saved_ledger = mmu.ledger.Ledger
        self.calls: list[tuple[str, object]] = []
        self.in_job = False

        def build_map(maps, name, stats=False, clone=None, read=None, stock=None):  # noqa: ANN001, ANN202
            self.calls.append((name, clone))
            return None, 'stub', None

        real = ledger.Ledger

        def guarded(root: str):  # noqa: ANN202
            if self.in_job:
                raise AssertionError('a map job opened the ledger')
            return real(root)

        orig_job = mmu._job

        def job(*args):  # noqa: ANN002, ANN202
            self.in_job = True
            try:
                return orig_job(*args)
            finally:
                self.in_job = False

        mmu.build_map = build_map
        mmu.workers = lambda jobs: 1          # here, in this process: the patches reach the job
        mmu.Maps = ModsOnly
        mmu.ledger.Ledger = guarded
        mmu._job = job
        self.orig_job = orig_job
        self.memo = tempfile.TemporaryDirectory()                     # the installer's memo: not the user's
        self.saved_env = os.environ.get(mapcache.ENV)
        os.environ[mapcache.ENV] = self.memo.name

    def tearDown(self) -> None:
        for n, v in self.saved.items():
            setattr(mmu, n, v)
        mmu.ledger.Ledger = self.saved_ledger
        mmu._job = self.orig_job
        mmu._MAPS.clear()
        if self.saved_env is None:
            os.environ.pop(mapcache.ENV, None)
        else:
            os.environ[mapcache.ENV] = self.saved_env
        self.memo.cleanup()

    def test_job_takes_clone_and_never_reads_the_ledger(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            mmu._MAPS[root] = ModsOnly(root)
            got = list(mmu._each(root, {'A': mmu.Spec(True), 'B': mmu.Spec(False)}, False))
        self.assertEqual(sorted(self.calls), [('A', True), ('B', False)])
        self.assertEqual(sorted(r[0] for r in got), ['A', 'B'])
        self.assertIn('spec', inspect.signature(self.orig_job).parameters)
        self.assertNotIn('Ledger', inspect.getsource(self.orig_job))

    def test_install_decides_clone_from_its_own_ledger(self) -> None:
        with tempfile.TemporaryDirectory() as root:
            led = ledger.Ledger(root)
            for ext in ('MAC', 'RAB', 'MAD'):        # one step of ours wrote all three: its clone pass runs
                led.put('edf41maps', f'MAP/OURS.{ext}', ext.encode())
            led.put('edf41maps', 'MAP/MIXED.MAD', b'MAD')
            led.put('xmmaps', 'MAP/MIXED.MAC', b'MAC')   # two writers: not cloned
            written, skipped = mmu.install(root)
        self.assertEqual(sorted(self.calls), [('MIXED', False), ('OURS', True)])
        self.assertEqual(written, [])
        self.assertEqual(sorted(n for n, _ in skipped), ['MIXED', 'OURS'])


if __name__ == '__main__':
    sys.exit(0 if unittest.main(exit=False).result.wasSuccessful() else 1)
