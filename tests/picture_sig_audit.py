"""Check the recording selectors against installed, read-only Steam code."""
import argparse
from pathlib import Path
import re
import struct


def check(dll):
    import capstone
    import pefile
    pe = pefile.PE(str(dll), fast_load=True)
    assert pe.FILE_HEADER.TimeDateStamp == 0x678CCB46
    assert pe.FILE_HEADER.Machine == 0x8664
    data = pe.get_memory_mapped_image()
    source = (Path(__file__).resolve().parents[1]/'src'/'picture_record.cpp').read_text(encoding='utf8')
    addresses = {name: int(value, 16) for name, value in
                 re.findall(r'\b(record|first|second|submit|finish|title)=0x([\dA-F]+)', source)}
    begin, end = addresses['record'], 0x11988D0
    pdata = pe.OPTIONAL_HEADER.DATA_DIRECTORY[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_EXCEPTION']]
    table = data[pdata.VirtualAddress:pdata.VirtualAddress+pdata.Size]
    assert any(a == begin and b == end for a, b, _ in struct.iter_unpack('<III', table))
    for table_rva in (0x1768C10, 0x1768E68, 0x1768FA8, 0x1769218):
        method, = struct.unpack_from('<Q', data, table_rva+0x50)
        assert method == pe.OPTIONAL_HEADER.ImageBase + 0x118DD30
    code = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    dis = {i.address: i for i in code.disasm(data[begin:end], begin)}
    assert all(addresses[key] in dis for key in ('first', 'second', 'submit', 'finish'))
    assert sum(i.size for i in dis.values()) == end-begin
    for key in ('first', 'second'):
        raw = re.search(r'\b'+key+r'Code\[\]=\{([^}]+)\}', source).group(1)
        expected = bytes(int(word.strip(), 0) for word in raw.split(','))
        assert dis[addresses[key]].bytes == expected
    for key, size, expected in re.findall(r'Hash\(base\+(\w+),([^,]+),0x([\dA-F]+)\)', source):
        n = addresses['first']-begin if size == 'first-record' else int(size)
        value = 2166136261
        for byte in data[addresses[key]:addresses[key]+n]:
            value = ((value^byte)*16777619)&0xffffffff
        assert value == int(expected, 16), key
    first, second, finish = (addresses[k] for k in ('first', 'second', 'finish'))
    assert first+7+struct.unpack_from('<i', data, first+3)[0] == addresses['title']
    assert dis[0x119791F].op_str == '0x11aa830'
    assert dis[0x1197A35].op_str == '0x11aa880'
    assert dis[0x1197A17].op_str == dis[0x119889B].op_str == '0x111b410'
    assert dis[0x11988AA].op_str == '0x12d8770'
    assert second == 0x1197A3A and finish == 0x11988A0
    assert dis[0x1197911].op_str == 'rdi, rcx'
    # The private adapter's return PC is at this offset. A changed
    # frame or an incoming branch into an overwritten instruction is not safe.
    def displacement(stop):
        delta = 0
        for address, insn in dis.items():
            if address >= stop:
                break
            if insn.mnemonic == 'push':
                delta += 8
            elif insn.mnemonic == 'pop':
                delta -= 8
            elif insn.op_str.startswith('rsp, '):
                assert insn.mnemonic in ('add', 'sub')
                delta += (1 if insn.mnemonic == 'sub' else -1)*int(insn.op_str.split(', ')[1], 0)
        return delta
    assert displacement(first) == displacement(second) == 0x4A8
    for insn in dis.values():
        if insn.mnemonic.startswith('j') and insn.op_str.startswith('0x'):
            dst = int(insn.op_str, 0)
            assert all(not (site < dst < site+dis[site].size) for site in (first, second))
    print('recording: selectors, stack, lock scopes, submit and unwind boundaries verified')
    # Follow the two new producer calls into the installed image. In
    # particular, the projection copy alone is not a valid marker owner.
    camera = (Path(__file__).resolve().parents[1]/'src'/'picture_camera.cpp').read_text(encoding='utf8')
    names = {k: int(v,16) for k,v in re.findall(
        r'\b(marksCall|marksFn|timeCall|timeFn|environment|renderer|ghostDraw)=0x([0-9A-F]+)',camera)}
    for family in ('marks','time'):
        site = names[family+'Call']
        signature = re.search(r'\b'+family+r'Code\[\]=\{([^}]+)\}',camera).group(1)
        expected = bytes(int(x,0) for x in signature.split(','))
        assert data[site+5-len(expected):site+5] == expected
        assert data[site] == 0xE8 and site+5+struct.unpack_from('<i',data,site+1)[0] == names[family+'Fn']
    for at,expected in ((names['marksCall']-7,0x20B2958),(names['timeCall']-7,names['environment']),
                        (names['timeCall']-14,names['renderer']),(0x119784D,names['renderer'])):
        assert at+7+struct.unpack_from('<i',data,at+3)[0] == expected
    assert names['marksFn']==0x11977F0 and names['timeFn']==0x112BAA0
    assert struct.unpack_from('<Q',data,0x1768C10+5*8)[0]-pe.OPTIONAL_HEADER.ImageBase==names['ghostDraw']==0xF7B80
    code.detail=True
    for at,base_register,offset in (
            (0x11977FF,'rcx',0x4D8),(0x118D99E,'rdi',0x208),
            (0xF7BCB,'rdi',0x358),(0xF80DC,'rdi',0x360),
            (0xF7C85,'rdi',0xB00),(0xF6D8D,'rdi',0xB40),
            (0xF811A,'rdi',0x5E8),(0xF8121,'rdi',0x5F8),
            (0xFA0ED,'r14',0x1D8),(0xFA137,'r14',0x1E8),
            (0x1198DEF,'r14',0xCD8),(0x1198DFE,'r14',0xCDC),
            (0x1198E1C,'r14',0xCE4)):
        inst=next(code.disasm(data[at:at+15],at))
        assert any(o.type==capstone.CS_OP_MEM and inst.reg_name(o.mem.base)==base_register and
                   o.mem.disp==offset for o in inst.operands), hex(at)
    print('camera: both caller signatures, globals, marker lists, environment time and pause verified')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dll', type=Path)
    args = parser.parse_args()
    if not args.dll or not args.dll.is_file():
        print('SKIP: EDF6_NATIVE_DLL required')
        raise SystemExit(77)
    check(args.dll)
