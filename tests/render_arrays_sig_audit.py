"""src/render_arrays.cpp against the real EDF.dll read as a file (never loaded): every call of the three appends is one the plugin
redirects (one missed and the game frees an array under a draw again), and each function starts with the bytes it compares. An EDF.dll
path as the argument, else the game gamedir finds; exit 77 (skipped) without one."""
from __future__ import annotations

import os
import re
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
path = sys.argv[1] if len(sys.argv) > 1 and sys.argv[1] else None
if not path:
    try:
        import gamedir
        path = os.path.join(gamedir.find_or_dev(), 'EDF.dll')
    except Exception:
        path = None
if not path or not os.path.isfile(path):
    print('SKIP: no EDF.dll')
    raise SystemExit(77)
import pefile  # noqa: E402

pe = pefile.PE(path, fast_load=True)
img = pe.get_memory_mapped_image()
text = next(s for s in pe.sections if s.Name.rstrip(b'\0') == b'.text')
lo, hi = text.VirtualAddress, text.VirtualAddress + text.Misc_VirtualSize
raw = np.frombuffer(img[lo:hi], np.uint8)
at = np.flatnonzero(raw[:-4] == 0xE8)
to = lo + at + 5 + sum(raw[at + 1 + k].astype(np.int64) << (8 * k) for k in range(4)).astype(np.int32)

checks = failures = 0


def check(ok: bool, what: str) -> None:
    global checks, failures
    checks += 1
    if not ok:
        failures += 1
        print(f'FAIL {what}')


def audit(source: str, hooks: dict[str, str]) -> None:
    with open(os.path.join(ROOT, 'src', source), encoding='utf-8') as f:
        src = f.read()
    for func, calls in hooks.items():
        rva = int(re.search(rf'\b{func}=(0x[0-9A-F]+)', src)[1], 16)
        want = {int(x, 16) for x in re.search(rf'\b{calls}\[\d\]=\{{([^}}]+)\}}', src)[1].split(',')}
        got = {int(x) + lo for x in at[to == rva]}
        check(got == want, f'{func} {rva:#x}: called from {sorted(map(hex, got))}, redirected {sorted(map(hex, want))}')
        sig = bytes(int(x, 16) for x in re.search(rf'\b{func}Sig\[\]=\{{([^}}]+)\}}', src)[1].replace('\n', '').split(','))
        check(img[rva:rva + len(sig)] == sig, f'{func} {rva:#x}: its head is not {func}Sig')


audit('render_arrays.cpp', {'kAddGroup': 'kGroupCalls', 'kAddScale': 'kScaleCalls', 'kAddTurn': 'kTurnCalls'})
# The growths inlined into the renderer's builders: the only ones of a 0x10-byte vector there, the scales' (lea rcx,[rsi+68h]).
with open(os.path.join(ROOT, 'src', 'render_arrays.cpp'), encoding='utf-8') as f:
    own = f.read()
grow, inline = (int(x, 16) for x in re.search(r'kGrowVecs=(\w+),kInlineScaleGrow=(\w+)', own).groups())
for name, first, last in (('0x16EE60', 0x16EE60, 0x16FD20), ('0x1729D0', 0x1729D0, 0x173500)):
    got = {int(x) + lo for x in at[to == grow] if first <= int(x) + lo < last}
    check(got == ({inline} if first <= inline < last else set()), f'{name} grows a 0x10-byte vector at {sorted(map(hex, got))}')
sig = bytes(int(x, 16) for x in re.search(r'kInlineScaleGrowSig\[\]=\{([^}]+)\}', own)[1].split(','))
check(img[inline - 4:inline - 4 + len(sig)] == sig, 'the inlined growth of the scales')
# The ground under what a script creates: every one who asks the game's ray asks the streamed ground too.
audit('streamworld.cpp', {'kSpawnGround': 'kSpawnGroundCalls'})


def head(source: str, func: str) -> None:
    with open(os.path.join(ROOT, 'src', source), encoding='utf-8') as f:
        src = f.read()
    rva = int(re.search(rf'\b{func}=(0x[0-9A-F]+)', src)[1], 16)
    want = bytes(int(x, 16) for x in re.search(rf'\b{func}Sig\[\]=\{{([^}}]+)\}}', src)[1].split(','))
    check(img[rva:rva + len(want)] == want, f'{func} {rva:#x}: its head is not {func}Sig')


# What puts a unit out of a building's place, and the AI's command ring: its size where the manager is made (lea r9,[mgr+0D0h];
# mov r8d,400h; mov edx,2800h before the call of its constructor 0x51B10).
for func in ('kClingPlace', 'kWalkRead', 'kWalkPlace'):
    head('gravity.cpp', func)
head('ai_obstacle.h', 'kRingTake')
made = [int(x) + lo for x in at[to == 0x51B10] if 0xEAE00 <= int(x) + lo < 0xEB400]
check(len(made) == 1 and b'\x41\xB8\x00\x04\x00\x00' in img[made[0] - 40:made[0]] and b'\xBA\x00\x28\x00\x00' in img[made[0] - 40:made[0]],
      f'the AI ring is 0x2800 bytes less 0x400: made at {list(map(hex, made))}')
with open(os.path.join(ROOT, 'src', 'streamworld_props_logic.h'), encoding='utf-8') as f:
    check(f'kRingCells={(0x2800 >> 4) - (0x400 >> 4)},' in f.read(), 'kRingCells is that ring')
print(f'render_arrays_sig_audit: {checks} checks, {failures} failed')
raise SystemExit(1 if failures else 0)
