"""Synthetic log and pack tests for the offscreen streaming verification driver."""
from __future__ import annotations

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent / 'autopilot'))
import streamworld_fringe_run as tour  # noqa: E402
from streamworld_fringe_analyze import seam_floor_stats, projectile_floor_stats, pressure_floor_stats, reserve_floor_stats, ATLAS_PENDING, FAULT, analyze, lifecycle, ready, outfit_stats  # noqa: E402

CITY = dict(map='NW_DANTI01', pool=100, ring=25, profile=dict(kind=1, streamed_core=False, cols=8, rows=7,
                                                            mask_size=56, bounds=[-120., -110., 120., 110., 0.]))
BIND = 'SWATLAS first streaming FMEX bound both private arrays'
TILES = 'WIND tiles regions=1 active=9 surveyed=4608 asleep=0 restored=0 retained=0 work_ms=3.2'
AIR = '\n'.join([f'WIND map serial={i} grid=96x10x96 bounds=(-1409,-1347,2860,2719) terrain=9216/9216 '
                 'obstacles=5859 houses=1220 open=12/8677 flowing=11 jet=2.15 impulses=20 lost=0 failures=0'
                 for i in (1, 28)])
HIT = ('STREAMWORLD under the player (-4.00, 9.00): ray 42.0000 (not a pool block) sample 39.0000 '
       "surface 37.0000: ray-sample 3.0000 ray-surface 5.0000 (half a step 0.0305); the player's feet 41.9957")
SHARED = '\n'.join(['STREAMWORLD map NW_DANTI01: d:/Game/Mods/MAP/NW_DANTI01.STREAM, 100 blocks (25 in the ring), room data 08ABC',
                    'TERRAINDIG map NW_DANTI01: 0 FMB pieces (0 placed once, dug), 4 model blocks',
                    "STREAMWORLD live on NW_DANTI01: the player's block (-1,0) laid in 16.3 ms under (-251.7, 224.8)",
                    'STREAMWORLD the ring filled: 15 blocks live 390.3 ms after the player',
                    'STREAMWORLD status: phase 2, origin (0.00, 0.00, 0.00), 0 edits',
                    HIT, AIR, TILES])
LOG = '\n'.join(['STREAMWORLD footprint NW_DANTI01 kind=1 full=0 region=(-120.0,-110.0,120.0,110.0) samples=8x7 mask=56',
                 SHARED, BIND, 'AIR buildings: 1272 indexed, 20626 blocks, 8677 openings and fittings, 11 clear of 823 collision candidates',
                 'SWPROP table NW_DANTI01 templates=15 buckets=0 props=0 fars=0 (on=1 near=300 tick_us=800)'])


class RenderAssetReceipt(unittest.TestCase):
    def test_private_assets_keep_install_and_same_district(self):
        import json
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            root=Path(folder).resolve()
            game=root/'Mods'
            fixture=root/'session'
            name='MAP/EDF6BLD_SHINJUKU_far_m1_0.RAB'
            src=fixture/name
            prior=game/name
            for file,data in ((src,b'matching-test-resource'),(prior,b'current-install')):
                file.parent.mkdir(parents=True)
                file.write_bytes(data)
            path=fixture/'stage.json'
            row=dict(dest=name,source=str(src),sha256=tour.digest(src),before_sha256=tour.digest(prior),
                     size=src.stat().st_size)
            def stage(rows,output,location='AF_PLACE_SHINJUKU'):
                path.write_text(json.dumps(rows),encoding='utf8')
                return tour.stage_render_assets(path,game,[dict(map=location)],output)
            files=[]
            proof=stage([row],files)
            self.assertFalse(proof['active'])
            self.assertFalse(proof['restored'])
            self.assertEqual(proof['files'],{name:row['sha256']})
            self.assertEqual(files,[str(src)+'='+name])
            for invalid in (dict(dest='MAP/../Plugins/x.dll'),dict(dest='MAP/EDF6BLD_SHINJUKU_0_1.MAC'),
                            dict(source=str(prior)),dict(size=2),dict(sha256='bad'),dict(before_sha256='bad')):
                pending=[]
                with self.assertRaises((ValueError,FileNotFoundError)):
                    stage([dict(row,**invalid)],pending)
                self.assertFalse(pending)
            for rows,district in (([row,row],'AF_PLACE_SHINJUKU'),([row],'AF_PLACE_TAMA')):
                pending=[]
                with self.assertRaises(ValueError):
                    stage(rows,pending,district)
                self.assertFalse(pending)
            with self.assertRaises(ValueError):
                stage([row],files)
            self.assertEqual(prior.read_bytes(),b'current-install')


class AirEvidence(unittest.TestCase):
    def test_measured_rooms_and_flow_are_distinct(self):
        from atmosphere_run import summary
        rows = AIR.splitlines()
        rows[1] += (' rooms=682 internal=2 transferred_kg=0.0125 datum=-115.250 pressure_rows=4 coeff_kib=105.65'
                    ' spatial_rooms=3 spatial_faces=26 irregular_rooms=1 clear_pairs=4/8'
                    ' through_pairs=2 through_kg_s=0.763512 bounded_rooms=7')
        old, current = summary(rows)['air']
        for key in ('bounded_rooms', 'clear_pairs', 'aligned_pairs', 'through_pairs', 'through_kg_s'):
            self.assertNotIn(key, old)
        self.assertEqual((682, 7, 3, 26, 1, 2), tuple(current[k] for k in (
            'rooms', 'bounded_rooms', 'spatial_rooms', 'spatial_faces', 'irregular_rooms', 'internal')))
        self.assertEqual((4, 8, 2, .763512), tuple(current[k] for k in (
            'clear_pairs', 'aligned_pairs', 'through_pairs', 'through_kg_s')))
        self.assertEqual((.0125, -115.25, 4, 105.65), tuple(current[k] for k in (
            'transferred_kg', 'datum', 'pressure_rows', 'coeff_kib')))

    def test_enclosure_samples_are_not_openings(self):
        from atmosphere_run import summary
        row = AIR.splitlines()[0] + ' bounded_rooms=21 sealed_halls=19 sealed_panes=2622 sealed_m3=3862592.11'
        sample = 'WIND sealed center=(1.00,2.00,3.00) isolated=1 room=(0,0,0) ambient=(1,0,0) dT=0'
        evidence = summary([row, sample])
        scene = evidence['air'][0]
        self.assertEqual((21, 19, 2622, 3862592.11), tuple(scene[k] for k in (
            'bounded_rooms', 'sealed_halls', 'sealed_panes', 'sealed_m3')))
        self.assertEqual(evidence['sealed_samples'], [sample])
        self.assertEqual(evidence['vents'], [])
        self.assertNotIn('sealed_halls', summary(AIR.splitlines())['air'][0])

    def test_window_gpu_requires_paired_uncontaminated_readbacks(self):
        from atmosphere_run import summary, window_gpu_evidence
        base = AIR.splitlines()[0] + ' clear_pairs=1/2 through_pairs=1 through_kg_s=0.18'
        ear = 'WIND listener=0 gpu=1 rel=0.3'
        sample = ('WIND gpu_window source=offline_secondary serial=77 building=12 part=0 center=(1.1,2.2,3.3) '
                  'paired=1 player_domains=1 natural=0 nearby=9 mode=live unique=6 refs=41 '
                  'masked=0 ready=1 clean=1 expected=-0.2 pre=-0.14 residual=-0.03 time=12.00')
        off = (sample.replace('mode=live unique=6 refs=41', 'mode=control unique=0 refs=0')
               .replace('pre=-0.14 residual=-0.03 time=12.00', 'pre=0.03 residual=0.00 time=12.06'))
        first = [base, ear, sample, off]
        second = [s.replace('serial=77', 'serial=78') for s in (sample, off)]
        good = summary(first+second)
        self.assertTrue(window_gpu_evidence(good))
        self.assertFalse(window_gpu_evidence(good, True))
        self.assertEqual(good['window_probe']['natural_player_peak'], 0)
        self.assertFalse(window_gpu_evidence(summary(first+first)))
        audited = [line + ' audit=1 contributing=2 gain=0.5 weighted=-0.31' for line in first[2:]+second]
        evidence = summary(first[:2]+audited)
        self.assertTrue(window_gpu_evidence(evidence))
        self.assertEqual(evidence['window_probe']['compared'], 2)
        self.assertEqual(evidence['window_probe']['mismatches'], 0)
        wrong = summary(first[:2]+[line.replace('weighted=-0.31', 'weighted=-0.30') for line in audited])
        self.assertFalse(window_gpu_evidence(wrong))
        self.assertEqual(wrong['window_probe']['mismatches'], 2)
        for bad in ('paired=0', 'clean=0', 'masked=1', 'player_domains=2', 'ready=0', 'residual=0.00',
                    'pre=0.3', 'pre=nan', 'unique=0', 'building=13', 'source=natural'):
            key = bad.split('=')[0]
            import re
            altered = re.sub(r'\b'+key+r'=\S+', bad, second[0])
            self.assertFalse(window_gpu_evidence(summary(first+[altered, second[1]])), bad)

    def test_player_window_requires_real_primary_cell_and_same_step_control(self):
        from atmosphere_run import summary, player_window_evidence, window_gpu_evidence
        import re
        base = AIR.splitlines()[0]
        ear = 'WIND listener=0 gpu=1 rel=0.3'
        sample = ('WIND gpu_player source=player_primary serial=77 building=12 part=0 center=(225.0,13.0,-316.0) '
                  'paired=0 player_domains=1 cell=(25,3,4) base=(200,10,-320) normal=(1,0) half=(.5,.125) '
                  'nearby=9 unique=6 refs=41 masked=0 ready=1 expected=-0.2 control=0.2 pre=0.1 '
                  'residual=-0.03 time=12.00 audit=1 contributing=1 gain=.25 weighted=-.2')
        first = [base, ear, sample]
        second = sample.replace('serial=77', 'serial=78')
        good = summary(first+[second])
        self.assertTrue(player_window_evidence(good))
        self.assertFalse(window_gpu_evidence(good))
        self.assertEqual(good['player_window']['matched_serials'], 2)
        self.assertFalse(player_window_evidence(summary([base, sample, second])))
        self.assertFalse(player_window_evidence(summary(first+[sample])))
        for bad in ('source=offline_secondary', 'masked=1', 'player_domains=2', 'ready=0', 'control=nan',
                    'pre=0.11', 'pre=0.2', 'audit=0', 'unique=0', 'gain=0', 'contributing=7',
                    'cell=(40,3,4)', 'cell=(24,10,4)', 'base=(1200,10,-320)', 'normal=(0,0)'):
            altered = re.sub(r'\b'+bad.split('=')[0]+r'=\S+', bad, second)
            self.assertFalse(player_window_evidence(summary(first+[altered])), bad)
        wrong = summary(first+[second, second.replace('pre=0.1', 'pre=0.16')])
        self.assertEqual(wrong['player_window']['mismatches'], 1)
        self.assertFalse(player_window_evidence(wrong))
        self.assertFalse(player_window_evidence(summary([ear, sample, second])))

    def test_new_map_excludes_old_readbacks_and_listener_but_keeps_transition_errors(self):
        from atmosphere_run import scene_ready, summary
        old = ['GPUFX world map OLD:', 'WIND listener=0 gpu=1 rel=0.3',
               'WIND map serial=321', 'WIND sources serial=321 eligible=8',
               'WIND player_survey serial=321 supported=1', 'DXR device lost']
        new = ['GPUFX world map NEW:', 'WIND map serial=323',
               'WIND sources serial=323 eligible=4', 'WIND player_survey serial=323 supported=1']
        rows = old+new+['WIND player_survey serial=322 supported=1', 'WIND sources serial=322 eligible=8']
        self.assertFalse(scene_ready('\n'.join(rows).encode()))
        self.assertTrue(scene_ready('\n'.join(rows+[old[1]]).encode()))
        info = summary(rows)
        self.assertEqual(info['maps'], ['NEW'])
        self.assertEqual(info['problems'], ['DXR device lost'])
        self.assertEqual(info['listener_updates'], 0)
        self.assertEqual(info['player_window']['surveys'], 1)
        self.assertEqual([s['serial'] for s in info['wind_sources']], [323])

    def test_deck_transfer_requires_area_mass_timing_and_matching_primary(self):
        from atmosphere_run import deck_evidence, summary
        ear = 'WIND listener=0 gpu=1 rel=0.3'
        fields = [row+' rooms=2 imbalance=0.000001 deck_zones=2 ramp_links=1 ramp_m2=10.2 ramp_kg=0.012'
                  for row in AIR.splitlines()]
        ramp = ('WIND ramp serial=1 building=6526 part=0 x=-23 z=44 low=4 low_roof=7.2 high=8 high_roof=11.2 '
                'low_open=3 high_open=2 area=10.2 up_kg=0.010 down_kg=0.002')
        first, second = [ear, fields[0], ramp], [fields[1], ramp.replace('serial=1', 'serial=28')]
        data = summary(first+second)
        self.assertTrue(deck_evidence(data))
        self.assertFalse(deck_evidence(data, True))
        data['player_window']['matches'] = [dict(serial=i, building=6526, part=0) for i in (1, 28)]
        self.assertTrue(deck_evidence(data, True))
        data['player_window']['matches'][0]['part'] = 1
        self.assertFalse(deck_evidence(data, True))
        for invalid in (first, first+first, first+[second[0]], first+second+[second[1]], first[1:]+second,
                        first+[second[0].replace('ramp_kg=0.012', 'ramp_kg=0.01'), second[1]],
                        first+[second[0].replace('imbalance=0.000001', 'imbalance=0.1'), second[1]]):
            self.assertFalse(deck_evidence(summary(invalid)))
        for before, after in (('low_open=3', 'low_open=0'), ('high_open=2', 'high_open=0'),
                              ('serial=28', 'serial=26'), ('high=8', 'high=6'), ('area=10.2', 'area=11.0'),
                              ('up_kg=0.010', 'up_kg=nan'), ('building=6526', 'building=6527')):
            self.assertFalse(deck_evidence(summary(first+[second[0], second[1].replace(before, after)])), after)

    def test_ramp_field_requires_correct_direction_slope_area_and_temperature(self):
        from atmosphere_run import ramp_field
        link = dict(low_roof=3., high_roof=6., width=3., height=2., run=4., ux=1., uz=0., rising=-1.,
                    area=4.8, v0=2., v1=2., t0=5., t1=3., vx=0., vy=2.25, vz=-3., excess=4.)
        self.assertTrue(ramp_field(link))
        for bad in (dict(vz=3.), dict(vy=-2.25), dict(rising=1.), dict(area=5.), dict(excess=2.),
                    dict(t1=float('nan')), dict(run=0.), dict(ux=0.), dict(v1=-2.), dict(down_kg=.1)):
            self.assertFalse(ramp_field({**link, **bad}), bad)
        self.assertTrue(ramp_field({**link, 'v1': -2., 'vy': 0., 'vz': 0.}))

    def test_secondary_occlusion_uses_real_component_residual_only_for_prediction(self):
        from atmosphere_run import summary, window_gpu_evidence
        base = AIR.splitlines()[0] + ' clear_pairs=1/2 through_pairs=1 through_kg_s=0.18'
        ear = 'WIND listener=0 gpu=1 rel=0.3'
        cell = ('WIND gpu_window source=offline_secondary serial=77 building=12 part=0 center=(1.1,2.2,3.3) '
                'paired=1 player_domains=1 natural=0 nearby=2 masked=0 ready=1 clean=1 expected=3 '
                'audit=1 contributing=1 gain=0.18 weighted=3 closed_axes=1 nx=0.8 nz=0.6 px=0 rx=-2 ')
        live = cell+'mode=live unique=2 refs=4 pre=-0.24 residual=-1.12 time=23.00 pz=-0.4 rz=0.8'
        off = cell+'mode=control unique=0 refs=0 pre=-0.6 residual=-1.54 time=23.06 pz=-1 rz=0.1'
        first = [base, ear, live, off]
        second = [r.replace('serial=77', 'serial=78') for r in (live, off)]
        report = summary(first+second)
        self.assertTrue(window_gpu_evidence(report))
        self.assertTrue(window_gpu_evidence(report, True))
        self.assertFalse(window_gpu_evidence(summary(first+first), True))
        evidence = report['window_probe']
        self.assertEqual((evidence['partial_compared'], evidence['invalid_vectors']), (2, 0))
        entry = evidence['matches'][0]
        self.assertEqual(entry['control_pre'], -.6)
        self.assertEqual(entry['inferred_control_normal'], 1.)
        self.assertAlmostEqual(entry['measured_delta'], .36)
        self.assertAlmostEqual(entry['predicted_delta'], .36)
        for before, after in (('px=0', 'px=1'), ('rx=-2', 'rx=nan'), ('closed_axes=1', 'closed_axes=2'),
                              ('closed_axes=1', 'closed_axes=3'), ('clean=1', 'clean=0'),
                              ('residual=-1.12', 'residual=-1.3'), ('rz=0.8', 'rz=0.0'), ('nx=0.8', 'nx=0.7')):
            bad = summary(first+[second[0].replace(before, after), second[1]])
            self.assertFalse(window_gpu_evidence(bad), after)
        changed = second[0].replace('rx=-2', 'rx=-1.5').replace('residual=-1.12', 'residual=-0.72')
        evidence = summary(first+[changed, second[1]])
        self.assertFalse(window_gpu_evidence(evidence))
        self.assertEqual(evidence['window_probe']['invalid_vectors'], 1)

    def test_expanding_weather_field_separates_missing_and_failed_windows(self):
        from atmosphere_run import summary, wind_growth_evidence
        def field(serial, size):
            return (f'WIND map serial={serial} grid=96x10x96 bounds=({-size//2},{-size//2},{size},{size}) '
                    'terrain=9216/9216 obstacles=0 houses=0 open=0/0 flowing=0 lost=0 failures=0')

        def impulses(serial, steps):
            return (f'WIND sources serial={serial} steps={steps} eligible=2 overflow=1 peak_blocks=2 '
                    'peak_state_bytes=172048 uncovered=0 no_receiver=0 source_J=100 applied_J=99 limited_J=1 '
                    'roundoff_J=0 unprocessed=0 seam_J=2 seam_error_J=0 expired=0 continuity=1 streamed=1 generation=4')

        carried = ('WIND expanded serial=21 previous=(1000,1000) bounds=(-700,-700,1400,1400) '
                   'active=9 surveyed=500 asleep=10 restored=0 retained=6 '
                   'carry_in_J=-20 carry_out_J=-20 carry_limited_J=0 carry_absolute_J=40 generation=4')
        first = [field(1, 1000), impulses(1, 1)]
        second = [field(27, 1400), impulses(27, 26)]
        data = summary(first+[carried]+second)
        self.assertTrue(wind_growth_evidence(data, True))
        self.assertEqual(data['wind_continuity']['verified_steps'], 26)
        self.assertEqual(data['wind_continuity']['verified_nonzero_carry'], 1)
        self.assertEqual(data['problems'], [])
        # A valid interval on each side must not hide a break in between.
        gap = summary(first+[carried]+second+[field(58, 1400), impulses(58, 1), field(85, 1400), impulses(85, 27)])
        self.assertFalse(wind_growth_evidence(gap))
        self.assertEqual(gap['wind_continuity']['status'], 'partial')
        self.assertEqual(gap['wind_continuity']['verified_steps'], 53)
        self.assertEqual(gap['wind_continuity']['verified_intervals'], 2)
        self.assertEqual(gap['problems'], [])
        for bad in (first+second, first+[carried],
                    first+[carried.replace('surveyed=500', 'surveyed=0')]+second,
                    first+[carried, second[0], second[1].replace('generation=4', 'generation=5')],
                    first+[carried, second[0], second[1].replace('steps=26', 'steps=1')],
                    first+[carried, second[0], second[1].replace('applied_J=99', 'applied_J=nan')],
                    first+[carried, second[0], second[1].replace('no_receiver=0', 'no_receiver=1')]):
            out = summary(bad)
            self.assertEqual(out['wind_continuity']['status'], 'partial')
            self.assertFalse(wind_growth_evidence(out, True))
        for bad in (first+[carried.replace('carry_out_J=-20', 'carry_out_J=-18')]+second,
                    first+[carried.replace('(-700,-700', '(0,-700')]+second,
                    first+[carried.replace('retained=6', 'retained=10')]+second,
                    first+[carried, carried]+second,
                    first+[carried, second[0], second[1].replace('applied_J=99', 'applied_J=98')],
                    first+[carried, second[0], second[1].replace('unprocessed=0', 'unprocessed=2')],
                    first+[carried, second[0], second[1].replace('uncovered=0', 'uncovered=1')]):
            out = summary(bad)
            self.assertEqual(out['wind_continuity']['status'], 'failed')
            self.assertTrue(out['problems'])
            self.assertFalse(wind_growth_evidence(out))
        quiet = carried.replace('=-20', '=0').replace('=40 ', '=0 ')
        silent = summary(first+[quiet]+second)
        self.assertEqual(silent['wind_continuity']['status'], 'intervals_only')
        self.assertFalse(wind_growth_evidence(silent))
        limited = carried.replace('carry_out_J=-20', 'carry_out_J=-15').replace('carry_limited_J=0', 'carry_limited_J=-5')
        constrained = summary(first+[limited]+second)
        self.assertEqual(constrained['wind_continuity']['status'], 'limited')
        self.assertFalse(wind_growth_evidence(constrained))
        legacy = summary([r.split(' continuity=')[0] for r in first+second])
        self.assertEqual(legacy['wind_continuity']['status'], 'legacy')
        self.assertEqual(legacy['wind_continuity']['observed']['eligible'], 4)
        self.assertFalse(wind_growth_evidence(legacy))
        self.assertEqual(legacy['problems'], [])
        self.assertEqual(summary([])['wind_continuity']['status'], 'unobserved')

    def test_shared_face_energy_uses_joules_and_rejects_both_original_failures(self):
        from atmosphere_run import seam_problem, summary, wind_numbers
        # Original measured totals from two 26-step sections of the
        # 516 km trace. These old samples have no low-word evidence.
        samples = [(372, 2336646243.196505, 2336646285.077565, -41.881061, 7221121.533110, 383.897811),
                   (398, 2537896653.846688, 2537896696.149120, -42.302433, 6569237.063997, 411.967088)]
        lines = []
        for serial, source, applied, rounding, q, error in samples:
            lines += [f'WIND map serial={serial} grid=96x10x96 bounds=(-260970,-260970,521940,521940) '
                      'terrain=9216/9216 obstacles=20 houses=11 open=0/0 flowing=0 lost=0 failures=0',
                      f'WIND sources serial={serial} steps=26 eligible=7 overflow=0 uncovered=0 no_receiver=0 '
                      f'source_J={source} applied_J={applied} limited_J=0 roundoff_J={rounding} unprocessed=0 '
                      f'expired=0 seam_J={q} seam_error_J={error} continuity=1 streamed=1 generation=3']
        result = summary(lines)
        self.assertEqual(result['wind_continuity']['status'], 'failed')
        self.assertEqual(result['problems'], [f'unbalanced shared-face heat at {s[0]}' for s in samples])
        # Explicitly synthetic new-format sample. Recovering only a
        # displayed error or only one endpoint cannot satisfy the check.
        receipt = wind_numbers('steps=26 seam_J=100000 seam_error_J=0.00001 seam_precision=2 seam_pairs=320 '
                               'seam_debit_J=100000.00001 seam_credit_J=100000 seam_leg_J=0.00001 '
                               'seam_float_error_J=50.003 seam_low_change_J=50.003 seam_return_J=0.6 '
                               'seam_peak_J=4.1 seam_clipped_J=0 seam_recovery_error_J=0.00001')
        self.assertIsNone(seam_problem(receipt))
        for key, value in [('seam_pairs', 0), ('seam_debit_J', 100000.2), ('seam_credit_J', 99999.9),
                           ('seam_leg_J', 1.1), ('seam_error_J', 1.1), ('seam_clipped_J', 1.1),
                           ('seam_low_change_J', 0.), ('seam_recovery_error_J', 1.1), ('seam_peak_J', -1.),
                           ('seam_float_error_J', float('nan')), ('seam_precision', 1)]:
            self.assertIsNotNone(seam_problem({**receipt, key: value}), key)
        for key in ('seam_precision', 'seam_low_change_J', 'seam_credit_J', 'seam_return_J'):
            self.assertIsNotNone(seam_problem({k: v for k, v in receipt.items() if k != key}), key)
        bad_source = summary([lines[0], lines[1].replace('roundoff_J=-41.881061', 'roundoff_J=0')])
        self.assertIn('unbalanced source heat at 372', bad_source['problems'])

    def test_first_report_of_complete_largest_set_and_receiver_diagnostics(self):
        from atmosphere_run import summary
        lines = ['[23:59:59.000] GPUFX world map TEST:', '[00:00:01.000] AIR passages pending=0 invalid=0 '
                 'jamb_missing=0 jamb_offset=0 blocked=0 partial=0 clear=2',
                 '[00:00:04.000] AIR passages pending=1 invalid=0 jamb_missing=0 jamb_offset=0 blocked=1 partial=0 clear=3',
                 '[00:00:09.000] AIR passages pending=0 invalid=0 jamb_missing=0 jamb_offset=0 blocked=1 partial=0 clear=4',
                 'AIR sweep regular=3 extra=8 initial=11 warm=3 mean_us=43 peak_us=80',
                 'AIR sweep regular=5 extra=2 initial=2 warm=1 mean_us=35 peak_us=35',
                 'WIND receiver serial=4 point=(1,-12.3,4) known=2/2 floor=(2,4) below=2']
        out = summary(lines)
        survey = out['window_sweep']
        self.assertEqual((survey['largest_candidate_set'], survey['first_full_report_s']), (5, 10))
        self.assertEqual((survey['extra'], survey['warm_mean_us'], survey['warm_peak_us']), (10, 41, 80))
        missed = out['wind_continuity']['rejected'][0]
        self.assertEqual((missed['point'], missed['known']), ((1, -12.3, 4), (2, 2)))
        self.assertIsNone(summary(lines[:3])['window_sweep']['first_full_report_s'])

    def test_probe_environment_restored_after_error(self):
        import os
        from unittest.mock import patch
        from atmosphere_run import observation
        key = 'EDF6_WIND_WINDOW_PROBE'
        with patch.dict(os.environ, {key: 'old'}):
            for secondary, player, expected in ((False, False, None), (True, False, '1'), (False, True, '2')):
                with self.assertRaises(RuntimeError), observation(secondary, player):
                    self.assertEqual(os.environ.get(key), expected)
                    raise RuntimeError('interrupted')
                self.assertEqual(os.environ[key], 'old')

    def test_sealed_gate_requires_real_matching_coverage(self):
        from atmosphere_run import sealed_evidence, summary
        row = AIR.splitlines()[0] + ' speed=4.25 rooms=21 bounded_rooms=3 sealed_halls=1 sealed_panes=12 sealed_m3=288.0'
        ear = 'WIND listener=0 air=0,0,0 gpu=1 rel=2.0'
        sample = 'WIND sealed center=(1,2,3) isolated=1 room=(0,0,0) ambient=(-0.2,0,1) dT=0.0'
        self.assertTrue(sealed_evidence(summary([row, sample, ear])))
        for bad in ([row, sample], [row, sample, ear.replace('gpu=1', 'gpu=0')], [row, ear],
                    [row, sample.replace('-0.2,0,1', '0,0,0'), ear],
                    [row.replace('speed=4.25', 'speed=0'), sample, ear],
                    [row.replace('sealed_halls=1', 'sealed_halls=0'), sample, ear],
                    [row.replace('bounded_rooms=3', 'bounded_rooms=0'), sample, ear],
                    [row.replace('sealed_m3=288.0', 'sealed_m3=0'), sample, ear],
                    [row.replace('sealed_panes=12', 'sealed_panes=0'), sample, ear],
                    [row, sample.replace('isolated=1', 'isolated=0'), ear],
                    [row, sample.replace('room=(0', 'room=(0.01'), ear],
                    [row, sample.replace('ambient=(-0.2', 'ambient=(nan'), ear],
                    [row, 'GPUFX world map OTHER:', sample, ear], [sample, row, ear],
                    [row, AIR.splitlines()[1], sample, ear]):
            self.assertFalse(sealed_evidence(summary(bad)), bad)

    def test_two_open_mouths_do_not_prove_through_flow(self):
        from atmosphere_run import summary
        base = AIR.splitlines()[0]
        still, partial = summary([base + ' clear_pairs=2/2 through_pairs=0 through_kg_s=0.000000 bounded_rooms=0',
                                  base + ' clear_pairs=1/'])['air']
        self.assertEqual((2, 0, 0., 0), tuple(still[k] for k in (
            'clear_pairs', 'through_pairs', 'through_kg_s', 'bounded_rooms')))
        self.assertNotIn('clear_pairs', partial)


class NativeConsumers(unittest.TestCase):
    def test_ui_fullscreen_requires_the_complete_depth_and_colour_surface(self):
        from streamworld_fringe_analyze import colour_consumer
        header = 'UI12 installed=1 verified=1 mode=native\n'
        proof = ('UI12 proof n=1 extent=3840x2160 samples=1 colour=10 depth=40 src=10 changed=941/0 '
                 'compared=99532800 different=0 approved=1 consumed=1 result=identical hr=00000000\n')
        submit = 'UI12 fullscreen submitted=3 colour=10 depth=40 src=10 copies=5 reused=2 readback=0 fallback=0 known=1\n'
        text = header+proof+submit
        self.assertTrue(colour_consumer(text,'UI12','native')['verified'])
        direct = header + proof.rstrip()+' directSource=1\n' + submit.replace('copies=5','directSource=1 copies=4')
        self.assertTrue(colour_consumer(direct,'UI12','native')['verified'])
        for bad in (direct.replace('directSource=1','directSource=0',1),direct.replace('copies=4','copies=5'),
                    direct.replace('directSource=1','directSource=2'),direct.replace('src=10','src=20',1),
                    header+submit+proof,header+proof,text.replace('depth=40','depth=45'),
                    text.replace('samples=1','samples=8'),text.replace('99532800','99532799'),
                    text.replace('changed=941','changed=0'),text.replace('different=0','different=1'),
                    text.replace('known=1','known=0'),text.replace('readback=0','readback=8')):
            self.assertFalse(colour_consumer(bad,'UI12','native')['verified'])

    def test_multi_model_colour_must_match_qualified_generation(self):
        from streamworld_fringe_analyze import colour_consumer
        init = 'MESHCOLOR12 inspect=0 proof=1 publish=1 joint=1\n'
        proof = ('MESHCOLOR12 proof view=7 draws=4 indices=90 textures=3 size=3840x2160 bytes=331776000 coverage=781 '
                 'different=0 mask=00 depth=17/17 delta=0 qualified=1 status=identical hr=00000000 generation=0 models=2 '
                 'checkpoint=1 split=2 prefixPixels=301 suffixPixels=117\n')
        draw = ('MESHCOLOR12 submitted view=8 draws=4 indices=90 textures=3 shared=7F directDepth=0 '
                'batches=1 generation=0 models=2\n')
        verify = lambda s: colour_consumer(s,'MESHCOLOR12','joint')['verified']
        self.assertTrue(verify(init+proof+draw))
        self.assertTrue(colour_consumer(init.replace('publish=1','publish=0')+proof,'MESHCOLOR12','jointproof')['verified'])
        for bad in (draw.replace('models=2','models=3'),draw.replace('indices=90','indices=87'),
                    draw.replace('generation=0','generation=1'),draw.replace('view=8','view=7'),
                    'MESHCOLOR12 departed view=8 retired=1 total=1\n'+draw.replace('view=8','view=9')):
            self.assertFalse(verify(init+proof+bad))
        for field in ('joint=1','models=2','textures=3'):
            self.assertFalse(verify((init+proof+draw).replace(field,field[:-1]+'0')))
        self.assertFalse(verify((init+proof+draw).replace('models=2','models=1')))
        for old,new in ((' joint=1',''),('joint=1','joint=01'),('checkpoint=1','checkpoint=0'),
                        (' checkpoint=1',''),('split=2','split=0'),('split=2','split=4'),
                        ('prefixPixels=301','prefixPixels=0'),('suffixPixels=117','suffixPixels=0'),
                        ('prefixPixels=301','prefixPixels=-1'),('suffixPixels=117','suffixPixels=481'),
                        (' prefixPixels=301',''),(' suffixPixels=117',''),('coverage=781','coverage=8294401'),
                        ('depth=17/17','depth=8294401/8294401'),('models=2','models=5'),
                        ('draws=4','draws=257'),('bytes=331776000','bytes=331775999')):
            with self.subTest(old=old,new=new):
                self.assertFalse(verify((init+proof+draw).replace(old,new)))
        self.assertFalse(verify((init+proof+draw).replace('models=2','models=4').replace('split=2','split=1')))
        self.assertFalse(verify(init+proof+draw+'MESHCOLOR12 coverage batches=1 merged=0 submittedModels=1\n'))
        self.assertFalse(verify(init+proof+draw+'MESHCOLOR12 coverage batches=1 merged=1 submittedModels=1\n'))
        self.assertFalse(verify(init+proof+draw+proof.replace('view=7','view=9').replace('models=2','models=1')))
        empty = (proof.replace('view=7','view=2').replace('coverage=781','coverage=0')
                 .replace('depth=17/17','depth=0/0').replace('qualified=1','qualified=0')
                 .replace('status=identical','status=no coverage')
                 .replace('prefixPixels=301','prefixPixels=0').replace('suffixPixels=117','suffixPixels=0'))
        partial = (proof.replace('view=7','view=4').replace('qualified=1','qualified=0')
                   .replace('status=identical','status=one-sided').replace('prefixPixels=301','prefixPixels=0'))
        result = colour_consumer(init+empty+partial+proof+draw,'MESHCOLOR12','joint')
        self.assertTrue(result['verified'],result['problems'])
        self.assertEqual((3,1,1,2),(result['attempts'],result['merged_proofs'],result['merged_reports'],len(result['excluded'])))
        self.assertEqual((2,301,117),tuple(result['proofs'][0][k] for k in ('split','prefix_pixels','suffix_pixels')))
        for rejected in (empty,partial):
            self.assertFalse(verify(init+rejected+draw))
            self.assertFalse(verify(init+rejected.replace('qualified=0','qualified=1')+proof+draw))
            self.assertFalse(verify(init+rejected.replace('delta=0','delta=1')+proof+draw))
        self.assertFalse(verify(init+empty.replace('depth=0/0','depth=1/1')+proof+draw))
        self.assertFalse(verify(init+partial.replace('prefixPixels=0','prefixPixels=1')+proof+draw))
        self.assertFalse(verify(init+proof+partial.replace('view=4','view=8')+draw.replace('view=8','view=9')))

    def test_model_output_must_follow_an_approved_frame(self):
        from streamworld_fringe_analyze import colour_consumer
        header = 'MESHCOLOR12 inspect=0 proof=1 publish=1\n'
        proof = ('MESHCOLOR12 proof view=7 draws=4 indices=90 size=3840x2160 bytes=331776000 coverage=781 '
                 'different=0 mask=00 depth=17/17 delta=0 qualified=1 status=identical hr=00000000\n')
        submit = 'MESHCOLOR12 submitted view=8 draws=4 indices=90 textures=3 shared=7F directDepth=0 batches=1\n'
        text = header+proof+submit
        self.assertTrue(colour_consumer(text,'MESHCOLOR12','native')['verified'])
        self.assertTrue(colour_consumer(header.replace('publish=1','publish=0')+proof,'MESHCOLOR12','proof')['verified'])
        changed = ('MESHCOLOR12 rebind view=9 ordinal=3 reason=texture captured=3 replayed=3 generation=1\n')
        next_proof = proof.replace('view=7','view=10')
        next_draw = submit.replace('view=8','view=11').replace('batches=1','batches=2')
        result = colour_consumer(text+changed+next_proof+next_draw,'MESHCOLOR12','native')
        self.assertTrue(result['verified'])
        self.assertEqual(result['renewed'],1)
        for bad in (text+changed, text+changed+next_draw, text+changed+next_proof,
                    text+changed.replace('replayed=3','replayed=2')+next_proof+next_draw,
                    text+changed+next_proof.replace('delta=0','delta=1')+next_draw,
                    text+changed+next_proof+submit,
                    header+submit,header+proof,text.replace('depth=17/17','depth=17/0'),
                    text.replace('bytes=331776000','bytes=0'),text.replace('delta=0','delta=1'),
                    text.replace('mask=00','mask=04'),text.replace('coverage=781','coverage=0'),
                    text.replace('shared=7F','shared=FF'),text.replace('directDepth=0','directDepth=1'),
                    text+'MESHCOLOR12 stopped view=9 reason=missing\n'):
            self.assertFalse(colour_consumer(bad,'MESHCOLOR12','native')['verified'])


class ColourSubmission(unittest.TestCase):
    def test_proved_batches_only(self):
        from streamworld_fringe_analyze import field_batch_evidence
        a = ('FIELDCOLOR12 resources=1 batches=1 requested=1\n'
             'FIELD12 pass=1 rtv=7/26 dsv=40/3/0 3840x2160 samples=1\n'
             'FIELDCOLOR12 batchMember i=0 ps=B0CB5EE3 indices=6 live=5 private11=5 private12=5\n'
             'FIELDCOLOR12 batchMember i=1 ps=ADDCED94 indices=3 live=2 private11=2 private12=2\n'
             'FIELDCOLOR12 batchProof draws=2/2 indices=9 shaderMask=3 coverage=26 bytes=331776000 '
             'samples=7/7/7 masks=00/00/00 inputDiff=0 different=0/0/0 ready=7F input=03 output=00 '
             'approved=1 result=complete hr=00000000\n')
        b = ('FIELDCOLOR12 batchSubmit groups=1 draws=2 indices=9 packed=90000 group=2/2 shaderMask=3 '
             'replayed=0 input=03 output=7F depthCopies=2 committed=1 status=active hr=00000000 '
             'reusedLists=0 readback=0\n')
        self.assertTrue(field_batch_evidence(a+b)['verified'])
        no_probe=''.join(line for line in a.splitlines(True) if 'FIELD12 pass=' not in line)
        self.assertFalse(field_batch_evidence(no_probe+b)['verified'])
        release=no_probe.replace('batchProof draws=', 'batchProof extent=3840x2160 draws=')
        self.assertTrue(field_batch_evidence(release+b)['verified'])
        for extent in ('1920x1080','0x2160','1920x4321','-3840x-2160','broken'):
            self.assertFalse(field_batch_evidence(release.replace('3840x2160',extent)+b)['verified'])
        self.assertFalse(field_batch_evidence(a.replace('batchProof draws=', 'batchProof extent=1920x4320 draws=')+b)['verified'])
        for bad in (a,b,b+a,a+b+b,a.replace('i=1','i=0')+b,a.replace('private12=5','private12=4')+b,
                    a.replace('samples=7/7/7','samples=7/7/8')+b,a.replace('coverage=26','coverage=0')+b,
                    a.replace('bytes=331776000','bytes=331775999')+b,a.replace('approved=1','approved=0')+b,
                    a+b.replace('committed=1','committed=0'),a+b.replace('output=7F','output=FF'),
                    a+b.replace('replayed=0','replayed=2'),a+b.replace('readback=0','readback=20'),
                    a+b.replace('indices=9','indices=12')):
            self.assertFalse(field_batch_evidence(bad)['verified'])


class MeshDepth(unittest.TestCase):
    def test_model_depth_requires_real_visible_work(self):
        from streamworld_fringe_analyze import mesh_evidence
        setup = 'MESH12 installed=1 verified=1 proof=1 main=1 shadow=1\n'
        proof = ('MESH12 proof pass=0 view=4 count=4 indices=52416 kinds=06 extent=3840x2160 slice=0 '
                 'compared=1 changed=100/100 different=0 status=identical hr=00000000 tests=1 exact=1\n')
        coverage = ('MESH12 coverage pass=0 views=120 models=600 seenDraws=1500 seenIndices=250000 accepted=4 '
                    'batches=1 native=0 nativeIndices=0 replayed=0 refused=0 tests=1 exact=1 proof=1\n')
        main = proof+coverage
        shadow = main.replace('pass=0','pass=3')
        data = setup+main+shadow
        self.assertTrue(mesh_evidence(data,'proof')['verified'])
        self.assertFalse(mesh_evidence(data,'native')['verified'])
        clipped = (data.replace('main=1 shadow=1','main=1 shadow=1 clip=1 focus=1')
                   .replace('exact=1','exact=1 cutouts=4 cutoutNative=0 cutoutExact=1 textures=1'))
        clip_check = mesh_evidence(clipped,'proof','focus')
        self.assertTrue(clip_check['verified'])
        self.assertEqual(clip_check['cutout_proofs'],2)
        for bad in (clipped.replace('textures=1','textures=0'),clipped.replace('cutoutExact=1','cutoutExact=0'),
                    clipped.replace('cutouts=4','cutouts=3'),clipped.replace('focus=1','focus=0'),data):
            self.assertFalse(mesh_evidence(bad,'proof','focus')['verified'])
        mixed = (data.replace('main=1 shadow=1','main=1 shadow=1 grouping=1/1 joint=1')
                 .replace('kinds=06','kinds=06 field=1 model=3 mixedExact=1')
                 .replace('batches=1','batches=1 mixed=1 mixedExact=1 fieldSeen=9 fieldIndices=800 '
                          'fieldAccepted=1 fieldNative=0 fieldNativeIndices=0'))
        self.assertTrue(mesh_evidence(mixed,'jointproof')['verified'])
        for bad in (mixed.replace('field=1 model=3','field=4 model=0'),
                    mixed.replace('field=1 model=3','field=0 model=4'),
                    mixed.replace('mixedExact=1','mixedExact=0'),mixed.replace('joint=1','joint=0'),
                    mixed.replace('fieldSeen=9','fieldSeen=0')):
            self.assertFalse(mesh_evidence(bad,'jointproof')['verified'])
        for bad in (setup+main, data.replace('100/100','0/0'), data.replace('different=0','different=1',1),
                    data.replace('100/100','100/1',1), data.replace('compared=1','compared=0'),
                    data.replace('verified=1','verified=0'),data.replace('native=0','native=4'),
                    data.replace('seenDraws=1500','seenDraws=2'),data+main):
            self.assertFalse(mesh_evidence(bad,'proof')['verified'])
        actual = ('MESH12 submitted pass=0 view=4 count=4 indices=52416 directDepth=0 copiedDepth=1\n'+
                  coverage.replace('native=0 nativeIndices=0','native=4 nativeIndices=52416')
                  .replace('tests=1 exact=1 proof=1','tests=0 exact=0 proof=0'))
        released = setup.replace('proof=1','proof=0')+actual+actual.replace('pass=0','pass=3')
        record = mesh_evidence(released,'native')
        self.assertTrue(record['verified'])
        self.assertAlmostEqual(record['passes']['0']['pct'],.2667)
        for bad in (released.replace('copiedDepth=1','copiedDepth=0'), released.replace('directDepth=0','directDepth=1'),
                    released.replace('native=4','native=5'),released.replace('nativeIndices=52416','nativeIndices=0')):
            self.assertFalse(mesh_evidence(bad,'native')['verified'])


class ColourProof(unittest.TestCase):
    def test_sweep_requires_every_live_pass_and_independent_replay(self):
        from streamworld_fringe_analyze import field_colour
        header = 'FIELD12 pass=1 rtv=7/26 dsv=40/3/0 3840x2160 samples=1\n'
        replay = ('FIELDCOLOR12 replay ps=B0CB5EE3 count=6144 samples11=614 samplesPrivate11=614 samples12=614 '
                  'game12=00/0 game11=00/0 private12=00/0 inputs=000\n')
        def row(i):
            return (f'FIELDCOLOR12 proof draw={i+1} count=6144 ps=B0CB5EE3 original=1 coverage=2349 '
                    'compared=331776000 mask=00 different=0 status=identical hr=00000000 auto=1 passed=614 '
                    f'ready=FF input=03 output=00 sweep=1 step={i} last={int(i==12)}\n')
        text = header+''.join(replay+row(i) for i in range(13))
        check = field_colour(text,'sweep',True)
        self.assertTrue(check['verified'] and check['matched_614'])
        self.assertEqual(check['sweep_visible'],12)
        game = 'FIELD12 geometry probe installed=1 native=1 legacy=0 depth=private\n'
        depth = ('FIELD12 zproof count=6144 world=1 direct=0 samples=614/614 changed=586/586 '
                 'different=0 hr=00000000 prior=dx12 pairedDepth=1 depthCopies=2\n')
        isolated = game+text.replace(replay,depth+replay).replace('ready=FF','ready=7F')
        private = field_colour(isolated,'sweep',True)
        self.assertTrue(private['verified'] and private['private_depth'])
        self.assertEqual(private['after_dx12'],13)
        for bad in (isolated.replace('ready=7F','ready=FF'),isolated.replace('614/614','626/614'),
                    isolated.replace('direct=0','direct=1'), isolated.replace(depth,'',1),
                    isolated.replace('depthCopies=2','depthCopies=0')):
            self.assertFalse(field_colour(bad,'sweep',True)['verified'])
        for bad in (text.replace('step=1 ', 'step=0 '), text.replace('samples11=614','samples11=680',1),
                    text.replace('game12=00/0','game12=9D/1451',1), text.replace(replay,'',1),
                    text.replace(row(12),''), text.replace('last=1','last=0'),
                    text.replace('ps=B0CB5EE3','ps=55555555'), text.replace('inputs=000','inputs=001',1)):
            self.assertFalse(field_colour(bad,'sweep',True)['verified'])

    def test_require_all_targets_and_visible_content(self):
        from streamworld_fringe_analyze import field_colour
        header = 'FIELD12 pass=1 objectFn=10EE90 batch=0 rtv=7/26 dsv=40/3/0 3840x2160 samples=1\n'
        proof = ('FIELDCOLOR12 proof draw=37 count=6144 ps=B0CB5EE3 original=1 coverage=2349 compared=331776000 '
                 'mask=00 different=0 status=identical hr=00000000 auto=1 passed=614 ready=FF input=03 output=00\n')
        self.assertTrue(field_colour(header+proof, 'auto', True)['verified'])
        self.assertTrue(field_colour(header+proof, '37')['verified'])
        self.assertTrue(field_colour(header+proof, 'find614', True)['verified'])
        for wrong in (proof.replace('passed=614','passed=615'),proof.replace('6144','6143'),
                      proof.replace('B0CB5EE3','ADDCED94')):
            self.assertFalse(field_colour(header+wrong, 'find614', True)['verified'])
        self.assertFalse(field_colour(header+proof, '91')['verified'])
        missed = proof.replace('2349','0').replace('identical','no coverage').replace('draw=37','draw=1')
        self.assertFalse(field_colour(header+missed, 'auto')['verified'])
        self.assertTrue(field_colour(header+missed+proof, 'auto')['verified'])
        for bad in (proof, proof.replace('FF','80'), proof.replace('03 output','00 output'),
                    proof.replace('00 different=0','9D different=1451'), proof.replace('original=1','original=0'),
                    proof.replace('331776000','331775999'), proof.replace('passed=614','passed=0'),
                    proof.replace('status=identical','status=timeout'), proof.replace('draw=37','draw=?')):
            if bad==proof:
                self.assertFalse(field_colour(header+proof+bad,'auto',True)['verified'])
                continue
            self.assertFalse(field_colour(header+proof+bad.replace('draw=37','draw=38'),'auto',True)['verified'])
        self.assertFalse(field_colour(proof,'auto')['verified'])
        self.assertFalse(field_colour(header,'auto')['verified'])


class GeographicHandover(unittest.TestCase):
    @staticmethod
    def sequence():
        def sample(x,z):
            return (f"STREAMWORLD under the player ({x}, {z}): ray 32.541 (a pool block) sample 32.54 "
                    "surface 32.542: ray-sample 0.001 ray-surface -0.001 (half a step 0.0305); the player's feet 32.541")
        def survey(name,props):
            return f"SWPROP Earth survey=AF_PLACE_{name} buildings=21 props={props} fars=4 blocks=2"
        ready = "SWPROP ready block=(0,0) props=20 singles=10 fars=3 skipped=0 failed=0"
        gone = "SWPROP gone block=(0,0) items=20 ms=100 own_bodies=0 stuck=0"
        return chr(10).join([
            survey("CHIYODA",23),ready,sample(-251,224),
            "SWBATTLE departure to (4720,0,4720)",survey("IKEBUKURO",31),
            "SWPROP Earth leaving=7 entering=12 blocks=1 states=2",gone,
            "SWPROP Earth active=12 props=31 previous=23 states=2 ground_blocks=13",ready,sample(4720,4720),
            "SWBATTLE return to (-251,0,224)",survey("CHIYODA",23),
            "SWPROP Earth leaving=12 entering=7 blocks=1 states=5",gone,
            "SWPROP Earth active=7 props=23 previous=31 states=5 ground_blocks=13",ready,sample(-251,224),
            "SWBATTLE quick out to (4720,0,4720)","SWBATTLE quick back to (-251,0,224)",
            "SWBATTLE over",sample(-251,224)])

    def test_survey_transfer_evidence(self):
        from streamworld_earth_trip import analyze_trip
        result = analyze_trip(self.sequence())
        self.assertEqual(result["problems"],[])
        self.assertEqual(len(result["ground"]),4)
        self.assertEqual(len(result["transitions"]),2)

    def test_quick_revisit_checks_every_completed_switch(self):
        from streamworld_earth_trip import analyze_trip
        log = self.sequence()
        gone = "SWPROP gone block=(2,1) items=20 ms=100 own_bodies=0 stuck=0"
        rapid = chr(10).join(["SWPROP Earth leaving=7 entering=12 blocks=1 states=5",gone,
                              "SWPROP Earth active=12 props=31 previous=23 states=5 ground_blocks=13",
                              "SWPROP Earth leaving=12 entering=7 blocks=1 states=5",gone,
                              "SWPROP Earth active=7 props=23 previous=31 states=5 ground_blocks=13"])
        log = log.replace("SWBATTLE over",rapid+chr(10)+"SWBATTLE over")
        detail = analyze_trip(log)
        self.assertEqual(detail["problems"],[])
        self.assertEqual([t["rapid"] for t in detail["transitions"]],[False,False,True,True])
        self.assertTrue(analyze_trip(log.replace(gone,gone.replace("stuck=0","stuck=1")))["problems"])

    def test_earth_damage_requires_the_same_native_collapse_and_replay(self):
        from streamworld_earth_trip import analyze_trip
        log = self.sequence().replace("SWBATTLE departure",chr(10).join([
            "SWPTEST survey target=93 model=bd_chiyoda_1_1_013 survey=7 distance=110.0",
            "SWPTEST destroyed id=93 block=(0,0) group=1 flag=1 gr=0 hull=8",
            "SWPROP fell id=93 block=(0,0) obstacle=1",
            "SWPROP state id=93 kind=3 hp=0.0 parts=0x0 seq=2",
            "SWBATTLE departure"])).replace("SWBATTLE quick out",chr(10).join([
            "SWPROP replay id=93 block=(0,0) destroyed=1 none=1","SWBATTLE quick out"]))
        log = log.replace("SWBATTLE return to","SWPTEST watch id=93 st=-1 alive=0 flag=-1 state_destroyed=1"+chr(10)+"SWBATTLE return to")
        self.assertEqual(analyze_trip(log,True)["problems"],[])
        self.assertTrue(analyze_trip(log,False)["problems"])
        for old,new in (("fell id=93","fell id=94"),("replay id=93","replay id=94"),
                        ("kind=3","kind=1"),("none=1","none=0"),("distance=110","distance=3"),
                        ("state_destroyed=1","state_destroyed=0")):
            with self.subTest(case=old):
                self.assertTrue(analyze_trip(log.replace(old,new),True)["problems"])

    def test_stale_catalogue_lost_damage_buried_floor_and_leaked_collision_are_rejected(self):
        from streamworld_earth_trip import analyze_trip
        for old,new in (("active=7","active=12"),("previous=31 states=5","previous=31 states=0"),
                        ("feet 32.541","feet 6499.1"),("own_bodies=0","own_bodies=1"),
                        ("SWPROP gone","unverified"),("fars=3","fars=0"),("SWBATTLE over","incomplete")):
            with self.subTest(case=old):
                self.assertTrue(analyze_trip(self.sequence().replace(old,new))["problems"])


class GeographicStart(unittest.TestCase):
    def test_vehicle_pose_census_is_distinct_from_player_landing(self):
        a = "SWSEAT placed=1 kind=1 live=0 cleared=0 x=-411 z=-52 offset=1.00000 ground=168.79330 world_y=169.79330"
        b = "SWSEAT placed=2 kind=2 live=1 cleared=0 x=-251 z=225 offset=3.00000 ground=-42.6536 world_y=-39.65361"
        c = "STREAMWORLD start: x=-251.7 z=224.8 y=-42.653 surf=-42.650 units=3 sunk=0 lowest=-0.1 put=1"
        text = "\n".join((a,b,c))
        checked = tour.actor_heights(text)
        self.assertEqual(checked['problems'],[])
        self.assertEqual(checked['placed'],2)
        for trial in (c, a+"\n"+c+"\n"+b, text.replace('sunk=0','sunk=1'),
                      text.replace('lowest=-0.1','lowest=-251.4'),text.replace("placed=2","placed=1"),
                      text.replace("-39.65361","-38.65361"),text+"\nSWSEAT refused",text.replace("put=1","put=0")):
            self.assertTrue(tour.actor_heights(trial)['problems'])


class WorldCoverMount(unittest.TestCase):
    def test_restores_absent_and_existing_destinations(self):
        import tempfile
        from unittest.mock import patch
        import zlib
        import worldcover_cache as wc

        # The only destination is the synthetic test directory. Use the
        # real placement manifest and restore logic without a game process.
        with tempfile.TemporaryDirectory() as temp, patch.object(tour.drive,"require_closed",return_value=None):
            source = Path(temp)/wc.PACK
            tile = zlib.compress(bytes([30])*wc.SIDE**2)
            credit = wc.CREDIT.encode("utf8")
            start = wc.HEADER.size+wc.ENTRY.size+len(credit)
            entry = wc.ENTRY.pack(0,0,start,len(tile),zlib.crc32(tile))
            header = wc.HEADER.pack(b"EDWC",1,wc.SIDE,wc.DENSITY,wc.SHEET,1,wc.ENTRY.size,len(credit),
                                    wc.HEADER.size,start+len(tile),zlib.crc32(entry),zlib.crc32(credit),2021,200)
            source.write_bytes(header+entry+credit+tile)
            mods = Path(temp)/"Mods"
            target = mods/tour.WORLDCOVER
            target.parent.mkdir(parents=True)
            for old in (None,b"previous",source.read_bytes()):
                if old is not None:
                    target.write_bytes(old)
                files = []
                info = tour.stage_worldcover(source,mods,files)
                self.assertEqual(len(files),int(old!=source.read_bytes()))
                for item in files:
                    path,_,dest = item.partition("=")
                    self.assertEqual(dest,tour.WORLDCOVER)
                    tour.drive.place_file(temp,dest,Path(path).read_bytes())
                self.assertEqual(tour.digest(target),info["sha256"])
                self.assertTrue(tour.drive.restore_placed(temp))
                self.assertEqual(tour.digest(target),info["before_sha256"])
                self.assertFalse(tour.drive.anything_left(temp))
            source.write_bytes(b"EDWC")
            with self.assertRaises(ValueError):
                tour.stage_worldcover(source,mods,[])

    def test_range_log_records_both_measured_and_resolved_classes(self):
        line = "STREAMWORLD WorldCover ready=1 class=4 lat=35.170000 lon=136.908000 resolved=10 rgb=(12,34,56)"
        result = {"problems":[]}
        tour.observe_worldcover(line,result,True)
        self.assertFalse(result["problems"])
        self.assertEqual(result["worldcover"]["raw_class"],4)
        self.assertEqual(result["worldcover"]["resolved"],10)
        self.assertEqual(result["worldcover"]["rgb"],[12,34,56])
        for log in ("",line.replace("ready=1","ready=0")):
            result = {"problems":[]}
            tour.observe_worldcover(log,result,True)
            self.assertTrue(result["problems"])


class Mission(unittest.TestCase):
    def test_real_residential_startup_does_not_report_a_refusal(self):
        # The first SWPROP update captured during the NW_DANTI01 load.
        ok = ('[18:12:24.920] SWPROP summary blocks leasing=1 live=0 tearing=0 failed=0 stuck=0 singles=0 '
              'fars=0 going=0 attached=0 awayin=0 ready=0 worst_ready_ms=0 worst_frame_us=0 torn=0 events=0 '
              'states=0 obstacles_live=0 obstacles_in=0 obstacles_out=0 ground_opened=0 leaked_bodies=0 '
              'near_miss_frames=0 near_miss_most=0 retired=0 retired_freed=0 retired_culled=0 regs=0 reg_ids=0 '
              'reg_orphans=0 probe_regs=0 collapse_states=0 wards=0 ward_singles=0 wards_refused=0 put_out=0 '
              'came_up=0 obstacles_owed=0 owed_most=0 ai_behind_ms=0')
        self.assertIsNone(FAULT.search(ok))
        self.assertEqual(analyze(LOG + '\n' + ok, CITY)['prop_stats'][0]['wards_refused'], 0)
        self.assertIsNone(FAULT.search('STREAMWORLD status: 0 queued (0 refused, the queue full), 0 dug, 0 due'))
        for counter in ('failed', 'stuck', 'reg_orphans', 'leaked_bodies', 'wards_refused'):
            self.assertIsNotNone(FAULT.search(ok.replace(counter + '=0', counter + '=10')), counter)
        for failure in ('SWPROP table PROFILE refused: layout', 'SWPROP CreateThread failed',
                        'SWPROP district A: missing or incompatible AF_FRINGE.PROPS',
                        'STREAMWORLD slot 92: a build failed (out of memory)',
                        'STREAMWORLD status: 0 queued (2 refused, the queue full), 0 dug, 0 due',
                        'STREAMWORLD MAP: private atlas hook unavailable', 'SWRUN request refused'):
            self.assertIsNotNone(FAULT.search(failure), failure)

    def test_path_and_installed_list(self):
        class Catalog(tour.Catalog):
            def __init__(self):
                pass

            def table(self, pack):
                return [[0, 'app:/Mission/EDF41/M515', 'EDF41/M515']]

            def read(self, folder, name):
                return 'app:/Map/NW_HILLYCITY_LIGHT.mac'.encode('utf-16le') if name == 'MISSION.BVM' else b''

        self.assertEqual(Catalog().resolve('edf41:0')['map'], 'NW_HILLYCITY_LIGHT')
        with self.assertRaises(ValueError):
            Catalog().resolve('edf41:1')
        with self.assertRaises(ValueError):
            Catalog().resolve('edf41:0\nquit')
        self.assertEqual(tour.names(b'app:/Map/af_steeltide.MAC app:/Map/AF_STEELTIDE.mac'), ['AF_STEELTIDE'])

    def test_loaded(self):
        self.assertTrue(ready(LOG, CITY['map'], False))
        self.assertFalse(ready(LOG, 'NW_DANTI601', False))
        evidence = analyze(LOG, CITY)
        self.assertEqual(evidence['problems'], [])
        self.assertEqual(evidence['rays'][0]['feet'], 41.9957)
        self.assertEqual(evidence['tiles'][0]['surveyed'], 4608)
        self.assertEqual(evidence['air'][-1]['flowing'], 11)

    def test_release_only_certifies_its_own_map_when_every_binding_is_accounted_for(self):
        log = LOG.replace(BIND, 'SWATLAS loaded app:/Map/STREAM/FIELD.RAB')
        release = '\nSWATLAS released colour=100 normal=100\n'
        cave = dict(map='IG_CAVE604_2', profile=dict(kind=5))
        switch = 'STREAMWORLD map IG_CAVE604_2: no IG_CAVE604_2.STREAM: not streamed\n'

        def capture():
            return dict(targets=[CITY, cave], entries=[dict(target=CITY, **analyze(log, CITY)), dict(target=cave, problems=[])],
                        rc=0, unrestored=[], game_running=False, placed_files_remaining=False)

        result = capture()
        self.assertEqual(result['entries'][0]['problems'], [ATLAS_PENDING])
        self.assertTrue(lifecycle(result, log + release + switch))
        self.assertEqual(result['entries'][0]['binding_evidence'], 'complete release counts')
        for invalid in (log + switch, log + switch + release, log + release.replace('normal=100', 'normal=99') + switch,
                        log + release * 2 + switch, log + release + switch + switch):
            self.assertFalse(lifecycle(capture(), invalid))
        # A balanced release must never excuse another fault, including restoration.
        dirty = capture()
        dirty['unrestored'].append('Plugins/EDF6VehicleCrew.ini')
        self.assertFalse(lifecycle(dirty, log + release + switch))
        broken = capture()
        broken['entries'][0]['problems'].append('SWPROP CreateThread failed')
        self.assertFalse(lifecycle(broken, log + release + switch))

    def test_pool_sizes_are_paired_per_load_in_mixed_and_historical_tours(self):
        steel = dict(map='AF_STEELTIDE', profile=dict(kind=2, streamed_core=True), pool=144, ring=25)

        def fixture(targets, counts):
            out = dict(targets=targets, entries=[dict(target=t, problems=[ATLAS_PENDING]) for t in targets],
                       rc=0, unrestored=[], game_running=False, placed_files_remaining=False)
            text = '\n'.join(f"STREAMWORLD map {t['map']}: map.STREAM, {count} blocks (25 in the ring), room data 01\n"
                             f"SWATLAS loaded app:/Map/STREAM/FIELD.RAB\n"
                             f"SWATLAS released colour={count} normal={count}"
                             for t, count in zip(targets, counts))
            return out, text

        plan = [CITY, steel, CITY]
        result, text = fixture(plan, [100, 144, 100])
        self.assertTrue(lifecycle(result, text))
        self.assertEqual([s['pool'] for s in result['atlas_lifetimes']], [100, 144, 100])
        for bad in (text.replace('normal=144', 'normal=143'), text.replace('colour=144', 'colour=100'),
                    text.replace('colour=100 normal=100', 'colour=144 normal=144'),
                    text.replace('144 blocks', '100 blocks')):
            self.assertFalse(lifecycle(fixture(plan, [100, 144, 100])[0], bad))
        self.assertTrue(lifecycle(*fixture([dict(steel, pool=100)], [100])))
        self.assertFalse(lifecycle(*fixture([steel], [100])))

    def test_cannot_inherit_previous_maps_evidence(self):
        old = '\n'.join([BIND, TILES, HIT, AIR]) + '\n'
        for token in (BIND, TILES, HIT, AIR):
            self.assertTrue(analyze(old + LOG.replace(token, ''), CITY)['problems'], token)
        self.assertFalse(ready(old + LOG.replace(AIR, ''), CITY['map'], False))

    def test_collision_material_flow_and_lifecycle_faults(self):
        for bad in (LOG.replace('mask=56', 'mask=55'), LOG.replace('full=0', 'full=1'),
                    LOG.replace('not a pool block', 'a pool block'), LOG.replace('lost=0', 'lost=2'),
                    LOG.replace('100 blocks', '30 blocks'), LOG.replace('on=1', 'on=0'),
                    LOG + '\nSWPROP ready block=(-1,1) props=10 skipped=0 failed=1',
                    LOG + '\nSWATLAS unavailable: invalid field package', LOG + '\nCRASH unhandled',
                    LOG + '\nSTREAMWORLD map OTHER: no OTHER.STREAM: not streamed'):
            self.assertTrue(analyze(bad, CITY)['problems'])

    def test_jump_checks_first_pose_and_reactivation(self):
        lines = ['SWMODEL player=1 drawn=1 valid=1 lod=0 bones=99 indices=64074 indicesValid=1',
                 'OUTFIT rebase step=305 bodies=14','SWBATTLE departure to (1,2,3)',
                 'OUTFIT pose step=305 hold=1 active=0 head_gap_m=0.081',
                 'OUTFIT pose step=308 hold=0 active=1 head_gap_m=0.105']
        out = outfit_stats(lines)
        self.assertEqual((out['samples'], out['indices'], out['problems']), (2,[64074],[]))
        self.assertTrue(outfit_stats(lines[:-1])['problems'])
        for gap in ('nan', '6929.125', 'inf'):
            modified = [l.replace('0.081', gap) for l in lines]
            self.assertTrue(outfit_stats(modified)['problems'])
        self.assertEqual(outfit_stats(['SWBATTLE departure to (1,2,3)'])['problems'], [])

    def test_crossing_checks_actual_collision_on_both_sides_of_shift(self):
        trace = """SWRUN straight start
SWLINE t=1 s=40 x=40 y=1 z=-2 put_x=40 put_z=-2 epoch=0 ray=3.00 surf=3.00 pool=1 live=25
SWLINE t=90 s=53900 x=53900 y=0 z=-2 put_x=53900 put_z=-2 epoch=1 ray=5.01 surf=5.00 pool=1 live=95
SWLINE landed ground=1
SWLINE tank there=1
SWRUN straight done flown=54000 shifts=1 epoch=1 samples=3"""
        distant = trace.replace('53900', '95900').replace('54000', '96000')
        self.assertFalse(tour.crossing_stats(distant, True, 96000)['problems'])
        self.assertTrue(tour.crossing_stats(distant.replace('ray=5.01', 'ray=nan'), True, 96000)['problems'])
        self.assertTrue(tour.crossing_stats(trace, True, 96000)['problems'])
        valid = tour.crossing_stats(trace, True)
        self.assertEqual((valid['pool_hits'], valid['problems']), (2, []))
        for bad in (trace.replace('5.01', '5.50'), trace.replace('3.00 surf', 'nan surf'),
                    trace.replace('live=25', 'live=0'), trace.replace('epoch=0', 'epoch=1'),
                    trace.replace('ground=1', 'ground=0'), trace.replace('there=1', 'there=0'),
                    trace.replace('samples=3', 'samples=5')):
            self.assertTrue(tour.crossing_stats(bad, True)['problems'])
        self.assertFalse(tour.crossing_stats(trace.replace('there=1', 'there=0'), False)['problems'])

    def test_long_battle_requires_native_residents_and_physics(self):
        text = """SWRUN straight start
SWLINE t=1 s=100 x=100 z=1 put_x=100 put_z=1 epoch=0 ray=1 surf=1 pool=1 live=20
BIGWORLD battle grown half=98404 old=65636 top=32768 blocks=96 edge=98304 worlds=2
SWORIGIN epoch=1 out=0 unresolved=0
SWLINE t=224 s=179600 x=179600 z=1 put_x=179600 put_z=1 epoch=1 ray=1 surf=1 pool=1 live=95
""" + "SWBACK s=179600 half=98404 retained=2 original=1 moving=1 friends=1 foes=1 supported=2 separation=179000 tiles=2 rays=2 outside=0 low=0 high=3\n"*5 + """SWLINE landed ground=1
SWRUN straight done flown=180000 shifts=1 epoch=1 samples=3"""
        check = lambda t, hit=False: tour.crossing_stats(t, False, 180000, hit)['problems']
        self.assertFalse(check(text))
        for key, bad in (('worlds=2','worlds=1'),('retained=2','retained=0'),('out=0','out=1'),
                         ('supported=2','supported=1'),('separation=179000','separation=100000'),
                         ('original=1','original=0'),('rays=2','rays=1'),('outside=0','outside=1'),
                         ('unresolved=0','unresolved=1'),('low=0','low=-200')):
            self.assertTrue(check(text.replace(key,bad)))
        self.assertTrue(check(text,True))
        damaged = text.replace('SWLINE landed', 'SWBACK hit separation=156000 before=123 after=122 same=1 body=21\nSWLINE landed')
        self.assertFalse(check(damaged,True))
        self.assertTrue(check(damaged))
        self.assertTrue(check(damaged.replace('same=1','same=0'),True))

    def test_passive_rear_fire_and_identity_loss_are_both_required(self):
        rows = ['SWRUN straight start engage=1 hit=0',
                'SWLINE t=1 s=4000 x=4000 z=1 put_x=4000 put_z=1 epoch=0 ray=1 surf=1 pool=1 live=20',
                'BIGWORLD battle grown half=98404 old=65636 top=32768 blocks=96 edge=98304 worlds=2',
                'SWORIGIN epoch=1 to=(56320,0) player=(74000,1,1) now=(74000,1,1) out=0 unresolved=0',
                'SWPOINT entry=1 world_x=-220 world_z=-764 local_x=-56540 local_z=-764']
        for i in range(197):
            if i == 5:
                rows.append('PERFCOMBAT frames=83 friends=14 rounds_squad=12 rounds_player=0')
            rows.append('SWBACK s=180000 half=98404 retained=42 original=42 moving=28 friends=14 foes=28 '
                        'supported=42 separation=180000 tiles=3 rays=3 outside=0 low=0 high=10 nearest=177000 ' +
                        ('enemy_hurt=2 enemy_loss=5.2 loss=5.2' if i == 7 else 'enemy_hurt=0 enemy_loss=0 loss=0'))
            rows.append(f'SWLINE t={45+i*.25} s=180000 x=179988 z=1 put_x=179988 put_z=1 epoch=1 ray=1 surf=1 pool=1 live=95')
        rows.extend(['SWLINE landed ground=1', 'SWRUN straight done flown=180000 shifts=1 epoch=1 samples=199'])
        text = '\n'.join(rows)
        check = lambda s: tour.crossing_stats(s, False, 180000, False, True)
        self.assertFalse(check(text)['problems'])
        self.assertEqual(check(text)['rear']['max_origin_jump'], 0.)
        self.assertEqual(check(text)['rear']['max_script_offset_error'], 0.)
        drift = check(text.replace('s=180000 x=179988', 's=180000 x=179948'))
        self.assertEqual((drift['flight_offset'], drift['observer_drift']), (0., 40.))
        report = check(text)['rear']['engagement']
        self.assertEqual((report['squad_rounds'], report['enemy_changes'], report['overlapping_samples']), (12, 2, 1))
        self.assertEqual(report['destination']['squad_rounds'], 0)
        onsite = check(text.replace('nearest=177000', 'nearest=179990'))['rear']['engagement']['destination']
        self.assertEqual((onsite['squad_rounds'], onsite['enemy_changes'], onsite['enemy_loss']), (12, 2, 5.2))
        for good, bad in [('hit=0', 'hit=1'), ('engage=1', 'engage=0'),
                          ('now=(74000,1,1)', 'now=(74000.06,1,1)'), ('local_x=-56540', 'local_x=-112860'),
                          ('SWLINE landed', 'SWBACK hit separation=180000 same=1 body=2 before=10 after=9\nSWLINE landed'),
                          ('rounds_player=0', 'rounds_player=1'), ('enemy_loss=5.2', 'enemy_loss=0'),
                          ('rounds_squad=12', 'rounds_squad=0'), ('nearest=177000', 'nearest=140000'),
                          ('t=46.5', 't=66.5'), ('s=180000 x=', 's=179900 x='),
                          ('PERFCOMBAT frames=83 friends=14', 'PERFCOMBAT frames=83 friends=20')]:
            self.assertTrue(check(text.replace(good, bad))['problems'], good)
        self.assertTrue(tour.crossing_stats(text, False, 180000, True, True)['problems'])
        outer = (text.replace('180000', '320000').replace('179988', '319988')
                 .replace('engage=1', 'engage=1 landing_v=2')
                 .replace('177000', '317000').replace('98404', '162916')
                 .replace('blocks=96 edge=98304', 'blocks=159 edge=162816')
                 .replace('SWLINE landed', 'SWLAND raw=1 pool=1 stable_ms=96 gap=-0.005\nSWLINE landed')
                 .replace('SWORIGIN epoch=1', 'SWPRECISION epoch=1 blocks=159 moved=1 measured=900 lost=0 native_mm=0.000004 '
                          'projection_mm=7.810000 second_out=0\nSWORIGIN epoch=1'))
        validate = lambda s: tour.crossing_stats(s, False, 320000, False, True)['problems']
        self.assertFalse(validate(outer))
        for good, bad in [('measured=900', 'measured=0'), ('lost=0', 'lost=1'),
                          ('SWLAND raw=', 'absent='), ('raw=1', 'raw=0'), ('stable_ms=96', 'stable_ms=12'), ('gap=-0.005', 'gap=-0.2'),
                          ('projection_mm=7.810000', 'projection_mm=8.2'), ('native_mm=0.000004', 'native_mm=0.1'),
                          ('second_out=0', 'second_out=1'), ('nearest=317000', 'nearest=297000')]:
            self.assertTrue(validate(outer.replace(good, bad)), good)

    def test_directed_battle_return_measures_real_arrival_and_identity(self):
        import math
        def scenario(distance, angle, home):
            ux, uz = math.cos(math.radians(angle)), math.sin(math.radians(angle))
            speed = math.floor(8000/max(abs(ux), abs(uz))) if distance > 516000 else 8000
            lines = [f'SWRUN straight start dist={distance} speed={speed} shiftat=24576 x=-12 z=4 engage=1 hit=0 '
                     f'landing_v=2 angle={angle} dir_x={ux:.9f} dir_z={uz:.9f} return={int(home)}']
            epoch = count = 0
            px, pz = -12+distance*ux, 4+distance*uz
            def shift(x,z):
                nonlocal epoch
                epoch += 1
                if distance in (516000,728000):
                    lines.append(f'SWEDGE epoch={epoch} roots=42 held=25 spare=0 worlds=2 added=250 moving=111 groups=2 fixed=4 '
                                 'shots=20 anchor_room=2148.0000 body_room=3100.0000 flight_room=2684.3000 protected=2148.0000')
                lines.extend([f'SWFLIGHT epoch={epoch} seen=20 inside=16 margin=12.5',
                              f'SWPRECISION epoch={epoch} blocks=255 moved=1 measured=762 lost=0 native_mm=0.000004 '
                              'projection_mm=7.8125 second_out=0',
                              f'SWORIGIN epoch={epoch} to=({x},{z}) player=(12,1,4) now=(12,1,4) out=0 unresolved=0 '
                              'rounds=20 flight_checked=16 flight_out=0 flight_mm=7.8125'])
            def sample(s, time, hurt=False):
                nonlocal count
                world_x, world_z = -12+s*ux, 4+s*uz
                count += 1
                lines.extend([f'SWBACK s={s} half=261220 retained=42 original=42 moving=31 friends=14 foes=28 '
                              f'supported=42 separation={s+100} tiles=5 rays=5 outside=0 low=0 high=5 nearest={max(0,s-100)} ' +
                              ('enemy_hurt=2 enemy_loss=3 loss=3' if hurt else 'enemy_hurt=0 enemy_loss=0 loss=0'),
                              f'SWLINE t={time} s={s} x={world_x:.3f} z={world_z:.3f} put_x={world_x:.3f} '
                              f'put_z={world_z:.3f} epoch={epoch} ray=1 surf=1 pool=1 live=95'])
            sample(2000, .25)
            lines.append('BIGWORLD battle grown half=261220 old=65536 top=32768 blocks=255 edge=261120 worlds=2')
            shift(round(ux*distance/2048)*1024, round(uz*distance/2048)*1024)
            sample(distance-3000,60)
            for i in range(198):
                if i == 5:
                    lines.append('PERFCOMBAT frames=60 friends=14 rounds_squad=11 rounds_player=0')
                sample(distance,64+i*.25,i == 9)
            landed = ['SWLAND raw=1 pool=1 stable_ms=97 gap=0.005', 'SWLINE landed ground=1']
            lines.extend(landed)
            if home:
                lines.append(f'SWRETURN start epoch=1 x={px:.3f} z={pz:.3f} length={distance} '
                             f'dir_x={ux:.9f} dir_z={uz:.9f} speed={speed}')
                sample(distance-3000,116)
                sample(distance//2,148)
                shift(0,0)
                sample(2000,178)
                for i in range(10):
                    sample(0,179+i*.25)
                lines.extend(landed)
                lines.append('SWRETURN done epoch=2 x=-12 z=4 origin_x=0 origin_z=0 gap=0')
            lines.append(f'SWRUN straight done flown={distance} shifts={epoch} epoch={epoch} samples={count+1}')
            return '\n'.join(lines)
        for distance, angle, home in [(500000, 0, False), (510000, 270, True), (512000, 90, True),
                                      (516000, 0, True), (728000, 45, True), (720000, 45, True), (720000, 225, True)]:
            data = scenario(distance, angle, home)
            def check(text):
                return tour.crossing_stats(text, False, distance, battle_engagement=True,
                                            battle_angle=angle, battle_return=home)
            good = check(data)
            self.assertFalse(good['problems'])
            self.assertEqual(good['rear']['route']['angle'], angle)
            self.assertEqual(good['rear']['engagement']['destination']['overlapping_samples'], 1)
            self.assertLessEqual(good['rear']['route']['outbound']['max_axis_metres'], 516000)
            if distance in (516000,728000):
                self.assertEqual(good['rear']['boundary']['minimum_m'],2148)
                for before,after in [('SWEDGE epoch=', 'missing epoch='),('moving=111','moving=0'),('worlds=2','worlds=1'),
                                     ('protected=2148','protected=2047'),('shots=20','shots=21'),
                                     ('anchor_room=2148','anchor_room=2348'),('body_room=3100','body_room=1922')]:
                    self.assertTrue(check(data.replace(before,after))['problems'],before)
            self.assertEqual(good['rear']['flights']['checked'], 32 if home else 16)
            for before, after in [(f'angle={angle} ', 'angle=67 '), ('dir_x=', 'wrong='),
                                  ('flight_out=0', 'flight_out=1'), ('flight_mm=7.8125', 'flight_mm=7.814'),
                                  ('margin=12.5', 'margin=-0.001'), ('put_z=', 'bad_z='),
                                  (f'nearest={distance-100}',f'nearest={distance-1200}')]:
                self.assertTrue(check(data.replace(before, after))['problems'], before)
            if home:
                self.assertEqual(good['rear']['route']['home']['original'], 42)
                for before, after in [('SWRETURN done epoch=2','SWRETURN done epoch=1'),
                                      ('SWRETURN start','SWRETURN missing'),('origin_x=0','origin_x=60000'),
                                      ('SWBACK s=0 half=261220 retained=42 original=42',
                                       'SWBACK s=0 half=261220 retained=42 original=43'),
                                      ('SWRETURN done', 'PERFCOMBAT frames=1 rounds_player=1\nSWRETURN done'),
                                      ('gap=0\nSWRUN', 'gap=2000\nSWRUN')]:
                    self.assertTrue(check(data.replace(before, after))['problems'], before)
                self.assertTrue(tour.crossing_stats(data,False,distance,battle_engagement=True,
                                                    battle_angle=angle)['problems'])
        self.assertTrue(tour.crossing_stats(scenario(720000,0,False),False,720000,battle_engagement=True)['problems'])

    def test_synchronized_round_needs_same_identity_and_native_step(self):
        from streamworld_fringe_analyze import round_sync_stats
        sample = """SWRUN straight start engage=1 hit=0 return=1 roundsync=1
SWBACK observe ms=50000 hit=0 home=0
SWFLIGHT epoch=10 seen=5 inside=5 margin=5000
SWROUND planned epoch=10 attempt=1 elapsed_ms=800 age=2 life=90 team=3 damage=30 speed=520 separation=509920
SWROUND applied epoch=10 attempt=1 elapsed_ms=818 same=0 age=-1 life=0 travelled=0 damage=0 speed=0 projection_mm=0 crossed=0
SWPRECISION epoch=10 measured=746 moved=1 lost=0
SWORIGIN epoch=10 from=(256000,0) to=(254976,0) flight_checked=0 flight_out=0
SWFLIGHT epoch=11 seen=9 inside=8 margin=4200
SWROUND planned epoch=11 attempt=2 elapsed_ms=1900 age=2 life=120 team=3 damage=30 speed=490 separation=509940
SWROUND applied epoch=11 attempt=2 elapsed_ms=1916 same=1 age=3 life=120 travelled=8.2 damage=29 speed=490 projection_mm=6.1 crossed=1
SWPRECISION epoch=11 measured=746 moved=1 lost=0
SWORIGIN epoch=11 from=(254976,0) to=(254976,1024) flight_checked=6 flight_out=0
SWROUND resumed epoch=11 attempt=2 elapsed_ms=1932 same=1 age=4 life=120 travelled=8.1 damage=29 speed=489 verified=1
SWLAND raw=1 pool=1"""
        def verify(data):
            problems = []
            report = round_sync_stats(data.splitlines(), 510000, problems)
            return problems, report
        issues, report = verify(sample)
        self.assertFalse(issues)
        self.assertEqual(report['verified'],1)
        self.assertEqual(len(report['applied']),2)
        self.assertEqual(report['applied'][0]['same'],0)
        for before, after in [('roundsync=1','roundsync=0'),('hit=0','hit=1'),('separation=509940','separation=430000'),
                              ('elapsed_ms=1900','elapsed_ms=48500'),('elapsed_ms=1916','elapsed_ms=1800'),
                              ('same=1 age=3','same=0 age=3'),('same=1 age=4','same=0 age=4'),
                              ('age=4 life=120','age=3 life=120'),('age=4 life=120','age=4 life=88'),
                              ('travelled=8.1','travelled=0'),('resumed epoch=11','resumed epoch=9'),
                              ('verified=1','verified=0'),('to=(254976,1024)','to=(254976,2048)'),
                              ('SWROUND resumed','unrecognized'),('flight_checked=6','flight_checked=0'),
                              ('inside=8','inside=0'),('projection_mm=6.1','projection_mm=8.5')]:
            self.assertTrue(verify(sample.replace(before,after))[0], before)

    def test_seam_shares_one_dig_even_when_only_the_spare_is_live(self):
        log = """SWRUN straight start projectiles=1 seam=1 hit=0
SWSEAM before index=0 west_body=100 lift=250.00381 primary=1 reserve=1 pool=1 gap=0.000
SWSEAM before index=1 west_body=101 lift=250.00381 primary=0 reserve=1 pool=1 gap=0.000
SWDIG seq=6 blast=1
SWDIG seq=7 blast=1
SWSEAM settled index=0 events=1 seq=6 pool=1 cut=0.55 gap=0.001
SWSEAM settled index=1 events=1 seq=7 pool=1 cut=0.51 gap=0.001
SWSEAM return index=0 events=1 seq=6 old=100 new=500 pool=1 gap=0.001
SWSEAM return index=1 events=1 seq=7 old=101 new=501 pool=1 gap=0.001"""
        def problems(rows):
            errors = []
            seam_floor_stats(rows.splitlines(), {'settled': [{'seq': 6}, {'seq': 7}]}, errors)
            return errors
        self.assertFalse(problems(log))
        self.assertFalse(problems(log.replace('lift=250.', 'lift=-250.')))
        for good, bad in [('SWDIG seq=7 blast=1', 'SWDIG seq=7 far=1'), ('SWDIG seq=6 blast=1', 'SWDIG seq=6 blast=1\nSWDIG seq=6 blast=1'),
                          ('lift=250.00381', 'lift=0'), ('primary=0', 'primary=1'), ('events=1 seq=7', 'events=1 seq=8'),
                          ('new=500', 'new=100'), ('cut=0.55', 'cut=0')]:
            self.assertTrue(problems(log.replace(good,bad)), good)

    def test_native_projectiles_handle_each_site_once_and_revisit_both(self):
        log = """SWRUN straight start projectiles=1 hit=0 engage=0
SWPAIR armed slots=95 live=1 absent=1 empty=2 epoch=0
SWPAIR fired index=0 live=1 owner=1 radius=12
SWPAIR fired index=1 live=0 owner=1 radius=12
SWPAIR path index=0 live=1 age=2
SWPAIR path index=1 live=0 age=2
SWPAIR takeover index=1 live=0 queued=1 due=0.0 captures=1
SWPAIR settled index=0 captures=0 events=1 seq=33 before=7 after=4
SWPAIR settled index=1 captures=1 events=1 seq=34 before=61 after=58
SWPAIR unloaded count=2 epoch=0
SWPAIR return index=0 epoch=1 events=1 seq=33 ray=4.001 surface=4 expected=4 pool=1 support=1 away=0.2
SWPAIR return index=1 epoch=1 events=1 seq=34 ray=58.001 surface=58 expected=58 pool=1 support=1 away=0.2
SWPAIR done shots=2 native=1 recovered=1 reentered=2"""
        def problems(s):
            errors = []
            projectile_floor_stats(s.splitlines(), errors)
            return errors
        self.assertFalse(problems(log))
        for key, bad in [('takeover index=1', 'takeover index=0'), ('captures=0', 'captures=1'),
                         ('seq=34', 'seq=33'), ('events=1', 'events=2'), ('unloaded count=2', 'unloaded count=1'),
                         ('owner=1', 'owner=0'), ('ray=58.001', 'ray=58.3'), ('support=1', 'support=0'),
                         ('epoch=1', 'epoch=0'), ('path index=1 live=0', 'path index=1 live=1')]:
            self.assertTrue(problems(log.replace(key,bad)), key)

    def test_overflow_requires_the_real_floor_capacity_and_edited_reload(self):
        log = """SWRUN straight start reserve=0 pressure=1 hit=0
SWPRESSURE start synthetic=160 primary=95 held=95 unmet=160 epoch=0
SWPRESSURE ready verified=160 gap=0.001 first=2123 second=2000
SWPRESSURE shifted epoch=1 verified=160 gap=0.002 edited=2
SWPRESSURE promoted old=2123 new=1320565 gap=0.001
SWPRESSURE drained retired=160 remaining=0
SWPRESSURE returned old=2000 new=16779216 gap=0.002 edit_retained=1
SWPRESSURE done retired=161 remaining=0"""
        def problems(data):
            errors = []
            pressure_floor_stats(data.splitlines(), errors)
            return errors
        self.assertFalse(problems(log))
        for key, bad in [('primary=95', 'primary=100'), ('unmet=160', 'unmet=159'),
                         ('verified=160', 'verified=158'), ('edited=2', 'edited=1'), ('shifted epoch=1', 'shifted epoch=0'),
                         ('gap=0.001', 'gap=0.03'), ('old=2123', 'old=1'), ('new=16779216', 'new=2000'),
                         ('remaining=0', 'remaining=1'), ('edit_retained=1', 'edit_retained=0'),
                         ('SWPRESSURE drained', 'drained')]:
            self.assertTrue(problems(log.replace(key,bad)), key)

    def test_independent_floor_requires_verified_contacts_and_retirement(self):
        log = """SWRUN straight start reserve=1 hit=0
SWRESERVE made body=16777473 source=8 material=12 quality=0 filter=17 distinct=1
SWRESERVE made body=16777474 source=8 material=12 quality=0 filter=17 distinct=1
SWRESERVE ready epoch=0 first=16777473 second=16777474 gap_a=0.001 gap_b=0.000
SWRESERVE shifted epoch=1 first=16777473 second=16777474 gap_a=0.001 gap_b=0.002
SWRESERVE done epoch=1 first=16777473 second=16777474 retired=2"""
        def problems(data):
            errors = []
            reserve_floor_stats(data.splitlines(), errors)
            return errors
        self.assertFalse(problems(log))
        for key, bad in [('distinct=1', 'distinct=0'), ('quality=0', 'quality=255'),
                         ('filter=17', 'filter=6'), ('body=16777474', 'body=16777473'),
                         ('first=16777473', 'first=257'), ('gap_b=0.002', 'gap_b=0.2'),
                         ('shifted epoch=1', 'shifted epoch=0'), ('retired=2', 'retired=1')]:
            self.assertTrue(problems(log.replace(key, bad)), key)

    def test_underground_is_not_a_failed_surface_map(self):
        cave = dict(map='IG_CAVE604_2', profile=dict(kind=5))
        text = ('STREAMWORLD underground IG_CAVE604_2: original cave collision, navigation and volumes\n'
                'STREAMWORLD map IG_CAVE604_2: no IG_CAVE604_2.STREAM: not streamed\n'
                'TERRAINDIG map IG_CAVE604_2: 1 FMB pieces\n' + AIR)
        self.assertTrue(ready(text, cave['map'], True))
        self.assertEqual(analyze(text, cave)['problems'], [])
        self.assertTrue(analyze(text + '\n' + BIND, cave)['problems'])

    def test_real_place_and_original_range(self):
        target = dict(map='AF_STREAM_RANGE', pool=100, ring=25)
        text = SHARED.replace('NW_DANTI01', target['map'])
        self.assertEqual(analyze(text, target)['problems'], [])
        target['map'] = 'AF_PLACE_SHINJUKU'
        text = text.replace('AF_STREAM_RANGE', target['map']).replace(', room data', ', a real place on site chiyoda, room data')
        self.assertTrue(analyze(text, target)['problems'])
        text += "\nSTREAMWORLD place shinjuku: site chiyoda's heights and cover read in 50 ms"
        self.assertEqual(analyze(text, target)['problems'], [])


if __name__ == '__main__':
    unittest.main()
