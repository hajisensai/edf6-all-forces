"""The giant mushroom's object file: the Berserker's settings, expressions, animation events and spores."""
from pathlib import Path
import struct
import unittest

import dsgo
import mab_legacy as mab
import mdb
import mushroom_enemy as enemy
import mushroom_model
import mushroom_spore
import obj_model
import rootcpk


class ExpressionTests(unittest.TestCase):
    def test_references_follow_their_nodes_past_unlisted_ones(self):
        """Stock tables hold nodes that nothing contains; an expression's number counts them."""
        reads = dsgo.Blob(struct.pack('<IdIII', 1, 2., 3, 3, 0), 4)
        raw = bytearray(dsgo.write(dsgo.Document(dsgo.Node([1., dsgo.Node([5.]), 7., reads],
                                                           {0: 'a', 1: 'gone', 2: 'level', 3: 'x'}), [])))
        # Node 3, the list's member, becomes an orphan: the list is empty now and the numbers after it stay.
        block = 16 + 16*2
        block += struct.unpack_from('<Q', raw, block)[0]
        struct.pack_into('<II', raw, block+8, 0, 0)
        struct.pack_into('<I', raw, raw.index(reads.data)+16, 4)
        targets = enemy._expression_targets(bytes(raw))
        self.assertEqual(targets, {'/x': ['/level']})
        doc = dsgo.parse(bytes(raw))
        doc.root.items[0] = dsgo.Node([1., 2., 3.])
        self.assertEqual(enemy._expression_targets(enemy._renumber(doc, targets)), targets)

    def test_unknown_token_is_an_error(self):
        with self.assertRaises(ValueError):
            enemy._expression_nodes(dsgo.Blob(struct.pack('<II', 99, 0), 4))


@unittest.skipUnless((Path(rootcpk.DEFAULT_GAME) / 'Root.cpk').is_file(), 'needs the local EDF6 donor')
@unittest.skipUnless(obj_model.model_dir(mushroom_model.SOURCE_DIR), 'needs the model pack')
class MushroomEnemyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.files = enemy.build(rootcpk.DEFAULT_GAME)
        cls.data = cls.files[enemy.FILE]
        cls.root = dsgo.parse(cls.data).root
        cls.donor_data = rootcpk.default().read('OBJECT', 'E602_BERSERKER_MIDDLE.SGO')
        cls.donor = dsgo.parse(cls.donor_data).root
        cls.mab = cls.root.get('animation_model').items[2].data
        cls.stock_mab = cls.donor.get('animation_model').items[2].data

    def test_class_and_mark(self):
        self.assertEqual(self.root.get('xgs_scene_object_class'), 'EDF6_Berserker_Middle')
        self.assertEqual(self.root.get(enemy.MARK), 1.)

    def test_expressions_read_what_the_donors_read(self):
        ours, theirs = enemy._expression_targets(self.data), enemy._expression_targets(self.donor_data)
        self.assertEqual(ours['/gun_battery_settings/bullet/damage'], ['/game_object_level'])
        for path, nodes in ours.items():
            self.assertEqual(nodes, theirs[path], path)

    def test_punches_are_shots_and_every_node_is_the_mushrooms(self):
        bones = set(mushroom_model.skeleton(rootcpk.default()).names)
        for _, locator in mab.mab_locators(self.mab):
            self.assertIn(locator.node, bones, locator.name)
        muzzles = {loc.name: loc for _, loc in mab.mab_locators(self.mab)}
        for name in self.root.get('gun_battery_settings').get('muzzle').get('shape').items:
            self.assertEqual(muzzles[name].node, 'ms_cap_' + name[-1].lower())
        events, stock = mab.mab_event_params(self.mab), mab.mab_event_params(self.stock_mab)
        self.assertEqual(list(events), list(stock))
        attacks = [n.items[0] for n in self.root.get('BerserkerSettings').get('AttackSetting').items[1].items]
        self.assertEqual(tuple(attacks), enemy.ATTACKS)
        shots = {'attack_shoot_both_start': [70.], 'attack_shoot_lr_start': [65., 104.],
                 'attack_shoot_rl_start': [65., 104.]}
        for track, keys in events.items():
            self.assertEqual([k[1] for k in keys], [k[1] for k in stock[track]], track)
            for _, _, values in keys:
                if 'node' in values:
                    self.assertIn(values['node'], bones, track)
            fired = [tick for key, tick, _ in keys if key == '発射']
            if track in shots:
                self.assertEqual(sorted(fired), shots[track], track)
            self.assertFalse(track.startswith('attack_shoot_') and any(k[0] == 'パーツ発射' for k in keys), track)

    def test_spore_effects_are_in_their_archive(self):
        gun = self.root.get('gun_battery_settings')
        self.assertEqual(gun.get('effect_arc'), 'app:/' + mushroom_spore.ARCHIVE)
        fx = gun.get('bullet').get('custom_parameter')
        self.assertEqual(fx.get('efarc'), 'app:/' + mushroom_spore.ARCHIVE)
        members = {f.name.lower(): f.data for f in mdb.rab_read(self.files[mushroom_spore.ARCHIVE]).files}
        used = {fx.get('bullet').get('esb'), fx.get('hit').get('esb'), gun.get('charge').get('effect').get('esb'),
                gun.get('fire').get('effect').get('esb')}
        self.assertEqual(used, {name for name in members if name.endswith('.esb')})
        self.assertIn('smoke.dds', members)


if __name__ == '__main__':
    unittest.main()
