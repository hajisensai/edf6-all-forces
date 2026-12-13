"""Restore the optional Steel Tide model sources into a new directory."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import zipfile

from hydrate_release_models import HASH, ROOT, check_file, safe_path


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
                    key = f'edf6-testhub/ci/release-models/steel-tide/{digest}.part'
                    subprocess.run([shutil.which('wrangler') or 'wrangler', 'r2', 'object', 'get', key, '--remote',
                                    '--config', 'wrangler.toml', '--file', str(path.resolve())],
                                   cwd=ROOT / 'testhub', check=True)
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
    args = parser.parse_args()
    restore(args.output, args.blocks)
