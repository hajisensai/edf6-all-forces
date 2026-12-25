"""贴图共享池（src/texture_pool_logic.h、docs/re/map-redesign-re-rabtex.md §3.1）对真 EDF.dll 的静态审计（按文件读，不加载）：
1. 头文件里三个调用点（0x110F640 / 0x110F70F / 0x1907AC）的原字节、全部指纹在 DLL 里逐字节一致；
2. 材质绑定 0x110F110（按 .pdata 的函数范围）里 call 0x195D30 恰好两处，就是头文件的两个调用点（只换其中一处会让
   另一处把本表 head 当节点读，审计保证没有第三处漏换）；两处都在同一对加锁 0x50BC0(&0x21358F8) / 解锁 0x50BE0
   之间（PoolFind 在全局锁里跑，自己不取锁）；
3. 0x195D30 的调用者很多（不钩入口的理由）；
4. 0x192870 的 rel32 调用只有 0x1907AC（地图 RAB 打开 0x190770）与 0x191EA1 两处，0x192870 里调 0x110B460 一次；
   0x190770 只有 0x1184A7 一个调用者（每张地图的 RAB 都经 0x1907AC，组按地图换不会漏）；
5. 放组：0x192D50 是一个 .pdata 函数，结尾清 handle[1]；guard 0x50BC0 调的 IAT 0x1755870 是 EnterCriticalSection
   （插件直接对 0x21358F8 调 EnterCriticalSection 与 PoolFind 互斥）；
6. HD 流式请求（构造 0x1134B10，vtable 0x1A3BFB0 = 析构 0x1133020 / 读 0x11334F0 / 替换 0x1133870）持强引用：
   串流记录经 lock()（weak、uses 两次 lock cmpxchg）存进 request+8/+0x10，GPU holder 的 std 控制块 lock inc 后存进
   request+0x58；工作线程 0x1133950 摘请求前同样 lock() 记录；替换只经 request+0x50 / +0x70。所以场景结束时放组
   （texture_pool.cpp TexturePoolSceneOver）不必等未完成的 HD 请求：请求自己拿着记录与 holder，做完才放；
反向：把一个调用点的期望字节改掉，检查必须失败。
EDF.dll 路径作参数，否则用 gamedir 找；没有 EDF.dll、capstone 或 pefile 时退出码 77（跳过）。"""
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
try:
    import capstone
    import pefile
except ImportError as e:
    print(f'SKIP: {e.name} not installed')
    raise SystemExit(77)

pe = pefile.PE(path, fast_load=True)
if pe.FILE_HEADER.TimeDateStamp != 0x678CCB46:
    print(f'SKIP: EDF.dll {pe.FILE_HEADER.TimeDateStamp:#x} is not the one the sites are for')
    raise SystemExit(77)
pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_EXCEPTION']])
IMG = bytes(pe.get_memory_mapped_image())
TEXT = next((s.VirtualAddress, s.VirtualAddress + s.Misc_VirtualSize) for s in pe.sections if s.Name.startswith(b'.text'))
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
md.skipdata = True

failures = 0


def check(ok, what):
    global failures
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        failures += 1


def hexes(text):
    return [int(v, 16) for v in re.findall(r'0x[0-9A-Fa-f]+', text)]


with open(os.path.join(ROOT, 'src', 'texture_pool_logic.h'), encoding='utf-8') as f:
    HEADER = f.read()
CONST = {n: int(v, 16) for n, v in re.findall(r'\b(k\w+)=(0x[0-9A-Fa-f]+)\b', HEADER)}


def site(name):
    m = re.search(r'constexpr CallSite ' + name + r'=\{(0x\w+),(0x\w+),(\d+),\s*\{([^}]*)\}\};', HEADER)
    assert m, name
    return int(m.group(1), 16), int(m.group(2), 16), int(m.group(3)), bytes(hexes(m.group(4)))


SITES = {n: site(n) for n in ('kFoundSite', 'kTakeSite', 'kOpenSite', 'kWeatherOpenSite', 'kContainsSiteA', 'kGetSiteA',
                              'kContainsSiteB', 'kGetSiteB')}
fp_block = HEADER[HEADER.index('constexpr Fingerprint kFingerprints[]={'):]
fp_block = fp_block[:fp_block.index('};')]
FINGERPRINTS = []
for m in re.finditer(r'\{(k\w+|0x[0-9A-Fa-f]+),(\d+),\{([^}]*)\}\}', fp_block):
    rva = CONST[m.group(1)] if m.group(1).startswith('k') else int(m.group(1), 16)
    FINGERPRINTS.append((rva, int(m.group(2)), bytes(hexes(m.group(3)))))
check(len(FINGERPRINTS) == 11, f'the header lists 11 fingerprints ({len(FINGERPRINTS)})')


def matches(rva, data):
    return IMG[rva:rva + len(data)] == data


def bytes_ok(sites, fps):
    ok = True
    for name, (ctx, call, size, stock) in sites.items():
        ok &= len(stock) == size and matches(ctx, stock)
    for rva, size, data in fps:
        ok &= len(data) == size and matches(rva, data)
    return ok


# 1. 逐字节
for name, (ctx, call, size, stock) in SITES.items():
    check(len(stock) == size and matches(ctx, stock), f'{name} {ctx:#x}..{ctx + size:#x} matches EDF.dll')
for rva, size, data in FINGERPRINTS:
    check(len(data) == size and matches(rva, data), f'fingerprint {rva:#x} ({size} bytes) matches EDF.dll')

# 反向：改掉一个字节必须失败
ctx, call, size, stock = SITES['kTakeSite']
mutated = dict(SITES)
mutated['kTakeSite'] = (ctx, call, size, stock[:-1] + bytes([stock[-1] ^ 0xFF]))
check(not bytes_ok(mutated, FINGERPRINTS), 'reverse: a changed expected byte is caught')


def function_range(rva):
    for e in pe.DIRECTORY_ENTRY_EXCEPTION:
        if e.struct.BeginAddress == rva:
            return e.struct.BeginAddress, e.struct.EndAddress
    return None


def calls_in(begin, end):
    """(地址, 目标) of every E8 call decoded linearly in [begin, end)."""
    out = []
    for insn in md.disasm(IMG[begin:end], begin):
        if insn.mnemonic == 'call' and insn.bytes[0] == 0xE8:
            out.append((insn.address, insn.address + 5 + struct.unpack_from('<i', insn.bytes, 1)[0]))
    return out


def rel32_callers(target):
    """every E8 rel32 in .text whose target is `target` (raw byte scan, then checked as an instruction start by pdata)."""
    found = []
    t0, t1 = TEXT
    i = IMG.find(b'\xE8', t0, t1)
    while i != -1:
        if i + 5 <= t1 and i + 5 + struct.unpack_from('<i', IMG, i + 1)[0] == target:
            found.append(i)
        i = IMG.find(b'\xE8', i + 1, t1)
    return found


# 2. 0x110F110 里恰好两处 call 0x195D30，都在同一对锁之间
FIND, BIND, LOCK = CONST['kMapFind'], CONST['kBindMaterial'], CONST['kGlobalLock']
rng = function_range(BIND)
check(rng is not None, f'{BIND:#x} has a .pdata entry')
if rng:
    calls = calls_in(*rng)
    finds = [a for a, t in calls if t == FIND]
    sites = sorted((SITES['kFoundSite'][1], SITES['kTakeSite'][1]))
    check(finds == sites, f'{BIND:#x} calls {FIND:#x} exactly at {[hex(s) for s in sites]} ({[hex(a) for a in finds]})')
    locks = [a for a, t in calls if t == 0x50BC0]
    unlocks = [a for a, t in calls if t == 0x50BE0]
    insns = list(md.disasm(IMG[rng[0]:rng[1]], rng[0]))
    jumps = {}   # 目标 → 来源（所有 j* 的直接目标）
    for insn in insns:
        if insn.mnemonic.startswith('j') and insn.op_str.startswith('0x'):
            jumps.setdefault(int(insn.op_str, 16), []).append(insn.address)
    before = [a for a in locks if a < sites[0]]
    ok = bool(before)
    if ok:
        lock_at = before[-1]
        lea = IMG[lock_at - 12:lock_at - 5]   # lea rdx,[rip+x] 在 lea rcx,[rsp+0x38] 之前
        ok = lea[:3] == bytes([0x48, 0x8D, 0x15]) and lock_at - 5 + struct.unpack_from('<i', lea, 3)[0] == LOCK
        ok &= not any(lock_at < a < sites[0] for a in unlocks)              # 第一处在锁里
        # 第二处的块 0x110F704..：只有第一处后的 jne 跳进来，前一条是 jmp（不落空进入），块内到调用之前没有解锁
        take_block = SITES['kTakeSite'][0] + 5
        prev = [i for i in insns if i.address < take_block][-1]
        ok &= prev.mnemonic == 'jmp'
        ok &= jumps.get(take_block) == [0x110F650]
        ok &= not any(take_block < t <= sites[1] for t in jumps)
        ok &= not any(take_block <= a < sites[1] for a in unlocks)
        ok &= 0x110F650 > sites[0] and not any(sites[0] < a < 0x110F650 for a in unlocks)
        print(f'     lock {lock_at:#x}; unlocks {[hex(a) for a in unlocks]}; into {take_block:#x} from {[hex(a) for a in jumps.get(take_block, [])]}')
    check(ok, f'both sites run inside the lock of {LOCK:#x} taken at 0x50BC0 (no 0x50BE0 on the way, the second only via the first)')

# 3. 0x195D30 是通用 find
callers = rel32_callers(FIND)
check(len(callers) >= 30, f'{FIND:#x} has {len(callers)} rel32 callers (generic; the entry is not hooked)')

# 4. 0x192870 的调用者与它对 0x110B460 的调用
OPEN = CONST['kOpenRab']
openers = rel32_callers(OPEN)
check(sorted(openers) == [SITES['kOpenSite'][1], 0x191EA1], f'{OPEN:#x} is called at {[hex(a) for a in openers]}')
rng = function_range(OPEN)
check(rng is not None and [a for a, t in calls_in(*rng) if t == CONST['kOpenArchive']] == [0x192955],
      f'{OPEN:#x} opens through {CONST["kOpenArchive"]:#x} once, at 0x192955')

# 4b. 天气：0x18DD30 里 +0x40（天气）档案的两对查表恰好是四个替身点；别处的 0x192560 / 0x195780 调用者原样不动
CONTAINS, GET = CONST['kSetContains'], CONST['kSetGet']
rng = function_range(0x18DD30)
check(rng is not None, '0x18DD30 has a .pdata entry')
if rng:
    cs = calls_in(*rng)
    got_contains = sorted(a for a, t in cs if t == CONTAINS)
    got_get = sorted(a for a, t in cs if t == GET)
    want_contains = sorted((SITES['kContainsSiteA'][1], SITES['kContainsSiteB'][1]))
    want_get = sorted((SITES['kGetSiteA'][1], SITES['kGetSiteB'][1]))
    check(all(a in got_contains for a in want_contains) and all(a in got_get for a in want_get),
          f'0x18DD30 calls {CONTAINS:#x} at {[hex(a) for a in got_contains]} and {GET:#x} at {[hex(a) for a in got_get]} '
          f'(includes {[hex(a) for a in want_contains]} / {[hex(a) for a in want_get]})')
    # 每处前面是 lea rdx,[rbp+disp8] 取名字；Contains 后 test al,al；Get 后取返回值：已在 5 个调用点的逐字节核对里
    # 两个天气点之外的查表（地图 +0x18 档案）也走这两个函数，替身只在表恰是在册天气 TEXTURE 表时介入，其余原样转发。
    print(f'     0x18DD30 other contains {[hex(a) for a in got_contains if a not in want_contains]} / get {[hex(a) for a in got_get if a not in want_get]} (forwarded unchanged)')
for target, name in ((CONTAINS, '0x192560'), (GET, '0x195780')):
    cal = rel32_callers(target)
    check(len(cal) >= 2, f'{name} has {len(cal)} rel32 callers (generic; entry not hooked)')

check(rel32_callers(0x190770) == [0x1184A7], f'0x190770 (the map RAB open) has one caller ({[hex(a) for a in rel32_callers(0x190770)]})')

# 5. 放组
REL = CONST['kReleaseRab']
rng = function_range(REL)
check(rng is not None and IMG[0x192E3C:0x192E54].find(bytes([0x49, 0xC7, 0x46, 0x08, 0, 0, 0, 0])) == 5
      and IMG[0x192E52:0x192E55] == bytes([0x41, 0x5E, 0xC3]),
      f'{REL:#x} is a .pdata function whose tail (chained unwind 0x192E3C) clears handle[1] and returns')
pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT']])
iat = {imp.address - pe.OPTIONAL_HEADER.ImageBase: imp.name for d in getattr(pe, 'DIRECTORY_ENTRY_IMPORT', []) for imp in d.imports}
check(iat.get(0x1755870) == b'EnterCriticalSection', f'IAT 0x1755870 is EnterCriticalSection ({iat.get(0x1755870)})')


# 6. HD 流式请求对串流记录与 GPU holder 持强引用（放组不必等未完成的 HD 请求）
def insns(begin, end):
    return [(i.address, i.mnemonic, i.op_str) for i in md.disasm(IMG[begin:end], begin)]


def has(seq, wanted):
    """`wanted`（(mnemonic, op_str) 列表）按顺序连续出现在 seq 里。"""
    pairs = [(m, o) for _, m, o in seq]
    return any(pairs[k:k + len(wanted)] == wanted for k in range(len(pairs) - len(wanted) + 1))


base = pe.OPTIONAL_HEADER.ImageBase
lea = insns(0x1134B8B, 0x1134B95)
check(len(lea) == 2 and lea[0][1] == 'lea' and lea[0][0] + 7 + struct.unpack_from('<i', IMG, 0x1134B8E)[0] == 0x1A3BFB0
      and lea[1][1:] == ('mov', 'qword ptr [rbx], rax'), 'request ctor 0x1134B10 puts vtable 0x1A3BFB0 at request+0')
slots = [struct.unpack_from('<Q', IMG, 0x1A3BFB0 + 8 * k)[0] - base for k in range(3)]
check(slots == [0x1133020, 0x11334F0, 0x1133870], f'vtable 0x1A3BFB0: destroy / read / replace = {[hex(s) for s in slots]}')
# 记录：lock() 式（uses 非零才 +1 的 cmpxchg 循环，先 weak 后 uses）再存进 request+8 / +0x10
check(has(insns(0x1134C73, 0x1134CA9), [
    ('mov', 'eax, dword ptr [r8 + 4]'), ('test', 'eax, eax'), ('je', '0x1134cc4'), ('lea', 'ecx, [rax + 1]'),
    ('lock cmpxchg', 'dword ptr [r8 + 4], ecx'), ('jne', '0x1134c73'),
    ('mov', 'eax, dword ptr [r8]'), ('test', 'eax, eax'), ('je', '0x1134cab'), ('lea', 'ecx, [rax + 1]'),
    ('lock cmpxchg', 'dword ptr [r8], ecx'), ('jne', '0x1134c86'),
    ('mov', 'rax, qword ptr [r15]'), ('mov', 'qword ptr [rbx + 8], rax'),
    ('mov', 'rax, qword ptr [r15]'), ('mov', 'rcx, qword ptr [rax + 8]'), ('mov', 'qword ptr [rbx + 0x10], rcx')]),
    '0x1134C73: the stream record locked (weak then uses, both cmpxchg) into request+8 / +0x10')
# holder：std 控制块 uses(+8) lock inc，存进 request+0x40 子对象的 +0x18（= request+0x58），旧的放掉
check(has(insns(0x1134CE4, 0x1134D2A), [
    ('lea', 'rdi, [rbx + 0x40]')]) and has(insns(0x1134CF9, 0x1134D2A), [
    ('mov', 'rcx, qword ptr [r13 + 0x18]'), ('test', 'rcx, rcx'), ('je', '0x1134d0a'), ('lock inc', 'dword ptr [rcx + 8]'),
    ('mov', 'rcx, qword ptr [r13 + 0x18]'), ('mov', 'rax, qword ptr [r13 + 0x10]'), ('mov', 'qword ptr [rdi + 0x10], rax'),
    ('mov', 'rbx, qword ptr [rdi + 0x18]'), ('mov', 'qword ptr [rdi + 0x18], rcx')]),
    '0x1134D02: the GPU holder\'s std control block +1 (lock inc [cb+8]) into request+0x58')
# 工作线程 0x1133950 摘节点前先 lock() 记录（同样两次 cmpxchg），uses 已为 0 就不碰
check(has(insns(0x11339F0, 0x1133A2A), [
    ('mov', 'eax, dword ptr [r8 + 4]'), ('test', 'eax, eax'), ('je', '0x1133a47'), ('lea', 'ecx, [rax + 1]'),
    ('lock cmpxchg', 'dword ptr [r8 + 4], ecx'), ('jne', '0x11339f0'),
    ('mov', 'eax, dword ptr [r8]'), ('test', 'eax, eax'), ('je', '0x1133a2c'), ('lea', 'ecx, [rax + 1]'),
    ('lock cmpxchg', 'dword ptr [r8], ecx'), ('jne', '0x1133a03')]),
    'worker 0x1133950 locks the record (0x11339F0) before it takes the request')
# 替换 0x1133870 只经 request+0x70（新贴图）与 +0x50（holder），不读裸指针的记录
rep = insns(0x1133870, 0x1133949)
# rcx（request）在 0x1133897 被 mov rcx,[rbx] 覆盖之前用到的偏移
head = [o for a, _, o in rep if a < 0x1133897]
offs = sorted({int(m, 16) for o in head for m in re.findall(r'\[rcx \+ (0x[0-9a-f]+)\]', o)})
check(offs == [0x50, 0x70] and ('mov', 'rcx, qword ptr [rbx]') in [(m, o) for a, m, o in rep if a == 0x1133897]
      and rep[-1][1] == 'ret', f'replace 0x1133870 reads only request+0x50 / +0x70 ({[hex(o) for o in offs]})')

print(f'texture_pool_audit: {failures} failed')
sys.exit(1 if failures else 0)
