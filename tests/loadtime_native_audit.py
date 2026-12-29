"""Read the supported EDF.dll and prove the load time module's anchors (src/loadtime.cpp, docs/re/loadtime-re.md):

  - every byte signature it checks at install matches where it checks it, and each redirected call site is a near call
    to the function its constant names (the two shader key builders, the resource workers' load);
  - the key builders write what the fix says and no more: 0x1117AA0 the hash's dword at +0 and the size at +8 (+4 left
    as the stack had it), 0x1117AD0 also the elements' hash dword at +0x10 and the count's qword at +0x18 (+0x14 left);
  - the three lookups compare that whole key against each entry, dword by dword (4 for the shaders, 8 for the layout),
    at the entry's +8, under the renderer's lock at +0x29F4, over the vectors at the offsets the caches line reads;
  - the input layout's lookup 0x115ED70 copies each element's name pointer (not its text) into the descs it hashes.

pefile + capstone over the file; no binary is loaded or executed. Missing --dll skips with 77.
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
import capstone  # noqa: E402
import pefile  # noqa: E402

pe = pefile.PE(args.dll, fast_load=True)
assert pe.FILE_HEADER.TimeDateStamp == 0x678CCB46
binary = pe.get_memory_mapped_image()
source = (Path(__file__).resolve().parents[1] / 'src' / 'loadtime.cpp').read_text(encoding='utf-8')
checked = 0


def ok(cond: bool, what: str) -> None:
    global checked
    assert cond, what
    checked += 1


def value(name: str) -> int:
    return int(re.search(r'\b' + name + r'=0x([0-9A-Fa-f]+)', source).group(1), 16)


def values(name: str) -> list:
    body = re.search(r'\b' + name + r'\[\]=\{([^}]*)\}', source).group(1)
    return [int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]+)', body)]


def sig(name: str) -> bytes:
    return bytes(values(name))


def calls(at: int, target: int) -> bool:
    return binary[at] == 0xE8 and at + 5 + struct.unpack_from('<i', binary, at + 1)[0] == target


md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)


def body(start: int, end: int) -> list:
    return [(i.address, i.mnemonic, i.op_str) for i in md.disasm(binary[start:end], start)]


# The signatures, where loadtime.cpp checks them.
shader_key, layout_key, load = value('kShaderKey'), value('kLayoutKey'), value('kLoad')
ok(binary[shader_key:shader_key + len(sig('kShaderKeySig'))] == sig('kShaderKeySig'), 'the shader key builder')
ok(binary[layout_key:layout_key + len(sig('kLayoutKeySig'))] == sig('kLayoutKeySig'), 'the layout key builder')
ok(binary[load:load + len(sig('kLoadSig'))] == sig('kLoadSig'), 'the workers\' load')
shader_calls, layout_calls, load_calls = values('kShaderKeyCalls'), values('kLayoutKeyCalls'), values('kLoadCalls')
ok(len(shader_calls) == 2 and len(layout_calls) == 2 and len(load_calls) == 3, 'the sites')
for site in shader_calls:
    ok(calls(site, shader_key), hex(site))
    arg = sig('kShaderKeyArg')
    ok(binary[site - len(arg):site] == arg, 'the key in rcx before ' + hex(site))
for site, arg in zip(layout_calls, ('kLayoutKeyArgA', 'kLayoutKeyArgB')):
    ok(calls(site, layout_key), hex(site))
    ok(binary[site - len(sig(arg)):site] == sig(arg), 'the key in rcx before ' + hex(site))
for site, arg in zip(load_calls, ('kLoadArgA', 'kLoadArgB', 'kLoadArgC')):
    ok(calls(site, load), hex(site))
    ok(binary[site - len(sig(arg)):site] == sig(arg), 'the thread / path before ' + hex(site))
# Every caller of the builders is one the fix redirects (no key in the caches is built past it), and the workers' load
# has no caller but the three the probe takes. One pass over the E8 bytes of the code.
text_section = next(sec for sec in pe.sections if sec.Name.rstrip(bytes(1)) == b'.text')
lo = text_section.VirtualAddress
hi = lo + text_section.Misc_VirtualSize - 5
callers = {shader_key: [], layout_key: [], load: []}
for m in re.finditer(re.escape(bytes([0xE8])), binary[lo:hi]):
    at = lo + m.start()
    target = at + 5 + struct.unpack_from('<i', binary, at + 1)[0]
    if target in callers:
        callers[target].append(at)
for target, sites in ((shader_key, shader_calls), (layout_key, layout_calls), (load, load_calls)):
    ok(sorted(callers[target]) == sorted(sites), 'the callers of %#x: %s' % (target, [hex(a) for a in callers[target]]))

def stores(start: int, end: int, base: str) -> set:
    out = set()
    for _, mnem, ops in body(start, end):
        m = re.match(r'(dword|qword) ptr \[' + base + r'(?: \+ (0x[0-9a-f]+|\d+))?\], ', ops)
        if mnem == 'mov' and m:
            off = int(m.group(2), 0) if m.group(2) else 0
            out.update(range(off, off + (4 if m.group(1) == 'dword' else 8)))
    return out


# 0x1117AA0: rcx kept in rbx; [rcx+8] qword, [rbx] dword -> bytes 0..3, 8..15 (4..7 not written)
written = stores(shader_key, shader_key + 0x26, 'rcx') | stores(shader_key, shader_key + 0x26, 'rbx')
ok(written == set(range(0, 4)) | set(range(8, 16)), 'the shader key: %s' % sorted(written))
# 0x1117AD0: rcx kept in rsi; [rcx+0x18] qword, [rcx+8] qword, [rsi] dword, [rsi+0x10] dword
written = stores(layout_key, layout_key + 0x56, 'rcx') | stores(layout_key, layout_key + 0x56, 'rsi')
ok(written == set(range(0, 4)) | set(range(8, 20)) | set(range(0x18, 0x20)), 'the layout key: %s' % sorted(written))

# The lookups: the renderer's lock, the vectors' data and count, the dword compare loop over the whole key.
renderer_fields = {name: value(name) for name in ('kCacheLock', 'kVsData', 'kVsCount', 'kPsData', 'kPsCount',
                                                  'kIlData', 'kIlCount')}
for start, end, data, count, dwords in ((0x1162010, 0x1162200, 'kVsData', 'kVsCount', 4),
                                        (0x1161CD0, 0x1161EC0, 'kPsData', 'kPsCount', 4),
                                        (0x115ED70, 0x115F136, 'kIlData', 'kIlCount', 8)):
    text = '\n'.join('%s %s' % (m, o) for _, m, o in body(start, end))
    ok('+ %#x]' % renderer_fields['kCacheLock'] in text and 'lock cmpxchg' in text, 'the lock in %#x' % start)
    ok('+ %#x]' % renderer_fields[data] in text and '+ %#x]' % renderer_fields[count] in text, 'the vector in %#x' % start)
    ok(re.search(r'cmp edx, %d\b' % dwords, text) is not None, 'the key compared as %d dwords in %#x' % (dwords, start))
# The layout's elements: [rbx-8] (the source element's name pointer) copied as a qword into the desc's SemanticName.
ok(binary[0x115EDD0:0x115EDD8] == bytes.fromhex('488B43F8488947F8'), 'the name pointer copied, not its text')
print('loadtime native audit: %d checks passed' % checked)
