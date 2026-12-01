"""The map texture pool (docs/plan-2026-11-29-map-redesign.md B1): the installer's last step over Mods/MAP.

A texture two or more of the installed map archives carry byte for byte the same is kept once, in one of the pool's
group archives MAP/_SHARED_<KK>.RAB; each archive loses its copy and its models name the pool's instead. The plugin's
texture lookup (EDF.dll 0x110F640 / 0x110F70F, docs/map-redesign-re-rabtex.md) looks a key the archive does not have up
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
import sys
from dataclasses import dataclass, field
from typing import Callable, Mapping

import ledger
import modfiles
from mdb import Rab, RabFile, cmpl_compress, folder_order_ok, mdb_read, mdb_write, rab_read, rab_write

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


def _models(rab: Rab) -> list[tuple[int, object]]:
    if MODEL not in rab.folders:
        return []
    mi = rab.folders.index(MODEL)
    return [(i, mdb_read(f.stored)) for i, f in enumerate(rab.files) if f.folder == mi]


def excluded(key: str, tokens: set[str]) -> bool:
    low = key.lower()
    return (low in tokens or low.rsplit('.', 1)[0] in tokens or key.endswith(CONTAINER_SUFFIXES)
            or key in CONTAINER_NAMES)


def analyse(name: str, data: bytes, tokens: set[str]) -> Archive:
    """The eligible units of archive `name` (its original bytes `data`), each with its members (Unit.files)."""
    rab = rab_read(data)
    weather = TEXTURE in rab.folders and MODEL not in rab.folders
    arch = Archive(name.upper(), modfiles.sha256(data), rab.version, {}, weather)
    if TEXTURE not in rab.folders or (MODEL not in rab.folders and not weather):
        return arch
    ti = rab.folders.index(TEXTURE)
    hi = rab.folders.index(HD) if HD in rab.folders else -1
    refs: set[str] = set()
    empty = False
    for _, md in _models(rab):
        for t in md.textures:
            if t.filename:
                refs.add(t.filename.upper())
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
        elif k not in refs or len(at) != 1 or (empty and k == smallest) or excluded(k, tokens):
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
        digest = unit_digest(kind, ext, [(rab.folders[g.folder], g.flag, g.unk, g.stored) for g in files])
        unit = arch.units.setdefault(digest, Unit(digest, kind, ext, sum(len(g.stored) for g in files), files=files))
        unit.entries.append(Entry(k, members, pool_names(digest, kind, ext)))
    return arch


def transform(data: bytes, units: list[Unit]) -> tuple[bytes, dict]:
    """The archive (original bytes `data`) with `units` taken out and its models naming them in the pool, and the
    recipe back: {'removed': [[index, name, folder, flag, unk0, unk1, pool member]], 'models': [[index, [[slot,
    original filename]]]]} (indices of the original)."""
    rab = rab_read(data)
    removed: dict[int, str] = {}
    rename: dict[str, str] = {}
    for u in units:
        for e in u.entries:
            removed.update(zip(e.members, e.names))
            rename[e.key] = u.filename
    files = list(rab.files)
    models = []
    for i, md in _models(rab):
        changes = []
        for slot, t in enumerate(md.textures):
            new = rename.get(t.filename.upper()) if t.filename else None
            if new is not None:
                changes.append([slot, t.filename])
                t.filename = new
        if changes:
            f = files[i]
            raw = mdb_write(md)
            files[i] = RabFile(f.name, f.folder, f.flag, cmpl_compress(raw) if f.stored[:4] == b'CMPL' else raw, f.unk)
            models.append([i, changes])
    out = Rab(rab.version, rab.folders, [f for i, f in enumerate(files) if i not in removed])
    _req(folder_order_ok(out) or not folder_order_ok(rab), 'the members left out of folder order')
    rows = [[i, f.name, f.folder, f.flag, f.unk[0], f.unk[1], removed[i]] for i, f in enumerate(rab.files) if i in removed]
    recipe = {'removed': rows, 'models': models}
    if MODEL not in rab.folders:
        recipe['weather'] = True                    # looked up by name: the index's aliases (state_aliases)
    return rab_write(out), recipe


def restore(pooled: bytes, recipe: dict, pool: Mapping[str, bytes]) -> bytes:
    """The original of a pooled archive: its members back from `pool` (stored bytes by pool member name) where they
    were, its models' filenames back."""
    rab = rab_read(pooled)
    files = list(rab.files)
    for i, name, folder, flag, u0, u1, member in sorted(recipe['removed']):
        _req(member in pool, f'{member}: not in the pool')
        files.insert(i, RabFile(name, folder, flag, pool[member], (u0, u1)))
    for i, changes in recipe['models']:
        f = files[i]
        md = mdb_read(f.stored)
        for slot, filename in changes:
            md.textures[slot].filename = filename
        raw = mdb_write(md)
        files[i] = RabFile(f.name, f.folder, f.flag, cmpl_compress(raw) if f.stored[:4] == b'CMPL' else raw, f.unk)
    return rab_write(Rab(rab.version, rab.folders, files))


def slot_problems(name: str, data: bytes, pool_keys: set[str]) -> list[str]:
    """Every model's every material slot binds: its filename is a key of the archive's own TEXTURE map, or a pool
    key (PREFIX) the pool has; an empty filename binds the map's first element, so the map is not empty."""
    rab = rab_read(data)
    ti = rab.folders.index(TEXTURE) if TEXTURE in rab.folders else -1
    local = {key_of(f.name) for f in rab.files if f.folder == ti}
    out = []
    for i, md in _models(rab):
        for slot, t in enumerate(md.textures):
            k = t.filename.upper()
            if (k in local if k else bool(local)) or (k.startswith(PREFIX) and k in pool_keys):
                continue
            where = 'the pool' if k.startswith(PREFIX) else 'its archive'
            out.append(f'{name}: {rab.files[i].name} slot {slot} ({t.filename!r}) is not in {where}')
    return out


# ------------------------------------------------------------------------------------------------ the folder


def container_tokens(mapdir: str) -> set[str]:
    """Every name-like string (lower case) of the maps' containers (MAC / MAE / MAD, their MARC members unpacked),
    ASCII and UTF-16: what the map looks up by name besides its models."""
    import bigmap
    from mdb import cmpl_decompress
    tokens: set[str] = set()
    for fn in sorted(os.listdir(mapdir)):
        if not fn.upper().endswith(CONTAINERS):
            continue
        with open(os.path.join(mapdir, fn), 'rb') as f:
            blobs = [f.read()]
        if blobs[0][:4] == b'MARC':
            blobs += [cmpl_decompress(d) if d[:4] == b'CMPL' else d for _, d in bigmap.Marc.parse(blobs[0]).files]
        for b in blobs:
            found = {s.decode('ascii').lower() for s in re.findall(rb'[A-Za-z0-9_.\-]{4,}', b)}
            found |= {s.decode('utf-16le').lower() for s in re.findall(rb'(?:[A-Za-z0-9_.\-]\x00){4,}', b)}
            # a run can start inside the bytes before the name (b'MAC\0' + UTF-16 'tree' reads 'Ctree'): its tails too
            tokens.update(t[i:] for t in found for i in range(len(t) - 3))
    return tokens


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


def _original(path: str, entry: dict | None, pool: Mapping[str, bytes]) -> tuple[bytes, str, dict | None]:
    """(the archive's original bytes, the SHA of what is on disk, the pooled state it is in or None)."""
    with open(path, 'rb') as f:
        data = f.read()
    real = modfiles.sha256(data)
    state = _state(entry, real)
    if state is None:
        return data, real, None
    orig = restore(data, state['recipe'], pool)
    _req(modfiles.sha256(orig) == entry['sha'], f'{os.path.basename(path)}: the pooled archive does not restore to its original')
    return orig, real, state


def _state_groups(state: dict | None) -> set[int]:
    return {group_of(row[6]) for row in state['recipe']['removed']} if state else set()


def read_original(root: str, path: str) -> bytes:
    """The map archive at `path` (in game `root`'s Mods/MAP) as its writer made it: a pooled one restored from the
    groups its state took textures to (only those are read), any other as it is on disk. What a writer that changes an
    archive the pool may have rewritten reads (tools/make_map_underlay.py's clone pass, the blocks' textures)."""
    _mods, mapdir, _index, man_path = _paths(root)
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


def _put_groups(led: ledger.Ledger, members: Mapping[str, RabFile], before: Mapping[str, RabFile], version: int) -> None:
    """Writes each group archive whose members differ from `before`'s."""
    now, was = split(members), split(before)
    for k in sorted(now):
        if set(now[k]) != set(was.get(k, {})):
            led.put(OWNER, pool_rel(k), pool_bytes(now[k], version))


def _put_index(led: ledger.Ledger, path: str, groups: Mapping[str, set[int]],
               aliases: Mapping[str, set[tuple[str, str]]] | None = None) -> None:
    data = index_bytes(groups, aliases)
    if not os.path.isfile(path) or modfiles.sha256_file(path) != modfiles.sha256(data):
        led.put(OWNER, INDEX_REL, data)


# ------------------------------------------------------------------------------------------------ run / remove


def run(root: str, write: bool = True, log: Callable[[str], None] = print) -> dict:
    """Pools the shared textures of game `root`'s Mods/MAP (write=False: everything in memory, nothing written; the
    estimate). Returns {'before', 'after': Mods/MAP's bytes, 'archives': pooled archives, 'pool': pool members,
    'pool_size', 'groups', 'per_archive', 'open': pool bytes each map opens, 'skipped': nothing to do}."""
    mods, mapdir, index_path, man_path = _paths(root)
    led = ledger.Ledger(root)
    man = load_manifest(man_path)
    before = sum(s[0] for s in seen(mapdir).values() if s)
    if write and os.path.isfile(man_path) and man.get('seen') == seen(mapdir) and man['version'] == VERSION:
        return {'before': before, 'after': before, 'archives': len(man['archives']), 'skipped': True}
    man['version'] = VERSION                        # an older manifest's states restore as they are; the index is rewritten
    ours_rels = [pool_rel(k) for k in groups_in(mapdir)] + ([INDEX_REL] if os.path.isfile(index_path) else [])
    foreign = [r for r in ours_rels if led.blocked(OWNER, r)]   # ledger.Ledger.blocked: one rule for every writer
    if foreign:
        _req(not man['archives'], f'{foreign[0]}: another tool wrote it, and archives name the pool\'s textures')
        log(f'{foreign[0]}: another tool\'s file; the map texture pool is not built')
        return {'before': before, 'after': before, 'archives': 0, 'skipped': True}
    old = read_pool(mapdir)
    old_bare = {bare(n): n for n in old}
    old_stored = _Stored(old)
    tokens = container_tokens(mapdir) if os.path.isdir(mapdir) else set()
    names = archives_in(mapdir)
    present = {n.upper() for n in names}
    archives: dict[str, Archive] = {}
    states: dict[str, dict | None] = {}
    first: dict[str, str] = {}                      # digest -> the first archive with it
    kept: dict[str, list[RabFile]] = {}             # digest -> its members' bytes (from its second archive on)
    for fn in names:
        name = fn.upper()
        rel = f'MAP/{name}'
        entry = man['archives'].get(name)
        data, real, state = _original(os.path.join(mapdir, fn), entry, old_stored)
        states[name] = state
        stem = name[:-4]
        ours = [o for o in led.owners(rel) if o not in (ledger.LEGACY, OWNER)]
        orig = entry['sha'] if state else real
        # the archive as its step wrote it (ledger.Ledger.state CURRENT; `orig`: a pooled one's original): an earlier
        # product of ours left over (STALE) its step wrote anew before this one, or the installer swept it
        if not ours or led.files[ledger.key(rel)].get('sha') != orig \
                or not any(f'{stem}{c}' in present or os.path.isfile(os.path.join(mapdir, stem + c)) for c in CONTAINERS):
            continue                                # not ours as we wrote it, or no container to read its names from
        arch = analyse(name, data, tokens)
        del data
        for d, u in arch.units.items():
            if d not in first:
                first[d] = name
            elif d not in kept and not all(n in old_bare for n in u.entries[0].names):
                kept[d] = u.files
            u.files = None
        archives[name] = arch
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
    for d in sorted(chosen):
        _req(short.setdefault(d[:16], d) == d, f'two textures share the pool name {PREFIX}..{d[:16].upper()}')
        unit = archives[first[d]].units[d]
        names_d = unit.entries[0].names
        if d in kept:
            for k, (n, f) in enumerate(zip(names_d, kept[d])):   # a pair's HD in HD-TEXTURE, the rest in TEXTURE
                new[n] = RabFile(n, 1 if k == 1 else 0, f.flag, f.stored, f.unk)
        else:
            for n in names_d:
                f = old[old_bare[bare(n)]]
                new[n] = RabFile(n, f.folder, f.flag, f.stored, f.unk)
    keys_of_group = {k: pool_keys(m) for k, m in split(new).items()}
    size_of_group = {k: sum(len(f.stored) for f in m.values()) for k, m in split(new).items()}
    uses = {n: {groups[d] for d in a.units if d in chosen} for n, a in archives.items()}
    uses = {n: g for n, g in uses.items() if g}
    aliases = {n: a for n, a in ((n, entry_aliases(a)) for n, a in archives.items()) if a}
    pooled_size = 0
    pooled_count = 0
    report_archives: dict[str, list[int]] = {}
    # The pool first, with everything an archive on disk still needs (its pooled state's members), and an index that
    # opens both states' groups: a crash anywhere below leaves every archive restorable and its textures found.
    superset = dict(new)
    for state in states.values():
        for row in state['recipe']['removed'] if state else ():
            superset.setdefault(row[6], old[row[6]])
    if write and superset:
        _put_groups(led, superset, old, version)
        both = {n: uses.get(n, set()) | _state_groups(s) for n, s in states.items()}
        both_aliases = {n: aliases.get(n, set()) | state_aliases(s) for n, s in states.items()}
        _put_index(led, index_path, {n: g for n, g in both.items() if g}, {n: a for n, a in both_aliases.items() if a})
    lookup = _Stored(superset)
    for fn in names:
        name = fn.upper()
        units = [u for d, u in archives[name].units.items() if d in chosen] if name in archives else []
        state = states[name]
        if not units and state is None:
            continue
        path = os.path.join(mapdir, fn)
        entry = man['archives'].get(name)
        data, real, state = _original(path, entry, lookup)
        if not units:                               # pooled before, nothing to pool now: back to its original
            if write:
                modfiles.atomic_write(path, data)
                del man['archives'][name]
                modfiles.save_json(man_path, man)
            continue
        pooled, recipe = transform(data, units)
        _req(modfiles.sha256(restore(pooled, recipe, lookup)) == modfiles.sha256(data),
             f'{name}: the pooled archive would not restore to its original')
        reachable = set().union(*(keys_of_group[k] for k in uses[name]))
        problems = slot_problems(name, pooled, reachable) +             [f'{name}: {k} answers with {pk}, which the pool lacks' for k, pk in sorted(aliases.get(name, ()))
             if pk not in reachable]
        _req(not problems, '; '.join(problems[:5]))
        psha = modfiles.sha256(pooled)
        pooled_size += len(pooled)
        pooled_count += 1
        report_archives[name] = [len(data), len(pooled), len(units)]
        if not write:
            continue
        mine = {'sha': psha, 'recipe': recipe}
        if real != psha:
            # The manifest first, with both states: a crash before the write leaves the old one recognised.
            man['archives'][name] = {'sha': modfiles.sha256(data), 'pooled': ([state] if state else []) + [mine]}
            modfiles.save_json(man_path, man)
            modfiles.atomic_write(path, pooled)
        man['archives'][name] = {'sha': modfiles.sha256(data), 'pooled': [mine]}
    for name in [n for n in man['archives'] if n not in present]:
        del man['archives'][name]                   # its writer removed it since
    if write:
        # The manifest (every archive in its final state) before the pool loses what only the old states needed.
        if man['archives']:
            modfiles.save_json(man_path, man)
        elif os.path.isfile(man_path):
            os.remove(man_path)                     # nothing pooled: no manifest (nor a pool) left behind
        if new:
            _put_index(led, index_path, uses, aliases)
            _put_groups(led, new, superset, version)
        gone = [pool_rel(k) for k in groups_in(mapdir) if k not in size_of_group] + \
            ([INDEX_REL] if not new and os.path.isfile(index_path) else [])
        if gone:
            led.release(OWNER, gone)
        if man['archives']:
            man['seen'] = seen(mapdir)
            modfiles.save_json(man_path, man)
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
            'skipped': False}


def remove(root: str) -> list[str]:
    """Every pooled archive back to its original, the pool and the index deleted, the manifest too. Returns the
    paths written or deleted."""
    mods, mapdir, index_path, man_path = _paths(root)
    if not os.path.isfile(man_path) and not groups_in(mapdir) and not os.path.isfile(index_path):
        return []
    man = load_manifest(man_path)
    pool = _Stored(read_pool(mapdir)) if man['archives'] else {}
    out = []
    for name in sorted(man['archives']):
        path = os.path.join(mapdir, name)
        if os.path.isfile(path):
            data, real, state = _original(path, man['archives'][name], pool)
            if state is not None:
                modfiles.atomic_write(path, data)
                out.append(path)
        del man['archives'][name]
        modfiles.save_json(man_path, man)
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
    if r['skipped']:
        return []
    mb = 1 << 20
    o = r['open']
    return [tr(f'地图贴图共享池：{r["archives"]} 个地图包共用 {r["pool"]} 个贴图（{r["groups"]} 组 MAP/_SHARED_*.RAB，'
               f'共 {r["pool_size"] / mb:.0f} MB，每张地图只开用到的组：最多 {o["max"] / mb:.0f} MB），'
               f'Mods/MAP {r["before"] / mb:.0f} MB → {r["after"] / mb:.0f} MB',
               f'Map texture pool: {r["archives"]} map archives share {r["pool"]} textures ({r["groups"]} groups '
               f'MAP/_SHARED_*.RAB, {r["pool_size"] / mb:.0f} MB; a map opens only its groups, at most '
               f'{o["max"] / mb:.0f} MB), Mods/MAP {r["before"] / mb:.0f} MB -> {r["after"] / mb:.0f} MB')]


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
