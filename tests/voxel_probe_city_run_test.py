"""The city's run from its command to its verdict without the game: what tests/autopilot/voxel_city_run.py writes for the probe, the probe
itself on a made town (voxel_probe_city_test, the first argument), and pylib/voxel_judge.py on what it said."""
from __future__ import annotations

import os
import subprocess
import sys
import tempfile
import unittest

import numpy as np

import map_underlay
import test_voxel_city_run as made
import voxel_city_run as city
import voxel_judge as judge
import voxel_recipe as vr

EXE = ''


def painted(rows: list[str]) -> dict[str, np.ndarray]:
    """A photo as the probe says it is: grey where its own faces are, a little darker where a break is, and both darker where the probe
    says the sun does not reach."""
    img = np.zeros((1080, 1920, 3), np.uint8)
    for r in rows:
        if 'VXCITY tone ' in r:
            for at in filter(None, r.split(' at=')[1].split(',')):
                x, y = (float(v) for v in at.split(':'))
                img[int(y * 1080) - 2:int(y * 1080) + 3, int(x * 1920) - 2:int(x * 1920) + 3] = (150 if 'of=own' in r else 140) // (1 if ' lit=1 ' in r else 2)
    return {'city-hole': img}


WALL, STOREY, RAILED = .5, 4., 17


def boxes(h: city.House) -> list[tuple[float, ...]]:
    """Four walls, a floor to every storey and a roof, in its frame."""
    (x, y, z), (a, b, c) = h.low, h.high
    walls = [(x, y, z, a, b, z + WALL), (x, y, c - WALL, a, b, c), (x, y, z + WALL, x + WALL, b, c - WALL), (a - WALL, y, z + WALL, a, b, c - WALL)]
    floors = [(float(f), float(f) + .3) for f in np.arange(y + STOREY, b - 2, STOREY)] + [(b - 1.2, b)]      # the roof thick enough for its break to be seen
    rail = made.balcony() if h.record == RAILED else []
    return rail + walls + [(x + WALL, f, z + WALL, a - WALL, g, c - WALL) for f, g in floors]


def triangles(some: list[tuple[float, ...]]) -> np.ndarray:
    """As voxel_bake.placed gives them: 1/256 m."""
    out = []
    for lo, hi in ((b[:3], b[3:]) for b in some):
        for a in range(3):
            u, v = (a + 1) % 3, (a + 2) % 3
            for side in (lo, hi):
                p = np.zeros((4, 3))
                p[:, a] = side[a]
                p[:, u], p[:, v] = (lo[u], hi[u], hi[u], lo[u]), (lo[v], lo[v], hi[v], hi[v])
                out += [p[[0, 1, 2]], p[[0, 2, 3]]]
    return np.floor(np.array(out) * vr.UNIT + .5).astype(np.int64)


def town() -> list[city.House]:
    return [made.house(10, 0, 0, turn=(0., 30., 0.)), *made.town()[1:], made.house(RAILED, -80, 120, turn=(0., 40., 0.))]


def chosen(some: list[city.House]) -> city.Field:
    return city.choose([h for h in some if h.record != RAILED], [])


class Whole(unittest.TestCase):
    def run_probe(self, *how: str, model: bytes | None = None) -> tuple[int, list[str]]:
        some = town()
        field = chosen(some)
        ids = {h.record: h.record for h in some}
        geometry = {h.record: np.asarray(boxes(h)) for h in some}
        bars = city.rail(some, field, ids, ids, lambda r: triangles(geometry[r]) / vr.UNIT,
                         matter_of=lambda r: geometry[r])
        self.assertIsNotNone(bars)
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, 'city.txt'), 'w', encoding='utf-8', newline='\n') as f:
                f.write(city.spec(field, bars))
            with open(os.path.join(d, 'city_model.bin'), 'wb') as f:
                f.write(city.model_bytes(field.houses[0], triangles(boxes(field.houses[0]))) if model is None else model)
            with open(os.path.join(d, 'world.txt'), 'w', encoding='utf-8', newline='\n') as f:
                for h in sorted(some, key=lambda h: h.record != field.houses[4].record):
                    b = boxes(h)
                    f.write(' '.join(map(str, [h.record, int(h.voxels), *h.pos, *map_underlay._rotation(h.turn).T.ravel(), len(b), *(v for x in b for v in x)])) + '\n')
                f.write(f'player {field.start[0]} {field.houses[0].pos[1]} {field.start[2]}\n')
            r = subprocess.run([EXE, d, *how], capture_output=True, text=True, encoding='utf-8', timeout=600, check=False)
        return r.returncode, r.stdout.splitlines()

    def test_from_its_start_to_its_end(self) -> None:
        code, rows = self.run_probe()
        self.assertEqual(code, 0, rows[-12:])
        self.assertFalse([r for r in rows if ' fault ' in r or ' stop: ' in r or 'numberless' in r or 'why=late' in r or 'shot-missed' in r])
        verdicts = judge.city(rows, [*made.PLUGIN[:-1], '2 VOXEL off: its world goes'], painted(rows))
        # The test town's broken faces are all in shade. Missing direct
        # sunlight must not pass as measured contrast.
        self.assertEqual({v.item: v.answer for v in verdicts if v.answer != judge.YES},
                         {'break': judge.NODATA, 'tone': judge.NODATA}, [v.line() for v in verdicts])
        self.assertEqual(judge.conclude(verdicts, False)[0], 1)
        # Add a synthetic sunlit panel to the left of the same test photo.
        # Keep the measured directions and samples of the original panel.
        lit = []
        for row in rows:
            if 'VXCITY tone ' not in row or ' lit=0 ' not in row:
                continue
            header, coords = row.split(' at=')
            points = [tuple(map(float, pt.split(':'))) for pt in coords.split(',') if pt]
            lit.append(header.replace(' lit=0 ', ' lit=1 ') + ' at=' +
                       ','.join(f'{x * .25:.6f}:{y:.6f}' for x, y in points))
        paired = rows + lit
        verdicts = judge.city(paired, [*made.PLUGIN[:-1], '2 VOXEL off: its world goes'], painted(paired))
        self.assertEqual({v.item: v.answer for v in verdicts if v.answer != judge.YES}, {'break': judge.NODATA}, [v.line() for v in verdicts])
        self.assertEqual(judge.conclude(verdicts, False)[0], 0)
        self.assertEqual([r.split()[-1] for r in rows if 'VXPROBE shot ' in r], ['city-whole', 'city-hole', 'city-fall-before', 'city-fall'])
        self.assertTrue(any('VXACC foreign at=close pixels=' in r and ' places=0 ' not in r for r in rows), 'the tree was never seen')
        beats = [r for r in rows if 'VXPROBE beat ' in r]
        self.assertIn('waits for the player', beats[0])
        for item in set(judge.CITY_ITEMS) - {'stocks'}:                       # each of them says so while it runs; that one is over in a second
            self.assertTrue(any(f' at {item} phase=' in b for b in beats), item)

    def test_a_rail_that_is_only_drawn_is_no_rail(self) -> None:
        code, rows = self.run_probe('norail')
        self.assertEqual(code, 0)
        v = next(v for v in judge.city(rows, made.PLUGIN) if v.item == 'rail')
        self.assertEqual(v.answer, judge.NO, v.line())
        self.assertIn('a bar is not met', v.why)
        self.assertIn('he got through', v.why)

    def test_a_model_of_another_size_is_refused_at_once(self) -> None:
        field = chosen(town())
        raw = triangles(boxes(field.houses[0]))
        code, rows = self.run_probe(model=raw.astype('<f4').tobytes())      # 1/256 m given for m: the launch of 2026-12-24
        self.assertEqual(code, 1)
        self.assertIn('VXPROBE refused: mode=city: city_model.bin is not as large as its building', rows)
        with self.assertRaises(SystemExit):
            city.model_bytes(field.houses[0], raw * vr.UNIT)
        with self.assertRaises(SystemExit):
            city.model_bytes(field.houses[2], raw)

    def test_no_player(self) -> None:
        code, rows = self.run_probe('noplayer')
        self.assertEqual(code, 0)
        self.assertGreater(sum('VXPROBE beat ' in r and r.endswith('waits for the player') for r in rows), 20)
        self.assertTrue(any('VXPROBE stop: no player' in r for r in rows))

    def test_a_building_that_is_not_there(self) -> None:
        code, rows = self.run_probe('short')
        self.assertEqual(code, 0)
        self.assertTrue(any(r.endswith('waits for the buildings there=4 of 5') for r in rows), [r for r in rows if 'beat' in r])
        self.assertFalse(judge.accepted(judge.city(rows, made.PLUGIN)))


if __name__ == '__main__':
    EXE = sys.argv.pop(1)
    unittest.main()
