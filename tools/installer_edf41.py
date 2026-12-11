"""Resolve the frozen installer's EDF4.1 source when no local installation or supplied pack exists.

Use the public, pinned model ZIP that release CI already consumes. Only its edf41/ members are
needed. Keep the verified pack across builds, independent of Setup's disposable version folders.
"""
from __future__ import annotations

import contextlib
from functools import lru_cache
import hashlib
from http.client import HTTPException
import json
import os
from pathlib import Path
import sys
import tempfile
import zipfile

import edf41src
import hydrate_release_models as inputs
import installer_update
from i18n import tr

INDEX = 'edf41-input.json'
# The ZIP includes models too. A model update need not invalidate the installed 4.1 files.
MANIFEST_SHA = '43172520eac45ae0e875ba2cc66f4afa4a9dd992c259d9461926d2972e1d88ab'
ARCHIVE_SHA = 'b6d1a863653f0752f52f00078919da814d60531af5db8bfd34d5b9c0774ce7a9'


def source(bundle: str) -> tuple[dict, str]:
    archive = json.loads((Path(bundle) / INDEX).read_bytes())
    if archive['sha256'] != ARCHIVE_SHA or archive['part_base_urls'] != ['/share/models/29dd59bd53ca/0']:
        raise ValueError('EDF4.1 source changed. Verify the pack and update its pins before packaging.')
    return archive, archive['part_base_urls'][0]


def folder() -> Path:
    return Path(os.environ.get('LOCALAPPDATA') or Path.home()) / 'edf6-all-forces' / 'edf41' / MANIFEST_SHA


def supplied(local: str | None) -> str | None:
    """Installed game, or a complete user-supplied source. Never modify a player's partial copy."""
    if not edf41src.is_pack(local):
        return local
    import export_edf41_assets
    try:
        pack = edf41src.pack(local)
        for name in pack.names.values():
            inputs.safe_path(name)
            fingerprint = pack.source(name)
            if len(fingerprint) != 2 or not all(type(n) is int for n in fingerprint):
                raise ValueError(f'invalid source fingerprint for {name}')
        faults = export_edf41_assets.check(local, full=True)
        if not faults:
            return local
        why = faults[0]
    except (OSError, ValueError, KeyError, TypeError) as exc:
        why = str(exc)
    print(tr(f'跳过不完整的 EDF4.1 素材包 {local}（{why}）。',
             f'Skipping incomplete EDF4.1 pack at {local} ({why}).'))
    return None


def cached() -> str | None:
    """Read-only. Do not initiate a download for the installer's Check action."""
    root = folder() / 'pack'
    manifest = root / edf41src.MANIFEST
    if manifest.is_file() and hashlib.sha256(manifest.read_bytes()).hexdigest() == MANIFEST_SHA:
        # Check all required sources, including files whose size survived corruption.
        return supplied(str(root))
    return None


def _manifest(z: zipfile.ZipFile) -> bytes:
    raw = z.read('edf41/' + edf41src.MANIFEST)
    if hashlib.sha256(raw).hexdigest() != MANIFEST_SHA:
        raise ValueError('EDF4.1 asset manifest SHA-256 mismatch')
    return raw


@lru_cache(maxsize=1)
def subtitles() -> dict[str, bytes]:
    """Steam's EDF4.1 lacks the subtitle plug-in. Read just its text from the verified pack
    or the relevant ZIP parts. Keep those parts for later installs, even when offline."""
    bundle = getattr(sys, '_MEIPASS', None)
    if not bundle:
        raise ValueError('The EDF4.1 archive index is supplied with the frozen installer.')
    archive, base = source(str(Path(bundle) / 'plugin'))
    root = folder()
    prefix = 'mods/Plugins/'
    with installer_update.holding(root):
        if existing := cached():
            pack = edf41src.pack(existing)
            return {name[len(prefix):]: pack.read(name) for name in pack.names.values() if name.startswith(prefix)}
        try:
            with inputs.PinnedZip(archive, base, root / 'parts', resume=True) as stream, zipfile.ZipFile(stream) as z:
                result = {}
                for name, entry in json.loads(_manifest(z))['files'].items():
                    if name.startswith(prefix):
                        raw = z.read('edf41/' + name)
                        if len(raw) != entry['size'] or hashlib.sha256(raw).hexdigest() != entry['sha256']:
                            raise ValueError('EDF4.1 subtitle SHA-256 mismatch')
                        result[name[len(prefix):]] = raw
                return result
        except (HTTPException, zipfile.BadZipFile, KeyError) as e:
            raise ValueError(f'EDF4.1 subtitles unavailable: {e}') from e


def _extract(z: zipfile.ZipFile, stream: inputs.PinnedZip, staged: Path) -> None:
    raw = _manifest(z)
    files = json.loads(raw)['files']
    members = [(z.getinfo('edf41/' + name), name, entry) for name, entry in files.items()]

    def progress(done, total):
        if done % 16 == 0 or done == total:
            print(tr(f'  EDF4.1 素材分片已校验 {done}/{total}', f'  EDF4.1 asset parts verified {done}/{total}'))

    stream.prefetch([m[0] for m in members], progress=progress)
    for info, name, entry in members:
        dest = staged.joinpath(*inputs.safe_path(name))
        dest.parent.mkdir(parents=True, exist_ok=True)
        with z.open(info) as src, dest.open('xb') as dst:
            inputs.check_file(src, entry['size'], entry['sha256'], dst)
    (staged / edf41src.MANIFEST).write_bytes(raw)
    import export_edf41_assets
    faults = export_edf41_assets.check(str(staged))
    if faults:
        raise ValueError(faults[0])


def download(bundle: str) -> str:
    archive, base = source(bundle)
    root = folder()
    dest, parts = root / 'pack', root / 'parts'
    with installer_update.holding(root):
        if existing := cached():
            return existing
        print(tr('没有找到 EDF4.1 或本地素材包，正在下载任务地图、语音与字幕（约 3.5 GB，支持续传）……',
                 'No local EDF4.1 source. Downloading mission maps, voices and subtitles (about 3.5 GB, resumable)...'))
        # Do not expose a partial pack, even if the installer is interrupted during extraction.
        with tempfile.TemporaryDirectory(dir=root) as tmp:
            staged = Path(tmp) / 'new'
            staged.mkdir()
            with inputs.PinnedZip(archive, base, parts, resume=True) as stream, zipfile.ZipFile(stream) as z:
                _extract(z, stream, staged)
            if dest.exists():
                dest.rename(Path(tmp) / 'damaged')
            staged.rename(dest)
        # Only the named download parts, and only after the checked source is in place.
        for part in archive['parts']:
            with contextlib.suppress(OSError):
                (parts / part['name']).unlink()
    return str(dest)
