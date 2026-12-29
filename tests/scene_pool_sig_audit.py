"""The premises src/scene_pool.cpp (the xgs job pool's dispatch / join entries taken over, docs/re/scene-pool-re.md) rests
on, checked against the real EDF.dll read as a file (never loaded). The constants come from src/scene_pool.cpp by name:
  - kProtocol: the four code ranges' FNV-1a 64 (dispatch 0x65E90, join 0x65F10, the two range loops), the same check
    the install makes;
  - kHead: the 5 bytes both entries start with (the instruction the entry jump replaces and the trampoline replays);
  - the pairing: every call to the dispatch is followed, after a single `lea rcx,[reg+disp]` reloading the same pool,
    by a call to the join, 17 pairs in all and no other call / jump to either. HookJoin routes a join by the batch its
    own thread dispatched just before; this is what makes that sound. Each pair's bytes from its pool set-up to the
    join are pinned (FNV-1a 64), and the pool the reload names is checked to be the one the dispatch was given.
An EDF.dll path as the argument, else the game gamedir finds; exit 77 (skipped) without one."""
from __future__ import annotations

import os
import re
import struct
import sys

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
if pe.FILE_HEADER.TimeDateStamp != 0x678CCB46:
    print(f'SKIP: EDF.dll {pe.FILE_HEADER.TimeDateStamp:#x} is not the one the signatures are for')
    raise SystemExit(77)
img = pe.get_memory_mapped_image()
text = next(s for s in pe.sections if s.Name.rstrip(b'\0') == b'.text')
src = open(os.path.join(ROOT, 'src', 'scene_pool.cpp'), encoding='utf-8').read()
checks = 0


def check(ok: object, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


def fnv(b: int, e: int) -> int:
    h = 14695981039346656037
    for x in img[b:e]:
        h = ((h ^ x) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


consts = {m[0]: int(m[1], 0) for m in re.findall(r'\b(k\w+)=(0x[0-9A-Fa-f]+|\d+)\b', src)}
DISPATCH, JOIN = consts['kDispatch'], consts['kJoin']
check((DISPATCH, JOIN) == (0x65E90, 0x65F10), 'kDispatch / kJoin')
check({consts['kSceneLoop'], consts['kAnimLoop']} == {0x118FC00, 0x116F610}, 'the two range loops')

# kProtocol: the install's fingerprints
ranges = re.findall(r'\{(0x[0-9A-Fa-f]+),(0x[0-9A-Fa-f]+),(0x[0-9A-Fa-f]+)ull\}', src)
check(len(ranges) == 4, f'{len(ranges)} code ranges in kProtocol')
for b, e, h in ranges:
    check(fnv(int(b, 16), int(e, 16)) == int(h, 16), f'fingerprint EDF+{b}..{e}')
covered = {int(b, 16) for b, _, _ in ranges}
check({DISPATCH, JOIN, consts['kSceneLoop'], consts['kAnimLoop']} <= covered, 'kProtocol covers both entries and both loops')

# kHead: both entries start with it, one whole instruction (mov [rsp+8],rbx), nothing jumps into its middle
head = bytes(int(x, 16) for x in re.search(r'kHead\[5\]\{([^}]*)\}', src).group(1).split(','))
check(head == bytes.fromhex('48895c2408'), 'kHead is mov [rsp+8],rbx')
for entry in (DISPATCH, JOIN):
    check(img[entry:entry + 5] == head, f'EDF+{entry:#x} starts with kHead')

# every rel32 call / jump in .text to the two entries
lo, hi = text.VirtualAddress, text.VirtualAddress + text.Misc_VirtualSize
calls: dict[int, list[int]] = {DISPATCH: [], JOIN: []}
for op in (0xE8, 0xE9):
    at = img.find(bytes([op]), lo, hi)
    while at != -1 and at + 5 <= hi:
        t = at + 5 + struct.unpack_from('<i', img, at + 1)[0]
        if t in calls:
            check(op == 0xE8, f'EDF+{at:#x} jumps (not calls) to EDF+{t:#x}')
            calls[t].append(at)
        at = img.find(bytes([op]), at + 1, hi)
check(len(calls[DISPATCH]) == 17 and len(calls[JOIN]) == 17,
      f'{len(calls[DISPATCH])} dispatch / {len(calls[JOIN])} join calls (17 each)')

# The pairs: (dispatch call, where the pool pointer is set up for it, FNV-1a 64 of [set-up, join call + 5)).
# Fourteen set rcx with the same lea the reload repeats; 0x116F67E and 0x11970CD set it with `add rcx,disp` from the
# function's own argument, kept in rsi / rdi (mov rsi,rcx at 0x116F65A, mov rdi,rcx at 0x11970AF), and reload it with
# lea rcx,[rsi/rdi+disp]: the same address.
PAIRS = (
    (0x10EBF3, 0x10EBEF, 0xB0721E545B124F39),
    (0x116F67E, 0x116F65A, 0x3F268A37C376C01E),
    (0x1193689, 0x1193682, 0x84CFEC963D67C4C9),
    (0x1193769, 0x1193762, 0xCB1AD660E3691761),
    (0x1193849, 0x1193842, 0xE0495104986D44B5),
    (0x1193926, 0x119391F, 0x36613251597A1EF5),
    (0x1193A06, 0x11939FF, 0x1B5A3FEE8BB0EDB1),
    (0x1193B29, 0x1193B22, 0xAF750CD287B88419),
    (0x1193C09, 0x1193C02, 0x8250150F79EBCD65),
    (0x1193CE9, 0x1193CE2, 0x5810DB8F3F9E2E14),
    (0x1193DC9, 0x1193DC2, 0xC9700DA9F718E792),
    (0x11970CD, 0x11970AF, 0x9D6F782195329315),
    (0x1199174, 0x1199170, 0x998770C445ABE502),
    (0x119929D, 0x1199299, 0xB9006D55729A574B),
    (0x1199499, 0x1199495, 0x2E789E5CDE5EA60F),
    (0x1199633, 0x119962F, 0xB197F386B75EE43E),
    (0x11996D3, 0x11996CF, 0x838E459A624114D9),
)
check(sorted(d for d, _, _ in PAIRS) == sorted(calls[DISPATCH]), 'the pair table is every dispatch call')
joins = set(calls[JOIN])
for dispatch, setup, want in PAIRS:
    gap = img[dispatch + 5:dispatch + 12]
    # lea rcx,[reg+disp8] (4 bytes) or [reg+disp32] (7 bytes): REX.W(B) 8D, ModRM reg = rcx
    check(gap[0] in (0x48, 0x49) and gap[1] == 0x8D and (gap[2] >> 3) & 7 == 1 and gap[2] >> 6 in (1, 2),
          f'EDF+{dispatch + 5:#x} is a lea rcx,[reg+disp]')
    n = 4 if gap[2] >> 6 == 1 else 7
    join = dispatch + 5 + n
    check(join in joins, f'the dispatch at EDF+{dispatch:#x} is followed by the join (EDF+{join:#x})')
    reload = bytes(img[dispatch + 5:join])
    if dispatch in (0x116F67E, 0x11970CD):
        reg = {0x116F67E: 0xF1, 0x11970CD: 0xF9}[dispatch]   # mov rsi,rcx / mov rdi,rcx
        check(img[setup:setup + 3] == bytes([0x48, 0x8B, reg]), f'EDF+{setup:#x} keeps the argument')
        disp = reload[3]
        add = bytes([0x48, 0x83, 0xC1, disp])
        check(img.find(add, setup, dispatch) != -1, f'the dispatch at EDF+{dispatch:#x} gets the same rcx + {disp:#x}')
        check(reload[2] & 7 == {0xF1: 6, 0xF9: 7}[reg], f'the reload at EDF+{dispatch + 5:#x} is from the kept register')
    else:
        check(bytes(img[setup:setup + n]) == reload, f'the pool set up at EDF+{setup:#x} is the one reloaded')
    got = fnv(setup, join + 5)
    check(got == want, f'pair EDF+{dispatch:#x} bytes changed (fnv {got:#x})')
print(f'scene pool signatures: {checks} checks passed')
