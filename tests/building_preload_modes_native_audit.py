"""Read-only audit: which draw group a building body's record is filed in, and which group every later lookup reads,
against the MAPO mode phases the plugin writes through Preload_Structure's ctor (src/building_structure_runtime.cpp
ApplyPreloadModes / PreloadBodyModes / PreloadBuildRecords / PreloadRegisterGroups, src/building_parts.h
PreloadMode).

The crash (2026-12-07, #114-#116; RM015 NW_DANTI01 placement 13): EDF.dll+0x170B62 reading 0x24 on the first hit of a
building, right after 「BUILDING record=13/221: a part has no draw slot」. Pinned:
  - the ctor 0x157580 builds the records at 0x15797A (0x156E40 -> 0x158D40), and 0x158D40 files each body's mesh in the
    pending list its MAPO descriptor's byte 0 names (1: ctx[2], 3: ctx[3], else ctx[4]); the ctor turns ctx[4] into the
    +0xC0 group, ctx[2] into +0x240, ctx[3] into +0x180 (0x16E0B0 x3);
  - 0x157B70 (0x157B99) picks each body's collision layer from the same byte (#113: authored, not the split mode);
  - 0x1594E0, the lookup of the body hit 0x142E70 and the releases, reads the byte again when it runs: 1 +0x240,
    3 +0x180, else +0xC0, and nothing in the ctor calls it;
  - every exit of the ctor registers the groups at 0x158797 (0x10A830, rdx = preload+0xC0), after 0x157B99.
So the byte must equal the records' mode again from 0x158797 on: left authored, an authored type 1 body filed in +0xC0
is looked up in the empty +0x240 group (a null +0x78 draw array) on the first hit.

No game process, no game writes: EDF.dll is only read as a file. Usage: python tests/building_preload_modes_native_audit.py
[EDF.dll]. Without an argument the game is looked up (pylib/gamedir.py); no supported EDF.dll: SKIP (77).
"""
from pathlib import Path
import re
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
if not __debug__:
    raise RuntimeError('Run without -O: contract assertions must execute')

import gamedir  # noqa: E402

dll = Path(sys.argv[1]) if len(sys.argv) > 1 and sys.argv[1] else None
if dll is None or not dll.is_file():
    game = gamedir.find()
    dll = Path(game) / 'EDF.dll' if game else None
if dll is None or not dll.is_file():
    print('SKIP: no EDF.dll')
    raise SystemExit(77)
import pefile  # noqa: E402

pe = pefile.PE(str(dll), fast_load=True)
if pe.FILE_HEADER.TimeDateStamp != 0x678CCB46:
    print('SKIP: not the supported EDF.dll')
    raise SystemExit(77)
pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_EXCEPTION']])
FUNCS = {e.struct.BeginAddress: e.struct.EndAddress for e in pe.DIRECTORY_ENTRY_EXCEPTION}


def data(at: int, n: int) -> bytes:
    return pe.get_data(at, n)


def call_at(at: int) -> int:
    code = data(at, 5)
    assert code[0] == 0xE8, hex(at)
    return at + 5 + struct.unpack_from('<i', code, 1)[0]


def calls(begin: int, end: int) -> dict[int, int]:
    """Every rel32 call site in [begin, end) and its target (a byte scan: only targets that start a function count)."""
    code = data(begin, end - begin)
    out = {}
    for i in range(len(code) - 4):
        if code[i] == 0xE8:
            t = begin + i + 5 + struct.unpack_from('<i', code, i + 1)[0]
            if t in FUNCS:
                out[begin + i] = t
    return out


CTOR, LOOKUP, PARTITION, RECORDS = 0x157580, 0x1594E0, 0x158D40, 0x156E40
assert FUNCS.get(CTOR) == 0x1589E3, 'Preload_Structure ctor range'

# --- The ctor: the plugin's three call sites, in this order
assert call_at(0x157686) == 0x151460, 'kRecords: before the records are counted'
assert call_at(0x15797A) == RECORDS, 'kLayers: right after the records are built'
assert data(0x157B99, 6) == bytes.fromhex('0fb611' '83ea02'), '0x157B70 reads the byte for the collision layer'
assert data(0x157B9F, 9) == bytes.fromhex('7405' '83fa01' '7502' 'b301'), 'type 2 or 3: layer 20 (bl=1)'
assert call_at(0x158797) == 0x10A830, 'kBuilt: the +0xC0 group registered'
assert data(0x158779, 30) == bytes.fromhex('488b0d10a2f501' '4881c1e8010000' '0fb65c2441' '440fb6c3' '498d95c0000000'), \
    'rcx = [0x20B2990]+0x1E8, rdx = preload+0xC0 (PreloadRegisterGroups recovers the preload from it)'
assert 0x157686 < 0x15797A < 0x157B99 < 0x158797
# the exits: the length_error stubs end at 0x158726; the fall-through to 0x158797 frees one string and nothing else
assert data(0x158726, 10) == bytes.fromhex('4d8dbd80010000' '4533f6'), 'the common exit 0x158726'
tail = calls(0x158726, 0x158797)
assert set(tail.values()) <= {0x12D85EC}, {hex(k): hex(v) for k, v in tail.items()}
ctor_calls = calls(CTOR, FUNCS[CTOR])
assert LOOKUP not in ctor_calls.values(), 'the ctor looks no body up: kLayers is invisible to 0x1594E0'

# --- The records: 0x156E40 -> 0x158D40 files the mesh by the byte
assert PARTITION in calls(RECORDS, FUNCS[RECORDS]).values(), '0x156E40 partitions through 0x158D40'
assert data(0x158F0A, 0x21) == bytes.fromhex('0fb60f' '83e901' '488b5608' '7411' '83f902' '7406' '488b4e20' 'eb0a'
                                             '488b4e18' 'eb04' '488b4e10'), '1: ctx[2], 3: ctx[3], else ctx[4]'
assert call_at(0x158F2B) == 0x170040, 'into the pending list'
# the ctx the ctor hands 0x156E40 at [rbp+0xE0]: ctx[2] [rbp+0x60], ctx[3] [rbp+0x48], ctx[4] [rbp+0x30]
assert data(0x157943, 33) == bytes.fromhex('488d4560' '488985f0000000' '488d4548' '488985f8000000' '488d4530'
                                           '48898500010000')
assert data(0x15796F, 7) == bytes.fromhex('488d95e0000000')
# the lists become the groups: [rbp+0x30] -> +0xC0, [rbp+0x60] -> +0x240, [rbp+0x48] -> r15 (+0x180)
assert data(0x1579FA, 11) == bytes.fromhex('4c8d4530' '498d95c0000000') and call_at(0x157A0C) == 0x16E0B0
assert data(0x157A30, 11) == bytes.fromhex('4c8d4560' '498d9540020000') and call_at(0x157A42) == 0x16E0B0
assert data(0x157A9E, 7) == bytes.fromhex('4c8d4548' '498bd7') and call_at(0x157AAC) == 0x16E0B0
r15 = [m.start() for m in re.finditer(re.escape(bytes.fromhex('4d8dbd80010000')), data(CTOR, 0x157A9E - CTOR))]
assert r15, 'r15 = preload+0x180 before 0x157A9E'

# --- The lookup: the byte as it reads now
assert data(LOOKUP, 0x3C) == bytes.fromhex(
    '488b8210010000' '4c8bc1' '4885c0' '7508' '488d81c0000000' 'c3'
    '0fb608' '83e901' '7415' '83f902' '7408' '498d80c0000000' 'c3' '498d8080010000' 'c3' '498d8040020000' 'c3'), \
    'rec+0x110 null: +0xC0; byte 1: +0x240; 3: +0x180; else +0xC0'
# The collapse (slot 14) ends with the root's release. A split building's root has no body and 0x1432E0 lets nothing go of such a record,
# so what the hit did not meet would stand on: RootCollapse, in its place, lets it go (src/building_split_whole.h).
assert data(0x14364D, 7) == bytes.fromhex('4c8b8300030000') and call_at(0x143664) == 0x1432E0, 'slot 14: the root, preload+0x300'
assert call_at(0x143325) == 0x17E7A0 and data(0x17E7A0, 15) == bytes.fromhex('488b8998000000' '4885c9' '7503' '32c0' 'c3'), \
    'a record without a body (+0x98) is not let go'
runtime = (ROOT / 'src/building_structure_runtime.cpp').read_text(encoding='utf-8')
assert 'RedirectCall(image+0x143664,image+kRelease,reinterpret_cast<void*>(&RootCollapse)' in runtime
assert data(0x142F11, 5)[0] == 0xE8 and call_at(0x142F11) == 0x170B50, 'the body hit reads the slot (0x170B62)'

# A retry builds a new MapObject from the map's Preload. The cinfo holds the borrowed
# pointer at +0x60 and its map index at +0x58. Only the map's placement call is tapped;
# the streamed object factory must not pass through this hook.
assert call_at(0x122561) == 0x11A3F0 and call_at(0x11AB01) == 0x125AF0
assert data(0x125B47, 7) == bytes.fromhex('48895e50 897e58'), 'cinfo +0x50 entry, +0x58 index'
assert data(0x11AB2B, 18) == bytes.fromhex('488b45a8 488985f0020000 4c8d8d90020000'), 'cinfo +0x60 Preload'
assert call_at(0x11AB4D) == 0x111C50 and call_at(0x111CAC) == 0x141A40
assert data(0x111E11, 3) == bytes.fromhex('488bc7'), 'factory returns the weak result'
assert data(0x11B653, 14) == bytes.fromhex('488b4da8 4885c9 7405 488b01 ff10'), 'slot 0 after factory'
assert call_at(0x15933A) == 0x17DD40 and call_at(0x15939A) == 0x17DF70
assert call_at(0x1593BE) == call_at(0x1593CA) == 0x170020
assert data(0x1593E0, 1) == b'\xe9' and 0x1593E5 + struct.unpack('<i', data(0x1593E1, 4))[0] == 0x170020
assert call_at(0x16E18F) == 0x1729D0 and data(0x172C07, 6) == bytes.fromhex('6641834f2401'), 'item starts shown'
assert call_at(0x14371F) == 0x171E30 and data(0x143713, 3) == bytes.fromhex('4533c0'), 'broken items hidden'
assert data(0x171E47, 7) == bytes.fromhex('66834cd02401c3'), 'show sets only bit zero'
assert data(0x1719BE, 4) == bytes.fromhex('f6432401'), 'draw tests item +0x24 bit zero'

# Establish why a radius-2 area hit can carry bit 1 (0x02) alone, and check the independent
# writers before drawing conclusions about an observed source. Static game data only.
assert data(0x2320FF, 4) == bytes.fromhex('6683c802')
threshold = 0x23210A + struct.unpack('<i', data(0x232106, 4))[0]
assert struct.unpack('<f', data(threshold, 4))[0] == 3.0
assert data(0x232111, 6) == bytes.fromhex('720b6683c801')
for address, field, flags in ((0x4A8060, 0xF90, 2), (0x44A373, 0x1480, 4), (0x556EFD, 0xC0, 0x21)):
    assert data(address, 1) == b'\xb8' and struct.unpack('<I', data(address + 1, 4))[0] == flags
    assert data(address + 5, 2) == b'\x66\x89' and struct.unpack('<I', data(address + 8, 4))[0] == field
assert data(0x32D8FC, 2) == bytes.fromhex('33ff') and data(0x32D967, 7) == bytes.fromhex('6689bb900a0000')
for first, second, offset in ((0x367B6F, 0x367BD2, 0xC0), (0x3A457C, 0x3A45EF, 0x90)):
    assert data(first, 2) == bytes.fromhex('33f6')
    assert data(first + 2, 4) == data(second, 4) == bytes([0x66, 0x89, 0x75, offset])
assert call_at(0x5433AD) == call_at(0x6C7FBA) == 0x114210
assert data(0x114299, 8) == bytes.fromhex('0fb7426066894160')
for address in (0x4F5714, 0x4F9D6E):
    assert struct.unpack('<I', data(address + 1, 4))[0] == 8

# The request passes the same copied init and transform to the delayed construction path.
assert call_at(0x118D79) == 0x13C5D0 and call_at(0x1236B3) == 0x112010
assert data(0x1236A4, 8) == bytes.fromhex('498d5020' '4d8b4060')
assert call_at(0x112021) == 0x1112F0 and call_at(0x11134C) == 0x12C2C0
assert call_at(0x12CC9D) == 0x11B1760 and call_at(0x12CCFB) == 0x11B18F0
assert data(0x11B15D3, 4) == bytes.fromhex('4883c030')

# --- The plugin
rt = (ROOT / 'src' / 'building_structure_runtime.cpp').read_text(encoding='utf-8')
for at, target, hook in ((0x157686, 0x151460, 'PreloadBodyModes'), (0x15797A, 0x156e40, 'PreloadBuildRecords'),
                         (0x158797, 0x10a830, 'PreloadRegisterGroups')):
    assert re.search(rf'RedirectCall\(image\+{at:#x},image\+{target:#x},reinterpret_cast<void\*>\(&{hook}\)',
                     rt, re.I), hook
for hook, phase in (('PreloadBodyModes', 'kRecords'), ('PreloadBuildRecords', 'kLayers'),
                    ('PreloadRegisterGroups', 'kBuilt')):
    body = re.search(rf'__fastcall {hook}\(.*?\n\}}', rt, re.S).group(0)
    assert f'PreloadPhase::{phase}' in body, hook
data_h = (ROOT / 'src' / 'building_parts.h').read_text(encoding='utf-8')
assert re.search(r'return phase==PreloadPhase::kLayers \? authored : BodyMode\(authored,separate\);', data_h)
print('building preload audit: records filed by the byte at 0x158D40 (1 +0x240, 3 +0x180, else +0xC0), layers read '
      'it at 0x157B99, every exit registers at 0x158797, lookups 0x1594E0 read it live; plugin restores the body mode '
      'at 0x158797: OK')
