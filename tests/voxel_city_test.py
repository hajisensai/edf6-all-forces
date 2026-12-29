"""src/voxel_city.cpp over a baked file and a map laid out as the game's: argument, voxel_city_test.exe."""
from __future__ import annotations

import os
import random
import struct
import subprocess
import sys
import tempfile

import voxel_stock as vs
from test_voxel_stock import entry, places

SIGNS = (('ads.mdb', (-6., 4., 7.9), (0., 0., 0., 1.)), ('ads.mdb', (6., 12., 7.9), (0., 0., 0., 1.)))


def main() -> int:
    placed, models = places()
    r = random.Random(11)
    town, rows = [], []
    placed[1] = *placed[1], ((-1600, 1000, 1900, -1400, 1500, 2200), (1400, 3000, 1900, 1600, 3500, 2200))      # where, the baker has worked out
    for number, (placement, wrong) in enumerate(((0, False), (1, False), (4, False), (5, True), (2, False), (3, False))):
        group = placed[placement][1]
        signs = SIGNS if placement == 1 else ()
        mapo, start = entry(group, r, signs)
        record = bytes(r.randrange(256) for _ in range(32))
        town.append(struct.pack('<3I', number * 3, start, len(mapo.raw)) + record + mapo.raw)
        rows.append((number * 3, placement, vs._fold(vs.parts_check(group, signs), record[4:28]) ^ wrong))
    with tempfile.TemporaryDirectory() as at:
        os.makedirs(os.path.join(at, 'Mods', 'MAP'))
        vs.write(os.path.join(at, 'Mods', 'MAP', 'VOXEL_STOCK.VXST'), vs.bake_all(placed, models, 1), [range(len(g)) for _, g, *_ in placed], {'town': rows})
        path = os.path.join(at, 'town.bin')
        with open(path, 'wb') as f:
            f.write(b''.join(town))
        return subprocess.run([sys.argv[1], at, path], check=False).returncode


if __name__ == '__main__':
    raise SystemExit(main())
