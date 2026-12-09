"""EDF6 navigation metadata paired with NAVMESH.HKT (also its large-agent _H variant).

EDF.dll 0xEF180 requires DMVN/0x130 and initializes one enable flag per group. 0xEF060 reads
the face's first user-data word as an index into the six-byte state rows (0xEEF80). 0xF03A0
reads a u32 at section_ids[i] for each HKT NavMesh/Graph pair, assigning both the same ID.
All offsets in the 44-byte header are absolute byte offsets and may be unaligned.
"""
from __future__ import annotations

from dataclasses import dataclass
import struct

HEADER = struct.Struct('<4s10I')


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
    sections = ((links, nlinks, '<h'), (groups, ngroups, '<2I'), (states, nstates, '<3H'), (ids, nids, '<I'))
    end = HEADER.size
    spans = []
    for start, count, fmt in sections:
        size = count * struct.calcsize(fmt)
        if start < end or start + size > len(data):
            raise ValueError('overlapping or truncated NVMD tables')
        end = start + size
        spans.append(struct.iter_unpack(fmt, memoryview(data)[start:end]))
    return Index(tuple(v for v, in spans[0]), last, tuple(spans[1]), tuple(spans[2]), tuple(v for v, in spans[3]))


def sections(count: int) -> bytes:
    """`count` NavMesh/Graph sections (IDs 0..count-1) with ordinary static ground at face state 1."""
    if count < 1:
        raise ValueError('NVMD requires at least one section')
    return (HEADER.pack(b'DMVN', 0x130, 1, 0, 44, 1, 46, 2, 54, 66, count) +
            struct.pack('<h2I6H', -1, 0, 0, 0xffff, 0xffff, 0xffff, 0, 0, 0) +
            struct.pack(f'<{count}I', *range(count)))


def one_section() -> bytes:
    """One NavMesh0/Graph0 and ordinary ground (faceData=1). Both IG_TEST_BLUEFLD variants use
    these first three tables verbatim. They have four section IDs where our import has one."""
    return sections(1)


def validate(data: bytes, expected_sections: int | None = None) -> int:
    """Validate the generated import's static walkable-face contract. Returns the section count."""
    index = read(data)
    count = len(index.section_ids)
    if count < 1 or (expected_sections is not None and count != expected_sections):
        raise ValueError(f'unexpected NVMD section count: {count}')
    if index != Index((-1,), 0, ((0, 0),), ((0xffff, 0xffff, 0xffff), (0, 0, 0)), tuple(range(count))):
        raise ValueError('expected NVMD sections 0..N-1 with ordinary ground at face state 1')
    return count
