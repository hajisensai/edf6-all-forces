"""Read the supported EDF.dll and prove the measurement probes' anchors (src/perf_probe.cpp): every call site it chains
is a near call to the stock function its constant names, the Present command's rcx is the renderer it reads the swap
chain from, and the render thread's Present is the vtable call at +0x40 (IDXGISwapChain::Present, slot 8).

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
source = (Path(__file__).resolve().parents[1] / 'src' / 'perf_probe.cpp').read_text(encoding='utf-8')


def value(name: str) -> int:
    return int(re.search(r'\b' + name + r'=0x([0-9A-Fa-f]+)', source).group(1), 16)


def values(name: str) -> list[int]:
    body = re.search(r'\b' + name + r'\[\]=\{([^}]+)\}', source).group(1)
    return [int(t.strip(), 0) for t in body.split(',')]


def call(at: int, target: int) -> None:
    assert binary[at] == 0xE8 and at + 5 + struct.unpack_from('<i', binary, at + 1)[0] == target, (hex(at), hex(target))


# Loop back-edge is call rdi, read one function slot, advance, test and repeat.
site = value('kCommandReadCall')
call(site, value('kCommandRead'))
call(site+16, 0x51F00)
assert binary[site-10:site] == bytes.fromhex('ffd7ba01000000488bcb')
assert binary[site+5:site+16] == bytes.fromhex('ba01000000488bcb488b38')
assert binary[site+21:site+26] == bytes.fromhex('4885ff75d6')
assert binary[0x51EDF:0x51EF0] == bytes.fromhex('48634310488b5c243048c1e00448034128')
checked = 2
for site, target in (('kInputCall', 'kInput'), ('kFenceCall', 'kFence'), ('kPresentCall', 'kPresentCmd'),
                     ('kUpdateCall', 'kUpdate'), ('kDrawCall', 'kDraw'), ('kResolveCall', 'kResolve'),
                     ('kQueryCall', 'kQuery'), ('kPaletteCall', 'kPalette'), ('kVisibleCall', 'kDataCount'),
                     ('kHavokBeforeCall', 'kHavokStep'), ('kHavokAfterCall', 'kHavokStep'),
                     ('kHavokBuildCall', 'kHavokBuild'), ('kHavokFinishCall', 'kHavokFinish'),
                     ('kCollideConstructCall', 'kCollideConstruct'), ('kCollideSleepCall', 'kCollideSleep')):
    call(value(site), value(target))
    checked += 1
for sites, target in (('kSubmitCalls', 'kSubmit'), ('kMeshCalls', 'kMesh'), ('kScopeEndCalls', 'kScopeEnd')):
    for at in values(sites):
        call(at, value(target))
        checked += 1
# The performance panel's scopes (src/perf_hud.h): each end is the first scope end after its begin, a call to 0x11AA830
# after `lea rdx, <the phase's name>` (UTF-16), in perfhud::Scope's order; begin writes +8 / +0x10, end +0x18.
BEGIN = 0x11AA830
NAMES = ('xgs_scene_object_ai_update', 'xgs_scene_object_pre_update', 'xgs_havok_update', 'xgs_scene_object_update',
         'xgs_scene_camera_update', 'xgs_scene_object_safe_update', 'xgs_scene_render_command')
assert binary[BEGIN + 0x18:BEGIN + 0x1C] == bytes.fromhex('48895f08')     # mov [rdi+8], rbx (the name)
assert binary[BEGIN + 0x36:BEGIN + 0x3A] == bytes.fromhex('48894710')     # mov [rdi+0x10], rax (the start)
assert binary[value('kScopeEnd') + 0xE:value('kScopeEnd') + 0x12] == bytes.fromhex('48894318')   # mov [rbx+0x18], rax
for end, name in zip(values('kScopeEndCalls'), NAMES):
    begin = next(a for a in range(end - 5, end - 0x1000, -1)
                 if binary[a] == 0xE8 and a + 5 + struct.unpack_from('<i', binary, a + 1)[0] in (BEGIN, value('kScopeEnd')))
    assert begin + 5 + struct.unpack_from('<i', binary, begin + 1)[0] == BEGIN, (hex(end), 'not after a begin')
    lea = next(a for a in range(begin - 3, begin - 40, -1) if binary[a:a + 3] == bytes.fromhex('488d15'))
    text = lea + 7 + struct.unpack_from('<i', binary, lea + 3)[0]
    assert binary[text:text + 2 * len(name) + 2].decode('utf-16-le') == name + chr(0), (hex(end), name)
    checked += 1
# Both dispatch calls use the same argument setup and secondary queue vtable slot.
sig = bytes.fromhex('488b06488d5424204533c0488bceff90a8000000')
for at in (*values('kCollideDispatchCalls'), *values('kSolveDispatchCalls')):
    assert binary[at - 14:at + 6] == sig
    checked += 1
# The native rejection site can only be used with the same packed vertex
# and collector contract as the audited SolveFinalize process.
# Synchronous native terrain query jobs: stride, private fields, custom
# command offset, dispatch through type 9 and the queue join.
call(0x4C732D, 0x1100B90)
assert binary[0x11A7C00:0x11A7C09] == bytes.fromhex('8bc7486bd8704803da')
assert binary[0x11A7C40:0x11A7C4F] == bytes.fromhex('0f114318f20f104c2478f20f114b28')
assert binary[0x11A7C4F:0x11A7C53] == bytes.fromhex('4c8d6308')
assert binary[0x11A7D9F:0x11A7DA5] == bytes.fromhex('ff90a8000000')
assert binary[0x160820B:0x160821C] == bytes.fromhex('498b45104863cb488b0cc80fb70183f809')
assert struct.unpack_from('<I',binary,0x1608338+9*4)[0] == 0x16082AD
assert binary[0x16082AD:0x16082BD] == bytes.fromhex('488b41f8488d5424204883c1f8ff5008')
assert struct.unpack_from('<Q', binary, 0x18BC9C0+0x1B0)[0] - pe.OPTIONAL_HEADER.ImageBase == 0xE4D160
terrain_source = (Path(__file__).resolve().parents[1] / 'src' / 'havok_mt.cpp').read_text(encoding='utf-8')
terrain_ranges = re.findall(r'solvepairs::MatchesBody\(0x([A-F0-9]+),0x([A-F0-9]+),0x([A-F0-9]+)ull\)',terrain_source)
assert len(terrain_ranges) == 5
for start, end, expected in terrain_ranges:
    h = 14695981039346656037
    for byte in binary[int(start,16):int(end,16)]:
        h = ((h ^ byte) * 1099511628211) & ((1 << 64) - 1)
    assert h == int(expected,16), start
    checked += 1
cast_source = (Path(__file__).resolve().parents[1] / 'src' / 'havok_cast_probe.inc').read_text(encoding='utf-8')
assert struct.unpack_from('<Q', binary, 0x18C2008)[0] - pe.OPTIONAL_HEADER.ImageBase == 0xE820A0
call(0xEB34C6, 0x1484C40)
# Start collector: RSI retains the cast info. EDX has a zero-extended
# vertex count, so the adapter can forward [rsi+68] above its low bits.
assert binary[0xEB2EEF:0xEB2EF2] == bytes.fromhex('488bf2')
assert binary[0xEB3441:0xEB3444] == bytes.fromhex('418bd5')
assert binary[0xEB33F1:0xEB340B] == bytes.fromhex('488d85300100000f106120490f44c3458bce0f10314889442430')
assert binary[0xEB34D0:0xEB34D7] == bytes.fromhex('83bd7001000000')
assert binary[0x1487D46:0x1487D4F] == bytes.fromhex('410f11451041897d40')
assert binary[0xEB34F8:0xEB3514] == bytes.fromhex('f30f1046680f28a5400100000f28c80fc6c9000f2ecc0f820f010000')
assert 0xEB3514 + struct.unpack_from('<i', binary, 0xEB3510)[0] == 0xEB3623
bridge = re.search(r'unsigned char bridge\[\]=\{([^}]+)\}', cast_source)[1]
code = bytes(int(b.strip(), 0) for b in bridge.split(','))
assert code == bytes.fromhex('8b466848c1e020480bd048b8') + bytes(8) + bytes.fromhex('ffe0')
assert 'std::memcpy(bridge+12,&cast,8)' in cast_source
assert bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})\b',
             re.search(r'unsigned char call\[\]=\{([^}]+)\}', cast_source)[1])) == binary[0xEB34C6:0xEB34CB]
call(0xDE2BC3, 0xE8C400)
assert binary[0xDE2B6A:0xDE2B71] == bytes.fromhex('4c89a5b8000000')
assert binary[0xDE2A71:0xDE2A78] == bytes.fromhex('488d9580000000')
# Combat outliers: the solver reads [world+178h] and indexes it with
# [body+80h]*80h. Confirm RCX still points at world at the move call.
assert binary[0xDE2993:0xDE29A6] == bytes.fromhex('498bb778010000418b9c248000000048c1e307')
assert binary[0xDE2A86:0xDE2A89] == bytes.fromhex('498bcf')
# The public linear velocity getter takes body.motionId, calls the
# world+20h interface at +F8h and returns motion+60h. The getter
# below adds 158h to that interface, matching world+178h in the solver.
assert binary[0x11B1333:0x11B134E] == bytes.fromhex('4883c120488b114c8b82f80000008b908000000041ffd04883c060')
assert struct.unpack_from('<Q', binary, 0x18BC9C0 + 0xF8)[0] - pe.OPTIONAL_HEADER.ImageBase == 0xDABA20
assert binary[0xDABA20:0xDABA2F] == bytes.fromhex('4863c248c1e00748038158010000c3')
# PostCollide starts with store (RCX). The first range pass reads the
# exact stream, count, stride, and per-range count used by the probe.
assert binary[0xDAC92B:0xDAC932] == bytes.fromhex('488b8f90090000')
assert binary[0xE78292:0xE7829A] == bytes.fromhex('4539bc2428050000')
assert binary[0xE782B0:0xE782BF] == bytes.fromhex('4d8b8424200500004c03c34539780c')
call(0xE782CB, 0xE776F0)
assert binary[0xE77746:0xE7774A] == bytes.fromhex('418b460c')
assert binary[0xE78301:0xE78307] == bytes.fromhex('ffc74883c320')
checked += 1
assert binary[0x1484CD1:0x1484CD5] == bytes.fromhex('44897e40')
assert binary[0xEB3623:0xEB3627] == bytes.fromhex('837d7000')
assert binary[0x148800E:0x1488012] == bytes.fromhex('837e4000')
for begin, end in [(0xE820A0, 0xE8215C), (0xEB2EB0, 0xEB390F), (0x1484C40, 0x1488037)]:
    h = 14695981039346656037
    for byte in binary[begin:end]:
        h = ((h ^ byte) * 1099511628211) & ((1 << 64) - 1)
    assert f'0x{h:x}ull' in cast_source, hex(begin)
    checked += 1
vt = value('kDefaultQueueInterface')
assert struct.unpack_from('<Q', binary, vt + 0xA8)[0] - pe.OPTIONAL_HEADER.ImageBase == 0x9EB5D0
# The mode check selects the runner containing the signed sleep call. The sleep thunk loads a handle, then tail-calls WaitForSingleObject.
assert value('kDefaultQueueMode') == 0x36C
assert binary[0xA15AFE:0xA15B05] == bytes.fromhex('458b806c030000')
jump = value('kCollideSleep') + 8
assert binary[jump:jump+3] == bytes.fromhex('48ff25')
slot = jump + 7 + struct.unpack_from('<i', binary, jump+3)[0]
pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT']])
assert any(entry.address - pe.OPTIONAL_HEADER.ImageBase == slot and entry.name == b'WaitForSingleObject'
           for library in pe.DIRECTORY_ENTRY_IMPORT for entry in library.imports)
# The mode-0 call uses the same +0x20 task interface that the graph passes to queue slot 4.
at = value('kModeZeroExecute')
assert binary[at-16:at+6] == bytes.fromhex('488d431048894588488d55a0488b4b58488b01ff5010')
assert struct.unpack_from('<Q', binary, vt + 0x20)[0] - pe.OPTIONAL_HEADER.ImageBase == 0xA15830
assert binary[0xA1583C:0xA15840] == bytes.fromhex('4c894258')
assert binary[0x9EDC05:0x9EDC09] == bytes.fromhex('488b5310')
assert binary[0x9EC4AB:0x9EC4AF] == bytes.fromhex('4c8d4320')
assert binary[0x9EC6BB:0x9EC6BF] == bytes.fromhex('4c8934c8')
for raw, name in re.findall(r'{(0x[0-9A-Fa-f]+),"([A-Za-z]+)"}', source):
    vtable = int(raw, 16)
    if not (0x18C0000 <= vtable < 0x18D0000):
        continue
    col = struct.unpack_from('<Q', binary, vtable - 8)[0] - pe.OPTIONAL_HEADER.ImageBase
    offset = 0 if name == 'SolverScheduler' else 0x20
    assert struct.unpack_from('<I', binary, col + 4)[0] == offset
    if name == 'SolverScheduler':
        assert vtable == 0x18C5AC8 and struct.unpack_from('<Q', binary, vtable + 0x10)[0] - pe.OPTIONAL_HEADER.ImageBase == 0x15D8980
    td = struct.unpack_from('<I', binary, col + 12)[0]
    native_name = binary[td + 16:td + 128].partition(b'\0')[0]
    kind = 'U' if name == 'SolverScheduler' else 'V'
    assert native_name == f'.?A{kind}hknp{name}Task@@'.encode(), native_name
    assert struct.unpack_from('<Q', binary, vtable + 0x10)[0] == struct.unpack_from('<Q', binary, vtable - 0x20 + 0x30)[0]
checked += 1
# Parallel continuous casts run another callback, before SolveFinalize.
vt = value('kFullCastTable')
assert vt == 0x18C20D8
assert struct.unpack_from('<Q', binary, vt + 0x10)[0] - pe.OPTIONAL_HEADER.ImageBase == value('kFullCastProcess') == 0xE81D40
call(value('kMotionCall'), value('kMotionProcess'))
assert binary[0xE81F0B:0xE81F2D] == bytes.fromhex('498bcd4589460c4c8d4424404989164863c5488d3440498b4424184803f68b54f020')
assert binary[0xEC1509:0xEC1512] == bytes.fromhex('8bda4c8bf9488b5108')
assert binary[0xEC15C8:0xEC15DA] == bytes.fromhex('4d8b470848c1e607498b80780100004803c6')
assert binary[0xEC1759:0xEC177E] == bytes.fromhex('498b47084c8ba8780100004c03ee4c89ad18010000410f104d28450f107560f2410f105538')
assert binary[0xEC177E:0xEC1783] == bytes.fromhex('450f107d70')
assert binary[0xEC1D90:0xEC1D94] == bytes.fromhex('418b7d48')
assert binary[0xEC1DA0:0xEC1DB9] == bytes.fromhex('498b47084c8b70388bc725ffffff004869c0b00000004c03f0')
checked += 1
# BodyToObject key zero, eight-byte entries, hash probe from zero,
# property presence bitset and the shape type checked on a full sweep.
assert binary[0x10828A:0x1082B7] == bytes.fromhex(
    '4533c08b92f000000048895c243033db48897c24208bfb488b4858488b41204883c120448d4b08ff90e8000000')
assert struct.unpack_from('<Q', binary, 0x18BC9C0 + 0xE8)[0] - pe.OPTIONAL_HEADER.ImageBase == 0xDAB360
assert binary[0xDAB385:0xDAB395] == bytes.fromhex('4881c1b800000081e3ffffff00498bf9')
call(0xDAB395, 0xE3E770)
assert binary[0xDAB3A2:0xDAB3D0] == bytes.fromhex(
    '413959187633498b41088bcb48c1e905448bc383e31f8b14880fb6cbd3eaf6c20174164c0fafc74d034120498bc0')
assert binary[0xE3E775:0xE3E7A9] == bytes.fromhex(
    '448b490c4d8bd84585c97e4a440fb712bbffff00004c8b014169c2b179379e0fc84123c18bd048c1e204410fb70c10663bcb7422')
assert binary[0xE3E7B0:0xE3E7CB] == bytes.fromhex('66413bca741effc04123c18bd048c1e204410fb70c10663bcb75e5')
assert binary[0xE3E7D9:0xE3E7E1] == bytes.fromhex('498d40084803c2c3')
assert binary[0xEC6515:0xEC6531] == bytes.fromhex('498b4e78440fb6c741c0e8054533ff4c8975784885c9743380791813')
checked += 1
# Vehicle506 is only one native class. The 506 reads its speed gain
# marker, writes HP/death, then finds a particular 0xC0-byte ragdoll
# record via the wrapper, whose +F0 field contains the full body ID.
col = struct.unpack_from('<Q', binary, 0x17DB238 - 8)[0] - pe.OPTIONAL_HEADER.ImageBase
td = struct.unpack_from('<I', binary, col + 12)[0]
assert binary[td + 16:td + 96].partition(b'\0')[0] == b'.?AVVehicle506_Helicopter@@'
assert binary[0x653317:0x65331F] == bytes.fromhex('f30f10832c160000')
assert binary[0x632A2F:0x632A45] == bytes.fromhex('f30f1183f802000080bbe802000000c683e802000001')
assert binary[0x629AEB:0x629AF2] == bytes.fromhex('493bb6a8130000')
assert binary[0x650128:0x650148] == bytes.fromhex('488d144048c1e20648039198130000488b5250488b82000100008b92f0000000')
assert binary[0x6ED43F:0x6ED452] == bytes.fromhex('488b43404883c1184c8b11440fb680cc000000')
# Motion properties are separate from the quality library. Recover
# the iteration limit and both speed caps plus the packed 24-byte AABB.
assert binary[0xEC1B9C:0xEC1BB4] == bytes.fromhex('498b4708488b9028090000410fb74558486bc870488b5240')
assert binary[0xEC1C27:0xEC1C2A] == bytes.fromhex('8b4064')
assert binary[0xEC4C47:0xEC4C5D] == bytes.fromhex('8b85ec0c0000ffc08985ec0c00003b85f00000007445')
# The exit probe reads the live caller frame, anchored to both argument
# vectors. Check the target, the two exit conditions and the full caller
# except an independent hit-list hook (checked below).
call(value('kMotionExitCall'), value('kMotionExit'))
assert binary[0xEC1661:0xEC1669] == bytes.fromhex('440f2985c0050000')
assert binary[0xEC1B85:0xEC1B95] == bytes.fromhex('440f29ad900a0000440f2985a00a0000')
# The post-step center of mass is written as three doubles.
assert binary[0xEC2B38:0xEC2B4A] == bytes.fromhex('410f1145100f288d10040000f2410f114d20')
# Post-step observations use the live world motion count, native
# step and inverse-step vectors and the actual hkHalf inverse mass.
assert binary[0xDAB499:0xDAB4A2] == bytes.fromhex('8b8180010000894218')
assert binary[0xEC1643:0xEC1669] == bytes.fromhex(
    '450f108060050000498bb830050000410f10b8700500004889bdc0000000440f2985c0050000')
assert binary[0xEC4F60:0xEC4F79] == bytes.fromhex('0f299d800600000f599d60060000410f105528f2410f104d38')
# The packed displacement has angular XYZ and linear ZXY. The
# shuffle preserves Z at +34 and movlps writes XY to +38/+3C.
assert binary[0xEC4F79:0xEC4F95] == bytes.fromhex('0fc6caf40f28c30fc6c3a40f298d001200000f28ca0f15c80fc6d1c4')
assert binary[0xEC4F95:0xEC4F9F] == bytes.fromhex('410f115528410f135d38')
assert binary[0xEC5038:0xEC5042] == bytes.fromhex('410f115d28410f135538')
assert binary[0xDF6A54:0xDF6A61] == bytes.fromhex('0f1059700f104110f20f104920')
assert binary[0xDF6B01:0xDF6B12] == bytes.fromhex('0f587960410f11380f283c244883c428c3')
assert binary[0x11B141D:0x11B142D] == bytes.fromhex('f20f104040660f61d00f57c00fc6d2ff')
assert binary[0xEC1C27:0xEC1C3E] == bytes.fromhex('8b4064f30f1185280100008985f0000000899dec0c0000')
assert binary[0xEC29D4:0xEC29E9] == bytes.fromhex('0f2885900a00000f58c6410f47d40f2985900a0000')
assert binary[0xEC2B4A:0xEC2B5B] == bytes.fromhex('0f2885900a0000410f2ec00f8347210000')
assert binary[0xEC519D:0xEC51B6] == bytes.fromhex('498b4f084c8d8da00500000f283531f495004c8d85b0050000')
assert binary[0xEC5266:0xEC526A] == bytes.fromhex('418b5548')
# An exact-time full cast writes a type-5 event into this motion's
# unsealed range. The condition on the second motion determines the
# order of the two body IDs and the corresponding leaf keys.
assert binary[0xEC341B:0xEC3450] == bytes.fromhex(
    '498b4708488b50388b470425ffffff004869c8b0000000488d85200500004889442448399c0a80000000488d8de0070000410f94c1')
call(0xEC3491, 0xEC7170)
call(0xEC34F4, 0xEC7170)
assert binary[0xEC71AB:0xEC71F9] == bytes.fromhex(
    '4584c974128b3a418b98a0000000418bb0a4000000eb138b38488bc2418b98a4000000418bb0a0000000f30f10819c000000'
    '410f2e8424f0020000448b004c8945100f8a130100000f850d010000')
assert binary[0xEC7261:0xEC726D] == bytes.fromhex('050100800041890641ff4508')
assert binary[0xEC72A7:0xEC72B8] == bytes.fromhex('668911c74102000405004489410c897908')
assert binary[0xEC72FB:0xEC7306] == bytes.fromhex('895974f30f115970897178')
# Keys and IDs are not parallel arrays. R14 points to the descriptor
# whose body is the moving side (+0x0C). Its key is EBX (+0x74),
# compared against the descriptor then passed as argument six.
assert binary[0xEC736D:0xEC737E] == bytes.fromhex('4c8bb42418010000488b5510493b16743d')
assert binary[0xEC73BB:0xEC73C1] == bytes.fromhex('413b5e187438')
assert binary[0xEC73E4:0xEC73F9] == bytes.fromhex('895c2428488b80a00400004889442420e8f7f6ffff')
assert binary[0xEC6AF0:0xEC6B16] == bytes.fromhex(
    '48895c2420565741574883ec30488b01488bda33ff4d8bf8488bf1488b50788b442478894118')
# Both synchronized containers are supplied by the existing stock
# sites. 0xE84797 uses world+80 with stride 24 for previous AABBs.
assert binary[0x4C7332:0x4C733E] == bytes.fromhex('488d8f000b0000e8c2642200')
assert binary[0x62E81A:0x62E830] == bytes.fromhex('488d8b20130000488b5c24304883c4205fe9d0ef0b00')
assert binary[0xE53A54:0xE53A68] == bytes.fromhex('0f104b60f20f1053700f28c50fc6d1f40fc2d702')
assert binary[0xE8478B:0xE847B7] == bytes.fromhex(
    '4863c20f28cfffc2488d0c40488b86800000000f1004c80f58c80f110cc8f20f104cc8100f58ce0f134cc810')
# MovingFortress+0xB00 is its ragdoll and +0x1A8C selects the layer.
assert binary[0x4C12FE:0x4C131E] == bytes.fromhex(
    '488d96e0050000488d9e000b0000488bcbe8aca1220033d2488bcbe802862200')
assert binary[0x4CBADD:0x4CBB04] == bytes.fromhex(
    '8b918c1a000085d2740c83fa017518ba07000000eb05ba110000004881c1000b0000e81cd82100')
# Type metadata stores both the native member's name and its offset.
for slot, name, offset in ((0x1896488, 'numShapeKeyBits', 0x1C), (0x18A3A50, 'aabb', 0x70),
                            (0x18A3D48, 'estimatedNumShapeKeys', 0x98)):
    label = struct.unpack_from('<Q', binary, slot)[0] - pe.OPTIONAL_HEADER.ImageBase
    assert binary[label:label+len(name)+1] == name.encode() + b'\0'
    assert struct.unpack_from('<H', binary, slot+8)[0] == offset
call(0xE81F41, 0x12FE480)
assert binary[0x12FE480:0x12FE48A] == bytes.fromhex('448b52084403510c744f')
checked += 3
# Newly found and cached full-cast targets require a static or keyframed
# counterpart. Regular contact generation can use other collision pairs.
assert binary[0xEC249A:0xEC24B0] == bytes.fromhex('41f64054057416498bd6488d8de0070000e8d03f0000')
assert binary[0xEC63AF:0xEC63D9] == bytes.fromhex(
    '418bb0800000003bf1750741f64154057518413989800000000f859300000041f64054050f8488000000')
# Runtime part groups derive from mapped model ancestry. Prove the
# rebuild path; a serialized SHKT mask alone does not prove the live one.
for address, target in [(0x61B5AD, 0x64E3D0), (0x64E41A, 0x629450), (0x62990D, 0x6EB4C0),
                        (0x6EB51B, 0x6EB760), (0x6EB901, 0x6E8560), (0x6EB914, 0x6E6A50),
                        (0x6EB947, 0x1061C0), (0x6EB9A7, 0x106160), (0x6EB9B5, 0x11B1840)]:
    call(address, target)
    checked += 1
assert binary[0x6E8280:0x6E82B7] == bytes.fromhex(
    '488b4b60488b014863481085c9785d488d0c49498b4618488d0cc84885c9744c488b51084885d274db488b43504839425074d148895370')
assert binary[0x6E8913:0x6E8927] == bytes.fromhex('41ffc5418bcd83e11f488b4678898c0798000000')
assert binary[0x6EB980:0x6EB9A0] == bytes.fromhex('488b43704533c94885c07407448b8898000000448b83980000008b96d0010000')
assert binary[0x106160:0x10616A] == bytes.fromhex('b906000000e986c8c800')
assert binary[0xD929F0:0xD92A04] == bytes.fromhex('c1e205410bd1c1e205410bd0c1e2050bd18bc2c3')
for key, begin, end in [('kMotionProcess', 0xEC1480, 0xEC23F6), ('0xEC23FB', 0xEC23FB, 0xEC544F),
                        ('0xE81ED3', 0xE81ED3, 0xE81F2D), ('0xE81F32', 0xE81F32, 0xE81F4E),
                        ('0xEC7170', 0xEC7170, 0xEC7306),
                        ('kMotionExit', 0xE51ED0, 0xE51FA0)]:
    h = 14695981039346656037
    for byte in binary[begin:end]:
        h = ((h ^ byte) * 1099511628211) & ((1 << 64) - 1)
    assert f'matches({key},0x{end:X},0x{h:016X}ull)' in source
checked += 1
assert binary[0xDCFBC1:0xDCFBC8] == bytes.fromhex('c7436405000000')
assert binary[0xDCFB0F:0xDCFB1D] == bytes.fromhex('c7431000004843c743140000c842')
assert binary[0xEC2389:0xEC239F] == bytes.fromhex('410f105660f2410f104e700f2995b00400000fc6caf4')
# The isolated Primer look-ahead experiment uses the serialized cinfo
# copied to body.position.w. The full cast saves/zeros/restores this
# value. The part impulse still gets its mass from the motion.
assert binary[0x11BA278:0x11BA289] == bytes.fromhex('f30f10841f94000000f30f1185a4000000')
assert binary[0xDA61A0:0xDA61B0] == bytes.fromhex('f30f108694000000668945a88b868c00')
assert binary[0xE4214C:0xE4215C] == bytes.fromhex('418b8794000000488bce498b1789463c')
assert binary[0xE53760:0xE53765] == bytes.fromhex('f30f10733c')
call(0xEDA071, 0xED7130)
assert binary[0xEC1F3B:0xEC1F46] == bytes.fromhex('418b463c89461841895e3c')
assert binary[0xEC5291:0xEC5298] == bytes.fromhex('8b4818894c173c')
call(0x6E6016, 0x11B13D0)
assert binary[0x6E6012:0x6E6027] == bytes.fromhex('488b4b50e8b5b3ac000f28d8f30f5cdff3410f59d8')
checked += 2
# A death sample observes the regular world's IDs between completed
# physics steps. Confirm world selection, live-bit checks and the
# four transform columns without making new calls into the solver.
assert binary[0x11AD7F5:0x11AD7F9] == binary[0x11AD819:0x11AD81D] == bytes.fromhex('488b4e58')
assert binary[0x108264:0x108276] == bytes.fromhex('488b05eda6fa018bd1488d4810e86a500a01')
assert 0x10826B + struct.unpack_from('<i', binary, 0x108267)[0] == 0x20B2958
assert binary[0xDAC20E:0xDAC22B] == bytes.fromhex('3b4120731e4c69c0b00000004c03411841f6405403740c413950507506')
assert binary[0xDE2A6B:0xDE2A8F] == bytes.fromhex('410f105c2430488d9580000000410f1024240f28c2410f106c2410498bcf410f10742420')
# Extreme dispatch sampling uses only class 4 events forwarded to the
# native event dispatcher. Verify the first block cursor, the header
# length, subsequent block pointer/count and both pair-type guards.
assert binary[0xDAC924:0xDAC932] == bytes.fromhex('4c8b8780090000488b8f90090000')
assert binary[0xE78212:0xE78224] == bytes.fromhex('488b4208488b92e00400004c8bb078080000')
call(0xE782CB, 0xE776F0)
assert binary[0xE77724:0xE7774C] == bytes.fromhex(
    '498b0e48894c2420410fb74608488d59204803d848895c2428410fb74e0a894c2434418b460c2bc1')
assert binary[0xE777CA:0xE777D3] == bytes.fromhex('8b4424340fb70bffc8')
call(0xE777F0, 0xA0A6B0)
assert binary[0xA0A6C7:0xA0A6D1] == bytes.fromhex('488b01488b5008488911')
assert binary[0xA0A6D6:0xA0A6E3] == bytes.fromhex('0fb702458bc8413bc0440f4cc8')
assert binary[0x12FE960:0x12FE970] == bytes.fromhex('0fb64203488b4cc108488b0148ff6018')
assert binary[0xDA29B7:0xDA29CC] == bytes.fromhex('4d8b4500ba04000000488b8b78080000e8c4bf5500')
assert binary[0xE75DC4:0xE75DFC] == bytes.fromhex(
    '0fb746044c897424706683f80c0f8387000000418bec41be0800000085edb80c000000490f45c68b04308bc881e1ffffff0081f9ffffff00')
assert binary[0xE768F4:0xE76936] == bytes.fromhex(
    '0fb747046683f80c0f83ac0000004889ac24a0000000418bee4c89a424a8000000'
    '41bc080000000f1f44000085edb80c000000490f45c48b04388bc881e1ffffff00')
for vt, entry in ((0x18C1628, 0xE75D30), (0x18C1678, 0xE76850)):
    assert struct.unpack_from('<Q', binary, vt + 0x18)[0] - pe.OPTIONAL_HEADER.ImageBase == entry
checked += 2
# The full-cast hit-list optimization is valid only with this exact
# synchronous collector and the external-storage branch of hkArray.
hits_source = (Path(__file__).resolve().parents[1] / 'src' / 'havok_motion_hits.inc').read_text(encoding='utf-8')
ranges = re.findall(r'\{0x([A-F0-9]+),0x([A-F0-9]+),0x([A-F0-9]+)ull\}', hits_source)
assert len(ranges) == 9
for begin, end, fingerprint in ranges:
    h = 14695981039346656037
    for byte in binary[int(begin, 16):int(end, 16)]:
        h = ((h ^ byte) * 1099511628211) & ((1 << 64) - 1)
    assert h == int(fingerprint, 16), begin
assert 'kMotionCall=0xE81F2D,kMotion=0xEC1480,kQueryCall=0xEC23F6,kQuery=0xE4D480' in hits_source
assert binary[0xEC2367:0xEC237B] == bytes.fromhex('48895d78899d80000000c7858400000000000080')
call(0xEC23F6, 0xE4D480)
assert binary[0xE4D584:0xE4D597] == bytes.fromhex('498b8ec00400004c8bc5488bd6488b01ff5078')
assert struct.unpack_from('<Q', binary, 0x1C21450 + 0x78)[0] - pe.OPTIONAL_HEADER.ImageBase == 0x16060A0
call(0x160629C, 0x15FBA80)
for site in (0x15FBBB1, 0x15FBCC8, 0x15FBDF4, 0x15FBF8F):
    call(site, 0x1605DC0)
assert binary[0x1605E36:0x1605E4C] == bytes.fromhex('8b470c488d570c25ffffff3f8b4f088d69013bc57d1f')
assert binary[0x1605E7A:0x1605E82] == bytes.fromhex('8b43508902896f08')
call(0x1605E60, 0x107320)
assert binary[0x107362:0x107382] == bytes.fromhex('41b804000000498bce89742420418b0223c303c03bc30f42d83bfb0f4fdf8bd3')
call(0x107382, 0x97C890)
# Negative capacity: allocate and copy size*4 bytes without freeing
# the caller-provided data. A grown array gets a normal capacity.
assert binary[0x97C9B2:0x97C9B6] == bytes.fromhex('85ff7839')
assert binary[0x97C9EF:0x97CA0D] == bytes.fromhex('41ff51084c638424a0000000498bd44c0fafc6488bc8488be8e86ddd9500')
assert binary[0x97CA2D:0x97CA30] == bytes.fromhex('41891e')
# Caller drops external memory by testing the sign bit before free.
assert binary[0xEC24E1:0xEC24F3] == bytes.fromhex('448b8d84000000899d800000004585c97822')
call(0xEC2510, 0x97B150)
checked += 9
# Long native tree jobs enter through a secondary hkcd task vtable.
vt = value('kTreeBuildTable')
assert vt == 0x1C12DB8 and '{kTreeBuildTable,"SimdTreeBuildFirstNLevels"}' in source
col = struct.unpack_from('<Q', binary, vt - 8)[0] - pe.OPTIONAL_HEADER.ImageBase
assert struct.unpack_from('<I', binary, col + 4)[0] == 0x20
td = struct.unpack_from('<I', binary, col + 12)[0]
assert binary[td + 16:td + 160].partition(b'\0')[0] == (
    b'.?AU?$hkcdBuildFirstNLevels@UhkcdRefitWithAabbFloat3Wrapper@Build@hkcdSimdTreeUtils@@@Build@hkcdSimdTreeUtils@@'
)
assert struct.unpack_from('<Q', binary, vt + 0x10)[0] - pe.OPTIONAL_HEADER.ImageBase == value('kTreeBuildProcess') == 0x14A37B0
for vt, name, process, rtti_name in (
    (0x1C12E10, 'SimdTreeBuildRanges', 0x14A5C90,
     b'.?AU?$hkcdBuildRangesTask@UhkcdRefitWithAabbFloat3Wrapper@Build@hkcdSimdTreeUtils@@@Build@hkcdSimdTreeUtils@@'),
    (0x1C21750, 'SimdTreeBroadPhaseFinalize', 0x16059B0, b'.?AUFinalize@hknpSimdTreeBroadPhaseTasks@@'),
):
    assert f'{{0x{vt:X},"{name}"}}' in source
    col = struct.unpack_from('<Q', binary, vt - 8)[0] - pe.OPTIONAL_HEADER.ImageBase
    td = struct.unpack_from('<I', binary, col + 12)[0]
    assert binary[td + 16:td + 160].partition(b'\0')[0] == rtti_name
    assert struct.unpack_from('<Q', binary, vt + 0x10)[0] - pe.OPTIONAL_HEADER.ImageBase == process
# Broad-phase layer input size, bit fields, and the four member addresses
# used to distinguish this layout from other users of the build template.
assert binary[0x1601498:0x160149F] == bytes.fromhex('4184b7e01a0000')
assert binary[0x16014A5:0x16014AA] == bytes.fromhex('41837f5000')
assert binary[0x1601617:0x160161E] == bytes.fromhex('418587e41a0000')
assert binary[0x16015A0:0x16015A4] == bytes.fromhex('4d8d4f28')
assert binary[0x16015AE:0x16015B2] == bytes.fromhex('4d8d4770')
assert binary[0x16015D2:0x16015D6] == bytes.fromhex('498d4f48')
assert binary[0x16015EE:0x16015F7] == bytes.fromhex('498d47084889442438')
call(0x160160F, 0x14A1960)
call(0x14A1A4C, 0x149B680)
call(0x149B70D, 0x149CA10)
assert binary[0x149CA31:0x149CA35] == bytes.fromhex('48895130')
assert binary[0x149CA48:0x149CA50] == bytes.fromhex('4c8941384c894940')
assert binary[0x149CA84:0x149CA88] == bytes.fromhex('48894368')
assert binary[0x14A38E4:0x14A38F3] == bytes.fromhex('498b5f184d8b77484883c3204c3bf3')
assert binary[0x14A3964:0x14A3968] == bytes.fromhex('498b5f10')
checked += 3
# PostCollide is split at the stock calls. The listener bridge recreates both volatile arguments.
for probe, callee in [('kContactDispatchCall','kContactDispatch'),('kPostCollideSignalCall','kPostCollideSignal'),
                      ('kEventCommandCall','kEventCommand')]:
    call(value(probe),value(callee))
at = value('kEventListenerCall')
assert binary[at:at+10] == bytes.fromhex('4c8bc5498bd741ff5118')
assert binary[0xE75F98:0xE75F9B] == bytes.fromhex('4c8b09')   # r9 is the listener vtable
assert binary[0xE76970:0xE76974] == bytes.fromhex('66394704') # event kind at event+4
assert binary[0x12FE960:0x12FE964] == bytes.fromhex('0fb64203') # command kind at record+3
for vt, member in ((0x17E7538, 0x6DBD30), (0x1AE33F8, 0x11B9CF0)):
    assert struct.unpack_from('<Q', binary, vt+0x18)[0] - pe.OPTIONAL_HEADER.ImageBase == member
    assert binary[member:member+11] == bytes.fromhex('488bc1488b491048ff6018')
checked += 4
# The Present command's rcx: lea rcx, [rip+disp] at 0x11A308E, the renderer.
assert binary[0x11A308E:0x11A3091] == bytes.fromhex('488d0d')
assert 0x11A3095 + struct.unpack_from('<i', binary, 0x11A3091)[0] == value('kRenderer')
# The render thread's Present: call qword ptr [rax+0x40] (slot 8) at 0x1118B45, rax the swap chain's vtable.
assert binary[0x1118B45:0x1118B48] == bytes.fromhex('ff5040')
# The occlusion query read: its wait flag is the caller's byte at [rsp+0x20] (mov [rsp+0x20], al at 0x11E4230), and it
# reads the query with GetData (call qword ptr [rax+0xE8]) at 0x1631860, flags 0 (mov dword ptr [rsp+0x20], 0).
assert binary[0x11E4230:0x11E4234] == bytes.fromhex('88442420')
assert binary[0x1631860:0x1631866] == bytes.fromhex('ff90e8000000')
assert binary[0x163184C:0x1631854] == bytes.fromhex('c744242000000000')
# Umbra's found objects: the commander callback's command 3 (its jump table at 0x11E435C) is the getDataCount call
# (mov rcx, r13 the commander), the thunk is the umbra_sandlot import, and the view is the dword at r13+0xE4.
assert struct.unpack_from('<I', binary, 0x11E435C + 3 * 4)[0] == value('kVisibleCall') - 3
assert binary[value('kVisibleCall') - 3:value('kVisibleCall')] == bytes.fromhex('498bcd')
assert binary[0x11E21C6:0x11E21CE] == bytes.fromhex('4183bd' + struct.pack('<I', value('kCommanderView')).hex() + '01')
thunk = value('kDataCount')
assert binary[thunk:thunk + 2] == bytes.fromhex('ff25')
slot = thunk + 6 + struct.unpack_from('<i', binary, thunk + 2)[0]
assert any(entry.address - pe.OPTIONAL_HEADER.ImageBase == slot and entry.name == b'?getDataCount@Commander@Umbra@@IEBAHXZ'
           for library in pe.DIRECTORY_ENTRY_IMPORT for entry in library.imports)
# System::update's steps a frame: the whole ticks due clamped (cmp ebx, ebp; then cmova) right after the tick wait.
assert binary[0x11A2F76:0x11A2F78] == bytes.fromhex('3bdd')
print(f'perf probe anchors ok ({checked} call sites)')
