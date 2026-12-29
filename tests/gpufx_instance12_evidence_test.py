"""Independent positive and negative cases for the instance handoff ledger."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'pylib'))
from gpufx_instance12_evidence import review


INSTALL = ('INSTANCE12 chain=1 pass=4294967295 writer=palette errors=00000000 requested=2B enabled=2B\n'
           'INSTANCE12 inspect=0 verified=1 groups=1 cached=1 material=1 offlineOnly=1 checks=1/1/1 '
           'proof=1 native=1 pass=4294967295 wide=1\n')
WINDOW = ('RCOV begin version=3 goal=1 sites=53 tap=1FFFFFFFFFFFFF owner=0 changed=0 failed=0 '
          'thread=7 delayMs=50 waitedMs=70\n'
          'RCOV ops frame=1 part=1 data=10FF7AE.1.3.11,10FF736.0.3.4,10FF736.1.3.3,\n'
          'RCOV published frame=1 part=1 data=10FF7AE.3.11.11,10FF736.3.3.3,\n'
          'RCOV frame id=1 worlds=1 calls=18 rows=3 parts=1 untrusted=0 other=0 spill=0 conflict=0 '
          'credits=2 creditParts=1 badCredit=0\n'
          'RCOV end frames=1 goal=1 reason=complete losses=0 menu=0 otherWorld=0 otherPresent=0 lateOwners=0\n')


def line(lane, native=0, **changes):
    stage = (0, 1, 5, 3, 3)[lane]
    depth = stage in (0, 3)
    direct = stage == 1 and native
    attrs = dict(view=lane+1+native, epoch=3, lane=lane, hostPass=1 if stage == 5 else stage, variant=stage,
                 width=100, height=88, slice=max(0,lane-3), proof=int(not native), attempts=1, draws=7,
                 instances=9, indices=1308, issued=7, streams=1, textures=5, packed=65536,
                 compared=0 if native else 8800*{0:4,1:40,3:4,5:12}[stage], changed=0 if native or depth else 5,
                 depth11=3 if depth and not native else 0, depth12=3 if depth and not native else 0,
                 diff=0, mask='00', at='0,0', qualified=int(not native), published=int(bool(native)), replay=0,
                 native=native, nativeDraws=native*7, nativeInstances=native*9, replayed=0, busy=0, uploads=4,
                 frozen=4044, rounded=0, unsafe=0, visibility=0, maxSteps=0, roundedBytes=0,
                 lights=230912 if stage == 5 else 0, faces=6 if stage == 5 else 0,
                 shadows=2 if stage == 5 else 0, alphaDiff=0, status='published' if native else 'identical',
                 hr='00000000', cachedDraws=native*2, materialDraws=native*5,
                 sharedMRT=int(stage==1 and not native), direct=int(bool(direct)),
                 targetsIn=1 if direct or depth else 8 if stage==1 else 2,
                 targetsOut=(1 if direct or depth else 2) if native else 0,
                 samplerSets=1, samplerWrites=0 if native else 5)
    attrs.update(changes)
    return f'INSTANCE12 result pass={stage} '+' '.join(f'{k}={v}' for k,v in attrs.items())+'\n'


ALL = INSTALL+''.join(line(i)+line(i,1)+line(i,120) for i in range(5))+WINDOW


class Evidence(unittest.TestCase):
    def test_full_lane_split(self):
        good = review(ALL,direct=True)
        self.assertTrue(good['verified'], good)
        self.assertEqual(good['native_draws'], 4200)
        self.assertTrue(review(ALL.replace('version=3', 'version=4'))['verified'])
        updated = ALL.replace('samplerSets=1', 'samplerSlots=7 samplerSets=1').replace('samplerWrites=5','samplerWrites=7')
        self.assertTrue(review(updated.replace('faces=6', 'faces=48'))['verified'])
        self.assertFalse(review(updated.replace('faces=6', 'faces=46'))['verified'])
        self.assertFalse(review(updated.replace('samplerWrites=7', 'samplerWrites=5'))['verified'])
        self.assertFalse(review(ALL.replace('version=3', 'version=2'))['verified'])
        wrong = ALL.replace('version=3', 'version=4').replace('10FF736.3.3.3','10FF736.3.5.3')
        self.assertFalse(review(wrong)['verified'])
        self.assertEqual(len(good['active']),5)
        self.assertEqual(good['coverage']['0x10FF7AE']['replaced_inputs'],11)

    def test_missing_or_malformed(self):
        for sample in (ALL.replace(line(2),''), ALL.replace(line(1,1),line(1,1,epoch=5)),
                       ALL.replace(line(4),line(4,slice=0)),
                       ALL.replace(line(3),line(3,depth11=0)),
                       ALL.replace(line(1),line(1,sharedMRT=0)),
                       ALL.replace(line(1),line(1,samplerWrites=0)),
                       ALL.replace(line(1,1),line(1,1,samplerWrites=1)),
                       ALL.replace(line(1,1),line(1,1,samplerSets=2)),
                       ALL.replace(line(2),line(2,lights=0)),
                       ALL.replace(line(1,1),line(1,1,targetsOut=7)),
                       ALL.replace(line(1,1),line(1,1,materialDraws=2)),
                       ALL.replace(line(0),line(0,compared=3)),
                       ALL.replace('10FF736.3.3.3','10FF736.3.6.3'),
                       ALL.replace('10FF736.3.3.3','10FF736.3.2.2'),
                       ALL.replace('badCredit=0','badCredit=1'), ALL.replace('enabled=2B','enabled=29'),
                       ALL.replace(WINDOW,''), ALL+ALL):
            self.assertFalse(review(sample)['verified'])

    def test_colour_tolerance(self):
        changes=dict(diff=4,mask='01',rounded=3,roundedBytes=4,maxSteps=1,status='colour rounding')
        valid = ALL.replace(line(1),line(1,**changes))
        self.assertTrue(review(valid)['verified'])
        for item in (dict(alphaDiff=1),dict(maxSteps=2),dict(unsafe=1),dict(visibility=1),dict(mask='80'),
                     dict(mask='40'),dict(roundedBytes=3),dict(changed=0)):
            self.assertFalse(review(ALL.replace(line(1),line(1,**{**changes,**item})))['verified'])

    def test_independent_epochs(self):
        inside = WINDOW.replace('RCOV frame', line(0, 1)+'RCOV frame')
        split = INSTALL+line(0)+inside+line(1,epoch=9)+line(1,1,epoch=9)
        aggregate = review(split, ('0','1'))
        self.assertEqual(aggregate['active'], ['0'])
        self.assertFalse(aggregate['verified'])
        self.assertTrue(review(split, ('0',))['verified'])
        self.assertFalse(review(split, ('1',), epoch=9)['verified'])
        self.assertTrue(review(split, ('1',), epoch=9, receipt=False)['verified'])
        self.assertFalse(review(split.replace('RCOV end',line(2,epoch=7)+'RCOV end'), ('0',))['verified'])

    def test_prefix_must_replay(self):
        def fail(n):
            return line(1,1,published=0,issued=0,view=12,replay=n,replayed=n,targetsOut=0,status='binding changed',
                        hr='80070057')
        prefix=INSTALL+line(1)+line(1,1)
        self.assertTrue(review(prefix+fail(7)+WINDOW, ('1',))['verified'])
        self.assertFalse(review(prefix+fail(6)+WINDOW, ('1',))['verified'])
        self.assertFalse(review(prefix+fail(7)+line(1,2,view=13,replayed=7)+WINDOW, ('1',))['verified'])


if __name__=='__main__':
    unittest.main()
