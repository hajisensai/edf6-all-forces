"""CPU acceptance checks for model material replacement and disjoint runs."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent / 'autopilot'))
from mesh_colour_evidence import verify_mesh_colour  # noqa: E402


def event(kind, view, lane=0, **values):
    fields = dict(view=view, lane=lane, **values)
    return f'MESHCOLOR12 {kind} ' + ' '.join(f'{k}={v}' for k, v in fields.items())


def totals(n):
    return dict(batches=n, native=4*n, nativeIndices=30*n)


def proof(view, generation=0, batches=0, lane=0):
    return event('proof', view, lane, draws=4, indices=30, textures=6, size='3840x2160',
                 bytes=331776000, coverage=25, different=0, mask='00', depth='0/0', delta=0,
                 qualified=1, status='identical', hr='00000000', generation=generation,
                 models=2, checkpoint=1, split=2, prefixPixels=11, suffixPixels=13, **totals(batches))


def submit(view, proof_view, generation=0, batches=1, resumed=0, lane=0):
    return event('submitted', view, lane, draws=4, indices=30, textures=6, shared='7F', directDepth=0,
                 generation=generation, models=2, proofView=proof_view, resumed=resumed, **totals(batches))


def superseded(view, generation, held):
    return event('superseded', view, generation=generation, next=generation+1, proofView=view-1,
                 proofBatches=1, proofNative=4, proofIndices=30, **totals(1), captured=held,
                 recorded=held, replayed=held, executed=0, copiedDepth=0)


def rebind(view, generation, held, proof_view):
    return event('rebind', view, ordinal=held, reason='texture', captured=held, replayed=held,
                 generation=generation, proofView=proof_view, previous=generation-1,
                 recorded=held, executed=0, copiedDepth=0, **totals(1))


HEADER = 'MESHCOLOR12 inspect=0 proof=1 publish=1 joint=1 ledger=2 lanes=2'
SUMMARY = ('MESHCOLOR12 coverage views=9 lane=0 draws=36 indices=270 proof=4 approved=4 batches=2 '
           'native=8 nativeIndices=60 replayed=3 failed=0 stop=0 rebinds=3 renewed=1 waiting=0 '
           'merged=2 submittedModels=4 linkedDraws=36 linkedIndices=270 superseded=2 resolved=3 '
           'streamDraws=36 streamIndices=270')
# Two proofs displaced before publication. Only the third replacement
# reaches an original-order native submit.
CHAIN = (HEADER, proof(1), submit(2, 1), rebind(3, 1, 1, 1), proof(4, 1, 1),
         superseded(5, 1, 2), rebind(5, 2, 2, 4), proof(6, 2, 1),
         superseded(7, 2, 0), rebind(7, 3, 0, 6), proof(8, 3, 1), submit(9, 8, 3, 2, 1), SUMMARY)


def verify(rows):
    return verify_mesh_colour('\n'.join(rows), 'joint')


class Publication(unittest.TestCase):
    def test_volatile_and_inactive_lanes_are_not_submissions(self):
        unstable = event('scan', 120, multiple=8, pairs=17, stablePairs=0, minimum=4)
        empty = event('scan', 120, lane=1, multiple=0, pairs=0, stablePairs=0, minimum=4)
        sample = verify([HEADER, unstable])
        self.assertFalse(sample['verified'])
        self.assertEqual(sample['availability'][0]['status'], 'no-stable-pair-in-last-sample')
        self.assertEqual(sample['availability'][1]['status'], 'unobserved')
        active = verify([HEADER, proof(1), submit(2, 1), empty])
        self.assertTrue(active['verified'])
        self.assertEqual(active['availability'][0]['status'], 'publication-observed')
        self.assertEqual(active['availability'][1]['status'], 'no-pair-in-last-sample')
        pending = verify([HEADER, proof(1), submit(2, 1), rebind(3, 1, 2, 1), unstable])
        self.assertFalse(pending['verified'])
        self.assertEqual(pending['availability'][0]['status'], 'awaiting-resumption')
        self.assertFalse(verify([HEADER, proof(1), submit(2, 1),
                                 empty.replace('stablePairs=0', 'stablePairs=1')])['verified'])

    def test_replacement_requires_fresh_approval(self):
        result = verify(CHAIN)
        self.assertTrue(result['verified'], result['problems'])
        self.assertEqual([r['outcome'] for r in result['rebinds']], ['superseded', 'superseded', 'resumed'])
        self.assertEqual(result['renewed'], 1)
        self.assertEqual([r['captured'] for r in result['superseded']], [2, 0])
        for index in range(1, 12):
            with self.subTest(missing=index):
                self.assertFalse(verify(CHAIN[:index]+CHAIN[index+1:])['verified'])
        self.assertFalse(verify(CHAIN[:6])['verified'])
        self.assertFalse(verify(CHAIN[:11])['verified'])
        self.assertFalse(verify(CHAIN[:5]+(submit(5, 4, 1, 2, 1),)+CHAIN[5:])['verified'])

    def test_negative_publication_proof(self):
        for index, before, after in (
                (0, 'joint=1', 'joint=0'), (0, 'ledger=2', 'ledger=1'), (0, 'ledger=2 ', ''),
                (4, 'generation=1', 'generation=2'), (4, 'nativeIndices=30', 'nativeIndices=31'),
                (4, 'checkpoint=1', 'checkpoint=0'), (4, 'prefixPixels=11', 'prefixPixels=0'),
                (5, 'next=2', 'next=3'), (5, 'proofView=4', 'proofView=1'),
                (5, 'proofBatches=1', 'proofBatches=0'), (5, 'proofNative=4', 'proofNative=5'),
                (5, 'proofIndices=30', 'proofIndices=29'), (5, 'recorded=2', 'recorded=1'),
                (5, 'replayed=2', 'replayed=0'), (5, 'executed=0', 'executed=1'),
                (5, 'copiedDepth=0', 'copiedDepth=1'), (5, 'native=4', 'native=5'),
                (5, 'batches=1', 'batches=2'), (5, 'view=5', 'view=4'),
                (6, 'generation=2', 'generation=3'), (6, 'view=5', 'view=6'),
                (6, 'previous=1', 'previous=0'), (6, 'ordinal=2', 'ordinal=1'),
                (6, 'recorded=2', 'recorded=3'), (6, 'nativeIndices=30', 'nativeIndices=60'),
                (6, 'replayed=2', 'replayed=1'), (6, 'executed=0', 'executed=1'),
                (8, 'recorded=0', 'recorded=1'), (9, 'copiedDepth=0', 'copiedDepth=1'),
                (10, 'different=0', 'different=1'), (10, 'split=2', 'split=0'),
                (10, 'models=2', 'models=1'), (11, 'proofView=8', 'proofView=6'),
                (11, 'generation=3', 'generation=1'), (11, 'resumed=1', 'resumed=0'),
                (11, 'nativeIndices=60', 'nativeIndices=30'), (11, 'view=9', 'view=8'),
                (12, 'renewed=1', 'renewed=3'), (12, 'superseded=2', 'superseded=1'),
                (12, 'resolved=3', 'resolved=2'), (12, 'replayed=3', 'replayed=4'),
                (12, 'streamDraws=36', 'streamDraws=72')):
            with self.subTest(index=index, before=before, after=after):
                rows = list(CHAIN)
                self.assertIn(before, rows[index])
                rows[index] = rows[index].replace(before, after)
                self.assertFalse(verify(rows)['verified'])

    def test_distinct_intervals_in_one_view(self):
        rows = (HEADER, proof(1), submit(2, 1), proof(3, lane=1),
                submit(4, 1, batches=3), submit(4, 3, lane=1))
        result = verify(rows)
        self.assertTrue(result['verified'], result['problems'])
        self.assertEqual(result['merged_proofs'], 2)
        self.assertEqual(result['merged_reports'], 3)
        for bad in (rows[:3]+rows[4:], rows[:3]+(proof(1, lane=1),)+rows[4:],
                    rows[:-1]+(submit(4, 1, lane=1),), rows+(submit(4, 3, batches=2, lane=1),),
                    rows[:-1]+(submit(4, 3, lane=2),), (HEADER, proof(1, lane=1), submit(2, 1, lane=1))):
            self.assertFalse(verify(bad)['verified'])

    def test_legacy_logs_cannot_infer_a_supersession(self):
        # Matching totals alone do not authenticate an unused generation.
        old = [row.replace(' ledger=2 lanes=2', '').replace(' lane=0', '') for row in CHAIN]
        self.assertTrue(verify(old[:3])['verified'])
        self.assertFalse(verify(old)['verified'])
        self.assertFalse(verify([s for s in old if ' superseded ' not in s])['verified'])

    def test_real_disappearance_needs_complete_sequential_visits(self):
        split = rebind(5, 1, 2, 1).replace('reason=texture', 'reason=opaque boundary slot=4294967295')
        prefix = [HEADER, proof(1), submit(2, 1), proof(3, lane=1), submit(4, 3, lane=1),
                  split+' lostOrder=1']
        visits = [event('absent', v, generation=1, proofView=1, serial=v, streak=v-5, lists=1, entries=6,
                        expected=6, actors=4, consumed=4, groups=2, single=2, multiple=0, excluded=0,
                        unsupported=0, duplicates=0, unlinked=4, delegated=4, peerView=3, peerCommit=v,
                        peerBatches=v-3, peerDraws=(v-3)*4, peerIndices=(v-3)*30, attempts=1, discarded=0,
                        **totals(1)) for v in range(6, 9)]
        end = event('retiredMissing', 8, generation=1, proofView=1, serial=8, streak=3, retired=1,
                    renewed=0, **totals(1))
        rows = prefix+visits+[end]
        result = verify(rows)
        self.assertTrue(result['verified'], result['problems'])
        self.assertEqual((result['renewed'], len(result['retired_missing'])), (0, 1))
        self.assertEqual(result['rebinds'][0]['outcome'], 'retired_missing')
        self.assertFalse(verify(rows[:-1])['verified'])
        for i in range(len(visits)):
            self.assertFalse(verify(prefix+visits[:i]+visits[i+1:]+[end])['verified'])
        for before, after in (
                ('serial=7', 'serial=6'), ('view=7', 'view=6'), ('streak=2', 'streak=1'),
                ('proofView=1', 'proofView=4'), ('generation=1', 'generation=2'),
                ('lists=1', 'lists=2'), ('entries=6', 'entries=5'), ('consumed=4', 'consumed=3'),
                ('single=2', 'single=1'), ('multiple=0', 'multiple=1'), ('excluded=0', 'excluded=1'),
                ('unsupported=0', 'unsupported=1'), ('duplicates=0', 'duplicates=1'),
                ('unlinked=4', 'unlinked=5'), ('peerView=3', 'peerView=1'),
                ('peerCommit=7', 'peerCommit=6'), ('peerBatches=4', 'peerBatches=3'),
                ('peerDraws=16', 'peerDraws=15'), ('peerIndices=120', 'peerIndices=121'),
                ('attempts=1', 'attempts=2'), ('discarded=0', 'discarded=1'),
                ('native=4', 'native=8'), ('nativeIndices=30', 'nativeIndices=31')):
            with self.subTest(before=before, after=after):
                self.assertIn(before, visits[1])
                self.assertFalse(verify(prefix+[visits[0], visits[1].replace(before, after), visits[2], end])['verified'])
        self.assertFalse(verify(prefix[:-1]+[split]+visits+[end])['verified'])
        self.assertFalse(verify(prefix[:-1]+[prefix[-1].replace('opaque boundary', 'texture')]+visits+[end])['verified'])
        self.assertFalse(verify(rows[:-1]+[end.replace('renewed=0', 'renewed=1')])['verified'])
        # A newly available pair is independent of the missing one.
        start = event('candidate', 10, models=2, draws=4, indices=30)
        fresh = [start, proof(11, 1, 1), submit(12, 11, 1, 2)]
        self.assertTrue(verify(rows+fresh)['verified'])
        self.assertFalse(verify(rows+fresh[1:])['verified'])
        self.assertFalse(verify(rows+[start, fresh[-1]])['verified'])
        self.assertFalse(verify(rows+fresh[:2]+[submit(12, 11, 1, 2, 1)])['verified'])
        self.check_isolated(rows)

    def check_isolated(self, rows):
        candidate = event('singleCandidate', 10, generation=1, trial=1, first=9, models=1, draws=31,
                          indices=86526, streamDraws=45, streamIndices=168678, peerProof=3,
                          peerBatches=7, peerNative=28, peerIndices=210)
        comparison = event('singleProof', 11, generation=1, trial=1, models=1, draws=31, indices=86526,
                           textures=39, size='3840x2160', bytes=331776000, coverage=251000, mask='00',
                           different=0, depth='0/0', delta=0, qualified=1, status='identical', hr='00000000',
                           batches=0, native=0, nativeIndices=0, budget=529121280)
        publication = event('singleSubmitted', 12, generation=1, trial=1, proofView=11, models=1, draws=31,
                            indices=86526, textures=39, shared='7F', directDepth=0, depthCopies=2,
                            depthBytes=66355200, readback=0, batches=1, native=31, nativeIndices=86526,
                            observedDraws=540, observedIndices=2024136)
        release = event('singleRetired', 13, generation=1, trial=1, proofView=11, captured=8, recorded=8,
                        replayed=8, private=0, executed=0, copiedDepth=0, batches=1, native=31,
                        nativeIndices=86526, observedDraws=548, observedIndices=2124136, reason='binding')
        single = [candidate, comparison, publication, release]
        result = verify(rows+single)
        self.assertTrue(result['verified'], result['problems'])
        self.assertEqual(result['isolated']['native'], 31)
        self.assertEqual(result['isolated']['replayed'], 8)
        self.assertEqual(result['isolated']['depth_bytes'], 66355200)
        self.assertEqual(result['merged_reports'], 2)
        self.assertEqual(result['renewed'], 0)
        self.assertFalse(verify(rows[:-1]+single)['verified'])
        self.assertFalse(verify(rows+[candidate, publication])['verified'])
        self.assertFalse(verify(rows+[candidate, comparison, proof(12, 1, 1)])['verified'])
        for i, before, after in (
                (0, 'first=9', 'first=8'), (0, 'streamDraws=45', 'streamDraws=62'),
                (0, 'streamIndices=168678', 'streamIndices=173052'), (0, 'models=1', 'models=2'),
                (0, 'peerProof=3', 'peerProof=4'), (0, 'peerBatches=7', 'peerBatches=4'),
                (1, 'budget=529121280', 'budget=0'), (1, 'bytes=331776000', 'bytes=331775999'),
                (1, 'coverage=251000', 'coverage=0'), (1, 'different=0', 'different=1'),
                (2, 'proofView=11', 'proofView=8'), (2, 'indices=86526', 'indices=86523'),
                (2, 'textures=39', 'textures=38'), (2, 'shared=7F', 'shared=3F'),
                (2, 'directDepth=0', 'directDepth=1'), (2, 'depthCopies=2', 'depthCopies=3'),
                (2, 'depthBytes=66355200', 'depthBytes=0'), (2, 'readback=0', 'readback=4'),
                (3, 'recorded=8', 'recorded=7'), (3, 'replayed=8', 'replayed=0'),
                (3, 'executed=0', 'executed=1'), (3, 'native=31', 'native=62')):
            with self.subTest(i=i, before=before, after=after):
                broken = single.copy()
                self.assertIn(before, broken[i])
                broken[i] = broken[i].replace(before, after)
                self.assertFalse(verify(rows+broken)['verified'])


class StreamedModelEvidence(unittest.TestCase):
    header = 'MESHCOLOR12 inspect=0 proof=1 publish=1 joint=1 ledger=3 lanes=1 grassNoop=1'
    certified = ('MESHCOLOR12 certified view={v} ticket={t} draws=2 indices=9 textures=3 '
                 'size=64x32 bytes=81920 coverage=250 depth=15/15 mask=00 different=0 delta=0 hr=00000000')
    sample = [header, certified.format(v=2,t=1), certified.format(v=3,t=2),
           'MESHCOLOR12 adjacent view=4 first=1 second=2 models=2 draws=4 indices=18 directDepth=0 '
           'depthCopies=2 shared=7F readback=0',
           'MESHCOLOR12 recovered view=5 captured=1 recorded=1 replayed=1 executed=0 copiedDepth=0',
           'MESHCOLOR12 receipts ticket=1 first=4 last=4 uses=1 draws=2 indices=9',
           'MESHCOLOR12 release ticket=1 view=5 absent=0',
           'MESHCOLOR12 receipts ticket=2 first=4 last=5 uses=2 draws=4 indices=18',
           'MESHCOLOR12 stream views=5 epoch=6 draws=16 indices=72 linked=13 original=5 tested=4 '
           'replayed=1 batches=2 merged=1 submittedModels=3 native=6 nativeIndices=27 savedTransfers=1 '
           'reusedLists=0 busy=0 revoked=1 expired=0 hidden=0 unsupported=0 cancelled=1 attempts=2 approved=2 '
           'failed=0 stopped=0']

    def test_live_records_only(self):
        result=verify(self.sample)
        self.assertTrue(result['verified'],result['problems'])
        self.assertEqual((result['stats']['native'],result['stats']['original'],result['stats']['replayed']),
                         (6,5,1))
        self.assertEqual((result['merged_reports'],len(result['proofs'])),(1,2))
        for index in range(len(self.sample)):
            rows=self.sample.copy()
            del rows[index]
            self.assertFalse(verify(rows)['verified'],index)
        self.assertFalse(verify_mesh_colour('\n'.join(self.sample),'jointproof')['verified'])

    def test_mutated_and_stale_evidence(self):
        for index,a,b in [
                (1,'depth=15/15','depth=15/16'),(1,'indices=9','indices=10'),
                (1,'coverage=250','coverage=0'),(1,'view=2','view=3'),
                (2,'ticket=2','ticket=1'),(2,'bytes=81920','bytes=81919'),
                (3,'directDepth=0','directDepth=1'),(3,'readback=0','readback=1'),
                (3,'depthCopies=2','depthCopies=4'),(3,'shared=7F','shared=7E'),
                (3,'second=2','second=1'),(3,'view=4','view=3'),
                (3,'models=2','models=3'),(3,'draws=4','draws=6'),
                (4,'executed=0','executed=1'),(4,'replayed=1','replayed=0'),
                (4,'captured=1','captured=2'),(5,'first=4','first=2'),
                (5,'uses=1','uses=2'),(6,'view=5','view=3'),
                (7,'ticket=2','ticket=1'),(7,'last=5','last=4'),(7,'draws=4','draws=5'),
                (8,'native=6','native=7'),(8,'original=5','original=3'),(8,'tested=4','tested=3'),
                (8,'submittedModels=3','submittedModels=2'),(8,'merged=1','merged=2'),
                (8,'savedTransfers=1','savedTransfers=0'),(8,'failed=0','failed=1'),
                (8,'stopped=0','stopped=1')]:
            with self.subTest(index=index,field=a):
                rows=self.sample.copy()
                self.assertIn(a,rows[index])
                rows[index]=rows[index].replace(a,b)
                self.assertFalse(verify(rows)['verified'])
        self.assertFalse(verify(self.sample+['MESHCOLOR12 receipts ticket=1 first=8 last=8 uses=1 draws=2 indices=9'])['verified'])
        self.assertFalse(verify(self.sample+[self.sample[-1]+' failed=0'])['verified'])


if __name__ == '__main__':
    unittest.main()
