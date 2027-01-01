"""Check the installed render ABI as data, without loading the image or registering hooks.

The rings and import ownership are described in docs/re/render-ring-writers-re.md.
This test verifies the static input to the offline queue model, not a live thread handoff.
"""
from __future__ import annotations

import hashlib
from pathlib import Path
import sys

# Complete instruction lengths through the first boundary at or beyond
# 14 bytes. Match the bytes as well as the boundary, without vendoring code.
ENTRIES = {
    0x51D00: ((5, 1, 4, 3, 2), 'bc87edcf124afb502a9a17cc7ff0ab5f7109d687fd0c23698d60fbf965b379e2'),
    0x51D60: ((5, 1, 4, 3, 2), '38eeeb992dabecd2a71e0378749aa7b55064f30f6e943321d36a86ac27a571d4'),
    0x51DB0: ((2, 4, 3, 3, 5), '51ae5fd6ebbfc7ac1bdacbf403c964b63c47c6b26a7f5462fb9ca5de6010557f'),
    0x111CC20: ((5, 1, 4, 5), '314fac32a34e1cef4f561d704b1543d44a969413e01a83e14570cc0ff81a7707'),
}
IMPORTS = 'baa4750b2a4ddb3d8e8f284911790136515fe67cd34567261c7b32004bd45650'
# The placement callback and release pair need their complete semantics,
# not just an intact first branch. Both inline-storage paths are excluded
# from staging. The consumer compares addresses inside its final slot.
LIFETIME = {
    # Start: exclusive end, decoded instruction count, digest.
    0x11207A0: (0x11207D1, 12, 'a5f5652a763188119fcb246628d26dc5afe3bb231f6330daf307c59bfc71e5f9'),
    0x111F910: (0x111F99B, 37, '89f98b8cadc89e392d77a9bc3b35168754bb7a23f80df27c2b24d664c1583f8a'),
    0x1120B90: (0x1120C0F, 36, 'a48399c196b0de18cd4a9ffac6fd67175251e8115b4ff2e68ee074177e4b8c9c'),
    0x7D8120: (0x7D8153, 14, '3855345f5e8ba6c22a8b5e3ba0ab19b5a4dcf63d6e350e2e8bacab1753cfd05f'),
    0x11B65F0: (0x11B664F, 28, '56c231bce286965a000401f8f141f05ff138dfa06b8c5b8eb954d33591e3d57a'),
}
PRODUCERS = {
    0x11207C4: 0x111F910, 0x111F949: 0x51D00, 0x111F960: 0x51D60,
    0x111F96D: 0x51D00, 0x111F996: 0x51D60, 0x1120BA5: 0x51E90,
    # Compound callbacks and stack addresses must retain their original
    # construction and consumption boundaries.
    0x7D8510: 0x51D00, 0x7D853C: 0x51D00, 0x7D856B: 0x7D7BA0, 0x7D8751: 0x7D8120,
    0x11B6A50: 0x11B41F0, 0x11B6DDA: 0x11B41F0, 0x11B712F: 0x11B41F0,
    0x111CC5E: 0x51D00, 0x111CC8A: 0x51D00, 0x111CCB2: 0x51DB0, 0x1631764: 0x111CC20,
    0x11A305A: 0x111CC20,
}


def check(good, what):
    if not good:
        raise ValueError(what)


def audit(file: Path):
    import pefile
    from capstone import Cs, CS_ARCH_X86, CS_MODE_64, x86
    with pefile.PE(str(file), fast_load=True) as pe:
        check(pe.FILE_HEADER.TimeDateStamp == 0x678CCB46, 'unsupported EDF.dll build')
        check(pe.FILE_HEADER.Machine == 0x8664, 'unexpected architecture')
        pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT']])
        base = pe.OPTIONAL_HEADER.ImageBase
        slots = sorted((item.address - base, item.name) for lib in pe.DIRECTORY_ENTRY_IMPORT
                       if lib.dll.lower() == b'umbra_sandlot.dll' for item in lib.imports)
        check(len(slots) == 56 and all(name for _, name in slots), 'visibility import set')
        manifest = b'\n'.join(b'%08X %s' % entry for entry in slots)
        check(hashlib.sha256(manifest).hexdigest() == IMPORTS, 'visibility import slot or decorated name changed')
        decoder = Cs(CS_ARCH_X86, CS_MODE_64)
        decoder.detail = True
        for start, (lengths, expected) in ENTRIES.items():
            size = sum(lengths)
            code = pe.get_data(start, size)
            check(hashlib.sha256(code).hexdigest() == expected, f'entry at {start:X} changed')
            observed = tuple(op.size for op in decoder.disasm(code, start))
            check(observed == lengths and size-lengths[-1] < 14 <= size, f'pointer boundary at {start:X}')
        for start, (end, count, digest) in LIFETIME.items():
            code = pe.get_data(start, end-start)
            check(hashlib.sha256(code).hexdigest() == digest, f'lifetime semantics at {start:X} changed')
            sizes = [op.size for op in decoder.disasm(code, start)]
            check(len(sizes) == count and sum(sizes) == end-start, f'lifetime range at {start:X}')
        for site, target in PRODUCERS.items():
            op = next(decoder.disasm(pe.get_data(site, 5), site, count=1), None)
            check(op and op.id == x86.X86_INS_CALL and op.size == 5 and op.operands[0].type == x86.X86_OP_IMM
                  and op.operands[0].imm == target, f'producer contract at {site:X}')
        print(f'picture ring: {len(ENTRIES)} whole entries, {len(slots)} visibility slots, '
              f'{len(LIFETIME)} lifetime ranges, {len(PRODUCERS)} recording and lifetime edges')


def main():
    if len(sys.argv) == 2 and sys.argv[1]:
        file = Path(sys.argv[1])
    else:
        import gamedir
        root = gamedir.find()
        file = Path(root, 'EDF.dll') if root else None
    if not file or not file.is_file():
        print('SKIP: no local EDF.dll')
        return 77
    try:
        audit(file)
    except ImportError as exc:
        print(f'SKIP: missing decoder: {exc}')
        return 77
    except (ValueError, OSError) as exc:
        print(f'FAIL: {exc}')
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
