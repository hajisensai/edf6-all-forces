"""The private array archive must never contain a copy of a native map."""
from __future__ import annotations

from pathlib import Path
import struct
import tempfile
import unittest
from unittest import mock

import mdb
import streamworld_atlas as atlas


def arrays() -> dict[str, bytes]:
    files = {}
    for suffix, (side, count) in atlas.SUFFIXES.items():
        size = 8 * count * sum(max(1, (side >> n) // 4)**2 for n in range(side.bit_length()))
        dds = bytearray(148 + size)
        dds[:4] = b'DDS '
        struct.pack_into('<II', dds, 12, side, side)
        struct.pack_into('<I', dds, 28, side.bit_length())
        dds[84:88] = b'DX10'
        struct.pack_into('<5I', dds, 128, 71, 3, 0, count, 0)
        files[suffix] = bytes(dds)
    return files


class Atlas(unittest.TestCase):
    def setUp(self):
        self.sizes = mock.patch.object(atlas, 'SUFFIXES', {
            suffix: (max(4, side // 32), count) for suffix, (side, count) in atlas.SUFFIXES.items()})
        self.sizes.start()
        self.addCleanup(self.sizes.stop)
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.mods = self.root / 'Mods-AllForces'
        self.source = self.mods / 'MAP' / 'AF_STREAM_RANGE.RAB'
        self.source.parent.mkdir(parents=True)
        self.files = arrays()

    def write_source(self):
        items = [mdb.RabFile(atlas.SOURCE.upper() + suffix, 0 if '.lod.' in suffix else 1,
                             0 if '.lod.' in suffix else 1, mdb.cmpl_compress(data))
                 for suffix, data in self.files.items()]
        items.append(mdb.RabFile('ignore.MDB', 2, 0, b'not part of the shared material'))
        blob = mdb.rab_write(mdb.Rab(0x110, ['TEXTURE', 'HD-TEXTURE', 'MODEL'], items))
        self.source.write_bytes(blob)
        return blob

    def check_contents(self, files):
        self.assertEqual(set(files), {'MAP/STREAM/FIELD.RAB'})
        rab = mdb.rab_read(files[atlas.REL])
        self.assertEqual(rab.version, 0x110)
        self.assertEqual(rab.folders, ['TEXTURE', 'HD-TEXTURE'])
        self.assertEqual([f.folder for f in rab.files], [0, 0, 1, 1])
        self.assertEqual([f.flag for f in rab.files], [0, 0, 1, 1])
        self.assertEqual({f.name: f.data for f in rab.files},
                         {'afswtex' + suffix: data for suffix, data in self.files.items()})

    def test_private_archive_matches_installed_and_first_install(self):
        before = self.write_source()
        with mock.patch.object(atlas.layers, 'textures', return_value=self.files) as generate:
            private = atlas.build(self.root, mods=self.mods)
            self.check_contents(private)
            self.assertEqual(private, atlas.build(self.root, mods=self.mods.name))
            generate.assert_not_called()
            self.assertEqual(private, atlas.build(self.root))  # another profile without AF_STREAM_RANGE
            generate.assert_called_once_with()
        self.assertEqual(self.source.read_bytes(), before)
        self.assertFalse((self.mods / atlas.REL).exists())

    def test_missing_or_invalid_slice_prevents_partial_reuse(self):
        self.write_source()
        rab = mdb.rab_read(self.source.read_bytes())
        tex = rab.files[0]
        raw = bytearray(tex.data)
        for offset in (0, 12, 28, 84, 128, 140):
            bad = bytearray(raw)
            bad[offset] ^= 1
            tex.stored = bytes(bad)
            self.assertEqual(atlas._reuse(rab), {})
        tex.stored = bytes(raw[:-8])
        self.assertEqual(atlas._reuse(rab), {})
        tex.stored = bytes(raw)
        rab.files.append(tex)
        self.assertEqual(atlas._reuse(rab), {})
        rab.files.pop()
        rab.files.pop(1)
        self.assertEqual(atlas._reuse(rab), {})
        self.source.write_bytes(mdb.rab_write(rab))
        with mock.patch.object(atlas.layers, 'textures', return_value=self.files) as generate:
            self.check_contents(atlas.build(self.root, mods=self.mods))
            generate.assert_called_once_with()

    def test_invalid_generator_output_never_published(self):
        with mock.patch.object(atlas.layers, 'textures', return_value={'_color.dds': b''}):
            with self.assertRaises(ValueError):
                atlas.build(self.root)


if __name__ == '__main__':
    unittest.main()
