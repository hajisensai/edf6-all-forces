"""Prepare a local .blend for the Arsenal Bird model builder before packaging."""
from __future__ import annotations

import gzip
import os
import re
import shutil
import subprocess
from pathlib import Path

import salvo_model


def _blender_command() -> list[str]:
    if configured := os.environ.get('EDF6VC_BLENDER'):
        if not Path(configured).is_file():
            raise SystemExit(f'EDF6VC_BLENDER 找不到 Blender / Blender executable not found: {configured}')
        return [configured]
    if found := shutil.which('blender'):
        return [found]
    if program_files := os.environ.get('ProgramFiles'):
        installed = Path(program_files, 'Blender Foundation').glob('Blender */blender.exe')
        latest = max(installed, key=lambda p: tuple(map(int, re.findall(r'\d+', p.parent.name))), default=None)
        if latest is not None:
            return [str(latest)]
    return []


def _maps(folder: Path, material: str) -> None:
    from PIL import Image

    def read(channel):
        path = folder / f'{material}_{channel}.raw'
        with Image.open(path) as image:
            rgb = image.convert('RGB')
        path.unlink()
        return rgb

    # Preserve native texel density. Keep sharp markings in 4:4:4 and avoid
    # JPEG chroma loss on the normals and independent material channels.
    read('d').save(folder / f'{material}_df.jpg', quality=94, subsampling=0, optimize=True)
    read('n').save(folder / f'{material}_nm.png')   # the project's source maps are DirectX normals
    metal, roughness, _ = read('mrec').split()
    Image.merge('RGB', (roughness, metal, Image.new('L', metal.size))).save(folder / f'{material}_rml.png')


def prepare(source: Path, folder: Path) -> None:
    """Convert an explicitly selected project into private temporary model inputs."""
    source = source.resolve()
    if source.suffix.lower() != '.blend' or not source.is_file():
        raise SystemExit(f'找不到 Blender 工程 / Blender project not found: {source}')
    worker = Path(__file__).with_name('arsenal_blender_export.py').resolve()
    blender = _blender_command()
    if not blender:
        raise SystemExit('需要 Blender 5.0 或更高版本，可用 EDF6VC_BLENDER 指定 blender.exe。 '
                         'Blender 5.0 or newer is required. Set EDF6VC_BLENDER to its executable if needed.')
    cmd = [*blender, '--background', '--factory-startup', '--disable-autoexec', '--python-exit-code', '1',
           '--python', str(worker), '--', str(source), str(folder)]
    print(f'正在导入 Blender 工程 / Importing Blender project: {source.name}', flush=True)
    result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0), check=False)
    if result.returncode or not (folder / salvo_model.MANIFEST).is_file():
        detail = result.stdout.decode('utf-8', 'replace').strip()
        raise SystemExit(f'Blender 导入失败 / Blender import failed: {source.name}\n{detail}')
    manifest = salvo_model.read_manifest(str(folder))
    for name, entry in manifest['models'].items():
        # Release ZIP entries are stored verbatim for differential updates.
        # Compress each OBJ separately without rounding vertices or UVs.
        obj = folder / f'{name}.obj'
        with obj.open('rb') as source_obj, (folder / f'{name}.obj.gz').open('wb') as packed:
            with gzip.GzipFile(filename='', mode='wb', fileobj=packed, compresslevel=6, mtime=0) as stream:
                shutil.copyfileobj(source_obj, stream)
        obj.unlink()
        for material in entry['materials']:
            _maps(folder, material)
