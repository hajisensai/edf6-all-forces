"""Offline checks for picture requests in existing performance entries."""
import contextlib
import io
import json
import tempfile
import time
import unittest
from pathlib import Path
from unittest.mock import patch

import combined_bench as bench
import drive
import perf_report
import perf_standard
import perfrun
import picture_receipts as proof


def line(t, detail):
    t %= 86400
    return f'[{t//3600:02d}:{t//60%60:02d}:{t%60:02d}.000] PICTURE {detail}'


def mode(t, mask):
    fields = ('record', 'poses', 'camera', 'rounds', 'effects', 'ui', 'ring', 'app', 'thread')
    return line(t, 'modes ' + ' '.join(f'{key}={int(bool(mask & (1<<i)))}' for i, key in enumerate(fields)))


def timeline(*entries):
    return proof.Timeline([line(-10, 'installed capable=00F'), *entries])


LAUNCH = ['PictureSplit=1']
CAMERA = ['SnapshotCamera=1']
ABSENT = 'unavailable reason=unsupported requested=024 required=027 active=007 missing=020'
START = time.mktime((2026, 12, 31, 0, 0, 0, 0, 0, -1))
WINDOW = {'windows': {'cpu': [START, START+11]}}


class PictureModes(unittest.TestCase):
    def test_switch_closure_and_baseline(self):
        for number, expected in enumerate((1, 3, 7, 15, 23, 33, 65, 255, 511)):
            key = proof._SWITCHES[number]
            on, off = proof.profiles(LAUNCH, [[key+'=1'], []])
            self.assertEqual(on['required'], expected)
            self.assertEqual(off['required'], 0)
            self.assertIsNone(proof.Timeline([line(-8, 'installed capable=1FF'), mode(-5, expected)]).check(on, WINDOW))
        # A pre-existing ini is not itself a benchmark request.
        ini = b'[VehicleCrew]\nSnapshotPoses=1\n[Other]\nSnapshotCamera=1\n'
        self.assertEqual(proof.profiles(['LivePerf=1'], [['X=0']], ini), [])
        a, b, again = proof.profiles(LAUNCH, [[], ['snapshotposes=0', 'SnapshotCamera=1'], []], ini)
        self.assertEqual([r['required'] for r in (a, b, again)], [3, 7, 3])
        only, = proof.profiles(LAUNCH, [[]])
        self.assertIsNone(timeline().check(only, WINDOW))
        self.assertIn('installed', proof.Timeline([]).check(only, WINDOW))

    def test_unavailable_stuck_or_missing_latch(self):
        camera, ui, off = proof.profiles(LAUNCH, [CAMERA, [*CAMERA, 'UiLayer=1'], []])
        self.assertIsNone(timeline(mode(-1, 7)).check(camera, WINDOW))
        self.assertIn('active 000', timeline().check(camera, WINDOW))
        self.assertIn('active 003', timeline(mode(-1, 3)).check(camera, WINDOW))
        self.assertIn('active 007', timeline(mode(-1, 7)).check(off, WINDOW))
        self.assertIn('unavailable', timeline(mode(-3, 7), line(-1, ABSENT)).check(ui, WINDOW))
        # The preceding unsupported request did not change the selected
        # subset, so no new modes line is due when requesting that subset.
        self.assertIsNone(timeline(mode(-3, 7), line(-1, ABSENT)).check(camera, WINDOW))
        self.assertIsNone(timeline(line(-4, 'rounds unavailable: receiver'), mode(-2, 7)).check(camera, WINDOW))
        for event in ('refused reason=recording boundaries', 'stuck', 'shadow fault while binding'):
            for t in (-3, 5):
                self.assertIn(event, timeline(mode(-6, 7), line(t, event)).check(camera, WINDOW))
        self.assertIn('unavailable', timeline(mode(-5,7), line(4, ABSENT)).check(camera, WINDOW))
        self.assertTrue(timeline(mode(1, 7)).check(camera, WINDOW))  # a late activation
        self.assertTrue(timeline(mode(-3, 7), mode(4, 1), mode(6, 7)).check(camera, WINDOW))
        self.assertTrue(timeline(mode(-3, 7), line(5, 'modes record=1')).check(camera, WINDOW))
        self.assertIsNone(timeline(mode(-3, 7), line(13, 'refused reason=other leg')).check(camera, WINDOW))
        self.assertTrue(proof.Timeline([mode(-3, 7)]).check(camera, WINDOW))

    def test_spans_and_remote_clock(self):
        request, = proof.profiles(LAUNCH, [CAMERA])
        run = {'windows': {'cpu': [900, 911], 'spans': [[900, 911], [920, 931]]}, 'start_tod': 0}
        self.assertIsNone(timeline(mode(-5, 7), mode(12, 1), mode(19, 7)).check(request, run))
        self.assertIsNone(timeline(mode(-5, 7), line(17,'original view=unknown camera=ABC count=1')).check(request, run))
        self.assertTrue(timeline(mode(-5, 7), line(23,'original view=unknown camera=ABC count=1')).check(request, run))
        self.assertTrue(timeline(mode(-5, 7), mode(14, 3)).check(request, run))
        self.assertTrue(timeline(mode(-5, 7), line(17,'stuck')).check(request, run))

    def test_probe_not_a_picture_install(self):
        wanted, = proof.profiles(['SnapshotProbe=2'], [[]])
        probe = '[23:59:58.000] SNAPSHOT measurement installed: SnapshotProbe=2, 45 s a stage after 20 s, pool threads 4'
        self.assertIsNone(proof.Timeline([probe]).check(wanted, WINDOW))
        self.assertTrue(proof.Timeline([probe.replace('Probe=2','Probe=1')]).check(wanted, WINDOW))
        self.assertTrue(timeline(mode(-6, 7)).check(wanted, WINDOW))
        self.assertTrue(proof.Timeline([probe.replace('measurement installed','refused')]).check(wanted, WINDOW))

    def test_unrelated_run_and_partial_support(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp)/'vehiclecrew.log'
            log.write_text('\n'.join([line(-7, 'installed capable=00F'), mode(-3, 7), line(-1, ABSENT)]), encoding='utf8')
            good = dict(WINDOW)
            perfrun.check_wave_window(None, {'ini':['ScenePool=1']}, good, log)
            self.assertEqual(good, WINDOW)
            bad = dict(WINDOW)
            perfrun.check_wave_window(None, {'ini':[ *LAUNCH, *CAMERA, 'UiLayer=1']}, bad, log)
            self.assertIn('unavailable',perf_standard.unfit(bad))
            self.assertFalse(bad['picture']['verified'])

    def test_abba_step_ignores_unrelated_pauses(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            _, opts = bench._parse_args([tmp,'--ini','PictureSplit=1','--no-bench-view',
                                         '--step','12:SnapshotCamera=0','--step','12:SnapshotCamera=1',
                                         '--step','12:SnapshotCamera=1','--step','12:SnapshotCamera=0'])
            def score(entries):
                record = dict(worker_done=True,drive_rc=0,ini=opts.ini,start_tod=0,windows={'cpu':[100,112]})
                bench.plan_steps(opts, record)
                for i, s in enumerate(record['steps']):
                    s.update(windows={'cpu':[100+20*i,112+20*i]}, complete=True)
                (out/'vehiclecrew.log').write_text('\n'.join(entries),encoding='utf8')
                with contextlib.redirect_stdout(io.StringIO()):
                    bench.steps_table(out, record)
                return record, (out/'steps.md').read_text(encoding='utf8')

            rows = [line(-9,'installed capable=00F'),mode(16,7),mode(55,0)]
            good, table = score(rows)
            self.assertTrue(good['complete'])
            self.assertIn('Paired steps',table)
            self.assertTrue(all(s['picture']['verified'] for s in good['steps']))
            stale, table = score(rows[:-1])
            self.assertFalse(stale['complete'])
            self.assertIn('active 007',stale['steps'][3]['invalid'])
            self.assertNotIn('Paired steps',table)
            self.assertNotEqual(bench._exit_status(0,stale),0)
            bad, table = score([*rows[:2], mode(44,3),mode(46,7),rows[-1]])
            self.assertEqual([bool(s.get('invalid')) for s in bad['steps']],[False,False,True,False])
            self.assertNotIn('Paired steps',table)

    def test_one_run_marks_failed_profile_before_keep(self):
        with tempfile.TemporaryDirectory() as folder, contextlib.ExitStack() as stack:
            root = Path(folder)
            plugins = root/'Mods/Plugins'
            plugins.mkdir(parents=True)
            (plugins/'EDF6VehicleCrew.ini').write_text('[VehicleCrew]\nPictureSplit=1\n', encoding='utf8')
            _, opts = perfrun.options(['M001', '--dll', 'installed', '--ini', 'SnapshotCamera=1'])
            out = root/'capture'

            def fake_run(game, *args, **kwargs):
                Path(perfrun.plugin_log(game)).write_text(
                    '\n'.join([line(-7, 'installed capable=003'), line(-6, ABSENT)]), encoding='utf8')
                kwargs['during']()
                return 0

            def sample(out, warm, cpu, stacks, interval, marks, *args, **kwargs):
                marks.update(WINDOW)

            for mod, attrs in ((perfrun, dict(wait_next=lambda *a: None, sample=sample, watch_busy=lambda *a: None)),
                               (drive, dict(game_pids=lambda: [], run=fake_run, restore_placed=lambda game: True))):
                for k, fn in attrs.items():
                    stack.enter_context(patch.object(mod, k, fn))
            with contextlib.redirect_stdout(io.StringIO()):
                code = perfrun.one_run(str(root), 'M001', str(out), None, opts)
            self.assertEqual(code, 1)
            run = json.loads((out/'run.json').read_text(encoding='utf8'))
            self.assertFalse(run['picture']['verified'])
            self.assertEqual(run['picture']['request']['setup'], 1)
            self.assertIn('picture mode:', perf_standard.unfit(run))
            self.assertEqual(list(perf_standard.run_legs(str(out)).values()), [[('', [])]])

    def test_inactive_warning_and_unavailable_without_new_modes(self):
        r, = proof.profiles(LAUNCH, [CAMERA])
        stale = line(-2, 'unavailable reason=disabled requested=004 required=007 active=000 missing=007')
        self.assertIn('unavailable', timeline(mode(-6, 7), stale).check(r, WINDOW))
        self.assertIsNone(timeline(mode(-6, 7), stale, mode(-1, 7)).check(r, WINDOW))
        self.assertIsNone(timeline(line(-3, 'poses unavailable: no observer')).check(
            proof.profiles(LAUNCH, [[]])[0], WINDOW))
        self.assertTrue(timeline(mode(-5, 7)).check(proof.profiles(LAUNCH, [['SplitRecord=oops']])[0], WINDOW))

    def test_legacy_cached_flip_uses_full_log(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            _, opts = perfrun.options(['M001', '--dll', 'installed', '--ini', 'PictureSplit=1',
                                       '--flip', 'SnapshotCamera=1'])
            _, ordinary = perfrun.options(['M001', '--dll', 'installed', '--ini', 'ScenePool=1'])
            key = {'ini': {'picturesplit': '1'}, 'scene': {'scenario': 'M001'}, 'flip': [['snapshotcamera','1']],
                   'dll': 'test-build', 'turret': None}
            entry = {'key': key, 'out': folder, 'result': {'legs': 4}, 'id': 'test', 'stops': []}
            for i, (name, leg) in enumerate(zip(perfrun.leg_names(opts['legs']), opts['legs'])):
                path = root/name
                path.mkdir()
                run = {'leg': i+1, 'group': 0, 'scenario': 'M001', 'sha256': key['dll'], 'variant': leg['variant'],
                       'windows': {'cpu': [START+20*i,START+20*i+11]}}
                (path/'run.json').write_text(json.dumps(run), encoding='utf8')
            log = root/'vehiclecrew.log'
            rows = [line(-5, 'installed capable=00F'), mode(17, 7), mode(55, 0)]
            with (patch.object(perf_standard, 'find', return_value=entry),
                  patch.object(perf_standard, 'entry_text', return_value='cached') as show,
                  contextlib.redirect_stdout(io.StringIO())):
                self.assertTrue(perfrun.kept_already(ordinary, [('M001',key)]))
                self.assertEqual(show.call_count, 1)
                with self.assertRaisesRegex(SystemExit, 'installed'):
                    perfrun.kept_already(opts, [('M001',key)])
                log.write_text('\n'.join(rows), encoding='utf8')
                self.assertTrue(perfrun.kept_already(opts, [('M001',key)]))
                log.write_text('\n'.join([*rows[:2],line(48,'stuck'),rows[-1]]), encoding='utf8')
                with self.assertRaisesRegex(SystemExit, 'stuck'):
                    perfrun.kept_already(opts, [('M001',key)])
                self.assertEqual(show.call_count, 2)

    def test_flip_actual_run_files(self):
        with tempfile.TemporaryDirectory() as tmp, contextlib.ExitStack() as mocks:
            root = Path(tmp)
            plugins=root/'Mods/Plugins'
            plugins.mkdir(parents=True)
            (plugins/'EDF6VehicleCrew.ini').write_text('[VehicleCrew]\nSnapshotPoses=1\n',encoding='utf8')
            _, opts=perfrun.options(['M001','--dll','installed','--ini','PictureSplit=1','--flip','SnapshotCamera=1'])
            out=root/'run'
            rows=[line(-12,'installed capable=00F'), mode(-5,3), mode(17,7),mode(38,1),mode(45,7),mode(56,3)]
            def fake_legs(game, legs, plans, warms, difficulties, dirs, marks, *args):
                Path(perfrun.plugin_log(game)).write_text('\n'.join(rows),encoding='utf8')
                for index,m in enumerate(marks):
                    m.update(windows={'cpu':[START+index*20,START+index*20+12]})
                    if index:m['asked']=START+index*20-3
                    (Path(dirs[index])/'metrics.json').write_text(json.dumps({'frames':{'mean_ms':index+1}}),encoding='utf8')
            for key, fn in dict(game_pids=lambda:[], run=lambda *a, **k:k['during']() or 0, restore_placed=lambda _:True).items():
                mocks.enter_context(patch.object(drive,key,fn))
            mocks.enter_context(patch.object(perfrun,'run_legs',fake_legs))
            with contextlib.redirect_stdout(io.StringIO()):
                rc=perfrun.multi_run(str(root),opts['legs'],str(out),None,opts)
            self.assertEqual(rc,1)
            dirs=[out/n for n in perfrun.leg_names(opts['legs'])]
            actual=[json.loads((d/'run.json').read_text(encoding='utf8')) for d in dirs]
            self.assertEqual([s['picture']['verified'] for s in actual],[True,True,False,True])
            table=perf_report.flip_table(dirs,opts['flip'])
            self.assertIn('| M001 | 1 / 1 |',table)
            self.assertIn('pair 2: picture mode',table)


if __name__=='__main__':
    unittest.main()
