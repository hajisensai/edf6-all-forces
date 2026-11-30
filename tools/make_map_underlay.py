"""A height field under every map's FMB ground (map redesign task A3, pylib/map_underlay.py): what gets pushed through
the ground's thickness-less triangles lands on a second surface CLEAR under it (the field's quads; dispatch COMPOSITE,
docs/map-redesign-re-underlay-crash.md), instead of falling out of the world.

Every map the game loads with Havok 2020 collision (TAG0 collision.hkt): the stock maps of ARCHIVES (most are in
Chunk02.cpk; NW_HAIKYO601 and the EDF base's rooms are in Root.cpk, EDFROOM601 in Chunk01.cpk) and the maps the
other installer steps put into Mods/MAP (the big map, X-Morph's, EDF4.1's SK maps rebuilt in EDF6's format). Each
map's MAD is read where the game reads it (Mods/MAP first, else its archive), and so are its MAC (the placements) and
The step runs after every other writer of Mods/MAP, so it sees their files as installed. The maps are built side by
side in WORKERS processes at most (each holds one map: MAP_MEMORY), the files written here as they come.

  * A stock MAD (nobody's in Mods): the underlaid copy is written as OWNER's, only where bodies were added.
  * A MAD another step of ours wrote (exactly one owner in the ledger, unchanged since): written back under that
    owner, so it stays that step's file (its next install sees its own unchanged file, a removal takes it away);
    OWNER drops its claim on it if it had one.
  * A MAD the ledger does not know, of several owners, or edited since its writer wrote it (another mod's): left as it
    is, said so. So are MADs of older Havok formats (EDF5's 2015, EDF4.1's 2014 hkt: the plugin migrates those at load).
A MAD that already has the bodies is built again from its stripped self: the same bytes are left as they are
(map_underlay.build is idempotent), an older writer's underlay (the crashing DISTANCE_FIELD one) is replaced.
Before the underlay, the city ground blocks placed several times are made one model per placement (pylib/map_clone.py:
a model placed twice is one resource in the game, a pit in one would be in all), so that each can be dug: only where the
map's MAC, RAB and MAD have one writer (`clone_owner`: all stock or OWNER's, or all one other step of ours, the EDF4.1 /
EDF5 maps); the three are then written under it together. OWNER's go away whole on removal; another step's are written
back uncloned (map_clone.unclone: its MAC and RAB byte for byte), its next install sees its own files. Elsewhere such a
block stays one shared model and is not dug (a note says so). A block that draws nothing (pylib/block_visibility.py: an
invisible wall) is neither cloned nor dug.

The switch is MapUnderlay in the plugin's ini (tools/config_keys.py; 0 = off): off, `remove` runs instead.

  python tools/make_map_underlay.py [game dir]            write / refresh
  python tools/make_map_underlay.py [game dir] --remove   take the bodies away again
  python tools/make_map_underlay.py [game dir] --check    build every map in memory, verify and report (writes nothing;
                                                          a table: time, samples, memory, gap to the ground)
  --maps A,B   only these maps (with --check)
"""
from __future__ import annotations

from concurrent.futures import ProcessPoolExecutor, as_completed
import multiprocessing
import math
import os
import re
import struct
import sys
import time
from typing import Any, Callable, Iterator

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import bigmap  # noqa: E402
import block_visibility  # noqa: E402
import cpk  # noqa: E402
import crilayla  # noqa: E402
import gamedir  # noqa: E402
from i18n import tr  # noqa: E402
import ledger  # noqa: E402
import map_clone  # noqa: E402
import map_retile  # noqa: E402,F401
import map_underlay  # noqa: E402
import maptexpool  # noqa: E402
import mdb  # noqa: E402
import model_workers  # noqa: E402

OWNER = 'mapunderlay'   # pylib/ledger.py OWNERS
ARCHIVES = ('Root.cpk', 'Chunk01.cpk', 'Chunk02.cpk')   # the archives with a MAP folder (no file is in two of them)
INI_KEY = 'MapUnderlay'
WORKERS = 8                  # processes at most
MAP_MEMORY = 1536 * 1024**2  # bytes one map's build takes at the peak (IG_BASE502, 79 MB of collision: 1.3 GB)


class Maps:
    """The map folder as the game sees it: Mods/MAP over the MAP folders of ARCHIVES (their tables read once)."""

    def __init__(self, root: str) -> None:
        self.root = root
        self.mods = os.path.join(root, 'Mods', 'MAP')
        self.stock: dict[str, tuple[cpk.Cpk, str]] = {}      # upper-case name -> (its archive, its name there)
        for archive in ARCHIVES:
            c = cpk.Cpk(os.path.join(root, archive))
            for _d, name in c.names('MAP'):
                if name.upper() in self.stock:
                    raise ValueError(f'MAP/{name} is in {archive} and in {self.stock[name.upper()][0].path}')
                self.stock[name.upper()] = (c, name)

    def _entry(self, name: str) -> tuple[cpk.Cpk, dict] | None:
        got = self.stock.get(name.upper())
        return None if got is None else (got[0], got[0].index[('MAP', got[1])])

    def read_stock(self, name: str) -> bytes | None:
        got = self._entry(name)
        if got is None:
            return None
        c, e = got
        with open(c.path, 'rb') as h:
            h.seek(c.base + int(e['FileOffset']))
            data = h.read(int(e['FileSize']))
        return crilayla.decompress(data) if int(e['ExtractSize']) != int(e['FileSize']) else data

    def read(self, name: str) -> bytes | None:
        """Mods/MAP's file, else the stock one; a model archive as its writer made it (the texture pool, which runs
        after this step, may have rewritten it: the clone pass and block_visibility read the original)."""
        path = os.path.join(self.mods, name)
        if os.path.isfile(path):
            if name.upper().endswith('.RAB'):
                return maptexpool.read_original(self.root, path)
            with open(path, 'rb') as f:
                return f.read()
        return self.read_stock(name)

    def size(self, name: str) -> int:
        """The MAD's size (bytes; the biggest maps take longest, so they go first)."""
        path = os.path.join(self.mods, f'{name}.MAD')
        if os.path.isfile(path):
            return os.path.getsize(path)
        got = self._entry(f'{name}.MAD')
        return int(got[1]['ExtractSize']) if got else 0

    def names(self) -> list[str]:
        """Every map with a MAD (upper-case stems), stock and Mods."""
        out = {n[:-4] for n in self.stock if n.endswith('.MAD')}
        if os.path.isdir(self.mods):
            out |= {n.upper()[:-4] for n in os.listdir(self.mods) if n.upper().endswith('.MAD')}
        return sorted(out)


def havok2020(mad: bytes) -> bool:
    """The MAD's collision.hkt is a Havok 2020 tagfile (TAG0 whose first section is SDKV 20200100), the format
    map_underlay reads and writes. EDF5's maps are TAG0 too, of SDK 2015 (SDKV 20150100: other type sections, TSTR /
    TNAM / FSTR / TBOD); EDF4.1's are 2014 packfiles."""
    hkt = bigmap.Marc.parse(mad).get('collision.hkt')
    return hkt[4:8] == b'TAG0' and hkt[12:16] == b'SDKV' and hkt[16:24] == b'20200100'


def _basis(led: ledger.Ledger, rel: str) -> tuple[str | None, str]:
    """(whose name the result is written under, why not): OWNER for the stock file, the one other owner for a file of
    ours, None (with the reason) for a file not to be touched."""
    if not os.path.exists(led.disk(rel)):
        return OWNER, ''
    owners = led.owners(rel)
    if not owners:
        return None, tr('Mods 里是别的 MOD 的文件（安装记录里没有）', 'another mod\'s file in Mods (not in the install ledger)')
    if led.changed(rel):
        return None, tr('写入后被改过（别的 MOD？）', 'changed since it was written (another mod?)')
    others = [o for o in owners if o != OWNER]
    if not others:
        return OWNER, ''
    if len(others) > 1 or ledger.LEGACY in others:
        return None, tr(f"有多个写入者：{', '.join(others)}", f"more than one writer: {', '.join(others)}")
    return others[0], ''


def _yaw_cs(rot: tuple) -> tuple[float, float]:
    a = math.radians(rot[1])
    return math.cos(a), math.sin(a)


def _tilted(rot: tuple) -> bool:
    return abs(rot[0]) > 1e-4 or abs(rot[2]) > 1e-4


def _footprint(lo: tuple, hi: tuple, pos: tuple, rot: tuple) -> tuple[float, float, float, float, float, float]:
    """(cx, cz, hx, hz, cos, sin) of a model box's XZ footprint placed by a record (yaw as the map loader; a tilted one:
    the bounding sphere's AABB). The copy of make_destruct_data.footprint (grow 0) the underlay needs: that tool is not
    imported here."""
    if _tilted(rot):
        cc = [(lo[a] + hi[a]) / 2 for a in range(3)]
        r = math.dist(lo, hi) / 2 + math.hypot(*cc)
        return pos[0], pos[2], r, r, 1.0, 0.0
    c, s = _yaw_cs(rot)
    ux, uz = (lo[0] + hi[0]) / 2, (lo[2] + hi[2]) / 2
    return (c * ux + s * uz + pos[0], -s * ux + c * uz + pos[2], (hi[0] - lo[0]) / 2, (hi[2] - lo[2]) / 2, c, s)


def _mdb_aabb(data: bytes) -> tuple[tuple, tuple] | None:
    """Model-space AABB of an MDB's vertices (rigid meshes moved by their object's bone bind matrix): the copy of
    make_destruct_data.mdb_aabb."""
    import numpy as np
    import mdb
    md = mdb.mdb_read(data)
    world = mdb.bind_world(md)
    lo, hi = np.full(3, np.inf), np.full(3, -np.inf)
    fmts = {1: ('<f4', 4), 4: ('<f4', 3), 7: ('<f2', 4)}
    for ob in md.objects:
        for me in ob.meshes:
            e = next((x for x in me.elems if x.name.lower() == 'position' and x.channel == 0), None)
            if e is None or e.fmt not in fmts or not me.nverts:
                continue
            dt, n = fmts[e.fmt]
            raw = np.frombuffer(me.vdata, np.uint8).reshape(me.nverts, me.vsize)
            pts = raw[:, e.offset:e.offset + np.dtype(dt).itemsize * n].copy().view(dt).reshape(me.nverts, n)
            pts = pts[:, :3].astype(np.float64)
            if not me.flags[1] and 0 <= ob.bone < len(world):
                m = np.asarray(world[ob.bone], dtype=np.float64).reshape(4, 4)
                pts = pts @ m[:3, :3] + m[3, :3]
            lo = np.minimum(lo, pts.min(axis=0))
            hi = np.maximum(hi, pts.max(axis=0))
    if not np.isfinite(lo).all():
        return None
    return tuple(float(x) for x in lo), tuple(float(x) for x in hi)


def _mapo_models(mo, i: int) -> list[str]:  # noqa: ANN001
    """Model names a mapo entry gives record `i`: its part structs' main mdb (else their _hk mdb), and its +0x10 mdb
    (the copy of make_destruct_data.mapo_models)."""
    raw = mo.raw
    out = []
    e = mo.ent_off + i * bigmap.ENT
    rel, cnt = struct.unpack_from('<ii', raw, e + 4)
    if rel and cnt > 0:
        a = e + rel
        if not 0 <= a <= len(raw) - 4 * cnt:
            raise ValueError(f'mapo entry {i}: part list outside the file')
        for j in range(cnt):
            at = a + 4 * j
            so = at + struct.unpack_from('<i', raw, at)[0]
            if not 0 <= so <= len(raw) - 0x3C:
                raise ValueError(f'mapo entry {i}: part {j} outside the file')
            for fo in (0x20, 0x14):
                v = struct.unpack_from('<i', raw, so + fo)[0]
                if v and so + v >= mo.pool_off:
                    name = bigmap._wstr(raw, so + v)
                    if name.lower().endswith('.mdb'):
                        out.append(name.lower())
                        break
    n = mo.ent_str(i, 0x10)
    if n and n.lower().endswith('.mdb'):
        out.append(n.lower())
    return out


def basements(maps: Maps, name: str, mac: bytes, lookup: map_underlay.MapLookup) -> None:
    """Fills `lookup.basements` / `notes`: the world XZ footprints of the buildings with a basement, i.e. the mapb
    records that are not terrain (type 3), not a destructible prop (map_underlay.PROP_TYPES: a tree group's trunks reach
    under its origin, its box is no basement) and not far-only whose model's AABB (the mapo's part models, else the def's own
    mdb, from the map's RAB) reaches more than map_underlay.BASEMENT_DEPTH under the placement's origin. Their quads keep
    CITY_CLEAR under the ground (the MAD's bodies do not show what is under a building). A model missing from the RAB is a
    broken install: one note line each, and that building is not counted."""
    import mdb
    mac_m = bigmap.Marc.parse(mac)
    mb = bigmap.MapB(mac_m.get('map.mapb'))
    mo = bigmap.MapO(mac_m.get('map.mapo'))
    rab_raw = maps.read(f'{name}.RAB')
    if rab_raw is None:
        lookup.notes.append(f'{name}.RAB is missing: no basement footprints')
        return
    files = {f.name.lower(): f for f in mdb.rab_read(rab_raw).files}
    cache: dict[str, tuple | None] = {}

    def aabb_of(model: str) -> tuple | None:
        if model not in cache:
            f = files.get(model)
            if f is None:
                lookup.notes.append(f'{model} is missing from {name}.RAB: a building with it is not counted')
                cache[model] = None
            else:
                cache[model] = _mdb_aabb(f.data)
        return cache[model]
    for i in range(mb.rec_n):
        at = mb.rec_off + i * bigmap.REC
        if struct.unpack_from('<i', mb.raw, at + map_underlay.FAR_ONLY)[0]:
            continue
        k = mb.def_index(i)
        stem, _, ext = mb.def_name(k).lower().rpartition('.')
        if mb.def_type(k) == 3 or mb.def_type(k) in map_underlay.PROP_TYPES or ext == 'efs':
            continue
        models = _mapo_models(mo, i) or [stem + '.mdb']
        got = [b for b in (aabb_of(m) for m in models) if b is not None]
        if not got:
            continue
        lo = tuple(min(b[0][a] for b in got) for a in range(3))
        hi = tuple(max(b[1][a] for b in got) for a in range(3))
        if lo[1] >= -map_underlay.BASEMENT_DEPTH:
            continue
        rot = struct.unpack_from('<3f', mb.raw, at + 0x10)
        lookup.basements.append(_footprint(lo, hi, mb.pos(i), rot))


def clone_owner(led: ledger.Ledger, name: str) -> str | None:
    """Whose name the clone pass writes the map's MAC, RAB and MAD under: their one writer (OWNER for stock files or
    ours, or the one other step of ours that wrote all three); None when they differ or one is not to be touched. The
    clone pass changes the three together, and `remove` takes them back whole (OWNER's) or uncloned (another step's)."""
    got = {_basis(led, f'MAP/{name}.{ext}')[0] for ext in ('MAC', 'RAB', 'MAD')}
    return got.pop() if len(got) == 1 and None not in got else None


def clonable(led: ledger.Ledger, name: str) -> bool:
    return clone_owner(led, name) is not None


def build_map(maps: Maps, name: str, stats: bool = False,
              clone: bool | None = None) -> tuple[bytes, bytes, map_underlay.Report] | tuple[None, str, None]:
    """(MAD before the underlay, underlaid MAD, report), or (None, why not, None). `clone` (None: `clonable` by the
    game's ledger): first make each city ground block placed several times one model per placement (pylib/map_clone.py;
    the MAC / RAB it changed in `report.files`, the MAD it changed is the first of the three)."""
    mad = maps.read(f'{name}.MAD')
    mac = maps.read(f'{name}.MAC')
    if mad is None or mac is None:
        return None, tr('没有 MAC / MAD', 'no MAC / MAD'), None
    if not havok2020(mad):
        return None, tr('碰撞是旧版 Havok 格式（插件载入时转换）', 'its collision is an older Havok format (the plugin migrates it at load)'), None
    if clone is None:
        clone = clonable(ledger.Ledger(maps.root), name)
    notes: list[str] = []
    blocks = map_underlay.MapLookup.from_mac(mac).blocks
    rab = maps.read(f'{name}.RAB') if blocks else None
    if blocks and rab is None:
        notes.append(f'{name}.RAB is missing: blocks placed several times not cloned')
    # a block that draws nothing (an invisible wall) is not ground: neither cloned nor dug
    hidden = block_visibility.invisible(mdb.rab_read(rab), blocks) if rab is not None else set()
    if clone and rab is not None:
        bad = map_clone.problems(mac, rab, mad)
        if bad:
            return None, tr(f'MAC / RAB / MAD 的克隆块对不上：{bad[0]}', f'the clones of MAC / RAB / MAD disagree: {bad[0]}'), None
    # a block whose placements all turn out to have no quad lying CLEAR (a bridge, a crane rail: not ground) is not
    # dug: its clones would cost RAB bytes and GPU memory for nothing, so it is built again left as one model
    keep = set(hidden)
    while True:
        files: dict[str, bytes] = {}
        cloned = map_clone.Report()
        mac_c, mad_c = mac, mad
        if clone and rab is not None:
            mac2, rab2, mad_c, cloned = map_clone.clone(mac, rab, mad, keep)
            if mac2 != mac:
                files = {'MAC': mac2, 'RAB': rab2}
                mac_c = mac2
        lookup = map_underlay.MapLookup.from_mac(mac_c)
        lookup.refused.update(dict.fromkeys(hidden, block_visibility.REASON))
        lookup.notes += notes + cloned.notes
        if lookup.blocks:
            basements(maps, name, mac_c, lookup)
        out, rep = map_underlay.build(mad_c, lookup, stats)
        idle = {b for b, k in cloned.clones.items()
                if all(lookup.refused.get(m) == map_underlay.NO_CLEAR
                       for m in (b, *(map_clone.clone_name(b, j) for j in range(1, k + 1))))}
        if not idle:
            break
        keep |= idle
    rep.files, rep.clones, rep.clone_bytes = files, cloned.clones, sum(cloned.added_bytes.values())
    return mad_c, out, rep


def retile_problems(mad: bytes, out: bytes, rep: map_underlay.Report) -> list[str]:
    """What the retile of a city block's ground may not have changed (map_retile.compare: XZ coverage within 0.1 %, the
    area of every material value, every instance inside one cell), for the blocks of `rep` that were retiled; and the
    invariant of the field: a city block has quads lying CLEAR on its ground if and only if every collision mesh body of
    it in `out` is a compound of cells (the run time closes a pit's cells there; a field on a ground it cannot close would
    sink the render and leave the collision)."""
    pieces = [p for p in rep.pieces if p.city_quads or p.clear_quads]
    models = {p.model for p in pieces}
    if not models:
        return []
    after = map_retile.body_stats(bigmap.Marc.parse(out).get('collision.hkt'), models)
    problems = []
    done = {p.model for p in rep.pieces if p.retiled}
    if done:
        before = map_retile.body_stats(bigmap.Marc.parse(mad).get('collision.hkt'), done)
        problems += map_retile.compare(before, {k: v for k, v in after.items() if k.split('.', 1)[0].lower() in done})
    for p in pieces:
        mine = [st for n, st in after.items() if n.split('.', 1)[0].lower() == p.model]
        tiled = bool(mine) and all(st.kind == 'compound' and st.tiled for st in mine)
        if p.clear_quads > 0 and not tiled:
            problems.append(f'{p.model}: {p.clear_quads} CLEAR quads but its ground is not a compound of cells')
        if p.clear_quads == 0 and tiled:
            problems.append(f'{p.model}: its ground is cut into cells but no quad lies CLEAR under it')
        if p.dug != (p.clear_quads > 0):
            problems.append(f'{p.model}: dug={p.dug} but {p.clear_quads} CLEAR quads')
    return problems


_MAPS: dict[str, Maps] = {}


def _job(root: str, name: str, clone: bool, check: bool) -> tuple[str, float, Any, Any, Any]:
    """One map in a worker: (name, seconds, why not | None, the report, the new MAD (install: only when it changed) or
    (problems, stats) (check)). `clone` is decided by the caller from the ledger it holds (clonable): a worker never
    opens Mods/.edf6vc_files.json, since install saves it (atomic_write: os.replace) while the workers run, and a
    replace over a file another process has open fails with WinError 5 (2026-12-01, a first install's ledger save)."""
    started = time.perf_counter()
    maps = _MAPS.get(root) or _MAPS.setdefault(root, Maps(root))
    mad, out, rep = build_map(maps, name, stats=check, clone=clone)
    if mad is None:
        return name, time.perf_counter() - started, out, None, None
    if check:
        problems, stats = map_underlay.verify(out)
        problems += retile_problems(mad, out, rep)
        return name, time.perf_counter() - started, None, rep, (problems, stats)
    return name, time.perf_counter() - started, None, rep, (out if out != mad or rep.files else None)


def workers(jobs: int) -> int:
    """Processes for `jobs` maps: one a core, MAP_MEMORY each of the memory free now (2 GiB kept), at most WORKERS."""
    return model_workers.workers_for((os.cpu_count() or 1) * 2, model_workers.available_memory(), min(WORKERS, jobs),
                                     MAP_MEMORY)


def _each(root: str, clones: dict[str, bool], check: bool) -> Iterator[tuple[str, float, Any, Any, Any]]:
    """`_job` of every map of `clones` (map name -> whether its clone pass runs), the biggest first, as they finish
    (one process: here, one by one)."""
    maps = _MAPS.get(root) or _MAPS.setdefault(root, Maps(root))
    names = sorted(clones, key=lambda n: -maps.size(n))
    count = workers(len(names))
    if count <= 1:
        for name in names:
            yield _job(root, name, clones[name], check)
        return
    print(tr(f'  使用 {count} 个进程（共 {len(names)} 张地图）', f'  {count} processes ({len(names)} maps)'), flush=True)
    with model_workers._one_blas_thread(), ProcessPoolExecutor(
            max_workers=count, mp_context=multiprocessing.get_context('spawn')) as pool:
        pending = [pool.submit(_job, root, name, clones[name], check) for name in names]
        try:
            for future in as_completed(pending):
                yield future.result()
        except BaseException:
            for future in pending:
                future.cancel()
            raise


def _put(led: ledger.Ledger, cache: Any, owner: str, rel: str, data: bytes) -> str:
    """led.put, and a build-cache group's recorded output (the big map's MAD) amended to the bytes left: its next
    install sees its outputs current instead of generating them all again."""
    path = led.put(owner, rel, data)
    if cache is not None and cache.amend(owner, rel, data):
        cache.save()
    return path


def install(root: str, say: Callable[[str], None] = print, cache: Any = None) -> tuple[list[str], list[tuple[str, str]]]:
    """Every map underlaid (see the module doc); (paths written, [(map, why not)]). OWNER's files no map needs any more
    are released. `cache`: the installer's pylib/buildcache.Cache."""
    led = ledger.Ledger(root)
    maps = Maps(root)
    written: list[str] = []
    skipped: list[tuple[str, str]] = []
    wanted: set[str] = set()
    owner_of: dict[str, str] = {}
    for name in maps.names():
        owner, why = _basis(led, f'MAP/{name}.MAD')
        if owner is None:
            skipped.append((name, why))
        else:
            owner_of[name] = owner
    for name, seconds, why, rep, out in _each(root, {name: clonable(led, name) for name in owner_of}, False):
        rel, owner = f'MAP/{name}.MAD', owner_of[name]
        if why is not None:
            skipped.append((name, why))
            continue
        for line in [p for p in rep.pieces if p.note]:
            say(f'  {name} {line.model}: {line.note}')
        for ext, data in rep.files.items():          # the clone pass (only when all three files are `owner`'s to write)
            other = f'MAP/{name}.{ext}'
            written.append(_put(led, cache, owner, other, data))
            if owner == OWNER:
                wanted.add(ledger.key(other))
        for ext in ('MAC', 'RAB'):                   # cloned by an earlier install: still ours
            other = f'MAP/{name}.{ext}'
            if not rep.files and OWNER in led.owners(other):
                wanted.add(ledger.key(other))
        if rep.clones:
            say(tr(f'  {name}：{len(rep.clones)} 种多处摆放的地面块拆成每处一个模型，共 {sum(rep.clones.values())} 个克隆'
                   f'（RAB 增加 {rep.clone_bytes / 1024**2:.1f} MiB）',
                   f'  {name}: {len(rep.clones)} ground blocks placed several times made one model per placement, '
                   f'{sum(rep.clones.values())} clones (+{rep.clone_bytes / 1024**2:.1f} MiB of RAB)'))
        if rep.already:
            if owner == OWNER:
                wanted.add(ledger.key(rel))
            continue
        if out is None:                     # no FMB ground
            continue
        say(tr(f'  {name}：碰撞体 {rep.bodies_before} → {rep.bodies_after}，托底高度场 {rep.samples} 个采样点'
               f'（约 {rep.memory // 1024} KiB，{seconds:.1f} 秒）',
               f'  {name}: bodies {rep.bodies_before} -> {rep.bodies_after}, underlay height fields of {rep.samples} '
               f'samples (about {rep.memory // 1024} KiB, {seconds:.1f} s)'))
        written.append(_put(led, cache, owner, rel, out))
        if owner == OWNER:
            wanted.add(ledger.key(rel))
    led.release(OWNER, sorted(set(led.owned_by(OWNER)) - wanted))
    return written, skipped


def remove(root: str, cache: Any = None) -> tuple[list[str], list[str]]:
    """OWNER's stock copies deleted; the maps of our other steps written back without the bodies and the clones (still
    theirs: map_clone.unclone gives their MAC and RAB back byte for byte; a city block retiled stays cut into cells).
    (deleted, kept): kept = OWNER's files someone changed since."""
    led = ledger.Ledger(root)
    mods = os.path.join(root, 'Mods', 'MAP')
    for fn in sorted(os.listdir(mods)) if os.path.isdir(mods) else ():
        if not fn.upper().endswith('.MAD'):
            continue
        rel = f'MAP/{fn}'
        owners = led.owners(rel)
        if len(owners) != 1 or owners[0] in (OWNER, ledger.LEGACY) or led.changed(rel):
            continue
        with open(led.disk(rel), 'rb') as f:
            mad = f.read()
        if not havok2020(mad):
            continue
        out = map_underlay.strip(mad) if map_underlay.underlaid(mad) else mad
        name = fn[:-4].upper()
        if clone_owner(led, name) == owners[0]:     # its MAC and RAB are that step's too, in Mods
            with open(led.disk(f'MAP/{name}.MAC'), 'rb') as f:
                mac = f.read()
            if map_clone.cloned(mac):
                rab = maptexpool.read_original(root, led.disk(f'MAP/{name}.RAB'))
                mac, rab, out = map_clone.unclone(mac, rab, out)
                _put(led, cache, owners[0], f'MAP/{name}.MAC', mac)
                _put(led, cache, owners[0], f'MAP/{name}.RAB', rab)
        if out != mad:
            _put(led, cache, owners[0], rel, out)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)


def wanted(ini_text: str) -> bool:
    """INI_KEY in [VehicleCrew] (any case, the first one) of the ini's text: on unless it is 0 (absent: the shipped
    default, on)."""
    section = ''
    for line in ini_text.lstrip('﻿').splitlines():
        s = line.strip()
        if s.startswith('[') and s.endswith(']'):
            section = s[1:-1].strip()
            continue
        m = re.match(r'([A-Za-z0-9_]+)\s*=\s*([^;]*)', s)
        if m and section.lower() == 'vehiclecrew' and m.group(1).lower() == INI_KEY.lower():
            try:
                return int(m.group(2).strip(), 0) != 0
            except ValueError:
                return True
    return True


def run(root: str, on: bool, cache: Any = None) -> None:
    """The installer's step (after every other writer of Mods/MAP, after the build cache has recorded their outputs)."""
    if not on:
        deleted, kept = remove(root, cache)
        for path in deleted:
            print(tr('删除', 'Deleting'), path)
        for path in kept:
            print(tr('保留（之后被别的工具改过）', 'Kept (changed by another tool since)'), path)
        return
    print(tr('给各地图的地面加托底高度场（地面之下再兜一层碰撞面，防止物体穿过地面掉出地图；'
             '只读 Chunk02.cpk 与 Mods/MAP，已是当前版本的跳过）……',
             'Adding an underlay height field under every map\'s ground (a second collision surface just under the ground, '
             'so that nothing pushed through the ground falls out of the map; reading Chunk02.cpk and Mods/MAP only, '
             'maps already current skipped)...'), flush=True)
    written, skipped = install(root, cache=cache)
    for path in written:
        print(tr('写入', 'Writing'), path)
    for name, why in skipped:
        print(tr('  跳过', '  Skipped'), name, why)


def check(root: str, only: list[str] | None = None, verbose: bool = False) -> int:
    """Builds every map in memory (`only`: those), verifies the result, prints a table (and with `verbose` each map's
    report); writes nothing. 1 on a problem."""
    started = time.perf_counter()
    names = only or Maps(root).names()
    led = ledger.Ledger(root)
    rows, bad, skipped = [], 0, []
    for name, seconds, why, rep, got in _each(root, {name: clonable(led, name) for name in names}, True):
        if why is not None:
            skipped.append(f'{name}: {why}')
            continue
        problems, stats = got
        g = rep.gap_stats()
        above = sum(p.above for p in rep.pieces)
        rows.append((name, seconds, rep.samples, rep.spacing, stats['memory'], g, above, problems, rep))
        bad += bool(problems) or above > 0
        print(f'  {name} {seconds:.1f} s', flush=True)
    print(f'{"map":<24}{"s":>7}{"pieces":>7}{"samples":>10}{"from m":>8}{"KiB":>7}{"p50 m":>8}{"p95 m":>8}'
          f'{"max m":>8}{"<=10cm":>8}{"above":>6}{"CLEAR q":>9}{"3 m q":>9}{"retiled":>8}{"cells":>7}')
    for name, seconds, samples, spacing, memory, g, above, problems, rep in sorted(rows):
        gs = (f'{g["p50"]:>8.3f}{g["p95"]:>8.3f}{g["max"]:>8.1f}{g["within10cm"]:>8.0%}' if g else f'{"-":>32}')
        print(f'{name:<24}{seconds:>7.1f}{len([p for p in rep.pieces if p.samples]):>7}{samples:>10}{spacing:>8.3g}'
              f'{memory // 1024:>7}{gs}{above:>6}'
              f'{sum(p.clear_quads for p in rep.pieces):>9}{sum(p.city_quads for p in rep.pieces):>9}'
              f'{sum(p.retiled for p in rep.pieces):>8}{sum(p.cells for p in rep.pieces):>7}')
        for p in rep.pieces:
            if p.retiled or p.clear_quads:
                print(f'    {p.model}: CLEAR quads {p.clear_quads}, {map_underlay.CITY_CLEAR:g} m quads {p.city_quads} '
                      f'(under basements {p.basement_quads}, ground does not cover {p.uncovered_quads}, '
                      f'collision under the ground {p.buried_quads}), retiled bodies {p.retiled}, cells {p.cells}, '
                      f'meshes {p.instances}')
        for n in rep.notes[:10]:
            print('    note', n)
        for p in problems[:20]:
            print('  PROBLEM', p)
        if verbose:
            for line in rep.lines():
                print('    ' + line)
    for line in skipped:
        print('skipped', line)
    total = sum(r[1] for r in rows)
    print(f'{len(rows)} maps, {total:.0f} s of work, {time.perf_counter() - started:.0f} s wall')
    return 1 if bad else 0


def main(argv: list[str]) -> int:
    args = [a for a in argv if not a.startswith('--')]
    root = args[0] if args else gamedir.find_or_dev()
    if '--check' in argv:
        only = next((a.split('=', 1)[1].split(',') for a in argv if a.startswith('--maps=')), None)
        return check(root, only, '--verbose' in argv)
    run(root, '--remove' not in argv)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
