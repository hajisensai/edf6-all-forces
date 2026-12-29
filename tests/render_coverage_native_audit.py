'''Read-only verification of the render call locations in a supported Steam file.

Usage: python tests/render_coverage_native_audit.py EDF.dll [--index vanilla.sqlite]
Uses file data only. No image loading, graphics calls or run-time probes.
'''
from __future__ import annotations

import argparse
from collections import Counter
from contextlib import closing
import hashlib
from pathlib import Path
import re
import sqlite3
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'pylib'))
from render_coverage import Site, catalog

SHA = '0d5092393a1b9d8f1b75b0c93d8a8f65615a36a92c46e40349c2b66c733d0916'
DISP = {'DrawIndexed': 0x60, 'Draw': 0x68, 'DrawIndexedInstanced': 0xa0,
        'DrawInstanced': 0xa8, 'DrawAuto': 0x130, 'DrawIndexedInstancedIndirect': 0x138,
        'DrawInstancedIndirect': 0x140, 'Dispatch': 0x148, 'DispatchIndirect': 0x150,
        'CommandList': 0x1d0}
SELECTORS = {'ArgBX': 'mov edx, ebx', 'ArgR12': 'mov edx, r12d', 'ArgPlus6': 'lea edx, [r9 + 6]',
             'TableAX': 'mov rax, qword ptr [rcx]', 'TailBP': 'mov edx, ebp',
             'TailR13': 'mov edx, r13d', 'TailStack': 'mov edx, dword ptr [rsp + 0x20]'}


def check(ok, at):
    if not ok:
        raise ValueError(f'Unexpected native instructions at {at:X}')


def signature(data: bytes):
    stamp = 2166136261
    for byte in data:
        stamp = ((stamp ^ byte) * 16777619) & 0xffffffff
    return stamp


def check_list(site: Site, img: bytes, decoder, code):
    # The normal virtual instruction uses a memory operand. Here the
    # compiler held ExecuteCommandList in R9 across two argument loads.
    check(site.op == 'CommandList' and (site.rva, site.patch, site.length) == (0x113d569, 0x113d566, 6), site.rva)
    check([(i.mnemonic, i.op_str) for i in code] == [
        ('mov', 'rcx, qword ptr [rcx + 8]'), ('mov', 'rax, qword ptr [rcx]'),
        ('mov', 'r9, qword ptr [rax + 0x1d0]'), ('mov', 'rax, qword ptr [rdx]'),
        ('xor', 'r8d, r8d'), ('mov', 'rdx, qword ptr [rax]'), ('call', 'r9')], site.rva)
    check(code[-2].address == site.patch and code[-1].address == site.rva and
          code[-1].address + code[-1].size == site.patch + site.length, site.patch)
    finish = img[0x113d5ed:0x113d602]
    check(signature(finish) == 0x44d4c99d, 0x113d5ed)
    method = list(decoder.disasm(finish, 0x113d5ed))[-1]
    check((method.address, method.mnemonic, method.op_str) ==
          (0x113d5fc, 'call', 'qword ptr [rax + 0x390]'), 0x113d5fc)
    pair = img[0x175b30:0x175b6d]
    check(signature(pair) == 0xfe69852c, 0x175b30)
    calls = [(i.address, i.op_str) for i in decoder.disasm(pair, 0x175b30) if i.mnemonic == 'call']
    check(calls == [(0x175b38, '0x113d5b0'), (0x175b68, '0x113d540')], 0x175b30)


def audit(site: Site, img: bytes, decoder):
    start, end = site.guard, site.guard + site.extent
    check(signature(img[start:end]) == site.signature, site.rva)
    # Start at the last load of this renderer's context. The guard can
    # include part of the preceding instruction to make the check stricter.
    for addr in range(site.patch - 1, start - 1, -1):
        ins = next(decoder.disasm(img[addr:end], addr, 1), None)
        if ins and ins.mnemonic == 'mov' and re.fullmatch(r'rcx, qword ptr \[r\w+ \+ 8\]', ins.op_str):
            break
    else:
        raise ValueError(f'No context at {site.rva:X}')
    code = list(decoder.disasm(img[addr:end], addr))
    if site.shape == 'ListR9':
        check_list(site, img, decoder, code)
        return
    terminal = code[-1]
    tail = site.shape.startswith('Tail')
    check(terminal.address == site.rva and terminal.address + terminal.size == end and
          terminal.mnemonic == ('jmp' if tail else 'call'), site.rva)
    table = re.fullmatch(r'qword ptr \[(rax|r10) \+ (0x[0-9a-f]+)\]', terminal.op_str)
    check(table and int(table[2], 0) == DISP[site.op], site.rva)
    base = table[1]
    have_table = False
    for ins in code[1:-1]:
        check(ins.mnemonic not in ('call', 'ret') and not ins.mnemonic.startswith('j'), ins.address)
        written = {ins.reg_name(x) for x in ins.regs_access()[1]}
        check(not written.intersection(('cl', 'ch', 'cx', 'ecx', 'rcx')), ins.address)
        if have_table:
            regs = ('rax', 'eax', 'ax', 'al', 'ah') if base == 'rax' else ('r10', 'r10d', 'r10w', 'r10b')
            check(not written.intersection(regs), ins.address)
        if ins.mnemonic == 'mov' and ins.op_str == f'{base}, qword ptr [rcx]':
            have_table = True
    check(have_table, site.rva)
    span = [ins for ins in code if site.patch <= ins.address < site.patch + site.length]
    check(span and span[0].address == site.patch and
          span[-1].address + span[-1].size == site.patch + site.length, site.patch)
    if site.shape == 'Direct':
        check(len(span) == 1 and span[0].address == site.rva and not tail, site.patch)
        return
    check(len(span) == 2 and span[0].mnemonic + ' ' + span[0].op_str == SELECTORS[site.shape], site.patch)
    if tail:
        check(base == 'rax' and span[1].mnemonic + ' ' + span[1].op_str == SELECTORS['TableAX'], site.patch)
        for ins in code[code.index(span[1]) + 1:-1]:
            check(ins.mnemonic in ('add', 'mov', 'pop') and not ins.op_str.startswith(('rdx', 'edx')),
                  ins.address)
    else:
        check(span[1].address == site.rva, site.patch)


def check_index(file: Path, sites):
    with closing(sqlite3.connect(file.resolve().as_uri() + '?mode=ro&immutable=1', uri=True)) as db:
        module, sha = db.execute("SELECT module,sha256 FROM image WHERE lower(module)='edf.dll'").fetchone()
        if sha.lower() != SHA:
            raise ValueError('The local index does not describe this image')
        matches = set()
        for rva, op in db.execute("SELECT rva,operands FROM instruction WHERE module=? AND "
                                  "mnemonic IN ('call','jmp') AND operands LIKE 'qword ptr %'", (module,)):
            item = re.fullmatch(r'qword ptr \[(r\w+) \+ (0x[0-9a-f]+)\]', op)
            if item and item[1] != 'rip' and int(item[2], 0) in DISP.values():
                matches.add(rva)
        for rva, site in sites.items():
            if site.shape == 'ListR9':
                method = db.execute('SELECT mnemonic, operands FROM instruction WHERE module=? AND rva=?',
                                    (module, rva)).fetchone()
                check(method == ('call', 'r9'), rva)
            else:
                check(rva in matches, rva)
            # No external entry in the middle of a replayed argument
            # move, terminal instruction or original tail epilogue.
            incoming = db.execute('SELECT source_rva FROM reference WHERE module=? AND '
                                  'target_rva>? AND target_rva<? LIMIT 1',
                                  (module, site.patch, site.guard + site.extent)).fetchone()
            check(not incoming, site.patch)
        print(f'Indexed memory-indirect calls sharing a numeric slot: {len(matches)}. '
              f'Unclassified overlaps: {len(matches - sites.keys())}. '
              'Other classes use these slots too. These are not draw counts.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dll', type=Path, nargs='?')
    parser.add_argument('--index', type=Path)
    args = parser.parse_args()
    if not args.dll or not args.dll.is_file():
        print('SKIP: supply an existing supported EDF.dll file')
        return 77
    import capstone
    import pefile

    if hashlib.sha256(args.dll.read_bytes()).hexdigest() != SHA:
        raise ValueError('Unsupported image hash')
    pe = pefile.PE(str(args.dll), fast_load=True)
    if pe.FILE_HEADER.TimeDateStamp != 0x678ccb46 or pe.OPTIONAL_HEADER.SizeOfImage != 36495360:
        raise ValueError('Unsupported image metadata')
    img = pe.get_memory_mapped_image()
    decoder = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    decoder.detail = True
    sites = catalog()
    for site in sites.values():
        audit(site, img, decoder)
    if args.index:
        check_index(args.index, sites)
    print('Verified static terminals:', len(sites), dict(Counter(s.op for s in sites.values())))
    return 0


if __name__ == '__main__':
    sys.exit(main())
