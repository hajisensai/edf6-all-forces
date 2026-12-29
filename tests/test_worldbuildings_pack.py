"""tools/worldbuildings_pack.py: the real places' buildings and woods made into Mods and taken out again.

Install: the book-keeping with a small stand-in for the generator (no game needed). Real: a place of the generator's own
outlines made with the player's donors and read back (needs the game and edf6cmpl.dll).
"""
from __future__ import annotations

import json
import os
import sys
import tempfile
import unittest
import zlib
from unittest import mock

import numpy as np
import shapely

sys.dont_write_bytecode = True

import building_gen as bg  # noqa: E402
import building_plan  # noqa: E402
import ledger  # noqa: E402
import placenav  # noqa: E402
import streamworld as sw  # noqa: E402
import streamworld_props as swp  # noqa: E402
import test_worldmap_buildings as shared  # noqa: E402
import worldbuildings_pack as wb  # noqa: E402
import worldhires_pack as wp  # noqa: E402

BASE = {f'MAP/{sw.RANGE_MAP}.MAC': b'mac'}


def stand_in(place: str, plan: bytes, woods: bytes, mad: bytes, mac: bytes) -> dict[str, bytes]:
    if plan == b'broken':
        raise ValueError('a plan that does not build')
    return {f'AF_PLACE_{place}.PROPS': plan + woods + mad + mac,
            **{f'EDF6BLD_{place}_P00_P00.{k}': place.encode() + plan + k.encode() for k in ('MAC', 'RAB', 'MAD', 'IDX')}}


def stand_in_navigation(place: str, plan: bytes, props: bytes, stream: str, hires: str, surface: str,
                        donors: dict[str, bytes]) -> dict[str, bytes]:
    with open(stream, 'rb') as f:
        ground = f.read()
    return {f'AF_PLACE_{place}.{k}': ground + donors[k.split('.')[0]] + k.encode() for k in placenav.SUFFIXES}


class Install(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.game, self.ground, self.plans = (os.path.join(self.tmp.name, n) for n in ('game', 'ground', 'plans'))
        self.mods = os.path.join(self.game, 'Mods')
        for d in (os.path.join(self.mods, 'MAP'), self.ground, self.plans):
            os.makedirs(d)
        self.put(self.ground, {wp.PACK_FILE: b'EDWH', wp.SURFACE_FILE: b'EDWS',
                               **{f'AF_PLACE_{p}{k}': p.encode() for p in ('SAKAE', 'PRAGUE') for k in ('.STREAM', '.WOODS')},
                               **{f'{n}.{k}': n.encode() for n in ('EDF6WOOD_TREES', 'EDF6WOOD_SAKAE_00') for k in ('MAC', 'RAB', 'MAD', 'IDX')}})
        self.put(self.plans, {f'AF_PLACE_{p}.BLDG': b'plan ' + p.encode() for p in ('SAKAE', 'PRAGUE')})
        self.put(os.path.join(self.mods, 'MAP'), {'NW_THEIRS.MAC': b'another mod\'s'})
        wp.write_index(self.ground)
        wb.write_index(self.plans)
        for m in (mock.patch.object(wb.obj_model, 'model_dir', side_effect=lambda n: {wp.MODEL_DIR: self.ground, wb.MODEL_DIR: self.plans}[n]),
                  mock.patch.object(wp.streamworld, 'range_assets', return_value=BASE), mock.patch.object(wb, 'make', stand_in),
                  mock.patch.object(wb, 'navigation', stand_in_navigation),
                  mock.patch.object(wb, '_donors', return_value=(b'mad', b'mac', {'NAVMESH': b'n', 'NAVMESH_H': b'h'}))):
            m.start()
            self.addCleanup(m.stop)
        wp.install(self.game, say=lambda _s: None)
        self.before = self.tree()

    @staticmethod
    def put(folder: str, files: dict[str, bytes]) -> None:
        for n, data in files.items():
            with open(os.path.join(folder, n), 'wb') as f:
                f.write(data)

    def tree(self) -> dict[str, bytes]:
        """Mods, less the ledger's own files."""
        out = {}
        for d, _, names in os.walk(self.mods):
            for n in names:
                rel = os.path.relpath(os.path.join(d, n), self.mods).replace('\\', '/')
                if not rel.startswith('.'):
                    with open(os.path.join(d, n), 'rb') as f:
                        out[rel.upper()] = f.read()
        return out

    def install(self) -> tuple[list[str], list]:
        return wb.install(self.game, say=lambda _s: None, workers=1)

    def held(self) -> list[str]:
        return ledger.Ledger(self.game).owned_by(wb.OWNER)

    def test_installs_again_without_a_write_and_removes(self) -> None:
        written, skipped = self.install()
        self.assertEqual((skipped, len(written)), ([], 21))                   # 2 x (4 + PROPS + PACKS + 4 of navigation) and the memo
        now = self.tree()
        listed = now['MAP/AF_PLACE_SAKAE.PACKS'].decode().splitlines()
        self.assertEqual((listed[0], len(listed)), (wb.LIST_MAGIC, 1 + 1 + 4 + 8))
        self.assertEqual([r.split('\t')[0] for r in listed[1:]], sorted(r.split('\t')[0] for r in listed[1:]))
        for name, size, crc in (r.split('\t') for r in listed[1:]):
            data = now['MAP/' + name.upper()]
            self.assertEqual((int(size), int(crc, 16)), (len(data), zlib.crc32(data)), name)
        self.assertNotIn('NAVMESH', now['MAP/AF_PLACE_SAKAE.PACKS'].decode())     # the host's alone: no reason to refuse a guest
        self.assertEqual(now['MAP/AF_PLACE_SAKAE.NAVMESH_H.NVMD'], b'SAKAEhNAVMESH_H.NVMD')
        self.assertNotIn('EDF6WOOD_SAKAE', now['MAP/AF_PLACE_PRAGUE.PACKS'].decode())
        with mock.patch.object(wb, 'make', side_effect=AssertionError('made again')):
            self.assertEqual(self.install(), ([], []))
        self.assertEqual(self.tree(), now)
        wb.remove(self.game)
        self.assertEqual((self.tree(), self.held()), (self.before, []))

    def test_new_code_makes_them_again_and_leaves_no_old_pack(self) -> None:
        """The same plans under a plugin that makes the buildings another way (a part a building, not one a storey): made
        again, and a pack the new way does not have is given back."""
        self.install()
        old, make = self.tree(), wb.make
        self.assertIn('MAP/EDF6BLD_SAKAE_P00_P00.RAB', old)

        def fewer(place, *data):  # noqa: ANN001, ANN002, ANN202
            files = make(place, *data)
            return {k.replace('P00_P00', 'P00_P01'): b'new ' + v for k, v in files.items()} if place.upper() == 'SAKAE' else files

        with mock.patch.object(wb.coderecipe, 'recipe', return_value='another'), mock.patch.object(wb, 'make', fewer):
            self.assertEqual(self.install()[1], [])
        now = self.tree()
        self.assertFalse([n for n in now if 'EDF6BLD_SAKAE_P00_P00' in n])
        self.assertTrue(now['MAP/EDF6BLD_SAKAE_P00_P01.RAB'].startswith(b'new '))
        self.assertNotIn('P00_P00', now['MAP/AF_PLACE_SAKAE.PACKS'].decode())
        wb.remove(self.game)
        self.assertEqual((self.tree(), self.held()), (self.before, []))

    def test_a_reinstall_mends_and_drops(self) -> None:
        self.install()
        good = self.tree()
        os.remove(os.path.join(self.mods, 'MAP', 'EDF6BLD_SAKAE_P00_P00.MAD'))
        self.assertEqual([os.path.basename(p).upper() for p in self.install()[0]], ['EDF6BLD_SAKAE_P00_P00.MAD'])
        self.assertEqual(self.tree(), good)
        self.put(self.plans, {'AF_PLACE_SAKAE.BLDG': b'another plan'})        # the data of a new version
        wb.write_index(self.plans)
        self.assertEqual(self.install()[1], [])
        self.assertIn(b'another plan', self.tree()['MAP/AF_PLACE_SAKAE.PROPS'])
        os.remove(os.path.join(self.plans, 'AF_PLACE_SAKAE.BLDG'))             # a place that is no more: its files go
        wb.write_index(self.plans)
        self.install()
        self.assertFalse([n for n in self.tree() if 'EDF6BLD_SAKAE' in n or n == 'MAP/AF_PLACE_SAKAE.PACKS'])
        wb.remove(self.game)
        self.assertEqual((self.tree(), self.held()), (self.before, []))

    def test_never_over_another_mods_file(self) -> None:
        theirs = {'EDF6BLD_SAKAE_P00_P00.RAB': b'not ours'}
        self.put(os.path.join(self.mods, 'MAP'), theirs)
        _, skipped = self.install()
        self.assertEqual(len(skipped), 1)
        self.assertIn('EDF6BLD_SAKAE_P00_P00.RAB', skipped[0][1])
        now = self.tree()
        self.assertEqual(now['MAP/EDF6BLD_SAKAE_P00_P00.RAB'], b'not ours')
        self.assertNotIn('MAP/AF_PLACE_SAKAE.PROPS', now)                       # none of the place, the other one whole
        self.assertIn('MAP/AF_PLACE_PRAGUE.PACKS', now)
        wb.remove(self.game)
        self.assertEqual(self.tree(), {**self.before, 'MAP/EDF6BLD_SAKAE_P00_P00.RAB': b'not ours'})

    def test_data_that_is_not_whole_installs_nothing(self) -> None:
        self.install()
        self.put(self.plans, {'AF_PLACE_SAKAE.BLDG': b'damaged'})
        written, skipped = self.install()
        self.assertEqual((written, len(skipped), self.tree(), self.held()), ([], 1, self.before, []))

    def test_no_terrain_no_buildings(self) -> None:
        wp.remove(self.game)
        _, skipped = self.install()
        self.assertEqual(len(skipped), 1)   # one line, not one a place
        self.assertEqual([n for n in self.tree() if 'EDF6BLD' in n or 'PLACE' in n], [])

    def test_an_install_cut_short_goes_on(self) -> None:
        real = wb.make

        def stops(place: str, *rest: bytes) -> dict[str, bytes]:
            if place == 'SAKAE':
                raise KeyboardInterrupt
            return real(place, *rest)
        with mock.patch.object(wb, 'make', stops), self.assertRaises(KeyboardInterrupt):
            self.install()
        made = []
        with mock.patch.object(wb, 'make', lambda place, *rest: made.append(place) or real(place, *rest)):
            self.assertEqual(self.install()[1], [])
        self.assertEqual(made, ['SAKAE'])
        wb.remove(self.game)
        self.assertEqual((self.tree(), self.held()), (self.before, []))


class Plan(unittest.TestCase):
    def test_round_trip(self) -> None:
        def ground(e, n):  # noqa: ANN001, ANN202
            return 0.1 * np.asarray(e) + 0.05 * np.asarray(n)
        gen = bg.Generator('sakae', 'EDF6BLD_SAKAE', 'jp', {}, ground, b'x', log=lambda *_: None)
        for f in bg.sample_footprints():
            gen.add(f)
        groups = bg.building_far.groups(gen.placed, bg.block_of, ground)
        data = building_plan.dump(building_plan.Plan('sakae', 'osm', 600.0, '', gen.placed, groups))
        p = building_plan.load(data)
        self.assertEqual(building_plan.dump(p), data)
        self.assertEqual([(q.shape, q.pos(), q.yaw, q.dy) for q in p.placed], [(q.shape, q.pos(), q.yaw, q.dy) for q in gen.placed])
        self.assertEqual([(g.block, g.pos, g.dy, len(g.members)) for g in p.groups], [(g.block, g.pos, g.dy, len(g.members)) for g in groups])
        self.assertIn('ODbL', json.loads(zlib.decompress(data))['credit'])
        for f, q in zip(bg.sample_footprints(), p.placed):                       # x = -east: the ring stands on its footprint
            ring = building_plan.outline(q) * (-1.0, 1.0)
            self.assertLess(np.abs(ring.min(0) - f.outer.min(0)).max(), 0.3)
            self.assertLess(np.abs(ring.max(0) - f.outer.max(0)).max(), 0.3)
            a, b = shapely.Polygon(ring), shapely.Polygon(f.outer)              # not turned half round: an L's box is the same then
            self.assertGreater(a.intersection(b).area / a.union(b).area, 0.95)
        rings = building_plan.outlines(p)
        self.assertEqual(len(rings), len(p.placed))
        twice = building_plan.outlines(building_plan.Plan('sakae', 'osm', 600.0, '', [*p.placed, p.placed[0]], []))
        self.assertEqual(len(twice), len(p.placed) - 1)                         # which of the two is whose is not known

    @unittest.skipUnless(shared.GAME and shared._native(), 'needs the game (the donors) and edf6cmpl.dll')
    def test_a_real_place(self) -> None:
        gen = bg.Generator('sakae', 'EDF6BLD_SAKAE', 'jp', {}, lambda e, n: 0.2 * np.asarray(e), b'x', log=lambda *_: None)
        for f in bg.sample_footprints():
            gen.add(f)
        plan = building_plan.dump(building_plan.Plan('sakae', 'osm', 600.0, '', gen.placed, bg.building_far.groups(gen.placed, bg.block_of)))
        none = building_plan.dump(building_plan.Plan('sakae', '', 1000.0, 'nothing there', [], []))
        woods = building_plan.dump_woods({'format': bg.FORMAT, 'version': bg.VERSION, 'data_version': bg.DATA_VERSION, 'site': 'sakae',
                                          'block_m': bg.BLOCK, 'packs': [], 'models': {}, 'blocks': [], 'far': []})
        files = wb.make('SAKAE', plan, woods, *wb._donors(shared.GAME)[:2])
        table = swp.read(files['AF_PLACE_SAKAE.PROPS'])
        self.assertEqual((len(list(table.props())), len(table.fars) > 0), (len(gen.placed), True))
        self.assertEqual({(round(p.x, 2), round(p.z, 2)) for p in table.props()}, set(building_plan.outlines(building_plan.load(plan))))
        self.assertTrue([n for n in files if n.startswith('EDF6BLD_SAKAE_') and n.endswith('.MAC')])
        empty = wb.make('SAKAE', none, woods, *wb._donors(shared.GAME)[:2])
        self.assertEqual(list(empty), ['AF_PLACE_SAKAE.PROPS'])


if __name__ == '__main__':
    unittest.main()
