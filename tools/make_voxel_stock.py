"""Bakes the game's own cities as voxels (pylib/voxel_stock.py; docs/plan-2026-12-22-voxel-buildings.md §4), out of the maps in the
player's own archives, into one file:

  <game>/Mods/MAP/VOXEL_STOCK.VXST      every different building's voxels, and by map which number is which building

Read by src/voxel_city.cpp when a mission's map loads. A building without voxels (pylib/voxel_unfit.py, one that hangs on nothing,
one that another mod has put there) falls as the stock's do; which those are is said here, by map and number.

  python tools/make_voxel_stock.py [game dir]               write / refresh
  python tools/make_voxel_stock.py [game dir] --remove      release it
  python tools/make_voxel_stock.py [game dir] --out FILE    bake only, into FILE
"""
from __future__ import annotations

import collections
import multiprocessing as mp
import os
import sys
import tempfile
import time

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import ledger  # noqa: E402
import model_workers  # noqa: E402
import procpriority  # noqa: E402
import rootcpk  # noqa: E402
import voxel_bake as vb  # noqa: E402
import voxel_stock as vs  # noqa: E402
from i18n import tr  # noqa: E402

OWNER = 'voxel_stock'       # pylib/ledger.py
FILE = 'MAP/VOXEL_STOCK.VXST'
ASKEW = 'it does not stand upright'
MOST = 16                   # processes
MEMORY = 1 << 30            # bytes each may take


def workers() -> int:
    """As many as the maps' own step takes (make_map_underlay.workers): one a core but those a running game keeps."""
    cores = procpriority.usable_cores()
    return model_workers.workers_for(2 * (cores - procpriority.game_cores(cores)), model_workers.available_memory(), MOST, MEMORY)


def _map(job: tuple[str, str, str]) -> tuple[list[vs.Placed], dict]:
    return vs.placed_in(*job)


def bake(game: str, path: str, count: int | None = None) -> list[tuple[str, str, int, vb.Baked]]:
    """Writes the file; what came of every building of the stock's maps: (map, definition, record, Baked)."""
    count = workers() if count is None else count
    jobs = [(game, *at) for at in vs.stock_maps(game)]
    if count < 2:
        maps = [_map(job) for job in jobs]
    else:
        with mp.get_context('spawn').Pool(min(count, len(jobs)), procpriority.below_normal) as pool:
            maps = pool.map(_map, jobs, 1)
    models: dict = {}
    number: dict = {}           # the different ones, in the order they are met
    for some, own in maps:
        models.update(own)
        for p in some:
            if p.upright:
                number.setdefault((p.name, p.parts, p.modes, p.signs), len(number))
    rows = {stem: [(p.record, number[p.name, p.parts, p.modes, p.signs], p.check) for p in some if p.upright]
            for (_, _, stem), (some, _) in zip(jobs, maps) if some}
    baked = vs.write(path, vs.bake_all([(name, parts, signs) for name, parts, _, signs in number], models, count), [m for _, _, m, _ in number], rows)
    return [(stem, p.name, p.record, baked[number[p.name, p.parts, p.modes, p.signs]] if p.upright else vb.Baked(None, why=ASKEW))
            for (_, _, stem), (some, _) in zip(jobs, maps) for p in some]


def said(all_: list[tuple[str, str, int, vb.Baked]], seconds: float, size: int) -> list[str]:
    """For the install's log."""
    none = collections.Counter(b.why for *_, b in all_ if b.why)
    out = [tr('  原版城市的楼：{all} 处，{some} 处做成了体素（{share:.1f}%），{none} 处保持原版倒塌；{seconds:.0f} 秒，{size:.1f} MB',
              '  The stock cities\' buildings: {all}, {some} as voxels ({share:.1f}%), {none} fall as the stock\'s do; {seconds:.0f} s, {size:.1f} MB')
           .format(all=len(all_), some=len(all_) - none.total(), share=100 * (1 - none.total() / max(1, len(all_))), none=none.total(),
                   seconds=seconds, size=size / 1e6)]
    return out + ['  ' + line for line in vb.refusals(all_) if line.startswith('no voxels')]


def build(root: str) -> dict[str, bytes]:
    """Every file this tool writes, {path under Mods: bytes}."""
    started = time.perf_counter()
    with tempfile.TemporaryDirectory() as at:
        path = os.path.join(at, 'x.vxst')
        all_ = bake(root, path)
        with open(path, 'rb') as f:
            data = f.read()
    for line in said(all_, time.perf_counter() - started, len(data)):
        print(line, flush=True)
    return {FILE: data}


def install(root: str, files: dict[str, bytes]) -> list[str]:
    return ledger.Ledger(root).put_files(OWNER, files)


def remove(root: str) -> tuple[list[str], list[str]]:
    led = ledger.Ledger(root)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER)) | {ledger.key(FILE)}), writer=True)


def main(argv: list[str]) -> int:
    out = argv[argv.index('--out') + 1] if '--out' in argv else ''
    args = [a for a in argv if not a.startswith('--') and a != out]
    root = args[0] if args else rootcpk.DEFAULT_GAME
    if out:
        started = time.perf_counter()
        all_ = bake(root, out)
        print('\n'.join(said(all_, time.perf_counter() - started, os.path.getsize(out))))
        return 0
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
