"""Attach the shared streaming terrain after original navigation and damage were built.

Context reads the effective map (Mods over CPK) without changing it. Only
install/remove publish files, under the installer's existing game lock. The
per-map receipts are write-ahead undo records. They keep both the original
writer and the exact original bytes, including generated underlays.
"""
from __future__ import annotations

from functools import lru_cache
import json
import os
from pathlib import Path
import re

import _paths  # noqa: F401
from i18n import tr
import ledger
import make_map_underlay
from modfiles import atomic_write, sha256, sha256_file
import streamworld
import streamworld_manifest as manifest

OWNER = 'streamworld_fringe'
ROOT = '.EDF6FRINGE'
SHARED = '_COMMON'
PROPS = 'MAP/AF_FRINGE.PROPS'
ATLAS = 'MAP/STREAM/FIELD.RAB'
VERSION = 1
_SHARED_FILE = re.compile(r'MAP/AF_FRINGE_[A-Z0-9_]+\.(MAC|MAD|IDX|RAB)')
_STEM = re.compile(r'[A-Z0-9_-]{1,127}')


def _record(name: str) -> str:
    return f'{ROOT}/{name}.JSON'


def _backup(name: str, rel: str) -> str:
    return f'{ROOT}/ORIGINAL/{name}/{rel}'


def _encode(data: dict) -> bytes:
    return (json.dumps(data, sort_keys=True, separators=(',', ':')) + '\n').encode('utf8')


def _hashes(files: dict[str, bytes]) -> dict[str, str]:
    return {rel: sha256(data) for rel, data in files.items()}


def _directory(root, mods):
    return Path(root) / ('Mods' if mods is None else mods)


def _names(maps: make_map_underlay.Maps) -> tuple[str, ...]:
    # Maps.names already excludes resource packs with a pack .IDX. A
    # place's stream is an alias of AF_STREAM_RANGE, never its own map.
    folder = Path(maps.mods)
    names = []
    for name in maps.names():
        if name == streamworld.RANGE_MAP or name.startswith(('AF_PLACE_', 'AF_FRINGE_')):
            continue
        if not _STEM.fullmatch(name) or name == SHARED:
            raise ValueError(f'Invalid map stem {name!r}')
        if not (folder / f'{name}.MAC').is_file() and f'{name}.MAC' not in maps.stock:
            continue
        if (folder / f'{name}.STREAM').is_file() and not (folder.parent / _record(name)).is_file():
            continue
        names.append(name)
    return tuple(sorted(names))


def _check_set(name: str, names) -> None:
    paths = set(names)
    if name == SHARED:
        others = paths - {PROPS, ATLAS}
        if not {PROPS, ATLAS} <= paths or not others or any(not _SHARED_FILE.fullmatch(p) for p in others):
            raise ValueError('Incomplete or unexpected shared streaming resources')
        for stem in {p.rsplit('.', 1)[0] for p in others}:
            if not all(f'{stem}.{ext}' in paths for ext in ('MAC', 'MAD', 'IDX', 'RAB')):
                raise ValueError(f'{stem} is missing a pack member')
    else:
        indoor = {f'MAP/{name}.FRINGE'}
        outdoor = indoor | {f'MAP/{name}.{ext}' for ext in ('MAC', 'MAD', 'STREAM')}
        if paths != indoor and paths != outdoor:
            raise ValueError(f'{name}: incomplete or unexpected map resources')


def _check_map(name: str, files: dict[str, bytes], props_hash: int) -> None:
    _check_set(name, files)
    profile = files[f'MAP/{name}.FRINGE']
    info = manifest.inspect(name, profile)
    if info['kind'] == 5:
        if len(files) != 1:
            raise ValueError(f'{name}: an underground map cannot carry an outdoor pool')
    elif (info['props_hash'] != props_hash or
          files.get(f'MAP/{name}.STREAM') != manifest.bind_pool(streamworld.pack_stream(), profile)):
        raise ValueError(f'{name}: streaming pool or shared building table mismatch')


class Context:
    """One CPK inventory, donor and common library, with at most one current map."""

    def __init__(self, game_dir, *, mods=None):
        self.game_dir = os.fspath(game_dir)
        self.mods = _directory(game_dir, mods)
        self.maps = make_map_underlay.Maps(self.game_dir)
        self.maps.mods = str(self.mods / 'MAP')
        self._names = _names(self.maps)
        self._donor = None
        self._shared = None
        self._props_hash = None

    def names(self) -> tuple[str, ...]:
        return self._names

    def _template(self):
        if self._donor is None:
            import streamworld_extend
            self._donor = streamworld_extend.template(self.maps.read_stock(streamworld.MAP_FILE),
                                                    self.maps.read_stock(streamworld.COLLISION_FILE))
        return self._donor

    def common(self) -> dict[str, bytes]:
        if self._shared is None:
            import streamworld_atlas
            import streamworld_fringe_props
            files = {'MAP/' + name: value for name, value in streamworld_fringe_props.build(self.game_dir).items()}
            files.update(streamworld_atlas.build(self.game_dir, mods=self.mods.resolve()))
            _check_set(SHARED, files)
            self._shared = files
            self._props_hash = manifest.fnv(files[PROPS])
        return dict(self._shared)

    @property
    def props_hash(self) -> int:
        if self._props_hash is None:
            self.common()
        return self._props_hash

    def _source(self, name: str) -> dict[str, bytes | None]:
        if name not in self._names:
            raise ValueError(f'Not an extendable map: {name}')
        receipt = self.mods / _record(name)
        prior = json.loads(receipt.read_bytes())['files'] if receipt.is_file() else {}
        source = {}
        for ext in ('MAC', 'MAD', 'DESTRUCT'):
            leaf = f'{name}.{ext}'
            rel = 'MAP/' + leaf
            row = prior.get(rel)
            if row:
                # A repeated prepare always starts from the same base, even
                # when the installed MAC/MAD already contain streaming slots.
                if row['owner'] == OWNER:
                    data = self.maps.read_stock(leaf)
                else:
                    # A lost journal write can leave only the receipt after
                    # an undo attempt. In this state no target was replaced.
                    old = self.mods / _backup(name, rel)
                    data = (old if old.is_file() else self.mods / rel).read_bytes()
                    if sha256(data) != row['before']:
                        raise ValueError(f'{name}: original {ext} checksum mismatch')
            else:
                data = self.maps.read(leaf)
            if ext != 'DESTRUCT' and not data:
                raise ValueError(f'Missing {leaf}')
            source[ext] = data
        return source

    @staticmethod
    def _identity(source):
        return {k: sha256(data) if data is not None else None for k, data in source.items()}

    def _build(self, name: str, source) -> dict[str, bytes]:
        import streamworld_extend
        import streamworld_profiles
        mac, mad = source['MAC'], source['MAD']
        terrain = streamworld_profiles.profile(name, mac, mad, destruct=source['DESTRUCT'], maps=self.maps)
        outside = int(terrain.kind) != 5
        profile = manifest.pack(name, terrain, props_hash=self.props_hash if outside else 0)
        files = {f'MAP/{name}.FRINGE': profile}
        if outside:
            result = streamworld_extend.extend(mac, mad, donor=self._template(),
                                               remove_ground=terrain.remove_ground if terrain.streamed_core else ())
            files[f'MAP/{name}.MAD'] = result.mad
            files[f'MAP/{name}.MAC'] = result.mac
            files[f'MAP/{name}.STREAM'] = manifest.bind_pool(streamworld.pack_stream(), profile)
        return files

    def prepare(self, name: str) -> dict[str, bytes]:
        return self._build(name, self._source(name))

    def _stage(self, folder, name, inputs, files):
        root = Path(folder).resolve()
        if root == Path(self.game_dir).resolve() or root.is_relative_to(self.mods.resolve()):
            raise ValueError('Use a staging directory outside the active Mods tree')
        _check_set(name, files)
        for rel, data in files.items():
            atomic_write(str(root / rel), data)
        stamp = dict(version=VERSION, sources=inputs, outputs=_hashes(files))
        atomic_write(str(root / _record(name)), _encode(stamp))
        return stamp

    def stage_common(self, out_dir) -> dict:
        return self._stage(out_dir, SHARED, {}, self.common())

    def stage(self, name: str, out_dir) -> dict:
        source = self._source(name)
        return self._stage(out_dir, name, self._identity(source), self._build(name, source))


def enumerate_maps(game_dir, *, mods=None) -> tuple[str, ...]:
    return Context(game_dir, mods=mods).names()


def prepare(game_dir, name: str, *, mods=None, context=None) -> dict[str, bytes]:
    return (context or Context(game_dir, mods=mods)).prepare(name)


def _load_stage(folder, name, inputs):
    root = Path(folder)
    stamp = json.loads((root / _record(name)).read_bytes())
    if stamp.get('version') != VERSION or stamp.get('sources') != inputs:
        raise ValueError(f'{name}: staged map has different source files')
    hashes = stamp['outputs']
    _check_set(name, hashes)
    files = {rel: (root / rel).read_bytes() for rel in hashes}
    if _hashes(files) != hashes:
        raise ValueError(f'{name}: incomplete or changed staging files')
    return files


def _inventories():
    import land_battleship_mission as ship
    import make_mushroom_district as district
    import make_tide_reef as reef
    return {m.OWNER: ledger.key(m.MANIFEST) for m in (ship, district, reef)}


def _inventory(book, name: str, files, writers):
    """Refresh only the two geometry digests in a generated map's own inventory.

    The fleet's installed-package check compares its exact file set and
    revision. Auxiliary streaming assets live in the fringe ledger instead.
    """
    if name == SHARED:
        return
    for writer, marker in _inventories().items():
        owned = {rel for rel in files if writers[rel] == writer}
        if not owned:
            continue
        if book.owners(marker) != [writer] or book.state(marker) != ledger.CURRENT:
            raise ValueError(f'{name}: original map inventory unavailable: {marker}')
        data = json.loads(Path(book.disk(marker)).read_bytes())
        fleet = writer == 'land-battleship'
        inventory = data['files'] if fleet else data
        for rel in owned:
            if rel not in inventory:
                raise ValueError(f'{name}: missing {rel} in {marker}')
            if fleet and inventory[rel] != book.files[ledger.key(rel)]['sha']:
                raise ValueError(f'{name}: source geometry differs from {marker}')
            inventory[rel] = sha256(files[rel])
        files[marker] = ((json.dumps(data, indent=2) + '\n').encode() if fleet else
                         json.dumps(data, sort_keys=True, separators=(',', ':')).encode())
        writers[marker] = writer


def _receipt(book, name):
    path = _record(name)
    if not _STEM.fullmatch(name) or not book.written_by(OWNER, path):
        raise ValueError(f'{path}: missing or changed streaming receipt')
    data = json.loads(Path(book.disk(path)).read_bytes())
    if data.get('version') != VERSION or data.get('name') != name:
        raise ValueError(f'{path}: incompatible streaming receipt')
    rows = data['files']
    inventories = _inventories()
    _check_set(name, rows.keys() - set(inventories.values()))
    for rel, row in rows.items():
        owner = row['owner']
        if owner not in ledger.OWNERS or (row['before'] is None) != (owner == OWNER):
            raise ValueError(f'{path}: invalid owner for {rel}')
        if not rel.startswith('MAP/') and inventories.get(owner) != rel:
            raise ValueError(f'{path}: invalid inventory path')
    return rows


def _plan(book, name, files):
    _check_set(name, files)
    writers = {}
    for rel in files:
        state = book.state(rel)
        if state == ledger.ABSENT and not book.owners(rel):
            writers[rel] = OWNER
            continue
        owners = book.owners(rel)
        if (state == ledger.CURRENT and len(owners) == 1 and owners[0] in ledger.OWNERS and owners[0] != OWNER
                and name != SHARED and rel in (f'MAP/{name}.MAC', f'MAP/{name}.MAD')):
            writers[rel] = owners[0]
            continue
        book.refuse(OWNER, rel)
        raise FileExistsError(f'{name}: unrecognized or edited resource {rel}')
    _inventory(book, name, files, writers)
    rows = {}
    for rel, data in files.items():
        writer = writers[rel]
        original = None if writer == OWNER else book.files[ledger.key(rel)]['sha']
        rows[rel] = dict(owner=writer, before=original, after=sha256(data))
    return rows


def _save_undo(book, rel, raw):
    # An interruption between the rename and the ledger journal can leave
    # an unclaimed receipt or backup. Reuse it only when the *entire* undo
    # record calculated from the current inputs is byte-for-byte identical.
    if not book.owners(rel) and os.path.isfile(book.disk(rel)):
        digest = sha256(raw)
        if sha256_file(book.disk(rel)) == digest:
            book.record(OWNER, rel, digest)
            return
    if book.blocked(OWNER, rel):
        raise FileExistsError(rel)
    book.put(OWNER, rel, raw)


def _commit(book, name, files, written, *, sources=None):
    files = dict(files)
    rows = _plan(book, name, files)
    for rel, row in rows.items():
        if row['before'] is None:
            continue
        backup = _backup(name, rel)
        original = Path(book.disk(rel)).read_bytes()
        if sha256(original) != row['before']:
            raise ValueError(f'{rel} changed while preparing its streaming extension')
        _save_undo(book, backup, original)
        del original
    # A complete undo record precedes every write to a map file. The
    # activation sidecar is the last file published, regardless of input order.
    record = _record(name)
    _save_undo(book, record, _encode(dict(version=VERSION, name=name, files=rows, sources=sources)))
    for rel in sorted(files, key=lambda r: (r.endswith('.STREAM'), r)):
        row = rows[rel]
        if sha256_file(book.disk(rel)) != row['before']:
            raise ValueError(f'{rel} changed while applying streaming extension')
        book.put(row['owner'], rel, files[rel], written=written)


def _record_names(book):
    names = []
    owned = book.owned_by(OWNER)
    for rel in owned:
        if not (rel.startswith(ROOT + '/') and rel.count('/') == 1 and rel.endswith('.JSON')):
            continue
        name = Path(rel).stem
        if not os.path.isfile(book.disk(rel)):
            # Losing the process during release can leave the *ledger* one
            # write behind an already retired receipt. Every exposed file
            # must have been detached first. A lost live receipt is an error.
            if name == SHARED:
                live = any(p in (PROPS, ATLAS) or _SHARED_FILE.fullmatch(p) for p in owned)
            else:
                live = any(p.startswith('MAP/' + name + '.') for p in owned)
            if not live:
                book.release(OWNER, [rel])
                continue
        names.append(name)
    return sorted(names, key=lambda name: (name == SHARED, name))


def _check_undo(book, name, rows):
    for rel, row in rows.items():
        disk = sha256_file(book.disk(rel))
        if disk not in (row['before'], row['after']):
            # An independent update of the fleet or another mod must never
            # be replaced with a copy from an older installation.
            if row['owner'] != OWNER and book.written_by(row['owner'], rel):
                continue
            raise ValueError(f'{rel}: changed after installation, kept original in {_backup(name, rel)}')
        if row['before'] and disk != row['before']:
            backup = _backup(name, rel)
            if sha256_file(book.disk(backup)) != row['before'] or not book.written_by(OWNER, backup):
                raise ValueError(f'{rel}: original missing or modified in {backup}')


def _undo(book, name, rows):
    generated = []
    for rel, row in rows.items():
        if row['owner'] == OWNER:
            # We can be interrupted between an atomic file replacement and
            # ledger.record. The prior trusted receipt still names those bytes.
            if sha256_file(book.disk(rel)) == row['after'] and not book.written_by(OWNER, rel):
                if book.owners(rel):
                    raise ValueError(f'{rel}: streaming asset has another owner')
                book.record(OWNER, rel, row['after'])
            generated.append(rel)
    deleted, kept = book.release(OWNER, sorted(generated, key=lambda r: not r.endswith('.STREAM')))
    for rel, row in rows.items():
        if row['owner'] == OWNER:
            continue
        disk = sha256_file(book.disk(rel))
        if disk == row['after']:
            raw = Path(book.disk(_backup(name, rel))).read_bytes()
            if sha256(raw) != row['before']:
                raise ValueError(f'{rel}: backup changed during recovery')
            book.put(row['owner'], rel, raw)
            del raw
        elif disk == row['before'] and not book.written_by(row['owner'], rel):
            book.record(row['owner'], rel, disk)
    # Discard the receipt only after the original map files and ledger are
    # durable. A second remove can then clean up any orphaned backup files.
    book.release(OWNER, [_record(name)])
    book.release(OWNER, [_backup(name, rel) for rel, row in rows.items() if row['before']])
    return deleted, kept


def _verify_pool(game_dir, book):
    problem = streamworld.range_problem(game_dir)
    if problem:
        raise ValueError(problem)
    pool = [f'MAP/{streamworld.file_name(i)}' for i in range(streamworld.POOL)]
    book.hash_ahead(pool, 3)
    for rel in pool:
        if book.state(rel) != ledger.CURRENT or streamworld.OWNER not in book.owners(rel):
            raise ValueError(f'Missing or edited streaming terrain block: {rel}')
    if len({book.files[ledger.key(rel)]['sha'] for rel in pool}) != 1:
        raise ValueError('Streaming block templates disagree')


def _current(book, ctx, common, prepared):
    names = _record_names(book)
    if not names or set(names) != {SHARED, *ctx.names()}:
        return False
    for name in names:
        rows = _receipt(book, name)
        desired = None
        if name == SHARED:
            desired = _hashes(common)
        else:
            sources = ctx._identity(ctx._source(name))
            receipt = json.loads(Path(book.disk(_record(name))).read_bytes())
            if receipt.get('sources') != sources:
                return False
            if prepared is not None:
                stamp = json.loads((Path(prepared) / _record(name)).read_bytes())
                if stamp.get('version') != VERSION or stamp.get('sources') != sources:
                    return False
                desired = stamp['outputs']
                _check_set(name, desired)
        if desired and desired != {rel: row['after'] for rel, row in rows.items() if rel.startswith('MAP/')}:
            return False
        for rel, row in rows.items():
            if book.owners(rel) != [row['owner']] or book.files[ledger.key(rel)]['sha'] != row['after']:
                return False
            if book.state(rel) != ledger.CURRENT:
                return False
            if row['before'] and book.state(_backup(name, rel)) != ledger.CURRENT:
                return False
    return True


@lru_cache(maxsize=1)
def _worker_context(game_dir, props_hash):
    # The parent has already built and checked the shared pool. Spawned
    # processes keep just a read-only archive index and the small donor.
    ctx = Context(game_dir)
    ctx._props_hash = props_hash
    return ctx


def _prepare_one(ctx, name):
    source = ctx._source(name)
    return name, ctx._identity(source), ctx._build(name, source)


def _worker_prepare(game_dir, props_hash, name):
    return _prepare_one(_worker_context(game_dir, props_hash), name)


def _prepared_maps(ctx, prepared, workers):
    names = ctx.names()
    if prepared is None and workers > 1 and len(names) > 1:
        import model_workers
        jobs = [(_worker_prepare, (ctx.game_dir, ctx.props_hash, name), name) for name in names]
        # ordered_jobs bounds both outstanding work and resident results.
        yield from model_workers.ordered_jobs(jobs, workers)
        return
    for name in names:
        if prepared is None:
            yield _prepare_one(ctx, name)
        else:
            inputs = ctx._identity(ctx._source(name))
            result = _load_stage(prepared, name, inputs)
            _check_map(name, result, ctx.props_hash)
            yield name, inputs, result
            del result


def install(game_dir, *, prepared=None, say=print, workers=1) -> list[str]:
    """Install all effective maps. The caller holds the normal Mods mount and game lock.

    An optional staging directory is produced with Context.stage_common and
    Context.stage. Every map is checked against the actual source under this
    mount before it is published. A failed map undoes the whole new overlay.
    """
    root = os.fspath(game_dir)
    ctx = Context(root)
    names = ctx.names()
    if not names:
        return []
    book = ledger.Ledger(root)
    _verify_pool(root, book)
    files = ctx.common()
    if prepared is not None and _load_stage(prepared, SHARED, {}) != files:
        raise ValueError('Staged streaming library differs from the installed base')
    if _current(book, ctx, files, prepared):
        return []
    if book.owned_by(OWNER):
        remove(root)
        book = ledger.Ledger(root)
        ctx = Context(root)
        names = ctx.names()
    written = []
    try:
        _commit(book, SHARED, files, written)
        for i, (name, sources, result) in enumerate(_prepared_maps(ctx, prepared, workers), 1):
            say(f'  [{i}/{len(names)}] {name}')
            _commit(book, name, result, written, sources=sources)
            del result
    except BaseException:
        remove(root)
        raise
    return written


def run(game_dir):
    """Installer integration. A failed test-range registration leaves maps intact."""
    if problem := streamworld.range_problem(game_dir):
        print(tr('缺少共用流式地块，保留现有地图。', 'Shared terrain pool unavailable. Maps kept intact.'), problem)
        return
    print(tr('为已完成导航的地图装入流式地形……', 'Installing streamed terrain on the finished maps...'), flush=True)
    import model_workers
    return install(game_dir, workers=model_workers.group_workers())


def remove(game_dir) -> tuple[list[str], list[str]]:
    """Restore all original writers before navigation, regeneration or uninstall."""
    book = ledger.Ledger(os.fspath(game_dir))
    groups = [(name, _receipt(book, name)) for name in _record_names(book)]
    for name, rows in groups:
        _check_undo(book, name, rows)
    deleted, kept = [], []
    for name, rows in groups:
        dropped, left = _undo(book, name, rows)
        deleted.extend(dropped)
        kept.extend(left)
    # These can remain if the process was interrupted before a receipt
    # was written, or just after retiring one. Neither case has a live target.
    orphans = [k for k in book.owned_by(OWNER) if k.startswith(ROOT + '/ORIGINAL/')]
    if orphans:
        book.release(OWNER, orphans)
    return deleted, kept
