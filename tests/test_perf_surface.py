"""Offline checks for the native render-size witnesses, without launching a game."""
from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'pylib'))
from perf_surface import review, review_window  # noqa: E402

REQUEST = ('PERF SURFACE request=3840x2160x8 source=1920x1080 client=1920x1080 mode=2 samples=8 '
           'quality=FFFFFFFF hidden=1 driver=1 eligible=1')
DIRECT = 'PRESENT12 direct 3840x2160 source_samples=8 format=28 status=00000000 active'
FLIP = ('FLIP swap chain 3840x2160: flip discard, 2 buffers, windowed 1, tearing 1, waitable 0 (queue 0) '
        '(the game asked: effect 0, 1 buffer(s), flags 0x2)')
DEVICE = ('PERF SURFACE device=3840x2160 wrapper=3840x2160 colour=3840x2160x8 chain=3840x2160x1 '
          'present=3840x2160x1 client=1920x1080 unchanged=1 verified=1')
CHAIN = ('PERF RENDER swap chain 3840x2160 60/1 Hz, 2 buffer(s), swap effect 4, '
         'flags 0x802, windowed 1, samples 1')
TARGETS = ('PERF SURFACE targets=3840x2160 rect=3840x2160 hdr=5/5 depth=2/2 gbuffer=8/8 '
           'scratch=4/4 half=1920x1080 client=1920x1080 unchanged=1 offline=1 verified=1')
VIEW = 'PERF SURFACE viewport=3840x2160 origin=0,0 count=1 verified=1'
EDGE_TARGETS = ('RVIEW targets=before extent=3840x2160 rect=3840x2160 hdr=5/5 depth=2/2 gbuffer=8/8 '
                'scratch=4/4 slot=0,0 renderer=0,0 client=1920x1080 physical=1 offline=1 verified=1')
EDGE_OUTPUT = ('RVIEW output=before chain=3840x2160x1 buffers=2/2 flip=4 windowed=1 colour=3840x2160x8 '
               'format=28 quality=FFFFFFFF viewport=3840x2160 origin=0,0 count=1 sameContext=1 verified=1')
POST = ('RENDER DX12 post full frames=1 native=1 fallback=0 dispatches=14 scratch=1920x1080 '
        'fmt=10/10 status=active hr=00000000 direct=1/1/0 draws=1 privateScratch=4 '
        'scratchBytes=53913600 extent=3840x2160')
HUD = 'HUD draw 3840x2160 (screen 3840x2160, scale 2.000): 0 readout(s)'
DEPTH = ('FIELD12 pass=0 objectFn=10EE90 batch=0 rtv=0/0 dsv=40/3/0 3840x2160 samples=1 '
         'z=1/write1/func4 vp=1/0,0,3840,2160 topo=4')
SHADOW = DEPTH.replace('pass=0', 'pass=3').replace('3840x2160', '2048x2048').replace('3840,2160', '2048,2048')


def present(n, waits=0):
    return f'PRESENT12 direct frames={n} ring_waits={waits}'


START = [REQUEST, DIRECT, FLIP, DEVICE, CHAIN, present(1)]
# The load can span one or more native counter increments before the first
# active camera. Targets may precede a counter or follow it on a busy frame.
ROWS = START + [present(600), POST, HUD, SHADOW, DEPTH, TARGETS, VIEW,
                TARGETS, present(1200), VIEW, present(1800), TARGETS, VIEW]


def stamped(rows):
    return '\ufeff' + '\r\n'.join(f'[{("23:59:59" if i < 9 else "00:00:01")}.{i:03}] {line}'
                                 for i, line in enumerate(rows))


class PerfSurfaceTests(unittest.TestCase):
    def reject(self, rows):
        actual = review(stamped(rows))
        self.assertFalse(actual['verified'], rows)
        self.assertTrue(actual['problems'])
        return actual

    def test_hidden_1080_client_full_render(self):
        result = review(stamped(ROWS))
        self.assertTrue(result['verified'], result)
        self.assertEqual(result['problems'], [])
        self.assertEqual((result['source'], result['client'], result['device']),
                         ('1920x1080', '1920x1080', '3840x2160'))
        self.assertEqual((result['targets'], result['viewports'], result['presented']), (3, 3, 1800))
        self.assertTrue(result['offline'] and result['unchanged'])
        self.assertEqual(result['first']['presented'], 600)
        self.assertEqual(result['last']['presented'], 1800)

    def test_real_4k_desktop_and_unrelated_telemetry(self):
        simple = '\n'.join(START + [TARGETS, VIEW])
        actual = review(simple.replace('source=1920x1080', 'source=3840x2160')
                        .replace('client=1920x1080', 'client=3840x2160')
                        .replace('mode=2', 'mode=0').replace('60/1 Hz', '159/1 Hz'))
        self.assertTrue(actual['verified'], actual)
        self.assertEqual(actual['mode'], 0)
        self.assertEqual(actual['source'], actual['device'])
        self.assertTrue(review(stamped(ROWS + ['PERF OTHER verified=0', 'FIELD12 refused unrelated']))['verified'])

    def test_hidden_wide_can_only_use_verified_zero_origin(self):
        origin = 'PERF SURFACE slotOrigin=0,0 screenOrigin=0,0 physical=1'
        for visible, x in [('1920x1080',512),('2944x1080',0)]:
            isolation = (f'PERF SURFACE isolate=2944x1080 visible={visible} content=1920x1080 '
                         f'offset={x},0 visual=3840x2160 origin=0,0 sites=20')
            rows=[]
            for row in ROWS:
                if row == DEVICE:
                    rows.append(isolation)
                if row == TARGETS:
                    rows.append(origin)
                rows.append(row.replace('source=1920x1080','source=2944x1080')
                            .replace('client=1920x1080','client=2944x1080'))
            accepted=review(stamped(rows))
            self.assertTrue(accepted['verified'],accepted)
            self.assertEqual(accepted['isolated']['offset'],[x,0])
            self.assertEqual(accepted['origins'],3)
            for field,value in [('offset',f'{512-x},0'),('sites','19'),('visual','2944x1080'),
                                ('origin','512,0'),('content','2944x1080'),('visible','3840x2160')]:
                self.reject([re.sub(r'\b'+field+r'=\S+',field+'='+value,r) if r==isolation else r for r in rows])
            for key,value in [('slotOrigin=0','slotOrigin=512'),('screenOrigin=0','screenOrigin=512'),
                              ('physical=1','physical=0')]:
                self.reject([r.replace(key,value) for r in rows])
            for key,value in [('client=2944x1080','client=1920x1080'),('mode=2','mode=0'),
                              ('hidden=1','hidden=0'),('driver=1','driver=0')]:
                self.reject([r.replace(key,value) for r in rows])
            self.reject([r for r in rows if r!=isolation])
            one_less=rows.copy();one_less.remove(origin)
            self.reject(one_less)
            self.reject(rows+[origin])
            self.reject(rows+[isolation])
            self.reject(ROWS+[isolation])

    def test_independent_render_window_requires_two_live_edges(self):
        targets, output = EDGE_TARGETS, EDGE_OUTPUT
        census = ['RCOV begin version=3 goal=1 sites=53 tap=1FFFFFFFFFFFFF '
                  'owner=0 changed=0 failed=0 thread=7 delayMs=0 waitedMs=0',
                  'RCOV ops frame=1 part=1 data=10FF7AE.0.3.4,',
                  'RCOV frame id=1 worlds=1 calls=4 rows=1 parts=1 untrusted=0 other=0 '
                  'spill=0 conflict=0 credits=0 creditParts=0 badCredit=0',
                  'RCOV end frames=1 goal=1 reason=complete losses=0 menu=0 otherWorld=0 otherPresent=0 lateOwners=0']
        edges=[targets,output,*census,targets.replace('before','after'),output.replace('before','after')]
        valid=START+[TARGETS,VIEW]+edges
        self.assertTrue(review_window(stamped(valid))['verified'])
        # Later travel left no camera in the second epoch. This must
        # not turn the full-run checker green, nor taint an earlier trace.
        later=valid+[present(600),present(1200),TARGETS,VIEW]
        self.assertFalse(review(stamped(later))['verified'])
        self.assertTrue(review_window(stamped(later))['verified'])
        for edge in edges:
            changed=valid.copy()
            changed.remove(edge)
            self.assertFalse(review_window(stamped(changed))['verified'],edge)
        for before,after in [('sameContext=1','sameContext=0'),('format=28','format=24'),('flip=4','flip=3'),
                             ('buffers=2/2','buffers=1/2'),('slot=0,0','slot=512,0'),('viewport=3840','viewport=1920'),
                             ('physical=1','physical=0'),('gbuffer=8/8','gbuffer=7/8'),('client=1920','client=2944'),
                             ('worlds=1','worlds=2'),('losses=0','losses=1')]:
            modified=START+[TARGETS,VIEW]+[e.replace(before,after) for e in edges]
            self.assertFalse(review_window(stamped(modified))['verified'],(before,after))
        self.assertFalse(review_window(stamped(valid+[output]))['verified'])
        self.assertFalse(review_window(stamped(valid[1:]))['verified'])

    def test_every_required_stage(self):
        self.assertFalse(review('')['verified'])
        self.reject([DIRECT, CHAIN, present(1), TARGETS, VIEW])
        for stage in (REQUEST, DIRECT, DEVICE, CHAIN, TARGETS, VIEW, 'PRESENT12 direct frames='):
            with self.subTest(stage=stage):
                self.reject([row for row in ROWS if not row.startswith(stage)])
        for duplicate in (REQUEST, DIRECT, DEVICE, CHAIN):
            self.reject(ROWS + [duplicate])

    def test_bad_requests_and_changed_client(self):
        for bad in ('request=1920x1080x8', 'source=1280x720', 'client=0x0', 'mode=1', 'mode=3',
                    'samples=4', 'quality=00000000', 'hidden=0', 'driver=0', 'eligible=0'):
            field = bad.split('=')[0]
            old = next(s for s in REQUEST.split() if s.startswith(field + '='))
            with self.subTest(bad=bad):
                self.reject([REQUEST.replace(old, bad)] + ROWS[1:])
        for stage in (DEVICE, TARGETS):
            for before, after in [('client=1920x1080', 'client=3840x2160'), ('unchanged=1', 'unchanged=0')]:
                rows = ROWS.copy()
                rows[rows.index(stage)] = stage.replace(before, after)
                self.assertFalse(self.reject(rows)['unchanged'])
        rows = ROWS.copy()
        rows[-2] = TARGETS.replace('offline=1', 'offline=0')
        self.assertFalse(self.reject(rows)['offline'])

    def test_device_targets_and_viewport(self):
        for stage, fields in (
            (DEVICE, ('device', 'wrapper', 'colour', 'chain', 'present', 'verified')),
            (TARGETS, ('targets', 'rect', 'hdr', 'depth', 'gbuffer', 'scratch', 'half', 'verified')),
            (VIEW, ('viewport', 'origin', 'count', 'verified')),
        ):
            for field in fields:
                token = next(s for s in stage.split() if s.startswith(field + '='))
                rows = ROWS.copy()
                # A good later sample cannot repair a broken earlier one.
                rows[rows.index(stage)] = stage.replace(token, field + '=0')
                with self.subTest(stage=field):
                    self.reject(rows)
            self.reject(ROWS + [stage + ' verified=0'])
        for part in ('colour=3840x2160x8', 'chain=3840x2160x1', 'present=3840x2160x1'):
            self.reject([r.replace(part, part[:-1] + ('1' if part.endswith('8') else '8')) for r in ROWS])
        for ratio in ('hdr=5/5', 'depth=2/2', 'gbuffer=8/8', 'scratch=4/4'):
            self.reject([r.replace(ratio, ratio[:-3] + '1/1') for r in ROWS])

    def test_interrupted_series(self):
        for sequence in ([VIEW, TARGETS], [TARGETS, TARGETS, VIEW, VIEW], [TARGETS, VIEW, TARGETS],
                         [TARGETS, VIEW, TARGETS, VIEW], [TARGETS, present(600), VIEW, present(1200)],
                         [TARGETS, VIEW, present(600), present(1200), TARGETS, VIEW]):
            self.reject(START + sequence)
        for bad in (present(1200), present(0), present(1), present(600, 601)):
            self.reject(START + [TARGETS, VIEW, bad, TARGETS, VIEW])
        self.reject(START + [present(600, 3), TARGETS, VIEW, present(1200, 2), TARGETS, VIEW])
        self.reject(ROWS[1:] + [REQUEST])
        self.reject(ROWS + ['PERF SURFACE refused reason=network'])
        self.reject(ROWS + ['PRESENT12 submission failed hr=887a0005'])
        self.reject(ROWS + ROWS)

    def test_other_render_evidence_cannot_contradict_the_receipt(self):
        for broken in (DIRECT.replace('3840', '1920'), DIRECT.replace('samples=8', 'samples=1'),
                       DIRECT.replace('00000000', '80070057'), CHAIN.replace('windowed 1', 'windowed 0'),
                       CHAIN.replace('samples 1', 'samples 8'), FLIP.replace('3840', '1920'),
                       POST.replace('extent=3840', 'extent=1920'), POST.replace('scratch=1920', 'scratch=960'),
                       'RENDER DX12 post texture 1920x1080 imported=1', HUD.replace('screen 3840', 'screen 1920'),
                       DEPTH.replace('3840x2160', '1920x1080'), DEPTH.replace('3840,2160', '1920,1080')):
            with self.subTest(broken=broken):
                self.reject(ROWS + [broken])

    def test_saved_runs_when_present(self):
        build = Path(__file__).resolve().parents[1] / 'build'
        for label, expected in (('city-dense45', True), ('earth-basin45', False)):
            path = build / label / 'vehiclecrew.log'
            if not path.is_file():
                continue
            result = review(path.read_text(encoding='utf8', errors='replace'))
            self.assertEqual(result['verified'], expected, (label, result))
            if expected:
                self.assertEqual((result['targets'], result['viewports']), (10, 10))


if __name__ == '__main__':
    unittest.main()
