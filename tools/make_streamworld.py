"""Pre-places the streamed terrain's block pool in the test range's map (docs/streamworld-re.md, pylib/streamworld.py):
POOL = 30 generic flat blocks (render piece + height-field collision body + placement record each), parked below the
map, for the plugin to move and re-shape at run time. Into <game>/Mods/MAP:

  IG_HEIGEN601.MAC / .MAD    the stock test range map with the 30 blocks' placements (defs `edf6sw_blk_NN.fmep`) and
                             collision bodies added
  EDF6SW_BLK_00..29.FMB      the blocks' render pieces (one flat 1024 m block each, 4 m grid)
  IG_HEIGEN601.STREAM        the plugin's registry of them (pylib/streamworld.py, docs/streamworld-re.md)

It takes the same MAC / MAD the big map does (tools/make_bigmap.py), so the two exclude each other: with the big map
installed this refuses (`make_bigmap.py --remove` first). Only the test range's map; the physics world stays at its
default (BigWorld 0). Every file is registered in the ledger (owner `streamworld`); the underlay step and the terrain
destruction data run after it as for any map.

  python tools/make_streamworld.py [game dir]            write / refresh
  python tools/make_streamworld.py [game dir] --remove   release every file
  python tools/make_streamworld.py [game dir] --check    build and verify in memory (writes nothing)
"""
from __future__ import annotations

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import gamedir  # noqa: E402
import ledger  # noqa: E402
import make_bigmap  # noqa: E402
import streamworld  # noqa: E402

OWNER = streamworld.OWNER
BIGMAP_OWNER = make_bigmap.OWNER
MAP_FILES = (streamworld.MAP_FILE, streamworld.COLLISION_FILE)


def conflict(root: str) -> str | None:
    """Why the pool cannot be written now (None: it can): the big map is installed, or another writer holds the map."""
    led = ledger.Ledger(root)
    if led.owned_by(BIGMAP_OWNER):
        return ('大地图已安装（IG_HEIGEN601 被它改写）：先运行 python tools/make_bigmap.py --remove，再装流式地形块 / '
                'the big map is installed (it rewrites IG_HEIGEN601): run python tools/make_bigmap.py --remove first')
    return None


def build(root: str) -> dict[str, bytes]:
    """Every file of the pool built from the stock map (nothing written)."""
    stock = make_bigmap.stock_file
    return streamworld.build(stock(root, streamworld.MAP_FILE), stock(root, streamworld.COLLISION_FILE),
                             stock(root, streamworld.DONOR_FMB))


def install(root: str, built: dict[str, bytes] | None = None) -> list[str]:
    """Writes the pool (`built`: made earlier by `build`) and returns the paths written. The big map must not be installed."""
    why = conflict(root)
    if why:
        raise SystemExit(why)
    files = built or build(root)
    led = ledger.Ledger(root)
    paths: list[str] = []
    for name, data in files.items():
        led.put(OWNER, f'MAP/{name}', data, written=paths)
    ini = os.path.join(root, 'Mods', make_bigmap.INI)
    if os.path.isfile(ini):
        paths.append(make_bigmap.set_big_world(root, 0))   # the pool is parked inside the default physics world
    return paths


def remove(root: str) -> tuple[list[str], list[str]]:
    led = ledger.Ledger(root)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)


def main(argv: list[str]) -> int:
    args = [a for a in argv if not a.startswith('--')]
    root = args[0] if args else gamedir.find_or_dev()
    if '--check' in argv:
        files = build(root)
        problems = streamworld.problems(files)
        print(f'{len(files)} 个文件，{sum(len(v) for v in files.values()) / 1e6:.1f} MB；'
              f'{streamworld.POOL} 块，每块 {streamworld.SAMPLES} x {streamworld.SAMPLES} 采样（{streamworld.CELL:g} m）')
        for p in problems:
            print('问题：', p)
        why = conflict(root)
        if why:
            print('注意：', why)
        return 1 if problems else 0
    if '--remove' in argv:
        deleted, kept = remove(root)
        for path in deleted:
            print('删除', path)
        for path in kept:
            print('保留（已被别人改过）', path)
        return 0
    for path in install(root):
        print('写入', path)
    print(f'{streamworld.POOL} 个流式地形块已停在停车位（{streamworld.STREAM_FILE}）')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
