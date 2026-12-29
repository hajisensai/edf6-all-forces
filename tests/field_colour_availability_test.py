"""Never confuse idle or unqualified terrain with a proved handoff."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent / 'autopilot'))
from field_colour_availability import field_colour_availability  # noqa: E402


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


if __name__ == '__main__':
    unittest.main()
