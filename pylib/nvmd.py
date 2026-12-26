"""EDF6 navigation metadata paired with NAVMESH.HKT (also its large-agent _H variant).

EDF.dll 0xEF180 requires DMVN/0x130 and initializes one enable flag per group. 0xEF060 reads
the face's first user-data word as an index into the six-byte state rows (0xEEF80). 0xF03A0
reads a u32 at section_ids[i] for each HKT NavMesh/Graph pair, assigning both the same ID.
On destruction 0xEC160 -> 0xEB8B0 -> 0xF39A0 clears the group linked to the MAPB
record. Ground under a building uses that group in the SECOND state slot: the face
remains supported when cleared, but its obstacle height goes away (0xF3EDC).
The THIRD state slot is what the ground is made of, the index of an agent's price a metre (0xF1440, agent+0xF8; 0xE4750
fills it with 4, 1, 2; a soldier's third is 1.1): 1 is a street, 0 rough ground beside it. The search's estimate of what is
left is plain metres, so on ground that is all 0 every route is four times dearer than the estimate and the search floods the map.
All offsets in the 44-byte header are absolute byte offsets and may be unaligned.
"""
from __future__ import annotations

from collections.abc import Mapping
from dataclasses import dataclass
import math
import operator
import struct

HEADER = struct.Struct('<4s10I')
GROUND = 1                     # third state slot, of everything made here: 1 a metre
# The runtime key holds a section in its high ten bits and an index in
# its remaining 22 bits. Leave the all-ones section for invalid keys.
# Metadata itself uses u32 IDs, so structural validation alone misses this.
MAX_SECTIONS = (1 << 10) - 1


def check_sections(count: int) -> int:
    count = operator.index(count)
    if not 1 <= count <= MAX_SECTIONS:
        raise ValueError(f'navigation requires 1..{MAX_SECTIONS} sections, got {count}')
    return count


@dataclass(frozen=True)
class Index:
    links: tuple[int, ...]
    last_link: int
    groups: tuple[tuple[int, int], ...]
    face_states: tuple[tuple[int, int, int], ...]
    section_ids: tuple[int, ...]


def read(data: bytes) -> Index:
    if len(data) < HEADER.size:
        raise ValueError('truncated NVMD header')
    magic, version, nlinks, last, links, ngroups, groups, nstates, states, ids, nids = HEADER.unpack_from(data)
    if magic != b'DMVN' or version != 0x130:
        raise ValueError('expected EDF6 DMVN version 0x130')
    sections = ((links, nlinks, '<H'), (groups, ngroups, '<2I'), (states, nstates, '<3H'), (ids, nids, '<I'))
    end = HEADER.size
    spans = []
    for start, count, fmt in sections:
        size = count * struct.calcsize(fmt)
        if start < end or start > 0x7fffffff or start + size > len(data):
            raise ValueError('overlapping or truncated NVMD tables')
        end = start + size
        spans.append(struct.iter_unpack(fmt, memoryview(data)[start:end]))
    # 0xF39B7 zero-extends the link and checks only 0xffff for "not linked".
    return Index(tuple(-1 if v == 0xffff else v for v, in spans[0]), last, tuple(spans[1]), tuple(spans[2]),
                 tuple(v for v, in spans[3]))


def sections(count: int) -> bytes:
    """`count` NavMesh/Graph sections (IDs 0..count-1) with ordinary static ground at face state 1."""
    count = check_sections(count)
    return (HEADER.pack(b'DMVN', 0x130, 1, 0, 44, 1, 46, 2, 54, 66, count) +
            struct.pack('<h2I6H', -1, 0, 0, 0xffff, 0xffff, 0xffff, 0, 0, GROUND) +
            struct.pack(f'<{count}I', *range(count)))


def one_section() -> bytes:
    """One NavMesh0/Graph0 and ordinary ground (faceData=1). Both IG_TEST_BLUEFLD variants use
    these tables but for what the ground is made of (0). They have four section IDs where our import has one."""
    return sections(1)


def obstacles(count: int, heights: Mapping[int, float]) -> tuple[bytes, dict[int, int]]:
    """Return NVMD and MAPB record -> HKT faceData for the ground under each obstacle.

    Record ordinals index the sparse links table. Group 0 and face state 1 are ordinary
    ground. A state index is a 32-bit word even though its two group IDs are 16-bit.
    """
    count = check_sections(count)
    if not heights:
        return sections(count), {}
    if len(heights) >= 0xffff:
        raise ValueError('invalid NVMD section or obstacle count')
    records = sorted(map(operator.index, heights))
    last = records[-1]
    links = HEADER.size
    groups = links + 2 * (last + 1)
    states = groups + 8 * (len(records) + 1)
    ids = states + 6 * (len(records) + 2)
    if records[0] < 0 or ids + 4 * count > 0x7fffffff:
        raise ValueError('NVMD record index or table offset out of range')
    out = bytearray(HEADER.pack(b'DMVN', 0x130, last + 1, last, links, len(records) + 1, groups,
                                len(records) + 2, states, ids, count))
    out.extend(b'\xff\xff' * (last + 1))
    out.extend(bytes(ids - groups))
    struct.pack_into('<6H', out, states, 0xffff, 0xffff, 0xffff, 0, 0, GROUND)
    face_data = {}
    for group, record in enumerate(records, 1):
        height = float(heights[record])
        if not 2.0**-149 <= height <= 3.4028234663852886e38:
            raise ValueError(f'invalid NVMD obstacle height for MAPB record {record}')
        struct.pack_into('<H', out, links + 2 * record, group)
        struct.pack_into('<If', out, groups + 8 * group, 1, height)
        struct.pack_into('<3H', out, states + 6 * (group + 1), 0, group, GROUND)
        face_data[record] = group + 1
    out.extend(struct.pack(f'<{count}I', *range(count)))
    return bytes(out), face_data


def _validate(index: Index, expected_sections: int | None) -> int:
    count = check_sections(len(index.section_ids))
    if expected_sections is not None and count != expected_sections:
        raise ValueError(f'unexpected NVMD section count: {count}')
    if index.section_ids != tuple(range(count)):
        raise ValueError('expected NVMD section IDs 0..N-1')
    n = len(index.groups)
    if not 1 <= n <= 0xffff or index.groups[0] != (0, 0):
        raise ValueError('invalid NVMD ground group')
    if (not index.links or index.last_link != len(index.links) - 1
            or tuple(g for g in index.links if g != -1) != tuple(range(1, n))
            or (n == 1 and index.links != (-1,))):
        raise ValueError('invalid NVMD record-to-group links')
    if (len(index.face_states) != n + 1
            or index.face_states[0] != (0xffff, 0xffff, 0xffff)
            or index.face_states[1] != (0, 0, GROUND)):
        raise ValueError('invalid NVMD ground face states')
    for group in range(1, n):
        kind, bits = index.groups[group]
        height, = struct.unpack('<f', struct.pack('<I', bits))
        if kind != 1 or not math.isfinite(height) or height <= 0:
            raise ValueError(f'invalid NVMD obstacle group {group}')
        if index.face_states[group + 1] != (0, group, GROUND):
            raise ValueError(f'invalid NVMD obstacle state for group {group}')
    return count


def validate(data: bytes, expected_sections: int | None = None) -> int:
    """Validate the static or dynamically blocked ground generated here. Return its section count."""
    return _validate(read(data), expected_sections)


def verify_pair(hkt: bytes, metadata: bytes) -> int:
    """Check the serialized face-state assignments against their NVMD. Return the face count.

    Geometry and streaming links are checked independently by import_navmesh.verify.
    """
    import hkfile
    import numpy as np
    index = read(metadata)
    count = _validate(index, None)
    variants = hkfile.read(hkt).root.value['namedVariants'].target
    if variants is None or variants.count != count * 3:
        raise ValueError('HKT and NVMD section counts disagree')
    seen = np.zeros(len(index.face_states), dtype=bool)
    total = 0
    for k in range(count):
        names = [variants[3 * k + j]['name'].target.text() for j in range(3)]
        if names != [f'NavMesh{k}', f'Graph{k}', f'Mediator{k}']:
            raise ValueError(f'unexpected HKT section names at {k}')
        nav = variants[3 * k]['variant'].target.value
        faces = nav['faces'].target
        data = nav['faceData'].target
        if (faces is None or not faces.count or nav['faceDataStriding'].int() != 1 or data is None
                or data.count != faces.count or len(data.data) != faces.count * 4):
            raise ValueError(f'section {k}: expected one HKT faceData word per face')
        ids = np.frombuffer(data.data, '<u4')
        if np.any(ids == 0) or np.any(ids >= len(seen)):
            raise ValueError(f'section {k}: HKT faceData outside NVMD state table')
        seen[ids] = True
        total += faces.count
    if not seen[2:].all():
        raise ValueError('NVMD obstacle has no associated HKT face')
    return total
