"""The map texture pool (docs/plans/plan-2026-11-29-map-redesign.md B1): the installer's last step over Mods/MAP.

A texture two or more of the installed map archives carry byte for byte the same is kept once, in one of the pool's
group archives MAP/_SHARED_<KK>.RAB; each archive loses its copy and its models name the pool's instead. The plugin's
texture lookup (EDF.dll 0x110F640 / 0x110F70F, docs/re/map-redesign-re-rabtex.md) looks a key the archive does not have up
in its group's TEXTURE map when the key starts with PREFIX.

Groups: opening a pool archive creates every member's texture and queues every HD read (the engine's own streaming,
unconditional), so one big pool held open keeps every pooled texture's HD in VRAM on every map. Units are grouped by
the set of archives (maps) that use them; while there are more than MAX_GROUPS sets, the group with the fewest bytes
joins the one it costs the fewest needless bytes to open alongside (group_units). The plugin opens, right before a map
archive (EDF.dll 0x1907AC), the groups the index names for it that are not open yet; a scene holds the union of its
map archives' groups, all let go when the scene's resource group is freed (mission end, title).

The contract with the plugin:
  - group KK (two upper-case hex digits, 00..MAX_GROUPS-1) is Mods/MAP/_SHARED_<KK>.RAB, folders TEXTURE and
    HD-TEXTURE;
  - a pool member is PREFIX + KK + '_' + the first 16 hex digits (upper case) of the unit's digest + the original
    extension; a `.lod.` texture and its HD stay a pair in one group: `_POOL_<KK>_<H>.lod.dds` in TEXTURE,
    `_POOL_<KK>_<H>.dds` in HD-TEXTURE (the engine's own HD streaming finds the HD in the same archive by that name);
  - the engine's key is the name without `lod.`, upper case (`_POOL_<KK>_<H>.DDS`): what the models' filenames become;
  - the index Mods/MAP/_SHARED.IDX (ASCII, LF): the line INDEX_MAGIC, then one line per pooled archive:
    `<ARCHIVE FILE NAME, upper case> <KK> <KK> ...` (the groups its models name, ascending), then for each weather
    archive one `ALIAS <ARCHIVE> <ORIGINAL KEY> <POOL KEY>` line per pooled texture (see Weather).

Weather: a weather archive (<MAP>_<WEATHER>.RAB: TEXTURE and HD-TEXTURE, no MODEL: the sky cube map, Sun, LocalEnv) is
pooled too, ~1.3 GB of its bytes repeat across the weathers and maps. Its textures are not named by a model but looked
up by name (EDF.dll 0x18DD30: 0x192560 contains / 0x195780 get on the weather archive's TEXTURE map), so a member that
is renamed cannot be found; the index keeps the name the engine asks for as an alias of the pool key and the plugin
answers the lookup the archive's own map missed from the alias. A weather unit is eligible when it is the archive's only
key of its name; the model-reference, container and smallest-key rules do not apply (no model, no container names it).
A key may carry several pool keys while an old and a new pooled state of the archive are both on disk (crash-safe
rewrite of the index): the plugin tries them in order.

Which textures (eligible): a TEXTURE member (with its HD when it is a lod) of an archive with models, that a model of
that archive names, whose key is the archive's only one of its name, not named by the maps' containers (MAC / MAE /
MAD: the terrain's <map>_color / _normal, grass.merge, the trees' and wires' textures are looked up by name there, not
through a model; 0x18DD30), and not the archive's smallest key when a model has an empty filename (that binds the map's
first element). A unit is pooled when it is eligible in two or more archives.

Undoing it: the manifest (Mods/MAP_POOL_MANIFEST, modfiles.MAP_POOL_MANIFEST) holds each pooled archive's original
SHA-256, its pooled state's and the recipe back (the members taken out, where they were, the models' filenames).
modfiles.sha256_file answers a pooled archive's original SHA: the ledger keeps the writer's SHA, so the writers' own
skip checks, the build cache and release all see the archive as they made it. A writer that writes new bytes leaves a
file the manifest no longer matches: the next run takes it as it is. remove() restores every archive and deletes the
pool and the manifest (the installer's uninstall, and an install with MapTexturePool=0).

Every install (run): the archives and containers are hashed as they are on disk; what their bytes give (an original's
candidate units, a container's answers to the name queries) is remembered by SHA in Mods/MEMO (Memo), so an unchanged
Mods/MAP restores, analyses and scans nothing again; an archive whose pooled state takes out exactly what this pooling
does is left as it is, nothing is written. Until 2026-12-02 a run was skipped only on the stat of every file and done
in full otherwise: the map writers that write the same bytes again at every install (the EDF5 and X-Morph maps, then
their underlay) made every install restore, analyse and pool all 112 archives again (1483 s).

A cold run (nothing remembered) spends its time re-encoding the models it rewrites (CMPL) and checking every pooled
archive restores to its original. The work is on WORKERS threads (the CMPL DLL, hashlib, numpy and file reads let the
GIL go): archives are analysed, containers scanned and archives pooled in parallel, results taken in order. A model is
rewritten on its bytes (ModelStrings: only its wide-string pool changes), not parsed whole; Codec encodes each distinct
model once and, where the original's own stream is what the encoder gives, takes it instead of encoding again. The
manifest goes out compact, once per batch of BATCH bytes of archives, written on a thread of its own while the next
batch is pooled (2026-12-07: 1138 s to ~2 min; the old one-manifest-per-archive pretty print alone cost ~390 s).

Commands (read only, nothing written but --out):
  python pylib/maptexpool.py check GAME          every model's every material slot resolves (its archive or the pool)
  python pylib/maptexpool.py estimate GAME [--out REPORT.json]   Mods/MAP's size now and pooled (all in memory)
"""
from __future__ import annotations

import collections
import hashlib
import json
import os
import re
import struct
import sys
import threading
from dataclasses import dataclass, field
from typing import Callable, Iterable, Mapping

import ledger
import map_pack_index
import modfiles
import procpriority
from mdb import Rab, RabFile, cmpl_compress, cmpl_decompress, folder_order_ok, native_cmpl, rab_read, rab_write

PREFIX = '_POOL_'
MAX_GROUPS = 64                     # the plugin's texpool::kMaxGroups
POOL_FILE_RE = re.compile(r'^_SHARED_([0-9A-F]{2})\.RAB$')
GROUP_RE = re.compile(r'^_POOL_([0-9A-F]{2})_')
ALIAS_KEY_RE = re.compile(r'[!-~]+')    # a weather key the index can carry (ASCII, no space)
INDEX_FILE = '_SHARED.IDX'
INDEX_REL = f'MAP/{INDEX_FILE}'
INDEX_MAGIC = 'EDF6 MAP TEXTURE POOL 2'
ALIAS_TOKEN = 'ALIAS'
OWNER = 'mappool'
MANIFEST = modfiles.MAP_POOL_MANIFEST
MEMO = '.edf6vc_mappool_memo.json'   # in Mods: Memo
RECIPE_KEY = 'maptexpool'          # its code's recipe (pylib/buildcache.py RECIPE_ONLY)
INI_KEY = 'MapTexturePool'
INI_SECTION = 'VehicleCrew'
VERSION = 2
TEXTURE, HD, MODEL = 'TEXTURE', 'HD-TEXTURE', 'MODEL'
POOL_FOLDERS = [TEXTURE, HD]
CONTAINERS = ('.MAC', '.MAE', '.MAD')
# Looked up by name through the map's container (0x18DD30), never through a model: never pooled, whatever names them.
CONTAINER_SUFFIXES = ('_COLOR.DDS', '_NORMAL.DDS')
CONTAINER_NAMES = ('GRASS.MERGE.DDS',)


class PoolError(ValueError):
    pass


def _req(ok: bool, why: str) -> None:
    if not ok:
        raise PoolError(why)


def wanted(ini_text: str) -> bool:
    """INI_KEY in [VehicleCrew] (the first of it, any case) of the ini the plugin will read: missing or not a number
    keeps the shipped default (on), 0 is off."""
    section = ''
    for line in ini_text.lstrip('﻿').splitlines():
        t = line.strip()
        if t.startswith('[') and t.endswith(']'):
            section = t[1:-1].strip()
            continue
        m = re.match(r'([^=;\s][^=]*?)\s*=([^;]*)', t)
        if m and section.lower() == INI_SECTION.lower() and m.group(1).lower() == INI_KEY.lower():
            try:
                return int(m.group(2).strip(), 0) != 0
            except ValueError:
                return True
    return True


# ------------------------------------------------------------------------------------------------ names


def parse(name: str) -> tuple[bool, str, str]:
    """(lod, the engine's key name (without `lod.`, case kept), the extension) as the engine splits a TEXTURE member's
    name: its member dispatch (EDF.dll 0x110B16D..0x110B215) is `std::wstring::find(L".lod.")` over the whole name
    (each '.' in turn compared 5 characters with 0x1A3AEF0 `.lod.`, case-sensitive), and the first hit loses its 4
    characters `.lod` (0x110B22D); not a test of the first '.' only: the stock `rubble_04.1.lod.dds`
    (IG_EDFROOM01.RAB, its ya_antHole.mdb names `rubble_04.1.dds`) is a lod keyed RUBBLE_04.1.DDS. The extension
    is what follows `.lod` for a lod (its pool names keep the pair's shape), else the name from its first '.'."""
    at = name.find('.lod.')
    if at >= 0:
        return True, name[:at] + name[at + 4:], name[at + 4:]
    dot = name.find('.')
    return False, name, name[dot:] if dot >= 0 else ''


def key_of(name: str) -> str:
    return parse(name)[1].upper()


def _ambiguous(name: str) -> bool:
    """`.LOD.` in another case and no `.lod.`: the engine's find is case-sensitive, so it is no lod (no HD streamed for
    it), but a tool may have meant one; such a texture stays where it is."""
    return '.lod.' in name.lower() and '.lod.' not in name


def pool_file(group: int) -> str:
    return f'_SHARED_{group:02X}.RAB'


def pool_rel(group: int) -> str:
    return f'MAP/{pool_file(group)}'


def _stem(digest: str, group: int | None) -> str:
    return PREFIX + ('' if group is None else f'{group:02X}_') + digest[:16].upper()


def group_of(name: str) -> int:
    """The group a pool member's (or key's) name says, -1 for a name without one."""
    m = GROUP_RE.match(name.upper())
    return int(m.group(1), 16) if m else -1


def bare(name: str) -> str:
    """A pool member's name without its group: the same texture's name whatever group it is in."""
    return PREFIX + name[len(PREFIX) + 3:] if group_of(name) >= 0 else name


def pool_names(digest: str, kind: str, ext: str, group: int | None = None) -> list[str]:
    """The pool members of a unit: [lod, HD] for a pair, [lod] for a lod without an HD, [name] for the rest
    (group None: the bare names, before the unit has a group)."""
    stem = _stem(digest, group)
    return {'pair': [f'{stem}.lod{ext}', f'{stem}{ext}'], 'lod': [f'{stem}.lod{ext}'], 'one': [f'{stem}{ext}']}[kind]


def pool_filename(digest: str, ext: str, group: int | None = None) -> str:
    """What a model's filename becomes: the unit's key name in the pool."""
    return f'{_stem(digest, group)}{ext}'


def unit_digest(kind: str, ext: str, members: list[tuple[str, int, tuple[int, int], bytes]]) -> str:
    """SHA-256 of a unit: its shape and extension (so no two units' pool names share an engine key), then each member's
    folder, flag and stored bytes, the lod first. Not the entry words (+0x10/+0x14): repacked archives carry a write
    time there, so one texture's copies differ in them alone; each archive's own words are kept in its recipe."""
    h = hashlib.sha256(f'{kind}|{ext}'.encode())
    for folder, flag, _unk, stored in members:
        h.update(f'|{folder}|{flag}|{len(stored)}|'.encode())
        h.update(stored)
    return h.hexdigest()


# ------------------------------------------------------------------------------------------------ one archive


@dataclass
class Entry:
    key: str                  # the archive's key (upper case)
    members: list[int]        # indices in the archive, the lod (or the texture) first
    names: list[str]          # the pool members, in the same order


@dataclass
class Unit:
    digest: str
    kind: str
    ext: str
    size: int
    entries: list[Entry] = field(default_factory=list)   # usually one; two keys of identical content share the unit
    files: list[RabFile] | None = None                    # the members (dropped once their bytes are kept, if needed)
    group: int | None = None                              # set once the unit is pooled (set_group)

    @property
    def filename(self) -> str:
        return pool_filename(self.digest, self.ext, self.group)

    def set_group(self, group: int) -> None:
        self.group = group
        for e in self.entries:
            e.names = pool_names(self.digest, self.kind, self.ext, group)


@dataclass
class Archive:
    name: str                 # file name, upper case
    sha: str                  # the original's SHA-256
    version: int
    units: dict[str, Unit]    # digest -> eligible unit
    weather: bool = False     # a weather archive (textures, no models): its lookups go through the index's aliases


# ------------------------------------------------------------------------------------------------ models, CMPL


def _wstr(b: bytes, p: int) -> str:
    """The NUL-ended UTF-16 string at `p` (mdb._wstr, by bytes.find)."""
    e = p
    while True:
        e = b.find(b'\0\0', e)
        _req(e >= 0, f'UTF-16 string at {p:#x} runs past the end')
        if (e - p) % 2 == 0:
            return b[p:e].decode('utf-16le')
        e += 1


class ModelStrings:
    """A model's (MDB, raw) UTF-16 strings, each where a field names it: the names table, each texture's name and
    filename, each material's shader. All the pool reads and changes of a model is its textures' filenames, so it does
    not parse and write the whole model (mdb.mdb_read / mdb_write, the definition): mdb_write lays these strings out
    last, one sorted de-duplicated pool, each field the offset of its string from the field's record. `rewrite` is
    what mdb_write gives of mdb_read's model with other filenames, for a model mdb_write gives back byte for byte (the
    only kind a pooled archive's restore check lets through); it checks the pool and the fields are laid out so."""

    def __init__(self, raw: bytes) -> None:
        _req(raw[:4] == b'MDB0', 'not an MDB model')
        (_ver, nn, nt, _nb, _bt, _no, _ot, nm, mt, ntx, tt) = struct.unpack_from('<11I', raw, 4)
        self.raw = raw
        fields: list[tuple[int, int]] = []          # (the field's position, the position its offset counts from)
        fields += [(nt + i * 4, nt + i * 4) for i, o in enumerate(struct.unpack_from(f'<{nn}i', raw, nt)) if o]
        self.slots: list[int] = []                  # texture k's filename: fields[slots[k]]
        for k in range(ntx):
            p = tt + k * 0x10
            fields.append((p + 4, p))
            self.slots.append(len(fields))
            fields.append((p + 8, p))
        fields += [(mt + k * 0x20 + 8, mt + k * 0x20) for k in range(nm)]
        self.fields = fields
        self.offsets = [struct.unpack_from('<i', raw, at)[0] for at, _base in fields]
        self.values = [_wstr(raw, base + o) for (_at, base), o in zip(fields, self.offsets)]

    @property
    def filenames(self) -> list[str]:
        return [self.values[i] for i in self.slots]

    @staticmethod
    def _pool(values: list[str]) -> tuple[bytes, dict[str, int]]:
        pos: dict[str, int] = {}
        out = bytearray()
        for s in sorted(set(values)):
            pos[s] = len(out)
            out += s.encode('utf-16le') + b'\0\0'
        return bytes(out), pos

    def rewrite(self, filenames: Mapping[int, str]) -> bytes:
        """The model with texture `k`'s filename `filenames[k]`."""
        raw = self.raw
        old, old_pos = self._pool(self.values)
        at = len(raw) - len(old)
        _req(at > 0 and raw[at:] == old and all(o == at + old_pos[v] - base for (_f, base), o, v
                                                in zip(self.fields, self.offsets, self.values)),
             'a model whose strings are not one sorted pool at its end (not as mdb_write lays it out)')
        values = list(self.values)
        for k, name in filenames.items():
            values[self.slots[k]] = name
        pool, pos = self._pool(values)
        out = bytearray(raw[:at])
        for (f, base), v in zip(self.fields, values):
            struct.pack_into('<i', out, f, at + pos[v] - base)
        out += pool
        return bytes(out)


def _model_indices(rab: Rab) -> list[int]:
    if MODEL not in rab.folders:
        return []
    mi = rab.folders.index(MODEL)
    return [i for i, f in enumerate(rab.files) if f.folder == mi]


def _models(rab: Rab) -> list[tuple[int, ModelStrings]]:
    return [(i, ModelStrings(cmpl_decompress(rab.files[i].stored))) for i in _model_indices(rab)]


WORKERS = min(8, max(4, procpriority.usable_cores()))   # threads compressing models, and archives worked at once (run)


class Codec:
    """A run's CMPL encoding, on WORKERS threads (the native encoder, mdb.cmpl_compress, lets go of the GIL; ~15 MB/s
    a thread, the run's bulk: every model that names a pooled texture is encoded anew, and once more restored for the
    check). One texture's models repeat across archives (a map's variants), so what it encoded lately is kept by the
    raw bytes' SHA-256 (KEEP bytes). `expect`: the encoding is known to be those bytes if it is (the restore check's
    original model): their raw is compared, the encoding is checked once per those bytes' SHA-256 (they are what
    cmpl_compress gives of their raw, or not), and the answer is the encoding either way."""
    KEEP = 256 << 20

    def __init__(self, workers: int | None = None) -> None:
        import threading
        from concurrent.futures import ThreadPoolExecutor
        native_cmpl()                               # loaded once, before the threads
        self.ex = ThreadPoolExecutor(workers or WORKERS)
        self.lock = threading.Lock()
        self.kept: collections.OrderedDict[bytes, object] = collections.OrderedDict()   # SHA -> Future[bytes]
        self.sizes: dict[bytes, int] = {}           # SHA -> its encoding's length, once encoded
        self.kept_bytes = 0
        self.canonical: dict[bytes, object] = {}   # SHA of an encoding -> Future[bool]: cmpl_compress gives it

    def close(self) -> None:
        self.ex.shutdown(wait=True, cancel_futures=True)

    def __enter__(self) -> Codec:
        return self

    def __exit__(self, *exc: object) -> None:
        self.close()

    def _encode(self, sha: bytes, raw: bytes) -> bytes:
        out = cmpl_compress(raw)
        with self.lock:
            if sha in self.kept:
                self.sizes[sha] = len(out)
                self.kept_bytes += len(out)
            while self.kept_bytes > self.KEEP and self.kept:
                self.kept_bytes -= self.sizes.pop(self.kept.popitem(last=False)[0], 0)
        return out

    def compress(self, raw: bytes, expect: bytes | None = None):  # noqa: ANN201 (Future[bytes])
        if expect is not None and expect[:4] == b'CMPL' and cmpl_decompress(expect) == raw:
            sha = hashlib.sha256(expect).digest()
            with self.lock:
                check = self.canonical.get(sha)
                if check is None:
                    check = self.canonical[sha] = self.ex.submit(lambda: cmpl_compress(raw) == expect)
            return _Then(check, lambda same: expect if same else cmpl_compress(raw))
        sha = hashlib.sha256(raw).digest()
        with self.lock:
            f = self.kept.get(sha)
            if f is not None:
                self.kept.move_to_end(sha)
                return f
            f = self.kept[sha] = self.ex.submit(self._encode, sha, raw)
        return f


_END = object()


def _ordered(fn: Callable, items: list, ahead: int | None = None) -> Iterable:
    """fn(item) for each of `items`, in order, WORKERS threads at once and at most `ahead` (WORKERS) ahead of the
    consumer (what is done waits for it: an archive's bytes, not all of Mods/MAP's at once)."""
    from concurrent.futures import ThreadPoolExecutor
    if not items:
        return
    ahead = ahead or WORKERS
    with ThreadPoolExecutor(min(WORKERS, len(items))) as ex:
        pending = collections.deque(ex.submit(fn, x) for x in items[:ahead])
        rest = iter(items[ahead:])
        try:
            while pending:
                done = pending.popleft().result()
                nxt = next(rest, _END)
                if nxt is not _END:
                    pending.append(ex.submit(fn, nxt))
                yield done
        finally:
            for f in pending:
                f.cancel()


def _parallel(fn: Callable, items: list) -> list:
    """[fn(item) for item in items] on WORKERS threads (fn's bulk letting go of the GIL: file reads, hashlib, numpy,
    the native codec)."""
    return list(_ordered(fn, items, len(items)))


class _Then:
    """A future's result through `then` (in the caller's thread)."""

    def __init__(self, future, then) -> None:  # noqa: ANN001
        self.future, self.then = future, then

    def result(self) -> bytes:
        return self.then(self.future.result())


class _Done:
    def __init__(self, value: bytes) -> None:
        self.value = value

    def result(self) -> bytes:
        return self.value


class _Inline:
    """Codec's interface, encoding in the caller's thread (no Codec given)."""

    @staticmethod
    def compress(raw: bytes, expect: bytes | None = None) -> _Done:  # noqa: ARG004
        return _Done(cmpl_compress(raw))


def excluded(key: str, tokens: set[str]) -> bool:
    low = key.lower()
    return (low in tokens or low.rsplit('.', 1)[0] in tokens or key.endswith(CONTAINER_SUFFIXES)
            or key in CONTAINER_NAMES)


def analyse(name: str, data: bytes, tokens: set[str]) -> Archive:
    """The eligible units of archive `name` (its original bytes `data`), each with its members (Unit.files)."""
    rab, weather, cands = candidates(name, data)
    return build_archive(name, modfiles.sha256(data), rab.version, weather, cands, tokens, rab)


def build_archive(name: str, sha: str, version: int, weather: bool, cands: list[list], tokens: set[str],
                  rab: Rab | None = None) -> Archive:
    """The Archive of `candidates`' list: those the containers do not name (`tokens`: excluded), each unit's members'
    RabFiles from `rab` when given (None: Unit.files None)."""
    arch = Archive(name.upper(), sha, version, {}, weather)
    for k, members, kind, ext, digest, size in cands:
        if not weather and excluded(k, tokens):
            continue
        files = [rab.files[m] for m in members] if rab is not None else None
        unit = arch.units.setdefault(digest, Unit(digest, kind, ext, size, files=files))
        unit.entries.append(Entry(k, list(members), pool_names(digest, kind, ext)))
    return arch


def _padding(data: bytes, rab: Rab) -> list[list[int]] | None:
    """Zero-filled sector gaps by member. Opaque payloads outside the table
    cannot be restored by this recipe and must stay in the original archive."""
    end, table = struct.unpack_from('<I12xI', data, 8)
    if table != 40:
        return None
    padding = []
    for i, f in enumerate(rab.files):
        offset = struct.unpack_from('<Q', data, table + 32 * i + 24)[0]
        if offset != end:
            if not 0 < offset - end < 2048 or any(data[end:offset]):
                return None
            padding.append([i, offset - end])
        end = offset + len(f.stored)
    return padding if end == len(data) else None


def candidates(name: str, data: bytes) -> tuple[Rab, bool, list[list]]:
    """(the archive, a weather archive, its candidate units' entries before the containers' exclusion: [key, member
    indices, kind, ext, digest, the unit's stored bytes]) of archive `name`'s original bytes `data`: everything of
    analyse that depends on the archive alone (what run() remembers by the original's SHA, _Memo)."""
    rab = rab_read(data)
    weather = TEXTURE in rab.folders and MODEL not in rab.folders
    out: list[list] = []
    if TEXTURE not in rab.folders or (MODEL not in rab.folders and not weather) or _padding(data, rab) is None:
        return rab, weather, out
    ti = rab.folders.index(TEXTURE)
    hi = rab.folders.index(HD) if HD in rab.folders else -1
    refs: set[str] = set()
    empty = False
    for _, ms in _models(rab):
        for filename in ms.filenames:
            if filename:
                refs.add(filename.upper())
            else:
                empty = True
    by_name = {f.name: i for i, f in enumerate(rab.files)}
    keys: dict[str, list[int]] = collections.defaultdict(list)
    for i, f in enumerate(rab.files):
        if f.folder == ti:
            _req(not f.name.upper().startswith(PREFIX), f'{name}: {f.name}: an archive of its own names a pool texture')
            keys[key_of(f.name)].append(i)
    smallest = min(keys) if keys else None
    for k, at in keys.items():
        if weather:
            # looked up by name through the weather set (EDF.dll 0x18EE0D / 0x18EE21 / 0x18EFD9 / 0x18EFE9), which the
            # plugin answers from the index's aliases: no model names it, no container exclusion applies
            if len(at) != 1 or ALIAS_KEY_RE.fullmatch(k) is None:
                continue
        elif k not in refs or len(at) != 1 or (empty and k == smallest):
            continue
        f = rab.files[at[0]]
        if _ambiguous(f.name):
            continue
        lod, key_name, ext = parse(f.name)
        members = [at[0]]
        if lod and key_name in by_name:
            hd = by_name[key_name]
            if rab.files[hd].folder != hi:
                continue
            members.append(hd)
        kind = 'pair' if len(members) == 2 else 'lod' if lod else 'one'
        files = [rab.files[m] for m in members]
        out.append([k, members, kind, ext, member_digest(kind, ext, rab, members), sum(len(g.stored) for g in files)])
    return rab, weather, out


def member_digest(kind: str, ext: str, rab: Rab, members: list[int]) -> str:
    files = [rab.files[m] for m in members]
    return unit_digest(kind, ext, [(rab.folders[g.folder], g.flag, g.unk, g.stored) for g in files])


def _encoded(codec: Codec | _Inline, f: RabFile, raw: bytes, expect: bytes | None = None):  # noqa: ANN202
    """The member `f` with model bytes `raw`, stored as `f` is (CMPL or raw): a future of its RabFile."""
    if f.stored[:4] != b'CMPL':
        return _Done(RabFile(f.name, f.folder, f.flag, raw, f.unk))
    return _Then(codec.compress(raw, expect), lambda stored: RabFile(f.name, f.folder, f.flag, stored, f.unk))


def transform(data: bytes, units: list[Unit], codec: Codec | None = None) -> tuple[bytes, dict]:
    """The archive (original bytes `data`) with `units` taken out and its models naming them in the pool, and the
    recipe back: {'removed': [[index, name, folder, flag, unk0, unk1, pool member]], 'models': [[index, [[slot,
    original filename]]]]} (indices of the original). `codec`: the models' encoding on its threads."""
    rab = rab_read(data)
    removed: dict[int, str] = {}
    rename: dict[str, str] = {}
    for u in units:
        for e in u.entries:
            removed.update(zip(e.members, e.names))
            rename[e.key] = u.filename
    files = list(rab.files)
    models = []
    pending = []
    for i, ms in _models(rab):
        changes = []
        new_names = {}
        for slot, filename in enumerate(ms.filenames):
            new = rename.get(filename.upper()) if filename else None
            if new is not None:
                changes.append([slot, filename])
                new_names[slot] = new
        if changes:
            pending.append((i, _encoded(codec or _Inline, files[i], ms.rewrite(new_names))))
            models.append([i, changes])
    for i, f in pending:
        files[i] = f.result()
    out = Rab(rab.version, rab.folders, [f for i, f in enumerate(files) if i not in removed])
    _req(folder_order_ok(out) or not folder_order_ok(rab), 'the members left out of folder order')
    rows = [[i, f.name, f.folder, f.flag, f.unk[0], f.unk[1], removed[i]] for i, f in enumerate(rab.files) if i in removed]
    recipe = {'removed': rows, 'models': models}
    padding = _padding(data, rab)
    _req(padding is not None, 'unsupported RAB layout')
    if padding:
        recipe['padding'] = padding
    if MODEL not in rab.folders:
        recipe['weather'] = True                    # looked up by name: the index's aliases (state_aliases)
    return rab_write(out), recipe


def restore(pooled: bytes, recipe: dict, pool: Mapping[str, bytes], codec: Codec | None = None,
            original: bytes | None = None) -> bytes:
    """The original of a pooled archive: its members back from `pool` (stored bytes by pool member name) where they
    were, its models' filenames back. `codec`: the models' encoding on its threads; `original`: the archive this is
    expected to give (the run's check), whose models' encodings are checked rather than made again (Codec)."""
    rab = rab_read(pooled)
    files = list(rab.files)
    for i, name, folder, flag, u0, u1, member in sorted(recipe['removed']):
        _req(member in pool, f'{member}: not in the pool')
        files.insert(i, RabFile(name, folder, flag, pool[member], (u0, u1)))
    expect = _stored_at(original, [i for i, _changes in recipe['models']]) if original is not None else {}
    pending = []
    for i, changes in recipe['models']:
        f = files[i]
        raw = ModelStrings(cmpl_decompress(f.stored)).rewrite(dict(changes))
        hint = expect.get(i)
        pending.append((i, _encoded(codec or _Inline, f, raw, hint)))
    for i, f in pending:
        files[i] = f.result()
    data = rab_write(Rab(rab.version, rab.folders, files))
    if not recipe.get('padding'):
        return data
    gaps = dict(recipe['padding'])
    _req(all(type(i) is int and 0 <= i < len(files) and type(n) is int and 0 < n < 2048
             for i, n in gaps.items()), 'invalid RAB padding recipe')
    out = bytearray(data[:struct.unpack_from('<I', data, 8)[0]])
    for i, f in enumerate(files):
        out.extend(bytes(gaps.get(i, 0)))
        struct.pack_into('<Q', out, 40 + 32 * i + 24, len(out))
        out.extend(f.stored)
    return bytes(out)


def _stored_at(data: bytes, indices: list[int]) -> dict[int, bytes]:
    """Members `indices`' stored bytes of the archive `data` (rab_read's, without copying every member)."""
    count, tab = struct.unpack_from('<II', data, 20)
    out = {}
    for i in indices:
        if 0 <= i < count:
            size, off = struct.unpack_from('<4xI16xQ', data, tab + i * 0x20)
            out[i] = data[off:off + size]
    return out


def slot_problems(name: str, data: bytes, pool_keys: set[str]) -> list[str]:
    """Every model's every material slot binds: its filename is a key of the archive's own TEXTURE map, or a pool
    key (PREFIX) the pool has; an empty filename binds the map's first element, so the map is not empty."""
    rab = rab_read(data)
    ti = rab.folders.index(TEXTURE) if TEXTURE in rab.folders else -1
    local = {key_of(f.name) for f in rab.files if f.folder == ti}
    out = []
    for i, ms in _models(rab):
        for slot, filename in enumerate(ms.filenames):
            k = filename.upper()
            if (k in local if k else bool(local)) or (k.startswith(PREFIX) and k in pool_keys):
                continue
            where = 'the pool' if k.startswith(PREFIX) else 'its archive'
            out.append(f'{name}: {rab.files[i].name} slot {slot} ({filename!r}) is not in {where}')
    return out


# ------------------------------------------------------------------------------------------------ the folder


# A name-like run of a container's bytes, ASCII and UTF-16: what the map looks up by name besides its models.
RUNS = ((re.compile(rb'[A-Za-z0-9_.\-]{4,}'), 'ascii'), (re.compile(rb'(?:[A-Za-z0-9_.\-]\x00){4,}'), 'utf-16le'))
SHORTEST = 4                        # the runs' least length


def token_queries(keys: Iterable[str]) -> set[str]:
    """What excluded() asks of the containers for these archive keys: each key and its name without the extension,
    lower case (one shorter than SHORTEST no run can name)."""
    out = set()
    for k in keys:
        low = k.lower()
        out.update(q for q in (low, low.rsplit('.', 1)[0]) if len(q) >= SHORTEST)
    return out


def container_matches(data: bytes, queries: Iterable[str]) -> set[str]:
    """The `queries` container `data` (MAC / MAE / MAD; a MARC's members unpacked) names: those some name-like run of
    it (lower case) ends with. A run can start inside the bytes before the name (b'MAC\\0' + UTF-16 'tree' reads
    'Ctree'), so a name is any tail of a run, as long as SHORTEST at least; the tails share the run's last SHORTEST
    characters, so only the queries ending in those are tried."""
    import bigmap
    by_end: dict[str, list[str]] = collections.defaultdict(list)
    for q in set(queries):
        if len(q) >= SHORTEST and _RUN_CHARS.issuperset(q.encode('utf-8')):   # any other can tail no run
            by_end[q[-SHORTEST:]].append(q)
    blobs = [data]
    if data[:4] == b'MARC':
        blobs += [cmpl_decompress(d) if d[:4] == b'CMPL' else d for _, d in bigmap.Marc.parse(data).files]
    asked = {q for qs in by_end.values() for q in qs}
    found: set[str] = set()
    for b in blobs:
        for run_ in _run_tails(b, by_end):
            found.update(t for t in (run_[i:] for i in range(len(run_) - SHORTEST + 1)) if t in asked)
    return found


_RUN_CHARS = frozenset(b'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-')   # RUNS' class


def _run_tails(b: bytes, ends: Mapping[str, object]) -> set[str]:
    """RUNS' runs of `b` (lower case, decoded) whose last SHORTEST characters are a key of `ends`: the runs are
    the maximal stretches of RUNS' characters (ASCII) and of those characters each followed by a NUL byte (UTF-16, at
    either byte parity: a NUL is no run character, so a UTF-16 run's pairs cannot overlap another parity's), what the
    patterns' findall gives. With numpy, a byte (or a pair) at a time over the whole blob: the regular expressions
    spent minutes of every first install on the containers' gigabytes."""
    import numpy as np
    if len(b) < SHORTEST or not ends:
        return set()
    lut = np.zeros(256, np.bool_)
    lut[list(_RUN_CHARS)] = True
    lower = np.arange(256, dtype=np.uint32)
    lower[ord('A'):ord('Z') + 1] += 32
    want = np.array(sorted({int.from_bytes(k.encode('ascii'), 'little') for k in ends}), np.uint32)
    arr = np.frombuffer(b, np.uint8)
    run = lut[arr]
    out: set[str] = set()

    def take(mask: np.ndarray, first: int, step: int) -> None:
        """mask[k]: byte first + step * k starts a run character; the runs of SHORTEST or more whose tail is wanted."""
        edge = np.diff(mask.view(np.int8), prepend=np.int8(0), append=np.int8(0))
        starts, stops = np.flatnonzero(edge == 1), np.flatnonzero(edge == -1)
        keep = stops - starts >= SHORTEST
        starts, stops = first + step * starts[keep], first + step * stops[keep]   # byte positions, stop exclusive
        tail = np.zeros(len(stops), np.uint32)
        for k in range(SHORTEST):
            tail |= lower[arr[stops - step * (SHORTEST - k)]] << np.uint32(8 * k)
        hit = np.isin(tail, want)
        for s, e in zip(starts[hit].tolist(), stops[hit].tolist()):
            out.add(b[s:e:step].decode('ascii').lower())

    take(run, 0, 1)
    pair = run[:-1] & (arr[1:] == 0)                # a run character, then NUL
    for parity in (0, 1):
        take(pair[parity::2], parity, 2)
    return out


HASH_WORKERS = min(8, max(4, procpriority.usable_cores()))  # files hashed at once (hashlib lets go of the GIL over a big buffer)


def file_shas(paths: list[str]) -> dict[str, str]:
    """path -> the SHA-256 of its bytes (as they are on disk: not modfiles.sha256_file, which answers a pooled
    archive's original)."""
    from concurrent.futures import ThreadPoolExecutor

    with ThreadPoolExecutor(HASH_WORKERS) as ex:
        return dict(zip(paths, ex.map(modfiles.disk_digest, paths)))


class Memo:
    """What a run worked out of bytes it found before, by their SHA-256 (Mods/MEMO; remove() deletes it): each
    original archive's candidates (`candidates`: {SHA: {'version', 'weather', 'size', 'cands'}}), and each container's
    answers to the token queries asked so far ({SHA: [query]}, all against `queries`; a new query asks every container
    again). Under the code's recipe (coderecipe: this module's import closure, the frozen installer's
    asset_recipes.json): other code, nothing remembered. Every value is a function of the bytes its key hashes, so a
    hit is the very result a run of those bytes works out."""

    def __init__(self, path: str) -> None:
        import coderecipe
        self.path = path
        self.recipe = coderecipe.recipe(RECIPE_KEY, __name__.rsplit('.', 1)[-1])
        data = modfiles.load_json(path, {})
        if data.get('recipe') != self.recipe:
            data = {}
        self.analysis: dict[str, dict] = data.get('analysis', {})
        self.queries: set[str] = set(data.get('queries', []))
        self.found: dict[str, set[str]] = {k: set(v) for k, v in data.get('found', {}).items()}
        self.saved = self._value()

    def _value(self) -> dict:
        return {'recipe': self.recipe, 'analysis': self.analysis, 'queries': sorted(self.queries),
                'found': {k: sorted(v) for k, v in sorted(self.found.items())}}

    def tokens(self, paths: list[str], shas: Mapping[str, str], queries: set[str]) -> set[str]:
        """The `queries` the containers at `paths` (their SHAs `shas`) name (container_matches)."""
        if not queries <= self.queries:
            self.queries |= queries
            self.found = {}
        todo = {shas[p]: p for p in reversed(paths) if shas[p] not in self.found}   # one path per SHA (the first)
        asked = self.queries

        def scan(path: str) -> set[str]:
            with open(path, 'rb') as f:
                return container_matches(f.read(), asked)
        for sha, got in zip(todo, _parallel(scan, list(todo.values()))):
            self.found[sha] = got
        out: set[str] = set()
        for path in paths:
            out |= self.found[shas[path]]
        return out & queries

    def save(self, archives: set[str], containers: set[str]) -> None:
        """Keeps what these original archives' and containers' SHAs need (Mods/MAP now), written when it changed."""
        self.analysis = {k: v for k, v in self.analysis.items() if k in archives}
        self.found = {k: v for k, v in self.found.items() if k in containers}
        value = self._value()
        if value != self.saved:
            modfiles.save_json(self.path, value)
            self.saved = value


def _stat(path: str) -> list[int] | None:
    try:
        st = os.stat(path)
    except OSError:
        return None
    return [st.st_size, st.st_mtime_ns]


def seen(mapdir: str) -> dict[str, list[int]]:
    """Size and mtime of every file a run reads (the archives, the containers, the pool): unchanged = nothing to do."""
    if not os.path.isdir(mapdir):
        return {}
    return {fn.upper(): _stat(os.path.join(mapdir, fn)) for fn in sorted(os.listdir(mapdir))
            if fn.upper().endswith(('.RAB', *CONTAINERS))}


def archives_in(mapdir: str) -> list[str]:
    if not os.path.isdir(mapdir):
        return []
    return sorted(fn for fn in os.listdir(mapdir) if fn.upper().endswith('.RAB') and not POOL_FILE_RE.match(fn.upper()))


def groups_in(mapdir: str) -> list[int]:
    """The pool group archives on disk."""
    if not os.path.isdir(mapdir):
        return []
    return sorted(int(m.group(1), 16) for m in (POOL_FILE_RE.match(fn) for fn in os.listdir(mapdir)) if m)


def _paths(root: str) -> tuple[str, str, str, str]:
    mods = os.path.join(root, 'Mods')
    mapdir = os.path.join(mods, 'MAP')
    return mods, mapdir, os.path.join(mapdir, INDEX_FILE), os.path.join(mods, MANIFEST)


def load_manifest(path: str) -> dict:
    man = modfiles.load_json(path, {})
    man.setdefault('version', VERSION)
    man.setdefault('archives', {})
    return man


BATCH = 512 << 20                   # archive bytes a run writes after one manifest write (run, remove)


def _manifest_bytes(man: dict) -> bytes:
    """The manifest between a run's (and remove's) batches, compact (json's C encoder; modfiles.save_json's indented
    one takes seconds over its tens of MB): the run's last write is save_json's."""
    return json.dumps(man, ensure_ascii=False, separators=(',', ':')).encode('utf-8')


class _GroupBlob:
    """Zero-RAM, handle-safe lazy slice reader for one _SHARED_<KK>.RAB group archive."""

    def __init__(self, path: str) -> None:
        self.path = path
        self._refs: list[_LazyRabFile] = []

    def slice(self, offset: int, size: int) -> bytes:
        with open(self.path, 'rb') as fp:
            fp.seek(offset)
            return fp.read(size)

    def materialize(self) -> None:
        """Load every live entry referencing this file into RAM before the file is overwritten on disk."""
        pending = [f for f in self._refs if f._stored is None]
        if not pending:
            return
        with open(self.path, 'rb') as fp:
            for f in pending:
                fp.seek(f._offset)
                f._stored = fp.read(f.size)


class _LazyRabFile:
    """RabFile-compatible entry whose stored payload is read on demand without holding GBs in RAM."""

    __slots__ = ('name', 'folder', 'flag', 'unk', 'size', '_blob', '_offset', '_stored')

    def __init__(self, name: str, folder: int, flag: int, unk: tuple[int, int],
                 size: int, blob: _GroupBlob, offset: int) -> None:
        self.name = name
        self.folder = folder
        self.flag = flag
        self.unk = unk
        self.size = size
        self._blob = blob
        self._offset = offset
        self._stored: bytes | None = None
        blob._refs.append(self)

    @property
    def stored(self) -> bytes:
        if self._stored is not None:
            return self._stored
        return self._blob.slice(self._offset, self.size)

    @property
    def data(self) -> bytes:
        return cmpl_decompress(self.stored)

    def renamed(self, new_name: str) -> _LazyRabFile:
        copy = _LazyRabFile(new_name, self.folder, self.flag, self.unk, self.size, self._blob, self._offset)
        copy._stored = self._stored
        return copy


def _read_pool_lazy(mapdir: str) -> dict[str, _LazyRabFile]:
    """Read only each group archive's header table (a few KB each) instead of GBs of payloads."""
    out: dict[str, _LazyRabFile] = {}
    for k in groups_in(mapdir):
        path = os.path.join(mapdir, pool_file(k))
        with open(path, 'rb') as f:
            head = f.read(40)
            _req(len(head) == 40 and head[:4] == b'SSA\0', f'{pool_rel(k)}: not a RAB archive')
            _ver, data0, _maxst, _maxraw, cnt, tab, _srt, nfold, ftab = struct.unpack_from('<9I', head, 4)
            f.seek(0)
            hdr = f.read(data0)
        _req(len(hdr) == data0, f'{pool_rel(k)}: truncated header')
        folders = [_wstr(hdr, ftab + i * 4 + struct.unpack_from('<i', hdr, ftab + i * 4)[0]) for i in range(nfold)]
        _req(folders == POOL_FOLDERS, f'{pool_rel(k)}: folders {folders}, not {POOL_FOLDERS}')
        blob = _GroupBlob(path)
        for i in range(cnt):
            e = tab + i * 0x20
            no, size, fo, fl, u1, u2, off = struct.unpack_from('<iIIIIIQ', hdr, e)
            name = _wstr(hdr, e + no)
            _req(group_of(name) == k, f'{pool_rel(k)}: {name} is not a member of group {k:02X}')
            out[name] = _LazyRabFile(name, fo, fl, (u1, u2), size, blob, off)
    return out


def read_pool(mapdir: str) -> dict[str, RabFile]:
    """Every group archive's members, by name (each in the group its name says)."""
    out: dict[str, RabFile] = {}
    for k in groups_in(mapdir):
        with open(os.path.join(mapdir, pool_file(k)), 'rb') as f:
            rab = rab_read(f.read())
        _req(rab.folders == POOL_FOLDERS, f'{pool_rel(k)}: folders {rab.folders}, not {POOL_FOLDERS}')
        for f in rab.files:
            _req(group_of(f.name) == k, f'{pool_rel(k)}: {f.name} is not a member of group {k:02X}')
            out[f.name] = f
    return out


def split(members: Mapping[str, RabFile]) -> dict[int, dict[str, RabFile]]:
    """Pool members by group."""
    out: dict[int, dict[str, RabFile]] = collections.defaultdict(dict)
    for n, f in members.items():
        out[group_of(n)][n] = f
    return dict(out)


def pool_bytes(members: Mapping[str, RabFile], version: int) -> bytes:
    """A group archive: TEXTURE members, then HD-TEXTURE, each by name (insert_member's folder order)."""
    files = sorted(members.values(), key=lambda f: (f.folder, f.name))
    rab = Rab(version, list(POOL_FOLDERS), files)
    _req(folder_order_ok(rab), 'pool out of folder order')
    return rab_write(rab)


def pool_keys(members: Mapping[str, RabFile]) -> set[str]:
    return {key_of(f.name) for f in members.values() if f.folder == 0}


Aliases = dict[str, set[tuple[str, str]]]


def entry_aliases(arch: Archive) -> set[tuple[str, str]]:
    """A weather archive's pooled keys: (its original key, the pool key that answers it)."""
    if not arch.weather:
        return set()
    return {(e.key, key_of(e.names[0])) for u in arch.units.values() if u.group is not None for e in u.entries}


def state_aliases(state: dict | None) -> set[tuple[str, str]]:
    """The same, of a weather archive's pooled state on disk (its recipe's removed rows; an HD row repeats its pair's)."""
    if not state or not state['recipe'].get('weather'):
        return set()
    return {(key_of(row[1]), key_of(row[6])) for row in state['recipe']['removed']}


def index_bytes(groups: Mapping[str, set[int]], aliases: Mapping[str, set[tuple[str, str]]] | None = None) -> bytes:
    """The plugin's index: archive -> the groups it opens, then one `ALIAS <archive> <key> <pool key>` line per pooled
    weather texture (module docstring). A key may have two pool keys (an old and a new state of the archive)."""
    lines = [INDEX_MAGIC]
    for name in sorted(groups):
        _req(re.fullmatch(r'[\x21-\x7e]+', name) is not None, f'{name}: not a plain ASCII file name for the index')
        lines.append(' '.join([name] + [f'{k:02X}' for k in sorted(groups[name])]))
    for name in sorted(aliases or {}):
        _req(name in groups, f'{name}: aliases without groups')
        for key, pool_key in sorted(aliases[name]):
            _req(ALIAS_KEY_RE.fullmatch(key) is not None and group_of(pool_key) >= 0,
                 f'{name}: {key}: not an alias the index can carry')
            lines.append(f'{ALIAS_TOKEN} {name} {key} {pool_key}')
    return ('\n'.join(lines) + '\n').encode('ascii')


def read_index_full(path: str) -> tuple[dict[str, list[int]], Aliases] | None:
    """The index on disk: (archive -> groups, archive -> aliases); None: none, or not one."""
    if not os.path.isfile(path):
        return None
    with open(path, 'rb') as f:
        lines = f.read().decode('ascii', 'replace').split('\n')
    if not lines or lines[0] != INDEX_MAGIC:
        return None
    out: dict[str, list[int]] = {}
    aliases: Aliases = {}
    for line in lines[1:]:
        if not line:
            continue
        name, *rest = line.split(' ')
        if name == ALIAS_TOKEN:
            arch, key, pool_key = rest
            aliases.setdefault(arch, set()).add((key, pool_key))
        else:
            out[name] = [int(g, 16) for g in rest]
    return out, aliases


def read_index(path: str) -> dict[str, list[int]] | None:
    """The index's archive -> groups (None: none, or not an index)."""
    full = read_index_full(path)
    return None if full is None else full[0]


def group_units(usage: Mapping[str, frozenset[str]], sizes: Mapping[str, int], limit: int = MAX_GROUPS) -> dict[str, int]:
    """digest -> group. The units the same archives use go together (a map opens exactly what it uses); while there
    are more than `limit` groups, the one with the fewest bytes joins the group that costs the fewest needless bytes
    opened, summed over the maps (its bytes on the other's maps that do not use it, and the other's on its own).
    Numbered by their archives, so the same Mods/MAP gives the same groups."""
    by_maps: dict[frozenset[str], list[str]] = {}
    for d in sorted(usage):
        by_maps.setdefault(usage[d], []).append(d)
    groups = [(maps, sum(sizes[d] for d in ds), ds) for maps, ds in by_maps.items()]
    while len(groups) > limit:
        groups.sort(key=lambda g: (g[1], sorted(g[0]), g[2][0]))
        maps, size, ds = groups.pop(0)
        best = min(range(len(groups)),
                   key=lambda i: (size * len(groups[i][0] - maps) + groups[i][1] * len(maps - groups[i][0]), i))
        other = groups[best]
        groups[best] = (other[0] | maps, other[1] + size, sorted(other[2] + ds))
    groups.sort(key=lambda g: (sorted(g[0]), g[2][0]))
    return {d: k for k, g in enumerate(groups) for d in g[2]}


def _state(entry: dict | None, sha: str) -> dict | None:
    return next((p for p in entry['pooled'] if p['sha'] == sha), None) if entry else None


def _original(path: str, entry: dict | None, pool: Mapping[str, bytes],
              codec: Codec | None = None) -> tuple[bytes, str, dict | None]:
    """(the archive's original bytes, the SHA of what is on disk, the pooled state it is in or None)."""
    with open(path, 'rb') as f:
        data = f.read()
    real = modfiles.sha256(data)
    state = _state(entry, real)
    if state is None:
        return data, real, None
    orig = restore(data, state['recipe'], pool, codec)
    _req(modfiles.sha256(orig) == entry['sha'], f'{os.path.basename(path)}: the pooled archive does not restore to its original')
    return orig, real, state


def _state_groups(state: dict | None) -> set[int]:
    return {group_of(row[6]) for row in state['recipe']['removed']} if state else set()


def read_original(root: str, path: str) -> bytes:
    """The map archive at `path` (in game `root`'s Mods/MAP) as its writer made it: a pooled one restored from the
    groups its state took textures to (only those are read), any other as it is on disk. What a writer that changes an
    archive the pool may have rewritten reads (tools/make_map_underlay.py's clone pass, the blocks' textures)."""
    # An offline reader may inspect the isolated All Forces tree while the game is unmounted.
    # Read the manifest and shared textures from the profile containing this archive.
    _mods, mapdir, _index, man_path = _paths(root)
    isolated_map = os.path.join(root, modfiles.AF_DIR, 'MAP')
    if os.path.normcase(os.path.dirname(os.path.abspath(path))) == os.path.normcase(os.path.abspath(isolated_map)):
        mapdir, man_path = isolated_map, os.path.join(root, modfiles.AF_DIR, MANIFEST)
    with open(path, 'rb') as f:
        data = f.read()
    entry = load_manifest(man_path)['archives'].get(os.path.basename(path).upper())
    state = _state(entry, modfiles.sha256(data))
    if state is None:
        return data
    pool: dict[str, RabFile] = {}
    for k in sorted(_state_groups(state)):
        _req(os.path.isfile(os.path.join(mapdir, pool_file(k))), f'{pool_rel(k)}: missing, {os.path.basename(path)} '
             'names its textures')
        with open(os.path.join(mapdir, pool_file(k)), 'rb') as f:
            pool.update((m.name, m) for m in rab_read(f.read()).files)
    orig = restore(data, state['recipe'], _Stored(pool))
    _req(modfiles.sha256(orig) == entry['sha'], f'{os.path.basename(path)}: the pooled archive does not restore to its original')
    return orig


class _Stored(Mapping[str, bytes]):
    """Pool member name -> stored bytes, over RabFiles."""

    def __init__(self, members: Mapping[str, RabFile]) -> None:
        self.members = members

    def __getitem__(self, k: str) -> bytes:
        return self.members[k].stored

    def __iter__(self):  # noqa: ANN204
        return iter(self.members)

    def __len__(self) -> int:
        return len(self.members)


def _put_groups(led: ledger.Ledger, members: Mapping[str, RabFile], before: Mapping[str, RabFile], version: int) -> bool:
    """Writes each group archive whose members differ from `before`'s; True: one was written."""
    now, was = split(members), split(before)
    dirty = [k for k in sorted(now) if set(now[k]) != set(was.get(k, {}))]
    if not dirty:
        return False
    # Materialize any lazy entries still pointing at a group archive before that archive is overwritten on disk.
    dirty_paths = {os.path.normcase(os.path.abspath(led.disk(pool_rel(k)))) for k in dirty}
    seen_blobs: set[int] = set()
    for src in (before, members):
        for f in src.values():
            if isinstance(f, _LazyRabFile) and id(f._blob) not in seen_blobs:
                if os.path.normcase(os.path.abspath(f._blob.path)) in dirty_paths:
                    seen_blobs.add(id(f._blob))
                    f._blob.materialize()
    for k in dirty:
        led.put(OWNER, pool_rel(k), pool_bytes(now[k], version))
    return True


def _put_index(led: ledger.Ledger, path: str, groups: Mapping[str, set[int]],
               aliases: Mapping[str, set[tuple[str, str]]] | None = None) -> bool:
    data = index_bytes(groups, aliases)
    if not os.path.isfile(path) or modfiles.sha256_file(path) != modfiles.sha256(data):
        led.put(OWNER, INDEX_REL, data)
        return True
    return False


def removed_pairs(units: Iterable[Unit]) -> set[tuple[int, str]]:
    """(member index of the original, pool member) of every member `units` take out of an archive: what a pooled
    state's recipe records of them (its 'removed' rows' first and last fields)."""
    return {(m, n) for u in units for e in u.entries for m, n in zip(e.members, e.names)}


# ------------------------------------------------------------------------------------------------ run / remove


def run(root: str, write: bool = True, log: Callable[[str], None] = print) -> dict:
    """Pools the shared textures of game `root`'s Mods/MAP (write=False: everything in memory, nothing written; the
    estimate). Returns {'before', 'after': Mods/MAP's bytes, 'archives': pooled archives, 'pool': pool members,
    'pool_size', 'groups', 'per_archive', 'open': pool bytes each map opens, 'skipped': nothing written, 'current':
    archives found already pooled as this run pools them}.

    Every run reads what is on disk now: each archive's and container's bytes are hashed (file_shas), an archive's
    state is the pooled state of the manifest its SHA is (else it is an original, as its writer wrote it), the pool's
    groups are read. What the archives and containers give is worked out of their bytes once (Memo, by SHA): an
    install whose map writers wrote the same bytes again (their own skip checks see the original through the
    manifest, modfiles.sha256_file) restores nothing and analyses nothing. An archive whose pooled state on disk takes
    out exactly the members this pooling does, into the same pool members, is that pooling (the recipe and the bytes
    are a function of the original and those): it is left as it is; any other is pooled from its original again."""
    mods, mapdir, index_path, man_path = _paths(root)
    led = ledger.Ledger(root)
    has_man = os.path.isfile(man_path)
    raw_man = modfiles.load_json(man_path, {})
    same_version = raw_man.get('version', VERSION) == VERSION
    man_dirty = (not has_man) or (raw_man.get('version') != VERSION) or ('seen' in raw_man)
    man = dict(raw_man)
    man['version'] = VERSION                        # an older manifest's states restore as they are, none is kept as
    man.setdefault('archives', {})                  # it is (its recipe may differ); the index is rewritten
    man.pop('seen', None)                           # the stat stamp of the runs before 2026-12-02
    before = sum(s[0] for s in seen(mapdir).values() if s)
    ours_rels = [pool_rel(k) for k in groups_in(mapdir)] + ([INDEX_REL] if os.path.isfile(index_path) else [])
    if ours_rels:
        led.hash_ahead(ours_rels, HASH_WORKERS)
    foreign = [r for r in ours_rels if led.blocked(OWNER, r)]   # ledger.Ledger.blocked: one rule for every writer
    if foreign:
        _req(not man['archives'], f'{foreign[0]}: another tool wrote it, and archives name the pool\'s textures')
        log(f'{foreign[0]}: another tool\'s file; the map texture pool is not built')
        return {'before': before, 'after': before, 'archives': 0, 'skipped': True, 'current': 0}
    names = archives_in(mapdir)
    packs = map_pack_index.packs(mapdir)            # objects' packs: their bytes are listed by their users, never pooled
    containers = sorted(os.path.join(mapdir, fn) for fn in os.listdir(mapdir)
                        if fn.upper().endswith(CONTAINERS) and fn.upper()[:-4] not in packs) if os.path.isdir(mapdir) else []
    shas = file_shas([os.path.join(mapdir, fn) for fn in names] + containers)
    memo = Memo(os.path.join(mods, MEMO))
    old = _read_pool_lazy(mapdir)
    with Codec() as codec:
        return _run(root, write, led, man_dirty, man, same_version, before, names, containers, packs, shas, memo, old, codec)


def _run(root: str, write: bool, led: ledger.Ledger, man_dirty: bool, man: dict, same_version: bool, before: int,
         names: list[str], containers: list[str], packs: set[str], shas: dict[str, str], memo: Memo, old: Mapping[str, object],
         codec: Codec) -> dict:
    """run(), from the files' SHAs and the pool on disk on, the models encoded on `codec`'s threads."""
    mods, mapdir, index_path, man_path = _paths(root)
    present = {n.upper() for n in names}
    old_bare = {bare(n): n for n in old}
    old_stored = _Stored(old)
    states: dict[str, dict | None] = {}
    infos: dict[str, tuple[str, dict]] = {}         # archive -> (its original's SHA, Memo.analysis's value)
    analyse_now: dict[str, tuple[str, str, dict | None]] = {}   # original SHA -> (archive, path, manifest entry)
    for fn in names:
        name = fn.upper()
        rel = f'MAP/{name}'
        path = os.path.join(mapdir, fn)
        entry = man['archives'].get(name)
        state = _state(entry, shas[path])
        states[name] = state
        stem = name[:-4]
        ours = [o for o in led.owners(rel) if o not in (ledger.LEGACY, OWNER)]
        orig = entry['sha'] if state else shas[path]
        # the archive as its step wrote it (ledger.Ledger.state CURRENT; `orig`: a pooled one's original): an earlier
        # product of ours left over (STALE) its step wrote anew before this one, or the installer swept it
        if stem in packs or not ours or led.files[ledger.key(rel)].get('sha') != orig \
                or not any(f'{stem}{c}' in present or os.path.isfile(os.path.join(mapdir, stem + c)) for c in CONTAINERS):
            continue                                # not a map's, not ours as we wrote it, or no container to read its names from
        if orig not in memo.analysis:
            analyse_now.setdefault(orig, (name, path, entry))
        infos[name] = (orig, {})

    def analyse_one(orig: str) -> dict:
        name, path, entry = analyse_now[orig]
        data, _real, _state_now = _original(path, entry, old_stored, codec)
        _req(modfiles.sha256(data) == orig, f'{name}: changed while the pool was read')
        rab, weather, cands = candidates(name, data)
        return {'version': rab.version, 'weather': weather, 'size': len(data), 'cands': cands}
    memo.analysis.update(zip(analyse_now, _ordered(analyse_one, list(analyse_now), ahead=WORKERS)))
    infos = {name: (orig, memo.analysis[orig]) for name, (orig, _none) in infos.items()}
    queries = token_queries(c[0] for _o, info in infos.values() if not info['weather'] for c in info['cands'])
    tokens = memo.tokens(containers, shas, queries)
    archives = {name: build_archive(name, orig, info['version'], info['weather'], info['cands'], tokens)
                for name, (orig, info) in infos.items()}
    first: dict[str, str] = {}                      # digest -> the first archive with it
    for name, a in archives.items():
        for d in a.units:
            first.setdefault(d, name)
    count = collections.Counter(d for a in archives.values() for d in a.units)
    chosen = {d for d, c in count.items() if c >= 2}
    usage = {d: frozenset(n for n, a in archives.items() if d in a.units) for d in chosen}
    groups = group_units(usage, {d: archives[first[d]].units[d].size for d in chosen}, MAX_GROUPS)
    for a in archives.values():
        for d, u in a.units.items():
            if d in chosen:
                u.set_group(groups[d])
    short: dict[str, str] = {}
    new: dict[str, RabFile] = {}
    version = next((archives[first[d]].version for d in sorted(chosen)), 0x200)
    fetch: dict[str, list[str]] = collections.defaultdict(list)   # archive -> the units the pool lacks, from its original
    for d in sorted(chosen):
        _req(short.setdefault(d[:16], d) == d, f'two textures share the pool name {PREFIX}..{d[:16].upper()}')
        names_d = archives[first[d]].units[d].entries[0].names
        if all(bare(n) in old_bare for n in names_d):
            for n in names_d:
                f = old[old_bare[bare(n)]]
                new[n] = f.renamed(n) if isinstance(f, _LazyRabFile) else RabFile(n, f.folder, f.flag, f.stored, f.unk)
        else:
            fetch[first[d]].append(d)
    def fetch_one(name: str) -> dict[str, RabFile]:
        data, _real, _st = _original(os.path.join(mapdir, name), man['archives'].get(name), old_stored, codec)
        rab = rab_read(data)
        out: dict[str, RabFile] = {}
        for d in fetch[name]:
            u = archives[name].units[d]
            e = u.entries[0]
            _req(member_digest(u.kind, u.ext, rab, e.members) == d, f'{name}: its members {e.members} are not unit {d[:16]}')
            for k, (n, m) in enumerate(zip(e.names, e.members)):   # a pair's HD in HD-TEXTURE, the rest in TEXTURE
                f = rab.files[m]
                out[n] = RabFile(n, 1 if k == 1 else 0, f.flag, f.stored, f.unk)
        return out
    for got in _parallel(fetch_one, sorted(fetch)):
        new.update(got)
    keys_of_group = {k: pool_keys(m) for k, m in split(new).items()}
    size_of_group = {k: sum(f.size if isinstance(f, _LazyRabFile) else len(f.stored) for f in m.values())
                     for k, m in split(new).items()}
    uses = {n: {groups[d] for d in a.units if d in chosen} for n, a in archives.items()}
    uses = {n: g for n, g in uses.items() if g}
    aliases = {n: a for n, a in ((n, entry_aliases(a)) for n, a in archives.items()) if a}
    pooled_size = 0
    pooled_count = 0
    current = 0
    wrote = False
    report_archives: dict[str, list[int]] = {}
    # The pool first, with everything an archive on disk still needs (its pooled state's members), and an index that
    # opens both states' groups: a crash anywhere below leaves every archive restorable and its textures found.
    superset = dict(new)
    for state in states.values():
        for row in state['recipe']['removed'] if state else ():
            superset.setdefault(row[6], old[row[6]])
    if write and superset:
        wrote |= _put_groups(led, superset, old, version)
        both = {n: uses.get(n, set()) | _state_groups(s) for n, s in states.items()}
        both_aliases = {n: aliases.get(n, set()) | state_aliases(s) for n, s in states.items()}
        wrote |= _put_index(led, index_path, {n: g for n, g in both.items() if g},
                            {n: a for n, a in both_aliases.items() if a})
    lookup = _Stored(superset)
    todo: list[tuple[str, list[Unit], dict | None]] = []   # (file name, units, manifest entry) to pool or restore
    for fn in names:
        name = fn.upper()
        units = [u for d, u in archives[name].units.items() if d in chosen] if name in archives else []
        state = states[name]
        if not units and state is None:
            continue
        path = os.path.join(mapdir, fn)
        entry = man['archives'].get(name)
        if units and state is not None and same_version and archives[name].weather == bool(state['recipe'].get('weather')) \
                and {(row[0], row[6]) for row in state['recipe']['removed']} == removed_pairs(units):
            # on disk (its SHA is the state's): this very pooling of this very original; its members are in `new`
            size = os.path.getsize(path)
            pooled_size += size
            pooled_count += 1
            current += 1
            report_archives[name] = [infos[name][1]['size'], size, len(units)]
            if len(entry['pooled']) != 1 or entry['pooled'][0] is not state:
                man['archives'][name] = {'sha': entry['sha'], 'pooled': [state]}
                man_dirty = True
            continue
        todo.append((fn, units, entry))

    def pool_one(job: tuple[str, list[Unit], dict | None]) -> dict:
        """One archive, on a thread: its original, and its pooled bytes checked (none: back to its original)."""
        fn, units, entry = job
        name = fn.upper()
        data, real, state = _original(os.path.join(mapdir, fn), entry, lookup, codec)
        # its original's SHA: what is on disk, or what its pooled state restored to (checked in _original)
        out = {'fn': fn, 'name': name, 'data': data, 'real': real, 'state': state,
               'sha': real if state is None else entry['sha']}
        if not units:
            return out
        pooled, recipe = transform(data, units, codec)
        _req(restore(pooled, recipe, lookup, codec, data) == data,
             f'{name}: the pooled archive would not restore to its original')
        reachable = set().union(*(keys_of_group[k] for k in uses[name]))
        problems = slot_problems(name, pooled, reachable) + \
            [f'{name}: {k} answers with {pk}, which the pool lacks' for k, pk in sorted(aliases.get(name, ()))
             if pk not in reachable]
        _req(not problems, '; '.join(problems[:5]))
        out.update(size=len(data), data=None, pooled=pooled, psha=modfiles.sha256(pooled), recipe=recipe, units=len(units))
        return out

    # Written in batches, on a thread of their own while the next archives are worked: the manifest first, with both
    # states of every archive of the batch (a crash before an archive's write leaves its old state recognised), then
    # the batch's archives (an original back: its entry goes at the next manifest write; until then its SHA is no
    # state's). One batch is written at a time, in order: a batch's manifest names the batch before in its new state.
    from concurrent.futures import ThreadPoolExecutor
    batch: list[dict] = []
    compact = [False]                               # the manifest on disk is _manifest_bytes'
    writing = None                                  # the batch being written (a future)

    def write_batch(manifest: bytes | None, files: list[tuple[str, bytes]]) -> None:
        if manifest is not None:
            modfiles.atomic_write(man_path, manifest)
        for path, data in files:
            modfiles.atomic_write(path, data)

    def flush() -> None:
        nonlocal wrote, writing, man_dirty
        if not batch:
            return
        man_dirty = True
        writes = [r for r in batch if r.get('pooled') is None or r['real'] != r['psha']]
        manifest = None
        if any(r.get('pooled') is not None for r in writes):
            manifest = _manifest_bytes(man)
            compact[0] = True
        files = [(os.path.join(mapdir, r['fn']), r['data'] if r.get('pooled') is None else r['pooled']) for r in writes]
        if writing is not None:
            writing.result()
        writing = writer.submit(write_batch, manifest, files)
        wrote |= bool(files)
        for r in batch:
            if r.get('pooled') is None:
                del man['archives'][r['name']]
            else:
                man['archives'][r['name']]['pooled'] = [r['mine']]
        batch.clear()

    with ThreadPoolExecutor(1) as writer:
        for r in _ordered(pool_one, todo):
            name = r['name']
            if r.get('pooled') is None:             # pooled before, nothing to pool now: back to its original
                if write:
                    batch.append(r)
            else:
                pooled_size += len(r['pooled'])
                pooled_count += 1
                report_archives[name] = [r['size'], len(r['pooled']), r['units']]
                if write:
                    r['mine'] = {'sha': r['psha'], 'recipe': r['recipe']}
                    man['archives'][name] = {'sha': r['sha'], 'pooled': ([r['state']] if r['state'] and r['real'] != r['psha']
                                                                         else []) + [r['mine']]}
                    batch.append(r)
            if sum(len(x['pooled'] if x.get('pooled') is not None else x['data']) for x in batch) >= BATCH:
                flush()
        flush()
        if writing is not None:
            writing.result()
    for name in [n for n in man['archives'] if n not in present]:
        del man['archives'][name]                   # its writer removed it since
        man_dirty = True
    if write:
        # The manifest (every archive in its final state) before the pool loses what only the old states needed.
        if man['archives']:
            if man_dirty or not os.path.isfile(man_path) or compact[0]:
                modfiles.save_json(man_path, man)
                wrote = True
        elif os.path.isfile(man_path):
            os.remove(man_path)                     # nothing pooled: no manifest (nor a pool) left behind
            wrote = True
        if new:
            wrote |= _put_index(led, index_path, uses, aliases)
            wrote |= _put_groups(led, new, superset, version)
        gone = [pool_rel(k) for k in groups_in(mapdir) if k not in size_of_group] + \
            ([INDEX_REL] if not new and os.path.isfile(index_path) else [])
        if gone:
            led.release(OWNER, gone)
            wrote = True
        memo.save({orig for orig, _info in infos.values()}, {shas[p] for p in containers})
        after = sum(s[0] for s in seen(mapdir).values() if s)
        pool_size = sum(os.path.getsize(os.path.join(mapdir, pool_file(k))) for k in groups_in(mapdir))
    else:
        untouched = sum(os.path.getsize(os.path.join(mapdir, fn)) for fn in names if fn.upper() not in report_archives)
        others = sum(s[0] for k, s in seen(mapdir).items() if s and not k.endswith('.RAB'))
        pool_size = sum(len(pool_bytes(m, version)) for m in split(new).values())
        after = untouched + others + pooled_size + pool_size
    # What each map opens of the pool: one pool held open (the design before groups) opens all of it on every map;
    # its groups; the textures its models name alone (the least any pool could).
    total = sum(size_of_group.values())
    unit_size = {d: archives[first[d]].units[d].size for d in chosen}
    opened = {n: [sum(size_of_group[k] for k in g), sum(unit_size[d] for d in archives[n].units if d in chosen)]
              for n, g in uses.items()}
    each = [o[0] for o in opened.values()] or [0]
    return {'before': before, 'after': after, 'archives': pooled_count, 'pool': len(new), 'pool_size': pool_size,
            'units': len(chosen), 'groups': len(size_of_group), 'per_archive': report_archives,
            'open': {'single_pool': total, 'max': max(each), 'mean': sum(each) // len(each), 'per_archive': opened},
            'skipped': not wrote, 'current': current}


def remove(root: str) -> list[str]:
    """Every pooled archive back to its original, the pool and the index deleted, the manifest too. Returns the
    paths written or deleted."""
    mods, mapdir, index_path, man_path = _paths(root)
    memo_path = os.path.join(mods, MEMO)
    if os.path.isfile(memo_path):
        os.remove(memo_path)                        # what the runs worked out: nothing the game reads
    if not os.path.isfile(man_path) and not groups_in(mapdir) and not os.path.isfile(index_path):
        return []
    man = load_manifest(man_path)
    pool = _Stored(read_pool(mapdir)) if man['archives'] else {}
    out = []
    names = sorted(man['archives'])
    entries = {name: man['archives'][name] for name in names}
    with Codec() as codec:
        def original(name: str) -> tuple[str, bytes | None]:
            path = os.path.join(mapdir, name)
            if not os.path.isfile(path):
                return name, None
            data, _real, state = _original(path, entries[name], pool, codec)
            return name, data if state is not None else None
        # each archive back, then its entry gone (a batch of them at a time): until then its SHA is no state's
        done, size = [], 0
        for k, (name, data) in enumerate(_ordered(original, names), 1):
            if data is not None:
                path = os.path.join(mapdir, name)
                modfiles.atomic_write(path, data)
                out.append(path)
                size += len(data)
            done.append(name)
            if size >= BATCH or k == len(names):
                for n in done:
                    del man['archives'][n]
                modfiles.atomic_write(man_path, _manifest_bytes(man))
                done, size = [], 0
    deleted, _kept = ledger.Ledger(root).release(OWNER, [pool_rel(k) for k in groups_in(mapdir)] + [INDEX_REL])
    out += deleted
    if os.path.isfile(man_path):
        os.remove(man_path)
        out.append(man_path)
    return out


def install(root: str, enabled: bool) -> list[str]:
    """The installer's step: the lines to print."""
    from i18n import tr
    if not enabled:
        return [tr('还原/删除（MapTexturePool=0）', 'Restoring / deleting (MapTexturePool=0)') + f' {p}' for p in remove(root)]
    r = run(root, log=print)
    if r['skipped'] and r['current']:
        return [tr('地图贴图共享池：已是当前版本（{r_current} 个地图包、{r_groups} 组共享包按内容核对过，未写盘）',
                   'Map texture pool: up to date ({r_current} map archives and '
                   '{r_groups} groups checked by content, nothing written)').format(r_current=r['current'], r_groups=r['groups'])]
    if r['skipped']:
        return []
    mb = 1 << 20
    o = r['open']
    return [tr('地图贴图共享池：{r_archives} 个地图包共用 {r_pool} 个贴图（{r_groups} 组 MAP/_SHARED_*.RAB，'
               '共 {r_pool_size_mb:.0f} MB，每张地图只开用到的组：最多 {o_max_mb:.0f} MB）'
               '，Mods/MAP {r_before_mb:.0f} MB → {r_after_mb:.0f} MB',
               'Map texture pool: {r_archives} map archives share {r_pool} '
               'textures ({r_groups} groups MAP/_SHARED_*.RAB, {r_pool_size_mb:.0f} '
               'MB; a map opens only its groups, at most {o_max_mb:.0f} '
               'MB), Mods/MAP {r_before_mb:.0f} MB -> {r_after_mb:.0f} MB').format(r_archives=r['archives'], r_pool=r['pool'], r_groups=r['groups'], r_pool_size_mb=r['pool_size'] / mb, o_max_mb=o['max'] / mb, r_before_mb=r['before'] / mb, r_after_mb=r['after'] / mb)]


def problems(root: str) -> list[str]:
    """The offline check: every model of every Mods/MAP archive binds every material slot (its archive or a pool group
    the index opens for it), every pooled archive restores to its original, every indexed group exists."""
    mods, mapdir, index_path, man_path = _paths(root)
    members = read_pool(mapdir)
    by_group = {k: pool_keys(m) for k, m in split(members).items()}
    full = read_index_full(index_path)
    out = []
    if full is None and (members or os.path.isfile(index_path)):
        out.append(f'{INDEX_REL}: missing or not an index')
    index, index_aliases = full or ({}, {})
    for name, gs in sorted(index.items()):
        out += [f'{INDEX_REL}: {name} opens group {k:02X}, which is not there' for k in gs if k not in by_group]
    man = load_manifest(man_path)
    for fn in archives_in(mapdir):
        path = os.path.join(mapdir, fn)
        with open(path, 'rb') as f:
            data = f.read()
        reachable = set().union(*(by_group.get(k, set()) for k in index.get(fn.upper(), [])))
        out += slot_problems(fn.upper(), data, reachable)
        entry = man['archives'].get(fn.upper())
        state = _state(entry, modfiles.sha256(data))
        # a pooled weather archive: every texture it lost answers through an alias to a pool texture its groups hold
        have = index_aliases.get(fn.upper(), set())
        out += [f'{fn.upper()}: {k} has no alias to a pool texture it opens' for k in sorted({k for k, _ in state_aliases(state)})
                if not any(a == k and pk in reachable for a, pk in have)]
        if state is not None:
            try:
                ok = modfiles.sha256(restore(data, state['recipe'], _Stored(members))) == entry['sha']
            except PoolError as e:
                out.append(f'{fn.upper()}: {e}')
                continue
            if not ok:
                out.append(f'{fn.upper()}: does not restore to its original')
    return out


def main(argv: list[str]) -> int:
    if len(argv) >= 2 and argv[0] == 'check':
        found = problems(argv[1])
        for p in found:
            print(p)
        print(f'{len(found)} problems')
        return 1 if found else 0
    if len(argv) >= 2 and argv[0] == 'estimate':
        r = run(argv[1], write=False)
        mb = 1 << 20
        o = r['open']
        print(f'Mods/MAP {r["before"] / mb:.0f} MB -> {r["after"] / mb:.0f} MB '
              f'({(r["before"] - r["after"]) / mb:.0f} MB saved); {r["archives"]} archives, {r["units"]} units, '
              f'{r["pool"]} pool members in {r["groups"]} groups, pool {r["pool_size"] / mb:.0f} MB')
        print(f'pool bytes a map opens: one pool {o["single_pool"] / mb:.0f} MB on every map; groups: '
              f'at most {o["max"] / mb:.0f} MB, mean {o["mean"] / mb:.0f} MB')
        if '--out' in argv:
            with open(argv[argv.index('--out') + 1], 'w', encoding='utf-8') as f:
                json.dump(r, f, indent=1)
        return 0
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
