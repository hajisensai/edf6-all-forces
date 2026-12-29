"""The real places' buildings and woods made on the player's machine (docs/notes/streamworld-buildings.md "安装").

The model pack's folder MODEL_DIR (the developer's tools/worldmap_buildings.py pack) holds
  AF_PLACE_<ID>.BLDG      a place's buildings as a plan (pylib/building_plan.py): outlines, heights, places, far groups
  INDEX_FILE              {'version': VERSION, 'files': {name: {'sha256', 'size'}}}
and the terrain's folder (tools/worldhires_pack.py) the AF_PLACE_<ID>.WOODS tables and the EDF6WOOD_* packs. For every place
that has its terrain the installer makes, into Mods/MAP as this tool's (ledger owner OWNER),
  EDF6BLD_<ID>_*          the map packs its buildings are in: a part a storey, collision, debris, far groups
  AF_PLACE_<ID>.PROPS     the table of both kinds of objects (pylib/streamworld_props.py)
  AF_PLACE_<ID>.PACKS     the names, sizes and CRC-32s of all of these and of the woods' packs (src/streamworld_packs.h): the
                          room's fingerprint, and what a place's load checks the files against
  AF_PLACE_<ID>.NAVMESH*  the navigation mesh of its ground and what stands on it, for both agent sizes (pylib/placenav.py): the host's alone, so in no list
  MEMO_FILE               what each place was made from: an unchanged place whose files are as written is not made again
The collision's shell, the objects' record and the navigation files' templates come from the player's own Root.cpk (DONOR_MAD,
DONOR_MAP, NAV_DONOR), so none is in the model pack. The same inputs give the same bytes on every machine (pylib/detmath.py).

Nothing is substituted: a place whose data is missing or damaged, or one of whose files another mod has, is not installed (its
line says why) and what this tool installed of it before is released.

    python -B tools/worldbuildings_pack.py install GAME [PLACE...] | remove GAME

    make(place, plan bytes, woods bytes, donor MAD, donor MAC) -> {file name: bytes}       PROPS and EDF6BLD_* packs
    navigation(place, PROPS, STREAM, hi-res pack, surface pack, donors) -> {file name: bytes}       NAVMESH / NAVMESH_H
    install(root, say, places=None, workers=None) -> (written, skipped: [(what, why)])
    installed(root) -> {place: path of its STREAM}       the places that are whole in Mods now, ground and all
    remove(root) -> (deleted, kept)
"""
from __future__ import annotations

import json
import os
import sys
import time
import zlib
from typing import Callable, Iterable

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import building_gen as bg  # noqa: E402
import building_plan  # noqa: E402
import coderecipe  # noqa: E402
import ledger  # noqa: E402
import model_workers  # noqa: E402
import obj_model  # noqa: E402
import placeground  # noqa: E402
import placenav  # noqa: E402
import procpriority  # noqa: E402
import rootcpk  # noqa: E402
import streamworld_props as swp  # noqa: E402
import streamworld_props_buildings as spb  # noqa: E402
import worldhires_pack  # noqa: E402
import worldsurface_trees  # noqa: E402
from i18n import tr  # noqa: E402
from modfiles import sha256, sha256_file  # noqa: E402

OWNER = 'worldbuildings'  # pylib/ledger.py OWNERS
MODEL_DIR = 'worldmap_buildings'
INDEX_FILE = 'worldmap_buildings.json'
VERSION = 1
MEMO_FILE = 'EDF6VehicleCrew.worldbuildings.json'
LIST_MAGIC = 'EDF6 place packs 1'
RECIPE = 'worldbuildings'         # pylib/buildcache.py RECIPE_ONLY
PLACE_PREFIX = 'AF_PLACE_'        # streamworld.PLACE_PREFIX
NAV_DONOR = 'IG_HEIGEN507'        # streamworld.MAP_FILE stem
HASHERS = min(8, max(4, procpriority.usable_cores()))  # threads over the installed packs (some GB)
WORKER_MEMORY = 1024**3           # a place's packs held twice, and numpy


def _place_map(place: str) -> str:
    return f'{PLACE_PREFIX}{place.upper()}'


def label() -> str:
    return tr('真实地点的建筑、树林和导航', 'Real places\' buildings, woods and navigation')


def place_of(name: str) -> str:
    """'AF_PLACE_SAKAE.BLDG' -> 'SAKAE'; '' for another name."""
    ok = name.startswith(PLACE_PREFIX) and name.endswith(building_plan.KIND)
    return name[len(PLACE_PREFIX):-len(building_plan.KIND)] if ok else ''


def write_index(folder: str) -> None:
    """The developer's side: INDEX_FILE over the plans `folder` holds."""
    building_plan.write_sources(folder)
    files = {n: {'sha256': sha256_file(os.path.join(folder, n)), 'size': os.path.getsize(os.path.join(folder, n))}
             for n in sorted(os.listdir(folder)) if place_of(n)}
    with open(os.path.join(folder, INDEX_FILE), 'w', encoding='utf-8', newline='\n') as f:
        json.dump({'version': VERSION, 'files': files}, f, indent=1)


def _checked(folder: str | None) -> tuple[dict[str, str], str | None]:
    """({place: plan path}, None), every file of the index checked, or ({}, why not)."""
    where = f'{MODEL_DIR}/{INDEX_FILE}'
    if folder is None or not os.path.isfile(os.path.join(folder, INDEX_FILE)):
        return {}, tr('模型包里没有 {where}', 'the model pack has no {where}').format(where=where)
    try:
        with open(os.path.join(folder, INDEX_FILE), encoding='utf-8') as f:
            index = json.load(f)
    except (OSError, ValueError) as e:
        return {}, f'{where}: {type(e).__name__}: {e}'
    files = index.get('files') if isinstance(index, dict) else None
    if not isinstance(files, dict) or not files or index.get('version') != VERSION or any(
            os.path.basename(n) != n or not place_of(n) for n in files):
        return {}, tr('{where} 与安装器不配套', '{where} does not match the installer').format(where=where)
    out = {}
    for name, entry in files.items():
        path = os.path.join(folder, name)
        if not os.path.isfile(path) or os.path.getsize(path) != entry.get('size') or sha256_file(path) != entry.get('sha256'):
            return {}, tr('模型包里的 {name} 缺失或内容不对', '{name} in the model pack is missing or holds other bytes').format(
                name=f'{MODEL_DIR}/{name}')
        out[place_of(name)] = path
    return out, None


def make(place: str, plan: bytes, woods: bytes, donor_mad: bytes, donor_mac: bytes) -> dict[str, bytes]:
    """A place's PROPS and the packs its buildings are in."""
    p = building_plan.load(plan)
    if p.place.upper() != place:
        raise ValueError(f'{place}: the plan is {p.place}\'s')
    table = worldsurface_trees.with_trunks(building_plan.load_woods(woods))
    files: dict[str, bytes] = {}
    if p.placed:
        res = building_plan.build(p, donor_mad)
        bad = bg.validate(res)
        if bad:
            raise ValueError(f'{place}: ' + '; '.join(bad[:3]))
        table = worldsurface_trees.merged(res.table, table)
        for k in res.packs:
            files.update(k.files)
    files[f'{_place_map(place)}.PROPS'] = swp.write(*spb.convert(table, spb.donors_of(donor_mac)))
    return files


def navigation(place: str, plan: bytes, props: bytes, stream: str, hires: str, surface: str, donors: dict[str, bytes]) -> dict[str, bytes]:
    """A place's navigation files from its installed ground, its table of objects and the outlines its plan gives the buildings."""
    outlines = building_plan.outlines(building_plan.load(plan))
    ground = placeground.PlaceGround(_read(stream), hires, surface, placenav.CELLS)
    made = placenav.bake(ground.y, swp.read(props), donors, outlines)
    return {f'{_place_map(place)}.{kind}': data for kind, data in made.items()}


def _whole(place: str, plan: bytes, woods: bytes, donor_mad: bytes, donor_mac: bytes, nav: tuple) -> dict[str, bytes]:
    files = make(place, plan, woods, donor_mad, donor_mac)
    return {**files, **navigation(place, plan, files[f'{_place_map(place)}.PROPS'], *nav)}


def _is_nav(name: str) -> bool:
    return name.endswith(placenav.SUFFIXES)


def pack_list(files: dict[str, tuple[int, int]]) -> bytes:
    """The PACKS file of {name: (size, CRC-32)} (src/streamworld_packs.h)."""
    return ''.join([LIST_MAGIC + '\n', *(f'{n}\t{files[n][0]}\t{files[n][1]:08x}\n' for n in sorted(files))]).encode('ascii')


def _donors(game: str) -> tuple[bytes, bytes, dict[str, bytes]]:
    archives = rootcpk.MapArchives(game)
    return (archives.read(bg.DONOR_MAD), archives.read(f'{spb.DONOR_MAP}.MAC'),
            {kind: archives.read(f'{NAV_DONOR}.{kind}.HKT') for kind, _ in placenav.KINDS})


def _ground(files: dict[str, str], place: str) -> tuple[str, str, str]:
    """The files a place's ground is read from, of the model pack's (they are what tools/worldhires_pack.py installs)."""
    return files[f'{_place_map(place)}.STREAM'], files[worldhires_pack.PACK_FILE], files[worldhires_pack.SURFACE_FILE]


def _crc(data: bytes) -> tuple[int, int]:
    return len(data), zlib.crc32(data)


def stream_rel(place: str) -> str:
    return f'MAP/{_place_map(place)}.STREAM'


def _memo(led: ledger.Ledger) -> dict[str, dict]:
    """What the last run made each place from and of, {} when the memo is not as this tool wrote it."""
    rel = f'MAP/{MEMO_FILE}'
    if OWNER not in led.owners(rel) or led.state(rel) != ledger.CURRENT:
        return {}
    with open(led.disk(rel), encoding='utf-8') as f:
        return json.load(f)


def _wood_packs(names: Iterable[str], place: str) -> list[str]:
    return sorted(n for n in names if worldhires_pack.is_pack_of(n, place))


def _read(path: str) -> bytes:
    with open(path, 'rb') as f:
        return f.read()


def place_files(game: str, place: str, plan: str, woods: str, folder: str) -> dict[str, bytes]:
    """One place's PROPS, PACKS, navigation and buildings' packs from the files `plan`, `woods` and the woods' packs in `folder` (the
    real-place run of tests/autopilot/streamworld_place.py puts them in for one run)."""
    p = place.upper()
    mad, mac, nav = _donors(game)
    ground = _ground({n: os.path.join(folder, n) for n in os.listdir(folder)}, p)
    files = _whole(p, _read(plan), _read(woods), mad, mac, (*ground, nav))
    listed = {n: _crc(data) for n, data in files.items() if not _is_nav(n)}
    listed.update({n: _crc(_read(os.path.join(folder, n))) for n in _wood_packs(os.listdir(folder), p)})
    return {**files, f'{_place_map(p)}.PACKS': pack_list(listed)}


def install(root: str, say: Callable[[str], None] = print, places: Iterable[str] | None = None,
            workers: int | None = None) -> tuple[list[str], list[tuple[str, str]]]:
    """Every place of the data (or the named ones alone: the others' files are then released)."""
    led = ledger.Ledger(root)
    mine = set(led.owned_by(OWNER))
    written: list[str] = []
    plans, why = _checked(obj_model.model_dir(MODEL_DIR))
    ground: dict[str, str] = {}
    if why is None:
        ground, why = worldhires_pack.checked(obj_model.model_dir(worldhires_pack.MODEL_DIR))
    if why is not None:
        led.release(OWNER, sorted(mine), writer=True)
        return written, [(label(), why)]
    skipped: list[tuple[str, str]] = []
    if not led.owned_by(worldhires_pack.OWNER):
        led.release(OWNER, sorted(mine), writer=True)
        return written, [(label(), tr('地形没有装上', 'the terrain is not installed'))]
    wanted = sorted(plans) if places is None else sorted(p.upper() for p in places)
    donor_mad, donor_mac, nav = _donors(root)
    made_by = [coderecipe.recipe(RECIPE, 'worldbuildings_pack'), sha256(donor_mad), sha256(donor_mac), *(sha256(nav[k]) for k in sorted(nav))]
    if wanted:
        made_by += [sha256_file(ground[n]) for n in (worldhires_pack.PACK_FILE, worldhires_pack.SURFACE_FILE)]
    crc = {n: None for n in ground if n.startswith(worldhires_pack.WOOD_PREFIX)}
    memo = _memo(led)
    # Hash all already-installed place files and terrain streams in parallel before checking cache hits.
    led.hash_ahead(
        [stream_rel(p) for p in wanted] + [rel for p in wanted for rel in memo.get(p, {}).get('files', ())],
        min(8, procpriority.usable_cores()),
    )
    done: dict[str, dict] = {}
    keep: set[str] = set()
    jobs, keys = [], {}
    for p in wanted:
        woods = ground.get(f'{PLACE_PREFIX}{p}{building_plan.WOODS_KIND}')
        if p not in plans or woods is None:
            skipped.append((f'{label()} {p}', tr('数据不全（建筑或树林）', 'its data (buildings or woods) is not whole')))
            continue
        if worldhires_pack.OWNER not in led.owners(stream_rel(p)) or led.state(stream_rel(p)) != ledger.CURRENT:
            skipped.append((f'{label()} {p}', tr('它的地形没有装上', 'its terrain is not installed')))
            continue
        for n in _wood_packs(crc, p):
            if crc[n] is None:
                crc[n] = _crc(_read(ground[n]))
        plan, table = _read(plans[p]), _read(woods)
        keys[p] = sha256(json.dumps([*made_by, sha256(plan), sha256(table), sha256_file(ground[f'{_place_map(p)}.STREAM']), [[n, *crc[n]] for n in _wood_packs(crc, p)]]).encode())
        old = memo.get(p, {})
        if old.get('key') == keys[p] and all(OWNER in led.owners(rel) and led.state(rel) == ledger.CURRENT for rel in old['files']):
            done[p] = old
            keep |= {ledger.key(rel) for rel in old['files']}
        else:
            jobs.append((p, (_whole, (p, plan, table, donor_mad, donor_mac, (*_ground(ground, p), nav)), p)))
    began, count = time.monotonic(), 0

    def remember() -> None:
        led.put(OWNER, f'MAP/{MEMO_FILE}', (json.dumps(done, indent=1, sort_keys=True) + '\n').encode('ascii'), written=written)

    cap = min(12, max(8, procpriority.usable_cores()))
    n = workers or model_workers.workers_for(procpriority.usable_cores(), model_workers.available_memory(), cap, WORKER_MEMORY)
    if led.blocked(OWNER, f'MAP/{MEMO_FILE}'):
        led.release(OWNER, sorted(mine), writer=True)
        return written, [(label(), tr('Mods 里的 {rel} 是别的 MOD 的，或装后被改过（不覆盖）',
                                      "{rel} in Mods is another mod's, or was changed after it was installed (not written over)").format(
                                          rel=f'MAP/{MEMO_FILE}'))]
    for (p, _), files in zip(jobs, model_workers.ordered_jobs([j for _, j in jobs], n)):
        listed = {name: _crc(data) for name, data in files.items() if not _is_nav(name)}
        listed.update({name: crc[name] for name in _wood_packs(crc, p)})
        rels = {f'MAP/{name}': data for name, data in files.items()}
        rels[f'MAP/{_place_map(p)}.PACKS'] = pack_list(listed)
        taken = next((rel for rel in rels if led.blocked(OWNER, rel)), None)
        if taken:
            skipped.append((f'{label()} {p}', tr('Mods 里的 {rel} 是别的 MOD 的，或装后被改过（不覆盖）',
                                                 "{rel} in Mods is another mod's, or was changed after it was installed "
                                                 '(not written over)').format(rel=taken)))
            continue
        written += led.put_files(OWNER, rels)
        keep |= {ledger.key(rel) for rel in rels}
        done[p] = {'key': keys[p], 'files': sorted(rels)}
        remember()                                       # an install cut short goes on from the next place
        count += 1
    remember()
    keep.add(ledger.key(f'MAP/{MEMO_FILE}'))
    led.release(OWNER, sorted(mine - keep), writer=True)
    size = sum(os.path.getsize(led.disk(rel)) for d in done.values() for rel in d['files'])
    say(tr('  {label}：{n} 个地点，{mb:.0f} MB（新生成 {count} 个，{s:.0f} 秒）。建筑数据：© OpenStreetMap contributors，ODbL 1.0；'
           '出典：国土交通省 PLATEAUウェブサイト，经加工',
           '  {label}: {n} places, {mb:.0f} MB ({count} made now, {s:.0f} s). Building data: © OpenStreetMap contributors, ODbL 1.0; '
           'MLIT Japan PLATEAU, processed').format(label=label(), n=len(done), mb=size / 1e6, count=count, s=time.monotonic() - began))
    return list(dict.fromkeys(written)), skipped


def installed(root: str) -> dict[str, str]:
    """The places Mods holds whole, as the two installs wrote them: all of the ground's files and, of the place, the ground's
    binding, buildings, woods and navigation. What offers a mission on a place asks this, never the model pack."""
    led = ledger.Ledger(root)
    ground = {rel for rel in led.owned_by(worldhires_pack.OWNER) if led.state(rel) == ledger.CURRENT}
    if not ground or ground != set(led.owned_by(worldhires_pack.OWNER)):
        return {}
    memo = _memo(led)
    led.hash_ahead([rel for made in memo.values() for rel in made['files']], HASHERS)
    return {p: led.disk(stream_rel(p)) for p, made in memo.items() if ledger.key(stream_rel(p)) in ground
            and all(OWNER in led.owners(rel) and led.state(rel) == ledger.CURRENT for rel in made['files'])}


def remove(root: str) -> tuple[list[str], list[str]]:
    led = ledger.Ledger(root)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)


def main(argv: list[str]) -> int:
    if len(argv) < 3 or argv[1] not in ('install', 'remove') or (argv[1] == 'remove' and len(argv) != 3):
        print(__doc__)
        return 2
    first, second = install(argv[2], places=argv[3:] or None) if argv[1] == 'install' else remove(argv[2])
    for path in first:
        print(path)
    for left in second:
        print(tr('跳过 / 保留', 'Skipped / kept'), left)
    return 0


if __name__ == '__main__':
    import multiprocessing
    multiprocessing.freeze_support()
    sys.exit(main(sys.argv))
