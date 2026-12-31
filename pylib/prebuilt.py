"""The test site's store of generated asset groups: a first install downloads them instead of generating them.

Every asset group the installer generates (pylib/buildcache.py GROUPS: the vehicles' models, cockpits, collision, the
big map, ...) is a pure function of the game's archives (one Steam build: gamedir.EDF_STAMP), the model pack's folders
the release ships, its generator's code and the ini's settings it is built by. A first install generated all of them on
the player's machine: tens of minutes (2026-12-07, a cold install of 0.9.0, docs/notes/installer-prebuilt.md).

So each group's files are also kept on the test site under `key`: the sha256 of everything they depend on, in a form
the same on every machine (buildcache.inputs' archive identity is its path and timestamps: this one is the game build's
stamp and the archives' sizes; the model folders are hashed by content either way) plus the interpreter and numpy
(environment()). A key is only ever filled by an installer of the
same code and environment with that group's own build (tools/installer.py seed, run on a machine with the game: the
released exe itself), so a hit is a valid result of the same code over the same inputs (not always the very bytes
the player's machine would generate: numpy / BLAS may differ in the last bits between CPUs). Anything different (a
setting, a model, another build) is another key: not there, generated as before. The store is write-once (the site
refuses other bytes under a key).

On the site a key is an index (prebuilt/<key>.json: {"version": 1, "group": ..., "files": [[rel, sha256, size], ...]})
and each file a blob of its own under its sha256 (prebuilt/blob/<sha256>, zlib): a file that did not change between
two builds is stored and uploaded once. Every file is checked against its sha256 on the way in (a torn download is a
miss, never a half-written group).
"""
from __future__ import annotations

import contextlib
import hashlib
import http.client
import json
import os
import re
import ssl
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import zlib
from typing import Any

VERSION = 1
SITE = os.environ.get('EDF6_TESTHUB_URL', 'https://edf6.fushi.moe').rstrip('/')
ENV_OFF = 'EDF6_PREBUILT'          # '0': never download (the tests; a developer measuring generation)
ENV_SEED = 'EDF6_PREBUILT_SEED'    # '1': an install run by `installer.py seed` (a scratch copy of the game, its own
                                   # mapcache folder): downloads, and uploads each map result it builds (map section)
TIMEOUT = 20.0
BODY_MAX = 96 * 1024 * 1024   # what a download of one blob reads at most (the site's PREBUILT_MAX, 95 MB)
INDEX_MAX = 8 * 1024 * 1024   # an index's / a file list's body
FILE_MAX = 1 << 30            # a file's size an index may give (its blob is inflated to that and no further)
# A file's zlib stream over PART bytes is stored as parts of PART bytes, each a blob of its own under its own sha256
# (the index entry's fourth item lists them in order): a developer's link to the site stalls and drops now and then
# (an 8 MB body up in 2 s one time, 2 MB in 29 s the next; a 38 MB body never got through, 2026-12-07), and a drop
# costs the one request it hits: a small part sent again, not the whole file. PARTS_MAX: the parts an entry may list.
PART = 4 * 1024 * 1024
PARTS_MAX = FILE_MAX // PART + 2
# What a group's files may be: under a folder of Mods the game reads assets from, never a plugin, script or setting
# (they are written into Mods by the group's install: a file there named by the site must not be one EDFModLoader runs).
DENIED_FOLDERS = ('PLUGINS', 'PATCHES')
DENIED_SUFFIXES = ('.DLL', '.EXE', '.ASI', '.BAT', '.CMD', '.PS1', '.VBS', '.JS', '.PY', '.INI', '.LNK')
# the stat-based identities buildcache.inputs keys a machine's own cache by: replaced here by what is the same everywhere
_MACHINE_KEYS = ('archive', 'city_archive', 'map_archives')


def enabled() -> bool:
    """Whether an install downloads: not when turned off, nor under the tests' own install cache (mapcache.ENV: the
    tests generate what they check, and never reach the site) unless it is a seed's (`seeding`)."""
    import mapcache
    return os.environ.get(ENV_OFF, '1') != '0' and (not os.environ.get(mapcache.ENV) or seeding())


ENV_SEED_FAILED = 'EDF6_PREBUILT_SEED_FAILED'   # a file a seed's install lists the maps it failed to upload in


def seed_failed(namespace: str, name: str) -> None:
    """A seed's map result not uploaded (the site dropped it every time): listed for installer.seed_maps, which
    fails the seed once the install is done; the install goes on (one map's upload is not worth the rest's: a later
    seed builds and uploads only what the site still lacks)."""
    path = os.environ.get(ENV_SEED_FAILED)
    if path:
        with open(path, 'a', encoding='utf-8') as f:
            f.write(f'{namespace} {name.upper()}\n')


def seeding() -> bool:
    """Whether this install is `installer.py seed`'s scratch install: the map results it builds are uploaded."""
    return os.environ.get(ENV_SEED) == '1'


def environment(native: str) -> dict[str, Any]:
    """What else the files depend on: the interpreter, numpy (the fittings' numerics) and the native helpers'
    sources (`native`: buildcache.native_digest, shipped in the frozen installer's recipes). Their sources, not the
    DLL's bytes (coderecipe.environment's): each build links it anew, so keyed by the DLL a release build of the same
    code would miss every group a nightly build of it put there."""
    import sys
    try:
        import numpy
        numpy_version = numpy.__version__
    except ModuleNotFoundError:
        numpy_version = None
    return {'python': list(sys.version_info[:3]), 'numpy': numpy_version, 'native': native}


def game_identity(game: str) -> dict[str, Any]:
    """The game build: EDF.dll's stamp (the only one the plugins run on) and the archives' sizes."""
    import gamedir
    out: dict[str, Any] = {'edf_stamp': gamedir.edf_stamp(game)}
    for name in ('Root.cpk', 'Chunk01.cpk', 'Chunk02.cpk'):
        path = os.path.join(game, name)
        out[name] = os.path.getsize(path) if os.path.isfile(path) else None
    return out


def _portable(name: str, value: Any) -> Any:
    """An input as the same on every machine. A model's references outside its folder (buildcache
    model_external_inputs) are keyed by absolute path, the working folder's for a relative one: here only the ones
    that are there count, by file name and bytes (one there on a machine and not on another: two keys, a miss)."""
    if name.startswith('external') and isinstance(value, dict):
        return sorted([os.path.basename(path), digest] for path, digest in value.items() if digest is not None)
    return value


def key(game: str, group: str, recipe: str, inputs: dict[str, Any], settings: dict | None,
        environment: dict[str, Any], identity: dict[str, Any] | None = None) -> str:
    """The group's key: sha256 of its recipe, its inputs without the machine's own identities, its settings, the
    build environment and the game build."""
    portable = {k: _portable(k, v) for k, v in inputs.items() if k not in _MACHINE_KEYS}
    text = json.dumps({'version': VERSION, 'group': group, 'recipe': recipe, 'inputs': portable, 'settings': settings,
                       'environment': environment, 'game': identity if identity is not None else game_identity(game)},
                      sort_keys=True, ensure_ascii=False)
    return hashlib.sha256(text.encode('utf-8')).hexdigest()


# ---------------------------------------------------------------- the files a group's build returns

def to_files(group: str, built: Any) -> dict[str, bytes]:
    """A group's build result as {rel: bytes} (the big map's (mac, pieces) as the files its cache record names)."""
    if group == 'bigmap':
        import make_bigmap
        mac, pieces = built
        return {f'MAP/{make_bigmap.MAP_FILE}': mac, **{f'MAP/{name}': data for name, data in pieces.items()}}
    if not isinstance(built, dict) or not all(isinstance(k, str) and isinstance(v, bytes) for k, v in built.items()):
        raise TypeError(f'{group}: a build result of {{rel: bytes}} expected')
    return built


def from_files(group: str, files: dict[str, bytes]) -> Any:
    """to_files undone: what the group's build returned."""
    if group == 'bigmap':
        import make_bigmap
        mac = files[f'MAP/{make_bigmap.MAP_FILE}']
        return mac, {rel[4:]: data for rel, data in files.items() if rel != f'MAP/{make_bigmap.MAP_FILE}'}
    return files


def index(group: str, files: dict[str, bytes]) -> dict[str, Any]:
    return {'version': VERSION, 'group': group,
            'files': [[rel, hashlib.sha256(data).hexdigest(), len(data)] for rel, data in files.items()]}


class Bad(Exception):
    pass


Entry = tuple  # (rel, sha256, size, parts: the sha256 of each part of its zlib stream, () when it is one blob)


def _sha(value: Any) -> bool:
    return isinstance(value, str) and re.fullmatch('[0-9a-f]{64}', value) is not None


def check_index(group: str, value: Any, empty: bool = False) -> list[Entry]:
    """An index's file list; Bad unless it is `group`'s and every entry is a safe relative path, a sha256, a size
    and, when its stream is in parts (PART), their sha256s (`empty`: none is a list too: a map result that changes no
    file)."""
    if not isinstance(value, dict) or value.get('version') != VERSION or value.get('group') != group:
        raise Bad(f'not the index of {group}')
    out = []
    for item in value.get('files') or ():
        if not (isinstance(item, list) and len(item) in (3, 4) and isinstance(item[0], str)
                and isinstance(item[2], int) and not isinstance(item[2], bool) and 0 <= item[2] <= FILE_MAX
                and _sha(item[1])
                and (len(item) == 3 or (isinstance(item[3], list) and 2 <= len(item[3]) <= PARTS_MAX
                                        and all(_sha(part) for part in item[3])))):
            raise Bad(f'bad entry {item!r}'[:200])
        rel = item[0]
        parts = rel.replace('\\', '/').split('/')
        if (rel.startswith(('/', '\\')) or ':' in rel or '..' in parts or len(parts) < 2
                or parts[0].upper() in DENIED_FOLDERS or rel.upper().endswith(DENIED_SUFFIXES)):
            raise Bad(f'bad path {rel!r}')
        out.append((rel, item[1], item[2], tuple(item[3]) if len(item) == 4 else ()))
    if not out and not empty:
        raise Bad('empty')
    return out


# ---------------------------------------------------------------- the site: prebuilt/<key>.json, prebuilt/blob/<sha256>

def index_url(k: str) -> str:
    return f'{SITE}/prebuilt/{k}.json'


def blob_url(digest: str) -> str:
    return f'{SITE}/prebuilt/blob/{digest}'


class Offline(Exception):
    pass


# Why a group was not downloaded (fetch's `missed`): what an install's log says of it
ABSENT = 'absent'     # the site has no such key: this installer build was not seeded (tools/seed_prebuilt.py), or this
                      # machine's inputs or settings are not the seed's
OFFLINE = 'offline'   # the site did not answer (the reason: _DOWN's first), or an earlier request had found so
DAMAGED = 'damaged'   # what came is not what its index or its sha256 says


_DOWN: list[str] = []   # the first network failure of this process: no further request is made (a site out of reach
                        # costs one timeout, not one per group and file)
_SHARED: list[Any] = []   # a multiprocessing Event the map workers share (share_down): one failure stops them all


_UPLOADING: list[Any] = []   # a multiprocessing Lock the map workers share (share_down): one upload at a time


def share_down(event: Any, uploading: Any = None) -> None:
    """`event` (a multiprocessing Event of the pool that runs the map jobs: tools/make_map_underlay.py _Pool) set
    once any process of the pool, or the installer before it, found the site out of reach; then no process asks.
    `uploading`: the pool's Lock a seed's upload_map holds (a dozen processes uploading at once had the site drop most
    of their requests, 2026-12-07; one at a time, the builds still in parallel). None: the pool is done (what it
    found stays in this process's _DOWN)."""
    _down()
    _SHARED[:] = [] if event is None else [event]
    _UPLOADING[:] = [] if uploading is None else [uploading]
    if _DOWN and event is not None:
        event.set()


def _down() -> str | None:
    if _DOWN:
        return _DOWN[0]
    if _SHARED and _SHARED[0].is_set():
        _DOWN.append('the site did not answer another process')
        return _DOWN[0]
    return None


# A connection the site's edge dropped mid-request (a TLS EOF, a reset, no status line): seen about once in a few
# hundred requests here (2026-12-07); one such drop made the whole install generate everything (_DOWN). The request
# is made again, a couple of times; a site out of reach (no route, refused, a timeout) is not retried.
DROPPED = (ssl.SSLEOFError, ssl.SSLZeroReturnError, ConnectionResetError, ConnectionAbortedError,
           http.client.RemoteDisconnected, http.client.IncompleteRead)
_STALE_CONN = (*DROPPED, http.client.BadStatusLine, http.client.CannotSendRequest, http.client.ResponseNotReady)
DROP_TRIES = 3
_REAL_URLOPEN = urllib.request.urlopen
_TLS = threading.local()
_ANSWERED: list[bool] = []   # the site has answered this process: a timeout after that is a stall of the link (retried
                             # as a drop), not a site out of reach
_SSL_CTX: ssl.SSLContext | None = None
_SAID = threading.Lock()   # held for good by the first request that failed for good: the log says so once


def _get_conn(scheme: str, host: str, port: int | None) -> http.client.HTTPConnection:
    global _SSL_CTX
    conns: dict[tuple[str, str, int | None], http.client.HTTPConnection] = getattr(_TLS, 'conns', None)
    if conns is None:
        conns = _TLS.conns = {}
    key = (scheme, host, port)
    conn = conns.get(key)
    if conn is None:
        if scheme == 'https':
            if _SSL_CTX is None:
                _SSL_CTX = ssl.create_default_context()
            conn = http.client.HTTPSConnection(host, port, timeout=TIMEOUT, context=_SSL_CTX)
        else:
            conn = http.client.HTTPConnection(host, port, timeout=TIMEOUT)
        conns[key] = conn
    return conn


def _drop_conn(scheme: str, host: str, port: int | None) -> None:
    conns = getattr(_TLS, 'conns', None)
    if conns is None:
        return
    conn = conns.pop((scheme, host, port), None)
    if conn is not None:
        with contextlib.suppress(Exception):
            conn.close()


def _give_up() -> Offline:
    """The Offline to raise once a request failed for good (its reason in _DOWN): told to the pool, and to the log."""
    for event in _SHARED:
        event.set()
    if _SAID.acquire(blocking=False):
        print(f'  [prebuilt] {SITE} did not answer ({_DOWN[0]}): nothing more is downloaded, the rest is generated here',
              flush=True)
    return Offline(_DOWN[0])


def _get_keepalive(url: str, limit: int, method: str) -> bytes | None:
    parts = urllib.parse.urlsplit(url)
    scheme = parts.scheme.lower()
    host = parts.hostname or ''
    port = parts.port
    target = parts.path or '/'
    if parts.query:
        target += '?' + parts.query
    headers = {'User-Agent': 'edf6-installer', 'Connection': 'keep-alive'}
    for attempt in range(DROP_TRIES):
        try:
            conn = _get_conn(scheme, host, port)
            conn.request(method, target, headers=headers)
            resp = conn.getresponse()
            status = resp.status
            _ANSWERED[:] = [True]
            if status in (301, 302, 303, 307, 308):
                resp.read()
                _drop_conn(scheme, host, port)
                req = urllib.request.Request(url, method=method, headers={'User-Agent': 'edf6-installer'})
                with _REAL_URLOPEN(req, timeout=TIMEOUT) as r:
                    body = r.read(limit + 1) if method == 'GET' else b''
                if len(body) > limit:
                    raise Bad(f'{url.rsplit("/", 1)[-1][:16]}: over {limit} bytes')
                return body
            if status == 404:
                resp.read()
                if resp.will_close:
                    _drop_conn(scheme, host, port)
                return None
            if status != 200:
                resp.read()
                _drop_conn(scheme, host, port)
                _DOWN.append(f'HTTP {status}')
                break
            body = resp.read(limit + 1) if method == 'GET' else (resp.read() and b'')
            if len(body) > limit:
                _drop_conn(scheme, host, port)
                raise Bad(f'{url.rsplit("/", 1)[-1][:16]}: over {limit} bytes')
            if resp.will_close:
                _drop_conn(scheme, host, port)
            return body
        except Bad:
            raise
        except _STALE_CONN as e:
            _drop_conn(scheme, host, port)
            if attempt < DROP_TRIES - 1:
                continue
            _DOWN.append(str(e) or type(e).__name__)
        except (http.client.HTTPException, OSError) as e:
            _drop_conn(scheme, host, port)
            if isinstance(e, TimeoutError) and _ANSWERED and attempt < DROP_TRIES - 1:
                continue
            _DOWN.append(str(e) or type(e).__name__)
        break
    raise _give_up()


def _get(url: str, limit: int = INDEX_MAX, method: str = 'GET') -> bytes | None:
    """The body (Bad when it is over `limit` bytes; HEAD: b''), None on 404; Offline once the site failed to answer
    (this request or an earlier one, of this process or of the pool sharing share_down's flag)."""
    if _down():
        raise Offline(_DOWN[0])
    if urllib.request.urlopen is _REAL_URLOPEN and url.lower().startswith(('http://', 'https://')):
        return _get_keepalive(url, limit, method)
    req = urllib.request.Request(url, method=method, headers={'User-Agent': 'edf6-installer'})
    for attempt in range(DROP_TRIES):
        try:
            with urllib.request.urlopen(req, timeout=TIMEOUT) as r:
                body = r.read(limit + 1) if method == 'GET' else b''
            if len(body) > limit:
                raise Bad(f'{url.rsplit("/", 1)[-1][:16]}: over {limit} bytes')
            return body
        except urllib.error.HTTPError as e:
            if e.code == 404:
                return None
            _DOWN.append(f'HTTP {e.code}')
        except (urllib.error.URLError, http.client.HTTPException, OSError) as e:
            reason = getattr(e, 'reason', e)
            if isinstance(reason, DROPPED) and attempt < DROP_TRIES - 1:
                continue
            _DOWN.append(str(reason) or type(e).__name__)
        break
    raise _give_up()


def _part(digest: str) -> bytes:
    body = _get(blob_url(digest), BODY_MAX)   # the uploader picks the part size (PART now, more when it was seeded)
    if body is None or hashlib.sha256(body).hexdigest() != digest:
        raise Bad(f'part {digest[:12]} missing or not its bytes')
    return body


def _inflate_blob(digest: str, size: int, body: bytes | None) -> bytes:
    if body is None:
        raise Bad(f'blob {digest[:12]} missing')
    try:
        inflate = zlib.decompressobj()
        data = inflate.decompress(body, size + 1)
    except zlib.error as e:
        raise Bad(f'blob {digest[:12]}: {e}') from None
    if len(data) != size or not inflate.eof or hashlib.sha256(data).hexdigest() != digest:
        raise Bad(f'blob {digest[:12]}: bytes do not match')
    return data


def blob(digest: str, size: int, parts: tuple = ()) -> bytes:
    """One file: zlib on the site (one blob, or `parts` of it in order, each checked against its own sha256),
    checked against its sha256 and size here (inflated to `size` + 1 bytes at most: a blob that inflates further is
    refused, not held in memory)."""
    if not 0 <= size <= FILE_MAX:
        raise Bad(f'blob {digest[:12]}: size {size}')
    if parts:
        pieces: list[bytes] = []
        total = 0
        for p in parts:
            pieces.append(_part(p))
            total += len(pieces[-1])
            if total > FILE_MAX:
                raise Bad(f'blob {digest[:12]}: parts over {FILE_MAX} bytes')
        body = b''.join(pieces)
    else:
        body = _get(blob_url(digest), BODY_MAX)
    return _inflate_blob(digest, size, body)


_REAL_BLOB = blob


def fetch(group: str, k: str, pool: Any = None, *,
          expected: tuple[str, str, int] | None = None,
          missed: dict[str, tuple[str, str]] | None = None) -> dict[str, bytes] | None:
    """The group's files under `k`, None when the site has none or they cannot all be read (the group is generated).
    `pool`: an executor its files (and multi-part chunks) are downloaded on, several at once.
    `missed`: gets {group: (ABSENT / OFFLINE / DAMAGED, the reason)} when it returns None, for the caller to log;
    without it that is printed here."""
    def miss(kind: str, why: str) -> None:
        if missed is not None:
            missed[group] = kind, why
        elif kind != OFFLINE:   # that one is said once, by the request that found it (_give_up)
            print(f'  [prebuilt] {group}: {why}', flush=True)

    try:
        raw = _get(index_url(k))
        if raw is None:
            miss(ABSENT, f'not on the site (key {k[:12]})')
            return None
        entries = check_index(group, json.loads(raw.decode('utf-8')))
        if expected is not None and (len(entries) != 1 or entries[0][:3] != expected):
            raise Bad('result disagrees with the bundled file registry')
        if pool is not None and blob is _REAL_BLOB and any(e[3] for e in entries):
            # Flatten all multi-part chunks and single blobs into one pool.map to saturate threads without deadlock.
            tasks: list[tuple[bool, str]] = []
            spans: list[tuple[int, int]] = []
            for _rel, digest, size, parts in entries:
                if not 0 <= size <= FILE_MAX:
                    raise Bad(f'blob {digest[:12]}: size {size}')
                start = len(tasks)
                if parts:
                    tasks.extend((True, p) for p in parts)
                else:
                    tasks.append((False, digest))
                spans.append((start, len(tasks)))
            downloaded = list(pool.map(lambda t: _part(t[1]) if t[0] else _get(blob_url(t[1]), BODY_MAX), tasks))
            out: dict[str, bytes] = {}
            for (rel, digest, size, parts), (start, stop) in zip(entries, spans):
                if parts:
                    pieces = downloaded[start:stop]
                    if sum(len(x) for x in pieces) > FILE_MAX:
                        raise Bad(f'blob {digest[:12]}: parts over {FILE_MAX} bytes')
                    body = b''.join(pieces)
                else:
                    body = downloaded[start]
                out[rel] = _inflate_blob(digest, size, body)
            return out
        bodies = (pool.map if pool is not None else map)(lambda e: blob(*e[1:]), entries)
        return {e[0]: data for e, data in zip(entries, bodies)}
    except (Bad, ValueError, zlib.error, MemoryError) as e:   # a broken or hostile record: a miss, never a crash
        miss(DAMAGED, f'{type(e).__name__}: {e}')
        return None
    except Offline as e:
        miss(OFFLINE, str(e))
        return None


def present(k: str) -> bool:
    """Whether the site holds key `k`; Offline as _get (one failure of the site is the last request)."""
    return _get(index_url(k), method='HEAD') is not None


PAUSE = 1.0     # seconds a step of the pause (the tests: 0)
PUT_TRIES = 8   # with a pause growing to 30 s between them: the link stalls for tens of seconds at times


def _send(hub: Any, method: str, path: str, body: bytes | None = None, headers: dict | None = None,
          timeout: float = 120) -> bytes:
    """One request of an upload, its answer's body. A developer's upload is slow (tens of MB at a few hundred KB/s,
    2026-12-07) and its connection drops now and then (RemoteDisconnected, TLS EOF), on the small requests too: the
    request is made again, a few times, before the group counts as failed. Every one of them is idempotent (a HEAD;
    a PUT the site keeps the first complete one of: write-once)."""
    import testhub
    for attempt in range(PUT_TRIES):
        try:
            with hub.request(method, path, body, headers, timeout=timeout) as r:
                return r.read()
        except (testhub.HubUnreachable, testhub.HubUnavailable) as e:
            if attempt == PUT_TRIES - 1:
                raise
            print(f'  [prebuilt] {method} {path.rsplit("/", 1)[-1][:16]}: {e}; asking again', flush=True)
            time.sleep(min(30, 2 ** attempt) * PAUSE)
    raise AssertionError('unreachable')


def upload(group: str, k: str, files: dict[str, bytes], extra: dict[str, Any] | None = None,
           empty: bool = False) -> bool | None:
    """Put the group's files under `k` (a developer account: testhub.hub_for_dev): each file the site lacks, then
    the index (last: a key is there only once all its files are; `extra`: more of the index's fields). True when the
    site holds them, None when they are not stored by design (no files, a file over FILE_MAX compressed: the players generate
    them, a path the players refuse), False when the upload failed. `empty`: an index without files is uploaded too (a map result that changes
    no file)."""
    import testhub
    hub = testhub.hub_for_dev()
    value = {**index(group, files), **(extra or {})}
    if not files and not empty:
        print(f'  [prebuilt] {group}: no files, nothing uploaded', flush=True)
        return None
    try:   # what the players would refuse (a path they do not write) is left to them to generate
        check_index(group, value, empty)
    except Bad as e:
        print(f'  [prebuilt] {group}: {e}: the group is not stored', flush=True)
        return None
    sent = 0

    def put(digest: str, body: bytes) -> int:
        """`body` up under `digest` unless the site has it: the bytes sent."""
        try:
            _send(hub, 'HEAD', f'/prebuilt/blob/{digest}')
            return 0
        except testhub.HubError as e:
            if '404' not in str(e):
                raise
        _send(hub, 'PUT', f'/api/prebuilt/blob/{digest}', body, {'Content-Type': 'application/octet-stream'},
              timeout=900)
        return len(body)

    try:
        for entry, data in zip(value['files'], files.values()):
            body = zlib.compress(data, 6)
            if len(body) > FILE_MAX:   # left to be generated by the players: not an error of the seed
                print(f'  [prebuilt] {group}: {entry[0]} is {len(body) / 1e6:.0f} MB compressed: '
                      'the group is not stored', flush=True)
                return None
            if len(body) <= PART:
                sent += put(entry[1], body)
                continue
            pieces = [body[i:i + PART] for i in range(0, len(body), PART)]
            entry.append([hashlib.sha256(piece).hexdigest() for piece in pieces])
            for digest, piece in zip(entry[3], pieces):
                sent += put(digest, piece)
        _send(hub, 'PUT', f'/api/prebuilt/{k}.json', json.dumps(value, ensure_ascii=False).encode('utf-8'),
              {'Content-Type': 'application/json'})
    except testhub.HubError as e:
        print(f'  [prebuilt] {group}: upload failed: {e}', flush=True)
        return False
    print(f'  [prebuilt] {group}: uploaded {sent / 1e6:.1f} MB as {k[:12]}', flush=True)
    return True


# ---------------------------------------------------------------- the maps' results: DESTRUCT
#
# The installer's last generators run per map (tools/make_map_underlay.py: the underlay, make_destruct_data.py: the
# DESTRUCT; 74 maps, 11 minutes of a cold install, 2026-12-07) over Mods/MAP as every other step left it: their
# inputs are not known before the install has written its maps. Each map's result is a pure function of the files its
# build reads and of its context (pylib/mapcache.py: the generator's recipe, the environment, the switches it takes),
# all named by content: the same on every machine but for the native helpers' DLL (replaced here by their sources'
# digest, as the groups' environment) and Python's build string (its version here).
#
# Which files a build reads is decided by its code from the bytes it reads (the map's MAC names its models), so a
# lookup needs them before it has a key. Two records then, both write-once:
#   prebuilt/<names key>.json  {"version", "group": "map-reads/<namespace>/<MAP>", "reads": [file name, ...]}
#       names key: the namespace, the map, the context and the sha256 of the map's MAC (every build reads it first);
#       the names of the files a build with that MAC read (Recorder.used_reads).
#   prebuilt/<result key>.json {"version", "group": "map/<namespace>/<MAP>", "files": [[rel, sha256, size], ...],
#                               "value": {...}}
#       result key: the namespace, the map, the context and every one of those files' sha256: the result's files
#       (blobs, as a group's) and what else the installer takes of it, in JSON (never a pickle: the local memo's
#       values are pickled; nothing read from the network is ever unpickled).
# A hit is sound whatever the names record says: the result key holds the hash of every file the seed's build read,
# and the same code given the same bytes reads the same files: the result is a valid one of the same code over the
# same inputs (numpy / BLAS may differ in the last bits between CPUs, as for the groups). A names record that does not
# fit this machine (another build read other files with the same MAC: the first seed's record stays) is only a miss.

# Only the DESTRUCT is stored (74 maps: 22 MB compressed, 57 % of the stage's work). The underlay is built here: its
# result is each map's whole MAD / MAC / RAB rewritten, 9.4 GB compressed over the 74 maps, an hour to download where
# building it takes minutes (2026-12-08).
MAP_NAMESPACES = ('destruct',)
_NAME = re.compile(r'[A-Z0-9_\-][A-Z0-9_\-.#@$~()+=!&]{0,127}')   # a Mods/MAP or archive MAP file name, upper case


def map_context(ctx: dict[str, Any]) -> dict[str, Any]:
    """mapcache.context's `ctx` as the same on every machine running this code: the native helpers by their sources
    (buildcache.native_recipe), Python by its version."""
    import sys
    import buildcache
    env = dict(ctx.get('environment') or {})
    env['python'] = list(sys.version_info[:3])
    env['native'] = buildcache.native_recipe()
    return {**ctx, 'environment': env}


def _map_key(kind: str, namespace: str, name: str, ctx: dict[str, Any], what: Any) -> str:
    text = json.dumps({'version': VERSION, 'kind': kind, 'namespace': namespace, 'map': name.upper(), 'context': ctx,
                       'what': what}, sort_keys=True, ensure_ascii=True)
    return hashlib.sha256(text.encode('utf-8')).hexdigest()


def names_key(namespace: str, name: str, ctx: dict[str, Any], mac: str | None) -> str:
    return _map_key('map-reads', namespace, name, ctx, mac)


def result_key(namespace: str, name: str, ctx: dict[str, Any], reads: dict[str, str | None]) -> str:
    return _map_key('map', namespace, name, ctx, dict(sorted(reads.items())))


def _check_names(namespace: str, name: str, value: Any) -> list[str]:
    if (not isinstance(value, dict) or value.get('version') != VERSION
            or value.get('group') != f'map-reads/{namespace}/{name.upper()}'):
        raise Bad(f'not the file list of {namespace} {name}')
    names = value.get('reads')
    if not isinstance(names, list) or not names or not all(
            isinstance(n, str) and _NAME.fullmatch(n) and '..' not in n for n in names):
        raise Bad(f'{namespace} {name}: bad file list')
    return names


def _check_result(namespace: str, name: str, value: Any) -> list[Entry]:
    entries = check_index(f'map/{namespace}/{name.upper()}', value, empty=True)
    exts = {'destruct': ('DESTRUCT',)}[namespace]
    allowed = {f'MAP/{name.upper()}.{ext}' for ext in exts}
    if any(e[0] not in allowed for e in entries) or not isinstance(value.get('value'), dict):
        raise Bad(f'{namespace} {name}: not its files')
    return entries


def fetch_map(namespace: str, name: str, ctx: dict[str, Any], read: Any) -> tuple[dict[str, bytes], dict] | None:
    """The site's result of map `name`'s build in `namespace` under mapcache context `ctx` over the files `read` (a
    mapcache.Recorder: only hashes are asked) gives now: (its files {rel: bytes}, its JSON value); None when the site
    has none for these bytes or cannot be read (the map is built here). Its files one after another: the maps' pool
    runs several maps at once (as many as it has processes), each asking for its own."""
    if not enabled():
        return None
    try:
        pctx = map_context(ctx)
        raw = _get(index_url(names_key(namespace, name, pctx, read.sha(f'{name}.MAC'))))
        if raw is None:
            return None
        names = _check_names(namespace, name, json.loads(raw.decode('utf-8')))
        raw = _get(index_url(result_key(namespace, name, pctx, {n: read.sha(n) for n in names})))
        if raw is None:
            return None
        value = json.loads(raw.decode('utf-8'))
        entries = _check_result(namespace, name, value)
        return {e[0]: blob(*e[1:]) for e in entries}, value['value']
    except (Bad, ValueError, zlib.error, MemoryError) as e:   # a broken or hostile record: a miss, never a crash
        print(f'  [prebuilt] {namespace} {name}: {type(e).__name__}: {e}', flush=True)
        return None
    except Offline:
        return None


def upload_map(namespace: str, name: str, ctx: dict[str, Any], reads: dict[str, str | None],
               files: dict[str, bytes], value: dict[str, Any]) -> bool:
    with _UPLOADING[0] if _UPLOADING else contextlib.nullcontext():
        return _upload_map(namespace, name, ctx, reads, files, value)


def _upload_map(namespace: str, name: str, ctx: dict[str, Any], reads: dict[str, str | None],
                files: dict[str, bytes], value: dict[str, Any]) -> bool:
    """`fetch_map`'s records of a build here (`reads`: Recorder.used_reads, the files it read; `files`: the result's,
    {MAP/<MAP>.<ext>: bytes}; `value`: the rest of it, JSON): the result, then the names (last: a lookup that finds
    them finds the result). True when the site holds both (the names record may be another seed's: module note) or
    the result is not stored by design (then neither is written); False when the upload failed."""
    import testhub
    pctx = map_context(ctx)
    entry = {'version': VERSION, 'group': f'map-reads/{namespace}/{name.upper()}', 'reads': sorted(reads)}
    try:   # what fetch_map would refuse is not stored (the players build it)
        _check_names(namespace, name, entry)
        _check_result(namespace, name, {**index(f'map/{namespace}/{name.upper()}', files), 'value': value})
    except Bad as e:
        print(f'  [prebuilt] {namespace} {name}: not stored: {e}', flush=True)
        return True
    k = result_key(namespace, name, pctx, reads)
    try:
        there = present(k)
    except Offline as e:
        print(f'  [prebuilt] {namespace} {name}: the site did not answer: {e}', flush=True)
        return False
    if not there:
        stored = upload(f'map/{namespace}/{name.upper()}', k, files, {'value': value}, empty=True)
        if stored is not True:   # no names record without its result: a lookup that finds one finds the other
            return stored is None
    try:
        _send(testhub.hub_for_dev(),
              'PUT', f'/api/prebuilt/{names_key(namespace, name, pctx, reads.get(f"{name.upper()}.MAC"))}.json',
              json.dumps(entry, ensure_ascii=False).encode('utf-8'), {'Content-Type': 'application/json'})
    except testhub.HubError as e:
        print(f'  [prebuilt] {namespace} {name}: upload failed: {e}', flush=True)
        return False
    return True
