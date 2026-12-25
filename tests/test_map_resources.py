"""pylib/map_resources.py: a map's resource list derived from its records (docs/re/streamworld-re.md §11.6).

Made-up MACs: each rule (.fmep -> its FMB in externals.sgo or a member; .trb -> its member; a .mdx / .mosb record's
map.mapo parts -> their .mdb in the RAB and collision key in the MAD; the _hk ones optional); bigmap.Marc.build writing
every MAC completed (the FMBs appended to externals.sgo, made when absent, the stock entries and their order kept, nothing
changed when nothing is missing). Where the game is: every stock map of Chunk02.cpk resolves whole and builds back byte
for byte."""
from __future__ import annotations

import os
import struct
import unittest

import bigmap
import gamedir
import map_resources as mr
import sgo

GAME = gamedir.find()


def _wstr(s: str) -> bytes:
    return s.encode('utf-16-le') + b'\0\0'


def mapb(defs: list[str], recs: list[int]) -> bytes:
    def_off = 0x30
    rec_off = def_off + len(defs) * bigmap.DEF
    out = bytearray(rec_off + len(recs) * bigmap.REC)
    out[:4] = b'MAPB'
    struct.pack_into('<i', out, 4, 2)
    struct.pack_into('<4i', out, 0x18, def_off, len(defs), rec_off, len(recs))
    for k, name in enumerate(defs):
        o = def_off + k * bigmap.DEF
        struct.pack_into('<i', out, o, 1)
        struct.pack_into('<i', out, o + 0xC, len(out) - (o + 0xC))
        out += _wstr(name)
    for i, k in enumerate(recs):
        o = rec_off + i * bigmap.REC
        struct.pack_into('<i', out, o, def_off + k * bigmap.DEF - o)
    return bytes(out)


def mapo(parts: list[list[dict[int, str]]]) -> bytes:
    """One entry a record; each record's parts {field: name}."""
    n = len(parts)
    ent_off = 0x60
    out = bytearray(ent_off + n * bigmap.ENT)
    out[:4] = b'MAPO'
    struct.pack_into('<2i', out, 0x08, ent_off, n)
    for i, ps in enumerate(parts):
        if not ps:
            continue
        e = ent_off + i * bigmap.ENT
        refs = len(out)
        out += bytes(4 * len(ps))
        struct.pack_into('<ii', out, e + 4, refs - e, len(ps))
        for k, fields in enumerate(ps):
            part = len(out)
            out += bytes(0x3C)
            struct.pack_into('<i', out, refs + 4 * k, part - (refs + 4 * k))
            for f, name in fields.items():
                struct.pack_into('<i', out, part + f, len(out) - part)
                out += _wstr(name)
    struct.pack_into('<2i', out, 0x48, len(out), 0)
    struct.pack_into('<2i', out, 0x50, len(out), 0)
    return bytes(out)


def externals(names: list[str]) -> bytes:
    return sgo.write_depth_first(mr.EXTERNALS_VERSION, {'resource': names})


DEFS = ['ground.fmep', 'house.mdx', 'tree.trb', 'tower.mosb', 'fx.efs', 'unused.fmep']
PARTS = [[], [{mr.PART_MDB: 'house.mdb', mr.PART_HKT: 'house.hkt', mr.PART_HK_MDB: 'house_hk.mdb'}], [],
         [{mr.PART_MDB: 'tower_a.mdb', mr.PART_HKT: 'tower_a.hkt', mr.PART_HK_HKT: 'tower_a_hk.hkt'},
          {mr.PART_MDB: 'tower_b.mdb'}], []]


def marc(ext: list[str] | None = ('old.fmb',), members=('tree.trb',)) -> bigmap.Marc:
    files = [('map.rmpa', b'r')]
    if ext is not None:
        files.append(('externals.sgo', externals(list(ext))))
    files += [('map.mapb', mapb(DEFS, [0, 1, 2, 3, 4])), ('map.mapo', mapo(PARTS))]
    files += [(m, b'x') for m in members]
    return bigmap.Marc(1, files)


class Rules(unittest.TestCase):
    def test_needs_by_record(self) -> None:
        got = {(n.rule, n.name, n.where, n.required) for n in mr.needs(marc())}
        self.assertEqual(got, {('fmep.fmb', 'ground.fmb', 'externals', True), ('fmep.hkt', 'ground.hkt', 'mad', False),
                               ('part.mdb', 'house.mdb', 'rab', True), ('part.hkt', 'house.hkt', 'mad', True),
                               ('part.hk_mdb', 'house_hk.mdb', 'rab', False), ('trb.trb', 'tree.trb', 'mac', True),
                               ('part.mdb', 'tower_a.mdb', 'rab', True), ('part.hkt', 'tower_a.hkt', 'mad', True),
                               ('part.hk_hkt', 'tower_a_hk.hkt', 'mad', False), ('part.mdb', 'tower_b.mdb', 'rab', True)})
        self.assertFalse(any(n.def_name == 'unused.fmep' for n in mr.needs(marc())), 'a def no record uses asks nothing')

    def test_unresolved(self) -> None:
        m = marc()
        self.assertEqual([n.name for n in mr.unresolved_resources(m)], ['ground.fmb'])
        self.assertEqual(mr.unresolved_resources(marc(ext=['GROUND.FMB'])), [], 'externals: any case')
        self.assertEqual(mr.unresolved_resources(marc(members=('tree.trb', 'ground.fmb'))), [], 'a member is found too')
        self.assertEqual([n.name for n in mr.unresolved_resources(marc(ext=['ground.fmb'], members=()))], ['tree.trb'])
        rab = {'house.mdb', 'tower_a.mdb'}
        mad = {'house.hkt': [1], 'tower_a.hkt': [1]}
        self.assertEqual([n.name for n in mr.unresolved_resources(marc(ext=['ground.fmb']), rab=rab, mad=mad)], ['tower_b.mdb'])
        self.assertEqual([n.name for n in mr.unresolved_resources(marc(ext=['ground.fmb']), rab=rab | {'tower_b.mdb'},
                                                                  mad={'HOUSE.hkt': [1], 'tower_a.hkt': [1]})],
                         ['house.hkt'], 'collision keys: case counts')

    def test_build_completes_externals(self) -> None:
        out = bigmap.Marc.parse(marc().build())
        self.assertEqual(sgo.load(data=out.get('externals.sgo'))['resource'], ['old.fmb', 'ground.fmb'])
        self.assertEqual(mr.unresolved_resources(out), [])
        made = bigmap.Marc.parse(marc(ext=None).build())
        self.assertEqual([n for n, _ in made.files][:3], ['map.rmpa', 'externals.sgo', 'map.mapb'])
        self.assertEqual(sgo.load(data=made.get('externals.sgo'))['resource'], ['ground.fmb'])
        whole = marc(ext=['old.fmb', 'ground.fmb'])
        self.assertIs(mr.completed(whole), whole)
        self.assertEqual(whole.build(), whole.build(complete=False), 'nothing missing: the bytes as they were')
        self.assertEqual(mr.with_required(marc().build(complete=False)), marc().build())
        self.assertEqual(bigmap.Marc(1, [('collision.hkt', b'h')]).build(), bigmap.Marc(1, [('collision.hkt', b'h')]).build(False))


@unittest.skipUnless(GAME, 'needs the game (Chunk02.cpk)')
class Stock(unittest.TestCase):
    def test_every_stock_map_resolves_and_builds_back(self) -> None:
        import cpk
        import make_bigmap
        index = cpk.Cpk(os.path.join(GAME, 'Chunk02.cpk')).index
        names = sorted(n[:-4] for d, n in index if d.upper() == 'MAP' and n.upper().endswith('.MAC'))
        self.assertGreaterEqual(len(names), 40)
        for name in names:
            mac = make_bigmap.stock_file(GAME, name + '.MAC')
            got = mr.unresolved_resources(mac, rab=make_bigmap.stock_file(GAME, name + '.RAB'),
                                          mad=make_bigmap.stock_file(GAME, name + '.MAD'))
            self.assertEqual(got, [], name)
            self.assertEqual(bigmap.Marc.parse(mac).build(), mac, name)


if __name__ == '__main__':
    unittest.main()
