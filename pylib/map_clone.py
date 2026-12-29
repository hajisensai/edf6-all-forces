"""A city ground block placed several times made one model per placement, so that each placement can be dug alone.

A model placed twice is one sgm::res::ModelResource and one set of collision shapes in the game (the map loader keys
both by the def's name: the RAB member `<model>.mdb`, the MAD bodies `<model>.<node>`; docs/notes/map-format.md), so a pit in
one placement would be in all of them (map_underlay.MapLookup.diggable). Here every placement but the first of such a
block gets a model of its own, the same block under another name `<model>_edf6dig<k>` (k = 1, 2, ...):

  * MAPB: a def per clone, a copy of the placement's def but for its name; the record's +00 points at it. The def table
    is written anew at the end (the copies of the old defs, then the clones; their self-relative fields re-based), and
    after it the UTF-16 string table anew (the old strings, then the clones' names) so it stays the last block and
    header +08 / +0C keep describing it (the old table and defs stay where they were, unreferenced). Right before the
    new def table, an undo block (UNDO_MAGIC: the old length, string table and def table, and each cloned record's old
    def) that nothing of the game reads: `unclone` gives back the very bytes cloned. Records stay
    where they are; the MAPO is not touched (its per-record parts name `<model>.mdb` strings that the model load does not
    use: Preload_Model 0x1555A0 takes the def's +0C name).
  * RAB: a member `<model>_edf6dig<k>.mdb` per clone, the block's member byte for byte, right after it (the engine
    reads the members in table order and binds a model's textures by the TEXTURE members read before it:
    mdb.insert_member; right after the block's own member, a clone sees the very textures the block does).
  * MAD: each body `<model>.<node>` of the block copied as `<model>_edf6dig<k>.<node>` (the same shape: the underlay's
    retile gives each ground body a compound of its own; the rest is never changed at run time).

Which blocks: the ones the underlay gives a field (map_underlay.ground_blocks: the type-3 terrain blocks with a
ground collision mesh of AREA_MIN extent; far-only records do not count), placed more than once. Far-view planes have
no collision and are not cloned. A block whose member is missing from the RAB is a broken install: one note, not
cloned. A map cloned already has no block placed twice left (cloning again changes nothing).

Undoing it (`unclone`, make_map_underlay.remove for a map another installer of ours wrote): the MAPB from its undo
block, the RAB without the clone members, the MAD without the clone bodies; the MAC and RAB come back byte for byte.

The cost: every clone is the block's model again (RAB bytes, the model's GPU memory at run time) and its bodies
(`Report.added_bytes`).
"""
from __future__ import annotations

import re
import struct
from dataclasses import dataclass, field
from typing import Iterable

import bigmap
import hkfile
import map_underlay
import mdb

SUFFIX = '_edf6dig'
CLONE_STEM = re.compile(re.escape(SUFFIX) + r'\d+$')   # a clone's name (lower-case stem)
UNDO_MAGIC = b'EDF6CLN1'                         # mapb undo block: (record, old def) pairs, magic, 6 ints, then the defs
UNDO_FIXED = len(UNDO_MAGIC) + 24
DEF_PARAM = 0x04                               # def: the embedded SGO param block (offset relative to +04, size at +08)
DEF_STRINGS = (0x0C, 0x14, 0x24, 0x2C, 0x34)   # def: UTF-16 names in the string table (offsets relative to themselves;
                                               # +0C the model, +14 its `_gr`, +24 / +2C its LODs; 0 = none)


@dataclass
class Report:
    clones: dict[str, int] = field(default_factory=dict)   # block (lower case) -> clones made
    added_bytes: dict[str, int] = field(default_factory=dict)   # block -> RAB bytes (stored) its clones added
    notes: list[str] = field(default_factory=list)
    archive: object = None       # `clone(rab_out=False)`: the cloned RAB unwritten (`rab_bytes`)

    def rab_bytes(self) -> bytes:
        return mdb.rab_write(self.archive)


def clone_name(stem: str, k: int) -> str:
    return f'{stem}{SUFFIX}{k}'


def _stem(name: str) -> tuple[str, str]:
    stem, dot, ext = name.rpartition('.')
    return (stem, dot + ext) if dot else (name, '')


def candidates(mac: bytes, mad: bytes, keep: Iterable[str] = (), grounds: list[str] | None = None) -> dict[str, list[int]]:
    """block (lower case) -> its records, of the blocks to clone (see the module doc) but those of `keep` (blocks that
    are not ground: pylib/block_visibility.py), in record order. `grounds`: `map_underlay.ground_blocks` of this MAC
    and MAD, when the caller has it."""
    lookup = map_underlay.MapLookup.from_mac(mac)
    many = [b for b in lookup.blocks if lookup.block_places[b] > 1]
    if not many:
        return {}
    if grounds is None:
        grounds = map_underlay.ground_blocks(mad, lookup)
    wanted = set(many) & set(grounds) - set(keep)
    mb = bigmap.MapB(bigmap.Marc.parse(mac).get('map.mapb'))
    out: dict[str, list[int]] = {}
    for i in range(mb.rec_n):
        stem = _stem(mb.def_name(mb.def_index(i)))[0].lower()
        if stem in wanted:
            out.setdefault(stem, []).append(i)
    return out


def clone_mapb(raw: bytes, clones: dict[int, str]) -> bytes:
    """The mapb with record i (of `clones`: record -> new def name) placed by a def of its own: a copy of its def named
    so (see the module doc)."""
    b = bytearray(raw)
    so, sn = struct.unpack_from('<ii', b, 0x08)
    do, dn = struct.unpack_from('<ii', b, 0x18)
    ro, rn = struct.unpack_from('<ii', b, 0x20)
    s_end = so + 2 * sn
    taken = {bigmap.MapB(raw).def_name(k).lower() for k in range(dn)}
    for name in clones.values():
        if name.lower() in taken:
            raise ValueError(f'def {name} is in the mapb already')
        taken.add(name.lower())

    # the undo block, the def table anew, then the string table anew (the old strings, then the new names) after it
    order = sorted(clones)
    old_def = [(struct.unpack_from('<i', b, ro + i * bigmap.REC)[0] + ro + i * bigmap.REC - do) // bigmap.DEF
              for i in order]
    undo = b''.join(struct.pack('<ii', i, k) for i, k in zip(order, old_def))
    undo += UNDO_MAGIC + struct.pack('<6i', len(b), so, sn, do, dn, len(order))
    new_do = bigmap._align(len(b) + len(undo))
    new_so = new_do + (dn + len(order)) * bigmap.DEF
    pool = bytearray(b[so:s_end])
    name_at: dict[int, int] = {}
    for i in order:
        name_at[i] = new_so + len(pool)
        pool += clones[i].encode('utf-16le') + b'\0\0'

    def moved(k: int, at: int) -> bytearray:
        """Def k re-based to `at`."""
        o = do + k * bigmap.DEF
        d = bytearray(b[o:o + bigmap.DEF])
        v = struct.unpack_from('<i', d, DEF_PARAM)[0]
        bigmap._put(d, DEF_PARAM, o + DEF_PARAM + v - (at + DEF_PARAM))
        for f in DEF_STRINGS:
            v = struct.unpack_from('<i', d, f)[0]
            if not v:
                continue
            t = o + f + v
            if not so <= t < s_end:
                raise ValueError(f'def {k} +{f:#x} points outside the string table')
            bigmap._put(d, f, new_so + (t - so) - (at + f))
        return d
    defs = bytearray()
    for k in range(dn):
        defs += moved(k, new_do + k * bigmap.DEF)
    new_def: dict[int, int] = {}
    for j, i in enumerate(order):
        at = new_do + (dn + j) * bigmap.DEF
        src = struct.unpack_from('<i', b, ro + i * bigmap.REC)[0] + ro + i * bigmap.REC
        d = moved((src - do) // bigmap.DEF, at)
        bigmap._put(d, 0x0C, name_at[i] - (at + 0x0C))
        defs += d
        new_def[i] = at
    b += bytes(new_do - len(undo) - len(b))
    b += undo + defs + pool
    for i in range(rn):
        o = ro + i * bigmap.REC
        k = (struct.unpack_from('<i', b, o)[0] + o - do) // bigmap.DEF
        bigmap._put(b, o, (new_def[i] if i in new_def else new_do + k * bigmap.DEF) - o)
    struct.pack_into('<ii', b, 0x08, new_so, len(pool) // 2)
    struct.pack_into('<ii', b, 0x18, new_do, dn + len(order))
    return bytes(b)


def unclone_mapb(raw: bytes) -> bytes:
    """The mapb `clone_mapb` made `raw` of, from its undo block (ValueError: `raw` has none)."""
    do = struct.unpack_from('<i', raw, 0x18)[0]
    at = do - UNDO_FIXED
    if at < 0 or raw[at:at + len(UNDO_MAGIC)] != UNDO_MAGIC:
        raise ValueError('no clone undo block before the def table')
    length, so, sn, do0, dn0, n = struct.unpack_from('<6i', raw, at + len(UNDO_MAGIC))
    old = dict(struct.unpack_from('<ii', raw, at - 8 * (n - j)) for j in range(n))
    b = bytearray(raw[:length])
    ro, rn = struct.unpack_from('<ii', b, 0x20)
    for i in range(rn):
        o = ro + i * bigmap.REC
        j = (struct.unpack_from('<i', raw, o)[0] + o - do) // bigmap.DEF
        if (j >= dn0) != (i in old):
            raise ValueError(f'record {i}: def {j} and the undo block disagree')
        bigmap._put(b, o, do0 + old.get(i, j) * bigmap.DEF - o)
    struct.pack_into('<ii', b, 0x08, so, sn)
    struct.pack_into('<ii', b, 0x18, do0, dn0)
    return bytes(b)


def cloned(mac: bytes) -> bool:
    """The MAC's mapb was cloned (`clone_mapb`'s undo block is there)."""
    raw = bigmap.Marc.parse(mac).get('map.mapb')
    at = struct.unpack_from('<i', raw, 0x18)[0] - UNDO_FIXED
    return at >= 0 and raw[at:at + len(UNDO_MAGIC)] == UNDO_MAGIC


def unclone(mac: bytes, rab: bytes, mad: bytes) -> tuple[bytes, bytes, bytes]:
    """The MAC, RAB and MAD `clone` made these of: the MAPB from its undo blocks (a clone of a clone too), the RAB
    without the clones' members, the MAD without the clones' bodies. The same bytes for a map not cloned."""
    marc = bigmap.Marc.parse(mac)
    raw = marc.get('map.mapb')
    if not cloned(mac):
        return mac, rab, mad
    while True:
        raw = unclone_mapb(raw)
        do = struct.unpack_from('<i', raw, 0x18)[0]
        if do < UNDO_FIXED or raw[do - UNDO_FIXED:do - UNDO_FIXED + len(UNDO_MAGIC)] != UNDO_MAGIC:
            break
    marc.put('map.mapb', raw)
    archive = mdb.rab_read(rab)
    archive.files = [f for f in archive.files if not CLONE_STEM.search(_stem(f.name)[0].lower())]
    return marc.build(), mdb.rab_write(archive), unclone_mad(mad)


def unclone_mad(mad: bytes) -> bytes:
    """The MAD without the clones' bodies (`<block>_edf6dig<k>.<node>`); the same bytes when it has none."""
    marc = bigmap.Marc.parse(mad)
    tf = hkfile.read(marc.get('collision.hkt'))
    system, cinfos = map_underlay._cinfos(tf)
    keep = [j for j in range(cinfos.count) if not CLONE_STEM.search(cinfos[j]['name'].string().partition('.')[0].lower())]
    if len(keep) == cinfos.count:
        return mad
    new = tf.new(cinfos.type, len(keep))
    for k, j in enumerate(keep):
        cinfos.copy_element(j, new, k)
    system.value['bodyCinfos'].set_target(new)
    marc.put('collision.hkt', tf.write())
    return marc.build()


def clone_mad(mad: bytes, models: dict[str, int]) -> bytes:
    """The MAD with each body `<block>.<node>` of a block (`models`: block, lower case -> its clones) copied as
    `<block>_edf6dig<k>.<node>` for k = 1..clones (the same shape)."""
    marc = bigmap.Marc.parse(mad)
    tf = hkfile.read(marc.get('collision.hkt'))
    system, cinfos = map_underlay._cinfos(tf)
    added: list[tuple[int, str]] = []
    for j in range(cinfos.count):
        name = cinfos[j]['name'].string()
        prefix, dot, node = name.partition('.')
        for k in range(1, models.get(prefix.lower(), 0) + 1):
            added.append((j, f'{clone_name(prefix, k)}{dot}{node}'))
    if not added:
        return mad
    new = tf.new(cinfos.type, cinfos.count + len(added))
    for j in range(cinfos.count):
        cinfos.copy_element(j, new, j)
    for k, (j, name) in enumerate(added, cinfos.count):
        cinfos.copy_element(j, new, k)
        new[k]['name'].set_target(tf.string(name))
    system.value['bodyCinfos'].set_target(new)
    marc.put('collision.hkt', tf.write())
    return marc.build()


def clone(mac: bytes, rab: bytes, mad: bytes, keep: Iterable[str] = (), grounds: list[str] | None = None,
          rab_out: bool = True) -> tuple[bytes, bytes | None, bytes, Report]:
    """(MAC, RAB, MAD, report) with every block to clone (`candidates`, `keep` left out) made one model per placement;
    the same bytes when there is none. `rab_out` False: the RAB is not written (None when it changed; the report's
    `rab_bytes()` writes it): a caller that may not keep this clone does not pay for it."""
    rep = Report()
    todo = candidates(mac, mad, keep, grounds)
    if not todo:
        return mac, rab, mad, rep
    archive = mdb.rab_read(rab)
    members = {f.name.lower(): f for f in archive.files}
    marc = bigmap.Marc.parse(mac)
    mb = bigmap.MapB(marc.get('map.mapb'))
    clones: dict[int, str] = {}
    bodies: dict[str, int] = {}
    extra: dict[int, list[mdb.RabFile]] = {}     # id of a block's member -> its clones' members
    for stem, recs in todo.items():
        f = members.get(stem + '.mdb')
        if f is None:
            rep.notes.append(f'{stem}.mdb is missing from the RAB: its {len(recs)} placements stay one model (not dug)')
            continue
        member_stem = _stem(f.name)[0]
        for k, i in enumerate(recs[1:], 1):
            def_stem, ext = _stem(mb.def_name(mb.def_index(i)))
            clones[i] = clone_name(def_stem, k) + ext
            extra.setdefault(id(f), []).append(mdb.RabFile(clone_name(member_stem, k) + '.mdb', f.folder, f.flag,
                                                           f.stored, f.unk))
        bodies[stem] = rep.clones[stem] = len(recs) - 1
        rep.added_bytes[stem] = (len(recs) - 1) * len(f.stored)
    if not clones:
        return mac, rab, mad, rep
    marc.put('map.mapb', clone_mapb(marc.get('map.mapb'), clones))
    archive.files = [g for f in archive.files for g in (f, *extra.get(id(f), ()))]
    rep.archive = archive
    return marc.build(), mdb.rab_write(archive) if rab_out else None, clone_mad(mad, bodies), rep


def problems(mac: bytes, rab: bytes, mad: bytes) -> list[str]:
    """What a cloned map's three files disagree on: every clone def has its RAB member and as many MAD bodies as its
    block (empty = consistent)."""
    mb = bigmap.MapB(bigmap.Marc.parse(mac).get('map.mapb'))
    stems = [_stem(mb.def_name(k))[0].lower() for k in range(mb.def_n)]
    if not any(SUFFIX in s for s in stems):
        return []
    members = {f.name.lower() for f in mdb.rab_read(rab).files}
    count: dict[str, int] = {}
    for name, *_ in map_underlay.Shapes(bigmap.Marc.parse(mad).get('collision.hkt')).bodies:
        if map_underlay.TAG in name:
            continue
        prefix = name.split('.', 1)[0].lower()
        count[prefix] = count.get(prefix, 0) + 1
    out = []
    for stem in stems:
        if SUFFIX not in stem:
            continue
        block = stem[:stem.rindex(SUFFIX)]
        if stem + '.mdb' not in members:
            out.append(f'{stem}: no {stem}.mdb in the RAB')
        if count.get(stem, 0) != count.get(block, 0):
            out.append(f'{stem}: {count.get(stem, 0)} bodies in the MAD, its block {block} {count.get(block, 0)}')
    return out
