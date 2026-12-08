"""Public stable releases for the player installer. The test builds use testhub.download_latest."""
from __future__ import annotations

from dataclasses import dataclass
from concurrent.futures import ThreadPoolExecutor
import hashlib
from http.client import HTTPException
import json
import os
from pathlib import Path, PureWindowsPath
import re
import shutil
import stat
import tempfile
import urllib.request
from urllib.parse import urlsplit
import uuid
import zipfile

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
UPDATE_DIR = re.compile(rf'EDF6VehicleCrew-({VERSION}(?:-build\.[0-9a-f]+)?)\.updated-[0-9a-f]{{32}}', re.ASCII)
RECEIPT = '.edf6-update-receipt'
ACTIVE = '.edf6-update-active'


@dataclass(frozen=True)
class Part:
    offset: int
    size: int
    sha256: str


@dataclass(frozen=True)
class Release:
    version: str
    size: int
    sha256: str
    parts: tuple[Part, ...]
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
    release = Release(version, size, digest, tuple(parts), channel=channel)
    return release if f.get('name') == release.build + '.zip' and f.get('url') == release.url else None


def newest(current: str, channel: str = 'stable', *, allow_channel_switch: bool = False) -> Release | None:
    installed = BUILD.fullmatch(current)
    if not installed:
        return None
    ch = 'debug' if channel == 'debug' else 'stable'
    feeds = (DEBUG_MANIFEST, GITHUB + DEBUG_GITHUB_MANIFEST) if ch == 'debug' else (MANIFEST, GITHUB + GITHUB_MANIFEST)
    for path in feeds:
        try:
            with _get(path, 4) as response:
                release = _release(json.loads(response.read(1 << 20)), channel=ch)
        except (OSError, ValueError, HTTPException):
            continue
        if release:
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


def discard(exe: Path, beside: Path) -> None:
    """Roll back our newly unpacked, inactive directory if Windows could not start the executable."""
    folder = exe.parent.resolve()
    if (folder.parent == root_of(beside).resolve() and UPDATE_DIR.fullmatch(folder.name)
            and (folder / RECEIPT).is_file() and not (folder / ACTIVE).exists()):
        shutil.rmtree(folder)


def _unpack(bundle: Path, staged: Path) -> None:
    seen = set()
    with zipfile.ZipFile(bundle) as archive:
        for item in archive.infolist():
            name = item.filename.rstrip('/') if item.is_dir() else item.filename
            parts = name.split('/')
            key = name.casefold()
            if (item.orig_filename != item.filename or stat.S_ISLNK(item.external_attr >> 16) or key in seen
                    or parts[0].casefold() in (RECEIPT, ACTIVE)
                    or re.search(r'[\\:<>"|?*\x00-\x1f]', name)
                    or any(p in ('', '.', '..') or p.endswith((' ', '.')) or PureWindowsPath(p).is_reserved() for p in parts)):
                raise ValueError(tr('安装包包含无效的路径', 'Invalid path in installer ZIP'))
            seen.add(key)
            dest = staged.joinpath(*parts)
            if item.is_dir():
                dest.mkdir(parents=True, exist_ok=True)
                continue
            dest.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(item) as src, dest.open('xb') as dst:
                shutil.copyfileobj(src, dst, 1 << 20)
    exe = staged / INSTALLER
    if not exe.is_file():
        raise ValueError(tr('安装包里缺少安装器 EXE', 'Installer executable missing from ZIP'))
    with exe.open('rb') as f:
        (staged / RECEIPT).write_text(hashlib.file_digest(f, 'sha256').hexdigest(), encoding='ascii')


def _fetch_part(release: Release, cache: Path, index: int) -> Path:
    part = release.parts[index]
    name = f'part-{index:03d}'
    saved = cache / name
    if saved.is_file() and saved.stat().st_size == part.size:
        with saved.open('rb') as f:
            if hashlib.file_digest(f, 'sha256').hexdigest() == part.sha256:
                return saved
    staging = cache / (name + '.partial')
    interval = f'{part.offset}-{part.offset + part.size - 1}'
    cf = f'/share/{release.slot}/{release.version}/0/{name}'
    tag = 'nightly' if release.channel == 'debug' else 'v' + release.version
    github = f'{GITHUB}/download/{tag}/{release.build}.zip'
    use_range = release.size < 2 << 30  # mirror_installer.prepare publishes larger ZIPs as separate part assets
    if not use_range:
        github += '.' + name
    last = None
    for source in (cf, github, cf, github):
        try:
            options = {'byte_range': 'bytes=' + interval} if source == github and use_range else {}
            with _get(source, 45, **options) as response:
                if source == github and use_range and (response.status != 206 or
                        response.headers.get('Content-Range') != f'bytes {interval}/{release.size}'):
                    raise ValueError('Invalid ZIP byte range')
                sha = hashlib.sha256()
                left = part.size
                with staging.open('wb') as dst:
                    while left:
                        buf = response.read(min(left, 1 << 20))
                        if not buf:
                            raise ValueError('Truncated ZIP segment')
                        dst.write(buf)
                        sha.update(buf)
                        left -= len(buf)
                    if response.read(1) or sha.hexdigest() != part.sha256:
                        raise ValueError('Invalid ZIP segment SHA-256 or size')
            staging.replace(saved)
            return saved
        except (OSError, HTTPException, ValueError) as exc:
            last = exc
    raise ValueError(tr(f'分片 {index + 1} 下载失败，重试会保留已校验的分片',
                        f'Segment {index + 1} failed; verified segments will resume on retry')) from last


def _lock_cache(f) -> None:
    # Opening the same old installer twice must not race a partial write or cache cleanup.
    # The OS releases the lock when the process exits, including after interruption.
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


def activate_launcher_store(launcher_root: Path, release: Release, exe: Path) -> None:
    """Update InstallerStore's active.json / active-debug.json + channel.txt so EDF6AllForces-Setup.exe opens the new build."""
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


def download(release: Release, beside: Path, *, launcher_root: Path | None = None) -> Path:
    """Verify, extract into an empty directory, and publish every member together."""
    if launcher_root is None and not standalone(beside):
        raise ValueError(tr('请从整合包下载页更新这套安装器和模型包', 'Update this installer and model pack from the share downloads page'))
    origin = launcher_root if launcher_root is not None else root_of(beside)
    origin.mkdir(parents=True, exist_ok=True)
    target = (origin / f'{release.version}-{uuid.uuid4().hex}'
              if launcher_root is not None
              else origin / (release.build + '.updated-' + uuid.uuid4().hex))
    downloads = origin / ('downloads' if launcher_root is not None else '.edf6-downloads')
    downloads.mkdir(exist_ok=True)
    with (downloads / 'lock').open('a+b') as lock, tempfile.TemporaryDirectory(prefix='.edf6-update-', dir=origin) as scratch:
        _lock_cache(lock)
        cache = downloads / release.sha256
        cache.mkdir(exist_ok=True)
        bundle = Path(scratch, 'installer.zip')
        digest = hashlib.sha256()
        with ThreadPoolExecutor(max_workers=12) as pool, bundle.open('wb') as dst:
            for saved in pool.map(lambda i: _fetch_part(release, cache, i), range(len(release.parts))):
                with saved.open('rb') as src:
                    while block := src.read(1 << 20):
                        digest.update(block)
                        dst.write(block)
        if bundle.stat().st_size != release.size or digest.hexdigest() != release.sha256:
            raise ValueError(tr('安装包的大小或 SHA-256 校验失败，请重试', 'Installer ZIP size or SHA-256 check failed. Try again.'))
        staged = Path(scratch, 'release')
        staged.mkdir()
        _unpack(bundle, staged)
        staged.rename(target)
        shutil.rmtree(cache, ignore_errors=True)
    return target / INSTALLER
