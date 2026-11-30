"""A persistent, content-addressed store of deterministic game-derived builds, shared by the test processes.

Every test process (ctest runs each test in a process of its own, tools/selftest.py each test in a fresh worker) built
the same tracked vehicles from Root.cpk again: the War Thunder models' collision fitting, textures and compression,
10-30 s a kind, rebuilt by weapon_mount_native, the eight wt_tracked shards, footprint, emplacement, the range's
tracked test and the spawn catalog's shards (2026-11-27: about a third of tools/check.py --full's CPU time).

Only when $EDF6_DERIVED_CACHE names a folder (CMakeLists.txt and tools/selftest.py give every test shared_folder(), one
folder for the whole machine: every worktree's check.py reads the others' entries, a new worktree starts warm): the
installer and the release never set it and always build. The key holds everything an entry depends on, so sharing it
between worktrees (different generator sources, different inputs) can only miss, never return another tree's value.
A machine without the folder (CI's) builds everything for real once. The store is trimmed to CAP_BYTES, least recently
used first (a hit touches its entry's mtime).

An entry's name is the sha256 of its key: what the build reads (the archive's identity, the model folders' content;
buildcache.inputs, the installer's own incremental-update key), the code it runs (buildcache.source_recipe: the
generator's local import closure), the native helper DLL, Python's and numpy's versions. Its file holds that key text
and the sha256 of its pickled value: an entry whose key or digest does not match (a torn or foreign file) is built
again and replaced. Entries are written to a temporary file and renamed into place; the first writer of an entry wins
(the same key is the same value), a stale file is never read.
"""
from __future__ import annotations

import contextlib
import hashlib
import json
import os
import pickle
import sys
import tempfile
from pathlib import Path
from typing import Any, Callable, TypeVar

ENV = 'EDF6_DERIVED_CACHE'
CAP_BYTES = 6 << 30
VERSION = 1
MAGIC = b'EDF6DC1\n'
T = TypeVar('T')


def shared_folder() -> Path:
    """The one store of the machine's worktrees (next to pylib/checklock.py's lock folder). CMakeLists.txt computes the
    same path."""
    return Path(os.environ.get('LOCALAPPDATA') or os.path.expanduser('~')) / 'edf6-all-forces' / 'derived-cache'


def folder() -> Path | None:
    value = os.environ.get(ENV)
    return Path(value) if value else None


def environment() -> dict[str, Any]:
    """What every entry's value also depends on beyond its own key: the interpreter, numpy (the fitting's numerics)
    and the native helpers (pylib/edf6native.py) the build calls."""
    import edf6native
    import numpy
    from modfiles import sha256_file
    dll = edf6native.path()
    return {'python': sys.version, 'numpy': numpy.__version__,
            'native': sha256_file(dll) if os.path.isfile(dll) else None}


def _encode(key_text: bytes, payload: bytes) -> bytes:
    return MAGIC + hashlib.sha256(key_text).digest() + hashlib.sha256(payload).digest() + payload


def _decode(data: bytes, key_text: bytes) -> bytes | None:
    """The pickled value in `data`, None when `data` is not a whole entry of `key_text`."""
    head = len(MAGIC) + 64
    if len(data) < head or not data.startswith(MAGIC):
        return None
    if data[len(MAGIC):len(MAGIC) + 32] != hashlib.sha256(key_text).digest():
        return None
    payload = data[head:]
    if data[len(MAGIC) + 32:head] != hashlib.sha256(payload).digest():
        return None
    return payload


def entry_path(namespace: str, key: dict[str, Any]) -> tuple[Path, bytes]:
    root = folder()
    if root is None:
        raise RuntimeError(f'${ENV} is not set')
    key_text = json.dumps({'version': VERSION, 'namespace': namespace, 'key': key, 'environment': environment()},
                          sort_keys=True, ensure_ascii=True).encode('ascii')
    return root / namespace / (hashlib.sha256(key_text).hexdigest() + '.pickle'), key_text


def fetch(namespace: str, key: Callable[[], dict[str, Any]], build: Callable[[], T]) -> T:
    """`build()`'s value for `key()`: from the store when it holds a whole entry of it, else built and stored. Without
    $EDF6_DERIVED_CACHE, build() every time (and key() is never made: the frozen installer has no source to hash)."""
    if folder() is None:
        return build()
    path, key_text = entry_path(namespace, key())
    try:
        data = path.read_bytes()
    except FileNotFoundError:
        data = None
    if data is not None:
        payload = _decode(data, key_text)
        if payload is not None:
            with contextlib.suppress(OSError):
                os.utime(path)   # used just now: the trim below drops the least recently used first
            return pickle.loads(payload)
        path.unlink(missing_ok=True)   # torn or foreign: built again below
    value = build()
    _store(path, _encode(key_text, pickle.dumps(value, protocol=pickle.HIGHEST_PROTOCOL)))
    trim(path.parent.parent, CAP_BYTES)
    return value


_INPUTS_MEMO: dict = {}   # buildcache.inputs' file hashes (by path, size and time), for every group of this process
_RECIPES: dict[str, str] = {}   # each group's generator closure: the code this process runs, read once


def group_key(root: str, group: str, **extra: Any) -> dict[str, Any]:
    """The key of a build-cache group's (pylib/buildcache.py GROUPS) generated files: the generator's import closure,
    what it reads (the archive, the model and cockpit folders: buildcache.inputs, the installer's incremental-update key
    of the same build) and `extra` (a switch the build also depends on). Never made in the frozen installer."""
    import buildcache
    if group not in _RECIPES:
        _RECIPES[group] = buildcache.source_recipe(str(Path(__file__).resolve().parent.parent), group)
    return {'group': group, 'recipe': _RECIPES[group], 'inputs': buildcache.inputs(root, group, _INPUTS_MEMO), **extra}


def fetch_group(namespace: str, root: str, group: str, build: Callable[[], T], **extra: Any) -> T:
    """fetch() of `build()` under group_key(root, group, **extra): a group's generated files, built once per distinct
    key by every test process of the machine."""
    return fetch(namespace, lambda: group_key(root, group, **extra), build)


def trim(root: Path, cap: int) -> None:
    """Entries of `root` removed, least recently used first, until the rest is at most `cap` bytes. Another process may
    be reading or removing the same entry: a file that is gone or held is skipped."""
    files = []
    for f in root.glob('*/*.pickle'):
        with contextlib.suppress(OSError):
            st = f.stat()
            files.append((st.st_mtime, st.st_size, f))
    total = sum(size for _, size, _ in files)
    for _, size, f in sorted(files):
        if total <= cap:
            break
        try:
            f.unlink()
        except OSError:
            continue
        total -= size


def _store(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix=path.name + '.', suffix='.tmp', dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as f:
            f.write(data)
        try:
            os.rename(tmp, path)   # never over an existing entry: another process stored the same key's value first
        except FileExistsError:
            os.unlink(tmp)
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise
