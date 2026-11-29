"""The online room's mission pack switch (src/room_pack.cpp, docs/pack-switch-re.md §7) against the real game, read as a
file (EDF.dll never loaded, the game never touched):

  - every signature array InstallRoomPack compares is the bytes at its address(es), each array in a Sig table;
  - kRoomFilterSlot / kSettingFilterSlot are slot 2 of the std::function vtables of HUiRoom::OnRequest_DLCSelect's and
    HUiRoomSetting::OnRequest_DLC's mode filters (RTTI) and hold kRoomFilter / kSettingFilter;
  - the follow (HUiRoom::OnUpdate): +0x948 / +0x94C, GameStatus kGameStatus +kCurrentMode, and the call at kFollowCall
    is 0x9542B0 (the mode switch); the follow's own input check (kFollowInputCall) is a call to GetInput kGetInput
    inside the block before it, and OnUpdate reads +0x948 only there (0x901100, called before it, rewrites +0x948 every
    frame: why room_pack.cpp redirects that call rather than clearing the flag);
  - HUiRoom's OnUpdate / deleting destructor slots (kRoomUpdateSlot / kRoomGoneSlot) are slots 1 and 5 of HUiRoom's
    vtable (RTTI) and hold kRoomUpdate / the stock destructor;
  - the stock exit (OnRequest_Exit's Yes): kSetExitCode, kCloseScreen, L"CLOSE_TRANSITION" (kCloseTransition) and a
    tail jump to kTransition, in that order.

An EDF.dll path as the argument, else the game gamedir finds; exit 77 (skipped) without one."""
from __future__ import annotations

import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'pylib'))
sys.path.insert(0, os.path.join(ROOT, 'tools'))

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
base = pe.OPTIONAL_HEADER.ImageBase
checks = 0


def check(ok: bool, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


def qword(rva: int) -> int:
    return struct.unpack_from('<Q', img, rva)[0]


def rip(at: int, size: int) -> int:
    return at + size + struct.unpack_from('<i', img, at + size - 4)[0]


def rtti_name(vtable: int) -> str:
    col = qword(vtable - 8) - base
    check(struct.unpack_from('<I', img, col)[0] == 1, f'{vtable:#x}: an x64 CompleteObjectLocator')
    td = struct.unpack_from('<I', img, col + 0xC)[0]
    end = img.index(b'\0', td + 0x10)
    return img[td + 0x10:end].decode('ascii')


with open(os.path.join(ROOT, 'src', 'room_pack.cpp'), encoding='utf-8') as f:
    text = f.read()
k = {m[0]: int(m[1], 16) for m in re.findall(r'\b(k\w+)=(0x[0-9A-Fa-f]+)\b', text)}
slots = {m[0]: (int(m[1], 16), int(m[2])) for m in re.findall(r'\b(k\w+Slot)=(0x[0-9A-Fa-f]+)\+(\d+)\*8\b', text)}
arrays = {name: bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})', body))
          for name, body in re.findall(r'const unsigned char (k\w+Sig)\[\]=\{([^}]*)\};', text, re.S)}
uses = re.findall(r'\{(k\w+),(k\w+Sig),sizeof\(\2\)\}', text)
check(len(uses) >= len(arrays) and sorted(set(n for _, n in uses)) == sorted(arrays),
      f'every signature array is compared somewhere: {sorted(arrays)} {uses}')
check(len(set(uses)) == len(uses), f'no comparison twice: {uses}')
for rva_name, name in uses:
    rva = k[rva_name]
    want = arrays[name]
    check(img[rva:rva + len(want)] == want, f'{name} at {rva_name} {rva:#x}: {img[rva:rva + len(want)].hex(" ")} != {want.hex(" ")}')

# The pack list's filters: slot 2 of each lambda's std::function vtable.
filters = {'kRoomFilterSlot': ('OnRequest_DLCSelect@HUiRoom@ui@@', 'kRoomFilter'),
           'kSettingFilterSlot': ('OnRequest_DLC@HUiRoomSetting@ui@@', 'kSettingFilter')}
check(sorted(slots) == sorted(filters), f'the slots chained: {slots}')
for slot, (owner, target) in filters.items():
    vtable, index = slots[slot]
    name = rtti_name(vtable)
    check(name.startswith('.?AV?$_Func_impl_no_alloc@V<lambda_1>@') and f'??{owner}' in name and
          name.endswith('@_NPEBVMode@GameDataMgr@@AEA_NAEA_N@std@@'),
          f'{vtable:#x}: the bool(const Mode*, bool&, bool&) lambda of {owner} ({name})')
    check(index == 2, f'{slot}: _Do_call is slot 2')
    check(qword(vtable + index * 8) - base == k[target], f'{slot} holds {qword(vtable + index * 8) - base:#x}, not {target}')

# The follow: the lobby's content against GameStatus's current mode, then the mode switch.
follow = k['kFollow']
check(struct.unpack_from('<I', img, follow + 2)[0] == k['kLobbyRead'], 'cmp byte [rdi+kLobbyRead],0')
check(rip(follow + 13, 7) == k['kGameStatus'], 'mov rax,[kGameStatus]')
check(struct.unpack_from('<I', img, follow + 23)[0] == k['kCurrentMode'], 'mov rcx,[rax+kCurrentMode]')
check(img[follow + 34] == k['kModeContent'], 'the mode\'s content id at its virtual base +0x74')
check(struct.unpack_from('<I', img, k['kFollowCall'] + 3)[0] == k['kLobbyContent'], 'r8d = [rdi+kLobbyContent]')
check(rip(k['kFollowCall'] + 12, 5) == 0x9542B0, 'the follow calls 0x9542B0 (the mode switch)')
check(follow < k['kFollowCall'] < follow + 0x122, 'the call is inside the guarded block')
fic = k['kFollowInputCall']
check(img[fic] == 0xE8 and rip(fic, 5) == k['kGetInput'], f'the follow input check {fic:#x} calls GetInput {k["kGetInput"]:#x}')
check(k['kFollowInput'] < fic < k['kFollowCall'] and follow < fic, 'the input check sits in the block, before the mode switch')
check(img[fic + 5:fic + 10] == bytes.fromhex('4885c07430'), 'a null input skips the switch (test rax,rax; je)')
# OnUpdate's uses of +0x948 (any disp32 0x948 in its .pdata range 0x8FDFE0..0x8FFC33): only the follow's own cmp.
update = k['kRoomUpdate']
reads = [at - 2 for at in range(update, 0x8FFC33) if struct.unpack_from('<I', img, at)[0] == k['kLobbyRead']]
check(reads == [follow], f'OnUpdate reads +0x948 only at the follow: {[hex(r) for r in reads]}')
check(img[0x8FE240] == 0xE8 and rip(0x8FE240, 5) == 0x901100, 'OnUpdate calls 0x901100 (the lobby read) before the follow')
# HUiRoom's vtable: OnUpdate slot 1, deleting destructor slot 5.
room_vtable = 0x180AC40
check(rtti_name(room_vtable) == '.?AVHUiRoom@ui@@', f'{room_vtable:#x} is the HUiRoom vtable ({rtti_name(room_vtable)})')
check(k['kRoomUpdateSlot'] == room_vtable + 1 * 8 and qword(k['kRoomUpdateSlot']) - base == update, 'kRoomUpdateSlot: OnUpdate 0x8FDFE0')
check(k['kRoomGoneSlot'] == room_vtable + 5 * 8 and qword(k['kRoomGoneSlot']) - base == 0x8F7510, 'kRoomGoneSlot: the deleting destructor 0x8F7510')

# The stock exit.
yes = k['kExitYes']
calls = [rip(at, 5) for at in range(yes, yes + 0x40) if img[at] == 0xE8]
check(calls[:2] == [k['kSetExitCode'], k['kCloseScreen']], f'the Yes calls 0x7E3180 then 0x7E2EB0: {[hex(c) for c in calls]}')
check(struct.unpack_from('<I', img, yes + 25)[0] == k['kLeaving'], 'mov byte [rax+kLeaving],1')
lea = yes + len(arrays['kExitYesSig']) - 7
check(rip(lea, 7) == k['kCloseTransition'], 'lea rdx,L"CLOSE_TRANSITION"')
check(img[lea + 7:lea + 12] == bytes.fromhex('4883c4205b') and img[lea + 12] == 0xE9 and rip(lea + 12, 5) == k['kTransition'],
      'then a tail jump to 0x84B950')
s = k['kCloseTransition']
check(img[s:s + 34] == 'CLOSE_TRANSITION\0'.encode('utf-16-le'), 'the string')
check(rip(k['kSetExitCode'] + 4, 6) == 0x20B39D8, '0x7E3180 writes the exit code GetUiExitCode reads (0x20B39D8)')
print(f'room_pack_native: {checks} checks OK')
