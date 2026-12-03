"""Public stable releases for the player installer. The test builds use testhub.download_latest."""
from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json
from pathlib import Path, PureWindowsPath
import re
import shutil
import stat
import tempfile
import urllib.request
import uuid
import zipfile

from i18n import tr

SITE = 'https://edf6.fushi.moe'
MANIFEST = '/share/installer/manifest.json'
INSTALLER = 'EDF6VehicleCrew安装器.exe'
VERSION = r'(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)'
BUILD = re.compile(rf'EDF6VehicleCrew-({VERSION})(?:-build\.[0-9a-f]+)?', re.ASCII)
UPDATE_DIR = re.compile(rf'EDF6VehicleCrew-({VERSION})\.updated-[0-9a-f]{{32}}', re.ASCII)
RECEIPT = '.edf6-update-receipt'
ACTIVE = '.edf6-update-active'


@dataclass(frozen=True)
class Release:
    version: str
    size: int
    sha256: str

    @property
    def build(self) -> str:
        return 'EDF6VehicleCrew-' + self.version

    @property
    def url(self) -> str:
        return f'/share/installer/{self.version}/0/file'


def _get(path: str, timeout: int):
    url = SITE + path
    response = urllib.request.urlopen(urllib.request.Request(url, headers={'User-Agent': 'edf6-installer'}), timeout=timeout)
    if response.geturl() != url:
        response.close()
        raise ValueError(tr('安装器更新地址不匹配', 'Unexpected installer update address'))
    return response


def newest(current: str) -> Release | None:
    installed = BUILD.fullmatch(current)
    if not installed:
        return None
    with _get(MANIFEST, 4) as response:
        # The public manifest contains the per-part hashes as well as the ZIP's digest.
        data = json.loads(response.read(1 << 20))
    if not isinstance(data, dict):
        return None
    version = data.get('version', '')
    if (data.get('slot') != 'installer' or not isinstance(version, str) or not re.fullmatch(VERSION, version, re.ASCII)
            or tuple(map(int, version.split('.'))) <= tuple(map(int, installed[1].split('.')))):
        return None
    files = data.get('files')
    if not isinstance(files, list) or len(files) != 1 or not isinstance(files[0], dict):
        return None
    f = files[0]
    size, digest = f.get('size_bytes'), f.get('sha256')
    if type(size) is not int or size <= 0 or not isinstance(digest, str) or not re.fullmatch(r'[0-9a-f]{64}', digest):
        return None
    release = Release(version, size, digest)
    return release if f.get('name') == release.build + '.zip' and f.get('url') == release.url else None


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


def download(release: Release, beside: Path) -> Path:
    """Verify, extract into an empty directory, and publish every member together."""
    if not standalone(beside):
        raise ValueError(tr('请从整合包下载页更新这套安装器和模型包', 'Update this installer and model pack from the share downloads page'))
    origin = root_of(beside)
    target = origin / (release.build + '.updated-' + uuid.uuid4().hex)
    with tempfile.TemporaryDirectory(prefix='.edf6-update-', dir=origin) as scratch:
        bundle = Path(scratch, 'installer.zip')
        digest = hashlib.sha256()
        size = 0
        with _get(release.url, 45) as response, bundle.open('wb') as dst:
            while block := response.read(1 << 20):
                size += len(block)
                if size > release.size:
                    raise ValueError(tr('安装包大小与清单不符', 'The installer ZIP exceeds its declared size'))
                dst.write(block)
                digest.update(block)
        if size != release.size or digest.hexdigest() != release.sha256:
            raise ValueError(tr('安装包的大小或 SHA-256 校验失败，请重试', 'Installer ZIP size or SHA-256 check failed. Try again.'))
        staged = Path(scratch, 'release')
        staged.mkdir()
        _unpack(bundle, staged)
        staged.rename(target)
    return target / INSTALLER
