"""The code src/voxel_render.cpp hooks and calls, against the real EDF.dll read as a file (never loaded): every site's bytes, the
four calls' targets and that nothing else in the module calls them in a way the hooks would miss, the unit's vtable slot, and
the import-free structure the hooks lean on. An EDF.dll path as the argument, else the game gamedir finds; exit 77 without one."""
from __future__ import annotations

import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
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
    print(f'SKIP: EDF.dll {pe.FILE_HEADER.TimeDateStamp:#x} is not the one the sites are for')
    raise SystemExit(77)
img = pe.get_memory_mapped_image()
base = pe.OPTIONAL_HEADER.ImageBase
src = open(os.path.join(ROOT, 'src', 'voxel_render.cpp'), encoding='utf-8').read()
checks = failed = 0


def check(ok: bool, why: str) -> None:
    global checks, failed
    checks += 1
    if not ok:
        failed += 1
        print('FAIL', why)


const = {m[0]: int(m[1], 16) for m in re.findall(r'\b(k\w+)=(0x[0-9A-Fa-f]+)\b', src)}
arrays = {n: bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})', body))
          for n, body in re.findall(r'\b(k\w+Sig)\[\]=\{([^}]*)\}', src)}
sites = re.findall(r'\{(0x[0-9A-Fa-f]+),(k\w+Sig),sizeof\((k\w+Sig)\)\}', src)
check(len(sites) == 12 and {s[1] for s in sites} == set(arrays), f'every signature has its site: {len(sites)}')
for rva, name, size in sites:
    at, want = int(rva, 16), arrays[name]
    check(name == size, f'{name}: its own size')
    check(img[at:at + len(want)] == want, f'{name} at {rva}: {img[at:at + len(want)].hex()}')


def target(at: int) -> int:
    return at + 5 + struct.unpack_from('<i', img, at + 1)[0]


calls = {'kDrawA': 'kDraw', 'kDrawB': 'kDraw', 'kMeshCall': 'kMesh', 'kSeamCall': 'kSeam'}
for site, stock in calls.items():
    check(img[const[site]] == 0xE8 and target(const[site]) == const[stock], f'{site} calls {stock}')
# Nobody else calls them: a draw that went round the hook would show the stock building over ours.
text = next(s for s in pe.sections if s.Name.startswith(b'.text'))
low, high = text.VirtualAddress, text.VirtualAddress + text.Misc_VirtualSize
found: dict[int, list[int]] = {const['kDraw']: [], const['kSeam']: []}
at = low
while (at := img.find(b'\xE8', at, high - 5)) >= 0:
    if (t := target(at)) in found:
        found[t].append(at)
    at += 1
check(sorted(found[const['kDraw']]) == sorted([const['kDrawA'], const['kDrawB']]), f'the group draw has two callers: {[hex(a) for a in found[const["kDraw"]]]}')
check(found[const['kSeam']] == [const['kSeamCall']], 'the seam function has one caller')
slot = struct.unpack_from('<Q', img, const['kUnitSlot'])[0] - base
check(slot == const['kPose'], f'the unit vtable slot holds {slot:#x}')
# The two classes a model of the map is (0x18DD30 makes the one or the other by 0x187000's answer), by their type names.
for name, cls in (('kHolderTable', b'.?AVHolder_Model@res@map@@\0'), ('kSkinnedTable', b'.?AVHolder_SkinningModel@res@map@@\0')):
    locator = struct.unpack_from('<Q', img, const[name] - 8)[0] - base
    kind = struct.unpack_from('<I', img, locator + 12)[0]
    check(img[kind + 16:kind + 16 + len(cls)] == cls, f'{name} is {cls!r}')
check(img[0x1106C90:0x1106C97] == bytes.fromhex('807901010f94c0'), 'a mesh is skinned by its flags\' second byte')
# The blast's mark (src/voxel_mark.cpp): the five calls it takes over are calls of it, and all there are.
marks = open(os.path.join(ROOT, 'src', 'voxel_mark.cpp'), encoding='utf-8').read()
mark = int(re.search(r'kMark=(0x[0-9A-Fa-f]+)', marks)[1], 16)
taken = [int(a, 16) for a in re.findall(r'0x[0-9A-Fa-f]+', re.search(r'kMarkCalls\[\]=\{([^}]*)\}', marks)[1])]
every, at = [], low
while (at := img.find(b'\xE8', at, high - 5)) >= 0:
    if target(at) == mark:
        every.append(at)
    at += 1
check(len(taken) == 5 and sorted(taken) == every, f'the blast mark is made by {[hex(a) for a in every]}')
print(f'voxel_render_sites: {checks} checks, {failed} failed')
sys.exit(1 if failed else 0)
