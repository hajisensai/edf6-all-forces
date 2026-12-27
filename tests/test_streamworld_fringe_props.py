"""Check the generated districts against a synthetic library and, when present, a clean EDF6 installation."""
from __future__ import annotations

import os
from pathlib import Path
import subprocess
import sys
import tempfile

import streamworld_props as swp


def sample() -> bytes:
    hull = tuple((x, y, z) for y in (0., 8.) for x, z in ((-4., -3.), (4., -3.), (4., 3.), (-4., 3.)))
    structure = swp.storey_structure(
        [((-4., k, -3.), (4., k+4., 3.), (0., k+2., 0.), 96.) for k in (0., 4.)],
        [((0., 4., 0.), [(-4., -3.), (4., -3.), (4., 3.), (-4., 3.)], 48.)], [0, 0])
    templates = []
    for use in ('farm', 'house', 'shop', 'tree'):
        tree = use == 'tree'
        for far in (False, True):
            name = ('far_' if far else '') + use + '_00'
            parts = []
            for i in range(1 if tree or far else 2):
                stem = f'{name}_{i}'
                names = [''] * 6
                if not far:
                    names[swp.P_HKT] = stem + '.hkt'
                    names[swp.P_HK_HKT] = stem + '_hk.hkt'
                    names[swp.P_HK_MDB] = stem + '_hk.mdb'
                names[swp.P_MDB] = stem + '.mdb'
                parts.append(swp.Part(kind=0, names=tuple(names)))
            templates.append(swp.Template(name=name, def_name=f'{name}.mosb', def_type=6 if tree and not far else 1,
                                          durability=100., record=bytes(swp.RECORD), entry_names=('', '', ''), entry_c=100.,
                                          parts=tuple(parts), sgo=b'SGO\0'+bytes(28), hull=() if far else hull,
                                          structure=structure if not tree and not far else b'',
                                          stems=((0., 0., .3),) if tree and not far else ()))
    return swp.write(templates, [])


def run(exe: Path, data: bytes) -> None:
    table = swp.read(data)
    assert not table.buckets and not table.fars and len(table.templates) >= 8
    with tempfile.TemporaryDirectory() as folder:
        Path(folder, 'catalog.props').write_bytes(data)
        subprocess.run([str(exe), 'catalog.props'], cwd=folder, check=True)


def main() -> None:
    exe = Path(sys.argv[1]).resolve()
    run(exe, sample())
    root = sys.argv[2] if len(sys.argv) > 2 else ''
    if not root or not Path(root, 'Root.cpk').is_file():
        print('Fixture verified. No local game assets configured.')
        return
    import streamworld_fringe_props as catalog
    import streamworld_props_buildings as buildings
    outputs = catalog.build(root)
    assert len(outputs) == 13
    assert all(name == os.path.basename(name) and name.startswith('AF_FRINGE') for name in outputs)
    data = outputs[catalog.PROPS]
    with tempfile.TemporaryDirectory() as folder:
        for name, raw in outputs.items():
            Path(folder, name).write_bytes(raw)
        assert not buildings.unanswered(swp.read(data).templates, folder)
    run(exe, data)
    print(f'{len(outputs)} files, {sum(map(len, outputs.values()))} bytes, all model references resolved.')


if __name__ == '__main__':
    main()
