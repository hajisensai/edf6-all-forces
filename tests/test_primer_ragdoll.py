"""Primer single-bone ragdolls, installed overlay guards, and native joint closure."""
from __future__ import annotations

import copy
import math
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'pylib'), str(ROOT / 'tools')]

import aircraft_collision as collision  # noqa: E402
import hkfile  # noqa: E402
import rootcpk  # noqa: E402
import sgo  # noqa: E402
import stage_steel_primer as stage  # noqa: E402
import primer_joint_review as review  # noqa: E402
import primer_momentum as momentum  # noqa: E402
import vcobjects as vc  # noqa: E402

MAIN = 'RagDollProxys.body'
FWD, REV = 'ragdoll_from_animation', 'animation_from_ragdoll'


def mapping():
    def row(proxy, sign):
        pair = ['body', proxy]
        return [pair if sign > 0 else pair[::-1], [0., sign * 1e-6, 0.],
                [0., 0., 0., 1.] if proxy == MAIN else [0., 1., 0., 0.], [1., 1., 1.]]

    return {FWD: [row(name, 1) for name in vc.V506_PROXY_LAYOUT],
            REV: [row(name, -1) for name in reversed(vc.V506_PROXY_LAYOUT)],
            'unrelated': b'kept'}


class Portable(unittest.TestCase):
    def setUp(self):
        self.legacy = sgo.write(258, mapping())
        self.fixed = vc.primer_ragdoll(self.legacy, 'body', vc.V506_PROXY_LAYOUT)

    def test_only_two_explicit_prediction_distances(self):
        for invalid in (True, False, None, '1', -.5, 0., .75, 1.01, math.inf, math.nan):
            with self.subTest(distance=invalid), self.assertRaisesRegex(ValueError, 'prediction distance'):
                stage.stage_lookahead(Path('missing'), distance=invalid)
            with self.assertRaisesRegex(ValueError, 'prediction distance'):
                collision.primer_lookahead_shape(b'', distance=invalid)

    def test_joint_review_rejects_mask_drift_mixed_generation_and_missing_evidence(self):
        old = ','.join(f'{0x10006 | (i+1)<<5:X}' for i in range(8))
        fixed = ','.join(f'{0x10006 | (i+1)<<5 | p<<10:X}' for i, p in enumerate(review.PARENTS))
        tag = 'owner=12 mark=7012 first_body=1000001'
        lines = [
            f'[] PERF PRIMERJOINT {tag} group=2 status=applied before={old}',
            f'[] PERF PRIMERDEATH {tag} kind=centipede parts=8 bodies=1000001,2,3,4,5,6,7,8',
            f'[] PERF PRIMERMOTION {tag} age=0 live=FF quality=13 events=0 limit_steps=0',
            f'[] PERF PRIMERFILTER {tag} age=0 live=FF filters={fixed} peer=0 peer_part=-2 peer_flags=0',
            f'[] PERF PRIMERMOTION {tag} age=900 live=FF quality=13 events=4 limit_steps=1 peer=2000009',
            f'[] PERF PRIMERFILTER {tag} age=900 live=FF filters={fixed} peer=2000009 peer_part=-1 peer_flags=2000E',
            '[] PERF160 period=8',
        ]
        summary = review.analyze(lines, {8}, True, strict=True)
        self.assertEqual(summary['first_limits'], {'keyframed': 1})
        self.assertEqual(summary['counts']['verified_before'], 1)
        self.assertEqual(summary['counts']['late_readbacks'], 1)
        for index, after in ((0, lines[0].replace('applied', 'rejected')), (0, lines[0].replace(old, fixed)),
                             (3, lines[3].replace('1000001', '2000001')), (5, lines[5].replace(fixed, old)),
                             (5, lines[5].replace('peer_part=-1', 'peer_part=1')), (5, ''), (6, '')):
            with self.subTest(index=index, after=after), self.assertRaises(ValueError):
                review.analyze([*lines[:index], after, *lines[index+1:]], {8}, True, strict=True)

    def test_post_step_hull_coordinates_require_the_actual_root_and_geometry(self):
        row = dict(body='3003656', peer='1004F65', peer_root='1004F65', peer_owner='ABCDEF', vt='17C6900',
                   age='24', shape='11', key_bits='2', estimated_keys='2', parts='77', filter='AE0427',
                   lo='-1,-8,-3', hi='6,2,7', axes='0,0,-1/0,1,0/1,0,0', xyz='10,20,30',
                   self_axes='1,0,0/0,1,0/0,0,1', self_xyz='14,19,28', relative='2,-1,4',
                   velocity='0,0,3', peer_key='7FFFFFFF', event10='14,19,28')
        model = dict(parts=77, bits=2, origin=(0, 5, 0), bounds=((-1,-8,-3), (6,2,7)),
                     boxes=[None, ((0,-3,0), (6,1,5))])
        sample = review.peer_sample(row, model)
        self.assertEqual(sample['hull_leaf'], 1)
        self.assertEqual(sample['event_model'], [2., 4., 4.])
        self.assertEqual(sample['event_to_end_box_m'], 0.)
        for field, other in [('peer_root','2004F65'), ('vt','17DB238'), ('parts','1'), ('hi','6,2,8')]:
            self.assertNotIn('hull_leaf', review.peer_sample({**row, field: other}, model))
        for field, other in [('peer_key','40000000'), ('relative','1,-1,4')]:
            with self.assertRaises(ValueError):
                review.peer_sample({**row, field: other}, model)

    def test_contact_review_uses_measured_surfaces(self):
        first = dict(surface=[3840, 2160, 8], swap_surface=[3840, 2160, 1])
        small = dict(surface=[1920, 1080, 8], swap_surface=[1920, 1080, 1])
        self.assertNotEqual(review.surfaces({}, first), review.surfaces({}, small))
        with self.assertRaisesRegex(ValueError, 'differs'):
            review.surfaces(dict(expected_surface=first['surface']), small)
        with self.assertRaisesRegex(ValueError, 'inconsistent'):
            review.surfaces({}, dict(surface=first['surface'], swap_surface=small['swap_surface']))

    def test_precontact_history_requires_same_step_and_complete_ids(self):
        from primer_approach import groups, measure
        from primer_approach import enabled, excess
        base = dict(owner='BEEF', first_body='3000042', peer='100007F', age='3', ago='1', step='77',
                    quality='13', material='2', known='1', phase='0', checked='1', called='1', passes='2',
                    partial='0', exhausted='0', contact='100007F', prior='1', axes='1,0,0/0,1,0/0,0,1',
                    v='1,0,0', w='0,0,0', previous='0,0,0,1,1,1')
        one = dict(base, id='3000042', side='self', filter='18026', layers='80', motion='1', flags='600CA',
                   xyz='0,0,0', box='0,0,0,2,2,2')
        two = dict(base, id='100007F', side='peer', filter='28027', layers='40', motion='2', flags='2000E',
                   xyz='1,1,1', box='1,1,1,4,4,4', called='0', checked='0', passes='0', contact='0')
        hit = dict(base, part='0', vt='17C6900', body='3000042')
        lead, peers = groups([('APPROACH', one), ('APPROACH', two), ('PEER', hit)])
        key, = lead
        result = measure(key, lead[key], peers[key], details=True)
        self.assertEqual(result['missing'], [2])
        self.assertEqual(result['paired'], 1)
        self.assertEqual(result['contacts'], [1])
        self.assertEqual(result['prior_intersected'], [1])
        self.assertIsNone(result['preceding_overlap'])
        self.assertEqual(excess([0., -3., 0., 1., 1., 2.], [0., 0., 0., 1., 1., 1.]), 3.)
        self.assertEqual(result['steps'][0]['aabb_margin_m'], 1.)
        self.assertEqual(result['steps'][0]['layer_enabled'], (True, True))
        self.assertFalse(enabled(one, dict(two, layers='0')))
        self.assertIsNone(enabled(one, dict(two, known='0')))
        self.assertFalse(enabled(one, dict(two, filter='18447')))
        for change in (dict(step='78'), dict(id='200007F'), dict(ago='0'), dict(side='self')):
            with self.assertRaises(ValueError):
                groups([('APPROACH', one), ('APPROACH', dict(two, **change))])

    def test_convex_approach_depth_separates_outer_radius_from_solid(self):
        try:
            import numpy as np
            import scipy.spatial  # noqa: F401
        except ImportError:
            self.skipTest('geometry replay requires NumPy and SciPy')
        import itertools
        from primer_approach import depth
        square = np.array(list(itertools.product([0., 1.], repeat=3)))
        self.assertAlmostEqual(depth(square, square+(.8, 0., 0.), .02), .22)
        self.assertEqual(depth(square, square+(1.3, 0., 0.), .02), 0.)
        self.assertAlmostEqual(depth(square, square+(1.03, 1.04, 0.), .06), .01)
        self.assertAlmostEqual(depth(square[:2], square[:2]+(.1, 0., 0.), .2), .1)

    def test_mass_weighted_joint_momentum_and_contact_velocity(self):
        def record(i):
            return dict(id=f'{i:X}', root=f'{i:X}', motion=str(i), dt='0.016666667', flags='600CA',
                        q='0,0,0,1', com=f'{i},0,0', inverse='3F80,3F80,3F80,3F00', v='0,2,0',
                        w='0,0,3', step_v='0,1,0', step_w='0,0,2', step_order='xyz')
        states = [momentum.Motion.read(record(i)) for i in range(1, 9)]
        old = record(1)
        del old['step_order']
        old['step_v'] = '0,0,1'
        self.assertEqual(momentum.Motion.read(old), states[0])
        incoming = dict(record(1), cast_phase='0', cast_v='3,0,0', cast_w='0,0,4')
        measurement = momentum.cast_energy(momentum.Motion.read(incoming), states[0])
        self.assertEqual(measurement['before_sweep_j'], 17.)
        self.assertEqual(measurement['graph_end_j'], 8.5)
        self.assertEqual(measurement['sweep_to_graph_end_j'], -8.5)
        self.assertEqual(measurement['previous_end_to_sweep_j'], 8.5)
        self.assertIsNone(momentum.cast_energy(states[0]))
        self.assertNotIn('previous_end_to_sweep_j', momentum.cast_energy(momentum.Motion.read(incoming), states[1]))
        with self.assertRaisesRegex(ValueError, 'incoming'):
            momentum.Motion.read(dict(record(1), cast_phase='0'))
        with self.assertRaisesRegex(ValueError, 'layout'):
            momentum.Motion.read({**record(1), 'step_order':'yxz'})
        measured = momentum.totals(states)
        self.assertEqual(measured['mass'], 16.)
        self.assertEqual(measured['momentum'], [0., 32., 0.])
        self.assertEqual(measured['angular_momentum_about_com'], [0., 0., 24.])
        self.assertEqual(measured['kinetic_energy'], 68.)
        self.assertEqual(measured['center_energy'], 32.)
        self.assertEqual(measured['relative_linear_energy'], 0.)
        self.assertEqual(measured['spin_energy'], 36.)
        contact = dict(body='1', peer='2', event10='2,0,0', event20='0,1,0', flags='2000E')
        speeds = momentum.point_measurements(contact, states[0], states[1])
        self.assertEqual(speeds['point_speed_normal'], 3.)
        self.assertEqual(speeds['point_speed_tangent'], 0.)
        self.assertEqual(speeds['end_angle_from_tangent_deg'], -90.)
        side = momentum.point_measurements(dict(contact, event20='1,0,0'), states[0], states[1])
        self.assertEqual(side['point_speed_tangent'], 3.)
        self.assertEqual(side['end_angle_from_tangent_deg'], 0.)
        self.assertEqual(speeds['step_com_speed_normal'], -1.)
        self.assertIsNone(momentum.point_measurements(contact, states[0], None))
        self.assertEqual(momentum.point_measurements({**contact, 'flags':'1'}, states[0], None)['point_speed_normal'], 5.)
        with self.assertRaises(ValueError):
            momentum.point_measurements(contact, states[0], states[2])
        for invalid in (states[:-1], [*states[:-1], states[0]],
                        [*states[:-1], momentum.Motion.read({**record(8), 'flags':'600CE'})]):
            with self.assertRaises(ValueError):
                momentum.totals(invalid)

    def test_primary_offsets_unchanged_and_all_parts_invert(self):
        self.assertEqual(vc.primer_ragdoll(self.fixed, 'body', vc.V506_PROXY_LAYOUT), self.fixed)
        _, src = sgo.read(self.legacy)
        _, obj = sgo.read(self.fixed)
        self.assertEqual(src['unrelated'], obj['unrelated'])
        self.assertEqual(src[FWD][0], obj[FWD][0])
        self.assertEqual(src[REV][-1], obj[REV][-1])
        for group in FWD, REV:
            self.assertEqual([e[0] for e in src[group]], [e[0] for e in obj[group]])
            self.assertEqual([e[3] for e in src[group]], [e[3] for e in obj[group]])
        a = {e[0][1]: e for e in obj[FWD]}
        b = {e[0][0]: e for e in obj[REV]}
        self.assertEqual(a.keys(), b.keys())
        self.assertEqual(len(a), 8)
        for key, offset in vc.V506_PROXY_LAYOUT.items():
            for group in a, b:
                self.assertEqual(sgo.plain(group[key][2]), [0., 0., 0., 1.])
            x = [v.value for v in a[key][1]]
            self.assertEqual(x, [-v.value for v in b[key][1]])
            self.assertLess(math.dist(x, [c + v.value for c, v in zip(offset, a[MAIN][1])]), 1e-6)

    def test_incompatible_rigs_are_refused(self):
        for change in ('missing', 'duplicate', 'bone', 'scale', 'drive', 'inverse', 'rotated'):
            obj = mapping()
            if change == 'missing':
                obj[FWD].pop()
            elif change == 'duplicate':
                obj[FWD][1] = obj[FWD][2]
            elif change == 'bone':
                obj[FWD][1][0][0] = 'not_the_body'
            elif change == 'scale':
                obj[REV][0][3][0] = .5
            elif change == 'drive':
                obj[REV].reverse()
            elif change == 'inverse':
                obj[REV][-1][1][1] = 4.
            elif change == 'rotated':
                obj[FWD][0][2] = [0., 1., 0., 0.]
            with self.subTest(change=change), self.assertRaises(ValueError):
                vc.primer_ragdoll(sgo.write(258, obj), 'body', vc.V506_PROXY_LAYOUT)

    def test_match_requires_generation_owner_mark_part_and_death(self):
        death = '[] PERF PRIMERDEATH owner=01234567 mark=7012 kind=centipede parts=8 bodies=300023F,2,3,4,5,6,7,8'
        cast = ('[] PERF FULLCAST begin=9200 first_body=300023F valid=1 owner_vt=17DB238 quality=13 '
                'speed=88.32 angular=51.68 peak_ms=72.0586')
        owner = ('[] PERF CASTOWNER begin=9200 first_body=300023F owner=01234567 mark=7012 '
                 'dead=1 part=0 source_quality=7')
        box = '[] PERF CASTBOUNDS begin=9200 first_body=300023F in=3,4,5 out=4,5,6'
        lines = [death, '[] PERF160 period=8', cast, owner, box]
        got = stage.cast_evidence(lines, {8})
        self.assertEqual(got['matched_by_kind'], {'centipede': 1})
        bounded = stage.cast_evidence([*lines, '[] PERF PHYSTASK total=17', '[] PERF PHYSTASK total=17'], {8})
        self.assertEqual((bounded['slow_jobs'], bounded['unretained_slow_jobs']), (17, 15))
        with self.assertRaisesRegex(ValueError, 'inconsistent slow-job totals'):
            stage.cast_evidence([*lines, '[] PERF PHYSTASK total=1', '[] PERF PHYSTASK total=2'], {8})
        self.assertEqual(got['longest_match']['aabb_after'], '4,5,6')
        self.assertEqual(got['longest_match']['peak_ms'], 72.0586)
        self.assertEqual(stage.cast_evidence(lines, {9})['retained_full_casts'], 0)
        for before, after in [('dead=1', 'dead=0'), ('part=0', 'part=2'), ('mark=7012', 'mark=7013'),
                              ('owner=01234567', 'owner=99999999'), ('300023F', '400023F')]:
            with self.subTest(before=before):
                changed = [death, lines[1], cast.replace(before, after), owner.replace(before, after)]
                self.assertIsNone(stage.cast_evidence(changed, {8})['longest_match'])
        self.assertIsNone(stage.cast_evidence([death, *lines], {8})['longest_match'])
        self.assertIsNone(stage.cast_evidence(lines[:3], {8})['longest_match'])
        with self.assertRaisesRegex(ValueError, 'duplicate FULLCAST'):
            stage.cast_evidence([*lines, cast], {8})

    def test_motion_precedes_the_marker_but_slow_jobs_follow_it(self):
        death = '[] PERF PRIMERDEATH owner=01234567 mark=7012 kind=centipede parts=8 bodies=300023F,2,3,4,5,6,7,8'
        motion = ('[] PERF PRIMERMOTION owner=01234567 mark=7012 first_body=300023F age=53 events=2 '
                  'quality=13 xyz=0,1,2 speed=157.59 angular=46.09 span=9.018')
        mark = '[] PERF160 period=8 hz=10000000'
        jobs = [f'[] PERF PHYSTASK begin=100 end={24100 + i} total=25' for i in range(16)]
        lines = [death, '[] PERF160 period=7', motion, mark, *jobs, motion, '[] PERF160 period=9']
        got = stage.motion_evidence(lines, {8})
        self.assertEqual((got['tracked'], got['samples'], got['observed_deaths']), (1, 1, 0))
        self.assertEqual(got['by_kind']['centipede']['sampled_max_angular'], 46.09)
        self.assertEqual(got['by_kind']['centipede']['at_0'], 0)
        self.assertEqual(got['first_spins'][0]['age'], 53)
        self.assertEqual(got['unretained_slow_jobs'], [dict(period=8, unretained=9, upper_ms=2.4)])
        with self.assertRaisesRegex(ValueError, 'incomplete or inconsistent'):
            stage.motion_evidence([death, motion, mark, *jobs[:-1]], {8})
        with self.assertRaisesRegex(ValueError, 'duplicate motion'):
            stage.motion_evidence([death, motion, motion, mark], {8})
        for before, after in [('01234567', '98765432'), ('7012', '7031'), ('300023F', '400023F')]:
            got = stage.motion_evidence([death, motion.replace(before, after), mark], {8})
            self.assertEqual((got['tracked'], got['unmatched_samples'], got['deaths_without_samples']), (0, 1, 1))
        self.assertEqual(stage.motion_evidence([motion, death, mark], {8})['unmatched_samples'], 1)
        self.assertEqual(stage.motion_evidence([death, death, motion, mark], {8})['tracked'], 0)
        self.assertNotIn('joint_events', stage.motion_evidence([death, motion, mark], {8}))

        extra = (' limit_steps=1 exhausted_at=5 fraction=0.06250 hub_gap=0.0000 tail_gap=0.0000 '
                 'blade_gap=0.0000 wheel_gap=0.0000 slide=0.0800')
        limit = motion.replace('age=53 events=2', 'age=25 events=4') + extra
        gap = limit.replace('age=25 events=4', 'age=26 events=8').replace('hub_gap=0.0000', 'hub_gap=0.3602')
        startup = '[] HOOK perf physics outliers motions=1 iterations=1'
        got = stage.motion_evidence([startup, death, limit, gap, motion + extra, mark], {8})
        self.assertTrue(got['iteration_probe'])
        self.assertEqual(got['joint_events'][0]['first_age'], dict(speed=None, spin=53, limit=25, gap=26))
        self.assertEqual(got['joint_events'][0]['fraction'], .0625)
        self.assertEqual(got['by_kind']['centipede']['sampled_max_hub_gap'], .3602)
        self.assertEqual(got['by_kind']['centipede']['sampled_max_wheel_gap'], 0.)
        child = gap.replace('events=8', 'events=24') + ' mask=05 consecutive=2'
        repeated = motion.replace('events=2', 'events=98') + extra + ' mask=01 consecutive=3'
        got = stage.motion_evidence([startup, death, limit + ' mask=01 consecutive=1', child, repeated, mark], {8})
        observed = got['joint_events'][0]
        self.assertEqual(observed['first_age']['child_limit'], 26)
        self.assertEqual(observed['first_masks']['child_limit'], '05')
        self.assertEqual(observed['first_age']['stretched'], 53)
        self.assertEqual(observed['first_age']['repeated_limit'], 53)
        self.assertEqual(observed['sampled_max_consecutive'], 3)

    def test_overlay_only_changes_the_embedded_mapping(self):
        jet = vc.JETS['edf6tr_centipede_mission']
        obj = {'xgs_scene_object_class': 'Vehicle506_Helicopter', 'mission_setup': [[], [jet.mark]],
               'animation_model': [list(jet.model), 'vehicle.cas', b'model'], 'weapons': ['sting'],
               'heli_rigid_body': [1., 2., 3.], 'ragdoll': [collision.STOCK, self.fixed]}
        expected = sgo.write(258, obj)
        obj['animation_model'][0].append([['centipede_lod1.mdb', 30.]])
        obj['ragdoll'][1] = self.legacy

        def patch(data):
            return stage._build(data, expected, self.legacy, jet)

        result = patch(sgo.write(258, obj))
        self.assertEqual(patch(result), result)
        self.assertEqual(sgo.read(result)[1]['animation_model'], sgo.read(sgo.write(258, obj))[1]['animation_model'])
        for key, invalid in [('xgs_scene_object_class', 'Vehicle'), ('mission_setup', [[], [7013.]]),
                             ('animation_model', [['other.mrab', 'centipede.mdb'], 'vehicle.cas', b'model']),
                             ('weapons', []), ('heli_rigid_body', [1., 2., 4.]),
                             ('ragdoll', ['other.shkt', self.legacy]), ('ragdoll', [collision.STOCK, b'changed'])]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                patch(sgo.write(258, {**obj, key: invalid}))
        bad_lod = copy.deepcopy(obj)
        bad_lod['animation_model'][0][2][0][1] = -1.
        with self.assertRaises(ValueError):
            patch(sgo.write(258, bad_lod))


@unittest.skipUnless((Path(rootcpk.DEFAULT_GAME) / 'Root.cpk').is_file(), 'requires EDF6 Root.cpk')
class Native(unittest.TestCase):
    def test_proxy_group_contract_matches_original_joint_tree(self):
        import jet_models
        import primer_filter_native as checks

        game = rootcpk.default()
        system, = hkfile.Physics.read(game.read('OBJECT', collision.STOCK)).systems
        _, stock = sgo.read(game.read('OBJECT', 'V506_HELI.SGO'))
        archive, name = stock['animation_model'][0][:2]
        files = jet_models.rab_read(game.read('OBJECT', archive.rsplit('/', 1)[1])).files
        model = jet_models.mdb_read(next(f.data for f in files if f.name.lower() == name.lower()))
        self.assertEqual(checks.ancestors(model, stock['ragdoll'][1], system.bodies),
                         {(j.body_a, j.body_b) for j in system.joints})
        dll = Path(game.root) / 'EDF.dll'
        if sys.platform == 'win32' and dll.is_file():
            checks.group_filter(self, dll, system)

    def test_only_joint_neighbors_overlap_at_the_bind_pose(self):
        import primer_filter_native as checks
        try:
            import scipy.spatial  # noqa: F401
        except ImportError:
            self.skipTest('requires scipy.spatial for the independent hull check')
        system, = hkfile.Physics.read(rootcpk.default().read('OBJECT', collision.STOCK)).systems
        overlaps = checks.overlap_depths(system.bodies)
        self.assertEqual(set(overlaps), {(j.body_b, j.body_a) for j in system.joints})
        self.assertEqual(sum(map(len, overlaps.values())), 7)
        self.assertAlmostEqual(overlaps[0, 2][0], .128512, places=5)
        self.assertAlmostEqual(overlaps[0, 7][0], .01237, places=5)

    def test_lookahead_changes_one_float_only_and_preserves_native_casts(self):
        game = rootcpk.default()
        source = game.read('OBJECT', collision.STOCK)
        _, obj = sgo.read(vc.jet_sgo(game, stage.FILES['OBJECT/EDF6VC_CENTIPEDE.SGO']))
        frame = collision._primer_frame_shape(source, obj['ragdoll'][1])
        for distance in (.5, 1.):
            candidate = collision.primer_lookahead_shape(frame, distance=distance)
            for invalid in (source, candidate):
                with self.assertRaises(ValueError):
                    collision.primer_lookahead_shape(invalid, distance=distance)
            check = hkfile.Physics.read(candidate)
            bodies = check.systems[0].bodies
            self.assertEqual([b.value['collisionLookAheadDistance'].f32() for b in bodies], [distance] + [0.] * 7)
            bodies[0].value['collisionLookAheadDistance'].set_f32(0.)
            self.assertEqual(check.write(), frame)
            dll = Path(game.root) / 'EDF.dll'
            if sys.platform == 'win32' and dll.is_file():
                import primer_lookahead_native
                primer_lookahead_native.verify(self, dll, frame, candidate, distance)

    def test_private_frame_changes_only_body_y_origins(self):
        from hktag import Tag
        import hkshape
        import ragdoll_fit as fit

        game = rootcpk.default()
        source = game.read('OBJECT', collision.STOCK)
        _, moth = sgo.read(vc.jet_sgo(game, stage.FILES['OBJECT/EDF6VC_HAWKMOTH.SGO']))
        result = collision._primer_frame_shape(source, moth['ragdoll'][1])
        tag = Tag(source)
        scene = tag.root_variant('hknpPhysicsSceneData')
        _, systems, _ = tag.item(tag.u32(scene + tag.offset('hknpPhysicsSceneData', 'systemDatas')))
        _, root, _ = tag.item(tag.u32(systems))
        _, first, count = tag.item(tag.u32(root + tag.offset('hknpPhysicsSystemData', 'bodyCinfos')))
        self.assertEqual(count, 8)
        field = 'hknpPhysicsSystemData::bodyCinfoWithAttachment'
        offsets = [first + i * tag.size(field) + tag.offset(field, 'position') + 4 for i in range(count)]
        restored = bytearray(result)
        for off in offsets:
            self.assertNotEqual(result[off:off+4], source[off:off+4])
            restored[off:off+4] = source[off:off+4]
        self.assertEqual(bytes(restored), source)

        a, b = fit.Shkt(source), fit.Shkt(result)
        self.assertEqual(len(b.joints), 7)
        self.assertEqual(sum(len(hkshape.instances(e.src.shape)) for e in b.bodies), 58)
        for old, new in zip(a.bodies, b.bodies):
            for key in ('mass', 'material_id', 'filter_info', 'motion_type', 'motion_properties_id'):
                self.assertEqual(getattr(old.src, key), getattr(new.src, key))
            self.assertEqual(hkshape.compound_bounds(old.src.shape)[0], hkshape.compound_bounds(new.src.shape)[0])
        for j in b.joints:
            self.assertLess(math.dist(*b.joint_world(j)), 1e-5)
        # Verify the animated-to-dynamic handoff in a level ground pose
        # and a banked airborne pose, without simulating collision dynamics.
        ground = fit.Frame((36., .8, -458.), (0., 0., 0., 1.))
        air = fit.Frame((-55., 55., -527.), (math.sin(.45), 0., 0., math.cos(.45)))
        for key in stage.FILES.values():
            _, model = sgo.read(vc.jet_sgo(game, key))
            self.assertEqual(collision._primer_frame_shape(source, model['ragdoll'][1]), result)
            _, mapping = sgo.read(model['ragdoll'][1])
            for where in (ground, air):
                for link in fit.links(mapping, FWD):
                    dynamic = where * b.bodies[b.index[link.dst]].frame
                    animated = where * link.off
                    self.assertLess(math.dist(dynamic.t, animated.t), 1e-5)
                    self.assertLess(fit.rows_off(fit.axes(dynamic.q), fit.axes(animated.q)), 1e-5)
                for link in fit.links(mapping, REV):
                    visual = (where * b.bodies[b.index[link.src]].frame) * link.off
                    self.assertLess(math.dist(visual.t, where.t), 1e-5)
        self.assertEqual(game.read('OBJECT', collision.STOCK), source)
        _, stock = sgo.read(game.read('OBJECT', 'V506_HELI.SGO'))
        with self.assertRaises(ValueError):
            collision._primer_frame_shape(source, stock['ragdoll'][1])

    def test_private_frame_matches_installed_models_at_every_lod(self):
        import jet_models
        import primer_filter_native as checks
        import ragdoll_fit

        game = rootcpk.default()
        root = Path(game.root)
        mods = next((root / d for d in ('Mods-AllForces', 'Mods') if
                     all((root / d / 'OBJECT' / vc.JETS[k].file).is_file() for k in stage.FILES.values())), None)
        if not mods:
            self.skipTest('installed Primer MRABs required')
        source = game.read('OBJECT', collision.STOCK)
        source_system, = hkfile.Physics.read(source).systems
        # Construct the baseline in a private directory. Another test
        # might be temporarily mounting different SGOs on this machine.
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp)
            (folder / 'OBJECT').mkdir()
            for path, key in stage.FILES.items():
                (folder / path).write_bytes(vc.jet_sgo(game, key))
                archive = Path('OBJECT') / vc.JETS[key].file
                (folder / archive).write_bytes((mods / archive).read_bytes())
            reference = stage.stage(folder, game)
            trial = stage.stage_frame(folder, game)
            prediction = stage.stage_lookahead(folder, game)
            self.assertEqual(set(prediction), stage.FRAME_FILES)
            self.assertEqual(prediction[stage.FRAME_RIG], collision.primer_lookahead_shape(trial[stage.FRAME_RIG]))
            for name in stage.FILES:
                # Includes animation bindings, hit responses, health, contact
                # damage, weapons and all three death-effect stages.
                self.assertEqual(prediction[name], trial[name])
            longer = stage.stage_lookahead(folder, game, distance=1.)
            self.assertEqual(longer[stage.FRAME_RIG], collision.primer_lookahead_shape(trial[stage.FRAME_RIG], distance=1.))
            self.assertEqual({n for n in longer if longer[n] != prediction[n]}, {stage.FRAME_RIG})
            self.assertEqual(set(trial), stage.FRAME_FILES)
            self.assertNotIn('OBJECT/' + collision.STOCK, trial)
            meta = stage.frame_hashes(folder, trial)
            self.assertIsNone(meta[stage.FRAME_RIG]['source_sha256'])
            for name, key in stage.FILES.items():
                version, obj = sgo.read(trial[name])
                self.assertEqual(obj['ragdoll'][0], 'app:/' + stage.FRAME_RIG.lower())
                obj['ragdoll'][0] = sgo.read(reference[name])[1]['ragdoll'][0]
                self.assertEqual(sgo.write(version, obj), reference[name])
                arc = jet_models.rab_read((folder / 'OBJECT' / vc.JETS[key].file).read_bytes())
                models = [m for m in arc.files if m.name.lower().endswith('.mdb')]
                self.assertTrue(models)
                for m in models:
                    md = jet_models.mdb_read(m.data)
                    self.assertEqual(checks.ancestors(md, obj['ragdoll'][1], source_system.bodies), set())
                    self.assertEqual(len(ragdoll_fit.problems(md, source, obj['ragdoll'][1])), 16)
                    self.assertEqual(ragdoll_fit.problems(md, trial[stage.FRAME_RIG], obj['ragdoll'][1]), [])
            self.assertEqual(stage.stage(folder, game), reference)
            (folder / stage.FRAME_RIG).write_bytes(b'other mod')
            with self.assertRaisesRegex(ValueError, 'conflicting'):
                stage.stage_frame(folder, game)
            self.assertEqual((folder / stage.FRAME_RIG).read_bytes(), b'other mod')

    def test_all_primer_bindings_fit_every_native_joint(self):
        game = rootcpk.default()
        system, = hkfile.Physics.read(game.read('OBJECT', collision.STOCK)).systems
        self.assertEqual((len(system.bodies), len(system.joints)), (8, 7))
        _, stock = sgo.read(game.read('OBJECT', 'V506_HELI.SGO'))
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / 'OBJECT').mkdir()
            expected = {}
            for name, key in stage.FILES.items():
                expected[name] = vc.jet_sgo(game, key)
                version, obj = sgo.read(expected[name])
                self.assertEqual(obj['ragdoll'][0], stock['ragdoll'][0])
                _, data = sgo.read(obj['ragdoll'][1])
                position = {e[0][1]: [v.value for v in e[1]] for e in data[FWD]}
                for joint in system.joints:
                    a, b = system.bodies[joint.body_a], system.bodies[joint.body_b]
                    left = [p + d for p, d in zip(position[a.name], joint.pivot('A'))]
                    right = [p + d for p, d in zip(position[b.name], joint.pivot('B'))]
                    self.assertLess(math.dist(left, right), 1e-6, (name, a.name, b.name))
                obj['ragdoll'][1] = vc._jet_ragdoll(stock['ragdoll'][1], vc.JETS[key].body)
                (folder / name).write_bytes(sgo.write(version, obj))
            self.assertEqual(len(expected), 5)
            generated = stage.stage(folder, game)
            self.assertEqual(generated, expected)
            for name, hashes in stage.hashes(folder, generated).items():
                self.assertNotEqual(hashes['source_sha256'], hashes['candidate_sha256'], name)


if __name__ == '__main__':
    unittest.main()
