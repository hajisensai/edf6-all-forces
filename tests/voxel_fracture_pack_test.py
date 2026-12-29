"""From the generator to the lookup: the pack tools/make_voxel_fracture.py writes, its index read by the plugin's own reader
(src/map_pack_names.h) and asked for the name the plugin asks for (src/voxel_render.h kFractureModel). The first live run of the
voxel buildings (2026-12-23) had the pack installed and indexed, and asked for it without its extension: nothing broke.

  python tests/voxel_fracture_pack_test.py map_pack_names_test.exe

With the game installed the whole pack is made as the installer makes it; without it all but the empty collision file, which has no
names. Exit 77 without the native DLL (the pictures' BC7)."""
from __future__ import annotations

import os
import subprocess
import sys
import tempfile

import bigmap
import building_gen
import edf6native
import make_voxel_fracture
import map_pack_index
import mdb
import rootcpk
import voxel_fracture

if not edf6native.lib():
    print('SKIP: no native DLL')
    sys.exit(77)

if os.path.isfile(os.path.join(rootcpk.DEFAULT_GAME, 'Root.cpk')):
    files = {os.path.basename(k): v for k, v in make_voxel_fracture.build(rootcpk.DEFAULT_GAME).items()}
    rab, index = (files[f'{make_voxel_fracture.PACK}.{ext}'] for ext in ('RAB', 'IDX'))
else:
    rab = voxel_fracture.rab()
    archive = mdb.rab_read(rab)
    mac = bigmap.Marc.parse(bigmap.Marc(5, [('map.mapo', building_gen.empty_mapo())]).build())
    in_folder = {n: [f.name for f in archive.files if archive.folders[f.folder] == n] for n in archive.folders}
    index = map_pack_index.write(map_pack_index.entries_of(in_folder['MODEL'], in_folder['TEXTURE'], [], [n for n, _ in mac.files]))

with tempfile.TemporaryDirectory() as d:
    path = os.path.join(d, f'{make_voxel_fracture.PACK}.IDX')
    with open(path, 'wb') as f:
        f.write(index)
    r = subprocess.run([os.path.abspath(sys.argv[1]), path], capture_output=True, text=True)
print(r.stdout, end='')
asked = [ln.split('\t')[0] for ln in r.stdout.splitlines() if '\t' in ln]
archive = mdb.rab_read(rab)
models = [f.name for f in archive.files if archive.folders[f.folder] == 'MODEL']
problems = []
if r.returncode != 0 or not asked:
    problems.append(f'the index does not answer the name asked for (exit {r.returncode})')
if [a.lower() for a in asked] != [m.lower() for m in models]:      # the open pack's own lookup, 0x18DD30, compares members' whole names
    problems.append(f'asked for {asked}, the archive has {models}')
for p in problems:
    print('FAIL', p)
print(f'{len(asked)} name(s) asked, {len(index)} bytes of index')
sys.exit(1 if problems else 0)
