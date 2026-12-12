"""Public stable releases for the player installer. The test builds use testhub.download_latest."""
from __future__ import annotations

from dataclasses import dataclass
from concurrent.futures import ThreadPoolExecutor
import contextlib
import hashlib
from http.client import HTTPException
import json
import logging
import os
from pathlib import Path, PureWindowsPath
import re
import shutil
import tempfile
import time
import urllib.request
from urllib.parse import urlsplit
import uuid

from i18n import tr

SITE = 'https://edf6.fushi.moe'
MANIFEST = '/share/installer/manifest.json'
DEBUG_MANIFEST = '/share/installer-debug/manifest.json'
GITHUB = 'https://github.com/hajisensai/edf6-all-forces/releases'
GITHUB_MANIFEST = '/latest/download/EDF6AllForces-manifest.json'
DEBUG_GITHUB_MANIFEST = '/download/nightly/EDF6AllForces-manifest.json'
INSTALLER = 'EDF6VehicleCrew安装器.exe'
VERSION = r'(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)'
DEBUG_VERSION = rf'{VERSION}-build\.[0-9a-f]{{7,40}}'
BUILD = re.compile(rf'EDF6VehicleCrew-({VERSION})(?:-build\.[0-9a-f]+)?', re.ASCII)
UPDATE_DIR = re.compile(rf'{BUILD.pattern}\.updated-[0-9a-f]{{32}}', re.ASCII)
LAUNCHER_DIR = re.compile(rf'{VERSION}(?:-build\.[0-9a-f]{{7,40}})?-[0-9a-f]{{32}}', re.ASCII)
RECEIPT = '.edf6-update-receipt'
ACTIVE = '.edf6-update-active'
INDEX = '.edf6-index.json'  # pylib/release_index.INDEX_NAME: the ZIP's last member, every file's chunks
LOG = 'launcher.log'
SETUP = 'EDF6AllForces-Setup.exe'
MAX_SETUP = 4 << 20
# These shipped launchers predate the path handoff. Only upgrade an exact, published copy on the desktop.
LEGACY_SETUP_HASHES = frozenset({
    '17bff809cea5695fc0e8df350aa34a4b41e076b7f6856fb50ee65398cd116cfd',  # v0.8.0
    '05a422a2d0e812e5a35d0f748bc45b4b0dd1b9f9aaa74ea2edee600f9bcb1b20',  # v0.9.0
    'de3a52f892d6ffa82275767cf762b36a5fe33ef861ca7dac7e40c8173d13f400',  # nightly 4ecfa64
    'c809def8bb77322076fc2fb8860b86088525d27623c2424fd771e18612bf7e32',  # nightly 53ebcc1
})
SPAN = 16 << 20             # merged byte ranges per request
HEX = re.compile('[0-9a-f]{64}', re.ASCII)


@dataclass(frozen=True)
class Part:
    offset: int
    size: int
    sha256: str


@dataclass(frozen=True)
class Member:
    name: str
    size: int
    sha256: str
    offset: int                          # data offset in the stored release ZIP
    chunks: tuple[tuple[int, str], ...]  # (length, sha256), in file order


@dataclass(frozen=True)
class Release:
    version: str
    size: int
    sha256: str
    parts: tuple[Part, ...]
    index: Part                          # the ZIP's INDEX member
    channel: str = 'stable'

    @property
    def slot(self) -> str:
        return 'installer-debug' if self.channel == 'debug' else 'installer'

    @property
    def build(self) -> str:
        return 'EDF6VehicleCrew-' + self.version

    @property
    def url(self) -> str:
        return f'/share/{self.slot}/{self.version}/0/file'


def _get(path: str, timeout: int, *, byte_range: str | None = None):
    github = path.startswith(GITHUB + '/')
    url = path if github else SITE + path
    headers = {'User-Agent': 'edf6-installer', 'Accept-Encoding': 'identity'}
    if byte_range:
        headers['Range'] = byte_range
    response = urllib.request.urlopen(urllib.request.Request(url, headers=headers), timeout=timeout)
    final = urlsplit(response.geturl())
    if response.geturl() != url and not (github and final.scheme == 'https' and final.hostname in
                                        ('github.com', 'release-assets.githubusercontent.com', 'objects.githubusercontent.com')):
        response.close()
        raise ValueError(tr('安装器更新地址不匹配', 'Unexpected installer update address'))
    return response


def _release(data: dict, channel: str = 'stable') -> Release | None:
    if not isinstance(data, dict):
        return None
    expected_slot = 'installer-debug' if channel == 'debug' else 'installer'
    version_pat = DEBUG_VERSION if channel == 'debug' else VERSION
    version = data.get('version', '')
    if data.get('slot') != expected_slot or not isinstance(version, str) or not re.fullmatch(version_pat, version, re.ASCII):
        return None
    files = data.get('files')
    if not isinstance(files, list) or not files or not isinstance(files[0], dict):
        return None
    f = files[0]
    size, digest = f.get('size_bytes'), f.get('sha256')
    if type(size) is not int or size <= 0 or not isinstance(digest, str) or not re.fullmatch(r'[0-9a-f]{64}', digest):
        return None
    rows = f.get('parts')
    if not isinstance(rows, list) or not 0 < len(rows) <= 999:
        return None
    at = 0
    parts = []
    for index, row in enumerate(rows):
        if not isinstance(row, dict) or row.get('name') != f'part-{index:03d}':
            return None
        offset, length, sha = row.get('offset'), row.get('length'), row.get('sha256')
        if (type(offset) is not int or offset != at or type(length) is not int or not 0 < length <= size - at
                or not isinstance(sha, str) or not re.fullmatch('[0-9a-f]{64}', sha)):
            return None
        parts.append(Part(at, length, sha))
        at += length
    if at != size:
        return None
    index = data.get('index')
    if not isinstance(index, dict):
        return None
    offset, length, sha = index.get('offset'), index.get('size'), index.get('sha256')
    if (type(offset) is not int or type(length) is not int or not 0 <= offset or not 0 < length <= 4 << 20
            or offset + length > size or not isinstance(sha, str) or not HEX.fullmatch(sha)):
        return None
    release = Release(version, size, digest, tuple(parts), Part(offset, length, sha), channel=channel)
    return release if f.get('name') == release.build + '.zip' and f.get('url') == release.url else None


def _desktop() -> Path:
    if os.name == 'nt':
        import winreg
        try:
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r'Software\Microsoft\Windows\CurrentVersion\Explorer\Shell Folders') as key:
                return Path(winreg.QueryValueEx(key, 'Desktop')[0])
        except OSError:
            pass
    return Path.home() / 'Desktop'


def _setup_digest(path: Path) -> str | None:
    if not path.is_absolute() or path.name.casefold() != SETUP.casefold() or path.is_symlink() or not path.is_file():
        return None
    with path.open('rb') as f:
        if os.fstat(f.fileno()).st_nlink != 1:
            return None
        data = f.read(MAX_SETUP + 1)
    if len(data) > MAX_SETUP or not data.startswith(b'MZ'):
        return None
    return hashlib.sha256(data).hexdigest()


def refresh_setup(release: Release, data: dict, env: dict[str, str]) -> bool:
    """Only the managed installer may update its launcher, using the matching release's verified second file."""
    if env.get('EDF6_SETUP_MANAGED') != '1' or len(data['files']) < 2:
        return False
    row = data['files'][1]
    url = f'/share/{release.slot}/{release.version}/1/file'
    if not isinstance(row, dict) or row.get('name') != SETUP or row.get('url') != url:
        return False
    digest, size = row.get('sha256'), row.get('size_bytes')
    if type(size) is not int or not 0 < size <= MAX_SETUP or not isinstance(digest, str) or not HEX.fullmatch(digest):
        return False
    supplied = env.get('EDF6_SETUP_PATH')
    target = Path(supplied) if supplied else _desktop() / SETUP
    before = _setup_digest(target)
    if not before or before == digest:
        return False
    if supplied:
        if before != env.get('EDF6_SETUP_HASH'):
            return False
    elif before not in LEGACY_SETUP_HASHES:
        return False
    tag = 'nightly' if release.channel == 'debug' else 'v' + release.version
    public = '/download/installer-debug.exe' if release.channel == 'debug' else '/download/installer.exe'
    for source in (public, f'{GITHUB}/download/{tag}/{SETUP}'):
        try:
            with _get(source, 10) as response:
                blob = response.read(size + 1)
        except (OSError, HTTPException):
            continue
        if len(blob) != size or not blob.startswith(b'MZ') or hashlib.sha256(blob).hexdigest() != digest:
            raise ValueError('Launcher integrity check failed')
        # Stage on the destination volume. Leave the old file in place on download or write failure.
        with tempfile.TemporaryDirectory(dir=target.parent, prefix='.edf6-setup-') as folder:
            staged = Path(folder) / SETUP
            staged.write_bytes(blob)
            if _setup_digest(staged) != digest or _setup_digest(target) != before:
                return False
            os.replace(staged, target)
        return True
    raise OSError('Launcher download unavailable')


def newest(current: str, channel: str = 'stable', *, allow_channel_switch: bool = False,
           managed_env: dict[str, str] | None = None) -> Release | None:
    installed = BUILD.fullmatch(current)
    if not installed:
        return None
    ch = 'debug' if channel == 'debug' else 'stable'
    feeds = (DEBUG_MANIFEST, GITHUB + DEBUG_GITHUB_MANIFEST) if ch == 'debug' else (MANIFEST, GITHUB + GITHUB_MANIFEST)
    for path in feeds:
        try:
            with _get(path, 4) as response:
                data = json.loads(response.read(1 << 20))
                release = _release(data, channel=ch)
        except (OSError, ValueError, HTTPException):
            continue
        if release:
            # Only an installer from this exact release can replace Setup. Even a failure leaves the
            # ordinary installer usable and does not turn an older channel manifest into an update.
            if managed_env and not allow_channel_switch and release.build == current:
                try:
                    refresh_setup(release, data, managed_env)
                except (OSError, ValueError, HTTPException) as exc:
                    logging.getLogger(__name__).warning('Setup update skipped: %s', exc)
            if ch == 'debug':
                return release if release.build != current else None
            if allow_channel_switch and '-build.' in current:
                return release
            return release if tuple(map(int, release.version.split('.'))) > tuple(map(int, installed[1].split('.'))) else None
    return None


def root_of(current_dir: Path) -> Path:
    if UPDATE_DIR.fullmatch(current_dir.name) and (current_dir / RECEIPT).is_file():
        return current_dir.parent
    return current_dir


def standalone(current_dir: Path) -> bool:
    # An old split main-pack install (models-required.json beside it) has no update feed: the main/models share is gone.
    return not any((folder / 'models-required.json').is_file() for folder in {current_dir, root_of(current_dir)})


def installed(current_build: str, current_dir: Path) -> Path | None:
    """The highest activated release newer than this exe, available even while the site is offline."""
    current = BUILD.fullmatch(current_build)
    if not current or not standalone(current_dir):
        return None
    current_version = tuple(map(int, current[1].split('.')))
    candidates = []
    for folder in root_of(current_dir).glob('EDF6VehicleCrew-*.updated-*'):
        match = UPDATE_DIR.fullmatch(folder.name)
        if match:
            version = tuple(map(int, match[1].split('.')))
            if version > current_version and (folder / ACTIVE).is_file():
                candidates.append((version, folder))
    for _, folder in sorted(candidates, reverse=True):
        exe = folder / INSTALLER
        try:
            expected = (folder / RECEIPT).read_text(encoding='ascii')
            with exe.open('rb') as f:
                if hashlib.file_digest(f, 'sha256').hexdigest() == expected:
                    return exe
        except (OSError, UnicodeError):
            continue
    return None


def activate(exe: Path) -> None:
    # Only a successfully launched update becomes the target for the old application shortcut.
    (exe.parent / ACTIVE).touch(exist_ok=True)
    root = exe.parent.parent
    prune(root, {exe.parent.name}, UPDATE_DIR, root / '.edf6-downloads', launcher=False)


def discard(exe: Path, beside: Path) -> None:
    """Roll back our newly unpacked, inactive directory if Windows could not start the executable."""
    folder = exe.parent.resolve()
    if (folder.parent == root_of(beside).resolve() and UPDATE_DIR.fullmatch(folder.name)
            and (folder / RECEIPT).is_file() and not (folder / ACTIVE).exists()):
        shutil.rmtree(folder)


def _log(root: Path, message: str) -> None:
    try:
        with (root / LOG).open('a', encoding='utf-8') as f:
            f.write(f"{time.strftime('%Y-%m-%d %H:%M:%S')} {message}\n")
    except OSError:
        pass


def _in_use(folder: Path) -> bool:
    # Windows renames a folder around a running EXE without complaint, but no one opens a running image for writing.
    for path in folder.rglob('*'):
        if path.suffix.lower() in ('.exe', '.dll') and path.is_file():
            try:
                path.open('r+b').close()
            except OSError:
                return True
    return False


def _remove(path: Path, root: Path) -> None:
    try:
        if path.is_dir():
            shutil.rmtree(path)
        else:
            path.unlink()
    except OSError as exc:
        _log(root, f'could not delete {path.name}, retrying next update: {exc}')


def prune(root: Path, keep: set[str] | None, pattern: re.Pattern, downloads: Path, *, launcher: bool) -> None:
    """Delete the version folders `keep` does not name and every leftover download. A folder whose installer still
    runs, or that Windows will not delete, gets one log line and goes on the next update. keep None: a channel's
    active file cannot be read, so nothing is known to be unused."""
    if keep is None:
        _log(root, 'active.json / active-debug.json unreadable, cleanup skipped')
        return
    held = contextlib.ExitStack()
    try:
        held.enter_context(holding(downloads))
    except ValueError:
        return  # another installer or the launcher is downloading right now
    with held:
        for folder in sorted(root.iterdir()):
            name = folder.name
            if not folder.is_dir():
                continue
            if name.endswith('.delete') and pattern.fullmatch(name[:-len('.delete')]):
                _remove(folder, root)
            elif pattern.fullmatch(name) and name not in keep:
                if _in_use(folder):
                    _log(root, f'{name} is in use, deleting it next update')
                    continue
                trash = folder.with_name(name + '.delete')
                try:
                    folder.rename(trash)
                except OSError as exc:
                    _log(root, f'could not delete {name}, retrying next update: {exc}')
                    continue
                _remove(trash, root)
            elif (launcher and name == 'staging') or name.startswith('.edf6-update-'):
                _remove(folder, root)  # EDF6AllForces-Setup.exe's / our own scratch (a player's folder may have a staging)
        for item in downloads.iterdir():
            if item.name != 'lock':
                _remove(item, root)


def _active_folders(launcher_root: Path) -> set[str] | None:
    """The version folders EDF6AllForces-Setup.exe's channels (active.json, active-debug.json) point at; None when
    one of them exists but cannot be read."""
    names = set()
    for active in ('active.json', 'active-debug.json'):
        if not (launcher_root / active).exists():
            continue
        try:
            folder = json.loads((launcher_root / active).read_text(encoding='utf-8'))['Folder']
        except (OSError, ValueError, KeyError, TypeError):
            return None
        if not isinstance(folder, str):
            return None
        names.add(folder)
    return names


def _safe_name(name: str) -> bool:
    parts = name.split('/')
    return not (parts[0].casefold() in (RECEIPT, ACTIVE, INDEX)
                or re.search(r'[\\:<>"|?*\x00-\x1f]', name)
                or any(p in ('', '.', '..') or p.endswith((' ', '.')) or PureWindowsPath(p).is_reserved() for p in parts))


def _members(raw: bytes, zip_size: int | None) -> tuple[Member, ...]:
    """The ZIP's file index (pylib/release_index.py), checked: safe distinct names, chunks that add up to each file."""
    bad = ValueError(tr('安装包的文件索引无效', 'Invalid installer file index'))
    try:
        data = json.loads(raw.decode('utf-8'))
    except (UnicodeError, ValueError) as exc:
        raise bad from exc
    rows = data.get('members') if isinstance(data, dict) else None
    if not isinstance(rows, list) or not rows:
        raise bad
    seen = set()
    out = []
    for row in rows:
        if not isinstance(row, dict):
            raise bad
        name, size, sha, offset, chunks = (row.get(k) for k in ('name', 'size', 'sha256', 'offset', 'chunks'))
        if (not isinstance(name, str) or not _safe_name(name) or name.casefold() in seen or type(size) is not int
                or size < 0 or not isinstance(sha, str) or not HEX.fullmatch(sha) or type(offset) is not int
                or offset < 0 or (zip_size is not None and offset + size > zip_size) or not isinstance(chunks, list)):
            raise bad
        parsed = []
        for c in chunks:
            n, h = (c.get('length'), c.get('sha256')) if isinstance(c, dict) else (None, None)
            if type(n) is not int or not 0 < n <= 4 << 20 or not isinstance(h, str) or not HEX.fullmatch(h):
                raise bad
            parsed.append((n, h))
        if sum(n for n, _ in parsed) != size:
            raise bad
        seen.add(name.casefold())
        out.append(Member(name, size, sha, offset, tuple(parsed)))
    if INSTALLER.casefold() not in seen:
        raise ValueError(tr('安装包里缺少安装器 EXE', 'Installer executable missing from ZIP'))
    return tuple(out)


def _read_verified(path: Path, offset: int, size: int, sha256: str) -> bytes | None:
    try:
        with path.open('rb') as f:
            f.seek(offset)
            data = f.read(size)
    except OSError:
        return None
    return data if len(data) == size and hashlib.sha256(data).hexdigest() == sha256 else None


def _store(cache: Path, sha256: str, data: bytes) -> None:
    if hashlib.sha256(data).hexdigest() != sha256:
        raise ValueError('Invalid chunk SHA-256')
    staging = cache / f'{sha256}.{uuid.uuid4().hex}.partial'
    staging.write_bytes(data)
    staging.replace(cache / sha256)


def _pieces(release: Release, start: int, length: int, github: bool) -> list[tuple[str, int, int, int]]:
    """(URL, offset, length, size of what the URL serves) covering ZIP bytes start..start+length."""
    if not github:
        return [(release.url, start, length, release.size)]
    tag = 'nightly' if release.channel == 'debug' else 'v' + release.version
    base = f'{GITHUB}/download/{tag}/{release.build}.zip'
    if release.size < 2 << 30:
        return [(base, start, length, release.size)]
    out = []  # mirror_installer.prepare publishes larger ZIPs as the manifest's parts, separate GitHub assets
    for i, p in enumerate(release.parts):
        lo, hi = max(start, p.offset), min(start + length, p.offset + p.size)
        if lo < hi:
            out.append((f'{base}.part-{i:03d}', lo - p.offset, hi - lo, p.size))
    return out


def _fetch_span(release: Release, start: int, chunks: list[tuple[int, str]], cache: Path) -> None:
    """Download contiguous chunks as one byte range; each is checked and kept in the cache as soon as it arrives,
    so a retry (or the next run) asks only for the rest."""
    last = None
    for github in (False, True, False, True):
        try:
            pending = list(chunks)
            buf = bytearray()
            for url, at, n, total in _pieces(release, start, sum(k for k, _ in chunks), github):
                interval = f'{at}-{at + n - 1}'
                with _get(url, 45, byte_range='bytes=' + interval) as response:
                    if response.status != 206 or response.headers.get('Content-Range') != f'bytes {interval}/{total}':
                        raise ValueError('Invalid ZIP byte range')
                    left = n
                    while left:
                        block = response.read(min(left, 1 << 20))
                        if not block:
                            raise ValueError('Truncated ZIP range')
                        left -= len(block)
                        buf += block
                        while pending and len(buf) >= pending[0][0]:
                            k, h = pending[0]
                            _store(cache, h, bytes(buf[:k]))
                            del buf[:k]
                            pending.pop(0)
                            start += k
                            chunks = pending[:]
                    if response.read(1):
                        raise ValueError('Oversized ZIP range')
            return
        except (OSError, HTTPException, ValueError) as exc:
            last = exc
    raise ValueError(tr('更新文件下载失败，重试会保留已校验的部分',
                        'Update download failed; verified chunks will resume on retry')) from last


def _cached(cache: Path, size: int, sha256: str) -> bytes | None:
    data = _read_verified(cache / sha256, 0, size, sha256)
    if data is None and (cache / sha256).exists():
        (cache / sha256).unlink()
    return data


def _local_chunks(folders: list[Path]) -> tuple[dict, dict]:
    """What installed folders hold, by their own copy of the index: whole files by (SHA-256, size), chunks by SHA-256."""
    files, chunks = {}, {}
    for folder in folders:
        try:
            members = _members((folder / INDEX).read_bytes(), None)
        except (OSError, ValueError):
            continue
        for m in members:
            path = folder.joinpath(*m.name.split('/'))
            files.setdefault((m.sha256, m.size), []).append(path)
            at = 0
            for n, h in m.chunks:
                chunks.setdefault(h, []).append((path, at, n))
                at += n
    return files, chunks


def _plan(members, folders: list[Path], cache: Path):
    """Which files to link whole, where each other chunk comes from, and the chunks to download (by ZIP offset)."""
    files, chunks = _local_chunks(folders)
    digests = {}

    def whole(path: Path, size: int) -> str | None:
        if path not in digests:
            try:
                with path.open('rb') as f:
                    digests[path] = hashlib.file_digest(f, 'sha256').hexdigest() if path.stat().st_size == size else None
            except OSError:
                digests[path] = None
        return digests[path]

    links, local, need, cached = {}, {}, {}, set()
    for m in members:
        same = next((p for p in files.get((m.sha256, m.size), ()) if whole(p, m.size) == m.sha256), None)
        if same is not None:
            links[m.name] = same
            continue
        at = m.offset
        for n, h in m.chunks:
            if h not in local and h not in need and h not in cached:
                if _cached(cache, n, h) is not None:
                    cached.add(h)
                else:
                    found = next((loc for loc in chunks.get(h, ()) if _read_verified(*loc, h) is not None), None)
                    if found is not None:
                        local[h] = found
                    else:
                        need[h] = (at, n)
            at += n
    return links, local, need


def _spans(need: dict) -> list[tuple[int, list[tuple[int, str]]]]:
    spans = []
    for h, (at, n) in sorted(need.items(), key=lambda kv: kv[1][0]):
        if spans and spans[-1][0] + sum(k for k, _ in spans[-1][1]) == at and sum(k for k, _ in spans[-1][1]) + n <= SPAN:
            spans[-1][1].append((n, h))
        else:
            spans.append((at, [(n, h)]))
    return spans


def _assemble(members, links: dict, linkable: set, local: dict, cache: Path, staged: Path) -> None:
    for m in members:
        dest = staged.joinpath(*m.name.split('/'))
        dest.parent.mkdir(parents=True, exist_ok=True)
        if m.name in linkable:
            try:
                os.link(links[m.name], dest)
                continue  # the same bytes _plan hashed
            except OSError:
                pass
        digest = hashlib.sha256()
        with dest.open('xb') as dst:
            for n, h in m.chunks:
                if m.name in links:  # not linked (a player's folder, or no hard links here): copied and checked
                    data = _read_verified(links[m.name], dst.tell(), n, h)
                else:
                    data = _read_verified(*local[h], h) if h in local else _cached(cache, n, h)
                if data is None:
                    raise ValueError(tr('本地文件在更新期间被改动，请重试', 'A local file changed during the update. Try again.'))
                digest.update(data)
                dst.write(data)
        if digest.hexdigest() != m.sha256:
            raise ValueError(tr('更新后的文件 SHA-256 校验失败，请重试', 'Updated file failed its SHA-256 check. Try again.'))


def _lock_cache(f) -> None:
    # Opening the same old installer twice must not race a partial write or cache cleanup.
    # The OS releases the lock when the process exits, including after interruption.
    # EDF6AllForces-Setup.exe locks the same byte of the launcher's downloads/lock (FileStream.Lock).
    try:
        if os.name == 'nt':
            import msvcrt
            f.seek(0)
            msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError as exc:
        raise ValueError(tr('另一个安装器正在下载更新', 'Another installer is downloading the update')) from exc


_held: dict[str, tuple] = {}  # lock path -> (open lock file, depth): this process's holds of a downloads/lock


@contextlib.contextmanager
def holding(downloads: Path):
    """Hold downloads/lock (re-entrant in this process). The update holds it from download through launch and
    activation to cleanup, so no other updater's cleanup sees the new folder before it is active."""
    downloads.mkdir(parents=True, exist_ok=True)
    key = os.path.normcase(str((downloads / 'lock').resolve()))
    if key in _held:
        f, depth = _held[key]
        _held[key] = (f, depth + 1)
    else:
        f = (downloads / 'lock').open('a+b')
        try:
            _lock_cache(f)
        except ValueError:
            f.close()
            raise
        _held[key] = (f, 1)
    try:
        yield
    finally:
        f, depth = _held[key]
        if depth > 1:
            _held[key] = (f, depth - 1)
        else:
            del _held[key]
            f.close()


def downloads_of(beside: Path, launcher_root: Path | None) -> Path:
    return launcher_root / 'downloads' if launcher_root is not None else root_of(beside) / '.edf6-downloads'


def activate_launcher_store(launcher_root: Path, release: Release, exe: Path) -> None:
    """Update InstallerStore's active.json / active-debug.json + channel.txt so EDF6AllForces-Setup.exe opens the new
    build, then delete the version folders neither channel uses any more."""
    folder = exe.parent
    files: dict[str, int] = {}
    for p in folder.rglob('*'):
        if p.is_file():
            rel = p.relative_to(folder).as_posix()
            if rel not in (RECEIPT, ACTIVE):
                files[rel] = p.stat().st_size
    with exe.open('rb') as f:
        exe_hash = hashlib.file_digest(f, 'sha256').hexdigest()
    payload = {
        'Version': release.version,
        'PackageHash': release.sha256,
        'Folder': folder.name,
        'ExeHash': exe_hash,
        'Files': files,
    }
    active_name = 'active-debug.json' if release.channel == 'debug' else 'active.json'
    active_path = launcher_root / active_name
    tmp_path = launcher_root / (active_name + '.new')
    tmp_path.write_text(json.dumps(payload, ensure_ascii=False), encoding='utf-8')
    tmp_path.replace(active_path)
    (launcher_root / 'channel.txt').write_text('debug' if release.channel == 'debug' else 'stable', encoding='utf-8')
    prune(launcher_root, _active_folders(launcher_root), LAUNCHER_DIR, launcher_root / 'downloads', launcher=True)


def download(release: Release, beside: Path, *, launcher_root: Path | None = None) -> Path:
    """Build the new release in an empty directory from verified local files and downloaded changed chunks only,
    then publish every member together."""
    if launcher_root is None and not standalone(beside):
        raise ValueError(tr('请从整合包下载页更新这套安装器和模型包', 'Update this installer and model pack from the share downloads page'))
    origin = launcher_root if launcher_root is not None else root_of(beside)
    origin.mkdir(parents=True, exist_ok=True)
    target = (origin / f'{release.version}-{uuid.uuid4().hex}'
              if launcher_root is not None
              else origin / (release.build + '.updated-' + uuid.uuid4().hex))
    downloads = downloads_of(beside, launcher_root)
    with holding(downloads), tempfile.TemporaryDirectory(prefix='.edf6-update-', dir=origin) as scratch:
        cache = downloads / 'chunks'
        cache.mkdir(exist_ok=True)
        index = release.index
        if _cached(cache, index.size, index.sha256) is None:
            _fetch_span(release, index.offset, [(index.size, index.sha256)], cache)
        raw = _cached(cache, index.size, index.sha256)
        members = _members(raw, release.size)
        # Every reuse is checked against the index's SHA-256, so any installed folder may serve as a source.
        folders = {beside.resolve(), origin.resolve()}
        folders.update(p.resolve() for p in origin.iterdir()
                       if p.is_dir() and (UPDATE_DIR.fullmatch(p.name) or LAUNCHER_DIR.fullmatch(p.name)))
        links, local, need = _plan(members, sorted(folders), cache)
        # Only our own version folders are linked; a player's unzip folder may later be overwritten in place.
        linkable = {name for name, path in links.items()
                    if any(UPDATE_DIR.fullmatch(d.name) or LAUNCHER_DIR.fullmatch(d.name) for d in path.parents)}
        with ThreadPoolExecutor(max_workers=12) as pool:
            list(pool.map(lambda span: _fetch_span(release, span[0], span[1], cache), _spans(need)))
        staged = Path(scratch, 'release')
        staged.mkdir()
        _assemble(members, links, linkable, local, cache, staged)
        (staged / INDEX).write_bytes(raw)
        with (staged / INSTALLER).open('rb') as f:
            (staged / RECEIPT).write_text(hashlib.file_digest(f, 'sha256').hexdigest(), encoding='ascii')
        staged.rename(target)
    return target / INSTALLER
