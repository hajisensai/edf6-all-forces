"""The installer's per-map memo of the underlay and DESTRUCT steps (tools/make_map_underlay.py, make_destruct_data.py).

Both are pure functions of the files they read and of their code: a map's result is remembered under what its build
read (each file's name and the sha256 of its bytes, None for a file that was not there) and its context (the
generator's recipe: coderecipe's import-closure digest, also in the frozen installer's asset_recipes.json; the native
helpers, Python's and numpy's versions: coderecipe.environment; the switches the build takes). A later install
first reads the same files again: only when every one of an entry's files has the recorded bytes and the context is the
same is its value taken; anything else builds again (and records the new entry). A hit is the very value the build
gave for those inputs, never an older one for other inputs.

A build that writes its result over files it reads (the underlay of a map another step wrote: that step leaves its
file, now underlaid, as it is) reads its own result at the next install, and a build of its own result is not always
the same bytes (map_underlay's retiling): its key would never settle. So an entry also records the sha256 of the files
its result writes (`store`'s `outs`), and `settled` takes its value when the files hold that result now (every file
the result wrote has the recorded result's bytes, every other file its recorded input's): what is on disk is then that
very build's result, nothing to build or write. 2026-12-02: the four EDF4.1 maps were underlaid again at every install.

One folder of the machine (%LOCALAPPDATA%\\edf6-all-forces\\install-cache, beside pylib/checklock.py's lock folder):
every game folder and every install shares it (the key holds what the value depends on, so sharing can only miss).
A map's entries are a small manifest (NAMESPACE/<map>.json: the newest KEEP of them) and one blob each, holding its
key's digest and its payload's: a torn or foreign blob is a miss, the build runs again and replaces it. Blobs no
manifest names are removed when a manifest is rewritten, and the whole store is trimmed to CAP_BYTES, least recently
used first.
"""
from __future__ import annotations

import contextlib
import hashlib
import json
import os
import pickle
import tempfile
from pathlib import Path
from typing import Any, Callable

from modfiles import sha256

MAGIC = b'EDF6MC1\n'
VERSION = 1
KEEP = 3                # entries a map keeps (the inputs of an install and of the few before it)
CAP_BYTES = 4 << 30     # the store's size limit

Read = Callable[[str], 'bytes | None']
UNKNOWN = object()   # a Recorder's `digest` for a file it cannot name by hash without its bytes: read them


ENV = 'EDF6_INSTALL_CACHE'   # another folder (the tests': CMakeLists.txt, tools/selftest.py; never the installer)


def folder() -> Path:
    if os.environ.get(ENV):
        return Path(os.environ[ENV])
    return Path(os.environ.get('LOCALAPPDATA') or os.path.expanduser('~')) / 'edf6-all-forces' / 'install-cache'


_CONTEXT: dict[str, dict[str, Any]] = {}


def context(generator: str, module: str | None = None, **extra: Any) -> dict[str, Any]:
    """The code a build of `generator` (a buildcache recipe name: 'map_underlay', 'destruct_data'; `module`: its
    module when not tools/make_<generator>.py, buildcache.RECIPE_MODULES') runs, and `extra`."""
    if generator not in _CONTEXT:
        import coderecipe   # not buildcache: it names every generator (see coderecipe)
        env = coderecipe.environment()
        if generator in ('map_underlay', 'rebuild_navigation'):
            import shapely
            env = {**env, 'shapely': shapely.__version__, 'geos': shapely.geos_version_string}
        _CONTEXT[generator] = {'recipe': coderecipe.recipe(generator, module or 'make_' + generator),
                               'environment': env}
    return {'version': VERSION, 'generator': generator, **_CONTEXT[generator], **extra}


class Recorder:
    """`read` remembered: each file read once (the build and the lookup share the bytes), its sha256 recorded.
    `digest` (optional): a file's sha256 (None: not there) without reading what the build would get, UNKNOWN when
    only the bytes tell (a pooled map archive's original is named by the pool's manifest, modfiles.sha256_file:
    restoring it was most of a hit's time). A lookup asks only the hashes; the build reads the bytes."""

    def __init__(self, read: Read, digest: Callable[[str], Any] | None = None) -> None:
        self._read = read
        self._digest = digest
        self.data: dict[str, bytes | None] = {}
        self.shas: dict[str, str | None] = {}
        self.used: set[str] = set()   # the files the build itself read (a lookup's hashes are not): `used_reads`

    def __call__(self, name: str) -> bytes | None:
        self.used.add(name.upper())
        return self._load(name)

    def _load(self, name: str) -> bytes | None:
        key = name.upper()
        if key not in self.data:
            self.data[key] = self._read(name)
        return self.data[key]

    def sha(self, name: str) -> str | None:
        key = name.upper()
        if key not in self.shas:
            got = UNKNOWN if self._digest is None or key in self.data else self._digest(name)
            if got is UNKNOWN:
                data = self._load(name)
                got = None if data is None else sha256(data)
            self.shas[key] = got
        return self.shas[key]

    def reads(self) -> dict[str, str | None]:
        return {n: self.sha(n) for n in sorted({*self.data, *self.shas})}

    def used_reads(self) -> dict[str, str | None]:
        """The files the build read, by hash: exactly its inputs (`reads` also names the files the memo's lookups asked
        about; pylib/prebuilt.py keys the test site's copy of a map's result by these alone)."""
        return {n: self.sha(n) for n in sorted(self.used)}


def _digest(text: str) -> str:
    return hashlib.sha256(text.encode('utf-8')).hexdigest()


def _key_text(ctx: dict[str, Any], reads: dict[str, str | None]) -> str:
    return json.dumps({'context': ctx, 'reads': reads}, sort_keys=True, ensure_ascii=True)


class Memo:
    def __init__(self, namespace: str, root: Path | None = None) -> None:
        self.dir = (root or folder()) / namespace

    def _manifest(self, name: str) -> Path:
        return self.dir / f'{name.upper()}.json'

    def _entries(self, name: str) -> list[dict[str, Any]]:
        try:
            got = json.loads(self._manifest(name).read_text(encoding='utf-8'))
        except (OSError, ValueError):
            return []
        return [e for e in got if isinstance(e, dict) and isinstance(e.get('reads'), dict)] \
            if isinstance(got, list) else []

    def lookup(self, name: str, ctx: dict[str, Any], read: Recorder) -> Any | None:
        """The value recorded for `name` whose files `read` gives with the same bytes, under `ctx`; else None."""
        return self._find(name, ctx, read, lambda entry: entry['reads'])

    def settled(self, name: str, ctx: dict[str, Any], read: Recorder) -> Any | None:
        """The value recorded for `name` under `ctx` whose result the files `read` gives hold now (module doc): each
        file the result wrote with the result's bytes, each other file it read with the bytes it read; else None."""
        return self._find(name, ctx, read, lambda entry: {**entry['reads'], **entry['outs']} if 'outs' in entry else None)

    def _find(self, name: str, ctx: dict[str, Any], read: Recorder,
              wanted: Callable[[dict[str, Any]], dict[str, str | None] | None]) -> Any | None:
        ctx_digest = _digest(json.dumps(ctx, sort_keys=True, ensure_ascii=True))
        for entry in self._entries(name):
            if entry.get('context') != ctx_digest:
                continue
            want = wanted(entry)
            if want is None or any(read.sha(n) != sha for n, sha in want.items()):
                continue
            reads = entry['reads']
            key = _key_text(ctx, dict(sorted(reads.items())))
            blob = self.dir / f'{_digest(key)}.bin'
            try:
                data = blob.read_bytes()
            except OSError:
                continue
            head = len(MAGIC) + 64
            if (len(data) < head or not data.startswith(MAGIC)
                    or data[len(MAGIC):len(MAGIC) + 32] != hashlib.sha256(key.encode()).digest()
                    or data[len(MAGIC) + 32:head] != hashlib.sha256(data[head:]).digest()):
                continue
            with contextlib.suppress(OSError):
                os.utime(blob)
            return pickle.loads(data[head:])
        return None

    def store(self, name: str, ctx: dict[str, Any], reads: dict[str, str | None], value: Any,
              outs: dict[str, str] | None = None, trimmed: bool = True) -> None:
        """Records `value` as `name`'s build under `ctx` of the files `reads` (Recorder.reads); `outs`: the files its
        result writes (name -> sha256), for `settled`. `trimmed` False: the caller trims the store (`trim`) once after
        many small entries (trimming lists every blob of the store)."""
        key = _key_text(ctx, reads)
        payload = pickle.dumps(value, protocol=pickle.HIGHEST_PROTOCOL)
        blob = self.dir / f'{_digest(key)}.bin'
        _write(blob, MAGIC + hashlib.sha256(key.encode()).digest() + hashlib.sha256(payload).digest() + payload)
        entry = {'context': _digest(json.dumps(ctx, sort_keys=True, ensure_ascii=True)), 'reads': reads,
                 'blob': blob.name}
        if outs is not None:
            entry['outs'] = {n.upper(): sha for n, sha in outs.items()}
        old = [e for e in self._entries(name) if e.get('blob') != blob.name]
        kept = [entry, *old][:KEEP]
        _write(self._manifest(name), json.dumps(kept, sort_keys=True).encode())
        names = {e.get('blob') for e in kept}
        for e in old[KEEP - 1:]:
            if e.get('blob') not in names:
                with contextlib.suppress(OSError):
                    (self.dir / str(e.get('blob'))).unlink()
        if trimmed:
            trim(self.dir.parent, CAP_BYTES)


def stock_sha(archive: str, rel: str, where: list[int], read: Callable[[], bytes | None],
              measured: str | None = None) -> str | None:
    """The sha256 of stock file `rel` ('MAP/<name>') of `archive` (what `read()` gives; `where`: its offset and sizes
    there), remembered under the archive's identity as pylib/buildcache.inputs names it (its path, size, mtime and
    ctime: what decides a build cache group's stock input) and that place: a lookup of the memo asks the hash of every
    stock file a build read, and reading and decompressing them out of the archive was a third of a reinstall's
    underlay step (2026-12-02). Another archive (a game update) is a miss: read and hashed again. One small file a key,
    never rewritten (the first writer wins: two processes store the same hash). `measured` is the digest of this
    member already read by a cold build, so recording it needs no second read."""
    st = os.stat(archive)
    key = {'archive': [os.path.normcase(os.path.abspath(archive)), st.st_size, st.st_mtime_ns, st.st_ctime_ns, *where],
           'file': rel.upper()}
    path = folder() / 'stock' / f'{_digest(json.dumps(key, sort_keys=True))}.json'
    with contextlib.suppress(OSError, ValueError, AttributeError):
        got = json.loads(path.read_text(encoding='utf-8'))
        if got.get('key') == key and isinstance(got.get('sha'), str):
            return got['sha']
    sha = measured
    if sha is None:
        data = read()
        if data is None:
            return None
        sha = sha256(data)
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix=path.name + '.', suffix='.tmp', dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as f:
            f.write(json.dumps({'key': key, 'sha': sha}, sort_keys=True).encode())
        try:
            os.rename(tmp, path)   # never over an existing entry (a torn one is read as a miss above, every time)
        except FileExistsError:
            os.unlink(tmp)
    except BaseException:
        with contextlib.suppress(OSError):
            os.unlink(tmp)
        raise
    return sha


def _write(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix=path.name + '.', suffix='.tmp', dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as f:
            f.write(data)
        os.replace(tmp, path)
    except BaseException:
        with contextlib.suppress(OSError):
            os.unlink(tmp)
        raise


def trim(root: Path, cap: int) -> None:
    """Blobs of `root` removed, least recently used first, until the rest is at most `cap` bytes (a manifest naming a
    removed blob is a miss there)."""
    files = []
    for f in root.glob('*/*.bin'):
        with contextlib.suppress(OSError):
            st = f.stat()
            files.append((st.st_mtime, st.st_size, f))
    total = sum(size for _, size, _ in files)
    for _, size, f in sorted(files):
        if total <= cap:
            break
        with contextlib.suppress(OSError):
            f.unlink()
            total -= size
