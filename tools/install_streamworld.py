"""Attach the shared streaming terrain after original navigation and damage were built.

Context reads the effective map (Mods over CPK) without changing it. Only
install/remove publish files, under the installer's existing game lock. The
per-map receipts are write-ahead undo records. They keep both the original
writer and the exact original bytes, including generated underlays.
"""
from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field
from functools import lru_cache
import hashlib
import json
import os
from pathlib import Path
import re
import types
from typing import Iterable

import _paths  # noqa: F401
from i18n import tr
import ledger
import make_map_underlay
import modfiles
from modfiles import atomic_write, sha256, sha256_file
import procpriority
import streamworld
import streamworld_manifest as manifest

OWNER = 'streamworld_fringe'
ROOT = '.EDF6FRINGE'
SHARED = '_COMMON'
STEEL = streamworld.STEEL_MAP
PROPS = 'MAP/AF_FRINGE.PROPS'
ATLAS = 'MAP/STREAM/FIELD.RAB'
VERSION = 1
_SHARED_FILE = re.compile(r'MAP/AF_FRINGE_[A-Z0-9_]+\.(MAC|MAD|IDX|RAB)')
_STEM = re.compile(r'[A-Z0-9_-]{1,127}')


def _record(name: str) -> str:
    return f'{ROOT}/{name}.JSON'


def _backup(name: str, rel: str) -> str:
    return f'{ROOT}/ORIGINAL/{name}/{rel}'


def receipt_files(mods: Path, name: str) -> dict:
    receipt = mods / _record(name)
    return json.loads(receipt.read_bytes())['files'] if receipt.is_file() else {}


def pre_stream(maps, mods: Path, name: str, ext: str, prior: dict) -> tuple[bytes | None, bool]:
    """(the map file as it was before this step wrote over it, whether that is the game's own file)."""
    rel = f'MAP/{name}.{ext}'
    row = prior.get(rel)
    if not row:
        return maps.read(f'{name}.{ext}'), False
    if row['owner'] == OWNER:
        return maps.read_stock(f'{name}.{ext}'), True
    # A lost journal write can leave only the receipt after an undo attempt.
    # In this state no target was replaced.
    old = mods / _backup(name, rel)
    data = (old if old.is_file() else mods / rel).read_bytes()
    if sha256(data) != row['before']:
        raise ValueError(f'{name}: original {ext} checksum mismatch')
    return data, False


def _encode(data: dict) -> bytes:
    return (json.dumps(data, sort_keys=True, separators=(',', ':')) + '\n').encode('utf8')


def _hashes(files: dict[str, bytes]) -> dict[str, str]:
    return {rel: sha256(data) for rel, data in files.items()}


@lru_cache(maxsize=1)
def _recipe() -> str:
    """Code + native recipe for streamworld extension & common assets."""
    import buildcache
    import coderecipe
    return sha256((coderecipe.recipe('install_streamworld', 'install_streamworld') + ':' + buildcache.native_recipe()).encode())


def _hash_workers() -> int:
    return min(8, max(2, procpriority.usable_cores()))


def _directory(root, mods):
    return Path(root) / ('Mods' if mods is None else mods)


def _names(maps: make_map_underlay.Maps) -> tuple[str, ...]:
    # Maps.names already excludes resource packs with a pack .IDX. A
    # place's stream is an alias of AF_STREAM_RANGE, never its own map.
    # Maps.names omits STEEL so map_underlay skips it, but streamworld extends it.
    folder = Path(maps.mods)
    candidates = list(maps.names())
    if STEEL not in candidates and (folder / f'{STEEL}.MAD').is_file():
        candidates.append(STEEL)
    names = []
    for name in candidates:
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


def _extra(name: str) -> set[str]:
    return {'MAP/' + streamworld.file_name(i) for i in range(streamworld.POOL, streamworld.pool_count(name))}


def _pool(name: str) -> bytes:
    return streamworld.pack_stream(streamworld.default_stream(streamworld.pool_count(name)))


def _check_set(name: str, names, *, legacy=False) -> None:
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
        if name == STEEL:
            # Existing 100-slot receipts remain valid for rollback only.
            if paths != outdoor | _extra(name) and not (legacy and paths == outdoor):
                raise ValueError(f'{name}: missing or unexpected terrain block templates')
        elif paths != indoor and paths != outdoor:
            raise ValueError(f'{name}: incomplete or unexpected map resources')


def _check_map(name: str, files: dict[str, bytes], props_hash: int) -> None:
    _check_set(name, files)
    profile = files[f'MAP/{name}.FRINGE']
    info = manifest.inspect(name, profile)
    if info['kind'] == 5:
        if len(files) != 1:
            raise ValueError(f'{name}: an underground map cannot carry an outdoor pool')
    elif (info['props_hash'] != props_hash or
          files.get(f'MAP/{name}.STREAM') != manifest.bind_pool(_pool(name), profile)):
        raise ValueError(f'{name}: streaming pool or shared building table mismatch')


def plain_fingerprints(mac: bytes, folder: Path, game_dir) -> dict[str, str]:
    """Full FMB digests for shared plain clones. Stream each file with bounded scratch.

    These are installation inputs, including the airport's edited plant cells.
    Only match known loose files and uncompressed vanilla MAP members of
    Chunk02.cpk. A missing or differently stored member keeps its own link.
    """
    import bigmap
    import cpk
    import streamworld_extend

    stock = None
    path = Path(game_dir) / 'Chunk02.cpk'
    result = {}
    for name in streamworld_extend.plain_copies(bigmap.Marc.parse(mac)):
        leaf = name.upper()
        loose = sha256_file(str(folder / leaf))
        if loose is not None:
            result[name] = loose
            continue
        if not path.is_file():
            continue
        if stock is None:
            stock = cpk.Cpk(str(path))
        entry = stock.index.get(('MAP', leaf))
        if not entry or entry['FileSize'] != entry['ExtractSize']:
            continue
        digest = hashlib.sha256()
        left = int(entry['FileSize'])
        with path.open('rb') as f:
            f.seek(stock.base + int(entry['FileOffset']))
            while left:
                chunk = f.read(min(left, 1 << 20))
                if not chunk:
                    raise ValueError(f'{leaf}: truncated original FMB')
                digest.update(chunk)
                left -= len(chunk)
        result[name] = digest.hexdigest()
    return result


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

    def _stock_sha(self, leaf: str) -> str | None:
        """SHA-256 of stock CPK `leaf`, using mapcache.stock_sha when backed by real CPKs."""
        key = leaf.upper()
        entry = self.maps.stock.get(key)
        if entry is None:
            return None
        if isinstance(entry, tuple):
            return self.maps.digest(leaf, stock=True)
        data = self.maps.read_stock(leaf)
        return sha256(data) if data is not None else None

    def common(self) -> dict[str, bytes]:
        if self._shared is None:
            import streamworld_atlas
            import streamworld_fringe_props
            files = None
            real_fns = (type(streamworld_fringe_props.build) is types.FunctionType
                        and type(streamworld_atlas.build) is types.FunctionType
                        and isinstance(self.maps.stock.get('IG_HEIGEN601.MAD'), tuple))
            memo = None
            memo_ctx = None
            if real_fns:
                import building_gen as bg
                import mapcache
                import streamworld_props_buildings as sw_buildings
                range_rab = self.mods / 'MAP' / 'AF_STREAM_RANGE.RAB'
                memo_ctx = {
                    'recipe': _recipe(),
                    'mad': self._stock_sha(bg.DONOR_MAD),
                    'mac': self._stock_sha(f'{sw_buildings.DONOR_MAP}.MAC'),
                    'range_rab': ledger.disk_sha(str(self.mods), str(range_rab)) if range_rab.is_file() else None,
                }
                memo = mapcache.Memo('streamworld_common')
                hit = memo.lookup(SHARED, memo_ctx, mapcache.Recorder(lambda _: None))
                if isinstance(hit, dict):
                    try:
                        _check_set(SHARED, hit)
                        files = hit
                    except ValueError:
                        files = None
            if files is None:
                files = {'MAP/' + name: value for name, value in streamworld_fringe_props.build(self.game_dir).items()}
                files.update(streamworld_atlas.build(self.game_dir, mods=self.mods.resolve()))
                _check_set(SHARED, files)
                if memo is not None and memo_ctx is not None:
                    memo.store(SHARED, memo_ctx, {}, files, trimmed=False)
            self._shared = files
            self._props_hash = manifest.fnv(files[PROPS])
        return dict(self._shared)

    def _source_identity(self, book: ledger.Ledger, name: str, rows: dict[str, dict]) -> dict[str, str | None]:
        """Compute _identity(_source(name)) without re-reading GBs of verified backups or stock CPKs."""
        if name not in self._names:
            raise ValueError(f'Not an extendable map: {name}')
        ident: dict[str, str | None] = {}
        for ext in ('MAC', 'MAD', 'DESTRUCT'):
            leaf = f'{name}.{ext}'
            rel = 'MAP/' + leaf
            row = rows.get(rel)
            if row:
                if row['owner'] == OWNER:
                    digest = self._stock_sha(leaf)
                else:
                    old_rel = _backup(name, rel)
                    if book.state(old_rel) == ledger.CURRENT and book.files[ledger.key(old_rel)]['sha'] == row['before']:
                        digest = row['before']
                    else:
                        old = self.mods / old_rel
                        data = (old if old.is_file() else self.mods / rel).read_bytes()
                        digest = sha256(data)
                        if digest != row['before']:
                            raise ValueError(f'{name}: original {ext} checksum mismatch')
            else:
                path = self.mods / rel
                if path.is_file():
                    digest = ledger.disk_sha(book.mods, str(path))
                else:
                    digest = self._stock_sha(leaf)
            if ext != 'DESTRUCT' and not digest:
                raise ValueError(f'Missing {leaf}')
            ident[ext] = digest
        if name == STEEL:
            rel = f'MAP/{name}.MAC'
            row = rows.get(rel)
            if row:
                if row['owner'] == OWNER:
                    mac_bytes = self.maps.read_stock(f'{name}.MAC')
                else:
                    old = self.mods / _backup(name, rel)
                    mac_bytes = (old if old.is_file() else self.mods / rel).read_bytes()
            else:
                mac_bytes = self.maps.read(f'{name}.MAC')
            ident['FMB'] = sha256(_encode(plain_fingerprints(mac_bytes, self.mods / 'MAP', self.game_dir)))
        return ident

    @property
    def props_hash(self) -> int:
        if self._props_hash is None:
            self.common()
        return self._props_hash

    def _source(self, name: str) -> dict[str, bytes | None]:
        if name not in self._names:
            raise ValueError(f'Not an extendable map: {name}')
        prior = receipt_files(self.mods, name)
        source = {}
        for ext in ('MAC', 'MAD', 'DESTRUCT'):
            data, _ = pre_stream(self.maps, self.mods, name, ext, prior)
            if ext != 'DESTRUCT' and not data:
                raise ValueError(f'Missing {name}.{ext}')
            source[ext] = data
        if name == STEEL:
            # Invalidate both staged and already installed overlays whenever
            # an effective FMB changes, even with the same source MAC/MAD.
            source['FMB'] = _encode(plain_fingerprints(source['MAC'], self.mods / 'MAP', self.game_dir))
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
            count = streamworld.pool_count(name)
            result = streamworld_extend.extend(mac, mad, donor=self._template(), pool_count=count,
                                               remove_ground=terrain.remove_ground if terrain.streamed_core else (),
                                               fingerprints=json.loads(source['FMB']) if 'FMB' in source else None)
            if result.pool_count != count:
                raise ValueError(f'{name}: unexpected collision pool size')
            files[f'MAP/{name}.MAD'] = result.mad
            files[f'MAP/{name}.MAC'] = result.mac
            if extras := _extra(name):
                template = self.maps.read(streamworld.file_name(0))
                if not template:
                    raise ValueError(f'{name}: shared streaming block not available')
                files.update(dict.fromkeys(sorted(extras), template))
            files[f'MAP/{name}.STREAM'] = manifest.bind_pool(_pool(name), profile)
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


def _validated_record(book, name):
    path = _record(name)
    if not _STEM.fullmatch(name) or not book.written_by(OWNER, path):
        raise ValueError(f'{path}: missing or changed streaming receipt')
    raw = Path(book.disk(path)).read_bytes()
    if sha256(raw) != book.files[ledger.key(path)]['sha']:
        raise ValueError(f'{path}: streaming receipt changed during read')
    data = json.loads(raw)
    if not isinstance(data, dict) or data.get('version') != VERSION or data.get('name') != name:
        raise ValueError(f'{path}: incompatible streaming receipt')
    rows = data['files']
    if not isinstance(rows, dict) or any(not isinstance(row, dict) for row in rows.values()):
        raise ValueError(f'{path}: invalid streaming file records')
    inventories = _inventories()
    _check_set(name, rows.keys() - set(inventories.values()), legacy=True)
    for rel, row in rows.items():
        owner = row['owner']
        if owner not in ledger.OWNERS or (row['before'] is None) != (owner == OWNER):
            raise ValueError(f'{path}: invalid owner for {rel}')
        if not rel.startswith('MAP/') and inventories.get(owner) != rel:
            raise ValueError(f'{path}: invalid inventory path')
    return data


def _receipt(book, name):
    return _validated_record(book, name)['files']


def _plan(book, name, files):
    _check_set(name, files)
    _check_templates(book, name, files)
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
    _save_undo(book, record, _encode(dict(version=VERSION, name=name, files=rows, sources=sources, recipe=_recipe())))
    for rel in sorted(files, key=lambda r: (r.endswith('.STREAM'), not r.endswith('.FMB'), r)):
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
    # Keep the model templates until every referencing MAC is back to
    # its original layout, even if removal is interrupted between files.
    blocks = [rel for rel in generated if rel.endswith('.FMB')]
    other = [rel for rel in generated if not rel.endswith('.FMB')]
    deleted, kept = book.release(OWNER, sorted(other, key=lambda r: not r.endswith('.STREAM')))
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
    if blocks:
        dropped, left = book.release(OWNER, blocks)
        deleted.extend(dropped)
        kept.extend(left)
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
    book.hash_ahead(pool, _hash_workers())
    for rel in pool:
        if book.state(rel) != ledger.CURRENT or streamworld.OWNER not in book.owners(rel):
            raise ValueError(f'Missing or edited streaming terrain block: {rel}')
    if len({book.files[ledger.key(rel)]['sha'] for rel in pool}) != 1:
        raise ValueError('Streaming block templates disagree')


def _check_templates(book, name, files):
    extras = _extra(name)
    if extras:
        expected = book.files[ledger.key('MAP/' + streamworld.file_name(0))]['sha']
        if any(sha256(files[rel]) != expected for rel in extras):
            raise ValueError(f'{name}: added block does not match the verified common pool')


def _rows_intact(book: ledger.Ledger, name: str, rows: dict[str, dict]) -> bool:
    for rel, row in rows.items():
        if book.owners(rel) != [row['owner']] or book.files[ledger.key(rel)]['sha'] != row['after']:
            return False
        if book.state(rel) != ledger.CURRENT:
            return False
        if row['before']:
            backup = _backup(name, rel)
            if book.state(backup) != ledger.CURRENT or book.files[ledger.key(backup)]['sha'] != row['before']:
                return False
    return True


def navigation_sources(book: ledger.Ledger, name: str) -> dict[str, tuple[str | None, str | None]]:
    """Mounted geometry only. None selects stock, otherwise use the verified undo file."""
    record = _record(name)
    if not book.owners(record) and not Path(book.disk(record)).exists():
        for ext in ('FRINGE', 'STREAM', 'MAC', 'MAD'):
            rel = f'MAP/{name}.{ext}'
            if OWNER in book.owners(rel) or (ext == 'FRINGE' and Path(book.disk(rel)).exists()):
                raise ValueError(f'{name}: missing streaming receipt')
        return {}
    receipt = _validated_record(book, name)
    rows = receipt['files']
    # A package inventory can also be updated by later installation stages.
    # Only the activation files and the geometry determine this input.
    paths = {f'MAP/{name}.{ext}' for ext in ('MAC', 'MAD', 'FRINGE', 'STREAM')}
    geometry = {rel: rows[rel] for rel in paths & rows.keys()}
    if book.owners(record) != [OWNER] or not _rows_intact(book, name, geometry):
        raise ValueError(f'{name}: changed streaming resources or ownership')
    sources = receipt.get('sources')
    result = {}
    for ext in ('MAC', 'MAD'):
        rel = f'MAP/{name}.{ext}'
        if rel not in rows:  # indoor fringe leaves both geometry files alone
            continue
        row = rows[rel]
        digest = sources.get(ext) if isinstance(sources, dict) else None
        if 'sources' not in receipt and 'recipe' not in receipt:
            # First-generation receipts record the undo hash only. Stock
            # members still use the current CPK size and CRC in the key.
            digest = row['before']
        elif not digest:
            raise ValueError(f'{rel}: missing original geometry fingerprint')
        path = None
        if row['owner'] != OWNER:
            backup = _backup(name, rel)
            if book.owners(backup) != [OWNER] or digest != row['before']:
                raise ValueError(f'{rel}: invalid original geometry backup')
            path = book.disk(backup)
        result[ext] = path, digest
    return result


def _common_current(book: ledger.Ledger, common: dict[str, bytes]) -> bool:
    try:
        rows = _receipt(book, SHARED)
    except ValueError:
        return False
    if _hashes(common) != {rel: row['after'] for rel, row in rows.items() if rel.startswith('MAP/')}:
        return False
    return _rows_intact(book, SHARED, rows)


def _map_current(book: ledger.Ledger, ctx: Context, name: str, prepared, *, check_recipe: bool = True) -> bool:
    try:
        rows = _receipt(book, name)
    except ValueError:
        return False
    if name == STEEL and not _extra(name) <= rows.keys():
        return False
    if not _rows_intact(book, name, rows):
        return False
    receipt = json.loads(Path(book.disk(_record(name))).read_bytes())
    if check_recipe and receipt.get('recipe') not in (None, _recipe()):
        return False
    try:
        sources = ctx._source_identity(book, name, rows)
    except ValueError:
        return False
    if receipt.get('sources') != sources:
        return False
    if prepared is not None:
        stamp_path = Path(prepared) / _record(name)
        if not stamp_path.is_file():
            return False
        stamp = json.loads(stamp_path.read_bytes())
        if stamp.get('version') != VERSION or stamp.get('sources') != sources:
            return False
        desired = stamp['outputs']
        _check_set(name, desired)
        if desired != {rel: row['after'] for rel, row in rows.items() if rel.startswith('MAP/')}:
            return False
    return True


def _hash_records_ahead(book: ledger.Ledger, names: Iterable[str]) -> None:
    rels: list[str] = []
    for name in names:
        rec = _record(name)
        rels.append(rec)
        if name != SHARED:
            rels.append(f'MAP/{name}.DESTRUCT')
        p = Path(book.disk(rec))
        if p.is_file():
            try:
                rows = json.loads(p.read_bytes()).get('files', {})
            except (OSError, ValueError):
                continue
            for rel, row in rows.items():
                rels.append(rel)
                if isinstance(row, dict) and row.get('before'):
                    rels.append(_backup(name, rel))
    if rels:
        book.hash_ahead(rels, _hash_workers())


def _current(book, ctx, common, prepared):
    names = _record_names(book)
    if not names or set(names) != {SHARED, *ctx.names()}:
        return False
    _hash_records_ahead(book, names)
    if not _common_current(book, common):
        return False
    return all(_map_current(book, ctx, name, prepared) for name in names if name != SHARED)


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


def _prepared_maps(ctx, prepared, workers, names=None):
    todo = tuple(ctx.names() if names is None else names)
    if prepared is None and workers > 1 and len(todo) > 1:
        import model_workers
        jobs = [(_worker_prepare, (ctx.game_dir, ctx.props_hash, name), name) for name in todo]
        # ordered_jobs bounds both outstanding work and resident results.
        yield from model_workers.ordered_jobs(jobs, workers)
        return
    for name in todo:
        if prepared is None:
            yield _prepare_one(ctx, name)
        else:
            inputs = ctx._identity(ctx._source(name))
            result = _load_stage(prepared, name, inputs)
            _check_map(name, result, ctx.props_hash)
            yield name, inputs, result
            del result


def remove_maps(game_dir, names: Iterable[str]) -> tuple[list[str], list[str]]:
    """Restore only the specified maps, leaving _COMMON and all other maps intact."""
    targets = [n for n in sorted(set(names)) if n != SHARED]
    if not targets:
        return [], []
    book = ledger.Ledger(os.fspath(game_dir))
    if STEEL in targets:
        rollback_map(game_dir)
        book = ledger.Ledger(os.fspath(game_dir))
    installed = set(_record_names(book))
    targets = [n for n in targets if n in installed]
    if not targets:
        return [], []
    _hash_records_ahead(book, targets)
    groups = [(name, _receipt(book, name)) for name in targets]
    for name, rows in groups:
        _check_undo(book, name, rows)
    deleted, kept = [], []
    for name, rows in groups:
        dropped, left = _undo(book, name, rows)
        deleted.extend(dropped)
        kept.extend(left)
    return deleted, kept


def install(game_dir, *, prepared=None, say=print, workers=1) -> list[str]:
    """Install all effective maps. The caller holds the normal Mods mount and game lock.

    An optional staging directory is produced with Context.stage_common and
    Context.stage. Every map is checked against the actual source under this
    mount before it is published. When _COMMON is already current, only missing
    or changed maps are rebuilt; a failed fresh install undoes the whole overlay.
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
    recorded = _record_names(book) if book.owned_by(OWNER) else []
    if recorded:
        _hash_records_ahead(book, recorded)
    # Try incremental path when _COMMON is already intact and no Steel Tide upgrade checkpoint is pending.
    incremental = bool(recorded) and SHARED in recorded and _pending(book) is None and _common_current(book, files)
    if incremental:
        name_set = set(names)
        kept: set[str] = set()
        stale: list[str] = []
        for rec_name in recorded:
            if rec_name == SHARED:
                continue
            if rec_name in name_set and _map_current(book, ctx, rec_name, prepared):
                kept.add(rec_name)
            else:
                stale.append(rec_name)
        todo = [n for n in names if n not in kept]
        if not stale and not todo:
            return []
        if stale:
            try:
                remove_maps(root, stale)
            except ValueError:
                incremental = False
            else:
                book = ledger.Ledger(root)
                ctx = Context(root)
                ctx._shared = dict(files)
                ctx._props_hash = manifest.fnv(files[PROPS])
                names = ctx.names()
                todo = [n for n in names if n not in kept]
        if incremental:
            written: list[str] = []
            committed: list[str] = []
            try:
                for i, (name, sources, result) in enumerate(_prepared_maps(ctx, prepared, workers, todo), 1):
                    say(f'  [{i}/{len(todo)}] {name}')
                    _commit(book, name, result, written, sources=sources)
                    committed.append(name)
                    del result
            except BaseException:
                if committed:
                    remove_maps(root, committed)
                raise
            return written
    if book.owned_by(OWNER):
        remove(root)
        book = ledger.Ledger(root)
        ctx = Context(root)
        ctx._shared = dict(files)
        ctx._props_hash = manifest.fnv(files[PROPS])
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
    cores = procpriority.usable_cores()
    budget = max(1, 2 * (cores - procpriority.game_cores(cores)))
    workers = model_workers.workers_for(budget, model_workers.available_memory(), 8, 1024**3)
    return install(game_dir, workers=workers)


@dataclass
class KeepPlan:
    """Installed streamworld maps verified unchanged across the upcoming install."""
    maps: frozenset[str] = frozenset()
    pre_shas: dict[str, str] = field(default_factory=dict)
    base_shas: dict[str, dict[str, str]] = field(default_factory=dict)


def _pre_owner(book: ledger.Ledger, rows: dict[str, dict], name: str, ext: str) -> str | None:
    rel = f'MAP/{name}.{ext}'
    if rel in rows:
        owner = rows[rel]['owner']
        return make_map_underlay.OWNER if owner == OWNER else owner
    return make_map_underlay._basis(book, rel)[0]


def _underlay_matches(root: str, book: ledger.Ledger, maps: make_map_underlay.Maps, name: str,
                      rows: dict[str, dict], sources: dict[str, str | None],
                      base_shas: dict[str, str] | None = None) -> bool:
    import mapcache
    mad_owner = _pre_owner(book, rows, name, 'MAD')
    if mad_owner is None:
        return False
    owners3 = {_pre_owner(book, rows, name, e) for e in ('MAC', 'RAB', 'MAD')}
    clonable = len(owners3) == 1 and None not in owners3
    stock = tuple(ext for ext in ('MAD', 'MAC', 'RAB') if _pre_owner(book, rows, name, ext) == make_map_underlay.OWNER)
    keep = mad_owner != make_map_underlay.OWNER
    ctx = mapcache.context('map_underlay', clone=clonable, stock=list(stock))
    memo = mapcache.Memo('underlay')

    def pre_disk_sha(ext: str) -> str | None:
        rel = f'MAP/{name}.{ext}'
        if rel in rows:
            return rows[rel]['before']
        p = os.path.join(root, 'Mods', 'MAP', f'{name}.{ext}')
        return ledger.disk_sha(book.mods, p) if os.path.isfile(p) else None

    def ext_of(n: str) -> str:
        return n.rsplit('.', 1)[-1].upper()

    def pre_digest(n: str) -> object:
        e = ext_of(n)
        if n.upper() == f'{name}.{e}':
            if e in stock:
                return maps.digest(n, stock=True)
            if base_shas is not None and e in base_shas:
                return base_shas[e]
            if e in ('MAC', 'MAD'):
                return sources.get(e)
        return maps.digest(n, e in stock)

    rec = mapcache.Recorder(lambda n: None, pre_digest)
    value = memo.lookup(name, ctx, rec)
    if value is not None:
        if value.get('why') is not None:
            return base_shas is None
        outs = value['outs']
        if base_shas is not None:
            for ext in {*base_shas, *outs}:
                want = (sha256(outs[ext][1]) if outs[ext][0] == 'data' else outs[ext][1]) if ext in outs else base_shas[ext]
                if pre_disk_sha(ext) != want:
                    return False
            return True
        for ext, (kind, val) in outs.items():
            want = sha256(val) if kind == 'data' else val
            if pre_disk_sha(ext) != want:
                return False
        return True
    if base_shas is not None:
        return False
    # Custom map whose post-underlay MAC/MAD/RAB are on disk (stored as settled outputs in mapcache).
    settled_rec = mapcache.Recorder(lambda n: None, pre_digest)
    settled = memo.settled(name, ctx, settled_rec)
    return settled is not None and settled.get('why') is None


def _destruct_matches(root: str, book: ledger.Ledger, dd_inputs, overrides: dict[str, int],
                      name: str, rows: dict[str, dict], sources: dict[str, str | None]) -> bool:
    import make_destruct_data as mdd
    import mapcache
    rel = f'MAP/{name}.DESTRUCT'
    if book.owners(rel) != [mdd.OWNER] or book.state(rel) != ledger.CURRENT:
        return False
    want_sha = sources.get('DESTRUCT')
    if not want_sha or book.files[ledger.key(rel)]['sha'] != want_sha:
        return False
    mac_row = rows.get(f'MAP/{name}.MAC')
    mac_in_mods = (mac_row is not None and mac_row['before'] is not None) or (
        mac_row is None and f'{name}.MAC' in dd_inputs.local)
    info = None
    if f'{name}.MAPINFO.JSON' in dd_inputs.local:
        try:
            with open(dd_inputs.local[f'{name}.MAPINFO.JSON'], encoding='utf-8') as f:
                info = json.load(f)
        except (OSError, ValueError):
            return False
    kind = mdd.KIND_IMPORTED if info is not None else mdd.KIND_MOD if mac_in_mods else mdd.KIND_STOCK
    ctx = mapcache.context('destruct_data', kind=kind, info=info, overrides=overrides)

    def pre_digest(member: str):
        up = member.upper()
        if up == f'{name}.MAC':
            return sources.get('MAC')
        if up == f'{name}.MAD':
            return sources.get('MAD')
        return dd_inputs.digest(member)

    hit = mapcache.Memo('destruct').lookup(name, ctx, mapcache.Recorder(lambda _: None, pre_digest))
    return isinstance(hit, bytes) and sha256(hit) == want_sha


def _nav_matches(book: ledger.Ledger, nav_maps, nav_recipe: str, name: str) -> bool:
    import rebuild_navigation as rnav
    key = rnav._input_key(nav_maps, name, nav_recipe)
    return rnav._current(book, name, key)


def prepare_incremental(game_dir, *, planned: str, cache, root41: str | None,
                        material_compat: bool, include_fleet: bool) -> KeepPlan:
    """Keep provably unchanged streamworld maps intact across an install, undoing only maps that may change.

    Falls back cleanly to full remove(game_dir) whenever _COMMON, the shared pool, MapUnderlay, or any
    global invariant changed or is damaged."""
    root = os.fspath(game_dir)
    book = ledger.Ledger(root)
    if not book.owned_by(OWNER):
        return KeepPlan()
    if (not make_map_underlay.wanted(planned)
            or streamworld.range_problem(root)
            or not streamworld.range_assets_current(root, book)
            or _pending(book) is not None):
        remove(root)
        return KeepPlan()
    try:
        _verify_pool(root, book)
        ctx = Context(root)
        common = ctx.common()
    except Exception:
        remove(root)
        return KeepPlan()
    recorded = _record_names(book)
    if SHARED not in recorded:
        remove(root)
        return KeepPlan()
    _hash_records_ahead(book, recorded)
    if not _common_current(book, common):
        remove(root)
        return KeepPlan()

    import edf41_maps
    import edf5_dlc
    import make_destruct_data as mdd
    import make_xm_maps
    import map_import
    import mapcache
    import nav_geometry
    import obj_model
    import rebuild_navigation as rnav

    # Parallel pre-hash of nav receipts/meshes & RABs for all installed maps.
    map_names = [n for n in recorded if n != SHARED]
    extra_rels = [f'MAP/{n}.{ext}' for n in map_names for ext in ('RAB', *rnav.FILES)] + [
        rnav._receipt(n) for n in map_names]
    book.hash_ahead(extra_rels, _hash_workers())

    # Prepare upstream metadata once.
    reg5 = edf5_dlc.registry() or {}
    groups5 = reg5.get('groups', {})
    files5 = reg5.get('files', {})
    xm_folder = obj_model.model_dir(make_xm_maps.MODEL_DIR)
    xm_maps = make_xm_maps._index(xm_folder)
    im_maps = map_import._index(obj_model.model_dir(map_import.MODEL_DIR))
    custom_claims = (set(groups5) | set(edf41_maps.MAPS) | set(xm_maps) | set(im_maps))
    stamp41 = modfiles.load_json(os.path.join(root, 'Mods', edf41_maps.STAMP), {}) if root41 else {}
    e41 = None
    if root41:
        try:
            e41 = edf41_maps.Archives(root41)
            if e41.why:
                e41 = None
        except Exception:
            e41 = None
    e6_maps = None
    if xm_maps:
        try:
            e6_maps = edf41_maps.Archives(root)
        except Exception:
            e6_maps = None
    dd_inputs = mdd.MapInputs(root)
    dd_overrides = mdd.load_overrides()
    nav_maps = nav_geometry.Maps(root)
    nav_recipe = json.dumps(mapcache.context('rebuild_navigation', 'rebuild_navigation'), sort_keys=True)
    ctx_names = set(ctx.names())

    kept: set[str] = set()
    dirty: list[str] = []
    all_pre_shas: dict[str, str] = {}
    all_base_shas: dict[str, dict[str, str]] = {}

    for name in map_names:
        if name not in ctx_names or not _map_current(book, ctx, name, None):
            dirty.append(name)
            continue
        rows = _receipt(book, name)
        receipt = json.loads(Path(book.disk(_record(name))).read_bytes())
        sources = receipt.get('sources') or {}
        pre_shas = {ledger.key(rel): row['before'] for rel, row in rows.items() if row['before'] is not None}
        base_owners = {row['owner'] for rel, row in rows.items()
                       if rel in (f'MAP/{name}.MAC', f'MAP/{name}.MAD')} - {OWNER, make_map_underlay.OWNER}

        # Special dedicated map: AF_STEELTIDE (no underlay, no destruct, dedicated nav).
        if name == STEEL:
            if base_owners != {'land-battleship'} or not include_fleet:
                dirty.append(name)
                continue
            try:
                import install_landship
                fleet_files = install_landship.prepare(root, install_landship.payload())
                ok = True
                for rel, raw in fleet_files.items():
                    k = ledger.key(rel)
                    want = sha256(raw)
                    have = pre_shas[k] if k in pre_shas else ledger.disk_sha(book.mods, book.disk(rel))
                    if have != want or book.owners(rel) != ['land-battleship']:
                        ok = False
                        break
                if ok and not rnav._dedicated(book)[1]:
                    kept.add(name)
                    all_pre_shas.update(pre_shas)
                else:
                    dirty.append(name)
            except Exception:
                dirty.append(name)
            continue

        # Check upstream writer stability.
        base_for_underlay: dict[str, str] | None = None
        upstream_ok = False
        if not base_owners:
            upstream_ok = name not in custom_claims
        elif base_owners == {edf41_maps.OWNER}:
            if e41 is not None and name in edf41_maps.MAPS:
                try:
                    upstream_ok = edf41_maps._current(
                        book, stamp41, name, edf41_maps._source(name, e41),
                        material_compat=material_compat, defer_navigation=True)
                except Exception:
                    upstream_ok = False
        elif base_owners <= {'bigmap', 'mushroom_district', 'tide_reef'} and len(base_owners) == 1:
            grp = next(iter(base_owners))
            try:
                upstream_ok = cache.current(grp, shas_override=pre_shas)
            except Exception:
                upstream_ok = False
        elif base_owners == {edf5_dlc.OWNER}:
            grp = groups5.get(name)
            if isinstance(grp, dict) and grp.get('kind') == 'map':
                base_map: dict[str, str] = {}
                ok = True
                for rel in grp.get('files', ()):
                    entry = files5.get(rel)
                    if not entry or edf5_dlc.OWNER not in book.owners(rel):
                        ok = False
                        break
                    folder, _, fname = rel.replace('\\', '/').partition('/')
                    stem, dot, ext = fname.rpartition('.')
                    is_primary = folder.upper() == 'MAP' and '/' not in fname and bool(dot) and stem.upper() == name
                    ext_u = ext.upper()
                    if is_primary:
                        base_map[ext_u] = entry['sha']
                    if not (is_primary and ext_u in ('MAC', 'MAD', 'RAB')):
                        if ledger.disk_sha(book.mods, book.disk(rel)) != entry['sha'] and not rnav.finalized(book, rel):
                            ok = False
                            break
                if ok:
                    base_for_underlay = base_map
                    upstream_ok = True
        elif base_owners == {make_xm_maps.OWNER}:
            entry = xm_maps.get(name)
            if entry is not None and e6_maps is not None and xm_folder is not None:
                try:
                    pack_items = list(entry['files'].items())
                    with ThreadPoolExecutor(min(8, max(1, len(pack_items)))) as ex:
                        digests = list(ex.map(sha256_file, [os.path.join(xm_folder, fn) for fn, _ in pack_items]))
                    if all(got == want for (_, want), got in zip(pack_items, digests)):
                        base_map = {}
                        for fn, sha in pack_items:
                            stem, dot, ext = fn.rpartition('.')
                            if dot and stem.upper() == name:
                                base_map[ext.upper()] = sha
                        donor = entry['donor']
                        ok = True
                        for w in entry['weathers']:
                            for ext in ('MAE', 'RAB'):
                                rel = f'MAP/{name}_{w}.{ext}'
                                want = sha256(e6_maps.read(f'{donor}_{w}.{ext}'))
                                if make_xm_maps.OWNER not in book.owners(rel) or ledger.disk_sha(book.mods, book.disk(rel)) != want:
                                    ok = False
                                    break
                            if not ok:
                                break
                        if ok:
                            for n_sfx in make_xm_maps.NAVMESH:
                                rel = f'MAP/{name}.{n_sfx}'
                                if make_xm_maps.OWNER not in book.owners(rel):
                                    ok = False
                                    break
                                if not rnav.finalized(book, rel):
                                    want = (entry['files'][f'{name}.{n_sfx}'] if f'{name}.{n_sfx}' in entry['files']
                                            else sha256(e6_maps.read(f'{donor}.{n_sfx}')))
                                    if ledger.disk_sha(book.mods, book.disk(rel)) != want:
                                        ok = False
                                        break
                        if ok:
                            base_for_underlay = base_map
                            upstream_ok = True
                except Exception:
                    upstream_ok = False

        if not upstream_ok:
            dirty.append(name)
            continue

        # Check downstream stages (underlay, destruct, navigation) against pre-streamworld geometry.
        try:
            if (not _underlay_matches(root, book, ctx.maps, name, rows, sources, base_for_underlay)
                    or not _destruct_matches(root, book, dd_inputs, dd_overrides, name, rows, sources)
                    or not _nav_matches(book, nav_maps, nav_recipe, name)):
                dirty.append(name)
                continue
        except Exception:
            dirty.append(name)
            continue

        kept.add(name)
        all_pre_shas.update(pre_shas)
        if base_for_underlay is not None:
            all_base_shas[name] = base_for_underlay

    if not kept:
        remove(root)
        return KeepPlan()
    if dirty:
        try:
            remove_maps(root, dirty)
        except Exception:
            remove(root)
            return KeepPlan()
    return KeepPlan(maps=frozenset(kept), pre_shas=all_pre_shas, base_shas=all_base_shas)


_SWAP = f'{ROOT}/UPGRADE/{STEEL}'
_CHECKPOINT = _SWAP + '/UNDO.JSON'


def _shadow(rel):
    return f'{_SWAP}/OLD/{rel}'


def _require_committed(book, name, rows):
    for rel, row in rows.items():
        if (book.owners(rel) != [row['owner']] or not book.written_by(row['owner'], rel)
                or book.files[ledger.key(rel)]['sha'] != row['after']):
            raise ValueError(f'{name}: edited or missing resource {rel}')
        if row['before']:
            old = _backup(name, rel)
            if not book.written_by(OWNER, old) or book.files[ledger.key(old)]['sha'] != row['before']:
                raise ValueError(f'{name}: damaged original {rel}')


def _retire_shadow(book):
    # Once the checkpoint is gone all remaining backups are unreachable.
    if OWNER in book.owners(_CHECKPOINT):
        book.release(OWNER, [_CHECKPOINT])
    orphans = [rel for rel in book.owned_by(OWNER) if rel.startswith(_SWAP + '/OLD/')]
    if orphans:
        book.release(OWNER, orphans)


def _pending(book):
    if OWNER not in book.owners(_CHECKPOINT):
        return None
    if not os.path.exists(book.disk(_CHECKPOINT)):
        # release() removes a file immediately before its journal write.
        # Recognize this interruption only with the retired receipt intact.
        prior = _shadow(_record(STEEL))
        if (book.written_by(OWNER, prior) and book.written_by(OWNER, _record(STEEL)) and
                book.files[ledger.key(prior)]['sha'] == book.files[ledger.key(_record(STEEL))]['sha']):
            _require_committed(book, STEEL, _receipt(book, STEEL))
            _retire_shadow(book)
            return None
    if not book.written_by(OWNER, _CHECKPOINT):
        raise ValueError('Unreadable or modified Steel Tide upgrade checkpoint')
    previous = json.loads(Path(book.disk(_CHECKPOINT)).read_bytes())
    if previous.get('version') != VERSION or previous.get('name') != STEEL:
        raise ValueError('Unrecognized Steel Tide checkpoint')
    rows = previous['files']
    allowed = {f'MAP/{STEEL}.{ext}' for ext in ('MAC', 'MAD', 'FRINGE', 'STREAM')}
    allowed |= _extra(STEEL) | {_record(STEEL), _inventories()['land-battleship']}
    if _record(STEEL) not in rows or not rows.keys() <= allowed:
        raise ValueError('Unexpected file in Steel Tide checkpoint')
    return rows


def _restore_upgrade(book, changes):
    extras = _extra(STEEL)
    # Preflight every destination and original before changing the first byte.
    for rel, row in changes.items():
        if row['owner'] not in (OWNER, 'land-battleship') or book.owners(rel) not in ([], [row['owner']]):
            raise ValueError(f'{rel}: unexpected writer during Steel Tide rollback')
        disk = sha256_file(book.disk(rel))
        if disk not in (row['before'], row['after']):
            raise ValueError(f'{rel}: modified after the Steel Tide update')
        if row['before'] is None:
            if rel not in extras:
                raise ValueError(f'{rel}: invalid new block path')
        elif not book.written_by(OWNER, _shadow(rel)) or book.files[ledger.key(_shadow(rel))]['sha'] != row['before']:
            raise ValueError(f'{rel}: missing or altered rollback copy')
    restored = []
    for rel, row in changes.items():
        if row['before'] is None:
            continue
        original = Path(book.disk(_shadow(rel))).read_bytes()
        book.put(row['owner'], rel, original, written=restored)
        del original
    # Retire only new FMBs. The common 00..99 range and the original
    # per-map undo files are never touched by this transaction.
    added = []
    for rel, row in changes.items():
        if row['before'] is None:
            if not book.owners(rel) and sha256_file(book.disk(rel)) == row['after']:
                book.record(OWNER, rel, row['after'])
            added.append(rel)
    if added:
        dropped, kept = book.release(OWNER, added)
        if kept:
            raise ValueError(f'{kept}: modified while retiring the streaming extension')
        restored.extend(dropped)
    _retire_shadow(book)
    return restored


def rollback_map(game_dir, name=STEEL):
    """Restore the pre-upgrade Steel Tide pool, keeping all other maps live."""
    if name != STEEL:
        raise ValueError('Only Steel Tide has a private pool upgrade')
    book = ledger.Ledger(os.fspath(game_dir))
    previous = _pending(book)
    if previous:
        return _restore_upgrade(book, previous)
    _retire_shadow(book)
    return []


def _upgrade_files(book, name, rows, sources, files):
    """Plan against the current owner while retaining the very first uninstall baseline."""
    files = dict(files)
    _check_set(name, files)
    _check_templates(book, name, files)
    writers = {rel: rows[rel]['owner'] if rel in rows else OWNER for rel in files}
    _inventory(book, name, files, writers)
    if not rows.keys() <= files.keys() or not files.keys() - rows.keys() <= _extra(name):
        raise ValueError(f'{name}: incompatible prior map inventory')
    target = {}
    changes = {}
    for rel, data in files.items():
        old = rows.get(rel)
        if not old and (book.owners(rel) or book.state(rel) != ledger.ABSENT):
            raise FileExistsError(f'{rel}: existing block is not part of this map')
        digest = sha256(data)
        target[rel] = dict(owner=writers[rel], before=old['before'] if old else None, after=digest)
        if not old or old['after'] != digest:
            changes[rel] = dict(owner=writers[rel], before=old['after'] if old else None, after=digest)
    if changes:
        receipt = _record(name)
        files[receipt] = _encode(dict(version=VERSION, name=name, files=target, sources=sources))
        changes[receipt] = dict(owner=OWNER, before=book.files[ledger.key(receipt)]['sha'], after=sha256(files[receipt]))
    return files, changes


def install_map(game_dir, name=STEEL, *, prepared=None):
    """Upgrade one installed map with rollback under the normal game lock.

    Keep the 100-slot deployment as a durable recovery point. No other
    map, navigation mesh, user setting or shared template is rewritten.
    """
    if name != STEEL:
        raise ValueError('Only Steel Tide has a private pool upgrade')
    root = os.fspath(game_dir)
    book = ledger.Ledger(root)
    _verify_pool(root, book)
    previous = _pending(book)
    receipt = _record(name)
    if previous and (not book.written_by(OWNER, receipt) or
                     book.files[ledger.key(receipt)]['sha'] != previous[receipt]['after']):
        _restore_upgrade(book, previous)
        previous = None
    shared = _receipt(book, SHARED)
    _require_committed(book, SHARED, shared)
    rows = _receipt(book, name)
    _require_committed(book, name, rows)
    ctx = Context(root)
    ctx._props_hash = manifest.fnv(Path(book.disk(PROPS)).read_bytes())
    source = ctx._source(name)
    inputs = ctx._identity(source)
    files = _load_stage(prepared, name, inputs) if prepared is not None else ctx._build(name, source)
    del source
    _check_map(name, files, ctx.props_hash)
    targets, changes = _upgrade_files(book, name, rows, inputs, files)
    if not changes:
        return []
    if previous:
        # Replace an existing upgrade while preserving the same first
        # rollback point, not a chain of progressively larger backups.
        _restore_upgrade(book, previous)
        rows = _receipt(book, name)
        targets, changes = _upgrade_files(book, name, rows, inputs, files)
        if not changes:
            return []
    written = []
    try:
        for rel, row in changes.items():
            if row['before']:
                original = Path(book.disk(rel)).read_bytes()
                if sha256(original) != row['before']:
                    raise ValueError(f'{rel}: changed during upgrade preparation')
                _save_undo(book, _shadow(rel), original)
                del original
        _save_undo(book, _CHECKPOINT, _encode(dict(version=VERSION, name=name, files=changes)))
        # The new blocks must exist before their MAC records can be loaded.
        ordered = sorted(changes, key=lambda r: (r == receipt, r.endswith('.STREAM'), not r.endswith('.FMB'), r))
        for rel in ordered:
            if sha256_file(book.disk(rel)) != changes[rel]['before']:
                raise ValueError(f'{rel}: changed while upgrading {name}')
            book.put(changes[rel]['owner'], rel, targets[rel], written=written)
        _require_committed(book, name, _receipt(book, name))
    except BaseException:
        rollback_map(root, name)
        raise
    return written


def remove(game_dir) -> tuple[list[str], list[str]]:
    """Restore all original writers before navigation, regeneration or uninstall."""
    rollback_map(game_dir)
    book = ledger.Ledger(os.fspath(game_dir))
    names = _record_names(book)
    if names:
        _hash_records_ahead(book, names)
    groups = [(name, _receipt(book, name)) for name in names]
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
