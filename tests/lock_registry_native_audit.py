"""Optional check of the lock registry's node count, which bounds the plugins' registry walks (src/heli.cpp ForEachEnemyOf /
VisitLockPoints, autoturret/src/plugin.cpp RefreshWorld: common/edf/world_tables.h kRegSize) instead of a fixed node cap a battle passes.

    python tests/lock_registry_native_audit.py <EDF.dll>

Pass an installed EDF.dll (TimeDateStamp 0x678CCB46); without one it exits 77 (skipped). Static only: reads the DLL's
bytes (pefile), never loads or runs it. What it holds: the registry's add (0x22E210, called from AddLockTarget 0x547A50
with *(img+0x20B2AB0)) takes the list at registry+8 (lea rbx,[r13+8]; mov r13,[rbx]: the head), checks [rbx+8] against
the MSVC list's max_size (0x0666666666666666 for a 0x28-byte node), bumps it (inc qword [rbx+8]) and links the new node
before the head: registry+8 is the head, registry+0x10 the node count -- an MSVC std::list, no fixed capacity.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

if sys.platform != 'win32' or len(sys.argv) != 2 or not Path(sys.argv[1]).is_file():
    print('SKIP: pass a supported EDF.dll path')
    raise SystemExit(77)
import pefile  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
pe = pefile.PE(sys.argv[1], fast_load=True)
if pe.FILE_HEADER.TimeDateStamp != 0x678CCB46:
    print(f'SKIP: EDF.dll TimeDateStamp {pe.FILE_HEADER.TimeDateStamp:#x}')
    raise SystemExit(77)
img = pe.get_memory_mapped_image()
checks = 0


def check(ok: bool, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


def at(rva: int, hexbytes: str, why: str) -> None:
    want = bytes.fromhex(hexbytes)
    check(img[rva:rva + len(want)] == want, f'{rva:#x}: {why}')


at(0x22E2DA, '498d5d08', 'lea rbx,[r13+8]: the list at registry+8')
at(0x22E2DE, '4c8b2b', 'mov r13,[rbx]: its head')
at(0x22E2E1, '48b86666666666666606', 'mov rax,0x0666666666666666: max_size of a list of 0x28-byte nodes')
at(0x22E2EB, '48394308', 'cmp [rbx+8],rax: the count at registry+0x10 against it')
at(0x22E330, '48ff4308', 'inc qword [rbx+8]: one node more')
at(0x22E338, '4c8929', 'mov [rcx],r13: the new node\'s next is the head')
at(0x22E33F, '49894d08', 'mov [r13+8],rcx: linked before the head (push_back)')

# Both plugins read the same fields through one header (common/edf/world_tables.h LockList): the head at +8 and the count
# at +0x10, no fixed node cap.
tables = (ROOT / 'common/edf/world_tables.h').read_text(encoding='utf-8')
check('kLockRegistry=0x20B2AB0,kRegList=0x8,kRegSize=0x10;' in tables, 'world_tables.h: the head at registry+8, the count at +0x10')
check(len(re.findall(r'nodes=At<std::uint64_t>\(registry,kRegSize\);', tables)) == 1, 'world_tables.h: LockList reads the count')
check('kMaxNodes' not in tables, 'world_tables.h: no fixed node cap')
for path in ('src/heli.cpp', 'autoturret/src/turret.h', 'autoturret/src/plugin.cpp'):
    text = (ROOT / path).read_text(encoding='utf-8')
    check('kMaxNodes' not in text and '0x20B2AB0' not in text, f'{path}: no registry address or node cap of its own')
# Every walk is bounded by that count: heli.cpp's enemy walk and AutoTurret's snapshot are enemy_points.h's (heli's
# ForEachEnemyOf hands LockList's count to Walk, RefreshWorld to Collect); heli's VisitLockPoints walks in place.
for path, lists, walks in (('src/heli.cpp', 2, 1), ('autoturret/src/plugin.cpp', 1, 0), ('common/edf/enemy_points.h', 0, 1)):
    text = (ROOT / path).read_text(encoding='utf-8')
    check(text.count('edf::LockList(image,head,nodes)') == lists and
          len(re.findall(r'node!=head && n<nodes;', text)) == walks, f'{path}: every registry walk bounded by the count')
# The shared walks take the bound as an argument that defaults to none, so every call in the plugins must hand over the
# count LockList filled in. The other arguments (which list the points land in) are the caller's business: matching them
# word for word failed on a rename (2026-12-22).
BOUND = {'Collect': 3, 'Walk': 4, 'WalkTeams': 4}   # the position of `nodes`


def arguments(text: str, start: int) -> list[str]:
    """The top-level arguments of the call whose opening bracket is just before `start`."""
    out, depth, last = [], 0, start
    for i in range(start, len(text)):
        c = text[i]
        if c in '([{':
            depth += 1
        elif c in ')]}' and depth:
            depth -= 1
        elif c == ')':
            return [*out, text[last:i].strip()]
        elif c == ',' and not depth:
            out.append(text[last:i].strip())
            last = i + 1
    return out


calls = {}
sources = {f.relative_to(ROOT).as_posix(): f.read_text(encoding='utf-8') for folder in ('src', 'autoturret/src')
           for f in sorted((ROOT / folder).rglob('*')) if f.suffix in ('.cpp', '.h')}
for folder in ('src', 'autoturret/src'):
    for file in sorted((ROOT / folder).rglob('*')):
        if file.suffix not in ('.cpp', '.h'):
            continue
        text = file.read_text(encoding='utf-8')
        path = file.relative_to(ROOT).as_posix()
        for call in re.finditer(r'enemypoints::(Collect|Walk|WalkTeams)\(', text):
            args = arguments(text, call.end())
            check(args[BOUND[call[1]]:][:1] == ['nodes'], f'{path}: enemypoints::{call[1]} given the registry count')
            # A helper given the count (unit_stats_logic.h ListedEnemy) leaves reading it to whoever calls it.
            helper = re.findall(r'(\w+)\([^()]*\bstd::uint64_t nodes\) noexcept \{', text[:call.start()])
            if helper and 'std::uint64_t nodes=0' not in text:
                users = [t for f, t in sources.items() if f != path and re.search(rf'\b{helper[-1]}\(', t)]
                check(bool(users) and all('edf::LockList(image,head,nodes)' in t for t in users),
                      f'{path}: {helper[-1]} given the count its callers read by LockList')
            else:
                check('edf::LockList(image,head,nodes)' in text, f'{path}: the count read by LockList')
            calls.setdefault(path, []).append(call[1])
check(sorted(calls.get('src/heli.cpp', [])) == ['Collect', 'Walk'], 'src/heli.cpp: one shared walk and one snapshot')
check(calls.get('autoturret/src/plugin.cpp') == ['Collect'], 'autoturret/src/plugin.cpp: one snapshot')
heli = (ROOT / 'src/heli.cpp').read_text(encoding='utf-8')
check('static_cast<F&&>(f),nodes,stop);' in heli, 'src/heli.cpp: the shared walk given the stop flag')

print(f'lock_registry_native_audit: {checks} checks passed')
