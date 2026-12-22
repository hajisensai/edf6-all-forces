"""Read-only CRI CPK reader for the archives EDF6 ships.

The game binds Root.cpk, Chunk01.cpk, Chunk02.cpk and DX11.cpk (the names are
wide strings in EDF.dll) and asks for everything through them. Nothing here
writes: the game's own files are opened 'rb' and never anything else, because
the whole point of the texture work is that the install stays as Steam left it.

The @UTF tables are stored under CRI's standard byte mask, which is a fixed
keystream rather than a secret, so the reader unmasks and parses them directly
instead of shelling out to a tool that would have to be downloaded and trusted.
"""
import os
import struct

_KEYSTREAM = bytearray()

HEADER_SECTOR = 0x800  # the '@CPK' header packet, padded out with CRI's copyright


def _keystream(length):
    global _KEYSTREAM
    if len(_KEYSTREAM) < length:
        multiplier, step = 0x0000655F, 0x00004115
        stream = bytearray(length)
        for i in range(length):
            stream[i] = multiplier & 0xFF
            multiplier = (multiplier * step) & 0xFFFFFFFF
        _KEYSTREAM = stream
    return _KEYSTREAM[:length]


def _unmask(data):
    key = _keystream(len(data))
    return (int.from_bytes(data, 'big') ^ int.from_bytes(key, 'big')).to_bytes(len(data), 'big')


_TYPES = {0: 'B', 1: 'b', 2: 'H', 3: 'h', 4: 'I', 5: 'i', 6: 'Q', 7: 'q', 8: 'f', 9: 'd',
          0xA: 'str', 0xB: 'data'}
_FORMATS = {'B': '>B', 'b': '>b', 'H': '>H', 'h': '>h', 'I': '>I', 'i': '>i',
            'Q': '>Q', 'q': '>q', 'f': '>f', 'd': '>d'}


def _read_value(body, position, kind, text):
    if kind == 'str':
        offset = struct.unpack_from('>I', body, position)[0]
        return text(offset), position + 4
    if kind == 'data':
        offset, length = struct.unpack_from('>II', body, position)
        return (offset, length), position + 8
    fmt = _FORMATS[kind]
    return struct.unpack_from(fmt, body, position)[0], position + struct.calcsize(fmt)


def parse_utf(block):
    """One @UTF table as (name, columns, row_count, row_iterator)."""
    if block[:4] != b'@UTF':
        block = _unmask(block)
    if block[:4] != b'@UTF':
        raise ValueError('not an @UTF table: %s' % block[:8].hex())
    body = block[8:8 + struct.unpack_from('>I', block, 4)[0]]
    # u16 version, u16 rows offset: a CPK's tables are version 0, so reading the two as one u32 happened to work;
    # an ACB's (pylib/acb.py) are version 1.
    _version, rows_at, strings_at, data_at, name_at, columns, row_width, row_count = \
        struct.unpack_from('>HHIIIHHI', body, 0)
    strings = body[strings_at:data_at]

    def text(offset):
        return strings[offset:strings.index(b'\0', offset)].decode('utf-8', 'replace')

    described = []
    position = 0x18
    for _ in range(columns):
        flags = body[position]
        position += 1
        storage, kind = flags & 0xF0, _TYPES[flags & 0x0F]
        name = text(struct.unpack_from('>I', body, position)[0])
        position += 4
        constant = None
        if storage == 0x30:
            constant, position = _read_value(body, position, kind, text)
        described.append((name, kind, storage, constant))

    def rows():
        for index in range(row_count):
            at = rows_at + index * row_width
            row = {}
            for name, kind, storage, constant in described:
                if storage == 0x30:
                    row[name] = constant
                elif storage == 0x10:
                    row[name] = 0
                else:
                    row[name], at = _read_value(body, at, kind, text)
            yield row

    return text(name_at), described, row_count, rows


def _read_block(path, offset):
    with open(path, 'rb') as handle:
        handle.seek(offset)
        head = handle.read(16)
        return head[:4], handle.read(struct.unpack_from('<Q', head, 8)[0])


def _exact(f, at, n):
    f.seek(at)
    b = f.read(n)
    if len(b) != n:
        raise ValueError(f'short read at {at}')
    return b


def rab(e):
    return e['FileName'].upper().endswith(('.RAB', '.MRAB')) and e['FileSize'] == e['ExtractSize']


def members(header):
    if header[:4] != b'SSA\0':
        raise ValueError('not SSA')
    count, table = struct.unpack_from('<II', header, 20)
    for i in range(count):
        p = table + 32 * i
        size, flag, off = struct.unpack_from('<I4xI8xQ', header, p + 4)
        yield p + 24, size, flag, off


def read_shared(f, entry):
    at = HEADER_SECTOR + entry['FileOffset']
    limit = entry['FileSize']
    if not rab(entry):
        return _exact(f, at, limit)
    first = struct.unpack_from('<I', _exact(f, at, 12), 8)[0]
    if not 40 <= first <= min(limit, 16 << 20):
        raise ValueError('bad header')
    data = bytearray(_exact(f, at, first))
    hd = False
    for field, n, flag, off in members(data):
        if len(data) + n >= (1900 << 20) or off + n > limit or off < first or (not flag and (hd or off != len(data))):
            raise ValueError('invalid member span')
        hd |= bool(flag)
        struct.pack_into('<Q', data, field, len(data))
        data.extend(_exact(f, at + off, n))
    return bytes(data)


class Cpk:
    """One archive, its table of contents read once."""

    def __init__(self, path):
        self.path = path
        _, header_block = _read_block(path, 0)
        self.header = next(parse_utf(header_block)[3]())
        # compact_cpk keeps HD spans in the CPK. Installer consumers need canonical contiguous RABs.
        self.shared = (self.header.get('EnableFileCrc') == 0 and
                       os.path.isfile(os.fspath(path) + '.recovery'))
        toc_at = int(self.header['TocOffset'])
        # File offsets in the table count from the end of the 0x800-byte header
        # sector, not from TocOffset or ContentOffset. EDF6's Root.cpk puts its
        # table right after that sector (TocOffset == 0x800), which hid the
        # difference; EDF6's DX11.cpk and every EDF5 / EDF4.1 archive keep the
        # table at the end. Measured over all twelve archives of the three games:
        # every compressed entry lands on 'CRILAYLA' from 0x800 and from neither
        # of the other two.
        self.base = HEADER_SECTOR
        _, toc_block = _read_block(path, toc_at)
        self.entries = list(parse_utf(toc_block)[3]())
        self.index = {(e['DirName'], e['FileName']): e for e in self.entries}

    def __len__(self):
        return len(self.entries)

    def names(self, directory=None, suffix=None):
        for entry in self.entries:
            if directory is not None and entry['DirName'] != directory:
                continue
            if suffix is not None and not entry['FileName'].upper().endswith(suffix.upper()):
                continue
            yield entry['DirName'], entry['FileName']

    def stored(self, entry):
        with open(self.path, 'rb') as handle:
            if self.shared and rab(entry):
                return read_shared(handle, entry)
            return _exact(handle, self.base + int(entry['FileOffset']), int(entry['FileSize']))

    def read(self, directory, name):
        entry = self.index[(directory, name)]
        data = self.stored(entry)
        if int(entry['ExtractSize']) != int(entry['FileSize']):
            raise NotImplementedError('%s/%s is CRILAYLA compressed' % (directory, name))
        return data
