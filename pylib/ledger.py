"""Who owns the files the tools generate under <game>/Mods, so removing one tool's files never pulls a file
another one still uses (the jet guns are written by make_jets, make_sub and the test range alike; the test
range's jets fly in the models make_jets writes).

The ledger is Mods/.edf6vc_files.json: per file (its path under Mods, upper case) the owners that need it and
the SHA-256 of the bytes last written. An owner is a tool (OWNERS): the one that wrote the file, or one whose
own files refer to it (`need`). `release` drops an owner; a file nobody needs any more is deleted, unless it
no longer holds what was written (someone else changed it: kept, and reported).
Files from before the ledger: one that a tool needs gets the owner LEGACY besides (its writer is not known, so
releasing the need never deletes it); the tool that writes it takes it over when it writes it again (put) or
releases it as its own (release with writer=True), and a file the ledger does not know at all belongs to the
writer that releases it, as it did before the ledger.
A shared file installed over another mod's may carry `restore`: the SHA-256 of that pre-install original, kept under
Mods/.edf6vc_files_backup (defer_restore); the last release puts it back unless the file was changed since.
`writers` separately records each writer's committed hash. Releasing its need does not erase that provenance while
consumers remain; `need` never grants it. A writer can also remember a root's dependency closure, tied to that root's
committed hash, so an upgrade replaces consumer references instead of accumulating obsolete dependencies.
An in-progress dependency replacement retains `previous` paths before any root write; they are cleared only after
all consumer additions and releases succeed, allowing a restarted installer to finish the same reference transfer.

Every write is atomic (pylib/modfiles.py atomic_write): a failed or interrupted write leaves the old file whole.

Provenance (`history`): every SHA-256 a writer of ours recorded for a path, by writer, whatever became of the entry
since (released, rewritten). It is gathered from the snapshot's `history` and every entry the snapshot and the journal
hold, and written into the snapshot whenever that is rewritten. A file on disk is then one of four (`state`): ABSENT;
CURRENT (the bytes its entry records); STALE (other bytes, but bytes one of our writers wrote there before: an earlier
product of ours, never another mod's); FOREIGN (bytes no writer of ours ever wrote there). A writer overwrites ABSENT and
STALE files as its own (`blocked`), leaves a FOREIGN one as it is and says so (`refuse`: the installer lists them all at
its end and fails), and decides CURRENT files of other owners by its own rule. `release` deletes a STALE file like an
unchanged one (only FOREIGN bytes are kept), and `sweep` deletes the STALE files no entry holds any more.
2026-12-02: 239 files under Mods/MAP that an earlier release had left without an entry ("someone else changed it") were
taken by every map writer for another mod's and never rewritten again (stale DESTRUCT data, old-format underlay MADs,
an empty shared texture pool).
Provenance by content (`marked`): a file whose own bytes carry a mark only our tools put there is an earlier product of
ours too (STALE) though no writer recorded its bytes: a map MAD whose collision has underlay bodies
(map_underlay.TAG in their names: tools/make_map_underlay.py's). 2026-12-02: Mods/MAP/XM_STORY_HAWAII.MAD, written by
a release before the ledger's history, underlaid, was taken for another mod's and failed the install.

Storage: a snapshot (the manifest, rewritten whole, carrying its generation `gen`) plus an append-only journal
(Mods/.edf6vc_files.<gen>.jrnl). A save appends ONE line `{"set": {KEY: entry | null}}` (the entries it changed,
null = removed), flushed and fsynced before it returns; the ledger is the snapshot with the journal's lines replayed on
top. Only when the journal passes JOURNAL_LIMIT (or has a torn tail) is the snapshot rewritten, with gen + 1; the old
journal is then no longer read (its gen is stale) and is deleted at the next rewrite. An install of thousands of
files thus rewrites the ~0.5 MB snapshot about once instead of once per file. A line is the unit of durability: a crash
tears at most the last line (no newline), which is ignored (that save never returned), never a middle one (that raises).
Nothing outside this module may read the manifest file alone: use Ledger(game).files.

More than one process writes it (the installer's flows, the in-game menu's background generator
tools/loadout_generator.py, which may outlive the game): every writer holds the generator's lock
(loadout_generator.generate_lock / wait_generate_lock) for its whole flow, and every save re-reads the file and merges
this object's own changes since it last read it into what is there now (merge_files): an object loaded before another
process saved never writes that process's entries back out.
"""
from __future__ import annotations

import json
import os
import struct
from collections.abc import Iterable, Mapping

import bigmap
import xm_units
from modfiles import atomic_write, open_making_dirs, sha256, sha256_file

MANIFEST = '.edf6vc_files.json'
JOURNAL_PREFIX = '.edf6vc_files.'
JOURNAL_SUFFIX = '.jrnl'
JOURNAL_LIMIT = 1 << 20   # bytes of journal before the snapshot is rewritten
BACKUP = '.edf6vc_files_backup'
OWNERS = ('jets', 'sub', 'testrange', 'testrange_sub', 'calls', 'katyusha', 'bigmap', 'artillery', 'chute', 'drill', 'stockstores', 'stockholds', 'sidecar', 'sedan', 'emc', 'ultimate', 'barrage', 'voxel_fracture', 'voxel_stock', 'vulcan', 'bmpt', 'quadvulcan', 'emp', 'tunguska', 'pzh2000', 'sturmtiger', 'ciws_phalanx', 'flak88', 'apocalypse', 'gdf005', 'laser', 'railgun', 'tos1', 'patriot', 'sazabi', 'dreadnought', 'c130', 'helicarrier', 'real_jets', 'dolls', 'proteus', 'optics', 'loadout', 'edf41', 'menu_preview', 'roomui', 'edf41maps', 'edf41sound', 'edf5dlc', 'edf41menubg', 'edf41outfit', 'xmmaps', 'importmaps', 'mushroom_district', 'tide_reef', 'worldmap', 'aura_vehicles', 'zwclass', 'zwvehicle', 'airraider', 'uiskin', 'mappool', 'mapunderlay', 'destruct', 'navigation', 'worldhires', 'worldbuildings')
# and every X-Morph unit, its own owner (pylib/xm_units.py: tools/make_xmorph.py writes each unit's files under its key)
OWNERS += ('streamworld', 'streamworld_fringe', 'fortress-aa', 'land-battleship', *(u.key for u in xm_units.ported()))
LEGACY = 'legacy'   # a file from before the ledger that a tool needs: its writer is not recorded
HISTORY_LIMIT = 16   # SHA-256s kept per path and writer (the latest)
ABSENT, CURRENT, STALE, FOREIGN = 'absent', 'current', 'stale', 'foreign'   # Ledger.state

# FOREIGN files a writer left alone (Ledger.refuse): path key -> the writers. Process-wide: the installer runs every
# writer in its own process and reports them all at its end (tools/installer.py).
_REFUSED: dict[str, set[str]] = {}


def refused() -> list[tuple[str, list[str]]]:
    """[(path key, the writers that left it)] for every FOREIGN file refused since clear_refused."""
    return [(k, sorted(w)) for k, w in sorted(_REFUSED.items())]


def clear_refused() -> None:
    _REFUSED.clear()


def _remember(history: dict[str, dict[str, list[str]]], k: str, entry: dict | None) -> None:
    """Adds to `history` what `entry` (one path's entry as written) says was written there: each writer's hash, and for
    an entry from before `writers` was recorded, its sha under its owners (LEGACY's writer is not known: not ours)."""
    if not entry:
        return
    written = dict(entry.get('writers', {}))
    if not written and entry.get('sha'):
        written = {o: entry['sha'] for o in entry.get('owners', []) if o != LEGACY}
    for writer, sha in written.items():
        if not sha:
            continue
        shas = history.setdefault(k, {}).setdefault(writer, [])
        if shas and shas[-1] == sha:
            continue
        if sha in shas:
            shas.remove(sha)
        shas.append(sha)
        del shas[:-HISTORY_LIMIT]


_DISK_SHA: dict[tuple, str | None] = {}
_MARKED: dict[tuple[str, bool], bool] = {}   # (disk sha, a MAD) -> marked

# The underlay bodies' mark (pylib/map_underlay.py TAG; that module needs numpy, this one is in every tool): in the name
# of every body tools/make_map_underlay.py adds to a map's collision, and in no stock or other mod's map.
UNDERLAY_TAG = '_edf6underlay'


def marked(path: str) -> bool:
    """The file's own bytes say a tool of ours wrote it (module doc, provenance by content): a map MAD (MARC) whose
    collision.hkt names an underlay body. Any other file, or one that does not parse, is not."""
    if not path.upper().endswith('.MAD'):
        return False
    try:
        with open(path, 'rb') as f:
            data = f.read()
        hkt = bigmap.Marc.parse(data).get('collision.hkt')
    except (OSError, ValueError, KeyError, struct.error):
        return False
    return UNDERLAY_TAG.encode('ascii') in hkt


def _pool_stamp(mods: str) -> tuple | None:
    """The map texture pool manifest's stat: modfiles.sha256_file answers a pooled archive through it."""
    try:
        st = os.stat(os.path.join(mods, '.edf6vc_mappool.json'))
    except OSError:
        return None
    return st.st_mtime_ns, st.st_size, st.st_ino


def _disk_stamp(mods: str, path: str) -> tuple | None:
    """The state of Mods file `path` its hash holds for (its stat and the pool manifest's); None: not there."""
    try:
        st = os.stat(path)
    except OSError:
        return None
    return os.path.normcase(path), st.st_mtime_ns, st.st_size, st.st_ino, _pool_stamp(mods)


def disk_sha(mods: str, path: str) -> str | None:
    """sha256_file of Mods file `path` (`mods`: the Mods folder), hashed once per state of the file (_disk_stamp): the
    map writers ask about the same archives of hundreds of MB several times in one install."""
    stamp = _disk_stamp(mods, path)
    if stamp is None:
        return None
    if stamp not in _DISK_SHA:
        _DISK_SHA[stamp] = sha256_file(path)
    return _DISK_SHA[stamp]


def measured(mods: str, paths: list[str]) -> tuple[tuple[tuple, str | None], ...]:
    """The hashes this process holds of `paths` as they are now ((state, sha256) pairs: `seed`'s): a worker process
    given them does not read and hash those files again (tools/make_map_underlay.py _job)."""
    stamps = [_disk_stamp(mods, path) for path in paths]
    return tuple((stamp, _DISK_SHA[stamp]) for stamp in stamps if stamp is not None and stamp in _DISK_SHA)


def seed(hashes: tuple[tuple[tuple, str | None], ...]) -> None:
    """`measured`'s hashes taken by this process: disk_sha answers them while a file is in that state (its stat and the
    pool manifest's unchanged), and hashes it again once it is not."""
    _DISK_SHA.update(hashes)


def known_sha(mods: str, path: str) -> tuple[bool, str | None]:
    """(True, disk_sha) when this process holds the hash of `path` as it is now (or it is not there), else (False,
    None): no read."""
    stamp = _disk_stamp(mods, path)
    if stamp is None:
        return True, None
    return (True, _DISK_SHA[stamp]) if stamp in _DISK_SHA else (False, None)


def _copy(value):
    """A deep copy of the ledger's JSON data (dicts, lists, strings, numbers): copy.deepcopy's memo and dispatch made
    the per-file saves of an install (one per put) its slowest step; the ledger holds no shared or cyclic parts."""
    if isinstance(value, dict):
        return {k: _copy(v) for k, v in value.items()}
    if isinstance(value, list):
        return [_copy(v) for v in value]
    return value


def key(rel: str) -> str:
    """The ledger's name for a path under Mods (Windows paths are case-insensitive)."""
    return rel.replace('\\', '/').strip('/').upper()


def _same_bytes(path: str, data: bytes) -> bool:
    """Compare the actual file, including a pooled RAB whose ledger hash identifies its original."""
    try:
        stream = open(path, 'rb')
    except FileNotFoundError:
        return False
    with stream:
        if os.fstat(stream.fileno()).st_size != len(data):
            return False
        chunk = 1 << 20
        return all(stream.read(chunk) == data[start:start + chunk] for start in range(0, len(data), chunk))


def _merge_mapping(base: dict, mine: dict, disk: dict) -> dict:
    """Apply only this object's per-key edits, preserving another writer's metadata."""
    out = _copy(disk)
    for name in set(base) | set(mine):
        if base.get(name) == mine.get(name):
            continue
        if name in mine:
            out[name] = _copy(mine[name])
        else:
            out.pop(name, None)
    return out


def _merge_entry(base: dict | None, mine: dict | None, disk: dict | None) -> dict | None:
    """One file's entry: what this object changed since `base` (owners added / removed, the sha rewritten) applied to
    what is on disk now; owners another process added meanwhile are kept."""
    base_owners = list((base or {}).get('owners', []))
    mine_owners = list((mine or {}).get('owners', []))
    added = [o for o in mine_owners if o not in base_owners]
    removed = {o for o in base_owners if o not in mine_owners}
    owners = [o for o in (disk or {}).get('owners', []) if o not in removed]
    owners += [o for o in added if o not in owners]
    if not owners:
        return None
    sha = (mine or {}).get('sha') if mine is not None and (mine or {}).get('sha') != (base or {}).get('sha') else \
        (disk or {}).get('sha', (mine or {}).get('sha'))
    entry = dict(disk or mine or {})
    if (mine or {}).get('restore') != (base or {}).get('restore'):
        if mine and 'restore' in mine:
            entry['restore'] = mine['restore']
        else:
            entry.pop('restore', None)
    entry['owners'] = owners
    if sha is not None:
        entry['sha'] = sha
    for field in ('writers', 'dependencies'):
        merged = _merge_mapping((base or {}).get(field, {}), (mine or {}).get(field, {}),
                                (disk or {}).get(field, {}))
        if merged:
            entry[field] = merged
        else:
            entry.pop(field, None)
    return entry


def merge_files(base: dict[str, dict], mine: dict[str, dict], disk: dict[str, dict]) -> dict[str, dict]:
    """The ledger to write: `disk` (read just now) with every entry this object changed since `base` (what it last read)
    merged in (_merge_entry); entries it did not touch are disk's as they are."""
    out = _copy(disk)
    for k in set(base) | set(mine):
        if base.get(k) == mine.get(k):
            continue
        merged = _merge_entry(base.get(k), mine.get(k), disk.get(k))
        if merged is None:
            out.pop(k, None)
        else:
            out[k] = merged
    return out


class _Snapshot:
    """What this process has read of one ledger: the snapshot file (identified by `stamp`), its generation, and the
    journal lines of that generation replayed up to byte `offset` (so a re-read parses only what was appended since)."""

    def __init__(self, stamp: tuple | None, gen: int, files: dict[str, dict],
                 history: dict[str, dict[str, list[str]]] | None = None) -> None:
        self.stamp = stamp
        self.gen = gen
        self.files = files
        self.history: dict[str, dict[str, list[str]]] = history or {}   # provenance (module doc)
        for k, entry in files.items():
            _remember(self.history, k, entry)
        self.offset = 0
        self.torn = False   # bytes after the last newline: an unfinished line (crash, or another writer mid-append)


_SNAPSHOTS: dict[str, _Snapshot] = {}


class Ledger:
    """The ownership ledger of one game directory. Every change is saved at once, merged into the file as it is then."""

    def __init__(self, game_root: str, *, mods: str | None = None) -> None:
        self.mods = mods if mods is not None else os.path.join(game_root, 'Mods')
        self.path = os.path.join(self.mods, MANIFEST)
        self._at: tuple[_Snapshot, int] | None = None   # the ledger as of which `_base` is the file's (_synced)
        self.files: dict[str, dict] = self._read()
        self._base: dict[str, dict] = _copy(self.files)

    def _journal(self, gen: int) -> str:
        return os.path.join(self.mods, f'{JOURNAL_PREFIX}{gen}{JOURNAL_SUFFIX}')

    def _journals(self) -> dict[int, str]:
        """Every journal file under Mods by generation."""
        found: dict[int, str] = {}
        if os.path.isdir(self.mods):
            for name in os.listdir(self.mods):
                num = name[len(JOURNAL_PREFIX):-len(JOURNAL_SUFFIX)]
                if name.startswith(JOURNAL_PREFIX) and name.endswith(JOURNAL_SUFFIX) and num.isdigit():
                    found[int(num)] = os.path.join(self.mods, name)
        return found

    def _snapshot(self) -> _Snapshot:
        """The current ledger: the snapshot file plus its generation's journal, parsing only what is new."""
        try:
            st = os.stat(self.path)
        except FileNotFoundError:
            stamp = None
        else:
            stamp = (st.st_mtime_ns, st.st_size, st.st_ino)
        snap = _SNAPSHOTS.get(self.path)
        if snap is None or snap.stamp != stamp:
            files, gen, history = {}, 0, {}
            if stamp is not None:
                with open(self.path, encoding='utf-8') as f:
                    data = json.load(f)
                files, gen, history = data.get('files', {}), data.get('gen', 0), data.get('history', {})
            snap = _SNAPSHOTS[self.path] = _Snapshot(stamp, gen, files, history)
        journal = self._journal(snap.gen)
        try:
            size = os.stat(journal).st_size
        except FileNotFoundError:
            size = None
        if size is not None:
            if size == snap.offset:
                snap.torn = False
                return snap
            if size < snap.offset:   # replaced under us (a reset): start over from the snapshot
                del _SNAPSHOTS[self.path]
                return self._snapshot()
            with open(journal, 'rb') as f:
                f.seek(snap.offset)
                tail = f.read()
            end = tail.rfind(b'\n') + 1
            for line in tail[:end].splitlines():
                self._replay(snap, line)
            snap.offset += end
            snap.torn = end < len(tail)
        elif snap.offset:   # the journal is gone under us: start over from the snapshot
            del _SNAPSHOTS[self.path]
            return self._snapshot()
        return snap

    @staticmethod
    def _replay(snap: _Snapshot, line: bytes) -> None:
        for k, entry in json.loads(line)['set'].items():
            if entry is None:
                snap.files.pop(k, None)
            else:
                snap.files[k] = entry
                _remember(snap.history, k, entry)

    def _read(self) -> dict[str, dict]:
        snap = self._snapshot()
        self._at = (snap, snap.offset)
        return _copy(snap.files)

    def _synced(self, snap: _Snapshot) -> bool:
        """Nothing was written to the ledger since `_base` was what it held: then `_base` is the file as it is, and the
        merge of this object's changes onto it is those changes alone. An install's hundreds of operations on an
        unchanged ledger copied and compared all of it each time (most of a reinstall's ledger steps)."""
        return self._at is not None and self._at[0] is snap and self._at[1] == snap.offset

    def compact(self) -> None:
        """Folds the journal into a rewritten snapshot now."""
        self._save(compact=True)

    def _refresh(self) -> None:
        """Before a change: what is on disk now, with this object's unsaved changes (if any) merged on top."""
        if self._synced(self._snapshot()):
            return
        disk = self._read()
        self.files = merge_files(self._base, self.files, disk)
        self._base = disk

    def _save(self, compact: bool = False) -> None:
        """Re-read, merge this object's changes into it, append them to the journal (one fsynced line), rewrite the
        snapshot when the journal is full or torn, or remove the ledger when nothing is left."""
        snap = self._snapshot()
        disk = snap.files
        changed: dict[str, dict | None] | None = None
        if self._synced(snap):   # disk is _base: merge_files(_base, files, _base) touches only what this object changed
            merged = self.files
            changed = {k: _merge_entry(self._base.get(k), merged.get(k), self._base.get(k))
                       for k in set(self._base) | set(merged) if self._base.get(k) != merged.get(k)}
            for k, entry in changed.items():
                if entry is None:
                    merged.pop(k, None)
                else:
                    merged[k] = entry
            delta = {k: entry for k, entry in changed.items() if disk.get(k) != entry}
        else:
            merged = merge_files(self._base, self.files, disk)
            delta = {k: merged.get(k) for k in set(disk) | set(merged) if disk.get(k) != merged.get(k)}
        self._at = None
        if not merged:
            self._clear()
        else:
            line = (json.dumps({'set': delta}, sort_keys=True) + '\n').encode('utf-8')
            if snap.torn or compact or snap.offset + len(line) > JOURNAL_LIMIT:
                self._rewrite(snap.gen, merged, snap.history)
            elif delta:
                offset = snap.offset
                with open_making_dirs(self._journal(snap.gen), 'ab') as f:
                    start = f.seek(0, os.SEEK_END)
                    f.write(line)
                    f.flush()
                    os.fsync(f.fileno())
                    alone = start == offset and os.fstat(f.fileno()).st_size == start + len(line)
                if alone:   # the journal is what was replayed plus this line: replay it without reading it back
                    self._replay(snap, line)
                    snap.offset += len(line)
                if self._snapshot() is snap and snap.offset == offset + len(line):   # only this line was appended
                    self._at = (snap, snap.offset)
            else:
                self._at = (snap, snap.offset)
        self.files = merged
        if changed is None:
            self._base = _copy(merged)
        else:
            for k, entry in changed.items():
                if entry is None:
                    self._base.pop(k, None)
                else:
                    self._base[k] = _copy(entry)

    def _rewrite(self, gen: int, merged: dict[str, dict], history: dict[str, dict[str, list[str]]]) -> None:
        """The snapshot with `merged` and the provenance (`history` plus `merged`'s own), generation gen + 1 (atomic):
        the journal of `gen` is then stale. A journal older than `gen` cannot be open in any reader any more and goes
        now; the stale one at the next rewrite."""
        history = _copy(history)
        for k, entry in merged.items():
            _remember(history, k, entry)
        # One line: json's C encoder runs only without indent.
        atomic_write(self.path, json.dumps({'version': 1, 'gen': gen + 1, 'files': merged, 'history': history},
                                           sort_keys=True).encode('utf-8'))
        for old, path in self._journals().items():
            if old < gen:
                os.remove(path)

    def _clear(self) -> None:
        """Nothing is left: the journals first (a crash between leaves the whole old snapshot, never a part), then the file."""
        for path in self._journals().values():
            os.remove(path)
        if os.path.isfile(self.path):
            os.remove(self.path)
        _SNAPSHOTS.pop(self.path, None)

    def disk(self, rel: str) -> str:
        return os.path.join(self.mods, *key(rel).split('/'))

    def owners(self, rel: str) -> list[str]:
        return list(self.files.get(key(rel), {}).get('owners', []))

    def changed(self, rel: str) -> bool:
        """The file is not what was last written into it (someone else rewrote it since)."""
        entry = self.files.get(key(rel))
        return bool(entry) and sha256_file(self.disk(rel)) not in (None, entry.get('sha'))

    def history(self, rel: str) -> dict[str, list[str]]:
        """Every SHA-256 each writer of ours recorded for `rel` (oldest first), this object's unsaved entry included."""
        k = key(rel)
        out = {k: _copy(self._snapshot().history.get(k, {}))}
        _remember(out, k, self.files.get(k))
        return out[k]

    def _disk_sha(self, rel: str) -> str | None:
        return disk_sha(self.mods, self.disk(rel))

    def hash_ahead(self, rels: list[str], threads: int) -> None:
        """_disk_sha of each of `rels`, `threads` at a time (hashlib and the reads let go of the GIL): the map underlay
        asks the state of every map's three files before its workers start, one after the other ~10 s of a reinstall
        (2026-12-02)."""
        if threads <= 1 or len(rels) <= 1:
            for rel in rels:
                self._disk_sha(rel)
            return
        from concurrent.futures import ThreadPoolExecutor
        with ThreadPoolExecutor(threads) as pool:
            list(pool.map(self._disk_sha, rels))

    def state(self, rel: str) -> str:
        """ABSENT, CURRENT, STALE or FOREIGN (module doc): what the file on disk is to our writers."""
        disk = self._disk_sha(rel)
        if disk is None:
            return ABSENT
        entry = self.files.get(key(rel))
        if entry and disk == entry.get('sha'):
            return CURRENT
        if any(disk in shas for shas in self.history(rel).values()):
            return STALE
        mark = (disk, key(rel).endswith('.MAD'))   # the bytes, and whether a mark in them counts at this path
        if mark not in _MARKED:
            _MARKED[mark] = marked(self.disk(rel))
        return STALE if _MARKED[mark] else FOREIGN

    def refuse(self, owner: str, rel: str) -> None:
        """`owner` leaves the FOREIGN file at `rel` as it is: the installer reports it at its end (refused())."""
        _REFUSED.setdefault(key(rel), set()).add(owner)

    def blocked(self, owner: str, rel: str) -> bool:
        """The one rule of a writer whose files are its own alone: `rel` is not `owner`'s to (over)write. An ABSENT or
        STALE file is (an earlier product of ours, whosever entry it was); a FOREIGN one is not, and is refused (the
        installer reports it); a CURRENT one is not while another owner (or LEGACY) holds it."""
        st = self.state(rel)
        if st == FOREIGN:
            self.refuse(owner, rel)
            return True
        return st == CURRENT and any(o != owner for o in self.owners(rel))

    def sweep(self) -> list[str]:
        """Deletes every file no entry holds that is STALE (bytes one of our writers wrote there, or bytes `marked` as
        ours: left by an earlier release, or by a write lost since): nobody needs it. Returns the paths deleted."""
        self._refresh()
        deleted = []
        known = set(self._snapshot().history)
        maps = os.path.join(self.mods, 'MAP')
        if os.path.isdir(maps):   # the files `marked` can claim, with no history to name them
            known |= {key(f'MAP/{n}') for n in os.listdir(maps) if n.upper().endswith('.MAD')}
        for k in sorted(known - set(self.files)):
            if self.state(k) == STALE:
                os.remove(self.disk(k))
                deleted.append(self.disk(k))
        return deleted

    def put(self, owner: str, rel: str, data: bytes, *, written: list[str] | None = None) -> str:
        """Ensure the file holds `data`, register its writer and return its path. Only replacements/creations
        go into `written`, even when an existing file required a new writer record."""
        assert owner in OWNERS, owner
        path = self.disk(rel)
        changed = not _same_bytes(path, data)
        if changed:
            atomic_write(path, data)
        self._record_writer(owner, rel, sha256(data))
        if changed and written is not None:
            written.append(path)
        return path

    def put_files(self, owner: str, files: dict[str, bytes]) -> list[str]:
        """Install every file for its writer and return the paths physically written this time."""
        written: list[str] = []
        if len(files) >= 4:
            import install_files
            assert owner in OWNERS, owner
            rels = list(files)
            paths = [self.disk(rel) for rel in rels]

            def record(index: int, changed: bool) -> None:
                rel = rels[index]
                self._record_writer(owner, rel, sha256(files[rel]))
                if changed:
                    written.append(paths[index])

            if install_files.deploy(paths, list(files.values()), record):
                return written
        for rel, data in files.items():
            self.put(owner, rel, data, written=written)
        return written

    def record(self, owner: str, rel: str, sha: str) -> None:
        """Records a writer after its own transaction committed the file, without writing it a second time.
        The caller's committed hash must still match; a legacy dependency becomes a known writer's file."""
        assert owner in OWNERS, owner
        if sha256_file(self.disk(rel)) != sha:
            raise ValueError(f'{key(rel)}: not the committed file')
        self._record_writer(owner, rel, sha)

    def _record_writer(self, owner: str, rel: str, sha: str) -> None:
        self._refresh()
        entry = self.files.setdefault(key(rel), {'owners': []})
        if (owner in entry['owners'] and LEGACY not in entry['owners'] and entry.get('sha') == sha
                and entry.get('writers', {}).get(owner) == sha):
            return
        if LEGACY in entry['owners']:
            entry['owners'].remove(LEGACY)
        if owner not in entry['owners']:
            entry['owners'].append(owner)
        entry['sha'] = sha
        entry.setdefault('writers', {})[owner] = sha
        self._save()

    def written_by(self, owner: str, rel: str) -> bool:
        """Exact committed writer proof, including after that writer's owner was released."""
        entry = self.files.get(key(rel), {})
        digest = entry.get('writers', {}).get(owner)
        return digest is not None and digest == entry.get('sha') and sha256_file(self.disk(rel)) == digest

    def dependency_closure(self, owner: str, rel: str) -> set[str] | None:
        """The last committed root's schema; a user edit conservatively retains its previous dependencies."""
        entry = self.files.get(key(rel), {})
        closure = entry.get('dependencies', {}).get(owner)
        if not isinstance(closure, dict) or closure.get('sha') != entry.get('sha'):
            return None
        return {key(path) for path in closure['files']}

    def remember_dependencies(self, owner: str, rel: str, files: list[str]) -> None:
        """Record a writer's complete root closure; a consumer cannot create writer provenance."""
        self.remember_all_dependencies(owner, {rel: files})

    def remember_all_dependencies(self, owner: str, closures: Mapping[str, Iterable[str]]) -> None:
        """remember_dependencies of every root in `closures` in one save. No file changes between them, so a crash
        leaves what one before the first would have: none of these closures recorded, every file and owner as it was.
        A root that is not `owner`'s raises with the ones before it saved, as one call each does."""
        self._refresh()
        remembered = False
        try:
            for rel, files in closures.items():
                if not self.written_by(owner, rel):
                    raise ValueError(f'{key(rel)}: not {owner}\'s committed root')
                entry = self.files[key(rel)]
                closure = {'sha': entry['sha'], 'files': sorted({key(path) for path in files})}
                previous = entry.get('dependencies', {}).get(owner, {}).get('previous')
                if previous:
                    closure['previous'] = previous
                if entry.get('dependencies', {}).get(owner) != closure:
                    entry.setdefault('dependencies', {})[owner] = closure
                    remembered = True
        finally:
            if remembered:
                self._save()

    def pending_dependencies(self, owner: str, rel: str) -> set[str]:
        """Previous consumer references retained until their replacement has fully committed."""
        entry = self.files.get(key(rel), {})
        return set(entry.get('dependencies', {}).get(owner, {}).get('previous', ()))

    def stage_dependencies(self, owner: str, rel: str, files: list[str]) -> None:
        """Checkpoint the old graph before any root bytes change, so interruption cannot lose references."""
        self._refresh()
        if not self.written_by(owner, rel):
            raise ValueError(f'{key(rel)}: not {owner}\'s committed root')
        entry = self.files[key(rel)]
        closure = entry.setdefault('dependencies', {}).setdefault(owner, {'sha': entry['sha'], 'files': []})
        closure['previous'] = sorted(set(closure.get('previous', ())) | {key(path) for path in files})
        self._save()

    def complete_dependencies(self, owner: str, rel: str) -> None:
        """Forget the old graph only after every consumer need/release succeeded."""
        self._refresh()
        closure = self.files.get(key(rel), {}).get('dependencies', {}).get(owner, {})
        if closure.pop('previous', None) is not None:
            self._save()

    def defer_restore(self, rel: str, data: bytes) -> None:
        """Keeps the pre-install bytes until the last consumer releases a shared file.
        Its writer may remove its own transaction backups before the remaining consumers are uninstalled.
        Bytes equal to what our tools registered for it are not a pre-install original (a writer that backed up a file
        another of our tools had already written): nothing is kept, and the last release deletes the file."""
        self._refresh()
        entry = self.files[key(rel)]
        if 'restore' in entry or sha256(data) == entry.get('sha'):
            return
        atomic_write(self._backup(key(rel)), data)
        entry['restore'] = sha256(data)
        self._save()

    def restores(self, rel: str) -> bool:
        """The ledger keeps the file's pre-install original: its last release puts that back (writers leave the file
        to it rather than deleting it themselves)."""
        return 'restore' in self.files.get(key(rel), {})

    def ours(self, rel: str) -> bool:
        """The file on disk is what one of our tools registered for it (a known owner, not only LEGACY, and the
        registered bytes): not a pre-install original to back up."""
        entry = self.files.get(key(rel))
        return bool(entry) and bool(set(entry.get('owners', [])) - {LEGACY}) and \
            sha256_file(self.disk(rel)) == entry.get('sha')

    def _backup(self, k: str) -> str:
        return os.path.join(self.mods, BACKUP, *k.split('/'))

    def _drop_backup(self, k: str) -> None:
        """Removes a kept original and the directories left empty under BACKUP (BACKUP itself too)."""
        path = self._backup(k)
        if os.path.isfile(path):
            os.remove(path)
        root = os.path.join(self.mods, BACKUP)
        d = os.path.dirname(path)
        while os.path.isdir(d) and not os.listdir(d):
            os.rmdir(d)
            if os.path.normcase(d) == os.path.normcase(root):
                break
            d = os.path.dirname(d)

    def put_new(self, owner: str, rel: str, data: bytes) -> str | None:
        """Writes `data` only when nothing is at `rel` yet: into a temporary file beside it, then renamed onto the free
        name (os.rename never replaces on Windows), so a running game that opens the name sees no file or the whole one,
        and no file already there is ever overwritten. Records `owner` as with put. Returns the path written, None when
        a file was already there (left as it was)."""
        assert owner in OWNERS, owner
        path = self.disk(rel)
        if os.path.exists(path):
            return None
        os.makedirs(os.path.dirname(path), exist_ok=True)
        tmp = f'{path}.tmp-{os.getpid()}'
        try:
            with open(tmp, 'wb') as f:
                f.write(data)
                f.flush()
                os.fsync(f.fileno())
            os.rename(tmp, path)
        except FileExistsError:   # made meanwhile by someone else: theirs stays
            os.remove(tmp)
            return None
        except BaseException:
            if os.path.exists(tmp):
                os.remove(tmp)
            raise
        self._refresh()
        entry = self.files.setdefault(key(rel), {'owners': []})
        if owner not in entry['owners']:
            entry['owners'].append(owner)
        entry['sha'] = sha256(data)
        entry.setdefault('writers', {})[owner] = entry['sha']
        self._save()
        return path

    def need(self, owner: str, rel: str) -> None:
        """Records that `owner`'s own files refer to `rel`, which must exist (written by another owner)."""
        assert owner in OWNERS, owner
        path = self.disk(rel)
        if not os.path.isfile(path):
            raise FileNotFoundError(f'{key(rel)} is not installed')
        self._refresh()
        entry = self.files.setdefault(key(rel), {'owners': [LEGACY], 'sha': sha256_file(path)})
        if owner not in entry['owners']:
            entry['owners'].append(owner)
            self._save()

    def owned_by(self, owner: str) -> list[str]:
        return sorted(k for k, e in self.files.items() if owner in e.get('owners', []))

    def release(self, owner: str, rels: list[str] | None = None, writer: bool = False) -> tuple[list[str], list[str]]:
        """Drops `owner` from `rels` (default: every file it holds); `writer`: `owner` is the tool that writes
        them, so they are its own even where the ledger does not say so (from before it). Returns (deleted paths,
        paths kept although nobody needs them any more because someone else changed them)."""
        deleted: list[str] = []
        kept: list[str] = []
        self._refresh()
        for k in [key(r) for r in rels] if rels is not None else self.owned_by(owner):
            path = self.disk(k)
            entry = self.files.get(k)
            if entry is None:   # from before the ledger: its writer's alone, as it was
                if writer and os.path.isfile(path):
                    os.remove(path)
                    deleted.append(path)
                continue
            for gone in (owner, LEGACY) if writer else (owner,):
                if gone in entry['owners']:
                    entry['owners'].remove(gone)
            if entry['owners']:
                continue
            del self.files[k]
            restore = entry.get('restore')
            if not os.path.isfile(path):
                if restore:
                    self._drop_backup(k)   # removed by someone else since: nothing of ours left to put the original over
                continue
            disk = sha256_file(path)
            if disk != entry.get('sha') and not any(disk in shas for shas in self.history(k).values()):
                kept.append(path)   # someone else changed it since: theirs now, the original is not put over it
                if restore:
                    self._drop_backup(k)
                continue
            if restore:
                original = None
                if os.path.isfile(self._backup(k)):
                    with open(self._backup(k), 'rb') as f:
                        original = f.read()
                if original is None or sha256(original) != restore:
                    # Checked before anything is written: the loop goes on and the ledger is saved; our file stays
                    # rather than leaving neither it nor the original.
                    print(f'WARNING: {k}: the kept original ({self._backup(k)}) is '
                          f'{"missing" if original is None else "not what was kept"}; left the installed file as it is')
                    kept.append(path)
                    if original is None:
                        self._drop_backup(k)   # its directories, left empty
                    continue
                atomic_write(path, original)
                self._drop_backup(k)
                kept.append(path)
                continue
            os.remove(path)
            deleted.append(path)
        self._save()
        return deleted, kept
