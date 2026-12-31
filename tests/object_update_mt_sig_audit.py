"""The sites src/object_update_mt.cpp (slot5 bones -> collision proxies on worker threads, docs/re/object-update-mt-re.md)
patches, checked against the real EDF.dll read as a file (never loaded). Every constant comes from
src/object_update_mt_logic.h by name: the code fingerprints the install checks, the update window's lock / unlock calls
(System::update) and their targets, the InsectBase / HumanBase calls to 0x6ED800 and the 0x6EDCA0 call before each, the
gate sites' bytes (mid-function, inside their function's .pdata range, no rip-relative operand displaced) and the
stock 0x6EDC0C call into 0x109B50 (native_body_math redirects it; the commit keeps its prefetch). An EDF.dll path as
the argument, else the game gamedir finds; exit 77 (skipped) without one."""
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
pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_EXCEPTION']])
img = pe.get_memory_mapped_image()
functions = sorted((f.struct.BeginAddress, f.struct.EndAddress) for f in pe.DIRECTORY_ENTRY_EXCEPTION)
src = open(os.path.join(ROOT, 'src', 'object_update_mt_logic.h'), encoding='utf-8').read()
checks = 0


def check(ok: object, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


consts = {m[0]: int(m[1], 0) for m in re.findall(r'\b(k\w+)=(0x[0-9A-Fa-f]+|\d+)\b', src)}
arrays = {name: bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})\b', body))
          for name, body in re.findall(r'\b(k\w+)\[\]\{([^}]*)\}', src)}


def fnv(b: int, e: int) -> int:
    h = 14695981039346656037
    for x in img[b:e]:
        h = ((h ^ x) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def call_target(at: int) -> int:
    check(img[at] == 0xE8, f'EDF+{at:#x} is not a rel32 call')
    return at + 5 + struct.unpack_from('<i', img, at + 1)[0]


def function_of(at: int) -> tuple[int, int] | None:
    for b, e in functions:
        if b <= at < e:
            return b, e
    return None


# fingerprints
ranges = re.findall(r'\{(0x[0-9A-Fa-f]+),(0x[0-9A-Fa-f]+),(0x[0-9A-Fa-f]+)ull\}', src)
check(len(ranges) == 53, f'{len(ranges)} code ranges in the header')
for b, e, h in ranges:
    check(fnv(int(b, 16), int(e, 16)) == int(h, 16), f'fingerprint EDF+{b}..{e}')
check(img[consts['kDeleteNoopSlot']:consts['kDeleteNoopSlot'] + 3] == b'\xC2\x00\x00', 'kDeleteNoopSlot is ret 0')

# The matrix->quaternion pass is a pure prefix of the body's setter.
# The remainder still owns membership, the active velocity solve, and
# the detached body's native transform publication.
check(call_target(0x11B0ADC) == consts['kBodyQuaternion'], 'body conversion uses the original matrix')
check(call_target(0x11B0AF0) == consts['kBodyMove'], 'body setter keeps the same MoveTo call')
check(img[0x11B0AE1:0x11B0AF0] == bytes.fromhex('488d53300f28de4c8d442420488bcf'),
      'MoveTo receives transform+0x30, quaternion scratch and original dt')
check(call_target(0x11B0B61) == 0x17E720 and call_target(0x11B0BD7) == 0xEA10B0 and
      call_target(0x11B0C07) == 0x98F400, 'membership, active velocity solve and detached publication')
check(call_target(0x11B10C8) == consts['kStateAngular'], 'body angular wrapper uses the same state transform')
for slot, name in ((0x80, 'kReadBody'), (0xF8, 'kReadMotion')):
    entry = struct.unpack_from('<Q', img, consts['kReader'] + slot)[0]
    check(entry == pe.OPTIONAL_HEADER.ImageBase + consts[name], f'stock reader slot {slot:#x}')
for call in (0x11B1322, 0x11B1098):
    check(img[call:call + 6] == bytes.fromhex('ff9080000000'), 'both getters resolve the same body record')
for call in (0x11B1341, 0x11B10B7):
    check(img[call:call + 9] == bytes.fromhex('8b908000000041ffd0'), 'both getters use motion id at body+80')
check(img[0xDAB170:0xDAB183] == bytes.fromhex('8bc225ffffff004869c0b000000048034118c3'),
      'body address is reader[0x18] + 0xB0 * (id & 0xFFFFFF)')
check(img[0xDABA20:0xDABA2F] == bytes.fromhex('4863c248c1e00748038158010000c3'),
      'motion address is reader[0x158] + 0x80 * motion')

check(img[0xDAC15E:0xDAC161] == bytes.fromhex('3b4120') and
      img[0xDAC16E:0xDAC174] == bytes.fromhex('42f644015403') and
      img[0xDAC176:0xDAC17B] == bytes.fromhex('4239540150'),
      'stock validity uses the body count, live flags and full id')
check(img[0x11B134A:0x11B134E] == bytes.fromhex('4883c060'),
      'linear velocity returns the vector at motion+60')

# the window and the registrations
for site, name, target in (('kWindowOpen', 'kCallLock', 'kProxyLock'), ('kWindowClose', 'kCallUnlock', 'kProxyUnlock'),
                           ('kRegisterInsect', 'kCallInsect', 'kBonesToProxies'),
                           ('kRegisterHuman', 'kCallHuman', 'kBonesToProxies'),
                           ('kRegisterBattery', 'kCallBattery', 'kBonesToProxies'),
                           ('kRegisterAttachment', 'kCallAttachment', 'kBonesToProxies')):
    at = consts[site]
    check(img[at:at + 5] == arrays[name], f'{site} bytes')
    check(call_target(at) == consts[target], f'{site} calls {target}')
for lock in ('kProxyLock', 'kProxyUnlock'):   # both `ret 0`: no state to keep across the window
    check(img[consts[lock]:consts[lock] + 3] == b'\xC2\x00\x00', f'{lock} is ret 0')
check(function_of(consts['kWindowOpen']) == function_of(consts['kWindowClose']), 'window calls in one function')
check(consts['kWindowOpen'] < consts['kWindowClose'], 'open before close')
# physics -> bones right before each registration (the pose the bones -> proxies pass reads)
for site, before in (('kRegisterInsect', 0x4A9835), ('kRegisterHuman', 0x57580D),
                     ('kRegisterBattery', 0x4D1E31), ('kRegisterAttachment', 0x4D4DAE)):
    check(call_target(before) == consts['kPhysicsToBones'], f'0x6EDCA0 before {site}')
    check(function_of(before) == function_of(consts[site]), f'{site} and its 0x6EDCA0 in one function')
# Synchronous vehicle slot 45 and fortress root. Verify both forms
# of entry and their original active containers, never switch a call to
# a tail jump or delay the write across the subsequent owner callbacks.
tail_at = consts['kImmediateVehicle']
check(img[tail_at:tail_at+5] == arrays['kVehicleTail'] and img[tail_at] == 0xE9, 'vehicle retains its tail jump')
check(tail_at + 5 + struct.unpack_from('<i', img, tail_at+1)[0] == consts['kBonesToProxies'], 'slot 45 target')
check(img[0x62E81A:0x62E821] == bytes.fromhex('488d8b20130000'), 'vehicle container at +0x1320')
check(call_target(0x62E7E4) == consts['kPhysicsToBones'] and call_target(0x62E7F4) == 0x1100B90,
      'vehicle reads physics and resolves the skeleton first')
for caller in (0x6437DF, 0x65271D):
    check(call_target(caller) == 0x62E7D0, 'direct vehicle slot 45 invocation')
check(img[0x63028C:0x630292] == bytes.fromhex('ff9068010000'), 'virtual vehicle slot 45 invocation')
check(call_target(consts['kImmediateFortress']) == consts['kBonesToProxies'] and
      img[0x4C7332:0x4C7339] == bytes.fromhex('488d8f000b0000'), 'fortress root container at +0xB00')
check(call_target(0x4C731D) == consts['kPhysicsToBones'] and call_target(0x4C732D) == 0x1100B90 and
      call_target(0x4C7345) == 0x6C7700, 'fortress update order around synchronous body writes')
# HumanoidBase and HumanoidPartsBreak invoke one multi-model loop.
# Its main piece has an optional 0x116C700, not a mandatory 0x6EDCA0.
for site, lea, source in (('kRegisterHumanoid', '488d8b00050000', 0x496B30),
                          ('kRegisterPiece', '488d8e00050000', 0x496BAD),
                          ('kRegisterMonster', '488d8fa00d0000', 0x4BD100),
                          ('kRegisterBasicAnim', '498d8e800d0000', 0x317B20),
                          ('kRegisterUfo507', '488d8ff0100000', 0x52EF70),
                          ('kRegisterUfo515', '488d8f000b0000', 0x5371C0),
                          ('kRegisterNephila', '488d8e000b0000', 0x4E0870),
                          ('kRegisterDeiroiFoot', '488b8e90070000', 0x328410),
                          ('kRegisterMissile', '488d8fc00c0000', 0x266D40),
                          ('kRegisterDeiroi', '488d8f600b0000', 0x31F6F0),
                          ('kRegisterUfoCarrier', '488d8f600b0000', 0x4F74D0),
                          ('kRegisterUfoMother511', '488d8f000e0000', 0x505920)):
    at = consts[site]
    check(img[at-7:at] == bytes.fromhex(lea), f'{site} container displacement')
    check(function_of(at)[0] == source and call_target(at) == consts['kBonesToProxies'], f'{site} target')
for caller, source in ((0x472AC1, 0x470D10), (0x489733, 0x489700)):
    check(function_of(caller)[0] == source and call_target(caller) == 0x496B30, 'model loop slot-5 owner')
for at in (0x496C5F, 0x4BD364, 0x317B75, 0x52F72B, 0x537811, 0x4E089F,
           0x328464, 0x266DFA, 0x31F71C, 0x4F7BCD, 0x5059A7):
    check(call_target(at) == consts['kPhysicsToBones'], 'physics read precedes the captured pose')
for at in (0x496C88, 0x4BD374, 0x317B88, 0x52F73E, 0x537824, 0x4E08B2,
           0x32847B, 0x266E0A, 0x31F72C, 0x4F7BDE, 0x5059B7):
    check(call_target(at) == 0x1100B90, 'skeleton update precedes the captured pose')
check(call_target(0x472AE2) == call_target(0x4BD39E) == call_target(0x317BAA) ==
      call_target(0x52F756) == call_target(0x53783C) == call_target(0x4E08CA) ==
      call_target(0x32849F) == call_target(0x266E22) == call_target(0x4F7C09) ==
      call_target(0x5059DA) == 0x6C7700, 'post-pose bone readers')
check(call_target(0x472B02) == call_target(0x489752) == 0x118A1B0, 'deletion still passes a flush gate')

# the node pose call native_body_math redirects (and the commit keeps its prefetch)
check(call_target(0x6EDC0C) == consts['kSetNodeMatrix'], '0x6EDC0C calls 0x109B50')
tail = [at for at in range(0x6EDC11, 0x6EDC92 - 4) if img[at] == 0xE8 and
        at + 5 + struct.unpack_from('<i', img, at + 1)[0] in (consts['kCompoundUpdate'], consts['kProxyUnlock'])]
check(len(tail) == 2, '0x6ED800 ends with the compound update and the unlock')

# gates
gates = re.findall(r'\{(0x[0-9A-Fa-f]+),(0x[0-9A-Fa-f]+),(\d+),Src::k\w+,Gate::k\w+,\{([^}]*)\}\}', src)
check(len(gates) == 11, f'{len(gates)} gates in the header')
for fn, site, size, body in gates:
    fn, site, size = int(fn, 16), int(site, 16), int(size)
    expect = bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})\b', body))
    check(len(expect) == size and 5 <= size <= 16, f'gate EDF+{site:#x} size')
    check(img[site:site + size] == expect, f'gate EDF+{site:#x} bytes')
    owner = function_of(site)
    check(owner is not None and owner[0] == fn and site > fn and site + size <= owner[1], f'gate EDF+{site:#x} inside {fn:#x}')
    # no rip-relative operand among the displaced bytes (ModRM mod 00 rm 101)
    check(not any((b & 0xC7) == 0x05 for b in expect[1:]), f'gate EDF+{site:#x} rip-relative')

# data the stock code reads
for name in ('kRestMask', 'kRestTolerance', 'kStepDt', 'kAabbInitMin', 'kAabbInitMax', 'kAabbDefaultMin',
             'kAabbDefaultMax', 'kFilterWrapper', 'kShapeFunctions', 'kPoseEpsFlt', 'kPoseEpsDbl',
             'kHalfVec', 'kMaxU16Vec'):
    check(consts[name] < pe.OPTIONAL_HEADER.SizeOfImage, f'{name} inside the image')
check(call_target(0xE515E1) == consts['kPoseApproxEq'], 'setBodyTransform calls kPoseApproxEq')
check(call_target(0x11B0949) == consts['kIsActive'], 'bodyActivate tests membership before adding')
check(struct.unpack_from('<Q', img, consts['kReader'] + 0x70)[0] ==
      pe.OPTIONAL_HEADER.ImageBase + consts['kIsAdded'], 'reader membership slot')
check(call_target(0xE5165F) == consts['kBodyWritePose'], 'setBodyTransform calls kBodyWritePose')
check(call_target(0xE5167E) == consts['kSetPoseImpl'], 'setBodyTransform calls kSetPoseImpl')
check(call_target(0xDB0F18) == consts['kBodyUpdateInv'], 'setBodyTransformImpl static branch calls kBodyUpdateInv')
# The staged commit copies back the inverse translation and quaternion only. The caller and
# kBodyQuaternion are already fingerprinted above. Pin the remaining helper's transform reads too.
check(call_target(0xDE97A1) == 0x97DA80 and fnv(0x97DA80, 0x97DAF2) == 0xDBAA3D87526BE8F4,
      'body inverse reads the four transform rows into scratch')
check(call_target(0xDE97B2) == consts['kBodyQuaternion'], 'body inverse uses the audited quaternion writer')
check(struct.unpack_from('<4f', img, consts['kHalfVec']) == (0.5, 0.5, 0.5, 0.5), 'half margin scale')
check(struct.unpack_from('<4f', img, consts['kMaxU16Vec']) == (65535.0, 65535.0, 65535.0, 65535.0), 'u16 margin clamp')
check(struct.unpack_from('<4f', img, consts['kAabbDefaultMin']) == (-1.0, -1.0, -1.0, 1.0), 'default min')
check(struct.unpack_from('<4f', img, consts['kAabbDefaultMax']) == (1.0, 1.0, 1.0, 1.0), 'default max')
# 0x1061E0 reads the 32 layer masks from +0x24 of the filter the wrapper at 0x20B2970 holds
flt = consts['kCollisionFilter']
check(function_of(flt) is None and img[flt - 1] == 0xCC, 'collision filter is a leaf function start')
# what FilterMayHitProxies mirrors: the group bits 0x7FFF8000 tested first, then [wrapper+8] and the layer mask
# dword [filter + layer*4 + 0x24] anded with 1 << other layer
check(img[flt + 0x08:flt + 0x0D] == b'\xA9\x00\x80\xFF\x7F', 'collision filter group mask 0x7FFF8000')
check(img[flt + 0x4F:flt + 0x53] == b'\x48\x8B\x51\x08', 'collision filter reads [wrapper+8]')
check(img[flt + 0x62:flt + 0x67] == b'\x46\x8B\x4C\x82\x24', 'collision filter reads the masks at +0x24')
print(f'object update multithread signatures: {checks} checks, {len(ranges)} fingerprints, {len(gates)} gates ok')
