"""The observer, an empty trial, or a replay cannot claim an original draw."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'pylib'))
from gpufx_extra_instances12_evidence import review

DEBRIS = 'DEBRIS12 installed=1 verified=1 offlineOnly=1 mode=native mask=F'
EFS = 'EFS12 installed=1 verified=1 offlineOnly=1 mode=native'


def fragment(lane):
    stage = (0, 1, 2, 3, 3)[lane]
    count = 7 if stage == 1 else 1 if stage == 2 else 0
    z = '14/14' if not count else '0/0'
    base = f'epoch=3 lane={lane} pass={stage} '
    header = (f'DEBRIS12 batch {base}view=66 draws=5 submitted=5 replayed=0 copies=5 indices=18 '
              f'uploads=2 packed=65536 frozen=64 extent=32x16 targets={count} slice={int(lane==4)} '
              f'delta=0 visibility=0 alpha=0 mask=00 receipt=1 inputPass={0 if stage==3 else stage} '
              f'unsafe=0 steps=0 rounded=0 hr=00000000 ')
    proof = (header + f'proof=1 qualified=1 published=0 compared={512*{0:4,1:12,7:40}[count]} '
             f'changed={18 if count else 0} z={z} bridges={1+count}/0 status=checked')
    live = (header + f'proof=0 qualified=0 published=1 compared=0 changed=0 z=0/0 '
            f'bridges={1+count}/{1+count} status=active')
    counts = (f'DEBRIS12 summary {base}frames=120 groups=25 calls=300 proof=5 native=5 submitted=1 '
              'replayed=2 rejected=0 busy=0 extra=0 interruptions=0 uploads=2 instances=5 indices=18 '
              'choice=5 peak=5 receipts=1 publishedReceipt=1 halted=0')
    return '\n'.join((proof,live,counts))


def quad(profile=0):
    lights = '64/260/260/260' if profile & 1 else '0/0/0/0'
    constants = '608/192/608/192/400' if profile & 1 else '608/192/608/192/0'
    base = (f'EFS12 draw epoch=3 view=20 profile={profile} count=6 copies=2 original=1 proofs=1 approved=1 '
            f'fallback=0 extra=0 submitted=1 width=96 height=64 topology=4 ib=2 mask=1 format=10 depth=104 '
            f'blend=506 constants={constants} streams=16/48/64/16 lights={lights} maps=1 packed=4810 '
            f'missing=0 added=0 alpha=0 nonfinite=0 leaks=0 peak=0 peakAbs=0 peakRel=0 '
            'noticeable=0 energy=0 cluster=0 overflow=0 stopped=0 hr=00000000 ')
    first = base + ('calls=1 native=0 instances=0 proof=1 checked=1 published=0 pixels=6144 changed=32 '
                    'drawn=32 delta=0 checks=1 status=exact')
    live = base + ('calls=2 native=1 instances=2 proof=0 checked=0 published=1 pixels=0 changed=0 '
                   'drawn=0 delta=0 checks=0 status=active')
    return first+'\n'+live


class Receipt(unittest.TestCase):
    def test_stage_routes(self):
        text = '\n'.join([DEBRIS]+[fragment(i) for i in range(5)])
        r = review(text,rcov=False)
        self.assertTrue(r['verified'],r)
        self.assertEqual(len(r['observed']),5)
        self.assertFalse(r['complete'])
        self.assertFalse(review(text)['verified'])
        self.assertFalse(review(text,rcov=False,require_quad=True)['verified'])

    def test_invalid_debris(self):
        text = '\n'.join((DEBRIS,fragment(0),fragment(1),fragment(4)))
        for before, after in (('qualified=1','qualified=0'),('epoch=3','epoch=2'),('native=5','native=0'),
                              ('delta=0','delta=42'),('alpha=0','alpha=8'),('visibility=0','visibility=1'),
                              ('receipt=1','receipt=2'),('inputPass=0','inputPass=3'),('z=14/14','z=14/13'),
                              ('z=14/14','z=0/0'),('slice=1','slice=0'),('frozen=64','frozen=63'),
                              ('bridges=8/8','bridges=8/7'),('submitted=5','submitted=4'),('published=1','published=0'),
                              ('mode=native','mode=proof'),('calls=300','calls=11'),('offlineOnly=1','offlineOnly=0')):
            self.assertIn(before,text)
            self.assertFalse(review(text.replace(before,after),rcov=False)['verified'], before)

    def test_quad_variants(self):
        for i in range(4):
            log=EFS+'\n'+quad(i)
            result=review(log,rcov=False,required=(),require_quad=True)
            self.assertTrue(result['verified'],result)
            self.assertEqual(result['quad_profiles'],[i])
            self.assertFalse(result['complete'])

    def test_invalid_quad(self):
        log=EFS+'\n'+quad(3)
        for before, after in (('alpha=0','alpha=1'),('added=0','added=1'),('drawn=32','drawn=30'),
                              ('changed=32','changed=0'),('pixels=6144','pixels=6000'),('peak=0','peak=nan'),
                              ('lights=64/','lights=260/'),('depth=104','depth=114'),('format=10','format=26'),
                              ('608/192/608','608/144/608'),('submitted=1','submitted=0'),('published=1','published=0'),
                              ('overflow=0','overflow=1'),('checks=1','checks=0'),('mode=native','mode=inspect')):
            self.assertIn(before,log)
            self.assertFalse(review(log.replace(before,after),rcov=False,required=(),require_quad=True)['verified'],before)


if __name__ == '__main__':
    unittest.main()
