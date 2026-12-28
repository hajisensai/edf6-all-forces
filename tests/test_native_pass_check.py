"""A proof and a real publication are required in every measured pass."""
import unittest
from native_pass_check import review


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


class NativePassCheck(unittest.TestCase):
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
