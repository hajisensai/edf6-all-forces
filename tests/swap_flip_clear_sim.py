"""CPU-only replay of the shipped seven-target clear and both bind helpers.

Run with an installed EDF.dll path, or use the same lookup as the renderer
audit. The file is read as data. Direct3D is represented by a recording
vtable with no Draw or Dispatch methods. Neither the game nor a device is
started. A missing image or emulator skips this optional independent test.
"""
from __future__ import annotations

from pathlib import Path
import re
import struct
import sys


def image_path():
    if len(sys.argv) > 1 and sys.argv[1]:
        return Path(sys.argv[1])
    try:
        import gamedir
        return Path(gamedir.find_or_dev()) / 'EDF.dll'
    except (ImportError, OSError, RuntimeError):
        return None


def main():
    path = image_path()
    if not path or not path.is_file():
        print('SKIP: no EDF.dll')
        return 77
    try:
        import pefile
        import unicorn
        from unicorn import x86_const as x86
    except ImportError:
        print('SKIP: requires pefile and unicorn')
        return 77
    source = (Path(__file__).resolve().parents[1] / 'src/swap_flip.cpp').read_text(encoding='utf8')
    site = int(re.search(r'kColourClearDepth=(0x[0-9a-fA-F]+)', source)[1], 16)

    def data(name):
        literal = re.search(rf'\b{name}\[\]=\{{([^}}]*)\}}', source)[1]
        return bytes(int(v, 16) for v in re.findall(r'0x([0-9a-fA-F]{2})', literal))

    original, fixed = data('kInheritDepth'), data('kColourOnly')
    with pefile.PE(str(path), fast_load=True) as pe:
        base = pe.OPTIONAL_HEADER.ImageBase
        image = pe.get_memory_mapped_image()
    assert site == 0x11256DD and image[site:site+7] == original and len(fixed) == 7
    assert image[0x1125764:0x112576B] == original
    assert struct.unpack_from('<I', image, 0x1125726)[0] == 0x1fc
    stack, owner, surfaces, native = 0x1000000, 0x2000000, 0x2001000, 0x2002000
    device, table, records = 0x2005000, 0x2006000, 0x2007000
    stub = 0x3000000
    rtvs = tuple(records + 0x800 + i*0x10 for i in range(7))
    depth_view = records + 0x900
    nulls = (0,)*7

    def run(code, samples, initial_depth):
        # Map only the required pages of the original executable. Fail on
        # any call not made by the validated clear, OM or cookie helpers.
        uc = unicorn.Uc(unicorn.UC_ARCH_X86, unicorn.UC_MODE_64)
        pages = {0x1125000, 0x113D000, 0x113E000, 0x12D8000}
        for pc, length in ((0x112570C, 7), (0x1125732, 8), (0x12D8770, 7)):
            dest = pc + length + struct.unpack_from('<i', image, pc+length-4)[0]
            pages.add(dest & ~4095)
        for page in sorted(pages):
            uc.mem_map(base+page, 4096)
            uc.mem_write(base+page, image[page:page+4096])
        uc.mem_write(base+site, code)
        uc.mem_map(stack, 0x4000)
        uc.mem_map(owner, 0x10000)
        uc.mem_map(stub, 0x1000)
        uc.mem_write(stub, b'\xc3'*3)

        def write(ptr, value):
            uc.mem_write(ptr, struct.pack('<Q', value))

        def read(ptr):
            return struct.unpack('<Q', uc.mem_read(ptr, 8))[0]

        write(native+8, device)
        write(device, table)
        write(table+0x108, stub)    # OMSetRenderTargets
        write(table+0x190, stub+1)  # ClearRenderTargetView
        write(table+0x1a8, stub+2)  # ClearDepthStencilView
        for i, off in enumerate((0x28, 0x48, 0x68, 0xa8, 0xc8, 0xe8, 0x108)):
            write(surfaces+off, records+i*16)
            write(records+i*16+8, rtvs[i])
        depth = depth_view if samples else 0
        write(owner+0x6c8, records+0x100 if samples else 0)
        write(records+0x108, depth)
        if initial_depth:
            write(native+0x70, depth)
            write(native+0x688, depth)
        rsp = stack+0x2000
        write(rsp+0x30, owner)
        uc.reg_write(x86.UC_X86_REG_RSP, rsp)
        uc.reg_write(x86.UC_X86_REG_RBP, rsp+0xc9)
        uc.reg_write(x86.UC_X86_REG_R12, native)
        uc.reg_write(x86.UC_X86_REG_R14, surfaces)
        sequence = []
        rejected = []

        def invoke(cpu, address, size, _):
            assert cpu.reg_read(x86.UC_X86_REG_RCX) == device
            arg = cpu.reg_read(x86.UC_X86_REG_RDX)
            values = cpu.reg_read(x86.UC_X86_REG_R8)
            if address == stub:
                assert arg == 7
                colours = tuple(read(values+8*i) for i in range(arg))
                z = cpu.reg_read(x86.UC_X86_REG_R9)
                # All seven colour views are 1x, as in city-bind64b.
                if any(colours) and z and samples > 1:
                    rejected.append(len(sequence))
                sequence.append(('om', colours, z))
            elif address == stub+1:
                sequence.append(('colour', arg, bytes(cpu.mem_read(values, 16))))
            else:
                raise AssertionError('colour-only pass attempted to clear depth or stencil')

        uc.hook_add(unicorn.UC_HOOK_CODE, invoke, begin=stub, end=stub+2)
        uc.emu_start(base+0x1125693, base+0x112577C, count=3000)
        assert uc.reg_read(x86.UC_X86_REG_RIP) == base+0x112577C
        assert uc.reg_read(x86.UC_X86_REG_RSP) == rsp
        assert len(sequence) == 9 and sequence[0][1] == rtvs
        assert sequence[-1] == ('om', nulls, depth)
        assert tuple(entry[1] for entry in sequence[1:-1]) == rtvs
        for number, views, z in ((0x28, 0x30, 0x70), (0x600, 0x608, 0x688)):
            assert read(native+number) & 0xffffffff == 7
            assert tuple(read(native+views+8*i) for i in range(7)) == nulls
            assert read(native+z) == depth
        return sequence, rejected

    for samples in (0, 1, 2, 4, 8):
        for initial in (False, True):
            old, old_bad = run(original, samples, initial)
            new, new_bad = run(fixed, samples, initial)
            assert old[0] == ('om', rtvs, depth_view if samples else 0)
            assert new[0] == ('om', rtvs, 0)
            assert old[1:] == new[1:]  # raw four-component colours, order, final DSV
            assert old_bad == ([0] if samples > 1 else []) and not new_bad
    print('seven-target CPU replay: 10 pairs, 70 identical colour clears, original DSV and both caches restored')
    return 0


if __name__ == '__main__':
    sys.exit(main())
