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
GITHUB = 'https://github.com/hajisensai/edf6-all-forces/releases'
GITHUB_MANIFEST = '/latest/download/EDF6AllForces-manifest.json'
INSTALLER = 'EDF6VehicleCrew安装器.exe'
VERSION = r'(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)'
BUILD = re.compile(rf'EDF6VehicleCrew-({VERSION})(?:-build\.[0-9a-f]+)?', re.ASCII)
UPDATE_DIR = re.compile(rf'EDF6VehicleCrew-({VERSION})\.updated-[0-9a-f]{{32}}', re.ASCII)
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

    @property
    def build(self) -> str:
        return 'EDF6VehicleCrew-' + self.version

    @property
    def url(self) -> str:
        return f'/share/installer/{self.version}/0/file'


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


def _release(data: dict) -> Release | None:
    if not isinstance(data, dict):
        return None
    version = data.get('version', '')
    if data.get('slot') != 'installer' or not isinstance(version, str) or not re.fullmatch(VERSION, version, re.ASCII):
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
    release = Release(version, size, digest, tuple(parts))
    return release if f.get('name') == release.build + '.zip' and f.get('url') == release.url else None


def newest(current: str) -> Release | None:
    installed = BUILD.fullmatch(current)
    if not installed:
        return None
    for path in (MANIFEST, GITHUB + GITHUB_MANIFEST):
        try:
            with _get(path, 4) as response:
                release = _release(json.loads(response.read(1 << 20)))
        except (OSError, ValueError, HTTPException):
            continue
        if release:
            return release if tuple(map(int, release.version.split('.'))) > tuple(map(int, installed[1].split('.'))) else None
    return None


def root_of(current_dir: Path) -> Path:
    if UPDATE_DIR.fullmatch(current_dir.name) and (current_dir / RECEIPT).is_file():
        return current_dir.parent
    return current_dir


def standalone(current_dir: Path) -> bool:
    # The public main/models share has its own model and EDF4.1 asset manifest and release schedule.
    return not any((folder / 'models-required.json').is_file() for folder in {current_dir, root_of(current_dir)})


def share_offer(current_build: str, current_dir: Path) -> dict:
    """The split main and model packs have opaque release IDs. Show what the publisher offers without ranking them."""
    published = {}
    for slot in ('main', 'models'):
        with _get(f'/share/{slot}/manifest.json', 4) as response:
            manifest = json.loads(response.read(1 << 20))
        if not isinstance(manifest, dict) or manifest.get('slot') != slot:
            return {'available': False}
        version = manifest.get('version')
        if not isinstance(version, str) or not re.fullmatch(r'[A-Za-z0-9_.-]{1,128}', version):
            return {'available': False}
        published[slot] = version
    folder = current_dir if (current_dir / 'models-required.json').is_file() else root_of(current_dir)
    required = ''
    try:
        req = json.loads((folder / 'models-required.json').read_text(encoding='utf-8-sig'))
        if isinstance(req, dict) and isinstance(req.get('models_version'), str):
            required = req['models_version']
        # make_share.py puts the exact embedded build, full commit, release date and Coop release in the parent
        # package's metadata. An equal identifier suppresses the prompt; a mismatch never establishes ordering.
        meta = json.loads((folder.parent / '版本信息.json').read_text(encoding='utf-8-sig'))
        if (isinstance(meta, dict) and isinstance(meta.get('nightly_artifact'), dict)
                and meta['nightly_artifact'].get('embedded_build_name') == current_build
                and isinstance(meta.get('all_forces_commit'), str) and meta.get('split') is True):
            local = f"{meta.get('date')}-{meta['all_forces_commit'][:7]}-{meta.get('coop_build')}"
            if local == published['main'] and meta.get('models_version') == required == published['models']:
                return {'available': False}
    except (OSError, ValueError):
        pass  # The download page still has the public pair when this package's own metadata is missing or invalid.
    return {'available': True, 'channel': 'share', 'build': published['main'], 'models': published['models'],
            'requiredModels': required}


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
    cf = f'/share/installer/{release.version}/0/{name}'
    github = f'{GITHUB}/download/v{release.version}/{release.build}.zip'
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


def download(release: Release, beside: Path) -> Path:
    """Verify, extract into an empty directory, and publish every member together."""
    if not standalone(beside):
        raise ValueError(tr('请从整合包下载页更新这套安装器和模型包', 'Update this installer and model pack from the share downloads page'))
    origin = root_of(beside)
    target = origin / (release.build + '.updated-' + uuid.uuid4().hex)
    downloads = origin / '.edf6-downloads'
    downloads.mkdir(exist_ok=True)
    with (downloads / 'lock').open('a+b') as lock, tempfile.TemporaryDirectory(prefix='.edf6-update-', dir=origin) as scratch:
        _lock_cache(lock)
        cache = downloads / release.sha256
        cache.mkdir(exist_ok=True)
        bundle = Path(scratch, 'installer.zip')
        digest = hashlib.sha256()
        with ThreadPoolExecutor(max_workers=4) as pool, bundle.open('wb') as dst:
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
