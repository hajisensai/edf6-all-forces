"""A map another step of ours writes before the underlay (tools/edf5_dlc.py, tools/make_xm_maps.py) is not written again
when Mods holds the underlay's result of those very bytes (tools/make_map_underlay.py underlaid_files).

Why (pr492-9ddfcad7, 2026-12-02): such a writer compared Mods with its own pre-underlay bytes, which Mods never holds
after an install, so every install wrote its maps (hundreds of MB) and the underlay put its result back over them.
The writer may skip only what is proven: the memo's result of a build that read exactly its bytes, on disk now. Without
the game: the maps are a stand-in Mods/MAP, the map build is stubbed (it appends to the MAD and counts its calls)."""
from __future__ import annotations

import os
import sys
import tempfile
import unittest
from collections.abc import Iterator, Mapping

import edf5_dlc
import ledger
import map_underlay
import mapcache
import make_map_underlay as mmu
from modfiles import sha256, sha256_file


class ModsOnly(mmu.Maps):
    """Mods/MAP alone (no Chunk02.cpk)."""

    def __init__(self, root: str) -> None:
        self.root = root
        self.mods = os.path.join(root, 'Mods', 'MAP')
        self.stock: dict = {}


class Files(Mapping[str, bytes]):
    """edf5_dlc.Files' interface: {Mods path: bytes}, sha(rel) without reading."""

    def __init__(self, data: dict[str, bytes]) -> None:
        self.data = data
        self.read: list[str] = []

    def __getitem__(self, rel: str) -> bytes:
        self.read.append(rel)
        return self.data[rel]

    def for_install(self, rel: str) -> bytes:
        return self[rel]

    def __iter__(self) -> Iterator[str]:
        return iter(self.data)

    def __len__(self) -> int:
        return len(self.data)

    def sha(self, rel: str) -> str:
        return sha256(self.data[rel])


class WriterSettled(unittest.TestCase):
    def setUp(self) -> None:
        self.saved = {n: getattr(mmu, n) for n in ('build_map', 'workers', 'Maps')}
        self.builds: list[str] = []

        def build_map(maps, name, stats=False, clone=None, read=None, stock=None):  # noqa: ANN001, ANN202
            self.builds.append(name)
            mad = read(f'{name}.MAD')
            read(f'{name}.MAC')
            read(f'{name}.RAB')
            return mad, mad + b'+underlay', map_underlay.Report()

        mmu.build_map = build_map
        mmu.workers = lambda jobs: 1          # here, in this process: the patches reach the job
        mmu.Maps = ModsOnly
        self.memo = tempfile.TemporaryDirectory()                     # the installer's memo: not the user's
        self.saved_env = os.environ.get(mapcache.ENV)
        os.environ[mapcache.ENV] = self.memo.name
        self.tmp = tempfile.TemporaryDirectory()
        self.root = self.tmp.name
        mmu._MAPS[self.root] = ModsOnly(self.root)

    def tearDown(self) -> None:
        for n, v in self.saved.items():
            setattr(mmu, n, v)
        mmu._MAPS.clear()
        if self.saved_env is None:
            os.environ.pop(mapcache.ENV, None)
        else:
            os.environ[mapcache.ENV] = self.saved_env
        self.memo.cleanup()
        self.tmp.cleanup()

    def files(self, mad: bytes = b'mad') -> Files:
        return Files({'MAP/IG_TEST.MAD': mad, 'MAP/IG_TEST.MAC': b'mac', 'MAP/IG_TEST.RAB': b'rab',
                      'OBJECT/E5_TEST.SGO': b'object'})

    def disk(self, rel: str) -> str | None:
        return sha256_file(os.path.join(self.root, 'Mods', *rel.split('/')))

    def install(self, files: Files) -> list[str]:
        """One install's two steps in their order: the writer, then the underlay."""
        written = edf5_dlc.install(self.root, files, mmu.underlaid_files)
        mmu.install(self.root, say=lambda line: None)
        return written

    def test_second_install_writes_nothing(self) -> None:
        first = self.install(self.files())
        self.assertEqual(len(first), 4)
        self.assertEqual(self.builds, ['IG_TEST'])
        self.assertEqual(self.disk('MAP/IG_TEST.MAD'), sha256(b'mad+underlay'))
        self.assertEqual(ledger.Ledger(self.root).owners('MAP/IG_TEST.MAD'), [edf5_dlc.OWNER])
        files = self.files()
        self.assertEqual(self.install(files), [])           # the writer: nothing (it wrote the MAD every time before)
        self.assertEqual(files.read, [])                    # its bytes not even put together
        self.assertEqual(self.builds, ['IG_TEST'])          # the underlay: settled, not built again
        self.assertEqual(self.disk('MAP/IG_TEST.MAD'), sha256(b'mad+underlay'))
        self.assertEqual(ledger.Ledger(self.root).state('MAP/IG_TEST.MAD'), ledger.CURRENT)

    def test_new_bytes_are_written(self) -> None:
        self.install(self.files())
        written = self.install(self.files(b'mad v2'))
        self.assertEqual([os.path.basename(p) for p in written], ['IG_TEST.MAD'])
        self.assertEqual(self.builds, ['IG_TEST', 'IG_TEST'])
        self.assertEqual(self.disk('MAP/IG_TEST.MAD'), sha256(b'mad v2+underlay'))

    def test_only_what_is_proven(self) -> None:
        self.install(self.files())
        led = ledger.Ledger(self.root)
        shas = {rel: sha256(data) for rel, data in self.files().data.items()}
        self.assertEqual(mmu.underlaid_files(self.root, led, shas), {'MAP/IG_TEST.MAD', 'MAP/IG_TEST.MAC', 'MAP/IG_TEST.RAB'})
        # other bytes of the writer's: the underlay of those was never built
        self.assertEqual(mmu.underlaid_files(self.root, led, {**shas, 'MAP/IG_TEST.MAC': sha256(b'mac v2')}), set())
        # another code version of the underlay: not its result
        saved = dict(mapcache._CONTEXT)
        try:
            mapcache._CONTEXT['map_underlay'] = {**mapcache.context('map_underlay'), 'recipe': 'another'}
            self.assertEqual(mmu.underlaid_files(self.root, led, shas), set())
        finally:
            mapcache._CONTEXT.clear()
            mapcache._CONTEXT.update(saved)
        # Mods changed since (the MAD not the result any more): written again
        with open(os.path.join(self.root, 'Mods', 'MAP', 'IG_TEST.MAD'), 'ab') as f:
            f.write(b'!')
        self.assertEqual(mmu.underlaid_files(self.root, led, shas), set())

    def test_the_memo_gone_writes_again(self) -> None:
        self.install(self.files())
        for fn in os.listdir(os.path.join(self.memo.name, 'underlay')):
            os.remove(os.path.join(self.memo.name, 'underlay', fn))
        written = self.install(self.files())
        self.assertEqual(sorted(os.path.basename(p) for p in written), ['IG_TEST.MAD'])
        self.assertEqual(self.disk('MAP/IG_TEST.MAD'), sha256(b'mad+underlay'))

    def test_underlay_off_compares_the_bytes_alone(self) -> None:
        self.install(self.files())
        written = edf5_dlc.install(self.root, self.files())
        self.assertEqual([os.path.basename(p) for p in written], ['IG_TEST.MAD'])

    def test_planning_needs_no_source_of_an_underlaid_map(self) -> None:
        """edf5_dlc.unavailable (make_edf5_campaign.plan, edf5_dlc.build): a map Mods holds as the underlay left it over
        the registry's bytes is in place, as install takes it: its EDF6 sources are not asked (they were read and hashed
        at every install); with the underlay off, or another registry sha, they are."""
        self.install(self.files())
        files = self.files().data
        reg = {'groups': {'IG_TEST': {'kind': 'map', 'needs': [], 'files': [r for r in files if r.startswith('MAP/')]}},
               'files': {rel: {'sha': sha256(data), 'kind': 'edf6', 'archive': 'Chunk02.cpk', 'path': rel}
                         for rel, data in files.items()}}
        asked: list[str] = []

        class Edf6:
            where: dict = {}

            def __init__(self, root: str) -> None:
                pass

            def missing(self, archive: str, rel: str) -> str:
                asked.append(rel)
                return f'no {rel} here'

        saved = edf5_dlc.registry, edf5_dlc.Edf6
        edf5_dlc.registry, edf5_dlc.Edf6 = (lambda: reg), Edf6
        try:
            self.assertEqual(edf5_dlc.unavailable(self.root, mmu.underlaid_files), [])
            self.assertEqual(asked, [])
            self.assertEqual(edf5_dlc.unavailable(self.root), [('IG_TEST', 'no MAP/IG_TEST.MAD here')])
            self.assertEqual(asked, ['MAP/IG_TEST.MAD'])                # its sha is the writer's, not the disk's
            reg['files']['MAP/IG_TEST.MAD']['sha'] = sha256(b'mad v2')      # new bytes to write: their source needed
            self.assertEqual(edf5_dlc.unavailable(self.root, mmu.underlaid_files),
                             [('IG_TEST', 'no MAP/IG_TEST.MAD here')])
        finally:
            edf5_dlc.registry, edf5_dlc.Edf6 = saved


if __name__ == '__main__':
    sys.exit(0 if unittest.main(exit=False).result.wasSuccessful() else 1)
