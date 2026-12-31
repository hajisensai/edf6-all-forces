"""Verify particle recording, weather draw inputs and camera feedback against an on-disk EDF.dll.

Reads the PE as data. A match proves the layout and call sites for this build,
not ownership of the objects during an overlapping simulation.
"""
from __future__ import annotations

import hashlib
from pathlib import Path
import re
import struct
import subprocess
import sys


# Primary table, recording and update, render subobject table, virtual draw,
# embedded-manager forwarding call and its target. Leaves have no such call.
WEATHER = (
    ('fog',    0x17A7B10, 0x2D7180, 0x2D7200, 0x17A7B80, 0x2D7150, 0x2D7171, 0x2D7390),
    ('dust',   0x17A7C10, 0x2D8AB0, 0x2D8B70, 0x17A7C80, 0x2D8A80, 0x2D8AA1, 0x2D8D00),
    ('rain',   0x17A7D78, 0x2DB1A0, 0x2DB270, 0x17A7DE8, 0x2DB170, 0x2DB191, 0x2DB490),
    ('snow',   0x17A8048, 0x2DE200, 0x2DE280, 0x17A80B8, 0x2DE1C0, 0x2DE1E9, 0x2DE340),
    ('leaves', 0x17A8788, 0x2F1030, 0x2F1430, 0x17A87F0, 0x2F0EF0, 0, 0),
)

# Fingerprint contiguous reads and writes, including the instructions that
# calculate each address. All addresses are RVAs. Stops are exclusive.
RANGES = (
    (0x302960, 0x302970, '890c55d5bb434dd057ee156675c07ad4e4f2b08ae0f1cbe88295fd995d4c4b14',
     'ordinary entry through the first instruction boundary after 14 bytes'),
    (0x302970, 0x302BA8, 'b59e550d02d6be5400c21e03171d72ec908b5edc9f31e9df96dbffdf1c15cac2',
     'ordinary ring traversal, growth and visible fields'),
    (0x302FF4, 0x3030EE, '41099c5a94339651c17433ea6ca0c0254d3d6a1ac661e1c803f919e0d89450e9',
     'ordinary position, drag, acceleration'),
    (0x302420, 0x30247F, 'fc3c1405626b1171500b49f9744c2be53c56132d702e70ffaaac8035d0b7a0a9',
     'ordinary draw also checks the live count'),
    (0x2F31C0, 0x2F320F, '861905d5405db4c5608a86c975dfe89baa86c36bf496d5faf4467260236d4b8c',
     'line draw also checks the live count'),
    (0x2F36D9, 0x2F385E, 'a4008236247e6cda54163c7872046478db919ecc813503a6a162667f24af725f',
     'line traversal and paired endpoints'),
    (0x2F3C42, 0x2F3D38, '94f5f9e6b2bdcad8c0da33c1b6fdc71b1f0a0b15dd1597dfc471d5a7d2e6b7fd',
     'line motion and optional history write'),
    (0x2D7150, 0x2D7176, 'e84259cc5c52fa627d874432786c5a3b21c1884f155b8708cbe9e0f0a4d33626',
     'fog manager'),
    (0x2D745F, 0x2D7750, '75a9bcfde21fed0b361401d1472e071431d2c264a0586edddb6988aa5ba93f66',
     'fog particles and output'),
    (0x2D8A80, 0x2D8AA6, '962e370dfd74c7c75362e834ba3d71278626b0d38ed9ec2064e1751a3dde917a',
     'dust manager'),
    (0x2D8DCD, 0x2D9179, 'c61e860db506ebd39e51d4f8a3719f7685baa7e914c6613ba8872440e5f24ea7',
     'dust particles and output'),
    (0x2DB170, 0x2DB196, '9fec8c401061a3fd29864de6ef9d103a02d8ac96cf7bfa51590a5a2fc09c4161',
     'rain manager'),
    (0x2DA5B2, 0x2DA5F9, 'd78b37b2e1c71e9c7b301d69e5c8d3c55a4576cb244047b41545604f1addb331',
     'rain batch capacity'),
    (0x2DA859, 0x2DA877, '930196088154f4d0df34b8b2c58df964c8baff23528e2d9b8a66d9db48d4e1ba',
     'rain height map size'),
    (0x2DAE40, 0x2DAE73, 'd20ab6ae39cfa59f85297f87653a0796fea93b018e44bc02d2c7b34d1bf2e7e8',
     'rain splash capacity'),
    (0x2DB767, 0x2DB9CD, '2758948bbb12f283d113222f4c60ccc3bd1f0b1b9aef20e84acde494fc3c11c1',
     'rain particle offsets, height lookup and output'),
    (0x2DBFCC, 0x2DC2DB, '395ec35989e7cbfd0c5b517ad09788a5f8f11315a815983f28c2c76c13408261',
     'splash slots, height lookup and output'),
    (0x2DC2F9, 0x2DC44B, 'd82da7829abc4b67bc277b2928fab49eb6b8e28a9e46048fff4f69c08e463792',
     'rain camera append'),
    (0x2DC687, 0x2DC720, 'b6ecba6b4ee816a1c556d7c8a121e15369f954e9043755de22a43030a38c173e',
     'rain camera consumption'),
    (0x2DE1C0, 0x2DE1EE, '330ec92b971e4b34ecdbe1427a6ec03478a2357e51507c966c21f0066ab4fcfe',
     'snow manager'),
    (0x2DDF88, 0x2DDFB7, 'cf45f1d5f37b3ae7c4043e67f934ded02b5fc359862f9e264de10665487c2890',
     'snow height map size'),
    (0x2DE510, 0x2DE6D8, '46b5e58943488054e758fc5c9a9095569a446a5135f0fa0ab93c144abac46655',
     'snow particles, height lookup and output'),
    (0x2DE6F3, 0x2DE848, '5434cdf547162d4223ab53f45f1161402d5a471fd33fb09471ab89e0f6985481',
     'snow camera append'),
    (0x2DE8C7, 0x2DE961, '18b67109408389aebdbcbd63a1788fb39c6fa290a3b98e78d93a87b1cc83cf91',
     'snow camera consumption'),
    (0x2D6080, 0x2D60E0, '6aa7d8f9fd5d2d372f8e81725bd43c8d01d4f624ee4b68bb425acbce1b19e6b0',
     'shared height sampler'),
    (0x2F0318, 0x2F032B, 'c850023363ba8de3bfd41b599af3f945778693ea15cf42b7830cdf54259a427d',
     'leaf strip capacity'),
    (0x2F0EF0, 0x2F100E, 'c1fe5ded0c60df883260eec0d7fdb7d6b5fce93c6418356b19d6aeb42a392d8a',
     'leaf recorded vertices'),
)


def production(image: bytes) -> bytes:
    """Use the very same layout spans as the observer, only as data."""
    code = (Path(__file__).resolve().parents[1] / 'src/picture_effects.cpp').read_text(encoding='utf8')
    group = re.search(r'\bsignatures\[\]\s*=\s*\{([^;]+)\};', code)
    ranges = re.findall(r'\{(0x[0-9A-F]+),(0x[0-9A-F]+),(0x[0-9A-F]+)u\}', group[1]) if group else []
    if len(ranges) != 6:
        raise ValueError('missing or extra production signatures')
    block = bytearray()
    for rva, length, expected in ranges:
        start, size = int(rva, 16), int(length, 16)
        span = image[start:start+size]
        value = 2166136261
        for octet in span:
            value = (value ^ octet) * 16777619 & 0xffffffff
        if len(span) != size or value != int(expected, 16):
            raise ValueError('particle receiver or recording code changed at ' + rva)
        block += span
    return bytes(block)


def audit(image: bytes, base: int) -> int:
    checks = 0

    def check(ok: bool, what: str) -> None:
        nonlocal checks
        if not ok:
            raise ValueError(what)
        checks += 1

    def pointer(rva: int) -> int:
        return struct.unpack_from('<Q', image, rva)[0] - base

    def call(site: int, target: int) -> None:
        check(image[site] == 0xe8 and site + 5 + struct.unpack_from('<i', image, site + 1)[0] == target,
              f'call {site:X} to {target:X}')

    check(pointer(0x17A8F88 + 3*8) == 0x3025F0, 'standalone recording')
    check(pointer(0x17A8F88 + 5*8) == 0x302660, 'standalone update')
    check(pointer(0x17A8F70 + 8) == 0x302420, 'GPUFX draw slot')
    check(bool(production(image)), 'production observer')
    for start, stop, signature, name in RANGES:
        check(hashlib.sha256(image[start:stop]).hexdigest() == signature, f'{name} at {start:X}')
    ring = (Path(__file__).resolve().parents[1] / 'src/particle_throttle.cpp').read_text(encoding='utf8')
    match = re.search(r'\bcopyCalls\[\]\s*\{([^}]+)\}', ring)
    sites = [int(n, 16) for n in re.findall(r'0x[0-9A-Fa-f]+', match[1])] if match else []
    check(len(set(sites)) == len(sites) == 24, 'ordinary preparation paths')
    for site in sites:
        call(site, 0x302960)
    for site in (0x24E495, 0x251673, 0x2BD57A, 0x2F39CC, 0x2F420B, 0x308705):
        call(site, 0x2F3680)
    for name, primary, record, step, table, entry, site, manager in WEATHER:
        loc, render = pointer(primary - 8), pointer(table - 8)
        check(0 < loc < len(image)-24 and 0 < render < len(image)-24, name + ' type information')
        check(struct.unpack_from('<I', image, loc+4)[0] == 0 and
              struct.unpack_from('<I', image, render+4)[0] == 0x120 and
              image[loc+12:loc+16] == image[render+12:render+16], name + ' render subobject')
        check(pointer(primary + 3*8) == record and pointer(primary + 5*8) == step, name + ' record/step slots')
        check(pointer(table + 8) == entry, name + ' draw slot')
        if site:
            call(site, manager)
    for site, target in (
            (0x2D77E8, 0x1154F70), (0x2D919F, 0x1154F70), (0x2DBA5F, 0x2D94B0),
            (0x2DE6D3, 0x1154F70), (0x2F1009, 0x258B80), (0x2DB2A3, 0x2DC650), (0x2DE2B3, 0x2DE890),
            (0x2DA872, 0x2D5DE0), (0x2DDFB2, 0x2D5DE0),
            (0x2DB863, 0x2D6080), (0x2DC09F, 0x2D6080), (0x2DE61D, 0x2D6080)):
        call(site, target)
    return checks


def main() -> int:
    if len(sys.argv) > 1 and sys.argv[1]:
        path = Path(sys.argv[1])
    else:
        import gamedir
        root = gamedir.find()
        path = Path(root) / 'EDF.dll' if root else None
    if not path or not path.is_file():
        print('SKIP: EDF.dll unavailable')
        return 77
    import pefile
    with pefile.PE(str(path), fast_load=True) as pe:
        if pe.FILE_HEADER.TimeDateStamp != 0x678CCB46:
            print('SKIP: unsupported EDF.dll build')
            return 77
        try:
            image = pe.get_memory_mapped_image()
            checks = audit(image, pe.OPTIONAL_HEADER.ImageBase)
        except (ValueError, IndexError, struct.error) as error:
            print('FAIL', error)
            return 1
    print(f'picture effects signatures: {checks} checks, 24 ordinary and 6 line calls, {len(WEATHER)} weather types')
    if len(sys.argv) > 2:
        return subprocess.run([sys.argv[2]], input=production(image), timeout=30).returncode
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
