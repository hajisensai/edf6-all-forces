"""Mirror the current GitHub stable installer to the public testhub installer slot."""
from __future__ import annotations

import argparse
import hashlib
import http.client
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time
import urllib.request

import testhub


def latest_release(repo: str) -> dict:
    raw = subprocess.check_output(['gh', 'api', f'repos/{repo}/releases/latest'])
    return json.loads(raw)


def installer_asset(release: dict) -> tuple[str, dict]:
    tag = release['tag_name']
    if release['draft'] or release['prerelease'] or not re.fullmatch(r'v(?:0|[1-9]\d*)(?:\.(?:0|[1-9]\d*)){2}', tag, re.ASCII):
        raise ValueError(f'{tag}: expected a published vX.Y.Z release')
    version = tag[1:]
    name = f'EDF6VehicleCrew-{version}.zip'
    assets = [a for a in release['assets'] if a['name'] == name and a['state'] == 'uploaded']
    if len(assets) != 1 or assets[0]['size'] <= 0 or not re.fullmatch(r'sha256:[0-9a-f]{64}', assets[0].get('digest') or ''):
        raise ValueError(f'{tag}: expected the complete {name} asset with a GitHub SHA-256 digest')
    return version, assets[0]


def verify_public(site: str, version: str, asset: dict) -> None:
    with testhub._open(urllib.request.Request(site + '/share/installer/manifest.json'), 60) as response:
        manifest = json.load(response)
    path = f'/share/installer/{version}/0/file'
    files = manifest['files']
    if not (manifest['slot'] == 'installer' and manifest['version'] == version and len(files) == 1
            and files[0]['name'] == asset['name'] and files[0]['size_bytes'] == asset['size']
            and 'sha256:' + files[0]['sha256'] == asset['digest'] and files[0]['url'] == path):
        raise ValueError('public installer manifest does not match the GitHub Release')
    with testhub._open(urllib.request.Request(site + path, method='HEAD'), 60) as response:
        if int(response.headers['Content-Length']) != asset['size']:
            raise ValueError('public installer download size does not match the GitHub Release')


def mirror(repo: str, expected_tag: str = '') -> None:
    release = latest_release(repo)
    if expected_tag and release['tag_name'] != expected_tag:
        print(f"Skipping {expected_tag}; GitHub Latest is {release['tag_name']}.")
        return
    version, asset = installer_asset(release)
    hub = testhub.hub_for_dev()
    with tempfile.TemporaryDirectory(prefix='edf6-stable-') as folder:
        subprocess.run(['gh', 'release', 'download', release['tag_name'], '--repo', repo,
                        '--pattern', asset['name'], '--dir', folder], check=True)
        path = Path(folder, asset['name'])
        with path.open('rb') as f:
            digest = 'sha256:' + hashlib.file_digest(f, 'sha256').hexdigest()
        if path.stat().st_size != asset['size'] or digest != asset['digest']:
            raise ValueError(f'{path.name}: downloaded release asset failed its size/SHA-256 check')
        for attempt in range(3):
            if latest_release(repo)['id'] != release['id']:
                print(f"Skipping {release['tag_name']}; GitHub Latest changed during the mirror.")
                return
            try:
                testhub._share(hub, [str(path)], 'installer', version, release.get('body') or '')
                verify_public(hub.site, version, asset)
                print(f'Public installer verified: {asset["name"]} ({asset["digest"]}).')
                return
            except (testhub.HubUnreachable, testhub.HubUnavailable, OSError, http.client.HTTPException):
                if attempt == 2:
                    raise
                time.sleep(2 ** (attempt + 1))


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--expected-tag', default='')
    mirror(os.environ['GITHUB_REPOSITORY'], ap.parse_args().expected_tag)
