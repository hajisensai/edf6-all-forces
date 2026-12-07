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
  --jobs=N     the cores the maps take at most (processes and their threads; default: every core a game leaves)
"""
from __future__ import annotations

from concurrent.futures import FIRST_COMPLETED, Future, ProcessPoolExecutor, wait
import contextlib
import multiprocessing
import math
import os
import re
import struct
import sys
import time
from typing import Any, Callable, Iterator, NamedTuple

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import bigmap  # noqa: E402
import block_visibility  # noqa: E402
import cpk  # noqa: E402
import crilayla  # noqa: E402
import gamedir  # noqa: E402
from i18n import tr  # noqa: E402
import ledger  # noqa: E402
import mapcache  # noqa: E402
import map_clone  # noqa: E402
import map_retile  # noqa: E402,F401
import map_underlay  # noqa: E402
import maptexpool  # noqa: E402
import mdb  # noqa: E402
import mdb_bounds  # noqa: E402
import model_workers  # noqa: E402
from modfiles import sha256  # noqa: E402
import procpriority  # noqa: E402

OWNER = 'mapunderlay'   # pylib/ledger.py OWNERS
ARCHIVES = ('Root.cpk', 'Chunk01.cpk', 'Chunk02.cpk')   # the archives with a MAP folder (no file is in two of them)
INI_KEY = 'MapUnderlay'
WORKERS = 12                 # processes at most
JOBS: int | None = None      # `--jobs=N`: the cores the maps take at most (processes and their threads), else `workers`'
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

    def read(self, name: str, stock: bool = False) -> bytes | None:
        """Mods/MAP's file, else the stock one; a model archive as its writer made it (the texture pool, which runs
        after this step, may have rewritten it: the clone pass and block_visibility read the original). `stock`: the
        stock file whatever Mods holds (`stock_basis`)."""
        path = os.path.join(self.mods, name)
        if stock:
            return self.read_stock(name)
        if os.path.isfile(path):
            if name.upper().endswith('.RAB'):
                return maptexpool.read_original(self.root, path)
            with open(path, 'rb') as f:
                return f.read()
        return self.read_stock(name)

    def digest(self, name: str, stock: bool = False) -> Any:
        """The SHA-256 of what `read` gives, when it is known without its bytes, else mapcache.UNKNOWN: a Mods file
        whose hash this process holds as the file is now (pylib/ledger.py disk_sha: the caller's, `Spec.known`); a Mods
        model archive's original (modfiles.sha256_file answers it from the texture pool's manifest, no restore); a
        stock file's, remembered under its archive's identity (mapcache.stock_sha; read and hashed once per archive)."""
        path = os.path.join(self.mods, name)
        if not stock and os.path.isfile(path):
            known, sha = ledger.known_sha(os.path.dirname(self.mods), path)
            if known:
                return sha
            return ledger.disk_sha(os.path.dirname(self.mods), path) if name.upper().endswith('.RAB')                 else mapcache.UNKNOWN
        got = self._entry(name)
        if got is None:
            return None
        c, e = got
        return mapcache.stock_sha(c.path, f'MAP/{name}', [c.base + int(e['FileOffset']), int(e['FileSize']),
                                                          int(e['ExtractSize'])], lambda: self.read_stock(name))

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
    ours, None (with the reason) for a file not to be touched. Which files are ours is Ledger.state's: bytes no
    writer of ours ever wrote there are refused (the installer reports them); an earlier product of ours (STALE) is
    rebuilt as one of ours."""
    state = led.state(rel)
    if state == ledger.ABSENT:
        return OWNER, ''
    if state == ledger.FOREIGN:
        led.refuse(OWNER, rel)
        return None, tr('Mods 里是来源不明的文件（本项目的工具从没写过这些字节）',
                        'a file of unknown origin in Mods (bytes no tool of ours ever wrote there)')
    owners = led.owners(rel)
    if not owners:   # an earlier product of ours no entry holds
        writers = sorted(led.history(rel))
        if writers in ([OWNER], []):
            # a stock copy of ours, or a MAD our underlay marks as ours (ledger.marked) that no writer recorded:
            # rebuilt from the stock bytes (stock_basis); a map with no stock files has no build (swept at the end)
            return OWNER, ''
        return None, tr(f"{'、'.join(writers)} 早先写的旧文件，已不在安装记录里（安装结束时清理）",
                        f"an earlier file of {', '.join(writers)} no longer in the ledger (swept at the end)")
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


def basements(name: str, mac: bytes, rab_raw: bytes | None, lookup: map_underlay.MapLookup) -> None:
    """Fills `lookup.basements` / `notes`: the world XZ footprints of the buildings with a basement, i.e. the mapb
    records that are not terrain (type 3), not a destructible prop (map_underlay.PROP_TYPES: a tree group's trunks reach
    under its origin, its box is no basement) and not far-only whose model's AABB (the mapo's part models, else the def's own
    mdb, from the map's RAB) reaches more than map_underlay.BASEMENT_DEPTH under the placement's origin. Their quads keep
    CITY_CLEAR under the ground (the MAD's bodies do not show what is under a building). A model missing from the RAB is a
    broken install: one note line each, and that building is not counted. `rab_raw`: the map's RAB as `Maps.read` gives
    it (read once per map: a pooled one is restored, which takes seconds), None when there is none."""
    import mdb
    mac_m = bigmap.Marc.parse(mac)
    mb = bigmap.MapB(mac_m.get('map.mapb'))
    mo = bigmap.MapO(mac_m.get('map.mapo'))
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
                cache[model] = mdb_bounds.aabb_stored(f.stored)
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


def _idle(clones: dict[str, int], lookup: map_underlay.MapLookup | dict[str, str]) -> set[str]:
    """The cloned blocks none of whose models (the block, its clones) is dug: every one refused for NO_CLEAR (in
    `lookup.refused`, or the refusals given)."""
    refused = lookup if isinstance(lookup, dict) else lookup.refused
    return {b for b, k in clones.items()
            if all(refused.get(m) == map_underlay.NO_CLEAR
                   for m in (b, *(map_clone.clone_name(b, j) for j in range(1, k + 1))))}


def build_map(maps: Maps, name: str, stats: bool = False, clone: bool | None = None,
              read: Callable[[str], bytes | None] | None = None, stock: tuple[str, ...] | None = None
              ) -> tuple[bytes, bytes, map_underlay.Report] | tuple[None, str, None]:
    """(MAD before the underlay, underlaid MAD, report), or (None, why not, None). `clone` (None: `clonable` by the
    game's ledger): first make each city ground block placed several times one model per placement (pylib/map_clone.py;
    the MAC / RAB it changed in `report.files`, the MAD it changed is the first of the three). `read`: how the map's
    files are read (default `maps.read`; install: `stock_basis`'s)."""
    read = read or maps.read
    mad = read(f'{name}.MAD')
    mac = read(f'{name}.MAC')
    if mad is None or mac is None:
        return None, tr('没有 MAC / MAD', 'no MAC / MAD'), None
    if not havok2020(mad):
        return None, tr('碰撞是旧版 Havok 格式（插件载入时转换）', 'its collision is an older Havok format (the plugin migrates it at load)'), None
    if clone is None:
        clone = clonable(ledger.Ledger(maps.root), name)
    # The stock-only conversion writes all three map files together under this installer owner,
    # so uninstall restores the native building and its archives together.
    import building_split
    split = bool(clone and building_split.candidates(bigmap.MapB(bigmap.Marc.parse(mac).get('map.mapb'))))
    if split:
        basis = stock if stock is not None else stock_basis(ledger.Ledger(maps.root), name)
        split = set(basis) == {'MAC', 'MAD', 'RAB'}
    needs_rab = split or map_underlay.MapLookup.from_mac(mac).blocks
    archive = read(f'{name}.RAB') if needs_rab else None
    original = mac
    if split and archive is not None:
        mac, archive, mad = building_split.convert(mac, archive, mad)
    with map_underlay.decoded():
        baseline, output, report = _build_map(name, mad, mac, archive, stats, clone)
    if baseline is not None and original != mac:
        report.files.setdefault('MAC', mac)
        report.files.setdefault('RAB', archive)
    return baseline, output, report


def _build_map(name: str, mad: bytes, mac: bytes, rab: bytes | None, stats: bool,
               clone: bool) -> tuple[bytes, bytes, map_underlay.Report] | tuple[None, str, None]:
    notes: list[str] = []
    blocks = map_underlay.MapLookup.from_mac(mac).blocks
    if blocks and rab is None:
        notes.append(f'{name}.RAB is missing: blocks placed several times not cloned')
    # a block that draws nothing (an invisible wall) is not ground: neither cloned nor dug
    hidden = block_visibility.invisible(mdb.rab_read(rab), blocks) if rab is not None else set()
    if clone and rab is not None:
        bad = map_clone.problems(mac, rab, mad)
        if bad:
            return None, tr(f'MAC / RAB / MAD 的克隆块对不上：{bad[0]}', f'the clones of MAC / RAB / MAD disagree: {bad[0]}'), None
    # a block whose placements all have no quad lying CLEAR (a bridge, a crane rail: not ground) is not dug: its clones
    # would cost RAB bytes and GPU memory for nothing, so it is left as one model. map_underlay.screen finds them (and
    # the single blocks so) on the MAD cloned whole, before anything is built: one build. One that finds an idle block
    # all the same (the screen's surfaces against the retiled, cut ground's: a vertex moved by the mesh codec's step)
    # is not kept: it stops once the blocks it refuses are known, and the map is cloned and built again without it.
    keep = set(hidden)
    grounds = map_underlay.ground_blocks(mad, map_underlay.MapLookup.from_mac(mac)) if clone and rab is not None else None
    screened: set[str] | None = None
    rebuilt = 0
    while True:
        files: dict[str, bytes] = {}
        cloned = map_clone.Report()
        mac_c, mad_c = mac, mad
        if clone and rab is not None:
            mac2, _rab, mad_c, cloned = map_clone.clone(mac, rab, mad, keep, grounds, rab_out=False)
            if mac2 != mac:
                files = {'MAC': mac2}
                mac_c = mac2
        lookup = map_underlay.MapLookup.from_mac(mac_c)
        lookup.refused.update(dict.fromkeys(hidden, block_visibility.REASON))
        lookup.notes += notes + cloned.notes
        if lookup.blocks:
            basements(name, mac_c, rab, lookup)
        clones = cloned.clones
        if screened is None:
            screened = map_underlay.screen(mad_c, lookup)
            idle = _idle(clones, {**lookup.refused, **dict.fromkeys(screened, map_underlay.NO_CLEAR)})
            if idle:
                keep |= idle
                continue
        lookup.refused.update({m: map_underlay.NO_CLEAR for m in sorted(screened) if lookup.diggable(m)})   # not a kept block
        out, rep = map_underlay.build(mad_c, lookup, stats, stop=lambda lk, c=clones: bool(_idle(c, lk)))
        idle = _idle(clones, lookup)
        if not idle:
            break
        keep |= idle
        rebuilt += 1
    if files:
        files['RAB'] = cloned.rab_bytes()
    rep.files, rep.clones, rep.clone_bytes = files, cloned.clones, sum(cloned.added_bytes.values())
    rep.rebuilds += rebuilt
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
        # its ground bodies: not its underlay body (a compound of one height field instance, map_underlay.wrap)
        mine = [st for n, st in after.items() if n.split('.', 1)[0].lower() == p.model and map_underlay.TAG not in n]
        tiled = bool(mine) and all(st.kind == 'compound' and st.tiled for st in mine)
        if p.clear_quads > 0 and not tiled:
            problems.append(f'{p.model}: {p.clear_quads} CLEAR quads but its ground is not a compound of cells')
        if p.clear_quads == 0 and tiled:
            problems.append(f'{p.model}: its ground is cut into cells but no quad lies CLEAR under it')
        if p.dug != (p.clear_quads > 0):
            problems.append(f'{p.model}: dug={p.dug} but {p.clear_quads} CLEAR quads')
    return problems


_MAPS: dict[str, Maps] = {}


def _maps(root: str) -> Maps:
    return _MAPS.get(root) or _MAPS.setdefault(root, Maps(root))


class Spec(NamedTuple):
    """How a map is built: `clone` (its clone pass runs: `clonable`, decided by the caller from the ledger it holds),
    `stock` (the extensions read from their stock bytes: `stock_basis`), `keep` (the memo keeps the result's bytes: the
    map's writer is another step of ours, which writes its map before the underlay anew every install; OWNER's result
    stays in Mods, the memo keeps its hash)."""
    clone: bool
    stock: tuple[str, ...] = ()
    keep: bool = False
    known: tuple = ()   # the caller's hashes of the map's Mods files as they are now (ledger.measured): not read again


def _mods_files(root: str, name: str) -> list[str]:
    return [os.path.join(root, 'Mods', 'MAP', f'{name}.{ext}') for ext in ('MAD', 'MAC', 'RAB')]


def stock_basis(led: ledger.Ledger, name: str) -> tuple[str, ...]:
    """The extensions of the map's files read from their stock bytes: OWNER's own files in Mods (an earlier install's
    result) are not the build's input, and neither are files Mods does not hold (read from stock either way: `Maps.read`
    falls back to them); not asking whether Mods holds them keeps the memo key (`stock`) the same whether an earlier
    install's file is there or was swept (2026-12-02: 65 maps built again after `sweep` removed their old underlay). Every install then builds a map from the same bytes (every other step of ours
    writes its maps anew before the underlay): the same result whatever an earlier install left (map_underlay.build of
    its own result is not always the same bytes: NW_HAIKYO602, 2026-12-01), and the same memo key (pylib/mapcache.py)."""
    return tuple(ext for ext in ('MAD', 'MAC', 'RAB') if _basis(led, f'MAP/{name}.{ext}')[0] == OWNER)


def _writes(root: str, name: str, outs: dict[str, tuple[str, Any]]) -> dict[str, bytes | None] | None:
    """The result's files (extension -> ('data', bytes) or ('sha', its sha256)) against Mods/MAP: extension -> the
    bytes to write, None where Mods holds them already; None when a file only known by its hash is not there."""
    got: dict[str, bytes | None] = {}
    for ext, (kind, value) in outs.items():
        disk = ledger.disk_sha(os.path.join(root, 'Mods'), os.path.join(root, 'Mods', 'MAP', f'{name}.{ext}'))
        if kind == 'data':
            got[ext] = None if disk == sha256(value) else value
        elif disk == value:
            got[ext] = None
        else:
            return None
    return got


SITE = 'site'   # _job's / _destruct_job's source of a result downloaded from the test site (pylib/prebuilt.py)


def report_json(rep: map_underlay.Report) -> dict[str, Any]:
    """What the install takes of a map's report (_commit's lines), in JSON: the test site's copy of it
    (pylib/prebuilt.py's map results are never pickles)."""
    return {'bodies_before': rep.bodies_before, 'bodies_after': rep.bodies_after, 'clones': dict(rep.clones),
            'clone_bytes': rep.clone_bytes, 'pieces': [[p.model, p.note, p.samples, p.memory] for p in rep.pieces]}


def report_from_json(value: Any) -> map_underlay.Report | None:
    """report_json undone (a Report holding only those fields); None when `value` is not one."""
    def count(v: Any) -> bool:
        return isinstance(v, int) and not isinstance(v, bool) and v >= 0
    try:
        got = value['rep']
        pieces = got['pieces']
        if not (count(got['bodies_before']) and count(got['bodies_after']) and count(got['clone_bytes'])
                and isinstance(got['clones'], dict) and isinstance(pieces, list)
                and all(isinstance(k, str) and count(v) for k, v in got['clones'].items())
                and all(isinstance(p, list) and len(p) == 4 and isinstance(p[0], str) and isinstance(p[1], str)
                        and count(p[2]) and count(p[3]) for p in pieces)):
            return None
    except (KeyError, TypeError):
        return None
    return map_underlay.Report(
        pieces=[map_underlay.PieceReport(model, samples=samples, memory=memory, note=note)
                for model, note, samples, memory in pieces],
        bodies_before=got['bodies_before'], bodies_after=got['bodies_after'], clones=dict(got['clones']),
        clone_bytes=got['clone_bytes'])


def _job(root: str, name: str, spec: Spec, check: bool) -> tuple[str, float, Any, Any, Any, bool | str]:
    """One map in a worker: (name, seconds, why not | None, the report, what is to be written (install: extension ->
    the bytes, None where Mods holds them already; the MAD's entry only when the underlay changed it) or (problems,
    stats) (check), where it came from: True the installer's memo, SITE the test site (pylib/prebuilt.py: after a miss
    of the memo; stored into it), False built here (`installer.py seed`: and uploaded). A worker never opens Mods/.edf6vc_files.json (`spec` is
    decided by the caller from the ledger it holds): install saves it (atomic_write: os.replace) while the workers run,
    and a replace over a file another process has open fails with WinError 5 (2026-12-01, a first install's ledger
    save)."""
    started = time.perf_counter()
    ledger.seed(spec.known)
    maps = _maps(root)
    read = mapcache.Recorder(lambda n: maps.read(n, n.rsplit('.', 1)[-1].upper() in spec.stock),
                             lambda n: maps.digest(n, n.rsplit('.', 1)[-1].upper() in spec.stock))
    if check:
        mad, out, rep = build_map(maps, name, stats=True, clone=spec.clone, read=read, stock=spec.stock)
        if mad is None:
            return name, time.perf_counter() - started, out, None, None, False
        problems, stats = map_underlay.verify(out)
        problems += retile_problems(mad, out, rep)
        return name, time.perf_counter() - started, None, rep, (problems, stats), False
    memo = mapcache.Memo('underlay')
    ctx = mapcache.context('map_underlay', clone=spec.clone, stock=list(spec.stock))
    value = memo.lookup(name, ctx, read)
    writes = None if value is None or value.get('why') else _writes(root, name, value['outs'])
    cached = value is not None and (value.get('why') is not None or writes is not None)
    if not cached:   # Mods holds a recorded build's result already (another step's map, underlaid: mapcache `settled`)
        value = memo.settled(name, ctx, read)
        cached = value is not None and value.get('why') is None
        writes = {ext: None for ext in value['outs']} if cached else None
    if not cached:
        import prebuilt
        got = prebuilt.fetch_map('underlay', name, ctx, read)
        rep = None if got is None else report_from_json(got[1])
        if rep is not None:   # the test site's: a build of this code over these very bytes (pylib/prebuilt.py)
            cached = SITE
            outs = {rel.rsplit('.', 1)[1].upper(): data for rel, data in got[0].items()}
            mad = b''
        else:
            mad, out, rep = build_map(maps, name, clone=spec.clone, read=read, stock=spec.stock)
        if mad is None:
            value = {'why': out}
        else:
            if cached is not SITE:
                outs = {**({'MAD': out} if out != mad or rep.files else {}), **rep.files}
                rep.files = {}
                if prebuilt.seeding() and not prebuilt.upload_map(
                        'underlay', name, ctx, read.used_reads(),
                        {f'MAP/{name.upper()}.{ext}': data for ext, data in outs.items()}, {'rep': report_json(rep)}):
                    raise RuntimeError(f'{name}: the underlay was not uploaded to the test site')
            writes = _writes(root, name, {ext: ('data', data) for ext, data in outs.items()})
            value = {'rep': rep, 'outs': {ext: ('data', data) if spec.keep else ('sha', sha256(data))
                                          for ext, data in outs.items()}}
        memo.store(name, ctx, read.reads(), value,
                   None if value.get('why') else {f'{name}.{ext}': sha256(data) for ext, data in outs.items()})
    if value.get('why') is not None:
        return name, time.perf_counter() - started, value['why'], None, None, cached
    rep = value['rep']
    rep.already = writes.get('MAD', b'') is None
    return name, time.perf_counter() - started, None, rep, writes, cached


def underlaid(root: str, led: ledger.Ledger, name: str, base: dict[str, str]) -> bool:
    """Whether Mods/MAP holds map `name` as this step leaves it over `base` ({extension: sha256} of the files another
    step of ours, the map's writer, puts there before this step: tools/edf5_dlc.py, tools/make_xm_maps.py): the memo
    (pylib/mapcache.py) has this step's result of a build that read those bytes (and every other file it read as it
    reads now, under the spec and code it would run with), and Mods holds that result's files, the rest of `base` as
    given. Such a writer has nothing to write then: rewriting its bytes only for this step to put its result back
    rewrote the two EDF5 maps and the five X-Morph maps on every install (pr492-9ddfcad7, 2026-12-02). Run before the
    writer writes (`led` its ledger: the map's spec is decided from it as `_install` will); False whenever that is not
    proven (this step off: the writer is not asked, the memo trimmed, the code changed, the map refused)."""
    rel = f'MAP/{name}.MAD'
    if led.state(rel) == ledger.FOREIGN:
        return False
    owner = _basis(led, rel)[0]
    if owner is None or owner == OWNER:
        return False
    spec = Spec(clonable(led, name), stock_basis(led, name), True)
    maps = _maps(root)

    def ext_of(n: str) -> str:
        return n.rsplit('.', 1)[-1].upper()

    def given(n: str) -> bool:
        return n.upper() == f'{name}.{ext_of(n)}'.upper() and ext_of(n) in base

    read = mapcache.Recorder(lambda n: maps.read(n, ext_of(n) in spec.stock),
                             lambda n: base[ext_of(n)] if given(n) else maps.digest(n, ext_of(n) in spec.stock))
    value = mapcache.Memo('underlay').lookup(name, mapcache.context('map_underlay', clone=spec.clone,
                                                                    stock=list(spec.stock)), read)
    if value is None or value.get('why') is not None:
        return False
    outs = value['outs']
    for ext in {*base, *outs}:
        disk = ledger.disk_sha(os.path.join(root, 'Mods'), os.path.join(root, 'Mods', 'MAP', f'{name}.{ext}'))
        if ext in outs:
            kind, got = outs[ext]
            want = sha256(got) if kind == 'data' else got
        else:
            want = base[ext]
        if disk != want:
            return False
    return True


def underlaid_files(root: str, led: ledger.Ledger, shas: dict[str, str]) -> set[str]:
    """The files of `shas` ({Mods path: sha256 of the bytes a writer of maps puts there}) Mods holds as this step left
    them over those bytes (`underlaid`, a map's files together: MAP/<name>.<ext>); the writer leaves them as they are."""
    maps: dict[str, dict[str, str]] = {}
    for rel in shas:
        folder, _, file = rel.replace('\\', '/').partition('/')
        if folder.upper() == 'MAP' and '/' not in file and '.' in file:
            stem, ext = file.rsplit('.', 1)
            maps.setdefault(stem.upper(), {})[ext.upper()] = rel
    out: set[str] = set()
    for name, files in maps.items():
        if 'MAD' in files and underlaid(root, led, name, {ext: shas[rel] for ext, rel in files.items()}):
            out.update(files.values())
    return out


def _destruct_job(root: str, name: str, known: tuple = ()) -> tuple[str, float, bytes, bool | str]:
    """One map's DESTRUCT in a worker (tools/make_destruct_data.job): (name, seconds, its bytes, where it came from:
    True the memo, SITE the test site, False built here)."""
    import make_destruct_data
    started = time.perf_counter()
    ledger.seed(known)
    data, cached = make_destruct_data.job(root, name)
    return name, time.perf_counter() - started, data, cached


def workers(jobs: int) -> int:
    """Processes for `jobs` maps: one a core but the cores a running game keeps (pylib/procpriority.game_cores: the game
    and the desktop stay smooth beside an install), MAP_MEMORY each of the memory free now (2 GiB kept), at most
    WORKERS."""
    return model_workers.workers_for(_cores(), model_workers.available_memory(), min(WORKERS, jobs), MAP_MEMORY)


def _cores() -> int:
    """The cores the maps may take: `JOBS`, else one a core but those a running game keeps (twice: idle priority)."""
    if JOBS is not None:
        return max(1, JOBS)
    cores = procpriority.usable_cores()   # the job gentle() puts a check's run in limits it; else every core
    return 2 * (cores - procpriority.game_cores(cores))


def threads(count: int) -> int:
    """map_underlay.THREADS of each of `count` processes: the cores they may take shared out (so many processes of
    THREADS threads each do not ask for more than `_cores`; one big map left alone still takes several)."""
    return max(1, min(map_underlay.THREADS_MAX, _cores() // max(1, count)))


def _worker_start(threads_each: int = 1, down: Any = None, uploading: Any = None) -> None:
    procpriority.below_normal()   # idle class: the user's programs (a game) first, the maps on what they leave
    map_underlay.THREADS = threads_each
    if down is not None:   # the pool's one flag of the test site out of reach (pylib/prebuilt.py share_down)
        import prebuilt
        prebuilt.share_down(down, uploading)


class _Pool:
    """`count` worker processes at idle priority (count 1: this process, one job at a time). Jobs may be added while
    `results` is read: it yields (the job's function, its result) as each finishes, until none is left."""

    def __init__(self, count: int) -> None:
        self.count = count
        self.inline: list[tuple[Callable, tuple]] = []
        self.pending: dict[Future, Callable] = {}
        self.stack = contextlib.ExitStack()
        self.pool: ProcessPoolExecutor | None = None

    def __enter__(self) -> _Pool:
        if self.count > 1:
            import prebuilt
            spawn = multiprocessing.get_context('spawn')
            down = spawn.Event()   # the site out of reach: one timeout for the whole pool, not one a process
            uploading = spawn.Lock()   # a seed's uploads one at a time (prebuilt.share_down)
            prebuilt.share_down(down, uploading)
            self.stack.callback(prebuilt.share_down, None)
            self.stack.enter_context(model_workers._one_blas_thread())   # set before the workers spawn
            self.pool = self.stack.enter_context(ProcessPoolExecutor(
                max_workers=self.count, mp_context=spawn, initializer=_worker_start,
                initargs=(threads(self.count), down, uploading)))
        else:
            map_underlay.THREADS = threads(1)
        return self

    def __exit__(self, *exc: Any) -> None:
        for future in self.pending:
            future.cancel()
        self.stack.close()

    def submit(self, fn: Callable, *args: Any) -> None:
        if self.pool is None:
            self.inline.append((fn, args))
        else:
            self.pending[self.pool.submit(fn, *args)] = fn

    def results(self) -> Iterator[tuple[Callable, Any]]:
        while self.inline or self.pending:
            if self.inline:
                fn, args = self.inline.pop(0)
                yield fn, fn(*args)
                continue
            done, _ = wait(self.pending, return_when=FIRST_COMPLETED)
            for future in done:
                yield self.pending.pop(future), future.result()


def _each(root: str, specs: dict[str, Spec], check: bool) -> Iterator[tuple[str, float, Any, Any, Any, bool]]:
    """`_job` of every map of `specs`, the biggest first, as they finish."""
    maps = _maps(root)
    names = sorted(specs, key=lambda n: -maps.size(n))
    count = workers(len(names))
    if count > 1:
        print(tr(f'  使用 {count} 个进程（共 {len(names)} 张地图）', f'  {count} processes ({len(names)} maps)'), flush=True)
    with _Pool(count) as pool:
        for name in names:
            pool.submit(_job, root, name, specs[name], check)
        for _fn, got in pool.results():
            yield got


def _put(led: ledger.Ledger, cache: Any, owner: str, rel: str, data: bytes, *, written: list[str] | None = None) -> None:
    """led.put, and a build-cache group's recorded output (the big map's MAD) amended to the bytes left: its next
    install sees its outputs current instead of generating them all again."""
    led.put(owner, rel, data, written=written)
    if cache is not None and cache.amend(owner, rel, data):
        cache.save()


def install(root: str, say: Callable[[str], None] = print, cache: Any = None) -> tuple[list[str], list[tuple[str, str]]]:
    """Every map underlaid (see the module doc); (paths written, [(map, why not)]). OWNER's files no map needs any more
    are released. `cache`: the installer's pylib/buildcache.Cache."""
    written, skipped, _ = _install(root, say, cache, underlay=True, destruct=False)
    return written, skipped


def _install(root: str, say: Callable[[str], None], cache: Any, underlay: bool, destruct: bool) \
        -> tuple[list[str], list[tuple[str, str]], tuple[list[str], list[tuple[str, str]]] | None]:
    """`underlay`: every map underlaid; `destruct`: every map's DESTRUCT (tools/make_destruct_data.py) too, in the same
    pool: a map the underlay builds gets its DESTRUCT once its underlay is written (the DESTRUCT reads it), the others
    from the start. (underlay's paths written, its [(map, why not)], DESTRUCT's (paths written, skipped) or None.)
    Each finished map is said (`say`) with its time, or that the installer's memo had it (pylib/mapcache.py)."""
    import make_destruct_data
    led = ledger.Ledger(root)
    written: list[str] = []
    skipped: list[tuple[str, str]] = []
    wanted: set[str] = set()
    owner_of: dict[str, str] = {}
    if underlay:
        names = Maps(root).names()
        led.hash_ahead([f'MAP/{name}.{ext}' for name in names for ext in ('MAD', 'MAC', 'RAB')], workers(len(names)))
        for name in names:
            owner, why = _basis(led, f'MAP/{name}.MAD')
            if owner is None:
                skipped.append((name, why))
            else:
                owner_of[name] = owner
    specs = {name: Spec(clonable(led, name), stock_basis(led, name), owner != OWNER,
                        ledger.measured(led.mods, _mods_files(root, name))) for name, owner in owner_of.items()}
    dd_names, dd_skipped = make_destruct_data.plan(root) if destruct else ([], [])
    dd_files: dict[str, bytes] = {}
    maps = _maps(root)
    order = sorted(specs, key=lambda n: -maps.size(n))
    total = len(order) + len(dd_names)
    count = workers(total)
    say(tr(f'  {len(order)} 张地图的托底' + (f'、{len(dd_names)} 张的地形破坏数据' if destruct else '') + f'，{count} 个进程',
           f'  The underlay of {len(order)} maps' + (f', the destruction data of {len(dd_names)}' if destruct else '')
           + f', {count} processes'))
    done = 0
    built = {'underlay': [0, 0, 0], 'destruct': [0, 0, 0]}   # [from the memo, from the test site, built]

    def source(cached: bool | str) -> int:
        return 1 if cached == SITE else 0 if cached else 2

    def said(cached: bool | str, seconds: float) -> tuple[str, str]:
        return (('（测试站）', '(test site)') if cached == SITE else ('（缓存）', '(cached)') if cached
                else (f'{seconds:.1f} 秒', f'{seconds:.1f} s'))
    with _Pool(count) as pool:
        for name in order:
            pool.submit(_job, root, name, specs[name], False)
        for name in dd_names:
            if name not in specs:
                pool.submit(_destruct_job, root, name, ledger.measured(led.mods, _mods_files(root, name)))
        for fn, got in pool.results():
            done += 1
            if fn is _destruct_job:
                name, seconds, data, cached = got
                dd_files[f'MAP/{name}.DESTRUCT'] = data
                built['destruct'][source(cached)] += 1
                zh, en = said(cached, seconds)
                say(tr(f'  [{done}/{total}] {name} 地形破坏数据 {zh}', f'  [{done}/{total}] {name} destruction data {en}'))
                continue
            name, seconds, why, rep, writes, cached = got
            built['underlay'][source(cached)] += 1
            zh, en = said(cached, seconds)
            say(tr(f'  [{done}/{total}] {name} 托底 {zh}', f'  [{done}/{total}] {name} underlay {en}'))
            if why is not None:
                skipped.append((name, why))
            else:
                _commit(led, cache, name, owner_of[name], rep, writes, wanted, written, say)
            if name in dd_names:
                pool.submit(_destruct_job, root, name, ledger.measured(led.mods, _mods_files(root, name)))
    u, d = built['underlay'], built['destruct']
    say(tr(f'  托底 {u[0]} 张来自缓存、{u[1]} 张从测试站下载、{u[2]} 张重算；'
           f'地形破坏数据 {d[0]} 张来自缓存、{d[1]} 张从测试站下载、{d[2]} 张重算',
           f'  Underlay: {u[0]} maps from the memo, {u[1]} from the test site, {u[2]} built; '
           f'destruction data: {d[0]} from the memo, {d[1]} from the test site, {d[2]} built'))
    if underlay:
        led.release(OWNER, sorted(set(led.owned_by(OWNER)) - wanted))
    dd = make_destruct_data.commit(root, dd_files, dd_skipped) if destruct else None
    if underlay:
        why_not = {}
        for name, why in skipped:
            why_not.setdefault(name, why)
        broken = outdated(root, why_not)
        if broken:
            raise SystemExit(tr('这些地图的托底是旧格式（校验不过）且这次没能重建，游戏读到会出错：\n',
                                'these maps carry an underlay of an old format (it fails the check) that this '
                                'install could not rebuild; the game would fail on it:\n')
                             + '\n'.join(f'  Mods/MAP/{name}.MAD: {problem}; {why_not[name]}' for name, problem in broken))
    return written, skipped, dd


def outdated(root: str, names: Any) -> list[tuple[str, str]]:
    """[(map, its first problem)] of the maps `names` whose MAD in Mods/MAP carries underlay bodies that fail
    map_underlay.verify (an earlier format's). The install rebuilds every map it does not skip; these are the skipped
    ones it would leave so."""
    out = []
    for name in names:
        path = os.path.join(root, 'Mods', 'MAP', f'{name}.MAD')
        if not os.path.isfile(path):
            continue
        with open(path, 'rb') as f:
            mad = f.read()
        if mad[:4] != b'MARC' or not havok2020(mad) or not map_underlay.underlaid(mad):
            continue   # no collision file of the underlay's format: nothing of an underlay in it
        problems, _ = map_underlay.verify(mad)
        if problems:
            out.append((name, problems[0]))
    return out


def _commit(led: ledger.Ledger, cache: Any, name: str, owner: str, rep: map_underlay.Report,
            writes: dict[str, bytes | None], wanted: set[str], written: list[str], say: Callable[[str], None]) -> None:
    """One map's result into Mods/MAP under `owner` (`writes`: _job's; the MAD's entry only when the underlay changed
    it, MAC / RAB the clone pass's). OWNER's files of the map not in `writes` (an earlier install's) are not `wanted`."""
    for line in [p for p in rep.pieces if p.note]:
        say(f'  {name} {line.model}: {line.note}')
    if rep.clones:
        say(tr(f'  {name}：{len(rep.clones)} 种多处摆放的地面块拆成每处一个模型，共 {sum(rep.clones.values())} 个克隆'
               f'（RAB 增加 {rep.clone_bytes / 1024**2:.1f} MiB）',
               f'  {name}: {len(rep.clones)} ground blocks placed several times made one model per placement, '
               f'{sum(rep.clones.values())} clones (+{rep.clone_bytes / 1024**2:.1f} MiB of RAB)'))
    if writes.get('MAD') is not None:
        say(tr(f'  {name}：碰撞体 {rep.bodies_before} → {rep.bodies_after}，托底高度场 {rep.samples} 个采样点'
               f'（约 {rep.memory // 1024} KiB）',
               f'  {name}: bodies {rep.bodies_before} -> {rep.bodies_after}, underlay height fields of {rep.samples} '
               f'samples (about {rep.memory // 1024} KiB)'))
    for ext in ('MAC', 'RAB', 'MAD'):   # the clone pass's first (only when all three files are `owner`'s to write)
        if ext not in writes:
            continue
        rel = f'MAP/{name}.{ext}'
        data = writes[ext]
        if data is not None:
            _put(led, cache, owner, rel, data, written=written)
        if owner == OWNER:
            wanted.add(ledger.key(rel))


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


def run(root: str, on: bool, cache: Any = None, destruct: bool = False) -> None:
    """The installer's step (after every other writer of Mods/MAP, after the build cache has recorded their outputs);
    `destruct`: with every map's DESTRUCT (tools/make_destruct_data.py) built in the same pool, each map's after its
    underlay (written whether the underlay is on or off)."""
    if not on:
        deleted, kept = remove(root, cache)
        for path in deleted:
            print(tr('删除', 'Deleting'), path)
        for path in kept:
            print(tr('保留（之后被别的工具改过）', 'Kept (changed by another tool since)'), path)
        if not destruct:
            return
    if on:
        print(tr('给各地图的地面加托底高度场（地面之下再兜一层碰撞面，防止物体穿过地面掉出地图；'
                 '只读 Chunk02.cpk 与 Mods/MAP，上次安装算过的同样输入直接取结果）……',
                 "Adding an underlay height field under every map's ground (a second collision surface just under the "
                 'ground, so that nothing pushed through the ground falls out of the map; reading Chunk02.cpk and Mods/MAP '
                 'only, a map whose inputs an earlier install built taken from its result)...'), flush=True)
    if destruct:
        print(tr('生成每张地图的地形破坏数据（Mods/MAP/<地图>.DESTRUCT：地形块、层硬度、禁挖区）……',
                 'Building the terrain destruction data of every map (Mods/MAP/<map>.DESTRUCT: ground pieces, layer '
                 'hardness, no-dig areas)...'), flush=True)
    written, skipped, dd = _install(root, lambda line: print(line, flush=True), cache, underlay=on, destruct=destruct)
    for path in written:
        print(tr('写入', 'Writing'), path)
    for name, why in skipped:
        print(tr('  跳过', '  Skipped'), name, why)
    if dd is not None:
        print(tr(f'  写入 {len(dd[0])} 个地形破坏数据', f'  Wrote {len(dd[0])} destruction data files'))
        for name, why in dd[1]:
            print(tr('  跳过', '  Skipped'), name, why)


def check(root: str, only: list[str] | None = None, verbose: bool = False) -> int:
    """Builds every map in memory (`only`: those), verifies the result, prints a table (and with `verbose` each map's
    report); writes nothing. 1 on a problem."""
    started = time.perf_counter()
    names = only or Maps(root).names()
    led = ledger.Ledger(root)
    rows, bad, skipped = [], 0, []
    for name, seconds, why, rep, got, _cached in _each(root, {name: Spec(clonable(led, name), stock_basis(led, name))
                                                                for name in names}, True):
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
    global JOBS
    args = [a for a in argv if not a.startswith('--')]
    root = args[0] if args else gamedir.find_or_dev()
    JOBS = next((int(a.split('=', 1)[1]) for a in argv if a.startswith('--jobs=')), None)
    if '--check' in argv:
        only = next((a.split('=', 1)[1].split(',') for a in argv if a.startswith('--maps=')), None)
        return check(root, only, '--verbose' in argv)
    run(root, '--remove' not in argv)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
