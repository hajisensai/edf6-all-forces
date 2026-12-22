"""Read back the giant mushroom's model, clips and physics, built from the local EDF6 donors."""
from pathlib import Path
import math
import unittest

import numpy as np

import cas_graft
import cas_pose
import dsgo
import graft_pure
import hkshape
import mab_legacy
import mdb
import mushroom_animation
import mushroom_enemy
import mushroom_hitbox
import mushroom_model
import obj_model
import ragdoll_fit
import rootcpk
import sgo
import shkt_check


GIANT = mushroom_model.GIANT


@unittest.skipUnless((Path(rootcpk.DEFAULT_GAME) / 'Root.cpk').is_file(), 'needs the local EDF6 donor')
@unittest.skipUnless(obj_model.model_dir(mushroom_model.SOURCE_DIR), 'needs the model pack')
class MushroomRigTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        root = rootcpk.DEFAULT_GAME
        assets = mushroom_model.build(root)
        cls.rab = mdb.rab_read(assets['OBJECT/' + mushroom_model.ARCHIVE])
        cls.md = mdb.mdb_read(next(f.data for f in cls.rab.files if f.name == mushroom_model.MODEL))
        cls.cas = cas_pose.CasPose(assets['OBJECT/EDF6VC_MUSHROOM.CAS'])
        cls.clips = {c.name: c for c in cls.cas.clips}
        enemy = mushroom_enemy.build(root)
        cls.sgo = dsgo.parse(enemy['OBJECT/AF_MUSHROOM_ENEMY.SGO']).root
        cls.shkt = enemy['OBJECT/' + mushroom_hitbox.FILE]
        cls.stock = cas_pose.CasPose(rootcpk.Game(root).read('OBJECT', 'E602_BERSERKER_MIDDLE.CAS'))

    def test_size(self):
        points = np.vstack([np.array(mdb.read_elem(m, 'position'))[:, :3] for m in self.md.objects[0].meshes])
        low, high = points.min(axis=0), points.max(axis=0)
        self.assertAlmostEqual(high[1], 23.55, delta=.02)
        self.assertAlmostEqual(low[1], 0., delta=.01)
        for corner, at in zip(self.sgo.get('animation_model').items[3].items[1:3], (low, high)):
            sign = 1. if at is high else -1.
            self.assertTrue((sign*(np.array(corner.items) - at) > 0.).all())

    def test_every_berserker_clip_and_state_plays_on_mushroom_bones(self):
        self.assertEqual(list(self.clips), [c.name for c in self.stock.clips])
        ours, theirs = (cas_graft.state_clips(c.data) for c in (self.cas, self.stock))
        changed = {(group, state) for group in theirs for state in theirs[group]
                   if ours[group][state] != theirs[group][state]}
        self.assertEqual({group: set(states) for group, states in ours.items()},
                         {group: set(states) for group, states in theirs.items()})
        self.assertEqual({state for _, state in changed}, {*mushroom_enemy.ATTACKS, 'climb_up'})
        self.assertEqual(ours['main']['climb_up'], ['wall_walkA_f'])
        bones = set(self.md.names)
        for clip, stock in zip(self.cas.clips, self.stock.clips):
            with self.subTest(clip=clip.name):
                self.assertEqual(cas_pose.clip_info(self.cas, clip)[0], cas_pose.clip_info(self.stock, stock)[0])
                names = [t.name for t in clip.tracks]
                self.assertEqual(len(names), len(set(names)))
                self.assertLessEqual(set(names), bones)

    def test_climbing_legs_stand_on_the_wall(self):
        soles = [mdb.bone_named(self.md, f'ms_sole_{i}') for i in range(6)]
        for name in ('wall_stand', 'wall_walkA_f'):
            clip = self.clips[name]
            depth = []
            for i in range(cas_pose.clip_info(self.cas, clip)[2]):
                world = np.array(cas_pose.pose_world(self.cas, clip, self.md, i)).reshape(-1, 4, 4)
                depth.append(world[soles, 3, 2])
                stem = world[mdb.bone_named(self.md, 'kosi')]
                np.testing.assert_allclose(stem[1, :3], (0., 1., 0.), atol=.001)    # upright beside the wall
            self.assertLess(np.ptp(np.max(depth, axis=1)), .25*GIANT, name)

    def test_arms_are_half_open_and_strike_on_the_release_keys(self):
        def cap(name, side, f):
            clip = self.clips[name]
            count = cas_pose.clip_info(self.cas, clip)[2]
            track = next(t for t in clip.tracks if t.name == 'ms_cap_'+side)
            return np.array(self.cas.translation(track.translation, round(f*(count-1))))
        rest = (.756 + mushroom_animation.OPENING*.058)*GIANT
        for name in ('stand', 'wall_stand', 'attack_shoot_lr_start', 'attack_shoot_both_start'):
            for side, sign in ('l', -1), ('r', 1):
                self.assertAlmostEqual(cap(name, side, 0.)[0], sign*rest, delta=.003)
        lead = [cap('attack_shoot_lr_start', side, 65./136.) for side in 'lr']
        self.assertGreater(lead[0][2], 1.5*GIANT)      # the left cap is out in front as its spores leave
        self.assertLess(lead[1][2], .2*GIANT)          # the right one has not struck yet

    def test_all_five_debris_use_instanced_draw_passes_and_mushroom_textures(self):
        dx = rootcpk.Game(rootcpk.DEFAULT_GAME, 'DX11.cpk')
        required = {'Deferred_Instancing', 'Forward_Instancing', 'ZPass_Instancing',
                    'XGL_FXGEN_INSTANCING_INFO_ARRAY'}
        members = {f.name.lower(): f for f in self.rab.files}
        for i in range(1, 6):
            filename = f'ant_debris{i:02d}.mdb'
            with self.subTest(filename=filename):
                fragment = mdb.mdb_read(members[filename].data)
                mesh, = fragment.objects[0].meshes
                material = fragment.materials[mesh.material]
                techniques = sgo.read(dx.read('SHADER/DX11', material.shader + '.SGO'))[1]
                self.assertFalse(required.difference(techniques), material.shader)
                slots = {slot.kind: fragment.textures[slot.texture].filename for slot in material.textures}
                self.assertEqual(set(slots), {'albedo', 'normal', 'param_r_m_occ_hr'})
                self.assertEqual(slots['albedo'], fragment.name_of(material.name).lower() + '.dds')
                for texture in slots.values():
                    self.assertIn(texture, members)
                    self.assertIn(texture[:-4] + '.lod.dds', members)

    def test_eyes_uncurl_as_it_emerges(self):
        def degrees(name, frame):
            clip = self.clips[name]
            track = next(t for t in clip.tracks if t.name == 'ms_eye_l')
            x, _, _, w = cas_pose.rotation(self.cas, track.rotation, frame)
            return math.degrees(2.*math.atan2(x, w))
        last = cas_pose.clip_info(self.cas, self.clips['ground_out'])[2] - 1
        self.assertAlmostEqual(degrees('ground_out', 0), 0., delta=.01)
        self.assertAlmostEqual(degrees('ground_out', last), 113., delta=.01)
        self.assertAlmostEqual(degrees('stand', 0), 113., delta=.01)

    def _feet(self):
        points = graft_pure.skinned_points(self.md)
        feet = []
        for i in range(6):
            index = mdb.bone_named(self.md, f'ms_sole_{i}')
            vertices = np.unique(points[index], axis=0)
            homogeneous = np.column_stack((vertices, np.ones(len(vertices))))
            feet.append((index, homogeneous @ np.array(self.md.bones[index].inv_bind).reshape(4,4)))
        return feet

    def test_planted_greaves_and_swing_clearance(self):
        feet = self._feet()
        for name in ('stand', 'walkA_f', 'walk_b', 'turn_l'):
            clip = self.clips[name]
            frames = cas_pose.clip_info(self.cas, clip)[2]
            world = np.array([cas_pose.pose_world(self.cas, clip, self.md, i) for i in range(frames)])
            world = world.reshape(frames, -1, 4, 4)
            low = np.array([(world[:, index, :, 1] @ vertices.T).min(axis=1) for index, vertices in feet])
            self.assertGreater(low.min(), -.03, name)
            if name == 'stand':
                self.assertLess(low.max(), .01, name)
            else:
                self.assertLess(low.min(axis=0).max(), .06, name)
                self.assertTrue((low.max(axis=1) > .5*GIANT).all(), name)

    def test_lock_point_and_visible_parts_are_inside_physics(self):
        self.assertFalse(shkt_check.problems(self.shkt))
        binding = self.sgo.get('ragdoll').items[1].data
        self.assertFalse(ragdoll_fit.problems(self.md, self.shkt, binding))
        locators = [loc for group, loc in mab_legacy.mab_locators(self.sgo.get('animation_model').items[2].data)
                    if group == 1]
        self.assertTrue(locators and all(loc.node == 'ms_head' for loc in locators))
        skeleton = ragdoll_fit.Shkt(self.shkt)
        def hit(proxy, world):
            body = skeleton.bodies[skeleton.index['RagDollProxys.' + proxy]]
            local = ragdoll_fit.rot(ragdoll_fit.conj(body.frame.q), ragdoll_fit.sub(world, body.frame.t))
            for rotation, offset, _, child in hkshape.instances(body.src.shape):
                point = ragdoll_fit.rot(ragdoll_fit.conj(rotation), ragdoll_fit.sub(local, offset))
                radius, _, planes = hkshape.convex_hull(child)
                if all(np.dot(normal[:3], point) + normal[3] <= radius for normal in planes):
                    return True
            return False
        head = skeleton.bodies[skeleton.index['RagDollProxys.kao']]
        self.assertTrue(hit('kao', ragdoll_fit.add(head.frame.t, locators[0].a[:3])))
        self.assertTrue(hit('hara', (0., 7.*GIANT, 0.)))
        self.assertFalse(hit('hara', (3.*GIANT, 7.*GIANT, 0.)))
        links = {link.src: link.dst for link in ragdoll_fit.links(sgo.read(binding)[1], 'ragdoll_from_animation')}
        # The authored right plate is offset to +X relative to the left one.
        for x, suffix in [(-2.7, 'l'), (2.95, 'r')]:
            self.assertTrue(hit('syokaku2_' + suffix, (x*GIANT, 14.3*GIANT, 0.)))
            self.assertEqual(links['ms_cap_' + suffix], 'RagDollProxys.syokaku2_' + suffix)


if __name__ == '__main__':
    unittest.main()
