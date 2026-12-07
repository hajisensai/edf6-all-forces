"""The test site's store of generated asset groups: a first install downloads them instead of generating them.

Every asset group the installer generates (pylib/buildcache.py GROUPS: the vehicles' models, cockpits, collision, the
big map, ...) is a pure function of the game's archives (one Steam build: gamedir.EDF_STAMP), the model pack's folders
the release ships, its generator's code and the ini's settings it is built by. A first install generated all of them on
the player's machine: tens of minutes (2026-12-07, a cold install of 0.9.0, docs/installer-prebuilt.md).

So each group's files are also kept on the test site under `key`: the sha256 of everything they depend on, in a form
the same on every machine (buildcache.inputs' archive identity is its path and timestamps: this one is the game build's
stamp and the archives' sizes; the model folders are hashed by content either way) plus the interpreter and numpy
(environment()). A key is only ever filled by an installer of the
same code and environment with that group's own build (tools/installer.py seed, run on a machine with the game: the
released exe itself), so a hit is exactly the bytes the player's machine would have generated. Anything different (a
setting, a model, another build) is another key: not there, generated as before. The store is write-once (the site
refuses other bytes under a key).

On the site a key is an index (prebuilt/<key>.json: {"version": 1, "group": ..., "files": [[rel, sha256, size], ...]})
and each file a blob of its own under its sha256 (prebuilt/blob/<sha256>, zlib): a file that did not change between
two builds is stored and uploaded once. Every file is checked against its sha256 on the way in (a torn download is a
miss, never a half-written group).
"""
from __future__ import annotations

import hashlib
import json
import os
import re
import urllib.error
import urllib.request
import zlib
from typing import Any

VERSION = 1
SITE = os.environ.get('EDF6_TESTHUB_URL', 'https://edf6.fushi.moe').rstrip('/')
ENV_OFF = 'EDF6_PREBUILT'          # '0': never download (the tests; a developer measuring generation)
ENV_UPLOAD = 'EDF6_PREBUILT_UPLOAD'  # '1': upload what this install generated (tools/installer.py seed sets it)
TIMEOUT = 60.0
# the stat-based identities buildcache.inputs keys a machine's own cache by: replaced here by what is the same everywhere
_MACHINE_KEYS = ('archive', 'city_archive', 'map_archives')


def enabled() -> bool:
    """Whether an install downloads: not when turned off, nor under the tests' own install cache (mapcache.ENV: the
    tests generate what they check, and never reach the site)."""
    import mapcache
    return os.environ.get(ENV_OFF, '1') != '0' and not os.environ.get(mapcache.ENV)


def uploading() -> bool:
    return os.environ.get(ENV_UPLOAD, '') == '1'


def environment() -> dict[str, Any]:
    """What else the files depend on: the interpreter and numpy (the fittings' numerics). Not the native helpers'
    binary (coderecipe.environment's sha256 of edf6cmpl.dll): each build links it anew, and each of its functions gives
    the bytes of its Python reference (pylib/edf6native.py; tests/test_native_*.py), which the recipe covers; keyed
    by the DLL, a release build of the same code would miss every group a nightly build of it put there."""
    import sys
    try:
        import numpy
        numpy_version = numpy.__version__
    except ModuleNotFoundError:
        numpy_version = None
    return {'python': list(sys.version_info[:3]), 'numpy': numpy_version}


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


def check_index(group: str, value: Any) -> list[tuple[str, str, int]]:
    """An index's file list; Bad unless it is `group`'s and every entry is a safe relative path, a sha256, a size."""
    if not isinstance(value, dict) or value.get('version') != VERSION or value.get('group') != group:
        raise Bad(f'not the index of {group}')
    out = []
    for item in value.get('files') or ():
        if not (isinstance(item, list) and len(item) == 3 and isinstance(item[0], str) and isinstance(item[2], int)
                and isinstance(item[1], str) and re.fullmatch('[0-9a-f]{64}', item[1])):
            raise Bad(f'bad entry {item!r}')
        rel = item[0]
        if rel.startswith(('/', '\\')) or ':' in rel or '..' in rel.replace('\\', '/').split('/'):
            raise Bad(f'bad path {rel!r}')
        out.append((rel, item[1], item[2]))
    if not out:
        raise Bad('empty')
    return out


# ---------------------------------------------------------------- the site: prebuilt/<key>.json, prebuilt/blob/<sha256>

def index_url(k: str) -> str:
    return f'{SITE}/prebuilt/{k}.json'


def blob_url(digest: str) -> str:
    return f'{SITE}/prebuilt/blob/{digest}'


def _get(url: str) -> bytes | None:
    """The body, None on 404; other failures raise."""
    req = urllib.request.Request(url, headers={'User-Agent': 'edf6-installer'})
    try:
        with urllib.request.urlopen(req, timeout=TIMEOUT) as r:
            return r.read()
    except urllib.error.HTTPError as e:
        if e.code == 404:
            return None
        raise


def blob(digest: str, size: int) -> bytes:
    """One file: zlib on the site, checked against its sha256 and size here."""
    body = _get(blob_url(digest))
    if body is None:
        raise Bad(f'blob {digest[:12]} missing')
    try:
        data = zlib.decompress(body)
    except zlib.error as e:
        raise Bad(f'blob {digest[:12]}: {e}') from None
    if len(data) != size or hashlib.sha256(data).hexdigest() != digest:
        raise Bad(f'blob {digest[:12]}: bytes do not match')
    return data


def fetch(group: str, k: str, pool: Any = None) -> dict[str, bytes] | None:
    """The group's files under `k`, None when the site has none or they cannot all be read (the group is generated).
    `pool`: an executor its files are downloaded on, several at once."""
    try:
        raw = _get(index_url(k))
        if raw is None:
            return None
        entries = check_index(group, json.loads(raw.decode('utf-8')))
        bodies = (pool.map if pool is not None else map)(lambda e: blob(e[1], e[2]), entries)
        return {rel: data for (rel, _, _), data in zip(entries, bodies)}
    except (Bad, ValueError, urllib.error.URLError, OSError) as e:
        print(f'  [prebuilt] {group}: {getattr(e, "reason", e)}', flush=True)
        return None


def present(k: str) -> bool:
    req = urllib.request.Request(index_url(k), method='HEAD', headers={'User-Agent': 'edf6-installer'})
    try:
        with urllib.request.urlopen(req, timeout=TIMEOUT):
            return True
    except urllib.error.HTTPError as e:
        if e.code == 404:
            return False
        raise


def upload(group: str, k: str, files: dict[str, bytes]) -> bool:
    """Put the group's files under `k` (a developer account: testhub.hub_for_dev): each file the site lacks, then
    the index (last: a key is there only once all its files are). True when the site holds them."""
    import testhub
    hub = testhub.hub_for_dev()
    value = index(group, files)
    sent = 0
    try:
        for (rel, digest, _), data in zip(value['files'], files.values()):
            try:
                with hub.request('HEAD', f'/prebuilt/blob/{digest}'):
                    continue
            except testhub.HubError as e:
                if '404' not in str(e):
                    raise
            body = zlib.compress(data, 6)
            with hub.request('PUT', f'/api/prebuilt/blob/{digest}', body,
                             {'Content-Type': 'application/octet-stream'}, timeout=600) as r:
                r.read()
            sent += len(body)
        with hub.request('PUT', f'/api/prebuilt/{k}.json', json.dumps(value, ensure_ascii=False).encode('utf-8'),
                         {'Content-Type': 'application/json'}, timeout=120) as r:
            r.read()
    except testhub.HubError as e:
        print(f'  [prebuilt] {group}: upload failed: {e}', flush=True)
        return False
    print(f'  [prebuilt] {group}: uploaded {sent / 1e6:.1f} MB as {k[:12]}', flush=True)
    return True
