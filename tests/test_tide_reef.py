"""鸣潮礁 (tools/tide_mission.py, make_tide_reef.py, pylib/tide_eel.py): the mission row and script, the scene, its
inventory's ownership, the release lists, and the eel's rig on the local EDF6 donor."""
from __future__ import annotations

import ast
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import numpy as np

import build_release
import buildcache
import combined_arms_mission
import ledger
import make_edf5_campaign as campaign
import make_mushroom_district
import gltf
import make_tide_reef
import map_import
import mushroom_mission
import obj_model
import rebuild_navigation
import rmpa_legacy
import rootcpk
import tide_eel
import tide_mission

ROOT = Path(__file__).resolve().parents[1]
MODELS = ROOT / 'models' / 'tide_reef'


class MissionTests(unittest.TestCase):
    def test_script_spawns_each_wave_after_the_one_before_is_gone(self):
        script = tide_mission.mission_script().decode('utf-8-sig')
        self.assertIn(f'const string map = "app:/Map/{tide_mission.MAP}.mac"', script)
        self.assertIn(f'const string enemy = "app:/Object/{tide_mission.ENEMY}.sgo"', script)
        at = 0
        for wave in tide_mission.WAVES:
            for point in wave:
                at = script.index(f'CreateEnemy("{point}", enemy, 1.0, false);', at)
            at = script.index('while (GetTeamObjectCount(TEAM_ID_ENEMY) > 0) yield();', at)
        self.assertGreater(script.index('MissionClear();'), at)
        self.assertEqual(script.count('CreateEnemy('), sum(map(len, tide_mission.WAVES)))
        # Every member of a room waits for the others between its own preload and the map.
        order = [script.index(s) for s in ('WaitPreload();', 'Online_WaitStart();', 'EndLoading();', '    Map(map,', 'CreatePlayer(')]
        self.assertEqual(order, sorted(order))

    def test_shared_wave_script_keeps_the_mushroom_mission_bytes(self):
        # The digest is part of the pack's definition a room compares: 42ec5a0a's, before the script was shared.
        self.assertEqual(hashlib.sha256(mushroom_mission.mission_script()).hexdigest(),
                         '62e3be030a1aa491af7fea39d8f904e67f8c45a5cefa6f1023b9eedc88ee6370')

    def rows(self, **extra):
        like = SimpleNamespace(items=[0, 0, campaign.RANGE_LIKE, 0, 0, 0, 0, 'ui', 'bgm', 'progress', 'flags'])
        table = SimpleNamespace(root={'table': SimpleNamespace(items=[like])})
        game = SimpleNamespace(read=lambda *_: b'')
        with patch.object(campaign.dsgo, 'parse', return_value=table):
            return campaign.range_rows(game, **extra)

    def test_row_is_last_and_moves_no_other_row(self):
        district, ship = ({'key': k, 'group': 'range'} for k in (mushroom_mission.KEY, campaign.land_battleship_mission.KEY))
        reef = {'key': tide_mission.KEY, 'group': 'range'}
        for others in ({'district': district}, {'district': district, 'battleship': ship}, {}):
            before = [r['key'] for r in self.rows(**others)]
            now = self.rows(**others, reef=reef)
            self.assertEqual([r['key'] for r in now], [*before, tide_mission.KEY])
            self.assertFalse(now[-1]['stable'])
        self.assertEqual([r['key'] for r in self.rows(district=district, reef=reef, places=campaign.bigworld_mission.rows())],
                         campaign.definition_keys(campaign.RANGE))

    def test_every_older_layout_keeps_its_map(self):
        rows = [{'key': k} for k in campaign.definition_keys(campaign.RANGE)]
        keys = [r['key'] for r in rows]
        older = campaign.older_layouts(campaign.RANGE, rows, True)
        self.assertEqual([k for _, k in older], campaign.released_layouts(campaign.RANGE.tag)[:-1], 'a released layout dropped')
        own = [k for k in keys if not k.startswith(campaign.worldmap.PLACE_KEY_PREFIX)]
        self.assertEqual(keys[:len(own)], own)
        self.assertIn(own[:-1], [k for _, k in older], 'the list as it was before the reef')
        text = campaign.packs_ini((campaign.RANGE,), {campaign.RANGE.group: rows}).decode()
        for marker, old in older:
            self.assertIn(f'\r\nFrom{marker}={len(old)}:{",".join(str(keys.index(k)) for k in old)}\r\n', text)
        self.assertEqual(own[-2:], [combined_arms_mission.LAB_KEY, tide_mission.KEY])


class SceneTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.scene = make_tide_reef.scene(MODELS)

    def test_spawns_stand_on_the_reef_inside_the_play_area(self):
        sc, (cx, cy, cz) = self.scene, tide_mission.CENTER
        self.assertEqual(set(sc.spawns), set(tide_mission.SITES))
        self.assertLessEqual({p for w in tide_mission.WAVES for p in w} | {'player'}, set(sc.spawns))
        ground, = [m for m in sc.models.values() if m.ground]
        for name, ((x, y, z), face) in sc.spawns.items():
            with self.subTest(name=name):
                self.assertLess(abs(x-cx), tide_mission.HALF[0])
                self.assertLess(abs(z-cz), tide_mission.HALF[1])
                above = y - cy - make_tide_reef.floor_height(ground, x-cx, z-cz)
                self.assertTrue(1. < above < 2., above)
                self.assertNotEqual((x, z), (face[0], face[2]))

    def test_no_eel_starts_inside_scenery(self):
        """Its whole length trails away from the point it faces."""
        sc = self.scene
        for name in {p for w in tide_mission.WAVES for p in w}:
            (x, _, z), (fx, _, fz) = sc.spawns[name]
            d = math.hypot(fx-x, fz-z)
            body = [(x-(fx-x)/d*s, z-(fz-z)/d*s) for s in range(-4, 83)]
            for pl in sc.placements:
                if not sc.models[pl.model].ground:
                    corners = np.asarray(sc.models[pl.model].collision).reshape(-1, 3)
                    reach = np.hypot(corners[:, 0], corners[:, 2]).max()
                    gap = min(math.hypot(a-pl.pos[0], b-pl.pos[2]) for a, b in body) - reach
                    self.assertGreater(gap, 0., f'{name}: {pl.node}')


    def test_plain_matrix_steps_agree_with_numpy(self):
        rng = np.random.default_rng(7)
        a, b, v = rng.normal(size=(5, 4)), rng.normal(size=(4, 4)), rng.normal(size=4)
        np.testing.assert_allclose(gltf.mul(a, b), a @ b, atol=1e-12)
        np.testing.assert_allclose(gltf.dot(a, v), a @ v, atol=1e-12)
        np.testing.assert_allclose(gltf.inverse(b), np.linalg.inv(b), atol=1e-10)
        np.testing.assert_allclose(gltf.normal_matrix(b), np.linalg.inv(b[:3, :3]).T, atol=1e-10)
        np.testing.assert_allclose(gltf.norm(v), np.linalg.norm(v), atol=1e-12)
        with self.assertRaises(ValueError):
            gltf.inverse(np.zeros((4, 4)))

    def test_geometry_does_not_depend_on_the_cpu(self):
        """The installed files' hashes are part of the definition a room compares, and each member builds its own:
        OpenBLAS picks its kernel (and its rounding) by the CPU."""
        code = ('import hashlib, sys, make_tide_reef as r\n'
                'h = hashlib.sha256()\n'
                'for m in r.scene(sys.argv[1]).models.values():\n'
                '    for a in (m.collision, *(x for p in m.parts for x in (p.pos, p.nrm))): h.update(a.tobytes())\n'
                'print(h.hexdigest())')
        digests = set()
        for core in ('Nehalem', 'Haswell'):
            env = {**os.environ, 'PYTHONPATH': os.pathsep.join(p for p in sys.path if p), 'OPENBLAS_CORETYPE': core,
                   'PYTHONIOENCODING': 'utf-8'}
            run = subprocess.run([sys.executable, '-c', code, str(MODELS)], env=env, capture_output=True, encoding='utf-8', check=True)
            digests.add(run.stdout.split()[-1])
        self.assertEqual(len(digests), 1)


class InventoryTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='edf6-tide-')
        self.addCleanup(temp.cleanup)
        self.root = temp.name
        # The underlay's own proof reads the game's archives (tests/test_underlay_writer_settled.py has it): none here.
        import make_map_underlay
        underlaid = patch.object(make_map_underlay, 'underlaid_files', return_value=set())
        underlaid.start()
        self.addCleanup(underlaid.stop)
        sc = SimpleNamespace(spawns={n: ((0., 0., 0.), (1., 0., 0.)) for n in tide_mission.SITES}, routes={})
        self.files = {f'MAP/{tide_mission.MAP}.MAD': b'mad', f'MAP/{tide_mission.MAP}.NAVMESH.HKT': b'nav',
                      'OBJECT/AF_TIDE_EEL.SGO': b'eel', tide_mission.POINTS: map_import.mission_rmpa(sc)}

    def publish(self):
        files = dict(self.files)
        files[make_tide_reef.MANIFEST] = json.dumps({ledger.key(k): hashlib.sha256(v).hexdigest()
                                                     for k, v in files.items()}).encode()
        return make_tide_reef.install(self.root, files)

    def test_row_needs_the_whole_verified_inventory(self):
        self.assertIsNone(tide_mission.row(self.root))
        self.assertEqual(len(self.publish()), len(self.files)+1)
        self.assertEqual(self.publish(), [], 'an unchanged install writes nothing')
        row = tide_mission.row(self.root)
        self.assertEqual((row['key'], row['map']), (tide_mission.KEY, tide_mission.MAP))
        self.assertEqual(set(row['title']) & set(campaign.LANGS), set(campaign.LANGS))
        self.assertEqual(set(row['brief']), set(campaign.LANGS))
        self.assertEqual(row['sha']['MISSION.AC'], hashlib.sha256(tide_mission.mission_script()).hexdigest())
        self.assertIsNone(make_mushroom_district.installed_signature(self.root), "one mission's files are not another's")
        Path(self.root, 'Mods', 'OBJECT', 'AF_TIDE_EEL.SGO').write_bytes(b'changed')
        self.assertIsNone(tide_mission.row(self.root))

    def test_missing_spawn_is_refused(self):
        sc = SimpleNamespace(spawns={'player': ((0., 0., 0.), (1., 0., 0.))}, routes={})
        self.files[tide_mission.POINTS] = map_import.mission_rmpa(sc)
        self.publish()
        with self.assertRaisesRegex(ValueError, 'missing reef spawns'):
            tide_mission.row(self.root)

    def test_another_owner_is_kept_and_removal_is_complete(self):
        rel = 'OBJECT/AF_TIDE_EEL.SGO'
        path = Path(self.root, 'Mods', *rel.split('/'))
        path.parent.mkdir(parents=True)
        path.write_bytes(b'someone else')
        with self.assertRaises(ValueError):
            self.publish()
        self.assertEqual(path.read_bytes(), b'someone else')
        path.unlink()
        self.publish()
        deleted, kept = make_tide_reef.remove(self.root)
        self.assertEqual((len(deleted), kept), (len(self.files)+1, []))
        self.assertEqual(ledger.Ledger(self.root).owned_by(make_tide_reef.OWNER), [])

    def test_final_navigation_pass_keeps_the_owner_and_the_row(self):
        """The installer bakes navigation again after the row is indexed: the reef stays its writer, and only a bake
        with the pass's receipt leaves the mission's identity as it was."""
        self.files.update({f'MAP/{tide_mission.MAP}.{s}': b'nav '+s.encode() for s in rebuild_navigation.FILES})
        self.publish()
        before = tide_mission.row(self.root)
        led = ledger.Ledger(self.root)
        rels = {s: f'MAP/{tide_mission.MAP}.{s}' for s in rebuild_navigation.FILES}
        for rel in rels.values():
            self.assertEqual(rebuild_navigation._writer(led, rel), make_tide_reef.OWNER)
        hashes = {s: hashlib.sha256(b'baked '+s.encode()).hexdigest() for s in rels}
        for s, rel in rels.items():
            led.put(make_tide_reef.OWNER, rel, b'baked '+s.encode())
        self.assertIsNone(tide_mission.row(self.root), 'no receipt yet')
        led.put(rebuild_navigation.OWNER, rebuild_navigation._receipt(tide_mission.MAP),
                json.dumps({'key': 'k', 'files': hashes}).encode())
        self.assertEqual(tide_mission.row(self.root), before)


class RegistrationTests(unittest.TestCase):
    def test_installer_builds_records_and_removes_the_reef(self):
        self.assertIn(make_tide_reef.OWNER, ledger.OWNERS)
        self.assertIn(make_tide_reef.OWNER, buildcache.GROUPS)
        self.assertIs(buildcache.tool(make_tide_reef.OWNER), make_tide_reef)
        self.assertEqual(buildcache.MODEL_INPUTS[make_tide_reef.OWNER], 'tide_reef')
        tree = ast.parse((ROOT/'tools/installer.py').read_text(encoding='utf-8'))
        functions = {f.name: ast.unparse(f) for f in tree.body if isinstance(f, ast.FunctionDef)}
        body = functions['install']
        steps = [body.index(s) for s in ('build_asset(cache, make_tide_reef', 'make_tide_reef.install(game, reef)',
                                         'cache.record(make_tide_reef.OWNER, reef)', 'campaign = build_packs(',
                                         'make_map_underlay.run(', 'rebuild_navigation.install(')]
        self.assertEqual(steps, sorted(steps), 'the assets before the row that names them, navigation last')
        self.assertIn('make_tide_reef.remove', functions['uninstall'])

    def test_release_carries_the_pinned_model_files(self):
        self.assertIn('tide_reef', build_release.RELEASE_MODELS)
        spec = json.loads((ROOT/'data/release-model-inputs.json').read_bytes())
        pinned = {f['path']: f for f in spec['files'] if f['path'].startswith('models/tide_reef/')}
        disk = {f'models/tide_reef/{p.name}': p.read_bytes() for p in MODELS.iterdir()}
        self.assertEqual(set(pinned), set(disk))
        for path, data in disk.items():
            self.assertEqual((pinned[path]['size_bytes'], pinned[path]['sha256'], pinned[path]['source']),
                             (len(data), hashlib.sha256(data).hexdigest(), 'repo'))
        with patch.object(obj_model, 'model_dir', return_value=str(MODELS)):
            self.assertEqual(tide_mission.thumbnail(), disk['models/tide_reef/mission.dds'])
        with patch.object(obj_model, 'model_dir', return_value=None), self.assertRaises(FileNotFoundError):
            tide_mission.thumbnail()


class MotionTests(unittest.TestCase):
    def test_spine_does_not_stretch_and_loops_close(self):
        for name in ('walk_F', 'turn_L', 'turn_R', 'stand', 'gisan', 'capture_start', 'death'):
            clip = SimpleNamespace(name=name)
            for phase in np.linspace(0, 1, 17):
                tracks = tide_eel.pose(clip, phase)
                points = np.array([tracks[b+'_translation'] for b in tide_eel.BONES])
                np.testing.assert_allclose(np.linalg.norm(np.diff(points, axis=0), axis=1), tide_eel.STEP, atol=1.e-9)
            if name != 'death':
                first, last = tide_eel.pose(clip, 0.), tide_eel.pose(clip, 1.)
                for key in first:
                    np.testing.assert_allclose(first[key], last[key], atol=1.e-9, err_msg=f'{name} {key}')


@unittest.skipUnless((Path(rootcpk.DEFAULT_GAME) / 'Root.cpk').is_file(), 'needs the local EDF6 donor')
class RigTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        import mdb
        cls.files = tide_eel.build(rootcpk.DEFAULT_GAME)
        cls.rab = mdb.rab_read(cls.files['OBJECT/AF_TIDE_EEL.MRAB'])
        cls.md = mdb.mdb_read(next(f.data for f in cls.rab.files if f.name == 'tide_eel.mdb'))

    def test_every_spine_segment_has_one_hittable_body(self):
        import dsgo
        import ragdoll_fit
        import sgo
        import shkt_check
        root = dsgo.parse(self.files['OBJECT/AF_TIDE_EEL.SGO']).root
        binding = root.get('ragdoll').items[1].data
        shkt = self.files['OBJECT/AF_TIDE_EEL.SHKT']
        self.assertFalse(shkt_check.problems(shkt))
        self.assertFalse(ragdoll_fit.problems(self.md, shkt, binding))
        links = [link.src for link in ragdoll_fit.links(sgo.read(binding)[1], 'ragdoll_from_animation')]
        for bone in tide_eel.BONES:
            self.assertEqual(links.count(bone), 1, bone)

    def test_visible_mesh_is_weighted_to_its_own_bones(self):
        import graft_pure
        import mdb
        names = {self.md.name_of(self.md.bones[i].name) for i, p in graft_pure.skinned_points(self.md).items() if len(p)}
        self.assertEqual(names, {*tide_eel.BONES, 'reef_jaw'})
        self.assertTrue(mdb.folder_order_ok(self.rab))


if __name__ == '__main__':
    unittest.main()
