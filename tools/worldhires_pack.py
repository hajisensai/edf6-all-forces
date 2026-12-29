"""The real places' ground from the model pack into Mods (docs/notes/streamworld-data.md section 4.10).

The model pack's folder MODEL_DIR (the developer's tools/worldmap_hires.py pack) holds
  PACK_FILE               the hi-res world data (EDWH): every site's imagery and ground heights, the coarse world
  AF_PLACE_<ID>.STREAM    a mission place's binding (pylib/streamworld.py Place): base map, site, origin, data hash
  SURFACE_FILE            what covers the ground there (EDWS, tools/worldmap_surface.py pack): classes, water, colours, roads
  WORLDCOVER_FILE         optional verified EDWC v1 native WorldCover tiles (tools/worldcover_cache.py)
  AF_PLACE_<ID>.WOODS     a place's woods as an object table (pylib/building_plan.py): tools/worldbuildings_pack.py makes the
                          place's PROPS of it and of its buildings, this tool only checks it
  EDF6WOOD_*              the map packs the woods are in (MAC / RAB / MAD / IDX, all four)
  INDEX_FILE              {'version': VERSION, 'files': {name: {'sha256', 'size'}}}: every file of the kinds above
The installer copies the indexed world data files to Mods/Plugins and the others but the WOODS to Mods/MAP as this tool's (ledger owner OWNER) and makes sure of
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
import building_plan  # noqa: E402
import ledger  # noqa: E402
import obj_model  # noqa: E402
import streamworld  # noqa: E402
from i18n import tr  # noqa: E402
from modfiles import sha256_file  # noqa: E402

OWNER = 'worldhires'      # pylib/ledger.py OWNERS
MODEL_DIR = 'worldmap_hires'
PACK_FILE = 'EDF6VehicleCrew.worldhires.bin'
PACK_REL = 'Plugins/' + PACK_FILE         # under Mods (src/streamworld.cpp kSitePackFile)
SURFACE_FILE = 'EDF6VehicleCrew.worldsurface.bin'
WORLDCOVER_FILE = 'EDF6VehicleCrew.worldcover.bin'
WORLD_FILES = (PACK_FILE, SURFACE_FILE, WORLDCOVER_FILE)
INDEX_FILE = 'worldmap_hires.json'
VERSION = 3               # 2: the surface pack and the places' objects; 3: the woods as tables, not PROPS
WOOD_PREFIX = 'EDF6WOOD_'
PACK_KINDS = ('.MAC', '.RAB', '.MAD', '.IDX')


def label() -> str:
    return tr('真实地点的地形', 'Real places\' terrain')


def _rel(name: str) -> str:
    return ('Plugins/' if name in WORLD_FILES else 'MAP/') + name


def _is_place(name: str, kind: str) -> bool:
    return name.startswith(streamworld.PLACE_PREFIX) and name.endswith(kind)


def _is_pack(name: str) -> bool:
    return name.startswith(WOOD_PREFIX) and name.endswith(PACK_KINDS)


def is_pack_of(name: str, place: str) -> bool:
    """A map pack `place`'s woods are in: its own far ones, and the trees every place shares."""
    return _is_pack(name) and (name[:-4] == WOOD_PREFIX + 'TREES' or name.startswith(f'{WOOD_PREFIX}{place.upper()}_'))


def is_woods(name: str) -> bool:
    """A file tools/worldmap_surface.py woods writes a place's woods in."""
    return _is_place(name, building_plan.WOODS_KIND) or _is_pack(name)


def is_woods_of(name: str, place: str) -> bool:
    """is_woods of `place`; the trees every place shares are every place's."""
    return name == f'{streamworld.place_map(place)}{building_plan.WOODS_KIND}' or is_pack_of(name, place)


def _whole(names: set[str]) -> bool:
    """A complete v3 pack, optionally with the native land-cover archive.
    A listed archive must pass the same size and SHA-256 checks as every other file."""
    places = {n[:-7] for n in names if _is_place(n, '.STREAM')}
    packs = {n[:-4] for n in names if _is_pack(n)}
    expected = {PACK_FILE, SURFACE_FILE, *(p + k for p in places for k in ('.STREAM', building_plan.WOODS_KIND)),
                *(p + k for p in packs for k in PACK_KINDS)}
    return bool(places) and (names == expected or names == expected | {WORLDCOVER_FILE})


def write_index(folder: str) -> None:
    """The developer's side: INDEX_FILE over what `folder` holds. A place file of a place that is gone is deleted first by the caller.
    Between the hi-res pack's run and the surface's the set is not whole: no index then, so nothing half made is installed."""
    building_plan.write_sources(folder)
    names = sorted(n for n in os.listdir(folder)
                   if n in WORLD_FILES or _is_place(n, '.STREAM') or _is_place(n, building_plan.WOODS_KIND) or _is_pack(n))
    path = os.path.join(folder, INDEX_FILE)
    if not _whole(set(names)):
        if os.path.isfile(path):
            os.remove(path)
        print(f'{path}: not written, the places are not whole yet (tools/worldmap_buildings.py pack all, then tools/worldmap_surface.py woods all)')
        return
    files = {n: {'sha256': sha256_file(os.path.join(folder, n)), 'size': os.path.getsize(os.path.join(folder, n))} for n in names}
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        json.dump({'version': VERSION, 'files': files}, f, indent=1)


_STAT_SHA: dict[tuple[str, int, int], str] = {}


def _cached_sha(path: str) -> str | None:
    try:
        st = os.stat(path)
    except OSError:
        return None
    key = (os.path.normcase(os.path.abspath(path)), st.st_size, st.st_mtime_ns)
    hit = _STAT_SHA.get(key)
    if hit is not None:
        return hit
    digest = sha256_file(path)
    if digest is not None:
        _STAT_SHA[key] = digest
    return digest


def checked(folder: str | None) -> tuple[dict[str, str], str | None]:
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
    if not isinstance(files, dict) or index.get('version') != VERSION or not _whole(set(files)) or any(
            os.path.basename(n) != n for n in files):
        return {}, tr('{where} 与安装器不配套', '{where} does not match the installer').format(where=where)
    items = list(files.items())
    paths = [os.path.join(folder, name) for name, _ in items]
    # Fast size check first before hashing ~480 MB in parallel.
    for (name, entry), path in zip(items, paths):
        if not os.path.isfile(path) or os.path.getsize(path) != entry.get('size'):
            return {}, tr('模型包里的 {name} 缺失或内容不对', '{name} in the model pack is missing or holds other bytes').format(
                name=f'{MODEL_DIR}/{name}')
    from concurrent.futures import ThreadPoolExecutor
    workers = min(8, os.cpu_count() or 4, max(1, len(paths)))
    if workers > 1:
        with ThreadPoolExecutor(workers) as ex:
            digests = list(ex.map(_cached_sha, paths))
    else:
        digests = [_cached_sha(p) for p in paths]
    out = {}
    for (name, entry), path, got in zip(items, paths, digests):
        if got != entry.get('sha256'):
            return {}, tr('模型包里的 {name} 缺失或内容不对', '{name} in the model pack is missing or holds other bytes').format(
                name=f'{MODEL_DIR}/{name}')
        out[name] = path
    return out, None


def install(root: str, say: Callable[[str], None] = print) -> tuple[list[str], list[tuple[str, str]]]:
    led = ledger.Ledger(root)
    found, why = checked(obj_model.model_dir(MODEL_DIR))
    if why is None:
        led.hash_ahead([_rel(n) for n in found if not _is_place(n, building_plan.WOODS_KIND)], min(8, os.cpu_count() or 4))
        taken = next((n for n in found if led.blocked(OWNER, _rel(n))), None)
        if taken:
            why = tr('Mods 里的 {rel} 是别的 MOD 的，或装后被改过（不覆盖）',
                     "{rel} in Mods is another mod's, or was changed after it was installed (not written over)").format(rel=_rel(taken))
    mine = set(led.owned_by(OWNER))
    written: list[str] = []
    keep: set[str] = set()
    if why is None:
        kept_base = streamworld.range_assets_current(root, led, OWNER)
        if kept_base is not None:
            keep |= kept_base
        else:
            base = streamworld.range_assets(root)
            written += led.put_files(OWNER, base)
            streamworld.remember_range_assets(root, base)
            keep |= {ledger.key(rel) for rel in base}
        for name, path in found.items():
            if _is_place(name, building_plan.WOODS_KIND):
                continue
            rel = _rel(name)
            keep.add(ledger.key(rel))
            if ledger.key(rel) in mine and ledger.disk_sha(led.mods, led.disk(rel)) == _cached_sha(path):
                continue
            with open(path, 'rb') as f:
                led.put(OWNER, rel, f.read(), written=written)
    led.release(OWNER, sorted(mine - keep), writer=True)
    if why is not None:
        return written, [(label(), why)]
    say(tr('  {label}：{n} 个地点（Copernicus DEM / Sentinel-2，经加工；NOAA ETOPO 2022；'
           '© ESA WorldCover project 2021 / 含经 ESA WorldCover consortium 处理的 Copernicus Sentinel 数据（2021），CC BY 4.0，经改动；'
           '© OpenStreetMap contributors，ODbL 1.0）',
           '  {label}: {n} places (Copernicus DEM / Sentinel-2, altered; NOAA ETOPO 2022; © ESA WorldCover project 2021 / Contains '
           'modified Copernicus Sentinel data (2021) processed by ESA WorldCover consortium, CC BY 4.0, altered; '
           '© OpenStreetMap contributors, ODbL 1.0)').format(label=label(), n=sum(_is_place(n, '.STREAM') for n in found)))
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
