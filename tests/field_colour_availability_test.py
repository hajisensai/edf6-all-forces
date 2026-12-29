"""Never confuse idle or unqualified terrain with a proved handoff."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent / 'autopilot'))
from field_colour_availability import field_colour_availability, verify_leaf_stream  # noqa: E402


def record(**changes):
    fields = dict(epoch=1, views=300, draws=0, lastDraw=0, lastMatch=0, warmup=0, deferred=0, blocked=0,
                  singleton=0, oversized=0, invalid=0, matched=0, opened=0, proved=0, submitted=0)
    fields.update(changes)
    return 'FIELDCOLOR12 availability '+' '.join(f'{k}={v}' for k,v in fields.items())


class Availability(unittest.TestCase):
    def test_separate_absence_and_actual_draws(self):
        for text, expected in (
                ('FIELDCOLOR12 resources=1 batches=1 requested=1','unobserved'),
                (record(views=1),'short-observation'),
                (record(),'no-field-colour-draws'),
                (record(draws=3,warmup=3,lastDraw=5),'warmup-only'),
                (record(draws=4,warmup=3,singleton=1,lastDraw=10),'no-recent-field-colour-draws'),
                (record(draws=3,singleton=3,lastDraw=299),'single-mesh-leaves-only'),
                (record(draws=3,oversized=3,lastDraw=299),'no-matched-group'),
                (record(draws=2,matched=2,lastMatch=1,lastDraw=1),'matched-without-acquisition'),
                (record(draws=2,matched=2,lastMatch=2,lastDraw=2,opened=1),'no-approved-group'),
                (record(draws=2,matched=2,lastMatch=2,lastDraw=2,opened=1,proved=1),'proof-only'),
                (record(draws=4,matched=4,lastMatch=3,lastDraw=3,opened=2,proved=1,submitted=1),
                 'publication-reported')):
            with self.subTest(expected=expected):
                report = field_colour_availability(text)
                self.assertEqual(report['status'], expected)
                self.assertNotIn('verified', report)

    def test_reject_unreconciled_counters(self):
        for broken in (record(draws=2,lastDraw=1), record(draws=1,lastDraw=301,invalid=1),
                       record(submitted=1), record()+' draws=0', record().replace('matched=0','matched=-1'),
                       record()+'\n'+record(views=119), record(epoch=2)+'\n'+record(epoch=1)):
            self.assertEqual(field_colour_availability(broken)['status'],'invalid')
        self.assertEqual(len(field_colour_availability(record()+'\n'+record(epoch=2,views=1))['epochs']),2)


class FieldStreamTests(unittest.TestCase):
    proof = ('FIELDCOLOR12 batchProof attempt={ticket} adapter=10DE/2B85 extent=64x32 draws=1/1 '
             'indices=30 shaderMask=1 coverage=544 bytes=81920 samples=200/200/200 masks=00/00/00 '
             'inputDiff=0 different=0/0/0 ready=7F input=03 output=00 approved=1 result=complete '
             'hr=00000000 ticket={ticket} view={view}')
    prefix = ['FIELDCOLOR12 leafStream=1 privateDepth=1 perLeafProof=1',
              'FIELDCOLOR12 resources=1 batches=1 requested=1']
    member = 'FIELDCOLOR12 batchMember i=0 ps=B0CB5EE3 indices=30 live=200 private11=200 private12=200'
    sample = prefix + [member,proof.format(ticket=1,view=1),member,proof.format(ticket=2,view=2),
        'FIELDCOLOR12 delivery view=3 first=1 second=2 leaves=2 draws=2 indices=60 depthCopies=2 '
        'input=03 output=7F readback=0',
        'FIELDCOLOR12 leafUses ticket=1 first=3 last=4 uses=2 draws=2 indices=60',
        'FIELDCOLOR12 leafUses ticket=2 first=3 last=4 uses=2 draws=2 indices=60',
        'FIELDCOLOR12 leafReplay view=5 held=1 replayed=1 submitted=0',
        'FIELDCOLOR12 leafRetired ticket=1',
        'FIELDCOLOR12 leafTotals view=6 observed=10 held=5 unclaimed=5 attempts=2 approved=2 groups=2 leaves=4 '
        'draws=4 indices=120 packed=2949120 merged=2 peak=2 reusedLists=1 replayed=1 misses=1 busy=0 retired=1 '
        'residentProofs=2 stopped=0']

    def test_independent_visibility_and_single_handoff(self):
        report=verify_leaf_stream('\n'.join(self.sample))
        self.assertTrue(report['verified'],report['problems'])
        self.assertTrue(report['adjacent'])
        self.assertEqual([p['uses'] for p in report['proofs']],[2,2])
        self.assertEqual(report['last']['groups'],2)
        for i in range(len(self.sample)):
            rows=self.sample.copy()
            del rows[i]
            self.assertFalse(verify_leaf_stream('\n'.join(rows))['verified'],i)
        stale=self.sample+[self.sample[7].replace('first=3 last=4','first=6 last=7')]
        self.assertFalse(verify_leaf_stream('\n'.join(stale))['verified'])

    def test_hidden_rows_require_new_complete_proofs(self):
        sample=list(self.sample)
        sample[3]+=' section=17 length=3 visible=01 screened=0'
        sample[5]+=' section=19 length=3 visible=01 screened=0'
        report=verify_leaf_stream('\n'.join(sample))
        self.assertTrue(report['verified'],report['problems'])
        self.assertEqual([v['section'] for v in report['proofs']],[17,19])
        hidden=('FIELDCOLOR12 batchProof attempt=3 adapter=10DE/2B85 extent=64x32 draws=3/3 '
                'indices=90 shaderMask=1 coverage=0 bytes=0 samples=300/0/300 masks=00/00/00 '
                'inputDiff=0 different=0/0/0 ready=7F input=03 output=00 approved=0 result=incomplete coverage '
                'hr=00000000 ticket=0 view=7 screened=1 visible=05 section=0 length=3')
        sample.append(hidden)
        self.assertTrue(verify_leaf_stream('\n'.join(sample))['verified'])
        for index,old,new in [(3,'visible=01','visible=00'),(3,'length=3','length=2'),
                              (3,'section=17','section=20'),(3,'section=17','section=0'),
                              (5,'screened=0','screened=1'),(-1,'visible=05','visible=07'),
                              (-1,'samples=300/0/300','samples=300/0/299'),(-1,'bytes=0','bytes=81920'),
                              (-1,'ticket=0','ticket=3'),(-1,'length=3','length=2')]:
            changed=sample.copy()
            changed[index]=changed[index].replace(old,new)
            self.assertFalse(verify_leaf_stream('\n'.join(changed))['verified'],(old,new))

    def test_invalid_field_accounting(self):
        for i,before,after in (
                (0,'privateDepth=1','privateDepth=0'),(1,'batches=1','batches=0'),
                (2,'private11=200','private11=0'),(3,'ticket=1','ticket=2'),(3,'indices=30','indices=33'),
                (4,'indices=30','indices=31'),(5,'view=2','view=1'),(5,'bytes=81920','bytes=81919'),
                (5,'coverage=544','coverage=0'),(5,'approved=1','approved=0'),
                (6,'second=2','second=1'),(6,'readback=0','readback=81920'),(6,'depthCopies=2','depthCopies=4'),
                (6,'output=7F','output=3F'),(6,'draws=2','draws=3'),
                (7,'uses=2','uses=3'),(7,'indices=60','indices=63'),
                (8,'first=3','first=2'),(9,'replayed=1','replayed=0'),(9,'submitted=0','submitted=1'),
                (10,'ticket=1','ticket=7'),(11,'held=5','held=4'),(11,'unclaimed=5','unclaimed=8'),
                (11,'reusedLists=1','reusedLists=3'),(11,'retired=1','retired=0'),
                (11,'residentProofs=2','residentProofs=1'),(11,'stopped=0','stopped=1')):
            rows=self.sample.copy()
            self.assertIn(before,rows[i])
            rows[i]=rows[i].replace(before,after)
            self.assertFalse(verify_leaf_stream('\n'.join(rows))['verified'],(i,before,after))


if __name__ == '__main__':
    unittest.main()
