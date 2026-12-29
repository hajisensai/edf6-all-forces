"""Writes the voxel buildings' cut faces (pylib/voxel_fracture.py: one small model whose material draws every face a hit opens,
and its three pictures; src/voxel_render.h FractureLayout) as a map pack of their own into <game>/Mods/MAP:

  VOXEL_FRACTURE.MAC / .RAB / .MAD / .IDX

Leased by src/voxel_world.cpp when a building with a recipe stands on a map. Without it no building breaks into cells
(ini VoxelBuildings). Made of nothing but its code, bar the empty collision file (a stock one with no body left in it).

  python tools/make_voxel_fracture.py [game dir]               write / refresh
  python tools/make_voxel_fracture.py [game dir] --remove      release them
"""
from __future__ import annotations

import sys

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import bigmap  # noqa: E402
import building_gen  # noqa: E402
import edf41_maps  # noqa: E402
import ledger  # noqa: E402
import map_pack  # noqa: E402
import map_pack_index  # noqa: E402
import rootcpk  # noqa: E402
import voxel_fracture  # noqa: E402

OWNER = 'voxel_fracture'   # pylib/ledger.py
PACK = 'VOXEL_FRACTURE'


def names() -> list[str]:
    return [f'MAP/{PACK}.{ext}' for ext in ('MAC', 'RAB', 'MAD', 'IDX')]


def build(root: str) -> dict[str, bytes]:
    """Every file this tool writes, {path under Mods: bytes}."""
    mac = bigmap.Marc(5, [('map.mapo', building_gen.empty_mapo())]).build()
    rab = voxel_fracture.rab()
    mad = map_pack.empty_mad(edf41_maps.Archives(root).read(building_gen.DONOR_MAD))
    entries = map_pack_index.entries(mac, rab, mad)
    return dict(zip(names(), (mac, rab, mad, map_pack_index.write(entries)), strict=True))


def install(root: str, files: dict[str, bytes]) -> list[str]:
    return ledger.Ledger(root).put_files(OWNER, files)


def remove(root: str) -> tuple[list[str], list[str]]:
    led = ledger.Ledger(root)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER)) | {ledger.key(n) for n in names()}), writer=True)


def main(argv: list[str]) -> int:
    args = [a for a in argv if not a.startswith('--')]
    root = args[0] if args else rootcpk.DEFAULT_GAME
    if '--remove' in argv:
        deleted, kept = remove(root)
        for path in deleted:
            print('删除', path)
        for path in kept:
            print('保留（已被别人改过）', path)
        return 0
    for path in install(root, build(root)):
        print('写入', path)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
