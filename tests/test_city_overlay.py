"""Stock scenery and its attachments stay at the same record indices when adding landmarks."""
import struct
import unittest
from types import SimpleNamespace

import bigmap
import city_overlay
import make_map_underlay
import map_build
import mdb


def scene(*names):
    return SimpleNamespace(
        edf_name='fixture',
        models={name: SimpleNamespace(name=name, ground=False) for name in names},
        placements=[SimpleNamespace(node=name, model=name, pos=(1.5 + i, 2., 3.), yaw=0.5 * i)
                    for i, name in enumerate(names)],
    )


def archive(files):
    return mdb.rab_write(mdb.Rab(0x120, ['TEXTURE', 'MODEL', 'HD-TEXTURE'], files))


class CityOverlay(unittest.TestCase):
    def test_append_preserves_building_and_child(self):
        stock = bytearray(map_build.mapb(scene('building', 'sign'), {}))
        # Add a genuine +2C child list between the MAPB header and the original arrays.
        child = struct.pack('<3i', 8, 1, 1)
        stock[map_build.MAPB_HDR:map_build.MAPB_HDR] = child
        for field in (0x08, 0x18, 0x20, 0x70, 0x78, 0x7C):
            offset, = struct.unpack_from('<i', stock, field)
            struct.pack_into('<i', stock, field, offset + len(child))
        before = bigmap.MapB(stock)
        struct.pack_into('<i', stock, before.rec_off + 0x2C, map_build.MAPB_HDR - before.rec_off)

        added = scene('tower')
        after = bigmap.MapB(city_overlay.mapb(stock, added, {}))
        self.assertEqual((after.def_n, after.rec_n), (3, 3))
        self.assertEqual(bigmap.children(after, 0), [1])
        for i in range(before.rec_n):
            self.assertEqual(after.def_index(i), before.def_index(i))
            self.assertEqual(after.def_name(i), before.def_name(i))
            self.assertEqual(after.record(i)[4:0x2C], before.record(i)[4:0x2C])
            self.assertEqual(after.record(i)[0x30:], before.record(i)[0x30:])
        self.assertEqual(after.def_name(after.def_index(2)), 'tower.mdx')
        self.assertEqual(after.pos(2), added.placements[0].pos)
        self.assertNotIn(after.guid(2), (before.guid(0), before.guid(1)))

    def test_mapo_keeps_all_parts_of_shared_object_list(self):
        stock = bytearray(map_build.mapo(scene('building', 'rubble')))
        before = bigmap.MapO(stock)
        # The first record refers to both adjacent part pointers. The second shares the rubble part.
        struct.pack_into('<i', stock, before.ent_off + 8, 2)
        after = bigmap.MapO(city_overlay.mapo(stock, scene('tower')))
        self.assertEqual((after.ent_n, after.obj_n), (3, 3))
        for i, names in enumerate((['building.mdb', 'rubble.mdb'], ['rubble.mdb'], ['tower.mdb'])):
            self.assertEqual(make_map_underlay._mapo_models(after, i), names)
            self.assertEqual(after.obj_name(i), str(i))

    def test_rab_preserves_member_payloads_flags_and_texture_load_order(self):
        stock = [mdb.RabFile('wire_test.dds', 0, 0, b'original wire'),
                 mdb.RabFile('stock.mdb', 1, 0, b'building'),
                 mdb.RabFile('stock.dds', 2, 1, b'original HD')]
        overlay = [mdb.RabFile('wire_test.dds', 0, 0, b'placeholder'),
                   mdb.RabFile('tower.lod.dds', 0, 0, b'LOD'), mdb.RabFile('tower.mdb', 1, 0, b'model'),
                   mdb.RabFile('tower.dds', 2, 1, b'HD')]
        merged = mdb.rab_read(city_overlay.rab(archive(stock), archive(overlay)))
        self.assertEqual(merged.files, [stock[0], overlay[1], stock[1], overlay[2], stock[2], overlay[3]])
        with self.assertRaises(ValueError):
            city_overlay.rab(archive(stock), archive([mdb.RabFile('STOCK.MDB', 1, 0, b'other')]))

    def test_ground_model_is_registered_as_terrain(self):
        stock = map_build.mapb(scene('building'), {})
        added = scene('reef', 'tower')
        added.models['reef'].ground = True
        raw = city_overlay.mapb(stock, added, {})
        after = bigmap.MapB(raw)
        kinds = [struct.unpack_from('<i', raw, after.def_off + k * bigmap.DEF)[0] for k in range(after.def_n)]
        self.assertEqual(kinds, [map_build.OBJECT_TYPE, map_build.GROUND_TYPE, map_build.OBJECT_TYPE])

    def test_rab_with_hd_numbered_before_models(self):
        """IG_KAIGAN502's folder table: TEXTURE, HD-TEXTURE, MODEL, its members still models before HD textures."""
        stock = mdb.rab_write(mdb.Rab(0x120, ['TEXTURE', 'HD-TEXTURE', 'MODEL'], [
            mdb.RabFile('sea.lod.dds', 0, 0, b'LOD'), mdb.RabFile('sea.mdb', 2, 0, b'sea'), mdb.RabFile('sea.dds', 1, 1, b'HD')]))
        overlay = [mdb.RabFile('reef.lod.dds', 0, 0, b'LOD'), mdb.RabFile('reef.mdb', 1, 0, b'reef'),
                   mdb.RabFile('reef.dds', 2, 1, b'HD')]
        merged = mdb.rab_read(city_overlay.rab(stock, archive(overlay)))
        self.assertTrue(mdb.folder_order_ok(merged))
        self.assertEqual([(merged.folders[f.folder], f.name) for f in merged.files], [
            ('TEXTURE', 'sea.lod.dds'), ('TEXTURE', 'reef.lod.dds'), ('MODEL', 'sea.mdb'), ('MODEL', 'reef.mdb'),
            ('HD-TEXTURE', 'sea.dds'), ('HD-TEXTURE', 'reef.dds')])


if __name__ == '__main__':
    unittest.main()
