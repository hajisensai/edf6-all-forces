"""The test range takes the installer's tracked vehicles when its build cache says they are current, else builds them.

2026-11-10 (docs/feedback/feedback-2026-11-10-installer-en.md): every install rebuilt every tracked vehicle and walker here, one
after the other, after the installer had built (or reused) the same files. Stand-in builders; temporary Mods only.
"""
from pathlib import Path
import os
import sys
import tempfile
import types
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
import buildcache
import derivedcache
import gen
import ledger

NAME = 'edf6tr_vulcan_mission'
GROUP = 'vulcan'


class Builder:
    def __init__(self, files: dict[str, bytes]) -> None:
        self.files, self.calls = files, 0

    def build(self, root: str) -> dict[str, bytes]:
        self.calls += 1
        return dict(self.files)


class RangeTrackedReuse(unittest.TestCase):
    def test_mission_reinstall_only_replaces_changed_files(self) -> None:
        game = types.SimpleNamespace(read=lambda folder, name: b'site metadata')
        with tempfile.TemporaryDirectory() as root:
            mission = gen.RANGE_MISSION
            folder = Path(gen.mission_dir(root, mission))
            def install(script):
                gen._write_mission(root, game, mission, 'M045', script, b'points')

            with patch.object(gen.modfiles, 'atomic_write', wraps=gen.modfiles.atomic_write) as write:
                install('first')
                self.assertEqual(write.call_count, 4)
                write.reset_mock()
                install('first')
                write.assert_not_called()
                (folder / 'MISSION.RMPA').unlink()
                install('updated')
                self.assertEqual([Path(c.args[0]).name for c in write.call_args_list],
                                 ['MISSION.AC', 'MISSION.RMPA'])
                self.assertEqual((folder / 'MISSION.AC').read_bytes(), b'\xef\xbb\xbfupdated')
                self.assertEqual((folder / 'MISSION.RMPA').read_bytes(), b'points')

    def run_range(self, root: str, current: bool, builder: Builder) -> None:
        cache = types.SimpleNamespace(recorded=lambda group: group == GROUP,
                                      current=lambda group, settings=None: current and group == GROUP)
        with patch.object(gen, 'ground_tool', lambda name: builder), \
                patch.object(gen, 'vehicle_sgo', lambda game, name, model=None: b'range sgo'), \
                patch.object(buildcache, 'Cache', lambda game: cache):
            gen._write_derived(root, types.SimpleNamespace(root=root), {NAME})

    def test_current_installer_files_are_needed_not_built(self) -> None:
        vehicle = gen.TRACKED_MISSION[NAME]
        expected = gen.range_files(NAME)[1:]
        made = {f'OBJECT/{vehicle.sgo}.SGO': b'call-in', **{rel: rel.encode() for rel in expected}}
        with tempfile.TemporaryDirectory() as root:
            led = ledger.Ledger(root)
            for rel, data in made.items():   # the installer's group, as make_tracked_combat.install leaves it
                led.put(GROUP, rel, data)
            builder = Builder({rel: b'rebuilt' for rel in made})
            self.run_range(root, True, builder)
            self.assertEqual(builder.calls, 0)
            led = ledger.Ledger(root)
            for rel in expected:
                self.assertEqual(set(led.owners(rel)), {GROUP, gen.OWNER}, rel)
                self.assertEqual(Path(led.disk(rel)).read_bytes(), rel.encode(), 'the installer\'s bytes, untouched')
            self.assertNotIn(gen.OWNER, led.owners(f'OBJECT/{vehicle.sgo}.SGO'), 'the call-in SGO is not the range\'s')
            # the installer's cache no longer current (a changed generator): built here, as before
            self.run_range(root, False, builder)
            self.assertEqual(builder.calls, 1)
            self.assertEqual(Path(ledger.Ledger(root).disk(expected[0])).read_bytes(), b'rebuilt')

    def test_jet_cache_tracks_stock_model_recipe_and_build_options(self) -> None:
        import jet_models

        with tempfile.TemporaryDirectory() as root, tempfile.TemporaryDirectory() as store, \
                patch.dict(os.environ, {derivedcache.ENV: store}), \
                patch.dict(derivedcache._RECIPES, {'range_jet': 'range-1', 'jets': 'jets-1'}):
            stock = Path(root, 'Root.cpk')
            stock.write_bytes(b'stock')
            model_input = {'external': 'model-1'}

            def inputs(_root, group, _memo):
                st = stock.stat()
                return {'archive': [str(stock), st.st_size, st.st_mtime_ns, st.st_ctime_ns],
                        **(model_input if group == 'jets' else {})}

            calls = []

            def generate():
                calls.append(1)
                return stock.read_bytes() + model_input['external'].encode()

            def build(model=None, mode='cells'):
                return gen.RangeBuilds(root).fetch(jet_models.M101_FILE, 'shape', generate, model=model, mode=mode)

            with patch.object(buildcache, 'inputs', inputs):
                self.assertEqual(build(), b'stockmodel-1')
                self.assertEqual(build(), b'stockmodel-1')
                self.assertEqual(len(calls), 1)
                model_input['external'] = 'model-2'
                self.assertEqual(build(), b'stockmodel-2')
                stock.write_bytes(b'stock update')
                self.assertEqual(build(), b'stock updatemodel-2')
                build(model=['bomber'])
                build(mode='pieces')
                derivedcache._RECIPES['range_jet'] = 'range-2'
                build()
                self.assertEqual(len(calls), 6)

    def test_current_cache_without_the_files_builds(self) -> None:
        vehicle = gen.TRACKED_MISSION[NAME]
        expected = gen.range_files(NAME)[1:]
        made = {f'OBJECT/{vehicle.sgo}.SGO': b'call-in', **{rel: b'built' for rel in expected}}
        with tempfile.TemporaryDirectory() as root:
            builder = Builder(made)
            self.run_range(root, True, builder)   # a standalone range: nothing of the group's installed
            self.assertEqual(builder.calls, 1)
            led = ledger.Ledger(root)
            for rel in expected:
                self.assertEqual(led.owners(rel), [gen.OWNER], rel)


if __name__ == '__main__':
    unittest.main()
