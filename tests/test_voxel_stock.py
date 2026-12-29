"""pylib/voxel_stock.py: all of the stock's buildings baked together come out as each by itself."""
from __future__ import annotations

import os
import random
import struct
import tempfile
import types
import unittest
from unittest import mock

import numpy as np

import bigmap
import edf6native
import rootcpk
import voxel_bake as vb
import voxel_check
import voxel_recipe as vr
import voxel_stock as vs
import voxel_unfit
from test_voxel_bake import STILL, around, stock


def places() -> tuple[list, dict]:
    """The same house with one sign, another, two; a higher one; one that is no building; and the first once more."""
    parts, models = stock()
    models |= {'ads.mdb': np.array(around(0, 0, 0, 4, 1, .2)), 'air.mdb': np.array(around(0, 0, 0, 1, 40, 1))}
    house, sign = parts[:-1], parts[-1]
    high = (*house[:-1], ('wall.mdb', (0., 15., 0.), STILL), ('roof.mdb', (0., 18.5, 0.), STILL))
    groups = [(*house, sign), (*house, ('ads.mdb', (-6., 4., 7.5), STILL)), (*high, sign), (*house, sign, ('ads.mdb', (-6., 8., 7.5), STILL)),
              (('none.mdb', (0., 0., 0.), STILL),), (*house, sign)]
    return [('house.mosb', g) for g in groups], models


def entry(parts, r, signs=()):  # noqa: ANN001, ANN201
    """A MAPO of one entry with these parts, laid out anyhow, and these signs; where the entry is."""
    first, parts = len(parts), (*parts, *signs)
    names = b''.join((n + '\0').encode('utf-16-le') for n, _, _ in parts)
    start = 4 * r.randrange(1, 9)
    slots = start + bigmap.ENT
    header = slots + 4 * len(parts)
    descs = header + 8
    where = descs + 0x3C * len(parts)
    pool = where + 28 * len(parts)
    raw = bytearray(pool + len(names))
    struct.pack_into('<ii', raw, start + 4, slots - start, first)
    if signs or r.random() < .5:                # that there are none is said in two ways
        struct.pack_into('<i', raw, start + 0x18, header - start)
        struct.pack_into('<ii', raw, header, slots + 4 * first - header, len(signs))
    said = pool
    for k, (name, pos, turn) in enumerate(parts):
        ref, desc, at = slots + 4 * k, descs + 0x3C * k, where + 28 * k
        struct.pack_into('<i', raw, ref, desc - ref)
        struct.pack_into('<H', raw, desc, k if k < first else 3)
        struct.pack_into('<ii', raw, desc + 8, at + 12 - desc if turn != STILL else 0, at - desc if any(pos) else 0)
        struct.pack_into('<i', raw, desc + 0x20, said - desc)
        struct.pack_into('<7f', raw, at, *pos, *turn)
        said += 2 * len(name) + 2
    raw[pool:] = names
    return types.SimpleNamespace(raw=bytes(raw), ent_off=start, pool_off=pool, pool_n=len(names) // 2), start


def alone(placed, models) -> list[tuple[bytes, bytes]]:  # noqa: ANN001
    out = []
    for name, group in placed:
        g = vb.bake(group, models, vb.kind_of(name)).grid
        out.append((vr.encode(g), g.forms) if g else (b'', b''))        # with its forms: the grid's bytes name them
    return out


class Stock(unittest.TestCase):
    def bare(self, group, models) -> bytes:  # noqa: ANN001
        return vb.encoded(vb.bake(group, models, forms=False).grid)

    def written(self, placed, models, workers: int) -> tuple[bytes, list, vs.Reader, list]:  # noqa: ANN001
        """The file's bytes, what came of the baking, the file, and every building as the game makes it."""
        with tempfile.TemporaryDirectory() as at:
            path = os.path.join(at, 'x.vxst')
            baked = vs.write(path, vs.bake_all(placed, models, workers), [[2] * len(p[1]) for p in placed], {})
            with open(path, 'rb') as f:
                return f.read(), baked, vs.Reader(path), [vs.made(path, i) for i in range(len(placed))]

    def test_together_as_each_by_itself(self) -> None:
        placed, models = places()
        want = alone(placed, models)
        data, baked, r, made = self.written(placed, models, 1)
        self.assertEqual([m[:2] for m in made], want)
        self.assertEqual([m[2] for m in made], ['' if g else 'no voxels of it' for g, _ in want])
        self.assertEqual([bool(b.why) for b in baked], [not g for g, _ in want])
        self.assertTrue(all(b.grid is None for b in baked))
        self.assertEqual(r.placements[0], r.placements[5])
        self.assertEqual(r.placements[4], (*(vs.NONE,) * 4, *[0] * 7, *r.placements[4][11:]))
        self.assertEqual(len({p[0] for p in r.placements}), len({g for g, _ in want}), 'each different one once')
        self.assertEqual(self.written(placed, models, 2)[0], data, 'however many work on it')
        real = vs.pack
        with mock.patch.object(vs, 'pack', lambda b: real(b) + b'\0'):
            other = self.written(placed, models, 1)[0]
        self.assertNotEqual(other, data)
        self.assertEqual(other[40:48], data[40:48], 'another Windows may pack otherwise: the room is asked what is in it')
        less = self.written(placed[:-2], models, 1)[0]
        self.assertNotEqual(less[40:48], data[40:48])
        for batch, lot in ((1, vs.LOT), (24, 5000)):
            with self.subTest(batch=batch, lot=lot), mock.patch.object(vs, 'BATCH', batch), mock.patch.object(vs, 'LOT', lot):
                self.assertEqual([m[:2] for m in self.written(placed, models, 1)[3]], want)

    def test_turned_parts(self) -> None:
        """What the game puts together of the models is what the baking had, any turn."""
        models = {'house.mdb': np.array(around(0, 0, 0, 16.3, 13.1, 14.7)), 'no.mdb': np.zeros((0, 3, 3))}
        r = random.Random(5)
        placed = [('house.mosb', (('no.mdb', (0., 0., 0.), STILL), ('house.mdb', (r.uniform(-9, 9), -r.random(), r.uniform(-9, 9)),
                                                                    (0., r.uniform(-1, 1), 0., r.uniform(.1, 1))))) for _ in range(6)]
        want = alone(placed, models)
        made = self.written(placed, models, 1)[3]
        self.assertTrue(all(g and f for g, f in want))
        self.assertEqual([m[:2] for m in made], want)

    def test_shapes_that_are_not_the_installation_s(self) -> None:
        """What the file says of a building's shapes is of that very building: with another's, or none, it is not taken over."""
        placed, models = places()
        real, first = vs._known, []

        def known(*a, **k):  # noqa: ANN002, ANN003, ANN202
            first.append(real(*a, **k))
            return first[0]
        with mock.patch.object(vs, '_known', known):
            made = self.written(placed, models, 1)[3]
        self.assertGreater(len(set(first)), 1)
        self.assertEqual(sorted((bool(m[0]), m[2]) for m in made), sorted([(True, ''), (False, 'no voxels of it'), *[(False, 'its forms are not those of its installation')] * 4]))

    def test_loose_slabs_have_no_voxels(self) -> None:
        """They would be drawn and nothing would stop there."""
        placed, models = places()
        real = vb.bake

        def bake(*a, **k):  # noqa: ANN002, ANN003, ANN202
            out = real(*a, **k)
            out.crumbs = ((0, np.arange(3)),) if out.grid else ()
            return out
        with mock.patch.object(vb, 'bake', bake):
            baked, r, _ = self.written(placed[:1], models, 1)[1:]
        self.assertEqual((baked[0].why, r.placements[0][:3]), (vs.LOOSE, (vs.NONE,) * 3))

    def test_signs(self) -> None:
        """Never the grid's, numbered after the parts, and all else as without them."""
        placed, models = places()
        boxes = ((-256, 900, 1900, 0, 1500, 2200), (0, 0, 0, -1, -1, -1))
        _, _, r, made = self.written([placed[0], (*placed[0], boxes)], models, 1)
        self.assertEqual(made[0], made[1])
        plain, signed = (list(struct.iter_unpack('<I6i', r.blob(p[2]))) for p in r.placements)
        count = len(placed[0][1])
        self.assertEqual(signed, [*plain, (count, *boxes[0]), (count + 1, *boxes[1])])
        self.assertEqual([p[12] for p in r.placements], [count] * 2)

    def test_what_is_the_grid_s_and_what_is_not(self) -> None:
        """Every part is one or the other; the box is that of the matter, and the others' that of what is drawn of them."""
        placed, models = places()
        placed = [(n, (*g, ('none.mdb', (0., 1., 0.), STILL))) for n, g in placed]
        baked, r, _ = self.written(placed, models, 1)[1:]
        for i, (name, group) in enumerate(placed):
            grid, own, rest, known, *box, first, parts = r.placements[i]
            self.assertEqual((r.modes[first:first + parts], parts), ([(2,)] * len(group), len(group)))
            if grid == vs.NONE:
                continue
            self.assertEqual(r.blob(known)[:4], b'VXK1', 'what its shapes come to is in the file with it')
            mine = [k for k, *_ in struct.iter_unpack('<2I7d', r.blob(own))]
            others = list(struct.iter_unpack('<I6i', r.blob(rest)))
            self.assertEqual(sorted(mine + [k for k, *_ in others]), list(range(len(group))))
            for k, *ends in others:
                tri = models.get(group[k][0], ())
                at = vb.placed(tri, *group[k][1:]).reshape(-1, 3) if len(tri) else None
                self.assertEqual(ends, [*at.min(0), *at.max(0)] if at is not None else [0, 0, 0, -1, -1, -1])
            g = vb.bake(group, models, vb.kind_of(name), forms=False).grid
            solid = np.argwhere(g.cells & 15)[:, (2, 0, 1)]
            self.assertEqual(box, [*(g.origin + solid.min(0) * g.cell), *(g.origin + (solid.max(0) + 1) * g.cell), g.origin[1]])
        self.assertEqual(sum(b.grid is None and not b.why for b in baked), 5)

    def test_a_building_is_known_by_its_place_and_its_parts(self) -> None:
        """What placed_in works out of a map file is what the game works out of the map in memory, and a changed building is another."""
        placed, models = places()
        r = random.Random(7)
        with tempfile.TemporaryDirectory() as at:
            path = os.path.join(at, 'x.vxst')
            entries, rows = [], []
            for i, (_, group) in enumerate(placed):
                parts = [(n.upper() if k % 2 else n, p, q) for k, (n, p, q) in enumerate(group)]
                signs = tuple(('ads.mdb', (float(k), 4., 7.5), STILL) for k in range(i % 3))
                mapo, start = entry(parts, r, signs)
                record = bytes(r.randrange(256) for _ in range(32))
                self.assertEqual((vb.parts(mapo, 0), vb.signs(mapo, 0)), (group, signs))
                self.assertEqual(vs.modes_of(mapo, 0, len(group)), tuple(range(len(group))))
                entries.append((record, mapo.raw, start))
                rows.append((i * 3, i, vs._fold(vs.parts_check(group, signs), record[4:28])))
            vs.write(path, vs.bake_all(placed, models, 1), [range(len(g)) for _, g in placed], {'town1': rows, 'Town': rows[1:3], 'zzz': []})

            def found(town: str, number: int, record: bytes, raw: bytes, start: int) -> int:
                return edf6native.lib().edf6_voxel_stock_find(path, town, number, record, raw, len(raw), start)
            for (number, i, _), (record, raw, start) in zip(rows, entries):
                self.assertEqual(found('TOWN1', number, record, raw, start), i)
                self.assertEqual(found('TOWN', number, record, raw, start), i if i in (1, 2) else -1)
                self.assertEqual([found(t, number, record, raw, start) for t in ('TOW', 'TOWN12', 'ZZZ', '')], [-1] * 4)
                self.assertEqual(found('TOWN1', number + 1, record, raw, start), -1)
                for b in range(32):
                    other = bytearray(record)
                    other[b] ^= 1
                    self.assertEqual(found('TOWN1', number, bytes(other), raw, start), -1 if 4 <= b < 28 else i)
                for _ in range(200):
                    other = bytearray(raw)
                    other[r.randrange(len(raw))] ^= 1 << r.randrange(8)
                    found('TOWN1', number, record, bytes(other), start)          # an answer, and no crash
            self.assertEqual(found('TOWN1', 0, entries[0][0], entries[1][1], entries[1][2]), -1, 'other parts')
            mapo, start = entry(placed[1][1], random.Random(1))
            self.assertEqual(found('TOWN1', 3, entries[1][0], mapo.raw, start), -1, 'and one without its sign')
            self.assertEqual(vs.Reader(path).maps, {'TOWN1': rows, 'TOWN': rows[1:3], 'ZZZ': []})

    @unittest.skipUnless(os.path.isfile(os.path.join(rootcpk.DEFAULT_GAME, 'Root.cpk')), 'needs the game')
    def test_the_game_s_own_map(self) -> None:
        archive, stem = next(m for m in vs.stock_maps(rootcpk.DEFAULT_GAME) if m[0] == 'Root.cpk' and vs.placed_in(rootcpk.DEFAULT_GAME, *m)[0])
        some, models = vs.placed_in(rootcpk.DEFAULT_GAME, archive, stem)
        self.assertTrue(all(len(p.modes) == len(p.parts) for p in some))
        m = bigmap.Marc.parse(rootcpk.Game(rootcpk.DEFAULT_GAME, archive).read('MAP', stem + '.MAC'))
        mb, mo = bigmap.MapB(m.get('map.mapb')), bigmap.MapO(m.get('map.mapo'))
        with tempfile.TemporaryDirectory() as at:
            path = os.path.join(at, 'x.vxst')
            vs.write(path, iter([[], ([vs.Made(i, vb.Baked(None, why='x')) for i in range(len(some))], [], [])]), [p.modes for p in some],
                     {stem: [(p.record, i, p.check) for i, p in enumerate(some)]})
            for i, p in list(enumerate(some))[:60]:
                self.assertEqual(edf6native.lib().edf6_voxel_stock_find(path, stem.upper(), p.record, mb.record(p.record), bytes(mo.raw), len(mo.raw),
                                                                       mo.ent_off + p.record * bigmap.ENT), i)

    def test_what_leans(self) -> None:
        """A record says one attitude in more ways than one."""
        for turn in ((0, 77, 0), (180, 0, 180), (-179.1, 0, 179.5), (0, 90, .8), (90, 88.8, 88.3), (2, 200, 0), (0, 0, -2)):
            self.assertTrue(vs.upright(turn), turn)
        for turn in ((180, 0, 0), (0, 0, 180), (90, 0, 0), (-90, -137, 0), (10, 0, 0), (0, 40, 4), (90, 90, 0)):
            self.assertFalse(vs.upright(turn), turn)

    def test_one_body_is_worked_out_once(self) -> None:
        placed, models = places()
        self.assertEqual([sorted(b) for b in sorted(vs.bodies(placed, models), key=min)], [[0, 1, 3, 5], [2], [4]])
        with mock.patch.object(vb._Bake, 'run', autospec=True, side_effect=vb._Bake.run) as run:
            self.written(placed, models, 1)
        self.assertEqual(run.call_count, 2)

    def test_the_log_names_only_what_has_no_voxels(self) -> None:
        placed, models = places()
        baked = self.written(placed, models, 1)[1]
        none = [i for i, b in enumerate(baked) if b.why]
        said = [s for s in vb.refusals([('map', placed[i][0], i, b) for i, b in enumerate(baked)]) if s.startswith('no voxels')]
        self.assertEqual(len(none), 1)
        self.assertEqual(said, [f'no voxels: {placed[4][0]} x1: {baked[4].why} (map 4)'])

    def test_what_is_off_its_model_has_no_voxels(self) -> None:
        placed, models = places()
        grid = vb.encoded(vb.bake(placed[0][1], models, forms=False).grid)
        same = [i for i, (g, _) in enumerate(alone(placed, models)) if g and self.bare(placed[i][1], models) == grid]
        self.assertTrue(0 in same and len(same) < 5)
        with mock.patch.dict(voxel_unfit.UNFIT, {vs._digest(grid).hex(): vb.OFF}):
            baked, _, made = self.written(placed, models, 1)[1:]
        self.assertEqual([i for i, b in enumerate(baked) if b.why == vb.OFF], same)
        self.assertEqual([i for i, m in enumerate(made) if not m[0]], sorted((*same, 4)))

    def test_the_list_of_those_is_what_is_measured(self) -> None:
        def row(name: str, grid: str, off: float, why: str = '') -> dict:
            return {'name': name, 'grid': grid, 'why': why, 'off': off}

        def rows() -> list[dict]:
            return [row('tent', 'a', .06), row('tent', 'a', .01), row('house', 'b', .06), row('rock', 'c', 0, vb.TOO_MUCH), row('hut', 'd', .01),
                    row('shed', '', 0, 'no inside')]
        with mock.patch.object(voxel_unfit, 'UNFIT', {'a': vb.OFF, 'd': vb.OFF}), mock.patch.object(voxel_check, 'amiss', lambda off: ['x'] * (off > .05)):
            some = rows()
            found, wrong = voxel_check.unfit(some)
            self.assertEqual(found, {'a': (vb.OFF, 'tent'), 'b': (vb.OFF, 'house'), 'c': (vb.TOO_MUCH, 'rock')})
            self.assertEqual(wrong, ['house: not in voxel_unfit.py', 'rock: not in voxel_unfit.py', 'd: in voxel_unfit.py, and nothing is wrong with it'])
            self.assertEqual([r['why'] for r in some], [vb.OFF, vb.OFF, '', vb.TOO_MUCH, vb.OFF, 'no inside'])
            with tempfile.TemporaryDirectory() as at:
                path = os.path.join(at, 'x.py')
                voxel_check.write_unfit(found, path)
                own: dict = {}
                with open(path, encoding='utf-8', newline='') as f:
                    exec(f.read(), own)                             # noqa: S102 - what was just written
            self.assertEqual(own['UNFIT'], {k: why for k, (why, _) in found.items()})

    def test_a_damaged_file_gives_no_building(self) -> None:
        placed, models = places()
        data = self.written(placed, models, 1)[0]
        with tempfile.TemporaryDirectory() as at:
            path = os.path.join(at, 'x.vxst')
            for cut in (0, 10, 30, 60, 200, len(data) // 2, len(data) - 1):
                with open(path, 'wb') as f:
                    f.write(data[:cut])
                self.assertTrue(any(vs.made(path, i)[2] for i in range(len(placed))), cut)
            r = random.Random(3)
            for _ in range(150):
                bad = bytearray(data)
                bad[r.randrange(4, 900) if r.random() < .5 else r.randrange(len(data))] ^= 1 << r.randrange(8)
                with open(path, 'wb') as f:
                    f.write(bad)
                vs.made(path, r.randrange(len(placed)))             # a building or a reason, and no crash

    def test_packed_and_back(self) -> None:
        for data in (b'x', bytes(range(256)) * 999, np.random.default_rng(1).bytes(70000)):
            packed = vs.pack(data)
            self.assertEqual(vs.unpack(packed, len(data)), data)
            with self.assertRaises((OSError, ValueError)):
                vs.unpack(packed[:len(packed) // 2], len(data))

    def test_another_file_is_turned_away(self) -> None:
        with tempfile.TemporaryDirectory() as at:
            path = os.path.join(at, 'x.vxst')
            for head in (b'', b'VXS2' + bytes(20), b'VXST' + struct.pack('<11I', vs.VERSION + 1, *[0] * 10)):
                with open(path, 'wb') as f:
                    f.write(head)
                with self.assertRaises(ValueError):
                    vs.Reader(path)


if __name__ == '__main__':
    unittest.main()
