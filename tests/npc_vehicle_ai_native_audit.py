"""The native facts the real NPC driver's vehicle AI rests on (src/npcai.cpp DriveVehicleAi, src/npcpost.cpp
EnsureMechAiSetup, src/payload.cpp NpcPayloadSelect, src/stab.cpp Wanted); no game execution."""
from pathlib import Path
import struct
import sys
if len(sys.argv) != 2 or not Path(sys.argv[1]).is_file():
    print('SKIP: supported EDF.dll path required'); raise SystemExit(77)
if not __debug__: raise RuntimeError("Run without -O: contract assertions must execute")
import capstone
import pefile

p = pefile.PE(sys.argv[1], fast_load=True)
assert p.FILE_HEADER.TimeDateStamp == 0x678CCB46 and p.FILE_HEADER.Machine == 0x8664
base = p.OPTIONAL_HEADER.ImageBase
m = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)


def code(rva: int, size: int) -> dict[int, str]:
    return {i.address: f'{i.mnemonic} {i.op_str}' for i in m.disasm(p.get_data(rva, size), rva)}


def slot(vtable: int, index: int) -> int:
    return struct.unpack('<Q', p.get_data(vtable + index * 8, 8))[0] - base


# The object manager's flag setter: OR into +0x1A; a newly set bit 3 (the AI list) calls slot 6, rolled back on false.
s = code(0x118A4B0, 0x50)
assert s[0x118A4C7] == 'movzx ebx, byte ptr [rcx + 0x1a]' and s[0x118A4CE] == 'or al, byte ptr [rdx]'
assert s[0x118A4E2] == 'test al, 8' and s[0x118A4E9] == 'call qword ptr [rax + 0x30]' and s[0x118A4F0] == 'mov byte ptr [rdi + 0x1a], bl'

# Every class's slot 7 (the AI pass) and its AI action (CarBase slot 72, the mechs' slot 55).
CARBASE = {'402': 0x17D8B50, '403': 0x17D8FA0, '404': 0x17D9458, '505': 0x17DADB0, '510': 0x17DB9D8, '601': 0x17DC250,
           '603': 0x17DC620, '507': 0x17DB590, 'Car': 0x17E01B0}
MECHS = {'504': 0x17DA960, '612': 0x17DD440, 'Begaruta': 0x17DE0A8, 'BigBegaruta': 0x17DEC40}
for name, vt in CARBASE.items():
    assert slot(vt, 7) == 0x673300 and slot(vt, 72) == 0x661440, name
for name, vt in MECHS.items():
    assert slot(vt, 7) == 0x643530 and slot(vt, 55) in (0x63C1C0, 0x648F70), name

# The passes: clear every seat, then the registered action (edx 1, r8 the step) only when one is there.
car = code(0x673300, 0xB3)
assert car[0x673315].startswith('call 0x54a000') and car[0x673349] == 'call 0x62c120'
assert car[0x673358] == 'mov rcx, qword ptr [rbx + 0x2508]' and car[0x67335F] == 'test rcx, rcx'
assert car[0x673367] == 'mov byte ptr [rbx + 0x2590], 1' and car[0x673378] == 'call qword ptr [rax + 8]'
mech = code(0x643530, 0x124)
assert mech[0x6435E9] == 'call 0x62c120' and mech[0x6435F8] == 'mov rcx, qword ptr [rdi + 0x1f08]'
assert mech[0x64360C] == 'mov byte ptr [rdi + 0x1f90], 1' and mech[0x64361D] == 'call qword ptr [rax + 8]'
# Both actions take (vehicle, edx == 1).
assert code(0x661440, 8)[0x661440] == 'cmp edx, 1' and code(0x63C1C0, 8)[0x63C1C0] == 'cmp edx, 1'
# The action thunk the mechs' slot 6 registers forwards to slot 55.
t = code(0x638310, 9)
assert t[0x638310] == 'mov rax, qword ptr [rcx]' and t[0x638313] == 'jmp qword ptr [rax + 0x1b8]'

# The mechs' slot 6: ai_attack_setting into the table at +0x1FE8; the aim origin +0x2008 = the `spine` bone's record.
six = code(0x642970, 0xB50)
assert six[0x642DBC] == 'lea rbx, [rsi + 0x1fe8]' and six[0x642CA8] == 'mov qword ptr [rsi + 0x2008], rax'
assert p.get_data(0x17DE970, 12).decode('utf-16le') == 'spine\0'
assert p.get_data(0x17D9E60, 36).decode('utf-16le') == 'ai_attack_setting\0'
# The fire step: the table's rows {min, max, seat, weapon} gate the trigger; the origin is read without a null test.
fire = code(0x63AD50, 0x890)
assert fire[0x63AED2] == 'mov rax, qword ptr [r15 + 0x2008]' and fire[0x63AED9] == 'movups xmm0, xmmword ptr [rax + 0xb0]'
assert fire[0x63B274] == 'mov rbx, qword ptr [r15 + 0x1ff0]' and fire[0x63B27E] == 'mov rcx, qword ptr [r15 + 0x2000]'
assert fire[0x63B296] == 'movsxd rax, dword ptr [rbx + 8]' and fire[0x63B29F] == 'movsxd rax, dword ptr [rbx + 0xc]'
assert fire[0x63B49D] == 'cmp byte ptr [rsp + 0x31], 0'
# The table's release, which the vehicle's own destruction uses: the game's operator delete below 0x1000 bytes.
rel = code(0x646300, 0x62)
assert rel[0x646309] == 'mov rcx, qword ptr [rcx + 8]' and rel[0x646312] == 'mov rdx, qword ptr [rbx + 0x10]'
assert rel[0x646346] == 'call 0x12d85ec'

# The Barga: slot 6 builds its state machine, slot 7 clears its own block and runs the current action (+0x1648); its
# slot 4 reads that block only when 0x62D850(veh, 0) answers 2, which is the AI-list bit for seat 0.
BARGA = 0x17D98C8
assert slot(BARGA, 6) == 0x609D70 and slot(BARGA, 7) == 0x60A520 and slot(BARGA, 4) == 0x60AEC0
bp = code(0x60A520, 0xE3)
assert bp[0x60A535] == 'call 0x54a000' and bp[0x60A579] == 'mov rcx, qword ptr [rbx + 0x1648]'
assert bp[0x60A580] == 'mov byte ptr [rbx + 0x16d0], 1' and bp[0x60A598] == 'call qword ptr [rax + 8]'
assert p.get_data(0x60AEFE, 10) == bytes.fromhex('33d2488bcbe848290200')   # xor edx,edx; mov rcx,rbx; call 0x62D850
b4 = code(0x60AEC0, 0x60)
assert b4[0x60AF14] == 'cmp eax, 2' and b4[0x60AF19] == 'movups xmm0, xmmword ptr [rbx + 0x1610]'
kind = code(0x62D850, 0x37)
assert kind[0x62D850] == 'test byte ptr [rcx + 0x1a], 8' and kind[0x62D859] == 'mov eax, 1' and kind[0x62D864] == 'mov eax, 2'
assert code(0x60A110, 7)[0x60A110] == 'lea r8, [rip + 0x11cfd49]'   # the Barga's slot 6 reads the punch combos

# The CarBase classes with a slot 6 of their own (src/npcai.cpp CarAimReady): the 60X truck and the 607 RoboTruck call
# CarBase's 0x6731C0 (the action at +0x2508) and then read their aim table key; their slot 70, which the action aims
# through, walks that table unchecked (60X: +0x2AF8, 0x70 a weapon; the fault at 0x625A17, testhub #16 2026-10-17).
TRUCKS = {0x17DCFB8: (0x6266B0, 0x6256E0, 0x6266F8, 0x62671C, 0x17DD310, 'v60X_aim_info'),
          0x17DCAB0: (0x6234E0, 0x622530, 0x623528, 0x62354C, 0x17DCE68, 'v607_aim_info')}
for vt, (six_at, aim_at, car_six_call, key_lea, key_at, key) in TRUCKS.items():
    assert slot(vt, 6) == six_at and slot(vt, 70) == aim_at and slot(vt, 7) == 0x673300 and slot(vt, 72) == 0x661440, hex(vt)
    assert p.get_data(six_at, 16) == bytes.fromhex('488bc448895810488970184889782055'), hex(six_at)  # CarAimReady kOwnSixSig
    assert code(car_six_call, 5)[car_six_call] == 'call 0x6731c0', hex(car_six_call)   # the action first, then the key
    lea = code(key_lea, 7)[key_lea]
    assert lea.startswith('lea r9, [rip + ') and key_lea + 7 + int(lea.split('+ ')[1].rstrip(']'), 16) == key_at, lea
    assert p.get_data(key_at, 2 * len(key) + 2).decode('utf-16le') == key + '\0', key
t60 = code(0x625A08, 0x13)
assert t60[0x625A08] == 'imul rbx, rsi, 0x70' and t60[0x625A0C] == 'add rbx, qword ptr [r15 + 0x2af8]'
assert t60[0x625A17] == 'movups xmm0, xmmword ptr [rbx + 0x10]'
assert slot(0x17E01B0, 6) == 0x6731C0 and slot(0x17E01B0, 70) == 0x65F6F0   # the plain Car: CarBase's own
# CarAimReady's key test (CarAimKey / TruckKeyLookupKnown) reads the key as both slot 6 do, right after the action:
# lea r8,[r13+0x100] (the object's SGO root, an sgs::ut variant); r9 = the key; call 0x66F040, at slot 6 +0x5D / +0x7D.
for six_at, key_lea in ((0x6266B0, 0x62671C), (0x6234E0, 0x62354C)):
    s6 = code(six_at + 0x5D, 0x25)
    assert s6[six_at + 0x5D] == 'lea r8, [r13 + 0x100]' and s6[six_at + 0x64] == 'mov dword ptr [rsp + 0x20], 0xffffffff'
    assert six_at + 0x6C == key_lea and s6[six_at + 0x7A] == 'mov rcx, r13' and s6[six_at + 0x7D] == 'call 0x66f040', hex(six_at)
    assert p.get_data(six_at + 0x5D, 18) == bytes.fromhex('4d8d8500010000c7442420ffffffff4c8d0d')   # kSixKeySiteSig
# The slot 6's own answer: false when 0x6731C0 failed (je past `mov al, 1`), true at the end (RunCarSix reads it).
for six_at, test_at, fail_to in ((0x6266B0, 0x6266FD, 0x626F46), (0x6234E0, 0x62352D, 0x623D76)):
    head = code(test_at, 8)
    assert code(test_at - 5, 5)[test_at - 5] == 'call 0x6731c0' and head[test_at] == 'test al, al', hex(six_at)
    assert head[test_at + 2] == f'je {hex(fail_to)}' and code(fail_to - 2, 2)[fail_to - 2] == 'mov al, 1', hex(six_at)
# 0x66F040: the root's alternative at +0x10 (0xFFFF valueless: r8d = -1, then 0x283F90 throws on it); otherwise the find
# visitor of table 0x179EBA8 with the request {name +0, index +8} on the root (rdi = r8); the index it answers is used.
f = code(0x66F040, 0x70)
assert f[0x66F05C] == 'mov rdi, r8' and f[0x66F067] == 'movzx eax, word ptr [r8 + 0x10]' and f[0x66F06C] == 'mov esi, 0xffff'
assert f[0x66F078] == 'cmp ax, si' and f[0x66F07D] == 'mov r8d, 0xffffffff'
assert f[0x66F085] == 'mov qword ptr [rsp + 0x28], r9' and f[0x66F08A] == 'mov r8, qword ptr [r14 + rax*8 + 0x179eba8]'
assert f[0x66F092] == 'lea rdx, [rsp + 0x28]' and f[0x66F097] == 'mov rcx, rdi' and f[0x66F09A] == 'call r8'
assert f[0x66F09D] == 'mov r8d, dword ptr [rsp + 0x30]' and f[0x66F0AA] == 'call 0x283f90'
assert f[0x66F071] == 'lea r14, [rip - 0x66f078]'   # r14 = the image base
assert p.get_data(0x66F05C, 0x44) == bytes.fromhex(   # kSgoFindDispatchSig
    '498bf8488bda4889542428410fb74010beffff00004c8d35880f99ff663bc6750841b8ffffffffeb1d4c894c24284d8b'
    '84c6a8eb7901488d542428488bcf41ffd0448b44')
c = code(0x283F90, 0x60)
assert c[0x283FC0] == 'movzx eax, word ptr [rcx + 0x10]' and c[0x283FC4] == 'cmp ax, dx' and c[0x283FC7] == 'je 0x283fe2'
assert code(0x283FE2, 0x11)[0x283FEE] == 'call 0x12da768'   # _CxxThrowException: a valueless root throws
# The find visitors, one per alternative (kSgoFindVisitors): 0 a pointer to an SGO handle (0x52790 on what it points
# to), 1 never found, 2 a node reference (0x55A30 on the root itself); each writes the index to request +8.
assert [slot(0x179EBA8, i) for i in range(3)] == [0x238F90, 0x238DF0, 0x239060]
v0 = code(0x238F90, 0x25)
assert v0[0x238F96] == 'mov rcx, qword ptr [rcx]' and v0[0x238F9C] == 'mov rdx, qword ptr [rdx]'
assert v0[0x238F9F] == 'call 0x52790' and v0[0x238FA4] == 'mov dword ptr [rbx + 8], eax'
assert code(0x238DF0, 8)[0x238DF0] == 'mov dword ptr [rdx + 8], 0xffffffff'
v2 = code(0x239060, 0x22)
assert v2[0x239069] == 'mov rdx, qword ptr [rdx]' and v2[0x23906C] == 'call 0x55a30' and v2[0x239071] == 'mov dword ptr [rbx + 8], eax'
# Both lookups answer -1 for a missing name (the plugin's "no aim table").
assert code(0x5284E, 6)[0x5284E] == 'mov eax, 0xffffffff'
# The slot 6 throws after the action is registered (the reason CarAimReady records a failed run before it tests the
# action): its variant checks jump to _CxxThrowException.
for at, to in ((0x6267B5, 0x626FA6), (0x626931, 0x626F94), (0x62697E, 0x626F82),    # the 60X
                 (0x6235E5, 0x623DD6), (0x623761, 0x623DC4), (0x6237AE, 0x623DB2)):   # the 607, the same code
    assert code(at, 6)[at] == f'je {hex(to)}', hex(at)
    assert 'call 0x12da768' in code(to, 0x11).values(), hex(to)
# Every crewed class (src/crew.cpp kClasses) running the CarBase pass and action has CarBase's slot 6 or one above.
CREWED = (0x17D8B50, 0x17D8FA0, 0x17D9458, 0x17D98C8, 0x17DA508, 0x17DA960, 0x17DADB0, 0x17DB9D8, 0x17DBDF8,
          0x17DC250, 0x17DC620, 0x17DD440, 0x17DD720, 0x17DE0A8, 0x17DEC40, 0x17DFDC8, 0x17E0A80, 0x17E1828,
          0x17E01B0, 0x17DCAB0, 0x17DCFB8, 0x17DB590)
for vt in CREWED:
    if slot(vt, 7) == 0x673300 and slot(vt, 72) == 0x661440:
        assert slot(vt, 6) in (0x6731C0, *(s[0] for s in TRUCKS.values())), (hex(vt), hex(slot(vt, 6)))

# The CarBase seat aim's trigger: only with the range flag, no limit veto (r14b) and on target (r15b).
aim = code(0x65FF26, 0x30)
assert aim[0x65FF2B] == 'cmp byte ptr [rsp + 0x30], 0' and aim[0x65FF32] == 'test r14b, r14b'
assert aim[0x65FF37] == 'test r15b, r15b' and aim[0x65FF3C] == 'mov dword ptr [r12 + rbx + 0x2e4], 0x3f800000'

# The AI target (src/vehicle_target.cpp): the object update asks slot 14 (0x54C010 call [rax+0x70]) and stores it at
# +0x518 (0x54C130); CarBase's slot 14 0x630890 takes the nearest enemy (0x54C4B0: the team walk 0x5E0F20, no range
# limit) and, with +0xE04 set, keeps it only when 0x62DE60 (reach, arc, map ray) passes on its lock point.
upd = code(0x54C00A, 0x130)
assert upd[0x54C010] == 'call qword ptr [rax + 0x70]' and upd[0x54C130] == 'mov qword ptr [rdi + 0x518], rdx'
search = code(0x630890, 0x6B)
assert search[0x63089D] == 'call 0x54c4b0' and search[0x6308A2] == 'cmp byte ptr [rdi + 0xe04], 0'
assert search[0x6308B3] == 'cmp qword ptr [rax + 0x378], 0' and search[0x6308BD] == 'lea rdx, [rax + 0x90]'
assert search[0x6308C6] == 'mov rax, qword ptr [rax + 0x368]' and search[0x6308D0] == 'add rdx, 0x10'
assert search[0x6308D7] == 'call 0x62de60' and search[0x6308E0] == 'xor eax, eax'
near = code(0x54C4B0, 0x66)
assert near[0x54C4B4] == 'movzx eax, byte ptr [rcx + 0x4a0]' and near[0x54C4F9] == 'mov edx, dword ptr [rcx + 0x314]'
assert near[0x54C506] == 'call 0x5e0f20' and near[0x54C50C] == 'mov rax, qword ptr [rsp + 0x50]'
assert struct.unpack('<f', p.get_data(0x176B03C, 4))[0] > 3e38   # FLT_MAX: no range limit
step = code(0x54A3B0, 0xF0)   # the walk's step: active (+0x39C), distance times +0x47C when weighted
assert step[0x54A3BA] == 'test dword ptr [rdx + 0x39c], 0xfffffffd' and step[0x54A453] == 'mulss xmm6, dword ptr [rdi + 0x47c]'
walk = code(0x5E0F20, 0xC0)
assert walk[0x5E0F94] == 'cmp dword ptr [rax + rbp], 2' and walk[0x5E0FD2] == 'call qword ptr [rax + 8]'
CAR_AI = (0x17D8B50, 0x17D8FA0, 0x17D9458, 0x17DA508, 0x17DADB0, 0x17DB590, 0x17DB9D8, 0x17DBDF8, 0x17DC250,
          0x17DC620, 0x17DCAB0, 0x17DCFB8, 0x17DFDC8, 0x17E01B0, 0x17E0A80, 0x17E1828)
for vt in CAR_AI:
    assert slot(vt, 14) == 0x630890 and slot(vt, 72) == 0x661440, hex(vt)
# The tactical pick takes over only with +0xE04 set; CarBase's constructor 0x629450 sets it for every CarBase.
ctor = code(0x6295E7, 0x8)
assert ctor[0x6295E7] == 'mov byte ptr [r14 + 0xe04], 1'
# The object activation the plugin runs before an NPC driver's first pass (npcai.cpp ActivateDrivenVehicle): it tests
# +0x4A0, sets it to 1 and calls slot 26; CreateEnemy / CreateFriend's `active` calls it (0x1D8AAB). Every vehicle AI
# action reads the vehicle's +0x4A0 before it turns to, aims at or fires on its target.
act = code(0x548D50, 0xE8)
assert act[0x548D56] == 'cmp byte ptr [rcx + 0x4a0], 0' and act[0x548D5D] == 'mov rbx, rcx' and act[0x548D60] == 'jne 0x548e32'
assert act[0x548D6C] == 'bt eax, 0x15' and act[0x548D70] == 'jb 0x548e32'
assert act[0x548E18] == 'mov byte ptr [rbx + 0x4a0], 1' and act[0x548E1F] == 'call qword ptr [rax + 0xd0]'
assert code(0x1D8AAB, 5)[0x1D8AAB] == 'call 0x548d50'
for at in (0x6616C0, 0x63C381, 0x649067, 0x604A1A):   # CarBase, the mechs, Proteus, the Barga's stand-by
    assert code(at, 8)[at] == 'cmp byte ptr [rbx + 0x4a0], 0', hex(at)
assert code(0x6616C7, 6)[0x6616C7] == 'je 0x661788'   # inactive: past the turn, the aim and the fire
print('PASS: AI-list flag -> slot 6, the three AI passes and actions (the Barga slot 4 kind), the mech attack table and aim origin, '
      'the trucks\' own slot 6, its key lookup (+0x100 through 0x66F040) and aim table, the seat aim gate, the activation 0x548D50 and its +0x4A0 gates')
