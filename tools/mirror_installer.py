"""Prepare and mirror the same stable installer, setup EXE and checksums on GitHub and Cloudflare."""
from __future__ import annotations

import argparse
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time
import urllib.request

import _paths  # noqa: F401 - bootstrap pylib when invoked directly by the mirror workflow
import release_index
import testhub

SETUP = 'EDF6AllForces-Setup.exe'
SIDECAR = 'EDF6AllForces-manifest.json'
ASSET_LIMIT = 2 << 30  # GitHub release assets must be strictly smaller than 2 GiB.


def version_of(tag: str) -> str:
    if not re.fullmatch(r'v(?:0|[1-9]\d*)(?:\.(?:0|[1-9]\d*)){2}', tag, re.ASCII):
        raise ValueError(f'{tag}: expected vX.Y.Z')
    return tag[1:]


def debug_version_of(version: str) -> str:
    if not re.fullmatch(r'(?:0|[1-9]\d*)(?:\.(?:0|[1-9]\d*)){2}-build\.[0-9a-f]{7,40}', version, re.ASCII):
        raise ValueError(f'{version}: expected X.Y.Z-build.<hex>')
    return version


def describe(path: Path, base: str, split_dir: Path | None = None) -> dict:
    """Hash the actual ZIP/EXE. For an oversized ZIP, emit those exact ranges as individual GitHub assets."""
    whole = hashlib.sha256()
    parts = []
    at = 0
    with path.open('rb') as src:
        while data := src.read(testhub.SHARE_PART):
            name = f'part-{len(parts):03d}'
            if len(parts) >= testhub.SHARE_PARTS_MAX:
                raise ValueError(f'{path}: exceeds the share manifest part limit')
            whole.update(data)
            parts.append({'name': name, 'offset': at, 'length': len(data), 'sha256': hashlib.sha256(data).hexdigest()})
            if split_dir is not None:
                (split_dir / f'{path.name}.{name}').write_bytes(data)
            at += len(data)
    if not at:
        raise ValueError(f'{path}: empty release asset')
    return {'name': path.name, 'size_bytes': at, 'sha256': whole.hexdigest(), 'parts': parts,
            'part_base_urls': [base], 'url': base + '/file'}


def _prepare_slot(slot: str, version: str, bundle: Path, setup: Path, folder: Path) -> dict:
    if bundle.name != f'EDF6VehicleCrew-{version}.zip' or setup.name != SETUP:
        raise ValueError('installer filenames do not match the release tag')
    # A fresh directory is also the complete list of files gh release create may upload.
    folder.mkdir(parents=True, exist_ok=False)
    files = []
    for k, path in enumerate((bundle, setup)):
        split = path.stat().st_size >= ASSET_LIMIT
        if split and k:
            raise ValueError('launcher exceeds the GitHub asset limit')
        files.append(describe(path, f'/share/{slot}/{version}/{k}', folder if split else None))
        if not split:
            shutil.copyfile(path, folder / path.name)
    manifest = {'slot': slot, 'version': version, 'index': release_index.locate(bundle), 'files': files}
    (folder / SIDECAR).write_text(json.dumps(manifest, separators=(',', ':')) + '\n', encoding='utf-8')
    return manifest


def prepare(tag: str, bundle: Path, setup: Path, folder: Path) -> None:
    _prepare_slot('installer', version_of(tag), bundle, setup, folder)


def prepare_debug(version: str, bundle: Path, setup: Path, folder: Path) -> dict:
    return _prepare_slot('installer-debug', debug_version_of(version), bundle, setup, folder)


def latest_release(repo: str) -> dict:
    return json.loads(subprocess.check_output(['gh', 'api', f'repos/{repo}/releases/latest']))


def get_asset(repo: str, release: dict, folder: Path, name: str) -> Path:
    # Only callers supply the names; never use a path from the downloaded JSON for a local write.
    assets = [a for a in release['assets'] if a['name'] == name and a['state'] == 'uploaded']
    if len(assets) != 1 or not re.fullmatch(r'sha256:[0-9a-f]{64}', assets[0].get('digest') or ''):
        raise ValueError(f'{name}: expected one published GitHub asset with SHA-256')
    subprocess.run(['gh', 'release', 'download', release['tag_name'], '--repo', repo, '--pattern', name,
                    '--dir', str(folder)], check=True)
    path = folder / name
    with path.open('rb') as f:
        digest = 'sha256:' + hashlib.file_digest(f, 'sha256').hexdigest()
    if path.stat().st_size != assets[0]['size'] or digest != assets[0]['digest']:
        raise ValueError(f'{name}: downloaded release asset failed its size/SHA-256 check')
    return path


def fetch_package(repo: str, release: dict, folder: Path, version: str) -> tuple[dict, list[str]]:
    sidecar = json.loads(get_asset(repo, release, folder, SIDECAR).read_bytes())
    if sidecar.get('slot') != 'installer' or sidecar.get('version') != version or len(sidecar['files']) != 2             or not isinstance(sidecar.get('index'), dict):
        raise ValueError('release manifest differs from the GitHub tag')
    paths = []
    for k, name in enumerate((f'EDF6VehicleCrew-{version}.zip', SETUP)):
        file = sidecar['files'][k]
        if file.get('name') != name:
            raise ValueError(f'release manifest must list {name}')
        if not k and file['size_bytes'] >= ASSET_LIMIT:
            count = len(file['parts'])
            if not 1 <= count <= testhub.SHARE_PARTS_MAX:
                raise ValueError('invalid release part count')
            path = folder / name
            with path.open('xb') as output:
                for i in range(count):
                    part = get_asset(repo, release, folder, f'{name}.part-{i:03d}')
                    with part.open('rb') as src:
                        shutil.copyfileobj(src, output)
                    part.unlink()
        else:
            path = get_asset(repo, release, folder, name)
        if describe(path, f'/share/installer/{version}/{k}') != file:
            raise ValueError(f'{name}: release manifest size, offsets or SHA-256 differ from asset bytes')
        paths.append(str(path))
    if release_index.locate(Path(paths[0])) != sidecar['index']:
        raise ValueError('release manifest index differs from the ZIP')
    return sidecar, paths


def verify_public(site: str, expected: dict) -> None:
    slot = expected['slot']
    exe_path = '/download/installer-debug.exe' if slot == 'installer-debug' else '/download/installer.exe'
    headers = {'User-Agent': 'EDF6-release-CI', 'Accept-Encoding': 'identity'}
    with testhub._open(urllib.request.Request(f'{site}/share/{slot}/manifest.json', headers=headers), 60) as response:
        manifest = json.load(response)
    if any(manifest.get(key) != expected[key] for key in ('slot', 'version', 'index', 'files')):
        raise ValueError('public installer manifest differs from the GitHub Release')
    for url, file in ((expected['files'][0]['url'], expected['files'][0]), (exe_path, expected['files'][1])):
        with testhub._open(urllib.request.Request(site + url, headers=headers, method='HEAD'), 60) as response:
            if int(response.headers['Content-Length']) != file['size_bytes']:
                raise ValueError(f'{url}: public download size differs from the GitHub Release')


def publish_debug(version: str, bundle: Path, setup: Path, notes: str = '') -> None:
    version = debug_version_of(version)
    if bundle.name != f'EDF6VehicleCrew-{version}.zip' or setup.name != SETUP:
        raise ValueError('installer filenames do not match the debug build version')
    files = [describe(path, f'/share/installer-debug/{version}/{k}') for k, path in enumerate((bundle, setup))]
    manifest = {'slot': 'installer-debug', 'version': version, 'index': release_index.locate(bundle), 'files': files}
    hub = testhub.hub_for_dev()
    paths = [str(bundle), str(setup)]
    for attempt in range(3):
        try:
            testhub._share(hub, paths, 'installer-debug', version, notes, testhub.SHARE_PART, manifest['index'])
            verify_public(hub.site, manifest)
            print(f'Public debug installer verified: {version} ({files[0]["sha256"]}).')
            return
        except (testhub.HubUnreachable, testhub.HubUnavailable, OSError, http.client.HTTPException):
            if attempt == 2:
                raise
            time.sleep(2 ** (attempt + 1))


def mirror(repo: str, expected_tag: str = '') -> None:
    release = latest_release(repo)
    if expected_tag and release['tag_name'] != expected_tag:
        print(f"Skipping {expected_tag}; GitHub Latest is {release['tag_name']}.")
        return
    version = version_of(release['tag_name'])
    if release['draft'] or release['prerelease']:
        raise ValueError('expected a published stable release')
    hub = testhub.hub_for_dev()
    with tempfile.TemporaryDirectory(prefix='edf6-stable-') as folder:
        manifest, paths = fetch_package(repo, release, Path(folder), version)
        for attempt in range(3):
            if latest_release(repo)['id'] != release['id']:
                print(f"Skipping {release['tag_name']}; GitHub Latest changed during the mirror.")
                return
            try:
                testhub._share(hub, paths, 'installer', version, release.get('body') or '', testhub.SHARE_PART,
                               manifest['index'])
                verify_public(hub.site, manifest)
                print(f'Public installer verified: {version} ({manifest["files"][0]["sha256"]}).')
                return
            except (testhub.HubUnreachable, testhub.HubUnavailable, OSError, http.client.HTTPException):
                if attempt == 2:
                    raise
                time.sleep(2 ** (attempt + 1))


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--expected-tag', default='')
    ap.add_argument('--prepare', nargs=4, metavar=('TAG', 'ZIP', 'EXE', 'OUT'))
    ap.add_argument('--prepare-debug', nargs=4, metavar=('VERSION', 'ZIP', 'EXE', 'OUT'))
    ap.add_argument('--publish-debug', nargs=3, metavar=('VERSION', 'ZIP', 'EXE'))
    ap.add_argument('--notes', default='')
    args = ap.parse_args()
    if args.prepare:
        tag, bundle, setup, directory = args.prepare
        prepare(tag, Path(bundle), Path(setup), Path(directory))
    elif args.prepare_debug:
        version, bundle, setup, directory = args.prepare_debug
        prepare_debug(version, Path(bundle), Path(setup), Path(directory))
    elif args.publish_debug:
        version, bundle, setup = args.publish_debug
        publish_debug(version, Path(bundle), Path(setup), args.notes)
    else:
        mirror(os.environ['GITHUB_REPOSITORY'], args.expected_tag)
