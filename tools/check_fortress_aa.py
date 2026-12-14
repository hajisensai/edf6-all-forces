"""Read-only inspection and generation check against the installed EDF6 archive."""
from collections import Counter
import re
import struct
import sys

import _paths  # noqa: F401
import dsgo
import edf41_objects
import fortress_aa as aa
import rootcpk
import sgo


def inspect(data):
    d = sgo.load(data=data)
    fire = d['battery_config'][1]
    kind, payload = d[fire[0]][:2]
    fields = dict(zip(payload[1][::2], payload[1][1::2]))
    return (kind, fields.get(0), fields.get(1), fields.get(2), fire[3], fire[6], d.get('attack_target_range'))


def main(root):
    game = rootcpk.Game(root)
    base = sgo.load(data=game.read('OBJECT', 'E510_FORTRESS.SGO'))
    paths = Counter(re.findall(r'app:/(object/\w+\.sgo)', str(base['parts_setting']).lower()))
    print('count path factory speed life blast damage interval range')
    for path, count in paths.items():
        raw = game.read(*path.upper().split('/'))
        if 'battery_config' in sgo.load(data=raw):
            print(count, path, *inspect(raw))
    files = aa.build(game)
    for path, spec in aa.PORT.items():
        files[path] = aa.tune(edf41_objects.read(path), spec)
    for path, data in files.items():
        row = inspect(data)
        print('new', path, *row)
        _, d = sgo.read(data)
        if row[0] in ('PlasmaBullet01', 'BeamBullet01'):
            fields = d[d['battery_config'][1][0]][1][1]
            marker = dict(zip(fields[::2], fields[1::2]))[9]
            if marker.raw != struct.pack('<I', 0x3F803EA1) or not row[3]:
                raise ValueError(f'Missing plugin marker or blast on {path}')
        if abs(row[1] * row[2] - row[-1][1]) > 0.51:
            raise ValueError(path)
    for name in ('E650_GIANTANT01', 'E650_GIANTANT02B', 'E650_GIANTANT03B', 'GIANTANT04', 'E651_SPIDER01_LIGHT',
                 'E503_ARMORFROG_AF', 'E601_MARTIAN_GS', 'GIANTBEE01CHARGE'):
        raw = game.read('OBJECT', name + '.SGO')
        names = dsgo.parse(raw).root.names.values() if raw.startswith(b'DSGO') else sgo.load(data=raw)
        if 'ANT0' in name:
            print(name, sorted(k for k in names if k.startswith(('ant_', 'insect_'))))
        print(name, [k for k in names if re.search(r'attack|bite|bullet|weapon|acid|web', str(k), re.I)][:18])
    print([n for n in game.names('OBJECT') if n.startswith('E650_GIANTANT') and n.endswith('.SGO')])
    beast = sgo.load(data=game.read('OBJECT', 'MONSTER501.SGO'))
    print('monster501', [r[0] for r in beast['attack_setting']])


if __name__ == '__main__':
    main(sys.argv[1])
