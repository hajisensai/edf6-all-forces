"""The stock UI skin's two sides agree (no game needed): tools/ui_skin.py TEXTURES is src/ui_skin_logic.h kTextures in
the same order, each texture the size GeometryOf expects, the file's name / magic / format / field sizes the same on
both sides, and the installer, the uninstaller, the release bundle and the ledger carry the tool."""
from __future__ import annotations

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
sys.path.insert(0, os.path.join(ROOT, 'pylib'))
import ledger  # noqa: E402
import ui_skin  # noqa: E402


def read(rel: str) -> str:
    with open(os.path.join(ROOT, rel), encoding='utf-8') as f:
        return f.read()


checks = 0


def check(ok: bool, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


h = read('src/ui_skin_logic.h')
table = re.search(r'kTextures\[kPieces\*kSets\]=\{(.*?)\n\};', h, re.S)
check(table is not None, 'kTextures found')
cpp = re.findall(r'\{"([^"]+)","([^"]+)"\}', table.group(1))
check(cpp == [(rab, name) for rab, name, _w, _h in ui_skin.TEXTURES],
      f'the tool reads exactly kTextures, in order: {cpp} vs {[t[:2] for t in ui_skin.TEXTURES]}')
# GeometryOf's texture sizes: window, button (base / B, C), cursor, cell
geo = re.search(r'constexpr Geometry GeometryOf\(Piece p,int set\) noexcept \{(.*?)\n\}', h, re.S).group(1)
sizes = [tuple(int(v) for v in m) for m in re.findall(r'Geometry\{(\d+),(\d+),', geo)]
want = {0: [sizes[0]] * 3, 1: [sizes[1], sizes[2], sizes[2]], 2: [sizes[3]] * 3, 3: [sizes[4]] * 3}
for i, (rab, name, w, hh) in enumerate(ui_skin.TEXTURES):
    check((w, hh) == want[i // 3][i % 3], f'{rab} {name}: {w}x{hh} is the size GeometryOf expects ({want[i // 3][i % 3]})')
check(f'constexpr char kFile[]="{ui_skin.REL.split("/")[-1]}";' in h, 'the file name')
check(ui_skin.REL.startswith('Plugins/'), 'the file next to the plugin\'s ini (src/ui_skin.cpp: the ini\'s folder)')
magic = int(re.search(r'kMagic=0x([0-9A-Fa-f]+)u', h).group(1), 16)
check(magic.to_bytes(4, 'little') == ui_skin.MAGIC, 'the magic')
check(f'kFormat={ui_skin.FORMAT};' in h and f'kNameBytes={ui_skin.NAME_BYTES};' in h, 'the format and the name field')
check('kHeaderBytes=12, kEntryBytes=kNameBytes+12;' in h, 'the header / entry sizes')
check(all(len(name) < ui_skin.NAME_BYTES for _r, name, _w, _h in ui_skin.TEXTURES), 'names fit the field')

check(ui_skin.OWNER in ledger.OWNERS, 'the ledger knows the owner')
inst = read('tools/installer.py')
check('ui_skin.install(game)' in inst and 'ui_skin.remove' in inst, 'installed and uninstalled')
check("'ui_skin'" in read('tools/build_release.py'), 'bundled in the release')
check('src/ui_skin.cpp' in read('CMakeLists.txt'), 'the loader is in the plugin')

# the converter on a made-up DDS: RGBA swapped to BGRA, BGRA kept, the wrong size refused
import struct  # noqa: E402


def dds(w: int, hh: int, rmask: int, px: bytes) -> bytes:
    head = bytearray(128)
    head[:4] = b'DDS '
    struct.pack_into('<II', head, 12, hh, w)
    struct.pack_into('<I4sI', head, 80, 0x41, b'\0\0\0\0', 32)
    struct.pack_into('<4I', head, 92, rmask, 0xFF00, 0xFF0000 if rmask == 0xFF else 0xFF, 0xFF000000)
    return bytes(head) + px


check(ui_skin.bgra(dds(1, 1, 0xFF, b'\x01\x02\x03\x04'), (1, 1), 't') == b'\x03\x02\x01\x04', 'RGBA to BGRA')
check(ui_skin.bgra(dds(1, 1, 0xFF0000, b'\x01\x02\x03\x04'), (1, 1), 't') == b'\x01\x02\x03\x04', 'BGRA kept')
try:
    ui_skin.bgra(dds(1, 1, 0xFF, b'\x01\x02\x03\x04'), (2, 1), 't')
    check(False, 'a texture of another size refused')
except ValueError:
    check(True, 'a texture of another size refused')

print(f'ui_skin_guard: {checks} checks passed')
