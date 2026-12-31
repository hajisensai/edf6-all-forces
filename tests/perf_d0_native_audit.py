"""Read the supported EDF.dll and prove what src/perf_d0.cpp hooks: every chained call site is a near call to the function
its constant names, the ring's reserve function starts with the bytes the detour moves (none of them depends on its place),
the Commander's vtable slot holds the callback, and the render commands it tells apart are the ones the recorders put into
the ring.

No binary is loaded or executed. Missing --dll skips with 77.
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
source = (Path(__file__).resolve().parents[1] / 'src' / 'perf_d0.cpp').read_text(encoding='utf-8')
code = next((s.VirtualAddress, s.VirtualAddress + s.Misc_VirtualSize) for s in pe.sections if s.Name.startswith(b'.text'))


def value(name: str) -> int:
    return int(re.search(r'\b' + name + r'=(0x[0-9A-Fa-f]+|\d+)\b', source).group(1), 0)


def values(name: str) -> list[int]:
    body = re.search(r'\b' + name + r'\[\]=\{([^}]+)\}', source).group(1)
    return [int(t.strip(), 0) for t in body.split(',')]


def call(at: int, target: int) -> None:
    assert binary[at] == 0xE8 and at + 5 + struct.unpack_from('<i', binary, at + 1)[0] == target, (hex(at), hex(target))


checked = 0
for sites, target in ((['kCommandReadCall'], 'kCommandRead'), (['kUpdateCall'], 'kUpdate'), (['kDrawCall'], 'kDraw'),
                      (['kJobsCall'], 'kJobs'), (['kFrontEndCall'], 'kScopeEnd'), (['kResolveCall'], 'kResolve'),
                      (['kUiCall'], 'kUi'), (['kPoseCall'], 'kBounds')):
    for site in sites:
        call(value(site), value(target))
        checked += 1
for sites, target in (('kSubmitCalls', 'kSubmit'), ('kBatchCalls', 'kBatch')):
    for site in values(sites):
        call(site, value(target))
        checked += 1
# Every call of the batch function is in the list: one left out would be timed as whatever came before it.
batch = value('kBatch')
found = {m.start() + code[0] for m in re.finditer(b'\xE8', binary[code[0]:code[1]])
         if m.start() + code[0] + 5 + struct.unpack_from('<i', binary, m.start() + code[0] + 1)[0] == batch}
assert found == set(values('kBatchCalls')), [hex(x) for x in found]

reserve = value('kReserve')
moved = bytes(values('kReserveCode'))
assert binary[reserve:reserve + len(moved)] == moved
# mov [rsp+8],rbx / push rdi / sub rsp,20h / mov eax,[rcx+48h] / mov edi,edx, then the next whole instruction (mov rbx,rcx)
assert len(moved) >= 14 and binary[reserve + len(moved):reserve + len(moved) + 3] == b'\x48\x8B\xD9'
base = pe.OPTIONAL_HEADER.ImageBase
assert struct.unpack_from('<Q', binary, value('kCommanderSlot'))[0] == base + 0x11E2120

# The recorders load a command's address with lea r, [rip+rel]: each one told apart is loaded somewhere in the code.
loads = set()
text = binary[code[0]:code[1]]
for m in re.finditer(rb'[\x48\x4C]\x8D[\x05\x0D\x15\x1D\x25\x2D\x35\x3D]', text):
    at = m.start() + code[0]
    loads.add(at + 7 + struct.unpack_from('<i', binary, at + 3)[0])
for command in [value('kPresentCommand'), value('kFlushCommand'), *values('kViewCommands'), *values('kPostCommands')]:
    assert command in loads, hex(command)
    checked += 1
print(f'perf d0 anchors: {checked} proved')
