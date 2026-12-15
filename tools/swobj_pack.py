"""The extra map pack the streamed-world-object probe's model b is found in (tests/autopilot/streamworld_objects_run.py):
tools/map_pack.py's cut of one stock city model, with its index (the probe asks for the model's names, the index opens
this pack).

  build(game, donor, model, name) -> {'<name>.MAC' / .RAB / .MAD / .IDX: bytes}
  storeys_file(models) -> <name>.STOREYS: the storey structure of each generated building of a buildings.json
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
import gamedir  # noqa: E402
import map_pack  # noqa: E402
import streamworld_props as swp  # noqa: E402
from map_pack import donor_table, install, remove  # noqa: E402,F401  (the probe's and its test's names)

DONOR = 'NW_KOUSOUBLD601'
MODEL = 'ksm_ym_parkbridge01'
NAME = 'EDF6SWPK_PARKBRIDGE'


def build(game: str, donor: str = DONOR, model: str = MODEL, name: str = NAME) -> dict[str, bytes]:
    return map_pack.cut(game, donor, [model], name)


STOREYS_MAGIC = b'SWST'
STOREYS_VERSION = 1      # src/streamworld_objects_logic.h kStoreysVersion
STEM_MAX = 48            # kStemMax: the stem NUL-padded


def storeys_file(models: dict) -> bytes:
    """The probe's <pack>.STOREYS (src/streamworld_objects_logic.h FindStoreys) from a buildings.json's `models`: each
    model of two or more slab parts with its storey structure (pylib/streamworld_props.py storey_structure, every part of
    kind 0: the probe's parts are). One part: nothing to collapse in turn, not listed."""
    out = b''
    count = 0
    for stem, m in sorted(models.items()):
        st = m.get('structure')
        if len(m['parts']) < 2:
            continue
        if st is None or len(st['storeys']) != len(m['parts']) or len(st['contacts']) != len(m['parts']) - 1:
            raise ValueError(f'model {stem}: {len(m["parts"])} parts and no storey structure of as many storeys')
        name = stem.encode('ascii')
        if len(name) >= STEM_MAX:
            raise ValueError(f'model {stem}: the stem is {len(name)} bytes (under {STEM_MAX})')
        storeys = [(tuple(s['lo']), tuple(s['hi']), tuple(s['centre']), float(s['mass'])) for s in st['storeys']]
        contacts = [(tuple(c['spot']), [tuple(q) for q in c['poly']], float(c['area'])) for c in st['contacts']]
        blob = swp.storey_structure(storeys, contacts, [0] * len(storeys))
        out += name.ljust(STEM_MAX, b'\0') + struct.pack('<I', len(blob)) + blob
        count += 1
    return STOREYS_MAGIC + struct.pack('<II', STOREYS_VERSION, count) + out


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
        remove(map_pack.pack_paths(game, a.name))
        return 0
    files = build(game, a.donor, a.model, a.name)
    if a.cmd == 'install':
        paths = install(game, files)
    else:
        if not a.out:
            ap.error('build needs --out')
        paths = map_pack.install_to(a.out, files)
    for p in paths:
        print(f'{p}  {os.path.getsize(p)} bytes')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
