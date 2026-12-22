"""src/soldier_mass.cpp against the real EDF.dll (docs/stores-re.md 12): the bytes it checks and patches, and what it relies on:
  - HumanBase's constructor hands the cinfo it wrote human_character_control_mass into (+0x34) to the body's creation;
  - 0x58F360's two callers are the only weapon loads of a soldier;
  - SetMass goes through the write table's slot 31, which rewrites the motion through slot 52 unless the mode is 2.
"""
from pathlib import Path
import re
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
if not __debug__:
    raise RuntimeError('Run without -O: contract assertions must execute')

dll = Path(sys.argv[1]) if len(sys.argv) > 1 and sys.argv[1] else None
if dll is None or not dll.is_file():
    print('SKIP: pass an existing supported EDF.dll (EDF6_NATIVE_DLL)')
    raise SystemExit(77)

import capstone  # noqa: E402
import pefile  # noqa: E402

pe = pefile.PE(str(dll), fast_load=True)
if pe.FILE_HEADER.TimeDateStamp != 0x678CCB46:
    print(f'SKIP: {dll} is not the supported Steam EDF.dll')
    raise SystemExit(77)
img = pe.get_memory_mapped_image()
base = pe.OPTIONAL_HEADER.ImageBase
text = [s for s in pe.sections if s.Name.startswith(b'.text')][0]
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
src = (ROOT / 'src' / 'soldier_mass.cpp').read_text(encoding='utf-8')
checks = 0


def ok(cond: bool, what: str) -> None:
    global checks
    assert cond, what
    checks += 1
    print('PASS', what)


def const(name: str) -> int:
    m = re.search(r'\b' + name + r'=(0x[0-9A-Fa-f]+|\d+)', src)
    assert m, name
    return int(m.group(1), 0)


def code(name: str) -> bytes:
    m = re.search(name + r'\[\]=\{(.*?)\};', src, re.S)
    assert m, name
    return bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})\b', m.group(1)))


def line(at: int) -> str:
    i = next(md.disasm(img[at:at + 16], at))
    return f'{i.mnemonic} {i.op_str}'.strip()


def lines(at: int, end: int) -> list[str]:
    return [f'{i.mnemonic} {i.op_str}'.strip() for i in md.disasm(img[at:end], at)]


def target(site: int) -> int:
    return site + 5 + struct.unpack_from('<i', img, site + 1)[0]


def callers(rva: int) -> list[int]:
    start, end, out = text.VirtualAddress, text.VirtualAddress + text.Misc_VirtualSize, []
    at = img.find(b'\xE8', start, end)
    while at != -1:
        if at + 5 <= end and target(at) == rva:
            out.append(at)
        at = img.find(b'\xE8', at + 1, end)
    return out


for rva, sig in (('kMakeBodyCtx', 'kMakeBodyCode'), ('kAddWeapon', 'kAddWeaponCode'), ('kSetMass', 'kSetMassCode')):
    at, want = const(rva), code(sig)
    ok(len(want) >= 14 and img[at:at + len(want)] == want, f'{sig} is the code at 0x{at:X}')
ok(target(const('kMakeBodySite')) == const('kMakeBody'), 'the body creation call')
ctor = lines(0x56ADF5, const('kMakeBodySite'))
ok('movss dword ptr [rbp + 0x2f4], xmm0' in ctor and const('kCinfoMass') == 0x2F4 - 0x2C0,
   'the mass goes into the cinfo (rbp+0x2C0) at +0x34')
ok(callers(const('kAddWeapon')) == [0x5944A9, 0x5A4484], 'every weapon of a soldier is made by 0x58F360: the NPCs and the players')
copied = list(md.disasm(img[const('kAddWeapon'):const('kAddWeapon') + const('kAddWeaponCopied')], 0))
ok(sum(i.size for i in copied) == const('kAddWeaponCopied') and all('rip' not in i.op_str for i in copied),
   'the copied opening is whole instructions, none by its place')

table = const('kWriteVtable')
slot = lambda n: struct.unpack_from('<Q', img, table + 8 * n)[0] - base  # noqa: E731
ok(slot(31) == const('kSetMassWrite') and slot(52) == 0xDADAB0, 'the write table: SetMass 31, the motion rebuild 52')
write = lines(const('kSetMassWrite'), const('kSetMassWrite') + 0xD0)
ok(any('0x1a0]' in t and t.startswith('call') for t in write) and any(t.startswith('cmp') and t.endswith(', 2') for t in write),
   'SetMass rebuilds the motion (slot 52) unless the mode is 2')
print(f'soldier_mass_native_audit: {checks} checks')
