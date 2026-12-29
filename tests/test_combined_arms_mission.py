"""Offline checks for tools/combined_arms_mission.py and its RANGE mission pack registration."""
from __future__ import annotations

import re
import unittest
from unittest.mock import patch

import combined_arms_mission as ca
import gen
import formations as order
import make_edf5_campaign as packs
import rmpa_legacy
import steel_tide
import steel_airfield


class CombinedArmsMissionTest(unittest.TestCase):
    def test_preview_native_passes_match_the_release(self):
        import steel_preview as p
        flags = ['NativeLayer12=1','NativeFXAA12=1','NativeAO12=1','NativeLighting12=1']
        paths = {name:dict(native=1,fallback=0,proof=1,approved=1,generation=2)
                 for name in ('alpha','history','filter','fxaa','shadow')}
        proofs = {name:[dict(generation=2,bytes=16,changed=1)] for name in paths}
        audit = dict(verified=True,problems=[],paths=paths,proofs=proofs)
        receipt = dict(passes=audit,sha256='A',land_sha256='B')
        info = dict(files={p.PLUGINS[0]:'A',p.PLUGINS[2]:'B'},graphics_test=receipt,
                    tested_config=[*p.DX12,*flags,'Debug=1','FrameRateCap=1','PerfCombat=1'])
        self.assertEqual(p.tested_graphics(info),(*p.DX12,*flags))
        for key in ('sha256','land_sha256'):
            self.assertEqual(p.tested_graphics(dict(info,graphics_test=dict(receipt,**{key:'another'}))),p.DX12)
        audit['verified'] = False
        self.assertEqual(p.tested_graphics(info),p.DX12)
        audit['verified'] = True
        paths['history']['fallback']=1
        proofs['shadow'][0]['generation']=1
        paths['filter']['native']=0
        self.assertEqual(p.tested_graphics(info),(*p.DX12,flags[1]))
        proofs['fxaa'][0]['changed']=0
        self.assertEqual(p.tested_graphics(info),p.DX12)

    def test_present_requires_both_displays_from_the_delivered_pair(self):
        import steel_preview as p
        files = {p.PLUGINS[0]: 'a', p.PLUGINS[2]: 'b'}
        def check(tank, infantry):
            return p.verified_hud(dict(files=files, hud_layouts=dict(tank=tank, infantry=infantry)))
        frames = [dict(visible=True, sha256=str(i), radar=290, armour=145, weapon=120, reticle=92)
                  for i in range(3)]
        tank = dict(layout='tank', verified=True, direct=True, problems=[], frames=frames, sha256='a',
                    land_sha256='b', log_sha256='tank')
        infantry = dict(tank, layout='infantry', log_sha256='infantry')
        self.assertTrue(check(tank, infantry))
        self.assertFalse(check(tank, tank))
        for change in (dict(layout='tank'), dict(sha256='stale'), dict(land_sha256='stale'),
                       dict(frames=[frames[0]]*3), dict(log_sha256='tank'), dict(direct=False),
                       dict(frames=frames + [dict(visible=False)]),
                       dict(frames=[dict(row, reticle=15) for row in frames])):
            self.assertFalse(check(tank, dict(infantry, **change)))

    def test_preview_checks_combined_release(self):
        import steel_preview as p
        states=['slots','air','advance','view']
        flags=['NativeCompute12=1','NativeLeaf12=1','NativeMesh12=1','NativeFieldColor12=1','NativeCluster12=1']
        deps=['NativeField12=1','NativeFieldShadow12=1','NativeFieldMulti12=1','NativePostShared12=1']
        ready=dict(verified=True,problems=[])
        compute=dict(ready,native_stages=list(states),fallback=0,mismatches=0)
        foliage=dict(ready,paths={'billboard':dict(fallback=0,native=208)})
        geometry=dict(field=dict(ready,last=dict(draws=2)),models=ready,colour=dict(ready,merged_reports=1))
        clusters=dict(ready,complete=True,fallback=0)
        receipt=dict(passes=ready,sha256='A',land_sha256='B',compute=compute,foliage=foliage,
                     geometry=geometry,clusters=clusters)
        info=dict(files={p.PLUGINS[0]:'A',p.PLUGINS[2]:'B'},graphics_test=receipt,verified_shared_depth=True,
                  tested_config=[*p.DX12,*flags,*deps,'NativePlant12=1','PerfProbe=1'])
        self.assertEqual(set(p.tested_graphics(info)),set((*p.DX12,*flags,*deps)))
        compute['native_stages'].remove('air')
        foliage['paths']['billboard']['fallback']=1
        clusters['complete']=False
        geometry['colour']['merged_reports']=0
        self.assertEqual(set(p.tested_graphics(info)),set((*p.DX12,*deps)))
        geometry['colour']['merged_reports']=1
        info['verified_shared_depth']=False
        self.assertFalse(set(p.tested_graphics(info)).intersection(flags))

    def test_preview_only_places_checked_files_and_restores_after_error(self):
        import hashlib
        import json
        from pathlib import Path
        import tempfile
        import zipfile
        import steel_preview as preview
        with tempfile.TemporaryDirectory() as temp, patch('drive.game_pids', return_value=[]):
            tested = dict(tested_config=['Debug=1','FrameRateCap=999','NativeFieldShadow12=1',
                                         *preview.DX12,'NativeRayPack12=1\nPerfProbe=2'])
            self.assertEqual(preview.tested_graphics(tested), (*preview.DX12,'NativeFieldShadow12=1'))
            shared = dict(tested_config=[*preview.DX12, 'NativeField12=1', 'NativeFieldShadow12=1',
                                         'NativeFieldMulti12=1', 'NativePostShared12=1', 'NativeScars12=1'])
            for value in (None, False, 1, 'true'):
                guarded = preview.tested_graphics(dict(shared, verified_shared_depth=value))
                self.assertIn('NativeField12=0',guarded)
                self.assertIn('NativeFieldShadow12=0',guarded)
                self.assertIn('NativeScars12=0',guarded)
                self.assertNotIn('NativeField12=1',guarded)
            self.assertIn('NativeField12=1',preview.tested_graphics(dict(shared, verified_shared_depth=True)))
            with self.assertRaises(ValueError):
                preview.tested_graphics({'tested_config':['NativePresent12=1']})
            game = Path(temp)
            (game/'EDF.dll').write_bytes(b'matched')
            mods = game/'Mods'
            (mods/'Plugins').mkdir(parents=True)
            (mods/'MAP').mkdir()
            (mods/preview.MAP).write_bytes(b'map')
            (mods/preview.INI).write_bytes(b'[VehicleCrew]\r\nEnabled=1\r\n')
            (mods/preview.PLUGINS[0]).write_bytes(b'daily')
            before = {p:p.read_bytes() for p in mods.rglob('*') if p.is_file()}
            files = {p:p.encode() for p in preview.PLUGINS}
            bundle = game/'test.zip'
            info = dict(version=1, engine=preview.digest(game/'EDF.dll'), tested_map=preview.digest(mods/preview.MAP),
                        files={p:hashlib.sha256(data).hexdigest() for p,data in files.items()})
            with zipfile.ZipFile(bundle,'w') as z:
                z.writestr('candidate.json', json.dumps(info))
                for name,data in files.items():
                    z.writestr(name, data)
            meta, loaded = preview.archive_parts(bundle,game)
            self.assertEqual(files, loaded)
            preview.prepare(mods,meta,loaded,preview.DX12)
            with self.assertRaisesRegex(RuntimeError,'interrupted launch'):
                with preview.session(str(game),loaded):
                    for rel,data in loaded.items():
                        self.assertEqual((mods/rel).read_bytes(),data)
                    self.assertFalse((mods/'Plugins/EDF6Autopilot.dll').exists())
                    raise RuntimeError('interrupted launch')
            self.assertEqual(before, {p:p.read_bytes() for p in mods.rglob('*') if p.is_file()})
            with self.assertRaises(RuntimeError):
                with preview.session(str(game),{'../unsafe':b'bad'}):
                    self.fail()
            (game/'EDF.dll').write_bytes(b'other')
            with self.assertRaises(ValueError):
                preview.archive_parts(bundle,game)

    def test_fixed_start_does_not_wait_through_battle(self):
        import perfrun
        for fixed in (True, False):
            marks = {}
            with patch('drive.game_pids', return_value=[1]), patch('perfrun.time.sleep'), \
                    patch('perfrun.wait_quiet', return_value=180) as quiet, \
                    patch('perfrun.subprocess.Popen', side_effect=RuntimeError('stop before sampling')):
                perfrun.sample('.', 12, 218, 0, 3, marks, fixed_start=fixed)
            self.assertEqual(marks['quiet_wait'], 0 if fixed else 180)
            self.assertEqual(quiet.call_count, 0 if fixed else 1)
            self.assertIn('stop before sampling', marks['error'])

    def test_load_separates_game_from_machine(self):
        import tempfile
        from pathlib import Path
        from combined_bench import record_load

        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder)
            run = dict(machine={'busy_cores': 8.56}, windows={'cpu': [200, 300]})
            record_load(out, run)
            self.assertEqual(run['machine'], {'busy_cores': 8.56})
            (out/'cpu.txt').write_text('C 12 52000\nC total 232000\n')
            (out/'autopilot.log').write_text('machine ram free 5170 / 65156\nmachine ram free 1119 / 65156\n')
            record_load(out, run)
            self.assertEqual(run['machine'], dict(busy_cores=8.56, game_cores=2.32,
                                                  other_cores=6.24, run_min_free_mb=1119))

    def test_commit_pressure_between_driver_samples(self):
        import tempfile
        from pathlib import Path
        from combined_bench import memory_context

        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder)
            self.assertEqual(memory_context(out), {})
            (out/'autopilot.log').write_text(
                '[  0.1 s] MEM load commit 10 MB (peak 10) ram 21 MB | machine ram free 8279 / 65156, commit free 11363 / 119471\n'
                '[ 95.1 s] MEM tick commit 14511 MB (peak 16736) ram 3010 MB | machine ram free 3402 / 65156, commit free 337 / 127763\n')
            (out/'vehiclecrew.log').write_text(
                '[23:14:25.038] MEMORY streamworld laid: the game 11934 MB committed (peak 11934), 4780 MB in RAM; '
                'the machine 4034 of 65156 MB RAM free, 266 of 121570 MB commit free\n'
                'partial log: commit free 0 / 0\n')
            self.assertEqual(memory_context(out), dict(game_peak_commit_mb=16736, run_min_free_mb=3402,
                             run_min_commit_free_mb=266, run_min_commit_limit_mb=119471, run_max_commit_limit_mb=127763))
            (out/'autopilot.log').write_text('machine ram free 99 / 400, commit free 0 / 800\n')
            self.assertEqual(memory_context(out)['run_min_commit_free_mb'], 0)

    def test_170_budget_uses_raw_intervals(self):
        from pathlib import Path
        import json
        import tempfile
        import time
        from combined_bench import summarize170

        with tempfile.TemporaryDirectory() as folder:
            out = Path(folder)
            start = time.mktime((2026, 12, 13, 23, 59, 57, 0, 0, -1))
            (out/'run.json').write_text(json.dumps(dict(deployed=start-20, windows={'cpu': [start, start+11]})))
            def row(t, ms=5000, late=8):
                return (f'[{t}] PERF170 frames=850 late={late} elapsed_ms={ms} stepped=300 '
                        'late_stepped=6 stepped_ms=2000 catchup=2 max=10.43\n')
            log = out/'vehiclecrew.log'
            def hud(t, frames, steps):
                return (f'[{t}] PERFHUD frames={frames} steps={steps} calls 1/1/1/1/1/1/1 '
                        'ms 1.0/2.0/3.0/4.0/5.0/10.0/20.0\n')
            log.write_text(hud('23:59:56.000', 100, 100) + row('23:59:57.500') + hud('23:59:58.000', 10, 2) +
                           row('00:00:02.500') + hud('00:00:04.000', 20, 4) + row('00:00:07.500', 5000.001) +
                           row('00:00:12.500'))
            result = summarize170(out)
            self.assertEqual(result['periods'], 2)
            self.assertEqual(result['passed_periods'], 1)  # second period rounds to 170 but falls short
            self.assertEqual(result['stepped_missed_pct'], 2.0)
            self.assertEqual(result['render_only_missed_pct'], 0.36)
            self.assertEqual(result['catchup_frames'], 4)
            phase, = json.loads((out/'budget170.json').read_text())['phases']
            self.assertEqual(phase['fps'], result['fps'])
            self.assertEqual(phase['passed_periods'], 1)
            main = phase['main_thread']
            self.assertEqual((main['steps'], main['frames']), (6, 30))
            self.assertEqual((main['step_ms'], main['recording_ms']), (5, 2))
            self.assertEqual(main['projected_ms_per_second_at_170'], 639.7)
            log.write_text(row('23:59:57.500') + row('00:00:02.500', late=9))
            self.assertEqual(summarize170(out)['passed_periods'], 0)
            log.write_text(row('23:59:57.500') + row('00:00:02.500', late=3))
            with self.assertRaises(ValueError):
                summarize170(out)
            log.write_text('[00:00:02.500] PERF90 frames=850 late=0\n')
            self.assertIsNone(summarize170(out))

    def test_actual_resolution_is_checked_without_using_the_ini_as_evidence(self):
        import argparse
        from combined_bench import launch_surface, parse_surface
        expected = parse_surface('3840x2160x8')
        source = '[00:00:00.050] PRESENT12 direct 3840x2160 source_samples=8 format=28 status=00000000 active\n'
        swap = '[00:00:00.100] PERF RENDER swap chain 3840x2160 60/1 Hz, 2 buffers, samples 1\n'
        launch_surface(source+swap,expected)
        launch_surface(swap.replace('samples 1','samples 8'),expected)
        for wrong in ('', swap, source, source.replace('samples=8','samples=4')+swap,
                      (source+swap).replace('3840x2160','1920x1080'),source+swap.replace('2160','1080'),
                      source+swap+source.replace('3840','1920')):
            with self.assertRaises(RuntimeError):
                launch_surface(wrong,expected)
        for wrong in ('3840x2160','3840x2160x0','3840x2160x3','0x0x8'):
            with self.assertRaises(argparse.ArgumentTypeError):
                parse_surface(wrong)

    def test_160_qpc_windows_and_independent_msaa_checks(self):
        from pathlib import Path
        import json
        import tempfile
        from combined_bench import summarize160, compare_msaa, compare_terrain

        with tempfile.TemporaryDirectory() as temp:
            def make(samples):
                out = Path(temp)/str(samples)
                out.mkdir()
                run = dict(deployed=100, start_tod=86398, windows={'cpu': [125, 136]}, warm=25,
                           requested_s=11, requested_msaa=samples, ini=[f'PerfMsaa={samples}'], sha256='crew',
                           plugins={'Plugins/EDF6VehicleCrew.dll': 'crew'}, scenario='range:8', drive_rc=0,
                           unrestored=[], content_sha256='content', setup_sha256='profile', map_sha256='map',
                           mission_sha256='mission', points_sha256='points', shots=False, presentmon_enabled=False,
                           autopilot_sha256='pilot', engine_sha256='engine')
                (out/'run.json').write_text(json.dumps(run))
                log = out/'vehiclecrew.log'

                def row(t, seq):
                    return '\n'.join(f'[{t}] {body}' for body in [
                        'PERF170 frames=800 late=800 elapsed_ms=5000 stepped=300 late_stepped=300 stepped_ms=1950 catchup=0 max=7.00',
                        'PERF160 frames=800 late=8 ticks=50000000 hz=10000000 stepped=300 late_stepped=6 '
                        f'stepped_ticks=19500000 steps=300 catchup=0 max_ticks=70000 crossed=5/2/1 period={seq}',
                        'PERF OBJECTS enemies 123, player team 1, friends 210',
                        'PERF FRAME 800 frames split, 500 without a step: a frame input 0.10, app 0.20, draw 0.80 '
                        '(umbra resolve 0.00), steps 1.50 (4.00 a step), fence wait 1.23, present command 0.011, tail 2.41 ms',
                        'PERF PARTICLE 800 frames: 900 updates (1.1/frame, peak 5/step), 900 ran, 0 skipped (0.0%), 0 emitters capped',
                        f'PERF PRESENT160 period={seq} presents=800 gaps=800 late=16 gap_ticks=50000000 max_ticks=90000 '
                        'paired=800 own_ticks=32000000 prev2_ticks=120000000 dropped=0',
                        'PERF LATENCY presents=800 gaps=800 gap_p95=7.2 gap_p99=8.9 paired=800 own_p95=8.6 dropped=0'])
                source = '\n'.join([f'[23:59:30.000] PERF RENDER swap chain 3840x2160 60/1 Hz, 1 buffer(s), swap effect 0, flags 0x2, windowed 1, samples {samples}',
                                    f'[23:59:31.000] PERF MSAA requested={samples} original=8 actual={samples} quality=4294967295',
                                    row('23:59:58.500', 11),
                                    '[00:00:00.000] PERFHUD frames=10 steps=4 calls 1/1/1/1/1/1/1 ms 1/2/3/4/10/10/20',
                                    row('00:00:03.500', 12), row('00:00:08.500', 13), row('00:00:13.500', 14)])
                log.write_text(source)
                return out, run, log, source

            dx, settings, logfile, text = make(1)
            settings.update(requested_msaa=None, ini=['NativePresent12=1'])
            (dx/'run.json').write_text(json.dumps(settings))
            text = text.replace('PERF MSAA requested=1 original=8 actual=1 quality=4294967295',
                                'PRESENT12 direct 3840x2160 source_samples=8 format=28 status=00000000 active')
            text += '\n[00:00:08.600] PRESENT12 direct frames=600 ring_waits=3'
            logfile.write_text(text)
            score = summarize160(dx)
            self.assertTrue(score['native_present12'] and score['valid'])
            self.assertEqual(score['surface'], (3840,2160,8))
            self.assertEqual(score['swap_surface'], (3840,2160,1))
            (dx/'run.json').write_text(json.dumps(dict(settings,measure_surface='3840x2160x8')))
            self.assertFalse(summarize160(dx)['valid'], 'explicit 4K request without device and viewport evidence')
            (dx/'run.json').write_text(json.dumps(settings))
            for bad in (text.replace('frames=600 ring_waits=3','inactive'),
                        text.replace('source_samples=8','source_samples=0'),
                        text.replace('direct 3840','direct 1920'),
                        text.replace('samples 1', 'samples 8'),
                        text+'\n[00:00:08.590] PERF SURFACE refused reason=layout-or-world',
                        text+'\n[00:00:08.600] PRESENT12 submission failed hr=887a0005'):
                logfile.write_text(bad)
                self.assertFalse(summarize160(dx)['valid'])
            (dx/'run.json').write_text(json.dumps(dict(settings,ini=['NativePresent12=1','NativePost12=1'])))
            start = '\n[00:00:01.000] RENDER DX12 post full frames=1 native=1 fallback=0 dispatches=15 scratch=1920x1080 fmt=10/10 status=active hr=00000000'
            post = start.replace('frames=1 native=1', 'frames=600 native=600').replace('01.000', '07.000')
            logfile.write_text(text + start + post)
            observed = summarize160(dx)
            self.assertTrue(observed['native_post12'] and observed['valid'])
            self.assertEqual(observed['post12']['full']['native'],600)
            for bad in ('', post.replace('native=600', 'native=5'), post.replace('dispatches=15', 'dispatches=1'),
                        post.replace('hr=00000000', 'hr=80070057'),post + start,
                        post.replace('native=600 fallback=0','native=599 fallback=1')):
                logfile.write_text(text + bad)
                self.assertFalse(summarize160(dx)['valid'])
            (dx/'run.json').write_text(json.dumps(dict(settings,ini=['NativePresent12=1','NativePost12=1','NativePostShared12=1'])))
            for counters, passed in [('1/1/4',True),('1/1/3',False),('0/1/4',False),('1/0/4',False)]:
                logfile.write_text(text + start + ' direct=1/1/4' + post + ' direct=' + counters)
                score = summarize160(dx)
                self.assertEqual(score['valid'],passed)
                self.assertEqual(score['post_shared_observed'],passed)
            end = ' direct=1/1/0 draws=1 privateScratch=4 scratchBytes=53913600 extent=3840x2160'
            rtv = post.replace('dispatches=15','dispatches=14')+end
            plain = rtv.replace('post full','post plain').replace('dispatches=14','dispatches=0').replace(
                '1920x1080','0x0').replace('privateScratch=4 scratchBytes=53913600','privateScratch=0 scratchBytes=0')
            logfile.write_text(text+rtv+plain)
            score = summarize160(dx)
            self.assertTrue(score['valid'] and score['post_shared_observed'], score['issues'])
            self.assertEqual(score['post12']['full']['scratch_bytes'],53913600)
            self.assertEqual(score['post12']['plain']['dispatches'],0)
            for bad in (rtv.replace('1/1/0','1/1/4'),rtv.replace('draws=1','draws=0'),
                        rtv.replace('dispatches=14','dispatches=15'),rtv.replace('53913600','53913601'),
                        rtv.replace('privateScratch=4','privateScratch=3'),rtv.replace('3840x2160','0x2160'),
                        rtv+plain.replace('dispatches=0','dispatches=1')):
                logfile.write_text(text+bad)
                self.assertFalse(summarize160(dx)['valid'])
            for setting, kind in [('NativeField12','native'), ('NativeFieldShadow12','shadow')]:
                (dx/'run.json').write_text(json.dumps(dict(settings,ini=['NativePresent12=1',setting+'=1'])))
                field = f'\n[00:00:01.060] FIELD12 {kind} attempts=3 submitted=2 fallback=1 totalDraws=128 totalIndices=393216 status=active'
                logfile.write_text(text + field)
                self.assertEqual(summarize160(dx)['field12'][kind]['submitted'],2)
                self.assertTrue(summarize160(dx)['valid'])
                full_field = text+field+' totalDirect=2 seenDraws=512 seenIndices=786432'
                logfile.write_text(full_field)
                self.assertEqual(summarize160(dx)['field12'][kind]['draw_share_pct'],25.0)
                self.assertEqual(summarize160(dx)['field12'][kind]['index_share_pct'],50.0)
                private = (full_field.replace('totalDirect=2','totalDirect=0')+
                           ' pairedDepth=1 totalPaired=2 depthCopies=2 depthBytes=66355200 totalDepthBytes=132710400')
                logfile.write_text(private)
                result = summarize160(dx)
                self.assertTrue(result['valid'])
                self.assertEqual(result['field12'][kind]['depth_copy_bytes'],132710400)
                for bad in ('totalDirect=1','totalPaired=3','totalDepthBytes=0','depthCopies=4','depthBytes=5'):
                    logfile.write_text(private+' '+bad)
                    self.assertFalse(summarize160(dx)['valid'])
                for invalid in ('seenDraws=0', 'seenIndices=16', 'totalDirect=3'):
                    logfile.write_text(full_field+' '+invalid)
                    self.assertFalse(summarize160(dx)['valid'])
                for bad in ('',field+field,field.replace('submitted=2','submitted=3'),field.replace('Draws=128','Draws=0')):
                    logfile.write_text(text + bad)
                    self.assertFalse(summarize160(dx)['valid'])
            # A grouped model batch is native terrain evidence only when
            # both independent numerators and their real denominators exist.
            (dx/'run.json').write_text(json.dumps(dict(settings,ini=['NativePresent12=1'],expected_surface=[11,22,8])))
            logfile.write_text(text)
            self.assertIn('measured render surface differs from the requested profile',summarize160(dx)['issues'])
            active = dict(settings,ini=['NativePresent12=1','NativeField12=1','NativeFieldShadow12=1'],
                          mesh12_mode='joint',mesh12_clip='1',mesh12_dense=True)
            (dx/'run.json').write_text(json.dumps(active))
            init = '\n[00:00:01.030] MESH12 installed=1 verified=1 proof=0 main=1 shadow=1 grouping=1/1 joint=1 clip=1 focus=0 dense=1'
            sample = ('\n[00:00:01.040] MESH12 submitted pass=0 view=4 count=4 indices=20 field=1 model=3 '
                      'directDepth=0 copiedDepth=1 cutouts=1 textures=1'
                      '\n[00:00:01.060] MESH12 coverage pass=0 views=120 models=40 seenDraws=40 seenIndices=1000 '
                      'accepted=3 batches=1 native=3 nativeIndices=15 replayed=0 refused=0 tests=0 exact=0 proof=0 '
                      'fieldSeen=30 fieldIndices=400 fieldAccepted=1 fieldNative=1 fieldNativeIndices=5 '
                      'mixed=1 mixedExact=0 fieldReplayed=0 cutouts=1 cutoutNative=1 cutoutExact=0 textures=1')
            native = text+init+sample+sample.replace('pass=0','pass=3')
            logfile.write_text(native)
            result = summarize160(dx)
            self.assertTrue(result['valid'],result['issues'])
            self.assertEqual(result['mesh12']['passes']['3']['fieldNative'],1)
            self.assertFalse(result['field12'])
            for bad in (text, text+init+sample,native.replace('dense=1','dense=0'),
                        native.replace('fieldNative=1','fieldNative=0'),native.replace('cutoutNative=1','cutoutNative=0'),
                        native.replace('copiedDepth=1','copiedDepth=0')):
                logfile.write_text(bad)
                self.assertFalse(summarize160(dx)['valid'])
            (dx/'run.json').write_text(json.dumps(dict(settings,ini=['NativePresent12=1','NativeFieldColor12=1'])))
            logfile.write_text(text)
            self.assertFalse(summarize160(dx)['valid'])
            import stage_steel_primer
            primer = {k:dict(source_sha256='a'*64,candidate_sha256='b'*64) for k in stage_steel_primer.FILES}
            logfile.write_text(text)
            (dx/'run.json').write_text(json.dumps(dict(settings,primer_pose=primer)))
            self.assertTrue(summarize160(dx)['valid'])
            rig = stage_steel_primer.FRAME_RIG
            primer[rig] = dict(source_sha256=None,candidate_sha256='c'*64)
            for framed in (False, True):
                (dx/'run.json').write_text(json.dumps(dict(settings,primer_pose=primer,primer_frame=framed)))
                self.assertEqual(summarize160(dx)['valid'],framed)
            native = ('\n[00:00:01.110] PERF PRIMERDEATH owner=1234 mark=7031 kind=centipede parts=8 bodies=A,B,C,D,E,F,1,2'
                      '\n[00:00:01.110] PERF PRIMERMOTION owner=1234 mark=7031 first_body=A age=0 live=FF lookahead=0.5000\n')
            filed = dict(settings,primer_pose=primer,primer_frame=True,primer_lookahead=True)
            (dx/'run.json').write_text(json.dumps(filed))
            for invalid in ('', native.replace('0.5000','0.0000'), native.replace('first_body=A','first_body=B'),
                            native.replace('live=FF','live=01'), native.replace('age=0','age=1')):
                logfile.write_text(text+invalid)
                self.assertFalse(summarize160(dx)['valid'])
            for distance,expected in ((1.,True),(.5,False),(True,False),(1.5,False),('1',False)):
                (dx/'run.json').write_text(json.dumps(dict(filed,primer_distance=distance)))
                logfile.write_text(text+native.replace('0.5000','1.0000'))
                self.assertEqual(summarize160(dx)['valid'],expected)
            logfile.write_text(text+native)
            for framed,lookahead,expected in ((True,True,True),(False,True,False),(True,1,False)):
                (dx/'run.json').write_text(json.dumps(dict(settings,primer_pose=primer,primer_frame=framed,
                                                          primer_lookahead=lookahead)))
                self.assertEqual(summarize160(dx)['valid'],expected)
            logfile.write_text(text)
            (dx/'run.json').write_text(json.dumps(dict(settings,primer_frame=True,primer_lookahead=True)))
            self.assertFalse(summarize160(dx)['valid'])
            primer[rig]['candidate_sha256']=None
            (dx/'run.json').write_text(json.dumps(dict(settings,primer_pose=primer,primer_frame=True)))
            self.assertFalse(summarize160(dx)['valid'])
            primer.pop(rig)
            primer.pop(next(iter(primer)))
            (dx/'run.json').write_text(json.dumps(dict(settings,primer_pose=primer)))
            self.assertFalse(summarize160(dx)['valid'])
            settings.update(shared_terrain=dict(source_sha256='source',candidate_sha256='temporary',
                                                slots=144, definitions=11, removed=['retired.fmb']),
                            map_sha256='temporary',installed_map_sha256='source')
            (dx/'run.json').write_text(json.dumps(settings))
            logfile.write_text(text)
            self.assertTrue(summarize160(dx)['valid'])
            for key, bad in [('slots', 143), ('source_sha256', 'other'), ('removed', []),
                             ('candidate_sha256', 'source'), ('definitions', 0)]:
                invalid = dict(settings, shared_terrain=dict(settings['shared_terrain'], **{key:bad}))
                (dx/'run.json').write_text(json.dumps(invalid))
                self.assertFalse(summarize160(dx)['valid'])
            ref = Path(temp)/'reference'
            ref.mkdir()
            (ref/'vehiclecrew.log').write_text(text)
            settings.update(nonmap_sha256='unchanged',machine={'game_peak_commit_mb':1024})
            settings['shared_terrain']['identical']={'retired.fmb':dict(source='kept.fmb',sha256='a'*64)}
            (dx/'run.json').write_text(json.dumps(settings))
            ref_settings = dict(settings, map_sha256='source',shared_terrain=None,machine={'game_peak_commit_mb':1536})
            (ref/'run.json').write_text(json.dumps(ref_settings))
            self.assertEqual(compare_terrain(ref,dx)['saved_commit_mb'],512)
            self.assertEqual(compare_terrain(dx,ref)['saved_commit_mb'],512)
            for change in (dict(nonmap_sha256='different'),dict(map_sha256='unknown'),dict(plugins={}),dict(machine={})):
                (ref/'run.json').write_text(json.dumps(dict(ref_settings,**change)))
                with self.assertRaises(ValueError):
                    compare_terrain(dx,ref)
            settings['ini'].append('NativeCloud12=1')
            (dx/'run.json').write_text(json.dumps(settings))
            first = '\n[00:00:02.510] GPUFX CLOUD12 view=0 frames=1 raster=1 failed=0 last=active'
            group = '\n[00:00:07.511] GPUFX CLOUD12 view=0 frames=600 raster=600 failed=0 last=active'
            logfile.write_text(text + first + group)
            score = summarize160(dx)
            self.assertTrue(score['valid'] and score['native_cloud12'])
            self.assertEqual(score['cloud12']['raster'], 600)
            for cloud in ('', first, group.replace('raster=600', 'raster=599'),
                          group.replace('failed=0', 'failed=1'), first.replace('frames=1', 'frames=x') + group,
                          first.replace('raster=1 failed=0', 'raster=0 failed=1') + group):
                logfile.write_text(text + cloud)
                self.assertFalse(summarize160(dx)['valid'])
            msaa8, _, _, _ = make(8)
            msaa4, run, log, src = make(4)
            score = summarize160(msaa4)
            self.assertTrue(score['stable160'])
            self.assertEqual(score['slow_sim_periods'], [])
            self.assertFalse(score['full_speed_160'])  # Present still misses the budget.
            self.assertEqual((score['frames'], score['late'], score['passed_periods']), (1600, 16, 2))
            self.assertEqual((score['fps'], score['missed_pct']), (160., 1.))
            self.assertEqual(score['particles']['ran'], 1800)
            self.assertEqual(score['crossed'], dict(game=10, fence=4, tail=2, unknown=0))
            self.assertEqual(score['peak_objects']['enemies'], 123)
            self.assertEqual(score['cpu']['step_ms'], 4.)
            self.assertEqual(score['present']['own_ms'], 4.)
            self.assertEqual(score['present']['prev2_ms'], 15.)
            self.assertEqual(score['present']['passed_periods'], 0)
            self.assertEqual(score['present']['missed_pct'], 2.)
            report = json.loads((msaa4/'budget160.json').read_text())
            self.assertEqual(report['phases'][0]['main_thread']['projected_ms_per_second_at_160'], 779.7)
            self.assertEqual(report['windows'][1]['latency']['gap_p99'], 8.9)
            self.assertEqual(set(compare_msaa(msaa8, msaa4)), {4, 8})

            for key in ('mission_sha256', 'plugins', 'setup_sha256', 'map_sha256', 'points_sha256', 'shots', 'requested_s'):
                (msaa4/'run.json').write_text(json.dumps(dict(run, **{key: {**run['plugins'], 'extra': 'x'} if key == 'plugins' else 'x'})))
                with self.assertRaises(ValueError, msg=key):
                    compare_msaa(msaa8, msaa4)
            (msaa4/'run.json').write_text(json.dumps(run))
            # FPS rounds up to 160 but the exact integer threshold misses by one tick.
            log.write_text(src.replace(' ticks=50000000 hz=', ' ticks=50000001 hz='))
            self.assertEqual(summarize160(msaa4)['passed_periods'], 0)
            log.write_text(src.replace(' late=8 ticks=', ' late=9 ticks='))
            self.assertFalse(summarize160(msaa4)['stable160'])
            for new in (src.replace('actual=4', 'actual=8'), src.replace('original=8', 'original=4'),
                        src.replace('samples 4', 'samples 8'), src.replace('PERF MSAA ', 'PERF MISSING '),
                        src + '\n[00:00:09.100] PERF MSAA refused: swap chain and back buffer disagree',
                        src + '\n[00:00:09.001] PERF MSAA requested=4 original=8 actual=4 quality=1',
                        src.replace('PERF PRESENT160', 'PERF MISSING'), src.replace('dropped=0', 'dropped=1'),
                        src.replace('PERF OBJECTS', 'MISSING'), src.replace('period=13', 'period=14')):
                log.write_text(new)
                self.assertFalse(summarize160(msaa4)['valid'])
                with self.assertRaises(ValueError):
                    compare_msaa(msaa8, msaa4)
            for broken in (src.replace('late_stepped=6', 'late_stepped=10'), src.replace('900 ran', '800 ran'),
                           src.replace('ticks=50000000 hz=', 'ticks=1 hz=')):
                log.write_text(broken)
                with self.assertRaises(ValueError):
                    summarize160(msaa4)
            log.write_text('\n'.join(r for r in src.splitlines() if 'PERF170 ' in r))
            self.assertIsNone(summarize160(msaa4))   # never infer a pass from historical 170 Hz data alone

    def test_170_phase_boundaries_and_missing_scopes(self):
        from combined_bench import _phase_budgets
        rows = [dict(end_s=t, frames=100, ms=1000, late=1, catchup=0, passed=False)
                for t in (65, 142, 143, 205, 205.01)]
        rows[2].update(frames=400, ms=2000)
        phases = _phase_budgets(rows, [])
        self.assertEqual([p['periods'] for p in phases], [1, 1, 2, 1])
        self.assertEqual(phases[2]['fps'], 166.67)
        self.assertEqual(phases[2]['missed_pct'], 0.4)
        self.assertNotIn('main_thread', phases[2])

    def test_formations_and_waves(self):
        self.assertEqual(order.formation('排')[0].personnel, 40)
        self.assertEqual(order.formation('合成连')[0].personnel, 148)
        self.assertEqual(len(order.formation('合成营')), 3)
        self.assertEqual(len(order.formation('重装连')[0].vehicles), 14)
        self.assertEqual(order.formation('残部', 3)[0].personnel, 3)
        with self.assertRaises(ValueError):
            order.formation('残部', 9)
        groups = [(steel_tide.ANT, 1), (steel_tide.MARS, 5), (steel_tide.FROG, 2)]
        points = order.budget('标准')
        self.assertNotEqual(order.balance(order.formation('合成营'), points), order.balance(order.formation('残部'), points))
        counts = order.allocate('标准', groups)
        self.assertLessEqual(sum(n*order.THREAT[k] for n, (k, _) in zip(counts, groups)), points)
        self.assertTrue(all(1 <= n <= order.SWARM for n in counts))
        script = steel_tide.compile_battle(lambda x, z: 0.)[ca.SCRIPT].decode('utf-8-sig')
        self.assertNotIn('@', script)
        self.assertIn('pending0_3_column0 && Survivors(column0).Count() <= 6', script)
        self.assertIn('第1营-1连-第3排增援抵达', script)
        self.assertIn('int(GetDifficulty())', script)
        self.assertEqual(script.count('CreateEnemySquad('), 7)
        self.assertEqual(script.count('Patrol(CreateEnemyGroup'), 10)
        no_skills = steel_tide.compile_battle(lambda x, z: 0., heavy_squads=False, drone_screen=False, bee_patrol=False)
        self.assertNotIn(b'CreateEnemySquad(', no_skills[ca.SCRIPT])
        self.assertNotIn(b'Patrol(CreateEnemyGroup', no_skills[ca.SCRIPT])

    def test_steel_support(self):
        for wide in (False, True):
            script = steel_tide.compile_battle(lambda x, z: 0., wide)[ca.SCRIPT].decode('utf-8-sig')
            for key in ('dragonbig401', 'edf41_dragonsmall401', 'dragonsmall401', 'e604_radon'):
                self.assertIn(f'Preload("{steel_tide.asset(key)}", -1)', script)
            for kind in steel_tide.PRIMERS:
                self.assertRegex(script, rf'CreateFriend\("[^"]+", "{steel_tide.asset(kind)}", level, false\)')
            self.assertEqual(script.count('CreateEnemyGroup("veil'), 66)
            for i in range(3):
                self.assertEqual(script.count(f'Survivors(screen{i}).Count() < 17'), 9)
                self.assertIn(f'Battery(hull, 2, 8, screen{i}, salvoOffset)', script)
            self.assertEqual(script.count('PointAirStrike("bomb'), 216)
            self.assertEqual(script.count('CreateFriend("strike'), 18)
            self.assertEqual(script.count('CreateFriend("support'), 6)

    def test_steel_counterattacks(self):
        script = steel_tide.compile_battle(lambda x, z: 0.)[ca.SCRIPT].decode('utf-8-sig')
        for tag, kind in (('redwing', 'edf41_redsmalldragon'), ('lancer', steel_tide.LEADERS[steel_tide.FROG])):
            for wave in range(4):
                for lane in range(3):
                    self.assertIn(f'contacts += CreateEnemyGroup("{tag}{wave}_{lane}", 90.0f, '
                                  f'"{steel_tide.asset(kind)}", 6, level, true);', script)
        self.assertEqual(script.count('contacts += CreateEnemy("flank'), 6)
        self.assertEqual(script.count('contacts += CreateEnemy("rearguard'), 3)
        self.assertEqual(script.count('priority += citadel'), 5)

    def test_steel_support_restores_profile(self):
        import contextlib
        from pathlib import Path
        import tempfile
        import steel_support_launch as launch

        with tempfile.TemporaryDirectory() as root, patch.object(launch.drive, 'game_pids', return_value=[]), \
                patch.object(launch.drive, 'test_mount', return_value=contextlib.nullcontext()):
            path = Path(root) / 'Mods' / ca.SCRIPT
            path.parent.mkdir(parents=True)
            path.write_bytes(b'original')
            with patch.object(launch.os, 'startfile', create=True, side_effect=OSError('test')):
                with self.assertRaisesRegex(OSError, 'test'):
                    launch.play(root, {ca.SCRIPT: b'new', ca.POINTS: b'routes'})
            self.assertEqual(path.read_bytes(), b'original')
            self.assertFalse((Path(root) / 'Mods' / ca.POINTS).exists())
            self.assertFalse(launch.drive.anything_left(root))

    def test_wide_steel_tide(self):
        import struct
        from types import SimpleNamespace
        import numpy as np
        from pathlib import Path
        from tempfile import TemporaryDirectory
        from make_land_battleship import wide_bounds
        files = steel_tide.compile_battle(lambda x, z: -20., wide=True)
        with TemporaryDirectory() as folder:
            mods = Path(folder)
            ini = mods / 'Plugins/EDF6VehicleCrew.ini'
            ini.parent.mkdir()
            original = b'[EDF6VehicleCrew]\r\nBigWorld=6000\r\n'
            ini.write_bytes(original)
            with self.assertRaises(RuntimeError):
                with wide_bounds(mods, files[ca.SCRIPT]):
                    self.assertIn(b'BigWorld=10100', ini.read_bytes())
                    raise RuntimeError('launch failed')
            self.assertEqual(ini.read_bytes(), original)
        decoded, _ = rmpa_legacy.decode6(files[ca.POINTS])
        pts = {p['name']: p for sec in decoded['points']['list'] for group in sec['items'] for p in group['items']}
        for key, (x, z) in steel_airfield.STANDS.items():
            pos = struct.unpack('>4f', b''.join(pts[key]['pos']))
            self.assertEqual(pos[:3], (x, steel_airfield.HEIGHT + 1.5, z + steel_airfield.REAR_SHIFT))
        mesh = steel_airfield.Mesh()
        edge = {side: lambda _: 0. for side in (-1, 1)}
        steel_airfield.outer_ground(mesh, SimpleNamespace(px=edge, pz=edge))
        tri = np.asarray(mesh.collision)
        normals = np.cross(tri[:, 1]-tri[:, 0], tri[:, 2]-tri[:, 0])
        self.assertTrue((normals[:, 1] > 0).all())
        self.assertAlmostEqual(normals[:, 1].sum()/2, 20000**2 - 3500**2)
        self.assertLess(len(tri), 20000)
        self.assertEqual(len(mesh.faces['earth'])*2, len(tri))

    def test_airfield_map_placement(self):
        import bigmap
        from unittest.mock import Mock
        from test_destruct_data import mapb

        def fits(shift, *, wide=False, missing=False, extra=False, tilt=0.):
            defs = [(3, f'st36_{name}.mdx') for name in ('strip', 'apron', 'tower')]
            positions = (-2380., -3370., -3360.)
            records = [(i, (320., 16., z+shift), (0., tilt, 0.), 0) for i, z in enumerate(positions)]
            if missing:
                records.pop(1)
            if extra:
                records.append(records[1])
            container = Mock()
            container.get.return_value = mapb(defs, records)
            with patch.object(bigmap.Marc, 'parse', return_value=container):
                result = steel_airfield.aligned(b'mock map', wide)
                container.get.assert_called_once_with('map.mapb')
                return result

        self.assertTrue(fits(0))
        self.assertFalse(fits(-2100))  # same filenames, observed legacy apron centre at -5470
        self.assertTrue(fits(-6000, wide=True))
        self.assertFalse(fits(-6000))
        self.assertFalse(fits(0, wide=True))
        self.assertFalse(fits(0, missing=True))
        self.assertFalse(fits(0, extra=True))
        self.assertFalse(fits(0, tilt=0.3))

    def test_steel_tide_airfield(self) -> None:
        import struct
        files = steel_tide.compile_battle(lambda x, z: -20.0)
        decoded, _ = rmpa_legacy.decode6(files[ca.POINTS])
        pts = {p['name']: p for sec in decoded['points']['list'] for group in sec['items'] for p in group['items']}
        x0, x1, z0, z1 = steel_airfield.APRON
        for key, (x, z) in steel_airfield.STANDS.items():
            pos, face = (struct.unpack('>4f', b''.join(pts[key][tag])) for tag in ('pos', 'face'))
            self.assertEqual(pos[:3], (x, steel_airfield.HEIGHT + 1.5, z))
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

    def test_airfield_clears_the_plants_it_buries(self) -> None:
        # Trees under the raised field stuck out of the runway as cut-off crowns (2026-12-21).
        import struct
        import fmex
        import numpy as np
        kind = np.full((40, 40), 0xFF, np.uint8)
        kind[::4, ::4] = 0
        jitter = np.zeros_like(kind)
        group = fmex.Group('trees', 1.0, (-20.0, -20.0), [], kind, jitter)
        jitters = np.zeros((fmex.JITTERS, 4), '<f4')
        table2 = 0x20
        name = 'trees'.encode('utf-16-le') + b'\0\0'
        head = 8 + fmex.GROUP
        cells = head - 8 + len(name)
        size = kind.size
        record = struct.pack('<if2I2f4i', head - 8, 1.0, 40, 40, -20.0, -20.0, 0, cells, cells + size, 0)
        body = struct.pack('<Ii', 1, 8) + record + name + kind.tobytes() + jitter.tobytes()
        body += bytes(-len(body) % 4)
        fmb = bytearray(0x20) + body + jitters.tobytes()
        struct.pack_into('<2I', fmb, 0x14, table2, table2 + len(body))
        count = int((group.kind != 0xFF).sum())
        heights = np.arange(count, dtype='<f4') * 0.1 - 5
        roof = np.array([[[-10., 0., -10.], [10., 0., -10.], [10., 0., 10.]], [[-10., 0., -10.], [10., 0., 10.], [-10., 0., 10.]]])
        out, left, lost = fmex.clear_plants(bytes(fmb), heights, lambda x, y, z: steel_airfield.buried(roof, x, y, z))
        row, col = np.nonzero(kind != 0xFF)
        gone = (abs(col - 20) <= 10) & (abs(row - 20) <= 10) & (heights < 0)
        self.assertTrue(gone.any() and (~gone).any())
        self.assertEqual(lost, {'trees': int(gone.sum())})
        np.testing.assert_array_equal(left, heights[~gone])
        after = fmex.read_table2(out)[0].kind
        self.assertEqual(int((after != 0xFF).sum()), len(left))
        self.assertTrue((after[row[gone], col[gone]] == 0xFF).all())
        self.assertEqual(len(out), len(fmb))
        with self.assertRaises(ValueError):
            fmex.clear_plants(bytes(fmb), heights[:-1], lambda x, y, z: x > 0)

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
        for name, count in ((steel_tide.ARGO, 7), (steel_tide.BASE, 3), (steel_tide.WALKER, 2),
                            (steel_tide.HULL, 3), ('edf6vc_jet_drone', 18)):
            # One preload and exactly count individual creation sites.
            self.assertEqual(script.count(f'"{steel_tide.asset(name)}"'), count + 1)
        self.assertEqual(set(re.findall(r'(argo\d)\.Action\(0\)', script)), {'argo0', 'argo3'})
        self.assertIn('MOVINGFORTRESS_CORE', script)
        # The formation escorts its landed hull. A timed order only sends the lanes that lost theirs.
        self.assertEqual(script.count('.IsAlive()) Advance(armor'), 30)
        self.assertEqual(script.count('.IsAlive()) Advance(squad'), 9)
        self.assertEqual(script.count('Advance(armor'), 30)
        self.assertEqual(script.count('Advance(squad'), 9)
        self.assertEqual(script.count('SetAiRoute("out_armor'), 30)
        self.assertEqual(script.count('SetAiRoute("out_squad'), 9)
        for token in ('mission_pe_breakroof', 'FugitiveDust'):
            self.assertNotIn(token, script)
        self.assertEqual(script.count('Survivors(column'), 6)
        self.assertEqual(script.count('Survivors(foot'), 3)
        self.assertEqual(script.count('MissionClear();'), 1)
        self.assertEqual(set(re.findall(r'"(app:/object/[^"]+)"', script)),
                         set(re.findall(r'Preload\("(app:/object/[^"]+)"', script)))

    def test_steel_tide_private_units(self) -> None:
        script = steel_tide.compile_battle(lambda x, z: 0.0)[ca.SCRIPT].decode('utf-8-sig')
        for model in ('j20', 'a10'):
            self.assertEqual(script.count(f'"app:/object/edf6vc_steel_{model}.sgo"'), 3)
        self.assertNotIn('edf6tr_pjet_', script)
        self.assertEqual(len(set(steel_tide.BIRD_PORTS)), 12)
        for x, y, z in steel_tide.BIRD_PORTS:
            self.assertIn((-x, y, z), steel_tide.BIRD_PORTS)
        self.assertEqual(script.count('"app:/object/edf6vc_steel_arsenal.sgo"'), 3)
        self.assertNotIn('edf6vc_jet_arsenal_carrier', script)

    def test_outpost_keeps_the_strength_of_the_thinned_batteries(self) -> None:
        import sgo
        import fortress_aa
        from unittest.mock import Mock
        # (row type, bank, gun, count) of the stock hull. Each gun: 100 durability, 2 damage a round.
        layout = ((0, 0, 'LARGECANNON', 3), (0, 1, 'MEDIUMCANNON', 9), (1, 2, 'SMALLCANNON1_AA', 20),
                  (2, 2, 'SMALLCANNON1', 14), (3, 2, 'SMALLCANNON1_X', 8), (1, 3, 'SMALLCANNON2', 8),
                  (1, 3, 'SMALLCANNON2_AA', 20), (2, 3, 'SMALLCANNON2', 16), (3, 3, 'SMALLCANNON2_X', 8),
                  (1, 4, 'SMALLCANNON3', 7), (2, 4, 'SMALLCANNON3', 6), (2, 5, 'SMALLCANNON1_G', 3),
                  (2, 5, 'SMALLCANNON1_P', 3))
        path = 'app:/object/e510_fortress_parts_{}.sgo'
        # native columns: rig, type, bank, bone, SGO
        rows = [[3, kind, bank, f'{gun}{kind}{i}', path.format(gun.lower())] for kind, bank, gun, n in layout for i in range(n)]

        def read(_, name):
            if name == 'E510_FORTRESS.SGO':
                return sgo.write_depth_first(258, {'parts_setting': rows, 'resource': sorted({r[4] for r in rows})})
            spec = fortress_aa.STOCK.get('OBJECT/' + name)
            return sgo.write_depth_first(258, {
                'attack': [[300, 1200]], 'attack_target_range': [0, 10000], 'game_object_durability': 100.,
                'battery_config': ['AIM_TARGET', ['round', 1, 0., 2., 0, 0, 15], 'charge', 300],
                'round': [spec.factory if spec else 'PlasmaBullet01', [0, [0, 1.5, 1, 1500, 2, 10.], [0]]]})

        files = steel_tide.outpost(Mock(read=read))
        self.assertEqual(set(files), {f'OBJECT/{n}.SGO' for n in (steel_tide.OUTPOST, *steel_tide.OUTPOST_GUNS.values())})
        hull = sgo.load(data=files[f'OBJECT/{steel_tide.OUTPOST}.SGO'])
        left = [row[4] for row in hull['parts_setting']]
        self.assertEqual(len(left), 41)
        self.assertLessEqual(set(left), set(hull['resource']))
        for old, new in steel_tide.OUTPOST_GUNS.items():
            self.assertNotIn(steel_tide.asset(old.lower()), left + hull['resource'])
            before, after = sum(r[4] == steel_tide.asset(old.lower()) for r in rows), left.count(steel_tide.asset(new.lower()))
            self.assertLess(after, before)
            gun = sgo.load(data=files[f'OBJECT/{new}.SGO'])
            self.assertAlmostEqual(gun['game_object_durability'] * after, 100 * before, delta=.01)
            fire, spec = gun['battery_config'][1], fortress_aa.STOCK.get(f'OBJECT/{old}.SGO')
            if new.endswith('_2_AA'):
                self.assertEqual((fire[1], fire[3], fire[6]),
                                 (steel_tide.FLAK_ROUNDS, steel_tide.FLAK_DAMAGE, steel_tide.FLAK_INTERVAL))
                self.assertEqual(gun['attack'], [list(spec.wait)])
                self.assertGreater(fire[1] * fire[3] * after, spec.damage * before)
            else:
                self.assertAlmostEqual(fire[3] * after, (spec.damage if spec else 2) * before, delta=.01)
        script = steel_tide.compile_battle(lambda x, z: 0.)[ca.SCRIPT].decode('utf-8-sig')
        for new in steel_tide.OUTPOST_GUNS.values():
            self.assertIn(f'Preload("{steel_tide.asset(new.lower())}", -1);', script)

    def test_private_ground_covers_the_battle_and_the_airfield(self) -> None:
        import land_battleship_mission as ship
        # Terrain blocks are 3500 m, centred on their record: the first private copies are the battle block's.
        for wide in (False, True):
            blocks = [z for name, z in ship.dig_tiles(wide) if name == 'ig_heigen507_2']
            self.assertEqual(blocks[0], 0)
            self.assertEqual(len(ship.dig_tiles(wide)), len(set(ship.private_ground_files(wide))))
            self.assertLessEqual(set(ship.private_ground_files(wide)), ship.WIDE_FLEET if wide else ship.WITH_FLEET)
        near = [z for name, z in ship.dig_tiles() if name == 'ig_heigen507_2']
        for z in (0, steel_airfield.RUNWAY[2], steel_airfield.RUNWAY[3], steel_airfield.APRON[2], steel_airfield.PAD[1]):
            self.assertTrue(any(abs(z - centre) <= 1750 for centre in near), z)

    def test_escort_stations_match_the_plugin(self) -> None:
        # src/fleet_escort.h recognises a unit by the last point of its retreat: the same lanes, ranks and files.
        import struct
        from pathlib import Path
        header = (Path(__file__).resolve().parents[1] / 'src/fleet_escort.h').read_text(encoding='utf-8')
        self.assertIn('i==0 ? -690.f : -585.f', header)
        self.assertEqual([steel_tide.landing(i) for i in range(3)], [-690, -585, -585])
        decoded, _ = rmpa_legacy.decode6(steel_tide.compile_battle(lambda x, z: 0.)[ca.POINTS])
        routes = decoded['routes']['list'][0]
        ends = {}
        for route in routes['routes']:
            last = routes['wps'][route['idx'][-1]]
            ends[route['name']] = struct.unpack('>4f', b''.join(last['pos']))[::2]
        for i, center in enumerate(steel_tide.LANES):
            for j in range(10):
                side, row = -1 if j % 2 else 1, (j % 9) // 2
                self.assertEqual(ends[f'out_armor{i}_{j}'],
                                 (center + side * (166 + 29*row), steel_tide.landing(i) + (164 if j < 9 else -80) - 47*row))
            for j in range(3):
                self.assertEqual(ends[f'out_squad{i}_{j}'],
                                 (center + (-126 if j % 2 else 126), steel_tide.landing(i) + 120 - 113*(j // 2)))

    def test_old_airfield_pack_is_not_mounted(self) -> None:
        # The 2026-12-13 pack kept every file name with its rescue pad 2100 m away: the plugin never found it and the
        # battle never began.
        import json
        import land_battleship_mission as ship
        from pathlib import Path
        from tempfile import TemporaryDirectory
        with TemporaryDirectory() as folder:
            mods = Path(folder) / 'Mods'
            for path in (*ship.FLEET, f'MAP/{ship.PLAIN}.MAC', ship.MANIFEST):
                (mods / path).parent.mkdir(parents=True, exist_ok=True)
                (mods / path).write_bytes(b'x')
            (mods / ship.MANIFEST).write_text(json.dumps({'files': dict.fromkeys(ship.WITH_FLEET, '')}))
            for fits in (False, True):
                with patch.object(steel_airfield, 'aligned', return_value=fits):
                    self.assertEqual(ship.fleet_files(folder, {'key': ship.KEY}) is not None, fits)

    def test_steel_tide_waypoints(self) -> None:
        files = steel_tide.compile_battle(lambda x, z: x * .005 + z * .003)
        script = files[ca.SCRIPT].decode('utf-8-sig')
        decoded, _ = rmpa_legacy.decode6(files[ca.POINTS])
        pts = {p['name'] for sec in decoded['points']['list'] for ps in sec['items'] for p in ps['items']}
        refs = re.findall(r'(?:Create(?:Friend(?:Squad)?|Player|Vehicle2|Enemy(?:Group|Squad)?|EventObject2)|'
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
        self.assertEqual(len(starts), 131)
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
