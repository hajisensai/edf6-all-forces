"""The new classes' generators (tools/make_zw_classes.py, tools/make_air_raider_npc.py, tools/make_zw_vehicles.py) are
build cache groups (pylib/buildcache.py): an unchanged reinstall verifies their files and builds none of them.

Why (2026-12-02): the installer built all three on every install (the Vehicler's vehicles' collision fitting and
textures: 99 to 175 s of a reinstall whose inputs had not changed). They read only Root.cpk and (the vehicles) their
War Thunder model folders, both buildcache.inputs. No game."""
from __future__ import annotations

import importlib
import sys
import unittest
from pathlib import Path

import buildcache
import ledger
import wt_tracked
import zw_vehicles


class ZwGroups(unittest.TestCase):
    def test_registered(self) -> None:
        for group, module in (('zwclass', 'make_zw_classes'), ('airraider', 'make_air_raider_npc'),
                              ('zwvehicle', 'make_zw_vehicles')):
            self.assertIn(group, buildcache.GROUPS)
            self.assertIn(group, ledger.OWNERS)
            self.assertEqual(buildcache.generator(group), module)
            tool = buildcache.tool(group)
            self.assertIs(tool, importlib.import_module(module))
            self.assertEqual(tool.OWNER, group)
            self.assertIs(buildcache.builder(group), tool.build)
            self.assertTrue(callable(tool.install) and callable(tool.remove))

    def test_vehicle_model_folders_are_inputs(self) -> None:
        self.assertEqual(buildcache.MODEL_INPUTS['zwvehicle'],
                         tuple(wt_tracked.FOLDERS[kind] for kind in zw_vehicles.MODEL_KINDS))
        self.assertNotIn('zwclass', buildcache.MODEL_INPUTS)
        self.assertNotIn('airraider', buildcache.MODEL_INPUTS)

    def test_recipes_follow_their_code(self) -> None:
        recipes = buildcache.source_recipes(buildcache.coderecipe.ROOT) if hasattr(buildcache, 'coderecipe') else \
            buildcache.source_recipes(str(__import__('pathlib').Path(__file__).resolve().parent.parent))
        for group in buildcache.ZW_GROUPS:
            self.assertTrue(recipes[group])
        self.assertNotEqual(recipes['zwvehicle'], recipes['zwclass'])


if __name__ == '__main__':
    sys.exit(0 if unittest.main(exit=False).result.wasSuccessful() else 1)
