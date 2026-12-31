"""Offline render stack attribution and per-step reporting."""
from contextlib import nullcontext, redirect_stderr, redirect_stdout
import io
import json
import os
from pathlib import Path
import tempfile
import time
import unittest
from unittest.mock import Mock, patch

import combined_bench as bench
import render_stacks as stacks


VIEW = 'EDF.dll+11b5a70 EDF.dll+111b95b'
SAMPLE = f'T 7 15 @404 EDF.dll+11e4107 {VIEW}'


class RenderStacks(unittest.TestCase):
    def test_groups(self):
        cases = [
            ('idle', 'ntdll.dll+1 EDF.dll+111b968 EDF.dll+11e4106'),
            ('umbra', 'Umbra_sandlot.dll+8680 EDF.dll+11e4400'),
            ('view other', 'EDF6VehicleCrew.dll+11e2247'),
            ('pass1 map', 'EDF.dll+10ee90 EDF.dll+175000 EDF.dll+11e2247'),
            ('pass1 terrain', 'EDF.dll+6bf9f0 EDF.dll+10f990 EDF.dll+11e3ae7'),
            ('pass1 animated', 'EDF.dll+6c2c10 EDF.dll+11e3ae7'),
            ('pass1 world end', 'EDF.dll+11e3ae7'),
            ('pass1 other', 'EDF.dll+176200 EDF.dll+11e3b41 EDF.dll+11e4106'),
            ('prepass map', 'EDF.dll+1761ff EDF.dll+11e3fd1'),
            ('prepass terrain', 'EDF.dll+10ee90 EDF.dll+11e410b'),
            ('prepass animated', 'EDF.dll+6bfcff EDF.dll+11e4105'),
            ('prepass world end', 'EDF.dll+11e4108 EDF.dll+11e3ae7'),
            ('prepass other', 'd3d11.dll+175000 EDF.dll+11e4109'),
            ('collect', 'EDF.dll+11e3e1c umbra_sandlot.dll+8680'),
            ('flush', 'win32u.dll+2 EDF.dll+175123 EDF.dll+11e4106'),
            ('flush', 'ntdll.dll+3 EDF.dll+11e4107'),
            ('query issue', 'EDF.dll+11e410c ntdll.dll+4'),
            ('query read', 'EDF.dll+11e41f5'),
            ('command other', 'EDF.dll+11e4270'),
            ('command other', 'EDF.dll+11e435c umbra.dll+1'),
        ]
        lines = ['D EDF.dll 0 0', 'C total 99', 'T 7 0 d1 EDF.dll+111ba01', 'T 7 0 d2',
                 'T 7 0 d3 umbra.dll+1 EDF.dll+11b5c80 EDF.dll+111ba00']
        for name, inner in cases:
            line = f'T 7 123 d5 {inner} {VIEW}'
            self.assertEqual(stacks.classify(line.split()[4:]), name)
            lines.append(line)
        report = stacks.analyze(lines)
        groups = report['groups']
        self.assertEqual({k: v['samples'] for k, v in groups.items()},
                         {**{k: 1 for k, _ in cases}, 'non-view': 1, 'flush': 2, 'command other': 2})
        self.assertEqual(report['busy'], 20)
        self.assertAlmostEqual(report['idle_pct'], 100/21)
        self.assertIsNone(groups['idle']['busy_pct'])
        self.assertEqual(groups['flush']['busy_pct'], 10)
        self.assertAlmostEqual(groups['flush']['error95_pp'], 13.1480797, places=5)
        self.assertEqual(groups['flush']['waits'], 2)
        self.assertEqual(groups['query issue']['waits'], 0)
        self.assertEqual(sum(v['busy_pct'] or 0 for v in groups.values()), 100)

    def test_chains(self):
        samples = [f'T 7 0 @5 d3d11.dll+{i} EDF.dll+11e4106 {VIEW} ntdll.dll+7' for i in range(6)]
        chains = stacks.analyze(samples + samples[-1:])['groups']['flush']['chains']
        self.assertEqual(len(chains), 5)
        self.assertEqual(chains[0]['samples'], 2)
        self.assertEqual(chains[0]['frames'], ('EDF.dll+111b95b', 'EDF.dll+11b5a70', 'EDF.dll+11e4106', 'd3d11.dll+5'))

    def test_cli(self):
        def run(*args):
            with patch('sys.argv', ['render_stacks', *map(str, args)]), redirect_stdout(io.StringIO()) as output:
                stacks.main()
            return output.getvalue()

        with tempfile.TemporaryDirectory() as tmp:
            first, second = Path(tmp)/'first', Path(tmp)/'second'
            first.write_text((SAMPLE + '\n')*99 + 'T 42 0 @0 EDF.dll+1100\n', encoding='utf8')
            second.write_text(SAMPLE, encoding='utf8')
            self.assertEqual(run(first).splitlines()[0], 'too few samples')
            self.assertNotIn('too few samples', run(first, second))
            self.assertEqual(json.loads(run('--json', first))['warning'], 'too few samples')
            report = json.loads(run('--json', first, second))
            self.assertEqual(report['busy'], 100)
            self.assertIsNone(report['warning'])
            self.assertEqual(report['groups']['flush']['chains'][0]['samples'], 100)
            self.assertEqual(stacks.analyze([])['busy'], 0)
            self.assertEqual(stacks.analyze(['T 7 0 @5 EDF.dll+111b968'])['idle_pct'], 100)


class StepReport(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def table(self, sequence, log):
        start = time.mktime((2026, 12, 30, 23, 59, 55, 0, 0, -1))
        steps = [dict(ini=[f'Mode={name}'], complete=True, target_s=11, stack_target_s=0,
                      windows={'cpu': [start+15*i, start+15*i+11]})
                 for i, name in enumerate(sequence)]
        (self.root/'vehiclecrew.log').write_text(log, encoding='utf8')
        with redirect_stdout(io.StringIO()):
            bench.steps_table(self.root, dict(steps=steps, planned_steps=len(steps), worker_done=True, drive_rc=0))
        return (self.root/'steps.md').read_text(encoding='utf8')

    def test_windows(self):
        folder = self.root/'step-01'
        folder.mkdir()
        (folder/'stacks.txt').write_text(SAMPLE, encoding='utf8')
        table = self.table('AB', """[00:00:00.000] PERF GPU CHECK process=999
[00:00:00.200] PERF LIMIT step=1 n=10 crossed=0/0/0 ms=8 before=6 fence=2 tail=0 views=3/10/4
[00:00:00.201] PERF FLUSH views=2 requested=100 submitted=50 queries=3
[00:00:00.202] PERF VISIBLE a frame: umbra collects 1.0, visible 160 (view 0 120, view 1 40, other 0)
[00:00:00.203] PERF RENDER 10 presents: the call 0.1 ms; submits a frame by pass 11 21 0 0 0
[00:00:00.204] PERF GPU a frame: occlusion query reads 45.0 (10.0 not in yet, 3.0 waiting), 1.600 ms (waiting 0.350, worst call 0.2)
[00:00:00.205] PERF GPU CHECK process=4.25 engine0=4.10 MHz=100/200
[00:00:00.206] OCCL view=0 tested=100 hidden=25
[00:00:05.200] PERF LIMIT step=2 n=30 crossed=0/0/0 ms=12 before=10 fence=1 tail=1 views=1/6/2
[00:00:05.201] PERF FLUSH views=3 requested=200 submitted=150 queries=0
[00:00:05.202] PERF VISIBLE a frame: umbra collects 2.0, visible 160 (view 0 80, view 1 80, other 0)
[00:00:05.203] PERF RENDER 30 presents: the call 0.2 ms; submits a frame by pass 15 25 0 0 0
[00:00:05.204] PERF GPU a frame: occlusion query reads 55.0 (0.0 not in yet, 0.0 waiting), 0.100 ms (waiting 0.000, worst call 0.1)
[00:00:05.205] PERF GPU CHECK process=5.75 engine0=5.00
[00:00:06.000] OCCL tested=20 hidden=15
[00:00:06.001] PERF GPU CHECK process=999
[00:00:16.000] PERF GPU CHECK process=? (ok=0)
[00:00:16.001] OCCL tested=0 hidden=0
""")
        rows = [[v.strip() for v in line.split('|')[1:-1]] for line in table.splitlines()[:4]]
        self.assertEqual(rows[0][7:], ['views CPU ms', 'before', 'fence', 'visible view 0', 'pass0', 'pass1',
                                       'query reads', 'query wait ms', 'gpu process ms', 'occl hidden'])
        self.assertEqual(list(map(float, rows[2][2:7])), [40, 11, 9, 40, 60])
        self.assertEqual(list(map(float, rows[2][7:])), [3.5, 9, 1.25, 100, 13, 23, 50, .175, 5, .5])
        self.assertEqual(rows[3][2:], ['']*15)
        self.assertIn('## Step 1 render stacks', table)
        self.assertIn('| flush | 1 | 100.00 |', table)
        self.assertNotIn('EDF.dll', table)
        self.assertNotIn('Step 2 render stacks', table)

    def test_paused_step_and_gpu_periods(self):
        start = time.mktime((2026, 12, 30, 23, 59, 55, 0, 0, -1))
        step = dict(ini=['A=1'], windows=dict(cpu=[start, start+15],
                    spans=[[start, start+11], [start+20, start+31]]))
        (self.root/'vehiclecrew.log').write_text("""[23:59:54.200] PERF GPU CHECK process=99
[23:59:57.200] PERF GPU CHECK process=99
[23:59:59.200] PERF GPU CHECK process=2
[00:00:01.000] PERF LIMIT step=1 n=10 crossed=0 ms=8 before=6 views=3/10/4
[00:00:07.200] PERF GPU CHECK process=99
[00:00:08.000] PERF LIMIT step=2 n=100 crossed=0 ms=100 before=6 views=3/10/4
[00:00:16.000] PERF LIMIT step=3 n=100 crossed=0 ms=100 before=6 views=3/10/4
[00:00:20.500] PERF GPU CHECK process=99
[00:00:21.000] PERF LIMIT step=4 n=30 crossed=0 ms=12 before=6 views=3/10/4
[00:00:22.500] PERF GPU CHECK process=6
""", encoding='utf8')
        with redirect_stdout(io.StringIO()):
            bench.steps_table(self.root, dict(steps=[step]))
        self.assertEqual((step['frames'], step['frame_ms'], step['gpu_process_ms']), (40, 11, 4))

    def test_unrounded_direction(self):
        table = self.table('ABBA', """[00:00:01.000] PERF LIMIT step=1 n=100 crossed=0 ms=10 before=3 views=100/10/10
[00:00:16.000] PERF LIMIT step=1 n=100 crossed=0 ms=10 before=3 views=100/10.0001/10.0001
[00:00:20.500] PERF LIMIT step=1 n=200 crossed=0 ms=10 before=3 views=200/10/10
[00:00:31.000] PERF LIMIT step=1 n=100 crossed=0 ms=10 before=3 views=100/9/9
[00:00:46.000] PERF LIMIT step=1 n=100 crossed=0 ms=10 before=3 views=100/10/10
""")
        for column in ('views wall ms', 'views CPU ms'):
            self.assertIn(f'| Mode=B | {column} | 10.0 | 9.0 | 9.5 | 0.0 | -1.0 | -0.5 | unclear |', table)

    def test_pairs(self):
        log = '\n'.join(f'[00:00:{1+i*15:02}.000] PERF LIMIT step=1 n=1 crossed=0 ms=5 before=3 fence=2 views=1/{wall}/{cpu}'
                        for i, (wall, cpu) in enumerate([(10, 6), (13, 5), (9, 4), (10, 8)]))
        table = self.table('ABBA', log)
        self.assertIn('## Paired steps', table)
        self.assertIn('| Mode=B | views wall ms | 13.0 | 9.0 | 11.0 | 3.0 | -1.0 | 1.0 | unclear |', table)
        self.assertIn('| Mode=B | views CPU ms | 5.0 | 4.0 | 4.5 | -1.0 | -4.0 | -2.5 |  |', table)
        self.assertNotIn('## Paired steps', self.table('ABAB', log))
        self.assertNotIn('## Paired steps', self.table('ABA', log))

    def test_options(self):
        for args in (['--step-stacks', '3'], ['--step-stacks', '0'],
                     ['--step', '11:A=0', '--step-stacks', '2'], ['--step', '11:A=0', '--step-stacks', '11']):
            with redirect_stderr(io.StringIO()) as errors, self.assertRaises(SystemExit) as exit_code:
                bench._parse_args(['out', *args])
            self.assertEqual(exit_code.exception.code, 2)
            self.assertIn('--step-stacks', errors.getvalue().splitlines()[-1])
        for seconds in (None, 0, 3, 10):
            opts = [] if seconds is None else ['--step-stacks', str(seconds)]
            _, args = bench._parse_args(['out', '--step', '11:A=0', '--step', '13:A=1', *opts])
            self.assertEqual(args.step_stacks, seconds or 0)
            self.assertEqual(args.seconds, 24 + 2*(seconds or 0))

    def test_step_refuses_startup_switches(self):
        for key in sorted(bench.perfrun.FIXED | bench.perfrun.REENTRY):
            with self.subTest(key=key):
                with redirect_stderr(io.StringIO()) as errors, self.assertRaises(SystemExit) as rc:
                    bench._parse_args(['out', '--step', f'11:{key.upper()}=1'])
                self.assertEqual(rc.exception.code, 2)
                self.assertIn(key.lower(), errors.getvalue().splitlines()[-1])
        with redirect_stderr(io.StringIO()) as errors, self.assertRaises(SystemExit) as rc:
            bench._parse_args(['out', '--step', '11:ScenePool=1', '--step', '12:ScenePool=0,LivePerf=1'])
        self.assertEqual(rc.exception.code, 2)
        self.assertIn('liveperf', errors.getvalue().splitlines()[-1])
        _, args = bench._parse_args(['out', '--ini', 'LivePerf=1', '--step', '11:ScenePool=0,HavokCastCull=0'])
        self.assertEqual(args.seconds, 11)

    def test_hud_needs_a_start(self):
        spans = [(0, 10), (14, 20)]
        for start, end in ((None, 3), (-2, 3), (8, 15), (5, 5), (7, 6)):
            self.assertFalse(bench._hud_inside(spans, start, end))
        for start, end in ((1, 6), (0, 10), (14, 20)):
            self.assertTrue(bench._hud_inside(spans, start, end))

    def test_step_sample(self):
        _, args = bench._parse_args(['out', '--step', '22:A=0', '--step-stacks', '6'])
        marks = {}

        bench.plan_steps(args, marks)
        gate = Mock()
        gate.started.pid = 43
        gate.writing.return_value = nullcontext()
        events = []

        def span(folder, pid, seconds, *_):
            self.assertEqual((os.path.dirname(folder), pid, seconds), (str(self.root/'step-01'), 43, 22))
            self.assertTrue(os.path.basename(folder).startswith('span-1-'))
            events.append('cpu')
            return dict(wall=[1, 23], clean=[1, 23], cut=False)

        def stacks_run(cmd, **kwargs):
            self.assertEqual(cmd[1:], ['43', '6', '3', str(self.root/'step-01'/'stacks.txt')])
            self.assertNotIn('timeout', kwargs)
            events.append('stacks')
            return Mock(returncode=0, stderr='ran 6012 ms\nwindow_us 24000000 30012000\n')

        with (patch.object(bench.perfrun, 'log_mark'), patch.object(bench.perfrun, 'wait_reload', return_value=None),
              patch.object(bench.drive, 'replace_placed'), patch.object(bench.drive, 'edit_ini'),
              patch.object(bench.drive, 'game_pids', side_effect=AssertionError('never select by name')),
              patch.object(bench.perfrun.time, 'sleep'), patch.object(bench.perfrun, '_span', span),
              patch.object(bench.perfrun.subprocess, 'run', stacks_run)):
            bench.run_steps(args, self.root, None, None, gate, None, marks, Mock(over=None))
        self.assertEqual(marks['planned_steps'], 1)
        self.assertEqual(marks['steps'][0]['target_s'], 22)
        self.assertEqual(marks['steps'][0]['stack_target_s'], 6)
        self.assertTrue(marks['steps'][0]['complete'])
        self.assertEqual(events, ['cpu', 'stacks'])
        self.assertEqual(marks['windows'], dict(cpu=[1, 23], spans=[[1, 23]]))
        self.assertEqual(marks['steps'][0]['windows']['stacks'], [24, 30.012])

    def test_exact_clean_threshold(self):
        start = 1_790_000_000
        step = dict(target_s=22, windows=dict(cpu=[start, start+17.6]))
        self.assertIsNone(bench._step_problem(step))
        step['windows']['cpu'][1] -= .000001
        self.assertIsNotNone(bench._step_problem(step))

    def test_incomplete_never_pairs(self):
        (self.root/'vehiclecrew.log').write_text('', encoding='utf8')
        for problem in ('ended', 'error', 'short', 'missing', 'count', 'stacks', 'driver', 'worker', None):
            with self.subTest(problem=problem):
                marks = dict(drive_rc=int(problem == 'driver'), windows=dict(cpu=[0, 20]), planned_steps=4,
                             steps=[dict(ini=[name], complete=True, target_s=20, stack_target_s=6,
                                         windows=dict(cpu=[0, 20], spans=[[0, 8], [12, 20]], stacks=[21, 27]))
                                    for name in 'ABBA'])
                last = marks['steps'][-1]
                if problem in ('ended', 'error'):
                    last[problem] = 'stopped'
                elif problem == 'short':
                    last['windows']['spans'][1][1] = 19.999
                elif problem == 'missing':
                    last['complete'] = False
                elif problem == 'count':
                    marks['planned_steps'] = 6
                elif problem == 'stacks':
                    del last['windows']['stacks']
                worker = Mock()
                worker.is_alive.return_value = problem == 'worker'
                frozen = bench._finish_steps(marks, worker)
                if problem == 'worker':
                    last['windows'].clear()
                with redirect_stdout(io.StringIO()):
                    bench.steps_table(self.root, frozen)
                table = (self.root/'steps.md').read_text(encoding='utf8')
                self.assertEqual(frozen['steps'][-1]['windows']['cpu'], [0, 20])
                self.assertEqual(table.startswith('# 未完成'), bool(problem))
                self.assertEqual('## Paired steps' in table, not problem)
                self.assertEqual(bench._exit_status(0, frozen), int(bool(problem)))

    def view_log(self, lo=0, hi=80, **wrong):
        """A BENCHVIEW line a second from 23:59:50 on; wrong: field=(value, from, to)."""
        good = dict(alive=1, hp=1, drift=0.1, pulls=0, off=0.1, shown=1, eyeoff=0.02, turn=0.01, running=1, enemies=300)
        lines = []
        for t in range(lo, hi):
            row = dict(good, **{k: v for k, (v, a, b) in wrong.items() if a <= t < b})
            at = (86390+t) % 86400
            lines.append(f'[{at//3600:02}:{at//60%60:02}:{at%60:02}.500] BENCHVIEW t={t} '
                         + ' '.join(f'{k}={v}' for k, v in row.items()))
        return '\n'.join(lines)

    def view_run(self, log, **extra):
        """ABBA, 11 s each from 23:59:55, 15 s apart: seconds 5-16, 20-31, 35-46, 50-61 of view_log."""
        start = time.mktime((2026, 12, 30, 23, 59, 55, 0, 0, -1))
        marks = dict(planned_steps=4, worker_done=True, drive_rc=0, bench_view=bench.BENCH_VIEW, steps_end=start+58,
                     windows=dict(cpu=[start, start+11]),
                     steps=[dict(ini=[f'Mode={n}'], complete=True, target_s=11, stack_target_s=0,
                                 windows=dict(cpu=[start+15*i, start+15*i+11])) for i, n in enumerate('ABBA')])
        marks.update(extra)
        (self.root/'vehiclecrew.log').write_text(log, encoding='utf8')
        with redirect_stdout(io.StringIO()):
            bench.steps_table(self.root, marks)
        return [s.get('invalid') for s in marks['steps']], (self.root/'steps.md').read_text(encoding='utf8'), marks

    def test_view_good(self):
        why, table, marks = self.view_run(self.view_log(alive=(0, 0, 4), eyeoff=(30, 17, 19), running=(0, 64, 80)))
        self.assertEqual(why, [None]*4)   # outside the windows, or after the run itself: no matter
        self.assertIn('## Paired steps', table)
        self.assertEqual(bench._exit_status(0, marks), 0)

    def test_view_wrong_step_is_invalid(self):
        for wrong, text, steps in (
                (dict(alive=(0, 25, 80)), '主角已阵亡', (1, 2, 3)),
                (dict(running=(0, 43, 80)), '任务已结束', (2, 3)),
                (dict(running=(0, 33, 34)), '段后', (1,)),
                (dict(shown=(0, 22, 23)), '没有在显示', (1,)),
                (dict(eyeoff=(40.5, 22, 23)), '不在预定机位', (1,)),
                (dict(turn=(12, 22, 23)), '不在预定机位', (1,)),
                (dict(eyeoff=('nan', 22, 23)), '不在预定机位', (1,)),
                (dict(off=(55, 52, 54)), '离开站位', (3,))):
            with self.subTest(wrong=wrong):
                why, table, marks = self.view_run(self.view_log(**wrong))
                self.assertEqual(tuple(i for i, w in enumerate(why) if w), steps)
                self.assertIn(text, why[steps[0]])
                self.assertTrue(table.startswith('# 未完成'))
                self.assertIn(f'- 第 {steps[0]+1} 段无效：', table)
                self.assertNotIn('## Paired steps', table)
                self.assertEqual(bench._exit_status(0, marks), 1)
                (self.root/'run.json').write_text(json.dumps(marks), encoding='utf8')
                with redirect_stdout(io.StringIO()):
                    self.assertEqual(bench.report160(self.root), 1)

    def test_view_unknown_is_invalid(self):
        why, _, _ = self.view_run('')
        self.assertTrue(all('没有机位记录' in w for w in why))
        why, _, _ = self.view_run(self.view_log(0, 24) + '\n' + self.view_log(29, 80))
        self.assertEqual([bool(w) for w in why], [False, True, False, False])

    def test_dead_player_without_the_view(self):
        """The run of 12-31 whose player died before its second step: no BENCHVIEW line, only the census."""
        log = '\n'.join(f'[00:00:{s:02}.000] PERF OBJECTS enemies 300, player team {n}, friends 40'
                        for s, n in ((0, 1), (5, 1), (12, 0), (20, 0), (30, 0), (45, 0)))
        why, table, _ = self.view_run(log, bench_view=None)
        self.assertEqual([bool(w) for w in why], [False, True, True, True])
        self.assertIn('主角方人数为 0', table)
        self.assertNotIn('## Paired steps', table)

    def test_view_options(self):
        step = ['out', '--step', '11:A=0']
        self.assertEqual(bench._parse_args(step)[1].bench_view, bench.BENCH_VIEW)
        for argv in (['out'], [*step, '--no-bench-view'], [*step, '--burrow']):
            self.assertIsNone(bench._parse_args(argv)[1].bench_view)
        view = bench._parse_args([*step, '--bench-view', 'eye=1,90,3 look=4,5,6.5 stand=-7,8'])[1].bench_view
        self.assertEqual(bench.view_command(view), 'probe benchview on eye=1,90,3 look=4,5,6.5 stand=-7,8')
        for argv in (['out', '--bench-view', 'eye=1,90,3 look=4,5,6 stand=7,8'], [*step, '--bench-view', 'eye=1,2,3'],
                     [*step, '--bench-view', 'eye=1,2,3 look=4,x,6 stand=7,8'],
                     [*step, '--no-bench-view', '--bench-view', 'eye=1,90,3 look=4,5,6 stand=7,8']):
            with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                bench._parse_args(argv)

    def test_run_stops_at_an_invalid_step(self):
        start = time.mktime((2026, 12, 30, 23, 59, 55, 0, 0, -1))
        _, args = bench._parse_args(['out', '--step', '11:A=0', '--step', '11:A=1'])
        marks = dict(bench_view=args.bench_view)
        bench.plan_steps(args, marks)
        gate = Mock()
        gate.writing.return_value = nullcontext()

        def sample(folder, warm, seconds, stacks, top, step, *_, **__):
            step['windows'] = dict(cpu=[start, start+11])
        with (patch.object(bench.perfrun, 'log_mark'), patch.object(bench.perfrun, 'wait_reload', return_value=None),
              patch.object(bench.perfrun, 'sample', sample), patch.object(bench.drive, 'replace_placed'),
              patch.object(bench.drive, 'edit_ini'),
              patch.object(bench.perfrun, 'run_log', return_value=self.view_log(alive=(0, 9, 80)).encode()),
              self.assertRaisesRegex(RuntimeError, 'step 1: .*主角已阵亡')):
            bench.run_steps(args, self.root, None, None, gate, None, marks, Mock(over=None))
        self.assertEqual([s['complete'] for s in marks['steps']], [False, False])

    def test_last_step_busy_retains_all_raw_spans(self):
        _, args = bench._parse_args(['out', '--step', '22:A=0', '--step', '22:A=0', '--step-stacks', '6'])
        marks = {}
        bench.plan_steps(args, marks)
        gate, busy = Mock(), Mock(over=None)
        gate.writing.return_value = nullcontext()
        samples = iter([(1, 23, 23), (40, 55, 52), (60, 69, 66)])

        def span(folder, *_):
            lo, hi, clean = next(samples)
            (Path(folder)/'cpu.txt').write_text(f'raw {lo}')
            if lo == 60:
                busy.over = 'busy budget exhausted'
            return dict(wall=[lo, hi], clean=[lo, clean], cut=hi != clean)

        with (patch.object(bench.perfrun, 'log_mark'), patch.object(bench.perfrun, 'wait_reload', return_value=None),
              patch.object(bench.drive, 'replace_placed'), patch.object(bench.drive, 'edit_ini'),
              patch.object(bench.perfrun.time, 'sleep'), patch.object(bench.perfrun, '_span', span),
              patch.object(bench.perfrun.subprocess, 'run', return_value=Mock(
                  returncode=0, stderr='ran 6000 ms\nwindow_us 24000000 30000000\n')) as run,
              self.assertRaisesRegex(RuntimeError, 'busy budget exhausted')):
            bench.run_steps(args, self.root, None, None, gate, None, marks, busy)
        run.assert_called_once()
        self.assertEqual(marks['windows']['spans'], [[1, 23], [40, 52], [60, 66]])
        self.assertEqual([step['complete'] for step in marks['steps']], [True, False])
        self.assertEqual(marks['steps'][-1]['clean_s'], 18)
        self.assertEqual(sorted(path.read_text() for path in (self.root/'step-02').rglob('cpu.txt')), ['raw 40', 'raw 60'])

    def test_truncated_stack_even_with_success_code(self):
        marks = {}
        with (patch.object(bench.perfrun, '_span', return_value=dict(wall=[1, 23], clean=[1, 23], cut=False)),
              patch.object(bench.perfrun.subprocess, 'run', return_value=Mock(
                  returncode=0, stderr='ran 1000 ms\nwindow_us 25000000 26000000\n'))):
            bench.perfrun.sample(str(self.root), 0, 22, 6, 3, marks, started=Mock(pid=17))
        self.assertIn('incomplete duration', marks['error'])
        self.assertEqual(marks['windows']['stacks'], [25, 26])

    def test_game_exits_or_sampler_truncates(self):
        for alive, expected in [([False], 0), ([True, False], 0), ([True, True, False], 1), ([True]*3, 1)]:
            started, marks = Mock(pid=17), {}
            started.alive.side_effect = alive
            with (patch.object(bench.drive, 'game_pids', return_value=[99, 17]),
                  patch.object(bench.perfrun, '_span', return_value=dict(wall=[1, 23], clean=[1, 23], cut=False)) as span,
                  patch.object(bench.perfrun.subprocess, 'run', return_value=Mock(
                      returncode=6, stderr='window_us 25000000 26000000\nincomplete: target exited')) as run):
                bench.perfrun.sample(str(self.root), 0, 22, 6, 3, marks, started=started)
            self.assertEqual(span.call_count, expected)
            self.assertEqual(run.call_count, int(all(alive)))
            self.assertIn('error', marks)
            if all(alive):
                self.assertIn('target exited', marks['error'])
                self.assertEqual(marks['windows']['stacks'], [25, 26])


if __name__ == '__main__':
    unittest.main()
