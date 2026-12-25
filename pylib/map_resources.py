"""What a map's records make the game load, derived from the records themselves (docs/re/streamworld-re.md §11.6).

The user, 2026-12-14: "地图的资源清单弄成自动加载呢，或者全自动写入，不然到时候跨世界不是得崩溃". So no generator keeps a
hand-written list of the files its records need: this module reads them off the MAC (map.mapb defs, map.mapo parts) by
the rules the loader follows, checks them against the MAC / RAB / MAD, and writes what the loader can only find through
externals.sgo into it. bigmap.Marc.build() runs `completed` on every MAC it writes, so every generator gets it.

The rules (EDF.dll; H = read off the code, S = held by all 45 stock maps of Chunk02.cpk, the code not followed to the end):
  .fmep def      <stem>.fmb, in externals.sgo's `resource` or a MAC member: REQUIRED (H: 0x1169B0 looks it up in the
                 loaded resources, 0x18F720, then among the MAC's members, 0x1198D0, and reads the result unchecked at
                 0x1170B7: a crash). The only kind externals.sgo can supply, so the only one written.
                 <stem>.hkt collision group in the MAD: optional (H: Preload_Fmex 0x1527D0 skips a null at 0x152E9E).
  .trb def       <stem>.trb, a MAC member: required (S: 212 / 212 stock defs).
  .mdx / .mosb   each map.mapo part of the record: +0x20 its model .mdb in the RAB (S: every one of 627k), +0x04 its
  record         collision key .hkt a group in the MAD (S: every one of 576k); +0x14 the _hk .mdb, +0x18 the _hk .hkt:
                 optional (S: 34k / 92k absent in stock maps). The def's own <stem>.mdb is not needed (S: 480 stock defs
                 have none in their RAB).
  .efs def       nothing of the map's.
Only the defs some record uses count (0x1169B0 runs per record).

  needs(mac)                         every Need, in record order (required and optional)
  unresolved_resources(mac, rab, mad)  the required Needs nothing supplies (the RAB / MAD ones only when given)
  completed(marc) / with_required(mac) the MAC with externals.sgo holding every FMB it must (appended; the rest as it was)
  collision_key / collision_groups   the MAD's bodies by the key the loader files them under
"""
from __future__ import annotations

import struct
from dataclasses import dataclass

import bigmap
import sgo

EXTERNALS = 'externals.sgo'
EXTERNALS_VERSION = 258     # externals.sgo's SGO version in every stock map (sk_map.SGO_VERSION)

# map.mapo part (0x3C) fields: base-relative offsets to UTF-16 names in the string pool
PART_HKT, PART_HK_MDB, PART_HK_HKT, PART_MDB = 0x04, 0x14, 0x18, 0x20


@dataclass(frozen=True)
class Need:
    name: str        # the file as the record names it
    where: str       # 'externals' (externals.sgo or a MAC member), 'mac' (a MAC member), 'rab', 'mad' (a collision group)
    required: bool
    rule: str        # 'fmep.fmb', 'fmep.hkt', 'trb.trb', 'part.mdb', 'part.hkt', 'part.hk_mdb', 'part.hk_hkt'
    def_name: str    # the def that asks for it


def collision_key(body_name: str) -> str:
    """The key the map's collision load files a MAD body under (0x190770 -> 0x18C5E0, per cinfo of every system): the
    name up to its first '.' (the whole name when it has none) and '.hkt'; case counts (a CRC of the UTF-16 text)."""
    return body_name.partition('.')[0] + '.hkt'


def collision_groups(mad: bytes) -> dict:
    """The MAD's bodies (hkfile.Body) by `collision_key`, in file order."""
    import hkfile
    out: dict = {}
    for b in hkfile.Physics(hkfile.read(bigmap.Marc.parse(mad).get('collision.hkt'))).bodies():
        out.setdefault(collision_key(b.name), []).append(b)
    return out


def _pool_name(raw: bytes, at: int) -> str:
    end = raw.find(b'\0\0', at)
    while end >= 0 and (end - at) % 2:
        end = raw.find(b'\0\0', end + 1)
    if end < 0:
        raise ValueError(f'map.mapo: a name at {at:#x} runs off the end')
    return raw[at:end].decode('utf-16-le')


def _parts(mo: bigmap.MapO, i: int) -> list[int]:
    """Record i's map.mapo parts (absolute offsets of their 0x3C structs)."""
    raw = mo.raw
    e = mo.ent_off + i * bigmap.ENT
    rel, n = struct.unpack_from('<ii', raw, e + 4)
    if not rel or n <= 0:
        return []
    out = []
    for k in range(n):
        ref = e + rel + 4 * k
        out.append(ref + struct.unpack_from('<i', raw, ref)[0])
    return out


def _part_name(mo: bigmap.MapO, part: int, field: int) -> str:
    v = struct.unpack_from('<i', mo.raw, part + field)[0]
    return _pool_name(mo.raw, part + v) if v else ''


def _members(marc: bigmap.Marc) -> list[str]:
    return [n for n, _ in marc.files]


def needs(mac: bytes | bigmap.Marc, parts: bool = True) -> list[Need]:
    """Every Need of the MAC's records, in record order; `parts=False` leaves the map.mapo parts' (RAB / MAD) out (what
    `completed` reads on every MAC written: the defs only)."""
    marc = mac if isinstance(mac, bigmap.Marc) else bigmap.Marc.parse(mac)
    mb = bigmap.MapB(marc.get('map.mapb'))
    mo = bigmap.MapO(marc.get('map.mapo')) if parts and 'map.mapo' in _members(marc) else None
    out: list[Need] = []
    seen: set = set()

    def add(n: Need) -> None:
        key = (n.name.lower(), n.where, n.rule)
        if key not in seen:
            seen.add(key)
            out.append(n)

    for i in range(mb.rec_n):
        k = mb.def_index(i)
        d = mb.def_name(k)
        stem, dot, ext = d.rpartition('.')
        ext = ext.lower() if dot else ''
        if ext == 'fmep':
            add(Need(stem + '.fmb', 'externals', True, 'fmep.fmb', d))
            add(Need(stem + '.hkt', 'mad', False, 'fmep.hkt', d))
        elif ext == 'trb':
            add(Need(stem + '.trb', 'mac', True, 'trb.trb', d))
        elif parts and ext in ('mdx', 'mosb') and mo is not None and i < mo.ent_n:
            for part in _parts(mo, i):
                for field, where, required, rule in ((PART_MDB, 'rab', True, 'part.mdb'), (PART_HKT, 'mad', True, 'part.hkt'),
                                                     (PART_HK_MDB, 'rab', False, 'part.hk_mdb'),
                                                     (PART_HK_HKT, 'mad', False, 'part.hk_hkt')):
                    name = _part_name(mo, part, field)
                    if name:
                        add(Need(name, where, required, rule, d))
    return out


def _externals(marc: bigmap.Marc) -> list[str]:
    return list(sgo.load(data=marc.get(EXTERNALS))['resource']) if EXTERNALS in _members(marc) else []


def unresolved_resources(mac: bytes | bigmap.Marc, rab: bytes | set | None = None, mad: bytes | dict | None = None) -> list[Need]:
    """The required Needs of the MAC nothing supplies: the MAC / externals ones always, the RAB ones when `rab` (its
    bytes or its file names) is given, the MAD ones when `mad` (its bytes or collision_groups) is. Empty: loads."""
    marc = mac if isinstance(mac, bigmap.Marc) else bigmap.Marc.parse(mac)
    members = {n.lower() for n in _members(marc)}
    ext = {r.lower() for r in _externals(marc)} | members
    rab_names = None
    if rab is not None:
        if isinstance(rab, (bytes, bytearray)):
            import mdb
            rab = {f.name for f in mdb.rab_read(bytes(rab)).files}
        rab_names = {n.lower() for n in rab}
    groups = collision_groups(mad) if isinstance(mad, (bytes, bytearray)) else mad
    out = []
    for n in needs(marc, parts=rab is not None or mad is not None):
        if not n.required:
            continue
        if n.where == 'externals':
            ok = n.name.lower() in ext
        elif n.where == 'mac':
            ok = n.name.lower() in members
        elif n.where == 'rab':
            ok = rab_names is None or n.name.lower() in rab_names
        else:
            ok = groups is None or n.name in groups
        if not ok:
            out.append(n)
    return out


def completed(marc: bigmap.Marc) -> bigmap.Marc:
    """`marc` with every FMB its .fmep records need and neither externals.sgo nor a member supplies appended to
    externals.sgo's `resource` (made, before map.mapb, when the MAC has none); its other entries and their order as they
    were. `marc` itself (not a copy) when nothing is missing."""
    have = _externals(marc)
    known = {r.lower() for r in have} | {n.lower() for n in _members(marc)}
    add = []
    for n in needs(marc, parts=False):
        if n.where == 'externals' and n.name.lower() not in known:
            known.add(n.name.lower())
            add.append(n.name)
    if not add:
        return marc
    out = bigmap.Marc(marc.version, list(marc.files))
    if EXTERNALS in _members(out):
        ext = sgo.load(data=out.get(EXTERNALS))
        out.put(EXTERNALS, sgo.write_depth_first(EXTERNALS_VERSION, {**ext, 'resource': have + add}))
    else:
        at = _members(out).index('map.mapb')
        out.files.insert(at, (EXTERNALS, sgo.write_depth_first(EXTERNALS_VERSION, {'resource': add})))
    return out


def with_required(mac: bytes) -> bytes:
    """The MAC bytes, completed (bigmap.Marc.build does this on every MAC it writes)."""
    return bigmap.Marc.parse(mac).build()
