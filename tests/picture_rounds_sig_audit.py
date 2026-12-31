"""Read the supported native PE as data. Verify every selected receiver and producer."""

import re
import struct
import subprocess
import sys
from pathlib import Path


def check(ok, detail):
    if not ok:
        raise ValueError(detail)


def audit(path, window=None):
    import capstone
    import pefile

    root = Path(__file__).resolve().parents[1]
    pe = pefile.PE(str(path), fast_load=True)
    check(pe.FILE_HEADER.TimeDateStamp == 0x678CCB46 and pe.FILE_HEADER.Machine == 0x8664, 'unsupported native build')
    image = pe.get_memory_mapped_image()
    base = pe.OPTIONAL_HEADER.ImageBase

    def ptr(address):
        return struct.unpack_from('<Q', image, address)[0] - base

    def receiver(table, offset, name):
        locator = ptr(table - 8)
        check(0 < locator <= len(image) - 24, 'missing complete object locator')
        signature, actual, _, descriptor, _, loc = struct.unpack_from('<IIIIII', image, locator)
        check(signature == 1 and actual == offset and locator == loc, name + ' this adjustment')
        check(image.startswith(b'.?AV' + name.encode('ascii') + b'@@\0', descriptor + 16), name + ' type')

    catalog = (root / 'src/picture_round_kinds.inc').read_text(encoding='utf8')
    pattern = r'\{((?:0x[0-9A-F]+,){6})Route::(\w+)\},\s*// (\w+)'
    primary = set()
    callable_entries = set()
    for values, route, name in re.findall(pattern, catalog):
        start, record, offset, table, draw, extent = [int(v, 16) for v in values.rstrip(',').split(',')]
        check(start not in primary, name + ' duplicate')
        primary.add(start)
        receiver(start, 0, name)
        receiver(table, offset, name)
        if record:
            check(ptr(start + 24) == record, name + ' recording')
        else:
            check(name == 'BulletModel' and offset == 0, name + ' not a standalone model')
        check(ptr(table + 8) == draw, name + ' drawing')
        check((extent > 0x1400) == (route == 'Oversize'), name + ' inline limit')
        if route not in ('Oversize', 'Owned', 'External'):
            callable_entries.add(draw)
    check(len(primary) == 51, 'incomplete drawable census')

    signatures = (root / 'src/picture_rounds_logic.h').read_text(encoding='utf8')
    records = re.findall(r'\{(0x[0-9A-F]+),(0x[0-9A-F]+),(0x[0-9A-F]+)u\}', signatures)
    checked = set()
    spans = bytearray()
    for a, b, expected in records:
        start, n = int(a, 16), int(b, 16)
        check(start not in checked and n > 0 and start + n <= len(image), a + ' range')
        stamp = 2166136261
        for byte in image[start:start+n]:
            stamp = ((stamp ^ byte) * 16777619) & 0xffffffff
        check(stamp == int(expected, 16), a + ' native code changed')
        checked.add(start)
        if window:
            spans += image[start:start+n]
    check(callable_entries | {0x2F5940, 0x2F5AC0, 0x2F6110, 0x115DA20, 0x115DB10, 0x259C20} == checked,
          'not all private draw inputs checked')

    # The simulation point and recorded vertex deliberately have
    # different strides. Whichever draw is chosen, assert both sides.
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = True
    def ins(address):
        return next(md.disasm(image[address:address + 15], address, count=1))
    def target(address, expected):
        item = ins(address)
        check(item.mnemonic in ('call', 'jmp') and item.operands[0].imm == expected, hex(address))
    for a in (0x250613, 0x287C4E, 0x287C64, 0x289854):
        target(a, 0x2F5940)
    for a in (0x2507AC, 0x288230, 0x288240, 0x28987C):
        target(a, 0x2F5AC0)
    target(0x2F5AA1, 0x11544F0)
    live = ins(0x2F6186)
    check(live.mnemonic == 'imul' and live.operands[2].imm == 0x70, 'simulation stride')
    record = ins(0x2F5B71)
    shift = ins(0x2F5B77)
    check(record.mnemonic == 'lea' and record.operands[1].mem.scale == 2 and
          record.operands[1].mem.base == record.operands[1].mem.index and
          shift.mnemonic == 'shl' and shift.operands[1].imm == 4 and
          shift.operands[0].reg == record.operands[0].reg, 'record stride')
    for a, disp in ((0x2F594F, 0x140), (0x2F5966, 0x168), (0x2F5988, 0x158)):
        check(any(op.type == capstone.x86.X86_OP_MEM and op.mem.disp == disp
                  for op in ins(a).operands), hex(a) + ' strip layout')
    print('picture_rounds_sigs: %d classes, %d draw implementations, %d native spans, two strides verified' %
          (len(primary), len(callable_entries), len(checked)))
    if window:
        # Feed data over an anonymous pipe only. No stock image is
        # loaded as code, no game process or installation writes.
        subprocess.run([str(window.resolve())], input=spans, timeout=45, check=True)


if __name__ == '__main__':
    if len(sys.argv) not in (2, 3) or not Path(sys.argv[1]).is_file():
        print('SKIP: EDF6_NATIVE_DLL unavailable')
        raise SystemExit(77)
    audit(Path(sys.argv[1]), Path(sys.argv[2]) if len(sys.argv) == 3 else None)
