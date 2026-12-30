"""8x ownership requires all samples, all resolve pixels and all return bands."""
import unittest
from ui_sample_check import review, review_mask_keys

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
    def test_new_scene_starts_its_own_proof_and_counter(self):
        setup = ''.join(NATIVE.splitlines(keepends=True)[:2])
        rows = NATIVE[len(setup):]
        first = setup+'STREAMWORLD map A: first\n'+rows+'STREAMWORLD map B: second\n'
        capture = review(first+rows, 'native')
        self.assertTrue(capture['verified'], capture)
        self.assertEqual([s['submitted'] for s in capture['scopes']], [300,300])
        for broken in ('', FIRST + LATER, rows.replace('proof=1', 'proof=2'),
                       rows.replace('different=0','different=8'), PROOF, NATIVE):
            result = review(first+broken, 'native')
            self.assertFalse(result['verified'],broken)
        self.assertEqual(review(first,'native')['state'],'unobserved')
        self.assertFalse(review(first.replace('tiles=5/5','tiles=3/5')+rows,'native')['verified'])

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

    def test_uniform_proof_requires_every_sample(self):
        for storage, copies, validated, mixed in [(0, 40, 0, 0), (1, 40, 16588800, 0), (2, 72, 16588800, 7)]:
            tag = (f' proofStorage={storage} proofBytes={copies*2073600} checks={2 if not storage else 3} '
                   f'validated={validated} mixed={mixed}')
            text = PROOF.rstrip() + tag
            self.assertTrue(review(text, 'proof')['verified'])
            self.assertFalse(review(text.replace(f'proofBytes={copies*2073600}', 'proofBytes=0'), 'proof')['verified'])
            self.assertFalse(review(text.replace(f'validated={validated}', 'validated=16588799'), 'proof')['verified'])
            self.assertFalse(review(text.replace(f'mixed={mixed}', f'mixed={0 if mixed else 1}'), 'proof')['verified'])

    def test_private_hdr_input_reverified_and_sized(self):
        for direct, size in [(1, 0), (0, 16588800)]:
            tag = f' input=1920x1080 directSource={direct} sourceBytes={size}'
            text = '\n'.join(line + (tag if ' MS published=' in line or ' MS proof=' in line else '')
                             for line in NATIVE.splitlines())
            result = review(text, 'native')
            self.assertTrue(result['verified'], result)
            self.assertEqual(result['directSource'], direct)
            self.assertEqual(result['sourceBytes'], size)
            for alt in [' input=1920x1080 directSource=0 sourceBytes=10', '', tag.replace('1920', '1280')]:
                self.assertFalse(review(text.replace(tag, alt, 1), 'native')['verified'])

    @staticmethod
    def mask_log(generation=2, install=True, retire=False):
        def group(phase, key, first, last, calls, active):
            blend = '1/5/6' if key == 1 else '0/2/1'
            return (f'UI12 maskKey generation={generation} set=0 key={key} active={active} capacity=4 '
                    f'phase={phase} blend={blend} depthFunc=8 first={first} last={last} calls={calls} '
                    f'proofs=1 submitted={calls-1} reused={calls-1} fallback=0 approved=1\n')

        def proof(n):
            return (f'UI12 proof n={n} extent=7x9 samples=1 colour=10 depth=40 src=10 changed=10/1 '
                    'compared=756 different=0 approved=1 consumed=1 result=identical hr=00000000\n')

        def publish(n):
            return (f'UI12 fullscreen submitted={n} colour=10 depth=40 src=10 copies=4 '
                    f'reused={n} readback=0 fallback=0 known=1 directSource=1\n')

        text = 'UI12 installed=1 verified=1 mode=native\n' if install else ''
        text += proof(1) + group('proof', 1, 1, 1, 1, 1)
        text += publish(1) + group('published', 1, 1, 2, 2, 1)
        text += proof(2) + group('proof', 1, 1, 2, 2, 2) + group('proof', 2, 3, 3, 1, 2)
        text += publish(4) + group('published', 1, 1, 6, 4, 2) + group('published', 2, 3, 5, 2, 2)
        if retire:
            text += group('retire', 1, 1, 6, 4, 2) + group('retire', 2, 3, 7, 3, 2)
        return text

    def test_mask_keys_have_independent_lifetimes(self):
        text = self.mask_log(retire=True) + self.mask_log(4, False)
        result = review_mask_keys(text)
        self.assertTrue(result['verified'], result)
        self.assertEqual((result['calls'], result['submitted'], result['reused'], result['proofs']),
                         (13, 9, 9, 4))
        self.assertEqual([d['retired'] for d in result['domains']], [True, False])
        self.assertEqual(result['domains'][0]['keys'][1]['last'], 7)
        self.assertFalse(review_mask_keys(self.mask_log()+self.mask_log(4, False))['verified'])
        self.assertFalse(review_mask_keys(self.mask_log(retire=True)+self.mask_log(2, False))['verified'])
        self.assertFalse(review_mask_keys(self.mask_log(retire=True)+self.mask_log(1, False))['verified'])

    def test_mask_retirement_belongs_to_the_original_scene(self):
        first = self.mask_log()
        retirement = self.mask_log(retire=True)[len(first):]
        second = self.mask_log(4,False)
        marker = 'STREAMWORLD map A: test\n'
        text = marker+first+marker+retirement+second
        data = review_mask_keys(text)
        self.assertTrue(data['verified'],data['problems'])
        self.assertEqual([s['submitted'] for s in data['scopes']],[5,4])
        for invalid in (marker+first+marker+retirement, first+marker+retirement+second,
                        text.replace('generation=4','generation=2'),
                        text.replace('generation=2','generation=0'),
                        text.replace('UI12 fullscreen submitted=4',marker+'UI12 fullscreen submitted=4',1),
                        text.replace('UI12 maskKey generation=4',marker+'UI12 maskKey generation=4',1)):
            self.assertFalse(review_mask_keys(invalid)['verified'],invalid)

    def test_missing_first_map_samples(self):
        self.assertFalse(review(NATIVE+'STREAMWORLD map A: test\n','native')['verified'])

    def test_reject_mask_drift_or_incomplete_groups(self):
        text = self.mask_log()
        for before, after in [
            ('last=6 calls=4', 'last=7 calls=4'), ('first=3 last=5', 'first=4 last=5'),
            ('active=2 capacity=4', 'active=2 capacity=6'), ('fallback=0', 'fallback=1'),
            ('submitted=4 colour', 'submitted=5 colour'), ('submitted=3 reused=3', 'submitted=3 reused=2'),
            ('key=2 active=2', 'key=1 active=2'), ('proofs=1', 'proofs=2'), ('proof n=2', 'proof n=3'),
            ('phase=published blend=0/2/1', 'phase=published blend=1/5/6'),
            ('approved=1', 'approved=0'), ('readback=0', 'readback=1')]:
            with self.subTest(after=after):
                self.assertFalse(review_mask_keys(text.replace(before, after))['verified'])
        for suffix in ['UI12 stopped unstable consecutive viewport keys', 'UI12 fallback count=1 reason=busy']:
            self.assertFalse(review_mask_keys(text+suffix)['verified'])
        self.assertFalse(review_mask_keys('\n'.join(text.splitlines()[:-1]))['verified'])

    def test_mask_comparison_is_full_even_when_readback_is_small(self):
        compact = self.mask_log().replace('hr=00000000', 'hr=00000000 checks=2 cpuBytes=32')
        self.assertTrue(review_mask_keys(compact)['verified'])
        for before, after in [('checks=2', 'checks=1'), ('cpuBytes=32', 'cpuBytes=0'),
                              ('compared=756', 'compared=755'), ('changed=10/1', 'changed=0/0'),
                              ('changed=10/1', 'changed=505/0'), ('changed=10/1', 'changed=0/253')]:
            self.assertFalse(review_mask_keys(compact.replace(before, after))['verified'], after)

    def test_legacy_mask_has_no_key_claim(self):
        result = review_mask_keys('UI12 fullscreen submitted=300 known=1\n')
        self.assertTrue(result['legacy'])
        self.assertFalse(result['verified'])
        self.assertEqual(result['submitted'], 300)
        self.assertEqual(result['problems'], [])


if __name__ == '__main__':
    unittest.main()
