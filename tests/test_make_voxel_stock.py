"""tools/make_voxel_stock.py through an install's life, on a made-up town and archives that are only names: baked and written, found
current and left alone, made again when what it is made of or with has changed, checked, taken out; and what the log says of it."""
from __future__ import annotations

import contextlib
import io
import os
import re
import shutil
import tempfile
import unittest
from unittest import mock

import numpy as np

import buildcache
import installer
import ledger
import make_voxel_stock as mvs
import voxel_stock as vs

UP = (0., 0., 0., 1.)


def town(*_: object) -> tuple[list[vs.Placed], dict]:
    """Four houses: two alike, one tilted over, one of a model the map has not."""
    house = tuple(('h', (0., y, 0.), UP) for y in (0., 3.5, 7.))
    return ([vs.Placed(1, 'h.mosb', house, (2,) * 3, 11, True), vs.Placed(4, 'h.mosb', house, (2,) * 3, 14, True), vs.Placed(5, 'h.mosb', house, (2,) * 3, 15, False),
             vs.Placed(6, 'gone.mosb', (('gone', (0., 0., 0.), UP),), (2,), 16, True)], {'h': np.array(vs._house(12., 10.5, 12.), np.float64)})


class Install(unittest.TestCase):
    def setUp(self) -> None:
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.game = d.name
        for name in vs.ARCHIVES:
            with open(os.path.join(self.game, name), 'wb') as f:
                f.write(b'CPK ')
        for p in (mock.patch.object(vs, 'stock_maps', lambda _: [('Root.cpk', 'Town'), ('Chunk02.cpk', 'Again')]), mock.patch.object(vs, 'placed_in', town),
                  mock.patch.object(mvs, 'workers', lambda: 1)):
            p.start()
            self.addCleanup(p.stop)
        self.path = ledger.Ledger(self.game).disk(mvs.FILE)

    def install(self) -> tuple[bool, str]:
        """The installer's own step (tools/installer.py install); whether it was made, and what was said."""
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            cache = buildcache.Cache(self.game)
            files = installer.build_asset(cache, mvs, 'x')
            if files is not None:
                mvs.install(self.game, files)
                cache.record(mvs.OWNER, files)
            cache.save()
        return files is not None, out.getvalue()

    def test_the_file(self) -> None:
        made, said = self.install()
        self.assertTrue(made)
        r = vs.Reader(self.path)
        self.assertEqual(r.maps, {'TOWN': r.maps['TOWN'], 'AGAIN': r.maps['TOWN']})
        rows = {record: (placement, check) for record, placement, check in r.maps['TOWN']}
        self.assertEqual({k: c for k, (_, c) in rows.items()}, {1: 11, 4: 14, 6: 16})       # the tilted one is the stock's
        self.assertEqual(rows[1][0], rows[4][0])                                             # alike: once
        self.assertEqual(len(r.placements), 2)
        self.assertTrue(r.grid(rows[1][0]))
        self.assertFalse(r.grid(rows[6][0]))
        self.assertTrue(vs.made(self.path, rows[1][0])[0])                                   # the game reads the same of it
        for text in ('8', '4', '50.0%'):
            self.assertIn(text, said)
        self.assertIn(mvs.ASKEW, said)

    def test_life(self) -> None:
        self.assertTrue(self.install()[0])
        led = ledger.Ledger(self.game)
        self.assertEqual(led.owned_by(mvs.OWNER), [ledger.key(mvs.FILE)])
        self.assertFalse(led.changed(ledger.key(mvs.FILE)))
        with mock.patch.object(mvs, 'bake', side_effect=AssertionError('baked again')):
            self.assertFalse(self.install()[0])
        with open(self.path, 'ab') as f:              # somebody else's hand: the check says so and the next install puts it right
            f.write(b'x')
        self.assertTrue(ledger.Ledger(self.game).changed(ledger.key(mvs.FILE)))
        self.assertTrue(self.install()[0])
        self.assertFalse(ledger.Ledger(self.game).changed(ledger.key(mvs.FILE)))
        os.remove(self.path)
        self.assertTrue(self.install()[0])
        self.assertTrue(os.path.isfile(self.path))
        deleted, kept = mvs.remove(self.game)
        self.assertEqual(([os.path.normcase(p) for p in deleted], kept), ([os.path.normcase(self.path)], []))
        self.assertFalse(os.path.exists(self.path))
        self.assertEqual(ledger.Ledger(self.game).owned_by(mvs.OWNER), [])
        self.assertEqual(mvs.remove(self.game), ([], []))

    def test_made_again(self) -> None:
        self.install()
        newer = {**buildcache.recipes(), mvs.OWNER: 'another'}      # an update of what makes it
        with mock.patch.object(buildcache, 'recipes', lambda: newer):
            self.assertTrue(self.install()[0])
            self.assertFalse(self.install()[0])
        for name in vs.ARCHIVES:                      # and any archive with maps in it
            self.install()
            with open(os.path.join(self.game, name), 'ab') as f:
                f.write(b'patched')
            with self.subTest(archive=name):
                self.assertTrue(self.install()[0])


class Recipe(unittest.TestCase):
    def test_the_core_is_in_it(self) -> None:
        """Every C++ file the grids are made by, and what those take in: a change of one makes the file again."""
        root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        named = set(buildcache.VOXEL_SOURCES)
        for name in named:
            with open(os.path.join(root, name), encoding='utf-8') as f:
                for part in re.findall(r'#include "(voxel_\w+\.h)"', f.read()):
                    if part not in ('voxel_forms.h', 'voxel_stock.h'):          # not in the file: the game makes them
                        self.assertTrue({'src/' + part, 'native/' + part} & named, f'{name}: {part}')
        with tempfile.TemporaryDirectory() as d:
            for name in named:
                os.makedirs(os.path.dirname(os.path.join(d, name)), exist_ok=True)
                shutil.copy(os.path.join(root, name), os.path.join(d, name))
            before = buildcache.voxel_digest(d)
            for name in sorted(named):
                with self.subTest(name=name):
                    with open(os.path.join(d, name), 'ab') as f:
                        f.write(b'//')
                    self.assertNotEqual(before, before := buildcache.voxel_digest(d))
        self.assertTrue(buildcache.source_recipe(root, mvs.OWNER).endswith(buildcache.voxel_digest(root)))
        self.assertEqual(buildcache.source_recipe(root, mvs.OWNER), buildcache.recipes()[mvs.OWNER])


class Wired(unittest.TestCase):
    def test_installer(self) -> None:
        """What of the installer's a stand-in cannot run: that the steps are there."""
        with open(installer.__file__, encoding='utf-8') as f:
            text = f.read()
        self.assertIn('make_voxel_stock.install(game, cities)', text)
        self.assertIn('make_voxel_stock.remove', text)
        self.assertIn('make_voxel_stock.vs.check_package()', text)
        self.assertIn(mvs.OWNER, ledger.OWNERS)
        self.assertIn(mvs.OWNER, buildcache.GROUPS)


if __name__ == '__main__':
    unittest.main()
