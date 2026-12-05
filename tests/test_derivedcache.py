"""pylib/derivedcache.py: the test processes' shared store of game-derived builds, and the tracked vehicles' builds
(tools/make_tracked_combat.py _assets) through it.

The store must be invisible: off without $EDF6_DERIVED_CACHE (the installer: only its INSTALL_NAMESPACES), a hit only for a whole entry of the same
key, a torn or foreign entry built again, and a stored build the same as a fresh one.
"""
from __future__ import annotations

import os
import pickle
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent

import derivedcache  # noqa: E402


class StoreTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        env = mock.patch.dict(os.environ, {derivedcache.ENV: self.tmp.name})
        env.start()
        self.addCleanup(env.stop)
        self.builds = 0

    def build(self, value=('model', b'\x00\x01', {'a': 1.5})):
        def run():
            self.builds += 1
            return value
        return run

    def test_off_without_the_variable_builds_every_time(self) -> None:
        with mock.patch.dict(os.environ, {}, clear=True):
            self.assertIsNone(derivedcache.folder())
            for _ in range(2):
                derivedcache.fetch('ns', lambda: self.fail('a key made with the store off'), self.build())
        self.assertEqual(self.builds, 2)
        self.assertEqual(list(Path(self.tmp.name).rglob('*')), [])

    def test_second_fetch_of_a_key_reads_the_stored_build(self) -> None:
        first = derivedcache.fetch('ns', lambda: {'k': 1}, self.build())
        second = derivedcache.fetch('ns', lambda: {'k': 1}, self.build())
        self.assertEqual(self.builds, 1)
        self.assertEqual(first, second)
        self.assertIsNot(first, second)   # a stored build is a copy of its own: no reader sees another's changes

    def test_another_key_or_namespace_is_another_build(self) -> None:
        derivedcache.fetch('ns', lambda: {'k': 1}, self.build())
        derivedcache.fetch('ns', lambda: {'k': 2}, self.build())
        derivedcache.fetch('other', lambda: {'k': 1}, self.build())
        self.assertEqual(self.builds, 3)

    def test_the_environment_is_part_of_the_key(self) -> None:
        derivedcache.fetch('ns', lambda: {'k': 1}, self.build())
        with mock.patch.object(derivedcache, 'environment', return_value={'numpy': 'another'}):
            derivedcache.fetch('ns', lambda: {'k': 1}, self.build())
        self.assertEqual(self.builds, 2)

    def test_a_torn_or_foreign_entry_is_built_again_and_replaced(self) -> None:
        derivedcache.fetch('ns', lambda: {'k': 1}, self.build())
        path, key_text = derivedcache.entry_path('ns', {'k': 1})
        whole = path.read_bytes()
        payload = pickle.dumps('another value', protocol=pickle.HIGHEST_PROTOCOL)
        for broken in (whole[:-1], whole[:10], b'', whole[:len(derivedcache.MAGIC)] + b'\x00' * 32 + whole[len(derivedcache.MAGIC) + 32:],
                       derivedcache._encode(b'another key', payload),
                       whole[:-1] + bytes([whole[-1] ^ 1])):
            with self.subTest(size=len(broken)):
                path.write_bytes(broken)
                before = self.builds
                self.assertEqual(derivedcache.fetch('ns', lambda: {'k': 1}, self.build()), self.build()())
                self.assertEqual(self.builds, before + 2)   # built again (and the comparison's own call)
                self.assertEqual(derivedcache._decode(path.read_bytes(), key_text),
                                 pickle.dumps(self.build()(), protocol=pickle.HIGHEST_PROTOCOL))

    def test_the_first_stored_entry_of_a_key_is_kept(self) -> None:
        # Two processes building the same key at once: the second's rename finds the first's entry and leaves it.
        path, key_text = derivedcache.entry_path('ns', {'k': 1})
        first = derivedcache._encode(key_text, pickle.dumps('first', protocol=pickle.HIGHEST_PROTOCOL))
        derivedcache._store(path, first)
        derivedcache._store(path, derivedcache._encode(key_text, pickle.dumps('second')))
        self.assertEqual(path.read_bytes(), first)
        self.assertEqual([p.name for p in path.parent.iterdir()], [path.name])   # no temporary file left

    def test_the_installer_keeps_only_its_namespaces(self) -> None:
        """$EDF6_INSTALL_DERIVED (tools/installer.py): the small results of INSTALL_NAMESPACES are kept, the big
        intermediate builds are built every time and never written to a player's disk; the tests' store wins."""
        with tempfile.TemporaryDirectory() as store, \
                mock.patch.dict(os.environ, {derivedcache.INSTALL_ENV: store}, clear=True):
            for _ in range(2):
                derivedcache.fetch('ground_sgo', lambda: {'k': 1}, self.build())
            self.assertEqual(self.builds, 1)
            for _ in range(2):
                derivedcache.fetch('tracked_assets', lambda: self.fail('a key made for a namespace not kept'),
                                   self.build())
            self.assertEqual(self.builds, 3)
            self.assertEqual([p.parent.name for p in Path(store).rglob('*.pickle')], ['ground_sgo'])
            self.assertEqual(derivedcache.INSTALL_NAMESPACES, ('ground_sgo', 'jet_model_of', 'range_jet'))
            with mock.patch.dict(os.environ, {derivedcache.ENV: self.tmp.name}):
                self.assertEqual(derivedcache.folder('ground_sgo'), Path(self.tmp.name))

    def test_the_frozen_installer_keys_by_the_shipped_recipe(self) -> None:
        """The frozen installer has no source: a group's recipe is the release's asset_recipes.json's
        (coderecipe.recipe), the digest buildcache.source_recipe gives from the source."""
        import buildcache
        import coderecipe
        with tempfile.TemporaryDirectory() as meipass:
            os.makedirs(os.path.join(meipass, 'plugin'))
            with open(os.path.join(meipass, 'plugin', coderecipe.RECIPES), 'w', encoding='utf-8') as f:
                f.write('{"katyusha": "shipped"}')
            with mock.patch.object(sys, 'frozen', True, create=True), \
                    mock.patch.object(sys, '_MEIPASS', meipass, create=True), \
                    mock.patch.object(buildcache, 'inputs', return_value={}), \
                    mock.patch.dict(derivedcache._RECIPES, clear=True):
                self.assertEqual(derivedcache.group_key('game', 'katyusha')['recipe'], 'shipped')
        with mock.patch.dict(derivedcache._RECIPES, clear=True), mock.patch.object(buildcache, 'inputs', return_value={}):
            self.assertEqual(derivedcache.group_key('game', 'katyusha')['recipe'],
                             buildcache.source_recipe(str(ROOT), 'katyusha'))

    def test_the_store_is_one_folder_for_the_machine_not_a_build_dir(self) -> None:
        with mock.patch.dict(os.environ, {'LOCALAPPDATA': 'X:/local'}):
            self.assertEqual(derivedcache.shared_folder(), Path('X:/local/edf6-all-forces/derived-cache'))
        cmake = (ROOT / 'CMakeLists.txt').read_text(encoding='utf-8')
        self.assertIn('$ENV{LOCALAPPDATA}/edf6-all-forces/derived-cache', cmake)
        self.assertIn('EDF6_DERIVED_CACHE=${EDF6_DERIVED_CACHE_DIR}', cmake)
        self.assertNotIn('CMAKE_BINARY_DIR}/derived-cache', cmake)

    def test_a_hit_marks_the_entry_used_and_the_trim_drops_the_least_recently_used(self) -> None:
        root = Path(self.tmp.name)
        for i, name in enumerate(('old', 'mid', 'new')):
            derivedcache.fetch('ns', lambda i=i: {'k': i}, lambda i=i: b'x' * 1000)
        entries = {i: derivedcache.entry_path('ns', {'k': i})[0] for i in range(3)}
        for age, i in enumerate((0, 1, 2)):
            os.utime(entries[i], (1000 + age, 1000 + age))
        derivedcache.fetch('ns', lambda: {'k': 0}, self.build())   # a hit: entry 0 is now the most recent
        size = entries[0].stat().st_size
        derivedcache.trim(root, size * 2)
        self.assertEqual([i for i in range(3) if entries[i].exists()], [0, 2])
        derivedcache.trim(root, 0)
        self.assertEqual(list(root.glob('*/*.pickle')), [])


class TrackedAssetsTests(unittest.TestCase):
    """make_tracked_combat._assets through the store: the stored build is the fresh one, and a model folder's change
    is another key."""

    KIND = 'patriot'   # the cheapest kind to build (about 2 s)

    @classmethod
    def setUpClass(cls) -> None:
        import rootcpk
        if not (Path(rootcpk.DEFAULT_GAME) / 'Root.cpk').is_file():
            raise unittest.SkipTest('EDF6 Root.cpk unavailable')
        import make_tracked_combat
        if make_tracked_combat.model_missing(cls.KIND):
            raise unittest.SkipTest(f'{cls.KIND}: its model folder is missing')

    def setUp(self) -> None:
        import make_tracked_combat
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        env = mock.patch.dict(os.environ, {derivedcache.ENV: self.tmp.name})
        env.start()
        self.addCleanup(env.stop)
        memo = mock.patch.dict(make_tracked_combat._ASSETS, clear=True)
        memo.start()
        self.addCleanup(memo.stop)

    @staticmethod
    def flat(assets: tuple) -> tuple:
        import mdb
        arc, md, shkt, binding, overrides, report = assets
        return arc, mdb.mdb_write(md), shkt, binding, pickle.dumps(overrides), pickle.dumps(report)

    def test_a_stored_build_is_the_fresh_build(self) -> None:
        import make_tracked_combat as combat
        import vcobjects as vc
        import rootcpk
        game = vc.Game(rootcpk.DEFAULT_GAME)
        fresh = combat._build_assets(game, self.KIND)
        stored = combat._assets(game, self.KIND)       # built and stored
        combat._ASSETS.clear()                          # another process: only the store
        with mock.patch.object(combat, '_build_assets', side_effect=AssertionError('built again')):
            read = combat._assets(game, self.KIND)
        self.assertEqual(self.flat(fresh), self.flat(stored))
        self.assertEqual(self.flat(fresh), self.flat(read))
        # What vehicle_sgo and authored make from it: the same bytes as from the fresh build.
        with mock.patch.object(combat, '_assets', return_value=fresh):
            want = combat.vehicle_sgo(game, self.KIND)
        self.assertEqual(combat.vehicle_sgo(game, self.KIND), want)

    def test_the_model_folder_and_the_switches_are_the_key(self) -> None:
        import buildcache
        import make_tracked_combat as combat
        import vcobjects as vc
        import rootcpk
        import wt_tracked
        game = vc.Game(rootcpk.DEFAULT_GAME)
        key = combat._assets_key(game, self.KIND)
        self.assertEqual(key['inputs'], buildcache.inputs(game.root, self.KIND))
        self.assertEqual(key['recipe'], buildcache.source_recipes(str(ROOT))[self.KIND])
        with mock.patch.object(wt_tracked, 'ENABLED', not wt_tracked.ENABLED):
            self.assertNotEqual(combat._assets_key(game, self.KIND), key)
        with mock.patch.object(buildcache, 'inputs', return_value={**key['inputs'], 'model': None}):
            self.assertNotEqual(combat._assets_key(game, self.KIND), key)


class GroupBuildTests(unittest.TestCase):
    """The other generators' builds (make_xmorph.build, car_model.build, gen.ground_sgo) through the store: a group's key
    is its generator closure, its inputs and its switches, and the stored files are the fresh ones."""

    KIND = 'xm_small_infantry'   # a cheap build (the walkers' and the car's go the same way)

    @classmethod
    def setUpClass(cls) -> None:
        import rootcpk
        import make_xmorph
        if not (Path(rootcpk.DEFAULT_GAME) / 'Root.cpk').is_file():
            raise unittest.SkipTest('EDF6 Root.cpk unavailable')
        if not make_xmorph.deployable(cls.KIND):
            raise unittest.SkipTest(f'{cls.KIND}: its model folder is missing')

    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        env = mock.patch.dict(os.environ, {derivedcache.ENV: self.tmp.name})
        env.start()
        self.addCleanup(env.stop)

    def test_a_stored_build_is_the_fresh_build_and_the_second_call_does_not_build(self) -> None:
        import make_xmorph
        import rootcpk
        # no cache at all (nor the install's), but the same model folder as the calls below (obj_model.model_roots:
        # $EDF6VC_MODELS where the pack is not the developer's folder, the build VM's)
        keep = {k: os.environ[k] for k in ('EDF6VC_MODELS',) if k in os.environ}
        with mock.patch.dict(os.environ, keep, clear=True):
            fresh = make_xmorph.build(rootcpk.DEFAULT_GAME, self.KIND)
        stored = make_xmorph.build(rootcpk.DEFAULT_GAME, self.KIND)   # built and stored
        with mock.patch.object(make_xmorph, '_build', side_effect=AssertionError('built again')):
            read = make_xmorph.build(rootcpk.DEFAULT_GAME, self.KIND)
        self.assertEqual(fresh, stored)
        self.assertEqual(fresh, read)

    def test_the_recipe_the_inputs_and_the_switches_are_the_key(self) -> None:
        import buildcache
        import rootcpk
        key = derivedcache.group_key(rootcpk.DEFAULT_GAME, self.KIND)
        self.assertEqual(key['inputs'], buildcache.inputs(rootcpk.DEFAULT_GAME, self.KIND))
        self.assertEqual(key['recipe'], buildcache.source_recipes(str(ROOT))[self.KIND])
        self.assertNotEqual(derivedcache.group_key(rootcpk.DEFAULT_GAME, self.KIND, wt=True),
                            derivedcache.group_key(rootcpk.DEFAULT_GAME, self.KIND, wt=False))
        with mock.patch.object(buildcache, 'inputs', return_value={**key['inputs'], 'model': None}):
            self.assertNotEqual(derivedcache.group_key(rootcpk.DEFAULT_GAME, self.KIND), key)

    def test_every_ground_mission_names_a_build_cache_group(self) -> None:
        import buildcache
        import gen
        for sgo_name, module in gen.GROUND_MISSION.items():
            kind = sgo_name.removeprefix(gen.DERIVED_PREFIX).removesuffix('_mission')
            group = kind if kind in buildcache.XMORPH else module.removeprefix('make_')
            self.assertIn(group, buildcache.GROUPS, sgo_name)


if __name__ == '__main__':
    unittest.main()
