"""Read the supported EDF.dll and prove the script preload hook's anchors (src/script_preload.cpp): the AngelScript
Preload binding is the function the registration names (0x1E6C54 lea of 0x1B87E0, "void Preload(const string & in,
int )"), both signatures the hook checks at install match the file, both chained branches (the AngelScript stub's tail
jmp, the BVM LoadResource native's call) reach the stock preload 0x7A3780, and both pass the resource manager global
0x20B29A8 with group 2, as the plugin's own preloads do (QueueVehicleWeapons queues on the same manager).

pefile over the file; no binary is loaded or executed. Missing --dll skips with 77.
"""
from pathlib import Path
import argparse
import re
import struct

parser = argparse.ArgumentParser()
parser.add_argument('--dll', default='')
args = parser.parse_args()
if not args.dll or not Path(args.dll).is_file():
    print('SKIP: EDF6_NATIVE_DLL required')
    raise SystemExit(77)
import pefile  # noqa: E402

pe = pefile.PE(args.dll, fast_load=True)
assert pe.FILE_HEADER.TimeDateStamp == 0x678CCB46
binary = pe.get_memory_mapped_image()
source = (Path(__file__).resolve().parents[1] / 'src' / 'script_preload.cpp').read_text(encoding='utf-8')
checked = 0


def value(name: str) -> int:
    return int(re.search(r'\b' + name + r'=0x([0-9A-Fa-f]+)', source).group(1), 16)


def sig(name: str) -> bytes:
    body = re.search(name + r'\[\]=\{(.*?)\};', source, re.S).group(1)
    return bytes(int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]{2})', body))


def branch(at: int, op: int) -> int:
    assert binary[at] == op, (hex(at), hex(binary[at]))
    return at + 5 + struct.unpack_from('<i', binary, at + 1)[0]


def rip(at: int, length: int) -> int:
    return at + length + struct.unpack_from('<i', binary, at + length - 4)[0]


preload = value('kPreload')
assert preload == 0x7A3780
for stub, site, sig_name, op, mgr_at in (('kAsPreload', 'kAsPreloadJump', 'kAsPreloadSig', 0xE9, 0x1B87EA),
                                        ('kBvmLoadResource', 'kBvmLoadResourceCall', 'kBvmLoadResourceSig', 0xE8, 0x210981)):
    start, at, want = value(stub), value(site), sig(sig_name)
    assert binary[start:start + len(want)] == want, (stub, binary[start:start + len(want)].hex(), want.hex())
    assert start < at and at + 5 == start + len(want), (stub, site)   # the chained branch ends the checked bytes
    assert branch(at, op) == preload, site
    assert binary[mgr_at:mgr_at + 3] == b'\x48\x8b\x0d' and rip(mgr_at, 7) == 0x20B29A8, (stub, 'the manager')
    assert b'\x41\xb8\x02\x00\x00\x00' in want, (stub, 'group 2')
    checked += 5
# The AngelScript registration call 0x1E6C54 (registrations.tsv) hands the engine 0x1B87E0 for Preload: a lea before it.
lea = 0x1E6C54
found = False
for at in range(0x1E6BB2, lea):   # after PreloadMap's registration call (0x1E6BAF, 3 bytes)
    if binary[at:at + 3] in (b'\x48\x8d\x05', b'\x48\x8d\x0d', b'\x48\x8d\x15', b'\x4c\x8d\x05', b'\x4c\x8d\x0d') and \
            rip(at, 7) == value('kAsPreload'):
        found = True
        break
assert found, 'no lea of the AngelScript Preload binding before 0x1E6C54'
checked += 1
print(f'script_preload_native: {checked} checks passed')
