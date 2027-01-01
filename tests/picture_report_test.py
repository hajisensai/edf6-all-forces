"""Regressions for the offline picture gates. All times and observations are synthetic."""
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import tempfile
import unittest

import picture_report as pr


CHECKS = [
    'record compared=10 wrong=0 refused=0',
    'poses bound=96 of 100 rewritten=100 blended=100 asCur=0 wrong=0 faults=0',
    'camera drawn=200 blended=200 foreign=2 wrong=0',
    'rounds seen=500 moved=500 jumped=0 strips=100 skipped=1 wrong=0 '
    'sampled=32 issued=450 unbound=0 unsupported=0 frames=120 invalid=0 failed=0',
    'effects cores=100 rows=100 mismatch=1 weather=5 skipped=0 wrong=0',
    'ui layers=1 composed=200 blocked=0 blends=1 unknown=0',
    'uipixels same=0.9995',
    'ring units=30 groups=40 fenced=0 spilled=0 umbra=40 wrong=0',
]


def stamp(t):
    t %= 86400
    return f'[{t//3600:02}:{(t//60)%60:02}:{t%60:02}.000] '


def fixture(threaded=False, delta=None, gpu_jump=.15, start=12345, rate=None):
    result = []
    t = start
    levels = [(8,0),(9,1)] if threaded else [(k,0) for k in [*range(9),*reversed(range(8))]]
    for i,(level,thread) in enumerate(levels):
        result.append(stamp(t)+'PICTURE modes '+' '.join(f'{name}={int(k<level)}'
                                                          for k,name in enumerate(pr.LABELS[1:])))
        for n in range(5 if level >= 8 else 2):
            t += 5
            v = dict(s=5.0, gameMs=round(4+level*.025+(delta or {}).get(i, 0), 3),
                     windows=300, steps=300, presents=600+150*thread,
                     stepMs=4+thread*.4, windowMs=1, pictureMs=1.25, renderMs=3.75,
                     waitMs=0, fenced=60, held=0, late=0)
            if rate:
                rate(v, i, n)
            if n == 0:
                v['gameMs'] = 99   # If a switch row is retained every comparison changes.
            result.append(stamp(t-1)+f'PERF GPU CHECK process={50 if n==0 else 2+gpu_jump*(level>=6)} MHz=500/1500 | extra')
            result.append(stamp(t)+f'PICTURE rate level={level} app={int(level>=8)} thread={thread} '+
                          ' '.join(f'{k}={v[k]}' for k in v))
            if n == 1:
                result.extend(stamp(t)+'PICTURE check '+check for check in CHECKS)
    return result


class PictureAudit(unittest.TestCase):
    def run_cli(self, lines, *args):
        with tempfile.TemporaryDirectory() as root, redirect_stdout(StringIO()) as output:
            sample = Path(root)/'sample.log'
            sample.write_text('\n'.join(lines), encoding='utf-8-sig')
            code = pr.main([str(sample), *args])
            return code, output.getvalue()

    def test_gates_with_switch_rows_and_midnight(self):
        code,text = self.run_cli(fixture(start=86383))
        self.assertEqual(code, 0, text)
        self.assertTrue(text.endswith('RESULT PASS\n'))
        self.assertNotIn('UNCLEAR', text)
        self.assertIn('record wrong=0', text)
        self.assertEqual(self.run_cli(fixture(gpu_jump=.21))[0], 1)
        self.assertEqual(self.run_cli(fixture(gpu_jump=.20))[0], 0)

    def test_uncertain_single_stage_never_excuses_total(self):
        code,text = self.run_cli(fixture(delta={3:.07,13:.02}))
        self.assertEqual(code, 0, text)
        self.assertIn('camera +0.0700 ms limit 0.05 ms UNCLEAR', text)
        code,text = self.run_cli(fixture(delta={3:.045,13:.045}))
        self.assertEqual(code, 1, text)
        self.assertIn('camera cost', text)
        # Each individual step is inside its threshold. The total is 1.3 ms.
        series = [0,.1,.44,.48,.75,1.,1.07,1.15,1.30]
        delta = {i: series[min(i,16-i)]-.025*min(i,16-i) for i in range(17)}
        code,text = self.run_cli(fixture(delta=delta))
        self.assertEqual(code, 1, text)
        self.assertIn('total game CPU', text)

    def test_missing_measurements_never_pass(self):
        for omitted in ('PICTURE rate level=1 ', 'PERF GPU CHECK ', *('PICTURE check '+k+' ' for k in pr.CHECKS)):
            lines = [row for row in fixture() if omitted not in row]
            with self.subTest(omitted=omitted):
                self.assertEqual(self.run_cli(lines)[0], 2)
        self.assertEqual(self.run_cli([])[0], 2)
        self.assertEqual(self.run_cli(['PICTURE installed capable=001','PICTURE check record compared=1 wrong=0 refused=0'])[0], 2)
        self.assertNotEqual(self.run_cli(fixture()+fixture())[0], 0)

    def test_unsupported_or_mixed_launches_cannot_qualify(self):
        marker = 'EDF6VehicleCrew 0.9.0 loading (build test)'
        for prefix in ([marker, marker], ['MISSION start: first', 'MISSION start: second'],
                       ['PICTURE unavailable reason=unsupported requested=040 required=041 active=000 missing=040'],
                       ['PICTURE check record compared=12 wrong=0 refused=1'],
                       ['PICTURE original view=unknown camera=100 count=1']):
            self.assertEqual(self.run_cli([*prefix, *fixture()])[0], 2)
        rows = fixture()
        i = next(i for i, row in enumerate(rows) if 'PICTURE rate level=3 ' in row)
        self.assertEqual(self.run_cli([*rows[:i+1], rows[i], *rows[i+1:]])[0], 2)

    def test_wrong_or_zero_denominators(self):
        for key,replacement,code in (('bound=96', 'bound=90',1), ('unknown=0','unknown=1',1),
                ('faults=0','faults=1',1), ('wrong=0','wrong=1',1), ('foreign=2','foreign=3',1),
                ('skipped=1','skipped=2',1), ('mismatch=1','mismatch=2',1),
                ('spilled=0','spilled=1',1), ('same=0.9995','same=0.9989',1),
                ('cores=100 rows=100 mismatch=1','cores=0 rows=0 mismatch=0',2), ('windows=300','windows=0',2),
                ('issued=450', 'issued=0', 2), ('sampled=32', 'sampled=0', 2),
                ('unbound=0', 'unbound=1', 2), ('unsupported=0', 'unsupported=1', 2),
                ('failed=0', 'failed=1', 1), ('windowMs=1','windowMs=NaN',2), ('gameMs=', 'gameMs=0 gameMs=',2)):
            with self.subTest(field=key):
                rows = [line.replace(key,replacement) for line in fixture()]
                actual,text = self.run_cli(rows)
                self.assertEqual(actual, code, text)

    def test_runtime_switches_and_threaded_thresholds(self):
        for event in ('refused reason=guard','stuck','shadow fault'):
            self.assertEqual(self.run_cli(['PICTURE '+event,*fixture()])[0],1)
        a = fixture(threaded=True)
        self.assertEqual(self.run_cli(a)[0],0)
        self.assertEqual(self.run_cli(a,'--stop-gain','26')[0],1)
        self.assertEqual(self.run_cli(a,'--stop-step','9.9')[0],1)
        self.assertEqual(self.run_cli(a,'--stop-fenced','19')[0],1)
        self.assertEqual(self.run_cli([s.replace('steps=300','steps=280') if 'thread=1' in s else s for s in a])[0],1)
        self.assertEqual(self.run_cli([s for s in a if 'level=8' not in s])[0],2)
        self.assertNotEqual(self.run_cli([s.replace(' app=1 ', ' app=0 ') for s in a])[0],0)

    def test_cumulative_round_counts_reset_only_at_a_boundary(self):
        a = pr.Audit()
        event = CHECKS[3].split(' ', 1)[1]
        a.check('rounds', event)
        a.check('rounds', event.replace('issued=450', 'issued=601'))
        self.assertEqual(a.checks['rounds']['issued'], 601)
        a.check('rounds', event)
        self.assertIn('rounds counters reset within one activation', a.missing)
        b = pr.Audit()
        b.check('rounds', event)
        b.read(['PICTURE modes ' + ' '.join(k+'=0' for k in pr.LABELS[1:])])
        b.check('rounds', event.replace('issued=450', 'issued=12'))
        self.assertFalse(b.missing)
        self.assertEqual(b.checks['rounds']['issued'], 462)

    def test_aggregation_weights_duration_and_uses_only_complete_intervals(self):
        a = pr.Sample(0, 1, dict(s=1,gameMs=6), [2])
        b = pr.Sample(1, 4, dict(s=3,gameMs=2), [4])
        self.assertEqual(pr.mean([a,b], 'gameMs'),3)
        self.assertEqual(pr.mean([a,b], 'gpu'),3.5)
        audit = pr.Audit()
        audit.read(fixture())
        self.assertEqual(len(audit.segments),17)
        self.assertTrue(all(50 not in s.gpu for group in audit.segments for s in group.samples))


if __name__ == '__main__':
    unittest.main()
