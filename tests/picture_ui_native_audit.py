"""Read the supported image as data. Do not load it or execute any callbacks."""
from pathlib import Path
import hashlib
import struct
import subprocess
import sys

if len(sys.argv) < 2 or not Path(sys.argv[1]).is_file():
    print('SKIP: no EDF.dll to check')
    raise SystemExit(77)

import capstone
from capstone.x86 import X86_OP_IMM, X86_OP_MEM, X86_OP_REG, X86_REG_RIP, X86_REG_RAX, X86_REG_RBX
import pefile
import dxbc

pe = pefile.PE(sys.argv[1], fast_load=True)
decoder = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
decoder.detail = True
checks = 0


def check(ok, where):
    global checks
    if not ok:
        raise AssertionError(f'unexpected UI instruction or layout at {where:#x}')
    checks += 1


def instruction(at, name):
    ins = next(decoder.disasm(pe.get_data(at, 15), at, count=1), None)
    check(ins and ins.mnemonic == name, at)
    return ins


def call(at, target, name='call'):
    operand = instruction(at, name).operands[0]
    check(operand.type == X86_OP_IMM and operand.imm == target, at)


def dispatch(at, slot, name='call'):
    operand = instruction(at, name).operands[0]
    check(operand.type == X86_OP_MEM and operand.mem.base == X86_REG_RAX and operand.mem.disp == 8*slot, at)


def field(at, offset, name='mov'):
    mem = instruction(at, name).operands[1]
    check(mem.type == X86_OP_MEM and mem.mem.disp == offset, at)


check(pe.FILE_HEADER.TimeDateStamp == 0x678CCB46 and pe.OPTIONAL_HEADER.SizeOfImage == 0x22CE000, 0)
# The ring contains a command and a borrowed owner address, in that order.
for start, entry, store in ((0x118E521, 0x118D810, 0x118E54D), (0x11A462A, 0x11A43A0, 0x11A4662)):
    addr = instruction(start, 'lea')
    ptr = addr.operands[1]
    check(ptr.type == X86_OP_MEM and ptr.mem.base == X86_REG_RIP and start+addr.size+ptr.mem.disp == entry, start)
    dest, src = instruction(store, 'mov').operands
    check(dest.type == X86_OP_MEM and dest.mem.base == X86_REG_RAX and not dest.mem.disp and
          dest.size == 8 and src.size == 8 and src.type == X86_OP_REG and src.reg == X86_REG_RBX, store)

call(0x7057FC, 0x112AA90)
call(0x7058B7, 0x11977F0)
call(0x7058F7, 0x119D270)
call(0x1197854, 0x118E500)
call(0x119D746, 0x11A45C0)
call(0x119D790, 0x11A4610)
dispatch(0x11A43EA, 2, 'jmp')
dispatch(0x118D98F, 5)
field(0x118D99E, 0x208)
call(0x118D9B7, 0x11D43F0)
field(0x11D4403, 0x18)
field(0x11D440C, 0x190, 'movups')
dispatch(0x11D441B, 3)
dispatch(0x118DF58, 4)
field(0x118DF5B, 0x208)
call(0x118DF77, 0x11D4440)
call(0xF7BBE, 0x1195E20)
for table, slot, fn in ((0x1768C10, 5, 0xF7B80), (0x17F6B98, 3, 0x8039F0), (0x17F6C08, 3, 0x8040E0),
                        (0x17FCF10, 2, 0x82B4D0), (0x17FCC98, 2, 0x826250), (0x17FD150, 2, 0x831A40),
                        (0x17FC970, 2, 0x8202B0)):
    value, = struct.unpack('<Q', pe.get_data(table+slot*8, 8))
    check(value-pe.OPTIONAL_HEADER.ImageBase == fn, table)

# Model passes, late roster access, stencil writer and target changes.
call(0x803F82, 0x1104100)
call(0x803FAC, 0x1104100)
for site in (0x82B8F6, 0x82B932, 0x82B975, 0x82BB3D, 0x82BB7B, 0x82BBDC, 0x82BC18, 0x82BD2E):
    call(site, 0x82A890)
call(0x82BCB2, 0x82A030)
call(0x82A205, 0x7FFBD0)
call(0x82BDD7, 0x82BF90)
call(0x82C589, 0xC2FB0)
call(0x81F4E4, 0x1159190, 'jmp')
dispatch(0x11591B1, 33)  # OMSetRenderTargets
dispatch(0x1159A30, 35)  # OMSetBlendState

# Mode 1 writes source alpha directly. Glyphs instead multiply it by itself.
call(0x1154466, 0x15E550)
for start, value in ((0x115445E, 6), (0x1154462, 5)):
    field(start, value, 'lea')
call(0x11543F0, 0x15E550)  # additive mode
for start, offset, value in ((0x115443B, 0x38, 1), (0x1154443, 0x30, 1), (0x115444E, 0x28, 2),
                             (0x1154456, 0x20, 1), (0x11543C2, 0x38, 1), (0x11543D0, 0x30, 1),
                             (0x11543DB, 0x28, 2), (0x11543E8, 0x20, 1),
                             *((0x113B379+10*i, 0x88+4*i, v) for i, v in enumerate((5, 6, 1, 5, 6, 1)))):
    dest, src = instruction(start, 'mov').operands
    check(dest.type == X86_OP_MEM and dest.mem.disp == offset and src.type == X86_OP_IMM and src.imm == value, start)
# These in-image HUD profiles have just one output. They cannot be
# redirected to the two-plane test path without changing the program.
for at, length in ((0x1A3D970, 840), (0x1A78940, 1120), (0x1FDCE80, 2636), (0x1FD8750, 1208)):
    blob = pe.get_data(at, length)
    check(dxbc.profile(blob) == 'ps_5_0', at)
    offset, size = dxbc.chunks(blob)[b'RDEF']
    # Ordinary constant buffers, sampled textures and samplers only.
    check(all(key[0] in (0, 2, 3) for key in dxbc._bindings(blob[offset:offset+size])), at)
    offset, size = dxbc.chunks(blob)[b'OSGN']
    check(dxbc._signature(blob[offset:offset+size]) == {(b'SV_TARGET', 0, 0, 3, 0, 15)}, at)
print(f'picture_ui_sigs: {checks} checks passed', flush=True)

if len(sys.argv) > 2:
    if len(sys.argv) not in (4, 5) or sys.argv[2] != '--replay' or sys.argv[4:] not in ([], ['--debug']):
        raise SystemExit('expected DLL [--replay PROBE [--debug]]')
    # In-memory access only. Pin the exact supported image, then send just
    # the verified VS/PS pairs through stdin. No DLL load, files or dump.
    expected = '0d5092393a1b9d8f1b75b0c93d8a8f65615a36a92c46e40349c2b66c733d0916'
    check(hashlib.sha256(pe.__data__).hexdigest() == expected, 0)
    inputs = ((0x1A3EBF0, 3788), (0x1A3D970, 840), (0x1FD8DE0, 3756), (0x1FD8750, 1208),
              (0x1FDDAA0, 4144), (0x1FDCE80, 2636))
    programs = b''.join(pe.get_data(at, size) for at, size in inputs)
    result = subprocess.run([sys.argv[3], '--replay', *sys.argv[4:]], input=programs, timeout=20)
    raise SystemExit(result.returncode)
