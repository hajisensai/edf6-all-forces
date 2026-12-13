"""Offline checks for tools/combined_arms_mission.py and its RANGE mission pack registration."""
from __future__ import annotations

import re
import unittest
from unittest.mock import patch

import combined_arms_mission as ca
import gen
import make_edf5_campaign as packs
import rmpa_legacy
import steel_tide
import steel_airfield


class CombinedArmsMissionTest(unittest.TestCase):
    def test_steel_tide_airfield(self) -> None:
        import struct
        files = steel_tide.compile_battle(lambda x, z: -20.0)
        decoded, _ = rmpa_legacy.decode6(files[ca.POINTS])
        pts = {p['name']: p for sec in decoded['points']['list'] for group in sec['items'] for p in group['items']}
        x0, x1, z0, z1 = steel_airfield.APRON
        for key, (x, z) in steel_airfield.STANDS.items():
            pos, face = (struct.unpack('>4f', b''.join(pts[key][tag])) for tag in ('pos', 'face'))
            self.assertEqual(pos[:3], (x, steel_airfield.HEIGHT + 1.5, z + steel_airfield.REAR))
            self.assertEqual(face[0], x)
            self.assertGreater(face[2], pos[2])
            self.assertTrue(x0 < x < x1 and z0 < z < z1)
        a, b, c, d = steel_airfield.RUNWAY
        self.assertEqual((b-a, d-c, c), (104, 1600, z1))
        self.assertEqual((a+b)/2, steel_airfield.STANDS['air_fighter_1'][0])
        mesh = steel_airfield.Mesh()
        steel_airfield.runway(mesh)
        # Every physical triangle lies on the pavement, not its markings.
        self.assertTrue(all(y == 0 for tri in mesh.collision for _, y, _ in tri))
        area = sum(abs((q[0]-p[0])*(r[2]-p[2]) - (r[0]-p[0])*(q[2]-p[2]))/2
                   for p, q, r in mesh.collision)
        self.assertEqual(area, (490-230) * (d-c+steel_airfield.OVERRUN))

    def test_steel_tide_deployment_and_fleet(self) -> None:
        files = steel_tide.compile_battle(lambda x, z: 0.0)
        script = files[ca.SCRIPT].decode('utf-8-sig')
        self.assertEqual(steel_tide.row(files)['key'], packs.definition_keys(packs.RANGE)[8])
        self.assertIn('SetTeamID(TEAM_ID_NEUTRAL)', script)
        self.assertIn('GetTeamObjectCount(TEAM_ID_FRIEND)', script)
        main = script.split('void Main()')[1]
        self.assertIn('app:/Map/AF_STEELTIDE.mac', main)
        self.assertNotIn('ig_Heigen601.mac', main)
        self.assertLess(main.index('GetTeamObjectCount(TEAM_ID_FRIEND)'), main.index('Counterattack();'))
        self.assertNotIn('CreateEnemy(', main)
        self.assertNotIn('Wait(8.', main)
        self.assertNotIn('MissionGameOverEvent(', script)
        self.assertNotIn('SetDurabilityMin(', script)
        self.assertNotIn('SetInvincible(', script)
        for name, count in ((steel_tide.ARGO, 4), (steel_tide.BASE, 2), (steel_tide.WALKER, 2),
                            (steel_tide.HULL, 3), ('edf6vc_jet_drone', 18)):
            # One preload and exactly count individual creation sites.
            self.assertEqual(script.count(f'"{steel_tide.asset(name)}"'), count + 1)
        self.assertEqual(set(re.findall(r'(argo\d)\.Action\(0\)', script)), {'argo0', 'argo3'})
        self.assertIn('MOVINGFORTRESS_CORE', script)
        self.assertGreaterEqual(steel_airfield.FRONT - steel_airfield.REAR - steel_airfield.RUNWAY[3], 7000)
        for token in ('AirStrike', 'mission_pe_breakroof', 'FugitiveDust', 'demosatellitelaser', 'demomissile'):
            self.assertNotIn(token, script)
        self.assertEqual(script.count('e513_shieldbearer.sgo'), 5)
        self.assertNotIn('Advance(', script)  # never override a player order by timer
        self.assertEqual(script.count('SetAiRoute("out_armor'), 27)
        self.assertEqual(script.count('SetAiRoute("out_squad'), 9)
        self.assertEqual(script.count('JoinFront(CreateEnemyGroup('), 80)
        self.assertTrue(all(min(abs(steel_tide.front_lane(x)-c) for c in steel_tide.LANES) <= 141
                            for _, _, x in steel_tide.NORMAL))
        self.assertEqual(script.count('Survivors(column'), 27)
        self.assertEqual(script.count('Survivors(foot'), 9)
        self.assertEqual(script.count('MissionClear();'), 1)
        self.assertEqual(set(re.findall(r'"(app:/object/[^"]+)"', script)),
                         set(re.findall(r'Preload\("(app:/object/[^"]+)"', script)))

    def test_steel_tide_reinforcements(self) -> None:
        script = steel_tide.compile_battle(lambda x, z: 0.0)[ca.SCRIPT].decode('utf-8-sig')
        counts = [0] * 5
        for wave, size in re.findall(r'CreateEnemyGroup\("line(\d+)_\d+_\d+", [^,]+, "[^"]+", (\d+),', script):
            counts[int(wave)] += int(size)
        self.assertEqual(counts, [240] * 5)
        self.assertIn('while (columnIndex < 80 ||', script)
        for model in ('j20', 'a10'):
            self.assertEqual(script.count(f'"app:/object/edf6vc_steel_{model}.sgo"'), 3)
        self.assertNotIn('edf6tr_pjet_', script)
        self.assertEqual(script.count('> capacity) return;'), 80)
        self.assertIn('int capacity = 128;', script)
        self.assertIn('if (population > 160) capacity = 88;', script)
        self.assertIn('if (population > 200) capacity = 48;', script)
        self.assertEqual(len(set(steel_tide.BIRD_PORTS)), 12)
        for x, y, z in steel_tide.BIRD_PORTS:
            self.assertIn((-x, y, z), steel_tide.BIRD_PORTS)
        self.assertLess(script.rindex('CreateEnemyGroup('), script.rindex('Finale();'))
        for actor in ('monster501', 'monster501_king', 'e504_monstera', 'ufocarrier301', 'ufocarrier401',
                      'dragonsmall401', 'edf41_dragonsmall401', 'dragonbig401', 'edf6vc_steel_arsenal'):
            self.assertGreater(script.count(f'"{steel_tide.asset(actor)}"'), 1, actor)

    def test_steel_tide_waypoints(self) -> None:
        files = steel_tide.compile_battle(lambda x, z: x * .005 + z * .003)
        script = files[ca.SCRIPT].decode('utf-8-sig')
        decoded, _ = rmpa_legacy.decode6(files[ca.POINTS])
        pts = {p['name'] for sec in decoded['points']['list'] for ps in sec['items'] for p in ps['items']}
        refs = re.findall(r'(?:Create(?:Friend(?:Squad)?|Player|Vehicle2|Enemy(?:Group)?|EventObject2)|'
                          r'Quake|Factor_PlayerPointDistance|PointAirStrike)\("([^"]+)"', script)
        self.assertEqual(set(refs), pts)
        self.assertEqual(len([p for p in pts if p.startswith('LS_U')]), 18)
        routes = decoded['routes']['list'][0]
        starts = set()
        for route in routes['routes']:
            ids = route['idx']
            self.assertEqual(len(ids), 5)
            starts.add(routes['wps'][ids[0]]['name'])
            for idx in ids:
                self.assertTrue(set(routes['wps'][idx]['links']).issubset(ids))
        self.assertEqual(len(starts), 88)
        for start in starts:
            self.assertIn(f'"{start}"', script)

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
