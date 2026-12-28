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


if __name__ == '__main__':
    unittest.main()
