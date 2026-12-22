"""src/soldier_mass.cpp against the real EDF.dll (docs/stores-re.md 12): the bytes it checks and patches, and what it relies on:
  - HumanBase's constructor hands the cinfo it wrote human_character_control_mass into (+0x34) to the body's creation;
  - 0x58F360's two callers are the only weapon loads of a soldier;
  - the weapon list, the backpack records and the two numbers of a weapon lie where the plugin reads them;
  - a body taken out of the world (boarding) keeps its id, its motion's number and its mass; the motion array's size;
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
ok(callers(const('kMakeBody')) == [0x364153, 0x39C8F2, 0x3ABE5D, 0x3DC0BB, 0x464F46, const('kMakeBodySite')],
   'a HumanBase body is made in one place (the five others are enemies)')


def at(rva: int, want: str) -> None:
    got = line(rva)
    ok(got == want, f'0x{rva:X} {want} (is {got})')


# The list: a vector at human+0x1948 (+8 the data, +0x18 the count); the append of 0x58F360 and the count it reads after.
weapons, count = const('kWeapons'), const('kWeaponCount')
at(0x58F60E, f'lea rdi, [rsi + 0x{weapons - 8:x}]')
at(0x58F6DC, 'mov rcx, qword ptr [rdi + 8]')
at(0x58F6E4, f'mov qword ptr [rdi + 0x{count - weapons + 8:x}], rax')
at(0x58F6E8, 'mov qword ptr [rcx + rdx*8], rbx')
at(0x5A44E6, f'mov rdx, qword ptr [r14 + 0x{weapons:x}]')
at(0x58F732, f'mov ecx, dword ptr [rsi + 0x{count:x}]')
# The backpack records: the array, the count, the stride (shl 5), the first field against the weapon's number.
at(0x58F6EC, f"mov rdi, qword ptr [rsi + 0x{const('kBackpacks'):x}]")
at(0x58F6F3, f"mov rcx, qword ptr [rsi + 0x{const('kBackpackCount'):x}]")
at(0x58F6FD, 'shl r14, 5')
at(0x58F73A, 'cmp dword ptr [rdi], ecx')
ok(const('kBackpackSize') == 1 << 5, 'a backpack record is 0x20 bytes')
# 0x5A3F90's branch without weapons, the only one that empties the lists.
at(0x5A42D3, f'mov qword ptr [r14 + 0x{count:x}], rdi')
at(0x5A42DA, f"mov qword ptr [r14 + 0x{const('kBackpackCount'):x}], rdi")
# A weapon: the magazine (the rounds left start as the same number), the round's damage as loaded and as a charge rewrites it.
at(0x685F84, f"mov dword ptr [r13 + 0x{const('kWeaponRounds'):x}], eax")
at(0x685F8B, 'mov dword ptr [r13 + 0xbe8], eax')
at(0x68D6EC, f"movss dword ptr [rsi + 0x{const('kWeaponRoundDamage'):x}], xmm0")
at(0x696899, f"movss dword ptr [rdi + 0x{const('kWeaponRoundDamage'):x}], xmm0")
# The motion manager at world+0x168: its array and the size the game itself checks a motion's number against.
free = lines(0xDA90F0, 0xDA91C0)
ok(any(t.startswith('lea') and t.endswith('+ 0x150]') for t in free), 'the motion manager is at world+0x168 (the write interface +0x150)')
at(0xE48093, f"cmp edx, dword ptr [rcx + 0x{const('kWorldMotionCount') - 0x168:x}]")
at(0xE4809C, f"mov rax, qword ptr [rcx + 0x{const('kWorldMotions') - 0x168:x}]")
# Boarding: the body out of the world by slot 16, which writes nothing of the body but the in-world byte and dirty marks.
ok(target(0x57AE3D) == 0x11B97F0 and target(0x11B97F0) == 0x11AF9D0, 'boarding takes the body out of the world')
at(0x11AFA00, 'jmp qword ptr [rax + 0x80]')
fields = {f'+ 0x{o:x}]' for o in (const('kNativeId'), 0x54, 0x58, const('kNativeMotion'), 0x84, 0x88)}
gone = [t for t in lines(0xDAE1B0, 0xDAEBE0) if t.split(' ')[0] in ('mov', 'or', 'and', 'xor', 'add', 'sub')
        and any(t.split(',')[0].endswith(f) for f in fields) and '[rsp' not in t.split(',')[0] and '[rbp' not in t.split(',')[0]]
ok(gone == ['or word ptr [rbx + 0x58], di', 'mov byte ptr [rbx + 0x88], 0', 'or word ptr [rbx + 0x58], 1',
            'or word ptr [rbx + 0x58], di', 'or word ptr [rbx + 0x58], di'],
   f'the removal leaves the id and the motion number: {gone}')

copied = list(md.disasm(img[const('kAddWeapon'):const('kAddWeapon') + const('kAddWeaponCopied')], 0))
ok(sum(i.size for i in copied) == const('kAddWeaponCopied') and all('rip' not in i.op_str for i in copied),
   'the copied opening is whole instructions, none by its place')

table = const('kWriteVtable')
slot = lambda n: struct.unpack_from('<Q', img, table + 8 * n)[0] - base  # noqa: E731
ok(slot(16) == 0xDAE1B0 and slot(12) == 0xDA8B00, 'the write table: removal 16, destruction 12')
ok(slot(31) == const('kSetMassWrite') and slot(52) == 0xDADAB0, 'the write table: SetMass 31, the motion rebuild 52')
write = lines(const('kSetMassWrite'), const('kSetMassWrite') + 0xD0)
ok(any('0x1a0]' in t and t.startswith('call') for t in write) and any(t.startswith('cmp') and t.endswith(', 2') for t in write),
   'SetMass rebuilds the motion (slot 52) unless the mode is 2')
print(f'soldier_mass_native_audit: {checks} checks')
