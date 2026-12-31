"""No strip is credited from a survey, the wrong map or a different IA proof."""
import unittest

from trail_pass_check import review


INSTALL = ("UI12 stream source=1 terminal=1\n"
           "UI12 trails installed=1 verified=1 indexed=1 mode=native offlineOnly=1 original=0/0 verifiedSites=1/1\n")
MAP = "STREAMWORLD map NW_DANTI01: test\n"
PROOF = ("UI12 trails proof generation=3 site=1155CDE key=1 extent=3840x2160 fmt=98 mips=10 blend=5/6 "
         "depthFunc=4 indexed=1 stride=40 vertices=4 indices=4 directEligible=1 pixels=8294400 "
         "changed=1024 different=0 accepted=1 result=exact hr=00000000 drawn=1024 missing=0 extra=0 "
         "alphaDiff=0 nonfinite=0 leaks=0 peakAbs=0 peakRel=0 peakDisplay=0 noticeable=0 "
         "cluster=0 power=0 overflow=0 checks=1 ticket=1 lighting=0 borrowed=0 reason=exact\n")
START = ("UI12 trails publish generation=3 stage=first site=1155CDE key=1 ticket=1 indexed=1 stride=40 "
         "lighting=0 direct=1 depth=1 borrowed=0 published=1 early=1\n")
NEXT = START.replace("stage=first","stage=active").replace("published=1 early=1","published=9 early=8")
TOTALS = ("UI12 trails summary generation=3 stage=active requests=13 eligible=11 other=2 proofs=1 accepted=1 "
          "published=9 indexed=9 particles=9 shared=9 privateDepth=9 expandedMips=90 stock=1 decodeDispatches=18 "
          "exact=1 bounded=0\n"
          "UI12 trailPages generation=3 stage=active appended=1 bytes=1680 peak=2 inFlight=1 pendingProof=0 "
          "cached=0 copies11=20 decode12=18\n"
          "UI12 trailStream generation=3 stage=active early=8 terminalPublished=1 mappedBuffersSaved=16 bytesSaved=1344\n")
SAMPLE = PROOF+START+NEXT+TOTALS
BASE = INSTALL+MAP+SAMPLE


class TrailPassCheck(unittest.TestCase):
    def check(self, text, mode='native'):
        result = review(text,mode)
        self.assertTrue(result['verified'],result['problems'])
        return result

    def refused(self, text):
        result=review(text)
        self.assertFalse(result['verified'])
        self.assertTrue(result['problems'])

    def test_actual_publications(self):
        out=self.check(BASE)
        self.assertFalse(out['complete'])
        self.assertEqual((out['published'],out['stock'],out['early'],out['saved_maps']), (9,1,8,16))
        self.assertEqual(out['sites'],{'billboard':9})
        self.assertEqual(out['pages']['inFlight'],1)

    def test_alpha_visibility_and_physical_errors(self):
        for old,new in (("extra=0","extra=1"),("missing=0","missing=1"),("nonfinite=0","nonfinite=1"),
                        ("alphaDiff=0","alphaDiff=1"),("leaks=0","leaks=1"),("overflow=0","overflow=1"),
                        ("peakDisplay=0","peakDisplay=.51"),("peakAbs=0","peakAbs=nan"),
                        ("checks=1","checks=2"),("changed=1024","changed=0"),
                        ("pixels=8294400","pixels=8294399"),("hr=00000000","hr=80004005")):
            with self.subTest(old=old):
                self.refused(BASE.replace(old,new,1))

    def test_bounded_colour(self):
        sample=BASE.replace("different=0","different=1").replace("result=exact","result=bounded")
        sample=sample.replace("peakDisplay=0","peakDisplay=.18").replace("power=0","power=140")
        sample=sample.replace("exact=1 bounded=0","exact=0 bounded=1")
        self.assertEqual(self.check(sample)['bounded'],1)
        self.refused(sample.replace('power=140','power=9000'))

    def test_binding_and_count_errors(self):
        for old,new in (("verified=1","verified=0"),("stride=40","stride=52"),("stage=first","stage=active"),
                        ("ticket=1","ticket=2"),("direct=1","direct=0"),("source=1","source=0"),
                        ("generation=3","generation=2"),("eligible=11","eligible=10"),
                        ("mappedBuffersSaved=16","mappedBuffersSaved=15"),("bytesSaved=1344","bytesSaved=1761"),
                        ("inFlight=1","inFlight=2"),("peak=2","peak=17"),("appended=1","appended=11"),
                        ("checked=1","checked=2"),("stock=1","stock=1 stock=1")):
            if old in BASE:
                with self.subTest(old=old):
                    self.refused(BASE.replace(old,new,1))

    def test_unfunded_material_and_stale_ticket(self):
        self.refused(BASE.replace(START,""))
        self.refused(BASE.replace(PROOF,""))
        self.refused(BASE.replace(NEXT,NEXT.replace('key=1','key=2')))
        self.refused(BASE.replace(NEXT,PROOF.replace('ticket=1','ticket=2')+NEXT))
        empty=PROOF.replace('=1024','=0').replace('accepted=1','accepted=0').replace('result=exact','result=empty')
        self.refused(BASE.replace(PROOF,empty))

    def test_scene_transitions_and_delayed_retirement(self):
        next_map=MAP.replace('NW_DANTI01','AF_PLACE_SHINJUKU')
        second=SAMPLE.replace('generation=3','generation=5')
        old=TOTALS.replace('stage=active','stage=retire')
        out=self.check(BASE+next_map+second+old)
        self.assertEqual(out['published'],18)
        self.assertEqual(out['generations']['5']['scene'],1)
        self.refused(BASE+next_map+old)
        self.refused(BASE+next_map+second+TOTALS)
        self.refused(BASE+next_map+SAMPLE)
        self.refused(BASE+next_map+second[:-20])

    def test_lit_stage_identity(self):
        for value,stage in ((1,'pixel_lit'),(2,'vertex_lit')):
            text=BASE.replace('1155CDE','1155525').replace('stride=40','stride=52')
            text=text.replace('lighting=0',f'lighting={value}').replace('particles=9','particles=0')
            text=text.replace('bytes=1680','bytes=2160').replace('bytesSaved=1344','bytesSaved=1728')
            text=text.replace('borrowed=0','borrowed=1')
            self.assertEqual(self.check(text)['lighting'][stage],9)
            self.refused(text.replace('borrowed=1','borrowed=0',1))
            self.refused(text.replace('indices=4','indices=5'))

    def test_proof_does_not_count_as_native(self):
        data=BASE.replace('mode=native','mode=proof')
        self.refused(data)
        self.assertFalse(review(data,'proof')['verified'])
        only = ('UI12 trails summary generation=3 stage=active requests=1 eligible=1 other=0 proofs=1 accepted=1 '
                'published=0 indexed=0 particles=0 shared=0 privateDepth=0 expandedMips=0 stock=0 decodeDispatches=0 exact=1 bounded=0\n'
                'UI12 trailPages generation=3 stage=active appended=0 bytes=168 peak=1 inFlight=0 pendingProof=0 '
                'cached=0 copies11=4 decode12=0\n'
                'UI12 trailStream generation=3 stage=active early=0 terminalPublished=0 mappedBuffersSaved=0 bytesSaved=0\n')
        proof=INSTALL.replace('mode=native','mode=proof')+MAP+PROOF+only
        self.assertEqual(self.check(proof,'proof')['published'],0)
        self.refused(proof.replace('mode=proof','mode=native'))

    def test_legacy_and_non_report_diagnostics_cannot_claim_a_publication(self):
        self.refused("UI12 trails installed=1 verified=1 indexed=1 mode=native offlineOnly=1 original=1/1 verifiedSites=1/1\n")
        self.refused(INSTALL+MAP+PROOF+TOTALS)
        self.refused(BASE.replace('ticket=1 lighting=0 borrowed=0 ',''))
        self.refused(BASE+'UI12 trails invalid publication generation=3 key=1 site=1155CDE\n')


if __name__ == '__main__':
    unittest.main()
