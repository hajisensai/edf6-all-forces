"""ctest's hail_glide_shard_test: how tools/hail_glide_check.cpp splits, runs and lists its units.

  python tests/hail_glide_shard_test.py HAIL_GLIDE_CHECK_EXE

- a unit that fails or dies says why: what it wrote to stderr is in the output, with which unit failed;
- `--shard I/N` puts every unit in exactly one part, for any N; one that is not a part is refused;
- `--list` gives every wing's every part: the sweep and the two walled maps for the same wings, none cut short.
"""
from __future__ import annotations

import os
import subprocess
import sys
import unittest

EXE = ''


def check(*args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run([EXE, *args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


class Exe(unittest.TestCase):
    def setUp(self) -> None:
        if not EXE:
            self.skipTest('no hail_glide_check given')

    def test_a_failing_unit_is_named_and_the_rest_still_run(self) -> None:
        r = check('selfcheck:fail', 'walls')
        self.assertEqual(r.returncode, 1, r.stdout)
        self.assertIn('ok   the 16:53 gunship hail now', r.stdout)
        self.assertIn('FAILED units: selfcheck:fail\n', r.stdout)
        self.assertIn('hail_glide_check: 1 FAILED', r.stdout)

    def test_a_dying_unit_shows_its_stderr(self) -> None:
        r = check('walls', 'selfcheck:die')
        self.assertEqual(r.returncode, 3, r.stdout)
        self.assertIn('ok   the 16:53 gunship hail now', r.stdout)
        self.assertIn('the reason it died', r.stdout)
        self.assertIn('FAIL selfcheck:die: died', r.stdout)
        self.assertNotIn('all passed', r.stdout)

    def test_no_such_unit_fails(self) -> None:
        r = check('sweep:nothing')
        self.assertEqual(r.returncode, 1, r.stdout)
        self.assertIn('FAIL no unit sweep:nothing', r.stdout)

    def test_every_unit_is_in_one_part(self) -> None:
        units = check('--list').stdout.split()
        for count in (1, 2, 3, 4, 7, 100):
            parts = [check('--list', '--shard', f'{i}/{count}').stdout.split() for i in range(count)]
            self.assertEqual(sorted(u for p in parts for u in p), sorted(units), count)
            for p in parts:
                self.assertEqual(p, [u for u in units if u in p], 'a part keeps the order')
            if count <= 4:
                self.assertTrue(all(parts), count)

    def test_what_is_not_a_part_is_refused(self) -> None:
        for args in (['--shard'], ['--shard', '4/4'], ['--shard', '-1/4'], ['--shard', '0/0'], ['--shard', '1'],
                     ['--shard', '0/4x'], ['--shard', '0/4', 'walls']):
            r = check(*args)
            self.assertEqual(r.returncode, 2, (args, r.stdout))
            self.assertIn('FAIL --shard I/N', r.stdout)

    def test_every_wing_has_every_part(self) -> None:
        r = check('--list')
        self.assertEqual(r.returncode, 0, r.stdout)
        units = r.stdout.split()
        self.assertEqual(len(units), len(set(units)), 'a unit listed twice')
        wings = {part: [u.split(':', 1)[1] for u in units if u.startswith(part + ':')]
                 for part in ('sweep', 'map1600', 'map4000')}
        self.assertTrue(wings['sweep'], units)
        self.assertEqual(wings['map1600'], wings['sweep'])
        self.assertEqual(wings['map4000'], wings['sweep'])
        self.assertEqual(units, ['logged'] + [f'sweep:{w}' for w in wings['sweep']] + ['walls']
                         + [f'map1600:{w}' for w in wings['sweep']] + [f'map4000:{w}' for w in wings['sweep']])


if __name__ == '__main__':
    if len(sys.argv) > 1 and not sys.argv[1].startswith('-'):
        EXE = os.path.abspath(sys.argv.pop(1))
    unittest.main()
