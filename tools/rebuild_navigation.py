"""Final installer pass: bake both Havok agent sizes over each map's installed collision.

Existing map packages retain ownership of their files. Only overrides of stock archive
members and per-map receipts belong to this pass. A receipt is published after all four
files, so interruption and regeneration of a donor by an earlier pass are detectable.
"""
from __future__ import annotations

from functools import lru_cache
import json
import os
import re

import edf41_maps
from i18n import tr
import ledger
import land_battleship_mission as landship
import make_map_underlay
import mapcache
import model_workers
import modfiles
import nav_geometry

OWNER = 'navigation'
WRITERS = {OWNER, 'bigmap', 'edf41maps', 'edf5dlc', 'xmmaps', 'importmaps', 'mushroom_district', 'tide_reef'}
FILES = edf41_maps.NAVMESH


def _receipt(name: str) -> str:
    if not re.fullmatch(r'[\w.-]+', name) or name in ('.', '..'):
        raise ValueError(f'Invalid map name: {name!r}')
    return f'.EDF6NAV/{name}.json'


def _paths(name: str) -> dict[str, str]:
    return {suffix: f'MAP/{name}.{suffix}' for suffix in FILES}


def finalized(led: ledger.Ledger, rel: str) -> bool:
    """A map writer may keep an output the final pass owns on its behalf.
    install() still checks the geometry key after the map writers finish.
    """
    path = ledger.key(rel)
    for suffix in FILES:
        if path.startswith('MAP/') and path.endswith('.' + suffix):
            break
    else:
        return False
    stem = path[4:-len(suffix)-1]
    if not re.fullmatch(r'[\w.-]+', stem) or stem in ('.', '..'):
        return False
    receipt = _receipt(stem)
    owners = led.owners(path)
    if (len(owners) != 1 or owners[0] not in WRITERS or led.state(path) != ledger.CURRENT
            or OWNER not in led.owners(receipt) or led.state(receipt) != ledger.CURRENT):
        return False
    entry = modfiles.load_json(led.disk(receipt), {})
    files = entry.get('files') if isinstance(entry, dict) else None
    return isinstance(files, dict) and files.get(suffix) == led.files[path]['sha']


def _current(led: ledger.Ledger, name: str, key: str) -> bool:
    manifest = _receipt(name)
    if OWNER not in led.owners(manifest) or led.state(manifest) != ledger.CURRENT:
        return False
    entry = modfiles.load_json(led.disk(manifest), {})
    if not isinstance(entry, dict) or entry.get('key') != key:
        return False
    saved = entry.get('files')
    return isinstance(saved, dict) and all(
        led.state(rel) == ledger.CURRENT and saved.get(suffix) == led.files[ledger.key(rel)]['sha']
        for suffix, rel in _paths(name).items())


def _writer(led: ledger.Ledger, rel: str) -> str:
    owners = led.owners(rel)
    if led.state(rel) == ledger.FOREIGN or len(owners) > 1 or any(w not in WRITERS for w in owners):
        led.refuse(OWNER, rel)
        raise ValueError(tr(f'导航文件归属冲突，已保留 {rel}', f'Navigation file ownership conflict, kept {rel}'))
    if owners:
        return owners[0]
    # EDF4.1 conversion defers both meshes until the underlay has settled.
    mac = rel.rsplit('.NAVMESH', 1)[0] + '.MAC'
    if led.owners(mac) == [edf41_maps.OWNER] and led.state(mac) == ledger.CURRENT:
        return edf41_maps.OWNER
    return OWNER


def _dedicated(led: ledger.Ledger) -> tuple[set[str], list[str]]:
    """Steel Tide ships a matched collision and navigation set. Its own
    manifest is the receipt. Never grant the normal baker that writer."""
    name = landship.PLAIN
    geometry = [f'MAP/{name}.{ext}' for ext in ('MAC', 'MAD')]
    assets = [*geometry, *_paths(name).values()]
    if not any(landship.OWNER in led.owners(rel) for rel in assets):
        return set(), []
    record = landship.MANIFEST
    if led.owners(record) != [landship.OWNER] or led.state(record) != ledger.CURRENT:
        return {name}, [f'{name}: {record}']
    try:
        manifest = modfiles.load_json(led.disk(record), {})
    except (OSError, ValueError):
        return {name}, [f'{name}: {record}']
    hashes = manifest.get('files') if isinstance(manifest, dict) else None
    if not isinstance(hashes, dict):
        return {name}, [f'{name}: {record}']
    faults = [f'{name}: {rel}' for rel in assets
              if led.owners(rel) != [landship.OWNER] or led.state(rel) != ledger.CURRENT
              or hashes.get(rel) != led.files[ledger.key(rel)]['sha']]
    return {name}, faults


def _inputs(maps: nav_geometry.Maps, dedicated: set[str] | frozenset[str] = frozenset()) -> dict[str, str]:
    names = [name for name in maps.names() if name.upper() not in dedicated]
    if not names:
        return {}
    recipe = json.dumps(mapcache.context('rebuild_navigation', 'rebuild_navigation'), sort_keys=True)
    return {name: modfiles.sha256((recipe + maps.key(name)).encode()) for name in names}


@lru_cache(maxsize=1)
def _worker_maps(game: str) -> nav_geometry.Maps:
    return nav_geometry.Maps(game)


def _bake(game: str, name: str, key: str) -> tuple[str, dict[str, bytes]]:
    # Some earlier map writers restore their own original navigation during an
    # upgrade. In that case replay the verified bake for the same geometry.
    memo = mapcache.Memo(OWNER)
    ctx = {'key': key}
    cached = memo.lookup(name, ctx, mapcache.Recorder(lambda _: None))
    if cached is not None:
        return name, cached
    maps = _worker_maps(game)
    mac, mad = maps.read(name)
    files = edf41_maps.navigation(mac, mad, maps.donor(name), maps.e6)
    memo.store(name, ctx, {}, files, trimmed=False)
    return name, files


def install(game: str, cache=None) -> None:
    led = ledger.Ledger(game)
    dedicated, faults = _dedicated(led)
    inputs = _inputs(nav_geometry.Maps(game), dedicated)
    wanted: set[str] = set()
    jobs = []
    # Check ownership before scheduling expensive work. Never overwrite a
    # foreign sidecar or mark a half-built four-file set current.
    for name, key in inputs.items():
        receipt = _receipt(name)
        if led.blocked(OWNER, receipt):
            raise ValueError(f'Navigation receipt conflict: {receipt}')
        wanted.add(ledger.key(receipt))
        for rel in _paths(name).values():
            if _writer(led, rel) == OWNER:
                wanted.add(ledger.key(rel))
        if not _current(led, name, key):
            jobs.append((_bake, (game, name, key), f'NAV {name}'))

    _worker_maps.cache_clear()
    if jobs:
        workers = min(3, make_map_underlay.workers(len(jobs)))
        for i, (name, files) in enumerate(model_workers.ordered_jobs(jobs, workers), 1):
            if set(files) != set(FILES) or not all(files.values()):
                raise ValueError(f'{name}: incomplete navigation bake')
            hashes = {}
            for suffix, rel in _paths(name).items():
                data = files[suffix]
                make_map_underlay._put(led, cache, _writer(led, rel), rel, data)
                hashes[suffix] = modfiles.sha256(data)
            record = {'key': inputs[name], 'files': hashes}
            led.put(OWNER, _receipt(name), json.dumps(record, sort_keys=True).encode())
            print(f'  NAV {i}/{len(jobs)} {name}', flush=True)
        mapcache.trim(mapcache.folder(), mapcache.CAP_BYTES)
    if faults:
        raise ValueError(tr('专用地图导航或归属异常，已保留原文件：', 'Dedicated map navigation or ownership error, originals kept: ')
                         + ', '.join(faults))
    led.release(OWNER, sorted(set(led.owned_by(OWNER)) - wanted))


def check(game: str) -> list[str]:
    led = ledger.Ledger(game)
    try:
        dedicated, faults = _dedicated(led)
        inputs = _inputs(nav_geometry.Maps(game), dedicated)
        return faults + [f'{name}: NAVMESH / NAVMESH_H' for name, key in inputs.items() if not _current(led, name, key)]
    except (OSError, ValueError, KeyError) as e:
        return [f'NAV: {e}']


def uninstall(game: str) -> None:
    _, kept = ledger.Ledger(game).release(OWNER)
    for path in kept:
        print(tr('保留已被修改的导航文件', 'Kept modified navigation file'), path)
    folder = os.path.join(game, 'Mods', '.EDF6NAV')
    if os.path.isdir(folder) and not os.listdir(folder):
        os.rmdir(folder)
