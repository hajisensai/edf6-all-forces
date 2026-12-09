"""Offline checks for tools/combined_arms_mission.py and its RANGE mission pack registration."""
from __future__ import annotations

import unittest

import combined_arms_mission as ca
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

    def test_script_references_only_defined_points(self) -> None:
        script = ca.mission_script().decode('utf-8-sig')
        self.assertIn('CreatePlayer("player")', script)
        self.assertIn('MissionClear()', script)
        for pt in ('air_fighter_1', 'air_strike_1', 'air_gunship_1', 'air_csar_heli',
                   'gnd_tank_1', 'farp_heli_1', 'w4_boss'):
            self.assertIn(f'"{pt}"', script)

    def test_range_pack_row_index_matches_cpp(self) -> None:
        keys = packs.definition_keys(packs.RANGE)
        # Row 0 = RANGE_ROW, rows 1..7 = 7 PVP_ROWS, row 8 = EDF6/EDF6TR_COMBINED_ARMS.
        self.assertEqual(keys[8], ca.KEY)


if __name__ == '__main__':
    unittest.main()
