"""8x ownership requires all samples, all resolve pixels and all return bands."""
import unittest
from ui_sample_check import review

PROOF = ('[11:51:34.505] UI12 MS installed=1 verified=1 mode=proof rows=256\n'
         '[11:51:34.505] UI12 installed=1 verified=1 mode=proof\n'
         '[11:51:56.827] UI12 MS proof=1 extent=1920x1080 samples=16588800 pixels=2073600 '
         'changed=16588800 different=0 resolvedDifferent=0 accepted=1 consumed=1 tiles=5/5 '
         'result=exact hr=00000000\n')
FIRST = ('UI12 MS published=1 requests=2 extent=1920x1080 samples=8 bandRows=256 nativeDraws=5 '
         'reused=1 proofs=1 fallback=0 transferBytes=31457280 readback=0\n')
LATER = ('UI12 MS published=300 requests=301 extent=1920x1080 samples=8 bandRows=256 nativeDraws=1500 '
         'reused=1 proofs=1 fallback=0 transferBytes=31457280 readback=0\n')
NATIVE = PROOF.replace('mode=proof', 'mode=native') + FIRST + LATER


class SampleCheck(unittest.TestCase):
    def test_comparison_never_becomes_a_publication(self):
        result = review(PROOF, 'proof')
        self.assertTrue(result['verified'], result)
        self.assertEqual(result['samples'], 16588800)
        self.assertEqual(result['pixels'], 2073600)
        self.assertEqual(result['published'], 0)
        self.assertFalse(review(PROOF+FIRST, 'proof')['verified'])
        self.assertFalse(review(PROOF.replace('mode=proof', 'mode=native'), 'native')['verified'])
        self.assertFalse(review(PROOF, 'native')['verified'])
        self.assertFalse(review(PROOF, 'inspect')['verified'])
        self.assertFalse(review('UI12 fullscreen submitted=104\nUI12 survey summary eight=10\n', 'native')['verified'])

    def test_only_count_latest_cumulative_publication(self):
        result = review(NATIVE, 'native')
        self.assertTrue(result['verified'], result)
        self.assertEqual(result['submitted'], 300)
        self.assertEqual(result['nativeDraws'], 1500)
        self.assertEqual(result['transferBytes'], 30*1024*1024)
        self.assertEqual(result['proof_count'], 1)

    def test_reject_incomplete_samples_or_activation(self):
        for token, change in [
            ('rows=256', 'rows=128'), ('verified=1', 'verified=0'), ('installed=1', 'installed=0'),
            ('samples=16588800', 'samples=16588799'), ('pixels=2073600', 'pixels=2073599'),
            ('changed=16588800', 'changed=0'), ('changed=16588800', 'changed=16588801'),
            ('different=0', 'different=1'), ('different=0', 'different=1 different=0'),
            ('resolvedDifferent=0', 'resolvedDifferent=1'), ('accepted=1', 'accepted=0'),
            ('consumed=1', 'consumed=0'), ('result=exact', 'result=empty'), ('hr=00000000', 'hr=80004005'),
            ('extent=1920x1080', 'extent=1920x0'), ('tiles=5/5', 'tiles=4/5'), ('tiles=5/5', 'tiles=4/4'),
            ('proof=1', 'proof=2'), ('samples=8 ', 'samples=1 '), ('proofs=1', 'proofs=2'),
            ('nativeDraws=1500', 'nativeDraws=1499'), ('requests=301', 'requests=300'),
            ('published=300', 'published=1'), ('fallback=0', 'fallback=1'), ('readback=0', 'readback=4'),
            ('reused=1', 'reused=2'), ('bandRows=256', 'bandRows=128'),
            ('transferBytes=31457280', 'transferBytes=0')]:
            with self.subTest(change=change):
                result = review(NATIVE.replace(token, change), 'native')
                self.assertFalse(result['verified'], token)
                self.assertTrue(result['problems'])

    def test_reject_mixed_or_broken_runs(self):
        for text in [FIRST+NATIVE, NATIVE+NATIVE, NATIVE+FIRST, NATIVE.replace(FIRST, ''),
                     NATIVE+'UI12 MS fallback=1 reason=strip\n', NATIVE+'UI12 MS other program vs=0 ps=0\n',
                     NATIVE+'UI12 MS published=broken\n', NATIVE+'UI12 MS proof=1\n',
                     NATIVE.split('\n', 1)[1], NATIVE.replace('UI12 installed=', 'OTHER installed=')]:
            self.assertFalse(review(text, 'native')['verified'])

    def test_one_list_compares_and_accounts_for_every_frame(self):
        text = (PROOF.replace('mode=proof', 'mode=native').replace('rows=256', 'rows=256 batch=1')
                .replace('hr=00000000', 'hr=00000000 batch=1 lists=1 imports=1 metadataCount=3 '
                         'metadataCapacity=96128 overflow=0 transferBytes=30720000'))
        for n in range(1, 4):
            text += (f'UI12 MS published={n} requests={n+1} extent=1920x1080 samples=8 bandRows=256 '
                     f'nativeDraws={5*n} reused=1 proofs=1 fallback=0 transferBytes=30720000 '
                     f'readback=0 batch=1 lists={n} imports={n}\n')
        result = review(text, 'native')
        self.assertTrue(result['verified'], result)
        self.assertTrue(result['batch'])
        self.assertEqual(result['published'], 3)
        self.assertEqual(result['nativeDraws'], 15)
        self.assertEqual(result['imports'], 3)
        self.assertEqual(result['lists'], 3)
        self.assertEqual(result['metadataCount'], 3)
        for token, change in [('lists=2', 'lists=10'), ('imports=3', 'imports=2'),
                              ('metadataCount=3', 'metadataCount=96129'), ('overflow=0', 'overflow=1'),
                              ('metadataCapacity=96128', 'metadataCapacity=0'), ('batch=1', 'batch=0'),
                              ('transferBytes=30720000', 'transferBytes=31457280')]:
            self.assertFalse(review(text.replace(token, change), 'native')['verified'], token)
        gap = '\n'.join(line for line in text.splitlines() if 'published=2 ' not in line)
        self.assertFalse(review(gap, 'native')['verified'])

    def test_small_output_part_band(self):
        text = ('UI12 installed=1 verified=1 mode=native\nUI12 MS installed=1 verified=1 mode=native rows=256\n'
                'UI12 MS proof=1 extent=7x9 samples=504 pixels=63 changed=5 different=0 resolvedDifferent=0 '
                'accepted=1 consumed=1 tiles=1/1 result=exact hr=00000000\n'
                'UI12 MS published=1 requests=2 extent=7x9 samples=8 bandRows=9 nativeDraws=1 reused=0 '
                'proofs=1 fallback=0 transferBytes=4032 readback=0\n')
        self.assertTrue(review(text, 'native')['verified'])


if __name__ == '__main__':
    unittest.main()
