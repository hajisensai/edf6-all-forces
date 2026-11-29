"""The map texture pool (docs/plan-2026-11-29-map-redesign.md B1): the installer's last step over Mods/MAP.

A texture two or more of the installed map archives carry byte for byte the same is kept once, in MAP/_SHARED.RAB (the
pool); each archive loses its copy and its models name the pool's instead. The plugin's texture lookup
(EDF.dll 0x110F640 / 0x110F70F, docs/map-redesign-re-rabtex.md) looks a key the archive does not have up in the pool's
TEXTURE map when the key starts with PREFIX.

The contract with the plugin:
  - the pool is Mods/MAP/_SHARED.RAB, folders TEXTURE and HD-TEXTURE;
  - a pool member is PREFIX + the first 16 hex digits (upper case) of the unit's digest + the original extension;
    a `.lod.` texture and its HD stay a pair: `_POOL_<H>.lod.dds` in TEXTURE, `_POOL_<H>.dds` in HD-TEXTURE (the
    engine's own HD streaming finds the HD in the same archive by that name);
  - the engine's key is the name without `lod.`, upper case (`_POOL_<H>.DDS`): what the models' filenames become.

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

POOL_FILE = '_SHARED.RAB'
POOL_REL = f'MAP/{POOL_FILE}'
PREFIX = '_POOL_'
OWNER = 'mappool'
MANIFEST = modfiles.MAP_POOL_MANIFEST
INI_KEY = 'MapTexturePool'
INI_SECTION = 'VehicleCrew'
VERSION = 1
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
    """(lod, the engine's key name (without `lod.`, case kept), the extension from the first dot) as the engine
    splits a TEXTURE member's name (the first '.', then '.lod.')."""
    dot = name.find('.')
    if dot >= 0 and name[dot:dot + 5] == '.lod.':
        return True, name[:dot] + name[dot + 4:], name[dot + 4:]
    return False, name, name[dot:] if dot >= 0 else ''


def key_of(name: str) -> str:
    return parse(name)[1].upper()


def _ambiguous(name: str) -> bool:
    """`.LOD.` in another case: whether the engine takes it as a lod is not known; such a texture stays where it is."""
    dot = name.find('.')
    return dot >= 0 and name[dot:dot + 5].lower() == '.lod.' and name[dot:dot + 5] != '.lod.'


def pool_names(digest: str, kind: str, ext: str) -> list[str]:
    """The pool members of a unit: [lod, HD] for a pair, [lod] for a lod without an HD, [name] for the rest."""
    stem = PREFIX + digest[:16].upper()
    return {'pair': [f'{stem}.lod{ext}', f'{stem}{ext}'], 'lod': [f'{stem}.lod{ext}'], 'one': [f'{stem}{ext}']}[kind]


def pool_filename(digest: str, ext: str) -> str:
    """What a model's filename becomes: the unit's key name in the pool."""
    return f'{PREFIX}{digest[:16].upper()}{ext}'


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

    @property
    def filename(self) -> str:
        return pool_filename(self.digest, self.ext)


@dataclass
class Archive:
    name: str                 # file name, upper case
    sha: str                  # the original's SHA-256
    version: int
    units: dict[str, Unit]    # digest -> eligible unit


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
    arch = Archive(name.upper(), modfiles.sha256(data), rab.version, {})
    if TEXTURE not in rab.folders or MODEL not in rab.folders:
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
        if k not in refs or len(at) != 1 or (empty and k == smallest) or excluded(k, tokens):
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
    return rab_write(out), {'removed': rows, 'models': models}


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
    return sorted(fn for fn in os.listdir(mapdir) if fn.upper().endswith('.RAB') and fn.upper() != POOL_FILE)


def _paths(root: str) -> tuple[str, str, str, str]:
    mods = os.path.join(root, 'Mods')
    mapdir = os.path.join(mods, 'MAP')
    return mods, mapdir, os.path.join(mapdir, POOL_FILE), os.path.join(mods, MANIFEST)


def load_manifest(path: str) -> dict:
    man = modfiles.load_json(path, {})
    man.setdefault('version', VERSION)
    man.setdefault('archives', {})
    return man


def read_pool(path: str) -> dict[str, RabFile]:
    if not os.path.isfile(path):
        return {}
    with open(path, 'rb') as f:
        rab = rab_read(f.read())
    _req(rab.folders == POOL_FOLDERS, f'{POOL_REL}: folders {rab.folders}, not {POOL_FOLDERS}')
    return {f.name: f for f in rab.files}


def pool_bytes(members: Mapping[str, RabFile], version: int) -> bytes:
    """The pool archive: TEXTURE members, then HD-TEXTURE, each by name (insert_member's folder order)."""
    files = sorted(members.values(), key=lambda f: (f.folder, f.name))
    rab = Rab(version, list(POOL_FOLDERS), files)
    _req(folder_order_ok(rab), 'pool out of folder order')
    return rab_write(rab)


def pool_keys(members: Mapping[str, RabFile]) -> set[str]:
    return {key_of(f.name) for f in members.values() if f.folder == 0}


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


# ------------------------------------------------------------------------------------------------ run / remove


def run(root: str, write: bool = True, log: Callable[[str], None] = print) -> dict:
    """Pools the shared textures of game `root`'s Mods/MAP (write=False: everything in memory, nothing written; the
    estimate). Returns {'before', 'after': Mods/MAP's bytes, 'archives': pooled archives, 'pool': pool members,
    'pool_size', 'skipped': nothing to do}."""
    mods, mapdir, pool_path, man_path = _paths(root)
    led = ledger.Ledger(root)
    man = load_manifest(man_path)
    before = sum(s[0] for s in seen(mapdir).values() if s)
    if write and os.path.isfile(man_path) and man.get('seen') == seen(mapdir):
        return {'before': before, 'after': before, 'archives': len(man['archives']), 'skipped': True}
    old = read_pool(pool_path)
    if os.path.isfile(pool_path) and (OWNER not in led.owners(POOL_REL) or led.changed(POOL_REL)):
        _req(not man['archives'], f'{POOL_REL}: another tool wrote it, and archives name its textures')
        log(f'{POOL_REL}: another tool\'s file; the map texture pool is not built')
        return {'before': before, 'after': before, 'archives': 0, 'skipped': True}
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
        if not ours or led.files[ledger.key(rel)].get('sha') != orig \
                or not any(f'{stem}{c}' in present or os.path.isfile(os.path.join(mapdir, stem + c)) for c in CONTAINERS):
            continue                                # not ours as we wrote it, or no container to read its names from
        arch = analyse(name, data, tokens)
        del data
        for d, u in arch.units.items():
            if d not in first:
                first[d] = name
            elif d not in kept and not all(n in old for n in u.entries[0].names):
                kept[d] = u.files
            u.files = None
        archives[name] = arch
    count = collections.Counter(d for a in archives.values() for d in a.units)
    chosen = {d for d, c in count.items() if c >= 2}
    short: dict[str, str] = {}
    new: dict[str, RabFile] = {}
    version = next((archives[first[d]].version for d in sorted(chosen)), 0x200)
    for d in sorted(chosen):
        _req(short.setdefault(d[:16], d) == d, f'two textures share the pool name {PREFIX}{d[:16].upper()}')
        unit = archives[first[d]].units[d]
        names_d = unit.entries[0].names
        if d in kept:
            for k, (n, f) in enumerate(zip(names_d, kept[d])):   # a pair's HD in HD-TEXTURE, the rest in TEXTURE
                new[n] = RabFile(n, 1 if k == 1 else 0, f.flag, f.stored, f.unk)
        else:
            for n in names_d:
                new[n] = old[n]
    new_keys = pool_keys(new)
    pooled_size = 0
    pooled_count = 0
    report_archives: dict[str, list[int]] = {}
    # The pool first, with everything an archive on disk still needs (its pooled state's members): a crash anywhere
    # below leaves every archive restorable.
    superset = dict(new)
    for state in states.values():
        for row in state['recipe']['removed'] if state else ():
            superset.setdefault(row[6], old[row[6]])
    if write and superset and set(superset) != set(old):
        led.put(OWNER, POOL_REL, pool_bytes(superset, version))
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
        problems = slot_problems(name, pooled, new_keys)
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
        if new and set(new) != set(superset):
            led.put(OWNER, POOL_REL, pool_bytes(new, version))
        elif not new and os.path.isfile(pool_path):
            led.release(OWNER, [POOL_REL])
        if man['archives']:
            man['seen'] = seen(mapdir)
            modfiles.save_json(man_path, man)
        after = sum(s[0] for s in seen(mapdir).values() if s)
    else:
        untouched = sum(os.path.getsize(os.path.join(mapdir, fn)) for fn in names if fn.upper() not in report_archives)
        others = sum(s[0] for k, s in seen(mapdir).items() if s and not k.endswith('.RAB'))
        after = untouched + others + pooled_size + (len(pool_bytes(new, version)) if new else 0)
    pool_size = os.path.getsize(pool_path) if write and os.path.isfile(pool_path) else \
        (len(pool_bytes(new, version)) if new else 0)
    return {'before': before, 'after': after, 'archives': pooled_count, 'pool': len(new), 'pool_size': pool_size,
            'units': len(chosen), 'per_archive': report_archives, 'skipped': False}


def remove(root: str) -> list[str]:
    """Every pooled archive back to its original, the pool and the manifest deleted. Returns the paths written or
    deleted."""
    mods, mapdir, pool_path, man_path = _paths(root)
    if not os.path.isfile(man_path) and not os.path.isfile(pool_path):
        return []
    man = load_manifest(man_path)
    pool = _Stored(read_pool(pool_path)) if man['archives'] else {}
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
    deleted, _kept = ledger.Ledger(root).release(OWNER, [POOL_REL])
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
    return [tr(f'地图贴图共享池：{r["archives"]} 个地图包共用 {r["pool"]} 个贴图（{POOL_REL} {r["pool_size"] / mb:.0f} MB），'
               f'Mods/MAP {r["before"] / mb:.0f} MB → {r["after"] / mb:.0f} MB',
               f'Map texture pool: {r["archives"]} map archives share {r["pool"]} textures ({POOL_REL} '
               f'{r["pool_size"] / mb:.0f} MB), Mods/MAP {r["before"] / mb:.0f} MB -> {r["after"] / mb:.0f} MB')]


def problems(root: str) -> list[str]:
    """The offline check: every model of every Mods/MAP archive binds every material slot (its archive or the pool),
    every pooled archive restores to its original."""
    mods, mapdir, pool_path, man_path = _paths(root)
    members = read_pool(pool_path)
    keys = pool_keys(members)
    man = load_manifest(man_path)
    out = []
    for fn in archives_in(mapdir):
        path = os.path.join(mapdir, fn)
        with open(path, 'rb') as f:
            data = f.read()
        out += slot_problems(fn.upper(), data, keys)
        entry = man['archives'].get(fn.upper())
        state = _state(entry, modfiles.sha256(data))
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
        print(f'Mods/MAP {r["before"] / mb:.0f} MB -> {r["after"] / mb:.0f} MB '
              f'({(r["before"] - r["after"]) / mb:.0f} MB saved); {r["archives"]} archives, {r["units"]} units, '
              f'{r["pool"]} pool members, pool {r["pool_size"] / mb:.0f} MB')
        if '--out' in argv:
            with open(argv[argv.index('--out') + 1], 'w', encoding='utf-8') as f:
                json.dump(r, f, indent=1)
        return 0
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
