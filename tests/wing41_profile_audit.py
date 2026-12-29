"""Read-only verification against the locally installed 4.1 binary and its resources."""
import configparser
from pathlib import Path
import tempfile
import struct
import sys

import gamedir
import make_edf41_outfits
import mdb
import pefile
import sgo
import wing41_profile


def run(root):
    pe = pefile.PE(str(root/'EDF41.exe'), fast_load=True)
    def target(rva, size):
        return rva+size+struct.unpack('<i', pe.get_data(rva+size-4, 4))[0]

    def text(at):
        return pe.get_data(at, 128).decode('utf-16le', 'ignore').split(chr(0))[0]

    assert text(target(0x2A507F, 7)) == 'pale_wing_hair_setting'
    assert text(target(0x1BFAD4, 7)) == 'ペイル髪01.dds'
    assert text(target(0x2AE6F7, 7)) == 'soldier_color'
    assert target(0x2A5353, 5) == 0x2A9630
    assert target(0x2A9698, 5) == 0x1BF850
    assert pe.get_data(0x1C0741, 7) == bytes.fromhex('488db140010000')
    assert pe.get_data(0x1C0738, 7) == bytes.fromhex('488db190010000')
    read = make_edf41_outfits.reader(str(root))
    actor = sgo.load(data=read('OBJECT/PALEWING.SGO'))
    assert actor['pale_wing_hair_setting'] == [['hair_l','pale_hair_physics_setting'],
                                               ['hair_r','pale_hair_physics_setting']]
    assert any(f.name == 'ペイル髪01.dds' for f in mdb.rab_read(read('EFFECT/BASIC.RAB')).files)
    with tempfile.TemporaryDirectory() as temp:
        ini = wing41_profile.extract(root, temp)
        cfg = configparser.ConfigParser()
        cfg.read(ini, encoding='ascii')
        if not (root/'mods/OBJECT/PALEWING.SGO').exists():
            for section, row in zip(('Ground','Flight'),actor['pale_hair_physics_setting'][1:]):
                assert list(map(float, cfg[section]['RGBA'].split(','))) == row[2]
                assert float(cfg[section]['LinkLength']) == row[0]
                assert float(cfg[section]['RootWidth']) == row[1][0]
                assert int(cfg[section]['Iterations']) == row[-1]
        assert ini.with_suffix('.r8').stat().st_size == 256*512
        ini.write_text('[Ground]\nColorSource=2\n')
        wing41_profile.extract(root, temp)
        assert ini.read_text() == '[Ground]\nColorSource=2\n'
    print('4.1 emitter, native colour inputs, mask and custom profile preservation OK')


if __name__ == '__main__':
    game = sys.argv[1] if len(sys.argv)>1 else gamedir.find_other(gamedir.EDF41, near=gamedir.find_or_dev())
    if not game:
        sys.exit(77)
    run(Path(game))
