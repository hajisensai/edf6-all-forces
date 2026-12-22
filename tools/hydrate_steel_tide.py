"""Restore the optional Steel Tide model sources into a new directory."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import struct
import zipfile
import zlib

from hydrate_release_models import HASH, ROOT, check_file, safe_path


def fetch(part: dict, path: Path) -> None:
    key = f'edf6-testhub/ci/release-models/steel-tide/{part["sha256"]}.part'
    subprocess.run([shutil.which('wrangler') or 'wrangler', 'r2', 'object', 'get', key, '--remote',
                    '--config', 'wrangler.toml', '--file', str(path.resolve())],
                   cwd=ROOT / 'testhub', check=True)


def restore_motion(output: Path, blocks: Path | None = None) -> None:
    """Only ac8/anims, which the first part holds whole. With an earlier bundle's surface maps
    (make_land_battleship.py build --maps) that is all a build needs besides the GLB."""
    spec = json.loads((ROOT / 'data/steel-tide-model-inputs.json').read_bytes())
    if output.exists():
        raise FileExistsError(output)
    part = spec['parts'][0]
    if not HASH.fullmatch(part['sha256']):
        raise ValueError('invalid Steel Tide model input')
    wanted = [name for name in spec['files'] if name.startswith('models/steel_tide/ac8/anims/')]
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as work:
        path = (blocks or Path(work)) / '0.part'
        if blocks is None:
            fetch(part, path)
        with path.open('rb') as src, tempfile.TemporaryFile(dir=work) as raw:
            check_file(src, part['size'], part['sha256'], raw)
            raw.seek(0)
            data = raw.read()
        stage, at = Path(work) / 'steel_tide', 0
        while data[at:at + 4] == b'PK\3\4' and wanted:
            _, flags, method, _, _, crc, packed, size, name_size, extra = struct.unpack_from('<HHHHHIIIHH', data, at + 4)
            name = data[at + 30:at + 30 + name_size].decode()
            start = at + 30 + name_size + extra
            if flags & 8 or method not in (0, 8) or start + packed > len(data):
                break
            if name in wanted:
                body = data[start:start + packed]
                body = zlib.decompress(body, -15) if method else body
                if len(body) != size or zlib.crc32(body) != crc:
                    raise ValueError(f'{name}: damaged')
                dest = stage.joinpath(*safe_path(name)[2:])
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(body)
                wanted.remove(name)
            at = start + packed
        if wanted:
            raise ValueError(f'Not in the first part: {wanted}')
        stage.rename(output)


def restore(output: Path, blocks: Path | None = None) -> None:
    spec = json.loads((ROOT / 'data/steel-tide-model-inputs.json').read_bytes())
    if output.exists():
        raise FileExistsError(output)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as work:
        stage = Path(work) / 'steel_tide'
        with tempfile.TemporaryFile(dir=work) as raw:
            for i, part in enumerate(spec['parts']):
                digest, size = part['sha256'], part['size']
                if not HASH.fullmatch(digest) or i != part['index'] or size <= 0:
                    raise ValueError('invalid Steel Tide model input')
                path = (blocks or Path(work)) / f'{i}.part'
                if blocks is None:
                    fetch(part, path)
                with path.open('rb') as src:
                    check_file(src, size, digest, raw)
            raw.seek(0)
            check_file(raw, spec['size'], spec['sha256'])
            raw.seek(0)
            with zipfile.ZipFile(raw) as archive:
                if archive.namelist() != spec['files']:
                    raise ValueError('unexpected file list')
                for entry in archive.infolist():
                    prefix, folder, *tail = safe_path(entry.filename)
                    if (prefix, folder) != ('models', 'steel_tide') or not tail:
                        raise ValueError(entry.filename)
                    dest = stage.joinpath(*tail)
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    with archive.open(entry) as src, dest.open('xb') as dst:
                        shutil.copyfileobj(src, dst)
        stage.rename(output)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path, help='new directory for land-battleship.glb and ac8/')
    parser.add_argument('--blocks', type=Path, help='read pre-downloaded numbered .part files offline')
    parser.add_argument('--motion-only', action='store_true', help='only ac8/anims, from the first part')
    args = parser.parse_args()
    (restore_motion if args.motion_only else restore)(args.output, args.blocks)
