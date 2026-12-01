"""Real maps (the game's map files as installed, Mods/MAP over the archives, only read), underlaid and built into a
DESTRUCT here the way an install does: each map digs something, each dug placement finds exactly one height field the
way the runtime does (src/terrain_destruct.cpp FindField: every placed underlay field whose axes are the placement's,
its first sample within kFieldAt, its steps / samples the same: terraindig::FieldIs), and each placement's cover is
measured on that field (its res is the field's, else terraindig::Parse refuses the file). Live round 4 (2026-12-01):
IG_CRATER601 and NW_KOUSOUBLD01 took the first field found (19x19 / 961x962) while the cover was measured on another
(697x697 / 410x410) and dug nothing; IG_CAVE01's block must stay dug with the underlay a compound (map_underlay.wrap).
IG_CRATER601 is built here too (about 2 min on one core: past 40 min before the native kernels and the culling of
pylib/map_underlay.py, 2026-12-01); NW_KOUSOUBLD01 (42 s) has the same several fields of different samples in one world."""
from __future__ import annotations

import unittest

import numpy as np

import gamedir
import hkfile
import hkheightfield
import make_destruct_data as dd
import make_map_underlay as mmu
import bigmap
import map_underlay

GAME = gamedir.find()
FIELD_AT, FIELD_STEP = 0.05, 1e-4          # src/terrain_destruct_logic.h kFieldAt / kFieldStep


def _fields(mad: bytes) -> dict[str, list[tuple]]:
    """Per model: every underlay field of its bodies (x0, z0, sx, sz, res_x, res_z) in the model's space."""
    out: dict[str, list[tuple]] = {}
    for b in hkfile.Physics(hkfile.read(bigmap.Marc.parse(mad).get('collision.hkt'))).bodies():
        got = map_underlay.field_of(b.shape) if map_underlay.TAG in b.name else None
        if got is not None:
            r = hkheightfield.read(got[0])
            out.setdefault(b.name.split('.', 1)[0].lower(), []).append((got[1], got[2], r.sx, r.sz, *r.h.shape))
    return out


@unittest.skipUnless(GAME, 'needs the game (Root.cpk / Chunk02.cpk, only read)')
class DugFields(unittest.TestCase):
    maps: mmu.Maps
    found: dict

    @classmethod
    def setUpClass(cls) -> None:
        cls.maps = mmu.Maps(GAME)
        cls.found = {n: (kind, read, info) for n, kind, read, info in dd.maps_of(GAME)[0]}

    def check(self, name: str) -> None:
        """The map as an install makes it from the game's files now (Mods/MAP over the archives: IG_CAVE01 is a map
        another installer of ours wrote): the underlay (make_map_underlay._job, cloned when the ledger lets it), then
        the DESTRUCT on it (make_destruct_data.build_all)."""
        if name not in self.found:
            self.skipTest(f'{name} is not installed')
        mad0, mad, rep = mmu.build_map(self.maps, name)
        self.assertIsNotNone(mad0, mad)
        files = {f'{name}.MAD': mad, **{f'{name}.{k}': v for k, v in rep.files.items()}}
        kind, read, info = self.found[name]
        data, _ = dd.build(name, lambda n: files.get(n.upper()) or read(n), kind, dd.load_overrides(), info)
        d = dd.unpack(data)
        fields = _fields(mad)
        for m, fs in fields.items():
            self.assertEqual(len(fs), 1, f'{name}: {m} has {len(fs)} underlay fields')
        pieces = d['pieces']
        dug = [k for k, p in enumerate(pieces) if p['field'] is not None]
        self.assertTrue(dug, f'{name}: no piece has a field (nothing dug)')
        # every placed underlay field in the world: (rotation, corner) per placement of a model with a field
        placed = []
        for inst in d['instances']:
            m = pieces[inst['piece']]['name'].lower()
            if m in fields:
                r = map_underlay._rotation(inst['rot'])
                x0, z0, sx, sz, rx, rz = fields[m][0]
                placed.append((r, r @ np.array([x0, 0.0, z0]) + np.array(inst['pos']), sx, sz, rx, rz))
        seen = 0
        for inst in d['instances']:
            want = pieces[inst['piece']]['field']
            if want is None:
                continue
            seen += 1
            r_p, pos_p = map_underlay._rotation(inst['rot']), np.array(inst['pos'])
            match = 0
            for r, at, sx, sz, rx, rz in placed:
                if np.abs(r - r_p).max() >= 1e-3:
                    continue
                local = r_p.T @ (at - pos_p)
                if abs(local[1]) > 1.0:
                    continue
                if ((rx, rz) == tuple(want[4:6]) and abs(local[0] - want[0]) <= FIELD_AT and
                        abs(local[2] - want[1]) <= FIELD_AT and abs(sx - want[2]) <= FIELD_STEP and
                        abs(sz - want[3]) <= FIELD_STEP):
                    match += 1
            self.assertEqual(match, 1, f'{name}: record {inst["record"]} matches {match} fields')
            c = inst['cover']
            if c is not None:
                self.assertEqual((c['res_x'], c['res_z']), tuple(want[4:6]),
                                 f'{name}: record {inst["record"]} cover on another field')
        self.assertGreater(seen, 0)

    def test_nw_kousoubld01(self) -> None:
        self.check('NW_KOUSOUBLD01')

    def test_ig_cave01(self) -> None:
        self.check('IG_CAVE01')

    def test_ig_crater601(self) -> None:
        self.check('IG_CRATER601')


if __name__ == '__main__':
    unittest.main()
