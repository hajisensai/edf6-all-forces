"""Read-only validation of the EDF6VC_FixedWing air body ABI. No game code is executed."""
from pathlib import Path
import struct
import sys

if not __debug__:
    raise RuntimeError('audit requires assertions')
if len(sys.argv) != 2 or not Path(sys.argv[1]).is_file():
    print('SKIP: pass the supported EDF.dll')
    raise SystemExit(77)

import pefile
pe = pefile.PE(sys.argv[1], fast_load=True)
assert pe.FILE_HEADER.Machine == 0x8664 and pe.FILE_HEADER.TimeDateStamp == 0x678CCB46
img = pe.get_memory_mapped_image()
base = pe.OPTIONAL_HEADER.ImageBase


def ptr(at):
    return struct.unpack_from('<Q', img, at)[0] - base


def u32(at):
    return struct.unpack_from('<I', img, at)[0]


def rel(at, prefix):
    """Address of the x64 RIP-relative target after the given opcode."""
    assert img[at:at+len(prefix)] == prefix, hex(at)
    imm = at + len(prefix)
    return imm + 4 + struct.unpack_from('<i', img, imm)[0]


# Base construction and destruction must agree on both interfaces.
primary, secondary = 0x17DF790, 0x17DF988
assert rel(0x64E420, b'\x48\x8d\x05') == primary
assert rel(0x64E42B, b'\x48\x8d\x0d') == secondary
assert rel(0x64F767, b'\x48\x8d\x05') == primary
assert rel(0x64F771, b'\x48\x8d\x05') == secondary
assert u32(0x64E436) == u32(0x64F77B) == 0x120
for table, off, locator in ((primary, 0, 0x1C89EB8), (secondary, 0x120, 0x1C89EE0)):
    assert ptr(table - 8) == locator
    assert u32(locator) == 1 and u32(locator + 4) == off and u32(locator + 20) == locator
    assert img.startswith(b'.?AVVehicleHelicopterBase@@\0', u32(locator + 12) + 16)
assert secondary == primary + 8 * (62+1)
assert ptr(secondary) == 0x64F978
assert u32(0x64F97B) == 0x120 and rel(0x64F97F, b'\xe9') == 0x64FAE0
# The common ABI supplies only slots 0..61. The two holder callbacks at 62/63
# belong to the derived layout and must not be read from the base table.
for slot, target in {0: 0x62FBF0, 1: 0x64FAE0, 5: 0x653680, 9: 0x652E70, 46: 0x6530E0,
                     48: 0x62EA10, 49: 0x633B80, 50: 0x633030, 55: 0x6543A0, 57: 0x6519A0, 61: 0x650010}.items():
    assert ptr(primary + 8 * slot) == target, slot
for i in range(1, 22):
    assert ptr(secondary + i*8) == ptr(0x17DB440 + i*8), i
# Allocation and sized destruction of the air body with two trigger bytes.
assert u32(0x61B57E) == u32(0x61B6BA) == 0x2030
assert rel(0x61B582, b'\xe8') == 0x12D85B0
assert rel(0x61B5AD, b'\xe8') == 0x64E3D0
assert rel(0x61B6AF, b'\xe8') == 0x64F750
assert rel(0x61B6C1, b'\xe8') == 0x12D85EC
assert u32(rel(0x61B594, b'\xf3\x0f\x10\x05')) == 0x3DB851EC
assert img[0x61B5CC:0x61B5DD] == bytes.fromhex('66898320200000 c783d016000003000000')
assert rel(0x61B79C, b'\xe8') == 0x6530E0  # load common movement settings
assert rel(0x61B839, b'\xe8') == 0x633330  # instantiate holder
assert rel(0x61B902, b'\xe8') == 0x6543A0  # read controls
for site in (0x61B72E, 0x61B73E, 0x61B75F):
    assert rel(site, b'\xe9' if site == 0x61B75F else b'\xe8') == 0x62C000
print('PASS: independent airframe factory ABI, 62 common slots, 22 auxiliary slots, weapon and lifecycle contracts')
