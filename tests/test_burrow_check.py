"""Only a real ground encounter with a measured, matched exit can qualify."""
import unittest

from burrow_check import review


def lines(*events):
    return '\n'.join(f'[00:00:{i:02}.000] {line}' for i, line in enumerate(events))


WORLD = 'STREAMWORLD live on AF_STEELTIDE: the player block is ready'
ANT = 'ANT BURROW breach surface=1 moved=0 at -60.0 0.0 -420.0'
WORM = 'MECHWORM spawned at (240, -32, -725)'
CARRY = 'MECHWORM carry actor=player object=A5'
PULSE = 'MECHWORM swallow pulse=1 distance=0.8 amount=300.0'
EXIT = 'MECHWORM release actor=player same=1 alive=1 at=(0.0,2.0,-300) measured=1 floor=0.0'
UNDER = 'UNDERGROUND player A5 went under the ground at (-20,-64,-470): falling'
RECOVER = 'UNDERGROUND RECOVER player A5 (surface) (-20,-64,-470) -> (-20,0,-470)'


class BurrowCheck(unittest.TestCase):
    def test_ant_requires_ten_in_scene(self):
        result = review(lines(WORLD, *[ANT]*10), burrow=True)
        self.assertTrue(result['verified'])
        self.assertEqual(result['status'], 'pass')
        self.assertEqual(result['breaches'], 10)
        for log in (lines(WORLD, *[ANT]*9), lines(ANT, WORLD, *[ANT]*9),
                    lines('STREAMWORLD live on AF_STEELTIDE_OLD', *[ANT]*10),
                    lines(WORLD, *[ANT]*6, WORLD, *[ANT]*6),
                    lines(WORLD, *[ANT]*10, 'ANT BURROW controller refused')):
            with self.subTest(log=log[:75]):
                self.assertEqual(review(log, burrow=True)['status'], 'inconclusive')

    def test_one_passenger_can_be_taken_twice(self):
        events = [CARRY, PULSE, PULSE.replace('pulse=1', 'pulse=2'), EXIT]
        result = review(lines(WORLD, WORM, *events, *events), burrow=False)
        self.assertTrue(result['verified'])
        self.assertEqual((result['swallows'], result['releases']), (2, 2))
        self.assertEqual(result['evidence']['live_exit'], 6)
        self.assertFalse(review(lines(WORLD, WORM, *events, CARRY), burrow=False)['verified'])

    def test_cannot_qualify_a_stale_or_partial_trace(self):
        for events in ([], [WORM], [WORM, PULSE], [WORM, PULSE, EXIT],
                       [WORM, CARRY, EXIT], [WORM, CARRY, PULSE],
                       [WORM, CARRY, PULSE, PULSE, EXIT],
                       [WORM, CARRY, PULSE, 'MECHWORM carry cancelled: rider changed or lost'],
                       [CARRY, PULSE, WORM, EXIT],
                       [WORM, CARRY, PULSE, EXIT, EXIT],
                       [WORM, CARRY, PULSE, EXIT, 'COMBINED_ARMS REFUSED: mismatch'],
                       [WORM, CARRY, PULSE, EXIT, 'BENCHVIEW on stand=10,5']):
            with self.subTest(events=events):
                self.assertEqual(review(lines(WORLD, *events), burrow=False)['status'], 'inconclusive')

    def test_exit_height_requires_identity_and_ground(self):
        for old, new in (('same=1','same=0'),('alive=1','alive=0'),('measured=1','measured=0'),
                         ('player','vehicle'),('2.0','nan'),('2.0','inf'),('2.0','invalid')):
            result = review(lines(WORLD, WORM, CARRY, PULSE, EXIT.replace(old, new)), burrow=False)
            with self.subTest(new=new):
                self.assertEqual(result['status'], 'inconclusive')
        below = review(lines(WORLD, WORM, CARRY, PULSE, EXIT.replace('2.0', '-0.1')), burrow=False)
        self.assertEqual(below['status'], 'fail')
        self.assertEqual(below['releases'], 0)

    def test_alarms_and_recovery_classified_separately(self):
        log = lines(WORLD, WORM, CARRY, PULSE, UNDER, RECOVER, EXIT, UNDER,
                    'UNDERGROUND RECOVER FAILED player A5 (safePos) (0,-8,0)')
        report = review(log, burrow=False)
        self.assertEqual(report['status'], 'fail')
        self.assertEqual((report['under'], report['restores'], report['restore_failures']), (2, 1, 1))
        self.assertEqual(report['during_carry'], 2)
        self.assertIn('fall alarm during transit', report['problems'])
        self.assertIn('player fall alarm', report['problems'])

    def test_vehicle_owner_and_other_objects(self):
        before = CARRY.replace('player','vehicle')
        after = EXIT.replace('player','vehicle')
        tank = UNDER.replace('player', 'tank')
        log = lines(WORLD, WORM, before, PULSE, tank.replace('A5','BB'), after)
        result = review(log, burrow=False)
        self.assertTrue(result['verified'])
        self.assertEqual(result['other_objects'], 1)
        for marker in (tank, UNDER, 'UNDERGROUND RECOVER tank A5 failed: refused',
                       'MECHWORM carry failed restored=1', 'EXIT the player put down 1 m in the floor'):
            case = lines(WORLD, WORM, before, PULSE, marker, after)
            self.assertEqual(review(case, burrow=False)['status'], 'fail')

    def test_later_lethal_exit_does_not_mask_a_measured_fall(self):
        gone = EXIT.replace('alive=1','alive=0')
        good = lines(WORLD, WORM, CARRY, PULSE, EXIT, CARRY, PULSE)
        result = review(good+'\n'+gone, burrow=False)
        self.assertTrue(result['verified'])
        self.assertEqual((result['releases'], result['live_releases']), (2, 1))
        bad = gone.replace('2.0', '-3000.0').replace('measured=1','measured=0')
        result = review(good+'\n'+bad, burrow=False)
        self.assertEqual((result['status'], result['deep']), ('fail', 1))

    def test_rejected_input_does_not_count_as_an_event(self):
        log = lines(WORLD, *[ANT]*9, 'ANT BURROW breach failed')
        result = review(log, burrow=True)
        self.assertFalse(result['verified'])
        self.assertEqual(result['breaches'], 9)

    def test_any_real_fall_wins_over_incomplete_evidence(self):
        for bad in (UNDER, RECOVER, 'probe player=(1, -1001.5, 0)', 'probe human=(-20, -1.1e3, 4)'):
            self.assertEqual(review(lines(WORLD, ANT, bad), burrow=True)['status'], 'fail')

    def test_no_raw_log_or_quasi_events(self):
        report = review(lines(WORLD, WORM, CARRY, PULSE, EXIT, 'text '+UNDER), burrow=False)
        self.assertTrue(report['verified'])
        self.assertNotIn('A5', repr(report))


if __name__ == '__main__':
    unittest.main()
