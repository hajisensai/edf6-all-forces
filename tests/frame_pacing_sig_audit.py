"""The two waits src/frame_pacing.cpp redirects, checked against the real EDF.dll read as a file (never loaded): each
site is `call [Sleep]` with the argument load the plugin compares before it, both import slots are KERNEL32's Sleep,
and the loops around them are the ones the comments describe (the window thread's loop back to its pump, the frame
step's loop back to its tick count 0x11DAE60), and the tick clock TickWait reads to wait for the next boundary
(0x11DAE60 byte for byte, its base 0x2139D10 set from QPC at start-up, its last boundary 0x2139D18, the period
freq*100/5994 frame_pacing_logic.h repeats); the render fence loop 0x111CC20 whose zero-timeout poll FenceWait replaces
(an auto-reset event of its own, the 1 s message pump, Sleep(0)); and the device init the frame latency is set after
(its only call, the renderer's device at +0x80 QI'd for IDXGIDevice1, the one D3D11CreateDevice). An EDF.dll path as the argument, else the game gamedir finds; exit 77
(skipped) without one."""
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
    print(f'SKIP: EDF.dll {pe.FILE_HEADER.TimeDateStamp:#x} is not the one the signatures are for')
    raise SystemExit(77)
pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT']])
img = pe.get_memory_mapped_image()
base = pe.OPTIONAL_HEADER.ImageBase
imports = {i.address - base: (d.dll.decode().upper(), (i.name or b'').decode())
           for d in pe.DIRECTORY_ENTRY_IMPORT for i in d.imports}
src = open(os.path.join(ROOT, 'src', 'frame_pacing.cpp'), encoding='utf-8').read()
checks = 0


def check(ok: bool, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


consts = {m[0]: int(m[1], 16) for m in re.findall(r'\b(k\w+)=(0x[0-9A-Fa-f]+)\b', src)}
arrays = {name: bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})', body))
          for name, body in re.findall(r'\b(k\w+(?:Sig|Arg))\[\]=\{([^}]*)\}', src)}
msaa_sites = {'kMsaaDefaultSig': 0x7006BE, 'kMsaaParamSig': 0x11A33C7, 'kMsaaDescSig': 0x111B527,
              'kMsaaEndSig': 0x111B7D3, 'kMsaaChainSig': 0x111B362}
check(set(arrays) == {'kPumpArg', 'kTickArg', 'kPumpSig', 'kTickSig', 'kTickBranchSig', 'kTickCountSig', 'kFenceLoopSig', 'kFencePollSig', *msaa_sites},
      f'the signature arrays: {sorted(arrays)}')
for key, rva in msaa_sites.items():
    expected = arrays[key]
    check(len(expected) >= 7 and img[rva:rva+len(expected)] == expected and
          f'!edf::Matches(image,0x{rva:X},{key},sizeof({key}))' in src, f'MSAA verifies {key} at {rva:#x}')
check(arrays['kMsaaDefaultSig'] == bytes.fromhex('c745e808000000c745ecffffffff'), 'default 8x with standard pattern')
check(img[0x11A33B2:0x11A33B7] == bytes.fromhex('488d542430') and
      img[0x111B44C:0x111B44F] == bytes.fromhex('4c8bf2') and
      arrays['kMsaaDescSig'] == bytes.fromhex('498b4610488945d3'), 'SampleDesc starts at parameter offset +0x10')
check(img[0x111B28D:0x111B291] == bytes.fromhex('84d27455') and
      img[0x111B2CE:0x111B2D8] == bytes.fromhex('8b44244cffc33bd876c8') and
      img[0x111B2E6:0x111B2EF] == bytes.fromhex('48c744244c01000000'), 'native AA support loop and disabled path')
check(arrays['kMsaaChainSig'] == b'\x48\x89\x9f' + struct.pack('<I', consts['kRendererChain']),
      'store the actual swap chain in the renderer')


def rel_target(at: int, length: int) -> int:
    return at + length + struct.unpack_from('<i', img, at + length - 4)[0]


def numbers(name):
    text = re.search(r'\b' + name + r'\[\]=\{([^}]+)\}', src)[1]
    return [int(s, 0) for s in text.split(',')]


# Exact world scopes, not a global change to ID3D11DeviceContext.
sites = numbers('kFlushSites')
command = consts['kCommander']
check(struct.unpack_from('<Q', img, consts['kCommanderSlot'])[0] == base+command, 'world commander slot')
check(img[command:command+3] == bytes.fromhex('83fa09'), 'commander command in edx')
check(struct.unpack_from('<10I', img, consts['kCommandTable']) == tuple(numbers('kCommands')), 'command jump table')
flush = bytes(numbers('kFlushCall'))
check(flush == bytes.fromhex('498b4510488b4808488b01ff9078030000'), 'native immediate context slot 111')
check(len(set(sites)) == 9 and all(img[r-11:r+6] == flush for r in sites), 'nine world Flush calls')
check(sites[-1] == 0x11E4101 and rel_target(0x11E41F0, 5) == sites[-1]-11, 'command 5 shares the draw flush')
check(img[0x11E41D6:0x11E41DC] == bytes.fromhex('ff90e0000000'), 'occlusion query End before flush')
check(rel_target(0x11E4244, 5) == 0x1631790, 'query reads retained')
check(img[0x1118AC0:0x1118ACE] == bytes.fromhex('488b4908488b0148ffa078030000'), 'frame-end Flush untouched')
site = consts['kProcessSite']
check(img[site-10:site+5] == bytes(numbers('kProcessCall')) and rel_target(site, 5) == consts['kProcess'],
      'world visibility call')
check(imports[rel_target(consts['kProcess'], 6)][1] == '?processVisibility@Camera@Umbra@@QEAAXPEAVCommander@2@@Z',
      'Umbra camera processes one commander')


for site, name in (('kPumpSleep', 'Pump'), ('kTickSleep', 'Tick')):
    rva = consts[site]
    sig, arg = arrays[f'k{name}Sig'], arrays[f'k{name}Arg']
    check(img[rva:rva + 6] == sig, f'{site} {rva:#x}: {img[rva:rva + 6].hex(" ")} != {sig.hex(" ")}')
    check(img[rva - len(arg):rva] == arg, f'{site}: the argument load before it {img[rva - len(arg):rva].hex(" ")}')
    slot = rel_target(rva, 6)
    check(imports.get(slot) == ('KERNEL32.DLL', 'Sleep'), f'{site}: its import slot {slot:#x} is {imports.get(slot)}')
check(img[consts['kPumpSleep'] - 2:consts['kPumpSleep']] == b'\x33\xc9', 'the window thread sleeps 0 ms')
check(img[consts['kTickSleep'] - 5:consts['kTickSleep']] == b'\xb9\x01\x00\x00\x00', 'the frame step sleeps 1 ms')

# The window thread's loop 0x1184480..0x11844F4: its pump 0x1183880, the wait, then `cmp byte [rdi+0x29],0; je` back.
after = consts['kPumpSleep'] + 6
check(img[after:after + 4] == b'\x80\x7f\x29\x00' and img[after + 4] == 0x74 and
      after + 6 + struct.unpack_from('<b', img, after + 5)[0] == 0x1184480, 'the window loop goes back after the wait')
check(img[0x11844D8] == 0xE8 and rel_target(0x11844D8, 5) == 0x1183880, 'the window loop pumps through 0x1183880')
# The frame step: the wait, `call 0x11DAE60` (the 1/60 s ticks since the last frame), `test eax,eax; je` back to the wait.
after = consts['kTickSleep'] + 6
check(img[after] == 0xE8 and rel_target(after, 5) == 0x11DAE60, 'the frame step counts its ticks after the wait')
je = after + 5 + 4   # mov ebx,eax (2) + test eax,eax (2)
check(img[je] == 0x74 and je + 2 + struct.unpack_from('<b', img, je + 1)[0] == consts['kTickSleep'] - 5,
      'the frame step waits again while no tick has passed')
# That `je` is what EDF6VR / an FPS unlimiter blanks with the wait (frame_pacing_logic.h ForeignTickWait).
check(consts['kTickBranch'] == je and img[je:je + 2] == arrays['kTickBranchSig'],
      f"kTickBranch {consts['kTickBranch']:#x} is the loop's je {je:#x} ({img[je:je + 2].hex(' ')})")
# Both calls in the frame step go to the tick clock (0x11A2F4F before the loop, 0x11A2F6B after the wait).
check(img[0x11A2F4F] == 0xE8 and rel_target(0x11A2F4F, 5) == consts['kTickCount'], 'the frame step counts its ticks first')
check(rel_target(after, 5) == consts['kTickCount'], 'the call after the wait is kTickCount')

# The tick clock TickWait reads (frame_pacing_logic.h): the whole function is the signature the plugin compares, and
# what it does is what the header repeats.
tc = consts['kTickCount']
sig = arrays['kTickCountSig']
check(img[tc:tc + len(sig)] == sig, f'kTickCount {tc:#x}: the function is not kTickCountSig')
check(img[tc + len(sig) - 1] == 0xC3 and img[tc + len(sig)] == 0xCC, 'kTickCountSig is the function to its ret')


def rip(at: int, length: int) -> int:   # the rip-relative operand of the instruction at `at`
    return at + length + struct.unpack_from('<i', img, at + length - 4)[0]


check(img[tc + 6:tc + 9] == b'\x48\x8d\x0d' and rip(tc + 6, 7) == consts['kTickBase'], 'lea rcx,[kTickBase]')
check(img[tc + 13] == 0xE8 and rel_target(tc + 13, 5) == 0x66CD0, 'elapsed = 0x66CD0(&kTickBase)')
qpc_slot = rip(0x66CDE, 6)
check(img[0x66CDE:0x66CE0] == b'\xff\x15' and imports.get(qpc_slot) == ('KERNEL32.DLL', 'QueryPerformanceCounter'),
      '0x66CD0 reads QueryPerformanceCounter')
check(img[0x66CE9:0x66CEC] == b'\x48\x2b\x03', '0x66CD0 subtracts the reading at its argument: QPC - base')
check(img[tc + 21] == 0xE8 and rel_target(tc + 21, 5) == 0x66D60, 'the period from 0x66D60')
check(img[0x66D69:0x66D6B] == b'\xff\x15' and
      imports.get(rip(0x66D69, 6)) == ('KERNEL32.DLL', 'QueryPerformanceFrequency'), '0x66D60 is QueryPerformanceFrequency')
check(img[tc + 26:tc + 29] == b'\x4c\x8b\x05' and rip(tc + 26, 7) == consts['kTickLast'], 'mov r8,[kTickLast]')
check(img[tc + 33:tc + 37] == b'\x48\x6b\xc8\x64', 'freq*100')
magic = struct.unpack_from('<Q', img, tc + 42)[0]
check(img[tc + 40:tc + 42] == b'\x48\xb8' and img[tc + 61:tc + 65] == b'\x49\xc1\xe9\x0c', 'the multiply-shift by 76')
check(magic == -(-(1 << 76) // 5994) and (magic * 5994 - (1 << 76)) < (1 << 12),
      f'{magic:#x} >> 76 is an exact division by 5994 for every 64-bit numerator')
check(re.search(r'freq\*100u/5994u', open(os.path.join(ROOT, 'src', 'frame_pacing_logic.h'), encoding='utf-8').read())
      is not None, 'frame_pacing_logic.h TickPeriod divides by the same 5994')
check(img[tc + 84:tc + 87] == b'\x4c\x89\x05' and rip(tc + 84, 7) == consts['kTickLast'], 'mov [kTickLast],r8 (last += n*period)')
# kTickBase is set from QPC at start-up: a CRT initializer (0x316B0) and the game's init (0x11DAED0 from 0x11A3796).
for fn, sub in ((0x316B0, 0x66CA0), (0x11DAED0, 0x66CC0)):
    check(img[fn:fn + 3] == b'\x48\x8d\x0d' and rip(fn, 7) == consts['kTickBase'] and img[fn + 7] == 0xE9 and
          rel_target(fn + 7, 5) == sub, f'{fn:#x} hands kTickBase to {sub:#x}')
check(imports.get(rip(0x66CA9, 6)) == ('KERNEL32.DLL', 'QueryPerformanceCounter') and
      imports.get(rip(0x66CC0, 7)) == ('KERNEL32.DLL', 'QueryPerformanceCounter'), 'both store a QPC reading')
check(img[0x11A3796] == 0xE8 and rel_target(0x11A3796, 5) == 0x11DAED0, 'the game init resets kTickBase')
check(re.search(r'image\+kTickBase', src) and re.search(r'image\+kTickLast', src) and
      re.search(r'image,kTickCount,kTickCountSig', src), 'TickWait reads the words install compared the clock for')

# Each wait hooked at its own site: the window thread's must wake on input (PumpWait), the frame step's need not.
for site, sig, hook in (('kPumpSleep', 'kPumpSig', 'PumpWait'), ('kTickSleep', 'kTickSig', 'TickWait')):
    check(re.search(rf'RedirectImportCall\(image\+{site},{sig},reinterpret_cast<void\*>\(&{hook}\)', src) is not None,
          f'{hook} is what {site} is redirected to')
# The render fence 0x111CC20 (FenceWait): an auto-reset event of its own, a signal command for the render thread, then
# `while(!0x50E00(&event)){ if(stopwatch > 1 s) pump; Sleep(0); }`.
fence, poll, loop = consts['kFenceCall'], consts['kFencePoll'], consts['kFenceLoop']
check(img[loop:loop + len(arrays['kFenceLoopSig'])] == arrays['kFenceLoopSig'], f'kFenceLoop {loop:#x} is kFenceLoopSig')
check(img[poll:poll + len(arrays['kFencePollSig'])] == arrays['kFencePollSig'], f'kFencePoll {poll:#x} is kFencePollSig')
check(fence == loop + 16 and img[fence] == 0xE8 and rel_target(fence, 5) == poll, 'kFenceCall is the loop\'s call to kFencePoll')
check(imports.get(rip(loop + 2, 6)) == ('KERNEL32.DLL', 'Sleep') and img[loop:loop + 2] == b'\x33\xc9', 'the loop sleeps 0 ms')
check(imports.get(rip(poll + 9, 6)) == ('KERNEL32.DLL', 'WaitForSingleObject') and img[poll + 7:poll + 9] == b'\x33\xd2',
      'kFencePoll is WaitForSingleObject([rcx], 0)')
check(img[poll + 15:poll + 20] == b'\x85\xc0\x0f\x94\xc0', 'kFencePoll returns al = (WAIT_OBJECT_0), FenceWait the same')
je = fence + 7
check(img[je] == 0x74 and je + 2 + struct.unpack_from('<b', img, je + 1)[0] == 0x111CCE0, 'the loop goes back to its stopwatch')
check(img[0x111CCE8] == 0xE8 and rel_target(0x111CCE8, 5) == 0x66D00 and img[0x111CCD5:0x111CCD9] == b'\xf3\x0f\x10\x35' and
      struct.unpack_from('<f', img, rip(0x111CCD5, 8))[0] == 1.0, 'the loop pumps messages past 1 s on its stopwatch')
check(imports.get(rip(0x111CD19, 6)) == ('USER32.dll'.upper(), 'PeekMessageW'), 'the pump is PeekMessageW')
check(img[0x111CCC4:0x111CCD1] == b'\x48\x8d\x8c\x24\x80\x00\x00\x00\xe8' + struct.pack('<i', poll - 0x111CCD1),
      'the first poll before the loop is the same event, left as it is')
check(img[0x111CC45:0x111CC4D] == b'\x48\x8d\x8c\x24\x80\x00\x00\x00' and img[0x111CC40:0x111CC45] == b'\x45\x33\xc0\x33\xd2' and
      rel_target(0x111CC4D, 5) == 0x50D10, 'the event at [rsp+80h] is made by 0x50D10(edx=0, r8=0)')
check(imports.get(rip(0x50D51, 6)) == ('KERNEL32.DLL', 'CreateEventW') and img[0x50D40:0x50D4A] == b'\x83\xfd\x01\x44\x8b\xc6\x40\x0f\x94\xc7',
      '0x50D10 is CreateEventW(0, manual = (edx == 1), initial = r8): auto-reset, not signalled')
check(img[0x11A305A] == 0xE8 and rel_target(0x11A305A, 5) == 0x111CC20, 'the main loop waits on the fence every frame')
check(re.search(r'RedirectCall\(image\+kFenceCall,image\+kFencePoll,reinterpret_cast<void\*>\(&FenceWait\)', src) and
      re.search(r'Matches\(image,kFenceLoop,kFenceLoopSig', src) and re.search(r'Matches\(image,kFencePoll,kFencePollSig', src),
      'FenceWait goes in at kFenceCall only after both signatures match')
check(re.search(r'if\(WaitForSingleObject\(\*event,kFenceWaitMs\)!=WAIT_OBJECT_0\)return false;\s*fencesPassed\.fetch_add\([^;]*;\s*return true;', src),
      'FenceWait keeps kFencePoll\'s result, a passed fence counted')
check(rel_target(0x11A305A, 5) == consts['kFence'] and re.search(r'image\+kFence\)\(image\+kRenderer\)', src),
      'WaitRenderFence is the main loop\'s own wait, on the same renderer')

# The device init (InstallFrameLatency): 0x111B420 is called once, from 0x11A33DF, with the renderer; it keeps the
# renderer in rdi and QIs its device [rdi+80h] for IDXGIDevice1 (only for GetAdapter); the only D3D11CreateDevice.
init, call = consts['kDeviceInit'], consts['kDeviceInitCall']
check(img[call] == 0xE8 and rel_target(call, 5) == init, 'kDeviceInitCall calls kDeviceInit')
check(img[call - 0x24:call - 0x1D] == b'\x48\x8d\x0d' + struct.pack('<i', consts['kRenderer'] - (call - 0x1D)),
      'the device init is given the renderer kRenderer')
check(img[init + 0x2F:init + 0x32] == b'\x48\x8b\xf9', 'the device init keeps the renderer in rdi')
check(img[0x111B63C:0x111B643] == b'\x48\x8b\x8f' + struct.pack('<I', consts['kRendererDevice']), 'mov rcx,[rdi+kRendererDevice]')
iid = rip(0x111B64A, 7)
check(img[iid:iid + 16] == bytes.fromhex('0f97db777662ba48ba28070143b4392c'), f'{iid:#x} is IID_IDXGIDevice1')
check(imports.get(rip(0x12DAED0, 6)) == ('D3D11.DLL', 'D3D11CreateDevice') and img[0x111B595] == 0xE8 and
      rel_target(0x111B595, 5) == 0x12DAED0, 'the device init makes the device with D3D11CreateDevice')
text = pe.sections[0]
tb, te = text.VirtualAddress, text.VirtualAddress + text.Misc_VirtualSize
for target, only in ((init, call), (0x12DAED0, 0x111B595)):
    hits = [tb + m.start() for m in re.finditer(b'\xe8', img[tb:te])
            if rel_target(tb + m.start(), 5) == target]
    check(hits == [only], f'{target:#x} is called only from {only:#x}: {[hex(h) for h in hits]}')
check(re.search(r'RedirectCall\(image\+kDeviceInitCall,image\+kDeviceInit,reinterpret_cast<void\*>\(&DeviceInitHook\)', src),
      'DeviceInitHook is what kDeviceInitCall is redirected to')
# These are visual dimensions only. Retain the native width/height pair
# used for settings, client coordinates and physical monitor enumeration.
surface = open(os.path.join(ROOT,'src','frame_pacing_surface.inc'),encoding='utf-8').read()
def signature(start, length):
    result=2166136261
    for byte in img[start:start+length]:
        result=((result^byte)*16777619)&0xffffffff
    return result

visual = {
    0x1183310:{0x1118473,0x111B48D,0x111C62A,0x111C8A7,0x1127546,0x11A30BC,0x7D5BD0,0x95D989,0x95DE95,0x95E253},
    0x1183260:{0xF7F32,0x70584C,0x705BA6,0x7D89FC,0x801596,0x118D8C2,0x118E995},
    0x11832A0:{0xF7F23,0x1120FA6,0x118D8B5,0x118E988},
}
def site_rows(name):
    table = re.search(r'\b'+name+r'\[\]=\{([\s\S]*?)\n\};',surface)[1]
    return [tuple(int(x,16) for x in row)
            for row in re.findall(r'\{0x([\dA-F]+),0x([\dA-F]+),0x([\dA-F]+)\}',table)]

sites=site_rows('kSites')
check(len(sites)==21 and len(set(a for a,_,_ in sites))==21, 'complete visual size call set')
for site,callee,stamp in sites:
    check(site in visual.get(callee,set()) and img[site]==0xe8 and rel_target(site,5)==callee and
          signature(site-8,13)==stamp,f'visual size arguments and target {site:X}')
# The offset calls are independent of dimensions. Check both the
# argument setup and the instructions immediately after each getter.
origins = {
    0x1183250:{0xF7F3E,0x705858,0x705BB2,0x7D90B7,0x111B37B,0x111BE72,0x111C636,0x111C8B3,0x118D8CE,0x118E9A1},
    0x1183290:{0xF7F37,0x705851,0x705BAB,0x7D90BE,0x111B373,0x111BE6A,0x111C62F,0x111C8AC,0x118D8C7,0x118E99A},
}
offsets=site_rows('kOrigins')
check(len(offsets)==20 and len({a for a,_,_ in sites+offsets})==41,'unique paired visual origins')
for site,callee,stamp in offsets:
    check(site in origins.get(callee,set()) and img[site]==0xe8 and rel_target(site,5)==callee and
          signature(site-8,18)==stamp,f'visual offset result and target {site:X}')
for call,expected in ((0x8150D5,0x1183250),(0x8150E4,0x1183290),(0x967DCE,0x1183290),(0x96A5CF,0x1183290)):
    check(call not in origins[expected] and rel_target(call,5)==expected,f'physical input offset retained {call:X}')
check(struct.unpack_from('<f',img,0x1812138)[0]*1080-1920 < 0.001 and
      int(struct.unpack_from('<f',img,0x1812138)[0]*1080)==1920,'16:9 content at 1080')
for addr,length in ((0x1183310,17),(0x1183260,43),(0x11832A0,17),(0x11997D1,16),
                    (0x1183250,16),(0x1183290,16),(0x111B369,26),(0x11997B3,51)):
    check(f'0x{signature(addr,length):08X}' in surface,f'surface getter or slot layout {addr:X}')
for native in (0xDE0C3,0x7C6EFA,0x111A9A7,0x111C464,0x111C788,0x814FFB,0x967DA5,0x96A5A4):
    check(native not in visual[0x1183310] and rel_target(native,5)==0x1183310,f'physical measurement retained {native:X}')
for site,callee in ((0x1198C86,0x11997A0),(0x1195B8B,0x11997A0),
                    (0x1199889,0x1121F70),(0x11998AD,0x1121F70),(0x11998D1,0x1121F70),
                    (0x119990B,0x1121F70),(0x119992F,0x1121F70),
                    (0x1199991,0x1121E00),(0x11999B5,0x1121E00),
                    (0x11296EA,0x1121F70),(0x11297EB,0x1121F70),(0x1129B4A,0x1121F70),(0x1129BB9,0x1121F70)):
    check(img[site]==0xe8 and rel_target(site,5)==callee,f'camera target factory {site:X}')
# Calls that replay a material's command list inside world views.
material = open(os.path.join(ROOT, 'src', 'native_material.h'), encoding='utf-8').read()
for site in (0x10FF59C, 0x10FF77C, 0x10FF8FE, 0x10FFA3D, 0x1154736, 0x1154B46, 0x115521E, 0x115579F, 0x1155A2D):
    check(f'0x{site:X}' in src and img[site] == 0xe8 and rel_target(site, 5) == 0x1151330,
          f'material dispatcher {site:X}')
for slot, handler in ((0x1A3C838, 0x1145000), (0x1A3C850, 0x1145180), (0x1A3C868, 0x1144D80),
                      (0x1A3C820, 0x1144EA0), (0x1A3C7F0, 0x11452A0)):
    check(struct.unpack_from('<Q', img, slot)[0] == base+handler, f'binding handler {slot:X}')
for begin, end in ((0x1151330, 0x11513AD), (0x1145000, 0x1145180), (0x1145180, 0x11452A0), (0x111F3E0, 0x111F56C),
                   (0x1144D80, 0x1144EA0), (0x1144EA0, 0x1144FF8), (0x11452A0, 0x11453E0)):
    h = 2166136261
    for byte in img[begin:end]:
        h = ((h ^ byte)*16777619) & 0xffffffff
    check(f'0x{h:X}' in material, f'material signature {begin:X}')

# An authorised E8 redirect covers exactly five bytes of each UI ribbon
# producer. Both complete functions and everything outside the calls remain
# byte-verified in the runtime guard, including the final stream dispatch.
trails = open(os.path.join(ROOT, 'src', 'gpufx', 'gpufx_ui12_trails_game.inc'), encoding='utf-8').read()
for start, end, site in ((0x11544F0, 0x11548E4, 0x1154736), (0x11548F0, 0x1154E30, 0x1154B46)):
    check(f'FrameMaterialRedirect(0x{site:X})' in trails, f'owned UI material at {site:X}')
    for a, b in ((start, end), (start, site), (site+5, end)):
        check(f'Match(0x{a:X},0x{b-a:X},0x{signature(a,b-a):08X})' in trails,
              f'UI producer span {a:X} through {b-1:X}')
for site, expected in ((0x1154898, 0x113D4D0), (0x1154E1B, 0x113D470), (0x1155CDE, 0x113D470)):
    check(img[site] == 0xE8 and rel_target(site, 5) == expected, f'UI strip submit {site:X}')
# A missing native writer invalidates the proof for all duplicate suppression.
# Enumerate the engine's actual call targets independently of the C++ list.
bones = open(os.path.join(ROOT, 'src', 'native_bone_update.cpp'), encoding='utf-8').read()
writes = [int(n, 0) for n in re.search(r'\bkWrites\[\]=\{([^}]+)\}', bones)[1].split(',')]
hits = [tb + m.start() for m in re.finditer(b'\xe8', img[tb:te])
        if rel_target(tb + m.start(), 5) == 0x113D240]
check(sorted(writes) == hits and len(hits) == 5, f'complete native buffer writer set: {[hex(h) for h in hits]}')
check('kUpdateBuffer=0x113D240' in bones and 'kUpload=0x113F860' in bones, 'upload and write destinations')
skin = [tb + m.start() for m in re.finditer(b'\xe8', img[tb:te])
        if rel_target(tb + m.start(), 5) == 0x11009A0]
check(skin == [0x6C2C8A, 0x1102F2E, 0x1104131] and all(f'0x{site:X}' in bones for site in skin),
      f'complete native skinning call set: {[hex(h) for h in skin]}')
check('kConstantUpload=0x1144EDC' in bones and '0x927D20E0' in bones and
      img[0x1144ED1:0x1144EDD] == bytes.fromhex('4c8b4730488bcfc6474800e8') and
      rel_target(0x1144EDC, 5) == 0x113F860 and img[0x1144EE1:0x1144EE5] == bytes.fromhex('4c8b4720'),
      'material upload follows dirty clear and precedes binding lookup')
for site in (0x1103F78, 0x6C3073):
    check(f'0x{site:X}' in bones and img[site] == 0xe8 and rel_target(site, 5) == 0x113F860,
          f'rigid transform upload {site:X}')
scene = open(os.path.join(ROOT, 'src', 'native_bone_record.h'), encoding='utf-8').read()
walk = bytes(int(n, 0) for n in re.search(r'\bkLoop\[\]=\{([^}]+)\}', scene)[1].split(','))
check('kSite=0x1197950' in scene and img[0x1197950:0x1197962] == walk,
      'System_RecordDraw: live scene pointer, vtable slot 3, cursor and back-edge')
for begin, size in ((0x1197939, 0x73), (0x1198017, 0x16), (0x6C06F7, 0x21),
                    (0x1103F78-32, 53), (0x6C3073-32, 53), (0x113F520, 0xAA), (0x113F860, 0x30),
                    (0x113D240, 0xB), (0x11009A0, 0x1EF), (0x1104131-12, 0x16),
                    (0x6C2C72, 0x3E), (0x1102F12, 0x40)):
    h = 2166136261
    for byte in img[begin:begin+size]:
        h = ((h ^ byte)*16777619) & 0xffffffff
    check(f'0x{h:08X}' in bones, f'pose upload signature {begin:X}')
# HUD D24S8 and secondary colour must use the scene sample pair, even on flip.
check(img[0x7034A2:0x7034B4] == bytes.fromhex('488d542460488bd9488b4820488b01ff5060') and
      img[0x7034D5:0x7034DA] == bytes.fromhex('488b44247c'), 'HUD gets swap chain sample count AND quality')
check(img[0x703504:0x703514] == bytes.fromhex('c744245040000000c74424402d000000') and
      rel_target(0x703514, 5) == 0x1121E00, 'D24S8 depth-stencil constructor')
check(img[0x1120DDB:0x1120DE8] == bytes.fromhex('488b03488d55e7488bcbff5060'), 'secondary view description')
check(img[0x11256DD:0x11256F1] == bytes.fromhex('4c8b8bc80600004c8d442448ba07000000498bcc') and
      rel_target(0x11256F1, 5) == rel_target(0x1125777, 5) == 0x113E710 and
      img[0x1125722:0x112572A] == bytes.fromhex('c7442428fc010000') and
      rel_target(0x1125745, 5) == 0x113D390, 'colour-only clear followed by depth rebind')
print(f'frame pacing signatures: {checks} checks ok')
