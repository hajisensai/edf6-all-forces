"""Offline checks for tools/combined_arms_mission.py and its RANGE mission pack registration."""
from __future__ import annotations

import re
import unittest
from unittest.mock import patch

import combined_arms_mission as ca
import gen
import make_edf5_campaign as packs
import rmpa_legacy


class CombinedArmsMissionTest(unittest.TestCase):
    def test_rmpa_round_trip_and_points(self) -> None:
        raw = ca.mission_rmpa()
        decoded, _ = rmpa_legacy.decode6(raw)
        pts = {
            p['name']
            for section in decoded['points']['list']
            for pset in section['items']
            for p in pset['items']
        }
        self.assertEqual(pts, set(ca.SPAWN_POINTS))

    @patch('real_jet_model.model_dir', return_value='models')
    @patch('c130_model.model_dir', return_value='models')
    def test_script_references_only_defined_points(self, *_models) -> None:
        script = ca.mission_script().decode('utf-8-sig')
        self.assertIn('CreatePlayer("player")', script)
        self.assertIn('MissionClear()', script)
        self.assertNotIn('edf6vc_fly_gunship', script)
        self.assertIn('edf6vc_c130_gunship.sgo', script)
        self.assertEqual(script.count(ca.ENEMY_JET), 9)  # preload and two in each of four waves
        for pt in ('air_fighter_1', 'air_strike_1', 'air_gunship_1', 'air_csar_heli',
                   'gnd_tank_1', 'farp_heli_1', 'w4_boss'):
            self.assertIn(f'"{pt}"', script)

    def test_enemy_groups_use_the_stock_signature(self) -> None:
        # EDF.dll registers ::ObjectGroup CreateEnemyGroup_Area(const string &in point, const string &in sgo, int count,
        # float level, bool): five arguments. A sixth (the old radius) fails the script's compile and the mission never
        # leaves the loading screen (2026-12-10).
        script = ca.mission_script().decode('utf-8-sig')
        calls = re.findall(r'CreateEnemyGroup_Area\(([^;]*)\);', script)
        self.assertTrue(calls)
        for args in calls:
            self.assertEqual(len(args.split(',')), 5, args)

    @patch('real_jet_model.model_dir', return_value=None)
    @patch('c130_model.model_dir', return_value=None)
    def test_no_pack_never_restores_bombers(self, *_models) -> None:
        script = ca.mission_script().decode('utf-8-sig')
        self.assertNotIn('edf6tr_pjet_', script)
        self.assertNotIn(ca.ENEMY_JET, script)
        self.assertNotIn('gunship.sgo', script)
        self.assertIn('air_csar_heli', script)
        self.assertFalse(set(gen.RANGE_AIRFRAMES) & gen.always_spawned())
        self.assertFalse(set(gen.RANGE_AIRFRAMES) & gen.placeable_derived())
        self.assertFalse(any(gen.AIR_ENEMY in s for s in gen.grand_air()))
        plan, _ = gen.without_missing('', gen.air_battle(gen.Plan()))
        self.assertFalse(plan.air.enabled)
        self.assertFalse(set(gen.RANGE_AIRFRAMES) & gen.spawned(plan))

    @patch('real_jet_model.model_dir', return_value='models')
    def test_generated_vehicles_are_installed_with_every_range(self, *_models) -> None:
        # The range writes only the generated vehicles something it installs creates: the combined-arms battle's must
        # be among them whatever the launcher's plan is, or the mission names an SGO the game cannot find.
        ours = {name for name in ca.spawned() if name.startswith(gen.DERIVED_PREFIX)}
        self.assertIn('edf6tr_jet_enemy_fighter_mission', ours)
        self.assertLessEqual(ours, gen.DERIVED.keys())
        self.assertEqual(gen.always_spawned(), ours)

    def test_range_pack_row_index_matches_cpp(self) -> None:
        keys = packs.definition_keys(packs.RANGE)
        # Row 0 = RANGE_ROW, rows 1..7 = 7 PVP_ROWS, row 8 = EDF6/EDF6TR_COMBINED_ARMS.
        self.assertEqual(keys[8], ca.KEY)


if __name__ == '__main__':
    unittest.main()
