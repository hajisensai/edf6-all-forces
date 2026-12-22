"""Pack the developer's model data into the private overlays the release restores (tools/hydrate_release_models.py).

  python tools/pack_release_overlays.py                write each PACKS overlay as OUT/<sha256>.zip and record it, its files
                                                       and their hashes in data/release-model-inputs.json
  python tools/pack_release_overlays.py --check        pack again and compare with the manifest; writes nothing. Zips already
                                                       in OUT are read through too
  options: --out DIR (default the developer's release-models folder), --models DIR (default obj_model.model_dir's folders)

A new model that is neither in the repository nor in a public model pack gets its own line in PACKS and its own small
zip: the other overlays keep their bytes, so nothing uploaded before is sent again. A path is in exactly one overlay.
Upload the new zips before merging (testhub/README.md). `units` is not in PACKS: it stays the zip that was uploaded.

Members are sorted, stored and have a fixed date, so the same files give the same zip with any Python: deflate's bytes
depend on the zlib a Python is built with, and most of this data is compressed already.
"""
from __future__ import annotations

import argparse
from fnmatch import fnmatchcase
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import zipfile

import _paths  # noqa: F401
import hydrate_release_models as hydrate
import obj_model

HIRES = 'models/worldmap_hires/'
# overlay name: the patterns of its files. Split by what is regenerated together, so new trees do not send the terrain
# again; the index changes with every one of them and is in the smallest.
PACKS = {
    'world-terrain': (HIRES + 'EDF6VehicleCrew.worldhires.bin',),
    'world-surface': (HIRES + 'EDF6VehicleCrew.worldsurface.bin',),
    'world-woods': (HIRES + 'EDF6WOOD_*', HIRES + '*.WOODS'),
    'world-places': ('models/worldmap_buildings/*', HIRES + '*.STREAM', HIRES + '*.json', HIRES + 'SOURCE.txt'),
}
OUT = Path(obj_model.DEV_MODELS) / 'release-models'


def pack_of(path: str) -> str | None:
    """The PACKS overlay `path` belongs to, None when it is not this tool's."""
    names = [name for name, patterns in PACKS.items() if any(fnmatchcase(path, p) for p in patterns)]
    if len(names) > 1:
        raise ValueError(f'{path} is in more than one overlay: {", ".join(names)}')
    return names[0] if names else None


def sources(models: Path | None = None) -> dict[str, dict[str, Path]]:
    """{overlay: {path in the zip: file on disk}}: every file of the folders PACKS names."""
    out: dict[str, dict[str, Path]] = {name: {} for name in PACKS}
    for folder in sorted({p.split('/')[1] for patterns in PACKS.values() for p in patterns}):
        root = models / folder if models else obj_model.model_dir(folder)
        if root is None or not Path(root).is_dir():
            raise FileNotFoundError(f'model folder {folder} not found')
        for file in Path(root).rglob('*'):
            if file.is_file():
                path = f'models/{folder}/{file.relative_to(root).as_posix()}'
                name = pack_of(path)
                if name is None:
                    raise ValueError(f'{path} is in no overlay: add it to PACKS')
                out[name][path] = file
    return out


def pack(files: dict[str, Path], dest: Path) -> list[dict]:
    """Write the zip; returns {path, size_bytes, sha256} of its files, hashed from the bytes that were packed."""
    rows = []
    with zipfile.ZipFile(dest, 'w', zipfile.ZIP_STORED) as z:
        for path, file in sorted(files.items()):
            info = zipfile.ZipInfo(path, (1980, 1, 1, 0, 0, 0))
            info.create_system, info.external_attr = 0, 0
            info.file_size = file.stat().st_size
            digest, size = hashlib.sha256(), 0
            with file.open('rb') as src, z.open(info, 'w') as dst:
                while block := src.read(1 << 20):
                    dst.write(block)
                    digest.update(block)
                    size += len(block)
            rows.append({'path': path, 'size_bytes': size, 'sha256': digest.hexdigest()})
    return rows


def dump(spec) -> str:
    """The manifest's text: one part, overlay or file a line."""
    def row(value):
        return json.dumps(value, ensure_ascii=False, separators=(',', ':'))

    def lines(values):
        return ',\n'.join('    ' + row(v) for v in values)

    archives = ',\n'.join('    ' + row({k: v for k, v in a.items() if k != 'parts'})[:-1] + ',"parts":[\n'
                          + lines(a['parts']) + '\n  ]}' for a in spec['archives'])
    return (f'{{\n  "schema": {row(spec["schema"])},\n  "base_version": {row(spec["base_version"])},\n'
            f'  "archives": [\n{archives}\n  ],\n  "overlays": [\n{lines(spec["overlays"])}\n  ],\n'
            f'  "files": [\n{lines(spec["files"])}\n  ]\n}}\n')


def build(spec, work: Path, models: Path | None = None) -> tuple[dict, dict[str, Path]]:
    """(the manifest with every PACKS overlay packed from disk, {sha256: its zip in `work`})."""
    made, rows, overlays = {}, [], []
    for name, files in sources(models).items():
        if not files:
            raise ValueError(f'overlay {name} has no files')
        dest = work / f'{name}.zip'
        packed = pack(files, dest)
        size = dest.stat().st_size
        if size > hydrate.OVERLAY_LIMIT:
            raise ValueError(f'overlay {name} is {size:,} bytes, over {hydrate.OVERLAY_LIMIT:,}: split its patterns in PACKS; '
                             f'a single file over it must be split by its generator')
        with dest.open('rb') as f:
            digest = hashlib.file_digest(f, 'sha256').hexdigest()
        made[digest] = dest
        overlays.append({'name': name, 'sha256': digest, 'size_bytes': size, 'url': hydrate.overlay_url(digest)})
        rows += [{**row, 'source': 'overlay', 'overlay': name} for row in packed]
    fresh = {o['name']: o for o in overlays}
    listed = {o['name'] for o in spec['overlays']}
    new = {**spec,
           'overlays': [fresh.get(o['name'], o) for o in spec['overlays']] + [o for o in overlays if o['name'] not in listed],
           'files': sorted([r for r in spec['files'] if r.get('overlay') not in PACKS] + rows, key=lambda r: r['path'])}
    hydrate.validate(new)
    return new, made


def differences(old, new) -> list[str]:
    def index(spec):
        return {**{'overlay ' + o['name']: o for o in spec['overlays']}, **{r['path']: r for r in spec['files']}}
    a, b = index(old), index(new)
    return sorted(k for k in a.keys() | b.keys() if a.get(k) != b.get(k))


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--check', action='store_true')
    ap.add_argument('--out', type=Path, default=OUT)
    ap.add_argument('--models', type=Path)
    a = ap.parse_args(argv)
    spec = json.loads(hydrate.SPEC.read_bytes())
    a.out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=a.out, prefix='.pack-') as work:
        new, made = build(spec, Path(work), a.models)
        changed = differences(spec, new)
        if a.check:
            for overlay in new['overlays']:
                path = a.out / f"{overlay['sha256']}.zip"
                if not path.is_file():
                    print(f'note: {path} is not here')
                    continue
                with path.open('rb') as f:
                    hydrate.check_file(f, overlay['size_bytes'], overlay['sha256'])
            if changed:
                print(f'{hydrate.SPEC.name} is stale, run python tools/pack_release_overlays.py: {len(changed)} differ, '
                      + ', '.join(changed[:5]))
                return 1
        else:
            for digest, path in made.items():
                os.replace(path, a.out / f'{digest}.zip')
            hydrate.SPEC.write_bytes(dump(new).encode())
    for overlay in new['overlays']:
        print(f"{overlay['name']}: {overlay['size_bytes']:,} bytes, {a.out / overlay['sha256']}.zip")
    print('The manifest is current' if a.check else f'{len(changed)} manifest entries changed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
