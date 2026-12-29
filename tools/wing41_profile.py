"""Local EDF4.1 PaleWing profiles and the monochrome emitter mask. Never ship the data."""
from pathlib import Path
import argparse
import io

import _paths  # noqa: F401
import gamedir
import make_edf41_outfits
import mdb
import sgo
from PIL import Image

STEM = 'EDF6VehicleCrew.wing41'


def extract(root, out):
    directory = Path(out)
    directory.mkdir(parents=True, exist_ok=True)
    reader = make_edf41_outfits.reader(str(root))
    def read(rel):
        override = Path(root)/'mods'/rel
        return override.read_bytes() if override.is_file() else reader(rel)

    actor = sgo.load(data=read('OBJECT/PALEWING.SGO'))
    groups = dict(actor['pale_wing_hair_setting'])
    if groups['hair_l'] != groups['hair_r']:
        raise ValueError('expected a shared left/right profile')
    n, ground, thrust = actor[groups['hair_l']]
    if n != 15:
        raise ValueError('unexpected strand count')
    rab = mdb.rab_read(read('EFFECT/BASIC.RAB'))
    tex, = [f for f in rab.files if f.name == 'ペイル髪01.dds']
    mask = Image.open(io.BytesIO(tex.data)).convert('L')
    if mask.size != (256, 512):
        raise ValueError('unexpected PaleWing texture dimensions')
    (directory/(STEM+'.r8')).write_bytes(mask.tobytes())
    lines = ['; EDF4.1 PaleWing', '; ColorSource = 0 custom linear RGBA, 1 outfit primary, 2 outfit secondary',
             '; The two profiles are independent. Re-enter the mission after editing.']
    for name, row in [('Ground', ground), ('Flight', thrust)]:
        length, widths, rgba, pulse, launch, inertia, gravity, drag, noise, decay, carry, iterations = row
        lines += ['', f'[{name}]', 'ColorSource=0', 'RGBA='+','.join(map(str,rgba)),
                  f'LinkLength={length}',f'RootWidth={widths[0]}',f'TipWidth={widths[1]}',
                  f'Pulse={pulse}',f'Launch={launch}',f'Inertia={inertia}',f'Gravity={gravity}',
                  f'Drag={drag}',f'Noise={noise}',f'Decay={decay}',f'Carry={carry}',f'Iterations={iterations}']
    profile = directory/(STEM+'.ini')
    if not profile.exists():
        profile.write_text('\n'.join(lines)+'\n', encoding='ascii')
    return profile


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--edf41', default=gamedir.find_other(gamedir.EDF41, near=gamedir.find_or_dev()))
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    if not args.edf41:
        parser.error('specify the local EDF4.1 installation')
    print(extract(args.edf41, args.out))
