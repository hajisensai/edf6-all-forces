"""Independent HUD controls and per-map accounting without GPU or game access."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'pylib'))
sys.path.insert(0,str(Path(__file__).resolve().parent/'autopilot'))
from hud_pass_check import review
from streamworld_fringe_analyze import lifecycle

SETUP = ('UI12 hud installed=1 verified=1 mode=native offlineOnly=1\n'
         'UI12 radar installed=1 verified=1 calls=8 mode=native offlineOnly=1\n'
         'UI12 glyph installed=1 verified=1 pages=1 offlineOnly=1 mode=native\n')
MAP = 'STREAMWORLD map NW_DANTI01: test\n'
PROOF = ('UI12 hud proof generation=3 extent=3840x2160 count=2 samples=66355200 pixels=8294400 changed=1024 '
         'visible=128 errors=0/0 stencil=1 bands=9/9 original=2 approved=1 hr=00000000 result=checked '
         'actualDraws=3 occupiedCells=300 totalCells=32400 radar=0 rounding=64/8 outside=0 alphaDiff=0 '
         'peakRGB=1 family=0 textVertices=0 copies=0\n')
ONE = ('UI12 hud summary generation=3 attempted=7 captured=6 published=4 stock=2 refused=1 proofs=1 accepted=1 '
       'batches=1 indirect=9 checkedBatches=1 checkedInputs=4 actualDraws=5 occupiedCells=1964 totalCells=32400 '
       'conservative=0 radar=0 radarBatches=0 glyph=0 glyphBatches=0 glyphVertices=0 copies=0 '
       'plans12=2 streamTiles=2 packIndirect11=18 returnIndirect11=18 panel=4 outline=0 plain=0 retired=0\n')
BASE = SETUP+MAP+PROOF+ONE
RADAR = PROOF.replace('family=0','family=1').replace('radar=0','radar=1')
OUTLINE = (PROOF.replace('family=0','family=2').replace('count=2','count=1').replace('original=2','original=1')
           .replace('textVertices=0 copies=0','textVertices=66 copies=1'))
PLAIN = OUTLINE.replace('family=2','family=3')
ALL = ('UI12 hud summary generation=3 attempted=14 captured=14 published=8 stock=6 refused=0 proofs=4 accepted=4 '
       'batches=4 indirect=45 checkedBatches=4 checkedInputs=8 actualDraws=9 occupiedCells=4000 totalCells=129600 '
       'conservative=0 radar=2 radarBatches=1 glyph=2 glyphBatches=2 glyphVertices=132 copies=2 '
       'plans12=8 streamTiles=12 packIndirect11=72 returnIndirect11=72 panel=4 outline=1 plain=1 retired=0\n')
FULL = SETUP+MAP+PROOF+RADAR+OUTLINE+PLAIN+ALL


class HudCheck(unittest.TestCase):
    def verified(self,text,**args):
        result = review(text,**args)
        self.assertTrue(result['verified'],result['problems'])
        return result

    def invalid(self,text,**args):
        result = review(text,**args)
        self.assertFalse(result['verified'])
        self.assertTrue(result['problems'])

    def test_real_inputs_and_arguments(self):
        receipt = self.verified(BASE)
        self.assertFalse(receipt['complete'])
        self.assertEqual((receipt['published'],receipt['indirect'],receipt['actualDraws']),(4,9,5))
        self.assertEqual(receipt['generations']['3']['unobserved'],['radar','outline','plain'])
        self.assertTrue(self.verified(FULL,official=True)['complete'])
        # A later counter read cannot constitute another native publication.
        self.assertEqual(self.verified(BASE+ONE)['published'],4)

    def test_unchanged_and_invisible_controls_do_not_authorize(self):
        empty = (PROOF.replace('changed=1024','changed=0').replace('visible=128','visible=0')
                 .replace('rounding=64/8','rounding=0/0').replace('peakRGB=1','peakRGB=0'))
        self.invalid(SETUP+MAP+empty+ONE)
        self.invalid(SETUP+MAP+empty.replace('approved=1','approved=0')+ONE.replace('accepted=1','accepted=0'))
        self.invalid(BASE.replace('original=2','original=1'))

    def test_eight_sample_coverage_and_colour(self):
        for old,new in (('samples=66355200','samples=8294400'),('pixels=8294400','pixels=8294399'),
                        ('extent=3840x2160','extent=1920x1080'),('bands=9/9','bands=8/9'),
                        ('errors=0/0','errors=0/1'),('errors=0/0','errors=1/0'),('outside=0','outside=1'),
                        ('alphaDiff=0','alphaDiff=1'),('peakRGB=1','peakRGB=2'),('rounding=64/8','rounding=65/8'),
                        ('rounding=64/8','rounding=64/9'),('changed=1024','changed=0'),('actualDraws=3','actualDraws=19'),
                        ('occupiedCells=300','occupiedCells=32401'),('hr=00000000','hr=80004005')):
            with self.subTest(field=old):
                self.invalid(BASE.replace(old,new,1))

    def test_family_independence(self):
        self.invalid(FULL.replace(OUTLINE,PLAIN))
        self.invalid(FULL.replace(RADAR,PROOF))
        self.invalid(FULL.replace('textVertices=66','textVertices=65'))
        self.invalid(FULL.replace('radar=1','radar=0'))
        self.invalid(FULL.replace('copies=2','copies=0'))
        self.invalid(FULL.replace('glyph=2','glyph=1'))
        self.invalid(FULL.replace('outline=1','outline=0'))
        self.invalid(FULL.replace('indirect=45','indirect=36'))
        self.invalid(BASE+RADAR)
        self.invalid(BASE.replace('family=0','family=0 family=0'))

    def test_proof_mode_is_not_publication(self):
        sample = (SETUP+MAP+PROOF).replace('mode=native','mode=proof')
        self.assertFalse(self.verified(sample,mode='proof')['complete'])
        self.invalid(sample+ONE,mode='proof')
        self.invalid(SETUP+MAP+PROOF)
        self.invalid(SETUP+MAP+ONE)

    def test_accounting(self):
        for old,new in (('captured=6','captured=4'),('attempted=7','attempted=9'),('proofs=1','proofs=0'),
                        ('accepted=1','accepted=0'),('checkedInputs=4','checkedInputs=5'),
                        ('actualDraws=5','actualDraws=3'),('conservative=0','conservative=6'),
                        ('indirect=9','indirect=1'),('plans12=2','plans12=1'),('streamTiles=2','streamTiles=1'),
                        ('packIndirect11=18','packIndirect11=0'),('returnIndirect11=18','returnIndirect11=9'),
                        ('checkedBatches=1','checkedBatches=0'),('panel=4','panel=0')):
            with self.subTest(field=old):
                self.invalid(BASE.replace(old,new))
        self.invalid(BASE+ONE.replace('occupiedCells=1964','occupiedCells=1200'))

    def test_gpu_readback_lag(self):
        early = (ONE.replace('checkedBatches=1','checkedBatches=0').replace('checkedInputs=4','checkedInputs=0')
                 .replace('actualDraws=5','actualDraws=0').replace('occupiedCells=1964','occupiedCells=0')
                 .replace('totalCells=32400','totalCells=0'))
        data = self.verified(SETUP+MAP+PROOF+early)
        self.assertEqual((data['published'],data['actualDraws']),(4,0))
        self.assertFalse(data['complete'])
        self.assertEqual(self.verified(SETUP+MAP+PROOF+early+ONE)['actualDraws'],5)

    def test_reopen_or_reuse_is_never_a_new_receipt(self):
        other = MAP.replace('NW_DANTI01','AF_PLACE_SHINJUKU')
        retire = ONE.replace('retired=0','retired=1')
        second = (PROOF+ONE).replace('generation=3','generation=6')
        self.assertEqual(self.verified(BASE+other+second+retire)['published'],8)
        self.invalid(BASE+other+retire)
        self.invalid(BASE+other+ONE)
        self.invalid(BASE+MAP+PROOF+ONE)
        self.invalid(BASE+MAP+second+retire+retire)
        self.invalid(BASE+MAP+second.replace('generation=6','generation=1'))
        self.invalid(BASE+other+ONE.replace('generation=3','generation=6'))
        self.invalid(SETUP+PROOF+ONE+MAP+second)
        self.invalid(BASE.replace('outside=0','outside=1')+other+second)
        self.assertEqual(self.verified(BASE+MAP+second+retire)['generations']['3']['scene'],0)

    def test_installation_and_faults(self):
        setup = SETUP.splitlines()[0]+'\n'
        self.verified(setup+MAP+PROOF+ONE)
        self.invalid(setup+MAP+PROOF+ONE,official=True)
        self.invalid(BASE.replace('calls=8','calls=7'))
        self.invalid(BASE.replace('offlineOnly=1','offlineOnly=0'))
        self.invalid(BASE+'UI12 hud rejected generation=3 reason=bad hr=80004005 completedBands=2 stock=4')
        self.invalid(BASE+'UI12 hud unavailable n=2 extent=3840x2160 reason=allocation hr=8007000E radar=0 part=0')

    def test_lifecycle_hud_and_trail_switches(self):
        target = dict(map='NW_DANTI01')
        def check(text, ini):
            result = dict(targets=[target],entries=[dict(target=target,problems=[])],
                          ini=ini,rc=0,unrestored=False,game_running=False,placed_files_remaining=False)
            lifecycle(result,text)
            return result
        text = 'UI12 terminal=1 verified=1 hud=1 trails=0\n'+FULL
        self.assertTrue(check(text,['NativeHud12=1'])['ok'])
        self.assertFalse(check(FULL,['NativeHud12=1'])['ok'])
        self.assertFalse(check(MAP,['NativeHud12=1'])['ui12_hud']['verified'])
        self.assertFalse(check(MAP,['NativeTrails12=1'])['ui12_trails']['verified'])
        self.assertFalse(check(text,['NativeTrails12=1','NativeHud12=1'])['ok'])


if __name__=='__main__':
    unittest.main()
