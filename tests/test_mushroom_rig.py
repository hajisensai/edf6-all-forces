"""Read back the shipped mushroom model, native clips and physics from a local EDF6 donor."""
from pathlib import Path
import math
import unittest

import numpy as np

import cas_pose
import dsgo
import gltf
import graft_pure
import hkshape
import mab_legacy
import mdb
import mushroom_enemy
import mushroom_hitbox
import mushroom_model
import ragdoll_fit
import rootcpk
import sgo
import shkt_check


@unittest.skipUnless((Path(rootcpk.DEFAULT_GAME) / 'Root.cpk').is_file(), 'needs the local EDF6 donor')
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

    def test_folded_eyes_follow_the_source_wake_once(self):
        wake = self.clips['ms_wake']
        self.assertEqual(self.cas.unpack('<I', wake.at)[0], 0)
        self.assertEqual(cas_pose.clip_info(self.cas, wake), (96., 2., 49))
        doc, data = gltf._container(str(mushroom_model._source_path()))
        anim, = doc['animations']
        accessor = doc['accessors'][anim['samplers'][0]['output']]
        view = doc['bufferViews'][accessor['bufferView']]
        source = np.frombuffer(data, dtype='<f4', count=accessor['count']*4,
                               offset=view['byteOffset'] + accessor.get('byteOffset', 0)).reshape(-1, 4)
        angles = np.degrees(2.*np.arctan2(source[:, 0], source[:, 3]))
        for side in 'lr':
            def degrees(name, frame=0):
                track = next(t for t in self.clips[name].tracks if t.name == 'ms_eye_' + side)
                x, _, _, w = cas_pose.rotation(self.cas, track.rotation, frame)
                return math.degrees(2.*math.atan2(x, w))
            np.testing.assert_allclose([degrees('ms_wake', i) for i in range(49)],
                                       angles[::2] - angles[0], atol=.005)
            self.assertAlmostEqual(degrees('ms_sleep'), 0.)
            self.assertAlmostEqual(degrees('ms_awake'), 113., places=4)
            for name in ('ms_slam', 'ms_throw'):
                self.assertAlmostEqual(degrees(name), 113., places=4)

    def _feet(self):
        points = graft_pure.skinned_points(self.md)
        feet = []
        for i in range(6):
            index = mdb.bone_named(self.md, f'ms_sole_{i}')
            vertices = np.unique(points[index], axis=0)
            homogeneous = np.column_stack((vertices, np.ones(len(vertices))))
            feet.append((index, homogeneous @ np.array(self.md.bones[index].inv_bind).reshape(4,4)))
        return feet

    def _layered(self, main, tick, overlay, key):
        base = np.array(cas_pose.pose_world(self.cas, self.clips[main], self.md, tick)).reshape(-1,4,4)
        tracks = {t.name:t for t in self.clips[overlay].tracks}
        world = []
        for i,bone in enumerate(self.md.bones):
            local = base[i].copy() if bone.parent < 0 else base[i] @ np.linalg.inv(base[bone.parent])
            track = tracks.get(self.md.name_of(bone.name))
            if track and track.rotation >= 0:
                local[:3,:3] = cas_pose.quat_rows(cas_pose.rotation(self.cas,track.rotation,key))
            if track and track.translation >= 0:
                local[3,:3] = self.cas.translation(track.translation,key)
            world.append(local if bone.parent < 0 else local @ world[bone.parent])
        return np.stack(world)

    def test_sleep_tucks_the_legs_and_wake_hands_them_back_to_walk(self):
        feet = self._feet()
        closed = self._layered('stand',0,'ms_sleep',0)
        def footprint(world):
            return np.vstack([vertices @ world[index] for index, vertices in feet])
        folded = footprint(closed)
        self.assertLess(np.linalg.norm(folded[:,[0,2]], axis=1).max(), 2.)
        self.assertLess(abs(folded[:,1].min()), .005)
        np.testing.assert_allclose(closed, self._layered('stand',0,'ms_wake',0), atol=.0002)
        for frame in range(49):
            world = self._layered('stand',0,'ms_wake',frame)
            low = [(vertices @ world[index])[:,1].min() for index,vertices in feet]
            self.assertGreater(min(low), -.005)
            self.assertGreaterEqual(sum(abs(y)<.005 for y in low), 3)
        for tick in (0,8,16,23):
            end = self._layered('walk_F',tick,'ms_wake',48)
            walking = self._layered('walk_F',tick,'ms_awake',0)
            np.testing.assert_allclose(end, walking, atol=.0001)
            self.assertGreater(np.linalg.norm(footprint(walking)[:,[0,2]],axis=1).max(), 5.)

    def test_planted_greaves_and_swing_clearance(self):
        feet = self._feet()
        for name in ('stand', 'gisan', 'walk_F', 'turn_L'):
            clip = self.clips[name]
            frames = cas_pose.clip_info(self.cas, clip)[2]
            world = np.array([cas_pose.pose_world(self.cas, clip, self.md, i) for i in range(frames)])
            world = world.reshape(frames, -1, 4, 4)
            low = np.array([(world[:, index, :, 1] @ vertices.T).min(axis=1) for index, vertices in feet])
            self.assertGreater(low.min(), -.005, name)
            if name in ('stand', 'gisan'):
                self.assertLess(low.max(), .005, name)
            else:
                self.assertLess(low.min(axis=0).max(), .025, name)
                self.assertTrue((low.max(axis=1) > .5).all(), name)

    def test_lock_point_and_visible_parts_are_inside_physics(self):
        self.assertFalse(shkt_check.problems(self.shkt))
        binding = self.sgo.get('ragdoll').items[1].data
        self.assertFalse(ragdoll_fit.problems(self.md, self.shkt, binding))
        anim = self.sgo.get('animation_model')
        locator, = [loc for group, loc in mab_legacy.mab_locators(anim.items[2].data) if group == 1]
        self.assertEqual(locator.node, 'ms_head')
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
        self.assertTrue(hit('kao', ragdoll_fit.add(head.frame.t, locator.a[:3])))
        self.assertTrue(hit('hara', (0., 7., 0.)))
        self.assertFalse(hit('hara', (3., 7., 0.)))
        links = {link.src: link.dst for link in ragdoll_fit.links(sgo.read(binding)[1], 'ragdoll_from_animation')}
        # The authored right plate is offset to +X relative to the left one.
        for x, suffix in [(-2.7, 'l'), (2.95, 'r')]:
            self.assertTrue(hit('syokaku2_' + suffix, (x, 14.3, 0.)))
            self.assertEqual(links['ms_cap_' + suffix], 'RagDollProxys.syokaku2_' + suffix)


if __name__ == '__main__':
    unittest.main()
