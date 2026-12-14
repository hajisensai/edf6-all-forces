"""The extra map pack the streamed-world-object probe's model b is found in (tests/autopilot/streamworld_objects_run.py):
tools/map_pack.py's cut of one stock city model, with its index (the probe asks for the model's names, the index opens
this pack).

  build(game, donor, model, name) -> {'<name>.MAC' / .RAB / .MAD / .IDX: bytes}
  install(game, files) -> paths written under <game>/Mods/MAP     remove(paths)
  python tools/swobj_pack.py build --out DIR [--game DIR]
  python tools/swobj_pack.py install [--game DIR] / remove [--game DIR]   (live tests only)
"""
from __future__ import annotations

import argparse
import os
import sys

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import gamedir  # noqa: E402
import map_pack  # noqa: E402
from map_pack import donor_table, install, remove  # noqa: E402,F401  (the probe's and its test's names)

DONOR = 'NW_KOUSOUBLD601'
MODEL = 'ksm_ym_parkbridge01'
NAME = 'EDF6SWPK_PARKBRIDGE'


def build(game: str, donor: str = DONOR, model: str = MODEL, name: str = NAME) -> dict[str, bytes]:
    return map_pack.cut(game, donor, [model], name)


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
