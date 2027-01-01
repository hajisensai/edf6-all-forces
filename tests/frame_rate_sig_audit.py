"""The sites src/frame_rate.cpp (unlimited frame rate, stage 2, docs/re/unlimited-fps-re.md) patches, checked against the
real EDF.dll read as a file (never loaded): the main loop's two tick counts and the `mov ebx,eax` after each (the gate);
Application::Update's per-call work (SteamAPI_RunCallbacks, 0x788460, EOS_Platform_Tick through 0x12ADB30, the map's
wind time, the hold-off count Application+0x6C) and what it is given ({dt, n} in r14, Application in rsi); System::Update's
call and the wrapper update's call with their arguments; the wrapper table 0x7CDC0 walks (4 players of 0xDD0, 146
wrappers of 0x18 from +8, the menu-key masks after them) and the wrapper update 0x1182BC0's field layout ClearForUi
relies on; the mouse's and the wheel's takes in the input callback and the accumulator's cleared value; the sync interval
`sete dl` passed to 0x111D890, its only call; the load count 0x2139AB0+0x34 (its add, its callers, its set-to-0s, the job
thread's read). An EDF.dll path as the argument, else the game gamedir finds; exit 77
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
src = open(os.path.join(ROOT, 'src', 'frame_rate.cpp'), encoding='utf-8').read()
pacing = open(os.path.join(ROOT, 'src', 'frame_pacing.cpp'), encoding='utf-8').read()
checks = 0


def check(ok: object, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


consts = {m[0]: int(m[1], 0) for m in re.findall(r'\b(k\w+)=(0x[0-9A-Fa-f]+|\d+)\b', src)}
arrays = {name: bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})', body))
          for name, body in re.findall(r'\b(k\w+)\[\]=\{([^}]*)\}', src)}
pconsts = {m[0]: int(m[1], 16) for m in re.findall(r'\b(k\w+)=(0x[0-9A-Fa-f]+)\b', pacing)}


def rel_target(at: int, length: int) -> int:
    return at + length + struct.unpack_from('<i', img, at + length - 4)[0]


rip = rel_target
text = pe.sections[0]
tb, te = text.VirtualAddress, text.VirtualAddress + text.Misc_VirtualSize


def direct_callers(target: int) -> list[int]:
    return [tb + m.start() for m in re.finditer(b'\xe8', img[tb:te]) if rel_target(tb + m.start(), 5) == target]


# The gate: both tick counts, each `call kTickCount; mov ebx,eax; test eax,eax; j..`, the wait between them the frame
# step's (frame_pacing.cpp kTickSleep), and the loop's n = min(n, 3) after them.
for name in ('kCountFirst', 'kCountAgain'):
    at = consts[name]
    sig = arrays[name + 'Sig']
    check(img[at:at + len(sig)] == sig, f'{name} {at:#x}: {img[at:at + len(sig)].hex(" ")} != {sig.hex(" ")}')
    check(rel_target(at, 5) == consts['kTickCount'], f'{name} calls kTickCount')
    check(img[at + 5:at + 7] == bytes.fromhex('8bd8'), f'{name}: mov ebx,eax after the call')
check(arrays['kMovEbxEdx'] == bytes.fromhex('8bda'), 'kMovEbxEdx is mov ebx,edx')
check(consts['kTickCount'] == pconsts['kTickCount'], 'the gate counts with the clock frame_pacing.cpp checks byte for byte')
first, again = consts['kCountFirst'], consts['kCountAgain']
check(first + 9 + 2 + img[first + 10] == 0x11A2F76, 'the first count goes on to the frame when it is not 0')
check(again + 9 + 2 + struct.unpack_from('<b', img, again + 10)[0] == pconsts['kTickSleep'] - 5,
      'the count after the wait waits again when it is 0 (to frame_pacing.cpp kTickSleep)')
check(img[0x11A2F76:0x11A2F78] == b'\x3b\xdd' and img[0x11A2F80:0x11A2F83] == b'\x0f\x47\xdd' and
      img[0x11A2EDA:0x11A2EDD] == b'\x8d\x6e\x03', 'n = min(n, 3) after the counts (ebp = rsi + 3)')
check(direct_callers(consts['kTickCount']) == [first, again], 'kTickCount is called only by the two counts')
# The final n: after the clamp, zeroed with dt when [rdi+9] (mov ebx,esi), then stored for Application::Update. The
# guards read the copy the store's stub keeps, so they see the n the step runs with.
fin = consts['kFinalStore']
check(img[fin:fin + 7] == arrays['kFinalStoreSig'], 'kFinalStore: mov [rsp+0BCh],ebx')
check(img[0x11A2FAC:0x11A2FB0] == bytes.fromhex('40387709') and img[0x11A2FB6:0x11A2FBB] == bytes.fromhex('0f57f68bde'),
      'the reset between the counts and kFinalStore: [rdi+9] zeroes dt and n')
check(re.search(r'Site sites\[\]=\{\{kCountFirst,.*\{kCountAgain,.*\{kFinalStore,', src), 'the gate writes its three sites together')
check(src.index('SetFramePacingGate(&GateWaitCounts)') > src.index('int written=0'), 'the wait goes to the gate only after the writes')
check('frameTicks' not in src and 'bool Steps() noexcept { return !gateOn || finalTicks; }' in src, 'the guards read the final n')
check(re.search(r'RtlAddFunctionTable', src) and re.search(r'0x01,0x04,0x01,0x00,0x04,0x42', src),
      'the gate stub registers its unwind (UWOP_ALLOC_SMALL 0x28 at offset 4)')
check(re.search(r'if\(gateWait\)', pacing) and re.search(r'tickWaitInstalled=tick;', pacing),
      'TickWait waits for the gate\'s slot when it is on')

# Application::Update 0x705530: rsi = Application, r14 = {dt, n}.
check(img[0x705556:0x70555C] == b'\x4c\x8b\xf2\x48\x8b\xf1', 'Application::Update keeps {dt, n} in r14 and itself in rsi')
check(img[0x11A3006:0x11A3009] == b'\xff\x50\x08', 'the main loop calls Application::Update through its vtable slot 1')
steam = consts['kSteamCall']
check(img[steam:steam + 6] == arrays['kSteamSig'] and
      imports.get(rel_target(steam, 6)) == ('STEAM_API64.DLL', 'SteamAPI_RunCallbacks'), 'kSteamCall is SteamAPI_RunCallbacks')
for call, target in (('kNetCall', 'kNet'), ('kEosCall', 'kEos'), ('kWindCall', 'kWind')):
    check(img[consts[call]] == 0xE8 and rel_target(consts[call], 5) == consts[target], f'{call} calls {target}')
eos = consts['kEos']
check(img[eos + 0x1D:eos + 0x1F] == b'\xff\x15' and imports.get(rel_target(eos + 0x1D, 6)) == ('EOSSDK-WIN64-SHIPPING.DLL', 'EOS_Platform_Tick'),
      f'kEos calls EOS_Platform_Tick ({imports.get(rel_target(eos + 0x1D, 6))})')
check(sorted(direct_callers(eos)) == sorted([consts['kEosCall'], 0xCD468]), 'kEos: Application::Update and the 1 s loop 0xCD468 only')
check(img[0x12341F:0x123428] == b'\xf3\x41\x0f\x58\x86\xc8\x00\x00\x00', 'kWind adds MapMgr+0xC8 (the wind step) each call')
hold = consts['kHoldOff']
check(img[hold:hold + len(arrays['kHoldOffSig'])] == arrays['kHoldOffSig'], 'kHoldOff: the +0x6C count and its dec')
check(re.search(r'0x8B,0x46,0x6C,0x41,0x83,0x7E,0x04,0x00,0x75,0x02,0x33,0xC0,0x85,0xC0,0xC3', src),
      'the hold-off leaf reads [rsi+6Ch] and n = [r14+4], 0 on a 0-tick frame')
rnd = consts['kRandomStep']
check(img[rnd:rnd + len(arrays['kRandomStepSig'])] == arrays['kRandomStepSig'], 'kRandomStep: the 34-byte seed step')
check(rel_target(rnd + 10, 7) == consts['kRandomSeed'] and rel_target(rnd + 27, 7) == consts['kRandomSeed'],
      'kRandomStep reads and writes kRandomSeed')
check(img[rnd + 34:rnd + 39] == bytes.fromhex('f30f104668'), 'after the step: movss xmm0,[rsi+68h] (rax and rcx dead)')

# The input: System::Update(rcx, xmm1 = dt, r8d = n) and the wrapper update (rcx = [kInputManager], edx = n).
sysc, wrapc = consts['kSystemCall'], consts['kWrapCall']
check(img[sysc] == 0xE8 and rel_target(sysc, 5) == consts['kSystemUpdate'], 'kSystemCall calls kSystemUpdate')
check(img[sysc - 16:sysc - 7] == b'\x45\x8b\x46\x04\xf3\x41\x0f\x10\x0e', 'System::Update gets r8d = n, xmm1 = dt')
check(img[wrapc] == 0xE8 and rel_target(wrapc, 5) == consts['kWrapUpdate'], 'kWrapCall calls kWrapUpdate')
check(img[wrapc - 11:wrapc - 7] == b'\x41\x8b\x56\x04' and img[wrapc - 7:wrapc - 4] == b'\x48\x8b\x0d' and
      rip(wrapc - 7, 7) == consts['kInputManager'], 'the wrapper update gets rcx = [kInputManager], edx = n')
check(sysc < wrapc, 'System::Update comes before the wrapper update in Application::Update')
wu = consts['kWrapUpdate']
check(img[wu:wu + 7] == b'\x48\x81\xc1' + struct.pack('<I', consts['kWrapTable']) and img[wu + 7] == 0xE9 and
      rel_target(wu + 7, 5) == 0x7CDC0, 'kWrapUpdate is `add rcx,kWrapTable; jmp 0x7CDC0`')
check(direct_callers(wu) == [wrapc], 'the wrapper update is called only from Application::Update')
# 0x7CDC0: rbx = the table; per player rsi = p * 0xDD0; wrappers at rbx+8.. updated by 0x1182BC0(edx = n).
check(img[0x7CDFD:0x7CE00] == b'\x48\x8b\xd9' and img[0x7CE37:0x7CE3E] == b'\x48\x69\xf0' + struct.pack('<I', consts['kPlayerSize']),
      'the table in rbx, players kPlayerSize apart')
check(img[0x7CE33:0x7CE37] == b'\x48\x8d\x4b' + bytes([consts['kWrapFirst']]) and rel_target(0x7CE44, 5) == 0x1182BC0,
      'the first wrapper at kWrapFirst')
check(img[0x7D042:0x7D049] == b'\x48\x8d\xa8\x50\x01\x00\x00' and img[0x7D064:0x7D06B] == b'\x48\x8d\x83\x10\x04\x00\x00' and
      img[0x7D071:0x7D078] == b'\x48\x8d\xa8\xa8\x09\x00\x00' and 0x410 + 0x9A8 == consts['kWrapEnd'] and
      img[0x7D05B:0x7D05F] == b'\x48\x83\xc7' + bytes([consts['kWrapSize']]), 'the wrappers run on to kWrapEnd, kWrapSize apart')
offs = [struct.unpack_from('<I', img, a + 3)[0] if img[a + 2] in (0x8b, 0x83) and img[a + 1] == 0x8d else struct.unpack_from('<b', img, a + 3)[0]
        for a in [0x7CE33] + [m for m in range(0x7CE49, 0x7D035) if img[m:m + 3] in (b'\x48\x8d\x4b', b'\x48\x8d\x8b')]]
check(offs == list(range(consts['kWrapFirst'], 0x2C0, consts['kWrapSize'])), f'the first 29 wrappers one after another: {offs}')
check((consts['kWrapEnd'] - consts['kWrapFirst']) // consts['kWrapSize'] == 146 and img[0x7D9C6:0x7D9CA] == b'\x41\x83\xfd' + bytes([consts['kPlayers']]),
      'kPlayers players of 146 wrappers')
# The masks: {&+0xDB8, held}, {&+0xDBC, pressed}, {&+0xDC0, repeat}, {&+0xDC4, released}.
for lea_at, fn_at, off, field in ((0x7D09F, 0x7D0B6, 0xDB8, 0x10), (0x7D0C2, 0x7D0DD, consts['kMaskPressed'], 0x11),
                                  (0x7D0E9, 0x7D107, consts['kMaskRepeat'], 0x13), (0x7D116, 0x7D134, consts['kMaskReleased'], 0x12)):
    fn = rip(fn_at, 7)
    check(img[lea_at:lea_at + 3] == b'\x48\x8d\x83' and struct.unpack_from('<I', img, lea_at + 3)[0] == off and
          img[fn:fn + 5] == b'\x0f\xb6\x41' + bytes([field]) + b'\xc3', f'the mask at {off:#x} is of wrapper byte {field:#x}')
# The merged menu inputs are separate from the players. ClearForUi must leave held in place.
for name, sites in (('kAssignedPressed', (0x7DD09, 0x7DD16, 0x7DD23, 0x7DD30)),
                    ('kAllPressed', (0x7DAA3, 0x7DAAB, 0x7DAB4, 0x7DABD))):
    for i, site in enumerate(sites):
        offset = consts[name] + (i - 1) * 4
        check(img[site:site + 6] == b'\x09\x83' + struct.pack('<I', offset),
              f'{name} merged mask {i} at {offset:#x}')
# 0x1182BC0: the source at +0 (value +0x48, held +0x4C, off +0x4D); value +0xC, held +0x10, edges +0x11/+0x12/+0x13.
bc = bytes.fromhex('4c8b01448bd24d85c0746d4180784d007566418b4048440fb64910'
                   '89410c4180784d007507410fb6404ceb0233c0884110' '66c741110000c6411300')
check(img[0x1182BC0:0x1182BC0 + len(bc)] == bc, 'the wrapper update 0x1182BC0 reads and clears the fields ClearForUi does')

# The takes: 0x11831F0(rcx = out, dl = 1) and 0x11832D0(cl = 1) in the input callback; the accumulator's cleared value.
mouse, wheel = consts['kMouseCall'], consts['kWheelCall']
check(img[mouse - 7:mouse - 5] == b'\xb2\x01' and img[mouse] == 0xE8 and rel_target(mouse, 5) == consts['kMouseTake'], 'kMouseCall: dl = 1, the mouse take')
check(img[wheel - 2:wheel] == b'\xb1\x01' and img[wheel] == 0xE8 and rel_target(wheel, 5) == consts['kWheelTake'], 'kWheelCall: cl = 1, the wheel take')
mt = consts['kMouseTake']
check(img[mt + 0x12:mt + 0x15] == b'\x0f\x28\x05' and rip(mt + 0x12, 7) == consts['kMouseCleared'] and
      img[consts['kMouseCleared']:consts['kMouseCleared'] + 16] == bytes(12) + struct.pack('<f', 1.0),
      'the mouse take clears its sum to kMouseCleared {0, 0, 0, 1}')
wt = consts['kWheelTake']
check(img[wt:wt + 0x18] == bytes.fromhex('8b05ea2dfb004533c084c98bd0410f45d08915d92dfb00c3'), 'the wheel take returns the sum, cleared when cl')

# The sync interval: `mov edx,esi; lea rcx,[renderer]; cmp [rdi+0Ch],edx; sete dl; call 0x111D890`, its only call.
sync = consts['kSyncCall']
check(img[sync - len(arrays['kSyncSig']):sync] == arrays['kSyncSig'] and rel_target(sync, 5) == consts['kSyncSubmit'], 'kSyncCall')
check(direct_callers(consts['kSyncSubmit']) == [sync], 'the sync interval is passed only at kSyncCall')

for site, target, hook in (('kNetCall', 'kNet', 'NetGuard'), ('kEosCall', 'kEos', 'EosGuard'), ('kWindCall', 'kWind', 'WindGuard'),
                           ('kSystemCall', 'kSystemUpdate', 'SystemUpdateHook'), ('kWrapCall', 'kWrapUpdate', 'WrapUpdateHook'),
                           ('kMouseCall', 'kMouseTake', 'MouseTakeHook'), ('kWheelCall', 'kWheelTake', 'WheelTakeHook'),
                           ('kSyncCall', 'kSyncSubmit', 'SyncHook'), ('kVolumeCall', 'kVolume', 'VolumeGuard')):
    check(re.search(rf'RedirectCall\(image\+{site},image\+{target},reinterpret_cast<void\*>\(&{hook}\)', src), f'{hook} at {site}')
check(re.search(r'RedirectImportCall\(image\+kSteamCall,kSteamSig,reinterpret_cast<void\*>\(&SteamGuard\)', src), 'SteamGuard at kSteamCall')

# Stage 3 (frame_rate_view.cpp): the camera step is called once, at kCameraStepCall, the last call of the tick loop (after
# every object phase, so its hook samples the tick's result); the projection 0x1197B50 -> 0x118DFF0 is shared with scope_lens.
view = open(os.path.join(ROOT, 'src', 'frame_rate_view.cpp'), encoding='utf-8').read()
vconsts = {m[0]: int(m[1], 0) for m in re.findall(r'\b(k\w+)=(0x[0-9A-Fa-f]+|\d+)\b', view)}
varrays = {name: bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})', body))
           for name, body in re.findall(r'\b(k\w+)\[\]=\{([^}]*)\}', view)}
step_call, step = vconsts['kCameraStepCall'], vconsts['kCameraStep']
check(img[step_call - 5:step_call + 5] == varrays['kCameraStepSig'] and rel_target(step_call, 5) == step, 'kCameraStepCall')
check(direct_callers(step) == [step_call], 'the camera step is called only at kCameraStepCall')
check(img[step_call + 0xE0] == 0xE9 and rel_target(step_call + 0xE0, 5) == 0x119959C, 'the camera step is in the per-viewport loop')
check(re.search(r'RedirectCall\(image\+kCameraStepCall,image\+kCameraStep,reinterpret_cast<void\*>\(&CameraStepHook\)', view), 'CameraStepHook')
# The blends go at the frame end's fence (the review of #386, 3): the main loop's call of 0x111CC20 after Application::Update.
fence_call, fence = vconsts['kFenceCall'], vconsts['kFence']
check(img[fence_call] == 0xE8 and rel_target(fence_call, 5) == fence, 'kFenceCall calls the render fence wait')
check(re.search(r'RedirectCall\(image\+kFenceCall,image\+kFence,reinterpret_cast<void\*>\(&FrameEndHook\)', view), 'FrameEndHook')
# A frame without ticks poses at System::Update's render recording (kRecordCall -> kRecordDraw), not at BeginFrame: the
# frame's object deletion 0x1195F20 comes between them. Only the System::Update call is taken; the loading / menu
# screens' calls stay the game's.
# The call site is render_record.cpp's (its single owner: the frame rate's turn, then the first person's).
record_src = open(os.path.join(ROOT, 'src', 'render_record.cpp'), encoding='utf-8').read()
rconsts = {m[0]: int(m[1], 0) for m in re.findall(r'\b(k\w+)=(0x[0-9A-Fa-f]+|\d+)\b', record_src)}
rarrays = {name: bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})', body))
           for name, body in re.findall(r'const unsigned char (k\w+)\[\]=\{(.*?)\};', record_src, re.S)}
record_call, record = rconsts['kRecordCall'], rconsts['kRecordDraw']
check(img[record_call - 14:record_call + 5] == rarrays['kRecordSig'] and rel_target(record_call, 5) == record, 'kRecordCall')
check(sorted(direct_callers(record)) == sorted([0x93C3F, 0x9D8BA, 0x9DE91, 0xBB48B, record_call]),
      'the render recording has exactly the five known callers')
deletes = [c for c in direct_callers(0x1195F20) if 0x1198DA0 <= c < record_call]
check(len(deletes) == 1, 'System::Update deletes its objects (0x1195F20) before kRecordCall')
check(re.search(r'RedirectCall\(image\+kRecordCall,image\+kRecordDraw,reinterpret_cast<void\*>\(&RecordHook\)', record_src), 'RecordHook')
check(re.search(r'Matches\(image,kRecordCall-14,kRecordSig,sizeof\(kRecordSig\)\)', record_src), 'kRecordSig checked before patching')
check('renderrecord::SetProject(renderrecord::Slot::kFrameRate,&BeforeProject);' in view, 'the frame rate poses in its render_record projection turn')
# Both branches have a single owner. The front must finish (including
# cleanup) before the window can select the back half's actual System.
hook = re.search(r'void\* RecordHook\([^)]*\) \{(.*?)\n\}',record_src,re.S)
body = re.sub(r'//[^\n]*|\s+', '', hook[1]) if hook else ''
check('}else{recordOpen=true;result=reinterpret_cast<RecordDrawFn>(image+kRecordDraw)(sys,a,b);'
      'recordOpen=false;}' in body and body.count('kRecordDraw')==1,
      'RecordHook opens the unchanged recording for its call only')
check('if(halves.front&&halves.enabled()){collecting=true;__try{halves.front(sys,a,b);}'
      '__finally{collecting=false;}void*constcopy=halves.window(sys);drawingCopy=copy!=nullptr;'
      'recordOpen=true;__try{result=halves.back(copy?copy:sys,a,b);}'
      '__finally{recordOpen=false;if(drawingCopy){drawingCopy=false;halves.complete();}}}' in body and
      body.count('recordOpen=true;')==body.count('recordOpen=false;')==2 and
      body.count('halves.front(')==body.count('halves.back(')==1,
      'RecordHook opens only the back half once, including when the original System is selected')
check('scopelens::SetBeforeProject(&ProjectHook)' in record_src and 'SetBeforeProject' not in view,
      'the projection is shared by render_record.cpp alone')
check(re.search(r'if\(first\)ProjectStart\(\);', view), 'the samples and poses at the recording\'s first projection only')
begin = re.search(r'void BeginFrame\([^)]*\) noexcept \{(.*?)\n\}', view, re.S)
check(begin and 'PoseRoot' not in begin[1] and 'frameobjects::Pose' not in begin[1] and 'PoseFrame' not in begin[1],
      'BeginFrame writes no pose')
for vt in (0x17CDF28, 0x17D0FF8, 0x17CF5B8, 0x17CF100):
    check(f'{vt:#X}'.replace('0X', '0x') in view, f'soldier vtable {vt:#x} in frame_rate_view.cpp')

# The HUD marks (docs/re/unlimited-fps-re.md §4.3.1): CharacterGhostCamera's slot 3 copies the world matrix +0x220..+0x25F
# to +0xB00..+0xB3F (the only writer of that copy), its slot 5 reads the copy, and the render thread calls slot 5:
# 0x11977F0 records {0x118D810, camera} through 0x118E500, and 0x118D810 calls [vtable+0x28].
ghost_vt, marks = vconsts['kGhostCameraVt'], vconsts['kMarks']
vt_slot = lambda vt, i: struct.unpack_from('<Q', img, vt + 8 * i)[0] - base
check((vt_slot(ghost_vt, 3), vt_slot(ghost_vt, 5)) == (0xF8210, 0xF7B80), 'kGhostCameraVt: slot 3 0xF8210, slot 5 0xF7B80')
check(all(img[0xF8248 + 14 * i:0xF8248 + 14 * i + 14][3:7] == struct.pack('<I', 0x220 + 0x10 * i) and
          img[0xF8248 + 14 * i + 7:0xF8248 + 14 * i + 14][3:7] == struct.pack('<I', marks + 0x10 * i) for i in range(4)),
      'slot 3 copies +0x220..+0x25F to kMarks at its start')
check(img[0xF7C85:0xF7C8D] == bytes.fromhex('440f10b7') + struct.pack('<I', marks), 'slot 5 reads kMarks (0xF7C85)')
check(img[0x118D98F:0x118D992] == bytes.fromhex('ff5028'), "0x118D810 calls the camera's slot 5")
# Shot recoil reaches the private display matrix only. These are the four
# world-position callers; the sight and other HUD children have separate inputs.
with open(os.path.join(ROOT,'src','gun_shake.cpp'),encoding='utf8') as f:
    gun = f.read()
project_point = int(re.search(r'\bkMarkPoint=(0x[\dA-F]+)',gun)[1],16)
mark_sites = [int(word,16) for word in re.search(r'\bkMarkCalls\[\]=\{([^}]+)\}',gun)[1].split(',')]
check(len(mark_sites)==4 and sorted(direct_callers(project_point))==sorted(mark_sites),
      'all world-marker projection terminals, no aiming path')
check(all(img[site]==0xE8 and rel_target(site,5)==project_point for site in mark_sites),
      'world marker call targets')
check(img[0xF6D40:0xF6D47]==bytes.fromhex('4c8d8960040000') and
      img[0xF6D50:0xF6D57]==bytes.fromhex('4c8d8190040000') and
      img[0xFA221:0xFA225]==bytes.fromhex('498d7030') and
      img[0xFA521:0xFA526]==bytes.fromhex('4d8d442430') and
      img[0xFAB80:0xFAB85]==bytes.fromhex('498d442430'),
      'world marker context and its +0x30 projection')
check(rel_target(0x80415F,5)==0x118DA40 and rel_target(0x8042AD,5)==0x804300 and
      img[0x118DA56:0x118DA5D]==bytes.fromhex('488d9120020000'),
      'follower gauge gets a separate projection from the source eye')
check(re.search(r'At<const unsigned char\*>\(bytes,0\)==image\+kGhostCameraVt &&\s*!std::memcmp\(bytes\+kMarks,c->cur', view) and
      re.search(r'c\.marksWritten && !std::memcmp\(bytes\+kMarks,c\.shown', view),
      'the marks copy takes the blend only over the step, and goes back only where it still holds the blend')

# R1 (docs/re/unlimited-fps-re.md §4.3.2, frame_rate_tick_pose.cpp): the hit reaction's pose call is redirected and its pose
# copy waits for the end fence. The call site and 0x6BA950 whole, the copy as 0x6BA950's tail, the blend value's address.
tick = open(os.path.join(ROOT, 'src', 'frame_rate_tick_pose.cpp'), encoding='utf-8').read()
tconsts = {m[0]: int(m[1], 0) for m in re.findall(r'\b(k\w+)=(0x[0-9A-Fa-f]+|\d+)\b', tick)}
tarrays = {name: bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})', body))
           for name, body in re.findall(r'const unsigned char (k\w+)\[\]=\{(.*?)\};', tick, re.S)}
hit_call, hit = tconsts['kHitPoseCall'], tconsts['kHitPose']
csig, fsig = tarrays['kHitPoseCallSig'], tarrays['kHitPoseSig']
check(img[hit_call - (len(csig) - 5):hit_call + 5] == csig and rel_target(hit_call, 5) == hit, 'kHitPoseCall calls kHitPose')
check(img[hit:hit + len(fsig)] == fsig, 'kHitPoseSig is 0x6BA950 whole')
tail = hit + len(fsig) - 5
check(img[tail] == 0xE9 and rel_target(tail, 5) == tconsts['kPoseCopy'], '0x6BA950 ends in jmp kPoseCopy (the copy deferred)')
for at, name in ((0x6BA985, 'kAnimBlend'), (0x6BA993, 'kAnimSet'), (0x6BA9A2, 'kRootRecord'), (0x6BA9AE, 'kBounds')):
    check(img[at] == 0xE8 and rel_target(at, 5) == tconsts[name], f'0x6BA950 calls {name} at {at:#x}')
check(rip(0x6BA976, 8) == tconsts['kBlendValue'], 'kBlendValue is the float 0x6BA950 blends with')
event_args, event_call = tconsts['kEventArgs'], tconsts['kEventPoseCall']
args, call_sig = tarrays['kEventArgsSig'], tarrays['kEventPoseCallSig']
check(img[event_args:event_args + len(args)] == args and args[:3] == bytes.fromhex('488d8b')
      and struct.unpack_from('<I', args, 3)[0] == tconsts['kEventModel'],
      'event reposition takes owner + kEventModel and the stack matrix')
check(img[event_call - (len(call_sig) - 5):event_call + 5] == call_sig and rel_target(event_call, 5) == hit,
      'event animation call invokes the same pose function')
check(struct.unpack_from('<I', csig, 3)[0] == tconsts['kBody'], 'soldier reposition takes owner + kBody')
for site, offset in [('kHitPoseCall', 'kBody'), ('kEventPoseCall', 'kEventModel')]:
    check(f'Matches({site}-(sizeof({site}Sig)-5),{site}Sig,sizeof({site}Sig))' in tick and
          f'RedirectCall(image+{site},image+kHitPose,reinterpret_cast<void*>(&Reposition<{offset}>)' in tick,
          f'{site} checks its own signature and uses the matching owner')
check('if(!Matches(kHitPose,kHitPoseSig,sizeof(kHitPoseSig)))' in tick and
      'Matches(kEventArgs,kEventArgsSig,sizeof(kEventArgsSig))' in tick, 'runtime verifies the callee and event arguments')

# MapObject_Trees dispatches damage to per-tree collision entries. Their boolean slot 4 is distinct from the
# TreeSkinningModel render callback with the same slot index. Broken-tree drawing is built from the queued entry in slot 3.
check(img[0x14AF7A:0x14AF7D] == bytes.fromhex('ff5068') and vt_slot(0x176BB40, 13) == 0x149840 and
      img[0x149840:0x149847] == bytes.fromhex('488b0148ff6070') and vt_slot(0x176BB40, 14) == 0x14AB20,
      'tree-group damage dispatches through slot 13 to slot 14')
check(all(img[at:at + 5] == bytes.fromhex('ff502084c0') for at in (0x14AC58, 0x14CEFB)),
      'tree-group slots 14 and 15 query a boolean at entry slot 4')
check(all(rel_target(at, 5) == target for at, target in ((0x1404A0, 0x145060), (0x140509, 0x145AD0),
      (0x140557, 0x1481F0), (0x148258, 0x144A90), (0x148267, 0x147B60))) and
      rip(0x145B5B, 7) == 0x176BA90 and rip(0x145105, 7) == 0x176BAE8,
      'map entries put Tree or AnyObject into the collision lookup')
check(vt_slot(0x176BA90, 4) == 0x14AA00 and img[0x14AA00:0x14AA03] == bytes.fromhex('b001c3') and
      vt_slot(0x176BAE8, 4) == 0x14A9F0 and img[0x14A9F0:0x14A9F5] == bytes.fromhex('0fb64151c3'),
      'the collision-entry callbacks only return a boolean')
check(vt_slot(0x176BB40, 3) == 0x14B000 and rel_target(0x14B0AA, 5) == 0x148F70 and
      vt_slot(0x17900A8, 4) == 0x17A170 and rel_target(0x17A5B4, 5) == 0x176200,
      'render-side fallen-tree setup and TreeSkinningModel callback are separate from the damage query')
reposition = re.search(r'void Reposition\([^)]*\) \{(.*?)\n\}', tick, re.S)
check(reposition and 'kPoseCopy' not in reposition[1], 'Reposition does not copy the pose in the tick (but when its table is full)')
end = re.search(r'void\* FrameEndHook\([^)]*\) \{(.*?)\n\}', view, re.S)
check(end and re.search(r'reinterpret_cast<FenceFn>\(image\+kFence\)\(a,b,c,d\);.*RestoreFrame\(\);\s*tickpose::Flush\(\);', end[1], re.S),
      'the deferred copies run after the fence returns')
check('tickpose::Install();' in view, 'R1 installs with the view')

# The swap chain (swap_flip.cpp): CreateSwapChain's call in 0x111B220 and the Present's flags.
flip = open(os.path.join(ROOT, 'src', 'swap_flip.cpp'), encoding='utf-8').read()
fconsts = {m[0]: int(m[1], 0) for m in re.findall(r'\b(k\w+)=(0x[0-9A-Fa-f]+|\d+)\b', flip)}
farrays = {name: bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})', body))
           for name, body in re.findall(r'\b(k\w+)\[\]=\{([^}]*)\}', flip)}
create, present = fconsts['kCreateCall'], fconsts['kPresentFlags']
colour = fconsts['kColourCall']
check(img[colour:colour+6] == farrays['kColourSig'] and img[colour-9:colour] == farrays['kColourArgs'],
      'GetBuffer(0) colour target call and arguments')
# Both HUD queries must report the game colour's MSAA pair. The native
# allocator copies 8 bytes from DXGI +0x1C into D3D11 +0x14. A later query
# checks that same sample count and rebuilds the depth texture if needed.
for name, site, sig in (('Allocate', 0x7034AE, '488b01ff5060'), ('Refresh', 0x705755, '488d55d7ff5060')):
    raw = bytes.fromhex(sig)
    check(fconsts['kHud'+name] == site and farrays['kHud'+name+'Sig'] == raw and
          img[site:site+len(raw)] == raw, 'HUD GetDesc '+name)
for start, size, expected in ((0x703480, 0xB2, 0x95587BF3), (0x70573B, 0xC6, 0x652C1251)):
    h = 2166136261
    for value in img[start:start+size]:
        h = ((h ^ value)*16777619) & 0xffffffff
    check(h == expected and f'HudSite(0x{start:X},0x{size:X},0x{expected:X})' in flip,
          f'HUD site {start:X} full fingerprint')
check(img[0x7034D5:0x7034DA] == bytes.fromhex('488b44247c') and
      img[0x7034EF:0x7034F4] == bytes.fromhex('4889442444') and
      img[0x70350C:0x703514] == bytes.fromhex('c74424402d000000') and
      rel_target(0x703514, 5) == 0x1121E00, 'HUD D24S8 comes from the colour sample pair')
check(img[0x705790:0x705793] == bytes.fromhex('8b4df3') and
      rel_target(0x7057C7, 5) == 0x703480 and rel_target(0x7057FC, 5) == 0x112AA90,
      'HUD refresh caches count and queues the colour/depth pair')
# The first bind in this stock clear inherited an incompatible multisample
# depth view. The second bind must re-read the original DSV after the seven
# colour clears. The full fingerprints also exclude any intervening draw.
for start, size, expected in ((0x11255D0, 0x201, 0x8461F963), (0x113E710, 0x129, 0xBE093B32),
                              (0x113D390, 0xD7, 0x07C5A4A6)):
    h = 2166136261
    for value in img[start:start+size]:
        h = ((h ^ value)*16777619) & 0xffffffff
    check(h == expected and f'HudSite(0x{start:X},0x{size:X},0x{expected:08X})' in flip,
          f'colour-only clear fingerprint {start:X}')
check(fconsts['kColourClearDepth'] == 0x11256DD and
      img[0x11256DD:0x11256E4] == img[0x1125764:0x112576B] == farrays['kInheritDepth'] and
      farrays['kColourOnly'] == bytes.fromhex('41b90000000090'), 'only the first depth argument is nulled')
check(rel_target(0x11256F1, 5) == rel_target(0x1125777, 5) == 0x113E710 and
      rel_target(0x1125745, 5) == 0x113D390 and img[0x1125722:0x112572A] == bytes.fromhex('c7442428fc010000'),
      'seven colour slots and no depth/stencil clear between the two binds')
check(img[0x113D3B4:0x113D3B8] == bytes.fromhex('40f6c503') and
      img[0x113D41D:0x113D422] == bytes.fromhex('488b54de30') and
      img[0x113D440:0x113D446] == bytes.fromhex('ff9090010000'),
      'clear uses the cached RTV addresses independently of OM')
iid = rip(colour-9, 7)
check(img[iid:iid+16] == bytes.fromhex('f2aa156f08d2894e9ab4489535d34f9c'), 'GetBuffer requests ID3D11Texture2D')
check(img[colour+6:colour+8] == bytes.fromhex('85c0') and img[0x1120F3C:0x1120F3F] == bytes.fromhex('ff5048'),
      'engine checks GetBuffer and creates a render target view')
check(img[create:create + 6] == farrays['kCreateSig'], 'kCreateCall: mov rax,[rcx]; call [rax+50h] (IDXGIFactory::CreateSwapChain)')
check(img[create - 14:create - 9] == b'\x4c\x8d\x44\x24\x30', 'kCreateCall: r8 = the description on the stack')
check(sorted(direct_callers(0x111B220)) == [0x111B77B, 0x111C8EC], 'the swap chain is built only by its two callers')
check(img[present:present + 6] == farrays['kPresentSig'], 'kPresentFlags: mov rax,[rcx]; xor r8d,r8d')
check(img[present + 0xF:present + 0x12] == b'\xff\x50\x40', 'kPresentFlags: IDXGISwapChain::Present follows')
# The renderer's EFS structured inputs. Verify all three draws separately,
# including the ring path not guaranteed to occur in a given mission.
pool = open(os.path.join(ROOT, 'src', 'gpufx', 'gpufx_efs_pool.inc'), encoding='utf-8').read()
for slot, draw, calls in (
    (0x1A09DC0, 0x10DD1F0, (0x10DD422, 0x10DD447, 0x10DD4BB)),
    (0x19DC0B0, 0x10DC020, (0x10DC252, 0x10DC277, 0x10DC2EB)),
    (0x1A39DA0, 0x10DE520, (0x10DEA1E, 0x10DEA41, 0x10DEAA2)),
):
    check(struct.unpack_from('<Q', img, slot)[0] == base+draw, f'EFS draw {draw:X} vtable')
    for call, stride in zip(calls, (64, 48, 16)):
        check(f'0x{call:X}' in pool and img[call] == 0xe8 and rel_target(call, 5) == 0x1116820,
              f'EFS {call:X} creates a structured buffer')
        check(img[call-17:call-11] == bytes.fromhex('41b8') + struct.pack('<I', stride) and
              img[call-11:call-8] == bytes.fromhex('488d15') and rip(call-11, 7) == 0x2136FF0,
              f'EFS {call:X} stride and renderer')
# Only the 32-byte stack temporary is reusable. Verify the whole
# lifetime, including the distinct persistent 80-byte output.
digest = 2166136261
for byte in img[0x16AE40:0x16B369]:
    digest = ((digest ^ byte) * 16777619) & 0xffffffff
check(digest == 0x86130D0C and f'0x{digest:X}u' in pool, 'compute input lifetime signature')
for site, dest in ((0x16C9B1, 0x16AE40), (0x16AF29, 0x1116820), (0x16AF67, 0x1116820), (0x16B340, 0x11167E0)):
    check(img[site] == 0xe8 and rel_target(site, 5) == dest, f'compute input call {site:X}')
check('0x16AF29' in pool and '0x16C9B1' in pool and '0x16AF67' not in pool and
      img[0x16AF18:0x16AF1E] == bytes.fromhex('41b820000000') and rip(0x16AF1E, 7) == 0x2136FF0 and
      img[0x16AF25:0x16AF29] == bytes.fromhex('488d4def'), 'compute stack input, stride and renderer')
for site, offset in ((0x16B1B1, 0x218), (0x16B1D0, 0x148), (0x16B30A, 0x218)):
    check(img[site:site+6] == bytes.fromhex('ff90') + struct.pack('<I', offset), f'compute bind/dispatch/clear {site:X}')
for rva, pattern in (
    (0x11168DA, 'c7400801000000c7400c01000000'),  # reference counts
    (0x11168F2, '48895810'),                       # shared object in control block
    (0x1116953, '488b47084885c0740848894720'),       # wrapper alias
    (0x113F5A2, '49891e'), (0x113F640, '49895f08'), # buffer and SRV
    (0x15E657, 'f0ff4108'),                        # bind retains the control block
    (0x11167E0, '488d05f92d6500488901e931990400'), # wrapper destructor
):
    check(img[rva:rva+len(pattern)//2] == bytes.fromhex(pattern), f'EFS lifetime layout {rva:X}')

# The volume smoothing (rcx = the sound, xmm1 = dt) and the load meter's store, both guarded to frames with ticks.
vol = consts['kVolumeCall']
check(img[vol] == 0xE8 and rel_target(vol, 5) == consts['kVolume'] and img[vol - 12:vol - 7] == bytes.fromhex('f3410f100e'),
      'kVolumeCall: 0x7B3010 with xmm1 = dt')
check(direct_callers(consts['kVolume']) == [vol], 'the volume smoothing is called only at kVolumeCall')
ls = consts['kLoadStore']
check(img[ls:ls + 8] == arrays['kLoadStoreSig'] and rip(ls, 8) == consts['kLoadMeter'], 'kLoadStore stores to kLoadMeter')
check(img[ls + 8] == 0xE8, 'a call follows the load store (r11 and the flags are dead in the stub)')
# The load count (docs/re/unlimited-fps-re.md §4.1.1): 0x1133FC0 adds dl*2-1 to rcx+0x34; every caller passes the global
# kLoad (13 by `lea rcx,[kLoad]`, the pair in 0x110B460 by `mov rcx,[0x2135930]`, which holds &kLoad too: its one
# store 0x10FFE3C writes the second argument, passed only by 0x700F12 as `lea rdx,[kLoad]`); the mission scripts' BeginLoading sets it to 0 (0x1133400) and then
# adds 1, EndLoading takes 1; the job thread holds its queue while it is above 0.
la, lo = consts['kLoadAdd'], consts['kLoad']
check(img[la:la + 16] == arrays['kLoadAddSig'] and img[la + 14] == consts['kLoadCount'], 'kLoadAdd: lock xadd [rcx+34h],dl*2-1')
adds = {c: (rip(c - 7, 7), img[c - 9:c - 7]) for c in direct_callers(la) if img[c - 7:c - 4] in (bytes.fromhex('488d0d'), bytes.fromhex('488b0d'))}
check(len(adds) == len(direct_callers(la)) == 15, f'kLoadAdd has the 15 callers read: {len(direct_callers(la))}')
check(sorted(c for c, (t, _) in adds.items() if t != lo) == [0x110B527, 0x110B644] and
      all(t == 0x2135930 and img[c - 7:c - 4] == bytes.fromhex('488b0d') for c, (t, _) in adds.items() if t != lo),
      'all but the 0x110B460 pair pass kLoad directly; the pair loads it from [0x2135930]')
check(img[0x10FFE3C:0x10FFE3F] == bytes.fromhex('48891d') and rip(0x10FFE3C, 7) == 0x2135930 and
      img[0x10FFC7A:0x10FFC7D] == bytes.fromhex('488bda'), '[0x2135930] is stored at 0x10FFE3C from rbx = rdx (0x10FFC7A)')
stores = [a for a in (tb + m.start() for m in re.finditer(re.escape(bytes.fromhex('4889')), img[tb:te])) if img[a + 2] & 0xC7 == 5 and rip(a, 7) == 0x2135930]
check(stores == [0x10FFE3C], f'0x10FFE3C is the one store to [0x2135930]: {[hex(s) for s in stores]}')
check(img[0x700F12:0x700F15] == bytes.fromhex('488d15') and rip(0x700F12, 7) == lo, '0x700F12 passes lea rdx,[kLoad]')
pair = sorted(d for c, (t, d) in adds.items() if t != lo)
check(pair == sorted([bytes.fromhex('b201'), bytes.fromhex('33d2')]), f'the 0x110B460 pair is one +1 and one -1: {pair}')
up = sorted(c for c, (t, d) in adds.items() if t == lo and d == bytes.fromhex('b201'))
down = sorted(c for c, (t, d) in adds.items() if t == lo and d == bytes.fromhex('33d2'))
check(up == [0x9E014, 0x1ACC03, 0x20FC24, 0x21070F, 0x9424C4, 0x942542, 0x9425B4], f'the +1 callers: {[hex(c) for c in up]}')
check(down == [0x1B4A69, 0x210889, 0x21FBD6, 0x9424DF, 0x94255B, 0x9425CF], f'the -1 callers: {[hex(c) for c in down]}')
check(img[0x1133400:0x1133408] == bytes.fromhex('c7413400000000c3'), '0x1133400: mov dword [rcx+34h],0')
check(img[0x1ACBEE:0x1ACBF5] == bytes.fromhex('488d0dbbcef801') and rip(0x1ACBEE, 7) == lo and rel_target(0x1ACBF5, 5) == 0x1133400,
      'BeginLoading sets kLoad to 0 before its +1 (0x1ACBF5)')
zero_calls = direct_callers(0x1133400)
zero_jumps = [tb + m.start() for m in re.finditer(re.escape(bytes.fromhex('e9')), img[tb:te]) if rel_target(tb + m.start(), 5) == 0x1133400]
check(len(zero_calls) == 7 and all(rip(c - 7, 7) == lo for c in zero_calls), f'the 7 calls to 0x1133400 are of kLoad: {[hex(c) for c in zero_calls]}')
check(zero_jumps == [0x1B997D, 0x226990], f'and 2 tail jumps: {[hex(c) for c in zero_jumps]}')
check(img[0x1B9971:0x1B9974] == bytes.fromhex('488d0d') and rip(0x1B9971, 7) == lo and
      img[0x226949:0x22694C] == bytes.fromhex('488d0d') and rip(0x226949, 7) == lo, 'the tail jumps load rcx = kLoad first (0x1B9971, 0x226949)')
jr = consts['kLoadJobRead']
check(img[jr:jr + 5] == arrays['kLoadJobReadSig'] and img[jr - 3:jr] == bytes.fromhex('418bc7') and img[jr + 5:jr + 9] == bytes.fromhex('85c00f8f'),
      'the job thread reads the count (lock xadd [rbp+34h],r15d) and skips its queue above 0')
check('if(LoadingNow() || cap==framerate::kOff)return pacing::CountsToBoundary(' in src and
      'if(loading || cap==framerate::kOff)' in src and 'if(!framerate::LoadingRuns(gate,n))return 0;' in src,
      'while loading or live-capped at stock cadence, count first and wait to tick boundaries')
check(re.search(r'constexpr int kGuards=8;', src) and 'guards!=kGuards' in src, 'the gate needs all 8 guards')
print(f'frame rate signatures: {checks} checks ok')
