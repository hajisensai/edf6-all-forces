"""Pictures of a broken voxel building without the game (build/voxel_surface/*.png; not in the repository).

    python tools/voxel_surface_shot.py [--exe build/voxel_surface_shot.exe] [--out build/voxel_surface]

The textures are the real ones: the fracture atlas (pylib/voxel_fracture.py) and a generated building's walls and roof
(pylib/building_gen.py). tools/voxel_surface_shot.cpp runs the game's compute shaders on WARP and draws.
"""
import _paths  # noqa: F401 - module directories

import argparse
import struct
import subprocess
from pathlib import Path

import numpy as np
from PIL import Image

import building_gen
import map_build
import voxel_fracture

ROOT = Path(__file__).resolve().parent.parent


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--exe', type=Path, default=ROOT / 'build' / 'voxel_surface_shot.exe')
    ap.add_argument('--out', type=Path, default=ROOT / 'build' / 'voxel_surface')
    ap.add_argument('--wall', default='apartment_0', help="a wall of building_gen's (apartment_0, office_1, ...)")
    ap.add_argument('--mark', choices=('stock', 'soot', 'figures', 'day'), help='a blast mark on the block: ours, or the stock one from --mark-from; '
                    'figures: metres before the wall (red) and the tile (green) in place of the picture; day: no mark, the game\'s own sun, to see what comes out plain white')
    ap.add_argument('--mark-from', type=Path, help='ExplosionMark_Color.png and ExplosionMark_Height.png taken from the installed game')
    args = ap.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)

    def put(name: str, rgb: np.ndarray) -> None:
        rgb = np.asarray(rgb, np.uint8)[..., :3]
        rgba = np.dstack((rgb, np.full(rgb.shape[:2], 255, np.uint8)))
        (args.out / f'{name}.rgba').write_bytes(struct.pack('<2I', rgb.shape[1], rgb.shape[0]) + rgba.tobytes())

    albedo, normal, rmo = voxel_fracture.atlas()
    put('fracture', albedo)
    put('fracture_n', normal)
    put('fracture_rmo', rmo)
    put('wall', building_gen.texture_pixels(args.wall))
    put('roof', building_gen.texture_pixels('roof_flat'))
    put('ground', np.clip(np.random.default_rng(3).normal(92, 9, (256, 256, 1)), 0, 255).repeat(3, 2))
    put('flat_n', np.full((4, 4, 3), (128, 128, 255)))
    put('flat_rmo', np.full((4, 4, 3), map_build.FLAT_RMO))
    if args.mark == 'stock':
        for name, file in (('mark_colour', 'Color'), ('mark_height', 'Height')):
            put(name, np.asarray(Image.open(args.mark_from / f'ExplosionMark_{file}.png').convert('RGB')))
    done = subprocess.run([str(args.exe), str(args.out), *([args.mark] if args.mark else [])], check=False).returncode
    if done:
        return done
    for raw in sorted(args.out.glob('*.raw')):
        data = raw.read_bytes()
        width, height = struct.unpack_from('<2I', data)
        Image.frombytes('RGBA', (width, height), data[8:]).convert('RGB').save(raw.with_suffix('.png'))
        raw.unlink()
        print(raw.with_suffix('.png'))
    for made in args.out.glob('*.rgba'):
        made.unlink()
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
