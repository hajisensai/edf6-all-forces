"""The stock UI textures the plugin's own screens (the 整备 screen, the world map select) are skinned with, read from the
player's Root.cpk into one file the plugin reads once: Mods/Plugins/EDF6VehicleCrew.uiskin.bin (src/ui_skin.cpp).

Each of the four pieces (the window, the button, the cursor, the label cell) in the three colour sets the missions'
column 7 picks (src/ui_skin_logic.h ThemeOf), TEXTURES the same list as the header's kTextures (tests/ui_skin_guard.py
checks they match). Every texture is an uncompressed 32-bit DDS in its RAB; only mip 0 is kept, as 0xAARRGGBB words.
A texture missing or not as expected is an error: nothing is written (the plugin logs the missing file and draws no
piece; there is no stand-in look).

File: b'EDUS', u32 format, u32 count, then per texture char name[48] (the DDS name, NUL padded), u32 w, u32 h,
u32 offset (from the file's start, 4-aligned), then the pixels (w * h u32 each)."""
from __future__ import annotations

import os
import struct
import sys
from typing import Callable

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'pylib'))
from i18n import tr  # noqa: E402
import ledger  # noqa: E402
import mdb  # noqa: E402
import rootcpk  # noqa: E402
from modfiles import sha256, sha256_file  # noqa: E402

OWNER = 'uiskin'   # pylib/ledger.py OWNERS
REL = 'Plugins/EDF6VehicleCrew.uiskin.bin'
MAGIC = b'EDUS'
FORMAT = 1
NAME_BYTES = 48
# (RAB in Root.cpk UI/, DDS inside it, width, height): piece-major (window, button, cursor, cell), each in set 0, B, C
TEXTURES = (
    ('WINDOW09_COMMON.RAB', 'Window9_Common.dds', 360, 270),
    ('WINDOW09_COMMON.B.RAB', 'Window9_Common.b.DDS', 360, 270),
    ('WINDOW09_COMMON.C.RAB', 'Window9_Common.c.DDS', 360, 270),
    ('BUTTON02_MAIN.RAB', 'button02_main.dds', 630, 240),
    ('BUTTON02_MAIN.B.RAB', 'edf6_button02_main_b.DDS', 662, 216),
    ('BUTTON02_MAIN.C.RAB', 'edf6_button02_main_c.DDS', 662, 216),
    ('CURSOR01.RAB', 'Cursor01.dds', 644, 48),
    ('CURSOR01.B.RAB', 'Cursor01.b.DDS', 644, 48),
    ('CURSOR01.C.RAB', 'Cursor01.DDS', 644, 48),
    ('WEAPONSEL_CELLBASE.RAB', 'WeaponSel_CellBase01.dds', 355, 41),
    ('WEAPONSEL_CELLBASE.B.RAB', 'WeaponSel_CellBase01_b.DDS', 355, 41),
    ('WEAPONSEL_CELLBASE.C.RAB', 'WeaponSel_CellBase01_c.DDS', 355, 41),
)


def bgra(dds: bytes, want: tuple[int, int], what: str) -> bytes:
    """Mip 0 of an uncompressed 32-bit DDS as B, G, R, A bytes (0xAARRGGBB little-endian words)."""
    if dds[:4] != b'DDS ' or len(dds) < 128:
        raise ValueError(f'{what} is not a DDS')
    h, w = struct.unpack_from('<II', dds, 12)
    flags, four, bits = struct.unpack_from('<I4sI', dds, 80)
    r, g, b, a = struct.unpack_from('<4I', dds, 92)
    if (w, h) != want:
        raise ValueError(f'{what} is {w}x{h}, not {want[0]}x{want[1]}')
    if not flags & 0x40 or four != b'\0\0\0\0' or bits != 32 or g != 0xFF00 or a != 0xFF000000 or \
            {r, b} != {0xFF, 0xFF0000}:
        raise ValueError(f'{what} is not uncompressed 32-bit RGBA / BGRA (flags {flags:#x}, {four!r}, {bits} bits)')
    px = dds[128:128 + w * h * 4]
    if len(px) != w * h * 4:
        raise ValueError(f'{what} is cut short')
    if r == 0xFF0000:
        return bytes(px)
    out = bytearray(px)
    out[0::4], out[2::4] = px[2::4], px[0::4]
    return bytes(out)


def build(game: rootcpk.Game) -> bytes:
    """The skin file from the game's Root.cpk (ValueError / KeyError when a texture is not as expected)."""
    head = bytearray(MAGIC + struct.pack('<II', FORMAT, len(TEXTURES)))
    entries = bytearray()
    pixels = bytearray()
    at = len(head) + len(TEXTURES) * (NAME_BYTES + 12)
    for rab, name, w, h in TEXTURES:
        members = [f for f in mdb.rab_read(game.read('UI', rab)).files if f.name == name]
        if len(members) != 1:
            raise ValueError(f'UI/{rab} has no {name}')
        data = members[0].stored
        if data[:4] == b'CMPL':
            data = mdb.cmpl_decompress(data)
        px = bgra(data, (w, h), f'UI/{rab} {name}')
        entries += name.encode('ascii').ljust(NAME_BYTES, b'\0') + struct.pack('<III', w, h, at + len(pixels))
        pixels += px
    return bytes(head + entries + pixels)


def install(root: str, say: Callable[[str], None] = print) -> tuple[list[str], list[str]]:
    """The skin file written as OWNER's (paths written, [why not]); when it cannot be built, an earlier one is taken
    out (the plugin then logs it missing)."""
    led = ledger.Ledger(root)
    mine = set(led.owned_by(OWNER))
    say(tr('  读取原版界面贴图……', '  Reading the stock UI textures...'))
    try:
        data = build(rootcpk.Game(root))
    except (ValueError, KeyError, OSError, struct.error) as e:
        led.release(OWNER, sorted(mine))
        return [], [f'原版界面贴图读取失败：{type(e).__name__}: {e}']
    if ledger.key(REL) in mine and sha256_file(led.disk(REL)) == sha256(data):
        return [], []
    return [led.put(OWNER, REL, data)], []


def remove(root: str) -> tuple[list[str], list[str]]:
    led = ledger.Ledger(root)
    return led.release(OWNER, sorted(set(led.owned_by(OWNER))), writer=True)


def main(argv: list[str]) -> int:
    """python tools/ui_skin.py OUT_FILE [GAME_DIR]: the file built into OUT_FILE (nothing in the game touched)."""
    root = argv[1] if len(argv) > 1 else rootcpk.DEFAULT_GAME
    data = build(rootcpk.Game(root))
    with open(argv[0], 'wb') as f:
        f.write(data)
    print(argv[0], len(data))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
