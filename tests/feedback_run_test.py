"""tests/autopilot/feedback_run.py's waits over a made-up log: a row is found whatever was asked or looked for in between."""
import sys
import unittest
from unittest import mock

import feedback_run


class Waits(unittest.TestCase):
    def setUp(self) -> None:
        self.rows = ['FEEDBACK open: the kept draft', 'FEEDBACK packed: ok 0, old']
        self.clock = 0.0
        for name, fake in (('time', lambda: self.clock), ('sleep', self.sleep)):
            patch = mock.patch.object(feedback_run.time, name, fake)
            patch.start()
            self.addCleanup(patch.stop)
        patch = mock.patch.object(feedback_run.drive, 'crew_rows', lambda _: list(self.rows))
        patch.start()
        self.addCleanup(patch.stop)
        self.s = feedback_run.Steps('', None, None, None)
        self.s._ask = self.answer

    def sleep(self, seconds: float) -> None:
        self.clock += seconds

    def answer(self, text: str) -> None:
        self.rows += {'open': ['FEEDBACK open: the kept draft', 'FEEDBACK packed: ok 1, new'],
                      'cancel': ['FEEDBACK closed: 0']}.get(text, [])
        self.rows.append('FEEDBACK state: after ' + text)

    def test_packed_before_the_state(self) -> None:
        """2027-01-01, laptop: packed came before a state asked in between, and packed() waited 60 s for another."""
        self.s.ask('open')
        self.assertIn('after state', self.s.state())
        self.assertTrue(self.s.row('FEEDBACK open: the kept draft'))
        self.assertTrue(self.s.packed())
        self.assertEqual(self.clock, 0)

    def test_an_earlier_box_does_not_count(self) -> None:
        self.s.ask('cancel')
        self.rows.append('FEEDBACK open: a new draft')
        self.assertFalse(self.s.packed())
        self.assertGreaterEqual(self.clock, 60)

    def test_rows_before_the_act_do_not_count(self) -> None:
        self.s.ask('cancel')
        self.assertTrue(self.s.row('FEEDBACK closed'))
        self.s.ask('text x')
        self.assertEqual(self.s.row('FEEDBACK closed'), '')


if __name__ == '__main__':
    sys.exit(unittest.main())
