"""tools/worldhires_pack.py: the real places' files from the model pack into Mods, all or none, one base map for all of them."""
from __future__ import annotations

import json
import os
import sys
import tempfile
import unittest
from unittest import mock

sys.dont_write_bytecode = True

import ledger  # noqa: E402
import streamworld as sw  # noqa: E402
import worldhires_pack as wp  # noqa: E402

BASE = {f'MAP/{sw.RANGE_MAP}.MAC': b'mac', 'MAP/EDF6SW_BLK_00.FMB': b'fmb'}


class Install(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.game, self.folder = os.path.join(self.tmp.name, 'game'), os.path.join(self.tmp.name, 'models')
        os.makedirs(os.path.join(self.game, 'Mods'))
        os.makedirs(self.folder)
        for name, data in ((wp.PACK_FILE, b'EDWH' * 100), (wp.SURFACE_FILE, b'EDWS' * 50), ('AF_PLACE_SAKAE.STREAM', b'one'),
                           ('AF_PLACE_SAKAE.PROPS', b'trees'), ('AF_PLACE_PRAGUE.STREAM', b'two'), ('AF_PLACE_PRAGUE.PROPS', b'more'),
                           ('EDF6WOOD_TREES.MAC', b'a'), ('EDF6WOOD_TREES.RAB', b'b'), ('EDF6WOOD_TREES.MAD', b'c'),
                           ('EDF6WOOD_TREES.IDX', b'd'), ('note.txt', b'x')):
            with open(os.path.join(self.folder, name), 'wb') as f:
                f.write(data)
        wp.write_index(self.folder)

    def install(self, folder: str | None = 'given') -> tuple[list[str], list]:
        with mock.patch.object(wp.obj_model, 'model_dir', return_value=self.folder if folder == 'given' else folder), \
                mock.patch.object(wp.streamworld, 'range_assets', return_value=BASE):
            return wp.install(self.game, say=lambda _s: None)

    def mods(self) -> set[str]:
        out = set()
        for d, _, names in os.walk(os.path.join(self.game, 'Mods')):
            out |= {os.path.relpath(os.path.join(d, n), os.path.join(self.game, 'Mods')).replace('\\', '/').upper() for n in names}
        return {n for n in out if not n.startswith('.')}

    WANT = {n.upper() for n in (wp.PACK_REL, 'Plugins/' + wp.SURFACE_FILE, *(f'MAP/AF_PLACE_{p}.{k}' for p in ('SAKAE', 'PRAGUE') for k in ('STREAM', 'PROPS')),
                                *(f'MAP/EDF6WOOD_TREES.{k}' for k in ('MAC', 'RAB', 'MAD', 'IDX')), *BASE)}

    def test_installs_once_and_removes(self) -> None:
        written, skipped = self.install()
        self.assertEqual((len(written), skipped), (12, []))
        self.assertEqual(self.mods(), self.WANT)
        self.assertEqual(self.install(), ([], []))
        wp.remove(self.game)
        self.assertEqual(self.mods(), set())

    def test_one_base_map_is_shared_with_the_test_range(self) -> None:
        book = ledger.Ledger(self.game)
        book.put_files(sw.OWNER, BASE)
        self.install()
        book = ledger.Ledger(self.game)
        book.release(sw.OWNER, sorted(book.owned_by(sw.OWNER)), writer=True)       # the range uninstalled: the places keep it
        self.assertEqual(self.mods(), self.WANT)

    def test_all_or_none(self) -> None:
        self.install()
        with open(os.path.join(self.folder, 'AF_PLACE_SAKAE.STREAM'), 'wb') as f:
            f.write(b'ONE')
        written, skipped = self.install()
        self.assertEqual((written, len(skipped)), ([], 1))
        self.assertEqual(self.mods(), set())
        self.assertEqual(len(self.install(None)[1]), 1)

    def test_a_set_that_is_not_whole_has_no_index(self) -> None:
        for gone in ('AF_PLACE_SAKAE.PROPS', 'EDF6WOOD_TREES.MAD', wp.SURFACE_FILE):
            path = os.path.join(self.folder, gone)
            with open(path, 'rb') as f:
                kept = f.read()
            os.remove(path)
            wp.write_index(self.folder)
            self.assertFalse(os.path.exists(os.path.join(self.folder, wp.INDEX_FILE)))
            self.assertEqual((len(self.install()[1]), self.mods()), (1, set()))
            with open(path, 'wb') as f:
                f.write(kept)
            wp.write_index(self.folder)
            self.assertEqual(self.install()[1], [])

    def test_an_index_naming_other_files_is_refused(self) -> None:
        path = os.path.join(self.folder, wp.INDEX_FILE)
        with open(path, encoding='utf-8') as f:
            index = json.load(f)
        index['files']['../evil.STREAM'] = index['files']['AF_PLACE_SAKAE.STREAM']
        with open(path, 'w', encoding='utf-8') as f:
            json.dump(index, f)
        self.assertEqual(len(self.install()[1]), 1)
        self.assertEqual(self.mods(), set())

    def test_owner_is_known(self) -> None:
        self.assertIn(wp.OWNER, ledger.OWNERS)


if __name__ == '__main__':
    unittest.main()
