"""Source guard: plugin entry checks must not read into ObjectUpdateMT's gates (2026-11-30 「载具手入场应该开载具入场」).
Run: python tests/delete_entry_guard.py [--root DIR]. Exits 1 on a failure.

ObjectUpdateMT (object_update_mt_logic.h kGateSites) patches a jump into some functions at load. One of them is
Delete 0x118A1B0, at +0xF. Every plugin check of Delete's entry used to copy the same 16 bytes, and those reach
0x118A1BF. So once OBJMT was on, all of these checks failed:
  - support_spawn.cpp: support ground vehicles were disabled, nothing was preloaded, and the Vehicler walked in
    without its vehicle;
  - debug_spawn.cpp: the debug spawn;
  - the lazily-installed net controls.
What this guard holds in place:
  - scene_object.h kDeleteObjectEntry is the one copy of Delete's entry bytes, and it ends before Delete's gate site;
  - nothing in src defines another kDeleteSig or writes the old 16-byte literal;
  - no `{<gated function>,{bytes}}` signature row, whether written as a hex RVA or as kDelete / kDeleteObject, is long
    enough to reach its function's gate site;
  - Matches(kDelete...) is only ever given kDeleteObjectEntry;
  - no Matches(<address>, <bytes>, ...) reads over any gate's bytes, wherever it starts (run 24 of 2026-12-24: the vehicle shift was
    checked at 0x6ED6C5, the very bytes its gate replaces, and never ran);
  - no byte list anywhere in src, autoturret or common holds a gate's own bytes, whatever address it is compared at and by whatever name
    (the address rules above see only what one file spells out), nor begins or ends with PART of them or more.
"""
from __future__ import annotations

import argparse
import os
import re
import sys
import srcscan  # noqa: E402

failures: list[str] = []


def fail(message: str) -> None:
    failures.append(message)


def read(path: str) -> str:
    with open(path, encoding='utf-8') as f:
        return srcscan.code(f.read())


def byte_count(text: str) -> int:
    return len(re.findall(r'0x[0-9A-Fa-f]{1,2}\b', text))


def signatures(text: str) -> list[tuple[int, int, str]]:
    """(from, to, the call) of every Matches(<address>, <bytes>, ...) whose two names the same file defines."""
    at = {n: int(v, 16) for n, v in re.findall(r'\b(k\w+)\s*=\s*0x([0-9A-Fa-f]+)\b', text)}
    size = {n: byte_count(b) for n, b in re.findall(r'\b(k\w+)\s*\[\]\s*=?\s*\{([^{}]*)\}', text)}
    out = []
    for call, where, offset, name in re.findall(r'(\bMatches\s*\(\s*(?:image\s*,\s*)?(\w+)\s*(?:\+\s*(\w+)\s*)?,\s*(\w+)\s*,)', text):
        first = int(where, 16) if where.startswith('0x') else at.get(where)
        if first is not None and name in size:
            first += int(offset, 0) if offset[:1].isdigit() else at.get(offset, 0)
            out.append((first, first + size[name], call))
    return out


TREES = ('src', 'autoturret', 'common')     # everything that is built into the two plugins
PART = 5        # bytes of a gate a list may end or begin with and still be another function's: fewer are any prologue's


def lists(text: str) -> list[bytes]:
    """Every list of bytes in the code, {0x48,0x8B,...}, with a name or in a table's row."""
    return [bytes(int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]{1,2})\b', b)) for b in re.findall(r'\{((?:\s*0x[0-9A-Fa-f]{1,2}\s*,?){%d,})\}' % PART, text)]


def over_gate(have: bytes, gate: bytes) -> bool:
    return gate in have or any(have.endswith(gate[:n]) or have.startswith(gate[-n:]) for n in range(PART, len(gate)))


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--root', default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    root = parser.parse_args().root
    src = os.path.join(root, 'src')

    gates = read(os.path.join(src, 'object_update_mt_logic.h'))
    table = re.search(r'kGateSites\[\]\s*\{(.*?)\n\};', gates, re.S)
    if not table:
        fail('object_update_mt_logic.h: kGateSites not found')
        return report()
    sites = {int(f, 16): int(s, 16) for f, s in re.findall(r'\{\s*0x([0-9A-Fa-f]+)\s*,\s*0x([0-9A-Fa-f]+)\s*,', table.group(1))}
    cut = [(int(s, 16), int(s, 16) + int(n)) for s, n in re.findall(r'\{\s*0x[0-9A-Fa-f]+\s*,\s*0x([0-9A-Fa-f]+)\s*,\s*(\d+)\s*,', table.group(1))]
    bodies = [(int(s, 16), int(n), bytes(int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]{1,2})\b', b)))
              for s, n, b in re.findall(r'\{\s*0x[0-9A-Fa-f]+\s*,\s*0x([0-9A-Fa-f]+)\s*,\s*(\d+)\s*,[^{}]*\{([^{}]*)\}', table.group(1))]
    if not cut or len(cut) != table.group(1).count('Gate::') or len(bodies) != len(cut) or any(len(b) != n or n < PART for _, n, b in bodies):
        fail('object_update_mt_logic.h: a kGateSites row this guard cannot read')
    delete = 0x118A1B0
    if delete not in sites:
        fail('kGateSites has no Delete 0x118A1B0 row (update this guard together with the gate table)')
        return report()

    scene = read(os.path.join(src, 'scene_object.h'))
    m = re.search(r'kDeleteObjectEntry\[\]\s*=\s*\{([^}]*)\}', scene)
    if not m:
        fail('scene_object.h: kDeleteObjectEntry missing')
    elif delete + byte_count(m.group(1)) > sites[delete]:
        fail(f'scene_object.h kDeleteObjectEntry has {byte_count(m.group(1))} bytes; it reaches the OBJMT gate at {sites[delete]:#x}')

    old = re.compile(r'0x48\s*,\s*0x89\s*,\s*0x5C\s*,\s*0x24\s*,\s*0x08\s*,\s*0x48\s*,\s*0x89\s*,\s*0x74\s*,\s*0x24\s*,\s*0x10\s*,'
                     r'\s*0x57\s*,\s*0x48\s*,\s*0x83\s*,\s*0xEC\s*,\s*0x60\s*,\s*0x48\b', re.I)
    names = {'kDelete': delete, 'kDeleteObject': delete, 'scene::kDeleteObject': delete}
    row = re.compile(r'\{\s*(0x[0-9A-Fa-f]+|[A-Za-z_][\w:]*)\s*,\s*\{([^{}]*)\}')
    matches = re.compile(r'Matches\s*\(\s*(?:scene::)?(?:kDelete|kDeleteObject)\s*,\s*([\w:]+)')
    for dirpath, _, files in (x for tree in TREES for x in os.walk(os.path.join(root, tree))):
        for name in files:
            if not name.endswith(('.cpp', '.h', '.inc')):
                continue
            path = os.path.join(dirpath, name)
            rel = os.path.relpath(path, root).replace(os.sep, '/')
            text = read(path)
            if re.search(r'\bkDeleteSig\b', text):
                fail(f'{rel}: kDeleteSig is back; use scene::kDeleteObjectEntry')
            if old.search(text):
                fail(f"{rel}: the old 16-byte Delete entry literal reaches OBJMT's gate at 0x118A1BF")
            for key, body in row.findall(text):
                rva = int(key, 16) if key.startswith('0x') else names.get(key)
                if rva in sites and rva + byte_count(body) > sites[rva]:
                    fail(f'{rel}: signature row at {rva:#x} has {byte_count(body)} bytes; it reaches the OBJMT gate at {sites[rva]:#x}')
            for first, last, where in signatures(text):
                if any(first < b and a < last for a, b in cut):
                    fail(f"{rel}: {where} reads {first:#x}..{last:#x}, over an OBJMT gate")
            if name != 'object_update_mt_logic.h':       # the table itself
                for have in lists(text):
                    for site, _, body in bodies:
                        if over_gate(have, body):
                            fail(f'{rel}: the bytes {have.hex(" ")} are those of the OBJMT gate at {site:#x}: they are not there once it is cut')
            for arg in matches.findall(text):
                if arg not in ('kDeleteObjectEntry', 'scene::kDeleteObjectEntry'):
                    fail(f'{rel}: Matches(kDelete,{arg},...) checks Delete with something other than scene::kDeleteObjectEntry')
    return report()


def report() -> int:
    for f in failures:
        print('FAIL', f)
    print(f'delete_entry_guard: {len(failures)} failure(s)')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
