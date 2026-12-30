"""A proof and a real publication are required in every measured pass."""
import unittest
from native_pass_check import review, ui_survey


def layer(name,direct):
    return (f'LAYER12 proof {name} generation=3 n=1 extent=31x15 fmt=10 groups=2x1x1 direct=1/{direct} '
            f'compared=3720 changedPixels=100 different=0 approved=1 status=identical hr=00000000\n'
            f'LAYER12 {name} generation=3 frames=1 native=0 proof=1 fallback=0 approved=1 direct=0/0 '
            f'reused=0 extent=31x15 copies=1/1 status=proof hr=00000000 calls=2 skipped=1\n'
            f'LAYER12 {name} generation=3 frames=2 native=1 proof=1 fallback=0 approved=1 direct=1/{direct} '
            f'reused=1 extent=31x15 copies=1/1 status=active hr=00000000 calls=3 skipped=1\n')


INIT = 'LAYER12 installed=1 verified=1 alpha=1 history=1 offlineOnly=1\n'
LAYERS = INIT+layer('alpha',1)+layer('history',0)
FILTER = ('AO12 installed=1 verified=1 constants=1 commands=1 offlineOnly=1\n'
          'AO12 proof filter generation=2 n=1 extent=1920x1080 half=960x540 dispatches=5 '
          'compared=6220800 changedPixels=166/113/101 different=0 approved=1 status=proof hr=00000000\n'
          'AO12 filter generation=2 frames=1 native=0 proof=1 fallback=0 approved=1 dispatches=5 '
          'totalDispatches=0 reused=0 extent=1920x1080 half=960x540 copies=1/2 status=proof hr=00000000 calls=1 skipped=0 filter=1 clear=0\n'
          'AO12 filter generation=2 frames=2 native=1 proof=1 fallback=0 approved=1 dispatches=5 '
          'totalDispatches=5 reused=1 extent=1920x1080 half=960x540 copies=1/2 status=active hr=00000000 calls=2 skipped=0 filter=2 clear=0\n')


def lighting(role='shadow'):
    flag=role=='shadow'
    data=f"views={'837F' if flag else '37F'} shared=7F buffers=7C00 cb=405 cube=71 ao=34 shadow={41*flag} "
    data+=f"packed=262144 tiles=4 copies=3/65 slot=-1 type=0 fmt=0 stride=0 "
    return ('LIGHTING12 installed=1 verified=1 shadow=1 plain=1 offlineOnly=1\n'
            f'LIGHTING12 proof {role} generation=3 n=1 extent=31x15 fmt=10 groups=2x1x1 '
            f'compared=3720 changedPixels=100 different=0 approved=1 status=identical hr=00000000\n'
            f'LIGHTING12 {role} generation=3 frames=1 native=0 proof=1 fallback=0 approved=1 reused=0 '
            f'extent=31x15 {data}status=proof hr=00000000 calls=2 skipped=1\n'
            f'LIGHTING12 {role} generation=3 frames=2 native=1 proof=1 fallback=0 approved=1 reused=1 '
            f'extent=31x15 {data}status=active hr=00000000 calls=3 skipped=1\n')


FXAA = ('FXAA12 installed=1 verified=1 offlineOnly=1\n'
        'FXAA12 proof generation=3 n=1 extent=31x15 fmt=10/10 samples=1 indices=6 direct=1 '
        'compared=3720 changed=1824 different=0 approved=1 status=identical hr=00000000\n'
        'FXAA12 generation=3 frames=1 native=0 proof=1 fallback=0 approved=1 extent=31x15 fmt=10/10 '
        'samples=1 indices=6 direct=0 reused=0 status=identical hr=00000000 calls=2 skipped=1\n'
        'FXAA12 generation=3 frames=2 native=1 proof=1 fallback=0 approved=1 extent=31x15 fmt=10/10 '
        'samples=1 indices=6 direct=1 reused=1 status=active hr=00000000 calls=3 skipped=1\n')


class NativePassCheck(unittest.TestCase):
    def test_full_native_passes(self):
        for role in ('base','shadow','alternate'):
            result=review(LAYERS+FILTER+lighting(role)+FXAA,layer=True,ao=True,lighting=True,fxaa=True)
            self.assertTrue(result['verified'],result)
            self.assertEqual(set(result['paths']),{'alpha','history','filter',role,'fxaa'})
            self.assertEqual(result['proofs']['fxaa'][0]['changed'],1824)
        self.assertFalse(review(FXAA,fxaa=True,lighting=True)['verified'])

    def test_per_map_receipts_never_carry_across_a_reload(self):
        setup, _, first = FILTER.partition('\n')
        second = first.replace('generation=2', 'generation=5')
        text = (setup+'\nSTREAMWORLD map NW_A: first\n'+first+
                'STREAMWORLD map NW_B: second\n'+second)
        result = review(text, ao=True)
        self.assertTrue(result['verified'], result)
        self.assertEqual([(r['map'],r['index'],r['epoch'],r['state']) for r in result['scopes']['AO12']],
                         [('NW_A',0,2,'verified'),('NW_B',1,5,'verified')])
        self.assertEqual(result['paths']['filter']['native'], 1)
        for broken in (second.replace('generation=5','generation=2'),
                       second.replace('generation=5','generation=1'),
                       second.replace('generation=5','generation=0'),
                       second.replace('generation=5','generation=5 generation=8'),
                       second.replace('n=1 ', 'n=2 '), second.splitlines()[-1],
                       '\n'.join(second.splitlines()[:2]), setup+'\n'+second,
                       second.replace('approved=1', 'approved=0'),
                       second.replace('dispatches=5','dispatches=4')):
            bad = review(text.replace(second,broken), ao=True)
            self.assertFalse(bad['verified'],broken)
            self.assertTrue(bad['scopes']['AO12'][0]['verified'],broken)
            self.assertFalse(bad['scopes']['AO12'][-1]['verified'],broken)
        stale = review(text.replace('STREAMWORLD map NW_B: second\n',
                                    'STREAMWORLD map NW_B: second\nSTREAMWORLD map NW_A: third\n'),ao=True)
        self.assertFalse(stale['verified'])
        self.assertEqual(stale['unobserved'],[dict(index=1,map='NW_B',channel='AO12')])
        self.assertTrue(stale['scopes']['AO12'][2]['verified'])
        self.assertFalse(review(text.replace(first,''), ao=True)['verified'])
        empty = review(text.replace(second,''),ao=True)
        self.assertEqual(empty['paths'], {})
        self.assertFalse(empty['verified'])

    def test_each_new_admission_requires_both_layers_and_new_publications(self):
        fresh=LAYERS[len(INIT):].replace('generation=3','generation=7')
        self.assertTrue(review(LAYERS + fresh,layer=True)['verified'])
        self.assertFalse(review(LAYERS + fresh.split('LAYER12 proof history')[0],layer=True)['verified'])
        self.assertFalse(review(LAYERS + fresh + LAYERS[len(INIT):],layer=True)['verified'])
        self.assertFalse(review(LAYERS.replace('different=0','different=1') + fresh,layer=True)['verified'])

    def test_lighting_bounds_require_display_space_evidence(self):
        current=('different=1 approved=1 verdict=bounded status=bounded hr=00000000 '
                 'checked=465 missing=0 nonfinite=0 alphaDiff=0 leaks=0 rgbPixels=1 ratio=0.00215053763 '
                 'noticeable=0 peakAbs=0.0001 peakRel=0.0003 peakDisplay=0.07 rms=0.000003 '
                 'displayRms=0.0019 bias=0.00015 region=1 cluster=0 regionPower=0.0049')
        text=lighting().replace('different=0 approved=1 status=identical hr=00000000',current)
        text=text.replace('fallback=0 approved=1','fallback=0 approved=1 bounded=1 exact=0')
        self.assertTrue(review(text,lighting=True)['verified'])
        for k,bad in [('checked','10'),('missing','1'),('nonfinite','1'),('alphaDiff','1'),('leaks','1'),
                      ('rgbPixels','2'),('ratio','0'),('peakAbs','nan'),('peakRel','0.1'),('peakDisplay','3'),
                      ('displayRms','0.1'),('region','130'),('cluster','1'),('regionPower','5'),
                      ('rms','-1'),('bias','0.02'),('verdict','exact'),('bounded','0'),('different','2791')]:
            import re
            changed=re.sub(r'\b'+k+r'=\S+',k+'='+bad,text)
            self.assertFalse(review(changed,lighting=True)['verified'],k)

    def test_lighting_bindings(self):
        for token,change in [('views=837F','views=837E'),('shared=7F','shared=8F'),('cb=405','cb=404'),
                             ('cube=71','cube=0'),('shadow=41','shadow=0'),('ao=34','ao=0'),
                             ('buffers=7C00','buffers=7D00'),('tiles=4','tiles=3'),
                             ('shadow=1','shadow=0'),('plain=1','plain=0'),('calls=3','calls=2'),
                             ('compared=3720','compared=3719'),('different=0','different=1'),
                             ('native=1','native=0'),('approved=1','approved=0')]:
            self.assertFalse(review(lighting().replace(token,change),lighting=True)['verified'],token)
        self.assertFalse(review(lighting().replace(' shadow generation',' base generation'),lighting=True)['verified'])
        null=lighting('base').replace('views=37F','views=7F').replace('cube=71','cube=0').replace('ao=34','ao=0')
        self.assertTrue(review(null.replace('buffers=7C00 cb=405','buffers=0 cb=5'),lighting=True)['verified'])

    def test_new_approval_needs_later_publication(self):
        base = lighting()
        proof,summary = base.splitlines(keepends=True)[1:3]
        proof = proof.replace('n=1 ', 'n=2 ')
        summary = (summary.replace('frames=1 native=0 proof=1','frames=3 native=1 proof=2')
                   .replace('approved=1','approved=2').replace('calls=2','calls=4').replace('reused=0','reused=1'))
        for text in (base+proof, base+proof+summary, base+lighting('base').splitlines(keepends=True)[1],
                     base.replace('fallback=0','fallback=1 fallback=0')):
            self.assertFalse(review(text,lighting=True)['verified'])
        active = (summary.replace('frames=3 native=1','frames=4 native=2')
                  .replace('calls=4','calls=5').replace('status=proof','status=active'))
        self.assertTrue(review(base+proof+summary+active,lighting=True)['verified'])

    def test_ui_inventory_is_never_a_submission(self):
        t=('UI12 installed=1 verified=1 mode=survey\n'
           'UI12 survey summary thread=4 generation=3 calls=6 Draw=4 DrawIndexed=2 '
           'mask=1 solid=1 texture=2 glyph=2 other=0 zero=1 single=1 multi=3 eight=3 unknownTarget=0 '
           'deferred=1 composite=2 runs8=1 longest8=3 groups=5 overflow=0 indirect=2\n')
        self.assertEqual(ui_survey(t)['submitted'],0)
        self.assertTrue(ui_survey(t)['verified'])
        for a,b in [('calls=6','calls=0'),('Draw=4','Draw=5'),('multi=3','multi=2'),('glyph=2','glyph=4'),
                    ('eight=3','eight=4'),('overflow=0','overflow=1'),('survey','native')]:
            self.assertFalse(ui_survey(t.replace(a,b))['verified'])
        self.assertFalse(ui_survey(t+'UI12 fullscreen submitted=1')['verified'])

    def test_sky_coverage(self):
        sky=('SKY12 installed=1 verified=1 outer=1 upload=1 offlineOnly=1\n'
             'SKY12 proof generation=2 n=1 extent=32x17 fmt=10 groups=2x2x1 inputs=5 views=28/0/95 '
             'sizes=128/0/64 mips=1/0/3 compared=4352 changedPixels=510 different=0 approved=1 status=proof hr=00000000\n'
             'SKY12 generation=2 frames=1 native=0 proof=1 fallback=0 approved=1 extent=32x17 fmt=10 inputs=5 '
             'views=28/0/95 direct=0 partial=0 copies=2/4 reused=0 bytes=12000 status=proof hr=00000000 calls=1 skipped=0\n'
             'SKY12 generation=2 frames=2 native=1 proof=1 fallback=0 approved=1 extent=32x17 fmt=10 inputs=5 '
             'views=28/0/95 direct=0 partial=0 copies=2/4 reused=1 bytes=12000 status=active hr=00000000 calls=2 skipped=0\n')
        self.assertTrue(review(sky,sky=True)['verified'])
        for old,new in [('groups=2x2x1','groups=1x1x1'),('compared=4352','compared=4344'),('inputs=5','inputs=7'),
                        ('changedPixels=510','changedPixels=0'),('direct=0','direct=2'),('approved=1','approved=0'),
                        ('calls=2','calls=3'),('upload=1','upload=0'),('different=0','different=1')]:
            self.assertFalse(review(sky.replace(old,new),sky=True)['verified'],old)

    def test_billboard_prefix_and_leaf_holes(self):
        from native_pass_check import foliage
        head='LEAF12 installed=1 verified=1 billboard=1 leaf=1 offlineOnly=1\n'
        data=('LEAF12 proof billboard generation=3 n=1 elements=3 vertices=12 groups=1 compared=960 changed=510 '
              'different=0 first=0/0/0 approved=1 status=proof hr=00000000\n'
              'LEAF12 billboard generation=3 frames=1 native=0 proof=1 fallback=0 approved=1 elements=0 vertices=0 '
              'reused=0 bytes=960 tiles=1 status=proof hr=00000000 calls=1 skipped=0\n'
              'LEAF12 billboard generation=3 frames=2 native=1 proof=1 fallback=0 approved=1 elements=7 vertices=28 '
              'reused=0 bytes=2240 tiles=1 status=active hr=00000000 calls=2 skipped=0\n')
        a=foliage(head+data)
        self.assertTrue(a['verified'],a)
        self.assertEqual(a['unobserved'],['leaf'])
        both=head+data+data.replace('billboard','leaf').replace('vertices=28','vertices=37')
        self.assertTrue(foliage(both)['verified'])
        for old,new in [('groups=1','groups=2'),('different=0','different=1'),('vertices=28','vertices=27'),
                        ('compared=960','compared=959'),('calls=2','calls=1'),('status=active','status=proof'),
                        ('approved=1','approved=0'),('tiles=1','tiles=129'),('changed=510','changed=0')]:
            self.assertFalse(foliage(head+data.replace(old,new))['verified'],old)
        self.assertFalse(foliage(head)['verified'])

    def test_decal_ids_depth_and_colour(self):
        data=('DECAL12 installed=1 verified=1 upload=1 offlineOnly=1\n'
              'DECAL12 proof generation=3 n=1 program=4152 extent=32x20 active=30x15 groups=4x2x1 '
              'inputs=41/10/10 direct=0 compared=12800 changed=94/23/8 different=0/0/0 approved=1 status=proof hr=0\n'
              'DECAL12 generation=3 frames=2 native=1 proof=1 fallback=0 approved=1 program=4152 extent=32x20 '
              'active=30x15 inputs=41/10/10 direct=0 reused=1 status=active hr=0 calls=3 skipped=1')
        self.assertTrue(review(data,decal=True)['verified'])
        for k,bad in [('different=0/0/0','different=0/0/1'),('active=30x15','active=30x21'),
                      ('program=4152','program=4151'),('changed=94/23/8','changed=0/0/0'),
                      ('compared=12800','compared=9000'),('inputs=41','inputs=10')]:
            self.assertFalse(review(data.replace(k,bad),decal=True)['verified'])
        self.assertFalse(review(data.replace('4152','4112',1),decal=True)['verified'])

    def test_indexed_fxaa(self):
        for token,change in [('samples=1','samples=8'),('indices=6','indices=12'),('fmt=10/10','fmt=10/28'),
                             ('changed=1824','changed=3721'),('changed=1824','changed=0'),('different=0','different=1'),
                             ('direct=1','direct=3'),('native=1','native=0'),('proof=1','proof=2'),
                             ('approved=1','approved=0'),('status=active','status=identical')]:
            self.assertFalse(review(FXAA.replace(token,change),fxaa=True)['verified'],token)

    def test_verified_paths(self):
        result=review(LAYERS+FILTER,layer=True,ao=True)
        self.assertTrue(result['verified'],result)
        self.assertEqual(result['paths']['filter']['total_dispatches'],5)
        self.assertEqual(result['paths']['history']['native'],1)
        self.assertFalse(review(LAYERS,layer=True,ao=True)['verified'])
        self.assertFalse(review(INIT+layer('alpha',1),layer=True)['verified'])

    def test_cannot_count_missing_or_invisible_comparisons(self):
        for token,change in [('groups=2x1x1','groups=2x2x1'),('compared=3720','compared=3719'),
                             ('different=0','different=1'),('changedPixels=100','changedPixels=0'),
                             ('native=1','native=0'),('n=1 ','n=2 '),('verified=1','verified=0'),
                             ('calls=2','calls=1'),('fallback=0','fallback=1'),('status=active','status=proof'),
                             ('generation=3 frames=2','generation=4 frames=2'),('direct=1/0','direct=1/1')]:
            self.assertFalse(review(LAYERS.replace(token,change),layer=True)['verified'],token)
        swapped=LAYERS.splitlines()
        swapped[1],swapped[3]=swapped[3],swapped[1]
        self.assertFalse(review('\n'.join(swapped),layer=True)['verified'])

    def test_occlusion_chain(self):
        for token,change in [('filter=2','filter=1'),('half=960x540','half=20x540'),('approved=1','approved=0'),
                             ('dispatches=5','dispatches=4'),('166/113/101','166/0/101'),
                             ('totalDispatches=5','totalDispatches=2'),('compared=6220800','compared=2073600'),
                             ('different=0','different=1'),('commands=1','commands=0')]:
            self.assertFalse(review(FILTER.replace(token,change),ao=True)['verified'],token)
        clear=FILTER.replace('filter=1 clear=0','filter=0 clear=1').replace('filter=2 clear=0','filter=0 clear=2')
        clear=clear.replace(' filter generation',' clear generation').replace('dispatches=5','dispatches=1')
        clear=clear.replace('totalDispatches=5','totalDispatches=1').replace('166/113/101','0/113/0').replace('6220800','2073600')
        self.assertTrue(review(clear,ao=True)['verified'])


if __name__=='__main__':
    unittest.main()
