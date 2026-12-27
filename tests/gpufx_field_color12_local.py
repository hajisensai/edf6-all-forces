'''Pipe Deferred shader pairs directly from the local game to the optional field-colour test.

The default audit reflects the full terrain set. Hardware/WARP exercise live
output comparison for three single-layer variants and both field variants
observed in the game. Handoff checks a following depth-tested draw after
the native Z pass. No files are extracted.
'''
from __future__ import annotations

import argparse
import os
from pathlib import Path
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'pylib'))
import gamedir  # noqa: E402
import rootcpk  # noqa: E402
import sgo  # noqa: E402


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--probe', required=True, type=Path, help='gpufx_field_color12_test.exe')
    parser.add_argument('--edf6', default=gamedir.find(), help='folder containing DX11.cpk')
    parser.add_argument('--mode', choices=('audit', 'hardware', 'warp', 'handoff', 'handoff-warp',
                                              'batch', 'batch4k', 'batch-warp'), default='audit')
    args = parser.parse_args()
    if os.name != 'nt' or not args.edf6 or not (Path(args.edf6) / 'DX11.cpk').is_file():
        print('SKIP: local EDF6 DX11.cpk unavailable')
        return 77
    if not args.probe.is_file():
        parser.error('build gpufx_field_color12_test before running this check')

    game = rootcpk.Game(args.edf6, 'DX11.cpk')
    folder = 'MAP/SHADER/DX11'
    expected = {f'MAP_FIELD_RENDER{i}_{j}_14_{k}.SGO' for i in range(1, 16)
                for j in range(1, 8) for k in range(3)}
    names = {n.upper() for n in game.names(folder)
             if n.upper().startswith('MAP_FIELD_RENDER') and n.upper().endswith('.SGO')}
    if names != expected:
        print('FAIL: unexpected terrain set', sorted(names ^ expected))
        return 1
    selected = sorted(names)
    if args.mode != 'audit':
        selected = [f'MAP_FIELD_RENDER1_1_14_{i}.SGO' for i in range(3)]
        selected += ['MAP_FIELD_RENDER8_1_14_0.SGO', 'MAP_FIELD_RENDER4_1_14_0.SGO']
    if args.mode.startswith(('handoff', 'batch')):
        selected = selected[-2:]
    payload = bytearray(struct.pack('<I', len(selected)))
    for name in selected:
        techniques = sgo.read(game.read(folder, name))[1]
        deferred = techniques['Deferred'][0]
        for slot in (0, 4):
            code = deferred[slot]
            if not code.startswith(b'DXBC'):
                raise ValueError(f'{name} shader slot {slot} is not DXBC')
            payload.extend(struct.pack('<I', len(code)))
            payload.extend(code)
        if args.mode.startswith('handoff'):
            for slot in (0, 4):
                payload.extend(techniques['ZPass'][0][slot])
    return subprocess.run([str(args.probe.resolve()), '--' + args.mode], input=payload, check=False).returncode


if __name__ == '__main__':
    raise SystemExit(main())
