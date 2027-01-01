"""Test the menu's own private GDI faces in a software D3D11 target.

No font files are installed, written to disk or bundled in the test.
"""
import os
from pathlib import Path
import struct
import subprocess
import sys

import gamedir
import rootcpk


def main():
    game = (sys.argv[2] if len(sys.argv) > 2 else '') or gamedir.find()
    if not game or not os.path.isfile(os.path.join(game, 'Root.cpk')):
        print('SKIP: the original menu fonts require a local Root.cpk')
        return 77
    archive = rootcpk.Game(game)
    data = bytearray()
    for name in ('TT_NEWCEZANNE-DB.TTF', 'ARUDJINGXIHEIG30_BD.TTF', 'ARUDJINGXIHEIB5_BD.TTF'):
        font = archive.read('UI', name)
        data.extend(struct.pack('<I', len(font)))
        data.extend(font)
    return subprocess.run([str(Path(sys.argv[1]).resolve()), '--fonts'], input=data, timeout=90).returncode


if __name__ == '__main__':
    sys.exit(main())
