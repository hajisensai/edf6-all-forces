"""gunpunch_analyze.py on made pictures and logs (no game), and gunpunch_run.py's plan of a run."""
from __future__ import annotations

import contextlib
import io
from functools import lru_cache
import json
import math
import os
import tempfile
import unittest
from unittest import mock

import gunpunch_analyze as ga
import gunpunch_run as gr
import numpy as np
from PIL import Image

AFTER = (1, 2, 3, 4, 5, 6, 8, 11, 15, 22, 30, 60, 90)
CALIBRE = {'EDF6TR_BMPT_MISSION': 30.0, 'EDF6TR_GDF005_MISSION': 38.0, 'V505_TANK_MISSION': 120.0}
WIDE, TALL = 320, 180


def ground(seed: int = 1) -> np.ndarray:
    """A textured scene: smooth noise, so a block of it is found again wherever it goes."""
    rng = np.random.default_rng(seed)
    coarse = Image.fromarray(rng.integers(60, 140, (TALL // 6, WIDE // 6), dtype=np.uint8))
    return np.repeat(np.asarray(coarse.resize((WIDE, TALL), Image.Resampling.BICUBIC), np.float32)[:, :, None], 3, axis=2)


@lru_cache(maxsize=128)
def shot_png(want: int, radius: float, dim: bool) -> bytes:
    """Cache immutable encoded fixture data. Each case still runs its own file I/O and analysis."""
    im = ground() + np.random.default_rng(want + 9).normal(0, 1, (TALL, WIDE, 1))
    if radius:
        y, x = np.ogrid[0:TALL, 0:WIDE]
        im[(x-150)**2+(y-90)**2 < radius*radius] = (255,250,235) if want<=3 and not dim else (240,200,90)
    buf = io.BytesIO()
    Image.fromarray(np.clip(im,0,255).astype(np.uint8)).save(buf,format="PNG")
    return buf.getvalue()


class Bench:
    """A run's folder: every set the runner asks for, the effect's size by calibre."""

    def __init__(self, folder: str, **odd: float) -> None:
        self.folder, self.odd, self.set, self.rows = folder, odd, 0, []

    def head(self, row: str, mode: str, tag: str) -> None:
        self.set += 1
        self.rows.append({'k': 'set', 'set': self.set, 'mode': mode, 'row': row, 'tag': tag,
                          'guns': [{'file': 'X', 'sample': 1, 'mm': CALIBRE[row]}]})

    def frame(self, tag: str, rel: int, shot: int, back: float, shake: float, aim: float) -> None:
        on = [1, 1, 1] if tag == 'on' else [0, 0, 0]
        if self.odd.get('ini_stuck'):
            on = [0, 0, 0]
        yaw = math.radians(shake)
        up = math.radians(20)
        look = [math.sin(yaw), 0.0, math.cos(yaw)]
        top = [look[0] * math.cos(up), math.sin(up), look[2] * math.cos(up)]
        self.rows.append({'k': 'f', 'set': self.set, 'gf': len(self.rows), 'ms': len(self.rows) * 16.667, 'shot': shot, 'rel': rel, 'ini': on,
                          'bone': [[0.0, 1.0, 2.0 - back]], 'eye': [0.0, 3.0, 0.0], 'look': look, 'top': top, 'aim': [0.1, 3.1415 + aim, 0.0, 0.0],
                          'dir': [0.0, math.sin(tilt := 0.1 if self.odd.get('other_way') and tag == 'on' else 0.0), math.cos(tilt)]})

    def shot(self, row: str, tag: str) -> None:
        self.head(row, 'shot', tag)
        size = CALIBRE[row] / 120.0
        for rel in (-1, -1, *range(91)):
            run = (0.03 + 0.2 * size) * math.exp(-rel / 12) if rel >= 0 and tag == 'on' and not self.odd.get('no_recoil') else 0.0
            self.frame(tag, rel, int(rel == 0), run, 0.0, 0.0)
        last = 40 if self.odd.get('long_fire') else 8
        radius = (20 + 40 * size) * (1.0 if tag == 'on' or self.odd.get('stock_fire') else 0.5)
        for want in (-2, -1, *AFTER):
            name = f'{self.set:02d}_{row}_{tag}_{"m" if want < 0 else "p"}{abs(want):02d}.png'
            with open(os.path.join(self.folder, name),'wb') as out:
                out.write(shot_png(want, radius if 0 < want <= last else 0., bool(self.odd.get('dim') and want<=3)))
            self.rows.append({'k': 'p', 'set': self.set, 'name': name, 'want': want, 'rel': want, 'gf': 0, 'present': 0, 'w': WIDE, 'h': TALL, 'step': 1})

    def burst(self, row: str, tag: str) -> None:
        self.head(row, 'burst', tag)
        peak = 0.05 + 0.5 * CALIBRE[row] / 120.0
        for i in range(300):
            since = i - 160 if i > 160 else (i - 20) % 20 if i >= 20 else None
            shake = 0.0
            if since is not None and tag == 'on' and not self.odd.get('no_shake'):
                shake = peak * math.exp(-since / (400.0 if self.odd.get('long_shake') else 6.0)) * math.cos(since * 2.2)
            aim = math.radians(0.4) if self.odd.get('aim_moves') and tag == 'on' and 20 < i < 90 else 0.0
            if self.odd.get('aim_shakes'):
                aim = math.radians(shake)
            self.frame(tag, i - 20 if i >= 20 else -1, int(20 <= i <= 160 and (i - 20) % 20 == 0), 0.0, shake + 0.002 * i, aim)

    def write(self) -> None:
        for row in CALIBRE:
            for tag in ('off', 'on'):
                self.shot(row, tag)
                self.burst(row, tag)
        with open(os.path.join(self.folder, ga.LOG), 'w', encoding='utf-8') as f:
            f.writelines(json.dumps(r) + '\n' for r in self.rows)


def verdict(**odd: float) -> tuple[int, str, list[str]]:
    with tempfile.TemporaryDirectory() as folder, contextlib.redirect_stdout(io.StringIO()) as out:
        Bench(folder, **odd).write()
        rc = ga.report(folder, list(CALIBRE), False)
        return rc, out.getvalue(), os.listdir(folder)


class Verdict(unittest.TestCase):
    def test_a_working_effect_passes(self):
        rc, out, files = verdict()
        self.assertEqual(rc, 0, out)
        self.assertTrue(out.endswith('PASS\n'))
        for name in ('GDF-005', 'BMPT', 'Blacker'):
            self.assertIn(f'compare_{name}.png', files)

    def test_each_fault_is_named(self):
        for odd, said in (('no_recoil', 'the barrel ran'), ('dim', 'not white-hot'), ('long_fire', 'fire still there'),
                          ('no_shake', 'the drawn camera shakes'), ('long_shake', 'the shake is not over'),
                          ('aim_moves', 'the aim moved'), ('aim_shakes', 'the shake is in the aim'), ('stock_fire', 'no more fire than'), ('ini_stuck', 'the switches were'),
                          ('other_way', 'deg apart')):
            with self.subTest(odd), mock.patch.object(ga, 'bend', return_value=(math.nan, 0)):   # not judged, and slow
                rc, out, _ = verdict(**{odd: 1})
                self.assertEqual(rc, 1)
                self.assertIn(said, out)

    def test_a_missing_set_and_the_runners_own_problems_fail(self):
        with tempfile.TemporaryDirectory() as folder, contextlib.redirect_stdout(io.StringIO()) as out:
            bench = Bench(folder)
            bench.write()
            self.assertEqual(ga.report(folder, list(CALIBRE), False, ['no answer to "finish"']), 1)
            self.assertEqual(ga.report(folder, [*CALIBRE, 'V601_TANK_AI'], False), 0)   # a reference missing is only said
            self.assertIn('reference: Varius: only no shot set', out.getvalue())


class Measures(unittest.TestCase):
    def test_reference_is_per_shot_and_matches_independent_rgb_checks(self):
        rng = np.random.default_rng(321)
        for count in (1,2,3):
            before = [rng.integers(0,256,(28,39,3)).astype(np.float32) for _ in range(count)]
            last = before[-1]
            ref = ga.fire_reference(last)
            limit = max(20., float(np.percentile(np.abs(last-before[0]).max(axis=2),99.5))+8.)
            self.assertEqual(ga.noise_limit(before),limit)
            for i in range(4):
                im = rng.integers(0,256,last.shape).astype(np.float32)
                light = im@ga.LUMA
                red = im[...,0]-im[...,2]
                white = (light>245) & (light-ga.around(last@ga.LUMA)>30)
                orange = ((red>110) & (im[...,0]>200) & (light-last@ga.LUMA>50) &
                          (red-ga.around(last[...,0]-last[...,2])>30))
                mask,actual = ga.change(before,im)
                np.testing.assert_array_equal(actual,light)
                np.testing.assert_array_equal(mask,np.abs(im-last).max(axis=2)>limit)
                for hot,expected in ((True,white|orange),(False,orange)):
                    self.assertEqual(ga.fire_fraction(ref,im,light,hot),float(expected.mean()))
                    self.assertEqual(ga.fire(before,im,hot),float(expected.mean()))

    def test_bend_finds_a_known_shift(self):
        base = ground(3)
        self.assertAlmostEqual(ga.bend(base, np.roll(base, (3, 4), axis=(0, 1)))[0], 5.0, places=5)
        self.assertEqual(ga.bend(base, base)[0], 0.0)
        self.assertEqual(ga.bend(np.zeros_like(base), base)[1], 0)   # no texture: nothing to match

    def test_a_highlight_the_haze_moved_is_no_fire(self):
        base = ground(3)
        base[80:90, 100:110] = 255.0
        moved = np.roll(base, 9, axis=1)
        self.assertEqual(ga.fire([base], moved), 0.0)
        moved[20:40, 200:220] = (255.0, 180.0, 60.0)
        self.assertGreater(ga.fire([base], moved), 2e-4)

    def test_noise_is_not_a_change(self):
        rng = np.random.default_rng(2)
        a, b, c = (np.clip(ground() + rng.normal(0, 4, (TALL, WIDE, 3)), 0, 255).astype(np.float32) for _ in range(3))
        self.assertLess(float(ga.change([a, b], c)[0].mean()), 1e-3)

    def test_the_twin_barrel_that_fired_is_the_one_measured(self):
        rows = [{'rel': -1, 'bone': [[0, 0, 0], [1, 0, 0]]}, {'rel': 0, 'bone': [[0, 0, 0], [1, 0, -0.05]]},
                {'rel': 1, 'bone': [None, [1, 0, -0.01]]}]
        peak, left = ga.barrel(rows)
        self.assertAlmostEqual(peak, 50.0)
        self.assertAlmostEqual(left, 10.0)

    def test_roll_is_an_angle_of_the_camera(self):
        r, up = math.radians(3), math.radians(20)
        top = [math.sin(up) * math.sin(r), math.sin(up) * math.cos(r), math.cos(up)]
        yaw, pitch, roll = ga.angles([{'look': [0.0, 0.0, 1.0], 'top': top}])[0]
        self.assertAlmostEqual(yaw, 0.0)
        self.assertAlmostEqual(pitch, 0.0)
        self.assertAlmostEqual(abs(roll), 3.0, places=6)


class Runner(unittest.TestCase):
    def test_gaps_are_replaced_by_one_complete_new_set(self):
        cmd = 'shot row=V505_TANK_MISSION tag=off'
        session = gr.Session('unused', None, 'unused', 0)
        session._probe_once = mock.Mock(side_effect=['GUNPUNCH done shot row=V505_TANK_MISSION tag=off set=1 shots=1 gap=4',
                                                     'GUNPUNCH done shot row=V505_TANK_MISSION tag=off set=2 shots=1 gap=0'])
        with contextlib.redirect_stdout(io.StringIO()):
            session.probe(cmd)
        self.assertEqual(session._probe_once.call_args_list, [mock.call(cmd), mock.call(cmd)])
        self.assertFalse(session.failed)

    def test_failed_sets_and_unrecoverable_gaps_are_not_accepted(self):
        session = gr.Session('unused', None, 'unused', 0)
        session._probe_once = mock.Mock(return_value='GUNPUNCH done shot row=X tag=on set=3 shots=1 gap=3')
        with contextlib.redirect_stdout(io.StringIO()):
            session.probe('shot row=X tag=on')
        self.assertEqual(session._probe_once.call_count, 3)
        self.assertIn('no distinct Present at +3', session.failed[0])
        session._probe_once = mock.Mock(return_value='GUNPUNCH FAILED shot row=X tag=on: no shots')
        session.probe('shot row=X tag=on')
        self.assertEqual(session._probe_once.call_count, 1)
        self.assertEqual(len(session.failed), 2)
        session._probe_once = mock.Mock(return_value='GUNPUNCH all pictures written: 119 (1 lost) in X')
        session.probe('finish')
        self.assertEqual(len(session.failed), 3)

    def test_offsets_are_checked_even_for_reference_vehicles(self):
        self.assertEqual(ga.OFFSETS, (-2, -1, *AFTER))
        seq = [{'want': n, 'rel': n} for n in ga.OFFSETS]
        group = {'set': 11, 'pictures': seq}
        self.assertIsNone(ga.coverage_problem(group))
        group['pictures'] = [p for p in seq if p['want'] != 3]
        self.assertIn('missing [3]', ga.coverage_problem(group))
        group['pictures'] = seq
        seq[-1]['rel'] = 92
        self.assertIn('(90, 92)', ga.coverage_problem(group))
        seq[-1] = seq[-2]
        self.assertIn('missing [90]', ga.coverage_problem(group))

    def test_the_plan_pairs_every_set(self):
        state, seen = 'off', []
        for kind, what in gr.plan(list(gr.VEHICLES), True):
            if kind == 'ini':
                self.assertNotEqual(what, state)
                state = what
            elif what != 'finish':
                seen.append(what)
                self.assertIn(f'tag={state}', what)      # a set is always taken with its own switches in effect
        self.assertEqual(len(seen), 2 + 4 * 4)
        self.assertEqual(len(set(seen)), len(seen))
        self.assertTrue(seen[0].startswith('foot'))        # on foot before any ride
        self.assertEqual(gr.plan(['BMPT'], False)[-1], ('cmd', 'finish'))

    def test_options(self):
        self.assertEqual(gr.options([]), {'only': list(gr.VEHICLES), 'foot': True, 'audible': False, 'models': None, 'split': False})
        self.assertEqual(gr.options(['--only', 'bmpt', '--no-foot', '--audible']), {'only': ['BMPT'], 'foot': False, 'audible': True, 'models': None, 'split': False})
        with self.assertRaises(SystemExit):
            gr.options(['--only', 'TANK'])
        self.assertEqual(gr.settings(False), ('GunPunchFx=0', 'GunBarrelRecoil=0', 'GunShake=0'))


if __name__ == '__main__':
    unittest.main()
