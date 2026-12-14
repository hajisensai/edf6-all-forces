"""Cuts extra map packs (src/map_packs.h; docs/streamworld-objects-re.md §5.6, §5.7) out of stock maps: a MAC + RAB + MAD
in the stock format holding the resources asked for, and the pack's index (<name>.IDX, pylib/map_pack_index.py) naming
every resource the pack answers, so the plugin opens packs by the names its records ask for.

  RAB  each model's MDBs (main, _lod, _hk, ...) of the donor map's RAB and every texture they bind (TEXTURE lod members
       and the HD-TEXTURE ones, bytes as stored), in the donor's folder order.
  MAD  the donor's collision.hkt cut to the models' bodies (`<model>.<node>` and the `<model>_hk.<node>` pieces).
  MAC  a MARC holding map.mapo (the 24-int header with every table empty but the one at +0x58 / +0x5C, which holds the
       donor's entries named after the models: 0xC bytes {+0 name, +4 child count, +8 child array}, children 0x14 bytes
       {+0 name, +4 count of 8-byte records, +8 record blob, +0xC / +0x10 two floats}, re-based) and the donor MAC members
       asked for (a terrain block's `<stem>.fmb`: 0x1169B0 finds it among an open pack's MAC members).
  IDX  map_pack_index.entries of the three.

  cut(game, donor, models, name, members=()) -> {'<name>.MAC' / .RAB / .MAD / .IDX: bytes}
  cut_needs(game, donor, needs, name) -> the same, for map_resources.Need items (unresolved_resources of a map: what its
       records ask for and nothing it carries supplies): part .mdb / _hk .mdb -> the model, .fmb / .trb -> MAC members.
  install(game, files) -> paths written under <game>/Mods/MAP     remove(paths)
  python tools/map_pack.py build --donor MAP --model STEM [--model STEM ...] [--member NAME ...] --name PACK --out DIR
  python tools/map_pack.py install / remove ...   (live tests only: game files never go into the repository)
"""
from __future__ import annotations

import argparse
import os
import struct
import sys

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import bigmap  # noqa: E402
import edf41_maps  # noqa: E402
import gamedir  # noqa: E402
import hkfile  # noqa: E402
import map_underlay  # noqa: E402
import map_pack_index  # noqa: E402
import mdb  # noqa: E402

HDR_INTS = 24
HDR_BYTES = HDR_INTS * 4
TABLE = 22                      # header int index of the hkt table (+0x58 offset, +0x5C count)
POOL = 18                       # header ints 18 / 19: the string pool (offset, UTF-16 units)
ITEM, CHILD, REC = 0xC, 0x14, 8


def _lod_key(name: str) -> str:
    i = name.lower().find('.lod.')
    return (name[:i] + name[i + 4:]).lower() if i >= 0 else name.lower()


def _model_of(stem: str, member: str) -> bool:
    """`member` (a RAB MODEL file name) is one of stem's MDBs: `<stem>.mdb` or `<stem>_<suffix>.mdb` (_lod, _hk, ...)."""
    m = member.lower()
    return m.endswith('.mdb') and (m == stem + '.mdb' or m.startswith(stem + '_'))


def build_rab(raw: bytes, models: list[str]) -> bytes:
    rab = mdb.rab_read(raw)
    folder = {n: i for i, n in enumerate(rab.folders)}
    mine = [f for f in rab.files if f.folder == folder['MODEL'] and any(_model_of(m, f.name) for m in models)]
    for model in models:
        if not any(f.name.lower() == model + '.mdb' for f in mine):
            raise ValueError(f'{model}.mdb is not in the donor RAB')
    models = mine
    wanted: set[str] = set()
    for f in models:
        wanted |= {t.filename.lower() for t in mdb.mdb_read(f.stored).textures}
    tex = {folder['TEXTURE'], folder['HD-TEXTURE']}
    keep = [f for f in rab.files if f in models or (f.folder in tex and _lod_key(f.name) in wanted)]
    got = {_lod_key(f.name) for f in keep if f.folder == folder['TEXTURE']}
    if wanted - got:
        raise ValueError(f'textures missing from the donor RAB: {sorted(wanted - got)}')
    out = mdb.Rab(rab.version, rab.folders, keep)
    if not mdb.folder_order_ok(out):
        raise ValueError('RAB folder order broken')
    return mdb.rab_write(out)


def body_stem(name: str) -> str:
    return name.partition('.')[0].lower()


def build_mad(raw: bytes, models: list[str], bodiless: frozenset[str] = frozenset()) -> bytes:
    """The donor's collision.hkt cut to the models' bodies. A model without a body is refused (a stem typed wrong) unless
    it is in `bodiless` (a decoration part that names no collision: a lamp, a number plate)."""
    marc = bigmap.Marc.parse(raw)
    tf = hkfile.read(marc.get('collision.hkt'))
    system, cinfos = map_underlay._cinfos(tf)
    stems = {s for m in models for s in (m, m + '_hk')}
    keep = [j for j in range(cinfos.count) if body_stem(cinfos[j]['name'].string()) in stems]
    have = {body_stem(cinfos[j]['name'].string()) for j in keep}
    bare = {m for m in models if m not in have and m + '_hk' not in have} - bodiless   # a broken-off piece has _hk only
    if bare:
        raise ValueError(f'no collision bodies in the donor MAD for {sorted(bare)}')
    new = tf.new(cinfos.type, len(keep))
    for k, j in enumerate(keep):
        cinfos.copy_element(j, new, k)
    system.value['bodyCinfos'].set_target(new)
    return bigmap.Marc(marc.version, [('collision.hkt', tf.write())]).build()


def _wstr(b: bytes, p: int) -> str:
    return mdb._wstr(b, p)


def donor_table(mapo: bytes, model: str | list[str]) -> list[tuple[str, list[tuple[str, int, bytes, bytes]]]]:
    """The donor's +0x58 entries named after the model(s): (name, [(child name, record count, record blob, tail 8 bytes)])."""
    stems = [model] if isinstance(model, str) else model
    if mapo[:4] != b'MAPO':
        raise ValueError('not a mapo')
    off, n = struct.unpack_from('<ii', mapo, TABLE * 4)
    out = []
    for i in range(n):
        e = off + i * ITEM
        no, cn, so = struct.unpack_from('<3i', mapo, e)
        name = _wstr(mapo, e + no)
        if not any(name.lower() == m + '.hkt' or name.lower().startswith(m + '_') or name.lower().startswith(m + '.') for m in stems):
            continue
        kids = []
        for k in range(cn):
            c = e + so + k * CHILD
            cno, cnt, blob = struct.unpack_from('<3i', mapo, c)
            kids.append((_wstr(mapo, c + cno), cnt, mapo[c + 8 + blob:c + 8 + blob + cnt * REC], mapo[c + 0xC:c + CHILD]))
        out.append((name, kids))
    return out


def build_mapo(donor_mapo: bytes, models: list[str]) -> bytes:
    entries = donor_table(donor_mapo, models)
    if not entries:
        raise ValueError(f'{models}: no entry in the donor mapo table')
    hdr = list(struct.unpack_from(f'<{HDR_INTS}i', donor_mapo, 0))
    for i in range(2, HDR_INTS):
        hdr[i] = 0                                  # every table empty (the donor's own empty tables are 0, 0)
    n = len(entries)
    items_at = HDR_BYTES
    kids_at = items_at + n * ITEM
    nkids = sum(len(k) for _, k in entries)
    blobs_at = kids_at + nkids * CHILD
    pool_at = blobs_at + sum(c[1] * REC for _, k in entries for c in k)
    pool = bytearray()
    at: dict[str, int] = {}
    for s in sorted({s for name, k in entries for s in [name, *[c[0] for c in k]]}):
        at[s] = pool_at + len(pool)
        pool += s.encode('utf-16le') + b'\0\0'
    out = bytearray(pool_at) + pool
    kid = kids_at
    blob = blobs_at
    for i, (name, kids) in enumerate(entries):
        e = items_at + i * ITEM
        struct.pack_into('<3i', out, e, at[name] - e, len(kids), kid - e)
        for cname, cnt, data, tail in kids:
            struct.pack_into('<3i', out, kid, at[cname] - kid, cnt, blob - (kid + 8))
            out[kid + 0xC:kid + CHILD] = tail
            out[blob:blob + len(data)] = data
            kid += CHILD
            blob += len(data)
    hdr[TABLE], hdr[TABLE + 1] = items_at, n
    hdr[POOL], hdr[POOL + 1] = pool_at, len(pool) // 2
    struct.pack_into(f'<{HDR_INTS}i', out, 0, *hdr)
    return bytes(out)


def build_mac(raw: bytes, models: list[str], members: list[str] = ()) -> bytes:
    marc = bigmap.Marc.parse(raw)
    have = {n.lower(): n for n, _ in marc.files}
    missing = [m for m in members if m.lower() not in have]
    if missing:
        raise ValueError(f'not members of the donor MAC: {missing}')
    files = [('map.mapo', build_mapo(marc.get('map.mapo'), models) if models else _empty_mapo(marc.get('map.mapo')))]
    files += [(have[m.lower()], marc.get(have[m.lower()])) for m in dict.fromkeys(members) if m.lower() != 'map.mapo']
    return bigmap.Marc(marc.version, files).build()


def _empty_mapo(donor_mapo: bytes) -> bytes:
    """A map.mapo with every table empty (0x190770 needs the member; a pack of MAC members only has no models)."""
    hdr = list(struct.unpack_from(f'<{HDR_INTS}i', donor_mapo, 0))
    for i in range(2, HDR_INTS):
        hdr[i] = 0
    return struct.pack(f'<{HDR_INTS}i', *hdr)


def cut(game: str, donor: str, models: list[str], name: str, members: list[str] = (),
        bodiless: frozenset[str] = frozenset()) -> dict[str, bytes]:
    """The pack `name` of the donor map's `models` (stems) and MAC `members`, with its index. `bodiless`: models that
    have no collision body and need none (build_mad)."""
    if not models and not members:
        raise ValueError('an empty pack')
    models = list(dict.fromkeys(m.lower() for m in models))
    read = edf41_maps.Archives(game).read
    mac = build_mac(read(f'{donor}.MAC'), models, list(members))
    donor_rab = read(f'{donor}.RAB')
    rab = build_rab(donor_rab, models) if models else _empty_rab(donor_rab)
    donor_mad = read(f'{donor}.MAD')
    mad = build_mad(donor_mad, models, frozenset(m.lower() for m in bodiless)) if models else _empty_mad(donor_mad)
    return {f'{name}.MAC': mac, f'{name}.RAB': rab, f'{name}.MAD': mad,
            f'{name}.IDX': map_pack_index.write(map_pack_index.entries(mac, rab, mad))}


def _empty_rab(raw: bytes) -> bytes:
    rab = mdb.rab_read(raw)
    return mdb.rab_write(mdb.Rab(rab.version, rab.folders, []))


def _empty_mad(raw: bytes) -> bytes:
    marc = bigmap.Marc.parse(raw)
    tf = hkfile.read(marc.get('collision.hkt'))
    system, cinfos = map_underlay._cinfos(tf)
    system.value['bodyCinfos'].set_target(tf.new(cinfos.type, 0))
    return bigmap.Marc(marc.version, [('collision.hkt', tf.write())]).build()


def cut_needs(game: str, donor: str, needs: list, name: str) -> dict[str, bytes]:
    """The pack answering map_resources.Need items (the merge point with map_resources.unresolved_resources): a part's
    .mdb / _hk .mdb names its model (its collision and textures come with it), an .fmb / .trb is a MAC member. The
    collision keys a part names are checked against the cut MAD (a key the donor's bodies do not make: ValueError)."""
    models, members, keys = [], [], []
    for n in needs:
        low = n.name.lower()
        if n.rule in ('part.mdb', 'part.hk_mdb'):
            stem = low[:-len('.mdb')]
            models.append(stem[:-len('_hk')] if n.rule == 'part.hk_mdb' and stem.endswith('_hk') else stem)
        elif n.rule in ('part.hkt', 'part.hk_hkt', 'fmep.hkt'):
            keys.append(n.name)
        elif n.where in ('externals', 'mac'):
            members.append(n.name)
        else:
            raise ValueError(f'{n.name}: no pack rule for {n.rule}')
    files = cut(game, donor, models, name, members)
    have = {k for kind, k in map_pack_index.read(files[f'{name}.IDX']) if kind == 'hkt'}
    if set(keys) - have:
        raise ValueError(f'collision keys the cut does not make: {sorted(set(keys) - have)}')
    return files


def install(game: str, files: dict[str, bytes]) -> list[str]:
    folder = os.path.join(game, 'Mods', 'MAP')
    os.makedirs(folder, exist_ok=True)
    out = []
    for fn, data in files.items():
        p = os.path.join(folder, fn)
        with open(p, 'wb') as f:
            f.write(data)
        out.append(p)
    return out


def remove(paths: list[str]) -> None:
    for p in paths:
        if os.path.isfile(p):
            os.remove(p)


def pack_paths(game: str, name: str) -> list[str]:
    return [os.path.join(game, 'Mods', 'MAP', f'{name}.{e}') for e in ('MAC', 'RAB', 'MAD', 'IDX')]


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('cmd', choices=('build', 'install', 'remove'))
    ap.add_argument('--game')
    ap.add_argument('--out')
    ap.add_argument('--name', required=True)
    ap.add_argument('--donor')
    ap.add_argument('--model', action='append', default=[])
    ap.add_argument('--member', action='append', default=[])
    a = ap.parse_args(argv)
    game = a.game or gamedir.find_or_dev()
    if a.cmd == 'remove':
        remove(pack_paths(game, a.name))
        return 0
    if not a.donor:
        ap.error('build / install need --donor')
    files = cut(game, a.donor, a.model, a.name, a.member)
    if a.cmd == 'install':
        paths = install(game, files)
    else:
        if not a.out:
            ap.error('build needs --out')
        paths = install_to(a.out, files)
    for p in paths:
        print(f'{p}  {os.path.getsize(p)} bytes')
    return 0


def install_to(folder: str, files: dict[str, bytes]) -> list[str]:
    os.makedirs(folder, exist_ok=True)
    out = []
    for fn, data in files.items():
        p = os.path.join(folder, fn)
        with open(p, 'wb') as f:
            f.write(data)
        out.append(p)
    return out


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
