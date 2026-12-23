"""EDF6 navigation's index file and its agreement with the stock unpartitioned ground attributes."""
import struct
import unittest

import gamedir
import nvmd


class NavigationIndex(unittest.TestCase):
    def test_generated_single_section(self):
        data = nvmd.one_section()
        self.assertEqual(len(data), 70)
        nvmd.validate(data)
        index = nvmd.read(data)
        self.assertEqual(index.section_ids, (0,))
        self.assertEqual(index.face_states[1], (0, 0, 1))

    def test_what_the_ground_is_made_of(self):
        meta, states = nvmd.obstacles(2, {5: 9.0, 8: 4.0})
        nvmd.validate(meta, 2)
        self.assertEqual(nvmd.read(meta).face_states[1:], ((0, 0, 1), (0, 1, 1), (0, 2, 1)))
        self.assertEqual(nvmd.read(nvmd.sections(3)).face_states[1], (0, 0, 1))
        for state in (1, states[8]):        # rough ground, or some of it: four times dearer than the search takes it to be
            rough = bytearray(meta)
            struct.pack_into('<H', rough, struct.unpack_from('<I', rough, 0x20)[0] + 6 * state + 4, 0)
            with self.assertRaises(ValueError):
                nvmd.validate(bytes(rough))

    def test_refuses_invalid_file_and_wrong_section_id(self):
        for offset, value in ((0, 0), (4, 0x120), (0x18, 0), (0x20, 0xffffffff), (0x28, 2)):
            with self.subTest(offset=offset):
                data = bytearray(nvmd.one_section())
                struct.pack_into('<I', data, offset, value)
                with self.assertRaises(ValueError):
                    nvmd.read(data)
        data = bytearray(nvmd.one_section())
        struct.pack_into('<I', data, 66, 4)
        with self.assertRaises(ValueError):
            nvmd.validate(data)

    @unittest.skipUnless(gamedir.find(), 'EDF6 archives unavailable')
    def test_ordinary_ground_matches_both_stock_agent_sizes(self):
        import edf41_maps
        archives = edf41_maps.Archives(gamedir.find())
        index = nvmd.read(nvmd.one_section())
        for variant in ('NAVMESH', 'NAVMESH_H'):
            with self.subTest(variant=variant):
                stock = nvmd.read(archives.read(f'IG_TEST_BLUEFLD.{variant}.NVMD'))
                self.assertEqual((stock.links, stock.last_link, stock.groups), (index.links, index.last_link, index.groups))
                self.assertEqual([s[:2] for s in stock.face_states], [s[:2] for s in index.face_states])
                self.assertEqual(stock.section_ids, (0, 1, 2, 3))


if __name__ == '__main__':
    unittest.main()
