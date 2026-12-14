"""Builds the extra map pack the streamed-world-object probe opens beside the running map (src/ streamworld; EDF.dll
0x190770(MapResource, mac, rab, 1)): a MAC + RAB + MAD of one stock city model, in the stock format.

  RAB  the model's MDBs (main, _lod, _hk, ...) of the donor city's RAB and every texture they bind (TEXTURE lod members
       and the HD-TEXTURE ones, bytes as stored), in the donor's folder order.
  MAD  the donor's collision.hkt cut to the model's bodies (`<model>.<node>` and the `<model>_hk.<node>` pieces).
  MAC  a MARC holding only map.mapo: the 24-int header with every table empty but the one at +0x58 / +0x5C, which holds the
       donor's entries named after the model (`<model>_hk.hkt`: 0xC bytes {+0 name, +4 child count, +8 child array},
       children 0x14 bytes {+0 name, +4 count of 8-byte records, +8 record blob, +0xC / +0x10 two floats}), re-based.

  build(game, donor, model, name) -> {'<name>.MAC' / .RAB / .MAD: bytes}
  install(game, files) -> paths written under <game>/Mods/MAP     remove(paths)
  python tools/swobj_pack.py build --out DIR [--game DIR]
  python tools/swobj_pack.py install [--game DIR] / remove [--game DIR]   (live tests only)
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
import mdb  # noqa: E402

DONOR = 'NW_KOUSOUBLD601'
MODEL = 'ksm_ym_parkbridge01'
NAME = 'EDF6SWPK_PARKBRIDGE'
HDR_INTS = 24
HDR_BYTES = HDR_INTS * 4
TABLE = 22                      # header int index of the hkt table (+0x58 offset, +0x5C count)
POOL = 18                       # header ints 18 / 19: the string pool (offset, UTF-16 units)
ITEM, CHILD, REC = 0xC, 0x14, 8


def _lod_key(name: str) -> str:
    i = name.lower().find('.lod.')
    return (name[:i] + name[i + 4:]).lower() if i >= 0 else name.lower()


def build_rab(raw: bytes, model: str) -> bytes:
    rab = mdb.rab_read(raw)
    folder = {n: i for i, n in enumerate(rab.folders)}
    models = [f for f in rab.files if f.folder == folder['MODEL'] and f.name.lower().startswith(model)
              and f.name.lower().endswith('.mdb')]
    if not any(f.name.lower() == model + '.mdb' for f in models):
        raise ValueError(f'{model}.mdb is not in the donor RAB')
    wanted: set[str] = set()
    for f in models:
        wanted |= {t.filename.lower() for t in mdb.mdb_read(f.stored).textures}
    tex = {folder['TEXTURE'], folder['HD-TEXTURE']}
    keep = [f for f in rab.files if f in models or (f.folder in tex and _lod_key(f.name) in wanted)]
    got = {_lod_key(f.name) for f in keep if f.folder == folder['TEXTURE']}
    if wanted - got:
        raise ValueError(f'{model}: textures missing from the donor RAB: {sorted(wanted - got)}')
    out = mdb.Rab(rab.version, rab.folders, keep)
    if not mdb.folder_order_ok(out):
        raise ValueError('RAB folder order broken')
    return mdb.rab_write(out)


def body_stem(name: str) -> str:
    return name.partition('.')[0].lower()


def build_mad(raw: bytes, model: str) -> bytes:
    marc = bigmap.Marc.parse(raw)
    tf = hkfile.read(marc.get('collision.hkt'))
    system, cinfos = map_underlay._cinfos(tf)
    stems = {model, model + '_hk'}
    keep = [j for j in range(cinfos.count) if body_stem(cinfos[j]['name'].string()) in stems]
    if not keep:
        raise ValueError(f'{model}: no collision bodies in the donor MAD')
    new = tf.new(cinfos.type, len(keep))
    for k, j in enumerate(keep):
        cinfos.copy_element(j, new, k)
    system.value['bodyCinfos'].set_target(new)
    return bigmap.Marc(marc.version, [('collision.hkt', tf.write())]).build()


def _wstr(b: bytes, p: int) -> str:
    return mdb._wstr(b, p)


def donor_table(mapo: bytes, model: str) -> list[tuple[str, list[tuple[str, int, bytes, bytes]]]]:
    """The donor's +0x58 entries named after the model: (name, [(child name, record count, record blob, tail 8 bytes)])."""
    if mapo[:4] != b'MAPO':
        raise ValueError('not a mapo')
    off, n = struct.unpack_from('<ii', mapo, TABLE * 4)
    out = []
    for i in range(n):
        e = off + i * ITEM
        no, cn, so = struct.unpack_from('<3i', mapo, e)
        name = _wstr(mapo, e + no)
        if not name.lower().startswith(model):
            continue
        kids = []
        for k in range(cn):
            c = e + so + k * CHILD
            cno, cnt, blob = struct.unpack_from('<3i', mapo, c)
            kids.append((_wstr(mapo, c + cno), cnt, mapo[c + 8 + blob:c + 8 + blob + cnt * REC], mapo[c + 0xC:c + CHILD]))
        out.append((name, kids))
    return out


def build_mapo(donor_mapo: bytes, model: str) -> bytes:
    entries = donor_table(donor_mapo, model)
    if not entries:
        raise ValueError(f'{model}: no entry in the donor mapo table')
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


def build_mac(raw: bytes, model: str) -> bytes:
    marc = bigmap.Marc.parse(raw)
    return bigmap.Marc(marc.version, [('map.mapo', build_mapo(marc.get('map.mapo'), model))]).build()


def build(game: str, donor: str = DONOR, model: str = MODEL, name: str = NAME) -> dict[str, bytes]:
    model = model.lower()
    archives = edf41_maps.Archives(game)
    read = archives.read
    return {f'{name}.MAC': build_mac(read(f'{donor}.MAC'), model),
            f'{name}.RAB': build_rab(read(f'{donor}.RAB'), model),
            f'{name}.MAD': build_mad(read(f'{donor}.MAD'), model)}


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


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('cmd', choices=('build', 'install', 'remove'))
    ap.add_argument('--game')
    ap.add_argument('--out')
    ap.add_argument('--name', default=NAME)
    ap.add_argument('--model', default=MODEL)
    ap.add_argument('--donor', default=DONOR)
    a = ap.parse_args(argv)
    game = a.game or gamedir.find_or_dev()
    if a.cmd == 'remove':
        remove([os.path.join(game, 'Mods', 'MAP', f'{a.name}.{e}') for e in ('MAC', 'RAB', 'MAD')])
        return 0
    files = build(game, a.donor, a.model, a.name)
    if a.cmd == 'install':
        paths = install(game, files)
    else:
        if not a.out:
            ap.error('build needs --out')
        os.makedirs(a.out, exist_ok=True)
        paths = []
        for fn, data in files.items():
            p = os.path.join(a.out, fn)
            with open(p, 'wb') as f:
                f.write(data)
            paths.append(p)
    for p in paths:
        print(f'{p}  {os.path.getsize(p)} bytes')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
