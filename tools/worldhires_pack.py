"""The real places' ground from the model pack into Mods (docs/streamworld-data.md section 4.10).

The model pack's folder MODEL_DIR (the developer's tools/worldmap_hires.py pack) holds
  PACK_FILE               the hi-res world data (EDWH): every site's imagery and ground heights, the coarse world
  AF_PLACE_<ID>.STREAM    a mission place's binding (pylib/streamworld.py Place): base map, site, origin, data hash
  INDEX_FILE              {'version': VERSION, 'files': {name: {'sha256', 'size'}}}: every file of the two kinds above
The installer copies the first to Mods/Plugins and the second to Mods/MAP as this tool's (ledger owner OWNER) and makes sure of
the one base map all places stand on (pylib/streamworld.py range_assets). Nothing is computed here: the numbers every machine of a
room must share were made once, by the developer's pack run.

Nothing is substituted when the folder is missing, of another VERSION or holds other bytes: no place is installed (one line says
why) and whatever this tool installed before is released.

    python -B tools/worldhires_pack.py install GAME | remove GAME

    install(root, say) -> (written, skipped: [(what, why)])
    remove(root) -> (deleted, kept)
"""
from __future__ import annotations

import json
import os
import sys
from typing import Callable

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import ledger  # noqa: E402
import obj_model  # noqa: E402
import streamworld  # noqa: E402
from i18n import tr  # noqa: E402
from modfiles import sha256_file  # noqa: E402

OWNER = 'worldhires'      # pylib/ledger.py OWNERS
MODEL_DIR = 'worldmap_hires'
PACK_FILE = 'EDF6VehicleCrew.worldhires.bin'
PACK_REL = 'Plugins/' + PACK_FILE         # under Mods (src/streamworld.cpp kSitePackFile)
INDEX_FILE = 'worldmap_hires.json'
VERSION = 1


def label() -> str:
    return tr('真实地点的地形', 'Real places\' terrain')


def _rel(name: str) -> str:
    return PACK_REL if name == PACK_FILE else 'MAP/' + name


def write_index(folder: str) -> None:
    """The developer's side: INDEX_FILE over what `folder` holds. A place file of a place that is gone is deleted first by the caller."""
    names = [PACK_FILE] + sorted(n for n in os.listdir(folder)
                                 if n.startswith(streamworld.PLACE_PREFIX) and n.endswith('.STREAM'))
    files = {n: {'sha256': sha256_file(os.path.join(folder, n)), 'size': os.path.getsize(os.path.join(folder, n))} for n in names}
    with open(os.path.join(folder, INDEX_FILE), 'w', encoding='utf-8', newline='\n') as f:
        json.dump({'version': VERSION, 'files': files}, f, indent=1)


def _checked(folder: str | None) -> tuple[dict[str, str], str | None]:
    """({name: path}, None), every file of the index checked, or ({}, why not)."""
    where = f'{MODEL_DIR}/{INDEX_FILE}'
    if folder is None or not os.path.isfile(os.path.join(folder, INDEX_FILE)):
        return {}, tr('模型包里没有 {where}', 'the model pack has no {where}').format(where=where)
    try:
        with open(os.path.join(folder, INDEX_FILE), encoding='utf-8') as f:
            index = json.load(f)
    except (OSError, ValueError) as e:
        return {}, f'{where}: {type(e).__name__}: {e}'
    files = index.get('files') if isinstance(index, dict) else None
    if not isinstance(files, dict) or index.get('version') != VERSION or PACK_FILE not in files or len(files) < 2 or any(
            n != PACK_FILE and not (n.startswith(streamworld.PLACE_PREFIX) and n.endswith('.STREAM') and os.path.basename(n) == n)
            for n in files):
        return {}, tr('{where} 与安装器不配套', '{where} does not match the installer').format(where=where)
    out = {}
    for name, entry in files.items():
        path = os.path.join(folder, name)
        if not os.path.isfile(path) or os.path.getsize(path) != entry.get('size') or sha256_file(path) != entry.get('sha256'):
            return {}, tr('模型包里的 {name} 缺失或内容不对', '{name} in the model pack is missing or holds other bytes').format(
                name=f'{MODEL_DIR}/{name}')
        out[name] = path
    return out, None


def install(root: str, say: Callable[[str], None] = print) -> tuple[list[str], list[tuple[str, str]]]:
    led = ledger.Ledger(root)
    found, why = _checked(obj_model.model_dir(MODEL_DIR))
    if why is None:
        taken = next((n for n in found if led.blocked(OWNER, _rel(n))), None)
        if taken:
            why = tr('Mods 里的 {rel} 是别的 MOD 的，或装后被改过（不覆盖）',
                     "{rel} in Mods is another mod's, or was changed after it was installed (not written over)").format(rel=_rel(taken))
    mine = set(led.owned_by(OWNER))
    written: list[str] = []
    keep: set[str] = set()
    if why is None:
        base = streamworld.range_assets(root)
        written += led.put_files(OWNER, base)
        keep |= {ledger.key(rel) for rel in base}
        for name, path in found.items():
            rel = _rel(name)
            keep.add(ledger.key(rel))
            if ledger.key(rel) in mine and sha256_file(led.disk(rel)) == sha256_file(path):
                continue
            with open(path, 'rb') as f:
                led.put(OWNER, rel, f.read(), written=written)
    led.release(OWNER, sorted(mine - keep), writer=True)
    if why is not None:
        return written, [(label(), why)]
    say(tr('  {label}：{n} 个地点（Copernicus DEM / Sentinel-2，经加工；NOAA ETOPO 2022）',
           '  {label}: {n} places (Copernicus DEM / Sentinel-2, altered; NOAA ETOPO 2022)').format(label=label(), n=len(found) - 1))
    return written, []


def remove(root: str) -> tuple[list[str], list[str]]:
    led = ledger.Ledger(root)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)


def main(argv: list[str]) -> int:
    if len(argv) != 3 or argv[1] not in ('install', 'remove'):
        print(__doc__)
        return 2
    first, second = install(argv[2]) if argv[1] == 'install' else remove(argv[2])
    for path in first:
        print(path)
    for left in second:
        print(tr('跳过 / 保留', 'Skipped / kept'), left)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
