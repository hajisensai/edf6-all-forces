"""Every EDF4.1 port object carries game_object_camera_setting (offline, no game needed).

EDF6's GameObject constructor (EDF.dll 0x545670) always calls 0x54DDF0, which looks `game_object_camera_setting` up
in the object's SGO and takes item 0 of what it finds. When the SGO has members but not that key the lookup yields an
empty value and item 0 of it throws (0x54DEF1 -> 0x54E350, docs/re/camera-re.md section 2). The Hector's weapon objects
(tools/make_edf41_objects.py weapon_object: EventAnimationObject clones the plugin makes inside a noexcept call) were
written without it, and the plugin aborted the moment an EDF4.1 Hector first updated (live 2026-11-30, edf41:28).

Checked here: every classed SGO / DSGO the port ships as an object (edf41port/objects/OBJECT) has the key in the form 0x54DDF0 reads --
a list whose items 0 and 1 are 3- or 4-number vectors, or a list of [look-at, eye] pairs of such (the soldiers'
per-distance form, picked by obj+0x220) -- and the generator's eao_camera takes EDF6's own EventAnimationObject value or refuses.
"""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'pylib'), str(ROOT / 'tools')]
import sgo  # noqa: E402

OBJECTS = ROOT / 'edf41port' / 'objects' / 'OBJECT'    # the objects (WEAPON/ holds weapons, not GameObjects)
KEY = 'game_object_camera_setting'


def is_vector(v) -> bool:
    return isinstance(v, list) and len(v) in (3, 4) and all(isinstance(x, (int, float)) for x in v)


def well_formed(cam) -> bool:
    if not isinstance(cam, list) or not cam:
        return False
    if is_vector(cam[0]):
        return len(cam) >= 2 and is_vector(cam[1])
    # item 0 a list (type 3): every item a [look-at, eye] pair, one per camera distance option (the soldiers')
    return all(isinstance(p, list) and len(p) == 2 and is_vector(p[0]) and is_vector(p[1]) for p in cam)


class ObjectCamera(unittest.TestCase):
    def test_every_classed_port_sgo_has_a_camera_setting(self):
        files = sorted(OBJECTS.rglob('*.SGO'))
        self.assertTrue(files, f'no SGOs under {OBJECTS}')
        classed, bad = 0, []
        for path in files:
            members = sgo.load(data=path.read_bytes())
            if not isinstance(members, dict) or not isinstance(members.get('xgs_scene_object_class'), str):
                continue
            classed += 1
            if not well_formed(members.get(KEY)):
                bad.append(f'{path.relative_to(OBJECTS)} ({members["xgs_scene_object_class"]}): {members.get(KEY)!r}')
        self.assertGreater(classed, 100)
        self.assertEqual(bad, [], 'GameObject SGOs without a readable game_object_camera_setting (EDF+0x54DDF0 '
                                  'throws in the constructor):\n' + '\n'.join(bad))

    def test_hector_weapon_objects_have_it(self):
        weapons = sorted(OBJECTS.glob('EDF41_HECTOR*.SGO'))
        self.assertEqual(len(weapons), 7, [p.name for p in weapons])
        for path in weapons:
            members = sgo.load(data=path.read_bytes())
            self.assertIn(members['xgs_scene_object_class'], ('Hector41_Weapon', 'Hector401_Shield'), path.name)
            self.assertTrue(well_formed(members.get(KEY)), f'{path.name}: {members.get(KEY)!r}')

    def test_generator_takes_edf6s_event_animation_object_value(self):
        import make_edf41_objects as m

        class Games:
            def __init__(self, stock):
                self.stock = stock

            def stock_by_class(self):
                return self.stock

        door = [[0.0, 2.0, 0.0], [0.0, 2.0, -3.5]]
        eao = {'OBJECT/A.SGO': {KEY: door}, 'OBJECT/B.SGO': {KEY: door}}
        self.assertEqual(m.eao_camera(Games({'EventAnimationObject': eao})), door)
        with self.assertRaises(ValueError):
            m.eao_camera(Games({}))
        with self.assertRaises(ValueError):
            m.eao_camera(Games({'EventAnimationObject': {'OBJECT/A.SGO': {}}}))
        with self.assertRaises(ValueError):
            m.eao_camera(Games({'EventAnimationObject': {'OBJECT/A.SGO': {KEY: door},
                                                          'OBJECT/B.SGO': {KEY: [[0.0, 1.0, 0.0], door[1]]}}}))


if __name__ == '__main__':
    unittest.main()
